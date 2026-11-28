"""Print annotated disassembly of delinked functions: python tools/dis_unit.py <unit> func [func...]"""
import os, re, shutil, subprocess, sys
# LLVM's objdump: named by LLVM_OBJDUMP, on PATH, or in the default LLVM install folder
O = (os.environ.get("LLVM_OBJDUMP") or shutil.which("llvm-objdump")
     or os.path.join(os.environ.get("ProgramFiles", ""), "LLVM", "bin", "llvm-objdump.exe"))
if not os.path.exists(O):
    sys.exit("llvm-objdump not found: install LLVM, put it on PATH or set LLVM_OBJDUMP")
unit = sys.argv[1]
t = subprocess.run([O, "-dr", "--triple=armv5te", f"build/delinks/{unit}.o"], capture_output=True, text=True).stdout
for fn in sys.argv[2:]:
    m = re.search(r"^[0-9a-f]+ <%s>:\n(.*?)(?=\n[0-9a-f]+ <(?:func_|__sinit|[A-Za-z])[^.>]*>:|\Z)" % fn, t, re.S | re.M)
    print("=====", fn)
    print(m.group(1).rstrip() if m else "?")
