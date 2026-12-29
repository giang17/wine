#!/usr/bin/env python3
"""startup.py -- time from the start of a Windows program to its first visible window, on several Wine builds in turn.

  startup.py [--rounds 3] [--min 300x200] [--shot dir] [--out file] <C:\\path\\program.exe> name=/path/to/wine/bin/wine ...

cold: no wineserver runs, so the start of the session counts; warm: a second start in the same session.
Prefixes as in run.py ($WINE_BENCH_ROOT/prefix-<name>); the program has to be installed in each of them.
After each run the prefix is shut down with "wineserver -k" -- only for prefixes made for this measurement.
"""
import argparse, json, os, re, statistics, subprocess, sys, time

ROOT = os.environ.get("WINE_BENCH_ROOT", os.path.expanduser("~/wine-bench"))
CPUS = os.environ.get("CPUS", "0-7")
ap = argparse.ArgumentParser()
ap.add_argument("--rounds", type=int, default=3)
ap.add_argument("--min", default="300x200")
ap.add_argument("--timeout", type=float, default=60)
ap.add_argument("--shot")
ap.add_argument("--out")
ap.add_argument("exe")
ap.add_argument("builds", nargs="+")
a = ap.parse_args()
minw, minh = map(int, a.min.split("x"))
sh = lambda *c, **k: subprocess.run(c, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, **k).stdout.decode(errors="replace")

def windows():
    """visible windows of at least the minimum size: id -> (w, h, title)"""
    out = {}
    for m in re.finditer(r'^\s+(0x[0-9a-f]+) (".*?"|\(has no name\)):.*?(\d+)x(\d+)\+', sh("xwininfo", "-root", "-tree"), re.M):
        if int(m[3]) >= minw and int(m[4]) >= minh: out[m[1]] = (int(m[3]), int(m[4]), m[2])
    return out

def viewable(w): return "IsViewable" in sh("xwininfo", "-id", w)

def start(wine, env, before):
    t0 = time.monotonic()
    p = subprocess.Popen(["taskset", "-c", CPUS, wine, a.exe], env=env, stdin=subprocess.DEVNULL,
                         stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, start_new_session=True)
    while time.monotonic() - t0 < a.timeout:
        for w, info in windows().items():
            if w not in before and "Wine Desktop" not in info[2] and viewable(w): return time.monotonic() - t0, w, info, p
        time.sleep(0.02)
    return None, None, None, p

res = {}
for r in range(a.rounds):
    for b in (a.builds if r % 2 == 0 else a.builds[::-1]):
        label, wine = b.rsplit("=", 1)
        name, *extra = label.split(",")
        env = dict(os.environ, WINEDEBUG="-all", WINEPREFIX=f"{ROOT}/prefix-{name}", WINEDLLOVERRIDES="mscoree,mshtml=")
        env.update(e.split("=", 1) for e in extra)
        server = os.path.join(os.path.dirname(wine), "wineserver")
        srv = lambda x: subprocess.run(["taskset", "-c", CPUS, server, x], env=env, stderr=subprocess.DEVNULL)
        srv("-k"); srv("-w")
        for kind in ("cold", "warm"):
            before = set(windows())
            t, w, info, p = start(wine, env, before)
            print(f"round {r + 1} {label} {kind}: " + (f"{t:.2f} s {info}" if t else "no window"), file=sys.stderr, flush=True)
            if t: res.setdefault(kind, {}).setdefault(label, []).append(t)
            if a.shot and r == 0 and kind == "cold":
                time.sleep(2)
                sh("import", "-window", "root", f"{a.shot}/{label}.png")
            if kind == "cold":   # close the program, keep the session
                subprocess.run([wine, "taskkill", "/f", "/im", a.exe.rsplit("\\", 1)[-1]], env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
                try: p.wait(15)
                except subprocess.TimeoutExpired: print("still running after taskkill", file=sys.stderr)
                time.sleep(0.5)
        srv("-k"); srv("-w")
if a.out: json.dump({"exe": a.exe, "seconds": res}, open(a.out, "w"), indent=1)
for kind, d in res.items():
    print(kind, " | ".join(f"{l}: {statistics.median(v):.2f} s [{min(v):.2f}-{max(v):.2f}]" for l, v in d.items()))
