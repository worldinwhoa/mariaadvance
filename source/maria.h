// maria.h - shared state of MariaAdvance
#include <gba.h>
#include "M6502.h"

#define EW __attribute__((section(".sbss")))
extern M6502Core cpu;
extern u8 ram[0x1000];          // $1800-$27FF
extern u8 mregs[0x40];          // TIA inputs ($08-$0D) and MARIA registers ($20-$3F)
extern u8 mstat, palDirty;
extern int cartBankNo, cartSgram;
extern u32 lineClock;           // 6502 cycles up to the end of the line being run

extern u16 palTab[160][32];     // the 32 colours of each screen row, fed to the PPU by HBlank DMA
extern u32 rowSig[160];         // what each screen row shows now
#define TVMAX 313
extern int tvLines;
extern u16 rowWide[161];
extern s16 rowOf[TVMAX];        // picture line (line - 16) -> screen row, or -1
extern u16 gbaColor[256];
#ifdef TEST
extern u8 pal8[160][32];
extern u8 testLast;
extern u32 cacheHits, cacheMisses;
extern u32 prof[3];             // cycles spent in: the 6502, reading zones, drawing rows
#endif

void mariaReset(void);
u32 clockNow(u32 cycles);
extern u8 spinIo;               // the timer was read: a loop that waits for it must not skip far
void mariaFrame(int draw);
// shared by maria.iwram.c and sharp.c
typedef struct { u8 lo, hi, pal, width, x, ind, wm, pad; } Obj;
extern Obj objs[48];
extern int nObj;
extern u32 line32[140];
void drawSharp(int row, int off, int holey, u32 sig);
static inline const u8 *mem(u32 a)
{
    if (a >= 0x4000) return cpu.memTbl[a >> 13] + a;
    if (a >= 0x1800) return ram + ((a - 0x1800) & 0xFFF);
    return ram + 0x800 + (a & 0x7FF);
}

static inline int holed(u32 a, int holey)
{
    return ((holey & 2) && (a & 0x9000) == 0x9000) || ((holey & 1) && (a & 0x8800) == 0x8800);
}

