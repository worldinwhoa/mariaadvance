#!/usr/bin/env python3
"""A small Atari 7800 for the PC, used to check the GBA emulator's pictures and sound writes (test.py).

usage: ref7800.py OUTDIR FRAMES game.a78 [game.a78 ...]     writes a screenshot strip per game

The 6502 is the one in ref2600.py (from VCSAdvance). This is a checking tool, not a finished emulator:
approximate DMA timing, no POKEY, joystick only."""
import json, os, re, struct, sys, zlib
from multiprocessing import Pool

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import ref2600 as cpu

FLAG_NAMES = ['pokey4000', 'supergame', 'sgram', 'rom4000', 'bank6at4000', 'bankedram', 'pokey450', 'mirrorram',
              'activision', 'absolute', 'pokey440', 'ym2151', 'souper', 'banksets', 'haltram', 'pokey800']


class Machine:
    def __init__(self, path):
        data = open(path, 'rb').read()
        hdr, rom = data[:128], data[128:]
        fl = int.from_bytes(hdr[53:55], 'big')
        fl = {0x0502: 0x0006, 0x0300: 0x0200}.get(fl, fl)      # odd old headers, as in pack.py
        self.lines = 313 if hdr[57] & 1 and hdr[53:55] != b'\x05\x02' else 263
        self.flags = [n for i, n in enumerate(FLAG_NAMES) if fl >> i & 1]
        bad = {'bankedram', 'souper', 'banksets', 'haltram', 'ym2151'} & set(self.flags)
        if bad:
            raise SystemExit('unsupported cartridge: ' + ','.join(sorted(bad)))
        self.rom = rom
        self.mem = bytearray(0x10000)          # RAM and MARIA registers; the cartridge is read from self.map
        self.map = [None] * 16                 # 4K pages of cartridge space: offset into rom, or None
        self.sgram = 'sgram' in self.flags or 'mirrorram' in self.flags
        self.wmode = 0                         # MARIA's write mode stays as the last 5-byte header set it
        self.act = 'activision' in self.flags and len(rom) == 0x20000
        self.abso = 'absolute' in self.flags and len(rom) == 0x10000
        self.super = not self.act and not self.abso and ('supergame' in self.flags or len(rom) > 0xC000)
        if self.act:                           # 8K pieces 13, 12, 15 fixed, a 16K bank at $A000, piece 14 fixed
            for page, piece in ((0x4, 13), (0x6, 12), (0x8, 15), (0xE, 14)):
                self.place(page, 2, piece * 0x2000)
            self.place(0xA, 4, 0)
        elif self.abso:
            self.place(0x4, 4, 0)
            self.place(0x8, 8, 0x8000)
        elif self.super:
            self.first = 1 if 'rom4000' in self.flags else 0
            self.banks = len(rom) // 0x4000 - self.first
            self.place(0xC, 4, (self.first + self.banks - 1) * 0x4000)
            self.place(0x8, 4, self.first * 0x4000)
            if 'rom4000' in self.flags:
                self.place(0x4, 4, 0)
            elif 'bank6at4000' in self.flags or (self.banks >= 8 and not self.sgram):
                self.place(0x4, 4, 6 * 0x4000)    # the standard SuperGame board
        else:
            base = 16 - (len(rom) + 0xFFF) // 0x1000
            self.place(base, 16 - base, 0)
        self.frame = 0
        self.line = 0
        self.nmi = False
        self.wsync = False
        self.wrote = 0
        self.timer = (0, 0, 1024)
        self.clock = 0
        self.buttons = 0
        self.tia = []                          # writes to the sound registers: (0-5, value)

    def place(self, page, n, off):
        for i in range(n):
            self.map[page + i] = off + i * 0x1000

    @staticmethod
    def ramaddr(a):
        if a >= 0x1800:
            return 0x1800 + ((a - 0x1800) & 0x0FFF) if a >= 0x2800 else a
        if 0x40 <= a < 0x100 or 0x140 <= a < 0x200:
            return a + 0x2000
        return a

    def rd(self, a, c=0):
        a &= 0xFFFF
        if a >= 0x4000:
            o = self.map[a >> 12]
            if o is not None:
                return self.rom[o + (a & 0xFFF)]
            if self.sgram and a < 0x8000:
                return self.mem[a]
            return 0xFF
        low = a & 0xFF
        if a < 0x200 and low < 0x40:
            r = low & 0x3F
            if r == 0x28:
                return 0x80 if not 16 <= self.line < self.lines - 5 else 0
            if r >= 0x20:
                return self.mem[r]
            r &= 0x0F
            if r in (0x08, 0x09):                      # two-button fire: active high
                return 0x80 if self.buttons & 1 else 0
            if r >= 0x0C:                              # one-button fire: active low
                return 0 if self.buttons & 1 and r == 0x0C else 0x80
            return 0
        if 0x280 <= a < 0x300:
            r = a & 7
            if r == 0:
                return 0xFF
            if r == 2:
                return 0x3F & ~(1 if self.buttons & 2 else 0)
            if r == 4:
                v, at, div = self.timer
                left = v - (self.clock - at) // div
                return left & 0xFF
            return 0
        if 0x400 <= a < 0x480:                         # nothing there
            return 0
        return self.mem[self.ramaddr(a)]

    def wr(self, a, v, c=0):
        a &= 0xFFFF
        if a >= 0x4000:
            if self.act and a >= 0xE000:
                self.place(0xA, 4, (a & 7) * 0x4000)
            elif self.abso and a == 0x8000 and v in (1, 2):
                self.place(0x4, 4, (v - 1) * 0x4000)
            elif self.super and 0x8000 <= a < 0xC000:
                self.place(0x8, 4, (self.first + v % self.banks) * 0x4000)
            elif self.sgram and a < 0x8000:
                self.mem[a] = v
                self.wrote += 1
            return
        self.wrote += 1
        if a < 0x1800 and not a & 0x600 and 0x15 <= a & 0xFF <= 0x1A:
            self.tia.append(((a & 0xFF) - 0x15, v & 0xFF))
        low = a & 0xFF
        if a < 0x200 and low < 0x40:
            if low >= 0x20:
                if low == 0x24:
                    self.wsync = True
                self.mem[low] = v
            return
        if 0x280 <= a < 0x300:
            if a & 0x14 == 0x14:
                self.timer = (v, self.clock, (1, 8, 64, 1024)[a & 3])
            return
        self.mem[self.ramaddr(a)] = v


M = None


def nmi():
    ret, s = cpu.PC, cpu.S
    for v in (ret >> 8, ret & 0xFF, cpu.getP() & ~0x10 | 0x20):
        M.wr(0x100 | s, v)
        s = (s - 1) & 0xFF
    cpu.S, cpu.I = s, 1
    cpu.PC = M.rd(0xFFFA) | M.rd(0xFFFB) << 8


def walk_dl(addr):
    """the objects of one display list: (gfx_lo, hi, palette, width_bytes, x, indirect, writemode, header_bytes)"""
    out = []
    for _ in range(64):
        b1 = M.rd(addr + 1)
        if not b1 & 0x5F:
            break
        if b1 & 0x1F:
            lo, pw, hi, x = (M.rd(addr + i) for i in range(4))
            ind, wm, n = 0, M.wmode, 4
        else:
            lo, mode, hi, pw, x = (M.rd(addr + i) for i in range(5))
            ind, wm, n = mode >> 5 & 1, mode >> 7, 5
            M.wmode = wm
        out.append((lo, hi, pw >> 5, 32 - (pw & 0x1F), x, ind, wm, n))
        addr += n
    return out


def holed(a, holey):
    return (holey & 2 and a & 0x9000 == 0x9000) or (holey & 1 and a & 0x8800 == 0x8800)


class Stats:
    def __init__(self):
        self.frames = 0
        self.max = {}
        self.sum = {}
        self.zoneh = {}
        self.readmode = {}
        self.kangaroo = self.writemode1 = self.ramgfx = self.objects = 0
        self.seen = set()
        self.last = {}

    def add(self, key, v):
        self.sum[key] = self.sum.get(key, 0) + v
        self.max[key] = max(self.max.get(key, 0), v)


def pieces(px):
    """GBA sprites needed for a run of px pixels, 8 or 16 lines tall (widths 8, 16, 32)"""
    n, rest = px // 32, px % 32
    if rest:
        n += 1 if rest in (8, 16) or rest > 24 or rest <= 8 else 2 if rest > 8 else 1
    return n


def sharp(byte, pal, wm, ctrl):
    """the 320 wide modes: the pixels of one byte as (palette, colour)"""
    bit = [byte >> (7 - i) & 1 for i in range(8)]
    if ctrl & 1:
        if not wm:                                                               # 320A
            return [(pal, 2 * b) for b in bit]
        return [(pal & 4 | (byte >> 2 if i < 2 else byte) & 3, 2 * bit[i]) for i in range(4)]     # 320C
    if wm:                                                                       # 320B
        return [(pal & 4, 2 * bit[i] + bit[i + 4]) for i in range(4)]
    return [(pal & 4, 2 * bit[i] + (pal >> (0 if i & 1 else 1) & 1)) for i in range(8)]           # 320D


def frame(stats, shot):
    """runs one frame; returns a 160 x 242 (European: 292) picture of colour bytes when shot"""
    mem = M.mem
    pic = [bytearray(160) for _ in range(M.lines - 21)] if shot else None
    zone = None                       # [dli/holey/offset byte, dl address, offset counter, objects]
    dll = 0
    run = cpu.OPS
    spare = 0.0
    fs = {'obj': 0, 'sprites': 0, 'tiles': 0, 'newbytes': 0, 'busy': 0, 'cycles': 0, 'dli': 0, 'pal': 0, 'maxlinepx': 0,
          'chars': 0, 'dma': 0}
    keys = set()
    sigs = {}
    palette_before = None
    spins = {}
    last_line = M.lines - 5
    for line in range(M.lines):
        M.line = line
        wide = [(0, 0)] * 320 if pic and mem[0x3C] & 2 and 16 <= line < last_line else None
        if pic and 16 <= line < last_line:
            pic[line - 16][:] = bytes([mem[0x20]]) * 160
        dma = 0
        dma_on = mem[0x3C] & 0x60 == 0x40
        if line == 16:
            zone = None
            dll = mem[0x2C] << 8 | mem[0x30]
        if 16 <= line < last_line and dma_on and (line == 16 or zone is not None):
            if zone is None or zone[2] < 0:
                b0 = M.rd(dll)
                zone = [b0, M.rd(dll + 1) << 8 | M.rd(dll + 2), b0 & 0x0F, None]
                dll += 3
                if b0 & 0x80:
                    M.nmi = True
                    fs['dli'] += 1
            b0, dl, off = zone[0], zone[1], zone[2]
            holey = (b0 >> 5) & 3
            objs = walk_dl(dl)
            first = zone[3] is None
            zone[3] = True
            ctrl = mem[0x3C]
            height = (b0 & 0x0F) + 1
            dma += 16
            linepx = 0
            if first:
                body, total = [], 0
                for lo, hi, pal, width, x, ind, wm, n in objs:
                    nb = width * ((2 if ctrl & 0x10 else 1) if ind else 1)
                    a = hi << 8 | lo
                    if ind:
                        body.append(tuple(M.rd(a + i) for i in range(width)))
                    elif a < 0x4000:
                        body.append(bytes(M.rd(a + i + (k << 8)) for k in range(height) for i in range(width)))
                    if x < 160 or x + nb * 4 > 256:
                        total += nb
                sigs[line - 16] = ((tuple(objs), tuple(body), mem[0x34], ctrl, holey, height), height * (800 + 34 * total))
            y = line - 16
            for lo, hi, pal, width, x, ind, wm, n in objs:
                dma += 8 if n == 4 else 10
                cw = 2 if ctrl & 0x10 else 1
                nbytes = width * (cw if ind else 1)
                dma += nbytes * 3 + (width * 3 if ind else 0)
                px = nbytes * 4
                visible = x < 160 or x + px // (2 if wm else 1) > 256
                if visible:
                    linepx += (px + 7) // 8 * 8
                if first:
                    stats.zoneh[height] = stats.zoneh.get(height, 0) + 1
                if first and visible:
                    fs['obj'] += 1
                    stats.objects += 1
                    stats.writemode1 += 1 if wm else 0
                    stats.kangaroo += ctrl >> 2 & 1
                    if ind:
                        ptr = hi << 8 | lo
                        chars = tuple(M.rd(ptr + i) for i in range(width))
                        fs['chars'] += width
                        for ch in chars:
                            keys.add(('c', mem[0x34], ch, height, cw, holey))
                        if mem[0x34] < 0x40:
                            stats.ramgfx += 1
                    else:
                        keys.add(('d', hi << 8 | lo, nbytes, height, holey))
                        if (hi << 8 | lo) < 0x4000:
                            stats.ramgfx += 1
                    fs['sprites'] += pieces((px + 7) // 8 * 8)
                if pic and visible:
                    row = pic[y]
                    colors = []
                    if ind:
                        ptr = hi << 8 | lo
                        for i in range(width):
                            ch = M.rd(ptr + i)
                            for j in range(cw):
                                a = ((mem[0x34] + off) << 8 | ch) + j & 0xFFFF
                                colors.append(0 if holed(a, holey) else M.rd(a))
                    else:
                        for i in range(width):
                            a = (((hi + off) << 8 | lo) + i) & 0xFFFF
                            colors.append(0 if holed(a, holey) else M.rd(a))
                    xx = x
                    solid = ctrl & 4                         # see-through pixels wipe what is under them
                    if wide:
                        xx = x * 2
                        for byte in colors:
                            for p, c in sharp(byte, pal, wm, ctrl):
                                if (c or solid) and xx % 512 < 320:
                                    wide[xx % 512] = (p, c)
                                xx += 1
                        colors = []
                    for byte in colors:
                        if wm:                               # 160B: two pixels, three colour bits each
                            for c, p in ((byte >> 6, byte >> 2 & 3), (byte >> 4 & 3, byte & 3)):
                                if (c or solid) and xx & 0xFF < 160:
                                    row[xx & 0xFF] = mem[0x20 + ((pal & 4) | p) * 4 + c] if c else mem[0x20]
                                xx += 1
                        else:
                            for s in (6, 4, 2, 0):
                                c = byte >> s & 3
                                if (c or solid) and xx & 0xFF < 160:
                                    row[xx & 0xFF] = mem[0x20 + pal * 4 + c] if c else mem[0x20]
                                xx += 1
            if wide:                                         # as the GBA shows it: 240 places, here the middle 160
                small = []
                for i in range(0, 320, 4):
                    q = wide[i:i + 4]
                    small += [q[0], q[1] if q[1][1] else q[2], q[3]]
                pic[y][:] = bytes(mem[0x20 + p * 4 + c] if c else mem[0x20] for p, c in small[40:200])
            fs['maxlinepx'] = max(fs['maxlinepx'], linepx)
            stats.readmode[ctrl & 3] = stats.readmode.get(ctrl & 3, 0) + 1
            zone[2] -= 1
        # the processor gets what the graphics chip leaves of the line (about 113.5 cycles, 4 ticks each)
        budget = 113.5 - min(dma, 440) / 4.0 + spare
        fs['dma'] += min(dma, 440) // 4
        used = 0
        if M.nmi:
            M.nmi = False
            nmi()
            used = 7
            spins.clear()
        while used < budget:
            pc = cpu.PC
            op = M.rd(pc)
            n = run[op]()
            used += n
            M.clock += n
            if cpu.PC <= pc and pc - cpu.PC < 24:           # a short loop: waiting if nothing changed
                state = (cpu.A, cpu.X, cpu.Y, cpu.getP(), M.wrote)
                if spins.get(pc) != state:
                    fs['busy'] += spins.pop(('n', pc), 0)
                    spins[pc] = state
                    fs['mark', pc] = used
                else:
                    fs['idle'] = fs.get('idle', 0) + used - fs.get(('mark', pc), used)
                    fs['mark', pc] = used
            if M.wsync:
                M.wsync = False
                fs['idle'] = fs.get('idle', 0) + max(0, int(budget - used))
                used = max(used, budget)
        spare = budget - used
        fs['cycles'] += used
    tiles = 0
    for k in keys:
        nbytes, h = (k[4], k[3]) if k[0] == 'c' else (k[2], k[3])
        t = ((nbytes * 4 + 7) // 8) * ((h + 7) // 8)
        tiles += t
        if k not in stats.seen:
            stats.seen.add(k)
            fs['newbytes'] += nbytes * h
    fs['tiles'] = tiles
    last = stats.last
    fs['full'] = sum(c for _, c in sigs.values())
    fs['dirty'] = sum(c for y, (s, c) in sigs.items() if last.get(y) != s)
    stats.last = {y: s for y, (s, _) in sigs.items()}
    stats.frames += 1
    busy = fs['cycles'] - fs.get('idle', 0)
    for key in ('full', 'dirty', 'obj', 'sprites', 'tiles', 'newbytes', 'dli', 'maxlinepx', 'chars', 'dma'):
        stats.add(key, fs[key])
    stats.add('busycycles', int(busy))
    stats.add('cycles', int(fs['cycles']))
    return pic


def rgb(c):
    import colorsys
    hue, lum = c >> 4, c & 0x0F
    y = lum / 15.0
    if not hue:
        return (int(255 * y),) * 3
    r, g, b = colorsys.hsv_to_rgb((0.12 - (hue - 1) / 15.5) % 1.0, 0.75 - 0.4 * y, 0.25 + 0.75 * y)
    return int(r * 255), int(g * 255), int(b * 255)


def png(path, shots):
    w, h = 160 * len(shots) + 4 * (len(shots) - 1), len(shots[0])
    pal = [bytes(rgb(c)) for c in range(256)]
    raw = b''.join(b'\0' + bytes(12).join(b''.join(pal[c] for c in s[y]) for s in shots) for y in range(h))

    def chunk(tag, d):
        return struct.pack('>I', len(d)) + tag + d + struct.pack('>I', zlib.crc32(tag + d))
    with open(path, 'wb') as f:
        f.write(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, 2, 0, 0, 0)) +
                chunk(b'IDAT', zlib.compress(raw)) + chunk(b'IEND', b''))


def play(job):
    global M
    outdir, nframes, path = job
    name = re.sub(r'[^A-Za-z0-9]+', '-', os.path.basename(path).split(' (')[0]).strip('-')
    res = {'game': name, 'file': os.path.basename(path)}
    try:
        M = Machine(path)
        res['flags'], res['kb'] = M.flags, len(M.rom) // 1024
        cpu.rd, cpu.wr, cpu.dmy, cpu.fb = M.rd, M.wr, lambda a, c: None, lambda a: M.rd(a)
        cpu.A = cpu.X = cpu.Y = 0
        cpu.N = cpu.V = cpu.Z = cpu.C = cpu.D = 0
        cpu.I, cpu.S, cpu.T0, cpu.HALT = 1, 0xFD, 0, False
        cpu.PC = M.rd(0xFFFC) | M.rd(0xFFFD) << 8
        stats, shots = Stats(), []
        warm = Stats()
        for f in range(nframes):
            phase = f % 120
            M.buttons = (2 if 200 < f < 212 else 0) | (1 if f > 240 and 40 <= phase < 52 else 0)
            shot = f in (nframes // 4, nframes // 2, nframes - 1)
            pic = frame(stats if f >= 240 else warm, shot)
            if shot:
                shots.append(pic)
        png(os.path.join(outdir, name + '.png'), shots)
        n = stats.frames
        res.update(avg={k: v // n for k, v in stats.sum.items()}, max=stats.max, zone_heights=stats.zoneh,
                   readmode_lines=stats.readmode, kangaroo=stats.kangaroo, write_mode_1=stats.writemode1,
                   ram_graphics=stats.ramgfx, objects=stats.objects, ctrl=M.mem[0x3C])
    except BaseException as e:                      # one broken game must not stop the others
        import traceback
        res['error'] = str(e) or traceback.format_exc()[-600:]
    with open(os.path.join(outdir, name + '.json'), 'w') as f:
        json.dump(res, f)
    return res


if __name__ == '__main__':
    out, nframes, games = sys.argv[1], int(sys.argv[2]), sys.argv[3:]
    os.makedirs(out, exist_ok=True)
    with Pool(max(1, min(len(games), (os.cpu_count() or 4) - 2))) as pool:
        for r in pool.imap_unordered(play, [(out, nframes, g) for g in games]):
            if 'error' in r:
                print('%-22s FAILED: %s' % (r['game'], r['error'].strip().splitlines()[-1]))
                continue
            print('%-22s %d KB, screenshots written' % (r['game'], r['kb']))
