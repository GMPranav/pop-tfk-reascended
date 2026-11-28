"""ARM7 side of the project.

The game ships the stock SDK ARM7 component: extract/arm7/arm7.bin is byte-identical to
tools/nitrosdk_extract/components/mongoose/ARM7-TS/Rom/mongoose_sub.sbin (SDK 4.2). So there is nothing to decompile:
`python tools/arm7.py` rebuilds build/arm7/arm7.bin from the SDK component and verifies it against the extracted one.
Function names/sizes: config/arm7/symbols_from_sdk_component.txt (from the matching .nef).
"""
import hashlib, os, shutil, sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
COMP = os.path.join(ROOT, "tools", "nitrosdk_extract", "components", "mongoose", "ARM7-TS", "Rom", "mongoose_sub.sbin")
ORIG = os.path.join(ROOT, "extract", "arm7", "arm7.bin")
OUT = os.path.join(ROOT, "build", "arm7", "arm7.bin")


def main():
    if not os.path.exists(COMP):
        print("SDK component not found:", COMP); return 1
    os.makedirs(os.path.dirname(OUT), exist_ok=True)
    shutil.copyfile(COMP, OUT)
    a, b = open(ORIG, "rb").read(), open(OUT, "rb").read()
    same = a == b
    print(f"arm7.bin: {len(b)} bytes, md5 {hashlib.md5(b).hexdigest()}, identical to extracted: {same}")
    n = nb = 0
    for ln in open(os.path.join(ROOT, "config", "arm7", "symbols_from_sdk_component.txt")):
        if ln.startswith("#"): continue
        n += 1; nb += int(ln.split("size:0x")[1].split()[0], 16)
    print(f"{n} named functions, {nb} bytes ({100 * nb / len(b):.1f}% of the image)")
    return 0 if same else 2


sys.exit(main())
