// menu.c - finding the games packed after the program, and the list to pick one from.
#include <gba.h>
#include <string.h>
#include "menu.h"
#include "font.h"

extern u8 __rom_end__[];
#define EW __attribute__((section(".sbss")))
#define ROWS 12
static const u8 *firstGame EW;

static const u8 *nextSlot(const u8 *p) { return (const u8 *)(((u32)p + 255) & ~255u); }
static int isGame(const u8 *p) { return (u32)p < 0x0A000000 - GAME_HEADER && !memcmp(p, "MARIA78G", 8); }

int gamesFind(void)
{
    const u8 *p = nextSlot(__rom_end__);
    int i, n = 0;
    for (i = 0; i < 2048 && !isGame(p); i++) p += 256;
    firstGame = p;
    while (isGame(p)) { n++; p = nextSlot(p + GAME_HEADER + *(const u32 *)(p + 8)); }
    return n;
}

const u8 *gameHeader(int i)
{
    const u8 *p = firstGame;
    while (i--) p = nextSlot(p + GAME_HEADER + *(const u32 *)(p + 8));
    return p;
}

// ---- drawing: mode 4 (one byte a dot, written two at a time) ------------------------------------------
static void dot(int x, int y, int c)
{
    volatile u16 *p = (volatile u16 *)(0x06000000 + y * 240 + (x & ~1));
    *p = (x & 1) ? (*p & 0x00FF) | c << 8 : (*p & 0xFF00) | c;
}

static void bar(int y, int h, int c)
{
    volatile u32 *p = (volatile u32 *)(0x06000000 + y * 240);
    u32 w = c * 0x01010101u;
    for (int i = 0; i < h * 60; i++) p[i] = w;
}

static void text(int x, int y, const char *s, int n, int c)
{
    for (int i = 0; i < n && s[i]; i++, x += 6) {
        int ch = (u8)s[i];
        if (ch >= 'a' && ch <= 'z') ch -= 32;
        if (ch < 32 || ch > 95) ch = '?';
        for (int r = 0; r < 7; r++)
            for (int k = 0; k < 5; k++)
                if (font[ch - 32][r] & (16 >> k)) dot(x + k, y + r, c);
    }
}

static char *number(char *end, int v)      // writes v before end, returns where it starts
{
    do { *--end = '0' + v % 10; v /= 10; } while (v);
    return end;
}

enum { BLACK, WHITE, GRAY, ORANGE, BAR };

static void draw(int count, int sel, int top)
{
    bar(0, 160, BLACK);
    text(8, 5, "MARIAADVANCE", 12, ORANGE);
    char num[16], *e = num + sizeof num - 1;
    *e = 0;
    e = number(e, count); *--e = '/'; e = number(e, sel + 1);
    text(232 - 6 * (int)strlen(e), 5, e, 16, GRAY);
    bar(15, 1, ORANGE);
    for (int r = 0; r < ROWS && top + r < count; r++) {
        int y = 20 + r * 10;
        if (top + r == sel) bar(y - 2, 11, BAR);
        text(8, y, (const char *)gameHeader(top + r) + 12, 36, top + r == sel ? WHITE : GRAY);
    }
    text(8, 143, "A: PLAY    LEFT / RIGHT: PAGE", 38, GRAY);
    text(8, 152, "IN A GAME, HOLD L + R FOR THIS LIST", 38, GRAY);
}

#ifdef MENUTEST
u32 menuTestKeys(int count, int sel);       // main.c: the test build presses the buttons itself
#define KEYS() menuTestKeys(count, sel)
#else
#define KEYS() (~REG_KEYINPUT & 0x3FF)
#endif

int menuRun(int count, int sel)
{
    BG_PALETTE[BLACK] = 0;
    BG_PALETTE[WHITE] = RGB5(31, 31, 31);
    BG_PALETTE[GRAY] = RGB5(19, 19, 21);
    BG_PALETTE[ORANGE] = RGB5(31, 18, 3);
    BG_PALETTE[BAR] = RGB5(7, 8, 18);
    REG_BG2PA = 256; REG_BG2PB = 0; REG_BG2PC = 0; REG_BG2PD = 256;
    REG_BG2X = 0; REG_BG2Y = 0;
    if (sel < 0 || sel >= count) sel = 0;
    int top = 0, held = 0, drawn = -1;
    u32 before = 0x3FF;                     // buttons still down from before do nothing
    SetMode(MODE_4 | BG2_ON);
    for (;;) {
        if (sel < top) top = sel;
        if (sel >= top + ROWS) top = sel - ROWS + 1;
        if (sel != drawn) { VBlankIntrWait(); draw(count, sel, top); drawn = sel; }
        VBlankIntrWait();
        u32 now = KEYS(), hit = now & ~before;
        before = now;
        if (now & (KEY_UP | KEY_DOWN)) {    // a held button repeats
            if (++held > 20) { hit |= now & (KEY_UP | KEY_DOWN); held = 16; }
        } else held = 0;
        if (hit & KEY_UP) sel = sel ? sel - 1 : count - 1;
        if (hit & KEY_DOWN) sel = sel + 1 < count ? sel + 1 : 0;
        if (hit & KEY_LEFT) sel = sel > ROWS ? sel - ROWS : 0;
        if (hit & KEY_RIGHT) sel = sel + ROWS < count ? sel + ROWS : count - 1;
        if (hit & (KEY_A | KEY_START)) return sel;
    }
}
