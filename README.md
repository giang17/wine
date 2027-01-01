<p>
  <a href="#graphics-performance"><img src="https://raw.githubusercontent.com/giang17/wine/assets/readme-screenshots/wine-overview-glass.png" width="100%" alt="Wine with DirectComposition and Direct2D. Windows DAWs and plugins on Linux. Compared with unmodified Wine 11.0: Direct2D draws a list with icons and texts at 278 instead of 12 frames per second, scrolling in Serum 2 takes 77% less CPU time per update, a process with user32 starts and exits in 13 instead of 60 ms."></a>
</p>

<p>
  <a href="#which-branch"><img alt="Base: Wine 12.0-rc3 devel" src="https://img.shields.io/badge/base-Wine%2012.0--rc3%20devel-blue"></a>
  <a href="#which-branch"><img alt="Rolling: newest devel tag" src="https://img.shields.io/badge/rolling-newest%20devel%20tag-blue"></a>
  <a href="PATCHES.md"><img alt="Modified modules: 100+" src="https://img.shields.io/badge/modified%20modules-100%2B-informational"></a>
  <a href="https://github.com/giang17/wine/releases"><img alt="Latest release" src="https://img.shields.io/github/release-date/giang17/wine?label=latest%20release"></a>
  <a href="https://github.com/giang17/wine/commits/d2d1-dcomp-11.0"><img alt="Last commit" src="https://img.shields.io/github/last-commit/giang17/wine/d2d1-dcomp-11.0?label=last%20commit"></a>
  <a href="LICENSE"><img alt="License: LGPL-2.1-or-later" src="https://img.shields.io/badge/license-LGPL--2.1--or--later-green"></a>
  <a href="https://github.com/giang17/wine/stargazers"><img alt="Stars" src="https://img.shields.io/github/stars/giang17/wine?style=flat&label=stars"></a>
  <a href="https://github.com/sponsors/giang17"><img alt="Sponsor" src="https://img.shields.io/badge/sponsor-%E2%9D%A4-db61a2?logo=githubsponsors&logoColor=white"></a>
</p>

<p>
  <a href="#install">Install</a> |
  <a href="https://github.com/giang17/wine/releases">Releases</a> |
  <a href="PATCHES.md">PATCHES.md</a> |
  <a href="UPSTREAM.md">UPSTREAM.md</a> |
  <a href="https://github.com/giang17/wine/issues">Issues</a> |
  <a href="#verifying-this-fork">Verifying this fork</a>
</p>

<p>
  <img src="https://raw.githubusercontent.com/giang17/wine/assets/readme-screenshots/fork-changes-box-glass.png" width="100%" alt="What the fork changes. Compared with Wine 11.0, as of 30 December 2026: more than 90 functions that are stubs there are implemented, about half of them in Direct2D. DirectComposition, three stubs there, is more than 10,000 lines of code. More than 180 commits from later Wine versions are backported. PATCHES.md describes the changes in more than 340 entries.">
</p>

## What this fork makes possible

Current Windows audio software draws its windows with **DirectComposition**, **Direct2D**,
**DirectWrite** and **DXGI**. **Unmodified Wine does not implement DirectComposition**, and its
Direct2D lacks functions this software calls, so windows open black, flicker or lose their
artwork, or the application stops before its first window. This fork implements
DirectComposition, fills gaps in the other three, fixes the Wine code around them from the X11
driver to the installers, and is in daily use for music production.

DirectComposition in unmodified Wine, as of 30 December 2026:

- **Code:** in Wine 11.0, 12.0-rc3 and the development branch, the three functions that create a
  DirectComposition device only return `E_NOTIMPL`
  ([`dlls/dcomp/device.c`](https://github.com/wine-mirror/wine/blob/4b6832c74120862389b8a273a68a00efd1fbc288/dlls/dcomp/device.c)).
- **Changes since 11.0:** two commits to `dlls/dcomp`, one about version resources, one about no
  longer preferring a native DLL. Neither adds a function.
- **Merge requests:** a search of the open ones at WineHQ for "DirectComposition" finds none.

The table below is a selection of the fixes in this fork, with examples from each area; the
complete lists are linked below it.

| | With this fork | Without its fixes |
|---|---|---|
| **DAWs** | Cubase and Nuendo 15, Ableton Live 12, FL Studio 2026, Fender Studio Pro 8 and Pro Tools 2026.11 run (Pro Tools on the 11.0 branch with the ICU libraries of a later Wine) | Cubase 15 stops behind its licence splash; Studio Pro 8 stops with "requires Windows 10 or later"; the main window of Live 12 grows to the maximum height and loses its frame |
| **Timeline** | The playhead of Cubase 15 is drawn and the one of Fender Studio Pro 8 stays steady during playback; the arrangement, ruler and track list of Cubase scroll as one | Cubase never shows its playhead, breaks into bands of old positions when scrolled and starts with a black tool bar; the playhead of Studio Pro flickers |
| **Plugin editors** | JUCE 8, VSTGUI, WebView2 and Waves V17 editors draw completely: Serum 2, Korg Trinity, EPROM - Memory Rites, Waves API-550A | Korg Trinity 1.1.4 in REAPER draws its start screen but does not react to clicks; the standalone version of Pianoteq 9.1.2 opens no window; the API-550A editor stays black and REAPER freezes; a handle dragged in Serum 2 is a black box |
| **Web views** | The Sounds browser and the Help and Gopher pages of FL Studio 2026, all three WebView2, show their content | They stay black (unmodified Wine 12.0-rc3, the Sounds browser in 5 of 5 starts) |
| **Video** | The video players of Cubase 15, Nuendo 15 (also with 10-bit ProRes) and Fender Studio Pro 8 show their picture | The players of Cubase and Nuendo stay black; the one of Studio Pro turns black when it is closed and opened again |
| **Audio and MIDI** | Ableton Live 12 shows 6 to 8 % CPU load with an empty set and no xruns once its audio engine has started (needs realtime privileges); a MIDI keyboard switched on later appears in the running Live | The CPU meter jumps between 140 and 4900 %, with hundreds of xruns per minute; MIDI devices are found only at start-up |
| **Installers** | Steinberg's installers, Native Access, Kontakt 8, Softube Central and Waves Central finish | Kontakt 8 aborts with "Setup has failed"; the installer of Native Access loops |
| **Sign-ins and activations** | Steinberg products stay signed in, and D16 plugins stay activated | Closing Steinberg's Activation Manager signs the user out; D16 plugins ask for activation on every load |
| **Speed** | A list with icons and texts draws at 278 frames per second; the Serum 2 preset browser scrolls at 60 updates per second | 12 frames per second; 42.8 updates per second (both Wine 11.0) |
| **Beyond audio** | vatSys, NinjaTrader 8 with live charts and chat and, on the rolling branch, Power BI Desktop from importing data to publishing a report | The vatSys map has no text and no symbols; NinjaTrader cannot log on to its data servers and its chat stays grey; Power BI Desktop stops at start-up |

[Tested Applications](PATCHES.md#tested-applications) lists every application with its version
and what it needs, [Graphics performance](#graphics-performance) has the measurements, and
[PATCHES.md](PATCHES.md) documents each change with its reason.

## Rendering quality

One program draws the same picture with the default settings of Direct2D on each system:

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="https://raw.githubusercontent.com/giang17/wine/assets/readme-screenshots/rendering-shapes-dark.png">
  <img src="https://raw.githubusercontent.com/giang17/wine/assets/readme-screenshots/rendering-shapes-light.png" width="864" alt="Knobs, an envelope, a filter curve and two bars drawn on Wine 11.0, on this fork and on Windows 10. On Wine 11.0 the edges are jagged, the rings of the knobs and the dashes are missing, the translucent gradient is opaque and the stripes appear once. This fork and Windows 10 look the same.">
</picture>

Wine 11.0 draws the edges without antialiasing, leaves out the rings of the knobs and the dashes, fills
the filter curve without its transparency and does not repeat the stripes. Wine 12.0-rc3 draws the
rings; the rest of its picture is the same as on 11.0. Of the 67,200 pixels, those that differ clearly from
Windows 10, by more than 64 of 255 in one channel:

| Wine 11.0 | Wine 12.0-rc3 | **This fork** |
|---|---|---|
| 6,597 | 5,595 | **243** |

**Text** looks the same as on unmodified Wine in a new prefix. This fork can draw it closer to Windows, with
subpixel (ClearType) antialiasing and the contrast of DirectWrite, after
[`wine-font-setup.sh`](scripts/wine-font-setup.sh) has switched that on for the prefix:

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="https://raw.githubusercontent.com/giang17/wine/assets/readme-screenshots/rendering-text-dark.png">
  <img src="https://raw.githubusercontent.com/giang17/wine/assets/readme-screenshots/rendering-text-light.png" width="864" alt="The same lines of text in Open Sans, light on dark and dark on light, with a magnified part. Wine 11.0 and this fork in a new prefix: identical, greyscale. This fork after wine-font-setup.sh: subpixel antialiasing and heavier light text. Windows 10: the same kind of text with slightly different letter spacing.">
</picture>

Light text on a dark background then has 98 % of the weight it has on Windows 10 instead of 83 %. Dark
text gets a little lighter, from 96 % to 93 %, and the spacing of the letters still differs. How to run it is
under [Fonts and text](#fonts-and-text).

Measured on 29 December 2026 on an NVIDIA RTX 2000 Ada, Windows 10 22H2 with its software renderer. The
program and all numbers are in [scripts/rendering-quality](scripts/rendering-quality/README.md).

## Graphics performance

A test program draws the same picture with Direct2D on each build, only with what Wine 11.0 draws
as well; the first frame of every scene is pixel-identical on the three builds (compared with
software rendering). The window is 1190x740.

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="https://raw.githubusercontent.com/giang17/wine/assets/readme-screenshots/perf-direct2d-dark.png">
  <img src="https://raw.githubusercontent.com/giang17/wine/assets/readme-screenshots/perf-direct2d-light.png" width="800" alt="Bar chart, Direct2D frames per second on Wine 11.0, on this fork in April 2026 and now. 148 texts: 8, 7, 974. List: 12, 11, 278. 1000 rectangles: 54, 53, 271. 1000 bitmaps: 55, 53, 182.">
</picture>

<details>
<summary>The numbers as a table</summary>

| Build | 1000 rectangles | 1000 bitmaps | 148 texts | List of 27 rows with icon, texts and rating |
|---|---|---|---|---|
| Wine 11.0 | 54 | 55 | 8 | 12 |
| This fork, April 2026 | 53 | 53 | 7 | 11 |
| **This fork** | **271** | **182** | **974** | **278** |

</details>

These numbers are for an `ID2D1DeviceContext` on a flip-model swap chain. With an
`ID2D1HwndRenderTarget` this fork draws the four scenes at 132 to 445 frames per second, Wine
11.0 at 8 to 50. The texts repeat, as in a list that is scrolled back and forth, so this fork
gains from the text layouts it keeps.

**Where the difference comes from.** For every shape and every run of text, Wine 11.0 creates new
buffers and swaps the whole Direct3D state in and out, for text it creates a texture as well; the
code of 12.0-rc3 still does. This fork swaps the state once per frame, writes into mapped buffers
that it reuses, sends consecutive solid-colour shapes and texts to the card together and keeps the
layouts of short texts. The Direct2D maintainer of Wine has named the same two steps, reusing
buffers and, as a bigger change, batching
([bug 59857, comment 22](https://bugs.winehq.org/show_bug.cgi?id=59857#c22)). The fixes came from
applications that draw thousands of small items per frame: SynthEdit, Cymatics Hotline and vatSys.

The preset browser of Serum 2 (demo 2.1.4, VST3 in REAPER 7.86), scrolled with the mouse wheel:

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="https://raw.githubusercontent.com/giang17/wine/assets/readme-screenshots/perf-serum2-dark.png">
  <img src="https://raw.githubusercontent.com/giang17/wine/assets/readme-screenshots/perf-serum2-light.png" width="800" alt="Bar chart, Serum 2 preset browser at 60 wheel notches per second. Visible updates per second: Wine 11.0 42.8, this fork in April 2026 12.6, now 60.0. CPU time per update: 46, 98 and 11 ms.">
</picture>

<details>
<summary>The numbers as a table</summary>

| Build | 30 notches/s | 60 notches/s | 120 notches/s | CPU time per update at 60 |
|---|---|---|---|---|
| Wine 11.0 | 29.8 | 42.8 | 40.4 | 46 ms |
| This fork, April 2026 | 12.5 | 12.6 | 12.8 | 98 ms |
| **This fork** | **30.0** | **60.0** | **64.0** | **11 ms** |

</details>

On Wine 11.0 Serum 2 switches DirectComposition off in its own settings, on this fork it does not;
the table uses these defaults. With the setting switched on, Wine 11.0 reaches 49.0 updates per
second at 60 notches and needs 38 ms for each. The CPU time is that of REAPER, without the
wineserver and the X server.

Here Wine 11.0 does less work: it leaves out arcs and stroke styles. The April build draws them but
predates the performance fixes. DirectComposition in this fork presents at most about 66 times a
second. Medians of one to four runs on 28 December 2026, NVIDIA RTX 2000 Ada with driver
595.112.07, Core Ultra 7 265, X11 with KWin; other GPUs were not measured. The programs and how to
repeat the measurement are in [scripts/graphics-performance](scripts/graphics-performance/README.md).

## Audio performance

Pianoteq 9.3.1 (VST3) in REAPER 7.86, the same MIDI file and preset, JACK at 48 kHz with
128 samples, anticipative FX processing off as for live playing, on a Core Ultra 7 265:

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="https://raw.githubusercontent.com/giang17/wine/assets/readme-screenshots/perf-audio-dark.png">
  <img src="https://raw.githubusercontent.com/giang17/wine/assets/readme-screenshots/perf-audio-light.png" width="800" alt="Bar chart, Pianoteq 9 in REAPER. CPU time in percent of one core: native 28.6, Windows plugin through yabridge on this fork 31.8, REAPER and plugin on this fork 33.5. JACK DSP load, mean and maximum: 16.6 and 19.7, 18.5 and 24.6, 20.7 and 27.8 percent. No xruns.">
</picture>

<details>
<summary>The numbers as a table</summary>

| Setup | CPU (one core = 100 %) | JACK DSP load, mean / max | Xruns |
|---|---|---|---|
| REAPER and plugin native | 28.6 % | 16.6 / 19.7 % | 0 in 292 s |
| Native REAPER, Windows plugin through yabridge on this fork | 31.8 % | 18.5 / 24.6 % | 0 in 292 s |
| REAPER and plugin on this fork, WineASIO | 33.5 % | 20.7 / 27.8 % | 0 in 409 s |

</details>

With anticipative FX processing on, the last setup had one xrun in 117 s, the other two none.
WineASIO ran with `Output buffering` 0, yabridge is 5.1.1-giang17.2. Measured on 28 December
2026 with the `d2d1-dcomp-11.0` branch, one instance and a closed plugin window. The native plugin is the Pro build, the
Windows one the trial of the same version. Unmodified Wine was not measured, so the table says
nothing about the effect of the patches. The scripts and how to repeat the measurement are in
[scripts/audio-performance](scripts/audio-performance/README.md).

## System performance

What single operations cost outside graphics and audio, on unmodified Wine and on this fork, all
built with the same compiler and `-O2`:

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="https://raw.githubusercontent.com/giang17/wine/assets/readme-screenshots/perf-system-dark.png">
  <img src="https://raw.githubusercontent.com/giang17/wine/assets/readme-screenshots/perf-system-light.png" width="800" alt="Bar chart, time of one operation on Wine 11.0, Wine 12.0-rc3 and this fork. Process start: 59.7, 63.8 and 13.2 ms. SendMessage with a hook: 10.4, 10.5 and 0.63 µs. Heap with 8 threads: 7.3, 7.2 and 0.30 µs. Critical section with 16 threads: 0.66, 0.50 and 0.29 µs. Listing a directory: 1.28, 1.27 and 0.70 ms. GetAdaptersAddresses: 555, 564 and 8.7 µs.">
</picture>

<details>
<summary>The numbers as a table</summary>

| Operation | Wine 11.0 | Wine 12.0-rc3 | **This fork** |
|---|---|---|---|
| Start and end of a process that uses `user32` | 59.7 ms | 63.8 ms | **13.2 ms** |
| `SendMessage()` with a `WH_CALLWNDPROC` hook | 10.4 µs | 10.5 µs | **0.63 µs** |
| Heap, blocks of 1 to 16 KB, 8 threads | 7.3 µs | 7.2 µs | **0.30 µs** |
| Critical section, 16 threads | 0.66 µs | 0.50 µs | **0.29 µs** |
| Listing `system32`, about 800 entries | 1.28 ms | 1.27 ms | **0.70 ms** |
| `GetAdaptersAddresses()`, repeated | 555 µs | 564 µs | **8.7 µs** |

</details>

**What this means for a program.** Little, unless it does one of these things very often. KORG
LegacyCell asks for the network adapters hundreds of times while it starts: its window appears after
3.8 s on this fork and after 6.5 s with the network cache switched off. Real work with free programs
takes about the same time on all three builds:

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="https://raw.githubusercontent.com/giang17/wine/assets/readme-screenshots/perf-programs-dark.png">
  <img src="https://raw.githubusercontent.com/giang17/wine/assets/readme-screenshots/perf-programs-light.png" width="800" alt="Bar chart, seconds on Wine 11.0, Wine 12.0-rc3 and this fork. Installing Surge XT: 11.1, 11.1 and 10.8. Building Lua with one job: 7.4, 6.9 and 7.3, with eight jobs: 1.95, 1.84 and 1.82. Starting Surge XT: no window, 3.7 and 3.6.">
</picture>

<details>
<summary>The numbers as a table</summary>

| Program | Wine 11.0 | Wine 12.0-rc3 | This fork |
|---|---|---|---|
| Installing Surge XT 1.3.4 | 11.1 s | 11.1 s | 10.8 s |
| Building Lua 5.4.7 with GCC for Windows, one job | 7.4 s | 6.9 s | 7.3 s |
| The same with eight jobs | 1.95 s | 1.84 s | 1.82 s |
| Starting Surge XT until its window appears | no window | 3.7 s | 3.6 s |

</details>

On Wine 11.0 Surge XT 1.3.4 ended with exit code 3 before its window appeared.

Medians of five alternating runs, three for the installation and the Lua builds, on 29 December
2026, one new prefix per build, on the eight performance cores of a Core Ultra 7 265. The programs
and how to repeat the measurement are in [scripts/system-performance](scripts/system-performance/README.md).

### Where the differences come from, and what did not change

- **Process start:** the first process of a session records the font list, the others take it over;
  without that it takes 36 ms.
- **Hooks:** a thread keeps its hook chain and asks the wineserver only after a change
  (from Kuenec, pull request 36).
- **Heap and locks:** the low-fragmentation heap also serves blocks up to 16 KB, and the spin lock
  behind the waits of critical sections adapts to contention (from Marc-Aurel Zent). With one
  thread the heap is not faster.
- **Network:** `nsi.dll` answers an identical request from a cache for 20 ms. The row repeats the
  request at once, the best case; without the cache it takes 430 µs.
- **Files:** two system calls for each entry without special attributes instead of three.

This fork and Wine 11.0 are equal within a few percent for messages without a hook, uncontended
locks, events, mutexes, TCP on the loopback, the registry, `VirtualAlloc()`, loading a DLL, creating,
writing, reading and deleting a file, and for plain computing.

## Install

### Release builds

The [Releases](https://github.com/giang17/wine/releases) page carries a portable build of
`d2d1-dcomp-11.0` for x86_64 Linux with both PE architectures. Unpack it into any directory
and run it from there; the distribution's Wine stays untouched.

```bash
sudo tar -C /opt -xf wine-d2d1-dcomp-<version>-x86_64.tar.xz
WINEPREFIX=~/.wine-d2d1 /opt/wine-d2d1-dcomp-<version>/bin/wine winecfg
```

A build needs glibc 2.35 or newer (Ubuntu 22.04, Debian 12, current Fedora and Arch) and the
libraries the distribution's own Wine package depends on, so installing that package is the
simplest way to get them. On Arch the audio and media libraries are only optional
dependencies of `wine`:

```bash
sudo pacman -S --needed wine alsa-lib libpulse gst-plugins-base-libs \
    opencl-icd-loader libgphoto2 vulkan-icd-loader
```

Release builds have no FFmpeg support, so media decoding goes through GStreamer. They
contain Wine, WineASIO and the font setup script: no applications, plugins or installers. How to
check a download is described under [Verifying this fork](#verifying-this-fork).

### Fonts and text

`wine-font-setup.sh` copies the fonts plugin GUIs expect from the system into a Wine prefix that
exists already, and switches on the text settings shown under [Rendering quality](#rendering-quality):

```bash
/opt/wine-d2d1-dcomp-<version>/bin/wine-font-setup.sh --prefix ~/.wine-d2d1
```

- Release builds newer than `build-11.0-1693-g68fff8c164` have it in `bin/`. With an older one, or a
  build from source, run [`scripts/wine-font-setup.sh`](scripts/wine-font-setup.sh) and name the Wine
  of the prefix: `--wine <directory>/bin/wine`.
- It needs fontconfig, DejaVu Sans and Noto Sans Symbols2; without them it stops and names the packages.
- Run it once per prefix, without `sudo`. `--check` only reports. It saves the registry files first.
- Programs that need Segoe UI, such as Cubase 15, need `--segoe-from` with a directory of Windows
  fonts. The [font setup guide](documentation/wine-font-setup-guide.md) explains each step.

### ASIO driver (WineASIO)

The current release builds include [WineASIO](https://github.com/giang17/wineasio) 1.6.7, an ASIO
driver that connects Windows audio programs to JACK, with its settings panel. One command
registers the driver in a Wine prefix that exists already, for 64-bit and 32-bit programs:

```bash
/opt/wine-d2d1-dcomp-<version>/bin/wineasio-register --prefix ~/.wine-d2d1
```

- It needs a running JACK server, jackd or PipeWire's JACK, and loads `libjack.so.0`. Where
  that is jackd's library but PipeWire runs, start the program through `pw-jack`.
- It serves only programs with ASIO support. Others keep using Wine's own audio drivers.
- Run it once per prefix, without `sudo`. `--uninstall` removes the registration, `--dry-run`
  only shows the steps.
- The ASIO settings button of a program opens WineASIO's settings panel,
  `bin/wineasio-settings`. It needs Python 3 with PyQt6 or PyQt5: package `python3-pyqt6` on
  Debian, Ubuntu and Fedora, `python3-pyqt5` on Ubuntu 22.04, `python-pyqt6` on Arch Linux.
  Without it, the registry values and environment variables in the
  [WineASIO README](https://github.com/giang17/wineasio#configuration) set the same options.

A build from source has no WineASIO. The
[WineASIO releases](https://github.com/giang17/wineasio/releases) carry a package with an
installer for Wine 10.2 and later.

### Windows plugins in Linux DAWs (yabridge)

[yabridge](https://github.com/robbert-vdh/yabridge) runs the program named by `WINELOADER`,
otherwise `wine` from `PATH`. To use it with a release build, set the variable for the DAW and
for yabridgectl:

```bash
export WINELOADER=/opt/wine-d2d1-dcomp-<version>/bin/wine
```

An `export` in `.bashrc` only reaches programs started from a terminal. For a DAW started from
the desktop menu, set the variable in its menu entry, for Bitwig Studio:

```ini
Exec=env WINELOADER=/opt/wine-d2d1-dcomp-<version>/bin/wine bitwig-studio
```

Without the variable yabridge uses the `wine` in `PATH` and shows no message. To see which Wine
runs, start the DAW with `YABRIDGE_DEBUG_FILE=/tmp/yabridge.log` and look for `wine version` in
that file.

[giang17/yabridge](https://github.com/giang17/yabridge) is a fork of it with fixes for Bitwig
Studio and REAPER, and has [releases](https://github.com/giang17/yabridge/releases) with an
installer. Only 64-bit plugins work with the release builds of this repository: they have no
32-bit Unix part (`i386-unix`).

### Packages by others

- **Fedora 44 and 45:** the COPR repository
  [patrickl/wine-staging-dev](https://copr.fedorainfracloud.org/coprs/patrickl/wine-staging-dev/)
  builds the rolling branch with the wine-staging patchsets applied on top. A report from
  this package should say so.
- **Arch Linux and CachyOS:** [mklnln/wine-d2d1-dcomp](https://github.com/mklnln/wine-d2d1-dcomp)
  installs to `/opt/wine-d2d1`. Its source package builds the current `d2d1-dcomp-11.0`, its
  binary package a fixed release build; compare its date before relying on it.
- **Flatpak:** [Cabinet](https://github.com/Mark12870/cabinet) installs Windows plugins into
  one Wine prefix per vendor and runs the prefixes whose plugins need this fork on a pinned
  build of `d2d1-dcomp-11.0` with patches of its own
  ([Mark12870/wine-d2d1-dcomp](https://github.com/Mark12870/wine-d2d1-dcomp)). A report from
  Cabinet should say so.
- **Ableton Live 12, Max 9 and Lightroom Classic:** [Wires](https://wires.sh/), the successor
  of [shibco/ableton-linux](https://github.com/shibco/ableton-linux), ships a runtime built
  from a rolling branch (`d2d1-dcomp-11.23` as of December 2026) with patches of its own on
  top, plus installers for these applications; it is in preview. A report from Wires should say so.

All four are maintained by their authors, independently of this repository.

### From source

```bash
git clone https://github.com/giang17/wine.git && cd wine
git checkout d2d1-dcomp-12.0-rc3
./configure --prefix=/opt/wine-d2d1 --enable-archs=i386,x86_64
make -j$(nproc)
sudo make install
```

Build both architectures, with the `i686-w64-mingw32` and `x86_64-w64-mingw32` cross
compilers: 32-bit hosts and plugins load `d2d1`, `dcomp` and `dxgi` directly.

## Before the first run

- **`wine.inf` belongs to the install.** It carries the fork's registry defaults, among them
  the [`HideWineVersion` entries](PATCHES.md#note-juce-8013-and-the-hidden-wine_get_version-export)
  that keep JUCE 8.0.13+ plugins on Direct2D instead of their GDI fallback. `make install` and the release builds include it; DLLs copied by hand
  without it fail silently.
- **Leave DXVK out of the prefix.** It replaces `dxgi.dll` and `d3d11.dll`, where the fork's
  composition swapchains live. [PATCHES.md, DXVK](PATCHES.md#dxvk) describes the
  per-application switch for a machine that needs DXVK elsewhere.
- **On Wayland, keep Wine on Xwayland,** the default while `DISPLAY` is set. Most of the
  fork's display-driver changes are in `winex11.drv` and have no effect with `winewayland.drv`,
  which has a few of its own, among them for minimized and owned windows and fractional scaling.

Step-by-step setups: [Steinberg Cubase 15, Nuendo 15 and Dorico 6](documentation/steinberg-setup-guide.md)
and the [fonts a prefix needs for plugin GUIs](documentation/wine-font-setup-guide.md).

## Which branch

| Branch | Base | For whom |
|---|---|---|
| `d2d1-dcomp-11.0` | `wine-11.0` | **Most users.** Stable, maintained, the default branch and the source of the release builds. |
| `d2d1-dcomp-<version>` | newest WineHQ devel tag | **Rolling-release setups.** Rebased onto each devel tag and release candidate and named after it: `wine-12.0-rc1` gives `d2d1-dcomp-12.0-rc1`. Always take the newest. |

## Verifying this fork

**A release build:** the checksum, and the attestation that the archive was built by
[`.github/workflows/release.yml`](.github/workflows/release.yml) from the commit the release
names. The WineASIO files in it are not built there: the workflow takes them from the WineASIO
release it names, pinned by checksum, and that release has an attestation of its own.

```bash
sha256sum -c --ignore-missing wine-d2d1-dcomp-<version>.sha256
gh attestation verify wine-d2d1-dcomp-<version>-x86_64.tar.xz -R giang17/wine
```

**The source:** the branch descends from the upstream release tag, and the diff against that
tag is the whole fork. Fetching the tag from upstream fails if the one in this repository
differs.

```bash
git fetch https://github.com/wine-mirror/wine.git tag wine-11.0
git merge-base --is-ancestor wine-11.0 d2d1-dcomp-11.0 && echo "descends from wine-11.0"
git diff --stat wine-11.0 d2d1-dcomp-11.0
git diff wine-11.0 d2d1-dcomp-11.0 -- configure.ac .github
```

The last command shows the files most worth reading in full: the build configuration, where
a fork could add something that runs before any Wine code does, and the workflows that make
the release builds. A rolling branch is checked the same way against its own base tag.

## What the fork changes

Compared with Wine 11.0, as of 30 December 2026:

- **More than 90 functions** that are stubs in Wine 11.0 are implemented, about half of them
  in Direct2D.
- **DirectComposition**, three functions there that return `E_NOTIMPL`, is about 10,000 lines
  of code here.
- **More than 180 commits** from later Wine versions are backported.

[PATCHES.md](PATCHES.md) describes the changes in more than 340 entries. By kind of change,
approximately:

| Area | Fixes in existing Wine code | Missing functions added | The fork's own code | Backports | Speed and memory | Other | Total |
|---|---|---|---|---|---|---|---|
| Direct2D, DirectWrite | 20 | 8 | 23 | 2 | 14 | 3 | 70 |
| DirectComposition, DXGI, Direct3D 11, WineD3D | 11 | 6 | 14 | 6 | 8 | 2 | 47 |
| Windows and input | 79 | 8 | 13 | 11 | 4 | 2 | 117 |
| Runtime and system libraries | 42 | 35 | 2 | 14 | 5 | 0 | 98 |
| Video | 4 | 1 | 0 | 0 | 0 | 1 | 6 |
| WinRT and prefix defaults | 1 | 4 | 0 | 2 | 1 | 2 | 10 |
| **Total** | **157** | **62** | **52** | **35** | **32** | **10** | **348** |
| Share | 45 % | 18 % | 15 % | 10 % | 9 % | 3 % | |

These figures are approximate. Each entry is counted once, under its main kind, and the kind is
a judgement based on the entry's description. Of the 157 fixes in existing Wine code, 49 name
unmodified Wine, the same code upstream or a WineHQ bug report with the same defect; for the
others it follows from the description and was not checked one by one.
[UPSTREAM.md](UPSTREAM.md) lists defects that were checked against upstream. An entry can
contain several fixes, and an added function is not necessarily complete.

By area:

- **Direct2D:** geometry, clipping, layers, effects and the bitmap paths plugin GUIs use.
- **DirectComposition:** devices, visual trees, surfaces and composition swapchains,
  composited inside the process.
- **DirectWrite:** rendering modes, font fallback, glyph caching and subpixel text.
- **DXGI, Direct3D 11, WineD3D:** composition swapchains, fences, GL resource reuse.
- **Windows and input:** layered and composited windows, popups and window-manager
  interaction in `winex11.drv`, `win32u` and `wineserver`.
- **Installers and runtime:** msi, signed PowerShell scripts, shell links, crash dumps and
  the other pieces applications need to install and start.

The applications tested on this fork, with what each one needs:
[PATCHES.md, Tested Applications](PATCHES.md#tested-applications).

## Reporting problems and contributing

Open an [issue](https://github.com/giang17/wine/issues) with the application and plugin
framework, the output of `wine --version`, and whether Wine came from a release build, a
package or an own build. A plugin GUI that stays black or looks like GDI is most often a
host without its `HideWineVersion` entry; [PATCHES.md](PATCHES.md#note-juce-8013-and-the-hidden-wine_get_version-export)
explains the switch.

[CONTRIBUTING.md](CONTRIBUTING.md) says which problems belong here and which to WineHQ,
what a useful report contains, and what a pull request needs. Security issues are reported
privately, as described in [SECURITY.md](SECURITY.md).

## Supporting this fork

This is a single-maintainer project, maintained alongside other work. Since March 2026 it
has grown to more than 1,600 commits on top of Wine 11.0, backports included. The changes are
documented with their reasons in [PATCHES.md](PATCHES.md), and the whole stack is rebased
onto every WineHQ devel tag. Issues are answered as time allows.

If the fork works for you, a star on this repository helps: it shows how many people use the
work and makes it easier to find for others with the same problem. A short issue saying
that an application works is welcome as well, and
[GitHub Sponsors](https://github.com/sponsors/giang17) supports the time and the LLM tokens that go
into it.

## Relationship to upstream Wine

This is a fork of [wine-mirror/wine](https://github.com/wine-mirror/wine), not a replacement
for it, and a private project without affiliation to the Wine project, WineHQ, CodeWeavers
or any software vendor. Wine's
[Clean-Room Guidelines](https://gitlab.winehq.org/wine/wine/-/wikis/Clean-Room-Guidelines)
do not accept LLM-generated code; the fork is developed with LLM assistance, so no merge
requests go to WineHQ while that rule stands. Several earlier fixes from the fork are part
of upstream Wine. [UPSTREAM.md](UPSTREAM.md) lists defects in upstream Wine that the fork
fixes and their state upstream. Upstream's own README is kept as [README.wine](README.wine).

## Credits

- Subpixel text rendering: Cade ([@shibco](https://github.com/shibco)),
  `shibco/ableton-linux` pull request 155, reviewed there by @ClickSentinel
- Layered child windows, windows of other processes that move with their parent, and the cache
  for hook chains: [@Kuenec](https://github.com/Kuenec),
  [pull request 36](https://github.com/giang17/wine/pull/36)
- Adaptive spin lock and more wait queues in `ntdll`: Marc-Aurel Zent, upstream
  [merge request 10829](https://gitlab.winehq.org/wine/wine/-/merge_requests/10829)
- `--enable-archs` packaging form for Bottles: @jibeape

## License

GNU LGPL, the same as Wine. See [LICENSE](LICENSE).
