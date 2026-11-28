"""Boot the lifted arm9 image on the PC and log every hardware access: python tools/boot.py [--entry NAME|0xADDR] [--limit N] [--rebuild]

Loads extract/arm9/arm9.bin into the runtime's main RAM, itcm/dtcm into theirs, then runs the lifted entry point
(build/lift/lift.dll from tools/lift.py).  Accesses outside RAM/TCM/palette/VRAM/OAM go to the python hook below, which
records them (address, size, read/write, count, last value) and stops the run when the same register is polled over and
over (a wait loop) or --limit accesses happened.  The summary is the to-do list for the hardware / SDK replacement layer.
"""
import collections, ctypes, os, re, subprocess, sys
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
LD = os.path.join(ROOT, "build", "lift")


def build():
    subprocess.run([sys.executable, os.path.join(ROOT, "tools", "lift.py"), "--out", LD], check=True)
    for f in ("rt.h", "rt.c"):
        open(os.path.join(LD, f), "w").write(open(os.path.join(ROOT, "tools", "lift_rt", f)).read())
    subprocess.run(["clang", "-O0", "-mno-stack-arg-probe", "-shared", "-nostdlib", "-fuse-ld=lld", "-w", "-Wl,-noentry",
                    "-o", "lift.dll", "rt.c", "lifted.c"], cwd=LD, check=True)


def regname(a):
    return IONAMES.get(a & ~3, "")


IONAMES = {0x04000000: "DISPCNT", 0x04000004: "DISPSTAT/VCOUNT", 0x04000006: "VCOUNT", 0x04000130: "KEYINPUT", 0x04000208: "IME",
           0x04000210: "IE", 0x04000214: "IF", 0x04000180: "IPCSYNC", 0x040001a0: "AUXSPICNT", 0x04000240: "VRAMCNT_A..D",
           0x04000304: "POWCNT1", 0x04000600: "GXSTAT", 0x04001000: "DISPCNT_B", 0x04000100: "TM0CNT", 0x04000184: "IPCFIFOCNT",
           0x040000b0: "DMA0SAD", 0x040004a4: "GXFIFO/cmd"}


class Cpu(ctypes.Structure):
    _fields_ = [("r", ctypes.c_uint32 * 16), ("n", ctypes.c_uint32), ("z", ctypes.c_uint32), ("c", ctypes.c_uint32), ("v", ctypes.c_uint32)]


def main():
    args = sys.argv[1:]
    limit = 200000
    entry = "Entry"
    if "--limit" in args: k = args.index("--limit"); limit = int(args[k + 1]); del args[k:k + 2]
    if "--entry" in args: k = args.index("--entry"); entry = args[k + 1]; del args[k:k + 2]
    if "--rebuild" in args or not os.path.exists(os.path.join(LD, "lift.dll")):
        build()
    dll = ctypes.CDLL(os.path.join(LD, "lift.dll"))
    def sym(n, t): return t.in_dll(dll, n)
    ram = (ctypes.c_uint8 * 0x400000).in_dll(dll, "rt_ram")
    itcm = (ctypes.c_uint8 * 0x8000).in_dll(dll, "rt_itcm")
    dtcm = (ctypes.c_uint8 * 0x4000).in_dll(dll, "rt_dtcm")
    for name, arr in (("arm9/arm9.bin", ram), ("arm9/itcm.bin", itcm), ("arm9/dtcm.bin", dtcm)):
        data = open(os.path.join(ROOT, "extract", name), "rb").read()
        ctypes.memmove(arr, data, min(len(data), ctypes.sizeof(arr)))
    syms = {}
    for ln in open(os.path.join(ROOT, "config/arm9/symbols.txt")):
        m = re.match(r"(\S+) kind:function.*addr:0x([0-9a-f]+)", ln)
        if m: syms[m.group(1)] = int(m.group(2), 16)
    stubs = []
    while "--stub" in args:
        k = args.index("--stub"); stubs.append(args[k + 1]); del args[k:k + 2]
    addr = int(entry, 16) if entry.startswith("0x") else syms[entry]
    ovr = (ctypes.CFUNCTYPE(None, ctypes.POINTER(Cpu)) * 0x100000).in_dll(dll, "rt_ovr")
    keep = []
    for st in stubs + [x for x in os.environ.get("BOOT_STUBS", "").split(",") if x]:
        nm, _, val = st.partition("=")
        fa = int(nm, 16) if nm.startswith("0x") else syms[nm]
        def mk(v):
            def f(cp):
                cp.contents.r[0] = v
            return ctypes.CFUNCTYPE(None, ctypes.POINTER(Cpu))(f)
        cbf = mk(int(val, 0) if val else 0)
        keep.append(cbf)
        ctypes.c_void_p.from_address(ctypes.addressof(ovr) + 8 * ((fa - 0x02000000) >> 2)).value = ctypes.cast(cbf, ctypes.c_void_p).value
    ROM = open(os.path.join(ROOT, [f for f in os.listdir(ROOT) if f.endswith(".nds")][0]), "rb").read()
    dll.rt_host_write.argtypes = [ctypes.c_uint32, ctypes.c_char_p, ctypes.c_uint32]
    dll.rt_host_call.argtypes = [ctypes.POINTER(Cpu), ctypes.c_uint32]

    def stackarg(cp, k):
        return dll_rd32(cp.contents.r[13] + 4 * k)
    dll.rt_host_rd32.restype = ctypes.c_uint32
    dll.rt_host_rd32.argtypes = [ctypes.c_uint32]
    dll_rd32 = dll.rt_host_rd32

    def hle_card_read_rom(cp):                      # CARDi_ReadRom(dma, src, dst, len, callback, arg)
        c = cp.contents
        src, dst, n = c.r[1], c.r[2], c.r[3]
        cbk, arg = stackarg(cp, 0), stackarg(cp, 1)
        dll.rt_host_write(dst, ROM[src:src + n], n)
        if cbk:
            c.r[0] = arg
            dll.rt_host_call(cp, cbk)

    def hle_rom_id(cp):
        cp.contents.r[0] = 0x00000fc2
    HLE = {"CARDi_ReadRom": hle_card_read_rom, "CARDi_ReadRomIDCore": hle_rom_id}
    for nm, fn in HLE.items():
        cbf = ctypes.CFUNCTYPE(None, ctypes.POINTER(Cpu))(fn)
        keep.append(cbf)
        ctypes.c_void_p.from_address(ctypes.addressof(ovr) + 8 * ((syms[nm] - 0x02000000) >> 2)).value = ctypes.cast(cbf, ctypes.c_void_p).value
    log = collections.OrderedDict()
    total = [0]
    last = {}
    stop = sym("rt_stop", ctypes.c_uint32)
    IO = ctypes.CFUNCTYPE(ctypes.c_uint32, ctypes.c_uint32, ctypes.c_uint32, ctypes.c_uint32, ctypes.c_uint32)

    def hook(wr, size, a, v):
        total[0] += 1
        if os.environ.get("BOOT_TRACE"): print(f"io {'W' if wr else 'R'}{size} {a:08x} {v:08x}", flush=True)
        key = (a, "W" if wr else "R", size)
        e = log.setdefault(key, [0, 0])
        e[0] += 1
        if a == 0x04000180 and not wr:                      # IPCSYNC: pretend the ARM7 mirrors our send bits
            ret = (e[0] & 1) ^ 1                           # 0,1,0,1..: the SDK start-up handshake (func_020771ac) wants the peer's value to keep changing
            e[1] = ret
            return ret
        if wr:
            e[1] = v
            last[a] = v
            ret = 0
        else:
            ret = last.get(a, 0)
            e[1] = ret
        if e[0] > 2000 or total[0] > limit:
            report("poll/limit")
        return ret
    cb = IO(hook)
    ctypes.c_void_p.in_dll(dll, "rt_io").value = ctypes.cast(cb, ctypes.c_void_p).value
    def hot():
        pos = sym("rt_ringpos", ctypes.c_uint32).value
        ring = (ctypes.c_uint32 * 1024).in_dll(dll, "rt_ring")
        names = {v: k for k, v in syms.items()}
        order = []
        for k in range(1024):
            x = ring[(pos - 1 - k) & 1023]
            if x not in order: order.append(x)
        print("most recent distinct functions (newest first): " + ", ".join(f"{names.get(x, '?')}@{x:08x}" for x in order[:14]))

    def report(why):
        hot()
        print(f"stopped: {why}; hardware accesses {total[0]}, distinct registers {len(log)}, "
              f"calls {sym('rt_calls', ctypes.c_uint32).value}, faults {sym('rt_fault', ctypes.c_uint32).value}, unimpl {sym('rt_unimpl_hit', ctypes.c_uint32).value}")
        for (a, rw, size), (n, v) in log.items():
            print(f"  {a:08x} {rw}{size} x{n:<6d} last={v:#010x} {regname(a)}")
        sys.stdout.flush()
        if why != "returned":
            os._exit(0)
    dll.rt_run.argtypes = [ctypes.c_uint32, ctypes.POINTER(ctypes.c_uint32), ctypes.POINTER(ctypes.c_uint32)]
    regs = (ctypes.c_uint32 * 16)(); fl = (ctypes.c_uint32 * 4)()
    regs[14] = 0xfffffff0
    import threading, time
    th = threading.Thread(target=lambda: (dll.rt_run(addr, regs, fl), report("returned")), daemon=True)
    th.start()
    secs = float(os.environ.get("BOOT_SECS", "8"))
    th.join(secs)
    if th.is_alive():
        pos = sym("rt_ringpos", ctypes.c_uint32).value
        ring = (ctypes.c_uint32 * 1024).in_dll(dll, "rt_ring")
        recent = collections.Counter(ring[(pos - 1 - k) & 1023] for k in range(1024))
        names = {v: k for k, v in syms.items()}
        print(f"still running after {secs}s; function entries so far {pos}; hottest recent functions:")
        for a, n in recent.most_common(12):
            print(f"  {a:08x} {names.get(a, '?')} x{n}")
        report("timeout")


if __name__ == "__main__":
    main()
