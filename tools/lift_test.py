"""Differential test of the lifter: python tools/lift_test.py [--n N] [--seed S] [func_name ...]

Runs functions of arm9.bin twice with identical random register / memory state: once on a Unicorn ARM CPU (the real
bytes) and once as lifted C (build/lift/lift.dll, built by tools/lift.py --out build/lift + clang, see docs/DECOMP.md),
then compares r0-r13, the NZCV flags and all of RAM.  Functions that fault / leave RAM / loop > 50k instructions on the
reference side are counted as 'skipped' (hardware access, endless loops).
"""
import ctypes, os, random, struct, sys, collections
sys.path = [p for p in sys.path if os.path.abspath(p) != os.path.dirname(os.path.abspath(__file__))]
import unicorn as U
from unicorn import arm_const as UA

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
RAM, SIZE = 0x02000000, 0x400000
STACK, HEAP = 0x023f0000, 0x02300000
LR = 0x02ff0000 - 0x2c0000 + 0x2c0000          # sentinel return address inside RAM? use unmapped-free marker below
SENT = 0x023ff000


def load_syms():
    import re
    out = {}
    for ln in open(os.path.join(ROOT, "config/arm9/symbols.txt")):
        m = re.match(r"(\S+) kind:function\(([^)]*)\) addr:0x([0-9a-f]+)", ln)
        if m and "thumb" not in m.group(2):
            out[m.group(1)] = int(m.group(3), 16)
    return out


def main():
    args = sys.argv[1:]
    n, seed = 3, 1
    if "--n" in args:
        k = args.index("--n"); n = int(args[k + 1]); del args[k:k + 2]
    if "--seed" in args:
        k = args.index("--seed"); seed = int(args[k + 1]); del args[k:k + 2]
    sample = 0
    if "--sample" in args:
        k = args.index("--sample"); sample = int(args[k + 1]); del args[k:k + 2]
    syms = load_syms()
    names = args or sorted(syms, key=lambda s: syms[s])
    if sample:
        names = random.Random(seed).sample(names, min(sample, len(names)))
    rom = open(os.path.join(ROOT, "extract/arm9/arm9.bin"), "rb").read()
    dll = ctypes.CDLL(os.path.join(ROOT, "build/lift/lift.dll"))
    ram_c = (ctypes.c_uint8 * SIZE).in_dll(dll, "rt_ram")
    fault = ctypes.c_uint32.in_dll(dll, "rt_fault")
    unimpl = ctypes.c_uint32.in_dll(dll, "rt_unimpl_hit")
    dll.rt_run.argtypes = [ctypes.c_uint32, ctypes.POINTER(ctypes.c_uint32), ctypes.POINTER(ctypes.c_uint32)]
    uc = U.Uc(U.UC_ARCH_ARM, U.UC_MODE_ARM)
    uc.mem_map(RAM, SIZE)
    rng = random.Random(seed)
    stats = collections.Counter()
    bad = []
    for name in names:
        addr = syms[name]
        for t in range(n):
            base = bytearray(SIZE)
            base[:len(rom)] = rom[:SIZE]
            base[HEAP - RAM:SIZE - 0x2000] = rng.randbytes(SIZE - 0x2000 - (HEAP - RAM))
            regs = [rng.choice([0, 1, 2, 3, 0xff, 0x1000, HEAP + 0x100 + rng.randrange(0x1000) * 4, HEAP + 0x8000 + rng.randrange(0x1000) * 4, HEAP + 0x20000, rng.getrandbits(32), HEAP + rng.randrange(0x40000) * 4 // 4 & ~3,
                                rng.getrandbits(8), 0xffffffff]) for _ in range(13)]
            regs += [STACK, SENT, addr]
            flags = [rng.randrange(2) for _ in range(4)]
            # reference
            uc.mem_write(RAM, bytes(base))
            for i in range(13):
                uc.reg_write(UA.UC_ARM_REG_R0 + i, regs[i])
            uc.reg_write(UA.UC_ARM_REG_SP, STACK); uc.reg_write(UA.UC_ARM_REG_LR, SENT)
            cpsr = (flags[0] << 31) | (flags[1] << 30) | (flags[2] << 29) | (flags[3] << 28) | 0x10
            uc.reg_write(UA.UC_ARM_REG_CPSR, cpsr)
            try:
                uc.emu_start(addr, SENT, count=50000)
            except U.UcError as e:
                if os.environ.get("LT_DEBUG"): print(name, e)
                stats["skipped"] += 1
                continue
            if uc.reg_read(UA.UC_ARM_REG_PC) != SENT:
                stats["skipped"] += 1
                continue
            ref_regs = [uc.reg_read(UA.UC_ARM_REG_R0 + i) for i in range(13)] + [uc.reg_read(UA.UC_ARM_REG_SP)]
            cp = uc.reg_read(UA.UC_ARM_REG_CPSR)
            ref_flags = [(cp >> 31) & 1, (cp >> 30) & 1, (cp >> 29) & 1, (cp >> 28) & 1]
            ref_ram = bytes(uc.mem_read(RAM, SIZE))
            # lifted
            ctypes.memmove(ram_c, bytes(base), SIZE)
            fault.value = 0; unimpl.value = 0
            ctypes.c_uint32.in_dll(dll, 'rt_cpsr_ctl').value = 0x10    # Unicorn runs in user mode
            ra = (ctypes.c_uint32 * 16)(*regs); fa = (ctypes.c_uint32 * 4)(*flags)
            dll.rt_run(addr, ra, fa)
            if unimpl.value:
                stats["unimpl"] += 1
                continue
            got_regs = list(ra[:14]); got_flags = list(fa)
            got_ram = bytes(ram_c)
            ok = got_regs == ref_regs and got_flags == ref_flags and got_ram == ref_ram and not fault.value
            stats["ok" if ok else "FAIL"] += 1
            if not ok:
                diff = [i for i in range(14) if got_regs[i] != ref_regs[i]]
                rd = [i for i in range(SIZE) if got_ram[i] != ref_ram[i]][:3]
                bad.append((name, t, diff, got_flags != ref_flags, [hex(RAM + d) for d in rd], fault.value, hex(ctypes.c_uint32.in_dll(dll, 'rt_fault_addr').value)))
                break
    print(dict(stats))
    for b in bad[:40]:
        print("FAIL", b)


if __name__ == "__main__":
    main()
