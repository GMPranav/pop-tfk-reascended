"""Set up a fresh checkout from your own copy of the game and build the port.

  python tools/bootstrap.py --rom <path to the .nds>     (or set TFK_ROM; the ROM may be anywhere and is only read)

1. checks the ROM (USA release, game code CP5E, known SHA-1 / CRC32)
2. checks the tools: Python packages (requirements.txt), gcc / windres (w64devkit in tools/, in %CPP_DEPS_DIR%, or on PATH), SDL2
3. writes the program images the code lifter reads (extract/arm9, extract/arm9_overlays); a `dsd rom extract` tree that is
   already there is left alone. No DS firmware or BIOS is needed: the encrypted secure area is never executed.
4. builds game/TFK_PC.exe and the launcher (tools/pcbuild.py)
5. unpacks the game data into game/data (TFK_PC.exe --extract)

The matching decompilation (CodeWarrior, dsd) is not needed to build the port: see tools/setup_decomp.py.
"""
import argparse
import hashlib
import importlib
import os
import shutil
import struct
import subprocess
import sys
import zlib

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
GAME_CODE = b"CP5E"
SHA1 = "6d0ad285af2f7c649ec20f85e7fd0f253f1db2c5"
CRC32 = 0x9B1A5290
ARM9_BASE = 0x02000000


def die(msg):
    sys.exit("bootstrap: " + msg)


def u32(b, o):
    return struct.unpack_from("<I", b, o)[0]


def check_rom(path, force):
    if not os.path.isfile(path):
        die("no such ROM file: %s" % path)
    rom = open(path, "rb").read()
    if len(rom) < 0x4000 or rom[12:16] != GAME_CODE:
        die("%s is not the USA release of Prince of Persia: The Fallen King (game code CP5E)" % path)
    sha1, crc = hashlib.sha1(rom).hexdigest(), zlib.crc32(rom)
    if (sha1, crc) != (SHA1, CRC32):
        msg = "the ROM differs from the dump the port was made from (SHA-1 %s, CRC32 %08x; expected %s, %08x)" % (sha1, crc, SHA1, CRC32)
        if not force:
            die(msg + ". Use --force to try anyway.")
        print("warning:", msg)
    print("ROM ok:", os.path.basename(path))
    return rom


def check_tools():
    missing = []
    for module, package in (("capstone", "capstone"), ("unicorn", "unicorn"), ("PIL", "pillow")):
        try:
            importlib.import_module(module)
        except ImportError:
            missing.append(package)
    if missing:
        die("missing Python packages: %s\n  %s -m pip install -r requirements.txt" % (", ".join(missing), sys.executable))
    sys.path.insert(0, os.path.join(ROOT, "tools"))
    import pcbuild
    for exe in ("gcc", "windres", "strip"):
        if not (os.path.exists(os.path.join(pcbuild.KIT, exe + ".exe")) if pcbuild.KIT else shutil.which(exe)):
            die("%s not found: put w64devkit in tools/w64devkit, set CPP_DEPS_DIR to the folder that holds w64devkit, "
                "or put MinGW-w64 gcc on PATH" % exe)
    if not os.path.isdir(os.path.join(pcbuild.SDL, "include", "SDL2")):
        die("SDL2 (MinGW development package) is missing: unpack it so that %s exists" % os.path.join(pcbuild.SDL, "include", "SDL2"))
    print("tools ok:", pcbuild.KIT or "gcc from PATH")


def blz_decompress(pak):
    """backward LZ as used for the ARM9 program and its overlays (the same algorithm as pc/extract.c)"""
    inc, hdr, enc = u32(pak, len(pak) - 4), pak[-5], u32(pak, len(pak) - 8) & 0xFFFFFF
    if enc > len(pak) or hdr > len(pak):
        die("bad compressed image in the ROM")
    out = bytearray(len(pak) + inc)
    stop = len(pak) - enc
    out[:stop] = pak[:stop]
    p, r, flags, mask = len(pak) - hdr, len(out), 0, 0
    while r > stop:
        mask >>= 1
        if not mask:
            if p <= stop:
                break
            p -= 1
            flags, mask = pak[p], 0x80
        if not flags & mask:
            if p <= stop:
                break
            p -= 1
            r -= 1
            out[r] = pak[p]
        else:
            if p < stop + 2:
                break
            b1, b0 = pak[p - 1], pak[p - 2]
            p -= 2
            pos, length = (((b1 << 8) | b0) & 0xFFF) + 3, (b1 >> 4) + 3
            while length and r > stop:
                r -= 1
                out[r] = out[r + pos]
                length -= 1
    return bytes(out)


def program_images(rom):
    """{path below extract/: bytes} of the program as the code lifter wants it: decompressed, autoload sections split off"""
    a9_off, a9_size = u32(rom, 0x20), u32(rom, 0x2C)
    arm9 = rom[a9_off:a9_off + a9_size]
    for params in range(0, len(arm9) - 36, 4):                     # the module parameters end in the two nitro magic words
        if u32(arm9, params + 28) == 0xDEC00621 and u32(arm9, params + 32) == 0x2106C0DE:
            break
    else:
        die("ARM9 module parameters not found")
    list_start, list_end, data_start, compressed_end = (u32(arm9, params + o) for o in (0, 4, 8, 20))
    full = bytearray(blz_decompress(arm9[:compressed_end - ARM9_BASE]) if compressed_end else arm9)
    if compressed_end:
        struct.pack_into("<I", full, params + 20, 0)               # decompressed now
    main_len = data_start - ARM9_BASE
    out = {"arm9/arm9.bin": bytes(full[:main_len])}
    at = main_len
    for entry in range(list_start - ARM9_BASE, list_end - ARM9_BASE, 12):
        address, size = u32(full, entry), u32(full, entry + 4)
        out["arm9/%s.bin" % ("itcm" if address < ARM9_BASE else "dtcm")] = bytes(full[at:at + size])
        at += size
    fat, table, table_size = u32(rom, 0x48), u32(rom, 0x50), u32(rom, 0x54)
    for i in range(table_size // 32):
        file_id, flags = u32(rom, table + 32 * i + 24), u32(rom, table + 32 * i + 28)
        start, end = u32(rom, fat + 8 * file_id), u32(rom, fat + 8 * file_id + 4)
        data = rom[start:end]
        if (flags >> 24) & 1:
            data = blz_decompress(data[:flags & 0xFFFFFF])
        out["arm9_overlays/ov%03d.bin" % i] = data
    return out


def write_images(rom, dest):
    needed = ["arm9/arm9.bin", "arm9/itcm.bin"] + ["arm9_overlays/ov%03d.bin" % i for i in range(4)]
    if all(os.path.exists(os.path.join(dest, p)) for p in needed):
        print("program images: using the ones in", dest)
        return
    for rel, data in program_images(rom).items():
        path = os.path.join(dest, rel)
        if os.path.exists(path):
            continue
        os.makedirs(os.path.dirname(path), exist_ok=True)
        open(path, "wb").write(data)
    print("program images written to", dest)


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--rom", default=os.environ.get("TFK_ROM"), help="your .nds dump of the game (or set TFK_ROM)")
    ap.add_argument("--force", action="store_true", help="accept a CP5E ROM whose checksum differs")
    ap.add_argument("--no-build", action="store_true", help="only check and write the program images")
    ap.add_argument("-j", type=int, default=os.cpu_count() or 8, help="parallel compile jobs")
    a = ap.parse_args()
    sys.stdout.reconfigure(line_buffering=True)                      # keep our messages in order with the tools we run
    if not a.rom:
        ap.error("give your ROM with --rom <path> or set TFK_ROM")
    rom_path = os.path.abspath(a.rom)
    rom = check_rom(rom_path, a.force)
    check_tools()
    write_images(rom, os.path.join(ROOT, "extract"))
    if a.no_build:
        return
    subprocess.run([sys.executable, os.path.join(ROOT, "tools", "pcbuild.py"), "-j", str(a.j)], check=True)
    game = os.path.join(ROOT, "game")
    if os.path.exists(os.path.join(game, "data", "manifest.txt")):
        print("game data: already unpacked in", os.path.join(game, "data"))
    else:
        r = subprocess.run([os.path.join(game, "TFK_PC.exe"), "--game-dir", game, "--extract", rom_path])
        if r.returncode:
            die("unpacking the game data failed")
    print("\nDone. Start game/TFK_Launcher.exe (or game/TFK_PC.exe).")


if __name__ == "__main__":
    main()
