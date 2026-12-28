# Audio performance: Pianoteq native, on Wine and through yabridge

The scripts behind the table "Audio performance" in the main README. They play one MIDI file in
Pianoteq 9 and record the CPU time, the xruns JACK reports and its DSP load.

| File | Purpose |
|---|---|
| `measure_standalone.py` | the Pianoteq application without a window, controlled through its JSON-RPC server |
| `measure_reaper.py`, `reaper_driver.lua` | the VST3 in REAPER |
| `jackmon.c` | JACK client that counts xruns and samples the DSP load |

Needed: Linux, Python 3, a running JACK server, `jack_lsp` and `jack_disconnect`, the JACK headers
for `jackmon`, Pianoteq 9 for Linux and for Windows, WineASIO in the prefix; for the second script
REAPER 7 on both sides and yabridge.

```sh
gcc -O2 -o jackmon jackmon.c -ljack
```

Paths come from the environment: `WINE`, `WINEPREFIX` (default `~/.wine`), `PIANOTEQ`, `REAPER`,
and `PIANOTEQ_EXE` and `REAPER_EXE` for the Windows programs when they are not in their default
directories. `PRESET` is "NY Steinway D Classical" by default; REAPER uses the default preset of
the plug-in, and `preset_ok` in the result says whether it was that one.

## The MIDI file

The demo of a preset is saved by Pianoteq itself:

```sh
pianoteq --headless --serve 127.0.0.1:8093 --preset "NY Steinway D Classical" &
curl -H 'Content-Type: application/json' http://127.0.0.1:8093/jsonrpc \
     -d '{"jsonrpc":"2.0","id":1,"method":"saveMidiFile","params":["'$PWD'/demo.mid"]}'
curl -H 'Content-Type: application/json' http://127.0.0.1:8093/jsonrpc \
     -d '{"jsonrpc":"2.0","id":1,"method":"quit","params":[]}'
```

`measure_reaper.py` takes files of format 0 without tempo events, which that one is.

## Same settings on both sides

Pianoteq keeps its settings in `~/.config/Modartt/Pianoteq93.prefs` and, in the prefix, in
`AppData/Roaming/Modartt/Pianoteq93.prefs`. `voices`, `multicore`, `cpu_overload_detection` and
`engine_rate` have to be the same in both. The standalone script takes copies of the two files, the
plug-ins read the originals.

## Standalone

```sh
python3 measure_standalone.py standalone.jsonl demo.mid native.prefs wine.prefs 2 \
        native wine wine0 wine0 wine native
```

## REAPER

The work directory has one directory for each setup, with a `reaper.ini` of its own, so the normal
configuration is not touched. Start from a copy of the `reaper.ini` in use, add the licence file
(`reaper-license.rk`) if there is one, and set the plug-in path so that REAPER finds the Pianoteq
of that setup only; the native bundle and the one of yabridge have the same class ID.

| Directory | In `reaper.ini` |
|---|---|
| `native/` | `linux_audio_mode=0` (JACK), `vstpath=` a directory with a link to the native `Pianoteq 9.vst3` |
| `yabridge/` | `linux_audio_mode=0`, `vstpath=` a directory with a link to `~/.vst3/yabridge/Pianoteq 9.vst3` |
| `wine/` | WineASIO as the audio device, `vstpath64=C:\Program Files\Common Files\VST3\Pianoteq 9.vst3` |

```sh
python3 measure_reaper.py work demo.mid reaper.jsonl 2 \
        native:live wine0:live yabridge:live yabridge:live wine0:live native:live
```

REAPER opens its window on `$DISPLAY`.

## Reading the result

- `cpu_pct` is in percent of one core. For REAPER it is the sum of REAPER, the yabridge host and the
  wineserver; the standalone script lists the wineserver separately.
- JACK's DSP load contains the work of the plug-in only when that runs in the JACK cycle: with
  WineASIO only at `Output buffering` 0, in REAPER only without anticipative FX processing.
- An xrun at the moment a client connects is not counted, the count starts with the playback.
- The services of a prefix start with the first program. `wineserver -p` followed by any Wine program
  keeps them running over all runs.
