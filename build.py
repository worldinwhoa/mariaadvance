#!/usr/bin/env python3
"""Builds MariaAdvance: build/player.gba, the emulator without a game. Add a game with pack.py.

python build.py [--test N]   N = a test build that runs N frames and saves the picture and timings."""
import colorsys, os, re, subprocess, sys

HERE = os.path.dirname(os.path.abspath(__file__))
DKP = os.environ.get("DEVKITPRO", "/opt/devkitpro")
if os.name == "nt" and DKP.startswith("/opt/"):
    DKP = "C:/devkitPro"
ARM = os.environ.get("DEVKITARM", "")
if not os.path.isdir(ARM):
    ARM = os.path.join(DKP, "devkitARM")
EXE = ".exe" if os.name == "nt" else ""
ARCH = ["-mcpu=arm7tdmi", "-mtune=arm7tdmi", "-mthumb-interwork"]
ASM = ["-x", "assembler-with-cpp"]


def ntsc(c):
    hue, lum = c >> 4, c & 15
    y = lum / 15.0
    if not hue:
        return (y, y, y)
    return colorsys.hsv_to_rgb((0.12 - (hue - 1) / 15.5) % 1.0, 0.75 - 0.4 * y, 0.25 + 0.75 * y)


def main():
    test = int(sys.argv[2]) if len(sys.argv) > 2 and sys.argv[1] == "--test" else 0
    out = "build/test" if test else "build/player"
    objdir = "build/obj-test/" if test else "build/obj/"
    os.makedirs(os.path.join(HERE, objdir), exist_ok=True)
    cols = []
    for c in range(256):
        r, g, b = (int(v * 31.99) for v in ntsc(c))
        cols.append("0x%04X" % (r | g << 5 | b << 10))
    with open(os.path.join(HERE, "build", "palette.h"), "w") as f:
        f.write("static const u16 ntscColor[256] = {%s};\n" % ",".join(cols))
    defs = ["-DGBA", "-DCPU_7800", "-Iarm6502", "-Isource", "-Ibuild", "-I" + os.path.join(DKP, "libgba", "include")]
    if test:
        defs += ["-DTEST=%d" % test, "-DPACETEST"]
        if os.environ.get("MENUTEST"):
            defs.append("-DMENUTEST=" + os.environ["MENUTEST"])
    parts = [("source/main.c", "main.o", ["-mthumb", "-O2", "-mlong-calls"]),
             ("source/sound.c", "sound.o", ["-mthumb", "-O2", "-mlong-calls", "-fno-tree-loop-distribute-patterns",
                                             "-fno-jump-tables"]),
             ("source/pokey.c", "pokey.o", ["-mthumb", "-O2", "-mlong-calls"]),
             ("source/menu.c", "menu.o", ["-mthumb", "-O2", "-mlong-calls"]),
             ("source/maria.iwram.c", "maria.iwram.o", ["-marm", "-O3", "-fomit-frame-pointer", "-mlong-calls",
                                                        "-fno-tree-loop-distribute-patterns"]),
             ("source/glue.s", "glue.o", ASM),
             ("arm6502/M6502.s", "M6502.o", ASM)]

    def run(tool, *args):
        p = subprocess.run([os.path.join(ARM, "bin", "arm-none-eabi-" + tool + EXE), *args], cwd=HERE,
                           stdout=subprocess.PIPE, stderr=subprocess.PIPE, universal_newlines=True)
        if p.returncode:
            sys.exit(p.stderr[-4000:])
        if "warning" in p.stderr:
            print(p.stderr[-1500:])
        return p.stdout

    for src, obj, flags in parts:
        run("gcc", *ARCH, *defs, *flags, "-c", src, "-o", objdir + obj)
    run("gcc", *ARCH, "-specs=gba.specs", *[objdir + p[1] for p in parts], "-L" + os.path.join(DKP, "libgba", "lib"),
        "-lgba", "-Wl,-Map," + out + ".map", "-o", out + ".elf")
    size = int(re.search(r"^vramcode\s+(\d+)", run("size", "-A", out + ".elf"), re.M).group(1))
    if size > 8192:
        sys.exit("The sound generator is too big for its place in video memory: %d bytes" % size)
    code = run("objdump", "-d", "-j", "vramcode", out + ".elf")
    if [x for x in code.splitlines() if re.search(r"\sbl\s", x) and "genBlock+" not in x]:
        sys.exit("The sound generator calls code outside video memory")
    run("objcopy", "-O", "binary", out + ".elf", out + ".gba")
    subprocess.run([os.path.join(DKP, "tools", "bin", "gbafix" + EXE), out + ".gba", "-tMARIAADV", "-cMARA", "-m00"],
                   cwd=HERE, check=True, stdout=subprocess.DEVNULL)
    sizes = run("size", "-A", out + ".elf")
    print("Built %s.gba, %d bytes; %s" % (out, os.path.getsize(os.path.join(HERE, out + ".gba")),
          "  ".join(" ".join(l.split()[:2]) for l in sizes.splitlines()
                    if l.startswith((".iwram", ".bss", ".sbss", ".ewram")))))


if __name__ == "__main__":
    main()
