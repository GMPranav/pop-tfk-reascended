"""Scripted play-through of the PC build, fast and deterministic (headless, PC_DET time), to reproduce a situation or check a change.
  python tools/playtest.py scenario.txt [--save new|<save file>] [--det 30000] [--out scratch/playtest]
Scenario lines (frames count from the start of the level once `new_game` / `continue_game` has brought the game there; # comments):
  new_game | continue_game            menu macro that ends in the level, with the first text boxes dismissed (new_game needs --save new, the default)
  wait N                              do nothing for N frames
  move r|l N [w]                      hold the move key N frames (w = walking)
  action [N] | drop [N] | climb [N]               press the action / drop key for N frames (default 4; the game polls once per frame, a one-frame press can fall between two polls)
  touch X Y [N]                       hold the stylus at X,Y (lower screen pixels) N frames (default 3)
  shot NAME                           screenshot (both screens) as <out>/NAME.png at the current frame
  end [N]                             stop N frames later (default 60)
Prints the prince's state changes and the injected actions; the screenshots are written as PNG (needs Pillow).
The speed comes from PC_DET (time advances only while the game waits, ~10x faster than real time); frame numbers differ from a real-time run."""
import os, subprocess, sys

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")
MENU = "800-840:128,22,1200-1240:128,23,1600-1640:128,78"                                                       # language, slot, new game / continue
STORY = "".join(",%d-%d:128,96" % (f, f + 14) for f in range(2400, 12000, 150))                                  # taps through the story of a new game


def main():
    args = sys.argv[1:]
    if not args: raise SystemExit(__doc__)
    opt = lambda k, d: args[args.index(k) + 1] if k in args else d
    save = opt("--save", "new"); det = opt("--det", "30000"); out = opt("--out", os.path.join(ROOT, "scratch", "playtest"))
    steps = [ln.split("#")[0].split() for ln in open(args[0]) if ln.split("#")[0].strip()]
    touch, move, shots, stop, t = [], [], [], None, 0
    continued = False; abs_touch = ''
    for st in steps:
        c = st[0]
        if c == "new_game": touch.append("+100-104:128,96,+250-254:128,96"); t = 400        # taps that dismiss the level's first text boxes, then it is the player's turn
        elif c == "new_game_dialog": t = 0
        elif c == "continue_game": continued = True; touch.append("+0-0:0,0"); abs_touch = "2400-2430:128,96"; t = 400        # the world map: a tap on the prince enters the selected level
        elif c == "wait": t += int(st[1])
        elif c == "move": n = int(st[2]); move.append("+%d-%d:%s%s" % (t, t + n - 1, st[1], "w" if "w" in st[3:] else "")); t += n
        elif c in ("action", "drop", "climb"): n = int(st[1]) if len(st) > 1 else 4; move.append("+%d-%d:%s" % (t, t + n - 1, {"action": "a", "drop": "d", "climb": "c"}[c])); t += n
        elif c == "touch": n = int(st[3]) if len(st) > 3 else 3; touch.append("+%d-%d:%s,%s" % (t, t + n - 1, st[1], st[2])); t += n
        elif c == "shot": shots.append((t, st[1]))
        elif c == "end": stop = t + (int(st[1]) if len(st) > 1 else 60)
        else: raise SystemExit("unknown step " + c)
    if stop is None: stop = t + 60
    os.makedirs(out, exist_ok=True)
    env = dict(os.environ, PC_HEADLESS="1", PC_DET=det, PC_RENDER3D=os.environ.get("PT_R3D", "1"), PC_SECS=opt("--secs", "150"), PC_SYNC="hero", PC_TRACE_HERO="1", PC_TRACE_ACTION="1", PC_GXSTAT=os.environ.get("PC_GXSTAT","0"),
               PC_TOUCH=MENU + (("," + abs_touch) if continued else STORY) + "".join("," + x for x in touch), PC_STOP_FRAME="+%d" % stop)
    if move: env["PC_MOVE"] = ",".join(move)
    if shots: env["PC_SHOTS"] = ",".join("+%d" % f for f, _ in shots); env["PC_SHOTDIR"] = out
    sav = os.path.join(out, "run.sav")
    if save == "new":
        if os.path.exists(sav): os.remove(sav)
    else:
        open(sav, "wb").write(open(save, "rb").read())
    env["PC_SAVE"] = sav
    r = subprocess.run([os.environ.get("PC_EXE") or os.path.join(ROOT, "game", "TFK_PC.exe")], env=env, capture_output=True, text=True, cwd=ROOT)
    for ln in r.stderr.splitlines():
        if ln.startswith(("[texhd]", "[sprite]", "[setstate]", "[action]", "[mode]", "[gxstat]", "[gxpoly]", "[texm]", "[glcmp]", "[gx]", "[glr]", "[perf]", "[shadow]", "[sh2]", "[transl]", "[hero]", "[material]", "[proj]", "[sun]", "[sundir]", "[spr]", "[line]", "[blend]", "[text]", "[hdmiss]", "[hdskip]", "[red]")) or "fault" in ln or "time limit" in ln: print(ln)
    try:
        from PIL import Image
        for f, name in shots:
            ppm = os.path.join(out, "shot_%d.ppm" % f)
            if os.path.exists(ppm): Image.open(ppm).save(os.path.join(out, name + ".png")); os.remove(ppm); print("shot", os.path.join(out, name + ".png"))
    except ImportError: print("(Pillow missing: screenshots stay as .ppm)")


if __name__ == "__main__": main()
