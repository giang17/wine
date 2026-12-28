# Graphics performance: Direct2D and the preset browser of Serum 2

The scripts behind the tables "Graphics performance" in the main README.

| File | Purpose |
|---|---|
| `d2dbench.cpp` | Direct2D frames per second with content that Wine 11.0 draws as well: rectangles, bitmaps, text and a list of all three |
| `measure_scroll.py` | visible updates per second while a list in a plug-in editor is scrolled, in REAPER |
| `wheel.c` | posts the click and the mouse wheel to the plug-in window (Windows program) |
| `sampler.c` | reads a part of an X11 window 125 times a second and writes a checksum for each reading |

Needed: Linux with X11 and a compositing window manager, Python 3, MinGW-w64, `xdotool`, `wmctrl`,
`xwininfo`, `xrandr`, ImageMagick, and the headers of libX11, libXext and libXcomposite. The second
measurement also needs REAPER 7 and the plug-in in the prefix.

```sh
x86_64-w64-mingw32-g++ -O2 -static -o d2dbench.exe d2dbench.cpp -ld2d1 -ldwrite -ld3d11 -ldxgi -ldxguid -luuid -lgdi32
x86_64-w64-mingw32-gcc -O2 -o wheel.exe wheel.c -lwinmm
gcc -O2 -o sampler sampler.c -lX11 -lXext -lXcomposite
```

Use one prefix for each Wine build. A prefix that two builds share is updated by each of them.

## Direct2D

```sh
WINEDEBUG=-all WINEPREFIX=~/.wine-a wine d2dbench.exe run 1.5
WINEDEBUG=-all WINEPREFIX=~/.wine-a wine d2dbench.exe shot dxgi list
```

`run` prints frames per second and CPU time per frame for four scenes on two render paths: `hwnd` is
an `ID2D1HwndRenderTarget`, `dxgi` an `ID2D1DeviceContext` on a flip-model swap chain. Nothing waits
for the display. `shot` keeps the first frame of one scene on the screen for four seconds; compare
the pictures of two builds before the numbers. The texts repeat after 600 frames or less, as they do
in a list that is scrolled back and forth, so a build that caches text layouts benefits from it.

Frames per second, median of three runs, in 1190x740:

| Path | Wine | 1000 rectangles | 1000 bitmaps | 148 texts | list, 27 rows |
|---|---|---|---|---|---|
| `dxgi` | 11.0 | 54 | 55 | 8 | 12 |
| `dxgi` | this fork | 271 | 182 | 974 | 278 |
| `hwnd` | 11.0 | 50 | 50 | 8 | 12 |
| `hwnd` | this fork | 182 | 132 | 445 | 202 |

## Scrolling in a plug-in

Save a REAPER project with the plug-in on a track and its FX window open. The defaults fit the
preset browser of Serum 2 at 100 %.

```sh
WINE=wine WINEPREFIX=~/.wine-a python3 measure_scroll.py out fork serum2.rpp 30 60 120
```

| Variable | Meaning |
|---|---|
| `WINE`, `WINEPREFIX` | Wine and prefix, `wine` and `~/.wine` by default |
| `REAPER_EXE`, `REAPER_INI` | another `reaper.exe`, another configuration file |
| `BUTTON`, `LIST` | where to click for the list and where to scroll, `x,y` in the plug-in window |
| `AREA` | the part of the plug-in window that is read, `x,y,width,height` |

- Move the pointer away from the FX window. Over the list of plug-ins on its left side the wheel does
  not reach the plug-in; the script checks the position at the start.
- The window may be covered but not minimised.
- A new `reaper.ini` makes REAPER scan every plug-in of the prefix.
- `updates_per_s` counts the readings that differ from the one before, so 125 is the limit.
  `cpu_ms_per_update` is the CPU time of REAPER only, without the wineserver and the X server.
- Serum 2 writes `Disable DirectComposition` and `Disable Partial Redraw` into `Serum2Prefs.json`. On
  Wine 11.0 it sets both to `true` by itself, on this fork, which hides Wine from plug-in hosts, it
  does not. The table in the main README uses these defaults.
