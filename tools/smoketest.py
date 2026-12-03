#!/usr/bin/env python3.12
"""smoketest.py -- headless end-to-end checks of the engine and tools/agentshot.py.

Runs against whatever IWAD is in data/ (CI: the shareware doom1.wad from Ubuntu's
doom-wad-shareware package). Uses only E1M1 and DEMO1, which every DOOM IWAD has.
Exit status 0 when every check passes.

  tools/smoketest.py [--out DIR]
"""

import argparse
import json
import os
import struct
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
AGENTSHOT = os.path.join(ROOT, "tools", "agentshot.py")

failures = []


def check(cond, what):
    print(f"  {'ok  ' if cond else 'FAIL'} {what}")
    if not cond:
        failures.append(what)


def png_size(path):
    with open(path, "rb") as f:
        head = f.read(24)
    if head[:8] != b"\x89PNG\r\n\x1a\n":
        return None
    return struct.unpack(">II", head[16:24])


def shot(name, out, *args):
    print(f"{name}: agentshot {' '.join(args)}")
    r = subprocess.run([sys.executable, AGENTSHOT, *args, "--out", os.path.join(out, name)],
                       capture_output=True, text=True, timeout=180)
    check(r.returncode == 0, f"exit status 0 (got {r.returncode})")
    if r.returncode != 0:
        print(r.stderr[-2000:])
        log = os.path.join(out, name + ".log")
        if os.path.exists(log):
            print(open(log).read()[-3000:])
        return None
    return json.loads(r.stdout)


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--out", help="output directory (default: a temporary one)")
    a = p.parse_args()
    out = a.out or tempfile.mkdtemp(prefix="doom-smoke-")
    os.makedirs(out, exist_ok=True)

    # 1. place the player, give a weapon, pause, bench, capture
    r = shot("place", out, "--map", "e1m1", "--pos", "1056", "-3300", "--angle", "90",
             "--weapon", "shotgun", "--pause", "--bench", "30")
    if r:
        s, b = r["state"], r["bench"]
        check(s["map"] == "E1M1", f"map E1M1 (got {s['map']})")
        check(s["origin"][:2] == [1056, -3300], f"origin 1056 -3300 (got {s['origin']})")
        check(s["angle"] == 90, f"angle 90 (got {s['angle']})")
        check(s["weapon"] == "shotgun", f"weapon shotgun (got {s['weapon']})")
        check(s["paused"] is True, "paused")
        check(s["god"] is True, "god mode")
        check(s["health"] == 100, "health 100")
        check(b["frames"] == 30, "30 frames benched")
        check(b["per_frame_avg"]["drawsegs"] > 0, "3D view drawn (drawsegs > 0)")
        check(r["screenshot"] and png_size(r["screenshot"]) == (640, 400), "640x400 PNG")

    # 2. no HUD, 4:3 PNG at scale 1
    r = shot("nohud", out, "--map", "e1m1", "--nohud", "--aspect", "--scale", "1", "--bench", "10")
    if r:
        check(r["state"]["screenblocks"] == 11, "screenblocks 11")
        check(r["state"]["viewwindow"] == [0, 0, 320, 200], "full-screen view window")
        check(r["screenshot"] and png_size(r["screenshot"]) == (320, 240), "320x240 PNG")

    # 3. fixed-step mobj dumps repeat exactly
    dumps = []
    for i in (1, 2):
        r = shot(f"ents{i}", out, "--map", "e1m1", "--skill", "3", "--fixed", "--ents", "0,2",
                 "--bench", "10")
        if r:
            check(all(r["ents"].values()), "both dumps written")
            dumps.append(r["ents"].get("2"))
    if len(dumps) == 2 and all(dumps):
        d1, d2 = open(dumps[0]).read(), open(dumps[1]).read()
        check(d1 == d2, "fixed-step dumps identical across runs")
        j = json.loads(d1)
        types = {m["type"] for m in j["mobjs"]}
        check(j["leveltime"] == 70, f"dump at leveltime 70 (got {j['leveltime']})")
        check("MT_PLAYER" in types, "MT_PLAYER in dump")
        check(any(m["type"] != "MT_PLAYER" and "COUNTKILL" in m["flags_names"] for m in j["mobjs"]),
              "monsters in dump")

    # 4. timedemo
    r = shot("demo", out, "--demo", "demo1")
    if r:
        t = r["timedemo"]
        check(t["gametics"] > 500, f"demo1 ran {t['gametics']} gametics")
        check(t["fps"] and t["fps"] > 35, f"timedemo faster than real time ({t['fps']} fps)")
        check(r["screenshot"] and png_size(r["screenshot"]) is not None, "mid-demo PNG")

    print(f"\n{'all checks passed' if not failures else f'{len(failures)} check(s) failed'} ({out})")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
