# Prince of Persia: The Fallen King (Nintendo DS) PC Port - Workspace Guide

How this workspace is organised, where everything comes from, how to build and run the PC port, and the rules for keeping it tidy.
`README.md` introduces the project, `SETUP.md` sets up a fresh clone, and `docs/DECOMP.md` is the long running engineering log (every finding, measurement and lesson); this file is the map.

---

## What this project is

Two tracks that share one set of tools:

1. **Matching decompilation** (`decomp/`, `config/`, `objdiff.json`): the game's engine and the Nitro SDK split into translation units with `dsd`, rebuilt with CodeWarrior (mwccarm 2.0/sp2) and compared byte for byte (about 10.6% of arm9 code by bytes matches today; ARM7 is the stock SDK component, identical).
2. **PC port** (`pc/`, `tools/lift.py`): the ARM9 code is statically recompiled to C (`tools/lift.py`, every function, no CPU interpreter) and built together with a hand-written platform layer (`pc/`: memory map, hardware registers, virtual ARM7, 2D renderer, SDL window, input). Any lifted function can be replaced by readable C (`hle_register`), which is how the remaster edits (controls first) are meant to be made.

---

## High-level layout

```
TFK PC Port/                     (git repository; the ROM and everything made from it are ignored, see .gitignore)
├── 1. Game inputs / provenance   [your .nds, extract/, extracted/, firmware/]
├── 2. Decompilation project      [config/, decomp/, objdiff.json, out/, build/ (generated)]
├── 3. PC port                    [pc/, config/audio/, game/ (the runnable game), build/ (generated)]
├── 4. Tooling                    [tools/, third_party/, requirements.txt, .clang-format]
├── 5. Documents and archive      [README.md, SETUP.md, WORKSPACE_GUIDE.md, docs/, archive/]
└── 6. Scratch                    [scratch/]
```

## Fresh checkout

[SETUP.md](SETUP.md) goes from a fresh clone to a fully set up workspace. In short:

```powershell
python -m pip install -r requirements.txt
```

```powershell
python tools/bootstrap.py --rom "<path to your .nds>"
```

`bootstrap.py` checks the ROM (USA release, CP5E, SHA-1 / CRC32), the tools (w64devkit in `tools/`, in `CPP_DEPS_DIR` or on PATH; `third_party/SDL2`), writes the program images the lifter needs, builds, and unpacks the game data into `game/data`. The ROM may be anywhere (`TFK_ROM` works instead of `--rom`); no DS firmware is needed.

### 1. Game inputs and provenance
| Path | What it is |
| :--- | :--- |
| your `.nds` | The retail ROM (not distributed, may live anywhere; `bootstrap.py --rom` / `TFK_ROM`). |
| `extract/` | Program images from the ROM. `bootstrap.py` writes `arm9/{arm9,itcm,dtcm}.bin` and `arm9_overlays/` (all the PC port needs); `tools/setup_decomp.py` makes the full `dsd rom extract` tree (adds `arm7/`, `banner/`, header, `files/`). |
| `extracted/` | Output of the asset converters (`texture_converter.py`, `geom_converter.py`, `audio_converter.py`, `batch_export_assets.py`): PNG textures, OBJ models, WAV/MIDI audio. Regenerable. |
| `firmware/biosnds7.rom` | ARM7 BIOS dump, only for `dsd` (decompilation); the port does not use it. |

### 2. Decompilation project
| Path | What it is |
| :--- | :--- |
| `config/arm9/` | `dsd` project: `config.yaml`, `symbols.txt`, `relocs.txt`, `delinks.txt` (one block per translation unit, `*.orig` = dsd's originals), plus `itcm/`, `dtcm/`, `overlays/ov00N/` (ov000-ov003 split into units). `config/arm7/` lists the 934 SDK functions of the ARM7 component. |
| `decomp/src/<module>/<unit>.cpp` | Hand written code of the engine units (`onyx/gNNN_tuA-B.cpp`) and the overlays (`ov000..ov003/`); each ends with an `#include` of its generated part. |
| `decomp/generated/<module>/<unit>.inc` | Written by `tools/gen_trivial.py` (never edit; layout in `tools/decomp_files.py`). |
| `objdiff.json` | objdiff project: one unit per delinked object (SDK, engine, overlays). |
| `out/` | Generator state: `gen_fail.txt` (stubs that do not match, skipped by the generator), `engine_units.json`, `sdk_matches.json`, `modescan.json`. |
| `build/` | **Generated** (about 370 MB): `build/delinks/` = target objects from `dsd delink`, `build/<unit>.o` = our compiles, `build/arm7/`, `build/lift/` (test DLL for the lifter), `build/pc/` (see below). Safe to delete and regenerate. |

### 3. PC port
| Path | What it is |
| :--- | :--- |
| `pc/main.c` | Start-up, command line, headless runs (screenshots, stop frame). |
| `pc/pc.h`, `pc_layout.h`, `pc_gx.h`, `pc_input.h` | Shared declarations. |
| `pc/pc_env.c/.h` | The `PC_*` debug switches, read once before `main()` into the read-only table `pc_env`. Add new switches to the list in `pc_env.h`. |
| `pc/pc_diag.c/.h` | The diagnostics master switch and the trace files. |
| `pc/pc_util.c/.h` | Small helpers shared by the game and the launcher (file reading, PPM, little endian, colours). |
| `pc/mem.c`, `vram.c` | Guest memory map (RAM mirrored, ITCM, DTCM, shared WRAM, palette, OAM) and the nine VRAM banks remapped from VRAMCNT. |
| `pc/io.c` | Hardware registers: IPC sync/FIFO, DMA, timers, hardware divider and sqrt, VRAMCNT, KEYINPUT/EXTKEYIN, IF/IE/IME; dispatch to `gx.c` for the 3D ports. |
| `pc/rt_core.c`, `hle.c`, `debug.c` | Call-by-address (main image and per-overlay tables), the replacement registry (`hle_register`; replacements of one function stack up), debug wrappers. |
| `pc/os_thread.c`, `os_irq.c`, `bios.c` | Guest threads on host threads (setjmp/longjmp context switch), interrupt delivery and the SDK's interrupt tail, the frame clock, the Thumb `svc` BIOS wrappers. |
| `pc/arm7.c` | Virtual ARM7 (PXI services): RTC, touch panel, CARD save EEPROM (`game/saves/tfk.sav`), sound command queue and alarms. |
| `pc/card.c`, `romfs.c` | Game-card reads, served from the virtual card `romfs.c` assembles from `game/data/`. |
| `pc/extract.c` | Asset extraction from the ROM (BLZ decompressor, autoload split, NitroFS dump); shared by the game (`--extract`) and the launcher; only accepts the USA release (game code CP5E). |
| `pc/gx.c` | 3D engine: geometry engine and command FIFO. Shared declarations: `gx_internal.h`. |
| `pc/gx_frame.c`, `gx_interp.c` | One buffer swap (with the boss arena's two cameras); the halfway frames and when each picture is shown. |
| `pc/gx_texture.c`, `gx_raster.c` | Texture memory, HD textures, materials; the software rasterizer. |
| `pc/gx_gl.c`, `gx_light.c`, `gx_fx.c`, `glr.c` | GPU renderer: polygons to batches, sun / shadows / normals, the procedural effects (portal, torches, gems, laser, crystals), OpenGL. |
| `pc/gx_debug.c` | Polygon dumps and 3D traces. |
| `pc/gfx2d.c` | The DS 2D engines (backgrounds, sprites, blending, display capture). Shared declarations: `gfx_internal.h`. |
| `pc/gfx_frame.c`, `gfx_arena.c`, `gfx_debug.c` | Composing the two screens and their layout; the boss arena's two screen mode; traces, dumps and the overlay. |
| `pc/layout.c`, `window.c`, `input.c`, `config.c` | Placement on the canvas, SDL window, keyboard / gamepad / mouse / scripted input, `game/config.ini`. |
| `pc/control.c`, `widescreen.c` | Keyboard control of the prince; the widescreen camera patches. Game addresses come from `config/names/`. |
| `pc/sound.c`, `dsp.h` | Virtual ARM7 sound driver (sequences, banks, channels, mixer) and the HD music masters. |
| `pc/remaster*.c`, `tex*.c`, `imgproc.c`, `upscale2d.c`, `textrun.c`, `sprite_override.c` | Audio, 2D and texture enhancement (offline steps and run time lookup). |
| `pc/launcher/launcher.c` | The launcher (see `game/` below). |
| `config/audio/music_tracks.csv` | Which HD master replaces which streamed track, with loop points (copied to `game/data/audio_hd/`). |
| `build/pc/`, `build/generated/` | **Generated**: lifted C and objects, `tfk.exe` (with symbols, for gdb); headers made by `pcbuild.py` (`game_structs.h`). |

### 4. Tooling (`tools/`)
| Group | Scripts |
| :--- | :--- |
| Port build | `bootstrap.py`, `pcbuild.py`, `lift.py` (ARM -> C), `lift_rt/`, `gen_structs.py`, `lift_test.py` (differential test vs Unicorn), `lift_fuzz.py`, `boot.py` |
| Play and trace | `playtest.py` (scripted headless play), `harvest.py` (capture sessions), `ringnames.py`, `ringsummary.py`, `cardlog.py`, `disarm.py` |
| Decompilation setup | `setup_decomp.py`, `split.py`, `engine_split.py`, `overlay_split.py`, `apply_sdk.py`, `apply_engine.py`, `arm7.py` |
| Matching build / compare | `mwbuild.py`, `cmpobj.py`, `coverage.py`, `dis_unit.py`, `addhand.py`, `decomp_files.py` |
| Code generation | `gen_trivial.py`, `gen_prune.py`, `sinit_decode.py`, `sinit_fail.py`, `twins.py`, `shapes.py`, `rank.py`, `binmatch.py`, `declsearch.py`, `modescan.py`, `trymodes.py`, `libscan.py`, `libcmp.py`, `b2cmp.py`, `sdkmatch.py` |
| Assets (optional, own `tools/venv`) | converters (`texture_converter.py`, `geom_converter.py`, `audio_converter.py`, `inspect_audio.py`, `batch_export_assets.py`, `export_images.py`), neural bakes (`bake_*.py`, `upscale_all_anime_esrgan.py`, `enhance_*.py`, `preview_3d_textures.py`, `match_2k8_textures.py`), training (`train_tfk_sr.py`, `train_tfk_audio.py`), soundtrack (`compare_masters.py`, `fix_masters.py`), launcher art (`make_launcher_assets.py`, `make_launcher_backgrounds.py`) |
| Binaries / toolchains (not in git) | `tools/bin/dsd.exe`, `tools/bin/objdiff.exe`, `tools/mwcc_extract/` (CodeWarrior), `tools/nitrosdk_extract/` (Nitro SDK 4.2), `tools/venv/` |
| `third_party/` | `SDL2/` (MinGW headers + import libs used by the port), `box2d_201*` (Box2D 2.0.1 reference source, for matching; not in git) |

The asset and training scripts take their inputs on the command line (`--model <weights>` for the ESRGAN scripts, `--input-dir`, `--local-dll`, `--soundtrack_dir`, `--data_dir`); none assumes a drive path. Neural results go into their own files (`data/hd2d/blocks_<N>x.pack.hd`, `data/textures_hd/tex.pack.hd`); the extraction step writes `blocks_<N>x.hd` and `tex.hd`, and the game prefers the pack.

### 5. Documents and archive
| Path | What it is |
| :--- | :--- |
| `README.md`, `SETUP.md`, `WORKSPACE_GUIDE.md` | Introduction, setup guide and this map. |
| `docs/DECOMP.md` | Engineering log. |
| `docs/AUDIO_REMASTER_SUMMARY.md`, `docs/WIDESCREEN.md` | Topic reports. |
| `docs/3D_MODEL_ENHANCEMENT_STRATEGY.md` | Plan. |
| `archive/` | Old one-off scripts, kept for reference only (see its README). |

### 6. `scratch/`
Temporary scripts, dumps and screenshots, not in git. Anything here may be deleted at any time.

---

## Toolchains

* **Style and warnings**: `pc/` is formatted with `tools/venv/Scripts/clang-format.exe` (`.clang-format`) and builds with `-Wall -Wextra` without warnings; keep it so.
* **Matching builds**: `tools/mwcc_extract` (mwccarm 2.0/sp2) and `tools/nitrosdk_extract` are used by `tools/mwbuild.py`; `tools/bin/dsd.exe` does extract / delink / objdiff config.
* **PC port**: gcc from a portable MinGW-w64 (w64devkit). `tools/pcbuild.py` uses `tools/w64devkit/bin` if it exists, otherwise the shared folder named by the `CPP_DEPS_DIR` environment variable (`w64devkit` inside it, the same one the other ports use), otherwise the gcc on PATH. clang (LLVM) is only used for the lifter's test DLL (`build/lift/`). Python 3.11 with the packages of `requirements.txt`.

---

## How to build and run the PC port

```powershell
python tools/pcbuild.py             # after editing pc/*.c: recompiles only the changed files
```

```powershell
python tools/pcbuild.py --lift      # lift all of arm9 + ITCM + ov000..ov003 again (about 1 minute), then compile and link
```

### The game folder (`game/`)

`game/` is the runnable game and nothing else, like the other ports: `python tools/pcbuild.py` deploys `TFK_PC.exe` (stripped) and `SDL2.dll` into it. The original ROM is only needed once, to extract the assets:

| Path | What it is |
|---|---|
| `game/TFK_Launcher.exe` | Win32 launcher in the style of the original Prince of Persia (2008) launcher (`pc/launcher/launcher.c`, system DLLs only): Extract Game Assets (file dialog or drag and drop a `.nds`, progress bar) / Launch the game! / Settings (Graphics, Audio, Controls tabs; Default / OK / Cancel) / Quit. The backgrounds are bitmap resources in `pc/launcher/assets/`, extracted from the original launcher's `local.dll` by `tools/make_launcher_assets.py`. |
| `game/TFK_PC.exe`, `game/SDL2.dll` | The port (deployed by `pcbuild.py`). The only non-system dependency is `SDL2.dll`; the C runtime is the system `msvcrt.dll`. Nothing outside `game/` is needed at run time. |
| `game/config.ini` | Written by the launcher, read by the game: `[Display] Fullscreen, WindowScale (1-4), SmoothScaling`, `[Audio] Volume (0-100), RemasterAudio (0/1), AudioWidth, AudioReverb, AudioBright, AudioDenoise` (see docs/DECOMP.md "Audio remaster"). `game/data/audio_hd/waves.hd` is the remastered wave bank built after extraction (`TFK_PC.exe --remaster-audio` rebuilds it). |
| `game/data/` | Assets extracted from the ROM: `arm9.bin itcm.bin dtcm.bin`, `header.bin banner.bin y9.bin fnt.bin`, `overlays/`, `files/` (every NitroFS file as a loose, editable file: `2d/`, `3d/`, `sound/`, `localization/`, ...) and `manifest.txt`. At start-up the exe assembles the virtual game card from these (file sizes may change: the FAT is rebuilt), so edited or replaced files are picked up without repacking. About 40 MB. |
| `game/saves/tfk.sav` | Save data (`PC_SAVE=path` to change; delete it to see the language menu again). |

```powershell
game\TFK_PC.exe --extract "<your .nds>"   # once (about 30 s); no BIOS/firmware needed
game\TFK_PC.exe                                                                                       # play
```

Normal use: run `game\TFK_Launcher.exe`, click **Extract Game Assets from ROM...** once (or just **Launch the game**, which asks for the ROM when the data is missing), then play. Without the launcher: if `game/data/` is missing, starting the exe extracts from a `.nds` placed next to it, or opens a file dialog asking for the ROM. `--game-dir <dir>` / `PC_GAMEDIR` select another game folder. The exe opens a window by default; `PC_HEADLESS=1` runs without one (tests). Extraction details: ARM9 is BLZ-decompressed and split into main/ITCM/DTCM using the module parameters (the 2 KB secure area stays encrypted as in the ROM; it is never executed, the code is lifted), overlays are kept exactly as stored (the game decompresses them itself).

Window controls: arrows = D-pad, X = A, Z = B, V = X, C = Y, Q = L, W = R, Enter = Start, Right Shift / Backspace = Select, Esc = quit; any SDL game controller; left mouse button on the lower screen = stylus. The keys that control the prince directly are listed in `README.md`.

### Growing HD coverage (capture, then bake)

The game never runs the neural net itself. With `CaptureMisses=1` in `game/config.ini` (or `PC_CAPTURE=1`) it writes what has no HD version yet to `game/data/capture/` as it appears: 3D textures, and, at render scale 2x or higher, sprites and background blocks (level backdrops such as sky, mountains and dunes). Play through the game, then bake with the venv (torch + CUDA); entries that are already baked are skipped, so this can follow every session. `<weights>` is the `RealESRGAN_x4plus_anime_6B.pth` file, which is not part of the repository.

```powershell
tools/venv/Scripts/python.exe -I tools/bake_captured.py --model "<weights>"   # textures -> tex.pack.hd, sprites -> textures_hd/sprites/
```

```powershell
tools/venv/Scripts/python.exe -I tools/bake_blocks.py 2 --model "<weights>"   # background blocks of render scale 2 -> blocks_2x.pack.hd
```

`python tools/harvest.py --model "<weights>"` captures without playing (scripted headless sessions at 2x from a save, see its help) and then runs `bake_captured.py`; it does not run `bake_blocks.py`. Compressed 3D textures (DS format 5) have no HD path: they are neither captured nor replaced.

### Headless testing and debugging (environment variables)

`python tools/playtest.py <scenario>` plays a scripted session headless and saves screenshots (see its help). Never run the exe with `--game-dir .` from the workspace root (it would extract a second copy of the data there). With `PC_DET` set, screenshots and the stop frame fall on exact frames and two runs give identical pictures and audio (add `PC_RTC=<seconds>` and `PC_NOINTERP=1`).
| Variable | Effect |
| :--- | :--- |
| `PC_SECS=n` | Run n seconds then exit (default 8 without a window). |
| `PC_SHOT=file.ppm`, `PC_SHOTS=f1,f2,..` + `PC_SHOTDIR=dir` | Save both screens at exit / at the given frame numbers. |
| `PC_SCRIPT="600-610:a,700-760:d"`, `PC_TOUCH="800-840:128,22"` | Scripted buttons (a b x y s e u d l r q w) and stylus by frame number. |
| `PC_DET=n` | Deterministic time: one VBlank per n guest loads. `PC_RTC=s` fixes the clock chip. `PC_TIMESCALE=n` speeds the emulated clock up. |
| `PC_TRACE_CARD/FS/TP/IPC/SND/GX/OS/IRQ/TMR/TICK/MATH/TOUCH=1` | Log that subsystem (`tools/cardlog.py` names ROM files in the card trace). |
| `PC_TRACE_FN=addr,addr` | Log arguments of guest functions. `PC_WATCH=addr` / `PC_WATCHR=addr,len` watch writes / count reads. |
| `PC_WATCHR_LOG=n`, `PC_WATCHR_FROM=frame` | With `PC_WATCHR`: print who read the range (last function entries), first n reads from that frame. |
| `PC_WATCHW=lo,len` (hex) | Print who writes into the range (last function entries). `PC_WATCHW_LOG=n` limits the writes printed (default 8), `PC_WATCHW_FROM=frame` sets the start, `PC_WATCHW_NZ=1` skips writes of zero. |
| `PC_NOTEXT=1` | Do not redraw the game's text with the Windows fonts (also `RecoverText=0` in `game/config.ini`; `textrun.c`). `PC_TRACE_TEXT=1` prints every text run and what it decoded to. |
| `PC_PCM=file`, `PC_TRACE_NOTES=frame`, `PC_TRACE_MIX=1`, `PC_NOAUDIO=1` | Sound: dump the mix as raw s16 stereo (48000 Hz remastered / 32768 Hz original) (headless), note-on trace, active-channel trace, disable the SDL audio device. |
| `PC_GXDUMP=frame` | List the 3D polygons (attr, texture format, bbox) of the first frame at/after it. |
| `PC_RING_FRAMES=1` | With `PC_RING_FILE`: VBlank markers (`0xf0000000\|frame`) in the function ring, for per-frame diffs. |
| `PC_TRAP_BAD=1` (+ `PC_DUMP`, `PC_DUMPFILE`, `PC_DUMPLEN`) | Stop on a wild pointer; dump registers and memory. |
| `PC_RING_FILE=file` | Write the function-entry trace; read it with `tools/ringsummary.py` / `ringnames.py`. |
| `PC_THREADS=1`, `PC_OAMDUMP=1`, `PC_VRAMDUMP=prefix` | Dump guest threads, sprite tables / display registers, video memory. |

## How to work on the matching decompilation

```powershell
python tools/setup_decomp.py --rom "<your .nds>"           # once: needs dsd, CodeWarrior, the Nitro SDK and an ARM7 BIOS
```

```powershell
python tools/mwbuild.py onyx/                               # compile decomp/src/onyx/*.cpp with CodeWarrior
python tools/cmpobj.py onyx/g001_tu001-002                  # per-function byte comparison of one unit
python tools/coverage.py                                    # coverage table for main, ov000-ov003, arm7
python tools/gen_trivial.py && python tools/gen_prune.py    # regenerate / prune decomp/generated
python tools/twins.py --dry                                 # byte-identical twin functions still unmatched
```
Details of every method, quirk and measurement are in `docs/DECOMP.md`.

---

## Rules and hygiene

1. **Keep the root clean.** Only the documents, `objdiff.json`, `requirements.txt`, the dot files, the directories above (and your ROM, if you keep it here) live in the root. No loose screenshots, logs, dumps or scripts: those go to `scratch/`.
2. **Never edit generated output.** `build/` (lifted code, `build/generated/`) and `decomp/generated/` are rewritten by tools; change the tool (`lift.py`, `gen_structs.py`, `gen_trivial.py`) or the hand written source instead.
3. **`extract/` and `third_party/` are read-only.** Re-run `dsd extract` rather than editing extracted files.
4. **Overrides over edits.** Change game behaviour by registering a replacement for a guest function (`pc/hle.c`, `hle_register(SYM_name, fn)`), not by patching `lifted_*.c`.
5. **Verify lifter changes.** After touching `tools/lift.py` run `tools/lift_fuzz.py` and a `tools/lift_test.py` sample; whole-function tests found real bugs (computed jumps into straight-line code, flag handling) that boot tests alone did not.
6. **Log findings in `docs/DECOMP.md`** (what, why, how it was measured), and keep this guide in step when directories or commands change.
7. **Commit before large changes.** The tree is a git repository (`git log` has the history). Ignored folders (`game/`, `scratch/`, ...) have no history: move things there to `scratch/` before deleting anything that was not generated.

## Reverse-engineering and test tools (added with the controls work)
| Tool | Use |
|---|---|
| `config/names/functions.txt`, `structs.txt` | names and field layouts of the game's own functions / objects (single source) |
| `tools/disarm.py` | disassemble by name or address with names, field labels, callers |
| `tools/ringnames.py` | function-entry trace with names |
| `tools/gen_structs.py` | structs.txt -> `build/generated/game_structs.h` (run by `pcbuild.py`) |
| `tools/playtest.py` | fast deterministic scripted play-through (scenario files), screenshots, hero state log |
| `PC_TRACE_HERO`, `PC_TRACE_ACTION`, `PC_DET`, `PC_STOP_FRAME`, `PC_HERO_DUMP` | runtime debug switches (see docs/DECOMP.md) |

## Diagnostics and generated clutter (added 2026-11-17)
* Diagnostic traces and dumps are off by default. `PC_DIAG=1` (or `Diagnostics=1` in `game/config.ini`) writes them into `game/`; `PC_OVERLAY=1` / `DebugOverlay=1` labels the boss arena screens. Delete `game/*_trace.txt`, `game/ramdump/`, `game/dualdump/` and `game/vram_mode2_*.ppm` when finished; `TFK_harvest.exe` is a copy of the game made by `tools/harvest.py` and may be deleted at any time.
* `music_mappings.csv` (project root) is the research table behind `config/audio/music_tracks.csv` (see `docs/AUDIO_REMASTER_SUMMARY.md`); the C++ toolchain on this machine lives in a shared folder named by `CPP_DEPS_DIR`.
