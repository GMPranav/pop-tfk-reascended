"""Instruction-level fuzz of the lifter: python tools/lift_fuzz.py [--count N] [--seed S] [--class dp|mul|mem|block|all]

Builds a synthetic ROM of one-instruction functions (`<random encoding>; bx lr`) at 0x02000000+, lifts them with
tools/lift.py, compiles them with tools/lift_rt/rt.c into build/lift_fuzz/fuzz.dll and compares each against Unicorn
for several random register / flag / memory states.  Prints the failing encodings with their disassembly.
"""
import ctypes, os, random, re, struct, subprocess, sys
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import lift
lift.BASE = 0x02000000
sys.path = [p for p in sys.path if os.path.abspath(p) != os.path.join(ROOT, "tools")]
import capstone as cs
import unicorn as U
from unicorn import arm_const as UA

RAM, SIZE, HEAP, STACK, SENT = 0x02000000, 0x400000, 0x02300000, 0x023f0000, 0x023ff000
BXLR = 0xe12fff1e


def gen_words(rng, klass, count):
    md = cs.Cs(cs.CS_ARCH_ARM, cs.CS_MODE_ARM)
    out = []
    while len(out) < count:
        w = rng.getrandbits(32)
        cond = rng.choice([0xe, 0xe, 0xe, rng.randrange(0xe)])
        w = (w & 0x0fffffff) | (cond << 28)
        top = (w >> 25) & 7
        if klass == "dp":
            if top not in (0, 1) or (w & 0x90) == 0x90 and top == 0:
                continue
            if ((w >> 23) & 3) == 2 and not (w >> 20) & 1:
                continue
            w &= ~(0xf << 12) | (rng.randrange(1, 11) << 12) if False else 0xffffffff
            rd = rng.randrange(0, 11); rn = rng.randrange(0, 11); rm = rng.randrange(0, 11)
            w = (w & ~0x000ff000 & ~0xf) | (rn << 16) | (rd << 12) | rm
            if top == 0 and (w >> 4) & 1:
                w = (w & ~0xf00) | (rng.randrange(0, 11) << 8)
        elif klass == "mul":
            kind = rng.choice(["mul", "mla", "umull", "smull", "umlal", "smlal"])
            op = {"mul": 0, "mla": 1, "umull": 4, "umlal": 5, "smull": 6, "smlal": 7}[kind]
            regs = rng.sample(range(0, 11), 4)
            w = (cond << 28) | (op << 21) | (rng.randrange(2) << 20) | (regs[0] << 16) | (regs[1] << 12) | (regs[2] << 8) | 0x90 | regs[3]
        elif klass == "misc":
            kind = rng.choice(["smul", "smla", "smlal", "smulw", "smlaw", "swp", "mrs", "msr"])
            r = rng.sample(range(0, 11), 4)
            base_ = {"smul": 0x01600080, "smla": 0x01000080, "smlal": 0x01400080, "smulw": 0x012000a0, "smlaw": 0x01200080}.get(kind)
            if base_:
                w = (cond << 28) | base_ | (r[0] << 16) | (r[1] << 12) | (r[2] << 8) | r[3] | (rng.randrange(4) << 5 if kind in ("smul", "smla", "smlal") else rng.randrange(2) << 6)
            elif kind == "swp":
                w = (cond << 28) | 0x01000090 | (rng.randrange(2) << 22) | (r[0] << 16) | (r[1] << 12) | r[2]
            elif kind == "mrs":
                w = (cond << 28) | 0x010f0000 | (r[1] << 12)
            else:
                w = (cond << 28) | 0x0128f000 | r[2]
        elif klass == "half":
            rn = rng.randrange(0, 11); rd = rng.randrange(0, 10) & ~1 if rng.random() < .3 else rng.randrange(0, 11)
            p_ = rng.randrange(2); wb_ = rng.randrange(2) if p_ else 0
            w = (cond << 28) | (p_ << 24) | (rng.randrange(2) << 23) | (rng.randrange(2) << 22) | (wb_ << 21) | (rng.randrange(2) << 20)                 | (rn << 16) | (rd << 12) | (rng.randrange(16) << 8) | 0x90 | (rng.randrange(1, 4) << 5) | rng.randrange(0, 11)
            if not (w >> 22) & 1:
                w &= ~0xf00
        elif klass == "mem":
            if top not in (2, 3):
                continue
            rn = rng.randrange(0, 11); rd = rng.randrange(0, 11)
            w = (w & ~0x000ff000) | (rn << 16) | (rd << 12)
            if top == 3:
                if (w >> 4) & 1:
                    continue
                w = (w & ~0xf) | rng.randrange(0, 11)
            else:
                w = (w & ~0xfff) | rng.randrange(0, 0x40) * 4
            if (w >> 21) & 1 and (w >> 24) & 1 == 0:
                w &= ~(1 << 21)          # unprivileged T variants
        elif klass == "block":
            if top != 4:
                continue
            rn = rng.randrange(0, 11)
            regs = rng.getrandbits(16) & 0x07ff
            regs &= ~(1 << rn)
            w = (w & ~0x000fffff & 0xffffffff) | (rn << 16) | regs
            w &= ~(1 << 22)
        else:
            continue
        ins = list(md.disasm(struct.pack("<I", w), 0))
        if not ins or ins[0].mnemonic.startswith("."):
            continue
        out.append(w)
    return out


def main():
    args = sys.argv[1:]
    count, seed, klass = 300, 1, "all"
    if "--count" in args: k = args.index("--count"); count = int(args[k + 1]); del args[k:k + 2]
    if "--seed" in args: k = args.index("--seed"); seed = int(args[k + 1]); del args[k:k + 2]
    if "--class" in args: k = args.index("--class"); klass = args[k + 1]; del args[k:k + 2]
    rng = random.Random(seed)
    klasses = ["dp", "mul", "mem", "half", "block", "misc"] if klass == "all" else [klass]
    words = []
    for kl in klasses:
        words += gen_words(rng, kl, count)
    base = 0x02000800
    rom = bytearray(0x1000 + 8 * len(words))
    funcs = {}
    for n, w in enumerate(words):
        a = base + 8 * n
        struct.pack_into("<II", rom, a - RAM, w, BXLR)
        funcs[a] = (f"func_{a:08x}", 8, False)
    L = lift.Lifter()
    full = bytearray(SIZE); full[:len(rom)] = rom
    L.rom = bytes(full); L.funcs = funcs
    chunks = [L.lift_function(a) for a in sorted(funcs)]
    protos = "".join(f"void {v[0]}(Cpu *c);\n" for _, v in sorted(funcs.items()))
    table = "const RtEntry rt_table[] = {\n" + "".join(f"    {{0x{a:08x}u, {funcs[a][0]}}},\n" for a in sorted(funcs)) + "};\n"
    table += f"const uint32_t rt_table_len = {len(funcs)};\n"
    d = os.path.join(ROOT, "build", "lift_fuzz")
    os.makedirs(d, exist_ok=True)
    open(os.path.join(d, "lifted.c"), "w").write('#include "rt.h"\n' + protos + "\n".join(chunks) + "\n" + table)
    for f in ("rt.h", "rt.c"):
        open(os.path.join(d, f), "w").write(open(os.path.join(ROOT, "tools", "lift_rt", f)).read())
    r = subprocess.run(["clang", "-O0", "-mno-stack-arg-probe", "-shared", "-nostdlib", "-fuse-ld=lld", "-w", "-Wl,-noentry", "-o", "fuzz.dll", "rt.c", "lifted.c"],
                       cwd=d, capture_output=True, text=True)
    if r.returncode:
        print(r.stderr[-2000:]); return
    dll = ctypes.CDLL(os.path.join(d, "fuzz.dll"))
    ram_c = (ctypes.c_uint8 * SIZE).in_dll(dll, "rt_ram")
    fault = ctypes.c_uint32.in_dll(dll, "rt_fault"); unimpl = ctypes.c_uint32.in_dll(dll, "rt_unimpl_hit")
    dll.rt_run.argtypes = [ctypes.c_uint32, ctypes.POINTER(ctypes.c_uint32), ctypes.POINTER(ctypes.c_uint32)]
    uc = U.Uc(U.UC_ARCH_ARM, U.UC_MODE_ARM); uc.mem_map(RAM, SIZE)
    md = cs.Cs(cs.CS_ARCH_ARM, cs.CS_MODE_ARM)
    ok = bad = skip = 0
    fails = []
    for n, w in enumerate(words):
        a = base + 8 * n
        for t in range(6):
            mem = bytearray(full)
            mem[HEAP - RAM:SIZE - 0x2000] = rng.randbytes(SIZE - 0x2000 - (HEAP - RAM))
            interesting = [0, 1, 0x7fffffff, 0x80000000, 0xffffffff, 0xfffffffe, 0x80000001, 31, 32, 33, 255, 256, 0x12345678]
            ptr = lambda: HEAP + 0x1000 + rng.randrange(0x400) * 4
            regs = [rng.choice(interesting + [rng.getrandbits(32), ptr(), ptr()]) for _ in range(13)] + [STACK, SENT, a]
            if klass in ("mem", "half", "block"):
                regs = [rng.choice([ptr(), ptr(), 0, 4, 8, 16, 0x40, 0xfffffff8]) for _ in range(13)] + [STACK, SENT, a]
            flags = [rng.randrange(2) for _ in range(4)]
            uc.mem_write(RAM, bytes(mem))
            for i in range(13):
                uc.reg_write(UA.UC_ARM_REG_R0 + i, regs[i])
            uc.reg_write(UA.UC_ARM_REG_SP, STACK); uc.reg_write(UA.UC_ARM_REG_LR, SENT)
            uc.reg_write(UA.UC_ARM_REG_CPSR, (flags[0] << 31) | (flags[1] << 30) | (flags[2] << 29) | (flags[3] << 28) | 0x10)
            try:
                uc.emu_start(a, SENT, count=20)
            except U.UcError:
                skip += 1; continue
            if uc.reg_read(UA.UC_ARM_REG_PC) != SENT:
                skip += 1; continue
            ref = [uc.reg_read(UA.UC_ARM_REG_R0 + i) for i in range(13)] + [uc.reg_read(UA.UC_ARM_REG_SP)]
            cp = uc.reg_read(UA.UC_ARM_REG_CPSR); rf = [(cp >> s) & 1 for s in (31, 30, 29, 28)]
            rram = bytes(uc.mem_read(RAM, SIZE))
            ctypes.memmove(ram_c, bytes(mem), SIZE)
            fault.value = unimpl.value = 0
            ctypes.c_uint32.in_dll(dll, 'rt_cpsr_ctl').value = 0x10
            ra = (ctypes.c_uint32 * 16)(*regs); fa = (ctypes.c_uint32 * 4)(*flags)
            dll.rt_run(a, ra, fa)
            if unimpl.value:
                skip += 1; continue
            if list(ra[:14]) == ref and list(fa) == rf and bytes(ram_c) == rram:
                ok += 1
            else:
                bad += 1
                i = next(md.disasm(struct.pack("<I", w), 0))
                fails.append((f"{w:08x}", i.mnemonic, i.op_str, [x for x in range(14) if ra[x] != ref[x]], list(fa) != rf, bytes(ram_c) != rram, regs[:13], flags))
                break
    print(f"ok {ok} FAIL {bad} skipped {skip}")
    seen = set()
    for f in fails:
        key = f[1]
        if key in seen:
            continue
        seen.add(key)
        print("FAIL", f[:6])


if __name__ == "__main__":
    main()
