// maria.h - shared state of MariaAdvance
#include <gba.h>
#include "M6502.h"

#define EW __attribute__((section(".sbss")))
extern M6502Core cpu;
extern u8 ram[0x1000];          // $1800-$27FF
extern u8 mregs[0x40];          // TIA inputs ($08-$0D) and MARIA registers ($20-$3F)
extern u8 mstat, palDirty;
extern u32 lastPoll;
extern int cartBankNo, cartSgram;
extern u32 lineClock;           // 6502 cycles up to the end of the line being run

extern u16 palTab[160][32];     // the 32 colours of each screen row, fed to the PPU by HBlank DMA
extern u32 rowSig[160];         // what each screen row shows now
extern s16 rowOf[263];          // picture line (line - 16) -> screen row, or -1
extern u16 gbaColor[256];
#ifdef TEST
extern u8 pal8[160][32];
extern u32 prof[3];             // cycles spent in: the 6502, reading zones, drawing rows
#endif

void mariaReset(void);
void mariaFrame(int draw);
