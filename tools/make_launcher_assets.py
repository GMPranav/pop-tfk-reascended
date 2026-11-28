"""Extract the launcher backgrounds from the original Prince of Persia (2008) PC launcher (Launcher/local.dll of a Steam install):
python tools/make_launcher_assets.py --local-dll <Prince of Persia (2008) install>/Launcher/local.dll
Writes pc/launcher/assets/{main,graphics,audio,controls}.bmp (bitmap resources 133, 140, 141, 142), embedded by pc/launcher/launcher.rc."""
import argparse, ctypes, os, struct, sys
from ctypes import wintypes as W
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
ap = argparse.ArgumentParser(description="Extract the launcher backgrounds from the Prince of Persia (2008) launcher")
ap.add_argument("--local-dll", required=True, help="Launcher/local.dll of your Prince of Persia (2008) install")
dll = os.path.abspath(ap.parse_args().local_dll)
k = ctypes.windll.kernel32
k.LoadLibraryExW.restype = ctypes.c_void_p; k.LoadLibraryExW.argtypes = [ctypes.c_wchar_p, ctypes.c_void_p, ctypes.c_uint32]
k.FindResourceW.restype = ctypes.c_void_p; k.FindResourceW.argtypes = [ctypes.c_void_p, ctypes.c_void_p, ctypes.c_void_p]
k.LoadResource.restype = ctypes.c_void_p; k.LoadResource.argtypes = [ctypes.c_void_p, ctypes.c_void_p]
k.LockResource.restype = ctypes.c_void_p; k.LockResource.argtypes = [ctypes.c_void_p]
k.SizeofResource.restype = ctypes.c_uint32; k.SizeofResource.argtypes = [ctypes.c_void_p, ctypes.c_void_p]
h = k.LoadLibraryExW(dll, None, 2)
if not h: sys.exit("cannot load " + dll)
for rid, name in ((133, "main"), (140, "graphics"), (141, "audio"), (142, "controls")):
    r = k.FindResourceW(h, rid, 2); sz = k.SizeofResource(h, r); data = ctypes.string_at(k.LockResource(k.LoadResource(h, r)), sz)
    hdr = struct.unpack_from("<IiiHHI", data, 0)
    off = 14 + hdr[0] + (4 * (1 << hdr[4]) if hdr[4] <= 8 else 0)
    open(os.path.join(ROOT, "pc", "launcher", "assets", name + ".bmp"), "wb").write(b"BM" + struct.pack("<IHHI", 14 + sz, 0, 0, off) + data)
    print(name, hdr[1], hdr[2])
