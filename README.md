# MariaAdvance

An Atari 7800 emulator for the Game Boy Advance, with sound and a game list. It is named after MARIA, the 7800's graphics chip.

It has so far only been run in a GBA emulator (mGBA), **not on a real GBA**.

**No games are included.** Use your own cartridge dumps.

## Quick start

1. Install Python 3 and [devkitPro](https://devkitpro.org/wiki/Getting_Started) with the `gba-dev` package, and set `DEVKITPRO`.
2. Build the emulator: `python build.py`
3. Pack your games (`.a78` files with their usual header):
   - a folder of games, with a list to pick from: `python pack.py -o games.gba my-games`
   - one game, which starts at once: `python pack.py game.a78` (makes `game.gba` next to it)
4. Copy the `.gba` file to your flash cart.

## Controls

| GBA | Atari 7800 |
|---|---|
| D-pad | Joystick |
| A and B | The two fire buttons |
| Start | Reset (starts most games) |
| Select | Select |
| L | Pause |
| R | Switch between the whole picture, squeezed, and its middle part at full height |
| Hold L + R | Back to the game list |

## What works

- **Cartridges:** standard ones up to 48K, and SuperGame bank switching, with or without extra ROM or RAM at $4000.
- **Sound:** the TIA, using the sound code of [VCSAdvance](https://github.com/worldinwhoa/vcsadvance), and an approximation of the POKEY chip (at $4000 or $450) on the GBA's own tone and noise channels.
- **Checking:** in 16 games, the picture after ten seconds was 99 to 100% the same as in the small PC model in `tools`. That model is our own and not cycle-exact, so this mostly checks the GBA code, not the accuracy to a real 7800.

## Speed

Measured in mGBA with sound on, at the start of each game:

| Speed | Games |
|---|---|
| 97 to 100% | Alien Brigade, Asteroids, Commando, Dig Dug, Donkey Kong, Food Fight, Joust, Ninja Golf, Pole Position II |
| 91 to 94% | Centipede, Kung-Fu Master, Midnight Mutants, Scrapyard Dog |
| Slower | Galaga (81%), Xevious (73%), Ms. Pac-Man (65%) |

"100%" means the game runs at its real pace; a busy game may still draw only some of the 60 pictures a second. Games with the POKEY can be slower: Ballblazer ran at 68 to 79%.

## What does not work yet

- Not tried on a real GBA
- PAL colors and speed
- Activision, Absolute, banked RAM, Souper, banksets and halt-RAM cartridges, and the YM2151 sound chip
- The 320-wide graphics modes and kangaroo mode: these are drawn as the ordinary 160-wide kind
- A second player and the light gun
- POKEY sample playback and filters; its buzzier sounds come out smoother than on real hardware

## How it works

The 6502 runs one scanline at a time, with the time MARIA's memory fetches would steal taken off. Drawing is in software: each screen row gets a fingerprint of what it shows, and only rows that changed are drawn again. Loops that only wait or count are skipped ahead. The 6502 core and the drawing code run from the GBA's small fast memory, and the TIA sound generator runs from unused video memory. Going back to the game list restarts the GBA, which stops the game cleanly.

## Testing

`python build.py --test 600` builds a version that plays 600 frames by itself and saves what happened. `python tools/test.py game.a78` then runs it in mGBA (set `MGBA` to the program's path) and compares the result with the PC model. `tools/menutest.py` tests the game list: set `MENUTEST` to a game number while building.

## Credits

- **[ARM6502](https://github.com/FluBBaOfWard/ARM6502)** by Fredrik Ahlström (FluBBa), public domain, is the processor core. `arm6502/CHANGES-FOR-7800.txt` lists what was changed.
- **[Stella](https://stella-emu.github.io/)** by Bradford W. Mott, Stephen Anthony and the Stella Team. The TIA sound model follows Stella.
- **[devkitPro](https://devkitpro.org/)** for devkitARM and libgba.
- Written with help by [Claude Code](https://claude.com/claude-code).

## License

GNU General Public License, version 2 or later. See `LICENSE`. The ARM6502 core in `arm6502` was released into the public domain by its author and has its own license file.

Atari and Atari 7800 are trademarks of their owner. This project is not connected with Atari or Nintendo.
