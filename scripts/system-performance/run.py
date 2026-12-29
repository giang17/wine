#!/usr/bin/env python3
"""run.py -- compare Wine builds with sysbench.exe: one new prefix per build, alternating runs, median and range.

  run.py [--rounds 5] [--filter text] [--out results.json] name=/path/to/wine/bin/wine ...

The first build is the reference. Prefixes: $WINE_BENCH_ROOT/prefix-<name> (created on first use by the build itself,
never shared). Everything of a build, the wineserver included, is pinned to CPUS (default 0-7).
A setting goes into the name: "fork,WINE_NSI_CACHE_MS=0=/usr/local/bin/wine" runs that build with the variable set.
"""
import argparse, json, os, re, statistics, subprocess, sys, time

ROOT = os.environ.get("WINE_BENCH_ROOT", os.path.expanduser("~/wine-bench"))
CPUS = os.environ.get("CPUS", "0-7")
HERE = os.path.dirname(os.path.abspath(__file__))

ap = argparse.ArgumentParser()
ap.add_argument("--rounds", type=int, default=5)
ap.add_argument("--filter", default="")
ap.add_argument("--out", default="results.json")
ap.add_argument("builds", nargs="+")
a = ap.parse_args()

builds = []
for b in a.builds:
    label, wine = b.rsplit("=", 1)
    name, *extra = label.split(",")
    env = dict(os.environ, WINEDEBUG="-all", WINEPREFIX=f"{ROOT}/prefix-{name}", WINEDLLOVERRIDES="mscoree,mshtml=")
    env.update(e.split("=", 1) for e in extra)
    for v in ("WINEDLLPATH", "WINESERVER", "WINELOADER"):
        env.pop(v, None)
    builds.append((label, wine, env))

def run(wine, env, *cmd, **kw):
    return subprocess.run(["taskset", "-c", CPUS, wine, *cmd], env=env, stdin=subprocess.DEVNULL,
                          stderr=subprocess.DEVNULL, **kw)

def server(wine, env, arg):
    s = os.path.join(os.path.dirname(wine), "wineserver")
    subprocess.run(["taskset", "-c", CPUS, s, arg], env=env, stderr=subprocess.DEVNULL)

for label, wine, env in builds:
    if not os.path.isdir(env["WINEPREFIX"]):
        print("new prefix for", label, file=sys.stderr)
        run(wine, env, "wineboot", "-i", stdout=subprocess.DEVNULL)
        server(wine, env, "-w")

data, units = {}, {}
for r in range(a.rounds):
    order = builds if r % 2 == 0 else builds[::-1]
    for label, wine, env in order:
        server(wine, env, "-p")
        t = time.time()
        p = run(wine, env, f"{HERE}/sysbench.exe", *([a.filter] if a.filter else []), stdout=subprocess.PIPE, timeout=300)
        out = p.stdout.decode(errors="replace")
        for m in re.finditer(r"RESULT (\S+) (\S+) (\S+)", out):
            data.setdefault(m[1], {}).setdefault(label, []).append(float(m[2])); units[m[1]] = m[3]
        for line in out.splitlines():
            if line.startswith("ERROR"): print(label, line, file=sys.stderr)
        if p.returncode: print(label, "exit code", p.returncode, file=sys.stderr)
        server(wine, env, "-k"); server(wine, env, "-w")
        print(f"round {r + 1} {label} {time.time() - t:.1f} s, load {os.getloadavg()[0]:.1f}", file=sys.stderr)

json.dump({"cpus": CPUS, "units": units, "data": data}, open(a.out, "w"), indent=1)
labels = [b[0] for b in builds]
print("| case | " + " | ".join(labels) + " |\n|---|" + "---|" * len(labels))
for case, d in data.items():
    cells = []
    ref = statistics.median(d[labels[0]]) if labels[0] in d else None
    for l in labels:
        v = d.get(l)
        if not v: cells.append("-"); continue
        m = statistics.median(v)
        cells.append(f"{m:.3g} [{min(v):.3g}-{max(v):.3g}]" + (f" x{ref / m:.2f}" if l != labels[0] and ref and m else ""))
    print(f"| {case} ({units[case]}) | " + " | ".join(cells) + " |")
