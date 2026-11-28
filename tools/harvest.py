"""Scripted play sessions with capture on (PC_CAPTURE=1), headless and deterministic, followed by the neural bake of what was captured.
  python tools/harvest.py --model <RealESRGAN weights.pth> [--save scratch/user.sav] [--frames 4000] [--scenario NAME ...] [--no-bake]
(--model is for the bake at the end; not needed with --no-bake.)
A scenario starts from the world map of the save (menu taps, then taps on the map: a tap on a node moves the prince there, a tap on the prince enters the
level) and then runs a simple bot in the level: runs right in bursts, presses the action key (roll / jump / wall run), sometimes turns back and drops.
Which levels can be reached depends on the save (the nodes it has unlocked); the bot does not fight. Everything new the game draws is written to
game/data/capture/ and baked by tools/bake_captured.py (needs tools/venv with torch + CUDA); the game itself never runs the neural net."""
import os, random, shutil, subprocess, sys

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")
MENU = "800-840:128,22,1200-1240:128,23,1600-1640:128,78"                  # language, slot, continue (world map of the save)
# name -> taps on the map (frame ranges are absolute): the first entry moves to a node, the last one enters the level
SCENARIOS = {
    "map_current": ["2320-2340:191,100", "2700-2720:127,90"],                                    # enter the level of the node the prince stands on
    "map_next":    ["2320-2340:191,100", "2700-2720:235,97", "3400-3420:127,90"],                # walk to the next node on the right, enter its level
    "map_arrows":  ["2320-2340:191,100", "2700-2790:34,156", "2900-2990:222,156"],              # hold both scroll arrows (their pressed frames); no level, no bot
}
NOBOT = {"map_arrows"}
NEW_GAME = "new_game"                                                                           # level 1 of a fresh game through tools/playtest.py (coins are collected on the way: the counter animation)


def bot(start, frames, seed):
    rng = random.Random(seed); t = start; out = []
    while t < start + frames:
        r = rng.random()
        if r < 0.55: n = rng.randint(40, 140); out.append("%d-%d:r" % (t, t + n)); t += n
        elif r < 0.75: n = rng.randint(30, 90); out.append("%d-%d:rw" % (t, t + n)); t += n
        elif r < 0.85: n = rng.randint(20, 60); out.append("%d-%d:l" % (t, t + n)); t += n
        elif r < 0.93: out.append("%d-%d:a" % (t, t + 4)); t += 14
        else: out.append("%d-%d:d" % (t, t + 4)); t += 20
        if rng.random() < 0.3: out.append("%d-%d:ra" % (t, t + 4)); t += 10
    return ",".join(out)


def exe():
    """the freshly built game next to the data (game/TFK_harvest.exe), so a running game does not block it; falls back to game/TFK_PC.exe"""
    b = os.path.join(ROOT, "build", "pc", "tfk.exe"); h = os.path.join(ROOT, "game", "TFK_harvest.exe")
    if os.path.exists(b) and (not os.path.exists(h) or os.path.getmtime(b) > os.path.getmtime(h)): shutil.copy(b, h)
    return h if os.path.exists(h) else os.path.join(ROOT, "game", "TFK_PC.exe")


def run_new_game(frames):
    rng = random.Random(7); lines = ["new_game", "wait 20"]; t = 0
    while t < frames:
        r = rng.random()
        if r < 0.55: n = rng.randint(40, 140); lines.append("move r %d" % n); t += n
        elif r < 0.75: n = rng.randint(30, 90); lines.append("move r %d w" % n); t += n
        elif r < 0.85: n = rng.randint(20, 60); lines.append("move l %d" % n); t += n
        elif r < 0.93: lines.append("action 4"); t += 14
        else: lines.append("drop 4"); t += 20
    lines.append("end")
    f = os.path.join(ROOT, "scratch", "harvest_new_game.txt"); open(f, "w").write(chr(10).join(lines) + chr(10))
    env = dict(os.environ, PC_CAPTURE="1", PT_R3D="2", PC_RENDER_ALL="1", PC_EXE=exe())
    r = subprocess.run([sys.executable, "-I", os.path.join(ROOT, "tools", "playtest.py"), f, "--out", os.path.join(ROOT, "scratch", "harvest_ng"), "--secs", "900"], env=env, capture_output=True, text=True, cwd=ROOT)
    print("%-12s frames %d  %s" % (NEW_GAME, frames, "ok" if "faults=0" in r.stdout + r.stderr or r.returncode == 0 else "check"))


def run(name, taps, save, frames):
    last = int(taps[-1].split("-")[0]) if taps else 2700
    if name in NOBOT: frames = 150
    start = last + (100 if name in NOBOT else 900)                           # the level has loaded and its first text boxes were dismissed
    touch = [MENU] + taps + ([] if name in NOBOT else ["%d-%d:128,96" % (f, f + 14) for f in range(last + 500, last + 900, 120)])
    sav = os.path.join(ROOT, "scratch", "harvest_%s.sav" % name); shutil.copy(save, sav)
    env = dict(os.environ, PC_HEADLESS="1", PC_DET="30000", PC_RENDER3D="2", PC_RENDER_ALL="1", PC_SECS="900", PC_CAPTURE="1", PC_SAVE=sav,
               PC_TOUCH=",".join(touch), PC_MOVE=("" if name in NOBOT else bot(start, frames, name)), PC_STOP_FRAME=str(start + frames + 100), PC_SHOTS=str(start + frames), PC_SHOTDIR=os.path.join(ROOT, "scratch"))
    r = subprocess.run([exe()], env=env, capture_output=True, text=True, cwd=ROOT)
    cap = [l for l in r.stderr.splitlines() if l.startswith("[capture]")]
    print("%-12s frames %d  new captures %d  %s" % (name, start + frames, len(cap), "faults" if "fault" in r.stderr and "faults=0" not in r.stderr else "ok"))
    try: os.remove(sav)
    except OSError: pass


def main():
    a = sys.argv[1:]; opt = lambda k, d: a[a.index(k) + 1] if k in a else d
    save = opt("--save", os.path.join(ROOT, "scratch", "user.sav")); frames = int(opt("--frames", "4000"))
    names = [a[i + 1] for i, x in enumerate(a) if x == "--scenario"] or list(SCENARIOS) + [NEW_GAME]
    model = opt("--model", None)
    os.makedirs(os.path.join(ROOT, "scratch"), exist_ok=True)               # saves, scripts and screenshots of the sessions go there
    if "--no-bake" not in a and not model: raise SystemExit("give --model <RealESRGAN_x4plus_anime_6B.pth> (or --no-bake)")
    for n in names:
        if n == NEW_GAME: run_new_game(frames)
        else: run(n, SCENARIOS[n], save, frames)
    if "--no-bake" not in a:
        py = os.path.join(ROOT, "tools", "venv", "Scripts", "python.exe")
        subprocess.run([py, "-I", os.path.join(ROOT, "tools", "bake_captured.py"), "--model", os.path.abspath(model)], cwd=ROOT)


if __name__ == "__main__":
    main()
