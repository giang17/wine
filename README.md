<div align="center">
<pre>
                  #   # ### #   # ####                   
                  #   #  #  ##  # #                      
                  # # #  #  # # # ###                    
                  ## ##  #  #  ## #                      
                  #   # ### #   # ####                   
&#32;                                                        
####  ####  ####   #      # ####   ####  ###  #   # #### 
#   #     # #   # ##     #  #   # #     #   # ## ## #   #
#   #  ###  #   #  #    #   #   # #     #   # # # # #### 
#   # #     #   #  #   #    #   # #     #   # #   # #    
####  ##### ####  ### #     ####   ####  ###  #   # #    
&#32;                                                        
        Wine with DirectComposition and Direct2D         
&#32;                                                        
            Modern Windows software on Linux:            
           built for DAWs and plugins, running           
           .NET and WebView2 applications too.           
</pre>
</div>

<p align="center">
  <a href="#which-branch"><img alt="Base: Wine 12.0-rc3 devel" src="https://img.shields.io/badge/base-Wine%2012.0--rc3%20devel-blue"></a>
  <a href="#which-branch"><img alt="Rolling: newest devel tag" src="https://img.shields.io/badge/rolling-newest%20devel%20tag-blue"></a>
  <a href="PATCHES.md"><img alt="Modified modules: 100+" src="https://img.shields.io/badge/modified%20modules-100%2B-informational"></a>
  <a href="https://github.com/giang17/wine/releases"><img alt="Latest release" src="https://img.shields.io/github/release-date/giang17/wine?label=latest%20release"></a>
  <a href="https://github.com/giang17/wine/commits/d2d1-dcomp-11.0"><img alt="Last commit" src="https://img.shields.io/github/last-commit/giang17/wine/d2d1-dcomp-11.0?label=last%20commit"></a>
  <a href="LICENSE"><img alt="License: LGPL-2.1-or-later" src="https://img.shields.io/badge/license-LGPL--2.1--or--later-green"></a>
  <a href="https://github.com/giang17/wine/stargazers"><img alt="Stars" src="https://img.shields.io/github/stars/giang17/wine?style=flat&label=stars"></a>
</p>

<p align="center">
  <a href="https://github.com/giang17/wine/releases">Releases</a> |
  <a href="PATCHES.md">PATCHES.md</a> |
  <a href="UPSTREAM.md">UPSTREAM.md</a> |
  <a href="https://github.com/giang17/wine/issues">Issues</a> |
  <a href="#verifying-this-fork">Verifying this fork</a>
</p>

**Release builds:** x86_64 Linux, glibc 2.35 or newer, both PE architectures.

## Why this fork exists

Current Windows audio software draws its windows with **DirectComposition**, **Direct2D**,
**DirectWrite** and **DXGI**: JUCE 8 and VSTGUI plugins, WebView2-based editors and the DAWs
that host them. Stock Wine implements little of that stack, so these windows open black,
flicker, lose their artwork, or the application stops before its first window. This fork
implements the stack, fixes the Wine code around it from the X11 driver to the installers,
and is in daily use for music production.

The same work carries applications outside audio: vatSys, an air-traffic-control radar
client drawn with Direct2D; NinjaTrader, a WPF trading platform with a WebView2 chat; and,
on the rolling branch, Power BI Desktop.

[PATCHES.md](PATCHES.md) documents each change with its reason and measurements.

## What it looks like

<table>
<tr>
<td width="240" align="center" valign="top">
  <img src="https://raw.githubusercontent.com/giang17/wine/assets/readme-screenshots/nuendo15-crone-video.png" width="200" alt="Nuendo 15 with the demo project The Crone and its ProRes clip in the video player">
</td>
<td valign="top">
  <b>Nuendo 15.0.30</b> (DComp + D2D1 + DirectWrite, as Cubase) - the demo project "The Crone" in playback: the video track with its thumbnails, the floating video player with the 10-bit ProRes 422 clip, the loudness curve, Foley tracks with automation lanes and the master meter in the right zone. The video player needs the d2d1 bitmap-format table from this fork; without <code>R10G10B10A2_UNORM</code> in <code>IsDxgiFormatSupported</code> it stays black.
</td>
</tr>
<tr>
<td width="240" align="center" valign="top">
  <img src="https://raw.githubusercontent.com/giang17/wine/assets/readme-screenshots/cubase15-pro-mixconsole.png" width="200" alt="Cubase Pro 15 running on this fork">
</td>
<td valign="top">
  <b>Cubase Pro 15.0.30</b> (DComp + D2D1 + DirectWrite) - the Cubase 14 demo project in playback: the arrangement, the MixConsole in the lower zone with live meters and the MediaBay on the right.
</td>
</tr>
<tr>
<td width="240" align="center" valign="top">
  <img src="https://raw.githubusercontent.com/giang17/wine/assets/readme-screenshots/steinberg-tools-collage.png" width="200" alt="Steinberg Download Assistant, Activation Manager and Library Manager running on this fork">
</td>
<td valign="top">
  <b>Steinberg's own tools</b> - the Download Assistant with Cubase Pro 15.0.30 and its content packages, the Activation Manager 1.9 with activated licences, and the Library Manager with 47 libraries (96.32 GB). Content updates in the Library Manager need the shell32 <code>IFileOperation::DeleteItem</code> implementation from this fork; with the stub a content update never completes.
</td>
</tr>
<tr>
<td width="240" align="center" valign="top">
  <img src="https://raw.githubusercontent.com/giang17/wine/assets/readme-screenshots/protools-demo-session.png" width="200" alt="Avid Pro Tools with a demo session in the Edit window and the Clip Effects panel docked below">
</td>
<td valign="top">
  <b>Avid Pro Tools 2026.11</b> (own D2D1/DXGI interface, Qt 6 with Qt WebEngine for the dashboard) - the "Low Roar Pro Tools Demo" session in playback: the Edit window with folder tracks, markers and the session overview, the clip list on the right and the Clip Effects panel with EQ, filters and dynamics docked below. Its audio engine loads only with the <code>kernelbase</code>, <code>powrprof</code> and <code>concrt140</code> exports added in this fork. On the 11.0 branch it also needs the ICU libraries of a later Wine; the rolling branch builds them. <a href="PATCHES.md#tested-applications">PATCHES.md</a> has the details.
</td>
</tr>
<tr>
<td width="240" align="center" valign="top">
  <img src="https://raw.githubusercontent.com/giang17/wine/assets/readme-screenshots/ableton-live12-intro.png" width="200" alt="Ableton Live 12 Intro with the arrangement, the mixer, a synthesizer device and the Learn View">
</td>
<td valign="top">
  <b>Ableton Live 12 Intro</b> (D3D11 + WebView2) - a set in playback: the browser with the installed VST3 plug-ins, the arrangement above the mixer with live meters, a synthesizer in the device view and, on the right, the Learn View, a WebView2 page. Without the menu bar messages added in this fork, the main window grew to the maximum height and lost its frame (<a href="https://bugs.winehq.org/show_bug.cgi?id=57955">WineHQ bug 57955</a>).
</td>
</tr>
<tr>
<td width="240" align="center" valign="top">
  <img src="https://raw.githubusercontent.com/giang17/wine/assets/readme-screenshots/fl-studio-2026.png" width="200" alt="FL Studio 2026 with the playlist, the mixer and the Sounds tab of the browser">
</td>
<td valign="top">
  <b>FL Studio 2026</b> (own interface + WebView2) - a song in playback: the playlist with pattern, automation and audio clips, the mixer with live meters and, on the left, the Sounds tab of the browser, a WebView2 page. Fixes from this fork remove the black flashes over that embedded page, and with its AF_UNIX sockets FL Cloud installs plugins.
</td>
</tr>
<tr>
<td width="240" align="center" valign="top">
  <img src="https://raw.githubusercontent.com/giang17/wine/assets/readme-screenshots/serum2-fl-studio.png" width="200" alt="Serum 2 in FL Studio">
</td>
<td valign="top">
  <b>Serum 2</b> (VSTGUI + DirectComposition) in FL Studio 2026 - three wavetable oscillators with their wavetable views, the filter response, the envelope, the Rössler chaos LFO and the arpeggiator all render.
</td>
</tr>
<tr>
<td width="240" align="center" valign="top">
  <img src="https://raw.githubusercontent.com/giang17/wine/assets/readme-screenshots/studio-pro-8-video-splice.png" width="200" alt="Fender Studio Pro 8 with the video player and the Splice panel">
</td>
<td valign="top">
  <b>Fender Studio Pro 8</b> (CCL: DXGI + DirectWrite + DComp) - the demo song in playback: arranger sections and the video track in the song view, the floating video player, the console with live meters and the Splice panel docked on the right. Without the <code>UIAnimationManager2</code> implementation from this fork it does not start at all.
</td>
</tr>
<tr>
<td width="240" align="center" valign="top">
  <img src="https://raw.githubusercontent.com/giang17/wine/assets/readme-screenshots/eprom-fl-studio.png" width="200" alt="EPROM Memory Rites in FL Studio">
</td>
<td valign="top">
  <b>EPROM - Memory Rites</b> (JUCE 8.0.13) in FL Studio 2026 - the preset header, the macro knobs, the artwork panel and the pad row render through JUCE; the splash and login screen before them go through WebView2.
</td>
</tr>
<tr>
<td width="240" align="center" valign="top">
  <img src="https://raw.githubusercontent.com/giang17/wine/assets/readme-screenshots/vatsys-melbourne-tcu.png" width="200" alt="vatSys air-traffic-control radar client with the main map, a Melbourne TCU map window, the ground view of Melbourne Airport and strip bays">
</td>
<td valign="top">
  <b>vatSys 1.4.20</b> (.NET Framework 4.8 + SharpDX Direct2D), an air-traffic-control radar client for VATSIM, in a simulator scenario with about 30 aircraft: the main map, a map window for Melbourne TCU, the ground view of Melbourne Airport and three strip bays. Labels and waypoint symbols of the maps need the <code>FillOpacityMask()</code> implementation from this fork; with the stub the map had no text and no symbols at all. Frame from a screencast by <a href="https://github.com/Sppgd">@Sppgd</a> (<a href="https://github.com/giang17/wine/issues/46">giang17/wine issue 46</a>).
</td>
</tr>
</table>

> [!NOTE]
> Every application shown runs from a purchased licence, from the vendor's own demo or trial
> version, or, like vatSys, from a free download; no application software is distributed here.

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
contain Wine and WineASIO only: no applications, plugins or installers. How to
check a download is described under [Verifying this fork](#verifying-this-fork).

### ASIO driver (WineASIO)

Release builds newer than `build-11.0-1595-gfeb8e00d20` include
[WineASIO](https://github.com/giang17/wineasio), an ASIO driver that connects Windows audio
programs to JACK; those newer than `build-11.0-1610-gab789f48aa` have version 1.6.7 with its
settings panel. One command registers the driver in a Wine prefix that exists already, for 64-bit
and 32-bit programs:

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
  the `HideWineVersion` entries that keep JUCE 8.0.13+ plugins on Direct2D instead of their
  GDI fallback. `make install` and the release builds include it; DLLs copied by hand
  without it fail silently.
- **Leave DXVK out of the prefix.** It replaces `dxgi.dll` and `d3d11.dll`, where the fork's
  composition swapchains live. [PATCHES.md](PATCHES.md) describes the per-application switch
  for a machine that needs DXVK elsewhere.
- **On Wayland, keep Wine on Xwayland,** the default while `DISPLAY` is set. The fork's
  display-driver changes are in `winex11.drv`; `winewayland.drv` is unmodified.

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
host without its `HideWineVersion` entry; [PATCHES.md](PATCHES.md) explains the switch.

[CONTRIBUTING.md](CONTRIBUTING.md) says which problems belong here and which to WineHQ,
what a useful report contains, and what a pull request needs. Security issues are reported
privately, as described in [SECURITY.md](SECURITY.md).

## Supporting this fork

This is a single-maintainer project, maintained alongside other work. Since March 2026 it
has grown to more than 1,200 commits of its own on top of Wine 11.0, each change documented
with its reason and measurements in [PATCHES.md](PATCHES.md), and the whole stack is rebased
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
- `--enable-archs` packaging form for Bottles: @jibeape

## License

GNU LGPL, the same as Wine. See [LICENSE](LICENSE).
