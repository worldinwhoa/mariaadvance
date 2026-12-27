"""Runs the GBA test build on several games in mGBA and compares each picture with the PC model.

usage: test.py [--frames N] game.a78 [...]     (build first: build.py --test N, with the same N)
Writes build/run/<game>.png (left: PC model, right: GBA) and prints how much matches and how fast it is."""
import os, re, struct, subprocess, sys, time
from multiprocessing import Pool

HERE = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path[:0] = [HERE, os.path.join(HERE, 'tools')]
import pack
import ref7800 as ref

MGBA = os.environ.get("MGBA", "mgba")               # the mGBA program (set MGBA to its path)
MAGIC = struct.pack('<I', 0x5438374D)


def row_map():
    """picture line -> screen row, the same as setRows(1) in main.c"""
    out, last = {}, -1
    for y in range(17, 233):
        r = (y - 17) * 160 // 216
        if r != last:
            out[y] = r
        last = r
    return out


def model(path, frames):
    M = ref.M = ref.Machine(path)
    c = ref.cpu
    c.rd, c.wr, c.dmy, c.fb = M.rd, M.wr, lambda a, q: None, lambda a: M.rd(a)
    c.A = c.X = c.Y = 0
    c.N = c.V = c.Z = c.C = c.D = 0
    c.I, c.S, c.T0, c.HALT = 1, 0xFD, 0, False
    c.PC = M.rd(0xFFFC) | M.rd(0xFFFD) << 8
    stats = ref.Stats()
    pic = None
    h, seen, after = 0, 0, []
    for f in range(frames):
        for reg, v in M.tia[seen:]:
            h = ((h ^ (reg << 8 | v)) * 16777619) & 0xFFFFFFFF
        seen = len(M.tia)
        if f:
            after.append(h & 0xFFFF)
        phase = f % 120
        M.buttons = (2 if 200 < f < 212 else 0) | (1 if f > 240 and 40 <= phase < 52 else 0)
        pic = ref.frame(stats, f == frames - 1)
    out = [bytes(160)] * 160
    for y, r in row_map().items():
        out[r] = bytes(pic[y + (25 if M.lines == 313 else 0)])
    for reg, v in M.tia[seen:]:
        h = ((h ^ (reg << 8 | v)) * 16777619) & 0xFFFFFFFF
    after.append(h & 0xFFFF)
    return out, len(M.tia), h, after, M.lines


def emulator(work, gba):
    sav = os.path.join(work, 'test.sav')
    if os.path.exists(sav):
        os.remove(sav)
    p = subprocess.Popen([MGBA, "-C", "mute=1", "-C", "audioSync=0", "-C", "videoSync=0", "-C", "fpsTarget=0",
                          "-C", "savegamePath=" + work, "-C", "savestatePath=" + work, "-C", "autoload=0",
                          "-C", "autosave=0", gba])
    data = b""
    try:
        end = time.time() + 75
        while time.time() < end and p.poll() is None:
            time.sleep(0.5)
            if os.path.exists(sav):
                with open(sav, "rb") as f:
                    data = f.read()
                if data[:4] == MAGIC:
                    time.sleep(0.3)
                    break
    finally:
        if p.poll() is None:
            p.kill()
    return data if data[:4] == MAGIC else None


def one(job):
    path, frames = job
    name = re.sub(r'[^A-Za-z0-9]+', '-', os.path.basename(path).split(' (')[0]).strip('-') + ('-PAL' if 'PAL' in path else '')
    try:
        work = os.path.join(HERE, 'build', 'run', name)
        os.makedirs(work, exist_ok=True)
        gba = os.path.join(work, 'test.gba')
        pack.pack(path, gba, os.path.join(HERE, 'build', 'test.gba'))
        data = emulator(work, gba)
        if data is None:
            return name, 'no result: hung, crashed or too slow'
        _, avg, worst, h0, h1, h2, h3, n = struct.unpack_from('<8I', data, 0)
        codes, pals = data[0x100:0x100 + 25600], data[0x6500:0x6500 + 5120]
        gbapic = [bytes(pals[r * 32 + (codes[r * 160 + x] & 31)] for x in range(160)) for r in range(160)]
        pcpic, pn, ph, after, lines = model(path, frames)
        got = struct.unpack_from('<%dH' % min(frames, 896), data, 0x7900)
        first = next((f for f, (a, b) in enumerate(zip(got, after)) if a != b), None)
        an, ah, loud, dry, ext, exts = struct.unpack_from('<6I', data, 72)
        snd = 'sound writes %5d %s, %3d%% of samples loud, ran dry %d, stretched %d | ' % (
            an, 'as PC' if (an, ah) == (pn, ph) else 'PC %d from frame %s' % (pn, first), 100 * loud // (526 * ((frames + 7) // 8)), dry, ext)
        same = sum(a == b for r in range(160) for a, b in zip(gbapic[r], pcpic[r]))
        saved = ref.png
        saved(os.path.join(HERE, 'build', 'run', name + '.png'),
              [[*pcpic, *[bytes(160)] * 82], [*gbapic, *[bytes(160)] * 82]])
        cpu, zones, rows = (100 * (v << 4) // (n + 1) // 280896 for v in struct.unpack_from('<3I', data, 32))
        vbs, drawn = struct.unpack_from('<2I', data, 64)
        pw, ph2, hits, miss = struct.unpack_from('<4I', data, 96)
        if pw:
            snd += 'extra chip: %d writes, heard in %d of %d frames | ' % (pw, ph2, frames)
        return name, 'SPEED %3d%% at %2d pictures a second | ' % ((100 * n * (6 if lines == 313 else 5) // 5) // max(vbs, 1), 60 * drawn // max(vbs, 1)) + snd + 'same %5.1f%% | frame %3d%% avg %3d%% worst | 6502 %3d%% zones %3d%% rows %3d%% | kept rows %d%% | full speed %d/%d' % (
            100 * same / 25600, 100 * avg // 280896, 100 * worst // 280896, cpu, zones, rows, 100 * hits // max(1, hits + miss), h0, n)
    except BaseException as e:
        import traceback
        return name, 'FAILED: ' + (str(e) or traceback.format_exc()[-500:])


if __name__ == '__main__':
    args = sys.argv[1:]
    frames = 600
    if args and args[0] == '--frames':
        frames, args = int(args[1]), args[2:]
    with Pool(max(1, min(len(args), 6))) as pool:
        for name, text in pool.imap_unordered(one, [(g, frames) for g in args]):
            print('%-20s %s' % (name, text), flush=True)
