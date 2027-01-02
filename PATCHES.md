# Wine D2D1 / DComp Patches

This fork contains patches for Wine's Direct2D (d2d1), DirectComposition (dcomp),
DirectWrite (dwrite), and related subsystems. The patches fix rendering and
performance issues that prevented modern JUCE 8, VSTGUI and SynthEdit/GMPI based
Windows applications from running correctly under Wine — particularly audio
plugins (Serum2, Korg Trinity, Korg Prophecy, Pianoteq 9, VProm3) in DAWs like
Reaper.

These newer plugin frameworks rely on DirectComposition for window management
and D2D1 for GPU-accelerated 2D rendering — APIs that were largely unimplemented
in Wine. With these patches, plugins using DComp + D2D1 now render correctly
and run stable in production use.

**Base**: Wine 12.0-rc3 devel (`wine-12.0-rc3` tag) — this branch.

## Contents

- [Branches](#branches)
- [Building](#building)
- [Note: JUCE 8.0.13+ and the hidden `wine_get_version` export](#note-juce-8013-and-the-hidden-wine_get_version-export)
- [Font Setup](#font-setup)
- [Steinberg installers: PowerShell hosting in Wine-Mono](#steinberg-installers-powershell-hosting-in-wine-mono)
- [Related](#related)
- [License](#license)
- [Tested Applications](#tested-applications)
- [Full Stack (Branch: `d2d1-dcomp-11.0`)](#full-stack-branch-d2d1-dcomp-110)
  - [D2D1 and DirectWrite](documentation/patches/01-d2d1-dwrite.md)
  - [DirectComposition, DXGI, Direct3D 11 and WineD3D](documentation/patches/02-composition-present.md)
  - [Windows, surfaces and input (winex11, win32u, wineserver)](documentation/patches/03-windowing-input.md)
  - [Runtime and system libraries (ntdll, sockets, C runtime, COM, crypto)](documentation/patches/04-runtime-system.md)
  - [Video and Media Foundation](documentation/patches/05-media.md)
  - [WinRT classes and prefix defaults (wine.inf)](documentation/patches/06-winrt-and-prefix-defaults.md)

## Branches

| Branch | Description |
|--------|-------------|
| `d2d1-dcomp-11.0` | **Recommended for stable users.** Full stack on Wine 11.0 stable: D2D1 + DComp + DWrite + WineD3D performance + winex11. Actively maintained. |
| `d2d1-dcomp-<version>` (newest devel) | **Recommended for devel / rolling-release users** (e.g. `wine-tkg-dev`). The same full stack as `d2d1-dcomp-11.0`, rebased onto the latest WineHQ devel tag or release candidate and rolled forward with each new one. The branch is named after its base tag: `wine-11.23` gives `d2d1-dcomp-11.23`, `wine-12.0-rc1` gives `d2d1-dcomp-12.0-rc1`. **Use the branch of the newest tag**: it is always the current rolling base; older ones are previous snapshots, superseded. Plugin-tested by the maintainer before each push. |
| `d2d1-v6` | **Deprecated** (last update 2026-02-14). The original upstream-targeted D2D1-only series; 15 patches against vanilla Wine 11.0 (`git format-patch wine-11.0..d2d1-v6`), superseded by the D2D1 work in `d2d1-dcomp-11.0`. Kept for reference; no successor series is planned. |

## Building

```bash
git clone https://github.com/giang17/wine.git
cd wine
git checkout d2d1-dcomp-11.0
./configure --prefix=/opt/wine-d2d1 --enable-archs=i386,x86_64
make -j$(nproc)
sudo make install
```

**Build both architectures.** `--enable-archs=i386,x86_64` builds the 64-bit and the
32-bit PE side (new WoW64, the Unix side stays 64-bit) and needs the `i686-w64-mingw32`
cross compiler next to the x86_64 one. It is what this branch is built and tested with,
and it matters for plug-ins: 32-bit hosts and plug-ins load `d2d1`, `dcomp` and `dxgi`
directly, and a 32-bit half left over from an older build keeps running old code without
anything failing. `--enable-win64` still works and gives a 64-bit-only build. Use a
separate `--prefix` to avoid overwriting your distro's Wine installation. (Thanks to
@jibeape for working out the `--enable-archs` form for Bottles.)

**`wine.inf` is part of the install.** `make install` also puts `loader/wine.inf` into
`<prefix>/share/wine/`; it carries this branch's registry defaults — the `HideWineVersion`
entries for the plug-in hosts, see the JUCE note below. New prefixes get them at creation,
existing ones at their next start. If you update an installation by copying DLLs rather
than running `make install`, copy `loader/wine.inf` as well: nothing fails when it is
missing, the plug-in hosts simply keep rendering with GDI.

**Visual style.** Upstream `wine.inf` activates the Light theme in a new prefix. This
branch sets `ThemeActive` to `0` instead; the `DllName`, `ColorName` and `SizeName` entries
stay, so winecfg still offers the theme under Desktop Integration. Existing prefixes are not
changed, the entries carry the no-clobber flag. The reason, seen in Reaper 7.80: with the Light
theme active, Win32 dialogs lose their 3D edges, and the first activation replaces the system
colours with the theme's (white windows, menus and tree controls, button face 245 245 245);
setting the classic colours again while the theme is active did not bring the grey dialog
background back. The *WinRT theme* selector next to it only writes `Themes\Personalize\AppsUseLightTheme`,
which `windows.ui` UISettings and uxtheme's `ShouldAppsUseDarkMode()` report to applications
that ask; the Win32 drawing reads neither, so light and dark look the same.

When switching the theme on in winecfg, two things follow. The first activation also writes
the theme's `[SysMetrics]` fonts (Tahoma 8 and 10pt) into `WindowMetrics`, so run
`wine-font-setup.sh` again afterwards to get Segoe UI 9pt back. And Ableton Live 12's dark
menu bar is only drawn with an active theme, as on Windows. Switch the theme off in winecfg,
not by deleting the registry value: only uxtheme restores the system colours and fonts it
saved when the theme was first activated.

**ntsync** (recommended, upstream Wine feature): with a kernel that provides the
`ntsync` driver (`/dev/ntsync`), make sure `/usr/include/linux/ntsync.h` exists before
running `./configure`; check with `grep HAVE_LINUX_NTSYNC_H include/config.h` afterwards.
NT synchronisation then runs in the kernel instead of through the wineserver, and the
audio thread keeps up at 64 samples / 48 kHz without xruns (measured here with Serum 2 and
FL Studio).

**GNU ld 2.47 and `--rosegment`** (the linker default on Fedora 45 and later): on x86_64,
when the compiler cannot link `-static-pie`, `configure` falls back to linking the preloader
at a fixed address with `-Wl,-Ttext=0x7d7d00000000`. With `--rosegment` that linker puts the
read-only data in front of the code at its default base address, out of reach of the code's
PC-relative references, and the link fails with `relocation truncated to fit: R_X86_64_PC32
against '.rodata'` (WineHQ bug 60552, binutils bug 34714). On i386 (`-Ttext=0x7d400000`)
the link succeeds, but `.rodata` then lies at 0x08048000, inside the low memory area the
preloader reserves, and the preloader crashes right after reserving it. `configure` adds
`-Wl,--no-rosegment` to these fixed-address links when the linker is GNU ld and accepts the
option, so no change to `loader/Makefile.in` is needed. Measured with GNU ld 2.47 built with
`--enable-rosegment`: the x86_64 fallback build fails without the option, and with it `cmd`
and the six system processes of a prefix run through the preloader; the i386 preloader
crashes without it and gets past the reservation with it; with the option both come out
byte-identical to a GNU ld 2.46 link. A `-static-pie` link, the usual case and the one this
branch is built with, is not affected: it links and runs with GNU ld 2.47 as well.

<a name="dxvk"></a>
**DXVK**: not a hard conflict, but the two do not combine inside one application — in a
prefix DXVK replaces `dxgi.dll` and `d3d11.dll`, while this branch's composition-swapchain
and DComp popup handling live in `dxgi` (the GL present in `wined3d`). The simplest setup
is to leave DXVK out of the prefix; the package alone changes nothing, it takes effect
once `setup_dxvk.sh` has run there. If it is needed for something else on the same
machine, select per application rather than per prefix — and for a 32-bit D3D11
application that per-application route can be the cheaper one by a wide margin: vatSys
(PE32, SharpDX Direct2D on D3D11) took 24 % of a core with DXVK 3.1.1 against 113 % with
wined3d on an RTX 2000 Ada, where wined3d's command stream thread stays near one core even
after the wow64 mapping fix (`opengl32 (WoW64)` in
[DirectComposition, DXGI, Direct3D 11 and WineD3D](documentation/patches/02-composition-present.md)),
while the map rendered identically and nothing in that application needs this branch's
`dxgi` or `wined3d` presentation path. The switch is
`WINEDLLOVERRIDES="d3d11,dxgi,d3d10core=n"` (the prefix copies, DXVK) against `=b` (the
builtins of this branch); a setup that survives desktop-icon launches and keeps `system32`
untouched puts DXVK's three DLLs next to the host's executable (Wine looks there first
for native DLLs), sets the same three overrides under
`HKCU\Software\Wine\AppDefaults\<host>.exe\DllOverrides`, and points
`DXVK_CONFIG_FILE` in `HKCU\Environment` at a `dxvk.conf` — DXVK reads that file from the
working directory otherwise, and hosts like REAPER change theirs before the first D3D
call. Moving the trio together is the predictable choice, since a partial override runs
one implementation's D3D11 against the other's DXGI; a single override has worked here
(EZ Keys 2 with `d3d10core=n`), but that combination is not something this branch tests.
Korg's modwave native and opsix native, listed here before with `d3d11=n`, need no DXVK:
opsix native 1.3.0 presents through `wglSwapBuffers` (JUCE's OpenGL context) and modwave
native 1.4.2 loads neither `d2d1` nor `d3d11`, as standalones and as VST3 in REAPER, with
the builtins of this branch. Two things not to read as "DXVK is not
active": DXVK's HUD appears only in an image DXVK presents itself, and none of the
plug-ins measured here let it — EZ Keys 2 draws through a Direct2D DC render target and a
GDI blit, Serum 2 through a DComp surface and this branch's blit, JUCE 8 plug-ins through
a composition swapchain that `dcomp` reads back — so a missing HUD says nothing, while
`WINEDEBUG=+loaddll` (the DLL next to the host as `native`) and `DXVK_LOG_LEVEL=info` do.

**DXVK and DComp plug-ins**: `DxgiFactory::CreateSwapChainForComposition` returns
`E_NOTIMPL` unless `dxgi.enableDummyCompositionSwapchain` is set, and DXVK's own
`dxvk.conf` still calls that option *not a valid implementation of DirectComposition
swapchains*. The code has moved past its own description — since the fix for DXVK issue
5053 the present path also runs for a swap chain with no window at all, which is the
composition case. What is missing on that route is the other half: something has to
composite the result, and upstream Wine's `dcomp` does not. This branch's `dcomp` does: a
swapchain that publishes no composition window of this `dxgi` is read back through public
D3D11 (one of its buffers into a staging texture, fetched per readback and never held) and composited
like a composition texture, with `WM_PAINT` passed on to the application, which draws into
its swapchain from there. Measured with the option set: a reproducer shows the swapchain
colour over the whole client area where it showed the window's own before, and a JUCE 8
test window comes out pixel-identical to the builtin run. Plug-ins that draw into a DComp
surface instead of a swapchain (Serum 2) do not need the option: their Direct2D runs on
DXVK's D3D11 and the surface reaches the window through this branch's blit as before —
measured complete and stable. What decides whether a swapchain plug-in is usable is DXVK
itself: two things in DXVK 3.1.1 get in the way, both found with an app-free reproducer
and both fixed in DXVK master the same day (issue 5919). The first `Present1` with dirty
rects after a single full `Present` composed over black — a deferred-clear regression for
shared images, `8438318`. And the back buffers stayed incomplete across `Present1` with
dirty rects, which is how JUCE 8 paints, so a readback alternated between two partial
frames (KORG Trinity flickered at 60 Hz) — `ba62c42` writes the composed frame back into
a back buffer. With a DXVK build from master at or past `ba62c42`, Trinity through this
branch's readback is stable; with 3.1.1 the per-application switch above remains the answer
for JUCE plug-ins. The readback path costs nothing while no foreign swapchain is set as
content.

One difference to Windows is left in DXVK 3.2.1: Windows has the frame in the last buffer
after every present, DXVK only after a whole one; after a `Present1()` with dirty rects it is
one buffer earlier. With such a DXVK `dcomp` reads buffer 0, which is right after partial
presents with two buffers and one frame behind after whole ones: in SWAM Percussion Designer
a menu appears only when the pointer moves. A one-line change for DXVK is proposed in DXVK
issue 6133. `dcomp` measures which of the two it has in front of it and reads the last buffer
of a DXVK with that change; the numbers are in the entry on issue 845 in
[02-composition-present.md](documentation/patches/02-composition-present.md).

**GL present for top-level windows** (default ON): D3D11 swapchains on top-level windows
present through the driver's SwapBuffers (EGL by default in Wine 11) directly from the GPU
instead of the GDI readback path — this removes a large per-frame GPU→CPU copy (order of
650 MB/s display-server traffic during continuous UI activity in Ableton Live) and fixes
main-window flicker when an app hosts WebView2 content (Ableton Live's Learn View).
`WS_CHILD` and `WS_POPUP` windows keep the GDI path, unless their flip-model or sequential
swapchain has a back buffer the GDI path cannot hand to a DC (any format other than the BGR
ones, e.g. `R8G8B8A8_UNORM`): those present through GL as well, because the GDI path drew
nothing for them — VirtualDJ 2026 showed only black windows. Adopted from shibco/ableton-linux
patch 0055 (diagnosis: ClickSentinel). If you see misplaced frames, set
`WINE_DISABLE_GL_PRESENT=1` to restore the GDI path for every window.

**One wined3d per process in dxgi**: every `CreateDXGIFactory*()` call created a new wined3d
object, and with it a full adapter initialisation — a window, a GL context, the extension
strings, the card guess. Measured with VirtualDJ 2026, which creates a factory before every
frame: 36 ms per call on llvmpipe, 60–480 ms on an NVIDIA card, and a render loop throttled
to 20 frames per second by it. The factories now share the first wined3d of the process
(0.03 ms per call); on Windows and under DXVK the call is trivial.

**Serum2 settings** (recommended — DComp gives the best performance):
- `"Disable DirectComposition": false`
- `"Disable Partial Redraw": false`

The GDI fallback (`"Disable DirectComposition": true`) is supported as well: the plugin's
HWND is marked so `needs_offscreen_rendering()` returns FALSE and its X11 child is attached
directly to the host's toplevel, instead of an offscreen-redirected child that wined3d's
GDI present never composited.

**SynthEdit / GMPI plugins**: plugins built with SynthEdit — recognisable by the `.sem`
modules inside the bundle — render through GMPI's DirectX backend, which maps straight
onto the modern, colour-space aware D2D1 interfaces (`ID2D1GradientStopCollection1`, the
Color Management effect, sRGB bitmaps). Without those patches such a plugin crashes on
load or draws its GUI far too dark. No configuration is required. VProm3 is the plugin
these were developed against, but they are not specific to it.

## Note: JUCE 8.0.13+ and the hidden `wine_get_version` export

Since JUCE 8.0.13 (upstream commit `5179690ff7`, "Restore Wine functionality") every JUCE
plugin falls back to the GDI renderer as soon as it detects Wine. On stock Wine the Direct2D
renderer cannot present: `CreateSwapChainForComposition()` and `DCompositionCreateDevice()`
return `E_NOTIMPL` there (11.0 and 12.0-rc3). This branch implements both. Measured with one
plugin: 23 d2d1 calls with the fallback, 2.6 million without it. Some plug-ins lose their
bitmaps under the fallback: in EPROM, Evoke and Current, artwork and icons vanished while text
and vector shapes survived. Others do not: Korg Trinity's start screen was complete, and so was
a fifteen-panel test of JUCE's own drawing. The cause of the difference is not known.

This branch therefore hides `wine_get_version` from `GetProcAddress`. Doing so restored
the complete UI of a WebView2-based JUCE plugin whose artwork, icons and content had been
missing, and removed flicker that had been chased for weeks in the wrong place.

A blank white Evoke window under yabridge has another cause: yabridge started an unpatched Wine
instead of this build, see
[Windows plugins in Linux DAWs](README.md#windows-plugins-in-linux-daws-yabridge). Without the
`HideWineVersion` entry the window is dark, with parts missing.

The switch is a per-process registry value. `wine.inf` (section `[JuceHosts]`) sets it for
the plug-in hosts listed below (not every version and edition was tested; Studio One and
Bitwig were added by name only), so a prefix created or updated with this branch has it
without further setup:

```
reaper.exe · FL64.exe · Studio Pro.exe · Studio One.exe · Ableton Live 12 {Intro,Lite,Standard,Suite,Trial}.exe
yabridge-host.exe · yabridge-host-32.exe
BitwigAudioEngine-X64-{AVX2,SSE41}.exe · BitwigPluginHost-{X64-AVX2,X64-SSE41,X86-SSE41}.exe
Cubase{12,13,14,15}.exe
ProTools.exe
```

The entries use the INF "do not overwrite" flag, so a value you set yourself — including
`"N"` to turn the switch off for one of these hosts — survives every prefix update.
Existing prefixes pick the defaults up on their next start after the branch is installed
(the usual `wineboot` update). For any other host, or for a single run:

```bash
# single run
WINE_HIDE_WINE_VERSION=1 wine your-host.exe
```

```
# per application
HKCU\Software\Wine\AppDefaults\your-host.exe\HideWineVersion = "Y"
# globally, if you know what runs in this prefix (not recommended, see below)
HKCU\Software\Wine\HideWineVersion = "Y"
```

The per-application value wins over the global one, so `"N"` can carve out an exception
where the global switch is on. **It keys on the process name, not on the plug-in**: a
plug-in that renders correctly in one host and loses its artwork in another has simply
landed in a host without the value. Bridged hosting runs the plug-in in a different
process, which needs its own entry: yabridge's hosts are in the list (checked with JUCE
8.0.13 plug-ins in a Linux DAW), FL Studio's `ilbridge.exe` is not. The Bitwig entries
name the processes Bitwig runs plug-ins in; they were added by name and have not been
exercised here yet.

**Why not system-wide:** the switch applies to the whole process, so anything else probing
for Wine stops finding it — and some software depends on the answer. Ableton Live's
embedded Splice view stopped loading with the global switch, which also hides Wine from the
`msedgewebview2.exe` child processes Splice renders in — with the per-host entry that
`wine.inf` now sets, Live runs and Splice loads. Standalone JUCE applications are
deliberately not in the list; add them per application.

The switch has not affected PACE/iLok copy protection in the cases checked here. Pro
Tools 2026.11, itself PACE-protected, does not ask `GetProcAddress()` for
`wine_get_version` before its first AAX plug-in loads, and it passes its license check
with the switch on; EPROM - Memory Rites (AAX, JUCE 8.0.13) then shows its artwork instead
of a black background. UVI Workstation as a standalone application does ask for the export
and starts the same with and without the switch, with the same window and messages and
without Error 2000 (Pro Tools and both UVI runs started from a cold prefix).
PACE-protected plug-ins inside a host were not affected either (checked with UVI
Workstation as a plug-in under yabridge). An earlier version of this note said that
PACE-protected standalone applications fail with *"Error 2000: An iLok background component
required to validate the license for this product is not running"* when the switch is on;
that does not reproduce. Error 2000 does occur when a PACE program is the first program
started in a prefix while the iLok service is still initialising, which the `services`
entry in [Runtime and system libraries](documentation/patches/04-runtime-system.md) fixes.

[juce-framework/JUCE#1701](https://github.com/juce-framework/JUCE/pull/1701) (open) proposes
an opt-in inside JUCE. It would only reach plug-ins built with a JUCE version that contains
it; plug-ins already released still need this switch, and so does Serum 2, which is not a
JUCE plug-in but looks up `wine_get_version` itself.

## Font Setup

The DWrite patches fix font rendering in VSTGUI-based plugins, but some applications
also require system fonts to be configured correctly (Unicode symbols, GDI menus).

**[scripts/wine-font-setup.sh](scripts/wine-font-setup.sh)** does the
host part for you:

```bash
scripts/wine-font-setup.sh --prefix ~/.wine
scripts/wine-font-setup.sh --prefix ~/.wine --check   # report only
```

Release builds newer than `build-11.0-1693-g68fff8c164` have it as `bin/wine-font-setup.sh`; there it
uses the Wine next to it instead of the one in `PATH`, and asks before it runs in a prefix that
another Wine used last.

It locates the fonts through fontconfig (so distribution paths do not matter),
copies them into the prefix, registers the copies under the Fonts key, writes the
`FontLink` fallback chain and switches on this branch's text rendering. It is
idempotent, and `--check` shows whether everything is still in place — worth running
after a prefix update. Wine rewrites the FontLink chain with its own defaults whenever
its stored codepage record does not match the running process, and one process
started under `LC_ALL=C` already triggers that; since 2026-09-02 this branch therefore
carries the two fallback entries in win32u's own defaults, so the rewrite no longer
loses them. The fonts themselves still have to be in the prefix, which is this
script's job.

Four of those steps matter more than they look:

- **MS Core Fonts** are not cosmetic. Some plugins check for font *files* during DLL
  initialisation — FL Studio's "Fruity Delay 3" looks for `C:\windows\Fonts\Arialbd.ttf`
  and Verdana — and crash with an access violation and no usable error message when
  they are missing.
- **Consolas** is not part of the MS Core Fonts, and iZotope Neutron 3 and Neutron 4.3.0 crash
  while opening their window when the prefix has none (giang17/wine issue 51, WineHQ bug 50847).
  The script puts DejaVu Sans Mono in its place unless a Consolas is registered;
  `winetricks consolas` installs the genuine font, before or after.
- **FontLink** is what makes symbol glyphs resolve; without it Serum 2's star
  ratings render as tofu boxes.
- **The text rendering switches live in the prefix, not in the build.** Enhanced
  contrast, linear blending and outline rasterisation are all read from the
  registry once at startup, and each falls back to stock behaviour when its value
  is absent. A prefix that never saw this script therefore renders text the way
  stock Wine does, however carefully the branch was built — and nothing in the
  log says so. If text looks unchanged after installing this branch, check here
  before suspecting the build:

  ```bash
  scripts/wine-font-setup.sh --prefix ~/.wine --check
  ```

  The values themselves are `text_enhanced_contrast`, `text_linear_blend`,
  `text_grayscale_blend` and `text_cleartype_blend` under `HKCU\Software\Wine\Direct2D`, and
  `outline_in_natural_modes` under `HKCU\Software\Wine\DirectWrite`. Enhanced
  contrast is also in winecfg's
  graphics tab (*Off* / *Medium (50)* / *Strong (70)*). winecfg stores *Off* as
  the absence of the value, so the script writes a contrast only on its first run
  (when no switch is set yet) or when `--contrast N` is given; a choice made
  there, *Off* included, survives a re-run, and `--check` does not count a
  missing contrast as a gap.

See **[documentation/wine-font-setup-guide.md](documentation/wine-font-setup-guide.md)**
for the full guide, including working around the missing `BitPDisp-10` tooltip font in
Serum 2, which the script deliberately leaves out.

Not every application needs any of this. Some ship their typefaces as binary
resources and load them with `AddFontMemResourceEx` into a private DirectWrite
collection, never touching the prefix' font directory for their own UI — Fender
Studio Pro 8 loads 25 faces that way, from its "Nimbus Sans Novus" interface
family to the notation fonts. Running the setup script changes nothing for those,
and text that looks wrong in such an application is not a missing system font.
The guide's *Which font is the application actually using?* section tells the two
cases apart from a single `WINEDEBUG=+font,+dwrite` log.

Since 2026-09-17 the branch also keeps such embedded fonts. A font that an
application registers with `AddFontMemResourceEx` is visible to GDI in that process
only; DirectWrite builds its system collection from the registry font list and
never sees it, so an application that embeds its GUI font and then asks DirectWrite
for it *by family name* gets whatever DirectWrite falls back to — JUCE 5 to 7 take
family 0 of the collection, which under Wine is the first installed font in
alphabetical order (the Kurzweil KM88 Editor rendered its whole interface in
Dorico's serif *Academico* that way). `win32u` therefore writes each memory font
to `C:\windows\fonts\wine-embedded\<hash>.<otf|ttf>` and registers it in the
`Fonts` key the way an installer would, and `dwrite` rebuilds a cached system
collection when that key changes. The first start of such an application still
shows the fallback (it asks for the font before it registers it); every later
start finds it. Font collections, bitmap fonts, PDF-style subset fonts and fonts
whose OS/2 `fsType` forbids embedding altogether are left alone;
`HKCU\Software\Wine\Fonts` → `PersistMemoryFonts` = `"0"` switches the feature
off, `"installable"` limits it to fonts whose `fsType` allows installable
embedding. `HKCU\Software\Wine\Fonts\Embedded Fonts` lists what has been kept.

The other half of that fallback are families that every Windows ships and no Wine
prefix has: KORG Legacy Cell asks DirectWrite for *Meiryo UI* for its menus and
dialogs and ended up in the same serif. DirectWrite on Windows knows no
substitution, but since 2026-09-17 this branch's `dwrite` resolves a family that
`FindFamilyName` cannot find through the GDI `FontSubstitutes` key (up to three
steps; if the chain ends at a missing family too, the system message font stands
in), and `wine.inf` and the setup script point *Meiryo UI*, *Meiryo*, *Yu Gothic
UI*, *Microsoft YaHei UI*, *Microsoft JhengHei UI* and *Malgun Gothic* at Segoe UI.
Families without an entry still report "not found", so applications that probe
for a font before bundling their own keep working. `--check` reports the entries.

### Subpixel (ClearType-style) text

The subpixel text patches are inert until the prefix says it wants them. A fresh
prefix carries no `FontSmoothingType`, and its absence means "follow the host", so
these three values are what turns the feature on:

```bash
wine reg add 'HKCU\Control Panel\Desktop' /v FontSmoothing            /t REG_SZ    /d 2 /f
wine reg add 'HKCU\Control Panel\Desktop' /v FontSmoothingType        /t REG_DWORD /d 2 /f
wine reg add 'HKCU\Control Panel\Desktop' /v FontSmoothingOrientation /t REG_DWORD /d 1 /f
```

`FontSmoothingType` is the switch: 2 is ClearType, 1 is greyscale. Orientation is
1 for an RGB panel and 0 for BGR — a BGR panel driven as RGB fringes the wrong way.
Match it to the host (`XftSubPixel` in `kdeglobals`, or
`gsettings get org.gnome.desktop.interface font-rgba-order`).

What to expect: DirectWrite text is rendered with three coverage samples per pixel
and reaches the screen that way. Measured on Fender Studio Pro 8, counting pixels
whose channels differ by more than 15 of 255 — that is, pixels carrying a visible
colour fringe: 0.00 % without the patches, 29.05 % (body text) and 8.47 % (file
list) with them; in a test program the GRAYSCALE and ALIASED lines stay at exactly
0.00 %, which is what makes the measurement trustworthy. FL Studio's Sounds tab is
a good place to see the difference by eye.

A font's embedded bitmap strikes used to defeat this: where a face carries one,
FreeType returns the strike, which has a single coverage sample per pixel. Wine's
bundled Tahoma carries strikes for 8 to 16 ppem and `MS Shell Dlg` resolves to Tahoma,
so the default interface font lost its subpixel resolution across the whole size range
interface text uses. DWrite now asks for the outline when the caller wants a ClearType
texture; a face with no outline for a glyph keeps its strike.

### Greyscale text and embedded strikes

Greyscale text still takes the strike, and Tahoma does not carry one for *every* size
in its range, so at 96 dpi the character of the text flips between neighbouring sizes —
12, 15 and 16 px come out as hard 1-bpp bitmaps while 14 px and everything from 17 px
up is antialiased. Windows selects by **rendering mode** instead: the GDI-compatible
modes take the strike, the NATURAL modes take the outline — and applications measured
here request NATURAL exclusively (Fender Studio Pro 8 in 1625 of 1625 glyph-run
analyses).

```bash
wine reg add 'HKCU\Software\Wine\DirectWrite' /v outline_in_natural_modes /t REG_DWORD /d 1 /f
wineserver -k
```

With the key set, greyscale follows the same rule as Windows and the size-to-size
inconsistency disappears; unset, rendering is unchanged. It is opt-in because the
strike is hand-tuned and crisp: switching to the outline makes small greyscale text
softer, which is a matter of taste. With `FontSmoothingType=2` it barely matters,
since almost everything then goes through the ClearType path anyway.

### Linear-space text blending

Coverage is a geometric area, so a correct composite linearises source and
destination, mixes there, and encodes the result back. Direct2D's text path mixes
in the target's *encoded* space instead, which makes the same text carry a
different amount of ink depending on its polarity — light text on dark comes out
thinner than dark text on light, from the arithmetic alone.

```bash
wine reg add 'HKCU\Software\Wine\Direct2D' /v text_linear_blend /t REG_DWORD /d 1 /f
wineserver -k
```

Measured against identical text drawn in both polarities, the polarity bias goes
from up to -0.57 (half coverage) to 8-bit quantisation noise. On a dark audio
interface black-on-white becomes more restrained, white-on-black slightly heavier —
the expected direction. **It costs about 500 µs per `DrawText`** (+12 to +13 % of
the call), which is why it is off by default; with the key unset rendering is
bit-identical. Two things worth knowing: it deliberately departs from Direct2D on a
plain UNORM target, where Windows blends in encoded values; and the cheaper route —
an `_SRGB` render target view — does not work for every swapchain in Wine, because
wined3d ignores the sRGB cast on a `SEQUENTIAL` one with several back buffers, so the
blend is finished in the shader instead. `text_cleartype_blend` (see *Enhanced contrast*) reproduces what
Windows does instead and takes precedence for text in a solid colour; the linear blend
then only reaches gradient and bitmap brushes.

### Enhanced contrast — worth setting on a dark interface

DirectWrite reports an *enhanced contrast* value alongside gamma and ClearType
level; Wine hardcodes it to zero, so nothing is applied. This branch honours it and
lets the prefix override it — in winecfg (*Graphics* tab, *Direct2D text*, three named
settings) or by hand:

```bash
wine reg add 'HKCU\Software\Wine\Direct2D' /v text_enhanced_contrast /t REG_DWORD /d 70 /f
wineserver -k    # the value is read when d2d1 loads, so restart the application
```

The value is in hundredths; deleting it restores the default. On its own it raises
partial coverage while leaving fully covered and empty samples alone, so at 0 — the
default — rendering is bit-identical to not having the feature at all. `AppDefaults`
works as for the other keys, so it can be set for a single application. With
`text_cleartype_blend` (below) the value feeds DirectWrite's own curve instead, where
it only reaches dark text.

| value | when |
|---|---|
| `0` | default. Clean as it stands; leave it unless you have a reason |
| `50` | what Windows runs. A safe middle if you want a little more weight |
| `70` | dark interfaces with dense body text — light text on dark looks thinner than it geometrically is, and this puts the weight back |

On a **light** background the effect works against you — there the same setting makes
text look heavy. Watch small sizes if you go high: at 11px a strong setting can start
closing the counters in `e`, `a` and `g`.

All of the above reaches ClearType text only. Direct2D draws ClearType on opaque
targets alone, so text on a target with an alpha channel is greyscale, and that covers
whole interfaces: Cubase 15's Hub draws everything into premultiplied DirectComposition
surfaces, and its light-on-dark sidebar looked thin however the ClearType settings
were tuned. Wine handed greyscale coverage through unchanged; DirectWrite does not. It
applies its greyscale enhanced contrast only to dark text (scaled down to nothing as the
text colour gets light) and then corrects the coverage for the gamma of a blend in
encoded space, which gives light text weight and takes most of the contrast back from
dark text. The branch does the same when asked to; `scripts/wine-font-setup.sh` sets it
with the other text switches:

```bash
wine reg add 'HKCU\Software\Wine\Direct2D' /v text_grayscale_blend /t REG_DWORD /d 1 /f
# or for one application only:
wine reg add 'HKCU\Software\Wine\AppDefaults\Cubase15.exe\Direct2D' /v text_grayscale_blend /t REG_DWORD /d 1 /f
```

Gamma and greyscale contrast come from the DirectWrite rendering parameters, as on
Windows; text in a gradient or bitmap brush keeps the plain coverage. Measured against
Windows 10 with Segoe UI at 12 px on a premultiplied target, as extra ink over the bare
coverage: light-on-dark text +12.8 % on Windows and +13.5 % here, dark-on-light +2.7 %
and +3.9 %, black on white -2.7 % and -2.3 % — with Windows' parameters (gamma 1.8). Wine's
dwrite reports gamma 2.0, which makes light text about three points heavier than that.
Bold and larger text stay a few points above Windows, from FreeType's coverage rather
than the blend. With the value unset, greyscale text is bit-identical. An earlier
`text_grayscale_enhanced_contrast` applied the ClearType curve above to every greyscale
pixel regardless of colour; it made dark text on light backgrounds blotchy and was
replaced by this.

ClearType text gets the same treatment on request. DirectWrite scales the enhanced
contrast for the text colour as above, applies it per subpixel channel, corrects each
channel for the gamma of an encoded-space blend with that channel of the text colour as
its intensity, and blends in encoded space. The branch's own curve ignored the colour,
and `text_linear_blend` on top of it corrected the gamma a second time: with Windows'
parameters black on white lost 22 % of its ink against 10 % on Windows, and without
the contrast 35 %.

```bash
wine reg add 'HKCU\Software\Wine\Direct2D' /v text_cleartype_blend /t REG_DWORD /d 1 /f
wine reg add 'HKCU\Software\Wine\Direct2D' /v text_enhanced_contrast /t REG_DWORD /d 50 /f
```

The contrast belongs with it: Wine's dwrite reports 0 where Windows reports 0.5, and
at 0 the blend takes 23 % of the ink from black text on white (Windows: 10 %). With
both set, Segoe UI at 12 px on an opaque target measures against Windows 10 as
light-on-dark +17.0 % here and +11.5 % there, black on white -11.5 % and -9.7 %; the
light-on-dark rest comes from FreeType spreading subpixel coverage over more partial
pixels than Windows' rasteriser, not from the blend. For a run in a solid colour this
takes precedence over `text_linear_blend`; gradient and bitmap brushes keep the
previous path. Unset, ClearType text is bit-identical.

Unrelated to the above, FL Studio 2026's piano roll needs one more font file to show the
flat sign (♭) in its chord names instead of a box. FL draws that text with its own font
code, not through DirectWrite or GDI, and opens the font files by name in
`C:\windows\Fonts`: `segoeui.ttf`, and for a glyph that file lacks a list of further
files, of which `malgun.ttf` is the first with a flat sign on Windows 10. Wine's font
substitution and fallback are not on that path, and a Wine prefix has none of those files
(measured with FL Studio 26.1.7, issue 618). `scripts/wine-font-setup.sh --segoe-from DIR`
copies `malgun.ttf` along with Segoe UI from a Windows font directory. Without Microsoft
fonts, [giang17/flstudio-wine-font-fix](https://github.com/giang17/flstudio-wine-font-fix)
puts DejaVu Sans, which has ♭ and ♯, in place of `segoeui.ttf`. (FL Studio 2025 still
looked glyphs up through DirectWrite's `GetGlyphIndices` on a Segoe UI face, which returns
no glyph for a character the font lacks.)

While Segoe UI is missing, `scripts/wine-font-setup.sh` points the family at Wine's Tahoma in the
`FontSubstitutes` key. TX16Wx asks DirectWrite for Segoe UI by name and throws on a miss, which left
its editor empty (report by manub5, who found the entry, giang17/wine issue 53). `--check` reports it.
A run with the genuine family in the prefix removes the entry: the font enumeration of GDI follows it
first, and the system UI font would stay at Tahoma.

## Steinberg installers: PowerShell hosting in Wine-Mono

The complete setup in a new prefix, this step included, is in
[documentation/steinberg-setup-guide.md](documentation/steinberg-setup-guide.md).

Steinberg's `Setup.exe` (the bootstrapper behind every Download Assistant package) runs
the `preinstall.ps1` scripts from `setup.xml` by hosting PowerShell in-process through
`System.Management.Automation`, an assembly Wine-Mono does not ship. The load fails,
Setup.exe swallows the exception, logs "Finished Installation" and exits with 0 —
without installing a single MSI. Nothing in the setup log says so. The Script SIP from
this branch (`pwrshsip`/`wintrust`) gets such scripts past the "not trusted" check;
this is the step after it.

**[scripts/mono-sma-shim](scripts/mono-sma-shim/README.md)** is a
`System.Management.Automation.dll` with the identity Setup.exe asks for (version
3.0.0.0, delay-signed with Microsoft's public key; Mono does not verify strong-name
signatures) that implements the hosting API the installer uses and runs the script
with a small interpreter for the PowerShell subset those preruns are written in.
Constructs outside that subset raise an error, so a script the shim cannot run is
reported as failed rather than as done. It is a prefix-side component, not part of
the Wine build: Wine-Mono ships the C# compiler it needs, and it goes into the
prefix' Wine-Mono GAC.

```bash
scripts/mono-sma-shim/build.sh
scripts/mono-sma-shim/install.sh --prefix ~/.wine          # then a probe through the GAC
scripts/mono-sma-shim/install.sh --prefix ~/.wine --status # after a Wine-Mono update
```

A `wineboot -u` with a newer Wine replaces Wine-Mono and the shim with it; `--status`
reports that (exit 3). Verified with MediaBay 1.3.100: removed with `msiexec /x`, then
installed again through `Setup.exe --silent`, the setup log showing the prerun's
`Write-Host` output and `preinstall.ps1 executed successfully`.

## Related

- Discussion: [yabridge#413](https://github.com/robbert-vdh/yabridge/issues/413)
- Upstream: [wine-mirror/wine](https://github.com/wine-mirror/wine)
- Subpixel text: [shibco/ableton-linux](https://github.com/shibco/ableton-linux),
  pull request 155 by Cade (@shibco), who wrote the nine patches and wants to take
  them to WineHQ. Reviewed there by @ClickSentinel, whose measurements are worth
  reading before touching this code

## License

Same as Wine -- GNU LGPL. See [LICENSE](LICENSE) for details.

## Tested Applications

| Application | Framework | Status |
|-------------|-----------|--------|
| Serum2 (VST3 in Reaper) | VSTGUI + DComp | Fully functional, all waveform views + envelopes + presets; dragging the envelope, LFO and macro handles shows the drag bitmap with per-pixel alpha and no flicker |
| VProm3 (VST3 in Reaper) | SynthEdit/GMPI + D2D1 | Fully functional, correct colours (needs the Color Management effect patches) |
| Korg Trinity (VST3 in Reaper) | JUCE 8.0.13 + DComp | Fully functional on the DComp path — with the `HideWineVersion` entry, which `wine.inf` sets for Reaper; the standalone needs its own entry. With unmodified Wine 11.0 the VST3 (1.1.4) draws its start screen but does not react to clicks, and the standalone opens no window (1.1.3 and 1.1.4, audio driver disabled for the test) |
| Korg Prophecy (VST3 in Reaper) | JUCE 8.0.12 + DComp | Fully functional |
| Pianoteq 9.1.2 (standalone + VST3) | JUCE 8.0.10 + DComp | Fully functional; with unmodified Wine 11.0 the standalone opens no window (3 of 3 runs) |
| Pianoteq 9.3.1 (standalone + VST3) | JUCE 9.0.6, which draws with GDI on Wine | The standalone also runs on unmodified Wine 11.0, five views compared pixel by pixel are identical; the VST3 plays in REAPER on Wine and through yabridge |
| FL Studio 2026 (Wine + ntsync) | Custom | Runs without xruns at 64 samples / 48 kHz; Cloud plugins install (needs the AF_UNIX patches) and stream. The Sounds browser, a WebView2 page, shows its content: 5 of 5 starts of 26.1.4 on `d2d1-dcomp-12.0-rc3`, black in 5 of 5 on unmodified Wine 12.0-rc3, where `DCompositionCreateDevice()` returns `E_NOTIMPL` to WebView2; with `WINE_DCOMP_REFUSE=1` it is black on this fork as well (3 of 3 logged starts) |
| UVI Portal | WebView2 | Installs and signs in, including special characters typed into the login fields |
| Ableton Live 12 (Intro / Lite) | Custom (D3D11 + WebView2) | Fully functional — window decorations, stable move/resize, F11 fullscreen both ways, menu bar hit testing, Splice view; the content indexer (`Ableton Index.exe`) runs on the built-in VC runtime |
| VirtualDJ 2026 (build 9583) | Custom skin engine (D3D11, FLIP_SEQUENTIAL swapchains with an R8G8B8A8 back buffer) | Runs — decks, browser, and the skin re-lays out while the window is being resized (4–5 relayouts per second during a corner drag). Needs two patches from this branch: the wined3d GL present for flip-model swapchains without a BGR back buffer, without which both windows stay black, and the wined3d shared between all DXGI factories of the process — the application calls `CreateDXGIFactory1()` before every frame and several times per relayout, and at 60–480 ms per call on an NVIDIA card the skin followed a resize only seconds after the drag |
| Native Access 3.25.2 | Electron/Chromium (D3D11 + DComp) | Installs, signs in and installs products (verified with a Kontakt 7 update, Supercharger and the bundled NTKDaemon). Needs the `powershell` patch from this branch: without it the installer loops forever on "Native Access is running" and the bundled NTKDaemon is never installed, leaving the app stuck at "grant permission to install dependencies" |
| Kontakt 8 Player 8.12.1 | Custom; installer: InstallAware/MSI | Installs and runs. The official installer needs the `msi` string-pool fix of this branch — without it it aborts after 77 s with "Setup has failed: FALSE", writes no installer log and leaves the product missing (WineHQ bug 59056). The fix is the backport of fd1a09b8702 and its test af2f3f557f2 from upstream master after Wine 11.22 (Selim Bucher); it replaces the fork's own patch, which bounded the saved string pool the same way, at the highest id with a persistent reference. Both routes were verified with the fork's patch: running the setup executable directly, and a reinstall through Native Access 3; each produces the desktop shortcut and registry entries. Both the standalone and the VST3 in Reaper run: the Player browser lists its 1940 presets and instruments load and play, alongside Kontakt 6 and 7. Clicking a preset in the browser needs `basic_ios::set_rdbuf()` from this branch when the prefix uses the builtin `msvcp140` (checked with 8.13.1) |
| SynthEdit 1.5 | Custom engine (D2D1 + winex11 client surfaces) | Fully functional — the MDI canvas draws completely and stays stable: no permanently black regions after a menu closes, no caption flicker while resizing or moving the top-level window, and canvas children no longer vanish mid-resize. Needs the winex11 client-surface and d2d1 bitmap-brush fixes from this branch |
| EPROM - Memory Rites (VST3 in Reaper) | JUCE 8.0.13; splash/login via WebView2 | Fully functional — the splash and login window render through WebView2, and once signed in the GUI is entirely JUCE. Requires the `HideWineVersion` entry (`wine.inf` sets it for the plug-in hosts); without it JUCE 8.0.13 detects Wine, falls back from Direct2D to GDI and the plug-in comes up with a black background and missing GUI elements |
| Minimal Audio Current / Evoke / Lucid (VST3 in Reaper) | JUCE 8.0.13 | Fully functional, same `HideWineVersion` requirement as above — without it the GDI fallback leaves the background black and parts of the interface missing |
| Minimal Hub | Tauri v2 + SvelteKit + WebView2 | Starts, signs in and installs products (an 11.8 MB update completed). Needs the `secur32`/schannel `DecryptMessage` fix from this branch: without it the `oauth/token` request stops after a partial response and the app waits indefinitely, because reqwest has no response timeout. Its installer step also shells out to `powershell Start-Process`, but in a form the `powershell` patch does not recognise — it ran both with and without that patch |
| Fender Studio Pro 8 | CCL (DXGI + DWrite + DComp) | Fully functional — the song view draws completely and stays stable, no stale tool bar or transport and no flicker; the transport playhead and the selection rectangle no longer flicker while the transport runs, and video on the timeline plays, seeks, loops and jumps without stalling or going black. Starting at all needs the `UIAnimationManager2` and `UIAnimationTransitionLibrary2` implementation from this branch; without it the CCL framework aborts with "requires Windows 10 or later" |
| Steinberg Cubase Pro 15.0.30 | Custom (DComp + D2D1 + DirectWrite) + WebView2 | Installs through Steinberg's own bootstrapper and runs: project window, MixConsole with live meters, Hub. Installing needs the Script SIP for signed PowerShell — without `pwrshsip`/`wintrust` the installer stops at "preinstall.ps1 … not trusted" — and the setup of Cubase 13 also the `msi` feature-cost fix (it crashed before its first dialog). Starting needs the `Windows.Globalization.Calendar` runtime class, without which `headtracking.dll` aborts behind the licence splash, and the `comdlg32` folder-dialog fix, without which the Hub reports the project folder as read-only. The window itself needs the dcomp virtual-surface resize and child-surface readback work — and the d2d1 WIC target fix, without which the MixConsole level meters stay empty. The video player needs the planar NV12 textures in the OpenGL renderer, the `CPU_LOCKABLE` format bit, custom Direct2D effects and the larger decoder sample pool (see the video-player entry below) |
| Steinberg Nuendo 15.0.30 | Custom (as Cubase) | The Ambisonics Mixing and Audio Post Production templates and the demo project "The Crone" open and play; the Ambisonics template brings up the MixConsole with the 3OA bus and the VST MultiPanner. The ProRes 422 demo clip (10-bit, decoded by Steinberg's own `VideoCodec-Apple-ProRes.dll`) plays in the video player, which needs the d2d1 bitmap-format table from this branch — without `R10G10B10A2_UNORM` in `IsDxgiFormatSupported` the engine never builds its 10-bit upload path and the player stays black. Needs the `ucrtbase` complex-math functions from this branch; without them the template aborts while the MultiPanner loads |
| Steinberg Download Assistant 1.40.1, Activation Manager 1.10.0, Library Manager 3.2.81 | - | The Download Assistant installs, signs in through the browser and installs its runtime components, the Activation Manager signs in and activates and deactivates trial licences, and the Library Manager installs content and content updates. Needs from this branch: the Script SIP for signed PowerShell and the PowerShell hosting described under *Steinberg installers* for the packages, the stored credential attributes for a sign-in that lasts beyond the Activation Manager, and `IFileOperation::DeleteItem()` for content updates |
| vatSys 1.4.20 (VATSIM ATC radar client) | .NET Framework 4.8 WinForms + SharpDX Direct2D/DirectWrite; GDI+ for the application's own controls | Runs with the Australian profile: map with labels and symbols, menus and strips with the bundled Terminus (TTF) font, strip bays and VSCS, spoken ATIS with the Speech SDK 5.1 voices (`scripts/speechsdk51-setup.sh`), AFV voice. Needs from this branch: `FillOpacityMask()`, the serialised draw calls of a multi-threaded factory, the embedded-strike GDI metrics together with the GDI+ outline metrics, the compatibility layers under the full path, the lock-key toggle states, the winemenubuilder backport, the sapi default voice token, the keyboard sink for push-to-talk while another window has the focus, for a fluid map resize without DXVK the 32-bit buffer mapping and index buffer suballocation of `wined3d`, for several map windows with traffic on NVIDIA OpenGL through GLX (`wine.inf` sets `UseEGL=N` for `vatSys.exe`), and — with DXVK per application, which takes the process from 113 % to 24 % of a core on NVIDIA — the offscreen Vulkan surfaces of Direct2D window targets and the GDI present of a target with child windows. On a Wayland desktop keep Wine on Xwayland; for push-to-talk while a Wayland window has the focus, KDE's Legacy X11 App Support has to pass the key to X11 applications |
| NinjaTrader 8.1.8.4 | .NET Framework 4.8 WPF (Direct3D 9); chat in WebView2 inside an `UpdateLayeredWindow()` window | Runs with native .NET Framework 4.8 (`winetricks dotnet48`; under Wine-Mono it stops at start-up, WineHQ bug 59948): logs on to the simulation data servers, charts with live data, the chat, and the built-in self-update (8.1.8.3 → 8.1.8.4). Needs from this branch: the `websocket.dll` WebSocket Protocol Component, without which the logon fails in the .NET `WebSocketProtocolComponent` type initializer; the wineserver changes that keep the client area of an `UpdateLayeredWindow()` window in its surface region and let a DirectComposition child of another process draw over it, without which the chat shows only its grey background; and the present blit no longer replayed over a layered window's content, without which the welcome window keeps an L-shaped hole at its top-left corner |
| UTAU 0.4.19 (singing voice synthesis) | Visual Basic 6 | Installs (`utau0419cInstaller.zip`, Japanese MSI) and starts with `LANG=ja_JP.UTF-8`: project window with piano roll and the voicebank report at start-up. The project window is owned by a 1x1 window that skips the taskbar; it gets its own taskbar entry from the owned `WS_EX_APPWINDOW` change in this branch, without which it has none under KDE Plasma (KDE bug 514758). In a fresh prefix the installer's text shows as boxes, the application's own text does not. Editing and rendering were not tried |
| D16 Group Echolite 1.0.0 / Frontier (VST3 in Reaper) | JUCE 7.0.8 | Online activation with a D16 account holds across re-insertion and REAPER restarts. Needs the `ntdll` creation-time patch from this branch: without it the plug-in asks for activation again on every load, because writing the key changes the creation time Wine reports for its folder (WineHQ bug 51870) |
| Power BI Desktop 2.158 | .NET Framework 4.8 WinForms + WebView2 (report views, title bar) + IE web browser control (dialogs); Analysis Services engine `msmdsrv.exe` | Runs on the devel branch only: the local NTLM sign-in to the Analysis Services engine needs Wine 11.17 or later, on `d2d1-dcomp-11.0` the start ends in "Authentication failed". Also needs native .NET Framework 4.8 (`winetricks dotnet48`), Gecko for the IE control and `ntlm_auth` from Samba's winbind package (the daemon need not run). Then: the untitled report with its semantic model, the options and error dialogs, move, resize and maximize without flicker or black frames, clean exit; importing the sample workbook, editing it in the classic Power Query editor ("Transform data"), saving and publishing work (last checked on `d2d1-dcomp-12.0-rc3`). Needs from this branch: `NtImpersonateAnonymousToken()`, the Windows Runtime metadata files (without them the start fails on `Windows.Storage.Streams.IInputStreamReference`), the dcomp clipping of covered `WS_EX_TRANSPARENT` hosts and the hold of an absent swap-chain leaf, the wineserver fixes for the surface flush over foreign children and for the sibling list during an unlink, the winex11 capture during a window-manager move, the IE flex minimum and the canvas text measuring in mshtml, and the `uiribbon` framework start-up. `Windows.System.Launcher` and `IStorageItemProperties` are defined in no IDL yet |
| Waves Central 17.1.5 | Electron | Installs, starts, signs in and installs products (the Waves Ultimate demo, 254 plug-in bundles). Needs the `powershell` and `taskkill` patches from this branch: without the version queries it stops at start with "Waves Central cannot access PowerShell", and `taskkill /t` could leave the product installation stuck at "Closing COSMOS". Its cache cleanup ("Clear cache") calls `robocopy.exe`, a stub in upstream Wine; with the `robocopy` of this branch it removes the download cache (6.3 GB down to 3.5 MB in the measured run), keeps the two server folders, and Waves Central restarts |
| Waves V17 plug-ins (VST3 in Reaper) | Waves framework (WaveShell + WavesLib); the editor draws through OpenGL (measured for API-550A) | The editors draw, also side by side and after closing and reopening them — checked with API-550A, Abbey Road Reel ADT Live and CLA Guitars; audio passes and the meter moves (checked with the Clavinet instrument, stereo). Needs the `wglShareLists()` patches from this branch: without them the editor stayed black and REAPER froze. Flow Motion's editor opens and can be operated; it needs the `ShowWindowAsync()` patch, without it REAPER crashed when the plug-in was inserted. Checked with the demo licence, which mutes the audio periodically |
| Waves COSMOS Sample Finder 17 | Electron 36, frameless window | The window resizes at edges and corners, maximizes, restores and moves, also by dragging the title bar of the maximized window (checked on KWin X11; the sample analysis itself is not checked). Needs the size hint and window state patches from this branch: it answers `WM_GETMINMAXINFO` with a maximum of `INT_MAX`, which fixed the window at its minimum size, and a drag on the maximized window left it fullscreen. |
| oeksound bloom 1.2.1 (VST3 in Reaper) | JUCE 8.0.6 | Loads, the editor draws and can be operated, next to Serum 2 on the same track (checked in the Windows build of REAPER on KWin X11) |
| oeksound soothe3 1.0.6 (VST3 in Reaper) | JUCE 8.0.6 interface and a spectrum display of its own, each in a DComp target on the editor window; PACE/iLok wrapper | Loads after the iLok activation, the editor draws and the display follows the audio signal (checked in REAPER 7.82 on KWin X11 with an NVIDIA card). With the builtin `msvcp140` it loads only with the money facet ids from this branch; the editor is the case of the third-party subclass and two-targets entries |
| Avid Pro Tools 2026.11 (Ultimate, iLok licence) | Qt 6 with Qt WebEngine (dashboard); dialogs through D2D1 on DXGI swap chains; PACE/iLok | Runs: splash, dashboard with the Avid account sign-in (a Qt WebEngine page), sessions created, opened and saved, clean quit. JUCE 8.0.13 AAX plug-ins (EPROM, Current) draw with the `HideWineVersion` entry that `wine.inf` sets for `ProTools.exe`. Needs the kernelbase/powrprof/concrt140, user32, d2d1, dxgi/d3d11, wined3d, services and `wpnapps` changes of this branch listed under *Full Stack*; the tutorials under Dashboard > Learn also need the powershell (SoundFlow's login) and ncrypt (SoundFlow's signed configuration) changes. Also needs `icu.dll`, `icuuc.dll` and `icuin.dll` (`Qt6Core.dll` imports `icuuc.dll`), which Wine builds only from 11.5 on, and their data file `share/wine/nls/icudtl.dat`: a prefix created by the 11.0 branch has none of them, and Pro Tools stops with "Import DLL QtUI.dll cannot be loaded". The tested 11.0 prefix carries the three DLLs from a later Wine development build and the data file from the 12.0-rc1 build; the rolling branch builds all four. Without the data file SoundFlow 6.2.4, which Pro Tools starts, quits at once ("Could not load ICU data"). Recommended on a 96 dpi display: an empty file `DisableHiDPI` in `%APPDATA%\Avid\Pro Tools` (`drive_c/users/<user>/AppData/Roaming/Avid/Pro Tools`), which Pro Tools reads at start. With HiDPI on (the default) Pro Tools renders at 192 dpi and keeps the edit controls of dialogs without `WS_CLIPCHILDREN` at twice the drawn size behind its output, and the part of their caret outside the drawn field flashes as a thin line (issue 711); with the file the controls have the drawn size and the caret blinks inside the field |
| Universal Audio UA Connect 1.11.2 | Electron, with the native helper `uacloudhelper.exe` (C++/WinRT) and PACE/iLok | Installs, signs in, starts plug-in demos and installs them (VST3, AAX and LUNA component), checked with five demos in `~/.wine`. The helper keeps running after an install; its notification ends at the `CreateToastNotification()` stub of wpnapps, which it catches. "Download All" with several products is not checked. The UADx plug-in editors (WebView2) draw and take input in native REAPER through yabridge without WebView2 flags or a `dcomp` override, checked with Cooper Time Cube Delay (issue 724) |
| FM-Alive DX Manager 5.5.10 | .NET Framework 4.8 (WinForms/WPF), ClickOnce | Installs through `rundll32 dfshim.dll,ShOpenVerbApplication` in a prefix with the native .NET Framework 4.8 (Wine Mono has no ClickOnce, and the application refuses to start outside it), talks SysEx to a Yamaha DX11 and lists all five voice banks in its Patch Viewer. Needs the `winealsa` MIDI input patch from this branch: without it the first bank of a sync arrived short and the Patch Viewer never finished |
| Softube Central 3.1.0 | Electron, with the Installer Helper service and PACE License Support | Installs, starts, signs in, and installs, activates and uninstalls a plug-in (verified with Marshall Silver Jubilee 2555 2.6.49). Needs the script interpreter of the `powershell` patch from this branch: without it the Installer Helper ends with "The Installer Helper could not be stopped (error 1)" and Softube Central is not installed. The plug-in loads as VST3 in REAPER 7.86 with its iLok activation and its editor works; it is Softube's own code (the VST3 module loads a `.ssx` module without JUCE or VSTGUI strings), and its picture (1160x549) reaches the window through GDI `BitBlt` — neither `wglSwapBuffers` nor a wined3d present in 25 s with the editor open, on llvmpipe and on NVIDIA |
| Soundtoys 5.5.5.19885 (VST3 in FL Studio 26.2.3) | - | Decapitator opens a preset, shows its editor and plays (reported by manub5 with `build-11.0-1625`, Xwayland; giang17/wine issue 55). The other plug-ins of the bundle were loaded on a build of `d2d1-dcomp-11.22` only |
| SWAM Percussion Designer (VST3 in Reaper) | JUCE 9.0.7 | The editor draws on the Direct2D path and its controls react quickly, on an i7-5600U with Intel HD 5500 |

## Full Stack (Branch: `d2d1-dcomp-11.0`)

This is the recommended branch. What it changes is in one file for each group of subsystems:

- [D2D1 and DirectWrite](documentation/patches/01-d2d1-dwrite.md)
- [DirectComposition, DXGI, Direct3D 11 and WineD3D](documentation/patches/02-composition-present.md)
- [Windows, surfaces and input (winex11, win32u, wineserver)](documentation/patches/03-windowing-input.md)
- [Runtime and system libraries (ntdll, sockets, C runtime, COM, crypto)](documentation/patches/04-runtime-system.md)
- [Video and Media Foundation](documentation/patches/05-media.md)
- [WinRT classes and prefix defaults (wine.inf)](documentation/patches/06-winrt-and-prefix-defaults.md)
