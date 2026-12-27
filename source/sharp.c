// sharp.c - MARIA's 320 pixel modes: 320A and 320D (8 pixels a byte), 320B and 320C (4 pixels a byte).
// The GBA has 240 places, so of each four pixels the middle two share one: whichever is lit.
#include <string.h>
#include "maria.h"

#define ROWS 128
static u32 keptRow[ROWS][60] EW, keptSig[ROWS] EW;                 // rows drawn lately, by fingerprint
#define PIXELS ((u8 *)line32 + 8)                                  // 320 of them, with 8 spare on both sides

static const u32 nib[16] = {                                       // four pixels from four bits, the first is the top bit
    0x00000000, 0xFF000000, 0x00FF0000, 0xFFFF0000, 0x0000FF00, 0xFF00FF00, 0x00FFFF00, 0xFFFFFF00,
    0x000000FF, 0xFF0000FF, 0x00FF00FF, 0xFFFF00FF, 0x0000FFFF, 0xFF00FFFF, 0x00FFFFFF, 0xFFFFFFFF };

static inline void put(u16 *d, u32 v, u32 m)                       // four pixels where m says
{
    if (!m) return;
    d[0] = (d[0] & ~m) | (v & m);
    m >>= 16; v >>= 16;
    d[1] = (d[1] & ~m) | (v & m);
}

static void bytesOut(const u8 *s, int count, int x, int pal, int wm)
{
    int step = wm ? 4 : 8;
    u32 ctrl = mregs[0x3C], solid = ctrl & 4 ? 0xFFFFFFFF : 0;
    u32 all = (pal << 2 | 2) * 0x01010101u, high = (pal & 4) * 0x04040404u;
    u32 odd = (pal >> 1 & 1) * 0x00010001u | (pal & 1) * 0x01000100u, oddm = odd * 0xFF;
    for (; count > 0; count--, x += step) {
        u32 b = *s++;
        if (x <= -8 || x >= 320) continue;
        u16 *d = (u16 *)(PIXELS + x);
        if (!wm) {
            u32 a = nib[b >> 4], c = nib[b & 15];
            if (ctrl & 1) {                                        // 320A
                put(d, all & a, a | solid);
                put(d + 2, all & c, c | solid);
            } else {                                               // 320D: the palette number gives the other colour bit
                u32 m = a | oddm, k = c | oddm;
                put(d, ((a & 0x02020202) | odd | high) & m, m | solid);
                put(d + 2, ((c & 0x02020202) | odd | high) & k, k | solid);
            }
        } else if (ctrl & 1) {                                     // 320C: two bits choose the palette of each pair
            u32 a = nib[b >> 4];
            u32 v = 0x02020202 | high | (b >> 2 & 3) * 0x00000404u | (b & 3) * 0x04040000u;
            put(d, v & a, a | solid);
        } else {                                                   // 320B
            u32 a = nib[b >> 4], c = nib[b & 15], m = a | c;
            put(d, ((a & 0x02020202) | (c & 0x01010101) | high) & m, m | solid);
        }
    }
}

void drawSharp(int row, int off, int holey, u32 sig)
{
    u32 slot = sig * 0x9E3779B1 >> 25;
    rowWide[row] = 256;
    void *to = (void *)(0x06000000 + row * 240);
    if (keptSig[slot] == sig) {
#ifdef TEST
        cacheHits++;
#endif
        CpuFastSet(keptRow[slot], to, 56);
        CpuSet(keptRow[slot] + 56, (u32 *)to + 56, 4 | COPY32);
        return;
    }
#ifdef TEST
    cacheMisses++;
#endif
    int cw = (mregs[0x3C] & 0x10) ? 2 : 1;
    u32 cb = (mregs[0x34] + off) & 0xFF;
    memset(line32, 0, 336);
    const Obj *o = objs;
    for (int n = nObj; n > 0; n--, o++) {
        int x = o->x, bytes = o->width * (o->ind ? cw : 1);
        if (x >= 160) x -= 256;
        x *= 2;
        u32 a = o->lo | (o->hi << 8);
        if (!o->ind) {
            a = (a + (off << 8)) & 0xFFFF;
            if (!holed(a, holey)) bytesOut(mem(a), bytes, x, o->pal, o->wm);
        } else if (!holed(cb << 8, holey)) {
            const u8 *c = mem(a), *set = mem(cb << 8);
            u8 line[64];
            if (cw == 1) for (int i = 0; i < o->width; i++) line[i] = set[c[i]];
            else for (int i = 0; i < o->width; i++) { line[i * 2] = set[c[i]]; line[i * 2 + 1] = set[c[i] + 1]; }
            bytesOut(line, bytes, x, o->pal, o->wm);
        }
    }
    u16 *d = (u16 *)to, *k = (u16 *)keptRow[slot];
    const u8 *s = PIXELS;
    for (int i = 0; i < 40; i++, s += 8, d += 3, k += 3) {
        k[0] = d[0] = s[0] | (s[1] ? s[1] : s[2]) << 8;
        k[1] = d[1] = s[3] | s[4] << 8;
        k[2] = d[2] = (s[5] ? s[5] : s[6]) | s[7] << 8;
    }
    keptSig[slot] = sig;
}
