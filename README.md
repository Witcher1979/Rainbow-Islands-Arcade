# Rainbow Islands Arcade – native PC version

A Windows version of the 1987 Taito arcade game **Rainbow Islands**. It runs the original arcade program, so the game plays exactly like the arcade, and adds PC extras on top.

This is a separate project from the Amiga version ([Rainbow-Islands](https://github.com/Witcher1979/rainbow-islands)).

## What you need

The program contains no game data. You need your own copies of three files:

| File | What it is |
|---|---|
| `rbisland.zip` | the arcade ROM set (MAME "rbisland") |
| `cchip_upd78c11.bin` | the C-Chip start-up ROM (4 KB) |
| `cchip_b22-15.53` | the C-Chip program for Rainbow Islands (8 KB) |

For the **Amiga music** setting you also need your Amiga Rainbow Islands (the WHDLoad `.lha` archive, the same file the [Amiga PC version](https://github.com/Witcher1979/rainbow-islands) uses). If the Amiga PC version is already installed on the same computer, it is found automatically.

## How to play

1. Download `RainbowIslandsArcade-windows-x64.zip` and unzip it.
2. Run `RainbowIslandsArcade.exe`.
3. The first time, it asks for the three files. Press Enter to pick them, or drag them onto the window. They are copied once and never needed again.
4. The settings screen appears. Press Enter to play.

## Settings

| Setting | Choices |
|---|---|
| Display | window or fullscreen |
| Resolution | any size your screen supports, up to 4K |
| Picture | original 4:3, stretch, or integer scale |
| Filter | sharp, smooth, Scale4x, Eagle, CRT scanlines |
| HD art | smooth, rounded HD version of every graphic (on by default) |
| GPU shader | off, sharp bilinear, CRT, curved CRT |
| Frame rate | 60 (original), 120, 144, or match your monitor |
| Smooth motion | frame blending for rates that are not a multiple of 60 |
| Run-ahead | one frame less input lag |
| Widescreen playfield | off, decorative border, extended scenery, blurred mirror |
| Music | arcade or Amiga (see below) |
| Jump | jump button only (arcade), or up also jumps |
| Sound | on or off |

**Amiga music:** the arcade tunes are replaced by the matching tunes of the Amiga version, played by the Amiga game's own music player through an emulated Amiga sound chip. The arcade sound effects stay. The first time you pick it, the game asks for your Amiga `.lha` (once). A few short arcade jingles have no Amiga version; those still play the arcade tune.

At 4K the picture is scaled to the largest whole multiple and then smoothed only at the edges, so pixels stay sharp and even.

## Controls

| Action | Keyboard | Gamepad |
|---|---|---|
| Move | arrows or WASD | d-pad or left stick |
| Rainbow | Z or Ctrl | A or X |
| Jump | X, Space or Alt | B or Y |
| Insert coin and start | Enter | Start |
| Coin | 5 or C | Back |
| Start 1 player / 2 players | 1 / 2 | |
| Pause | P | |
| Menu (save, load, settings) | Esc | Back |
| Fullscreen | F11 or Alt+Enter | |

The pause menu has 10 save slots with pictures, so you can save anywhere.

## Building

GitHub Actions builds the Windows exe on every push (see `.github/workflows/windows.yml`). To build yourself, you need CMake and SDL2:

```
cmake -S . -B out -DSDL2_DIR=<path to SDL2's cmake folder>
cmake --build out --config Release
```

`rba_headless` is a test runner with no window. It can save screenshots and sound to files.
