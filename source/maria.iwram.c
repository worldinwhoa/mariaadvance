// maria.c - the MARIA graphics chip, and the frame loop that shares each line between it and the 6502.
// The picture is drawn into one GBA mode 4 page; a row is drawn again only when what it shows changed.
// Pixels are palette codes (0 = background, palette*4 + 1..3), so colour changes cost no redraw.
#include <string.h>
#include "maria.h"

u8 ram[0x1000] __attribute__((aligned(256)));
u8 mregs[0x40];
u8 mstat, palDirty;
u32 lastPoll;
u32 lineClock;
u32 spinState[3];                // glue.s spinCheck: place, registers, flags
u8 ramDirty[16];                 // set by the 6502's writes, one per 256 bytes of $1800-$27FF
static u16 ramVer[16];           // counts the changes of each of those pages
u32 rowSig[160];
s16 rowOf[263] EW;
u16 palTab[160][32] EW;
u16 gbaColor[256] EW;
#ifdef TEST
u8 pal8[160][32] EW;
static u8 curPal8[32];
u32 prof[3] EW;
static inline u32 clk(void)
{
    u32 h = *(volatile u16 *)0x0400010C, l = *(volatile u16 *)0x04000108, h2 = *(volatile u16 *)0x0400010C;
    if (h != h2) l = *(volatile u16 *)0x04000108;
    return l | (h2 << 16);
}
#ifdef PROFILE
#define TIMED(i, what) do { u32 t_ = clk(); what; prof[i] += (clk() - t_) >> 4; } while (0)
#else
#define TIMED(i, what) do { (void)clk; what; } while (0)
#endif
#else
#define TIMED(i, what) do { what; } while (0)
#endif

static u32 pix4[256], mask4[256];
static u32 line32[128];                  // 128 spare + 256 positions + 128 spare, in bytes
#define LINE ((u8 *)line32 + 128)

static u16 curPal[32] __attribute__((aligned(4)));
static u32 palVer, rowPalVer[160];

typedef struct { u8 lo, hi, pal, width, x, ind, wm, pad; } Obj;
static Obj objs[48] EW;
static int nObj, zoneDma, offset, zoneByte;
static u32 zoneSig, dll;
static int dlAddr;

static inline const u8 *mem(u32 a)
{
    if (a >= 0x4000) return cpu.memTbl[a >> 13] + a;
    if (a >= 0x1800) return ram + ((a - 0x1800) & 0xFFF);
    return ram + 0x800 + (a & 0x7FF);
}

void mariaReset(void)
{
    for (int b = 0; b < 256; b++) {
        u32 p = 0, m = 0;
        for (int i = 0; i < 4; i++) {
            u32 c = (b >> (6 - 2 * i)) & 3;
            if (c) { p |= c << (8 * i); m |= 0xFFu << (8 * i); }
        }
        pix4[b] = p; mask4[b] = m;
    }
    memset(mregs, 0, sizeof mregs);
    memset(rowSig, 0xFF, sizeof rowSig);
    memset(rowPalVer, 0xFF, sizeof rowPalVer);
    palVer = 0; palDirty = 1; offset = -1;
}

static void buildPalette(void)
{
    u8 c8[32];
    palDirty = 0;
    for (int i = 0; i < 32; i++) c8[i] = mregs[0x20 + ((i & 3) ? i : 0)];
    for (int i = 0; i < 32; i++) curPal[i] = gbaColor[c8[i]];
#ifdef TEST
    memcpy(curPal8, c8, 32);
#endif
    palVer++;
}

static inline u32 pageVersion(u32 page)
{
    u32 i = (page - 0x18) & 15;
    if (ramDirty[i]) { ramDirty[i] = 0; ramVer[i]++; }
    return ramVer[i];
}

// the display list of the zone that starts here: its objects, its DMA time and a fingerprint of it
static void readZone(int addr, int height, int holey, int draw)
{
    u32 h = 0x811C9DC5 ^ (mregs[0x34] << 16) ^ (mregs[0x3C] << 8) ^ (height << 4) ^ holey ^ (cartBankNo << 24);
    int cw = (mregs[0x3C] & 0x10) ? 2 : 1;
    int dma = 16;
    nObj = 0;
    for (int n = 0; n < 48; n++) {
        const u8 *d = mem(addr);
        u32 b1 = d[1];
        if (!(b1 & 0x5F)) break;
        Obj o;
        u32 pw;
        o.lo = d[0]; o.pad = 0;
        if (b1 & 0x1F) {
            pw = b1; o.hi = d[2]; o.x = d[3]; o.ind = 0; o.wm = 0; addr += 4; dma += 8;
        } else {
            o.wm = b1 >> 7; o.ind = (b1 >> 5) & 1; o.hi = d[2]; pw = d[3]; o.x = d[4]; addr += 5; dma += 10;
        }
        o.pal = pw >> 5;
        o.width = 32 - (pw & 0x1F);
        int bytes = o.width * (o.ind ? cw : 1);
        dma += bytes * 3 + (o.ind ? o.width * 3 : 0);
        if (o.x >= 160 && o.x + bytes * 4 <= 256) continue;        // entirely off screen
        objs[nObj++] = o;
        if (!draw) continue;
        h = (h ^ (o.lo | (o.hi << 8) | (pw << 16) | (o.x << 24))) * 0x01000193;
        u32 a = o.lo | (o.hi << 8);
        if (o.ind) {
            h = (h ^ (o.wm + 2)) * 0x01000193;
            const u8 *c = mem(a);
            for (int i = 0; i < o.width; i++) h = (h ^ c[i]) * 0x01000193;
            if (mregs[0x34] < 0x40) {                              // characters drawn from RAM
                for (int y = 0; y < height; y++) h = (h ^ pageVersion(mregs[0x34] + y)) * 0x01000193;
            }
        } else if (a < 0x4000) {                                   // picture kept in RAM
            for (int y = 0; y < height; y++) h = (h ^ pageVersion((a >> 8) + y)) * 0x01000193;
        } else if (cartSgram && a < 0x8000) {                      // picture kept in the cartridge's RAM
            for (int y = 0; y < height; y++) {
                const u8 *g = mem(a + (y << 8));
                for (int i = 0; i < o.width; i++) h = (h ^ g[i]) * 0x01000193;
            }
        }
    }
    zoneDma = dma > 440 ? 110 : dma >> 2;
    zoneSig = h;
}

static inline int holed(u32 a, int holey)
{
    return ((holey & 2) && (a & 0x9000) == 0x9000) || ((holey & 1) && (a & 0x8800) == 0x8800);
}

// bytes of one object, four pixels each; x is the position in LINE
static inline void drawRun(const u8 *src, int count, int x, u32 palw)
{
    u32 *w = (u32 *)(LINE + (x & ~3));
    u32 sh = (x & 3) * 8;
    if (!sh) {
        for (; count > 0; count--, w++) {
            u32 b = *src++;
            if (b) { u32 m = mask4[b]; *w = (*w & ~m) | pix4[b] | (palw & m); }
        }
    } else {
        u32 acc = 0, am = 0;
        for (; count > 0; count--, w++) {
            u32 b = *src++, m = mask4[b], p = pix4[b] | (palw & m);
            u32 cm = am | (m << sh);
            if (cm) *w = (*w & ~cm) | acc | (p << sh);
            acc = p >> (32 - sh); am = m >> (32 - sh);
        }
        if (am) *w = (*w & ~am) | acc;
    }
}

// a row of characters: they sit side by side, so the half-filled word carries from one to the next
static inline void drawChars(const u8 *c, int count, int x, u32 palw, u32 cb, int cw, int holey)
{
    u32 *w = (u32 *)(LINE + (x & ~3));
    u32 sh = (x & 3) * 8, acc = 0, am = 0;
    for (; count > 0; count--) {
        u32 ga = (cb << 8) | *c++;
        const u8 *src = mem(ga);
        int hole = holey && holed(ga, holey);
        for (int j = 0; j < cw; j++, w++) {
            u32 b = hole ? 0 : src[j], m = mask4[b], p = pix4[b] | (palw & m);
            if (sh) {
                u32 cm = am | (m << sh);
                if (cm) *w = (*w & ~cm) | acc | (p << sh);
                acc = p >> (32 - sh); am = m >> (32 - sh);
            } else if (m) *w = (*w & ~m) | p;
        }
    }
    if (am) *w = (*w & ~am) | acc;
}

// the 160B kind: two pixels per byte, each with its own palette bits
static void drawWide(const u8 *src, int count, int x, int pal)
{
    u8 *d = LINE + x;
    for (; count > 0; count--, d += 2) {
        u32 b = *src++;
        if (b >> 6) d[0] = (((pal & 4) | ((b >> 2) & 3)) << 2) | (b >> 6);
        if ((b >> 4) & 3) d[1] = (((pal & 4) | (b & 3)) << 2) | ((b >> 4) & 3);
    }
}

static void putRow(int row, const u32 *v)
{
    u32 *d = (u32 *)(0x06000000 + row * 240);
    for (int i = 0; i < 40; i++) d[i] = v ? v[i] : 0;
}

static void drawRow(int row, int off, int holey)
{
    u32 *v = (u32 *)LINE;
    for (int i = 0; i < 40; i++) v[i] = 0;
    int cw = (mregs[0x3C] & 0x10) ? 2 : 1;
    u32 cb = (mregs[0x34] + off) & 0xFF;
    const Obj *o = objs;
    for (int n = nObj; n > 0; n--, o++) {
        int bytes = o->width * (o->ind ? cw : 1);
        int px = o->wm ? bytes * 2 : bytes * 4;
        int x = o->x;
        if (x + bytes * 4 > 256) x -= 256;
        if (x >= 160 || x + px <= 0) continue;
        u32 palw = (o->pal << 2) * 0x01010101u;
        u32 a = o->lo | (o->hi << 8);
        if (!o->ind) {
            a = (a + (off << 8)) & 0xFFFF;
            if (holed(a, holey)) continue;
            if (o->wm) drawWide(mem(a), o->width, x, o->pal);
            else drawRun(mem(a), o->width, x, palw);
        } else if (!o->wm) {
            drawChars(mem(a), o->width, x, palw, cb, cw, holey);
        } else {
            const u8 *c = mem(a);
            for (int i = 0; i < o->width; i++, x += cw * 2) {
                u32 ga = (cb << 8) | c[i];
                if (!holed(ga, holey)) drawWide(mem(ga), cw, x, o->pal);
            }
        }
    }
    putRow(row, v);
}

void mariaFrame(int draw)
{
    static int extra;
    for (int line = 0; line < 263; line++) {
        int dma = 0;
        int y = line - 16;
        int row = (y >= 0 && line < 258) ? rowOf[y] : -1;
        mstat = (line >= 16 && line < 258) ? 0 : 0x80;
        int dmaOn = (mregs[0x3C] & 0x60) == 0x40;
        int drawn = 0;
        if (line == 16) {
            offset = -1;
            dll = (mregs[0x2C] << 8) | mregs[0x30];
        }
        if (line >= 16 && line < 258 && dmaOn) {
            int start = 0;
            if (offset < 0) {
                const u8 *e = mem(dll);
                zoneByte = e[0];
                dlAddr = (e[1] << 8) | e[2];
                offset = zoneByte & 0x0F;
                dll = (dll + 3) & 0xFFFF;
                if (zoneByte & 0x80) cpu.irqPending |= 0x08;       // DLI: an NMI
                start = 1;
            }
            if (start || line == 16) TIMED(1, readZone(dlAddr, (zoneByte & 0x0F) + 1, (zoneByte >> 5) & 3, draw));
            dma = zoneDma;
            if (draw && row >= 0) {
                u32 sig = (zoneSig ^ ((u32)offset << 27) ^ offset) | 1;
                if (rowSig[row] != sig) { TIMED(2, drawRow(row, offset, (zoneByte >> 5) & 3)); rowSig[row] = sig; }
                drawn = 1;
            }
            offset--;
        }
        if (row >= 0) {
            if (draw && !drawn && rowSig[row] != 0) { putRow(row, 0); rowSig[row] = 0; }
            if (palDirty) buildPalette();
            if (rowPalVer[row] != palVer) {
                u32 *d = (u32 *)palTab[row], *s = (u32 *)curPal;
                for (int i = 0; i < 16; i++) d[i] = s[i];
#ifdef TEST
                memcpy(pal8[row], curPal8, 32);
#endif
                rowPalVer[row] = palVer;
            }
        }
        // the 6502 gets what MARIA leaves of the line (113.5 cycles)
        extra ^= 1;
        int budget = 113 + extra - dma;
        lineClock += 113 + extra;
        if (budget > 0) TIMED(0, m6502RunXCyclesC(budget, &cpu));
    }
}
