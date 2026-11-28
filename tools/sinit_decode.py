"""Tiny symbolic decompiler for the straight-line static-initialiser stubs (__sinit_*) and similar glue code.

It walks an ARM function that consists only of: push {r3,lr}/{r4,lr}, sub/add sp, literal-pool loads, mov #imm / mov rd,rm,
add rd,sp,#k, bl, strb/str and the epilogue, tracks what each register holds, and emits C++ statements.

decode(words, relocs, known) -> dict(body=..., protos={name: proto}, data={name}, funcs={name}) or None
  known: {callee: (ret, [param types])} signatures that are already fixed elsewhere (float parameters etc.)
"""
import struct

M = 0xFFFFF000


def arm_imm(x):
    rot = ((x >> 8) & 0xF) * 2
    v = x & 0xFF
    return ((v >> rot) | (v << (32 - rot))) & 0xFFFFFFFF if rot else v


def f32(bits):
    return struct.unpack("<f", struct.pack("<I", bits))[0]


def fmt_float(bits):
    v = f32(bits)
    if v != v or v in (float("inf"), float("-inf")):
        return None
    s = f"{v:.9g}"
    if "e" not in s and "." not in s:
        s += ".0"
    return s + "f"


class Val:
    def __init__(self, kind, a=None, fresh=True):
        self.kind, self.a, self.fresh = kind, a, fresh      # kind: sym | const | local | call | none


FAIL = []


def decode(w, rl, known):
    n = len(w)
    reg = {}                  # reg index -> Val
    stmts = []
    protos = {}
    data, funcs = set(), set()
    frame = 0
    locals_ = set()
    uses, use_at, call_ret = {}, {}, {}
    ncalls = [0]
    i = 0
    if n < 3:
        return FAIL.append(('%08x' % (w[i] if i < n else 0), i)) or None
    # prologue
    leaf = False
    if w[0] == 0xE92D4008 or w[0] == 0xE92D4010:
        i = 1
    else:
        leaf = True                    # no frame: ends in `bx lr` or a tail call `bx r12`
        i = 0
    if w[i] & 0xFFFFF000 == 0xE24DD000:
        frame = arm_imm(w[i]); i += 1
    stackargs = {}
    nmem = [0]
    tail_flag = [False]

    def pool(j):
        o = j * 4
        if o in rl:
            return Val("sym", rl[o])
        return Val("const", w[j])

    def expr_of(v, ty=None):
        if v.kind == "sym":
            s = v.a
            if s.startswith("data_"):
                data.add(s)
                if ty == "int":
                    return f"(int)&{s}"
                if ty and ty.endswith("*") and ty.replace(" ", "") not in ("int*", "void*"):
                    return f"({ty})&{s}"
                return f"&{s}"
            if s.startswith("func_"):
                funcs.add(s)
                return f"(int){s}" if ty == "int" else f"(void *){s}"
            return FAIL.append(('%08x' % (w[i] if i < n else 0), i)) or None
        if v.kind == "const":
            if ty == "float":
                return fmt_float(v.a)
            if ty and ty.endswith("*"):
                return f"({ty}){v.a if v.a < 0x80000000 else v.a - (1 << 32)}"
            return f"{v.a}" if v.a < 0x8000_0000 else f"{v.a - (1 << 32)}"
        if v.kind == "local":
            locals_.add(v.a)
            return f"(int)&l{v.a}" if ty == "int" else f"&l{v.a}"
        if v.kind == "mem":
            return v.a
        if v.kind == "call":
            if call_ret.get(v.a) == "void":
                return None
            uses[v.a] = uses.get(v.a, 0) + 1
            use_at.setdefault(v.a, []).append(len(stmts))
            tys = ty if (ty and (ty == "int" or ty.endswith("*"))) else "int"
            return f"@c{v.a}|{tys}@"
        return FAIL.append(('%08x' % (w[i] if i < n else 0), i)) or None

    def end_ok(j):
        if leaf:
            return w[j] == 0xE12FFF1E
        # epilogue: [add sp,sp,#frame] pop {r3,pc}/{r4,pc}
        k = j
        if frame:
            if not (w[k] & M == 0xE28DD000 and arm_imm(w[k]) == frame):
                return False
            k += 1
        return w[k] in (0xE8BD8008, 0xE8BD8010) and all(rl.get(x * 4) is not None or True for x in range(k + 1, n))

    last_bl_idx = -1
    while i < n:
        x = w[i]
        # epilogue check
        if end_ok(i):
            break
        if leaf and x == 0xE12FFF1C and 12 in reg and reg[12].kind == "sym" and reg[12].a.startswith("func_"):
            tail = reg.pop(12).a
            funcs.add(tail)
            nstack = len(stackargs)
            if tail in known:
                ret, ptypes = known[tail]
                k = min(len(ptypes), 4)
            else:
                fresh = [r for r in range(4) if r in reg and reg[r].fresh]
                k = (max(fresh) + 1) if fresh else 0
                ptypes, ret = None, None
            if nstack:
                return FAIL.append(("tail-stack", i)) or None
            targs = []
            for r in range(k):
                if r not in reg:
                    return FAIL.append(("tail-noreg", i)) or None
                ty = ptypes[r] if ptypes else "int"
                e = expr_of(reg[r], "float" if ty.startswith("float") else (ty if (ty == "int" or ty.endswith("*")) else "int"))
                if e is None:
                    return FAIL.append(("tail-expr", i)) or None
                targs.append((e, reg[r]))
            if ptypes is None:
                protos[tail] = ("int", ["int"] * len(targs))
            cid = ncalls[0]
            ncalls[0] += 1
            call_ret[cid] = None
            stmts.append(["call", f"{tail}({', '.join(e for e, _ in targs)})", cid])
            i = n
            tail_flag[0] = (ret != "void")
            break
        if (x & 0xFFFF0000) == 0xE59F0000:
            d = (x >> 12) & 0xF
            j = (i * 4 + 8 + (x & 0xFFF)) // 4
            if j >= n:
                return FAIL.append(('%08x' % (w[i] if i < n else 0), i)) or None
            reg[d] = pool(j)
        elif (x & 0xFFFF0000) == 0xE3A00000:                 # mov rd,#imm
            reg[(x >> 12) & 0xF] = Val("const", arm_imm(x))
        elif (x & 0xFFFF0000) == 0xE28D0000:                 # add rd,sp,#k
            reg[(x >> 12) & 0xF] = Val("local", arm_imm(x))
        elif x & 0xFFFF0FF0 == 0xE1A00000 and (x >> 16) & 0xF == 0:     # mov rd,rm
            m = x & 0xF
            if m not in reg:
                return FAIL.append(('%08x' % (w[i] if i < n else 0), i)) or None
            v = reg[m]
            reg[(x >> 12) & 0xF] = Val(v.kind, v.a, True)
        elif (x & 0xFFF00000) == 0xE5900000 and ((x >> 16) & 0xF) not in (0xF, 0xD):      # ldr rd,[rn,#k]
            d, nreg, off = (x >> 12) & 0xF, (x >> 16) & 0xF, x & 0xFFF
            if nreg not in reg or reg[nreg].kind != "sym" or not reg[nreg].a.startswith("data_"):
                return FAIL.append(('%08x' % x, i)) or None
            data.add(reg[nreg].a)
            mname = f"m{nmem[0]}"
            nmem[0] += 1
            stmts.append(["decl", f"{mname} = *(int *)((char *)&{reg[nreg].a} + {off});", None])
            reg[d] = Val("mem", mname, True)
            reg[nreg].fresh = False
        elif (x & 0xFFFF0000) == 0xE58D0000:                # str rd,[sp,#k]: outgoing stack argument
            d, off = (x >> 12) & 0xF, x & 0xFFF
            if d not in reg or off % 4:
                return FAIL.append(('%08x' % x, i)) or None
            stackargs[off // 4] = reg[d]
            reg[d].fresh = False
        elif (x >> 24) == 0xEB:                            # bl
            callee = rl.get(i * 4)
            if not callee or callee.startswith("."):
                return FAIL.append(('bl-name', i)) or None
            funcs.add(callee)
            nstack = len(stackargs)
            if callee in known:
                ret, ptypes = known[callee]
                k = min(len(ptypes), 4)
                if len(ptypes) - 4 != nstack and not (len(ptypes) <= 4 and nstack == 0):
                    return FAIL.append(("stackarity", i)) or None
            else:
                # arity = highest fresh register + 1 (r0 counts when it holds an unconsumed call result)
                fresh = [r for r in range(4) if r in reg and reg[r].fresh]
                k = (max(fresh) + 1) if fresh else 0
                ptypes, ret = None, None
            args = []
            for r in range(k):
                if r not in reg:
                    return FAIL.append(('bl-noreg', i)) or None
                ty = ptypes[r] if ptypes else "int"
                if ty.startswith("float"):
                    e = expr_of(reg[r], "float")
                elif ty == "int" or ty.endswith("*"):
                    e = expr_of(reg[r], ty)
                else:
                    e = expr_of(reg[r], "int")
                if e is None:
                    return FAIL.append(('bl-expr', i, r, reg[r].kind, str(reg[r].a)[:40], ty, callee)) or None
                args.append((e, reg[r]))
            for q in range(nstack):
                if q not in stackargs:
                    return FAIL.append(("stackhole", i)) or None
                ty = ptypes[4 + q] if ptypes else "int"
                if ty.startswith("float"):
                    e = expr_of(stackargs[q], "float")
                elif ty == "int" or ty.endswith("*"):
                    e = expr_of(stackargs[q], ty)
                else:
                    e = expr_of(stackargs[q], "int")
                if e is None:
                    return FAIL.append(("stackexpr", i)) or None
                args.append((e, stackargs[q]))
            stackargs.clear()
            if ptypes is None:
                pt = ["int"] * len(args)
                ret = "int"
                prev = protos.get(callee)
                if prev and prev[1] != pt:
                    return FAIL.append(('bl-protoclash', i)) or None
                protos[callee] = (ret, pt)
            call = f"{callee}({', '.join(e for e, _ in args)})"
            for r in list(reg):
                if r <= 3:
                    del reg[r]
            cid = ncalls[0]
            ncalls[0] += 1
            call_ret[cid] = ret if callee in known else None
            if not (callee in known and ret == "void"):
                reg[0] = Val("call", cid, True)
            stmts.append(["call", call, cid])               # [kind, text, id]
        elif x & 0xFFF00000 == 0xE5C00000 or x & 0xFFF00000 == 0xE5800000:   # strb / str rd,[rn,#k]
            d, nreg, off = (x >> 12) & 0xF, (x >> 16) & 0xF, x & 0xFFF
            if d not in reg or nreg not in reg:
                return FAIL.append(('%08x' % (w[i] if i < n else 0), i)) or None
            vd = reg[d]
            base = reg[nreg]
            base.fresh = False
            if base.kind != "sym":
                return FAIL.append(('%08x' % (w[i] if i < n else 0), i)) or None
            be = expr_of(base)
            if be is None:
                return FAIL.append(('%08x' % (w[i] if i < n else 0), i)) or None
            byte = (x & 0xFFF00000) == 0xE5C00000
            cast = "u8" if byte else "int"
            ve = expr_of(vd, None)
            if ve is None:
                return FAIL.append(('%08x' % (w[i] if i < n else 0), i)) or None
            if vd.kind == "call":
                callee = stmts[[st[2] if st[0] == "call" else -1 for st in stmts].index(vd.a)][1].split("(")[0]
                if byte and callee in protos:
                    protos[callee] = ("int", protos[callee][1])
            stmts.append(["store", f"*({cast} *)((char *){be} + {off}) = ({cast}){ve};", None])
            reg[d] = Val(vd.kind, vd.a, False)
        else:
            return FAIL.append(('%08x' % (w[i] if i < n else 0), i)) or None
        i += 1
    else:
        return FAIL.append(('%08x' % (w[i] if i < n else 0), i)) or None
    # resolve call-result placeholders: inline a single adjacent use, otherwise introduce a temporary
    import re
    ids = [st[2] for st in stmts if st[0] == "call"]
    pos = {st[2]: k for k, st in enumerate(stmts) if st[0] == "call"}
    tmp = {}
    for cid in ids:
        u = uses.get(cid, 0)
        if u == 0:
            continue
        consumer = min(use_at[cid])
        between_calls = any(stmts[k][0] == "call" for k in range(pos[cid] + 1, consumer))
        if u > 1 or between_calls:
            tmp[cid] = f"t{len(tmp)}"
    def render(text):
        def sub(m):
            cid, tys = int(m.group(1)), m.group(2)
            if cid in tmp:
                return tmp[cid] if tys == "int" else f"({tys}){tmp[cid]}"
            return f"({tys})(" + render(stmts[pos[cid]][1]) + ")"
        return re.sub(r"@c(\d+)\|([^@]+)@", sub, text)
    final = []
    for kind, text, cid in stmts:
        if kind == "call":
            if cid in tmp:
                final.append(f"int {tmp[cid]} = {render(text)};")
            elif uses.get(cid, 0) == 0:
                final.append(render(text) + ";")
            continue
        final.append(render(text))     # store / decl
    if tail_flag[0] and final and final[-1].endswith(';'):
        final[-1] = 'return (int)' + final[-1]
    body = ""
    if locals_:
        body += " ".join(f"int l{o};" for o in sorted(locals_, reverse=True)) + " "
    if nmem[0]:
        body += " ".join(f"int m{q};" for q in reversed(range(nmem[0]))) + " "
    body += " ".join(final)
    return dict(body=body, protos=protos, data=data, funcs=funcs, tail=tail_flag[0])
