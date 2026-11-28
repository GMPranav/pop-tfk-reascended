import ndspy.soundArchive

sdat = ndspy.soundArchive.SDAT.fromFile('extracted/export/audio/sound_data.sdat')
print('SDAT attributes:', [a for a in dir(sdat) if not a.startswith('_')])

print('\nSequence Archives (SSAR):')
for i, ssar in enumerate(sdat.sequenceArchives):
    print(f'  SSAR {i}: {type(ssar)}')
    if hasattr(ssar, 'sequences'):
        print(f'    sequences count: {len(ssar.sequences)}')
        for s_idx, seq in enumerate(ssar.sequences[:15]):
            print(f'      Seq {s_idx}: {type(seq)}')

print(f'\nWave Archives (SWAR) count: {len(sdat.waveArchives)}')
total_waves = 0
for i, swar in enumerate(sdat.waveArchives):
    total_waves += len(swar.waves)
print(f'Total wave samples across all SWARs: {total_waves}')

# Let's inspect SWAV object in SWAR
if sdat.waveArchives and sdat.waveArchives[0].waves:
    sample_swav = sdat.waveArchives[0].waves[0]
    print(f'\nSample SWAV attributes: {[a for a in dir(sample_swav) if not a.startswith("_")]}')
    print(f'  encoding: {sample_swav.encoding}')
    print(f'  sampleRate: {sample_swav.sampleRate}')
    print(f'  loop: {sample_swav.loop}')
    print(f'  data length: {len(sample_swav.data)} bytes')
