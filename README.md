# Prince of Persia: The Fallen King - PC Port

A native Windows port of the Nintendo DS game. The game's ARM9 code is statically recompiled to C (no CPU emulator or interpreter) and built together with a hand written platform layer that replaces the DS hardware. A matching decompilation of the game is developed alongside it.

**You need your own copy of the game** (USA release, game code `CP5E`). The repository does not contain the ROM or the game's data; the setup step unpacks them from your copy.

This is an unofficial fan project, not affiliated with or endorsed by Ubisoft.

## Features

- GPU renderer at 1x to 4x the DS resolution, with added lighting, ambient occlusion, anti-aliasing, optional sun shadows and frame interpolation
- HD textures and 2D art generated from your own game files, with optional neural-network texture packs
- In-game text redrawn with the Windows fonts
- One 4:3 window with a layout chosen per scene, or the classic two stacked screens
- Direct keyboard and gamepad control of the Prince; the mouse acts as the stylus
- Remastered sound effects, and optional HD stereo music (the music files are not included)
- A launcher that unpacks the game data and edits the settings

## Quick start

On 64-bit Windows with a CPU that supports AVX2, Python 3.11 and MinGW-w64 gcc ([w64devkit](https://github.com/skeeto/w64devkit/releases)) on `PATH`:

```powershell
python -m pip install -r requirements.txt
```

```powershell
python tools/bootstrap.py --rom "C:\path\to\your game.nds"
```

```powershell
game\TFK_Launcher.exe
```

In the launcher, click **Extract Game Assets** once to also generate the HD graphics, then **Launch the game!**

The [setup guide](SETUP.md) covers every step, including the optional HD music, neural texture packs, decompilation tools and tests.

## Controls

| Action | Keyboard | Gamepad |
|---|---|---|
| Move | A / D | Left stick, D-pad |
| Walk (hold) | Left Shift | LB |
| Action (roll, jump, wall run) | Space | A |
| Climb up | W | Y |
| Drop / slide down | S | B, or down |
| Attack | K (with Shift: charge attack) | - |
| Block (hold) | L | - |
| Stylus (lower screen) | Left mouse button | - |
| DS buttons (menus) | Arrows = D-pad, X = A, Z = B, V = X, C = Y, Q = L, W = R, Enter = Start, Right Shift or Backspace = Select | |
| Fullscreen / quit | F11 or Alt+Enter / Esc | |

Move, walk, action and drop can be changed in the launcher (**Settings > Controls**). Climb, attack and block can be changed with the keys `Climb`, `Attack` and `Block` under `[Controls]` in `game/config.ini`.

## Status

Work in progress.

- The matching decompilation covers about 35% of the ARM9 functions (about 11% of the code by size). The port does not depend on it.
- Known issues: the comic on the top screen after the final boss fight stays gray; compressed 3D textures have no HD version.
- 16:9 is switched off until it is properly implemented ([notes](docs/WIDESCREEN.md)).

## Documentation

| Document | Contents |
|---|---|
| [Setup guide](SETUP.md) | From a fresh clone to a fully set up workspace |
| [Workspace guide](WORKSPACE_GUIDE.md) | Folder layout, source files, debug switches, rules |
| [Engineering log](docs/DECOMP.md) | How the game and the port work: findings and measurements |
| [Audio remaster](docs/AUDIO_REMASTER_SUMMARY.md) | The streaming engine and the HD music masters |
| [Widescreen](docs/WIDESCREEN.md) | What a real 16:9 mode needs |
