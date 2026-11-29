#!/usr/bin/env python3.12
"""agentshot.py -- drive vanilla DOOM from scripts: load a map, place the player,
pick a weapon, take a screenshot and collect frame-time / renderer statistics.
Same interface as the Quake tools (niclaslindstedt/quake, quake2, quake3) where DOOM
allows it: DOOM has no pitch, no z placement (the player stands on the floor), no fov
and no notarget.

Examples
  tools/agentshot.py --map e1m1 --out /tmp/doom/e1m1
  tools/agentshot.py --map e1m1 --pos 1056 -3616 --angle 90 --weapon shotgun \\
      --pause --bench 120 --out /tmp/doom/shot
  tools/agentshot.py --map e1m3 --nohud --scale 3 --aspect --out /tmp/doom/x
  tools/agentshot.py --demo demo1 --out /tmp/doom/demo1     # timedemo benchmark
  tools/agentshot.py --map e1m1 --fixed --ents 0,3 --ents-filter MT_POSS --out /tmp/doom/e
      # mobj dumps at level times 0 (the first frame) and 3 s: /tmp/doom/e.ents.0.json, ...

Headless Linux: no display is needed (SDL_VIDEODRIVER=offscreen is set automatically
when neither DISPLAY nor WAYLAND_DISPLAY is set); the capture is taken from DOOM's own
8-bit frame through the palette.

Outputs <out>.png (320x200 times --scale, 320x240 times --scale with --aspect),
<out>.json (bench + state), <out>.log (engine stdout/stderr). Prints the JSON to stdout.
Exit status 0 on success. Positions are map units (x east, y north); the angle is in
degrees (0 = east/+x, 90 = north/+y).
"""

import argparse
import json
import os
import re
import subprocess
import sys
import threading
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OSNAME = "darwin" if sys.platform == "darwin" else "linux"
ENGINE = os.path.join(ROOT, "DOOM", "linuxdoom-1.10", f"build-{OSNAME}", "doom")
DATA = os.path.join(ROOT, "data")                 # the engine runs here (IWAD, cfgs)
AGENT_DIR = os.path.join(DATA, "agent")           # scratch cfgs (exec'd as agent/*.cfg)
IWADS = ["doom2f.wad", "doom2.wad", "plutonia.wad", "tnt.wad", "doomu.wad", "doom.wad", "doom1.wad"]

WEAPONS = ["fist", "chainsaw", "pistol", "shotgun", "supershotgun", "chaingun",
           "rocketlauncher", "plasmagun", "bfg"]
WEAPON_ALIASES = {"1": "fist", "2": "pistol", "3": "shotgun", "4": "chaingun", "5": "rocketlauncher",
                  "6": "plasmagun", "7": "bfg", "saw": "chainsaw", "sg": "shotgun",
                  "ssg": "supershotgun", "cg": "chaingun", "rl": "rocketlauncher",
                  "rocket": "rocketlauncher", "pg": "plasmagun", "plasma": "plasmagun",
                  "bfg9000": "bfg"}


def parse_args():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--map", help="map to load: E1M1 (DOOM) or MAP01 (DOOM II)")
    p.add_argument("--demo", help="run a timedemo instead (demo1, demo2, demo3) and report fps")
    p.add_argument("--pos", nargs=2, type=float, metavar=("X", "Y"), help="player position (map units)")
    p.add_argument("--angle", type=float, help="view angle in degrees (0 = east, 90 = north)")
    p.add_argument("--weapon", help=" ".join(WEAPONS) + " (or 1-7, sg/ssg/cg/rl/pg)")
    p.add_argument("--skill", type=int, default=2, choices=range(5),
                   help="0-4 (default 2, 'Hurt me plenty'; the engine's -skill is this + 1)")
    p.add_argument("--nomonsters", action="store_true", help="vanilla -nomonsters")
    p.add_argument("--no-god", action="store_true", help="don't enable god mode")
    p.add_argument("--pause", action="store_true", help="freeze the world before measuring/capturing")
    p.add_argument("--nohud", action="store_true", help="full-screen view, no status bar (screenblocks 11)")
    p.add_argument("--screenblocks", type=int, choices=range(3, 12),
                   help="view size 3-11 (vanilla default 9; 10 = full width with status bar)")
    p.add_argument("--detail", choices=["high", "low"], help="detail level (default high)")
    p.add_argument("--settle", type=int, default=40,
                   help="frames to wait after setup (default 40: a weapon switch takes 32 tics)")
    p.add_argument("--bench", type=int, default=60, help="frames to measure (default 60)")
    p.add_argument("--scale", type=int, default=2, help="PNG scale factor 1-8 (default 2: 640x400)")
    p.add_argument("--aspect", action="store_true", help="PNG at 4:3 (200 lines stretched to 240, as on a CRT)")
    p.add_argument("--cmd", action="append", default=[], help="extra agent command (repeatable), run after setup")
    p.add_argument("--args", default="", help="extra engine arguments, e.g. '-fast -respawn'")
    p.add_argument("--show", action="store_true", help="show the window (default: hidden)")
    p.add_argument("--sound", action="store_true", help="enable sound/music (default: off)")
    p.add_argument("--ents", metavar="T[,T...]",
                   help="dump the mobjs at these level times (seconds; 0 = the first frame) "
                        "to <out>.ents.<T>.json")
    p.add_argument("--ents-filter", metavar="PREFIX", help="only mobjs whose type starts with "
                                                          "PREFIX, e.g. MT_POSS or TROOP")
    p.add_argument("--shot-at", type=float, metavar="T",
                   help="take the screenshot at level time T (seconds), world not paused")
    p.add_argument("--fixed", action="store_true",
                   help="one game tic per frame, as fast as possible (vanilla singletics, as -timedemo "
                        "uses): level times are exact and runs repeat")
    p.add_argument("--timeout", type=float, default=90)
    p.add_argument("--out", required=True, help="output path without extension")
    a = p.parse_args()
    if not a.map and not a.demo:
        p.error("--map or --demo is required")
    if a.angle is not None and not a.pos:
        p.error("--angle requires --pos")
    a.warp = None
    if a.map:
        m = re.fullmatch(r"[eE](\d)[mM](\d)", a.map) or re.fullmatch(r"(?:[mM][aA][pP])(\d\d?)", a.map)
        if not m:
            p.error("--map takes E1M1 (DOOM) or MAP01 (DOOM II)")
        a.warp = list(m.groups())
        a.map = a.map.upper()
    a.ents_times = []
    if a.ents:
        try:
            a.ents_times = [float(t) for t in a.ents.split(",") if t.strip()]
        except ValueError:
            p.error("--ents takes level times in seconds, e.g. --ents 0,3")
    if a.demo and (a.ents_times or a.shot_at is not None):
        p.error("--ents and --shot-at need --map")
    if a.pause and a.ents_times:
        p.error("--pause stops the level clock that --ents waits on; drop --pause")
    if a.pause and a.shot_at is not None:
        p.error("--shot-at keeps the world running; drop --pause")
    if not 1 <= a.scale <= 8:
        p.error("--scale is 1-8")
    if a.weapon:
        key = a.weapon.lower().replace(" ", "").replace("-", "")
        key = WEAPON_ALIASES.get(key, key)
        if key not in WEAPONS:
            p.error(f"unknown weapon {a.weapon!r}; choose from {', '.join(WEAPONS)}")
        a.weapon = key
    return a


def write_cfg(name, lines):
    with open(os.path.join(AGENT_DIR, name), "w") as f:
        f.write("\n".join(lines) + "\n")


def run(args):
    if not os.path.exists(ENGINE):
        subprocess.run(["make", "-s", "-C", ROOT], check=True)
    if not any(os.path.exists(os.path.join(DATA, w)) for w in IWADS):
        sys.exit("no IWAD in data/: run 'make data'")
    os.makedirs(AGENT_DIR, exist_ok=True)
    out = os.path.abspath(args.out)
    os.makedirs(os.path.dirname(out), exist_ok=True)
    png, js, log = out + ".png", out + ".json", out + ".log"
    for f in (png, js):
        if os.path.exists(f):
            os.remove(f)
    tag = f"{os.getpid()}"
    aspect = 1 if args.aspect else 0

    # a config file that does not exist: vanilla defaults, never written (agent_quit)
    cmdline = [ENGINE, "-config", f"agent/none{tag}.cfg"]
    if not args.show:
        cmdline += ["-hidden"]
    if not args.sound:
        cmdline += ["-nosound"]
    cmdline += args.args.split()

    if args.demo:
        # timedemo: the engine ends with "Error: timed N gametics in M realtics"
        cmdline += ["-timedemo", args.demo, "+agent_sleep", "200",
                    f"agent_capture {png} {args.scale} {aspect}"]
    else:
        cmdline += ["-warp", *args.warp, "-skill", str(args.skill + 1)]
        if args.nomonsters:
            cmdline += ["-nomonsters"]
        setup = []
        if not args.no_god:
            setup.append("god 1")
        if args.weapon:
            setup += [f"give {args.weapon}", "give ammo", f"use {args.weapon}"]
        if args.screenblocks:
            setup.append(f"screenblocks {args.screenblocks}")
        if args.nohud:
            setup.append("agent_hud 0")
        if args.detail:
            setup.append(f"detail {1 if args.detail == 'low' else 0}")
        setpos = ""
        if args.pos:
            setpos = f"setpos {args.pos[0]:g} {args.pos[1]:g}"
            if args.angle is not None:
                setpos += f" {args.angle:g}"
            setup.append(setpos)
        setup += args.cmd
        setup.append(f"agent_sleep {args.settle} exec agent/b{tag}.cfg")
        write_cfg(f"a{tag}.cfg", setup)

        # re-apply the position right before freezing, so sliding doesn't move it;
        # the pause takes effect with the next tic's command
        p2 = [setpos] if setpos else []
        if args.pause:
            p2 += ["agent_showpause 0", "pause", f"agent_sleep 3 exec agent/c{tag}.cfg"]
        else:
            p2.append(f"agent_sleep 2 exec agent/c{tag}.cfg")
        write_cfg(f"b{tag}.cfg", p2)

        write_cfg(f"c{tag}.cfg", [
            f"agent_bench {args.bench} {js}",
            f"agent_sleep {args.bench + 1} exec agent/e{tag}.cfg",
        ])
        timed = []
        ents_files = {}
        for t in args.ents_times:
            name = f"{out}.ents.{t:g}.json"
            ents_files[f"{t:g}"] = name
            if os.path.exists(name):
                os.remove(name)
            filt = f" {args.ents_filter}" if args.ents_filter else ""
            timed.append(f'agent_at {t:g} "agent_ents {name}{filt}"')
        last = max(args.ents_times + ([args.shot_at] if args.shot_at is not None else []), default=None)
        capture = f"agent_capture {png} {args.scale} {aspect}"
        if args.shot_at is not None:
            timed.append(f'agent_at {args.shot_at:g} "{capture}"')
            write_cfg(f"e{tag}.cfg", [f"agent_at {last:g} agent_sleep 3 agent_quit"])
        elif last is not None:
            write_cfg(f"e{tag}.cfg", [capture, f"agent_at {last:g} agent_sleep 3 agent_quit"])
        else:
            write_cfg(f"e{tag}.cfg", [capture, "agent_sleep 3 agent_quit"])
        if timed:
            write_cfg(f"t{tag}.cfg", timed)
            cmdline += ["+exec", f"agent/t{tag}.cfg"]
        if args.fixed:
            cmdline += ["+agent_fixed", "1"]
        cmdline += ["+agent_when_ready", "exec", f"agent/a{tag}.cfg"]

    start = time.time()
    demo_re = re.compile(r"timed (\d+) gametics in (\d+) realtics")
    demo_result = None
    lines = []

    def reader(stream):
        for line in stream:
            lines.append(line)

    env = os.environ.copy()
    if sys.platform.startswith("linux") and not (env.get("DISPLAY") or env.get("WAYLAND_DISPLAY")):
        env.setdefault("SDL_VIDEODRIVER", "offscreen")   # headless
    if sys.platform.startswith("linux") and not args.sound:
        env.setdefault("SDL_AUDIODRIVER", "dummy")

    with open(log, "w") as logf:
        proc = subprocess.Popen(cmdline, cwd=DATA, env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                stdin=subprocess.DEVNULL, text=True, errors="replace")
        t = threading.Thread(target=reader, args=(proc.stdout,), daemon=True)
        t.start()
        try:
            while proc.poll() is None:
                if time.time() - start > args.timeout:
                    print(f"timeout after {args.timeout}s; see {log}", file=sys.stderr)
                    break
                time.sleep(0.05)
        finally:
            if proc.poll() is None:
                proc.kill()
            proc.wait()
            t.join(timeout=2)
            logf.write("".join(lines))

    for f in os.listdir(AGENT_DIR):
        if tag in f:
            os.remove(os.path.join(AGENT_DIR, f))

    text = "".join(lines)
    if args.demo:
        m = demo_re.search(text)
        if not m:
            err = next((l.strip() for l in lines if l.startswith("Error:")), None)
            print(f"timedemo failed{': ' + err if err else ''}; see {log}", file=sys.stderr)
            return 1
        gametics, realtics = int(m.group(1)), int(m.group(2))
        seconds = realtics / 35.0
        result = {"timedemo": {"demo": args.demo, "gametics": gametics, "realtics": realtics,
                               "seconds": round(seconds, 3),
                               "fps": round(gametics / seconds, 2) if seconds else None},
                  "screenshot": png if os.path.exists(png) else None, "log": log}
        with open(js, "w") as f:
            json.dump(result, f, indent=2)
        print(json.dumps(result, indent=2))
        return 0

    fatal = next((l.strip() for l in lines if l.startswith("Error:")), None)
    if fatal:
        print(f"engine error: {fatal}; see {log}", file=sys.stderr)
    if not os.path.exists(js):
        print(f"no stats written; see {log}", file=sys.stderr)
        return 1
    with open(js) as f:
        result = json.load(f)
    result["screenshot"] = png if os.path.exists(png) else None
    if args.ents_times:
        result["ents"] = {t: (f if os.path.exists(f) else None) for t, f in ents_files.items()}
        missing = [t for t, f in result["ents"].items() if not f]
        if missing:
            print(f"mobj dumps not written for level times {', '.join(missing)}; see {log}", file=sys.stderr)
    if args.fixed:
        result["fixed"] = True
    result["log"] = log
    with open(js, "w") as f:
        json.dump(result, f, indent=2)
    print(json.dumps(result, indent=2))
    ok = result["screenshot"] and all(result.get("ents", {}).values())
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(run(parse_args()))
