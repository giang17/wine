#!/usr/bin/env python3
"""apps.py -- wall and CPU time of real work with free programs, on several Wine builds in turn.

  apps.py [--rounds 3] [--only surge-install,lua-build,lua-build-j8] [--out file] name=/path/to/wine/bin/wine ...

surge-install  silent installation of Surge XT 1.3.4 (Inno Setup, 183 MB)
lua-build      make mingw of Lua 5.4.7 with w64devkit 2.12.1 (GCC for Windows), one process after the other
lua-build-j8   the same with make -j8
Files: $WINE_BENCH_ROOT/apps/{surge,devkit,lua}, see README.md. Prefixes, CPUS and settings in the name as in run.py.
CPU time is everything that ran on CPUS meanwhile, so nothing else may run.
"""
import argparse, json, os, shutil, statistics, subprocess, sys, time

ROOT = os.environ.get("WINE_BENCH_ROOT", os.path.expanduser("~/wine-bench"))
CPUS = os.environ.get("CPUS", "0-7")
A = ROOT + "/apps"
ap = argparse.ArgumentParser()
ap.add_argument("--rounds", type=int, default=3)
ap.add_argument("--only", default="surge-install,lua-build,lua-build-j8")
ap.add_argument("--out")
ap.add_argument("builds", nargs="+")
a = ap.parse_args()

def busy():
    """CPU seconds spent so far on the CPUs of the run; Wine processes are no children of this script"""
    lo, hi = map(int, CPUS.split("-"))
    t = 0
    for l in open("/proc/stat"):
        f = l.split()
        if f[0][:3] == "cpu" and f[0][3:].isdigit() and lo <= int(f[0][3:]) <= hi: t += sum(map(int, f[1:4])) + int(f[6]) + int(f[7])
    return t / os.sysconf("SC_CLK_TCK")

def surge(prefix):
    c = prefix + "/drive_c/"
    for d in ("Program Files/Surge Synth Team", "ProgramData/Surge XT", "Program Files/Common Files/VST3/Surge Synth Team",
              "Program Files/Common Files/CLAP/Surge Synth Team"):
        shutil.rmtree(c + d, ignore_errors=True)
    return [f"{A}/surge/surge-xt-win64-1.3.4-setup.exe", "/VERYSILENT", "/SUPPRESSMSGBOXES", "/NORESTART", "/SP-"], \
           lambda: os.path.exists(c + "Program Files/Surge Synth Team/Surge XT/Surge XT.exe")

def lua(prefix, jobs):
    d = f"{prefix}/drive_c/bench/lua"
    shutil.rmtree(d, ignore_errors=True)
    shutil.copytree(f"{A}/lua/lua-5.4.7/src", d)
    return [f"{A}/devkit/w64devkit/bin/make.exe", "-C", r"C:\bench\lua", "mingw"] + jobs, \
           lambda: os.path.exists(f"{d}/lua.exe") and os.path.exists(f"{d}/luac.exe")

work = {"surge-install": surge, "lua-build": lambda p: lua(p, []), "lua-build-j8": lambda p: lua(p, ["-j8"])}
res = {}
for r in range(-1, a.rounds):   # round -1 only warms up the file cache and the prefix
    for b in (a.builds if r % 2 == 0 else a.builds[::-1]):
        label, wine = b.rsplit("=", 1)
        name, *extra = label.split(",")
        prefix = f"{ROOT}/prefix-{name}"
        env = dict(os.environ, WINEDEBUG="-all", WINEPREFIX=prefix, WINEDLLOVERRIDES="mscoree,mshtml=",
                   WINEPATH="Z:" + f"{A}/devkit/w64devkit/bin".replace("/", "\\"))
        env.update(e.split("=", 1) for e in extra)
        pin = ["taskset", "-c", CPUS]
        srv = lambda x: subprocess.run(pin + [os.path.dirname(wine) + "/wineserver", x], env=env, stderr=subprocess.DEVNULL)
        srv("-k"); srv("-w"); srv("-p")
        subprocess.run(pin + [wine, "cmd", "/c", "exit"], env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        for w in a.only.split(","):
            cmd, ok = work[w](prefix)
            t, c = time.monotonic(), busy()
            p = subprocess.run(pin + [wine] + cmd, env=env, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=300)
            t = time.monotonic() - t
            cpu = busy() - c
            good = p.returncode == 0 and ok()
            print(f"round {r + 1} {label} {w}: {t:.2f} s, cpu {cpu:.2f} s" + ("" if good else f" FAILED {p.returncode} {p.stdout[-300:]}"), file=sys.stderr, flush=True)
            if good and r >= 0: res.setdefault(w, {}).setdefault(label, []).append((t, cpu))
        srv("-k"); srv("-w")
if a.out: json.dump({"cpus": CPUS, "wall_cpu_seconds": res}, open(a.out, "w"), indent=1)
for w, d in res.items():
    print(w, " | ".join(f"{l}: {statistics.median(x[0] for x in v):.2f} s [{min(v)[0]:.2f}-{max(v)[0]:.2f}], cpu {statistics.median(x[1] for x in v):.2f}" for l, v in d.items()))
