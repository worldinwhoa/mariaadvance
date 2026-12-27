// maria.c - the MARIA graphics chip, and the frame loop that shares each line between it and the 6502.
// The picture is drawn into one GBA mode 4 page; a row is drawn again only when what it shows changed.
// Pixels are palette codes (0 = background, palette*4 + 1..3), so colour changes cost no redraw.
#include <string.h>
#include "maria.h"

u8 ram[0x1000] __attribute__((aligned(256)));
u8 mregs[0x40] __attribute__((aligned(4)));
u8 mstat, palDirty;
u32 lineClock;
u32 spinState[5];                // glue.s spinCheck: place, registers, flags; a loop that only reads, one that does not
u8 ramDirty[16];                 // set by the 6502's writes, one per 256 bytes of $1800-$27FF
static u16 ramVer[16];           // counts the changes of each of those pages
u32 rowSig[160];
s16 rowOf[TVMAX] EW;
u16 rowWide[161] EW;             // how far apart each screen row's pixels are: 171 = 160 of them, 256 = 240
int tvLines = 263;               // 313 for European games
u16 palTab[160][32] EW;
u16 gbaColor[256] EW;
#ifdef TEST
u8 pal8[160][32] EW;
u8 testLast EW;                  // the last frame: note its colours for the test script
u32 prof[3] EW, cacheHits EW, cacheMisses EW;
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
u32 line32[140];                          // 128 spare + 160 pixels + the rest of the widest object, in bytes
#define LINE ((u8 *)line32 + 128)

// palettes seen lately, so that a game writing the same colours again every frame costs nothing
#define PALS 64
static u16 palCache[PALS][32] EW;
static u32 palKey[PALS][8] EW, palName[PALS] EW, palNames;
static const u16 *curPal;
static u32 palVer, rowPalVer[160];       // the name of the palette in use, and of each row's

// rows drawn lately, by fingerprint: a scrolled picture is mostly rows that were just somewhere else
#define ROWS 256
static u32 cacheRow[ROWS][40] EW, cacheSig[ROWS] EW;

Obj objs[48];
static u8 writeMode;             // stays as the last 5-byte header set it
int nObj;
static int zoneDma, zoneTime, offset, zoneByte;
static u32 zoneSig, dll;
static u32 zonePages;            // the RAM pages this zone's picture comes from, a bit for each from $1800 on
static u8 live[TVMAX] EW;          // zones (by first line) whose RAM the game changed while they were shown: how many more
                                 // pictures they are run line by line
static int dlAddr;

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
    memset(palName, 0, sizeof palName);
    memset(cacheSig, 0, sizeof cacheSig);
}

static void buildPalette(void)
{
    u32 k[8], h = 0;
    const u32 *r = (const u32 *)(mregs + 0x20);
    palDirty = 0;
    for (int i = 0; i < 8; i++) {                                  // the first of each four is not a colour, but for the background
        k[i] = i ? r[i] & 0xFFFFFF00 : r[0];
        h = (h ^ k[i]) * 0x9E3779B1; h ^= h >> 15;
    }
    u32 slot = h >> 26, *key = palKey[slot], diff = !palName[slot];
    for (int i = 0; i < 8; i++) diff |= key[i] ^ k[i];
    if (diff) {
        for (int i = 0; i < 8; i++) key[i] = k[i];
        for (int i = 0; i < 32; i++) palCache[slot][i] = gbaColor[mregs[0x20 + ((i & 3) ? i : 0)]];
        palName[slot] = ++palNames;
    }
    curPal = palCache[slot];
    palVer = palName[slot];
}

static inline u32 pageVersion(u32 page)
{
    u32 i = (page - 0x18) & 15;
    if (ramDirty[i]) { ramDirty[i] = 0; ramVer[i]++; }
    return ramVer[i];
}

#define MIX(v) do { h = (h ^ (v)) * 0x9E3779B1; h ^= h >> 15; } while (0)

// n bytes into the fingerprint, four at a time
static inline u32 mixBytes(u32 h, const u8 *c, int n)
{
    for (; n >= 4; n -= 4, c += 4) MIX(c[0] | c[1] << 8 | c[2] << 16 | (u32)c[3] << 24);
    if (n > 0) {
        u32 w = n;
        while (n--) w = w << 8 | *c++;
        MIX(w);
    }
    return h;
}

// the versions of the height pages from this one on (objects side by side mostly share them)
static inline u32 mixPages(u32 h, u32 page, int height)
{
    static u32 last;
    static u32 was;
    u32 at = (page - 0x18) & 15, m = ((1u << height) - 1) << at;
    zonePages |= (m | m >> 16) & 0xFFFF;
    if (page != last || nObj <= 1) {
        u32 keep = h;
        h = page;
        for (int y = 0; y < height; y++) MIX(pageVersion(page + y));
        was = h; last = page; h = keep;
    }
    MIX(was);
    return h;
}

// the display list of the zone that starts here: its objects, its DMA time and a fingerprint of it
static void readZone(int addr, int height, int holey, int draw)
{
    u32 h = 0x811C9DC5  ^ ((mregs[0x3C] & 0x10) << 8) ^ (height << 4) ^ holey ^ (cartBankNo << 24);
    int cw = (mregs[0x3C] & 0x10) ? 2 : 1;
    int dma = 16;
    nObj = 0;
    zonePages = 0;
    for (int n = 0; n < 48; n++) {
        const u8 *d = mem(addr);
        u32 b1 = d[1];
        if (!(b1 & 0x5F)) break;
        Obj o;
        u32 pw;
        o.lo = d[0]; o.pad = 0;
        if (b1 & 0x1F) {
            pw = b1; o.hi = d[2]; o.x = d[3]; o.ind = 0; o.wm = writeMode; addr += 4; dma += 8;
        } else {
            o.wm = writeMode = b1 >> 7; o.ind = (b1 >> 5) & 1; o.hi = d[2]; pw = d[3]; o.x = d[4]; addr += 5; dma += 10;
        }
        o.pal = pw >> 5;
        o.width = 32 - (pw & 0x1F);
        int bytes = o.width * (o.ind ? cw : 1);
        dma += bytes * 3 + (o.ind ? o.width * 3 : 0);
        if (o.x >= 160 && o.x + bytes * (o.wm ? 2 : 4) <= 256) continue;        // entirely off screen
        objs[nObj++] = o;
        if (!draw) continue;
        MIX(o.lo | (o.hi << 8) | (pw << 16) | ((u32)o.x << 24));
        if (o.wm) MIX(3);
        u32 a = o.lo | (o.hi << 8);
        if (o.ind) {
            MIX(2);
            h = mixBytes(h, mem(a), o.width);
            if (a < 0x4000) zonePages |= 1 << ((a >> 8) - 0x18 & 15) | 1 << ((a + o.width - 1 >> 8) - 0x18 & 15);
            if (mregs[0x34] < 0x40) h = mixPages(h, mregs[0x34], height);          // characters drawn from RAM
        } else if (a < 0x4000) {                                   // picture kept in RAM
            h = mixPages(h, a >> 8, height);
        } else if (cartSgram && a < 0x8000) {                      // picture kept in the cartridge's RAM
            for (int y = 0; y < height; y++) h = mixBytes(h, mem(a + (y << 8)), o.width);
        }
    }
    zoneTime = dma > 440 ? 110 : dma >> 2;
    zoneSig = h;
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
    if (holey && holed(cb << 8, holey)) return;                    // the row's 256 bytes are in one place: all or none
    const u8 *set = mem(cb << 8);
    if (cw == 1 && !sh) {
        for (; count > 0; count--, w++) {
            u32 b = set[*c++];
            if (b) { u32 m = mask4[b]; *w = (*w & ~m) | pix4[b] | (palw & m); }
        }
        return;
    }
    for (; count > 0; count--) {
        const u8 *src = set + *c++;
        for (int j = 0; j < cw; j++, w++) {
            u32 b = src[j], m = mask4[b], p = pix4[b] | (palw & m);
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

extern void copyRow(u32 *d, const u32 *s);                         // glue.s: 40 words
static void putRow(int row, const u32 *v)
{
    static u32 none[40] EW;
    copyRow((u32 *)(0x06000000 + row * 240), v ? v : none);
}

static void drawRow(int row, int off, int holey, u32 sig)
{
    if (mregs[0x3C] & 2) { drawSharp(row, off, holey, sig); return; }
    rowWide[row] = 171;
    u32 *v = (u32 *)LINE;
    u32 slot = sig * 0x9E3779B1 >> 24;
    if (cacheSig[slot] == sig) {
#ifdef TEST
        cacheHits++;
#endif
        putRow(row, cacheRow[slot]);
        return;
    }
#ifdef TEST
    cacheMisses++;
#endif
    int work = 0;
    for (int i = 0; i < 40; i++) v[i] = 0;
    int cw = (mregs[0x3C] & 0x10) ? 2 : 1;
    u32 cb = (mregs[0x34] + off) & 0xFF;
    const Obj *o = objs;
    for (int n = nObj; n > 0; n--, o++) {
        int bytes = o->width * (o->ind ? cw : 1);
        work += bytes + 4;
        int px = o->wm ? bytes * 2 : bytes * 4;
        int x = o->x;
        if (x >= 160) x -= 256;
        if (x + px <= 0) continue;
        u32 palw = (o->pal << 2) * 0x01010101u;
        if (mregs[0x3C] & 4) for (int i = x < 0 ? 0 : x; i < x + px && i < 160; i++) LINE[i] = 0;     // see-through pixels are not, in this mode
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
            if (holed(cb << 8, holey)) continue;
            const u8 *set = mem(cb << 8);
            for (int i = 0; i < o->width; i++, x += cw * 2) drawWide(set + c[i], cw, x, o->pal);
        }
    }
    putRow(row, v);
    if (work >= 24) {                                              // keeping it costs about as much as drawing a few objects
        cacheSig[slot] = sig;
        copyRow(cacheRow[slot], v);
    }
}

// The 6502 runs several lines in one go where nothing on the picture's side can happen in between: within a zone, or
// where nothing is shown. When it writes a colour or a MARIA register, or waits for the end of the line, the run is cut
// there (glue.s calls cutLine), and the next runs are short again for a while.
u32 lineEnd[17];                 // cycles left in this run at the end of each of its lines; the last is 0
u32 runLines;                    // how many lines this run has
static int linesCut;

u32 cutLine(u32 left)            // the run now ends with the line it is in: what is left after that line
{
    u32 i = 0;
    while (lineEnd[i] > left) i++;
    u32 after = lineEnd[i], n = runLines - 1 - i;
    if (n) {
        linesCut += n;
        lineClock -= after + n * zoneDma;
    }
    runLines = 1;
    lineEnd[0] = 0;
    return after;
}

u32 clockNow(u32 cycles)         // the time in 6502 cycles, for the timer and the sound
{
    s32 left = (s32)cycles >> 8;
    if (left <= 0) return lineClock - left;
    u32 i = 0;
    while (lineEnd[i] > (u32)left) i++;
    return lineClock - left - (runLines - 1 - i) * zoneDma;
}

void mariaFrame(int draw)
{
    static int extra;
    int most = 16, from = 0;
    int last = tvLines - 5;
    for (int line = 0; line < tvLines;) {
        int shown = line >= 16 && line < last, zone = 0, n = (line < 16 ? 16 : line < last ? last : tvLines) - line;
        u32 sig = 0;
        mstat = shown ? 0 : 0x80;
        zoneDma = 0;
        if (line == 16) {
            offset = -1;
            dll = (mregs[0x2C] << 8) | mregs[0x30];
        }
        if (shown && (mregs[0x3C] & 0x60) == 0x40) {
            zone = 1;
            if (offset < 0) {
                const u8 *e = mem(dll);
                zoneByte = e[0];
                dlAddr = (e[1] << 8) | e[2];
                offset = zoneByte & 0x0F;
                dll = (dll + 3) & 0xFFFF;
                if (zoneByte & 0x80) { cpu.irqPending |= 0x08; most = 1; }      // DLI: an NMI, which often changes the registers
                TIMED(1, readZone(dlAddr, (zoneByte & 0x0F) + 1, (zoneByte >> 5) & 3, draw));
                from = line;
            }
            zoneDma = zoneTime;
            sig = zoneSig ^ (mregs[0x34] << 8 | mregs[0x3C]) * 0x9E3779B1;
            if (n > offset + 1) n = offset + 1;
            if (draw && live[from]) {
                n = 1;
                if (!offset) live[from]--;
            }
        }
        u32 watch = zone && draw && n > 1 ? zonePages : 0;
        for (u32 m = watch, i = 0; m; m >>= 1, i++) if ((m & 1) && ramDirty[i]) { ramDirty[i] = 0; ramVer[i]++; }
        if (n > most) n = most;
        if (shown) {
            if (palDirty) buildPalette();
            for (int i = 0; i < n; i++) {
                int row = rowOf[line - 16 + i];
                if (row < 0) continue;
                if (draw) {
                    int off = offset - i;
                    u32 s = zone ? (sig ^ ((u32)off << 27) ^ off) | 1 : 0;
                    if (rowSig[row] != s) {
                        if (zone) TIMED(2, drawRow(row, off, (zoneByte >> 5) & 3, s));
                        else putRow(row, 0);
                        rowSig[row] = s;
                    }
                }
#ifdef TEST
                if (testLast) for (int k = 0; k < 32; k++) pal8[row][k] = mregs[0x20 + ((k & 3) ? k : 0)];
#endif
            }
        }
        // the 6502 gets what MARIA leaves of each line (of 113.5 cycles)
        u32 budget = 0;
        for (int i = n - 1, e = extra ^ (n & 1); i >= 0; i--, e ^= 1) { lineEnd[i] = budget; budget += 113 + e - zoneDma; }
        runLines = n;
        linesCut = 0;
        lineClock += budget + n * zoneDma;
        TIMED(0, m6502RunXCyclesC(budget, &cpu));
        n -= linesCut;
        if (shown) for (int i = 0; i < n; i++) {                   // the lines that were run had the colours from before
            int row = rowOf[line - 16 + i];
            if (row < 0 || rowPalVer[row] == palVer) continue;
            u32 *d = (u32 *)palTab[row], *s = (u32 *)curPal;
            for (int k = 0; k < 16; k++) d[k] = s[k];
            rowPalVer[row] = palVer;
        }
        for (u32 m = watch, i = 0; m; m >>= 1, i++) if ((m & 1) && ramDirty[i]) live[from] = 30;
        most = linesCut ? 1 : most < 16 ? most * 2 : 16;
        extra ^= n & 1;
        line += n;
        if (zone) offset -= n;
    }
}
