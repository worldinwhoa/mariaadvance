"""Tests the game list in mGBA: go down to game number PICK, run it, hold L + R, look at the list again.

usage: menutest.py PICK folder      (build first, with MENUTEST=PICK set: build.py --test 600)"""
import os, struct, sys, zlib
HERE = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path[:0] = [HERE, os.path.join(HERE, 'tools')]
import pack, test as t

if __name__ == '__main__':
    pick, folder = int(sys.argv[1]), sys.argv[2]
    paths = [os.path.join(folder, n) for n in os.listdir(folder) if n.lower().endswith('.a78')]
    listed = sorted(zip(pack.names(paths), [pack.read(p)[0] for p in paths]), key=lambda g: g[0].lower())
    work = os.path.join(HERE, 'build', 'run', 'menu'); os.makedirs(work, exist_ok=True)
    gba = os.path.join(work, 'test.gba')
    pack.build(listed, gba, os.path.join(HERE, 'build', 'test.gba'))
    d = t.emulator(work, gba)
    if d is None:
        sys.exit('no result: hung or crashed')
    count, sel, ran, lit = struct.unpack_from('<4I', d, 4)
    frames = struct.unpack_from('<H', d, 20)[0]
    print('%d games in the list (expected %d)' % (count, len(listed)))
    print('ran game %d, %s, for %d frames with %d screen dots lit (wanted %d)' % (ran, listed[ran][0], frames, lit, pick))
    print('back in the list with %d highlighted' % sel)
    # the list uses five colours; two bits are saved, so the highlight bar (the fifth) shows as black
    colours = [(0, 0, 0), (255, 255, 255), (156, 156, 172), (255, 148, 25)]
    rows = b''.join(b'\0' + b''.join(bytes(colours[d[0x100 + (y * 240 + x) // 4] >> ((x & 3) * 2) & 3])
                                     for x in range(240) for _ in range(3)) for y in range(160) for _ in range(3))
    def chunk(kind, body):
        return struct.pack('>I', len(body)) + kind + body + struct.pack('>I', zlib.crc32(kind + body))
    with open(os.path.join(work, 'list.png'), 'wb') as f:
        f.write(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', 720, 480, 8, 2, 0, 0, 0))
                + chunk(b'IDAT', zlib.compress(rows)) + chunk(b'IEND', b''))
