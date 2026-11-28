"""Write the provisional engine groups from out/engine_units.json into config/arm9/delinks.txt.

Runs apply_sdk.py first (so delinks.txt = original sections + SDK objects), then appends one file
block per engine group named onyx/g<NNN>_tu<a>-<b>.cpp with .text/.init/.ctor/.data ranges, and
sorts all blocks by .text start.

usage: python tools/apply_engine.py
"""
import json, os, re, subprocess, sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CFG = os.path.join(ROOT, "config", "arm9", "delinks.txt")


def main():
    subprocess.check_call([sys.executable, os.path.join(ROOT, "tools", "apply_sdk.py")])
    text = open(CFG).read().rstrip("\n")
    head, *blocks = re.split(r"\n\n(?=\S+:\n)", text)
    groups = json.load(open(os.path.join(ROOT, "out", "engine_units.json")))["groups"]
    for n, g in enumerate(groups):
        name = f"onyx/g{n:03d}_tu{g['tu'][0]:03d}-{g['tu'][1]:03d}.cpp"
        lines = [f"{name}:", f"    .text       start:0x{g['text'][0]:08x} end:0x{g['text'][1]:08x}"]
        lines.append(f"    .init       start:0x{g['init'][0]:08x} end:0x{g['init'][1]:08x}")
        lines.append(f"    .ctor       start:0x{g['ctor'][0]:08x} end:0x{g['ctor'][1]:08x}")
        if g.get("data"):
            lines.append(f"    .data       start:0x{g['data'][0]:08x} end:0x{g['data'][1]:08x}")
        blocks.append("\n".join(lines))
    def key(b):
        m = re.search(r"\.text\s+start:0x([0-9a-f]+)", b)
        return int(m.group(1), 16)
    blocks.sort(key=key)
    open(CFG, "w").write(head + "\n\n" + "\n\n".join(blocks) + "\n")
    print(f"{len(groups)} engine groups + SDK objects written ({len(blocks)} files total)")


main()
