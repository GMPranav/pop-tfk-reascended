# Setup guide

From a fresh clone to a fully set up workspace. Run all commands in PowerShell from the repository root.

| Part | Needed for | Section |
|---|---|---|
| Build the port | Playing | [1](#1-install-the-tools) to [5](#5-play) |
| HD music | Optional: replacement music | [6](#6-optional-hd-music) |
| Neural texture packs | Optional: better looking textures and backgrounds | [7](#7-optional-neural-texture-packs) |
| Matching decompilation | Optional: working on `decomp/` | [8](#8-optional-matching-decompilation) |
| Tests and contributing | Changing the code | [9](#9-working-on-the-code) |

## 1. Install the tools

- **Windows 10 or 11, 64-bit**, on a CPU with AVX2.
- **Git**.
- **Python 3.11**, 64-bit (`python --version`).
- **MinGW-w64 gcc** with `windres` and `strip`. The tested toolchain is [w64devkit](https://github.com/skeeto/w64devkit/releases). The build looks for it in this order:
  1. `tools/w64devkit/` in the repository (so that `tools/w64devkit/bin/gcc.exe` exists);
  2. a `w64devkit` folder inside the folder named by the `CPP_DEPS_DIR` environment variable;
  3. gcc on `PATH`.

To use a shared toolchain folder, set the variable once, then open a new terminal:

```powershell
setx CPP_DEPS_DIR "C:\path\to\folder-that-contains-w64devkit"
```

SDL2 is already included (`third_party/SDL2`). No DS BIOS or firmware is needed to build or play.

## 2. Get the code

```powershell
git clone https://github.com/GMPranav/pop-tfk-reascended "TFK PC Port"
```

```powershell
cd "TFK PC Port"
```

## 3. Get your ROM ready

You need your own dump of the **USA release** (game code `CP5E`). The expected checksums are:

- SHA-1 `6d0ad285af2f7c649ec20f85e7fd0f253f1db2c5`
- CRC32 `9b1a5290`

The file can be anywhere and have any name; it is only read. Check it with:

```powershell
Get-FileHash -Algorithm SHA1 "C:\path\to\your game.nds"
```

## 4. Build

```powershell
python -m pip install -r requirements.txt
```

```powershell
python tools/bootstrap.py --rom "C:\path\to\your game.nds"
```

Instead of `--rom` you can set the `TFK_ROM` environment variable. The script checks the ROM and the tools, writes the program images into `extract/`, translates the game code to C, builds, and unpacks the game data. Afterwards:

| Path | Contents |
|---|---|
| `game/TFK_PC.exe` | The port |
| `game/TFK_Launcher.exe` | Launcher and settings |
| `game/data/` | Game data unpacked from your ROM |

### Generate the HD graphics

The bootstrap step does not generate the HD graphics. Either start `game\TFK_Launcher.exe` and click **Extract Game Assets** (it asks for the ROM again and does everything), or run these (about a minute in total, about 150 MB):

```powershell
game\TFK_PC.exe --remaster-textures | Out-Host
```

```powershell
game\TFK_PC.exe --remaster-2d 2 | Out-Host
```

```powershell
game\TFK_PC.exe --remaster-audio | Out-Host
```

`| Out-Host` makes PowerShell wait for the program and show its messages. The number after `--remaster-2d` is the render scale (2 to 4); run it again if you change the 3D resolution (the launcher offers to). The sound effect bank is also built by the game itself when it is missing.

## 5. Play

```powershell
game\TFK_Launcher.exe
```

or start `game\TFK_PC.exe` directly. Controls are listed in the [README](README.md#controls). Settings are stored in `game/config.ini`, the save in `game/saves/tfk.sav` (a new save starts with the language menu).

After pulling new code or editing `pc/`, rebuild (close the game first, or the new `.exe` cannot be copied into `game/`):

```powershell
python tools/pcbuild.py
```

After editing the lifter (`tools/lift.py`), translate the game code again:

```powershell
python tools/pcbuild.py --lift
```

## 6. Optional: HD music

The port can replace the game's streamed music with 48 kHz stereo versions. These files are **not included**, and there is no script that creates the whole set. Without them the game plays its own music.

- Put the WAV files (48 kHz, 16-bit stereo) into `game/data/audio_hd/music_masters/`.
- [config/audio/music_tracks.csv](config/audio/music_tracks.csv) says which file replaces which track, with the loop points. `pcbuild.py` copies it to `game/data/audio_hd/`.
- Switch **Remastered audio** on in the launcher.

How the existing set was made, track by track: [AUDIO_REMASTER_SUMMARY.md](docs/AUDIO_REMASTER_SUMMARY.md).

## 7. Optional: neural texture packs

These replace the generated HD graphics with versions upscaled by RealESRGAN. The game never runs the network itself: you bake `.pack.hd` files once, and the game prefers them. Generate the HD graphics (section 4) first; the bake scripts write into the folders that step creates.

### Environment

An NVIDIA GPU with CUDA is recommended. The asset scripts use their own Python environment, `tools/venv`:

```powershell
python -m venv tools/venv
```

```powershell
tools/venv/Scripts/python.exe -m pip install torch==2.6.0 torchvision==0.21.0 --index-url https://download.pytorch.org/whl/cu124
```

```powershell
tools/venv/Scripts/python.exe -m pip install numpy opencv-python pillow
```

Download the model weights `RealESRGAN_x4plus_anime_6B.pth` from the [Real-ESRGAN releases](https://github.com/xinntao/Real-ESRGAN/releases/tag/v0.2.2.4) and keep the file anywhere. Below, `<weights>` is its path.

### Bake the whole game in advance

3D textures: export them as pictures, upscale them, then pack them.

```powershell
python tools/export_images.py
```

```powershell
tools/venv/Scripts/python.exe -I tools/upscale_all_anime_esrgan.py --model "<weights>"
```

```powershell
tools/venv/Scripts/python.exe -I tools/bake_tex_hd_anime_esrgan.py
```

Full-screen pictures, menu and map backgrounds (the number is the render scale):

```powershell
tools/venv/Scripts/python.exe -I tools/bake_hd2d_anime_esrgan.py 2 --model "<weights>"
```

### Capture what is still missing while playing

Sprites and level backgrounds are not covered above. Set `CaptureMisses=1` under `[Display]` in `game/config.ini` (render scale 2 or higher), play, then bake what was written to `game/data/capture/`. Entries that are already baked are skipped, so this can be repeated after every session.

```powershell
tools/venv/Scripts/python.exe -I tools/bake_captured.py --model "<weights>"
```

```powershell
tools/venv/Scripts/python.exe -I tools/bake_blocks.py 2 --model "<weights>"
```

To capture without playing, `tools/harvest.py` runs scripted sessions from a save file and then runs `bake_captured.py` (not `bake_blocks.py`):

```powershell
python tools/harvest.py --save game/saves/tfk.sav --model "<weights>"
```

## 8. Optional: matching decompilation

The decompilation rebuilds parts of the original program with the original compiler and compares them byte for byte. The port does not need it.

### Tools you supply

None of these are part of the repository. The Nitro SDK, CodeWarrior and the BIOS are proprietary: use copies you are entitled to use.

| Put it here | What | Tested version |
|---|---|---|
| `tools/bin/dsd.exe` | [ds-decomp](https://github.com/AetiasHax/ds-decomp/releases) | 0.12.1 |
| `tools/bin/objdiff.exe` | [objdiff](https://github.com/encounter/objdiff/releases), optional viewer for differences | 3.8.3 |
| `tools/mwcc_extract/mwccarm/2.0/sp2/mwccarm.exe` | CodeWarrior for DS | 2.0 sp2 |
| `tools/mwcc_extract/mwccarm/license.dat` | Its license file | |
| `tools/nitrosdk_extract/` | Nitro SDK source tree | 4.2 (patch plus, 2008-01-18) |
| `firmware/biosnds7.rom` | ARM7 BIOS dumped from your console (or pass `--bios7`) | |

### Set up

`dsd` extracts the whole ROM into `extract/`. If you have already run `bootstrap.py`, that folder holds only the few images it wrote (there is no `extract/config.yaml`); delete it first. The port builds from either version.

```powershell
Remove-Item -Recurse -Force extract
```

```powershell
python tools/setup_decomp.py --rom "C:\path\to\your game.nds"
```

CodeWarrior cannot handle include paths with spaces. If the repository's path contains one, the script creates a directory junction without spaces that points at the repository (`<drive>:\tfk-decomp`, or the folder given with `--junction`). To remove it later use `cmd /c rmdir <junction>`; never delete it recursively, that would delete the repository's files.

### Build and compare

```powershell
python tools/mwbuild.py
```

```powershell
python tools/coverage.py
```

`mwbuild.py` takes name fragments to build only some units (`python tools/mwbuild.py onyx/`). `cmpobj.py` compares one unit function by function:

```powershell
python tools/cmpobj.py onyx/g001_tu001-002
```

### Regenerating the generated code

`decomp/generated/` is committed, so this is only needed after changing the generator. The list of functions to leave out (`out/gen_fail.txt`) is not committed; the first run rebuilds it. Run these in order:

```powershell
python tools/gen_trivial.py
```

```powershell
python tools/mwbuild.py
```

```powershell
python tools/gen_prune.py
```

```powershell
python tools/gen_trivial.py
```

```powershell
python tools/mwbuild.py
```

With an unchanged generator, `git diff decomp` is then empty. Methods and quirks are described in [DECOMP.md](docs/DECOMP.md).

## 9. Working on the code

The [workspace guide](WORKSPACE_GUIDE.md) describes the folders, the source files, the debug switches and the rules.

### Formatting and warnings

`pc/` builds with `-Wall -Wextra` without warnings and is formatted with clang-format. Install it into `tools/venv` (if you skipped section 7, create that first with `python -m venv tools/venv`):

```powershell
tools/venv/Scripts/python.exe -m pip install clang-format==23.1.5
```

Format after editing:

```powershell
tools/venv/Scripts/clang-format.exe -i (Get-ChildItem pc/*.c, pc/*.h -Exclude stb_*).FullName pc/launcher/launcher.c
```

### Scripted play

`tools/playtest.py` plays a scenario headless and saves screenshots (its help lists the commands):

```powershell
New-Item -ItemType Directory -Force scratch; Set-Content -Encoding ascii scratch/smoke.txt "new_game", "wait 30", "shot start", "end"
```

```powershell
python tools/playtest.py scratch/smoke.txt
```

The screenshot is `scratch/playtest/start.png`. To check that a change keeps behaviour identical, run the game with `PC_DET=30000`, `PC_RTC=1000000000` and `PC_NOINTERP=1`: two runs of the same build then give identical pictures and audio.

### Lifter tests

These compare the translated C with an emulated ARM CPU and additionally need [LLVM](https://github.com/llvm/llvm-project/releases) (`clang` and `lld` on `PATH`). Single instructions:

```powershell
python tools/lift_fuzz.py
```

Whole functions need a test library first:

```powershell
python tools/lift.py --out build/lift
```

```powershell
Copy-Item tools/lift_rt/rt.c, tools/lift_rt/rt.h build/lift
```

```powershell
Push-Location build/lift; clang -O0 -mno-stack-arg-probe -shared -nostdlib -fuse-ld=lld -w "-Wl,-noentry" -o lift.dll rt.c lifted.c; Pop-Location
```

```powershell
python tools/lift_test.py
```

## Troubleshooting

| Problem | Cause and fix |
|---|---|
| `bootstrap: gcc not found` | See section 1; after `setx`, open a new terminal. |
| `missing Python packages` | Run the `pip install` command the message shows. |
| The build cannot copy `TFK_PC.exe` | The game or the launcher is still running. |
| Textures look like the DS original | The HD graphics were not generated (section 4), or **HD textures** is off in the launcher. |
| `setup_decomp: extract/ holds only the images...` | Delete `extract/` and run it again (section 8). |
| CodeWarrior opens a license dialog | `tools/mwcc_extract/mwccarm/license.dat` is missing or invalid. |
| A bake script cannot write its `.pack.hd` file | Generate the HD graphics first (section 4). |
