import os
import sys
import struct
import wave
import json

import ndspy.soundArchive
import ndspy.soundSequence

# Standard IMA-ADPCM tables
INDEX_TABLE = [-1, -1, -1, -1, 2, 4, 6, 8, -1, -1, -1, -1, 2, 4, 6, 8]
STEP_TABLE = [
    7, 8, 9, 10, 11, 12, 13, 14, 16, 17,
    19, 21, 23, 25, 28, 31, 34, 37, 41, 45,
    50, 55, 60, 66, 73, 80, 88, 97, 107, 118,
    130, 143, 157, 173, 190, 209, 230, 253, 279, 307,
    337, 371, 408, 449, 494, 544, 598, 658, 724, 796,
    876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066,
    2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358,
    5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899,
    15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767
]

def decode_ima_adpcm_block(block_data):
    if len(block_data) < 4:
        return []
    predictor, index = struct.unpack('<hh', block_data[:4])
    index = max(0, min(88, index))
    samples = [predictor]

    for b in block_data[4:]:
        for nibble in [b & 0x0F, (b >> 4) & 0x0F]:
            step = STEP_TABLE[index]
            diff = step >> 3
            if nibble & 1: diff += step >> 2
            if nibble & 2: diff += step >> 1
            if nibble & 4: diff += step
            if nibble & 8: predictor -= diff
            else: predictor += diff

            predictor = max(-32768, min(32767, predictor))
            index = max(0, min(88, index + INDEX_TABLE[nibble]))
            samples.append(predictor)

    return samples

def write_wav(out_path, samples, sample_rate, channels=1):
    os.makedirs(os.path.dirname(out_path), exist_ok=True)
    with wave.open(out_path, 'wb') as wf:
        wf.setnchannels(channels)
        wf.setsampwidth(2)
        wf.setframerate(sample_rate)
        raw_pcm = struct.pack(f'<{len(samples)}h', *samples)
        wf.writeframes(raw_pcm)

def encode_vlq(value):
    buffer = [value & 0x7F]
    value >>= 7
    while value > 0:
        buffer.append((value & 0x7F) | 0x80)
        value >>= 7
    return bytes(reversed(buffer))

def write_midi_sequence(out_path, events):
    os.makedirs(os.path.dirname(out_path), exist_ok=True)
    track_bytes = bytearray()
    
    current_time = 0
    delta = 0

    for ev in events:
        ev_type = type(ev).__name__
        if ev_type == 'NoteSequenceEvent':
            # Note on
            track_bytes.extend(encode_vlq(delta))
            pitch = getattr(ev, 'type', 60)
            vel = getattr(ev, 'velocity', 100)
            track_bytes.extend([0x90, pitch, vel])
            
            # Note off after duration
            duration = getattr(ev, 'duration', 48)
            track_bytes.extend(encode_vlq(duration))
            track_bytes.extend([0x80, pitch, 0])
            delta = 0
        elif ev_type == 'InstrumentSwitchSequenceEvent':
            track_bytes.extend(encode_vlq(delta))
            inst = getattr(ev, 'instrumentID', 0)
            track_bytes.extend([0xC0, min(127, inst)])
            delta = 0
        elif ev_type == 'RestSequenceEvent':
            delta += getattr(ev, 'duration', 24)
        elif ev_type == 'TempoSequenceEvent':
            tempo_bpm = getattr(ev, 'tempo', 120)
            if tempo_bpm > 0:
                us_per_beat = int(60000000 / tempo_bpm)
                track_bytes.extend(encode_vlq(delta))
                track_bytes.extend([0xFF, 0x51, 0x03, (us_per_beat >> 16) & 0xFF, (us_per_beat >> 8) & 0xFF, us_per_beat & 0xFF])
                delta = 0
        elif ev_type == 'EndTrackSequenceEvent':
            break

    # End of track meta event
    track_bytes.extend(encode_vlq(delta))
    track_bytes.extend([0xFF, 0x2F, 0x00])

    # SMF Header (Format 0, 1 track, 480 ticks/quarter)
    header = struct.pack('>4sIHHH', b'MThd', 6, 0, 1, 480)
    track_header = struct.pack('>4sI', b'MTrk', len(track_bytes))

    with open(out_path, 'wb') as f:
        f.write(header)
        f.write(track_header)
        f.write(track_bytes)

def extract_all_audio():
    sdat_path = 'extracted/export/audio/sound_data.sdat'
    print(f"Loading Nitro SDAT: {sdat_path}...")
    sdat = ndspy.soundArchive.SDAT.fromFile(sdat_path)

    out_music_dir = 'extracted/export/audio/music'
    out_sfx_dir   = 'extracted/export/audio/sfx'
    out_midi_dir  = 'extracted/export/audio/midi'

    for d in [out_music_dir, out_sfx_dir, out_midi_dir]:
        os.makedirs(d, exist_ok=True)

    # -------------------------------------------------------------
    # 1. Extract Background Music Streams (STRM -> WAV)
    # -------------------------------------------------------------
    print("\n--- Phase 1: Extracting Background Music (STRM) ---")
    strms = [(n, s) for n, s in sdat.streams if s is not None]
    print(f"Found {len(strms)} BGM tracks.")

    music_count = 0
    for name, strm in strms:
        if not strm.channels or not strm.channels[0]:
            continue

        all_samples = []
        if strm.waveType == 2: # IMA-ADPCM
            for block in strm.channels[0]:
                all_samples.extend(decode_ima_adpcm_block(block))
        elif strm.waveType == 1: # 16-bit PCM
            for block in strm.channels[0]:
                for i in range(0, len(block)-1, 2):
                    all_samples.append(struct.unpack('<h', block[i:i+2])[0])
        elif strm.waveType == 0: # 8-bit PCM
            for block in strm.channels[0]:
                for b in block:
                    all_samples.append((b - 128) * 256)

        if all_samples:
            out_wav = os.path.join(out_music_dir, f"{name}.wav")
            write_wav(out_wav, all_samples, strm.sampleRate, channels=1)
            music_count += 1
            duration_sec = len(all_samples) / strm.sampleRate
            print(f"  Extracted Music: {name:15s} ({duration_sec:5.1f}s, {strm.sampleRate} Hz) -> {out_wav}")

    # -------------------------------------------------------------
    # 2. Extract Sound Wave Archives (SWAR -> WAV)
    # -------------------------------------------------------------
    print("\n--- Phase 2: Extracting Sound Wave Archives (SWAR) ---")
    sfx_count = 0
    for swar_name, swar in sdat.waveArchives:
        archive_dir = os.path.join(out_sfx_dir, swar_name)
        for w_idx, wave_obj in enumerate(swar.waves):
            samples = []
            if wave_obj.waveType == 2: # IMA-ADPCM
                samples = decode_ima_adpcm_block(wave_obj.data)
            elif wave_obj.waveType == 1: # 16-bit PCM
                for i in range(0, len(wave_obj.data)-1, 2):
                    samples.append(struct.unpack('<h', wave_obj.data[i:i+2])[0])
            elif wave_obj.waveType == 0: # 8-bit PCM
                for b in wave_obj.data:
                    samples.append((b - 128) * 256)

            if samples:
                out_wav = os.path.join(archive_dir, f"sample_{w_idx:03d}.wav")
                write_wav(out_wav, samples, wave_obj.sampleRate, channels=1)
                sfx_count += 1

        print(f"  Archive {swar_name:25s}: {len(swar.waves)} SFX samples extracted")

    # -------------------------------------------------------------
    # 3. Extract Sound Sequence Archive (SSAR -> MIDI)
    # -------------------------------------------------------------
    print("\n--- Phase 3: Extracting Sequence Events (SSAR -> MIDI) ---")
    midi_count = 0
    for ssar_name, ssar in sdat.sequenceArchives:
        ssar.parse()
        for seq_name, seq_obj in ssar.sequences:
            if not seq_name or not seq_obj or not getattr(seq_obj, 'parsed', False):
                continue
            first_ev = seq_obj.firstEvent
            if first_ev and first_ev in ssar.events:
                start_idx = ssar.events.index(first_ev)
                seq_events = []
                for ev in ssar.events[start_idx:]:
                    seq_events.append(ev)
                    if type(ev).__name__ == 'EndTrackSequenceEvent':
                        break

                if seq_events:
                    out_mid = os.path.join(out_midi_dir, f"{seq_name}.mid")
                    write_midi_sequence(out_mid, seq_events)
                    midi_count += 1

        print(f"  Sequence Archive {ssar_name:15s}: {midi_count} sequences converted to MIDI")

    print("\n========================================================")
    print(" AUDIO EXTRACTION COMPLETE:                             ")
    print(f"  - Music Tracks (BGM):      {music_count:4d} WAV files     ")
    print(f"  - Sound Effects (SFX):     {sfx_count:4d} WAV files     ")
    print(f"  - Music/SFX Sequences:     {midi_count:4d} MIDI files    ")
    print("========================================================")

if __name__ == '__main__':
    extract_all_audio()
