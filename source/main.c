// main.c - MariaAdvance, an Atari 7800 emulator for the GBA: cartridge, controls, screen.
// The game is appended to this program: "MARIA78G", the size, a name, then the .a78 file.
#include <gba.h>
#include <string.h>
#include "maria.h"
#include "palette.h"
#include "sound.h"
#include "pokey.h"
#include "menu.h"

M6502Core cpu;
int cartBankNo, cartSgram;

static u8 swcha = 0xFF, swchb = 0x3F;
static const u8 *rom;
static u32 romSize;
static enum { PLAIN, SUPER, ACTIVISION, ABSOLUTE } board;
static int firstBank, banks;
static u8 sgram[0x4000] EW;
static u8 fastRom[0xC000] EW;                                 // the part of the game that is always there, where it reads faster
u8 riotRam[0x80] EW;                                          // $480-$4FF
static u32 timerV, timerAt, timerDiv = 1024;
static volatile u32 vbCount;
static u32 frameStart;                                        // lineClock when this frame began
#ifdef TEST
static u32 audN EW, audHash EW, audLoud EW;                   // for the test script
static u16 audAt[896] EW;                                     // the hash after each frame
extern u32 sndW, ptOn, ptExt, ptExtS, ptUnder;
#endif

extern void rdLow(void), wrLow(void), rdRam(void), wrRam(void), rdCart(void), wrSgram(void), wrCart(void), rdPokey(void), wrPokey(void);

u8 spinIo;
#define nowClock clockNow

#define FAST __attribute__((target("arm"), noinline, section(".iwram"), long_call))
FAST u32 riotRead(u32 a, u32 cycles)
{
    switch (a & 7) {
    case 0: return swcha;
    case 2: return swchb;
    case 4: spinIo = 1; return (timerV - (nowClock(cycles) - timerAt) / timerDiv) & 0xFF;
    }
    return 0;
}

void riotWrite(u32 a, u32 v, u32 cycles)
{
    static const u16 div[4] = { 1, 8, 64, 1024 };
    if ((a & 0x14) == 0x14) { timerV = v; timerAt = nowClock(cycles); timerDiv = div[a & 3]; }
}

// a loop from here to a branch back to here: does it write nothing, call nothing and only go round itself?
u32 onlyReads(const u8 *p)
{
    static const u8 size[256] = {                             // how long the harmless instructions are
        [0xA9] = 2, [0xA2] = 2, [0xA0] = 2, [0xA5] = 2, [0xA6] = 2, [0xA4] = 2, [0xB5] = 2, [0xB4] = 2, [0xAD] = 3, [0xAE] = 3,
        [0xAC] = 3, [0xBD] = 3, [0xB9] = 3, [0xBE] = 3, [0xBC] = 3, [0xB1] = 2, [0xA1] = 2, [0xC9] = 2, [0xE0] = 2, [0xC0] = 2,
        [0xC5] = 2, [0xE4] = 2, [0xC4] = 2, [0xCD] = 3, [0xEC] = 3, [0xCC] = 3, [0xDD] = 3, [0xD9] = 3, [0xD5] = 2, [0x24] = 2,
        [0x2C] = 3, [0x29] = 2, [0x25] = 2, [0x2D] = 3, [0x09] = 2, [0x05] = 2, [0x0D] = 3, [0x49] = 2, [0x45] = 2, [0x4D] = 3,
        [0xEA] = 1, [0x18] = 1, [0x38] = 1,
        [0x10] = 2, [0x30] = 2, [0x50] = 2, [0x70] = 2, [0x90] = 2, [0xB0] = 2, [0xD0] = 2, [0xF0] = 2 };
    int loads = *p == 0xA5 || *p == 0xAD || *p == 0xA9;       // starts with a fresh A: sums in it repeat too
    for (const u8 *q = p; q < p + 24; ) {
        u32 op = *q, n = size[op];
        if (!n && loads) n = (op == 0xE5 || op == 0x65 || op == 0xE9 || op == 0x69) ? 2 : (op == 0xED || op == 0x6D) ? 3 : 0;
        if (!n) return 0;
        q += n;
        if ((op & 0x1F) == 0x10 && q + (s8)q[-1] == p) return 1;
    }
    return 0;
}

// a sound register write: kept with its place in the frame (four audio steps a line) for soundFrame
FAST void tiaWrite(u32 reg, u32 v, u32 cycles)
{
    s32 at = nowClock(cycles) - frameStart;
    u32 step = at > 0 ? (u32)at * 578 >> 14 : 0;
    if (soundEvN < SOUND_EV_MAX) soundEv[soundEvN++] = step << 12 | reg << 8 | (v & 0xFF);
#ifdef TEST
    audN++;
    audHash = (audHash ^ (reg << 8 | (v & 0xFF))) * 16777619u;
#endif
}

// 8K pages: host is what shows at address page * 0x2000
static void place(int page, int count, const u8 *host)
{
    for (int i = 0; i < count; i++) cpu.memTbl[page + i] = (u8 *)host - page * 0x2000;
}

void cartWrite(u32 a, u32 v)
{
    if (board == ACTIVISION && a >= 0xE000) {                    // the address says which bank
        cartBankNo = a & 7;
        place(5, 2, rom + cartBankNo * 0x4000);
    } else if (board == ABSOLUTE && a == 0x8000 && (v == 1 || v == 2)) {
        cartBankNo = v - 1;
        place(2, 2, rom + cartBankNo * 0x4000);
    } else if (board == SUPER && a >= 0x8000 && a < 0xC000) {
        cartBankNo = v % banks;
        place(4, 2, rom + (firstBank + cartBankNo) * 0x4000);
    }
}

// (no text console: its library data would not fit in fast memory. pack.py explains; this is the last resort.)
static void showError(u16 color)
{
    BG_PALETTE[0] = color;
    SetMode(0);
    for (;;) VBlankIntrWait();
}

static int cartInit(const u8 *file, u32 fileSize)
{
    u32 flags = (file[53] << 8) | file[54];
    if (flags & (0x0020 | 0x0800 | 0x1000 | 0x2000 | 0x4000)) return 0;      // banked RAM, YM2151, Souper, banksets, halt RAM: not done
    rom = file + 128;
    romSize = fileSize - 128;
    if (file[57] & 1) tvLines = 313;
    board = (flags & 0x0100) && romSize == 0x20000 ? ACTIVISION : (flags & 0x0200) && romSize == 0x10000 ? ABSOLUTE
        : (flags & 0x0002) || romSize > 0xC000 ? SUPER : PLAIN;
    for (int i = 0; i < 8; i++) { cpu.readTbl[i] = (void *)rdCart; cpu.writeTbl[i] = (void *)wrCart; }
    cpu.readTbl[0] = (void *)rdLow;  cpu.writeTbl[0] = (void *)wrLow;
    cpu.readTbl[1] = (void *)rdRam;  cpu.writeTbl[1] = (void *)wrRam;
    cpu.memTbl[0] = ram - 0x1800;
    cpu.memTbl[1] = ram + 0x800 - 0x2000;
    for (int p = 2; p < 8; p++) place(p, 1, rom);             // harmless default for unused space
    if (board == ACTIVISION) {                                  // 8K halves, partly the wrong way round
        place(2, 1, rom + 0x1A000); place(3, 1, rom + 0x18000); place(4, 1, rom + 0x1E000);
        place(5, 2, rom);
        memcpy(fastRom, rom + 0x1C000, 0x2000);
        place(7, 1, fastRom);
    } else if (board == ABSOLUTE) {
        place(2, 2, rom);
        memcpy(fastRom, rom + 0x8000, 0x8000);
        place(4, 4, fastRom);
    } else if (board == SUPER) {
        firstBank = (flags & 0x0008) ? 1 : 0;
        banks = romSize / 0x4000 - firstBank;
        memcpy(fastRom, rom + (firstBank + banks - 1) * 0x4000, 0x4000);
        place(6, 2, fastRom);
        place(4, 2, rom + firstBank * 0x4000);
        if (flags & 0x0008) place(2, 2, rom);
        else if ((flags & 0x0010) || (banks >= 8 && !(flags & 0x0004))) place(2, 2, rom + 6 * 0x4000);
    } else {
        memcpy(fastRom + 0xC000 - romSize, rom, romSize);
        const u8 *at0 = fastRom + 0xC000 - 0x10000;           // the cartridge ends at $FFFF
        for (int p = 2; p < 8; p++)
            if (p * 0x2000 >= 0x10000 - (int)romSize) cpu.memTbl[p] = (u8 *)at0;
    }
    if (flags & 0x0084) {
        cartSgram = 1;
        place(2, 2, sgram);
        cpu.writeTbl[2] = cpu.writeTbl[3] = (void *)wrSgram;
    }
    if (flags & 0x0041) pokeyOn = 1;
    if ((flags & 0x0001) && !(flags & 0x000C)) {              // the chip at $4000
        cpu.readTbl[2] = (void *)rdPokey;
        cpu.writeTbl[2] = (void *)wrPokey;
    }
    return 1;
}

static void setRows(int squeeze)
{
    int last = -1, top = tvLines == 313 ? 25 : 0;               // European pictures are 50 lines taller
    for (int i = 0; i < TVMAX; i++) {
        int r = -1, y = i - top;
        if (squeeze) { if (y >= 17 && y < 233) r = (y - 17) * 160 / 216; }
        else if (y >= 45 && y < 205) r = y - 45;
        rowOf[i] = (r >= 0 && r != last) ? r : -1;
        if (r >= 0) last = r;
    }
    memset(rowSig, 0xFF, sizeof rowSig);
}

static void controls(u32 keys)
{
    u8 d = 0xFF, b = 0x3F;
    if (keys & KEY_RIGHT) d &= ~0x80;
    if (keys & KEY_LEFT)  d &= ~0x40;
    if (keys & KEY_DOWN)  d &= ~0x20;
    if (keys & KEY_UP)    d &= ~0x10;
    if (keys & KEY_START)  b &= ~0x01;                        // console Reset
    if (keys & KEY_SELECT) b &= ~0x02;                        // console Select
    if (keys & KEY_L)      b &= ~0x08;                        // console Pause
    swcha = d;
    swchb = b;
    mregs[0x08] = (keys & KEY_B) ? 0x80 : 0;                  // two-button fire, active high
    mregs[0x09] = (keys & KEY_A) ? 0x80 : 0;
    mregs[0x0C] = (keys & (KEY_A | KEY_B)) ? 0 : 0x80;        // one-button fire, active low
    mregs[0x0D] = 0x80;
}

static void onVBlankPlain(void) { vbCount++; }              // while the list shows

static void onVBlank(void)
{
    REG_DMA0CNT = 0;
    for (int i = 0; i < 16; i++) ((u32 *)BG_PALETTE)[i] = ((u32 *)palTab[0])[i];
    REG_DMA0SAD = (u32)palTab[1];
    REG_DMA0DAD = (u32)BG_PALETTE;
    REG_DMA2CNT = 0;
    REG_BG2PA = rowWide[0];
    REG_DMA2SAD = (u32)(rowWide + 1);
    REG_DMA2DAD = 0x04000020;                                 // BG2PA: rows of 160 and of 240 pixels
    REG_DMA2CNT = 1 | DMA_DST_FIXED | DMA16 | DMA_HBLANK | DMA_REPEAT | DMA_ENABLE;
    REG_DMA0CNT = 32 | DMA_DST_RELOAD | DMA16 | DMA_HBLANK | DMA_REPEAT | DMA_ENABLE;
    vbCount++;
}

// what has to survive the restart that leads back to the list. The start-up code clears both RAMs, so
// it sits at the very end of video memory, which nothing clears and nothing else uses.
#define KEPT ((volatile u32 *)0x06017FF0)                     // mark, game, picture squeezed or not
#define KEPT_MARK 0x554E454D

// back to the list: restart the GBA's parts and this program, which is the cleanest way to stop a game
static void backToList(int sel, int squeeze)
{
    REG_IME = 0;
    KEPT[1] = sel; KEPT[2] = squeeze; KEPT[0] = KEPT_MARK;
    *(volatile u8 *)0x03007FFA = 0;                           // restart from the cartridge
    __asm__ volatile("mov r0, #0xE0\n\tswi 0x01\n\tswi 0x00" ::: "r0", "r1", "r2", "r3", "memory");
}

#ifdef MENUTEST
// test build for the list: pick game number MENUTEST, run it, go back with L + R, save what the list shows
#define LOG ((volatile u32 *)0x06017FC0)                      // [0] mark, [1] game run, [2] dots lit, [3] frames
u32 menuTestKeys(int count, int sel)
{
    static u32 n EW, down EW;
    n++;
    if (LOG[0] != KEPT_MARK) {                                 // first time: down to the game, then A
        if (n < 10 || (n & 1)) return 0;
        if (down < MENUTEST) { down++; return KEY_DOWN; }
        return KEY_A;
    }
    if (n < 20) return 0;                                      // second time: save the list's picture
    volatile u8 *s = (volatile u8 *)0x0E000000;
    const u8 *v = (const u8 *)0x06000000;
    for (int i = 0; i < 9600; i++) {
        u32 a = *(const u16 *)(v + i * 4), b = *(const u16 *)(v + i * 4 + 2);
        s[0x100 + i] = (a & 3) | (a >> 8 & 3) << 2 | (b & 3) << 4 | (b >> 8 & 3) << 6;
    }
    u32 out[5] = { 0x5438374D, count, sel, LOG[1], LOG[2] };
    for (int i = 4; i < 20; i++) s[i] = ((const u8 *)out)[i];
    s[20] = LOG[3]; s[21] = LOG[3] >> 8;
    for (int i = 0; i < 4; i++) s[i] = ((const u8 *)out)[i];
    LOG[0] = 0;
    for (;;) VBlankIntrWait();
}
#endif

#ifdef TEST
static u32 clock32(void)
{
    u32 h = *(volatile u16 *)0x0400010C, l = *(volatile u16 *)0x04000108, h2 = *(volatile u16 *)0x0400010C;
    if (h != h2) l = *(volatile u16 *)0x04000108;
    return l | (h2 << 16);
}
#endif

#ifdef SAMPLE
// where the GBA's time goes: the interrupted address, looked at about every 997 cycles from frame 240 on
static u16 samples[4098] EW;
static void onSample(void)
{
    u32 a = *(volatile u32 *)0x03007F9C - 4;
    if (a >> 24 == 3) samples[(a & 0x7FFF) >> 4]++;
    else if (a >> 24 == 8 && (a & 0xFFFFFF) < 0x8000) samples[2050 + ((a & 0x7FFF) >> 4)]++;
    else samples[a >> 24 == 6 ? 2048 : 2049]++;
}
#endif

int main(void)
{
    *(volatile u16 *)0x04000204 = 0x4317;                     // faster cartridge reads
    irqInit();
    irqEnable(IRQ_VBLANK);

    irqSet(IRQ_VBLANK, onVBlankPlain);
    int count = gamesFind();
    if (!count) showError(RGB5(31, 0, 0));
    int sel = 0, squeeze = 1;
    if (KEPT[0] == KEPT_MARK) { sel = KEPT[1]; squeeze = KEPT[2] & 1; KEPT[0] = 0; }
    if (count > 1) sel = menuRun(count, sel);                  // one game starts at once
    if (sel < 0 || sel >= count) sel = 0;
    const u8 *g = gameHeader(sel), *file = g + GAME_HEADER;
    u32 size = *(const u32 *)(g + 8);
    if (!cartInit(file, size)) showError(RGB5(31, 31, 0));

    for (int i = 0; i < 256; i++) gbaColor[i] = tvLines == 313 ? palColor[i] : ntscColor[i];
    mariaReset();
    memset(sgram, 0, sizeof sgram);
    m6502Init(&cpu);
    m6502Reset(&cpu);
    cpu.zeroPage = (u32)(ram + 0x800);
    memset((void *)0x06000000, 0, 240 * 160);
    for (int i = 0; i < 160; i++) memset(palTab[i], 0, 64);
    for (int i = 0; i < 161; i++) rowWide[i] = 171;
    setRows(squeeze);
    controls(0);

    REG_BG2PA = 171; REG_BG2PB = 0; REG_BG2PC = 0; REG_BG2PD = 256;
    REG_BG2X = 0; REG_BG2Y = 0;
    irqSet(IRQ_VBLANK, onVBlank);
    SetMode(MODE_4 | BG2_ON);
    soundInit();
    if (pokeyOn) pokeyInit();

#ifdef TEST
    static const char tag[] __attribute__((used)) = "SRAM_V113";   // tells emulators: 32K save memory
    (void)tag;
    static u32 sum EW, timed EW, worst EW, hist[4] EW, vbFrom EW, drawn EW;
    *(volatile u16 *)0x04000108 = 0; *(volatile u16 *)0x0400010C = 0;
    *(volatile u16 *)0x0400010E = 0x84;                        // timer 3 counts timer 2 overflows
    *(volatile u16 *)0x0400010A = 0x80;                        // timer 2 counts every CPU cycle
#endif
    // the same loop in the test build: it only takes its buttons from the frame number
    u32 before = 0, f = 0, both = 0, rAlone = 0;
    int draw = 1;
    for (;; f++) {
#ifdef TEST
        if (f == TEST) break;
#ifdef SAMPLE
        if (f == 240) {
            irqSet(IRQ_TIMER2, onSample);
            irqEnable(IRQ_TIMER2);
            *(volatile u16 *)0x0400010A = 0;
            *(volatile u16 *)0x04000108 = 65536 - 997;
            *(volatile u16 *)0x0400010A = 0xC0;
        }
#endif
        if (f == 240) { vbFrom = vbCount; ptOn = 1; prof[0] = prof[1] = prof[2] = cacheHits = cacheMisses = 0; }
        int phase = f % 120;
        u32 keys = 0;
        if (f > 200 && f < 212) keys |= KEY_START;
        if (f > 240 && phase >= 40 && phase < 52) keys |= KEY_A | KEY_B;
#else
        u32 keys = ~REG_KEYINPUT & 0x3FF;
#endif
#ifdef MENUTEST
        keys = f >= 120 ? KEY_L | KEY_R : 0;
#endif
        if ((keys & ~before) & KEY_R) rAlone = 1;             // R switches the picture when it is let go,
        if (keys & KEY_L) rAlone = 0;                         // unless it was part of L + R
        if (rAlone && !(keys & KEY_R)) { rAlone = 0; squeeze = !squeeze; setRows(squeeze); }
        if (count > 1 && (keys & (KEY_L | KEY_R)) == (KEY_L | KEY_R)) {
            if (++both >= 20) {                                 // held for a third of a second
#ifdef MENUTEST
                u32 lit = 0;
                for (int i = 0; i < 240 * 160 / 2; i++) lit += ((const u16 *)0x06000000)[i] != 0;
                LOG[1] = sel; LOG[2] = lit; LOG[3] = f; LOG[0] = KEPT_MARK;
#endif
                backToList(sel, squeeze);
            }
        } else both = 0;
        before = keys;
        controls(keys);
#ifdef TEST
        if (f == TEST - 1) draw = testLast = 1;                           // the picture that gets compared
        u32 t0 = clock32();
#endif
        frameStart = lineClock;
        soundMark();
        mariaFrame(draw);
        soundFrame(tvLines);
        if (pokeyOn) pokeyUpdate();
#ifdef TEST
        if (f < 896) audAt[f] = audHash;
        u32 took = clock32() - t0;
        if (f >= 240) {
            sum += took >> 4; timed++; drawn += draw;
            if (took > worst) worst = took;
            hist[took < 280896 ? 0 : took < 561792 ? 1 : took < 842688 ? 2 : 3]++;
        }
        if (!(f & 7)) {                                        // is there anything to hear?
            const u8 *ring = (const u8 *)0x06016000;
            for (u32 i = 1; i <= 526; i++) audLoud += ring[(sndW - i) & 4095] != 0;
        }
#endif
        draw = soundPace(draw);                                // waits, or says to skip a picture
    }
#ifdef TEST
    volatile u8 *s = (volatile u8 *)0x0E000000;
    u32 vbs = vbCount - vbFrom;
    u32 head[8] = { 0x5438374D, (sum / (timed ? timed : 1)) << 4, worst, hist[0], hist[1], hist[2], hist[3], timed };
    const u8 *h = (const u8 *)head;
    const u8 *v = (const u8 *)0x06000000;
    for (int y = 0; y < 160; y++)
        for (int x = 0; x < 160; x++) {
            u32 w = *(const u16 *)(v + y * 240 + (x & ~1) + (rowWide[y] == 256 ? 40 : 0));      // of 240 pixels, the middle
            s[0x100 + y * 160 + x] = (x & 1) ? w >> 8 : w;
        }
    for (int i = 0; i < 160 * 32; i++) s[0x6500 + i] = ((u8 *)pal8)[i];
    for (int i = 4; i < 32; i++) s[i] = h[i];
    for (int i = 0; i < 4; i++) { s[64 + i] = vbs >> (8 * i); s[68 + i] = drawn >> (8 * i); }
    for (int i = 0; i < 12; i++) s[32 + i] = ((const u8 *)prof)[i];
    u32 aud[6] = { audN, audHash, audLoud, ptUnder, ptExt, ptExtS };
    for (int i = 0; i < 24; i++) s[72 + i] = ((const u8 *)aud)[i];
    u32 pk[2] = { pokeyWrites, pokeyHeard };
    for (int i = 0; i < 8; i++) s[96 + i] = ((const u8 *)pk)[i];
    for (int i = 0; i < 20; i++) {
        u32 b = 0;
        for (int j = 0; j < 8; j++) b |= (rowWide[i * 8 + j] == 256) << j;
        s[120 + i] = b;
    }
    u32 ca[2] = { cacheHits, cacheMisses };
    for (int i = 0; i < 8; i++) s[104 + i] = ((const u8 *)ca)[i];
    for (int i = 0; i < 896 * 2; i++) s[0x7900 + i] = ((const u8 *)audAt)[i];
#ifdef SAMPLE
    REG_IME = 0;
    for (int i = 0; i < 4098 * 2; i++) s[0x100 + i] = ((const u8 *)samples)[i];
#endif
    for (int i = 0; i < 4; i++) s[i] = h[i];
    for (;;) VBlankIntrWait();
#endif
}
