# Prince of Persia: The Fallen King (PC Port) - Remastered Audio System Summary

This document summarizes the complete overhaul, reverse engineering, audio stream architecture, and track-by-track master audio restoration completed for the Prince of Persia: The Fallen King PC port.

Neither the source audio nor the finished masters (`game/data/audio_hd/music_masters/`) are part of the repository.

### Source files

The `Base` and `DLC` WAV files come from Prince of Persia (2008). They were decoded with DecUbiSndGui 0.81 from these two archives:

| Folder | Archive | Archive location |
|---|---|---|
| `Base/` | `DataPC_StreamedSounds.forge` | The installed game's folder |
| `DLC/` | `DataPC_StreamedSounds_dlc.forge` | The game's DLC |

`Base` and `DLC` are only the folder names used to sort the two sets. A layered stream has one file per layer (`WAV_8_L1.wav` to `WAV_8_L5.wav`). A `_FULL_MIX` name in the table below means the stream's layers mixed together; the masters made from `WAV_30`, `WAV_31` and `WAV_32` are the plain sum of their layers apart from the volume.

`TFK/Stereo/` does not come from these archives. It holds The Fallen King's own DS tracks, made stereo with Audacity's pseudo-stereo plugin.

---

## 1. Problem Statement & Historical Context

During early PC port audio tests, the music streaming suffered from several critical issues:
1. **Severe Choppiness & Audio Glitching**:
   - The initial stream system attempted to infer background music playback by intercepting ROM/Card reads (`pc_snd_notify_stream_read`).
   - Every sound effect, UI graphic, or level chunk read from the virtual card caused false-positive stream restarts and buffer underruns, creating severe stuttering, cracking, and random track switching.
2. **Loop Point & Intro Desynchronization**:
   - Tracks with distinct intro sections (e.g., `Boss_Fight`, `World_3`, `World_1`) were restarting at sample `0` on each loop wrap rather than at their designated loop start offsets, replaying the intro repeatedly and producing jarring musical discontinuities.
3. **Audio Quality Disparity & Missing Masters**:
   - The original Nintendo DS game used 4-bit ADPCM mono/low-rate streams (mostly 11,141 Hz and 8,056 Hz).
   - Several tracks needed precise stem reconstruction or stem subtraction to match the in-game arrangements, using the streamed audio of Prince of Persia (2008) (see [Source files](#source-files)).

---

## 2. Core Engine Architecture Overhaul

### A. Direct Engine BGM Hooking (`SYM_func_020884b8`)
- Removed the fragile Card ROM read interceptor from [`pc/card.c`](../pc/card.c).
- Implemented clean high-level hook intercept in [`pc/hle.c`](../pc/hle.c):
  ```c
  SYM_func_020884b8:
      pc_snd_start_bgm(c->r[1]);
  ```
  The game engine directly passes the exact SDAT stream resource ID in register `R1`. This eliminated 100% of false positives, sound effect interference, and stutter.

### B. Sample-Accurate Streaming & Loop Wrap Engine (`pc/sound.c`)
- Implemented native 48 kHz 16-bit stereo PCM streaming directly into the audio mixer bus in [`pc/sound.c`](../pc/sound.c).
- Added `loop_start_frame` to the `MasterTrack` table. On stream loop wrap:
  ```c
  if (hd_music_pos >= t->total_frames) {
      hd_music_pos = t->loop_start_frame; // Preserves intro; loops only the body
  }
  ```
- **Shared Memory Cache**: SDAT resource IDs that share identical master files (e.g., `World_End` IDs 218, 238, 293) share a single decoded in-memory PCM buffer, avoiding redundant disk I/O and RAM usage.

---

## 3. Custom Stem Engineering & Audio Polish

Per interactive auditioning and user feedback, custom stem mixing was applied to resolve instrumentation discrepancies:

1. **`Main_Dialouge_II` (STRM ID 301 / `RESno301`)**:
   - Derived from `Base/WAV_843_L*.wav` at offset **38.882s**.
   - Custom blended stems: **`L3`** (solo woodwind melody) + **`L2`** (percussion) + **`L5`** (rhythm backing) to match the DS cutscene instrumentation.
2. **`World_4_III` (STRM IDs 223 & 289 / `RESno223`, `RESno289`)**:
   - Replaced previous mismatched candidate (`WAV_1035`) with **`WAV_836`** stems.
   - Built a seamless 2-bar loop repeat (0:00 to 4.49s, exactly 215,626 samples per phrase) using **`L1 + L2`** (drums + harmony) while excluding **`L3`** (violin stem) to prevent the violin entry.
3. **`World_1_III` (STRM IDs 236 & 259 / `RESno236`, `RESno259`)**:
   - Extracted from `WAV_8`.
   - Applied stem subtraction: **`WAV_8_L4 - WAV_8_L2`** to remove extra percussion/rhythm clutter and isolate the clean lead.
4. **`World_1` (STRM ID 239 / `RESno239`)**:
   - Extracted from `WAV_8` at offset 11.15s.
   - Applied stem subtraction: **`WAV_8_L5 - WAV_8_L3`** to eliminate unwanted extra percussion.
5. **`Unused` (STRM ID 35 / `RESno35`)**:
   - Resampled directly from `TFK/Stereo/Unused.wav` to 48 kHz stereo (392,552 frames, loop point at frame 183,848 / 3.83s).

---

## 4. Master Audio Track Mapping Reference

All 38 SDAT STRM stream entries and their 29 unique 48 kHz stereo master files in `game/data/audio_hd/music_masters/`:

| STRM ID | SDAT Symbol | Track Name | Active 48 kHz Master File | Duration / Loop Point | Original Source File(s) | Stem Derivation Notes |
| :---: | :--- | :--- | :--- | :---: | :--- | :--- |
| **35** | `RESno35` | Unused | `Unused_master.wav` | 8.18s *(loop @ 3.83s)* | `TFK/Stereo/Unused.wav` | Direct 48 kHz stereo resample |
| **70** | `RESno70` | Main | `Main_master.wav` | 146.38s *(no loop)* | `Base/WAV_843_L5.wav` | Stem Layer 5 @ 1.02s |
| **218** | `RESno218` | World_End | `World_End_master.wav` | 22.42s *(loop @ 3.19s)* | `Base/WAV_1032.wav` | Full mix @ 9.75s |
| **220** | `RESno220` | World_3 | `World_3_master.wav` | 25.66s *(loop @ 6.47s)* | `Base/WAV_452_L2.wav` | Stem Layer 2 @ 16.07s |
| **223** | `RESno223` | World_4_III | `World_4_III_master.wav` | 14.40s *(no loop)* | `Base/WAV_836_L1 + L2` | 2-bar loop repeat (0:00 to 4.49s, no violin) |
| **224** | `RESno224` | Betrayal | `Betrayal_master.wav` | 15.58s *(loop @ 1.19s)* | `Base/WAV_843_L3.wav` | Stem Layer 3 @ 83.50s |
| **226** | `RESno226` | World_2 | `World_2_master.wav` | 22.54s *(loop @ 1.28s)* | `Base/WAV_10_FULL_MIX.wav` | Full mix @ 0.00s |
| **228** | `RESno228` | World_4_II | `World_4_II_master.wav` | 20.04s *(no loop)* | `Base/WAV_30_FULL_MIX.wav` | Full mix @ 0.00s |
| **236** | `RESno236` | World_1_III | `World_1_III_master.wav` | 14.40s *(no loop)* | `Base/WAV_8_L4 - WAV_8_L2` | Stem subtraction L4 - L2 @ 0.00s |
| **237** | `RESno237` | Boss_Fight | `Boss_Fight_master.wav` | 27.32s *(loop @ 14.50s)* | `Base/WAV_8_L4.wav` | Stem Layer 4 @ 0.00s (with intro) |
| **238** | `RESno238` | World_End | `World_End_master.wav` | 22.42s *(loop @ 3.19s)* | `Base/WAV_1032.wav` | Full mix @ 9.75s |
| **239** | `RESno239` | World_1 | `World_1_master.wav` | 28.84s *(loop @ 3.28s)* | `Base/WAV_8_L5 - WAV_8_L3` | Stem subtraction L5 - L3 @ 11.15s |
| **255** | `RESno255` | Boss_Fight | `Boss_Fight_master.wav` | 27.32s *(loop @ 14.50s)* | `Base/WAV_8_L4.wav` | Stem Layer 4 @ 0.00s (with intro) |
| **259** | `RESno259` | World_1_III | `World_1_III_master.wav` | 14.40s *(no loop)* | `Base/WAV_8_L4 - WAV_8_L2` | Stem subtraction L4 - L2 @ 0.00s |
| **267** | `RESno267` | World_1_II | `World_1_II_master.wav` | 28.87s *(loop @ 3.65s)* | `Base/WAV_1031.wav` | Full mix @ 42.91s |
| **276** | `RESno276` | World_5_II | `World_5_II_master.wav` | 29.86s *(loop @ 2.52s)* | `Base/WAV_1031.wav` | Full mix @ 45.60s |
| **278** | `RESno278` | World_2_II | `World_2_II_master.wav` | 20.00s *(no loop)* | `Base/WAV_31_FULL_MIX.wav` | Full mix @ 0.00s |
| **279** | `RESno279` | World_3_III | `World_3_III_master.wav` | 20.00s *(no loop)* | `Base/WAV_32_FULL_MIX.wav` | Full mix @ 0.00s |
| **280** | `RESno280` | Puzzle_II | `Puzzle_II_master.wav` | 4.80s *(no loop)* | `Base/WAV_1035_FULL_MIX.wav` | Full mix @ 5.57s |
| **281** | `RESno281` | World_3_II | `World_3_II_master.wav` | 20.76s *(loop @ 6.38s)* | `Base/WAV_8_L5.wav` | Stem Layer 5 @ 0.00s |
| **282** | `RESno282` | Puzzle_III | `Puzzle_III_master.wav` | 9.19s *(no loop)* | `Base/WAV_1031.wav` | Full mix @ 44.21s |
| **283** | `RESno283` | World 3_Mid | `World 3_Mid_master.wav` | 32.00s *(no loop)* | `DLC/WAV_1_L2 + L3` | DLC Stems L2+L3 *(also Base WAV_850)* |
| **289** | `RESno289` | World_4_III | `World_4_III_master.wav` | 14.40s *(no loop)* | `Base/WAV_836_L1 + L2` | 2-bar loop repeat (0:00 to 4.49s, no violin) |
| **290** | `RESno290` | World_5 | `World_5_master.wav` | 34.04s *(loop @ 4.04s)* | `Base/WAV_8_L1.wav` | Stem Layer 1 @ 2.41s |
| **291** | `RESno291` | World_5_III | `World_5_III_master.wav` | 25.41s *(no loop)* | `Base/WAV_8_L1.wav` | Stem Layer 1 @ 104.03s |
| **292** | `RESno292` | Puzzle_III | `Puzzle_III_master.wav` | 9.19s *(no loop)* | `Base/WAV_1031.wav` | Full mix @ 44.21s |
| **293** | `RESno293` | World_End | `World_End_master.wav` | 22.42s *(loop @ 3.19s)* | `Base/WAV_1032.wav` | Full mix @ 9.75s |
| **294** | `RESno294` | World 4 | `World 4_master.wav` | 32.00s *(no loop)* | `DLC/WAV_1_L1.wav` | DLC Stem Layer 1 *(also Base WAV_850)* |
| **295** | `RESno295` | World_6 | `World_6_master.wav` | 32.00s *(no loop)* | `Base/WAV_454_FULL_MIX.wav` | Full mix @ 0.00s *(also DLC WAV_1_L4)* |
| **300** | `RESno300` | Main_Dialouge | `Main_Dialouge_master.wav` | 34.28s *(loop @ 1.64s)* | `Base/WAV_843_L4.wav` | Stem Layer 4 @ 5.20s |
| **301** | `RESno301` | Main_Dialouge_II | `Main_Dialouge_II_master.wav` | 16.77s *(loop @ 0.82s)* | `Base/WAV_843_L2 + L3 + L5` | Custom stem mix @ 38.88s |
| **302** | `RESno302` | Final_Boss | `Final_Boss_master.wav` | 32.00s *(no loop)* | `Base/WAV_850.wav` | Clean mix @ 0.09s |
| **303** | `RESno303` | Puzzle | `Puzzle_master.wav` | 9.59s *(no loop)* | `Base/WAV_420.wav` | Full mix @ 11.98s |
| **304** | `RESno304` | Dialouge | `Dialouge_master.wav` | 9.59s *(no loop)* | `Base/WAV_28_L2.wav` | Stem Layer 2 @ 0.00s |
| **307** | `RESno307` | World_4_Dialouge | `World_4_Dialouge_master.wav` | 9.60s *(no loop)* | `Base/WAV_28_L2.wav` | Stem Layer 2 @ 75.14s |
| **308** | `RESno308` | Betrayal | `Betrayal_master.wav` | 15.58s *(loop @ 1.19s)* | `Base/WAV_843_L3.wav` | Stem Layer 3 @ 83.50s |
| **309** | `RESno309` | World 4 | `World 4_master.wav` | 32.00s *(no loop)* | `DLC/WAV_1_L1.wav` | DLC Stem Layer 1 *(also Base WAV_850)* |
| **347** | `RESno347` | Dialouge | `Dialouge_master.wav` | 9.59s *(no loop)* | `Base/WAV_28_L2.wav` | Stem Layer 2 @ 0.00s |

---

## 5. Summary of Deliverables & Project Files

1. **Spreadsheet Mapping File**:
   - [`music_mappings.csv`](../music_mappings.csv) - 38 rows containing SDAT symbols, extracted DS audio paths, deployed 48 kHz master paths, durations, loop points, exact stem origins, derivation notes, and user verification comments.
2. **Master Audio Bank**:
   - `game/data/audio_hd/music_masters/` - 29 active 48 kHz studio master WAV files loaded dynamically at runtime.
3. **Core Engine Files**:
   - [`pc/hle.c`](../pc/hle.c) - Direct BGM trigger on `SYM_func_020884b8`.
   - [`pc/sound.c`](../pc/sound.c) - 48 kHz float mixer with sample-accurate loop wrapping and intro retention.
   - [`pc/card.c`](../pc/card.c) - Cleaned of card-read music notifications.
4. **Compiled Game Executable**:
   - `game/TFK_PC.exe` - Rebuilt native PC binary.

---

## 6. How the masters were found, and what was discarded (2026-11-17)

* **Method.** For each STRM stream the Ubisoft 2008 archives (`Base/WAV_n.wav` and its stem layers `_L1`, `_L2`, ..., the `DLC` folder, `TFK/Stereo/`, the GOG soundtrack) were searched by comparing spectra, envelopes and chroma of the DS stream against every candidate (`fft_corr_843.py`, `fast_find_843.py`, `find_all_peaks_843.py`, `envelope_match_843.py`, `chroma_match_843.py`, `analyze_spectra.py`, `solve_stereo_layers.py`, `test_layer_combos.py`), then auditioned against the game. The result of that work is the table in section 4 (source file, offset, stem recipe per track) and `music_mappings.csv`; those two and `game/data/audio_hd/music_masters/` are the single source of truth.
* **Pipeline that stays.** `tools/train_tfk_audio.py` (neural DS-to-hi-fi model, writes `game/tfk_audio_model.bin`), `config/audio/music_tracks.csv` (which master plays for which track, with its loop point; `tools/pcbuild.py` copies it to `game/data/audio_hd/`, the game reads it and takes each length from the WAV header), `tools/compare_masters.py`, `tools/fix_masters.py` (both take `--input-dir <the game's stereo soundtrack WAVs>`). The correlation scripts named above are now in `archive/audio_experiments/`.
* **Discarded.** The exploration material in `scratch/` was deleted on 2026-11-17 at the owner's request, about 1.2 GB: candidate and preview WAVs (`in_game_matched_trims`, `w43_*`, `w1_previews`, `world_end_wav8_candidates`, `betrayal_candidates`, `puzzle_candidates`, `combat_previews`, `res301_previews`, `world_3_analysis`), the STFT U-Net experiment (`train_remaster_net.py`, `model_stft_unet.py`, `best_remaster_model.pt`, `train_pairs/`, `neural_remaster_eval/`) which is not used at run time, and the one-off matching / stem scripts. To redo or change a track: run the correlation tools above (adjust their paths) against the 2008 archives, write the new master to `game/data/audio_hd/music_masters/`, update the table in section 4 and `music_mappings.csv`.
