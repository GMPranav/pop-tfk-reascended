import json

with open('scratch/in_game_music_matches.json') as f:
    data = json.load(f)

for m in data:
    tfk = m.get('tfk_name')
    match = m.get('match_name')
    off = m.get('offset', 0)
    score = m.get('score', 0)
    print(f"{tfk:25s} -> {match:25s} | offset={off:7.2f}s | score={score:.3f}")
