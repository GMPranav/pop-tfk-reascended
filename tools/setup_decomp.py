"""Set up the matching decompilation (optional: the PC port does not need it, see tools/bootstrap.py).

  python tools/setup_decomp.py --rom <your .nds> [--bios7 <ARM7 BIOS>] [--junction <folder>]

Needs, none of them part of the repository:
  tools/bin/dsd.exe                 ds-decomp
  tools/mwcc_extract/               CodeWarrior for DS (mwccarm 2.0 sp2) and its license.dat
  tools/nitrosdk_extract/           Nitro SDK 4.2
  an ARM7 BIOS dump                 dsd needs it to decrypt the ROM's secure area (default firmware/biosnds7.rom)

Runs `dsd rom extract` (unless extract/config.yaml is there already) and `dsd delink` (target objects in build/delinks/).
CodeWarrior cannot take -I paths with spaces. If this folder's path has one, a directory junction without spaces that points
here is created (default: <this drive>/tfk-decomp, or --junction) and remembered in build/decomp_root.txt for the tools that
compile with absolute paths (b2cmp.py, libcmp.py, libscan.py).
"""
import argparse
import os
import subprocess
import sys

import decomp_files

ROOT = decomp_files.ROOT


def die(msg):
    sys.exit("setup_decomp: " + msg)


def need(path, what):
    if not os.path.exists(os.path.join(ROOT, path)):
        die("%s is missing (%s)" % (path, what))
    return os.path.join(ROOT, path)


def make_junction(link):
    link = os.path.abspath(link)
    if " " in link:
        die("the junction path may not contain spaces: " + link)
    if os.path.exists(link):
        if os.path.normcase(os.path.realpath(link)) != os.path.normcase(os.path.realpath(ROOT)):
            die("%s exists and points somewhere else; choose another --junction" % link)
    else:
        r = subprocess.run(["cmd", "/c", "mklink", "/J", link, ROOT], capture_output=True, text=True)
        if r.returncode:
            die("could not create the junction %s: %s" % (link, (r.stderr or r.stdout).strip()))
        print("junction", link, "->", ROOT)
    return link


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--rom", help="your .nds dump (needed only while extract/ is missing)")
    ap.add_argument("--bios7", default=os.path.join(ROOT, "firmware", "biosnds7.rom"), help="ARM7 BIOS dump")
    ap.add_argument("--junction", help="folder to create as a junction to this checkout, when its path has spaces")
    a = ap.parse_args()
    dsd = need("tools/bin/dsd.exe", "ds-decomp")
    need("tools/mwcc_extract/mwccarm/2.0/sp2/mwccarm.exe", "CodeWarrior for DS")
    need("tools/mwcc_extract/mwccarm/license.dat", "CodeWarrior license file")
    need("tools/nitrosdk_extract", "Nitro SDK 4.2")
    if not os.path.exists(os.path.join(ROOT, "extract", "config.yaml")):
        if not a.rom or not os.path.isfile(a.rom):
            die("give your ROM with --rom")
        if not os.path.isfile(a.bios7):
            die("give an ARM7 BIOS dump with --bios7")
        if os.path.isdir(os.path.join(ROOT, "extract")):
            die("extract/ holds only the images tools/bootstrap.py wrote; move it away so that dsd can extract the whole ROM")
        subprocess.run([dsd, "rom", "extract", "-r", os.path.abspath(a.rom), "-7", os.path.abspath(a.bios7), "-o", "extract"],
                       cwd=ROOT, check=True)
    subprocess.run([dsd, "delink", "-c", "config/arm9/config.yaml"], cwd=ROOT, check=True)
    root = ROOT
    if " " in ROOT:
        root = make_junction(a.junction or os.path.join(os.path.splitdrive(ROOT)[0] + os.sep, "tfk-decomp"))
    os.makedirs(os.path.join(ROOT, "build"), exist_ok=True)
    open(os.path.join(ROOT, decomp_files.ROOT_FILE), "w").write(root + "\n")
    print("Ready: python tools/mwbuild.py && python tools/coverage.py")


if __name__ == "__main__":
    main()
