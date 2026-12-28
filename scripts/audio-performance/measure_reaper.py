#!/usr/bin/env python3
# measure_reaper.py -- Pianoteq 9 (VST3) in REAPER, native, on Wine and through yabridge: CPU time, JACK xruns, DSP load.
#
#   python3 measure_reaper.py <work dir> <midi> <out.jsonl> <rounds> <setup>:<mode> [...]
#
# <setup>: native    native REAPER, native plug-in
#          yabridge  native REAPER, Windows plug-in through yabridge
#          wine      REAPER and plug-in on Wine, WineASIO as set in the prefix; wine0 with Output buffering 0
# <mode>:  live      anticipative FX processing off for the track, the plug-in runs in the JACK cycle
#          play      anticipative FX processing on
# <work dir>/{native,yabridge,wine}/reaper.ini select the audio device and the plug-in, see README.md. CPU time is that of
# REAPER, the yabridge host and the wineserver. The outputs are disconnected from system:playback after the start.
import sys, os, re, json, time, base64, subprocess, signal, shutil, statistics as st
work, midi, out, rounds = os.path.abspath(sys.argv[1]), sys.argv[2], sys.argv[3], int(sys.argv[4]); runs = [r.split(":") for r in sys.argv[5:]]
HERE = os.path.dirname(os.path.abspath(__file__)); HZ = os.sysconf("SC_CLK_TCK")
PRESET = os.environ.get("PRESET", "NY Steinway D Classical"); REAPER = os.environ.get("REAPER", "reaper"); WINE = os.environ.get("WINE", "wine")
PREFIX = os.path.realpath(os.environ.get("WINEPREFIX", os.path.expanduser("~/.wine")))
EXE = os.environ.get("REAPER_EXE", PREFIX + "/drive_c/Program Files/REAPER (x64)/reaper.exe")

def midi_events(path):
    d = open(path, "rb").read(); div = int.from_bytes(d[12:14], "big"); p = 22; t = status = 0; ev = []
    if d[8:12] != b"\0\0\0\1": sys.exit("the MIDI file has to be of format 0")
    def var(p):
        v = 0
        while True:
            b = d[p]; p += 1; v = v << 7 | b & 127
            if b < 128: return v, p
    while p < len(d):
        dt, p = var(p); t += dt
        if d[p] >= 128: status = d[p]; p += 1
        if status == 255:
            kind = d[p]; n, p = var(p + 1); p += n
            if kind == 81: sys.exit("tempo events are not supported")
            if kind == 47: break
        elif status in (240, 247): n, p = var(p); p += n
        else:
            two = status >> 4 not in (12, 13); ev.append((t, status, d[p], d[p + 1] if two else 0)); p += 2 if two else 1
    return ev, t, div
events, total, div = midi_events(midi); seconds = total / div / 2  # at 120 BPM

def project(path):
    lines, last, n = [], 0, rounds * total
    for r in range(rounds):
        for t, s, a, b in events: x = r * total + t; lines.append(f"        E {x - last} {s:02x} {a:02x} {b:02x}"); last = x
    lines.append(f"        E {max(n - last, 0)} b0 7b 00")
    open(path, "w").write("\n".join(['<REAPER_PROJECT 0.1 "7.86" 0', "  TEMPO 120 4 4", "  SAMPLERATE 48000 0 0", "  LOOP 0", "  <TRACK", "    NAME Pianoteq", "    MAINSEND 1 0", "    <ITEM", "      POSITION 0",
        f"      LENGTH {n / div / 2:.4f}", "      LOOP 0", "      <SOURCE MIDI", f"        HASDATA 1 {div} QN"] + lines + ["      >", "    >", "  >", ">", ""]))
def processes():
    for p in filter(str.isdigit, os.listdir("/proc")):
        try: yield int(p), open(f"/proc/{p}/stat").read(), open(f"/proc/{p}/environ", "rb").read().split(b"\0")
        except OSError: pass
def cpu(before):  # {pid: (name, ticks)} of REAPER and the yabridge host of this run, found by a variable in the environment, and the wineserver
    r = {}
    for p, s, e in processes():
        c = s[s.index("(") + 1:s.rindex(")")]
        if (b"AUDIOPERF_RUN=1" in e and p not in before and c.startswith(("reaper", "yabridge"))) or (c == "wineserver" and f"WINEPREFIX={PREFIX}".encode() in e):
            r[p] = c, sum(map(int, s.rsplit(")", 1)[1].split()[11:13]))
    return r
def status(d):
    try: return open(d + "/status.txt").read().strip()
    except OSError: return ""
def command(d, c): open(d + "/cmd.tmp", "w").write(c); os.rename(d + "/cmd.tmp", d + "/cmd.txt")
def preset_in(path):  # the state of the plug-in in the saved project names its preset
    m = re.search(r'<VST "VST3i?: Pianoteq.*?\n(.*?)\n\s*>', open(path).read(), re.S) if os.path.exists(path) else None; b = b""
    for l in m[1].split("\n") if m else []:
        try: b += base64.b64decode(l.strip())
        except ValueError: pass
    return PRESET.encode() in b

def run(setup, mode):
    d = f"{work}/{setup.rstrip('0')}"
    for f in ("status.txt", "cmd.txt", "out.rpp"):
        if os.path.exists(f"{d}/{f}"): os.remove(f"{d}/{f}")
    project(d + "/test.rpp"); shutil.copy(HERE + "/reaper_driver.lua", d); open(d + "/job.txt", "w").write("0\n" if mode == "play" else "2\n")
    env = dict(os.environ, AUDIOPERF_RUN="1", WINEDEBUG="-all", JACK_NO_START_SERVER="1", WINEPREFIX=PREFIX); opts = ["-newinst", "-nosplash", "-ignoreerrors"]
    if setup.startswith("wine"):
        z = "Z:" + d.replace("/", "\\"); cmd = [WINE, EXE, "-cfgfile", z + "\\reaper.ini"] + opts + [z + "\\test.rpp", z + "\\reaper_driver.lua"]
        if setup == "wine0": env["WINEASIO_OUTPUT_BUFFERING"] = "0"
    else:
        env.pop("WINEPREFIX"); cmd = [REAPER, "-cfgfile", d + "/reaper.ini"] + opts + [d + "/test.rpp", d + "/reaper_driver.lua"]
    before = {p for p, _, _ in processes()}; log = open(f"{work}/{setup}-{mode}.log", "wb"); t = time.monotonic()
    proc = subprocess.Popen(cmd, env=env, stdout=log, stderr=log, stdin=subprocess.DEVNULL, start_new_session=True)
    while not status(d).startswith("ready") and not status(d).startswith("error") and time.monotonic() - t < 60: time.sleep(0.2)
    if status(d).startswith("ready"):
        time.sleep(5); src = ""
        for l in subprocess.run(["jack_lsp", "-c"], capture_output=True, text=True).stdout.splitlines():
            if not l.startswith(" "): src = l
            elif "system:playback" in l and src.startswith(("REAPER", "WineASIO")): subprocess.run(["jack_disconnect", src, l.strip()], capture_output=True)
        mon = subprocess.Popen([HERE + "/jackmon"], stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True); time.sleep(1); seen = []
        a, t0 = cpu(before), time.monotonic(); time.sleep(5); idle = sum(n - a.get(p, (0, 0))[1] for p, (_, n) in cpu(before).items()) / HZ / (time.monotonic() - t0)
        a, t0 = cpu(before), time.monotonic(); command(d, "play")
        while time.monotonic() - t0 < rounds * seconds: time.sleep(0.5); seen.append(status(d))
        b, t1 = cpu(before), time.monotonic(); mon.send_signal(signal.SIGTERM); sec = t1 - t0; by = {}
        rows = [r for r in (tuple(map(float, l.split())) for l in mon.communicate()[0].splitlines() if len(l.split()) == 3) if t0 <= r[0] <= t1]
        for p, (c, n) in b.items(): by[c] = by.get(c, 0) + (n - a.get(p, (0, 0))[1]) / HZ
        f = [dict(q.split("=", 1) for q in s.split("|") if "=" in q) for s in seen if s]
        res = dict(run=f"{setup}:{mode}", seconds=round(sec, 2), playing_pct=round(100 * sum(x["play"] == "1" for x in f) / len(f)), cpu_pct=round(100 * sum(by.values()) / sec, 1), cpu_by_process={c: round(100 * n / sec, 1) for c, n in by.items()},
                   idle_pct=round(100 * idle, 1), xruns=int(rows[-1][1] - rows[0][1]), dsp_mean=round(st.mean(r[2] for r in rows), 2), dsp_max=round(max(r[2] for r in rows), 2), device=f[-1]["dev"], reaper=f[-1]["ver"])
    else: res = dict(run=f"{setup}:{mode}", error=status(d) or "no status after 60 s")
    command(d, "quit"); t = time.monotonic()
    while proc.poll() is None and time.monotonic() - t < 25: time.sleep(0.3)
    if proc.poll() is None: proc.terminate(); res["quit"] = "terminated after 25 s"
    res["preset_ok"] = preset_in(d + "/out.rpp"); open(out, "a").write(json.dumps(res) + "\n"); print(json.dumps(res), flush=True)

for s, m in runs:
    if s not in ("native", "yabridge", "wine", "wine0") or m not in ("live", "play"): sys.exit(f"unknown run {s}:{m}")
for s, m in runs: run(s, m); time.sleep(3)
