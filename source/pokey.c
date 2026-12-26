// pokey.c - the POKEY, the extra sound chip in some 7800 cartridges (Ballblazer, Commando, many new games),
// played on the GBA's own tone and noise channels, so it costs almost no time. Once a frame the chip's
// registers are turned into notes: up to three tones (two square channels and the wave channel) and one
// noise. Pitch and volume follow the chip; its rougher "buzzing" sounds come out smoother than real ones.
// Not done: single-sample playback through the volume bits, and the high-pass filters.
#include <gba.h>
#include "pokey.h"

#define EW __attribute__((section(".sbss")))
#define REG(a) (*(volatile u16 *)(0x04000000 + (a)))

int pokeyOn;
static u8 reg[16] EW;
static u32 rnd EW;
static u8 lastVol[4] EW;                            // the GBA voices: square, square, wave, noise
static u8 waveBank EW;
u32 pokeyWrites EW, pokeyHeard EW;                  // for the test script

void pokeyWrite(u32 a, u32 v) { reg[a & 15] = v; pokeyWrites++; }

u32 pokeyRead(u32 a)
{
    if ((a & 15) != 10) return 0xFF;                // only the random number register matters to games
    rnd = rnd * 1103515245 + 12345 + *(volatile u16 *)0x04000006;
    return (rnd >> 16) & 0xFF;
}

void pokeyInit(void)
{
    REG(0x80) = 0xFF77;                             // all four channels, both speakers
    REG(0x60) = 0x0008;                             // no sweep
    REG(0x70) = 0;
}

static void square(int v, u32 units, u32 vol)       // units = 131072 / frequency
{
    u32 env = v ? 0x68 : 0x62, frq = v ? 0x6C : 0x64;
    u32 r = units < 2048 ? 2048 - units : 0;
    if (vol != lastVol[v]) {
        lastVol[v] = vol;
        REG(env) = vol << 12 | 0x80;
        REG(frq) = 0x8000 | r;
    } else if (vol) REG(frq) = r;
}

static void wave(u32 units, u32 vol)                // units = 65536 / frequency
{
    u32 r = units < 2048 ? 2048 - units : 0;
    if (vol != lastVol[2]) {                        // a square wave as high as the volume, in the bank not playing
        lastVol[2] = vol;
        u16 hi = vol << 4 | vol;
        hi |= hi << 8;
        REG(0x70) = waveBank << 6 | (vol ? 0x80 : 0);
        for (int i = 0; i < 8; i++) REG(0x90 + i * 2) = i < 4 ? hi : 0;
        waveBank ^= 1;
        REG(0x70) = waveBank << 6 | 0x80;           // play the bank just written
        if (!vol) REG(0x70) = 0;
        REG(0x72) = 0x2000;
        REG(0x74) = 0x8000 | r;
    } else if (vol) REG(0x74) = r;
}

static void noise(u32 p, u32 vol, int narrow)       // p = chip clocks between noise steps
{
    u32 t = p * 1200 >> 12, s = 0, c;
    while (s < 13 && t > (14u << s)) s++;
    c = (t + (1u << s)) >> (s + 1);
    if (c > 7) c = 7;
    u32 ctl = s << 4 | (narrow ? 8 : 0) | c;
    u32 key = vol | (narrow ? 16 : 0);
    if (key != lastVol[3]) {
        lastVol[3] = key;
        REG(0x78) = vol << 12;
        REG(0x7C) = 0x8000 | ctl;
    } else if (vol) REG(0x7C) = ctl;
}

void pokeyUpdate(void)
{
    u32 ctl = reg[8];
    u32 toneP[4] = { 0 }, toneV[4] = { 0 }, noiseP = 0, noiseV = 0;
    int narrow = 0;
    for (int ch = 0; ch < 4; ch++) {
        u32 audc = reg[ch * 2 + 1], vol = audc & 15;
        if (audc & 0x10) vol = 0;                   // volume-only (sample playback): not done
        int pair = ch >> 1, joined = ctl & (pair ? 0x08 : 0x10);
        u32 fast = ctl & (pair ? 0x20 : 0x40);      // channel 1 / 3 clocked at 1.79 MHz
        u32 step = (ctl & 1) ? 114 : 28, n = reg[ch * 2], add = 1;
        if (joined) {
            if (!(ch & 1)) continue;                // the pair sounds as its second channel
            n = n << 8 | reg[ch * 2 - 2];
            if (fast) { step = 1; add = 7; }
        } else if (fast && !(ch & 1)) { step = 1; add = 4; }
        if (!vol) continue;
        u32 p = (n + add) * step;                   // chip clocks per divider step
        u32 kind = audc >> 5, len;                  // len: divider steps in one wave of the tone
        if (kind == 5 || kind == 7) len = 2;        // pure tone
        else if (kind == 6) len = 15;               // 4-bit buzz
        else if (kind & 1) len = 31;                // 5-bit buzz
        else {                                      // noise: the loudest one wins
            if (vol > noiseV) { noiseV = vol; noiseP = p; narrow = kind == 2; }
            continue;
        }
        toneP[ch] = p * len;
        toneV[ch] = vol;
    }
    // chip channels 1-3 keep their own GBA voice; channel 4 borrows a silent one
    if (toneV[3])
        for (int v = 0; v < 3; v++)
            if (!toneV[v]) { toneV[v] = toneV[3]; toneP[v] = toneP[3]; break; }
    for (int v = 0; v < 3; v++) {
        u32 p = toneP[v];
        if (p > 1000000) p = 1000000;
        u32 units = p * (v < 2 ? 300 : 150) >> 12;
        u32 vol = toneV[v] && units >= (v < 2 ? 8 : 4) ? toneV[v] : 0;   // above 16 kHz: silent
        if (v < 2) square(v, units, vol);
        else wave(units, vol);
    }
    noise(noiseP, noiseV, narrow);
#ifdef TEST
    if (toneV[0] | toneV[1] | toneV[2] | noiseV) pokeyHeard++;
#endif
}
