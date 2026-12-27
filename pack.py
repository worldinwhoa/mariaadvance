#!/usr/bin/env python3
"""Makes one GBA file from the emulator and your 7800 games.

  python pack.py game.a78                  -> game.gba, starts at once
  python pack.py -o games.gba folder/      -> games.gba with a list to pick from
  python pack.py -o games.gba a.a78 b.a78

Games need the usual 128-byte .a78 header. Hold L + R in a game to get back to the list."""
import os, re, sys

HERE = os.path.dirname(os.path.abspath(__file__))
UNSUPPORTED = 0x0020 | 0x0800 | 0x1000 | 0x2000 | 0x4000
WRONG = {0x0502: 0x0006, 0x0300: 0x0200}    # cartridge types some old files have in their header, and what is meant
ROOM = 32 * 1024 * 1024                     # the most a GBA cartridge holds


def read(path):
    """the file's bytes, or why it cannot be used"""
    with open(path, "rb") as f:
        rom = f.read()
    if len(rom) < 128 or rom[1:10] != b"ATARI7800":
        return None, "not an .a78 file with a header"
    kind = int.from_bytes(rom[53:55], "big")
    if kind in WRONG:
        rom = rom[:53] + WRONG[kind].to_bytes(2, "big") + rom[55:]
        if kind == 0x0502:                      # Impossible Mission: says European, but draws 243 lines
            rom = rom[:57] + bytes([rom[57] & 0xFE]) + rom[58:]
    elif kind & UNSUPPORTED:
        return None, "this cartridge type is not supported yet"
    return rom, None


def names(paths):
    """file names without the (year) (maker) tags; the tags stay where two games would look the same"""
    stems = [os.path.splitext(os.path.basename(p))[0] for p in paths]
    short = [re.sub(r"\s*[\(\[].*$", "", s) or s for s in stems]
    lower = [x.lower() for x in short]
    return [s if lower.count(n.lower()) > 1 else n for s, n in zip(stems, short)]


def build(games, out, player=None):
    """games: a list of (name, the .a78 file's bytes)"""
    with open(player or os.path.join(HERE, "build", "player.gba"), "rb") as f:
        data = bytearray(f.read())
    for name, rom in games:
        data += b"\xff" * (-len(data) % 256)
        data += b"MARIA78G" + len(rom).to_bytes(4, "little") + name.encode("ascii", "replace")[:35].ljust(36, b"\0")
        data += rom
    if len(data) > ROOM:
        sys.exit("Too many games for one file: %.1f MB, and a GBA cartridge holds 32" % (len(data) / 1048576))
    with open(out, "wb") as f:
        f.write(data)


def pack(src, out, player=None):
    """one game (used by the test script)"""
    rom, why = read(src)
    if rom is None:
        sys.exit(why + ": " + os.path.basename(src))
    build([(names([src])[0], rom)], out, player)


def main():
    args, out = sys.argv[1:], None
    if "-o" in args:
        i = args.index("-o")
        if i + 1 >= len(args):
            sys.exit(__doc__)
        out = args[i + 1]
        del args[i:i + 2]
    paths = []
    for a in args:
        if os.path.isdir(a):
            paths += [os.path.join(d, n) for d, _, fs in os.walk(a) for n in fs if n.lower().endswith(".a78")]
        else:
            paths.append(a)
    if not paths:
        sys.exit(__doc__)
    good = []
    for p in paths:
        rom, why = read(p)
        if rom is None:
            print("left out, %s: %s" % (why, os.path.basename(p)))
        else:
            good.append((p, rom))
    if not good:
        sys.exit("No games to pack")
    listed = sorted(zip(names([p for p, _ in good]), [r for _, r in good]), key=lambda g: g[0].lower())
    out = out or (os.path.splitext(good[0][0])[0] + ".gba" if len(good) == 1 else "games.gba")
    if any(os.path.abspath(out) == os.path.abspath(p) for p, _ in good):
        sys.exit("A game and the new file have the same name")
    build(listed, out)
    print("Made %s with %d game%s" % (out, len(listed), "" if len(listed) == 1 else "s"))


if __name__ == "__main__":
    main()
