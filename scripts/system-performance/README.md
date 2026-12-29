# System performance: single operations and free programs

The scripts behind "System performance" in the main README.

| File | Purpose |
|---|---|
| `sysbench.c`, `child.c`, `build.sh` | Windows program that measures processes, messages, heap, locks, network queries, files and the registry |
| `run.py` | runs `sysbench.exe` on several Wine builds in turn, prints medians and ranges |
| `apps.py` | time for installing Surge XT and for building Lua with GCC for Windows |
| `startup.py` | time from the start of a program to its first visible window |

Needed: Linux with X11, Python 3, MinGW-w64, `taskset`, `xwininfo`.

## Builds and prefixes

Build unmodified Wine with the compiler and the optimisation of the fork; a distribution package is
compiled differently. For `wine-11.0`, from a clean checkout of the tag:

```sh
../wine-11.0-source/configure --prefix=$HOME/wine-bench/11.0 --enable-archs=i386,x86_64 \
    i386_CFLAGS="-g -O2" x86_64_CFLAGS="-g -O2"
make -j$(nproc) && make install
```

`run.py` creates one new prefix for each build, `~/wine-bench/prefix-<name>`; `WINE_BENCH_ROOT` is
another directory. Two builds must not share a prefix. **The scripts end every program in these
prefixes (`wineserver -k`), so do not use them for anything else.** Everything of a run is pinned to
the processors in `CPUS`, 0-7 by default: choose cores of one kind, and run nothing else meanwhile.

## Single operations

```sh
./build.sh
./run.py --out ops.json wine-11.0=$HOME/wine-bench/11.0/bin/wine fork=/usr/local/bin/wine
./run.py --filter net_ fork=/usr/local/bin/wine fork,WINE_NSI_CACHE_MS=0=/usr/local/bin/wine
```

The second line compares the fork with itself, one of its caches switched off;
`WINE_FONT_LIST_CACHE=0` does the same for the font list.

- The cases named `ctl_` are controls, where no difference was expected at first.
- `net_` repeats the same query at once, the best case for the cache of the fork.
- `lock_terminated_waiter` is not in the main README: unmodified Wine loses the wake-up after a
  waiting thread was terminated and goes on after a timeout of 5 s, which is a defect, not a speed.

## Programs

| Directory in `~/wine-bench/apps` | Content |
|---|---|
| `surge` | `surge-xt-win64-1.3.4-setup.exe` from [surge-synthesizer/releases-xt](https://github.com/surge-synthesizer/releases-xt/releases/tag/1.3.4) |
| `devkit` | `w64devkit-x64-2.12.1.7z.exe` from [skeeto/w64devkit](https://github.com/skeeto/w64devkit/releases/tag/v2.12.1), unpacked with `7z x` |
| `lua` | `lua-5.4.7.tar.gz` from [lua.org](https://www.lua.org/ftp/), unpacked |

```sh
./apps.py --out apps.json wine-11.0=$HOME/wine-bench/11.0/bin/wine fork=/usr/local/bin/wine
./startup.py --rounds 5 'C:\Program Files\Surge Synth Team\Surge XT\Surge XT.exe' \
    wine-11.0=$HOME/wine-bench/11.0/bin/wine fork=/usr/local/bin/wine
```

`startup.py` needs the program in each prefix; `apps.py` leaves Surge XT installed. The main README
gives the cold starts, without a running wineserver. The prefixes used the ALSA driver
(`HKCU\Software\Wine\Drivers`, value `Audio` = `alsa`).
