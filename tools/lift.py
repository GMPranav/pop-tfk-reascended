"""Static ARM -> C lifter (for the PC port): python tools/lift.py [--out DIR] [--stats] [func_name | 0xADDR ...]

Lifts functions of extract/arm9/arm9.bin (symbols from config/arm9/symbols.txt) to C that operates on an explicit CPU
state (tools/lift_rt/rt.h): registers r[0..15], flags n/z/c/v, memory through rt_rd8/16/32 / rt_wr8/16/32.
Direct calls become C calls (`c->r[14] = ret; func_X(c);`), `bx lr` / `pop {..pc}` become `return`, indirect calls go
through rt_dispatch(c, addr).  Conditional execution, flags, shifter operands and block transfers are expanded inline.
This is a faithful mechanical translation (not a matching decompile); it gives 100% code coverage for a PC port and the
lifted C is what readable hand decompilation replaces function by function.

Not handled yet (emitted as RT_UNIMPL("...") and counted by --stats): coprocessor ops, swp, saturating/DSP multiplies,
thumb functions, shifter carry-out of rotated immediates.
"""
import bisect, collections, os, re, struct, sys
import capstone as cs
from capstone import arm_const as A

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BASE = 0x01ff8000            # image = itcm (32 KB window) followed by arm9.bin at 0x02000000
CCS = {A.ARM_CC_EQ: "c->z", A.ARM_CC_NE: "!c->z", A.ARM_CC_HS: "c->c", A.ARM_CC_LO: "!c->c", A.ARM_CC_MI: "c->n",
       A.ARM_CC_PL: "!c->n", A.ARM_CC_VS: "c->v", A.ARM_CC_VC: "!c->v", A.ARM_CC_HI: "(c->c && !c->z)",
       A.ARM_CC_LS: "(!c->c || c->z)", A.ARM_CC_GE: "(c->n == c->v)", A.ARM_CC_LT: "(c->n != c->v)",
       A.ARM_CC_GT: "(!c->z && c->n == c->v)", A.ARM_CC_LE: "(c->z || c->n != c->v)"}
LOGICAL = {"and", "eor", "orr", "bic", "mov", "mvn", "tst", "teq"}


def rn(n):
    return "arm9_" + n if n == "main" else n


def load_symbols(path="config/arm9/symbols.txt"):
    funcs = {}
    for ln in open(os.path.join(ROOT, path)):
        m = re.match(r"(\S+) kind:function\(([^)]*)\) addr:0x([0-9a-f]+)", ln)
        if m:
            attrs = m.group(2).split(",")
            size = [int(a[5:], 16) for a in attrs if a.startswith("size=")][0]
            funcs[int(m.group(3), 16)] = (m.group(1), size, "thumb" in attrs)
    return funcs


OV_BASE = 0x02148BC0


class Lifter:
    def __init__(self, module=None):
        self.module = module
        self.base = BASE
        self.ext = {}                       # functions of the main image that an overlay may call directly
        if module:                          # overlay ovNNN: image at OV_BASE, its own symbols
            self.base = OV_BASE
            self.rom = open(os.path.join(ROOT, "extract/arm9_overlays", module + ".bin"), "rb").read()
            self.funcs = load_symbols(f"config/arm9/overlays/{module}/symbols.txt")
            self.ext = load_symbols()
            self.ext.update(load_symbols("config/arm9/itcm/symbols.txt"))
        else:
            itcm = open(os.path.join(ROOT, "extract/arm9/itcm.bin"), "rb").read()
            self.rom = itcm.ljust(0x8000, bytes(1)) + open(os.path.join(ROOT, "extract/arm9/arm9.bin"), "rb").read()
            self.funcs = load_symbols()
            self.funcs.update(load_symbols("config/arm9/itcm/symbols.txt"))
        self.md = cs.Cs(cs.CS_ARCH_ARM, cs.CS_MODE_ARM)
        self.md.detail = True
        self.md.skipdata = True
        self.unimpl = collections.Counter()
        self._lab = {}
        self.alt = {}
        self.starts = sorted(self.funcs)
        self._retried = set()
        self.bad_labels = []

    # ---- operand helpers -------------------------------------------------------------------------------------------
    def reg(self, r, addr):
        n = self.md.reg_name(r)
        n = {"sp": "r13", "lr": "r14", "pc": "r15", "sb": "r9", "sl": "r10", "fp": "r11", "ip": "r12"}.get(n, n)
        if n == "r15":
            return f"0x{addr + 8:08x}u"
        return f"c->r[{int(n[1:])}]"

    def shifted(self, op, addr):
        """expression for a register operand with its shift (value only)"""
        v = self.reg(op.reg, addr)
        t, s = op.shift.type, op.shift.value
        if t == A.ARM_SFT_INVALID or (t == A.ARM_SFT_LSL and s == 0 and t != A.ARM_SFT_RRX):
            return v
        if t == A.ARM_SFT_LSL:
            return f"({v} << {s})"
        if t == A.ARM_SFT_LSR:
            return f"({v} >> {s})" if s != 32 else "0u"
        if t == A.ARM_SFT_ASR:
            return f"((uint32_t)((int32_t){v} >> {min(s, 31)}))"
        if t == A.ARM_SFT_ROR:
            return f"RT_ROR({v}, {s})"
        if t == A.ARM_SFT_RRX:
            return f"(({v} >> 1) | ((uint32_t)c->c << 31))"
        r = self.reg(s, addr)
        return {A.ARM_SFT_LSL_REG: f"RT_LSL({v}, {r})", A.ARM_SFT_LSR_REG: f"RT_LSR({v}, {r})",
                A.ARM_SFT_ASR_REG: f"RT_ASR({v}, {r})", A.ARM_SFT_ROR_REG: f"RT_RORR({v}, {r})",
                A.ARM_SFT_RRX_REG: v}[t]

    def carry_of(self, op, addr):
        """carry out of a shifted register operand, or None when the shifter does not change C"""
        if op.type != A.ARM_OP_REG:
            return None
        v = self.reg(op.reg, addr)
        t, s = op.shift.type, op.shift.value
        if t in (A.ARM_SFT_INVALID,) or (t == A.ARM_SFT_LSL and s == 0):
            return None
        if t == A.ARM_SFT_LSL:
            return f"(({v} >> {32 - s}) & 1)"
        if t in (A.ARM_SFT_LSR, A.ARM_SFT_ASR, A.ARM_SFT_ROR):
            return f"(({v} >> {s - 1 if s else 31}) & 1)"
        if t == A.ARM_SFT_RRX:
            return f"({v} & 1)"
        return None

    def val(self, op, addr):
        if op.type == A.ARM_OP_IMM:
            return f"0x{op.imm & 0xffffffff:x}u"
        return self.shifted(op, addr)

    def mem_addr(self, i, op, addr, post_op=None):
        """(address expression, base update expression or None)"""
        base = self.reg(op.mem.base, addr)
        if post_op is not None:
            off = self.val(post_op, addr) if post_op.type == A.ARM_OP_IMM else self.shifted(post_op, addr)
            if post_op.type == A.ARM_OP_IMM:
                sign = "-" if post_op.imm < 0 else "+"
                off = f"0x{abs(post_op.imm):x}u"
            else:
                sign = "-" if post_op.subtracted else "+"
            return base, f"{self.reg(op.mem.base, addr)} {sign}= {off};"
        if op.mem.index:
            idx = self.reg(op.mem.index, addr)
            t, s = op.shift.type, op.shift.value
            if t == A.ARM_SFT_LSL and s:
                idx = f"({idx} << {s})"
            elif t == A.ARM_SFT_LSR:
                idx = f"({idx} >> {s})"
            elif t == A.ARM_SFT_ASR:
                idx = f"((uint32_t)((int32_t){idx} >> {s}))"
            elif t == A.ARM_SFT_ROR:
                idx = f"RT_ROR({idx}, {s})"
            sign = "-" if op.subtracted else "+"
            ea = f"({base} {sign} {idx})"
        elif op.mem.disp:
            ea = f"({base} {'+' if op.mem.disp > 0 else '-'} 0x{abs(op.mem.disp):x}u)"
        else:
            ea = base
        wb = f"{self.reg(op.mem.base, addr)} = {ea};" if i.writeback else None
        return ea, wb

    # ---- data processing from the raw word (capstone's operand lists vary between the immediate forms) -------------
    DP = ["and", "eor", "sub", "rsb", "add", "adc", "sbc", "rsc", "tst", "teq", "cmp", "cmn", "orr", "mov", "bic", "mvn"]

    @staticmethod
    def is_dp(w):
        if (w >> 26) & 3:
            return False
        op = (w >> 21) & 15
        imm = (w >> 25) & 1
        if not imm and (w & 0x90) == 0x90:
            return False                       # multiplies, halfword transfers, swp
        if 8 <= op <= 11 and not (w >> 20) & 1:
            return False                       # misc: mrs/msr/bx/clz/qadd ...
        return True

    def lift_dp(self, w, addr):
        op, S = (w >> 21) & 15, bool((w >> 20) & 1)
        name = self.DP[op]
        rn, rd, rm = (w >> 16) & 15, (w >> 12) & 15, w & 15
        regshift = not (w >> 25) & 1 and (w >> 4) & 1
        pcoff = 12 if regshift else 8

        def rg(n):
            return f"0x{addr + pcoff:08x}u" if n == 15 else f"c->r[{n}]"
        cy = None                                   # carry produced by the shifter (None: unchanged)
        if (w >> 25) & 1:
            rot = ((w >> 8) & 15) * 2
            val = ((w & 0xff) >> rot | (w & 0xff) << (32 - rot)) & 0xffffffff if rot else w & 0xff
            b = f"0x{val:x}u"
            if rot:
                cy = str(val >> 31)
        else:
            v = rg(rm)
            t = (w >> 5) & 3
            if regshift:
                s_ = f"c->r[{(w >> 8) & 15}]"
                b = ["RT_LSL", "RT_LSR", "RT_ASR", "RT_RORR"][t] + f"({v}, {s_})"
                cy = ["RT_LSLC", "RT_LSRC", "RT_ASRC", "RT_RORC"][t] + f"({v}, {s_}, c->c)"
            else:
                n = (w >> 7) & 31
                if t == 0:
                    b = v if n == 0 else f"({v} << {n})"
                    cy = None if n == 0 else f"(({v} >> {32 - n}) & 1)"
                elif t == 1:
                    b = f"({v} >> {n})" if n else "0u"
                    cy = f"(({v} >> {n - 1}) & 1)" if n else f"({v} >> 31)"
                elif t == 2:
                    b = f"((uint32_t)((int32_t){v} >> {n if n else 31}))"
                    cy = f"(({v} >> {n - 1}) & 1)" if n else f"({v} >> 31)"
                elif n:
                    b = f"RT_ROR({v}, {n})"
                    cy = f"(({v} >> {n - 1}) & 1)"
                else:
                    b = f"(({v} >> 1) | ((uint32_t)c->c << 31))"
                    cy = f"({v} & 1)"
        a = rg(rn)
        ae, be = "a_", "b_"
        e2 = {"mov": be, "mvn": f"~{be}", "and": f"{ae} & {be}", "tst": f"{ae} & {be}", "eor": f"{ae} ^ {be}",
              "teq": f"{ae} ^ {be}", "orr": f"{ae} | {be}", "bic": f"{ae} & ~{be}", "add": f"{ae} + {be}",
              "cmn": f"{ae} + {be}", "sub": f"{ae} - {be}", "cmp": f"{ae} - {be}", "rsb": f"{be} - {ae}",
              "adc": f"{ae} + {be} + c->c", "sbc": f"{ae} - {be} - !c->c", "rsc": f"{be} - {ae} - !c->c"}[name]
        out = ["{", f"uint32_t a_ = {a if name not in ('mov', 'mvn') else '0'}, b_ = {b}, d_ = {e2};"]
        if S:
            if cy is not None and name in LOGICAL:
                out.append(f"uint32_t sc_ = {cy};")
            out.append(self.setnz("d_"))
            if name in ("add", "cmn"):
                out.append("c->c = (d_ < a_); c->v = (((a_ ^ d_) & (b_ ^ d_)) >> 31);")
            elif name == "adc":
                out.append("c->c = (d_ < a_) || (c->c && d_ == a_); c->v = (((a_ ^ d_) & (b_ ^ d_)) >> 31);")
            elif name in ("sub", "cmp"):
                out.append("c->c = (a_ >= b_); c->v = (((a_ ^ b_) & (a_ ^ d_)) >> 31);")
            elif name == "rsb":
                out.append("c->c = (b_ >= a_); c->v = (((a_ ^ b_) & (b_ ^ d_)) >> 31);")
            elif name == "sbc":
                out.append("c->c = (uint64_t)a_ >= (uint64_t)b_ + !c->c; c->v = (((a_ ^ b_) & (a_ ^ d_)) >> 31);")
            elif name == "rsc":
                out.append("c->c = (uint64_t)b_ >= (uint64_t)a_ + !c->c; c->v = (((a_ ^ b_) & (b_ ^ d_)) >> 31);")
            elif cy is not None:
                out.append("c->c = sc_;")
        if name not in ("tst", "teq", "cmp", "cmn"):
            if rd == 15:
                out.append("return rt_jump(c, d_);")
            else:
                out.append(f"c->r[{rd}] = d_;")
        out.append("}")
        return out

    @staticmethod
    def is_ls(w):
        if (w >> 28) == 15:
            return False
        if (w >> 26) & 3 == 1:
            return not ((w >> 25) & 1 and (w >> 4) & 1)
        return (w >> 26) & 3 == 0 and (w & 0x90) == 0x90 and (w & 0x60) != 0 and (w >> 25) & 1 == 0 and not (
            (w >> 20) & 1 == 0 and (w & 0x60) == 0x20 and False) and not ((w >> 21) & 1 and not (w >> 24) & 1)

    def lift_ls(self, w, addr):
        P, U_, W, L = (w >> 24) & 1, (w >> 23) & 1, (w >> 21) & 1, (w >> 20) & 1
        rn, rd = (w >> 16) & 15, (w >> 12) & 15
        sg = "+" if U_ else "-"
        word = (w >> 26) & 3 == 1
        if word:
            B, I = (w >> 22) & 1, (w >> 25) & 1
            if I:
                v = f"c->r[{w & 15}]"
                t, n = (w >> 5) & 3, (w >> 7) & 31
                off = {0: f"({v} << {n})" if n else v, 1: f"({v} >> {n})" if n else "0u",
                       2: f"((uint32_t)((int32_t){v} >> {n if n else 31}))",
                       3: f"RT_ROR({v}, {n})" if n else f"(({v} >> 1) | ((uint32_t)c->c << 31))"}[t]
            else:
                imm = w & 0xfff
                off = f"0x{imm:x}u"
            kind = ("ldrb" if B else "ldr") if L else ("strb" if B else "str")
        else:
            S, H = (w >> 6) & 1, (w >> 5) & 1
            if (w >> 22) & 1:
                off = f"0x{((w >> 4) & 0xf0) | (w & 15):x}u"
            else:
                off = f"c->r[{w & 15}]"
            if L:
                kind = ["", "ldrh", "ldrsb", "ldrsh"][S * 2 + H]
            else:
                kind = ["", "strh", "ldrd", "strd"][S * 2 + H]
        base = f"0x{addr + 8:08x}u" if rn == 15 else f"c->r[{rn}]"
        if word and not B and L and rn == 15 and P and not I and not W and rd != 15:
            pa = addr + 8 + (imm if U_ else -imm)
            return [f"c->r[{rd}] = 0x{struct.unpack_from('<I', self.rom, pa - self.base)[0]:08x}u;"]
        out = ["{", f"uint32_t base_ = {base}, off_ = {off}, nb_ = base_ {sg} off_;", f"uint32_t ea_ = {'nb_' if P else 'base_'};"]
        sz = {"ldr": "32", "str": "32", "ldrb": "8", "strb": "8", "ldrh": "16", "strh": "16", "ldrsb": "8", "ldrsh": "16", "ldrd": "32", "strd": "32"}[kind]
        wb = (P and W) or not P
        if kind in ("ldr", "ldrb", "ldrh", "ldrsb", "ldrsh"):
            e = {"ldr": "RT_ROR(rt_rd32(ea_ & ~3u), (ea_ & 3) * 8)", "ldrb": "rt_rd8(ea_)", "ldrh": "rt_rd16(ea_)",
                 "ldrsb": "(uint32_t)(int32_t)(int8_t)rt_rd8(ea_)", "ldrsh": "(uint32_t)(int32_t)(int16_t)rt_rd16(ea_)"}[kind]
            out.append(f"uint32_t v_ = {e};")
            if wb and rn != 15:
                out.append(f"c->r[{rn}] = nb_;")
            if rd == 15:
                out.append("return rt_jump(c, v_);")
            else:
                out.append(f"c->r[{rd}] = v_;")
        elif kind == "ldrd":
            out.append(f"uint32_t v0_ = rt_rd32(ea_), v1_ = rt_rd32(ea_ + 4);")
            if wb and rn != 15:
                out.append(f"c->r[{rn}] = nb_;")
            out.append(f"c->r[{rd}] = v0_; c->r[{rd + 1}] = v1_;")
        elif kind == "strd":
            out.append(f"rt_wr32(ea_, c->r[{rd}]); rt_wr32(ea_ + 4, c->r[{rd + 1}]);")
            if wb and rn != 15:
                out.append(f"c->r[{rn}] = nb_;")
        else:
            val = f"0x{addr + 12:08x}u" if rd == 15 else f"c->r[{rd}]"
            out.append(f"rt_wr{sz}(ea_, {val});")
            if wb and rn != 15:
                out.append(f"c->r[{rn}] = nb_;")
        out.append("}")
        return out

    def lift_misc(self, w, addr):
        """ARMv5TE extras decoded from the raw word: dsp multiplies, mrs/msr (cpsr), swp. None when not one of them"""
        rg = lambda n: f"0x{addr + 8:08x}u" if n == 15 else f"c->r[{n}]"
        half = lambda r, top: f"((int32_t)(int16_t)({rg(r)} >> 16))" if top else f"((int32_t)(int16_t){rg(r)})"
        if (w & 0x0ff00090) == 0x01000080 and not (w & 0x0f):   # placeholder never true; real tests below
            pass
        hi = w & 0x0ff00090
        rdh, rdl, rs, rm = (w >> 16) & 15, (w >> 12) & 15, (w >> 8) & 15, w & 15
        x, y = (w >> 5) & 1, (w >> 6) & 1
        if hi == 0x01600080:      # smulxy
            return [f"c->r[{rdh}] = (uint32_t)({half(rm, x)} * {half(rs, y)});"]
        if hi == 0x01000080:      # smlaxy (Q flag not modelled)
            return [f"c->r[{rdh}] = (uint32_t)({half(rm, x)} * {half(rs, y)} + (int32_t){rg(rdl)});"]
        if hi == 0x01400080:      # smlalxy
            return ["{", f"int64_t p_ = (int64_t){half(rm, x)} * {half(rs, y)} + (int64_t)(((uint64_t)c->r[{rdh}] << 32) | c->r[{rdl}]);",
                    f"c->r[{rdl}] = (uint32_t)p_; c->r[{rdh}] = (uint32_t)((uint64_t)p_ >> 32);", "}"]
        if hi == 0x01200080:      # smlawy / smulwy
            prod = f"(uint32_t)(((int64_t)(int32_t){rg(rm)} * {half(rs, y)}) >> 16)"
            return [f"c->r[{rdh}] = {prod}" + ("" if x else f" + {rg(rdl)}") + ";"] if True else None
        if (w & 0x0fbf0fff) == 0x010f0000:      # mrs
            if (w >> 22) & 1:
                return ['RT_UNIMPL("mrs spsr");']
            return [f"c->r[{rdl}] = (c->n << 31) | (c->z << 30) | (c->c << 29) | (c->v << 28) | rt_cpsr_ctl;"]
        if (w & 0x0fb0fff0) == 0x0120f000 or (w & 0x0fb0f000) == 0x0320f000:      # msr
            mask = (w >> 16) & 15
            if (w >> 22) & 1:
                return ['RT_UNIMPL("msr spsr");']
            if (w >> 25) & 1:
                rot = ((w >> 8) & 15) * 2
                v = (((w & 0xff) >> rot) | ((w & 0xff) << (32 - rot))) & 0xffffffff if rot else w & 0xff
                val = f"0x{v:x}u"
            else:
                val = rg(rm)
            out = ["{", f"uint32_t v_ = {val};"]
            if mask & 8:
                out.append("c->n = v_ >> 31; c->z = (v_ >> 30) & 1; c->c = (v_ >> 29) & 1; c->v = (v_ >> 28) & 1;")
            if mask & 1:
                out.append("rt_cpsr_ctl = (rt_cpsr_ctl & ~0xffu) | (v_ & 0xff);")
            out.append("}")
            return out
        if (w & 0x0fb00ff0) == 0x01000090:      # swp / swpb
            b = (w >> 22) & 1
            return ["{", f"uint32_t ea_ = {rg(rdh)}, n_ = {rg(rm)};",
                    f"uint32_t t_ = {'rt_rd8(ea_)' if b else 'RT_ROR(rt_rd32(ea_ & ~3u), (ea_ & 3) * 8)'};",
                    f"rt_wr{8 if b else 32}(ea_, n_);", f"c->r[{rdl}] = t_;", "}"]
        return None

    # ---- single instruction ----------------------------------------------------------------------------------------
    def setnz(self, d):
        return f"c->n = {d} >> 31; c->z = ({d} == 0);"

    def lift_insn(self, i, fstart, fend):
        """returns list of C statements for the instruction body (without the condition)"""
        name = self.md.insn_name(i.id)
        ops = i.operands
        addr = i.address
        R = lambda o: self.reg(o.reg, addr)
        S = i.update_flags
        out = []
        w = struct.unpack('<I', bytes(i.bytes))[0]
        m = self.lift_misc(w, addr)
        if m is not None:
            return m
        if self.is_dp(w):
            return self.lift_dp(w, addr)
        if self.is_ls(w):
            return self.lift_ls(w, addr)
        S = bool((w >> 20) & 1)

        def dest(o, expr):
            if o.reg == A.ARM_REG_PC:
                return [f"{{ uint32_t t_ = {expr}; return rt_jump(c, t_); }}"]
            return [f"{R(o)} = {expr};"]

        if name in ("lsl", "lsr", "asr", "ror", "rrx"):
            rd, rm = ops[0], ops[1]
            v = self.reg(rm.reg, addr)
            if len(ops) == 2:
                e, cy = self.shifted(rm, addr), self.carry_of(rm, addr)
            elif name == "rrx":
                e, cy = f"(({v} >> 1) | ((uint32_t)c->c << 31))", f"({v} & 1)"
            elif ops[2].type == A.ARM_OP_IMM:
                n = ops[2].imm
                e = {"lsl": f"({v} << {n})", "lsr": f"({v} >> {n})" if n < 32 else "0u",
                     "asr": f"((uint32_t)((int32_t){v} >> {min(n, 31)}))", "ror": f"RT_ROR({v}, {n})"}[name]
                cy = f"(({v} >> {32 - n}) & 1)" if name == "lsl" else f"(({v} >> {n - 1}) & 1)"
            else:
                n = self.reg(ops[2].reg, addr)
                e = {"lsl": f"RT_LSL({v}, {n})", "lsr": f"RT_LSR({v}, {n})", "asr": f"RT_ASR({v}, {n})", "ror": f"RT_RORR({v}, {n})"}[name]
                cy = None
            out = ["{", f"uint32_t d_ = {e};"]
            if S:
                out.append(self.setnz("d_"))
                if cy:
                    out.append(f"c->c = {cy};")
            out += dest(rd, "d_")
            out.append("}")
            return out
        if name in ("and", "eor", "orr", "bic", "mov", "mvn", "tst", "teq", "sub", "rsb", "add", "adc", "sbc", "rsc",
                    "cmp", "cmn"):
            two_op = name in ("mov", "mvn", "tst", "teq", "cmp", "cmn")
            if name in ("tst", "teq", "cmp", "cmn"):
                rd, rest = None, ops
            else:
                rd, rest = ops[0], ops[1:]
            if two_op and name not in ("tst", "teq", "cmp", "cmn"):
                a, b = None, rest[-1]
            else:
                a, b = rest[0], rest[1] if len(rest) > 1 else None
            av = self.val(a, addr) if a is not None else None
            bv = self.val(b, addr)
            sc = self.carry_of(b, addr) if name in LOGICAL else None
            if name == "mov":
                e = bv
            elif name == "mvn":
                e = f"~{bv}"
            elif name in ("and", "tst"):
                e = f"{av} & {bv}"
            elif name in ("eor", "teq"):
                e = f"{av} ^ {bv}"
            elif name == "orr":
                e = f"{av} | {bv}"
            elif name == "bic":
                e = f"{av} & ~{bv}"
            elif name in ("add", "cmn"):
                e = f"{av} + {bv}"
            elif name in ("sub", "cmp"):
                e = f"{av} - {bv}"
            elif name == "rsb":
                e = f"{bv} - {av}"
            elif name == "adc":
                e = f"{av} + {bv} + c->c"
            elif name == "sbc":
                e = f"{av} - {bv} - !c->c"
            else:  # rsc
                e = f"{bv} - {av} - !c->c"
            if name in ("tst", "teq", "cmp", "cmn"):
                S = True
            if rd is not None and rd.reg == A.ARM_REG_PC and not S:
                return dest(rd, e)
            out.append("{")
            # recompute with temporaries so that rd aliasing a source is harmless
            ae, be = "a_", "b_"
            e2 = {"mov": be, "mvn": f"~{be}", "and": f"{ae} & {be}", "tst": f"{ae} & {be}", "eor": f"{ae} ^ {be}",
                  "teq": f"{ae} ^ {be}", "orr": f"{ae} | {be}", "bic": f"{ae} & ~{be}", "add": f"{ae} + {be}",
                  "cmn": f"{ae} + {be}", "sub": f"{ae} - {be}", "cmp": f"{ae} - {be}", "rsb": f"{be} - {ae}",
                  "adc": f"{ae} + {be} + c->c", "sbc": f"{ae} - {be} - !c->c", "rsc": f"{be} - {ae} - !c->c"}[name]
            out.append(f"uint32_t a_ = {av if av is not None else '0'}, b_ = {bv}, d_ = {e2};")
            if S:
                out.append(self.setnz("d_"))
                if name in ("add", "cmn"):
                    out.append("c->c = (d_ < a_); c->v = (((a_ ^ d_) & (b_ ^ d_)) >> 31);")
                elif name in ("adc",):
                    out.append("c->c = (d_ < a_) || (c->c && d_ == a_); c->v = (((a_ ^ d_) & (b_ ^ d_)) >> 31);")
                elif name in ("sub", "cmp"):
                    out.append("c->c = (a_ >= b_); c->v = (((a_ ^ b_) & (a_ ^ d_)) >> 31);")
                elif name == "rsb":
                    out.append("c->c = (b_ >= a_); c->v = (((a_ ^ b_) & (b_ ^ d_)) >> 31);")
                elif name == "sbc":
                    out.append("c->c = (uint64_t)a_ >= (uint64_t)b_ + !c->c; c->v = (((a_ ^ b_) & (a_ ^ d_)) >> 31);")
                elif name == "rsc":
                    out.append("c->c = (uint64_t)b_ >= (uint64_t)a_ + !c->c; c->v = (((a_ ^ b_) & (b_ ^ d_)) >> 31);")
                elif sc:
                    out.append(f"c->c = {sc};")
            if rd is not None:
                out += dest(rd, "d_")
            out.append("}")
            return out
        if name in ("mul", "mla"):
            d, m, s_ = ops[0], ops[1], ops[2]
            e = f"{R(m)} * {R(s_)}" + (f" + {R(ops[3])}" if name == "mla" else "")
            out = [f"{R(d)} = {e};"]
            if S:
                out.append(self.setnz(R(d)))
            return out
        if name in ("umull", "umlal", "smull", "smlal"):
            lo, hi, m, s_ = ops
            sg = name[0] == "s"
            ty = "int64_t" if sg else "uint64_t"
            t32 = "int32_t" if sg else "uint32_t"
            acc = f" + (((uint64_t){R(hi)} << 32) | {R(lo)})" if name.endswith("lal") else ""
            out = ["{", f"uint64_t p_ = (uint64_t)(({ty})({t32}){R(m)} * ({ty})({t32}){R(s_)}){acc};",
                   f"{R(lo)} = (uint32_t)p_; {R(hi)} = (uint32_t)(p_ >> 32);"]
            if S:
                out.append(f"c->n = {R(hi)} >> 31; c->z = (p_ == 0);")
            out.append("}")
            return out
        if name == "clz":
            return [f"{R(ops[0])} = RT_CLZ({R(ops[1])});"]
        if name in ("ldr", "ldrb", "ldrh", "ldrsb", "ldrsh", "ldrt", "ldrbt", "str", "strb", "strh", "strt", "strbt"):
            rt = ops[0]
            if name == "ldr" and ops[1].type == A.ARM_OP_MEM and ops[1].mem.base == A.ARM_REG_PC and not ops[1].mem.index and rt.reg != A.ARM_REG_PC:
                pa = addr + 8 + ops[1].mem.disp
                w = struct.unpack_from("<I", self.rom, pa - self.base)[0]
                return [f"{R(rt)} = 0x{w:08x}u;"]
            post = ops[2] if len(ops) > 2 and ops[1].type == A.ARM_OP_MEM and ops[2].type != A.ARM_OP_MEM else None
            ea, wb = self.mem_addr(i, ops[1], addr, post)
            is_ld = name.startswith("ldr")
            sz = {"ldr": "32", "ldrt": "32", "ldrb": "8", "ldrbt": "8", "ldrh": "16", "ldrsb": "8", "ldrsh": "16", "str": "32",
                  "strt": "32", "strb": "8", "strbt": "8", "strh": "16"}[name]
            out.append("{")
            out.append(f"uint32_t ea_ = {ea};")
            if is_ld:
                rd_expr = f"rt_rd{sz}(ea_)"
                if name == "ldrsb":
                    rd_expr = "(uint32_t)(int32_t)(int8_t)" + rd_expr
                elif name == "ldrsh":
                    rd_expr = "(uint32_t)(int32_t)(int16_t)" + rd_expr
                elif name == "ldr":
                    rd_expr = "RT_ROR(rt_rd32(ea_ & ~3u), (ea_ & 3) * 8)"
                if wb:
                    out.append(wb.replace(ea, "ea_", 1) if post is None else wb)
                out += dest(rt, rd_expr) if rt.reg != A.ARM_REG_PC else [f"{{ uint32_t t_ = {rd_expr}; return rt_jump(c, t_); }}"]
            else:
                out.append(f"rt_wr{sz}(ea_, {R(rt)});" if rt.reg != A.ARM_REG_PC else f"rt_wr{sz}(ea_, 0x{addr + 12:08x}u);")
                if wb:
                    out.append(wb.replace(ea, "ea_", 1) if post is None else wb)
            out.append("}")
            return out
        if name in ("ldrd", "strd"):
            ea, wb = self.mem_addr(i, ops[2], addr, ops[3] if len(ops) > 3 else None)
            r1 = ops[0]
            r2n = f"c->r[{int(self.reg(r1.reg, addr)[5:-1]) + 1}]"
            out = ["{", f"uint32_t ea_ = {ea};"]
            if name == "ldrd":
                out += [f"{R(r1)} = rt_rd32(ea_); {r2n} = rt_rd32(ea_ + 4);"]
            else:
                out += [f"rt_wr32(ea_, {R(r1)}); rt_wr32(ea_ + 4, {r2n});"]
            if wb:
                out.append(wb.replace(ea, "ea_", 1) if len(ops) <= 3 else wb)
            out.append("}")
            return out
        if re.match(r"^(ldm|stm)(ia|ib|da|db)?$", name) or name in ("push", "pop"):
            if name == "push":
                mode, rn, regs, wbk, ld = "db", "c->r[13]", ops, True, False
            elif name == "pop":
                mode, rn, regs, wbk, ld = "ia", "c->r[13]", ops, True, True
            else:
                mode = name[3:] or "ia"
                rn, regs, wbk, ld = self.reg(ops[0].reg, addr), ops[1:], i.writeback, name.startswith("ldm")
            n = len(regs)
            order = sorted(regs, key=lambda o: int(self.reg(o.reg, addr)[5:-1]) if o.reg != A.ARM_REG_PC else 15)
            start = {"ia": "b_", "ib": "b_ + 4", "da": f"b_ - {4 * (n - 1)}", "db": f"b_ - {4 * n}"}[mode]
            newb = f"b_ + {4 * n}" if mode in ("ia", "ib") else f"b_ - {4 * n}"
            out = ["{", f"uint32_t b_ = {rn}, a_ = {start};"]
            if wbk and not ld:
                pass
            ret = None
            for o in order:
                if ld:
                    if o.reg == A.ARM_REG_PC:
                        out.append("{ uint32_t t_ = rt_rd32(a_); a_ += 4; ")
                        ret = "t_"
                    else:
                        out.append(f"{R(o)} = rt_rd32(a_); a_ += 4;")
                else:
                    out.append(f"rt_wr32(a_, {R(o) if o.reg != A.ARM_REG_PC else f'0x{addr + 12:08x}u'}); a_ += 4;")
            if wbk and not (ld and any(o.reg == i.operands[0].reg for o in regs) and name not in ("pop",)):
                out.append(f"{rn} = {newb};")
            if ret:
                out.append(f"return rt_jump(c, {ret}); }}")
            out.append("}")
            return out
        if name in ("b", "bl", "bx", "blx"):
            return self.lift_branch(i, name, fstart, fend)
        if name == "nop":
            return []
        if name == "swi" or name == "svc":
            return [f"rt_swi(c, {ops[0].imm});"]
        if name in ("mcr", "mcr2", "cdp", "cdp2", "ldc", "ldcl", "ldc2", "ldc2l", "stc", "stcl", "stc2", "stc2l"):
            return [f"/* cp15/coprocessor: {name} {i.op_str} (cache / tcm control, no effect on the host) */"]
        if name in ("mrc", "mrc2") and ops[2].type == A.ARM_OP_REG and ops[2].reg != A.ARM_REG_PC:
            return [f"{R(ops[2])} = 0; /* {name} {i.op_str} */"]
        self.unimpl[name] += 1
        return [f'RT_UNIMPL("{name} {i.op_str}");']

    def target_call(self, tgt):
        f = self.funcs.get(tgt) or self.ext.get(tgt)
        if f and f[0] == "OS_SaveContext":
            return "RT_SAVE_CONTEXT(c);"
        if f:
            return f"{rn(f[0])}(c);" if not f[2] else f"rt_call(c, 0x{tgt:08x}u);"
        k = bisect.bisect_right(self.starts, tgt) - 1
        if k >= 0:
            fa = self.starts[k]
            fn, sz, th = self.funcs[fa]
            if fa < tgt < fa + sz and not th and tgt % 4 == 0:
                self.alt.setdefault(fa, set()).add(tgt)
                return f"{rn(fn)}_e{tgt:08x}(c);"
        return f"rt_call(c, 0x{tgt:08x}u);"

    def lift_branch(self, i, name, fstart, fend):
        ops = i.operands
        if name in ("bx", "blx") and ops[0].type == A.ARM_OP_REG:
            r = self.reg(ops[0].reg, i.address)
            if name == "bx" and ops[0].reg == A.ARM_REG_LR:
                return ["return;"]
            if name == "blx":
                return [f"{{ uint32_t t_ = {r}; c->r[14] = 0x{i.address + 4:08x}u; rt_call(c, t_); }}"]
            return [f"{{ uint32_t t_ = {r}; return rt_jump(c, t_); }}"]
        tgt = ops[0].imm & 0xffffffff
        if name in ("bl", "blx"):
            f = self.funcs.get(tgt)
            if name == "blx":
                return [f"c->r[14] = 0x{i.address + 4:08x}u; rt_call(c, 0x{tgt:08x}u | 1);"]   # thumb target
            return [f"c->r[14] = 0x{i.address + 4:08x}u; {self.target_call(tgt)}"]
        if fstart <= tgt < fend:
            return [f"goto L_{tgt:08x};"]
        return [f"{self.target_call(tgt)} return;"]       # tail call into another function

    # ---- whole function --------------------------------------------------------------------------------------------
    def lift_function(self, addr, entry=None):
        name, size, thumb = self.funcs[addr]
        name = rn(name) + (f"_e{entry:08x}" if entry else "")
        if thumb:
            return f"/* {name}: thumb, not lifted */\nvoid {name}(Cpu *c) {{ RT_UNIMPL(\"thumb function {name}\"); }}\n"
        code = self.rom[addr - self.base: addr - self.base + size]
        insns = list(self.md.disasm(code, addr))
        fend = addr + size
        pool = set()
        for i in insns:
            if i.id == A.ARM_INS_LDR and len(i.operands) == 2 and i.operands[1].type == A.ARM_OP_MEM and i.operands[1].mem.base == A.ARM_REG_PC and not i.operands[1].mem.index:
                pool.add(i.address + 8 + i.operands[1].mem.disp)
        labels = set(self._lab.get(addr, ()))
        if entry:
            labels.add(entry)
        for i in insns:
            if i.id in (A.ARM_INS_B,) and i.operands and i.operands[0].type == A.ARM_OP_IMM:
                t = i.operands[0].imm & 0xffffffff
                if addr <= t < fend:
                    labels.add(t)
        # jump tables: add pc, pc, rX, lsl #2  -> following b instructions
        lines = [f"void {name}(Cpu *c) {{", "    const uint32_t lr0_ = c->r[14]; %s(0x%08x);" % ("RT_ENTER_OV" if self.module else "RT_ENTER", entry or addr)] + ([f"    goto L_{entry:08x};"] if entry else [])
        by_addr = {i.address: i for i in insns}
        for idx, i in enumerate(insns):
            if i.address in pool or i.id == 0:
                continue
            cond = i.cc
            body = []
            pcw = (i.id == A.ARM_INS_ADD and i.operands and i.operands[0].type == A.ARM_OP_REG and i.operands[0].reg == A.ARM_REG_PC
                   and len(i.operands) == 3 and i.operands[1].reg == A.ARM_REG_PC)
            if pcw:
                idxe = self.shifted(i.operands[2], i.address)
                body = ["{", f"uint32_t t_ = 0x{i.address + 8:08x}u + {idxe};", "switch (t_) {"]
                k = idx + 2
                while k < len(insns):
                    ins = insns[k]
                    if ins.id != A.ARM_INS_B or ins.address < i.address + 8:
                        break
                    t = ins.operands[0].imm & 0xffffffff
                    body.append(f"case 0x{ins.address:08x}u: goto L_{t:08x};")
                    labels.add(t)
                    k += 1
                if k == idx + 2:
                    # the target is straight-line code (e.g. the unrolled divide: `add pc, pc, rX, lsl #2` jumps into the middle of a
                    # run of adcs/sublo pairs): any later instruction of the function can be entered
                    for ins in insns[idx + 2:]:
                        if ins.address in pool or ins.id == 0:
                            continue
                        body.append(f"case 0x{ins.address:08x}u: goto L_{ins.address:08x};")
                        labels.add(ins.address)
                body += ["default: break; }", "}"]
            else:
                body = self.lift_insn(i, addr, fend)
            if i.address in labels:
                lines.append(f"L_{i.address:08x}:;")
            if cond in (A.ARM_CC_AL, A.ARM_CC_INVALID):
                lines += ["    " + b for b in body]
            elif cond in CCS:
                lines.append(f"    if ({CCS[cond]}) {{")
                lines += ["        " + b for b in body]
                lines.append("    }")
            else:
                lines += ["    RT_UNIMPL(\"unsupported condition\");"]
            lines[-1:] = lines[-1:]
        # a function that falls off the end tail-continues into the next one
        nxt = self.funcs.get(fend)
        if nxt and not nxt[2]:
            lines.append(f"    {rn(nxt[0])}(c);")
        lines.append("}")
        out = "\n".join(lines).replace("rt_jump(c, ", "rt_jump3(c, lr0_, ") + "\n"
        # labels referenced by jump tables may point past already emitted lines: they were registered before emission only
        # for branches seen earlier, so do a second pass if a label is used but undefined
        used = set(re.findall(r"goto (L_[0-9a-f]+);", out))
        defined = set(re.findall(r"^(L_[0-9a-f]+):;", out, re.M))
        if used - defined and (addr, entry) not in self._retried:
            self._retried.add((addr, entry))
            self._lab[addr] = labels | {int(u[2:], 16) for u in used}
            return self.lift_function(addr, entry)
        if used - defined:
            self.bad_labels.append((name, sorted(used - defined)))
        return out

    def _retry(self, addr, labels):
        return False


HEADER = '#include "rt.h"\n'
NL = chr(10)
HEADER_INC = '#include "lifted.h"' + NL


def main():
    args = sys.argv[1:]
    outdir = None
    if "--out" in args:
        k = args.index("--out"); outdir = args[k + 1]; del args[k:k + 2]
    stats = "--stats" in args
    module = None
    if "--module" in args:
        k = args.index("--module"); module = args[k + 1]; del args[k:k + 2]
    args = [a for a in args if a not in ("--stats", "--chunks")]
    L = Lifter(module)
    if args:
        sel = []
        byname = {v[0]: k for k, v in L.funcs.items()}
        for a in args:
            sel.append(int(a, 16) if a.startswith("0x") else byname[a])
    else:
        sel = sorted(L.funcs)
    chunks = []
    for a in sel:
        chunks.append(L.lift_function(a))
    done = set()
    extra = {}                                           # alternate entry points inside functions: addr -> name
    while True:
        todo = [(fa, t) for fa, ts in sorted(L.alt.items()) for t in sorted(ts) if (fa, t) not in done]
        if not todo:
            break
        for fa, t in todo:
            done.add((fa, t))
            chunks.append(L.lift_function(fa, t))
            extra[t] = f"{rn(L.funcs[fa][0])}_e{t:08x}"
    allf = {a: rn(v[0]) for a, v in L.funcs.items()}
    allf.update(extra)
    protos = "".join(f"void {n}(Cpu *c);\n" for _, n in sorted(allf.items()))
    tname = "rt_table_" + module if module else "rt_table"
    table = f"const RtEntry {tname}[] = {{\n" + "".join(f"    {{0x{a:08x}u, {allf[a]}}},\n" for a in sorted(allf)) + "};\n"
    table += f"const uint32_t {tname}_len = {len(allf)};\n"
    text = HEADER + protos + "\n".join(chunks) + "\n" + table
    if outdir and "--chunks" in sys.argv:
        os.makedirs(outdir, exist_ok=True)
        tag = ("_" + module) if module else ""
        hname = "lifted%s.h" % tag
        inc = HEADER_INC if not module else '#include "lifted_%s.h"' % module + NL
        if module:
            open(os.path.join(outdir, hname), "w").write('#include "lifted.h"' + NL + protos)
        else:
            open(os.path.join(outdir, hname), "w").write(HEADER + protos)
        per = 150
        for k in range(0, len(chunks), per):
            open(os.path.join(outdir, f"lifted{tag}_{k // per:03d}.c"), "w").write(inc + NL.join(chunks[k:k + per]))
        open(os.path.join(outdir, f"lifted{tag}_table.c"), "w").write(inc + table)
        with open(os.path.join(outdir, f"lifted_syms{tag}.h"), "w") as f:
            for a, n in sorted(allf.items()):
                f.write(f"#define SYM_{n} 0x{a:08x}u" + NL)
        print(f"{len(sel)} functions -> {outdir}/lifted{tag}_*.c ({(len(chunks) + per - 1) // per} chunks)")
    elif outdir:
        os.makedirs(outdir, exist_ok=True)
        open(os.path.join(outdir, "lifted.c"), "w").write(text)
        print(f"{len(sel)} functions -> {outdir}/lifted.c")
    elif not stats:
        print(text)
    if stats:
        print("unimplemented mnemonics:", dict(L.unimpl.most_common()))
        print("functions with undefined labels:", len(L.bad_labels), L.bad_labels[:5])


if __name__ == "__main__":
    main()
