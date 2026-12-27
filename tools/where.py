"""Where the GBA's time goes, by function: build with SAMPLE=1 build.py --test N, then where.py game.a78 ..."""
import bisect, os, re, struct, subprocess, sys
HERE = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path[:0] = [HERE, os.path.join(HERE, 'tools')]
import pack, test
from multiprocessing import Pool


def one(path):
    name = re.sub(r'[^A-Za-z0-9]+', '-', os.path.basename(path).split(' (')[0]).strip('-')
    work = os.path.join(HERE, 'build', 'run', 'where-' + name)
    os.makedirs(work, exist_ok=True)
    gba = os.path.join(work, 'test.gba')
    pack.pack(path, gba, os.path.join(HERE, 'build', 'test.gba'))
    data = test.emulator(work, gba)
    return name, data and struct.unpack_from('<4098H', data, 0x100)


if __name__ == '__main__':
    dkp = os.environ['DEVKITPRO']
    nm = subprocess.run([os.path.join(dkp, 'devkitARM', 'bin', 'arm-none-eabi-nm'), os.path.join(HERE, 'build', 'test.elf')], capture_output=True, text=True).stdout
    syms = sorted((int(a, 16), n) for a, t, n in (l.split() for l in nm.splitlines() if len(l.split()) == 3) if a[:4] in ('0300', '0800') and t in 'tT' and not n.startswith('$'))
    at = [a for a, _ in syms]
    with Pool(4) as pool:
        for name, s in pool.imap(one, sys.argv[1:]):
            if not s:
                print(name, 'no result'); continue
            tot, by = sum(s), {}
            for i, c in enumerate(s[:2048]):
                k = bisect.bisect_right(at, 0x03000000 + i * 16 + 8) - 1
                by[syms[k][1]] = by.get(syms[k][1], 0) + c
            for i, c in enumerate(s[2050:]):
                if c:
                    k = bisect.bisect_right(at, 0x08000000 + i * 16 + 8) - 1
                    by['rom:' + syms[k][1]] = by.get('rom:' + syms[k][1], 0) + c
            by['(sound, video memory)'], by['(system, waiting)'] = s[2048], s[2049]
            print(name, tot, 'samples:', ', '.join('%s %.1f' % (n, 100 * c / tot) for n, c in sorted(by.items(), key=lambda x: -x[1])[:14]))
            hot = [(c, 0x03000000 + i * 16 + 8) for i, c in enumerate(s[:2048]) if c]
            out = subprocess.run([os.path.join(dkp, 'devkitARM', 'bin', 'arm-none-eabi-addr2line'), '-e', os.path.join(HERE, 'build', 'test.elf'), *['%x' % a for _, a in hot]], capture_output=True, text=True).stdout.split('\n')
            lines = {}
            for (c, _), w in zip(hot, out):
                w = re.sub(r'^.*[\\\\/]', '', w).split(' ')[0]
                if w.startswith('maria'): lines[w] = lines.get(w, 0) + c
            print('   ', ', '.join('%s %.1f' % (w.split(':')[1], 100 * c / tot) for w, c in sorted(lines.items(), key=lambda x: -x[1])[:22]))
