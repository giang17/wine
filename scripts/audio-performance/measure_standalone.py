#!/usr/bin/env python3
# measure_standalone.py -- Pianoteq standalone, native against Wine: CPU time, JACK xruns, DSP load and Pianoteq's own
# audio load (JSON-RPC getPerfInfo) while it plays a MIDI file without a window.
#
#   python3 measure_standalone.py <out.jsonl> <midi> <native prefs> <wine prefs> <rounds> <run> [<run> ...]
#
# <run>: native | wine | wine0 (WineASIO with Output buffering 0). The prefs are copies of Pianoteq's preference files.
# The outputs are disconnected from system:playback after the start. See README.md for the settings from the environment.
import sys, os, json, time, subprocess, urllib.request, glob, signal, statistics as st
out, midi, prefs_native, prefs_wine, rounds = *sys.argv[1:5], int(sys.argv[5]); runs = sys.argv[6:]
midi, prefs_native, prefs_wine = map(os.path.abspath, (midi, prefs_native, prefs_wine))
HERE = os.path.dirname(os.path.abspath(__file__)); HZ = os.sysconf("SC_CLK_TCK"); PORT = 8093
PRESET = os.environ.get("PRESET", "NY Steinway D Classical"); NATIVE = os.environ.get("PIANOTEQ", "pianoteq"); WINE = os.environ.get("WINE", "wine")
PREFIX = os.path.realpath(os.environ.get("WINEPREFIX", os.path.expanduser("~/.wine")))
EXE = os.environ.get("PIANOTEQ_EXE", PREFIX + "/drive_c/Program Files/Modartt/Pianoteq 9/Pianoteq 9.exe")

def dos(path): return "Z:" + path.replace("/", "\\")
def rpc(method, params=[]):
    data = json.dumps(dict(jsonrpc="2.0", id=1, method=method, params=params)).encode()
    req = urllib.request.Request(f"http://127.0.0.1:{PORT}/jsonrpc", data, {"Content-Type": "application/json"})
    return json.load(urllib.request.urlopen(req, timeout=5)).get("result")
def ticks(pid):
    f = open(f"/proc/{pid}/stat").read().rsplit(")", 1)[1].split(); return int(f[11]) + int(f[12])
def find():
    for d in glob.glob("/proc/[0-9]*"):
        try: a = open(d + "/cmdline", "rb").read().split(b"\0")
        except OSError: continue
        if f"127.0.0.1:{PORT}".encode() in a and b"pianoteq" in os.path.basename(a[0].replace(b"\\", b"/")).lower(): return int(d[6:])
def wineserver():
    for p in subprocess.run(["pgrep", "-x", "wineserver"], capture_output=True, text=True).stdout.split():
        if f"WINEPREFIX={PREFIX}".encode() in open(f"/proc/{p}/environ", "rb").read().split(b"\0"): return int(p)

def run(name):
    wine = name != "native"; env = dict(os.environ, JACK_NO_START_SERVER="1"); args = ["--headless", "--serve", f"127.0.0.1:{PORT}", "--preset", PRESET, "--prefs"]
    if wine:
        env.update(WINEPREFIX=PREFIX, WINEDEBUG="-all"); cmd = [WINE, EXE] + args + [dos(prefs_wine)]
        if name == "wine0": env["WINEASIO_OUTPUT_BUFFERING"] = "0"
    else: cmd = [NATIVE] + args + [prefs_native]
    log = open(out + ".log", "ab"); subprocess.Popen(cmd, env=env, stdout=log, stderr=log, stdin=subprocess.DEVNULL, start_new_session=True)
    try:
        for _ in range(150):
            time.sleep(0.2)
            try: info = rpc("getInfo"); break
            except OSError: pass
        else: sys.exit(f"{name}: no answer on port {PORT}")
        for _ in range(50):
            audio = rpc("getAudioDeviceInfo")
            if audio.get("status") == "running": break
            time.sleep(0.2)
        pid = find(); server = wineserver() if wine else None; src = ""
        for l in subprocess.run(["jack_lsp", "-c"], capture_output=True, text=True).stdout.splitlines():
            if not l.startswith(" "): src = l
            elif "system:playback" in l and src.startswith("WineASIO" if wine else "Pianoteq"): subprocess.run(["jack_disconnect", src, l.strip()], capture_output=True)
        rpc("loadMidiFile", [dos(midi) if wine else midi]); time.sleep(4); length = rpc("getSequencerInfo")[0]["duration"]
        mon = subprocess.Popen([HERE + "/jackmon"], stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True); time.sleep(1)
        a, t0 = ticks(pid), time.monotonic(); time.sleep(3); idle = (ticks(pid) - a) / HZ / (time.monotonic() - t0)
        a, sa, t0 = ticks(pid), ticks(server) if server else 0, time.monotonic(); rpc("midiPlay"); done = 1; polls = playing = 0; loads = []; last = None
        while time.monotonic() - t0 < rounds * length:
            if time.monotonic() - t0 > done * length: rpc("midiStop"); rpc("midiSeek", [0]); rpc("midiPlay"); done += 1  # midiPlay toggles
            perf = rpc("getPerfInfo")[0]; n = 32 if last is None else min(32, perf["counter"] - last); last = perf["counter"]
            if n > 0: loads += perf["audio_load"][-n:]
            polls += 1; playing += bool(rpc("getSequencerInfo")[0]["is_playing"]); time.sleep(0.05)
        t1, b, sb = time.monotonic(), ticks(pid), ticks(server) if server else 0; mon.send_signal(signal.SIGTERM)
        rows = [r for r in (tuple(map(float, l.split())) for l in mon.communicate()[0].splitlines() if len(l.split()) == 3) if t0 <= r[0] <= t1]; sec = t1 - t0
        res = dict(run=name, version=(info[0] if isinstance(info, list) else info).get("version"), seconds=round(sec, 2), playing_pct=round(100 * playing / polls), cpu_pct=round(100 * (b - a) / HZ / sec, 1),
                   wineserver_pct=round(100 * (sb - sa) / HZ / sec, 1), idle_pct=round(100 * idle, 1), xruns=int(rows[-1][1] - rows[0][1]), dsp_mean=round(st.mean(r[2] for r in rows), 2), dsp_max=round(max(r[2] for r in rows), 2),
                   load_mean=round(100 * st.mean(loads), 2), load_max=round(100 * max(loads), 2), audio={k: audio.get(k) for k in ("device_type", "audio_output_device_name", "buffer_size", "sample_rate")})
        open(out, "a").write(json.dumps(res) + "\n"); print(json.dumps(res), flush=True)
    finally:
        try: rpc("quit")
        except OSError: pass
        for _ in range(40):
            if not find(): break
            time.sleep(0.25)
        else: os.kill(find(), signal.SIGTERM)

for r in runs:
    if r not in ("native", "wine", "wine0"): sys.exit(f"unknown run {r}")
for r in runs: run(r); time.sleep(2)
