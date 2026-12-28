#!/usr/bin/env python3
# measure_scroll.py -- visible updates per second while a list in a plug-in editor is scrolled with the mouse wheel, in REAPER on Wine.
#
#   python3 measure_scroll.py <out dir> <label> <project.rpp> [<notches per second> ...]        default 30 60 120
#
# Starts REAPER with the project, whose FX window has to open with it, clicks on the button that shows the list, scrolls
# down and up twice at every rate and appends one JSON line per rate to <out dir>/results.jsonl.  The input is posted to the
# window by wheel.exe, without the pointer, the keyboard or the focus.  See README.md for the settings from the environment.
import sys, os, re, json, time, subprocess, statistics as st
out, label, project = os.path.abspath(sys.argv[1]), sys.argv[2], os.path.abspath(sys.argv[3]); rates = [int(r) for r in sys.argv[4:]] or [30, 60, 120]
HERE = os.path.dirname(os.path.abspath(__file__)); HZ = os.sysconf("SC_CLK_TCK"); WINE = os.environ.get("WINE", "wine")
PREFIX = os.path.realpath(os.environ.get("WINEPREFIX", os.path.expanduser("~/.wine")))
EXE = os.environ.get("REAPER_EXE", PREFIX + "/drive_c/Program Files/REAPER (x64)/reaper.exe"); NAME = os.path.basename(EXE)
pos = lambda name, default: [int(x) for x in os.environ.get(name, default).split(",")]
BUTTON, LIST, AREA = pos("BUTTON", "1010,16"), pos("LIST", "350,300"), pos("AREA", "245,130,690,455")   # Serum 2 at 100 %, 1190x740
env = dict(os.environ, WINEPREFIX=PREFIX, WINEDEBUG=os.environ.get("WINEDEBUG", "-all")); env.pop("WAYLAND_DISPLAY", None)

def dos(path): return "Z:" + path.replace("/", "\\")
def sh(*c): return subprocess.run(c, capture_output=True, text=True).stdout.strip()
def wheel(*a): return subprocess.run([WINE, HERE + "/wheel.exe", *map(str, a)], env=env, capture_output=True, text=True).stdout
def pids():
    r = []
    for p in sh("pgrep", "-x", NAME[:15]).split():
        try: r += [int(p)] if f"WINEPREFIX={PREFIX}\0".encode() in open(f"/proc/{p}/environ", "rb").read() else []
        except OSError: pass
    return r
def windows(pid, title): return [w for w in sh("xdotool", "search", "--pid", str(pid)).split() if re.search(title, sh("xdotool", "getwindowname", w)) and "IsViewable" in sh("xwininfo", "-id", w)]
def cpu(pid):
    f = open(f"/proc/{pid}/stat").read().rsplit(")", 1)[1].split(); return (int(f[11]) + int(f[12])) / HZ
def shot(w, name): subprocess.run(["import", "-window", w, f"{out}/{label}-{name}.png"], capture_output=True)

os.makedirs(out, exist_ok=True)
if pids(): sys.exit(NAME + " is running in this prefix")
proc = subprocess.Popen([WINE, EXE, *(["-cfgfile", dos(os.path.abspath(os.environ["REAPER_INI"]))] if "REAPER_INI" in os.environ else []), "-newinst", "-nosplash", dos(project)], env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, start_new_session=True)
t = time.monotonic(); pid = fx = None
while not fx and time.monotonic() - t < 60:
    time.sleep(0.3); p = pids(); pid = p[0] if p else None; fx = (windows(pid, "^FX: ") or [None])[0] if pid else None
try:
    if not fx: sys.exit("no FX window after 60 s")
    time.sleep(4)
    for w in windows(pid, "^About REAPER"): subprocess.run(["wmctrl", "-ic", w])
    wheel("click", *BUTTON); time.sleep(2.5); shot(fx, "start")
    o = [int(x) for x in re.search(r"origin (-?\d+) (-?\d+)", wheel("list")).groups()]                     # of the plug-in, on the Windows desktop
    g = dict(re.findall(r"Absolute upper-left ([XY]): +(-?\d+)", sh("xwininfo", "-id", fx))); m = re.search(r" connected primary \d+x\d+\+(\d+)\+(\d+)", sh("xrandr"))
    x, y = (o[k] + int(m[k + 1] if m else 0) - int(g["XY"[k]]) + AREA[k] for k in (0, 1))
    l = dict(re.findall(r"(x|y):(\d+)", sh("xdotool", "getmouselocation"))); q = [int(l["xy"[k]]) - int(g["XY"[k]]) for k in (0, 1)]; size = [int(z) for z in re.findall(r"(?:Width|Height): (\d+)", sh("xwininfo", "-id", fx))]
    if 0 <= q[0] < size[0] and 0 <= q[1] < size[1]: sys.exit("the pointer is over the FX window; REAPER does not pass the wheel on while it is over its own controls there, move it away")
    for rate in rates:
        n = min(int(rate * 1.5), 240); dur = 4 * n / rate; samples = f"{out}/{label}-{rate}.samples"
        with open(samples, "w") as f:
            s = subprocess.Popen([HERE + "/sampler", fx, *map(str, (x, y, *AREA[2:], dur + 3.5, 125))], stdout=f); time.sleep(1)
            c0, t0 = cpu(pid), time.time(); r = wheel("scroll", *LIST, rate, n, n, 2); c1, t1 = cpu(pid), time.time(); s.wait()
        m = re.search(r"start=([\d.]+) end=([\d.]+)", r); rows = [l.split() for l in open(samples)]
        if not m or len({q[1] for q in rows}) < 3: sys.exit(f"{label} {rate}: nothing moved, check BUTTON, LIST and AREA with the picture {label}-start.png")
        a, b = float(m[1]), float(m[2]); ch = [float(q[0]) for p, q in zip(rows, rows[1:]) if p[1] != q[1] and float(q[0]) >= a]; seen = [c for c in ch if c <= b]
        gaps = sorted(q - p for p, q in zip([a] + seen, seen)); c = (c1 - c0) / (t1 - t0); u = len(seen) / (b - a)
        res = dict(label=label, rate=rate, updates_per_s=round(u, 1), gap95_ms=round(1e3 * gaps[int(.95 * len(gaps))]), lag_ms=round(1e3 * (ch[-1] - b)), cpu_pct=round(100 * c, 1), cpu_ms_per_update=round(1e3 * c / u, 1), back_at_start=rows[0][1] == rows[-1][1])
        open(out + "/results.jsonl", "a").write(json.dumps(res) + "\n"); print(json.dumps(res), flush=True)
    shot(fx, "end")
finally:
    for w in windows(pid, "REAPER v") if pid else []: subprocess.run(["wmctrl", "-ic", w])
    t = time.monotonic()
    while pid and os.path.exists(f"/proc/{pid}") and time.monotonic() - t < 15: proc.poll(); time.sleep(0.3)
    if pid and os.path.exists(f"/proc/{pid}"): print(NAME, "is still running, pid", pid)
