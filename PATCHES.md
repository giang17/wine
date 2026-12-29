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
  - [D2D1 and DirectWrite](#d2d1-and-directwrite)
  - [DirectComposition, DXGI, Direct3D 11 and WineD3D](#directcomposition-dxgi-direct3d-11-and-wined3d)
  - [Windows, surfaces and input (winex11, win32u, wineserver)](#windows-surfaces-and-input-winex11-win32u-wineserver)
  - [Runtime and system libraries (ntdll, sockets, C runtime, COM, crypto)](#runtime-and-system-libraries-ntdll-sockets-c-runtime-com-crypto)
  - [Video and Media Foundation](#video-and-media-foundation)
  - [WinRT classes and prefix defaults (wine.inf)](#winrt-classes-and-prefix-defaults-wineinf)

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

**DXVK**: not a hard conflict, but the two do not combine inside one application — in a
prefix DXVK replaces `dxgi.dll` and `d3d11.dll`, while this branch's composition-swapchain
and DComp popup handling live in `dxgi` (the GL present in `wined3d`). The simplest setup
is to leave DXVK out of the prefix; the package alone changes nothing, it takes effect
once `setup_dxvk.sh` has run there. If it is needed for something else on the same
machine, select per application rather than per prefix — and for a 32-bit D3D11
application that per-application route can be the cheaper one by a wide margin: vatSys
(PE32, SharpDX Direct2D on D3D11) took 24 % of a core with DXVK 3.1.1 against 113 % with
wined3d on an RTX 2000 Ada, where wined3d's command stream thread stays near one core even
after the wow64 mapping fix below (`opengl32 (WoW64)`), while the map rendered identically
and nothing in that application needs this branch's `dxgi` or `wined3d` presentation
path. The switch is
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
D3D11 (buffer 0 into a staging texture, fetched per readback and never held) and composited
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
the last back buffer, as native D3D does, measured against Windows 10. With a DXVK build
from master at or past `ba62c42`, Trinity through this branch's readback is stable; with
3.1.1 the per-application switch above remains the answer for JUCE plug-ins. The readback
path costs nothing while no foreign swapchain is set as content.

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
entry below fixes.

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
| FL Studio 2026 (Wine + ntsync) | Custom | Runs without xruns at 64 samples / 48 kHz; Cloud plugins install (needs the AF_UNIX patches) and stream |
| UVI Portal | WebView2 | Installs and signs in, including special characters typed into the login fields |
| Ableton Live 12 (Intro / Lite) | Custom (D3D11 + WebView2) | Fully functional — window decorations, stable move/resize, F11 fullscreen both ways, menu bar hit testing, Splice view; the content indexer (`Ableton Index.exe`) runs on the built-in VC runtime |
| VirtualDJ 2026 (build 9583) | Custom skin engine (D3D11, FLIP_SEQUENTIAL swapchains with an R8G8B8A8 back buffer) | Runs — decks, browser, and the skin re-lays out while the window is being resized (4–5 relayouts per second during a corner drag). Needs two patches from this branch: the wined3d GL present for flip-model swapchains without a BGR back buffer, without which both windows stay black, and the wined3d shared between all DXGI factories of the process — the application calls `CreateDXGIFactory1()` before every frame and several times per relayout, and at 60–480 ms per call on an NVIDIA card the skin followed a resize only seconds after the drag |
| Native Access 3.25.2 | Electron/Chromium (D3D11 + DComp) | Installs, signs in and installs products (verified with a Kontakt 7 update, Supercharger and the bundled NTKDaemon). Needs the `powershell` patch from this branch: without it the installer loops forever on "Native Access is running" and the bundled NTKDaemon is never installed, leaving the app stuck at "grant permission to install dependencies". Kontakt 8's own installer aborts under Wine for unrelated reasons (InstallAware) |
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
| Avid Pro Tools 2026.11 (Ultimate, iLok licence) | Qt 6 with Qt WebEngine (dashboard); dialogs through D2D1 on DXGI swap chains; PACE/iLok | Runs: splash, dashboard with the Avid account sign-in (a Qt WebEngine page), sessions created, opened and saved, clean quit. JUCE 8.0.13 AAX plug-ins (EPROM, Current) draw with the `HideWineVersion` entry that `wine.inf` sets for `ProTools.exe`. Needs the kernelbase/powrprof/concrt140, user32, d2d1, dxgi/d3d11, wined3d, services and `wpnapps` changes of this branch listed below; the tutorials under Dashboard > Learn also need the powershell (SoundFlow's login) and ncrypt (SoundFlow's signed configuration) changes. Also needs `icu.dll`, `icuuc.dll` and `icuin.dll` (`Qt6Core.dll` imports `icuuc.dll`), which Wine builds only from 11.5 on, and their data file `share/wine/nls/icudtl.dat`: a prefix created by the 11.0 branch has none of them, and Pro Tools stops with "Import DLL QtUI.dll cannot be loaded". The tested 11.0 prefix carries the three DLLs from a later Wine development build and the data file from the 12.0-rc1 build; the rolling branch builds all four. Without the data file SoundFlow 6.2.4, which Pro Tools starts, quits at once ("Could not load ICU data"). Recommended on a 96 dpi display: an empty file `DisableHiDPI` in `%APPDATA%\Avid\Pro Tools` (`drive_c/users/<user>/AppData/Roaming/Avid/Pro Tools`), which Pro Tools reads at start. With HiDPI on (the default) Pro Tools renders at 192 dpi and keeps the edit controls of dialogs without `WS_CLIPCHILDREN` at twice the drawn size behind its output, and the part of their caret outside the drawn field flashes as a thin line (issue 711); with the file the controls have the drawn size and the caret blinks inside the field |
| Universal Audio UA Connect 1.11.2 | Electron, with the native helper `uacloudhelper.exe` (C++/WinRT) and PACE/iLok | Installs, signs in, starts plug-in demos and installs them (VST3, AAX and LUNA component), checked with five demos in `~/.wine`. The helper keeps running after an install; its notification ends at the `CreateToastNotification()` stub of wpnapps, which it catches. "Download All" with several products is not checked. The UADx plug-in editors (WebView2) draw and take input in native REAPER through yabridge without WebView2 flags or a `dcomp` override, checked with Cooper Time Cube Delay (issue 724) |
| FM-Alive DX Manager 5.5.10 | .NET Framework 4.8 (WinForms/WPF), ClickOnce | Installs through `rundll32 dfshim.dll,ShOpenVerbApplication` in a prefix with the native .NET Framework 4.8 (Wine Mono has no ClickOnce, and the application refuses to start outside it), talks SysEx to a Yamaha DX11 and lists all five voice banks in its Patch Viewer. Needs the `winealsa` MIDI input patch from this branch: without it the first bank of a sync arrived short and the Patch Viewer never finished |
| Softube Central 3.1.0 | Electron, with the Installer Helper service and PACE License Support | Installs, starts, signs in, and installs, activates and uninstalls a plug-in (verified with Marshall Silver Jubilee 2555 2.6.49). Needs the script interpreter of the `powershell` patch from this branch: without it the Installer Helper ends with "The Installer Helper could not be stopped (error 1)" and Softube Central is not installed. The plug-in loads as VST3 in REAPER 7.86 with its iLok activation and its editor works; it is Softube's own code (the VST3 module loads a `.ssx` module without JUCE or VSTGUI strings), and its picture (1160x549) reaches the window through GDI `BitBlt` — neither `wglSwapBuffers` nor a wined3d present in 25 s with the editor open, on llvmpipe and on NVIDIA |
| Soundtoys 5.5.5.19885 (VST3 in FL Studio 26.2.3) | - | Decapitator opens a preset, shows its editor and plays (reported by manub5 with `build-11.0-1625`, Xwayland; giang17/wine issue 55). The other plug-ins of the bundle were loaded on a build of `d2d1-dcomp-11.22` only |

## Full Stack (Branch: `d2d1-dcomp-11.0`)

This is the recommended branch. What it changes, by subsystem:

### D2D1 and DirectWrite

- **D2D1 rendering**: the geometry pipeline that started as `d2d1-v6` — path geometry
  arcs, iterative constrained Delaunay triangulation with cycle detection, miter limits,
  shader-based antialiasing for fills, outlines and text, correct stroke joins,
  premultiplied gradient stops — plus PushLayer stencil clipping, an ImageBrush UV fix,
  scratch-buffer reuse and a constant-buffer dirty check on the hot path, and a private
  heap that keeps high-frequency geometry allocations out of the process heap. Cubic
  Bézier segments are subdivided before they are approximated, so an S-shaped curve — a
  filter response, an envelope, an EQ display — keeps its inflection instead of
  collapsing into a plain arc, and `GetBounds()` bounds the same chain. Consecutive
  `DrawLine()` calls with a solid brush are batched into one upload and one draw per
  colour (Serum 2's 3D wavetable view draws 68 352 lines that way: 2D→3D toggle 1 060 ms
  → about 80 ms). Consecutive solid-colour fills — `FillRectangle()`,
  `FillRoundedRectangle()`, `FillEllipse()`, `FillGeometry()` — are batched the same way:
  the antialiased fill meshes and the curve triangles of all of them go up in one vertex
  buffer each and are drawn per colour run, instead of two uploads and two draws with a
  full state setup per geometry, and `FillRoundedRectangle()` reuses one retained geometry
  per device context (fill only, no outline tessellation) instead of building a factory
  object per call. Cymatics Hotline draws its LCD dot matrix as 1 931 rounded rectangles
  per frame: 13.9 → 25.1 fps on a 2-core laptop, `wined3d_cs` 57 % → 12 %, the main
  thread at 65 % for nearly twice the frames, pixels identical except for 8-bit rounding
  where fills of one colour overlap. Closing a path geometry tests the control triangles of
  its Bézier pieces pairwise for overlap; pairs whose bounding boxes lie apart skip the test
  (half of `Close()` for glyph outlines, where it never split anything), and the result of
  `Close()` is kept by the figure data and copied back for an identical path
  (`WINE_D2D_FILL_CACHE=0` disables it): JUCE 8 draws text as path outlines rebuilt every
  frame — Hotline closes 27 glyph paths per frame, 37 distinct ones in all — so a frame's
  `Close()` time goes from 8.4 ms to 0.2–0.4 ms and the main thread from 62 % to 46 %,
  pixels identical. Bitmap brushes honour WRAP and MIRROR instead of degrading to CLAMP,
  so a tiled background is tiled rather than one tile with its edge texels stretched
  (SynthEdit panels). `SetTarget(NULL)` drops the render target bindings, so a swapchain
  back buffer is not held across `ResizeBuffers()`. The scratch vertex and index buffers are dynamic and written through a
  `WRITE_DISCARD` map instead of `UpdateSubresource()` — wined3d cannot rename a
  DEFAULT buffer from the client thread and drained the command stream once per
  primitive (1 090–1 940 synchronisations per 20 px resize step of the SynthEdit canvas,
  212 now) — and the private device context state is swapped in once per
  `BeginDraw()`/`EndDraw()` span rather than around every primitive (3 485 swaps per
  step, each a full state emission both ways, 28 now); a nested `BeginDraw()` on
  another context of the same device takes the state over and hands it back. The geometry
  of a layer mask goes through the same scratch buffers, and the index and vertex buffer of
  the quad `Clear()` draws are created once per device instead of once per device context:
  JUCE 8 creates about 3 400 device contexts while the preset list of Minimal Audio Current
  is scrolled for 4.6 s, and the two buffers of each cost two drains of the command stream
  (11 806 synchronisations in such a drag before, 4 399 now). `FillOpacityMask()` is
  implemented: the mask becomes the opacity brush of a rectangle fill, sampled from the
  source rectangle with linear filtering and clamped half a texel inside it, so a mask
  cut from an atlas does not bleed its neighbours — vatSys pre-renders every map label
  and symbol into 4096×4096 atlases and composites them this way, and the radar map had no
  text and no waypoint symbols at all while the method was a stub.
- **D2D1 curve edges**: a filled curve is drawn as a polygon plus one triangle per curve
  piece, and the antialiasing ramp of that triangle reaches half a pixel to either side of
  the curve. Next to a short piece the triangle is thinner than that, so both halves of the
  ramp were cut off. Cubic Béziers are split in geometry units, which means artwork defined
  in large units and scaled down — an SVG logo, an icon set — is all short pieces, and its
  round edges came out stepped. Curve triangles now get a skirt on their open side, and
  the polygon ramps towards a curve seam by the distance to the curve instead of staying
  opaque up to it (including triangles that touch the outline only at a corner). Measured
  against box-filter coverage on a ring of radius 15 px drawn the way an SVG is, RMS error
  at the outer edge 0.061 before, 0.012 after, Windows 10 0.031; the d2d1 tests fail at
  the same places as before. Visible on the Steinberg logo of HALion 7's Writing Room Synths
  macro page
- **D2D1 shared bitmaps from `IDXGISurface2`**: `CreateSharedBitmap()` accepted a DXGI surface only
  as `IDXGISurface` or `IDXGISurface1` and returned `E_INVALIDARG` for `IDXGISurface2`. Pro Tools
  2026.11 creates the bitmap of its windows that way, then drew the NULL bitmap in `WM_PAINT`
  (which faults on Windows as well) and showed black windows. Windows 10 22H2 returns a bitmap
  for all three surface interfaces and `E_INVALIDARG` for `IDXGIResource`; so does the fork now
  (issue 704). A bitmap shared with bitmap properties took its options from the surface only
  for the first two interfaces; shared as `IDXGISurface2` it was `TARGET | CANNOT_DRAW`, and
  `DrawBitmap()` of it left the target unchanged. Pro Tools draws its splash screen into a
  texture of its own and brings it into the back buffer that way: the splash stayed black.
  On Windows 10 22H2 a bitmap shared from a render-target texture has the options `TARGET`
  for all three interfaces and draws; so it does in the fork now (issue 705)
- **D2D1 straight edges stored as curves**: SVG exports often store a straight edge as a
  cubic Bézier with both control points on the chord. Filled, such a piece became a curve
  triangle of next to no area, and the skirt that carries its antialiasing ramp past the curve
  extrapolated the triangle's texture coordinates 0.75 px further: the ramp came out wide and
  uneven, and the edge looked stepped. Where the control point lay exactly on the chord and
  counted as inside the filled area, it was inserted into the outline, the triangulation made
  a triangle of zero area there, and that side lost its antialiasing. A piece whose control
  point lies within 1e-4 of the chord's length of the chord is filled along the chord now, and
  one within 1/16 px of it on the render target is drawn as a straight boundary edge, the
  threshold the stroke shader uses. RMS error against box-filter coverage: the Minimal Audio
  logo in Current's update popup (24 cubics, 12 of them straight edges) 0.304 → 0.048,
  Windows 10 0.046; a square of cubics with control points on its edges 0.251 and 0.100 →
  0.017, Windows 0.034. Curve fills change by at most 4/255 on 5 pixels of 158 400, and the
  d2d1 tests fail at the same places as before
- **D2D1 stroked curves**: `DrawGeometry()` and `DrawEllipse()` draw a curve's stroke as a
  strip of triangles that ended exactly at the stroke edge, so the half of the antialiasing
  ramp outside the edge had no pixels to run on and a stroked circle lost 3 % of its area;
  the strip now carries the same 0.75 px skirt the straight outline already had. The arc
  shader's distance estimate is corrected for curvature (it was 6 % short on a 3.4 px stroke
  around a 13 px radius, bright outside and dark inside), and a Bézier piece is drawn as its
  chord only when its control point lies within 1/16 px of it instead of a whole pixel — a
  path in large units, split into 30° pieces, had every piece replaced by a chord half a pixel
  inside the curve and its stroke moved inwards by a fifth of a pixel. RMS error against
  box-filter coverage on the stroked ring of issue 444: 0.067 → 0.011 (Windows 10 0.032),
  scaled stroke 0.169 → 0.011; fills and the d2d1 tests unchanged. A cubic is split into at
  least one quadratic per 45° of turn, whatever its units: a single quadratic through a quarter
  circle lies up to 1.1 % of the radius inside it, and a ring drawn under an up-scaling
  transform (where the unit-based tolerance allowed one piece) had its stroke a twentieth of a
  pixel inside the ideal ring; the Bézier stroke distance is exact to second order now, which
  takes the width error off wide strokes (6 px: 0.019 → 0.014)
- **D2D1 path closing**: `ID2D1GeometrySink::Close()` splits Bézier pieces where they cross
  another piece of the path. The search subdivides both pieces down to 1/1024 of their range
  and took every final pair whose bounding boxes still overlapped as a crossing, so two curves
  running along each other were split all along the stretch they share. The round caps of
  strokes that meet at one point lie on the same circle: the download arrow in Minimal Audio
  Current's preset list (three strokes, 1 DIP wide) grew from 24 pieces to 2159, the pairwise
  passes after the search took 70 ms per close, and the icon is rebuilt on every repaint, so
  the list fell behind while its scrollbar was dragged. A crossing is reported only where the
  chords of the final pieces cross now: 1.7 ms for that path, and the busiest thread of Reaper
  spends 207–221 instead of 379–417 ticks on the same drag. Rendering is pixel-identical at
  1x and 2x, and the d2d1 tests fail at the same places
- **D2D1 stroke styles**: `DrawGeometry()` and `DrawLine()` took only the miter limit and the
  transform type from a stroke style; every join was mitered and every end flat, whatever the
  style asked for, and the mitered join fan was all but invisible under antialiasing, leaving
  only its spike. Serum 2 strokes its waveforms with round joins and round caps, and the spikes
  showed as thin dark hairs at every peak once the view was zoomed in. Joins now follow
  `lineJoin` — miter clipped at the limit, bevel, miter-or-bevel, round — and open figures
  and lines get their `startCap`/`endCap` (flat, square, round, triangle). The corner's four
  vertices are built by the outline vertex shader from the two directions and the join type,
  and the pixel shader ramps the exact outline (a disc for round, three bounding lines for the
  rest) instead of relying on the geometry. On the zig-zag of `projects/d2d1-curve-edge-aa`
  the round-joined stroke went from RMS 0.098 to 0.007 against the ideal coverage (Windows 10
  0.015), miter and bevel to 0.021 and 0.024 against Windows; 28 stroke figure checks in the
  d2d1 suite pass that did not before (56 → 28 failures). Dashed strokes (`dashStyle`,
  `dashOffset`, `dashCap`, custom dash arrays) were drawn solid; the figures are now cut into
  dashes along their arc length and the pieces drawn with the joins they cross, following
  Windows 10 as measured in 42 cells of `projects/d2d1-dash-449` (workspace): dash ends at the
  start or end of an open figure take `startCap`/`endCap`, all others `dashCap`; dashes of
  length zero are only their caps; the start point of a closed figure ends the dashes there
  with dash caps unless one dash runs all around; the pattern is measured in geometry space
  for a normal stroke and on the device for fixed and hairline ones. A hairline stroke is one
  pixel wide now (it was drawn with the transformed width). Every cell is within RMS 0.023 of
  Windows (before: all solid); solid strokes render pixel-identical, the d2d1 tests fail at the
  same places (issue 449). The flat end of a stroke — the start or end cap of an open figure,
  or a flat dash cap — was cut hard by the rasterizer: a flat cap draws nothing, and the quad of
  a straight segment or the strip of a curve piece ended on the line across the end, so on a
  diagonal the end stepped where Windows ramps it (the 45° zig-zag of the dash cells: 255 and 0
  at the figure's start and end against Windows' 143). A piece that ends in a flat cap now runs
  0.75 px past the end, and the pixel shader ramps the end like the sides, a corner pixel with
  the product of both ramps (Windows 48, the fork 97 before and 48 now). The zig-zag cells go
  from RMS 0.014 to 0.008 against Windows, the dashed cubic from 0.023 to 0.013, the rotated
  dashed line from 0.023 to 0.005, the bevel and miter zig-zags of `d2d1-curve-edge-aa` from
  0.024 and 0.021 to 0.018 and 0.013; round, square and triangle caps, joins, closed figures and
  fills render pixel-identical, the d2d1 tests fail at the same places. What remains at the
  ends is Windows' own coverage (0.56 on a 45° end line through the pixel centre, where the
  area is 0.50). Round caps are not touched: Windows draws them as polygons — a dot of radius 2
  covers 11.3 px² like an inscribed octagon, radius 3 covers 27.4 of 28.3 — and the fork draws
  the disc, which is why round dots and dash ends come out 3–10 % brighter than on Windows
  (issue 571)
- **D2D1 mesh indices**: the fill and stroke meshes indexed their vertices with 16 bits
  (`struct d2d_face`, `DXGI_FORMAT_R16_UINT`; upstream the same), so a mesh of more than 65,536
  vertices wrapped its indices and drew triangles between the wrong points. The stroke outline has
  four vertices per segment and per join, so every stroke of a figure of 16,384 segments or more
  was affected: a 3 px stroke of a closed figure of 64,000 vertices showed half of its baseline or
  half of its wave (2,052 and 3,137 lit pixels, the figure with 4,000 or 16,000 vertices 10,702 and
  10,652); a fill of 800,000 vertices tessellated whole and shifted so that the vertices in view
  had indices around 400,000 drew nothing. The fill lost faces as well, not only their places: the
  face of a wrapped index points at a wrong vertex, its orientation test fails about half the time
  and the face is dropped -- the whole tessellation of a 400,000-point wave produced 202,880 faces
  for 399,318 vertices and produces 399,431 now (2,000,000 points: 1,008,740 and 2,010,498), so
  Close() and the fill of such a path take correspondingly longer (1.97 s instead of 1.23 s, 585
  instead of 283 ms), the time per face being unchanged. The indices, the index buffers and the
  edge keys of the fill antialiasing are 32 bits now: the 64,000-vertex stroke is complete (10,635 pixels, the
  two orders of the figure pixel-identical), the shifted fill shows its wave (87,176 pixels, the
  clipped tessellation of issue 572 draws 87,177), the whole and the clipped tessellation of the
  fill in view differ in 32 pixels where the wrapped indices had made 1,029. Every image of
  `d2d1-dash-449` and `d2d1-curve-edge-aa` is pixel-identical, the d2d1 tests fail at the same
  30 places (issue 575)
- **D2D1 antialiasing ramp**: the shape pixel shader turned the signed pixel distance from a
  pixel centre to an edge into coverage with `saturate(d + 0.5)`, which is the covered area only
  for an edge parallel to a pixel side. Across a 45° edge the pixel's corners reach 1/√2 from its
  centre, the area is quadratic near both ends of the ramp and below the line on both sides of
  the edge: a 45° stroke of width 4 covered 5.76 instead of 5.66 per pixel row (0.38 and 1.00 at
  0.12 px outside and 0.59 px inside the edge, where the area is 0.34 and 0.985 and Windows 10
  draws 0.33 and 0.98). The coverage is now the area of the pixel inside the edge, from the
  distance and the edge normal in pixel space (`edge_coverage()` in the shape pixel shader): the
  screen derivatives of the across coordinate or of a line distance for straight segments and
  for miter, bevel and square pieces, the offset from the centre for round joins and caps, the
  gradient of the implicit form for curves, the gradients of the edge weights for fill edges;
  the line across a flat end crosses the pixel grid at the side's angle and takes the side's
  normal. Edges on the pixel grid render pixel-identical. The 45° zig-zag dash cells go from
  RMS 0.008 to 0.005 against Windows with coverage sums within 0.7 of Windows (before +13 of
  774); against the ideal box-filter coverage of `d2d1-curve-edge-aa` all 22 rings, discs and
  strokes improve (rotated square 0.013 → 0.003, DrawEllipse stroke 0.012 → 0.003, hairline
  ring of radius 40 0.017 → 0.005, round joins 0.007 → 0.004). Cells with round caps end up
  0.001 further from Windows, which draws polygons there (issue 571); the d2d1 tests fail at the
  same 30 places (issue 573)
- **D2D1 geometry realizations**: `DrawGeometryRealization()` drew only into a command list;
  on a bitmap, DXGI surface or swap chain target it returned without drawing, so an application
  that uses `CreateFilledGeometryRealization()` / `CreateStrokedGeometryRealization()` lost the
  shape entirely. Upstream has the same stub. A realization keeps the geometry it was created
  from, and it is now drawn like `FillGeometry()` / `DrawGeometry()` on every target, with its
  stroke width and stroke style; the flattening tolerance given at creation is not applied.
  `test_geometry_realization()` checks the pixels now (6 failures before, 0 after). No affected
  application is known — JUCE 8.0.0 to 8.0.15 never call the API
- **D2D1 layers on an opaque target**: a layer bitmap inherited the target's alpha mode,
  so on a render target created as `ALPHA_MODE_IGNORE` the layer's own coverage was thrown
  away and everything drawn inside it turned the background colour, usually black. All
  three `PopLayer()` paths now composite the layer as premultiplied. Visible as rectangular
  black areas swallowing clip contents and volume curves in Fender Studio Pro 8
- **D2D1 effects and colour**: Color Management effect (registration plus the
  scRGB → sRGB transfer function applied in the shape pixel shader),
  ID2D1GradientStopCollection1, sRGB pixel formats for WIC-sourced bitmaps — required by
  GMPI/SynthEdit plugins, which render linearly in 16-bit float and composite their GUI
  through the Color Management effect. `CLSID_D2D1GaussianBlur` was registered, so
  `CreateEffect()` succeeded, but `DrawImage()` had no case for it and drew nothing — JUCE's
  `GlowEffect` rendered empty under Direct2D; the blur is now evaluated over three standard
  deviations, for A8 and 8-bpc BGRA/RGBA
- **D2D1 device creation**: every device compiled the shape and effect shaders from HLSL
  source, 27 ms each time, and every WIC, DC and HWND render target creates a device of its
  own. The compiled code is kept in the factory now and shared by its devices. Nuendo 15
  draws the icons of its "Add Track" submenu into one WIC render target after another
  (38 for 19 icons); opening the submenu took 1.42 s, during which the menu ignored the
  mouse, and takes 0.22 s now
- **D2D1 device context options**: `CreateDeviceContext()` printed a `FIXME` for
  `D2D1_DEVICE_CONTEXT_OPTIONS_ENABLE_MULTITHREADED_OPTIMIZATIONS`, the option JUCE's
  Direct2D backend passes for the device context it creates per paint. The option is a
  hint, and this implementation does not spread rendering across threads, so there is
  nothing for it to switch on: it is accepted silently now, and the `FIXME` is left for
  bits the enumeration does not define. Cymatics Hotline with its editor open, 25 s with
  `+fixme`: 661 of 815 log lines were that message, 0 of 154 now. Under `+d2d` the
  contexts remain visible as one `Created device context` line per call (561 in 10 s)
- **D2D1 multi-threaded factories**: a device context of a `D2D1_FACTORY_TYPE_MULTI_THREADED`
  factory holds the factory lock for the whole of every call, as Windows serialises the
  calls on the objects such a factory creates. The lock used to cover only the D3D11
  submission; the constant buffer maps, the scratch buffers and the line and fill batches
  ran unprotected, and two threads drawing onto one render target corrupted them. vatSys
  draws the runways of its map with `Parallel.ForEach` onto one bitmap render target and
  crashed in `ID3D11DeviceContext::Map()`, with DXVK and with wined3d. Eight threads
  calling `DrawLine()`/`DrawGeometry()` on one bitmap render target crashed every run in
  both architectures (wined3d assertion in 32-bit, heap corruption in 64-bit) and complete
  8 of 8 runs now; vanilla Wine 11.0 crashed 3 of 3 32-bit runs. JUCE 8 creates its
  factory multi-threaded as well. Single-threaded factories are unchanged
- **DWrite**: `DWRITE_RENDERING_MODE_NATURAL_SYMMETRIC` is accepted instead of rejected,
  IDWriteFontSet::GetMatchingFonts is implemented, and the font fallback maps
  Miscellaneous Symbols and Arrows (U+2B00-2BFF), which fixes the star ratings in Serum 2,
  and Geometric Shapes (U+25A0-25FF), which fixes the password mask of Fender Studio Pro's
  login dialog (U+25CF drawn with a private font that lacks it). Miscellaneous Symbols
  (U+2600-26FF) is mapped as upstream (backport of a536be64a84 and d7b1a680a04 from Wine
  11.10 and 11.12): the music signs U+266D-266F went to no font before and go to Noto Sans
  Symbols now, the rest of the range to Noto Sans Symbols2 (`MapCharacters()` of the system
  fallback, 64 and 32 bit). This helps text laid out through DirectWrite; FL Studio
  2026 draws its chord names with its own font code and needs `malgun.ttf` instead (see
  `wine-font-setup.sh --segoe-from`).
  The per-fontface glyph cache used to die with the fontface, and text layout creates one
  per run: 17 208 fontfaces and 111 598 re-rasterisations of 196 distinct glyphs during a
  25 s SynthEdit resize. The cache now outlives the fontface, keyed by font file and face
  index.
  For a family that is not installed, JUCE 8 asks GDI for its substitute
  (`CreateFontFaceFromHdc()`) and maps that face back with `GetFontFromFontFace()`. DWrite
  referenced the file by win32u's NT path (`\??\Z:\...`), while the system collection holds
  the DOS path from the `Fonts` key, so the lookup always failed with `DWRITE_E_NOFONT` —
  even for Wine's own Tahoma. Cymatics Hotline (JUCE 8.0.4, asks for Helvetica Neue, which it
  does not embed) drew no button labels and retried about 19 times per second, each retry
  walking the whole collection; with ~3750 host fonts in the prefix its editor froze and the
  host stopped answering `Ctrl+Q`. The NT prefix is now stripped: Hotline asks twice, finds
  GDI's choice (Arial) and shows its labels. A prefix whose fonts directory holds the same
  file under two spellings (`arial.ttf` from the font setup next to an older `Arial.ttf`)
  still failed: GDI had loaded one, the `Fonts` key names the other, and local file
  references compare by write time and path. `GetFontFromFontFace()` now falls back to
  matching local files by path alone, ignoring case and write time, as Windows treats the
  two names as one file.
- **dwrite**: several threads can create fontfaces and register font loaders on one factory. The lists of
  loaders had no lock, a fontface was in the cache before it could be used, its cache list could be freed
  meanwhile, and FreeType faces were created and destroyed without the lock FreeType asks for. With
  `projects/dwrite-loader-threads-811` (four threads) each of 12 runs crashed or stopped, most within 15000
  rounds, also when the threads only created fontfaces of the same file; now 18 runs of up to 40 million rounds
  have no failed call, x86_64 and i386. The factory has one list of live fontfaces instead of one per loader, so
  `CreateFontFace()` works for a file whose loader was unregistered or belongs to another factory, as on Windows
  10 (`E_INVALIDARG` before). WineHQ bug 61059 reports the crash for Faithlife Proclaim, which loads fonts
  through SkiaSharp on several threads (not checked here). `dwrite_test font`: 0 failures, with a new test that
  passes on Windows 10 and crashed the old version in 3 of 3 runs (issue 811)
- **dwrite**: aliased and greyscale text of the same font and size no longer share their glyph bitmaps. The cache
  key did not tell them apart although an aliased bitmap has 1 bit per pixel: whichever came second was drawn from
  the bitmap of the first, squashed or garbled, and the larger greyscale bitmap was copied past the end of the
  buffer of the aliased one. `projects/dwrite-glyph-cache-mode-810` draws 25 pairs of modes at six sizes, with one
  font face and with a second one of the same file, and compares each texture with that of a new process: 0 of 300
  wrong for Arial and Tahoma, as on Windows 10; before, the program had 11 wrong pairs with Arial and then
  crashed at size 16. ClearType text was kept apart already. No affected application is known. `dwrite_test font`
  and `analyzer`: 0 failures, `layout` 1 as before (issue 810, WineHQ bug 60985)
- **dwrite**: every font GDI offers is a font of the DirectWrite system collection. The
  collection is built from the `Fonts` key, and two kinds of GDI fonts were missing there.
  win32u writes one value per host font, named after the full name of the face; faces of
  different families that share a full name replaced each other, and only the file of the last
  one was in the key. Here Roboto is among the host fonts twice, as the family Roboto in
  `~/.local/share/fonts` and with the same full names in families named RobotoRegular,
  RobotoBlack and so on in `/usr/share/fonts/truetype/roboto-fontface`: of the 512 faces GDI
  enumerates in a prefix without fonts of its own, 12 were not found by
  `GetFontFromFontFace()`, all Roboto from `~/.local/share/fonts`, and a DirectWrite request
  for Roboto at weight 400 returned Roboto Medium, one at weight 700 Roboto Black. win32u now
  gives the face that holds the full name the plain value and writes the others as
  `Full Name [2] (TrueType)` and so on; all 512 are found. The second kind are files that lie in `C:\windows\Fonts` without
  a value in the key: win32u loads every file of that directory and keeps it when the host has
  the same font, so GDI used a file the collection did not hold. The system font set now also
  takes the files of the `Fonts` directory. In a prefix with 190 files there, 8 of them
  without a value (Bitstream Vera, Roboto), 9 of 737 faces were not found, now none; a font
  copied into the directory is a DirectWrite font without a registry entry. JUCE 8 maps the
  face GDI picked back with `GetFontFromFontFace()` and draws no text without a result.
  `dwrite:font` runs 469382 tests with 0 failures before and after. With it comes the backport
  of 5ba6d4690c9 from Wine 11.4 (Dmitry Timoshkov): a value of the `Fonts` key that an
  installer wrote for a font in the prefix is no longer deleted when the host has a font of
  the same name. Wine 12.0-rc2 has the same code in both places. Workspace
  `projects/dwrite-font-from-face-754` (issue 754)
- **dwrite**: the text reader behind `MapCharacters()` and the analyzers asks the source for
  more text only when a chunk is used up, or when it ends with a high surrogate and the range
  goes on. It used to ask at the last unit of every chunk; a source that serves its text only
  at position 0 then answered with no text and the reader returned U+0000 for the last
  character. JUCE 8 takes its fallback font from `MapCharacters()` with such a source. On
  "AB" `MapCharacters()` mapped 1 unit instead of 2, `AnalyzeScript()` added a run for the
  U+0000, `AnalyzeBidi()` gave the last Hebrew letter level 0 instead of 1, and Wine 11.0
  without the fork's NULL check crashes in `text_source_get_u32_char()` (the crash vstenv
  reports for SINE Player 1.4.5). A surrogate pair split over two chunks is joined, as on
  Windows. 150 cases per architecture against Windows 10 22H2 (three sources, five calls,
  workspace `projects/dwrite-textsource-693`): 24 differed before (64-bit), none now apart
  from differences that do not depend on the source. Whether a JUCE plug-in draws
  differently was not measured (issue 693).
  The font fallback keeps a variation selector in the range of the character before it, as
  Windows does: U+2764 U+FE0F, U+2600 U+FE0E and U+845B U+E0100 were mapped one character
  short, because the selector has no fallback mapping of its own and ended the range; the
  selector was then left to a call of its own. With five such texts the test has 225 cases
  per architecture; 24 differed before this change, none now. Two differences from Windows
  remain: `AnalyzeScript()` reports script 1 where Windows reports 0 for symbols and emoji,
  and the fallback has no font for emoji (Windows: Segoe UI Emoji) (issue 720)
- **ClearType-style subpixel text** (from Cade / @shibco, `shibco/ableton-linux`):
  a glyph run asking for `DWRITE_TEXTURE_CLEARTYPE_3x1` used to be rendered once in
  greyscale and copied into all three subpixels. DWrite now rasterises the outline scaled
  three times horizontally and filters each row with the five-tap FIR FreeType uses for
  `FT_RENDER_MODE_LCD`; D2D1 blends such runs once per colour channel; GDI takes its
  antialiasing from the prefix rather than the host's fontconfig. Needs the registry keys
  under *Font Setup* above — without them nothing changes. The one-pixel padding of a
  ClearType glyph's bounds reads the glyph cache under the fontface lock like every other
  cache user: WPF rasterises on its render thread with the fontfaces its UI threads lay
  text out with, and NinjaTrader 8 crashed in the heap while a chart was resized. See
  `Related` for the origin
- **dwrite text layout, backport of the layout rework from Wine 11.1/11.2 and of `HitTestPoint()`
  from 11.21** (21 upstream commits by Nikolay Sivov, 14 for the code and 7 for the tests,
  cherry-picked with their origin; `dlls/dwrite/layout.c` is now identical to upstream master
  except for the fork's `dwrite_fontface_get_glyph_bbox()` arguments and the empty-layout fix
  in the next entry): the script and bidi level
  analyzers run over the whole text, formatted and inline runs are kept in one list, lines come
  from one helper, wrapping modes are supported better, runs are reordered for bidirectional
  text, and `IDWriteTextLayout::HitTestTextPosition()` and `HitTestPoint()` are implemented
  (partially, as upstream; `HitTestTextRange()` stays a stub, upstream too). Fender Studio Pro 8
  called the `HitTestTextPosition()` stub 32 times while loading a song and about 12 000 times
  in a session with heavy clicking; the same load-and-quit run now logs no hit-test message.
  `dwrite_test layout` with the new tests fails once, the known `todo` success of the fork's
  fallback table (`Noto Sans Symbols2`, U+25D4); the same test binary against the previous
  `dwrite.dll` fails 347 times. Studio Pro's menus, toolbar, ruler and transport text and
  `juce8-icon-test` render pixel-identical before and after (issue 567)
- **dwrite: `HitTestTextPosition()` on an empty layout** no longer dereferences a NULL run. A
  layout without text has no effective runs, and the branch for the position after the last
  character read the trailing run unchecked; the backport above brought it in, and upstream
  master has the same lines. A test program calling `HitTestTextPosition(0)` on
  `CreateTextLayout(L"")` faulted at that call; it now gets `S_OK` with the caret at (0,0) and
  the height of the empty line (14.5 for Tahoma 12, the same as a line with text). Text
  editors ask for this with an empty field: TX16Wx crashed as soon as its path field was
  edited. Taken from Mosen333/wine (Martin Osenkov, branch `d2d1-dcomp-11.23-plugins`, LGPL).
  `dwrite_test layout` gives the same result before and after on both architectures (105993
  tests, the one known `todo` success); what Windows returns for an empty layout is not
  measured (issue 768)
- **dwrite: the CJK ranges of the system font fallback** also name Source Han Sans and the CJK
  families of Windows (Yu Gothic UI, MS UI Gothic and Meiryo UI; Microsoft YaHei UI and SimSun;
  Microsoft JhengHei UI and PMingLiU; Malgun Gothic and Gulim) after Noto Sans CJK, and a mapping
  can name up to 16 families instead of four; the entries without a locale, which name the Noto
  families of all four languages on this branch, name the others after them. On a system without
  Noto Sans CJK, Japanese,
  Chinese and Korean text fell back to no font at all and showed boxes although such fonts were
  installed. Measured in fresh prefixes whose host fonts were DejaVu and Malgun Gothic only:
  `MapCharacters()` for U+AC00 gave no font before and Malgun Gothic after; with Noto Sans CJK
  installed the mapping is unchanged. Taken from Mosen333/wine (Martin Osenkov, branch `d2d1-dcomp-11.23-plugins`, LGPL).
  `dwrite_test analyzer` and `font` without a failure and `layout` with the one known `todo`
  success, before and after (issue 769)
- **d2d1**: the bitmap methods that use the D3D11 immediate context take the lock of a
  multi-threaded factory as well. Since the device-context lock of issue 511,
  `ID2D1Bitmap::CopyFromMemory()`, `CopyFromBitmap()`/`CopyFromRenderTarget()`, `Map()` and
  `Unmap()` still ran unlocked on the immediate context of the device, which is not thread-safe.
  vatSys (giang17/wine issue 21) crashed in DXVK's `d3d11.dll` from its map render thread —
  `d3d11 + 0x154b1` behind the batch flush of `SetAntialiasMode()`, `+ 0x15529` behind `Map()`
  in the scratch buffer two days earlier, the same function — while another thread updated a
  bitmap; wined3d's `d3d11` serialises its entry points itself and hid the race in the smoke
  tests of issue 511. `D2D1_FACTORY_TYPE_MULTI_THREADED` promises synchronisation of "the
  factory and the objects it creates", so the four methods now take `factory->cs` (recursive, a
  bitmap call from inside a locked device-context call stays legal). Measured with
  `scripts/repro-520-bitmap-update-race.c` (8 drawing threads plus one `CopyFromMemory()`
  thread, i686, headless): before, DXVK 3 of 3 runs crashed inside DXVK and wined3d crashed in
  `get_scratch_buffer()` once and hung at the first frame once; after, DXVK 4 of 5 runs of 300
  frames and wined3d 3 of 3 runs of 100 frames completed (the remaining DXVK run was at frame 200
  when the 180 s limit hit, no error).
- **d2d1**: a bitmap larger than the device's texture limit is stored at a reduced size instead of
  failing. On Mesa, which limits textures to 16384 pixels, `CreateBitmap()` and
  `CreateBitmapFromWicBitmap()` returned `E_INVALIDARG` for such a bitmap: the 2x filmstrips of
  Plugin Alliance plug-ins built on VSTGUI (226x22826 for THE OVEN, 418x18200, 400x16800,
  144x18228, report by ptfarina) were never created, VSTGUI makes no second attempt, and knobs,
  meters and LEDs stayed blank. When the texture of the full size cannot be created, a drawable
  bitmap (`D2D1_BITMAP_OPTIONS_NONE`, 8 bits per channel) now goes into a texture reduced to
  16384 pixels along each axis that exceeds them (halved while that fails too), its
  data averaged down; `GetPixelSize()` keeps the full size, and drawing samples with normalised
  coordinates, so the bitmap is drawn at its full size at the resolution of the texture (226x16384
  for 226x22826).
  `CopyFromMemory()` averages into the part of the texture the pixels fall on; `CopyFromBitmap()`
  from or to such a bitmap and its use as input of an effect that reads it back on the CPU return
  `E_NOTIMPL`. Target and CPU-readable bitmaps fail as before, and a device that holds the full
  size keeps it (NVIDIA, 32768). What Windows does on a GPU with a limit of 16384 is not
  measured; the reference VM has only software devices. With `draw.exe`
  (`projects/d2d1-large-bitmap-767`, llvmpipe on `:99`) strips of 226x22826 and 20000x64 with one
  colour per frame, created in each of the three ways and filled whole or frame by frame, draw
  every checked frame in its colour; before, all of them failed with `E_INVALIDARG`. The d2d1 test
  fails on the same lines before and after (issue 767). The reduction first started at the limit
  of the feature level, 8192 for the feature level 10_0 devices d2d1 creates for the render targets
  of a factory: on Intel the 540x32670 knob strip of Fuse Audio Labs Bucket-500 2.2.1 was stored at
  540x8192 and its knobs were blurred (report by manub5, giang17/wine issue 52). With `draw.exe 10`
  (feature level 10_0, llvmpipe) a strip of that size is now stored at 540x16384, and so is the one
  of Bucket-500 2.2.1 on Intel UHD (Mesa 26.2.4), whose knobs are visibly sharper: the difference to
  the NVIDIA picture of the same knob went from an RMSE of 0.029 to 0.014 (measured by manub5)
- **d2d1**: `ID2D1HwndRenderTarget::Resize()` on a multi-threaded factory holds the factory
  lock for the whole call. A resize takes the target off the device context, resizes the swap
  chain (or, on the GDI present path, creates a new bitmap) and sets the new target; the lock
  of issue 511 was taken per call, so between the two `SetTarget()` calls another thread saw
  a context without target and pixel format, and `CreateCompatibleRenderTarget()` without a
  format failed with `D2DERR_UNSUPPORTED_PIXEL_FORMAT`. Measured with
  `scripts/repro-577-hwnd-resize-compatible-target.c` (one thread resizes 2000 times, a second
  one creates 16x16 compatible targets; i686 and x86_64, three runs each): Windows 10 fails
  none of 56,088 to 426,458 creates per run; before the fix 82 to 99.9 % of the creates of a
  run failed with 0x88982f80 in 6 of 6 runs, with it none of 2,170 to 3,533 (issue 578).
  Single-threaded factories are unchanged
- **d2d1**: closing a path no longer hangs when resolving overlapping Bézier control triangles
  reaches a triangle one ULP across. Halving such a triangle rounds every midpoint back onto its
  corners, so the half that stays in place is bitwise identical to the segment, its area stays
  tiny but non-zero, and `d2d_geometry_resolve_beziers()` inserted the same point forever —
  `ID2D1GeometrySink::Close()` never returned and the figure grew without bound (134,268 to
  374,781 vertices in 24 s, every split at the same index). The loop now splits the other segment
  of the pair when the chosen one would not change, and leaves the pair alone when neither would;
  only the exact no-change case counts, so every input the old loop finished takes the same path
  as before. Found with the path fuzzer linked from WineHQ bug 60115 (random closed paths on a
  6x6 grid): 2 hangs in 1,000,000 seeds before, none after;
  the d2d1 tests report the same failures before and after on x86_64 and i386. Related upstream
  report: WineHQ bug 60265 (Affinity Designer 3); the depth limit proposed there for crossing
  curves is a separate change (issue 523).
- **d2d1**: the walks of the fill triangulation end on degenerate paths. With points a few ULPs
  apart and subnormal coordinates the orientation tests contradict each other: the walk that
  removes the edges a new segment crosses (`d2d_cdt_cut_edges()`) went around in a circle and
  grew its edge stack at about 3.5 GB/s (14 GB resident after 4 s), or destroyed an edge twice
  or the edge it connects to next and crashed later; a face walk in `d2d_cdt_fixup()` and the
  edge ring in `d2d_cdt_insert_segment()` never closed. The cut walk now refuses an edge it has
  already collected and the edges the caller still needs, the other walks are bounded by the
  vertex and edge counts, and each case skips the segment like the existing failure paths.
  Measured with a fuzzer of random line paths with such coordinates: 87 failures in 20,000 paths
  before (69 out of memory, 16 hangs, 2 crashes), none in 100,000 after; without subnormal
  coordinates none before or after, and none of the new checks fires on those paths. Vanilla
  Wine 11.0 crashed on 1,340 and hung on 12 of the same 20,000 paths (not analysed further);
  WineHQ bug 60115 reports stack overflows in the same triangulation code for FL Studio + Serum 2.
- **d2d1**: the subdivision of overlapping Bézier control triangles is bounded. Splitting a pair
  separates the triangles only where the curves keep apart; where they cross, or run along each
  other, the halves overlap again at every level, and `d2d_geometry_resolve_beziers()` went on
  until a triangle had rounded down to a point, at a depth of about 25 for coordinates in the
  hundreds. Every split shifts the figure arrays behind it and adds a segment that is tested
  against all earlier ones; WineHQ bug 60265 reports a figure of Affinity Designer 3 with a
  cluster of nodes at nearly the same coordinates growing past 900,000 vertices until the process
  ran out of memory. A pair now stops splitting once either segment has reached depth 8, where a
  piece covers 1/256 of its curve (the bound of the patch attached to that bug), and the segment
  count is capped at 16 times the initial count as a backstop. The overlap left at a crossing is
  at most that piece's control triangle. Measured with the bug's reproducer, a rosette of N
  curves whose control points all lie near the centre: with vanilla's single quadratic per cubic,
  the bound holds at depth 8, 162 segments grow to 2,403 instead of further, and `Close()` takes
  38 ms instead of 51 ms for N = 160 (vanilla Wine 11.0: 23 s); in a 1016x1016 render of the
  N = 80 rosette 74 pixels change (0.007 %, single pixels at crossings). The cubic reproducer as
  attached never reaches depth 8 here (maximum 5) and renders identically; the fork closed it in
  52 ms for N = 320 already before this change, vanilla Wine 11.0 needs 507 s. The fuzzers of
  issues 522 and 523 run 1,000,000 integer and 120,000 float paths without a new failure, and the
  d2d1 tests report the same failures as before on x86_64 and i386.
- **d2d1**: the self-intersection pass no longer reports a crossing where two Bézier pieces run
  along the same line. A cubic whose end point coincides with its last control point, or with
  its start point, runs out along a straight line and folds back over itself (with p0 = p2 = p3
  the curve is p0 + 3t(1 - t)² (p1 - p0)); its quadratic pieces lie on that line over each
  other, and so do those of a second such curve on the same line. In the leaves of
  `d2d_geometry_intersect_bezier_bezier()` the points of two such pieces are rounded onto either
  side of the shared line, and `d2d_point_segments_cross()` reported a crossing in about every
  other leaf: one such cubic became 432 segments, a path of four cubics on one line 2,127, the
  overlap loop split those into 9,333, and the triangulation needed 20 s to insert a constraint
  through the cluster (`d2d_cdt_fixup()` with the exact incircle predicate). A leaf is now skipped
  when either chord runs along the other's line within 1e-6 of the coordinate magnitude, as the
  pass already skips coincident segments and parallel lines; the path keeps its 7 segments and
  closes at once. Found with the float path fuzzer of issue 522 (points on the line through two
  earlier points): the fuzzers run 1,000,000 integer and 120,000 float paths with the same
  results as before (no hang or crash; 152, 1,176 and 5,102 failed `Close()` calls in the three runs, before and after; the 20,000 float paths with Béziers close in 26 s instead of 89 s), the d2d1 tests report the same failures on x86_64 and i386,
  and the rosette, crossing-curve and arrow paths of issue 523 render identically except for
  the join of two petals of the cubic rosette that meet with opposite tangents, which no longer
  counts as a crossing (296 of 1016x1016 pixels, by up to 78 of 255).
- **d2d1**: closing a large path takes time linear in its vertex count where three loops of
  `ID2D1GeometrySink::Close()` were quadratic, for every path. `d2d_cdt_generate_faces()`
  classified every face of the triangulation with `d2d_path_geometry_point_inside()`, a ray
  cast over all figure edges (about 2n casts over n edges); the edges are now bucketed by rows
  of the geometry's y-range once per path and a probe is cast over its row only, with the same
  tests, figure bounds included, and a path whose edges mostly share one row is cast over the
  figures directly as before. The grid loop of `d2d_geometry_intersect_self()` cleared its
  array of tested segments with a `memset` per outer segment (a gigabyte of writes for 32,000
  segments); the array now holds the index of the outer segment that last tested each one.
  `d2d_cdt_insert_segments()` scanned all edges for one leaving the start vertex of every
  figure; the cdt now keeps that edge per vertex, the one with the lowest index as the scan
  found it, maintained where edges get their vertices and are destroyed. The results are the
  same: the renders of 29 paths (the rosettes, crossing curves, fold-back cubics and fuzzer
  reproducers of issues 523 and 526, the issue 458 arrow, polylines, polygons, a grid of 200
  small figures) are hash-identical, the d2d1 tests report the same failures on x86_64 and
  i386, and the fuzzers run 1,000,000 integer and 120,000 float paths with the same results
  (no hang or crash; 152, 1,176 and 5,102 failed `Close()` calls, as before; the integer run takes 349 s instead of 414 s). `Close()` of a 32,000-point polyline spanning its height takes 181 ms instead of
  1,335 ms, a 32,000-gon 63 ms instead of 303 ms, a grid of 1,600 polygons of 20 points 55 ms
  instead of 243 ms; at 4,000 points 2.4, 2.6 and 1.9 ms instead of 26, 16 and 6.5 ms. A
  polyline of 32,000 points along one line stays at 2.8 s: every face's probe still meets every
  edge there (issue 528; a winding propagation over the triangulation would be linear for that
  case too, not done). Two more loops of `Close()` scaled badly on the paths Serum 2 fills per
  frame for its oscillator view zoomed in while MIDI plays (one figure, up to 1.77 million
  vertices, 223 units high and up to 1.8 million wide; the plug-in UI froze for seconds): the
  removal of collinear `LINE` vertices moved the rest of the figure down once per removed
  vertex and now compacts the figure in one pass, and the self-intersection grid, capped at 256
  cells per side, put such a path into one row of 256 cells with thousands of segments each and
  now follows the aspect ratio up to 65,536 cells per side and 2^20 in all. Measured with a probe
  in `Close()` in Serum: per million vertices 6.6 s before (5.4 s of it in the intersection
  search), 1.1 s after (0.09 s), the longest `Close()` 14.4 s before, 1.0 s after. What was
  left was the triangulation of the whole path, most of it outside the target, so the view
  still stalled while MIDI played; a probe in Serum then showed the second half of the stall in
  `EndFigure()`, which built the stroke outline of the figure (four vertices and two faces per
  segment: 722 ms and 480 MB for 5.25 million vertices per frame) for a path that is never
  stroked. Both now follow what Windows does, tessellating when it draws: a figure of 16,384
  vertices or more without curves leaves `EndFigure()` without an outline, and the outline of
  the path is built when it is first stroked; a path of that many vertices without curves leaves
  `Close()` without a fill, and its first fill clips the figures (Sutherland-Hodgman) to the
  target of that fill mapped into geometry space with a 4 px margin for the antialiasing ramps
  and runs the self-intersection pass and the triangulation on that part only. A later fill
  that shows a part outside that clip tessellates again, a fill whose clip holds the whole path
  tessellates it whole once. The figures of the path stay as the application built them
  (`Stream()`, `FillContainsPoint()`, dashed strokes), transformed and group geometries reach
  the fill and the outline through the path they wrap, `Tessellate()` and `ComputeArea()` take
  the whole path, and `WINE_D2D_LAZY_GEOMETRY=0` restores the old order (issue 572). In Serum
  at the strongest zoom the per-frame cost in d2d1 for 5.25 million vertices goes from about
  900 ms (outline 722, replay of the segments 83, `Close()` 23, clipped fill up to 50) to about
  160 ms, of which the clipped fill tessellates about 900 vertices; the mid-zoom paths of
  46,000-58,000 vertices, which the 65,536 threshold of the first version still triangulated
  whole in `Close()` at 50-63 ms per frame, are clipped too. `scripts/repro-572-close-collinear.c`
  (workspace): a wave of 2 x 400,000 points over 1,000,000 x 223 units filled into a 1024 x 256
  target closes in 1.5 ms instead of 1,228 ms and fills in 5-15 ms instead of 134-292 ms; 2 x
  32,000 points with a collinear return close in 35 ms instead of 185-316 ms. The clipped fill
  is also the correct one: the faces of a mesh index its vertices with 16 bits (`struct
  d2d_face`, `DXGI_FORMAT_R16_UINT`, as upstream), so the whole-path tessellation of 800,000
  vertices drew wrong triangles from the 65,537th vertex on, kinks along the top edge of that
  wave and, with the view shifted by 500,000 units, nothing at all; the clipped fill stays below
  the limit. Strokes of figures of 16,384 segments or more hit the same limit in their outline,
  before and after this change (issue 575). Below the threshold nothing changes: the lazy
  outline renders pixel-identical to the one built in `EndFigure()` (checked with the threshold
  at 2,048 on strokes of 4,000 and 16,000 vertices), the images of issues 444 and 449 are
  pixel-identical, the d2d1 tests unchanged on x86_64 and i386.
- **d2d1**: closing a path with thousands of Bézier pieces no longer tests every pair of them
  for overlapping control triangles. `d2d_geometry_resolve_beziers()` started again at the first
  piece for each piece and walked the vertex types of the figures to the next, so the pass grew
  with the square of the number of pieces; a second loop, which counts the members of each group
  of coincident pieces in `d2d_geometry_shared_bezier_caps()`, walked to the end of the sorted
  array once per group. Minimal Audio Current 2.4.1 fills, in the tap display of its Cluster
  Delay (preset "Leslied"), thirty-two paths per frame in two groups of sixteen, eight of each
  group holding the rounded rectangles of all taps so far, up to 320 figures and 3,384
  quadratic pieces: its editor ran
  at 4.3-6.5 fps in REAPER with the main thread at 96-100 %, 87 % of that thread's samples in
  d2d1 and about 60 % of those in the pair pass (issue 609). Two control triangles whose bounds
  are apart do not overlap, and both halves of a split lie within the triangle that was split,
  so a pair that is apart stays apart: the pass now keeps the pieces in a list with their
  position and bounds, enters them into the grid of the self-intersection pass and tests a
  piece against the earlier pieces that share a cell with it, in the order of the full pass
  (paths of fewer than 32 pieces walk the list, a piece with a coordinate that is not finite is
  tested against all others, the cells grow until the entries are at most 16 per piece). The
  member loop stops at the tolerance within which the groups were formed. The results are the
  same: a probe build ran the old and the new code on the same figures and compared them byte
  for byte, with no difference: vertices, vertex types and control points after the pair pass
  in 3,936 closes of 100 pieces or more in Current and in more than 300,000 paths of the two
  geometry fuzzers, the pieces that get a curve triangle in 3,200 closes and 160,000 paths.
  The renders of the test paths are pixel-identical, the d2d1 tests fail at the same 30 places
  on x86_64 and i386, and the fuzzers run 100,000 float and 100,000 integer paths without a
  hang, a crash or a failed `Close()`. On Current's paths the pair pass takes 1.6 ms instead
  of 53 ms for 3,000-3,499 pieces; a path of 320 overlapping rounded rectangles
  (`scripts/repro-609-roundrect-bars.py`, workspace) closes in 12.9 ms instead of 52.4 ms, one
  of 1,280 in 325 ms instead of 2.1 s. Current's editor runs at 10.6-12.6 fps with that preset;
  what is left of the frame is spread over the fill antialiasing mesh, the faces of the
  triangulation and the triangulation itself, not addressed here.
- **d2d1**: closing and filling a path of hundreds of small figures looks only at the figures
  near a point, and the edge map of the fill antialiasing spreads its keys. After the pair pass
  of issue 609 the frame of Minimal Audio Current's Cluster Delay tap display (thirty-two paths
  per frame, up to 320 rounded rectangles each) was spread over three places that scaled with
  the number of figures or suffered from it (issue 610). The classification of the faces of
  the triangulation and the test of each Bézier control point in
  `d2d_geometry_resolve_beziers()` skip a figure whose bounds do not hold the probe, but looked
  at every figure to find that out; the figures, and the runs of a figure's edges in each row of
  the edge table, are now sorted by the left side of their bounds with the greatest right side
  so far, a binary search finds the last one that starts at or left of the probe, and the walk
  back ends where that greatest right side lies left of it. Every figure visited gets the same
  bounds test and edge loop as before and the crossings are summed, so the result is the same;
  the index is rebuilt when an inserted control point grows the bounds of a figure, and paths
  of fewer than 16 figures keep the walk over all figures.
  `d2d_device_context_fill_aa_expand()` looks every edge of the fill mesh up in an
  open-addressing map keyed by `(lo << 32) + hi + 1`; the search started at the key modulo the
  map size, and the search loops of the first two passes alone were 10 % of the time in d2d1.
  It now starts at the upper half of the product of the key and 2^64 / phi, scaled to the map
  size; the map is only read by key, so the mesh is the same. A probe build computed old and
  new results side by side: no difference in 24,000 fill meshes of that view (and 116,000 of
  another), in every face and control point probe of about 40 s of each view, and in 400,000
  paths of the geometry fuzzers. The renders of the test paths are pixel-identical, the d2d1
  tests fail at the same 30 places on x86_64 and i386, the fuzzers run 300,000 paths without a
  hang, a crash or a failed `Close()`. In 15-s profiles of the REAPER main thread the fill
  antialiasing mesh goes from 2,058 to 1,079 samples, the face classification from 1,925 to
  683 (plus 304 for the row table with its runs), the control point test from 562 to about
  370; a path of 1,280 overlapping rounded rectangles closes in 166 ms instead of 325 ms, one
  of 320 in 10.6 ms instead of 12.9 ms. Current's editor runs at 12.5-14.7 fps with that
  preset (10.6-12.6 before, 4.3-6.5 before issue 609); what is left is mostly the constrained
  Delaunay triangulation of the paths, 44 % of the time in d2d1, with no local fix.
- **d2d1**: a path of many figures is closed by its groups of figures that lie apart, not as
  one triangulation. `Close()` ran self-intersection, the overlap of control triangles and the
  constrained Delaunay triangulation over the whole path, so the triangulation spanned the gaps
  between the figures: it merged them across the gaps, built and classified the faces there and
  threw them away. In a 30-s capture of the sink input of Minimal Audio Current's Cluster Delay
  tap display (preset "Leslied", thirty-two paths of 28 to 320 rounded rectangles per frame)
  77 % of the figures overlap no other figure with their bounds and the largest group has ten
  (issue 610). Figures whose bounds lie apart cannot cross, share a curve segment or contain
  each other; they are now grouped by their bounds (control points included, with a margin of
  the tolerance within which two curve segments count as the same), each group goes through
  the steps as a path of its own, and the fills are appended. The self-intersection pass tests
  the segment pairs it tests on the whole path, so the figures come out the same. Paths of
  fewer than 16 figures are closed whole as before, `WINE_D2D_FILL_GROUPS=0` does that for
  every path. Two sort orders that left ties to chance (coincident curve segments with the
  same x, crossings at the same parameter) are fixed first, without which the same figures
  gave different curve triangles depending on the path around them; and the duplicate fill
  vertices are removed in one pass instead of moving the array for each (1,280 overlapping
  rounded rectangles close in 129 ms instead of 165 ms). The result is not the same triangles:
  a probe build closed all 21,432 paths of the capture both ways, and the figures, fill
  vertices and curve triangles are identical byte for byte, while the triangles differ in 8,339
  of the 9,306 paths closed by groups, where the Delaunay criterion has no preference and in
  which slivers along the outline count as inside. The filled area differs by 2e-8 in the
  median and 3.5e-4 at most, relative; rendered at eight times the size, the 32 paths of a
  frame differ in 650 pixels altogether. On random paths of degenerate figures in 2 to 12
  clusters, sampled against the winding numbers of their input, the groups fill 956,318 of 94
  million sample points wrongly and the whole path 1,461,210. The d2d1 tests fail at the same
  30 places on x86_64 and i386; 350,000 paths of the three geometry fuzzers (one of them new,
  for clusters of figures) close without a hang, a crash or a failed `Close()`. Closing the
  paths of twelve captured frames takes 45.0 ms per frame instead of 70.5 ms; Current's editor
  runs at 15.8-17.3 fps with that preset, 13.1-14.7 with the switch off in the same session
  (REAPER main thread at 84 % of a core both times). The largest single item left in d2d1 is
  the fill antialiasing mesh.
- **d2d1**: two curve segments count as the same curve only within a thousandth of their
  size. The test that spares identical arcs the intersection pass and the splitting of their
  control triangles, and gives them one curve triangle or none (the stroke caps JUCE puts into
  two figures of a path), compared their points within 1e-4 of the coordinate, 0.0256 at x 256.
  The two sides of a figure thinner than that passed it as well, and so did the neighbouring
  pieces of a curve that was split down to that size. In Minimal Audio Current's Cluster Delay
  tap display a bar 2 wide and 0.036 high at x 254 was filled without its two ends and with a
  triangle that reached the bar above it (visible 300 times enlarged): the first and the last
  point of the figure lie one float apart, the two arcs at each tip counted as an arc and its
  reverse and were left unsplit, their chords crossed, and the triangulation cut one constraint
  with the other. Moved to x 1254 the bars lost all their curve triangles and a tenth of their
  area (issue 611). The points now also have to lie within a thousandth of the size of the
  smaller segment; two control triangles that are both no larger than the tolerance are still
  not split against each other, which the old test did on the side. The search for the members
  of a group of coincident segments looked within 1e-4 of x where the point test allows 1e-4 of
  the larger of x and y: a pill at x 7 to 19, y 17 to 23 and its reverse moved by 0.001 fill
  nothing but slivers, and the curve triangles of one cap were filled; it uses the tolerance
  of the point test now. Sampled against the winding numbers of the input, the fill of 64 paths
  of two captured frames of Current is wrong at 376 of 1.74 million points instead of 5,970,
  that of 600 random paths of thin and stacked rounded rectangles at 2,020 of 799,488 instead
  of 8,065. Closing the paths of twelve captured frames takes 47.2 ms per frame instead of
  43.2 ms, with 16 % more curve triangles, the arrow icon of issue 458 2.3 ms instead of
  1.8 ms; paths of 4,000 glyph or polygon segments take what they took. The d2d1 tests fail at
  the same 30 places on x86_64 and i386; 100,000 paths of the three geometry fuzzers close
  without a hang or a failed `Close()`.
- **d2d1**: a convex figure that stands alone is filled with a fan. `Close()` took every path
  through the self-intersection pass, the overlap pass of the control triangles and the
  constrained Delaunay triangulation, although a convex figure has nothing for them to find:
  its segments do not cross, its control triangles lie outside its chords next to each other,
  and no triangulation has to find out which side of an edge is inside. In Minimal Audio
  Current's Cluster Delay tap display 1,710 of the 3,024 rounded rectangles of a frame stand
  alone once the paths are closed by their groups, and closing them took 15.2 ms of the
  46.6 ms of a frame (issue 614). A path of one figure, and a group of one figure of a larger
  path, is now tested for convexity and filled with a fan around the mean of its vertices, one
  triangle per edge, plus the curve triangle of every curve segment; the figure is left as it
  is. The test uses the exact orientation predicate and is strict: the outline turns the same
  way from every edge to the next and goes around once, the mean of the vertices lies inside
  every edge, and every control point lies outside its own chord and not outside the two
  neighbouring edges. A line of a float or two does not count as an edge: in 18 % of the
  figures the corners take up the whole height of the rounded rectangle and the straight side
  left between them comes out one float long and pointing backwards. What fails the test
  goes through the steps as before, as do polygons of three or four vertices;
  `WINE_D2D_FILL_FAN=0` disables the fan. A probe build closed every figure the fan fills the
  old way as well: on the 384 paths of twelve captured frames the fan fills all 20,522 figures
  that stand alone, and for the 16,865 without a line of one float the figure after `Close()`
  and the curve triangles are the same byte for byte; the 3,657 others came out of the old way
  with 18 to 40 vertices instead of 10 and 16 to 38 curve triangles instead of 8. Sampled
  against the winding numbers of the input, the fill of the 384 paths is wrong at 2,370 of
  10.45 million points instead of 2,371, that of 3,000 random paths of one convex or nearly
  convex figure at 45,431 of 13.8 million instead of 46,801. Rendered in original size, the 32
  paths of a frame differ in 2,226 of 627,768 pixels; against the coverage computed from the
  input the old way is off by more than 64 of 255 in 41 of them and the fan in 10, because at
  a bar with sides of one float the old way left out whole pixels of the edge (0 drawn for a
  coverage of 93 to 109). The sum of the errors over those pixels is 29,403 with the fan and
  27,830 without: a triangle antialiases its own edge only, and the fan divides two pieces of
  a cap along a line to the centre of the bar, so the pixels beside it come out up to 23 of
  255 too bright. Sixteen rounded rectangles, pills, ellipses and a hexagon are closer to a
  rendering sixteen times the size scaled down than before (sum of the errors 1,598 instead
  of 1,923 in original size), a 64-gon 113 instead of 4,239. Closing the paths of the twelve
  frames takes 35.5-36.0 ms per frame instead of 49.0-49.7 ms; a rounded rectangle, an
  ellipse or a pill as a path of its own closes in less than 0.5 µs instead of 3-7 µs, faster
  than the fill cache finds it, which such a path no longer enters. The d2d1 tests fail at
  the same 26 lines on x86_64 and i386; 350,000 paths of the three geometry fuzzers close
  without a hang, a crash or a failed `Close()`. Current's editor in REAPER (project state of
  issue 610, Direct2D renderer) runs at 17.1-18.7 fps, mean 17.9, and at 14.5-16.6, mean
  15.6, with the switch off in the same binary (two runs of 30 s each, in turn); the REAPER
  main thread takes 77 % of a core instead of 83-84 %.
- **d2d1**: the triangles of a fan know the neighbouring outline edges in the fill
  antialiasing. Every triangle of the fill mesh is antialiased against its own outline edges:
  each of its three weights is linear over the triangle, the pixel shader turns it into a
  distance in pixels and takes the smallest coverage, and the weight of an edge inside the
  fill was a constant. An outline edge of the next triangle that passes a pixel within half a
  pixel was not seen. The fan of the entry above divides two pieces of a cap of a narrow bar
  along a line to the centre of the bar, nearly parallel to them: in a bar 2 wide and 7.6
  high of Minimal Audio Current's tap display the two pixels below the upper cap came out at
  255 and the two above the lower cap at 247, for 244 and 224 in a rendering sixteen times
  the size scaled down (issue 616). The weight of an interior edge now carries the distance
  to the line of the outline edge that meets the triangle's own at their common vertex, the
  tangent at that vertex for the chord of a curve, where the outline turns towards the fill
  there and the triangle lies on the inner side of the line; shader and vertex layout are
  unchanged. Only the triangles of a fan get it: applied to all triangles the weights
  darkened single pixels of glyph paths (22 of 422 changed pixels more than 16 of 255
  worse, 163 drawn for a coverage of 254), and with the fan rule 450 glyphs are
  pixel-identical. `WINE_D2D_FILL_AA_NEIGHBOURS=0` disables the weights. The four pixels of
  the bar come out at 253 and 235. Sum of the errors against the scaled-down rendering, in
  original size: 129 bars of the capture 8,603 instead of 10,303 (8,817 without the fan),
  sixteen rounded rectangles, pills, ellipses, a hexagon and a 64-gon 1,534 instead of 1,710.
  Against the coverage computed from the input the 32 paths of a captured frame change in
  1,521 pixels, 1,482 of them closer to it and 39 further away by at most 8 of 255; the sum
  of the errors falls from 23,034 to 15,553, and against the same paths closed without the
  fan it is 30,923 for 36,831 over 2,815 pixels. Building the meshes of twelve frames takes
  164 ms instead of 158 ms; Current's editor in REAPER runs at 17.4-17.5 fps with the weights
  and at 17.6 without. The d2d1 tests fail at the same 26 lines on x86_64 and i386.
- **d2d1**: a part of a fill thinner than a pixel is drawn by the area it covers of each
  pixel. The coverage of a fragment of the fill mesh is the smallest of the areas the outline
  edges of its triangle leave of the pixel, each taken as if it were the only edge; two
  edges on opposite sides of a figure that pass through the same pixel leave less than
  either. In Minimal Audio Current's tap display a bar 2 wide and 0.09 high, whose long
  edges lie 0.03 and 0.06 from the pixel centre, came out at 134 of 255 for a coverage of 21,
  and a second bar 0.045 high, 0.1 below that centre, added 102 for 10 through the skirt of
  its upper edge: the two pixels they share were drawn at 182 and 181 for 31 and 21
  (issue 615). The connected parts of the fill mesh that lie within a strip 1.5 pixels wide
  are now clipped to the pixels they touch, triangle by triangle, and drawn as one quad per
  pixel in place of their triangles and skirts; the weight of the quad rises by 1 from left
  to right and is the area less a half at the centre, which the pixel shader turns into
  that area, so shaders and vertex layout are unchanged. The curve triangles along such a
  part are added as their curves cut into chords and left out of the curve pass, and a
  pixel that several such parts of one fill reach is drawn once with the sum. A curve
  triangle belongs to the part both ends of its curve lie on, the neighbouring vertex
  standing for one the triangulation left out of the mesh a float or two away; if a curve
  triangle that is drawn cannot be assigned, no part of the fill is drawn this way.
  `WINE_D2D_FILL_AA_THIN=0` disables it, and the 384 paths of twelve captured frames then
  render pixel for pixel as before. The two pixels come out at 30 and 18; the path they
  belong to sums to 9,488 grey values for 9,358 (15,613 before) with no pixel more than 64
  too bright (40 before). Over the 384 paths 47,643 pixels change: against the coverage at
  16 by 128 points per pixel the sum of the errors is 89,801 for 1,034,007, 45,060 pixels
  are closer and 2,583 farther, and 1 pixel is more than 64 too bright for 2,136. 2,087
  figures of those frames below 1.6 high, each on its own, against the areas computed from
  the input: 12,373 for 131,528. 600 paths of thin and stacked rounded rectangles: 12,338
  for 347,510; 1,000 paths of one convex figure: 6,636 for 164,491; 270 glyphs of DejaVu
  Sans at 6, 9 and 13 pixels: 417 for 7,995 at 396 pixels. Where the new value is farther
  from the coverage, a second figure reaches into the pixel whose share is not drawn (a
  bar 2 wide and 2.4 high leaves a pixel beside the flank of its cap at 0 for a coverage
  of 61, before and after), which the excess of the thin figure had made up for. Left as
  they are: parts of more than 256 vertices or 256 pixels, such as a line thinner than a
  pixel and longer than that. On the NVIDIA card the pixels differ from llvmpipe by 2 of
  255 at most, and filling the 32 paths of a frame takes 20.1 to 20.2 ms at best for 20.0
  to 20.9. The d2d1 tests fail at the same lines before and after on x86_64 (30 failures),
  and at those lines on i386.
- **d2d1**: the wedge between the two skirts of a Bézier curve triangle is filled at its
  control point. A curve triangle whose control point lies outside the fill gets a skirt
  across each of its two control edges, so that the antialiasing ramp carries on past the
  curve where the triangle is thinner than the ramp. Each skirt reaches outward at a right
  angle to its own edge, and the edges turn at the control point by as much as the curve
  piece does: the wedge between the skirts belonged to neither. Next to a curve piece
  smaller than a pixel the control point lies within the ramp (0.08 pixels outside the
  curve for a corner of radius 1), and a pixel whose centre fell into the wedge was not
  drawn: beside the cap of a bar 2 wide and 2.44 high in Minimal Audio Current's tap
  display a pixel came out at 0 of 255 for a coverage of 61 (issue 619). The wedge is now
  closed with a fan of up to four triangles around the control point, as far out as the
  skirts reach. The fan starts and ends on the outer vertices of the two skirts, so that
  the rasteriser gives a pixel centre on a common edge to one triangle (with edges that
  merely ran along those of the skirts a pixel was drawn twice, 157 for a coverage of 93).
  Its texture coordinates do not continue the mapping of the triangle: the shader takes
  the implicit function over the length of its gradient for the distance, which several
  lengths of a small triangle away from it is half the distance and less (55 drawn in a
  pixel the figure does not reach). With u = 0 the function is a plane, and each triangle
  of the fan carries the distance from the tangent of the circle of curvature the curve has
  halfway along, at the point of the circle the triangle faces. A triangle that holds no
  pixel centre is left out, and so is the fan where the curve is more than 0.75 pixels from
  the control point. The triangles of an arc get none, their corner lies 0.41 radii outside
  the curve: `FillEllipse()` and `FillRoundedRectangle()` render as before.
  `WINE_D2D_CURVE_CORNERS=0` leaves the wedge open, and the 384 paths of twelve captured
  frames then render pixel for pixel as before. The pixel comes out at 71. Over the 384
  paths in original size 18,998 pixels change: against the coverage at 16 by 128 points per
  pixel the sum of the errors is 60,685 for 289,525, 14,630 pixels are closer and 3,768
  farther (125 of them by more than 4, 7 by more than 16), 2 pixels are more than 64 off
  for 385 and 14 more than 32 too dark for 2,832. At 150 %: 36,891 for 255,535 at 14,990
  pixels, none more than 64 off for 389. 1,072 figures of those frames, each on its own:
  4,330 for 13,694 at 2,210 pixels, none farther by more than 4. 270 glyphs of DejaVu Sans
  at 6, 9 and 13 pixels: 430 for 1,393 at 52 pixels, at twice the size 53 for 638 at 33.
  Ellipses of four `ArcSegment`s with radii from 1 to 3: 52 for 521 at 36 pixels. The rings,
  discs and mixed shapes of the curve edge test program are pixel-identical. In the two
  pixels that are farther by more than 32 the old value was drawn by a second primitive (55
  became 111 for a coverage of 57); the figure beside the first has a line of one float
  between two corner curves, the case of issue 620. On the NVIDIA card the twelve frames
  give 59,521 for 289,344, and filling the 32 paths of a frame takes 20.5 to 21.1 ms at
  best for 20.0 to 20.3 with the switch off in the same binary. The d2d1 tests fail at the
  same 26 lines with the switch on and off, on x86_64 and i386.
- **d2d1**: the seam of a curve that ends on a fill vertex left out of the mesh is
  recognised. The fill antialiasing looks up the corners of every curve triangle among the
  fill vertices and marks the mesh edge between two of them as a seam: the curve triangle
  is drawn on top of it and antialiases itself, so the edge gets no skirt. A vertex a float
  or two from another one can be left out of the mesh, the outline then runs through the
  other; rounded rectangles have such lines where two corners take up a whole side, and so
  has a figure closed by its last segment a float away from its start. A curve that ended
  on the vertex left out was looked up with an edge no face has, the seam stayed unmarked,
  and the edge got a skirt in addition to the curve triangle (issue 620). The corners are
  now looked up as the neighbouring vertex that is in the mesh, as the assignment of curve
  triangles to the thin parts of a fill does. Since the entry above a pixel there was drawn
  by the fan and by that skirt: beside the cap of a bar 2 wide and 1.26 high of Minimal
  Audio Current's tap display 111 of 255 for a coverage of 56, now 72. The 384 paths of
  twelve captured frames in original size change in 51 pixels: against the coverage at 16
  by 128 points per pixel the sum of the errors is 711 for 1,743, 40 pixels are closer and
  11 farther (2 by more than 16, none by more than 32), none is more than 64 off for 10. At
  150 %: 1,775 for 4,419 at 138 pixels, none more than 64 off for 18. Single figures of
  those frames, glyphs, large shapes and small arcs render pixel for pixel as before. Where
  the new value is farther, the skirt had made up for something else: two figures a
  fiftieth of a pixel apart share a pixel and are blended, not added (211 became 180 for a
  coverage of 222), or the pixel lies beside a cap, where the ramp of a curve this small is
  brighter than its area. The d2d1 tests fail at the same 26 lines on x86_64 and i386.
- **d2d1**: a pill from `FillRoundedRectangle()`, a rounded rectangle whose corners take up a
  whole side, no longer has dark pixels inside the figure. The fill of a rounded rectangle has
  eight vertices on its straight edges, and where two corners take up a whole side the two
  vertices on that side are the same point. The fill antialiasing finds the mesh edge an arc
  runs along by the positions of its two ends and found the first of the two vertices; the
  chord of the arc that starts on the second one stayed unmarked and was taken for a piece of
  the outline, so the fill ramped down towards it inside the figure, and the face without an
  area on the opposite side put a skirt on top of the arc (issue 632). The faces now take one
  vertex for both and a face without an area is dropped; two such vertices a float or two
  apart are put on the same point. A pill of 7.5 by 7.32 with radii 3 and 3.66 had two pixels
  inside the figure at 133 and 177 of 255, now 255. Of 80 small pills 26 had a pixel inside
  the figure more than 32 too dark, none has now; over the 345 pixels that change the sum of
  the errors against the area coverage falls from 9,131 to 2,262, and the largest errors at a
  radius of 3 are +19 and -4 for +59 and -122. Pills whose corners take up the whole width,
  rounded rectangles that are an ellipse and those with radii above half of both sides gain
  as much (8,807 to 1,593, 14,310 to 3,565 and 15,008 to 2,733 over 48 shapes each). Rounded
  rectangles whose corners are smaller than the sides, the same pill as a path, `FillEllipse()`
  and ellipses as paths render pixel for pixel as before. The d2d1 tests fail at the same 26
  lines on x86_64 and i386.
- **d2d1**: the wedge between the skirts of two curve triangles is filled at the point their
  curves share. Each skirt ends on the normal of its own control edge through the end point of
  the curve; where the tangent turns in that point the two normals differ, and on the outside
  of the turn a wedge that wide belonged to neither skirt, so a pixel centre in it got no
  coverage (issue 633). The quadratic pieces arc segments and cubics are cut into do not meet
  at the same tangent: those of an ellipse of four arc segments with radii 3 and 3.66 turn by
  1.3 degrees where two segments meet, and with its centre on a pixel centre the pixel beside
  its right point came out at 0 of 255 for a coverage of 126, now 126. The wedge is filled
  with one triangle between the common point and the outer vertices of the two skirts, which
  carries the distance from the tangent there, moved inward by 1/24 of the curvature; a
  triangle that holds no pixel centre is left out, and a turn of more than a sixteenth counts
  as a corner and is left alone. `WINE_D2D_CURVE_JOINTS=0` leaves the wedges open. The 384
  paths of twelve captured frames of Minimal Audio Current's tap display change in 357 pixels
  in original size, every one of them closer to the coverage: the sum of the errors is 1,378
  for 13,998, none is more than 64 off for 47 (a dot with radii 1 and 1.84 had the pixel
  beside its right point at 0 for 112, now 111). At 150 %: 730 pixels, 2,147 for 39,173, none
  more than 64 off for 260. Single figures of those frames, glyphs, large shapes,
  `FillEllipse()` and `FillRoundedRectangle()` render pixel for pixel as with the switch off,
  the d2d1 tests fail at the same 26 lines on x86_64 and i386, and filling the 32 paths of a
  frame takes 20.4 ms at best for 20.5 with the switch off. Not covered: the same wedge
  between the skirts of two straight outline edges, at the corners of the polygon a path of
  very small arcs is drawn as.
- **d2d1**: the wedge between the skirts of two straight outline edges is filled at a corner of
  the fill. Every straight outline edge gets a skirt for its antialiasing ramp, at a right angle
  to the edge; where two edges meet in a corner that points outward the skirts end on different
  normals, and a pixel centre in the wedge between them got no coverage (issue 635). Next to a
  right angle that is a quarter of a pixel at most, next to the corners of a polygon that stands
  for a curve close to a half: a 24-gon of radius 6 had the pixel beside a corner at 0 of 255
  for a coverage of 119, and a path of very small arcs, whose pieces are filled as their chords,
  had the pixel below a pill with radii 1 and 1.22 at 0 for 113. The wedge is filled with one
  triangle between the corner and the outer vertices of the two skirts; it carries the distance
  from the line through the corner, moved inward by what the outline falls back from it over the
  width of a pixel. A straight edge that meets a curve gets the same triangle towards the skirt
  of the curve triangle (0 for 102 above a pill with radii 3 and 3.66). A turn of more than 143
  degrees is left alone, and `WINE_D2D_FILL_AA_CORNERS=0` leaves all the wedges open. Regular
  polygons of 3 to 24 sides and a star at radii 1.5 to 6 change in 269 pixels: the sum of the
  errors against the area coverage is 1,168 for 7,203, and no pixel is drawn 0 for a coverage
  above 32, for 82. Pills as paths: largest errors towards dark -4 for -113. Glyphs of DejaVu
  Sans at 6 to 13 pixels: 1,149 for 2,281 over 136 pixels. Single figures of twelve captured
  frames of Minimal Audio Current's tap display: 16 pixels, all closer. Those frames as a whole
  change in 758 pixels, 7,499 for 23,421, 4 more than 64 off for 69; 175 of the pixels are
  farther from the coverage, 169 of them within reach of more than one figure of their path:
  where figures overlap, the outline of their union is jagged below the size of a pixel, and
  the skirts and the new triangles of its tiny edges lie on top of each other (four dots that
  cover 60 of a pixel together came out at 107; 28 pixels are more than 32 too bright for 8;
  see the entry on the dents of the outline below). Large shapes, `FillEllipse()` and
  `FillRoundedRectangle()` render as before, the d2d1 tests fail at the same 26 lines on x86_64
  and i386, and filling the 32 paths of a frame takes 21.1 ms at best for 20.6 with the switch
  off.
- **d2d1**: the fill antialiasing bridges the dents of the outline. The skirts of two straight
  outline edges that meet in a corner pointing inward overlap beyond it; next to a deep corner
  that is close to what the two edges cover together, but where the outline is merely jagged
  below the size of a pixel the skirts of edges a hundredth of a pixel long fan out in every
  direction and lie on top of each other. The union of figures that overlap with almost the
  same border has such an outline: four dots of Minimal Audio Current's tap display on one
  baseline that cover 60 of 255 of a pixel came out at 107, now 76 (issue 637). A vertex at
  which the outline turns inward is left out of the outline the skirts are made for while it
  lies within 1/16 of a pixel behind the line between its neighbours, and the triangle in
  between carries the ramp of the new skirt up to the fill; at a shallow inward corner that
  remains, the two skirts end on the line halfway between their normals. Slots between two
  figures stay. `WINE_D2D_FILL_AA_BRIDGES=0` keeps every vertex. Bottom edges in steps of
  1/64 to 1/8 pixel change in 90 pixels, the sum of the errors against the coverage is 1,360
  for 2,866; polygons with a polygon for a hole 134 for 228. The 384 paths of twelve captured
  frames of the tap display change in 759 pixels: 13,486 for 16,922, 9 pixels more than 64
  off for 59. Glyphs change in 56 pixels (458 for 536); polygons, pills, large shapes and
  single figures of the frames in none. The d2d1 tests fail at the same 26 lines on x86_64 and
  i386, and filling the 32 paths of a frame takes 21.3 ms at best for 21.2 with the switch
  off. Over every pixel of the paths with overlapping figures the sum of the errors hardly
  moves (788,249 for 789,235): most pixels that are too bright there are drawn by a face of
  the mesh that does not know the outline edge of the face next to it, and three of the four
  pixels of the issue stay where they were (190 for a coverage of 55, the skirt of a curve
  triangle that lies inside the union).
- **d2d1**: the faces of the fill mesh take the outline edges at their corners. A triangle of
  the fill mesh was antialiased against its own outline edges, and one of a fan against those
  next to its own as well; a face of the triangulation that touches the outline in a corner
  only had none, and every pixel centre in it was drawn at full coverage however close to the
  outline. Five pixels along the side of a bar in a frame of Minimal Audio Current's tap
  display came out at 255 for a coverage of 151 (issue 638), and a pixel next to the short
  straight side of a small rounded rectangle at 234 for 175 (issue 636). A face now takes,
  for the weights its own edges leave unused, the half planes of the outline edges that end
  in its corners -- only where the fill of the edge lies on the side of the face and the
  outline, followed from the corner in both directions, stays inside the half plane for as
  far as the face reaches along the line within a pixel of it; where the outline folds back
  along the line, as around a slot between two figures, the edge is not taken.
  `WINE_D2D_FILL_AA_FACES=0` leaves the faces with their own edges. The 384 paths of twelve
  captured frames of the tap display change in 5,969 pixels: the sum of the errors against
  the coverage is 49,168 for 113,999, 2 pixels are more than 64 of 255 off for 229 and 187
  more than 32 for 1,011; 448 pixels are farther from the coverage, by 3,137 in all, 363 of
  them within reach of more than one figure, and 53 are more than 32 too dark for 24. Over
  every pixel of the 96 paths with overlapping figures: 769,674 for 788,249. Single figures
  of the frames 5,892 for 9,454 over 581 pixels; glyphs of DejaVu Sans at 6 to 13 pixels
  2,029 for 5,554 over 199 pixels, at 11 to 24 pixels 1,385 for 7,991 over 420; standing
  pills 101 for 604, largest error +25 for +59, and the four pixels of issue 636 at their
  coverage; small arcs 119 for 208. Regular polygons and large shapes do not change. The d2d1
  tests fail at the same 26 lines on x86_64 and i386, and filling the 32 paths of a frame
  takes 23.3 ms at best for 22.0 with the switch off.
- **d2d1**: the corner bound at a corner of the outline that points inward is taken from the
  half planes of its two outline edges. A face of the fill mesh that touches the outline in a
  corner only, without a half plane of an outline edge near it, was limited by the distance to
  that corner, as if an edge ran through it at a right angle to the pixel. At a corner that
  points inward that is wrong both ways: the fill reaches around the corner, and the two pixels
  at the inner corners of an "M" of DejaVu Sans at 6 pixels came out at 150 of 255 for a
  coverage of 238; beside one of the two edges the distance to the corner is larger than to the
  edge, and the pixel beside the stem of a "T" at 24 pixels right under its bar came out at 252
  for 143 (issue 637). The pixel shader now takes 1 minus the area of the notch in the pixel,
  the part outside both half planes, from the parts outside each, blended by the angle between
  the two normals; a curve counts with its tangent, the model holds as far as both edges stay
  within an eighth of a pixel of their lines, and corners with an edge shorter than 0.15 pixels
  or a turn below 15 degrees keep the plain bound. The two normals and that reach travel in the
  bits of `corner_on`, so the vertex keeps its size. `WINE_D2D_FILL_AA_NOTCHES=0` keeps the
  plain bound. The 384 paths of twelve captured frames of Minimal Audio Current's tap display
  change in 1,196 pixels: the sum of the errors against the coverage is 10,702 for 24,720, 6
  pixels are more than 64 off for 45 and 62 more than 32 for 290; at 150 % 18,819 for 36,813.
  Over every pixel of the 96 paths with overlapping figures 765,483 for 769,674. Glyphs of
  DejaVu Sans at 6 to 13 pixels 2,453 for 7,380 over 299 pixels, at 11 to 24 pixels 1,615 for
  9,067 over 593, none more than 64 off for 19 and 27; regular polygons and stars 788 for
  1,298, all in the stars; two star shapes 84 for 41 over 57 pixels, none more than 16 off.
  Single figures, pills, small arcs and the curve test images do not change. The d2d1 tests
  fail at the same 26 lines on x86_64 and i386, and filling the 32 paths of a frame takes
  23.2 ms at best for 22.5 with the switch off.
- **d2d1**: an outline edge of a face that ends at a corner that points inward gives way to the
  notch near that corner. A face ramps down towards its own outline edges as if each went on
  beyond its ends; where an edge ends at a notch the outline turns into the fill, and the pixel
  at an inner corner of a "+" of DejaVu Sans at 13 pixels came out at 154 of 255 for a coverage
  of 204, one in a captured frame of Minimal Audio Current's tap display at 144 for 238 (issue
  639). Beyond the corner the edge now bounds nothing, and up to a quarter of a pixel from it
  the face takes the union of the two half planes of the notch, fading back to the edge over
  the next quarter. `WINE_D2D_FILL_AA_NOTCH_EDGES=0` leaves the edges as they are. The 384 paths
  of twelve captured frames of the tap display change in 259 pixels, 4,026 for 6,621; glyphs of
  DejaVu Sans 947 for 1,580 (6 to 13 pixels) and 462 for 1,327 (11 to 24 pixels); polygons and
  stars 530 for 877; the curve test images do not change. The d2d1 tests fail at the same 26
  lines on x86_64 and i386; filling a frame takes as long as before.
- **d2d1**: hairline gaps between two outline edges are zipped in the fill antialiasing mesh. Two
  figures of a path that stand a hundredth of a pixel apart leave a slot in the outline of their
  union; each side was antialiased on its own and the two partial coverages were blended where
  the path covers their sum: 190 of 255 for a coverage of 253 between a bar and the figure
  beside it in Minimal Audio Current's tap display (issue 639), where such slots held 492 of the
  607 pixels more than 32 too dark. Straight outline edges that face each other across less than
  1/64 pixel for at least a quarter of a pixel now meet in one vertex at each end of the gap, and
  the walls become interior edges; a closed gap adds at most 4 of 255 to the pixels along it.
  `WINE_D2D_FILL_AA_GAPS=0` leaves the gaps open. The 384 paths of twelve captured frames change
  in 4,897 pixels: the sum of the errors against the coverage is 22,514 for 46,360, 13 pixels are
  more than 64 off for 43 and 176 more than 32 for 565; at 150 % 19,966 for 51,554, 1 more than
  64 off for 95. Glyphs, shapes, polygons, pills, small arcs and the curve test images do not
  change. The d2d1 tests fail at the same 26 lines on x86_64 and i386, and filling the 32 paths
  of a frame takes 24.7 ms at best for 23.4 with the switch off.
- **d2d1**: the fill antialiasing takes the area a curve leaves of the half plane at its
  tangent. The pixel shader turned the distance of a pixel centre from the outline into the area
  of the pixel inside a straight edge at that distance; a curve falls back from that line within
  the pixel, and what lies between the two was counted as covered. At the round ends of the
  figures 2 pixels wide in Minimal Audio Current's tap display 130,425 pixels of twelve captured
  frames came out 8.1 of 255 too bright on average and 16,619 by more than 16, which is 78 % of
  the pixels of those frames that were more than 16 too bright (issue 642). A curve triangle now
  takes the distance to its curve to second order and a face the gradient of the distance to the
  curve at a seam, and both take off the mean height of the curve over its tangent across the
  pixel, curvature / 24 for a pixel the tangent crosses along the grid; a piece of the outline
  answers only for the part of the pixel it runs along itself. `WINE_D2D_CURVE_AREA=0` switches
  it off. Over every pixel of the 384 paths of the frames the sum of the errors against the
  coverage is 1,116,626 for 1,714,234 and 4,884 pixels are more than 16 too bright for 21,288; of
  the 149,733 pixels that change none is more than 16 farther. More than 16 too dark are 2,811
  for 2,366: where two figures share a pixel their coverages are blended, and the excess had
  hidden part of what that leaves out (issue 641). Glyphs of DejaVu Sans 16,666 for 21,828 (6 to
  13 pixels) and 14,585 for 23,379 (11 to 24 pixels) at the pixels that change, 15 of them more
  than 16 farther; rounded rectangles 11,011 for 39,021, small arcs 6,043 for 20,083; the larger
  fills of the curve test images are as close or closer to the area coverage and to the
  rendering of Windows 10. The d2d1 tests fail at the same 26 lines on x86_64 and i386, and
  filling the 32 paths of a frame takes 25.0 ms at best for 25.1 with the switch off.
- **d2d1**: a pixel that two walls of the outline share gets what they cover together. The
  primitives of a fill are blended one over the other; where two figures of a path stand less
  than a pixel apart, or along the two sides of a slot, the fill covers the sum of what lies
  behind each wall, and the blend of the two coverages lacks their product: 175 of 255 for a
  coverage of 228 in the gap between a bar and the rounded top of the figure beside it in
  Minimal Audio Current's tap display (issue 641), where 1,882 of the 2,811 pixels more than 16
  too dark in twelve captured frames were of this kind. Such a pixel now gets a third primitive,
  a quad that carries the two coverages and what the fill covers; the pixel shader gives it the
  coverage that brings the three to the fill, for the opacity of the brush. The walls are the
  straight outline edges and the Bézier curve triangles on the outline; a pixel centre inside
  both walls, a third wall across the two, arcs and corners that point outward are left as they
  are. `WINE_D2D_FILL_AA_SHARED=0` switches the quads off. Over every pixel of the 384 paths of
  the frames 1,361 are more than 16 too dark for 2,811 and 453 more than 32 for 1,164; of the
  4,363 pixels that change the sum of the errors is 22,996 for 70,106, and 14 are more than 16
  farther. Glyphs of DejaVu Sans 496 for 1,054 (6 to 13 pixels) and 896 for 1,805 (11 to 24
  pixels); with a brush of opacity 0.5 the frames 10,079 for 16,644. Shapes, rounded rectangles,
  small arcs, polygons and the curve test images do not change. The d2d1 tests fail at the same
  26 lines on x86_64 and i386. Filling the 32 paths of a frame of the tap display, with about
  17,600 walls, takes 26.3 to 26.8 ms at best for 24.9 to 25.0 with the switch off, and 30.5 to
  30.8 ms for 27.2 to 27.6 on average.
- **d2d1**: the search for the pixels two walls of the outline share follows a straight wall row
  by row and stays on the render target. It visited every pixel of the box around each wall: up
  to n * n / 2 for a straight wall of n pixels at an angle, also where the box lay outside the
  target, and with a test of the wall at every visit once the box of all walls was larger than
  1024 x 1024 pixels. The time of a `FillGeometry()` of an outline that runs past the target
  grew with the square of the zoom. vatSys with a live connection fills such outlines at close
  zoom: one fill kept a core busy for seconds and held the lock of the multi-threaded factory,
  so the map stalled and every other window that draws with Direct2D waited (giang17/wine issue
  42, wine-dev issue 732). A straight wall whose box holds more than 64 pixels is now walked
  along its line, a few columns per row, and of every box only the part on the target is
  visited; a curved wall still visits that part as a whole. On a 1280x800 target a triangle
  with two long edges, zoomed 1, 4, 16 and 64 times about one of its corners, takes 0.12, 0.05,
  0.05 and 0.05 ms per fill for 0.50, 6.64, 100.45 and 1599.17 ms, a polygon of 512 edges 6.03,
  11.96, 4.88 and 0.50 ms for 5.71, 18.61, 68.52 and 778.17 ms; the targets are byte-identical.
  So are the 2192 renderings of the frames of Minimal Audio Current's tap display, glyphs,
  scallops, overlapping figures and shapes. Filling the 32 paths of a frame of the tap display
  takes 26.7 ms at best before and after, and the d2d1 tests fail at 26 lines on x86_64 and
  i386 as before.
- **d2d1**: a notch of the fill outline is taken at the size of a pixel. At a corner that points
  inward the faces take the union of the half planes of its two outline edges, but the two
  edges say where the outline goes only as far as they are long, and where two figures of a
  path cross, their curves are cut into pieces as short as it happens: an edge of 0.04 pixels
  at the tip of the notch between two overlapping dots of Minimal Audio Current's tap display,
  after which the outline goes on along the same curve. Such a corner fell under the minimum
  edge length and kept the plain corner bound, 167 of 255 for a coverage of 231, which only
  the skirts of the curve triangles inside the fill covered up (issue 637). An edge shorter
  than an eighth of a pixel now gives no direction: the line of that side goes through the
  first outline vertex at least that far from the corner. The reach of either side is
  followed along the outline for as long as it stays within an eighth of a pixel of the line,
  and two lines that run back on each other with the fill on either side count as a slit. In
  the pixel shader a seam and the plain bound of the other end give way at a notch as a
  straight outline edge does, and under the skirt of the other edge of a notch narrower than
  a right angle the face takes the share that the blend with that skirt makes the union (226
  for a coverage of 191 before). `WINE_D2D_FILL_AA_NOTCH_REACH=0` switches it off. Twelve
  captured frames: 1,791 pixels change, the sum of their errors is 16,353 for 28,188, 345 are
  more than 16 closer and 54 farther; over every pixel 1,073 are more than 16 too dark for
  1,361 and 17 more than 64 for 46. At 150 % 13,927 for 31,086, glyphs of DejaVu Sans 870 for
  1,116 (6 to 13 pixels) and 430 for 614 (11 to 24 pixels), 80 paths of overlapping round
  figures 205 for 405. Shapes, single figures, polygons, pills, small arcs and the curve test
  images do not change. What is left is a face with the half plane of a neighbouring outline
  edge next to a notch (issue 640).
- **d2d1**: the curve triangles that lie inside the fill are not drawn. Where the figures of a
  path overlap, the curves of one run through the area of another; the mesh is that of their
  union, faces fill the area of such a curve triangle, and drawn on top of them it covered
  that area a second time and carried its antialiasing skirt 0.75 pixels into the fill. A
  brush that is not opaque showed it: with an opacity of 0.5, 6,612 pixels of twelve captured
  frames of Minimal Audio Current's tap display were more than 16 of 255 brighter than the
  opacity times the coverage and 1,918 more than 32; 1,414 and 224 now, the sum of the errors
  over every pixel 568,300 for 732,803. 80 paths of overlapping ellipses, circles and rounded
  rectangles: 42 for 538 and 7 for 181, sum 9,268 for 26,317. With an opaque brush the skirt
  came out where the fill is narrower than its reach, 192 for a coverage of 55 below a dot
  0.85 pixels high, 88 now (issue 637); the opaque frames change in 1,104 pixels, sum of their
  errors 7,908 for 10,918, with 85 more than 16 closer and 29 farther, at 150 % 8,574 for
  12,204. A curve triangle with an edge in the mesh and none of them on the outline is left
  out; `WINE_D2D_CURVE_INSIDE=0` draws them all. It goes together with the entry before:
  without the notches at the size of a pixel the opaque frames got worse (13,650 for 11,595).
  Glyphs, shapes, single figures and the curve test images have no such triangle and do not
  change. With both entries the d2d1 tests fail at the same 26 lines on x86_64 and i386, and
  filling the 32 paths of a frame takes 27.8 ms at best of twenty runs for 27.5 with both
  switches off (medians 29.2 and 28.7; an earlier series 27.4 for 26.8).
- **d2d1**: a half plane that a face of the fill mesh takes from an outline edge at one of its
  corners gives way at the notch the outline leaves it at. The outline is followed along the
  line of such a half plane for as far as the face reaches, and a pixel reaches half a pixel
  beyond the face that holds its centre: where the outline left the line right there, at a
  corner that points inward, fill lies beyond the line and the half plane darkened it, 173 of
  255 for a coverage of 201 beside the notch between two overlapping figures of Minimal Audio
  Current's tap display. Of the 414 pixels of twelve captured frames that the half planes left
  farther from their coverage than the faces without them, 220 lay within three quarters of a
  pixel of such a corner, by 3,385 of 3,991 in all (issue 640). The outline is now followed on
  for half a pixel past the end of the face, to the vertex after which it leaves the half plane
  or runs back along the line; if that vertex is a notch, the weight of the half plane carries
  its place and its code, and the pixel shader takes the union of the half plane, cut by the
  edge of the notch that runs along it, and the half plane of the edge the outline leaves along,
  up to a quarter of a pixel from the vertex and fading out over the next eighth. That edge is
  taken as the secant over half a pixel of the outline, since the curves of two round figures
  that cross fall back from their tangents (with the tangent 150 pixels end up farther by 996 in
  all, with the secant 118 by 741). `WINE_D2D_FILL_AA_PLANE_NOTCHES=0` switches it off. Twelve
  captured frames: 329 pixels change, the sum of their errors is 3,069 for 5,533, 90 are more
  than 16 closer and 8 farther; over every pixel 1,004 are more than 16 too dark for 1,112 and
  235 more than 32 for 285, 4,838 more than 16 too bright for 4,810. Against the faces without
  half planes 306 pixels are farther now, by 1,325 in all, and 5 of them by more than 16 for 90.
  At 150 % 337 pixels, 2,484 for 6,766, 109 more than 16 closer and none farther. With a brush
  of opacity 0.5 324 pixels, 2,829 for 2,958. Glyphs of DejaVu Sans change in 9 pixels of 810
  renderings (115 for 150), the corpus of dented outlines in 2 (25 for 27), 80 paths of
  overlapping round figures in 12 (118 for 105). Shapes, single figures, polygons, pills, small
  arcs and the curve test images do not change. A half plane has room for one notch: where the
  outline leaves it past either end of the face, the nearer one is taken. The d2d1 tests fail at
  the same 26 lines on x86_64 and i386.
- **d2d1**: a face of the fill mesh that holds no pixel centre gets no half planes. Such a face
  yields no fragment, so its weights are never read, and where the figures of a path overlap
  most faces are such slivers: 74,553 of the first 100,000 faces of a frame of Minimal Audio
  Current's tap display that were to be given half planes. Finding the half planes, with the
  walks along the outline, is most of what they cost. A pixel centre within 1/64 pixel of a face
  counts as inside; `WINE_D2D_FILL_AA_FACE_PIXELS=0` gives every face its half planes. Every
  rendering of the sets of the entry before is bit for bit the same with and without. Filling
  the 32 paths of a frame takes 26.8 ms at best of sixteen runs for 27.7, and with the entry
  before, whose walks past the end of the face cost 0.8 to 1.2 ms without this one, 27.0 ms at
  best of twenty for 27.5 with both switches off (medians 28.6 and 28.7).
- **d2d1**: the degenerate paths that failed `ID2D1GeometrySink::Close()` with `E_FAIL` close as
  on Windows. Of a million random closed paths on a 6x6 integer grid 152 failed and lost their
  figures, of 120,000 paths with float coordinates a few ULPs apart or below `FLT_MIN` 6,278;
  Windows closes all of them (reference VM, same binaries). Four causes, traced with probes in
  the triangulation: a line of zero length (two consecutive identical points) meeting a Bézier
  made `d2d_geometry_add_bezier_line_intersections()` divide zero by zero, and the check
  `t < 0 || t > 1` let the NaN through as a vertex that sorted after every other one and left the
  triangulation contradicting itself (duplicate edges, a vertex connected to itself, a vertex
  without edges) — every one of the 152 integer failures; the range checks of the bezier-line
  and line-line intersections now reject NaN. Coordinates below `FLT_MIN` make the exact
  orientation and incircle predicates contradict each other; `Close()` flushes them to zero
  (within 1.2e-38 of it). On an inconsistent triangulation the ring walk of
  `d2d_cdt_insert_segment()` accepted a sector that was not the triangle the segment leaves
  through, and the cut walk went around the whole outline back to the start vertex, where the
  caller connected the vertex to itself; the sector is checked against the face and a walk that
  returns to its start skips the segment without destroying anything. A vertex left without
  edges by a skipped constraint skips the segments starting there instead of failing the path
  (the faces are classified by a point inside them, so only the fill along those segments is
  off). Result: 0 of 200,000 integer, 20,000 float-with-Bézier and 100,000 float paths fail (32,
  1,176 and 5,102 before; without the sector and walk checks 3 and 6 of the float paths would
  still); 29 regular paths render hash-identically, the d2d1 tests report the same failures on
  x86_64 and i386. Tests `test_close_zero_length_line` and `test_close_subnormal_coordinates`.
  The fuzzers count failed `Close()` calls (`DONE fail=N`, `scripts/d2d1-fuzz/run.sh` sums them)
  and `scripts/d2d1-fuzz/windows-job.bat` runs them in the reference VM (issue 525).
- **d2d1**: a fill or text drawn on a device context without a target reports `D2DERR_WRONG_STATE`
  instead of crashing. `FillRectangle()`, `DrawGlyphRun()`, `DrawText()`, `DrawTextLayout()` and
  `FillOpacityMask()` reached `d2d_device_context_draw()`, which bound `&target.bitmap->rtv` with
  `target.bitmap` NULL (address 0x20) and crashed in `d3d11_device_context_OMSetRenderTargets()`;
  `FillRectangle()` lost its check when it got its own rectangle geometry instead of going
  through `FillGeometry()`, the text and opacity mask entry points never had one. All of them
  now set the error with the tags of the first offending call, as `Clear()`, `DrawBitmap()`,
  `DrawGeometry()` and `FillGeometry()` do and `test_no_target()` expects, and
  `d2d_device_context_draw()` refuses a context without a bitmap target itself. The d2d1 test
  binary used to die in `test_no_target()` with exit status 5 and no summary line (the tests
  queued after it on that thread went unrun); it now ends with 20,701 tests on x86_64 and 20,676
  on i386 and the same failures as before. 29 paths render hash-identically (issue 527).
- **d2d1**: command list recording stores the variable-size fields of a command — the glyph indices,
  advances, offsets and run description of `DrawGlyphRun()`, the rectangles and perspective
  transform of `DrawBitmap()`, the offset and rectangle of `DrawImage()`, the rectangles of
  `FillOpacityMask()` — as offsets into the recording buffer instead of pointers. The buffer grows
  with `realloc()`, so every pointer stored before a move pointed into freed memory and `Stream()`
  replayed whatever was there. Measured with `scripts/repro-566-command-list-realloc.c`
  (`DrawBitmap()`, `DrawImage()` and `FillOpacityMask()` with known rectangles, then N
  `FillRectangle()`, streamed into a checking sink): on x86_64 from N = 10, on i386 from N = 100 all
  six rectangles were wrong, and with `WINEDEBUG=warn+heap` (freed blocks filled with `0xfeeefeee`)
  on i386 already at N = 0, since the recorded commands themselves move the buffer; without the heap
  fill `DrawImage()` received the colour of the brush a later `FillRectangle()` had copied into the
  freed block. The replay into a bitmap target reported `S_OK` throughout — nothing crashed, the
  wrong rectangles were drawn silently. Now all 24 runs (both architectures, N up to 10,000, with
  and without the heap fill) replay the recorded values, and `d2d1_test d2d1` (llvmpipe) fails in
  the same places before and after on x86_64 and i386. Backport of 02cfacf0d5b, 4334512575c and
  84a272b472e from Wine 11.17 (an allocation failure while recording puts the list into the error
  state instead of writing through a null pointer; the brush created for `FillGeometry()` is no
  longer released early when its opacity brush cannot be created; a brush creation failure sets the
  error state in one place) and of acc02fd6c89 from Wine master after 11.21, without the
  `DrawSpriteBatch()` recording, which needs the sprite batches 11.0 does not have. None of the
  measured applications (Serum 2, EPROM, Current, Studio Pro 8) records command lists; the change is
  preventive (issue 566).
- **d2d1 / wined3d**: the masks of glyph runs go into a ring buffer that the pixel shader reads,
  no longer into a texture. Each run used to upload its mask and then draw, and the card waited
  at every change from an upload to a draw, about 5 us with the NVIDIA driver, wherever in the
  texture the mask went. The buffer is written with `D3D11_MAP_WRITE_NO_OVERWRITE`, which
  wined3d serves from mapped memory without a command in between. For that wined3d no longer
  replaces the buffer object of a buffer with itself after such a map: D3D10 and D3D11 map the
  whole buffer, so every map invalidated all the views of it, and with that the ring took 28.8 ms
  per frame. 1420 small text draws into an HWND render target take 7.5 ms per frame for 15.4 ms in
  a 64-bit process and 11.8 ms for 16.4 ms in a 32-bit one (RTX 2000 Ada, driver 580.196.07).
  In vatSys a repaint of 20 or 40 flight strips takes about 6.2 ms for 10.3 ms, and scrolling them
  the same; while the window is resized a repaint takes 22.6 ms for 20.6 ms, with less CPU
  time of the whole process. Studio Pro 8 and Serum 2 draw little text this way and gain nothing
  to speak of. Both are identical to the pixel, and so are 120 pictures of text on llvmpipe; the
  d2d1, ddraw, d3d8, d3d9, d3d10core and d3d11 tests give the same results before and after. On
  the NVIDIA card single pixels of crowded pictures differ by one step of 255, less than the
  build before differs from itself with other pictures drawn first.
  `WINE_D2D_GLYPH_BUFFER=0` brings the texture back (issue 748)
- **d2d1**: consecutive pieces of text drawn with a solid brush go to the card together.
  Every glyph run, and with `DrawText()` of single characters every character, was a draw
  of its own: an upload of its coverage, one of the pixel shader constants (they held the
  place of the coverage), one of the quad, and about 15 state changes. vatSys draws the
  labels of its radar tracks one character per `DrawText()`, 390 a frame with 30 tracks,
  and its main map ran into the limit of the wined3d command stream thread. Runs are now
  collected until something else is drawn or a clip, layer, target or blend mode changes;
  their coverage goes up in one piece, each quad carries the place of its coverage and its
  colour, and one draw shows them all, three for ClearType, one per colour channel. A
  frame of vatSys with 30 tracks takes 194 draws and 550 buffer maps instead of 556 and
  1752. With 100 moving tracks on a map of 2892x1945 under Xwayland (RTX 2000 Ada) the map
  runs at 60 frames per second instead of 34, the command stream thread at 73 % of a core
  instead of 96 %. 1420 single characters in a 32-bit program take 1.2 ms instead of
  11.6 ms. Text with a gradient or bitmap brush is drawn run by run as before. A quad lies
  on the pixel grid and is drawn without edge antialiasing, which had scaled the outermost
  pixels of a run by a hair less than 1: in 11 of 192 test pictures up to 6 pixels differ,
  by one step of 255. `WINE_D2D_GLYPH_BATCH=0` switches it off. New test
  `test_draw_text_order()` (issue 758)
- **d2d1**: `DrawText()` keeps the text layouts of short texts. Every call made a new
  DirectWrite layout, about 22 of the 23 us it takes for a single character in a 32-bit
  process. The factory now keeps up to 512 of them, for texts of up to 32 characters, and
  finds them by the text, the size of the rectangle and every property of the text format:
  applications change the alignment of a format between two calls. Formats with a trimming
  sign, a font fallback or a font collection of the application are left out, and so are the
  GDI compatible measuring modes. 1420 single characters take 1.5 ms instead of 32.8 ms in a
  32-bit and 1.2 ms instead of 29.5 ms in a 64-bit process. The thread that draws the main
  map of vatSys takes 47 to 48 % of a core with 100 moving tracks instead of 77 to 80 %, and
  25 to 27 % instead of 43 to 45 % with 60. 192 pictures with 2000 texts each, whose formats
  change all the time, are byte-identical in both architectures.
  `WINE_D2D_TEXT_LAYOUT_CACHE=0` switches it off. New test `test_draw_text_format_changes()`
  (issue 758)
- **d2d1**: a filled geometry realization keeps the antialiased meshes it was drawn with.
  Every `DrawGeometryRealization()` built the mesh of the fill again, with some twenty
  working arrays allocated, cleared and freed. vatSys makes one realization per track symbol
  and draws it for every track and history dot with a transform of its own. A realization
  keeps up to 512 meshes and finds them by the geometry, both transforms of the draw, the DPI
  and the size of the target; a process keeps at most 64 MiB of them, a 32-bit process
  16 MiB. With 100 moving tracks the thread that draws the main map of vatSys takes 35 to
  39 % of a core instead of 44 to 49 %, with 60 tracks 20 to 23 % instead of 24 to 30 %, and
  the whole process 149 to 158 % instead of 163 to 179 %. 300 small symbols at places that
  stay take 2.0 instead of 3.05 ms of the drawing thread per picture in a 32-bit and 1.55
  instead of 2.05 ms in a 64-bit process. Pictures with 300 and 3000 places, some of them
  moving, are byte-identical with and without the cache in both architectures.
  `WINE_D2D_REALIZATION_CACHE=0` switches it off. New test
  `test_geometry_realization_transforms()` (issue 758)
- **dwrite (system font collection)**: the shared factory keeps the system font collection it
  has built. It held only a weak pointer, so the collection was destroyed as soon as the
  application released it, and the next `GetSystemFontCollection()` parsed every installed font
  file again. JUCE fetches and releases the collection on every typeface change: Pianoteq 9
  through yabridge did so twice per second without an open editor, about 1000 faces and 7500
  file mappings each time, and the main thread of its host stayed at 65 % of a core; about 3 %
  now (issue 350)
- **d2d1, wined3d (HWND render targets)**: a window of an `ID2D1HwndRenderTarget` keeps its
  content between partial repaints and shows its first frame. The swap chain always uses
  `DXGI_SWAP_EFFECT_SEQUENTIAL`: with `DISCARD`, an application that redraws only the changed
  part (VSTGUI) got stale pixels around it, and in Garritan CFX and ARIA the menu bar and the
  transport controls kept the picture of the previous tab. Top-level windows of this kind stay
  on the GDI present path, because their first present through GL is not visible and a window
  painted once in `WM_PAINT` stayed black until it was resized (issue 208)
- **d2d1 (combining geometries)**: `ID2D1Geometry::CombineWithGeometry()` and `Outline()` are
  implemented; both were stubs. Combining covers all four modes for operands made of
  axis-parallel rectangles and the intersection with a convex operand, and returns the outline
  of the result instead of single rectangles; two operands that are not convex still give
  `E_NOTIMPL`. JUCE 8 intersects its clip list this way for partial repaints and used the empty
  path the stub left behind as a layer mask, so the component stopped updating: text and caret
  in the login page of EPROM - Memory Rites appeared only after a resize (issue 178).
  `Outline()` returns a single figure that does not cross itself with its curves and flattens
  everything else; Cubase 15 draws the rounded corners of its start-up splash with it (issues
  323, 335). The simplified contour of a rounded rectangle has its corner arcs in the right
  place: they bulged outwards, and a 20×20 rectangle with radius 4 had an area of 415.01
  instead of 386.27 (issue 218)
- **d2d1 (colour contexts, bounds and hit tests)**: `ID2D1ColorContext` and the five methods
  that create one are implemented, with an ICC profile generated from primaries and transfer
  function where the application supplies none; bitmaps return the context they were created
  with, and the Color Management effect uses it. SynthEdit asks for an scRGB context four times
  at start and fell back to unmanaged colour. `GetWidenedBounds()` returns the bounds of the
  fill widened by the stroke and its miter limit, which is never too small, instead of
  `E_NOTIMPL`. `StrokeContainsPoint()` takes the dashes of the stroke style into account, where
  a point in a gap used to count as a hit
- **d2d1 (`D2D1_DRAW_TEXT_OPTIONS_CLIP`)**: text drawn with this option is confined to its
  layout box; the option was ignored. Fender Studio Pro 8 draws its whole interface with it and
  wrote several hundred "Ignoring options 0x2" messages per run
- **d2d1 (layers, opacity and copy blend)**: `CLSID_D2D1Opacity` exists and `DrawImage()` draws
  it, and `D2D1_PRIMITIVE_BLEND_COPY` replaces pixels instead of blending over them. JUCE 8
  uses both for the opacity of components; without the effect it skipped the operation, and
  highlights of tabs stayed on the screen after the pointer had left (Pianoteq). A layer
  honours the antialias mode of its geometric mask,
  `D2D1_LAYER_OPTIONS1_INITIALIZE_FROM_BACKGROUND` and `D2D1_LAYER_OPTIONS1_IGNORE_ALPHA`
- **d2d1 (gradient interpolation)**: gradients are interpolated the way Windows does it. A
  gradient stop collection stored its interpolation mode, gamma, colour spaces and extend mode,
  but the shader used none of them: colours were always interpolated with premultiplied alpha
  and clamped at the ends. A gradient made through `ID2D1RenderTarget`, which is what JUCE uses,
  takes straight alpha on Windows, so translucent fills came out too bright: (41,96,112) instead
  of (34,69,82) in the middle of a spectrum curve. Now straight and premultiplied alpha, gamma
  1.0, sRGB and scRGB before and after the interpolation, wrap and mirror are honoured, and
  stops are used in the order of their position. Of 48 strips measured against Windows 10, 37
  differed by more than 1 of 255, up to 255; now none does (issue 826)

### DirectComposition, DXGI, Direct3D 11 and WineD3D

- **DComp**: IDCompositionDesktopDevice implementation with a D2D1 bitmap rendering path,
  dirty-rect clipping and DIB+BitBlt presentation; IDCompositionDevice3/4/5, composition
  and dynamic textures, D3D11 BeginDraw and surface handle export; rootless visual trees
  composited onto the target window at ~60 Hz, cross-process targets, backdrop capture;
  the backdrop under a transparent page is taken from the window only for a target's
  first composition buffer (where two captures in a row agree) and is final from then on,
  black after a size change — reading it back before every composite composited the
  window's own stale pixmap memory and our own earlier frames under the page (FL Studio's
  Sounds tab started offline: nested old frames after a resize, a ghost of the offline
  card after a tab switch); when a hosted target moves, the area it leaves is handed back to the host only after a
  round trip on our X connection, so the host's repaint cannot overtake the blit that is
  still on its way (a docked WebView2 pane dragged in FL Studio left 3 px strips of the
  plugin image behind, 30-70 px on a fast drag); the visual tree is serialized against the
  composite walk: `SetContent()`, `AddVisual()`, `RemoveVisual()`, `RemoveAllVisuals()`, the
  dynamic texture's `SetTexture()` and the last `Release()` of a visual take a tree lock under
  which the walk snapshots the leaves with a reference each, and the readback runs outside
  it — Chromium's compositor thread sets content and commits while the tree timer composites
  the same target in the window's thread (measured with Ableton Live 12), so the texture a
  leaf was being read from could be released under the walk, the access violation reported
  for Power BI Desktop in giang17/wine pull request 24; `SetRoot()` holds a reference on the
  root visual, which it never did (an application that releases its own reference after
  `SetRoot()` left the target with a dangling pointer); a `Commit()` from another thread than
  the window's no longer composites the tree in the caller but posts the composite to the
  window's thread (`WM_WINE_DCOMP_COMMIT_COMPOSITE`), where the tree timer runs it as well —
  measured with Ableton Live 12, Chromium's compositor thread entered the composite of a target
  while the timer pass was still inside it, and both wrote the composition buffer and blitted it;
  a target's delivery is clipped to what the targets of its process that lie above it in the
  window tree have on the screen, the order the DWM composes them in — the GDI visible region
  of the target's DC does not clip a `WS_EX_TRANSPARENT` sibling of an ancestor (for GDI
  painting that sibling is painted afterwards and covers the lower window again), so the
  covered targets kept delivering and the last one to deliver won. Power BI Desktop 2.158
  keeps its five views in five WinForms hosts over each other, all visible and all
  `WS_EX_TRANSPARENT`, each with a WebView2 inside: the main window showed the views in turns,
  200–330 ms each, five brightness levels in an 8 s capture; now one, and the four covered
  targets paint nothing. Nested targets are not ordered here, they are blended into one
  frame as before; targets of other processes are not seen (`WINE_DCOMP_STACK_CLIP=0`
  turns it off). The clip is computed at most every 50 ms, but anew for a `WM_PAINT` of a
  window it takes something away from: with the position the upper window had before,
  the delivery that answers the `WM_PAINT` left the area just uncovered out, and nothing
  delivered it again. A Serum 2 under a second one in FL Studio 2026 kept stripes of the
  plug-in frame after the upper one was dragged away (106299–122811 of 378304 pixels in
  five drags, none in seven after). Found by Martin Osenkov (Mosen333/wine
  `261c3c99e48`), whose rule skips the clip where the server clips the upper window itself
  and so leaves the case of a `WS_EX_TRANSPARENT` one; a composite that finds a swapchain leaf with nothing published is held
  back for up to 250 ms and the window keeps the frame it shows, as the DWM keeps the last
  composed frame until the next `Commit()` — Chromium replaces its swapchain on every resize
  step, and the old one takes the properties wined3d published on its window with it before
  the new one has presented (5–81 ms per step, median 40), so the composite timer delivered
  the tree without that leaf: the backdrop alone. Power BI Desktop 2.158 went black over the
  whole window for one to four frames on resize steps and on every switch between maximized
  and normal; in colour-marked captures 13 of 15 and 22 of 25 such events covered more than
  half the window before, 0 of 12 and 0 of 25 after. The strip a growing window gains before
  Chromium follows still shows the backdrop (`WINE_DCOMP_HOLD_ABSENT_LEAF=0` turns the hold
  off); `WINE_DCOMP_REFUSE` makes `DCompositionCreateDevice()`, `DCompositionCreateDevice2()`
  and `DCompositionCreateDevice3()` fail with `E_NOTIMPL` as vanilla Wine does — `1` in every
  process that sees the variable (child processes inherit it), or a comma-separated list of
  names, each matched against the executable of the process and against the module that
  called the function — to check whether an application runs correctly without DComp.
  `msedgewebview2.exe` keeps DComp in a plug-in host and refuses it in its WebView2 processes;
  `Serum2.vst3` refuses one plug-in and leaves the others in the same host on DComp. The
  calling module is the plug-in itself for JUCE 8 and VSTGUI plug-ins and `msedge.dll` for
  WebView2 (measured); dcomp names it in the log with every device it creates and every one
  it refuses, so the name to use can be read there. Unlike `WINEDLLOVERRIDES=dcomp=d` the DLL still loads, which the modules that
  import it statically need to load at all (129 of 186 dcomp users in the test prefix: JUCE 8
  plug-ins, Steinberg's `graphics2d.dll`, Studio Pro's `cclgui.dll`). Measured with it, the
  plug-ins in REAPER on Xvfb: Serum 2 (VSTGUI) draws its editor through a plain swapchain,
  pixel-identical at rest; Cymatics Hotline (JUCE 8, Direct2D) creates its composition
  swapchain, never presents and stays black. Power BI Desktop 2.158 on an NVIDIA desktop: the
  WebView2 155 GPU process ends on a breakpoint exception in `msedge.dll` and is restarted five
  times, the window stays black and in the end no WebView2 process is left — the same as with
  `dcomp=d`. Per module, REAPER with Serum 2 and a JUCE 8 plug-in open at the same time and
  `Serum2.vst3` refused: Serum 2 takes the plain swapchain and draws pixel-identical, Cymatics
  Hotline on Xvfb and EPROM - Memory Rites on the NVIDIA desktop keep their composition swap
  chain and present as without the variable. Off by default
- **DComp overlay (`WINE_DCOMP_HUD=1`)**: dcomp writes four lines into the top left corner
  of the frame it is about to deliver — the path the content took (`surface`, `swapchain`
  for a swapchain of this dxgi under a tree without root content, `readback foreign` for a
  swapchain of another dxgi, `texture`), the adapter of the device behind the largest leaf
  from `IDXGIAdapter::GetDesc()`, the size of the content and of the client area, and the
  frames built and delivered per second with the mean cost of a texture or swapchain
  readback. DXVK draws its own HUD into the Vulkan swap image at `Present`; its composition
  swapchain presents into a hidden window and a DComp surface is never presented at all, so
  in plug-ins on these paths that HUD has nothing to appear on, whichever device is
  underneath. The adapter line tells the implementations apart: DXVK reports the Vulkan
  device, wined3d the name from its card table. Measured in REAPER on an NVIDIA RTX 2000
  Ada: Serum 2 shows `surface` and `NVIDIA GeForce GTX 470` on the builtin d3d11 and
  `NVIDIA RTX 2000 Ada Generation` with DXVK set up for `reaper.exe`; Korg Trinity with
  DXVK shows `readback foreign`, `NVIDIA RTX 2000 Ada Generation` and 6.7–6.9 ms a readback
  at 1382x806 and 1459x851; EPROM - Memory Rites shows `swapchain` and
  `NVIDIA GeForce GTX 470` in the same DXVK host, because its page is drawn by the WebView2
  process, which the per-application override does not cover. Drawn on the composite of a
  tree without root content and on the present of a surface root. A swapchain root of this
  dxgi is a window handover that wined3d presents itself; there the lines go out as a layer
  that wined3d draws into every frame it presents, the path reads `handover` and the last
  line the presents per second, taken from wined3d's count of the frames it drew the layer
  into (issue 590). Trinity on the builtin dxgi shows `handover` and 66 presents a second
  at 1382x806, TruePianos in the 32-bit bridge of FL Studio 2026 `handover` and 5 a second
  at 1191x540 — an idle plug-in reads 4 or 5, the presents of dxgi's 200 ms timer on the
  target window. The region delivery below the coverage threshold and the layer route of
  a tree's leaves have no overlay, nor does a Vulkan swapchain of wined3d. The box covers
  what is under it and an idle tree is delivered again when the lines change, once a second
  at most. Off by default; without the variable none of the overlay code runs (three
  reproducers and `dcomp_test` with 554 tests give the same results as before, and the
  three plug-ins in REAPER show no overlay)
- **DComp on a layered top-level without attributes**: a rootless visual tree whose target
  is a top-level window with `WS_EX_LAYERED | WS_EX_NOREDIRECTIONBITMAP` and no layered
  attributes is presented with `UpdateLayeredWindow()`, composited over a transparent
  backdrop and with its per-pixel alpha. Windows shows such a window only through the DWM;
  winex11 does not map a layered window before it has attributes, so the GDI blit of the
  rootless path left it unmapped for good (reported for NinjaTrader 8's embedded WebView2
  chat, WineHQ bug 58921; the chat itself turned out to be a child target of another process
  and needed the wineserver changes below). The dxgi swapchain bind already gave this window class an opaque
  `LWA_ALPHA`, but only for a swapchain bound as root content. Measured app-free over 16
  combinations of top-level/child target, four extended styles and root/rootless content:
  the two that failed (top-level, layered without attributes, rootless tree) now render,
  the other 14 are unchanged, and a tree covering half the window leaves exactly the
  uncovered half transparent
- **DComp leaves in the presented frame**: a visual tree that covers only a sliver of its
  window — a transport playhead, a selection rectangle — used to be delivered *after* the
  application's present by reading back the window and blitting, a race no CPU-side blit
  can win. Such leaves are now composited into the buffer that is about to become the
  frame, in the GL present path. Measured on Fender Studio Pro 8: the playhead was missing
  in 14.9 % of captured frames before and 0.0 % after. A layer nobody draws would hide the
  leaves in every frame, so dcomp returns to the blit path on its own after about 200
  undrawn deliveries. The Vulkan present path is untouched
- **DComp in 32-bit processes**: dxgi and dcomp agree on the name under which the
  composition window of a swapchain is stored. The name was formatted with `%I64x` from a
  pointer-sized argument, so in a 32-bit process its upper half came from the stack, dcomp
  never found the window and took every composition swapchain of the process for one of
  another process: in the dcomp tests 18 of 18 swapchain leaves went the foreign-swapchain
  way and none was handed to wined3d, now all 18 take the path of a 64-bit process.
  `DCompositionCreateDevice*()` with a NULL object pointer returns `E_INVALIDARG` instead
  of crashing, `AddVisual()` of a visual to itself no longer hangs the next walk of the
  tree, and a reference visual that is not a child is rejected, all as measured on
  Windows 10. dcomp has tests now (`dlls/dcomp/tests`): device creation, the visual tree,
  targets, surfaces and the leaf properties written for wined3d -- 266 tests without a
  failure on Windows 10, 554 on the fork with the 97 known differences marked.
- **DComp target windows that a third party subclasses**: dcomp and dxgi hook the window
  procedure of a composition target, and both told by the installed procedure whether
  their hook was in place. A plug-in that subclasses its own window after them, or
  comctl32's `SetWindowSubclass()`, hid both: the next `CreateTargetForHwnd()` on the
  window hooked a second time and the procedures called each other in a ring until the
  stack was gone. oeksound soothe3 1.0.6 creates two targets on its editor window and
  subclasses it in between; inserting it in REAPER through yabridge ended the Wine host
  with a stack overflow (giang17/wine issue 32, reported by kn9ff with the analysis, a
  reproducer and the patch the fix starts from). Both now keep on the window what their
  hook calls next for as long as the hook is in the chain, and a message that no target
  claims goes there, so a third party below the hook stays in the chain as well. A test
  with six orders of hooking and releasing: three ended in the ring before, one of them
  without return, and a fourth lost the third party's procedure once the target above it
  was released; all six pass, 64- and 32-bit. soothe3 1.0.6 itself, inserted in REAPER 7.82
  (the Windows build under Wine, not through yabridge), creates its two targets, draws and
  lets REAPER exit cleanly
- **DComp surface draws start with a clean Direct2D context**: `IDCompositionSurface::BeginDraw()`
  hands out a new `ID2D1DeviceContext` for every draw. An application may leave a clip, a layer or
  a transform behind at `EndDraw()`; on Windows 10 the next draw of the surface starts without
  them, while a Direct2D context that is used again keeps a clip and a transform. The surface
  reused one context, and the editor of Fuse Audio Labs Bucket-500 2.7.0 (VSTGUI), which leaves
  one clip per frame, was cut to the area of its first partial update from then on: it looked
  frozen after "Start Trial" or the first knob drag. Measured with
  `projects/dcomp-bucket500-freeze/clip.cpp` (nothing, a clip, two clips, a transform, one pop too
  many or a layer left behind): 6 of 6 cases as on Windows 10, 4 before; five pointer moves on and
  off the buttons of the editor each repaint it, before only the first two did. A new context
  costs about 10 us per frame on NVIDIA and 42 us on llvmpipe in a frame with text (issue 809)
- **DComp surface presents keep up with 60 frames per second**: a `Commit()` within 15 ms of the
  last present is held back and collected into the next one, because an application can commit
  several hundred times a second while a knob is dragged. The 15 ms were counted from the end of
  the present, so its own cost came on top, and an application that commits every 16.7 ms had
  every second frame held back. They are counted from slot to slot now, the timer for a frame
  held back waits only for the rest of its slot, and the pause after a present is at least as
  long as the present was. Serum 2 (demo 2.1.4 in REAPER, NVIDIA), the list of its preset browser
  scrolled with the mouse wheel, visible updates per second before and after: 30.5 and 59.9 at 60
  notches per second, 34.9 and 63.8 at 70, 41.2 and 64.0 at 120, 49.9 and 66.0 at 300, with the
  same picture at the end. `WINE_DCOMP_PRESENT_SLOT=0` restores the old counting (issue 822)
- **UIAnimation**: `UIAnimationManager2` and `UIAnimationTransitionLibrary2`. Wine ships
  only the version 1 classes, so an application that creates the version 2 pair while
  bringing up its Direct Composition engine fails there. Applications built on the CCL
  framework — Fender Studio Pro 8, PreSonus Studio One 6.6 and newer — then abort with
  "This application requires Windows 10 or later", the framework's generic alert for a
  graphics engine that did not start, not a version check
- **DXGI**: composition swapchain, FLIP_SEQUENTIAL preservation, DComp popup handling,
  monitored fence support. The swapchain-to-window mapping is published on the desktop
  window, whose property list is shared across the window station, so it is keyed by
  owning process id — otherwise a host application and its WebView2 child can allocate a
  swapchain at the same address and resolve each other's window; the reblit timer of a
  DComp target window presents only on the thread that presents the swapchain — JUCE
  does so on the window thread and needs the timer's present, Qt Quick presents from a
  render thread, and a second presenting thread left one of the two asleep in wined3d's
  frame latency wait (Dorico 5 froze when an entry of its VST instrument menu was picked).
  `IDXGIDevice2::EnqueueSetEvent()` sets the event once the commands queued before the call
  have completed, from a thread pool callback, and returns at once, as on Windows (S_OK, and
  E_INVALIDARG for a NULL or invalid handle, measured on Windows 10). It was a stub, upstream
  as well; Chromium calls it after the first present of every swap chain it composes, and on
  failure skipped its wait for the GPU and wrote a dump of about 112 MiB into the Crashpad
  folder of the host instead — eleven had collected in the main prefix, ten of WebView2 hosts
  and one of Native Access (issue 659). `IDXGIOutput::WaitForVBlank()` waits for the next
  boundary of the output's refresh period, taken from its current display mode, instead of
  a fixed 16 ms (from Berny23, giang17/wine pull request 35). JUCE 8 dispatches its repaints
  once per call, so a window that repaints on every vertical blank was paced at 62 Hz
  whatever the monitor's rate: at 144 Hz it drew 62 frames per second, now 145 (Xvfb); at
  60 Hz 59 to 61 either way (X11, NVIDIA). The call returns only once the boundary has passed; returning just
  before it gave a second vertical blank within the same period in 7 of 7200 calls. Upstream
  returns E_NOTIMPL, JUCE 8 then never refreshes its window (WineHQ 56799), and its VBlank
  thread checks its exit flag only after a successful call, so destroying the window waits
  forever. The per-frame FIXMEs of `IDXGISurface1::GetDC()`, `IDXGISwapChain::GetDesc()` and
  `SetMultithreadProtected()` of d3d10 and d3d11 are printed once (same pull request)
- **D3D11**: ID3D11Fence with CPU timeline semantics. `DiscardResource()` and
  `DiscardView()` are implemented, backported from Wine 11.18 (five upstream commits,
  including the fixes for buffers without a structure byte stride, the sub-resource index
  of array textures and the resource reference leaked by `DiscardView()`); before that
  they were stubs whose FIXME made up 95 % of the log of a 9.5-minute Reaper session,
  because a WebView2 plug-in issues `DiscardView()` dozens of times per second
- **D3D11 shared textures**: `IDXGIResource1::CreateSharedHandle()` and
  `ID3D11Device1::OpenSharedResource1()` were stubs returning `E_NOTIMPL`. Qt WebEngine 6.10
  hands every Chromium frame from Chromium's D3D11 device to the device of the Qt Quick
  scene graph through that pair, inside one process, so the web content never reached the
  window: in Pro Tools 2026.11 the Avid sign-in page of the dashboard stayed
  empty, while the DevTools protocol returned its text and a complete screenshot. Both
  functions now work for 2D textures created with `D3D11_RESOURCE_MISC_SHARED_NTHANDLE`,
  within one process. The handle is an NT handle that can be duplicated and closed. The
  device that created the texture gets the texture itself; any other device gets a texture
  of the same description that is filled when it is opened and again when the creating
  device flushes after a write (wined3d devices share no GPU objects, the contents travel
  through system memory). A test program with two devices (64- and 32-bit) reads the initial
  data and, after `Flush()`, an `UpdateSubresource()`, a `ClearRenderTargetView()`, a draw
  and a `CopyResource()` of the creating device on the other one, as on Windows 10 22H2
  (a VM without a GPU, default adapter and WARP; there a read right after the flush is
  sometimes one write behind). Three differences from Windows remain: a write on the opening device does not
  reach the creating one, a handle does not keep the texture alive (opening it after the
  last reference is gone fails with `E_INVALIDARG`), and a handle resolves only in the
  process that created it. A frame that is written, flushed, shared, opened and released
  the way Qt WebEngine does it takes 1.7 ms at 565x788 (the Pro Tools page), 5.7 ms at
  1920x1080 and 21.6 ms at 3840x2160 in a 64-bit process, 13.9, 62.9 and 252 ms in a 32-bit
  one (NVIDIA RTX 2000 Ada); a flush without a write takes no measurable time. In Pro Tools
  the first 33 pairs of calls after the dashboard opens all succeed, the sign-in page is
  drawn and the sign-in works (issue 715). Upstream has shared resources for the Vulkan renderer in
  review (merge request 12897)
- **D3D11 format support**: `CheckFormatSupport()` handed out what the backend can do with
  the texture standing in for a format, so a typeless format was sampleable and a render
  target, integer formats were filterable, blendable and resolvable, D32_FLOAT was readable
  by shaders while R32_FLOAT had no comparison sampling, and the bits that are properties
  of the format itself — `DISPLAY`, `CAST_WITHIN_BIT_LAYOUT`, `BACK_BUFFER_CAST`,
  `SO_BUFFER` — were never set. FNA3D gates its swapchain on `DISPLAY` (WineHQ bug 56383).
  Measured on Windows 10 for every DXGI format at feature levels 9_3 to 11_1: the answer is
  restricted by what the format is (typeless, integer, depth, depth view, compressed, sRGB,
  video) and completed with the format's own properties, `TYPED_UNORDERED_ACCESS_VIEW` needs
  11_0. `CheckFeatureSupport(D3D11_FEATURE_FORMAT_SUPPORT2)` was `E_NOTIMPL`; it now reports
  typed UAV stores, the guaranteed R32 loads and atomics, and fails like Windows when no bit
  applies (tiled resources, logic ops and shared resources are not reported, consistent with
  the `D3D11_OPTIONS` the device returns). Two `todo_wine` in the d3d11 and d3d10core tests
  are gone; the tests pass on Windows 10 in both architectures
- **FP16 swapchains**: DXGI presents an `R16G16B16A16_FLOAT` swapchain as scRGB — its
  values are linear and are encoded for display, on SDR outputs too. wined3d copied them to
  the window unencoded, so everything drawn into such a swapchain was too dark. GMPI, the
  framework behind SynthEdit and its plug-ins, renders into one as soon as
  `CheckFormatSupport()` reports `DISPLAY` for that format (see above): SynthEdit's tiled
  panel background came out at 2,8,86 instead of 25,50,157, its structure view at 105
  instead of 172. The present blit now encodes a floating-point back buffer to sRGB; a probe
  writing 0.5 reads back 188 in the window (128 before), 8-bit swapchains are unchanged. The
  Vulkan renderer presents it through a `B8G8R8A8_SRGB` swapchain image for the same reason
  (it fell back to `B8G8R8A8_UNORM` before, or took a float surface format in the non-linear
  sRGB colour space where one was offered).
  A flip-model FP16 swapchain on a child window is presented by the GDI blit like an 8-bit
  one, through an 8-bit sRGB copy made on the GPU. The blit needs a format GDI can read,
  which a float back buffer is not, so since the format reports `DISPLAY` those swapchains
  had been presented through GL. SynthEdit's window resized in steps 85 ms apart paints
  202–222 frames per run instead of 123–144, with 3–5 gaps of 170 ms or more between frames
  instead of 18–25 (KWin X11, NVIDIA); the picture is identical between the two paths.
  `CheckColorSpaceSupport()` and `SetColorSpace1()` answer by the back buffer format, the
  rule DXVK applies as well: scRGB only for `R16G16B16A16_FLOAT`, sRGB for every other
  format (`SetColorSpace1()` accepted sRGB only, also for FP16, and the check was `E_NOTIMPL`)
- **WineD3D**: composition buffer with dirty rect accumulation, GL buffer recycling pool
  (70 % RSS reduction), and a `vs_out` initialisation that no longer trips NVIDIA's shader
  compiler warnings. Client threads that wait for the command-stream thread (a map that
  goes through the CS, a full queue, a busy resource) block on an event instead of
  yielding in a loop — while the CS thread sits in a vsync'd swap, the loop cost a full
  core per waiting thread; Kontakt 8, which maps dynamic index buffers through the CS
  every frame, went from 66 % to 3 % on its render thread. The one wait that protocol
  cannot serve is the STOP packet at device destruction: the CS thread releases the
  queues on its way out and must not touch the command stream afterwards, so it sets
  the event unconditionally from a copied handle and the destroying thread waits for
  that — a device released while the CS thread was still busy used to hang the process
  (Cubase 15 probes and releases a D3D11 device before its splash). What remains on NVIDIA is the
  driver's own busy-wait for the vblank in the CS thread (`wined3d_cs` at ~95 % for a
  static window); `__GL_YIELD=USLEEP` in the environment makes the driver sleep instead
  and takes it to ~5 % at the same frame rate. The frame latency wait in
  `wined3d_cs_emit_present()` counts its waiters and a woken waiter passes the signal on:
  with one flag and one auto-reset event, the second of two threads presenting
  swapchains of the same device was never woken (two threads at 20000 presents each hung
  in 3 of 3 runs, 10 of 10 complete now). A client thread that waits for the command stream in a finish or a
  resource-idle wait releases the global wined3d mutex for the wait and takes it back
  afterwards, so threads of different devices no longer serialise on each other's CS
  thread — SynthEdit's WPF chrome (D3D9) and its GMPI canvas (D3D11) at every resize
  step, where the canvas thread spent ~106 of ~120 ms per step on the mutex, none now.
  The wait for queue space keeps the mutex (the producer has captured the queue head),
  and every waiter on the progress event counts itself and passes the signal on, since
  two threads of one device may now wait at once (Cubase 15's video engine and GUI hung
  on the single signal otherwise). The gamma ramp is saved when an application first
  sets one and restored only then: reading and restoring it for every swapchain was two
  X round trips under the mutex, 6–82 ms each while the X server is busy with a resize
  (WPF creates a swapchain per resize step), and the restore also undid a night-light
  ramp set outside Wine whenever a windowed D3D application exited. A viewport update
  that does not change the state emits no packet (d2d1 set it per primitive). With the
  Vulkan renderer a buffer the CPU does not access is no longer uploaded through a BO in
  device-local memory, which the CPU cannot map: the initial data of a
  `D3D11_USAGE_DEFAULT` buffer aborted the process on an assertion (SynthEdit 4 s after
  start, `VK_ERROR_MEMORY_MAP_FAILED`). Such uploads go through system memory, as upstream.
- **Backports from Wine 11.20** (six upstream commits, cherry-picked with their origin):
  the `cs_queue` fields are aligned to cache lines so the client and the CS thread no
  longer share one, the queue pointers are published with `WriteRelease()` instead of a
  full `InterlockedExchange()`, the GLSL program key compares the pixel shader ID first
  and `parse_channel_desc()` no longer calls `strlen()` (wined3d); `media_source_start()`
  no longer reads an uninitialised stream count (winegstreamer, Wine bug 60241); and a
  `RtlWaitOnAddress()` entry is unlinked with release semantics and re-checked with acquire
  semantics, so a waiter cannot see its address cleared before the unlink is visible
  (ntdll, the queue the wake-up of a critical section below runs through)
- **Backports from Wine 11.21** (nine upstream commits plus one test, cherry-picked with
  their origin): the QPC values the audio drivers return with a capture buffer and a stream
  position are passed through instead of being converted with `stamp * 10000000 / frequency`
  — Wine's counter already counts 100 ns from `CLOCK_BOOTTIME`, and the product overflowed a
  signed 64-bit integer after about 25.6 hours of system uptime (all four drivers; built
  here: winealsa, winepulse); a failed Vulkan swapchain recreation no longer leaves the
  destroyed swapchain and its freed semaphores referenced for the next present (wined3d, Wine
  bug 58935); `parse_effect_inputs()` fetches the `Inputs` property again after adding
  `MinInputs`/`MaxInputs`, which can reallocate the property array, and the failure paths of
  `d2d_effect_create()` and of the WIC target initialisation release what they created
  (d2d1); a font-set property pointer starts out NULL and the `HIDDEN` flag of a variation
  axis is tested after the byte swap, not before (dwrite); and the flatness of a Bézier curve
  is measured relative to its start point, so curves far from the origin are no longer split
  into many more points than needed, while a curve with non-finite points or zero flatness no
  longer loops forever (gdiplus, Wine bug 60041). The test of the translated curve is taken
  without the warp-path tests next to it upstream, which came after 11.0
- **Backports from Wine master after 11.21** (seven upstream commits, cherry-picked with their
  origin): a thread terminated after it has sent its `init_thread` request but before the
  server has read it no longer blocks forever in `read_reply_data()` with its pipes — the write
  end of the reply pipe is closed right after it is sent to the server, so the read sees
  end-of-file (ntdll, Wine bug 60663; adapted to the 11.0 `server_init_thread()`); a request
  that takes an fd from the client no longer returns the `STATUS_INVALID_CID` that a stray fd
  of an already terminated thread leaves behind, so `NtCreateThreadEx()` no longer reports a
  thread it created as failed (wineserver, Wine bug 60672); `CreateCustomFontCollection()`
  skips a file the font-set builder does not support instead of failing the whole collection
  (dwrite, Wine bug 60626); `ID2D1TransformedGeometry::Tessellate()` applies the geometry's
  own transform, which it computed and then dropped (d2d1); and three failure paths release
  what they hold (d2d1: the shared bitmap, the factory reference of a gradient stop
  collection, the effect vertex buffer). Measured with `scripts/repro-post-1121-backports.sh`:
  eight threads that each create 500 suspended threads and terminate them right away lost
  68–78 creations per run to `STATUS_INVALID_CID` (in one run already the creation of a worker
  thread) and left 736–801 Unix threads and 6636–6909 fds behind in the process; now none of
  either in three runs. A 10×10 rectangle geometry scaled by 3 tessellated to 10×10, now to
  30×30; a custom collection of `win.ini` and `tahoma.ttf` failed with `DWRITE_E_FILEFORMAT`,
  now it holds one family. `d2d1_test d2d1` (llvmpipe) and `dwrite_test layout` fail in the
  same places before and after. Not taken: the transform-graph rework of the same week (Wine
  bug 60677) — on 11.0 no draw path reads the render info of a custom effect's transform
  nodes, and the rework turns the creation failure for a node that is no draw transform into
  an effect created without render info
- **Backports from Wine 11.22** (three upstream commits, cherry-picked with their origin): the
  Unix side of crypt32 opens a certificate file as a stream and closes it once —
  `import_certs_from_file()` closed the descriptor with `fclose()` and
  `import_certs_from_path()` closed the same number again, which hits whatever descriptor
  another thread was given in between (crypt32); a host root certificate that cannot be added
  to the cached store is skipped, where the code went on to set a property on and free a
  certificate context it had not received (crypt32); and a resource lookup with an explicit
  language ID that has no locale tries that ID, its neutral language and the neutral language
  again — since the preferred-UI-language backport from Wine 11.17/11.18 such an ID dropped
  out of the search list and `FindResourceEx()` failed (ntdll, Wine bug 60748). Measured with
  `scripts/repro-1122-backports.sh`: a resource stored only under language `0x8301` was not
  found (`ERROR_RESOURCE_LANG_NOT_FOUND`), now it is; opening the `ROOT` system store ended one
  `close()` with `EBADF`, the second one on `/etc/ssl/certs/ca-certificates.crt` (strace), now
  none; both probes give the same results on the Wine 11.22 build
- **Backports from Wine 11.23** (seven upstream commits by Nikolay Sivov, cherry-picked with
  their origin): a rounded rectangle that is a member of a geometry group is streamed into the
  group's path at its own place — its arcs carried a rotation of 90 degrees and four of the
  eight points had the radius applied with the wrong sign (d2d1); the arc-to-Bézier conversion
  maps the centre of the ellipse with the off-diagonal matrix elements in the right order,
  which moved the arcs of a rotated ellipse (d2d1); a geometry group that is streamed through
  a transformed geometry keeps the transform (d2d1); a contextual lookup reads its sequence
  lookup records as pairs of sequence index and lookup index, where every record after the
  first was read from the wrong offset (dwrite); a character map of format 10 is read with
  its 32-bit header fields (dwrite); a text layout that cannot allocate its cluster arrays
  clears the pointers it freed (dwrite); and an EUDC collection releases the font file stream
  when the family data cannot be created (dwrite). Measured with a test program through
  `ID2D1Geometry::GetBounds()`: a group holding the rounded rectangle (10,20)-(110,70) with
  radii 10 and 5 gave (-0.15,7.19)-(110.15,77.81), now (10,20)-(110,70); a group holding a
  transformed geometry (translation 100,50) of a group with the rectangle (0,0)-(10,10) gave
  (0,0)-(10,10), now (100,50)-(110,60); a path with one large clockwise arc from (100,100) to
  (200,150) of an ellipse with radii 80 and 40 rotated by 30 degrees gave
  (46.18,49.29)-(200.00,150.74), now (86.14,44.20)-(230.37,150.00), against
  (86.14,44.22)-(230.37,150.00) from the centre parametrisation of the arc. The Wine 11.23
  build gives the same three results. The d2d1 tests give the same counts before and after
  on both architectures
- **d3d11**: the immediate context exposes `ID3D11VideoContext1` (the methods beyond
  `ID3D11VideoContext` are stubs). WebView2 runtime 154's GPU process queries it right after
  `ID3D11VideoDevice1` while initializing DirectComposition and aborts with a CHECK when the
  query fails; it crashed six times at startup until Chromium fell back to a software
  compositor, which is also the configuration the tooltip crash below surfaced in. With the
  interface the first GPU process survives and composites normally.
- **d3d11**: `ResolveSubresource()`, `CopyResource()` and `GenerateMips()` ignore a NULL resource or
  view instead of dereferencing it, for D3D11 (immediate and deferred context) and D3D10. All 36
  cases of eleven calls with NULL and a control are as on Windows 10, where only `UpdateSubresource()`
  faults; 18 of them faulted only here before. Guitar Rig 7 resolved from a texture whose
  creation had failed and ended about 8 seconds after its start on llvmpipe (issue 780)
- **d3d11**: on feature level 11_0 an 8xMSAA texture is created with 4 samples when the driver has no
  more. The feature level guarantees 8 samples for the common formats, llvmpipe stops at 4, and
  Qt 6 creates such textures without asking: the window of Guitar Rig 7 stayed black there and
  is complete now. `GetDesc()` returns 8, `CheckMultisampleQualityLevels()` still reports what the
  driver has. A driver with 8 samples (NVIDIA) is not affected. The d3d11 and d3d10core tests
  have the same failures as before on llvmpipe (issue 780)
- **opengl32, winex11**: a window with a single-buffered OpenGL pixel format shows what is drawn. An
  application that ends its frame with `glFlush()`, as is usual without a second buffer, got an
  empty window in 11.0, on NVIDIA and on llvmpipe: a new context did not know that it draws to the
  front buffer (backport of 59c0d332094 from Wine 11.8, and of 6802b32b385 from Wine 11.1, which corrects
  the copy back, both Rémi Bernon). On Mesa that copy reads a front buffer EGL does not have and erased the
  picture, so the back buffer is preserved over the swap there (`EGL_BUFFER_PRESERVED`), which
  Wine 12.0-rc3 needs as well. `projects/gl-single-buffer-755` draws full frames, full frames with
  `SwapBuffers()` and 24 squares one after the other: all right now on both drivers, before only the
  one with `SwapBuffers()`. `opengl32_test opengl` has no failure, as before. The report comes from
  dguedry/vstenv (Flux:: FluxCenter; issue 755). The copy back did not happen in 11.0, though: win32u
  did not load `glBlitFramebuffer()`, which the NVIDIA driver of the test machine hid because it
  copies on a swap. On a hybrid laptop with PRIME render offload FLUX:: Center stayed black and
  every other square was missing (report by manub5, giang17/wine issue 54). The function is loaded
  now, the scissor test of the application no longer limits the copy, and `SwapBuffers()` is followed
  by one as well; Wine 12.0-rc3 needs the last two. With a libEGL that makes the two buffers take
  turns (`flip/` in the project) 5 of 7 cases failed in 11.0 and 2 of 7 in 12.0-rc3, none now.
  On the laptop of the report (RTX 3060, driver 580.196.07) FLUX:: Center draws in 5 of 5 starts and
  all 24 squares are there with build 1625, black and 12 of 24 with build 1616 (tested by manub5)
- **opengl32 / win32u**: a context that was passed to `wglShareLists()` works when the DC of
  `wglCreateContext()` is gone. Wine 11.0 creates the destination context again on its next
  use; `win32u_wgl_context_reset()` destroyed the driver context first and then looked the
  pixel format up through the creation DC. After `ReleaseDC()` of that DC (a cache DC), with
  its handle given to another window, or with its window destroyed, the lookup failed and
  the context was left without driver context. `wglMakeCurrent()` then ran `strlen()` on the
  NULL result of `glGetString( GL_EXTENSIONS )` inside the Unix call with the WGL lock held:
  it returned FALSE, nothing was current, and the next WGL call of the process waited for
  the lock forever. The editor of a Waves plug-in (API-550A, WaveShell1-VST3 17.1) in REAPER
  stayed black and REAPER froze. Three changes: the context is created again with the pixel
  format stored in it (what c62a2c3c810 from Wine 11.2 does, without its split of the driver
  entry, which changes `struct opengl_funcs`); backport of ea502304ffb from Wine 11.2 (Rémi
  Bernon): the tracked attributes are copied into the new context on a temporary window
  instead of the creation DC — a clear colour set before `wglShareLists()` was lost once
  the DC was released; and the extension string is checked before it is measured (code
  replaced upstream in Wine 11.7). `sharelists.exe` (workspace `projects/wgl-sharelists-599`,
  eight cases, 64- and 32-bit, llvmpipe): 4 of 8 cases failed before, three of them with a
  teardown that never returned, the same with wine-stable 11.0; all 8 pass now, as on the
  11.22 branch. Wine's `opengl32` test: 4998 executed, 37 todo, 0 failures before and after,
  64- and 32-bit. The API-550A editor draws in REAPER, also after closing and reopening it
  twice (`:99`, llvmpipe) (issue 599)
- **wined3d**: a GDI present of a window below a top level of another process blits
  through a fresh cache DC instead of the one held since the swap chain was created.
  That DC keeps the device origin and visible region of the window's position at that
  time: `invalidate_dce()` runs in the process that moves a window, so a move of the
  foreign ancestor never marks it dirty in the presenting process. FL Studio's bit bridge
  (`ilbridge.exe`) parents the plug-in's popup into FL's frame; after the frame was
  dragged, every present of the plug-in's Direct2D swap chain (the GDI readback path, the
  window has no X window of its own) still landed at the old position — the plug-in
  image stayed there while the frame at the new position showed only the borders FL
  copies along at each drag step (dense vertical lines with a mouse drag, the "stripes"
  of issue 479). Measured on `:99` with a 400×150 px drag in 40 px steps: all presents
  after the drag went through the held DC at the old origin; with the fresh DC the image
  follows the frame and nothing is left behind. The held DC stays as it is, a GL context
  that is not forced to GDI is bound to it
- **wined3d**: a GDI present follows `WS_CLIPCHILDREN` and `WS_CLIPSIBLINGS` of the window also
  when they change after the swap chain was created. The DC held since then keeps the clipping
  the style asked for at that time. Pro Tools 2026.11 creates the swap chain of its floating
  "Clip Effects" window first and sets `WS_CLIPCHILDREN` when it puts the panel (Filters, EQ,
  Dynamics) into the window, a JUCE 7 window drawn with GDI: each present of the window went
  over the panel, which left a grey box, with parts of the panel after a click on a clip. The
  present now takes a fresh cache DC once the style differs, as it does below a top level of
  another process. A test program with a GDI child in a window with a swap chain (child window
  or top-level, the style never set, set before or after the swap chain, or removed, four swap
  effects) agrees with Windows 10 on what is visible after a present in all 32 cases, 24 before;
  the wrong ones were `SEQUENTIAL` and `FLIP_SEQUENTIAL`. The dxgi tests end with 66 failures as
  before (issue 815)
- **wined3d**: the frame of a composition swap chain that is repeated in its window is always a
  finished one. On `WM_PAINT`, on activation and every 200 ms the window's thread copies the last
  frame to the window again, and it read the buffer in which a present was putting the next frame
  together on another thread. With two layers on the window (one target with topmost and one
  without) that buffer holds the lower layer alone for a moment: the editor of oeksound soothe3
  turned black for one or two frames, 5 to 15 times in 38 s with REAPER for Linux and yabridge
  without a compositor (giang17/wine issue 34). Finished frames now go into a buffer of their own,
  and the window's thread reads that one. In a test program with a black layer below an opaque one
  that presents 60 times a second, sampled about 1700 times a second for 30 s, the window was black
  3 times before with the timer alone and 90 times with 161 repaints a second, for 6 ms on average,
  and not once now. The additional copy takes 0.15 ms per present at 940x520 (1.26 ms before, 1.41
  now, llvmpipe). The two-target test agrees with Windows 10 in the same 39 of 52 lines as before,
  the dxgi tests end with the same 66 failures (issue 820). soothe3 1.1.1 itself, filmed at 60
  frames per second for 38 s per session without a compositor, has no black frame with build 1664
  in nine sessions with REAPER for Linux and yabridge (six on Intel, three on NVIDIA with PRIME
  render offload) and three with REAPER for Windows; build 1625 had 3 to 7 per session with
  yabridge on the same evening (tested by manub5)
- **wined3d**: a present of part of a child window with a copy swap effect reaches the screen.
  A Direct3D 9 swapchain with `D3DSWAPEFFECT_COPY` may present a rectangle and leave the rest of
  the window as it is. Wine sends such a present through the GDI blit, because a GL drawable
  does not keep its content over a swap, and the whole presents of the same swapchain through
  GL. For a child window the two do not meet: its GL frames are copied to the screen from its
  client window, and GDI output into it stays in a part of the window surface that is not put
  on screen. WPF with hardware rendering presents the first frame of a window as a whole and
  every later one as the rectangle that changed; hosted in a child window (a WinForms
  `ElementHost`, as the TFMS window of the vatSys plug-in Maestro) its content stood still
  until a resize (giang17/wine issue 40, wine-dev issue 733; setting `DisableHWAcceleration`
  under `HKCU\Software\Microsoft\Avalon.Graphics` was the way around it). Unmodified Wine
  11.0 and 12.0-rc2 do not show the partial presents of a child window either and show those
  of a top-level window one present late. Such a swapchain now keeps what it shows in a
  texture of the size of the client area: every present writes its rectangle there, and a
  partial present draws the whole texture into the drawable and swaps. With five presents
  (whole, two rectangles, a small rectangle, whole) into a child, an overlapped and a popup
  top-level window through an additional and the implicit swapchain, the screen equals
  Windows 10 in 30 of 30 rows for 24 before (unmodified Wine 12), on llvmpipe as x86_64 and
  i386 and on NVIDIA; a WPF rectangle in an `ElementHost` that changes colour every 700 ms
  shows 8 of 8 colours for 2. After a resize of the child without a new swapchain a partial
  present shows the whole back buffer until the next whole present. The d3d9 and d3d8 tests
  `visual`, `device` and `d3d9ex` fail at the same lines as before.
- **wined3d**: what the fork adds to the way a swapchain presents — always the GDI blit,
  the GL swap whatever the swap effect, premultiplied alpha, the topmost of the two
  composition layers of a window — is kept in fields of the swapchain and no longer in
  flags of its description. The description is the application's, and its flags are
  replaced with those of a later call. `wined3d_device_reset()` does that, which cleared
  the preference for the GL swap a top-level window gets: a Direct3D 9 device with
  `D3DSWAPEFFECT_FLIP` presented through GL until its first `Reset()` and through the GDI
  blit, which reads the frame back, after it. Of three presents before and three after a
  `Reset()` with unchanged parameters 0 and 3 took the GDI blit, now 0 and 0
  (`D3DSWAPEFFECT_DISCARD` and `D3DSWAPEFFECT_COPY`: 0 and 0 before and after). On the
  rolling branch upstream's `wined3d_swapchain_resize_buffers()` replaces the flags as
  well since Wine 11.14, and a composition swapchain lost all four with its first
  `ResizeBuffers()`: oeksound soothe3 kept the frame its editor opened with there (issue
  656). Each new upstream swapchain flag also took the bit of one of the fork's at a
  rebase. The functions dxgi calls are unchanged. The tests of two composition targets on
  one window and of a third-party subclass on a target window give the same lines as
  before (39 of 52 as Windows 10; six scenarios pass, 64- and 32-bit). Minimal Audio Current, Serum 2, Trinity, Hotline and EPROM - Memory Rites in
  REAPER 7.82 create their nine targets on nine windows; the first four draw their
  editors, and a screenshot of EPROM's editor is the same pixel for pixel as before
  (issue 657)
- **wined3d (Vulkan renderer)**: the SPIR-V vertex and fragment pipes carry `state_nop`
  entries for the 13 fixed-function render states that the stateblock turns into
  replacement shaders (`LIGHTING`, `FOGENABLE`, `SPECULARENABLE`, `COLORKEYENABLE`,
  `RANGEFOGENABLE`, `COLORVERTEX`, `LOCALVIEWER`, `NORMALIZENORMALS`, the four material
  sources, `VERTEXBLEND`), as upstream `d231cb2832a` added them to the GLSL pipes. Without
  them `validate_state_table()` printed 13 `err:d3d:validate_state_table … should have a
  representative` lines at every device creation with `renderer=vulkan` (65 at SynthEdit's
  start). Nothing changes in behaviour: the Vulkan context checks none of these states,
  and `d3d9_test stateblock` gives the same results before and after, 64- and 32-bit.
  Upstream 11.20 still prints the lines
- **wined3d**: a 32-bit process keeps up to 1 GiB of buffer memory persistently mapped
  instead of 128 MiB, and index buffers are suballocated like vertex and constant buffers.
  With 64 MiB allocator chunks the old limit held two chunks; from the third one on every
  buffer object was unmapped after use, and the next `WRITE_DISCARD` map from that chunk
  was mapped through the command stream and waited for it. A dynamic index buffer was not
  suballocated at all while `ARB_draw_indirect` is available, so each of its
  `WRITE_DISCARD` maps created a GL buffer through the command stream and waited for it.
  d2d1 writes the vertices and indices of every primitive that way. vatSys (PE32, SharpDX
  Direct2D) redraws its whole map after each `ResizeBuffers()`: 35 000–42 000 waits and
  8–10 s per redraw, the map frozen for about 65 s after a window drag; now 30 waits, the
  next frame of the map about 180 ms after `ResizeBuffers()` (median, 63 resizes), and
  idle waits on its render thread from 494 to under 20 per second. Before an indexed
  indirect draw the indices of a suballocated index buffer, or of one bound at an offset,
  are copied to the start of a scratch buffer, since `glDrawElementsIndirect()` takes no
  offset into the element array buffer; this also makes the index buffer offset of
  indirect draws work, which was ignored before (`d3d11_test`: the 14 `todo` checks of
  `test_index_buffer_offset` pass, 32- and 64-bit; the test now uses a dynamic index buffer
  at an offset, which fails 8 checks without the copy). Under the new WoW64 mode, which
  this branch is built in, `opengl32` keeps the Vulkan mapping of a buffer until the buffer
  is destroyed, so the higher limit costs no address space there; a 32-bit Wine or an
  old-WoW64 build pays up to 1 GiB of the 32-bit address space for it
- **wined3d**: the limit on persistently mapped buffer memory of a 32-bit process is not
  applied where unmapping a buffer frees no address space. Under the new WoW64 mode
  `opengl32` gives a buffer storage a Vulkan allocation mapped at a fixed address, or
  pinned memory, and keeps it in place until the buffer is destroyed; above 1 GiB wined3d
  still unmapped every buffer after use, which freed nothing, and each later
  `NO_OVERWRITE` map of it went through the command stream and waited for it. wined3d now
  maps and unmaps a small buffer once when the adapter is set up and looks whether its
  address is still committed afterwards; if it is, the limit is skipped. Mesa maps through
  client pointer ranges that an unmap can give back and keeps the limit. vatSys (PE32)
  with four map windows, each on a Direct3D 11 device of its own, has 20 to 22 allocator
  chunks of 64 MiB mapped (1280 to 1408 MiB), with and without the change. In 15 s with 30
  tracks, 20 937 maps were not accelerated and the threads waited 174 726 times for the
  command stream on `d2d1-dcomp-11.0`, now none and 209; on the 12.0-rc2 branch 20 891 and
  64 412, now none and 411. There the 95th percentile of the gaps between frames of the
  main map falls from 72 and 86 ms to 44 ms with 60 tracks and from 107 and 113 ms to 79
  and 83 ms with 100 (two runs each way) at the same frame rate; on `d2d1-dcomp-11.0` the
  frame times stay within the variation between runs. All through GLX (`UseEGL=N`), NVIDIA
  580.196.07 (issue 764)
- **wined3d**: the command stream flushes the GL context when it runs out of commands, on a
  device that presents through GDI. A GL driver holds what it is given until its buffer is
  full or a flush, a swap or a read asks for it; an application that issues a few hundred
  draws per frame between long stretches of its own work never fills that buffer, and the
  GPU started on the frame when the present read it back. The present then waited for the
  whole frame on the command stream thread, and for as long the X server got nothing
  through to the GPU: a put of a window surface, and every request of any client behind
  it, waited too. Minimal Audio Current's Direct2D editor in REAPER (a composition swap
  chain on a child window, about 141 draws per frame, NVIDIA): the download of a frame
  took 17.9 ms at the median, 1.1 ms of that for the transfer; all window surface puts of
  more than 3 ms (113 of 399 in 12 s) fell into a download and carried 88 % of the time
  spent in puts, up to 20 ms each where a put takes 0.5 ms otherwise. Now the download
  takes 1.0 ms, and over two runs of 30 s each way the editor runs at 16.6 and 17.0 frames
  per second for 15.0 and 15.1, the main thread is blocked 9.5 and 10.2 % of the time for
  18.6 and 19.0 % (waiting for the X server 3.0 and 3.2 % for 12.7 and 13.0 %), the
  command stream thread takes 8.7 and 8.9 % of a core for 19.1 and 19.4 % and the X server
  3.7 and 4.0 % for 14.3 and 14.4 %. KORG's Trinity, which takes the same present path and
  issues the draws of a frame without a pause, is unchanged at 66 frames per second. A
  swap chain that swaps is not flushed. `WINE_D3D_IDLE_FLUSH=0` turns it off (issue 634)
- **wined3d**: buffers that Direct3D 10 and 11 applications only write are created without
  `GL_CLIENT_STORAGE_BIT` on the NVIDIA driver, in 64-bit processes. With the flag a draw
  takes about 0.6 us more on the GPU for each vertex attribute that
  `glVertexAttribPointer()` has pointed into the buffer, and the vertices of Direct2D have
  up to nine of them; the command stream thread waits for that time when it reads the frame
  back for a GDI present. 1420 small text draws into a 64-bit HWND render target take 16.0 ms
  per frame for 24.3 ms (RTX 2000 Ada, driver 580.196.07); the same load in a 32-bit process
  takes 16.3 ms before and after. The memory stays in the system memory, but it is
  write-combined now, as dynamic buffers are on Windows: reading it with the CPU is slow.
  Buffers that can be read and devices below feature level 10, where wined3d may have to
  fetch the contents of a dynamic buffer, keep the flag, and so do 32-bit processes and other
  drivers. Checked in Studio Pro 8, Serum 2, with the d3d10core and d3d11 tests and with 60
  Direct2D pictures that are byte-identical. How much an application gains was not measured
  (issue 747)
- **wined3d**: releasing a swap chain detaches its front and back buffers and the GL
  contexts from it on the command stream thread, before it is destroyed. A context keeps a
  pointer to the swap chain it last drew to and takes it from the texture whenever it is
  acquired for a texture of another swap chain. The release drained the command stream and
  cleared the contexts on the application's thread; the command stream thread, idle from
  that moment, flushes the context (issue 634) and acquires it for its current render
  target, and when that was a back buffer of the swap chain being released, the context was
  attached to it again and read freed memory on every acquire from then on. Pro Tools
  2026.11 releases the swap chain of its splash screen right after drawing the last frame;
  with the splash drawn (issue 705, above) it ended during start in 4 of 10 runs with an
  access violation on the command stream thread, in none of 13 now. A program that releases
  200 swap chains, each right after a Direct2D draw that was not presented, left 96 to 97
  contexts on a freed swap chain per run, none in five runs now (64- and 32-bit); the dxgi,
  d2d1 and d3d9 device tests fail at the same lines as before (issue 705)
- **opengl32 (WoW64)**: the Vulkan mapping behind a persistently mappable GL buffer is kept
  for the lifetime of the buffer instead of being created and destroyed around every
  `glMapBufferRange()`/`glUnmapBuffer()` pair. 32-bit wined3d does not keep its buffer
  objects mapped (`wined3d_map_persistent()` is false on 32-bit), so every upload maps and
  unmaps the 64 MiB allocator chunk; on WoW64 each of these went through `vkMapMemory2KHR`
  (placed) and `vkUnmapMemory2KHR`, which the NVIDIA driver implements as two 64 MiB `mmap()`
  calls per cycle (`PROT_NONE` over the range to release it, `MAP_SHARED` on `/dev/nvidiactl` to
  map it again) plus control ioctls. vatSys (PE32, SharpDX Direct2D) made
  ~1000 such cycles per second, the `wined3d_cs` thread spent 85 % of its time in them, the
  radar map only appeared after a window move and zooming, resizing and the whole UI lagged
  by seconds (WineHQ bug 60354 reports the same for 32-bit games). With the mapping retained
  the chunk is mapped once: `mmap` 5760 → 206 and `ioctl` 17 861 → 2440 in a 3 s sample of
  the CS thread, and none of the remaining `mmap()` calls maps 64 MiB any more (the driver still
  opens `/dev/nvidiactl` for about 40 small mappings per second). The 32-bit reservation of the address
  range was already kept across unmaps, so this costs no additional address space; the
  retained mappings show up in the process RSS (13 chunks, ~830 MiB for vatSys). The
  `VkApplicationInfo` of the Vulkan instance that this path creates now carries the right
  `sType` and `apiVersion = VK_API_VERSION_1_0`; the loader no longer prints
  `VkInstanceCreateInfo::pApplicationInfo::apiVersion has value of 0` at every GL context
  creation. Mesa drivers were never affected (upstream MR 11579 adds a driver-side mapping
  extension for them); upstream 11.20 still re-creates the mapping on every cycle
- **wined3d (GDI present and pending repaints)**: a present that reaches the window through GDI
  no longer validates the window. It runs on the command stream thread, after the application
  has continued, so an `InvalidateRect()` issued in between lost its `WM_PAINT`. JUCE 8
  repaints only from `WM_PAINT` with Direct2D: Minimal Audio Current left its preset browser
  and its update popup on the screen after closing them and drew an opened popup only in part.
  Dirty rectangles beyond the sixteenth of a `Present1()` are merged into the last one instead
  of being dropped; JUCE 8 reports 18 per frame for an animated interface (issue 465)
- **wined3d (`Present1()` with a scroll rectangle)**: the area an application marks as scrolled
  is moved in the composition buffer before the dirty rectangles are copied over it. dxgi
  passed on only the dirty rectangles, and the kit list of Groove Agent 5, which redraws just
  the strip the scroll uncovers, stood still while its edges changed
- **wined3d (sRGB render target views)**: a view with an sRGB format encodes on every swap
  chain that keeps its back buffers, which leaves out only `SEQUENTIAL` ones with more than
  one. It worked with a single back buffer only; otherwise the application drew without the
  encoding, although `CreateRenderTargetView()` had reported success. The present blit no
  longer encodes a second time on a drawable with sRGB capability (after upstream merge request
  10567) (issue 203)
- **wined3d (empty scissor rectangle)**: a scissor rectangle with `right <= left` means that
  nothing is drawn. The negative width was passed to GL, which rejected the whole call, so the
  previous rectangle stayed in force. Fender Studio Pro 8 did this 7107 times in one run while
  a selection was dragged; none now
- **wined3d, dxgi (VirtualDJ)**: all DXGI factories of a process share one wined3d. Creating a
  factory initialised the adapters every time, 36 ms on llvmpipe and 60–480 ms on an NVIDIA
  card; VirtualDJ 2026 calls `CreateDXGIFactory1()` before every frame and now presents 300
  frames per second on Xvfb instead of 20. A `FLIP_SEQUENTIAL` swap chain whose back buffer has
  a format GDI cannot take, such as `R8G8B8A8_UNORM`, is presented through GL again; the fork
  sent it to the GDI blit, which drew nothing, and both VirtualDJ windows were black
- **dxgi (tooltips and composition windows)**: a small popup without owner or caption that
  presents through a composition swap chain is treated as a popup also when it is the first
  target of the process, and its `WM_PAINT` reaches the application. The tooltips of Groove
  Agent 5 turned black after about 200 ms, when a timer presented a back buffer they had never
  drawn; 24 of 24 keep their picture now. The hidden window of a composition swap chain is
  destroyed on the thread that owns it when another thread releases the swap chain; it used to
  stay behind (issue 149)
- **dcomp (surfaces under a surface root)**: the window of Cubase 15 is a tree of composition
  surfaces, and the application relies on what the documentation says about them.
  `IDCompositionSurface::Scroll()` moves the content (arrangement, ruler and track list came
  apart into bands when scrolled, issue 332); `IDCompositionVirtualSurface::Resize()` keeps it
  (the tool bar stayed black after the start, issue 329) and `Trim()` discards what lies
  outside its rectangles (issue 331). Surfaces below a surface root are read back and drawn at
  any depth, and a change in one of them is a reason to present: the playhead and the vertical
  scroll bar were missing (issues 330, 333, 334). A premultiplied root on a window with
  `WS_EX_NOREDIRECTIONBITMAP` shows what is behind the window where it is transparent, and a
  target on a child window is composed over the one of its ancestor; the splash had black
  corners and a black band in place of its progress bar (issue 335). A frame presented before
  `ShowWindow()` is restored on `WM_PAINT`; the tool bar of The Grand 3 stayed black until the
  pointer moved over it (issue 322)
- **dcomp (animations, `IDCompositionVisual3` and frame statistics)**: `CreateAnimation()`
  returned `E_NOTIMPL`, so an application set its final values at once. Animations of a
  visual's offset and opacity now run at about 60 steps per second, with cubic, sinusoidal,
  repeat and end segments; transforms and clips are not animated. Cubase 15 creates 130 of them
  per start (issue 364). `IDCompositionVisual3` provides opacity and visibility of a visual
  (issue 363). `GetFrameStatistics()` reports a frame clock with the refresh rate of the
  primary display instead of zeros; in 30 s of playback Cubase 15 waits for a commit 1828 times
  instead of 2994 (issue 358)
- **Backports from Wine 11.1 to 11.9** (34 upstream commits, the groundwork of the Direct2D
  changes and single fixes around it): `ID2D1PathGeometry::Stream()`, arcs approximated by
  Bézier segments with the right rotation, geometry groups that hold a path of their own,
  `GetGlyphRunWorldBounds()`, `ID2D1StrokeStyle1`, `Flush()` returning success, brush opacity
  clamped, NULL accepted as the input of an effect, and no reference on a layer that is
  recorded into a command list (d2d1); format conversion in the Vulkan blitter, the pixel
  format of the backup DC, and the raw flag for a resolve of Direct3D 10 and later (wined3d);
  font fallback and locale list (dwrite); time source and scrubbing in the audio renderer and
  the state of the session clock (mf); a division by zero (winealsa). In the devel branch they
  are part of the base
- **dcomp, wined3d**: a WebView2 view at rest no longer keeps the CPU busy. Chromium does not
  commit when a view has a new frame, so dcomp looks for one every 16 ms (at the earlier 100 ms
  every view ran at 10 frames per second, issue 164). Each of these ticks read the window back,
  hashed it and composed all leaves, only to find out that nothing had changed, and did so for
  completely covered views as well; a visible view with a hole in its clip was copied to the
  window every time. wined3d now numbers the finished frames of a swapchain leaf and announces
  each to the target window, which composes it at once. A tick compares the numbers, the placement
  and the clip first and ends there if they are the same. A visible view is still composed
  completely every 100 ms, to notice when the window has lost its content (issue 107). Power BI
  Desktop 2.158, five large views over each other, with the sample report at rest on 12.0-rc3, in percent
  of a core: the thread of the window 71 before and 9 now, Xorg 37 and 10, KWin 54 and 11, and
  the window is pixel-identical. In a WebView2 test window an animation of 3 s left out 4 or 5
  frames on 12.0-rc3 and 7 on 11.0 before and none now, and 30 of 30 single changes show the right
  picture as before. Trees with surfaces or composition textures are composed on every tick as before.
  `WINE_DCOMP_IDLE_GATE=0` turns the check off (issue 830)

### Windows, surfaces and input (winex11, win32u, wineserver)

- **Two DComp targets on one window**: Windows lets a window carry one target created with
  `topmost` set and one without and composes the topmost tree over the other. Here the two
  swapchains replaced each other on the window, and the transparent parts of the topmost
  one arrived as black: the editor of oeksound soothe3 1.0.6, which draws its spectrum into
  a topmost target 60 times a second and its JUCE interface into the other one, stayed
  black in REAPER (giang17/wine issue 33, reported and analysed by kn9ff). wined3d now
  puts both layers into every frame it presents; a top-level window, which presents
  through GL while it has one target, takes the GDI present while it has both. Measured
  against Windows 10 with two swapchains on one window (opaque blue below, transparent
  with a red and a half transparent green square on top): Windows shows blue, red and
  green over blue (0,128,127) in all six orders of creation and presents, with both layers
  presenting from two threads, and when the second target is created after the first has
  presented; the fork showed one layer or the other -- on a top-level window, with single
  presents, that of the target created first whatever was presented last -- and now gives
  the same values on a child and on a top-level window. Below a target that stands alone
  Windows shows the GDI content of the window where the tree is transparent (white class
  brush: 255,255,255 and 127,255,127 under the half transparent green; a yellow fill on
  `WM_PAINT`: 255,255,0 and 127,255,0); the GDI present, the one a child window gets, now
  puts the colour of a solid class background brush there, where it showed black. None of
  the nine target windows of Minimal Audio Current, Serum 2, Trinity, Hotline and EPROM -
  Memory Rites has such a brush (JUCE and VSTGUI: none; Chromium: black, and no
  redirection bitmap), so nothing changes for them. Still different from Windows: what
  the window draws on `WM_PAINT` below a single target, the window's content below a
  single target on a top-level window (GL present), leaves below the topmost root while
  the window has both targets, and the error for a second target of the same kind
  (`0x88980800`; the fork lets the new target take the window over and says so in a
  FIXME -- the five applications create one target per window and none on a resize).
  soothe3 1.0.6 itself in REAPER 7.82 shows its interface and, while audio runs, the
  display that follows the signal over it (checked on KWin X11 with an NVIDIA card); its
  log has neither the FIXME for a second target of the same kind nor the one for leaves
  below the topmost root, so it reaches none of these differences while its editor is open
- **winemenubuilder**: a shortcut without arguments no longer produces a desktop entry whose
  `Exec` line ends in an empty `""` argument (backport of 1977760e374 from Wine 11.19). vatSys,
  which registers the `vatsys://` URL protocol, exited silently during its .NET start-up when
  launched with that argument from the desktop icon Wine had generated: no window, no crash,
  nothing in its own error log
- **winemenubuilder**: the waits for the menu-building semaphore and for the parent process
  dispatch the messages that arrive in the meantime; the first message used to end them as a
  failed wait. `winemenubuilder <lnk>` started in a prefix that was not running wrote no entry
  and logged "failed wait for semaphore": `wineboot` starts `winemenubuilder -a -r` at every
  prefix start, which holds the semaphore while it refreshes the file associations, and the
  second process received a window message during that time (the X11 state notification for
  its OLE apartment window, which is a top-level window there, issue 586). On the desktop
  display 0 of 3 cold-prefix runs wrote the entry before and 5 of 5 after; wine-stable 11.0
  fails the same way, 0 of 3 (issue 484)
- **Per-pixel alpha for GPU-painted layered windows**: `DwmExtendFrameIntoClientArea`
  with `margins = -1` asks for full glass, which on Windows makes the client area
  per-pixel alpha capable. Wine stubbed it, so a plugin dragging a bitmap around — Serum
  2's envelope, LFO and macro handles — showed an opaque black box instead of the bitmap.
  Alpha capability is now a property of the window: dwmapi records the request, winex11
  keeps it in the window data, and both the window and its GL child end up on an ARGB
  visual, chosen once when the window is created so no visual switch happens mid-drag.
  A GL drawable released through `ReleaseDC` is parked on the window for the next DC
  instead of being rebuilt every frame. Measured over a 20 s drag: one GL client window
  instead of 8, no sample without a window, no brightness jump in the dragged bitmap.
  On by default; `WINE_ARGB_PIXFMT=0` turns the whole path off without a rebuild. Smoke
  tested across Korg Trinity, EPROM Memory Rites, FL Studio, Fender Studio Pro 8 and
  Ableton Live 12
- **dwmapi**: `DwmEnableBlurBehindWindow()` makes a window transparent where its pixels are. It
  returned `E_NOTIMPL`, and Qt 6 calls it for every transparent window it draws with the GPU: such
  a window came up opaque, so Komplete Kontrol 3.5.5, which draws its menus in a window of the size
  of the screen, turned the whole screen black behind an open menu. The call now makes
  the same request as full glass (entry above), and `fEnable` FALSE takes it back; return
  values for 16 calls with odd arguments are as on Windows 10. Test program with a GDI bitmap, GDI
  fills and a premultiplied DirectComposition swapchain, with and without `WS_EX_LAYERED`: the call
  as Qt makes it gives the colours of Windows 10 in 6 of 6 cases and in none before, on
  llvmpipe and on NVIDIA. What lies behind the window is not blurred, and a call after the window
  has been painted has no effect unless it is layered and painted with GDI. The view popup of
  Dorico 6, which makes the call as well, has round corners now; Vienna Assistant and
  Kontakt 8 are drawn as before (issue 779)
- **winex11**: an application that leaves the maximized state while keeping its window
  rect no longer ends up at the geometry the window manager remembers from before the
  maximize. With the rect unchanged there was nothing to request, so the window manager's
  own restore geometry was adopted; it is now answered once with the application's rect,
  which is where Windows leaves the window. Qt 6.5's `QWidget::restoreGeometry()` does
  exactly this with a snapshot taken while maximized: Dorico 5 dropped out of its maximized
  window on every switch to Engrave mode and every lower-zone toggle and shrank to its
  previous size; it now stays screen-sized, only the maximized flag is gone, which is what
  the application asks for (issue 18 on the public repository)
- **winex11**: fullscreen switches hold against the window manager's own reconfiguration.
  After a decoration or `_NET_WM_STATE` change the first `ConfigureNotify` that carries the
  serial of our configure request but another geometry is the window manager's reaction to
  that change, not its answer; it is no longer adopted, the desired geometry is requested
  once more (Ableton Live 12 came back from F11 smaller by the frame extents every time —
  upstream behaviour up to 11.18). And KWin acknowledges `_NET_WM_STATE_FULLSCREEN` before it
  reconfigures the window: the config from before is now waited out instead of applied, which
  took the window out of fullscreen again (Fender Studio Pro 8 reached fullscreen in about
  half of the attempts, a regression of this branch); DComp window support, backing store; ownerless TOOLWINDOW popups are no
  longer folded into the active window's group, given a transient_for owner, or mapped as
  UTILITY — this fixes sticky, wrongly decorated and always-on-top plugin menus on KDE;
  the opaque black X expose background is suppressed while a GL/D3D client window is taken
  off the screen for offscreen rendering, so the client area no longer flashes black for a
  frame (visible in Ableton Live 12 when toggling the Learn View panel); windows that are
  neither DirectComposition swapchain windows nor layered no longer have an X background
  at all (backport of `73f7ca409a9` from Wine 11.23, which reverts `9339e6cc854`, together
  with `b591edd78a7`, which clears the padding of a window under display mode emulation
  instead): the X server filled a newly revealed area black until the application painted
  it, now it leaves there what was on screen. A test window that paints 400 ms after
  `WM_PAINT` and grows in six steps showed black for 2300 ms in sum when it resized itself
  and for 2381 ms when the window manager resized it (NVIDIA, kwin_x11, 60 fps capture),
  and the previous screen content for that time afterwards, with no black frame; shown
  again after being hidden, four times, 813 ms and none. The suppression above has no
  background left to suppress; a window hidden
  while its map was still unacknowledged no longer stays mapped and unpainted for the
  session (upstream fix for Wine bug 59932, cherry-picked; FL Studio's Browser panel at
  startup); a per-pixel-alpha layered window on a 32-bit visual no longer gets a bounding
  shape on every change of its contour — the compositor composes the alpha itself, and
  the shape update made KWin repaint between the resize and the new image of an
  animated popup, which showed a strip of it or nothing for single frames (FL Studio's
  About fruit, 16 flickers in 36 test cycles against 0); the mask is kept as the input
  shape, so clicks on transparent pixels still pass through, set after the image is in
  place and at most once a second during an animation; since the mask no longer cuts the
  window, the pixels a `ULW_COLORKEY` colour key removes are cleared to transparent in the
  image itself — they stay opaque in the surface, and with the bounding shape gone an
  `UpdateLayeredWindow()` colour key had no visible effect at all (Microsoft Agent's
  characters on a solid box; a 128×128 probe now keeps exactly its unkeyed 64×64 square,
  like vanilla Wine); a colour key given as `PALETTEINDEX` keys nothing, as measured on
  Windows 10, where Wine used to turn it into black and cut away the black pixels
- **Window-surface repaints (win32u, winex11)**: a series of erase-and-repaint races in
  the window-surface path. Flushes are held back while an erase waits for its repaint,
  `XShmPutImage` is waited for before the surface is painted into again, a new surface
  inherits its predecessor's pixels, a move invalidates a top level only when its size
  changes and a child window only when its parent lays it out (see the win32u entry for
  issue 587 below), the xrender PutImage path is flushed, and a client window that will render offscreen is
  created under the dummy parent. Seen as MDI captions going dark during a resize, a
  black toolbar after a menu and a stale MDI client after a drag in SynthEdit 1.5, and as
  a one-frame black flash on a fast resize in FL Studio. An empty surface clip region now
  disables the flush instead of lifting the clip: a top-level covered completely by a
  child with a pixel format has nothing left to flush, and the unclipped flush painted the
  surface over what the child had presented. A plug-in editor embedded by yabridge is
  exactly as large as its top-level, so Mercurial Tones Dagon, which places a Direct3D 12
  child over its whole editor, stayed black there while it rendered in a Wine-hosted DAW
- **winex11, wineserver**: a window painted through `UpdateLayeredWindow()` shows its
  window surface even when a Direct3D swap chain targets it. The client window the swap
  chain puts on the top-level is rendered offscreen, so it no longer covers the surface,
  and the surface region of a layered window without layered attributes keeps its client
  area despite the pixel format. WPF renders a popup through Direct3D 9, hands the frame
  to `UpdateLayeredWindow()` and never presents again; the client window then showed a
  stale frame or undefined pixmap content, and SynthEdit 1.5's menus came up as a copy of
  the screen below them or black once the empty-region flush above was disabled. WineHQ
  bug 60173 reports the same for every WPF menu, tooltip and `AllowsTransparency` window.
- **winex11**: the present blit that `x11drv_client_surface_reblit()` repeats on a
  `VisibilityNotify` is dropped for a window's own swap chain once the window shows
  `UpdateLayeredWindow()` content. WPF creates a Direct3D 9 swap chain for an
  `AllowsTransparency` window, presents it once at start-up and from then on only hands
  frames to `UpdateLayeredWindow()`; the pending blit was replayed on the `VisibilityNotify`
  that follows a resize, over the window surface flushed a moment before, and only the parts
  a later flush covered came back. NinjaTrader 8's welcome window grows from 378×550 to
  902×502 for its trading-mode page and kept an L-shaped hole at its top-left corner (376×127
  plus a 56 px column, 68 744 pixels with alpha 0 in the two measured starts, showing stripes
  or a cyan tint from the undefined pixmap of the resized offscreen client window).
  `scripts/repro-513-ulw-reblit.sh` shows 188 752 magenta pixels of a 902×502 window before
  and 0 after. A child's swap chain inside such a window is still repeated.
- **wineserver, winex11**: a child window of another process with
  `WS_EX_NOREDIRECTIONBITMAP` shows its DirectComposition content over a top-level painted
  through `UpdateLayeredWindow()`, as the DWM composes it on Windows. Such a top-level
  hands out a one-pixel surface rect that keeps GDI out of it and its children, and dcomp
  delivers a tree through GDI; the DC of that child now keeps the top-level's client area,
  also when the child's class has `CS_PARENTDC` and its DC is clipped like the parent's
  (only the top-left pixel showed the tree before, WineHQ bug 58921 comment 16). The
  top-level's surface flush leaves the child alone like any foreign child, also when the
  child carries `WS_EX_TRANSPARENT` (Chromium's "Intermediate D3D Window" does) or
  covers the whole window: an empty surface region no longer means an unclipped flush for
  a layered window. NinjaTrader 8's chat window, a WPF layered window around a
  WebView2 page, showed only its grey background (WineHQ bug 58921). A child of the
  layered window's own process still shows nothing, since it paints into the layered
  surface that the next `UpdateLayeredWindow()` overwrites
- **wineserver, winex11**: an OpenGL child window that draws on demand keeps its picture
  when a window above it in the window tree moves, also when the child belongs to another
  process (four commits from Kuenec, giang17/wine pull request 36). The frame of an
  offscreen client surface is only in the top-level window, at the place the surface had.
  winex11 copies it again when the surface has moved; the server tells the process that
  owns a pixel format window when an ancestor moved it, keeps the DC of another process
  out of the pixel format windows below its window, and invalidates the windows of other
  processes in a subtree that moved. Measured with the test program of the pull request
  (a frame, a movable form, a panel and a 480x300 OpenGL child that draws once and then on
  `WM_PAINT`; 60 captured frames per second, a frame counts when the whole picture
  shows): with the child in the host's process 14 of 180 frames while the form moved,
  now 180 of 180; with the child in a second process 0 of 180 while the host repainted,
  0 of 180 while the top-level moved and 0 of 120 afterwards, now 180, 180 and 120 (Xvfb
  with llvmpipe; on the devel branch with NVIDIA 13 of 180 and 180 of 180 for the first
  case, 0 and 180, 180, 120 for the second). FabFilter Pro-DS 1.32 in FL Studio 26.2.3 follows
  its window: after each of ten moves the picture is identical to the one before the first, in
  three runs each on Intel UHD (Mesa 26.2.4) and on an RTX 3060 with PRIME render offload, with
  build 1664; `d2d1-dcomp-11.22` without the four commits had 4 of 10 on Intel, and on NVIDIA
  10 of 10 with the picture behind the window during the move (tested by manub5, giang17/wine
  issue 58). The pull request also names an OpenGL editor in FL Studio's plug-in bridge and the
  WebView2 panel of iZotope Nectar 4 Voices; these are not measured. The opengl32
  test of rendering into a window of another process, the time until the GDI output of a
  child of another process shows (0.0 to 0.1 s) and `user32:msg` (28 lines) are the same
  before and after; `user32:win` reports no line it did not report before
- **winex11**: an offscreen OpenGL drawable presented through EGL waits for its swap with
  `glFinish()` instead of `eglWaitClient()` before the present blit copies it (from Johnny
  Wishoff, giang17/wine pull request 38). The pull request measured `eglWaitClient()` at
  18-19 ms per swap under Xwayland on NVIDIA, against about 2 ms for `glFinish()`. FabFilter
  Pro-Q 4, whose OpenGL editor is a child window and therefore always offscreen, ran at 37
  instead of 60 frames per second in REAPER for Linux over yabridge, and quitting REAPER
  stopped in `IPlugView::removed()` of the editor in 3 of 3 runs; now 60 frames per second
  and a clean quit in 3 of 3 (Plasma Wayland with KWin 5.27, Xwayland 23.2.6, NVIDIA 580).
  Under X11 both waits give 60 frames per second. The wait itself came in for the black
  Studio Assistant popup of Studio Pro 8 (issue 308); that popup no longer comes up black
  even without any wait (0 of 12 under X11 and under Xwayland), and with `glFinish()` it
  stays at 0 of 12 in both
- **winex11**: an offscreen OpenGL drawable presented through EGL is shown with the frame that
  was swapped, not with the one before (issue 746). An OpenGL or Direct3D child window is
  presented by copying its redirected client window, and with a swap interval the swap lands
  there with the next refresh of the monitor only; `glFinish()` (the entry above) does not wait
  for that. In a row of swaps the copy took the frame before in 297 of 300 cases (NVIDIA 580,
  Xwayland, KWin 5.27): everything was shown one frame late, and the last frame of a row not at
  all until the application drew again (0 of 24 runs, unmodified Wine 12.0-rc2 as well). Such a
  drawable is now swapped without an interval, copied, and the swap returns when the next frame
  of the monitor begins: 300 of 300 and 24 of 24, with 60.1 frames per second for an interval
  of 1 and 30.1 for 2 on a 60 Hz monitor. `eglWaitClient()`, used before `glFinish()`, showed
  the right frame but held every such window at 53 frames per second or less. vatSys, which
  draws each of its map windows without a pause, uses 33 to 35 % of a core instead of 44 %
  with four of them and no aircraft drawn (giang17/wine issue 46). Drawables that are on screen keep
  their interval
- **winex11**: a DC on a window whose top-level belongs to another process takes the
  visual that top-level was created with instead of the default one. The xrender picture
  format follows the DC's visual, and a format whose depth differs from the drawable's makes
  `XRenderCreatePicture` fail with BadMatch, a fatal X error. WebView2's GPU process
  presents a DirectComposition swap chain into its intermediate D3D child window under the
  browser process's tooltip top-level, which carries a depth-32 ARGB visual
  (`WS_EX_NOREDIRECTIONBITMAP`); the GDI present of the first tooltip killed the GPU process
  (Splice INSTRUMENT with WebView2 runtime 154). The visual id is published on the window as
  a property next to the X window id, so the lookup is a client-side `XGetVisualInfo`
  without a round trip.
- **hidparse.sys**: a HID device whose report descriptor lists 32 or more single usages in the first
  input, output or feature item is no longer refused. The array for them grew once, to 32
  entries, and the list of one item ended at 255, so the device did not appear at all. Of 18
  synthetic descriptors with 1 to 5000 usages (`projects/hidparse-limits-684`) 12 were handled
  wrongly before and none is now: up to 629 usages every value lands in its own place, and from 630 on,
  where the 16-bit size of the preparsed data ends, the descriptor is refused. Before, one with
  1000 usages in small items was accepted with its size cut off to 38524 bytes. The HID driver
  test of dinput passes. The report comes from dguedry/vstenv (Komplete Kontrol S88 MK1, 264
  usages in one item); not tested with the device (issue 684)
- **win32u**: `ShowWindowAsync()` returns TRUE for a window of the calling thread. Wine
  shows such a window directly and returned whether it had been visible before, so a
  hidden window gave FALSE although it was shown; the return value tells whether the
  request was started. The OpenGL view of the Waves V17 plug-ins shows its window this
  way and takes a 0 with a last error set for a failure; the editor then went on without
  its frame and read through a NULL pointer. Waves Flow Motion crashed REAPER when it was
  inserted (WaveShell `+0x86b80`), and through yabridge the same fault ended in the stack
  overflow described under *ntdll (exceptions through Unix frames)*. Test program: the
  hidden window of the own thread gave 0 and gives 1, a visible one, windows of another
  thread and an invalid handle are unchanged. Flow Motion's editor opens in REAPER and
  can be operated
- **win32u / wineserver (hook chains)**: a thread keeps the hooks it calls for a hook id
  and asks the wineserver only when the hooks of its queue change; the server counts every
  change in the queue's shared memory (from Kuenec, giang17/wine pull request 36).
  Calling a hook took a server request to start the chain, one for each
  `CallNextHookEx()` and one to finish. FL Studio 2026 sends itself thousands of messages
  per second, and a plug-in that sets a `WH_CALLWNDPROC` hook on its thread puts a hook
  call on each: with the editor of Minimal Audio Current open, 9211 `WH_CALLWNDPROC` calls
  per second (REAPER: 81). FL's main thread went from 14.4 to 11.2 % of one core, the
  wineserver from 8.0 to 4.5 %, the main thread's context switches from 25900 to 7800 per
  second (devel branch, NVIDIA). `SendMessage()` to a window of the own thread with one
  `WH_CALLWNDPROC` hook takes 0.61 µs instead of 10.62 µs (0.35 µs without a hook). The
  order of calls in a chain whose hooks remove themselves is the same as before and as on
  Windows 10; low-level and WinEvent hooks are not cached. `user32:msg` reports the same 28
  lines before and after, `user32:input` the same apart from one line that varies between
  runs
- **win32u / wineserver (layered child windows)**: a child window that is given a bitmap
  through `UpdateLayeredWindow()` shows that bitmap over everything its top-level window
  draws, as on Windows, and is not asked to paint. Before, such a child got a window
  surface and a host window of its own: a window procedure that does not validate (the
  editors of iZotope's plug-ins, according to giang17/wine pull request 36) received
  `WM_PAINT` without end, 124368 in one second in a test program, and no timer of the
  thread ran. The bitmap is now kept and blended over the bits of the top-level window's
  surface for the duration of each flush; the surface never holds it. The server takes the
  child out of the regions its parent and siblings are clipped by and gives it no visible
  region (new paint flag, server protocol 934). Three commits of the pull request
  (Kuenec) take the bitmap away from a host window of its own and keep `WM_PAINT` from
  the window procedure; the composition replaces their drawing into the surface, which
  left the picture of the parent under a translucent child at what it was at the first
  update. Measured against Windows 10 with a half transparent red child (`0x80800000`),
  `COLORREF` values read from the screen: a parent that turns from blue to green shows
  under the child with and without `WS_CLIPCHILDREN` (`007f80`; before `007f80` without
  and `7f0080` with it), a parent shown only after the child's first update as well
  (`7f0080`, before `000080`); six updates read like one; after a move through `pptDst`
  or `SetWindowPos()` the old place shows the parent; the kept half of a colour-keyed
  bitmap shows (before the bitmap was missing); the child stays in place when the
  top-level window moves (before it was gone); it is drawn over a sibling above it in the
  Z order, and a child of its own does not show. The window procedure gets no `WM_PAINT`
  and a 50 ms timer fires 20 times in one second (Windows 15). All of these read the same
  on Windows. A window that presents through a client surface (OpenGL, Vulkan) draws past
  the window surface: the bitmaps of the layered windows above it are blended over each of
  its frames, put together in a pixmap and sent in one blit, and when such a layered window
  changes its bitmap, place or visibility the last frame is presented again. Measured
  against Windows 10 with an OpenGL window that presents green, then blue, under a layered
  child (or a layered sibling above it) of half transparent red, fully transparent and
  opaque white parts: the 32 screen pixels read the same as on Windows (`007f80`, then
  `7f0080`; the transparent part shows the frame; after the layered window is hidden the
  last frame shows although the GL window does not present again). iZotope Aurora 1.2.0
  draws its editor through OpenGL and its dialogs (trial mode, usage data, options) and
  its Presets popup into layered children of the GL window: with the bitmap composed only
  at the surface flush the editor stayed on its first frame, the dialogs never showed and
  every click went to the invisible dialog; with the layered children clipped out of the
  GL window the editor under the Presets popup was black. Now the editor shows dimmed
  under the dialogs and under the popup as drawn. Blended over the window after the frame,
  the popup was missing from 40 single frames of a 30 s capture at 60 fps while the mouse
  moved over it; put together in the pixmap it is in all 1800 frames of two 30 s captures
  without mouse movement, and under the mouse it no longer blinks (observed at the screen,
  not captured). Below a top-level window of another process (a plug-in editor in the
  window of its host) the process of the child cannot reach the surface. It drew the
  bitmap through the window DC there: a second half transparent update blended over the
  first, and the picture stayed when the process ended without destroying the window. The
  bitmap is now in a section that the server hands to the process that owns the top-level
  window (server protocol 935); that process is told when the bitmap, the place or the
  visibility of the child changes and when the child is gone, and composes the bitmap as
  it does for its own children; a window of the child's process that presents through a
  client surface blends it over its frames. Measured against Windows 10 with a host and a
  client process (`projects/layered-foreign-670` in the workspace, 32 result lines, 30 of
  them screen pixels, two Windows runs the same): 18 lines differed before, 2 differ now,
  in 3 of 3 runs. A half transparent red child of the host's blue top-level window reads `7f0080`
  after an opaque update (before `0000ff`) and `007f80` when the host repaints green
  (`0000ff`), and the place shows the parent when the client ends without
  `DestroyWindow()` (before the picture of the child); below a child window of the host
  it reads `7f7fff`, then `007f80` (before `3f3fff`, `1f1fff`); below an OpenGL window of
  the client it follows the frames (`7f0080` over blue, before `007f80`) and the frame
  shows after it is hidden (before `003fc0`); moved with `SetParent()` into the host's
  window and back it shows in both (before it was missing after the way back). Two
  differences remain: a layered child that paints itself and never calls
  `UpdateLayeredWindow()` shows (Windows shows nothing), and a layered child inside a GDI
  window of its own process below a top-level window of another process is still drawn
  through the window DC, since the output of that window goes straight to the drawable
  and nothing holds it (a second half transparent update reads `0000ff` there, Windows
  `7f7fff`). The DC of the parent does not return the bitmap, as on Windows.
  `user32:msg` reports the same 28 lines before and after, `user32:win` no line it did not
  report before; REAPER 7.78 starts, paints and quits as before
- **win32u**: a mouse capture taken without a menu or move/size loop ends with
  `WM_CANCELMODE` when the window manager moves, resizes or changes the state of a window
  of that thread, unless a mouse button is held. The press on the window manager frame
  never reaches Wine; on Windows it would go to the capture window as a client click. WPF
  menus (SynthEdit 1.5) take the mouse that way, so an open menu stayed open and stayed
  behind at its old screen position while the window was dragged away. Win32 drop-down
  lists lose their capture the same way but have no handler for it, so they still stay
  until the next click. WineHQ bug 12027.
- **win32u**: `TrackPopupMenu()` keeps the mouse capture on the owner window, as Windows
  does, instead of moving it to the menu window, and a popup menu that does not track the
  right button (no `TPM_RIGHTBUTTON`) no longer swallows that button. Its `WM_RBUTTONUP`
  goes to the owner in screen coordinates, where `DefWindowProc` turns it into
  `WM_CONTEXTMENU`, and a right click outside the menu ends it and stays in the queue like
  a left click; neither happens while the left button is held for the menu. During the
  menu `GetCapture()` and `GUITHREADINFO.hwndMenuOwner` name the owner, the owner gets
  `WM_CAPTURECHANGED` when the menu ends, and a second `TrackPopupMenu()` from one of its
  handlers fails with `ERROR_POPUP_ALREADY_ACTIVE` unless it passes `TPM_RECURSE`. An
  application that opens a context menu from `WM_RBUTTONDOWN` and finishes the press in
  `WM_RBUTTONUP`, `WM_CONTEXTMENU` or `WM_CAPTURECHANGED` never saw those messages; Groove
  Agent SE opens its menus with an invisible `SMTG MessageOnlyWindow` as the owner. The
  pointer grab of the X11 driver stays on the menu window, since the owner need not be
  mapped. Measured against Windows 10 19045 with a self-driving probe: the eleven gestures
  of the first reference run now give the same messages. The new `test_menu_owner_input`
  passes, and the two capture checks in the user32 message tests that were marked todo now
  pass as well. Still different: the middle button, which Windows passes to the owner
  during a menu, and `WM_MENURBUTTONUP`, which Wine does not send.
- **winex11 / win32u / wineserver**: the driver reports the pointer on the frame the window
  manager draws around a window (`LeaveNotify`), as the non-client area of that window.
  Without a report the position the server holds stays where the pointer was last seen inside
  the window, and the `WM_MOUSEMOVE` the server synthesizes after every window move falls on
  a different part of the window after each step of a window manager drag: in SynthEdit 1.5,
  and in vatSys under KWin on Wayland, the menu bar items lit up one after another while the
  window was dragged by its title bar. The visible rectangle of a window does not contain the
  frame, so a plain position there went to the window behind: the pointer on the title bar of
  a sub-window activated the main window if that takes the focus on mouse moves. The driver
  now names the window, win32u runs `WM_NCHITTEST` for it, and the server keeps the position
  with that window while it is moved (`is_point_on_host_frame()`), so the window gets
  `WM_NCMOUSEMOVE` with `HTCAPTION`, as on Windows.
- **winex11**: on Xwayland the pointer is taken to be on the frame only when no X window has
  it. Xwayland does not see the pointer once it is on a surface that is no X window, the
  frames a Wayland compositor draws included; it then puts it on the root window, at the
  point where it was last seen inside the window. With a real mouse it does the same for an
  instant on every crossing from one X window to another, and the driver used to take that
  for the title bar as well: it sent a position just outside the window, the window behind
  got it, and a drop-down closed under the pointer (vatSys, giang17/wine issue 44).
  `XQueryPointer()` tells the two apart; a window that really was entered reports the pointer
  itself. Enter and leave events at the point where Xwayland lost the pointer are ignored for
  other windows, which come under it when the window is moved away, and `GetCursorPos()`
  returns the place outside, so `WM_MOUSELEAVE` still arrives. Measured with
  `projects/stale-leave-739` (a window that takes the focus on mouse moves, an owned window
  over it, a popup that closes when that is deactivated; relative pointer motions as from a
  mouse), before and after: popups closed under the pointer, KWin 6.8.4 with Xwayland
  24.1.15 17 of 60 and 0 of 60, KWin 5.27.11 with Xwayland 23.2.6 1 of 60 and 0 of 60; mouse
  moves the main window got during a title bar drag of 159 steps, 159 and 0, 96 and 0, and
  126 and 0 with KWin 5.27.11 on X11. vatSys itself under KWin 6.8.4, position menu of the
  Ground window: 1 of 40 and 0 of 80. The user32 `input`, `msg` and `win` tests have no new
  failure, and `input` gets 12 spurious `WM_INPUT` messages less.
- **winex11**: while the window manager moves a window on `_NET_WM_MOVERESIZE` (a title bar
  the application reports as `HTCAPTION`), the driver holds the capture on that window and
  the loop waiting for the end of the move no longer passes it mouse messages — what the move
  loop of win32u does, and Windows. The window manager has the pointer grabbed for the whole
  drag, so the position the server holds stays where the drag started, and the
  `WM_MOUSEMOVE` the server synthesizes after every step of the move went to whatever window
  the moved window had under that point; the `LeaveNotify` report above never comes when the
  drag starts inside our own window. Power BI Desktop 2.158 draws its title bar in WebView2:
  its six title bar buttons lit up one after another while the window was dragged, the
  frozen point wandering across 331–1493 px of the window's width in one capture; with the
  capture on the moved window in 405 of 412 samples of a drag, none lit up. A plain capture:
  with `GUI_INMOVESIZE` the driver would grab the pointer the window manager holds.
- **winex11**: a window manager move ends when the button is released, also while the thread
  always has a message to dispatch. The loop that waits for the end of the move
  (`move_resize_window()`) looked at the pointer only once the message queue was empty. A
  window that is invalidated again before its `WM_PAINT` returns never lets it run empty, nor
  does a timer whose handler takes longer than its interval: the thread stayed inside
  `SC_MOVE`, mouse clicks went nowhere, and a press on the caption of another window started
  the next `SC_MOVE` inside the first one. This matches the stacks of a vatSys that stopped
  responding with live traffic (giang17/wine issue 43); in vatSys itself it is not reproduced.
  The loop now returns to the pointer after 100 ms of messages. Measured with a window that
  is invalidated every 10 ms (`projects/move-loop-busy-43`, KWin 6.8.4, Xwayland 24.1.15): with
  a `WM_PAINT` of 30 ms the move did not end within 4 s, with unmodified Wine 11.0 either, and
  ends 144–249 ms after the release now; with one of 400 ms, 423–778 ms after it; without load
  5–17 ms, as before. The move loop of win32u, used without a window manager, gets the release
  as a message and was not affected (issue 740).
- **winex11 / win32u**: at scaled DPI the geometry a window manager chooses is not sent back to
  it rounded. Win32 coordinates cannot express every pixel row at a scale of 1.5, so the visible
  rect of a window the window manager has placed comes back up to two pixels off, and it was
  requested like a wish of the application. KWin insists on the geometry of a maximised window
  and confirms its own again: an exchange without an end, invisible to the application, whose
  win32 rect does not change, but a `SetWindowPos()` and a caption repaint per round on its UI
  thread (vatSys at 144 DPI, giang17/wine issue 45). While KWin moves a window it does not
  answer requests; the one sent at the end of a title bar drag stayed pending, all later changes
  waited for it, and the X window stood still from then on, also when the application moved or
  maximised the window. winex11 now remembers the geometry it passed on and the rect it became,
  and neither requests that rect nor reports it as a change again. A rect that differs from it by
  a single pixel is a request as before. The exchange also cost clicks, on this branch only: each
  round cancels a plain mouse capture, and one between the arrival of a button release and the
  moment the thread read it took the capture from the pressed button. win32u now keeps the
  capture until the thread has read the release. Measured with
  `projects/maximized-dpi-fight-45` (KWin 6.7.5, Xwayland 24.1.14, 144 DPI, client area of the
  maximised window at row 31), `ConfigureNotify` per second with the pointer moving and clicks
  that arrive: this branch 10042 and 18 of 60 before, 0 and 60 of 60 now, 60 of 60 also with the
  win32u part alone; unmodified Wine 11.0 3808, 12.0-rc2 80, 60 of 60 clicks each. After a title
  bar drag, five steps of one unit by the application, maximising and restoring all reach the X
  window; with unmodified 11.0 and 12.0-rc2 none does. Nothing changes at 96 DPI (issue 742).
- **winex11**: the window manager is offered no close function (`MWM_FUNC_CLOSE`) while the
  window's `SC_CLOSE` is grayed, disabled or missing in its system menu or the class carries
  `CS_NOCLOSE`. That is the test `WM_DELETE_WINDOW` is already discarded under, and the
  state the caption close button is drawn grayed in on Windows; the hints offered the
  function for every enabled window, so KWin drew an active close button whose click went
  nowhere. Qt 6 grays `SC_CLOSE` for a window created without `Qt::WindowCloseButtonHint`:
  the preferences and view options dialogs of Dorico 6 could not be closed from the title
  bar, while `Esc` and the dialog's own button worked. The button is now drawn disabled.
- **winex11**: a tool window (`WS_EX_TOOLWINDOW`) with a full caption gets its frame from
  the window manager like any other titled window. Since 2007 Wine has left every tool
  window undecorated and drawn the caption itself, so REAPER's floating FX chain windows,
  captioned `WS_EX_TOOLWINDOW` popups, showed Wine's own title bar inside the
  desktop theme. Tool windows without a caption (menus, tooltips, shadows) and windows
  that draw their own non-client area stay undecorated, and the window keeps its Windows
  geometry: the smaller tool window caption is what the window manager's frame replaces.
  Checked in REAPER, Cubase and Ableton Live 12; FL Studio and Fender Studio Pro 8 draw
  their own frame and are unchanged. Setting `DecorateToolWindows` to `N` under
  `HKCU\Software\Wine\X11 Driver`, or per application under
  `HKCU\Software\Wine\AppDefaults\<app.exe>\X11 Driver`, restores the previous behaviour.
- **winex11**: an ownerless layered popup that never takes the focus (`WS_EX_NOACTIVATE`) and is
  neither click-through (`WS_EX_TRANSPARENT`) nor topmost is managed by the window manager. Codejock
  Xtreme Toolkit Pro draws the drop shadow of its frames into such a window (`XTPFrameShadow`,
  style `0x94000000`, ex style `0x08080080`, WineHQ bug 60187); `is_window_managed()` mapped it
  override-redirect, so the shadow stayed above every other window and on every virtual desktop,
  where on Windows it is an ordinary top-level window. The bug's proposed test leaves out
  `WS_EX_NOACTIVATE` and `WS_EX_TOPMOST` and would also catch the four shadow windows JUCE 8
  creates around every popup menu and tooltip (ex style `0x00080088`, no `WS_EX_TRANSPARENT`).
  Measured on Xvfb with kwin_x11 with a reproducer carrying the Codejock styles
  (`shadow524.c`): override-redirect before, managed after with
  `_NET_WM_DESKTOP` and skip-taskbar states, below a foreign window that is activated; topmost,
  click-through, owned and non-`WS_EX_NOACTIVATE` variants and the JUCE 8 menu shadows stay
  override-redirect. SynthEdit's menus, REAPER with a JUCE 8 plugin editor and FL Studio reach the
  new branch zero times.
- **win32u**: a captioned window whose client area reaches into the caption or the borders
  — an application that draws its own title bar from `WM_NCCALCSIZE` — is shown with its
  full window rectangle and without a window manager frame (upstream `6cfa941df3f`,
  Wine 11.20, cherry-picked with its origin; Wine bugs 59877 and 42877). Before, the frame
  was derived from the standard caption and covered the top of the application's own title
  bar: a test window that keeps its borders and drops only the caption got decorations
  `0x7a` and an X window starting 23 px below its client origin; it now gets decorations
  `0x0` and the whole window. The main windows of FL Studio 2026 (no
  `WS_CAPTION`), Ableton Live 12 and Cubase 15 (client area inside the frame) keep their
  frame and geometry unchanged.
- **win32u**: a captioned window whose client top is not where `DefWindowProc`'s
  `WM_NCCALCSIZE` put it, or whose client `DefWindowProc` never computed, is shown with its
  full window rectangle and without a window manager frame as well (vatSys ASD window lost
  its title bar when maximised, giang17/wine issue 26, issue 534). `DefWindowProc` records
  the insets it returns from `WM_NCCALCSIZE` in the window, and the visible rect
  computation compares the client top with that record. Before, the ASD window that
  `Windows > Air` opens (`WS_OVERLAPPEDWINDOW`, its own 26 px title strip from
  `WM_NCCALCSIZE`) was undecorated while restored, because its client reaches into the
  frame; maximised by its own button, the application insets the client by 4/30/4/6, the
  client lay inside the standard frame, the visible rect shrank to it, the decorations
  flipped to `0x7a`, KWin put its title bar over the strip and moved the window down, and
  the application's next `WM_NCCALCSIZE` flipped the hints back with the strip outside
  the window. Now the decorations stay `0x0` through maximise and restore, the maximised
  window is the work area ((0,0)-(1920,1080), client (0,26)-(1920,1078)) and the strip
  stays on screen. A test window with a 30 px strip of its own
  (`projects/nc-titlebar-test/ncfull.c`) behaves the same at 96 and 120 DPI and in a
  prefix whose `CaptionHeight` makes the standard inset 30 px too, which a comparison
  against the standard metrics could not tell apart. Nine standard non-client layouts
  (plain, client edge, scroll bars, tool window, dialog frame, menu bar, a handler that
  takes `DefWindowProc`'s answer unchanged, one that adds a band at the bottom) keep
  `0x7a` and `0x1a` (`stdwin.c`). Unchanged, measured by the `_MOTIF_WM_HINTS` of every
  mapped window and a `+win` trace: Pianoteq 9, REAPER 7 and its FX window, Ableton Live
  12 Intro, Nuendo 15 (project window, MixConsole, VST MultiPanner), Power BI Desktop and
  the NinjaTrader 8 log-in window (both undecorated before), and vatSys's main window and
  tool windows. The window manager places the maximised undecorated window on the work
  area, so an application frame that `WM_NCCALCSIZE` keeps at the edge is on screen there
  (4 px for `ncfull.c`), where Windows keeps it off screen.
- **dwmapi / win32u**: the sizing border that a window with its own title bar keeps is
  drawn dark when the application asked for a dark frame.
  `DwmSetWindowAttribute( DWMWA_USE_IMMERSIVE_DARK_MODE )` (also the value 19 of older
  Windows 10 builds) was a stub; it now records the request at the window, and `nc_paint()`
  fills what is left of the frame of a captioned window whose client starts above the
  caption with the colour of a dark title bar (`#202020`) instead of the light 3D frame.
  Softube Central 3.1.0 (Electron) drops its caption in `WM_NCCALCSIZE` and keeps a 4 px
  sizing border on the left, right and bottom; the window has no window manager frame
  (see the two entries above), so that border was Wine's classic frame and stood out on
  three sides of a dark window (`D4D0C8 FFFFFF D4D0C8 D4D0C8` from the left edge), with
  nothing at the top. Chromium takes the request from the Windows app theme: with
  `AppsUseLightTheme` = 0 under `HKCU\Software\Microsoft\Windows\CurrentVersion\Themes\Personalize`
  Softube Central sets the attribute to 1 and its border is `202020` on all three sides;
  in a prefix without that value it sets 0 and the border is as before. A test window of
  that kind (`ncdark.c`): light frame without the attribute, `202020` with it, the light
  frame again after TRUE and then FALSE; a standard captioned window that sets the
  attribute keeps its window manager frame (decorations `0x7a`) (issue 786)
- **winex11**: dragging the caption of a maximised window restores it under the pointer
  and moves it (vatSys ASD title strip, giang17/wine issue 26, issue 547). The driver
  refused `SC_MOVE` for every maximised window and `DefWindowProc`'s own move loop returns
  at once for one, so `WM_NCLBUTTONDOWN` on `HTCAPTION` did nothing; a window with a
  window manager frame never showed it, because there the frame takes the drag. A move
  started with the mouse is now passed to the window manager (`_NET_WM_MOVERESIZE`) for a
  maximised window too; sizing and the keyboard move stay refused. A test window with a
  30 px strip of its own that answers `HTCAPTION` (`projects/nc-titlebar-test/capdrag.c`,
  KWin 5.27.11 on X11): before, the window stayed at (0,0)-(1920,1080) through press, ten
  pointer steps and release; now KWin restores it after the third step to 800x500 with
  the pointer at the same three quarters of the strip width, the window follows the
  pointer, and the application sees `WM_ENTERSIZEMOVE`, `SC_RESTORE`, the moves and
  `WM_EXITSIZEMOVE`. A press and release without a move leaves the window maximised; the
  drag of the restored window is unchanged. The maximised vatSys ASD window (1920x1080)
  is restored to 804x478 under the pointer and moved the same way.
- **win32u**: the menu bar is laid out again when its window gets or loses `WS_CAPTION`
  (giang17/wine issue 31). The items of a bar are measured through
  `WM_UAHMEASUREMENUITEM` only for a captioned window, and the layout was kept until the
  items or the width changed, so a window that dropped `WS_CAPTION` at the same width kept
  the height its owner had answered. Ableton Live 12 makes its bar 4 px taller that way
  and goes fullscreen by removing `WS_CAPTION` and `WS_THICKFRAME` and placing the window
  19 px above the monitor; from a maximised window the bar keeps its width, the client
  area started 4 px below the monitor's top, Live took 4 px off the window height again
  and again, and the fullscreen request was dropped. Measured with
  `projects/menubar-uah-caption-test/uahcaption.exe`: the bar is 18 px instead of 22 after
  the styles are dropped at the same width. Live 12.4.5, KWin 5.27 on X11, F11 from the
  maximised window: `_NET_WM_STATE_FULLSCREEN` at 1920x1080, before no fullscreen state.
  Since the backport of upstream's `b94b54c62b7` (Wine 11.22) the bar is laid out at every
  `get_menu_bar_height()` call, which covers this case without a condition of its own; the
  test window and Live give the same result.
- **win32u / user32**: a visible top-level window that loses both `WS_CAPTION` and
  `WS_THICKFRAME` through `SetWindowLong()`, or gets one of them again, is posted
  `WM_DWMNCRENDERINGCHANGED` (wParam: has a frame), and when the message is dispatched its
  frame is computed again (`SetWindowPos()` with `SWP_FRAMECHANGED`, no size, move,
  Z-order or activation), as on Windows 10, where that also happens when the window
  procedure does not pass the message to `DefWindowProc` (giang17/wine issue 31).
  Ableton Live 12 relies on it on the way back from fullscreen to a maximised window: it
  sets the two styles again and calls `SetWindowPlacement()` with `SW_SHOWMAXIMIZED`,
  which does nothing for a window that is maximised already, so the client area stayed
  where the uncaptioned window had it and the window came back undecorated at the size of
  the monitor. Measured on Windows 10 22H2 and here with
  `projects/maxstyle-roundtrip-test/maxstyle.exe` (the sequence of Live on a maximised
  window with a menu bar, the three variants `SetWindowPlacement()`, `ShowWindow()` and no
  call; which style changes post the message): after the message loop the client area is
  that of the maximised window again on both. Live 12.4.5, KWin 5.27 on X11, F11 twice
  from the maximised window: fullscreen, then maximised with its frame at 1920x1045+0+35.
  Not done: Windows also posts the message when a window is first shown, and it does not
  compute the frame for a `WS_POPUP` window that got a caption.
- **winex11**: with several monitors, each side of `_NET_WORKAREA` is applied to the
  monitor whose edge is nearest to it instead of to every monitor (giang17/wine issue 26,
  issue 546). `_NET_WORKAREA` is one rectangle for the whole X screen; KWin sets only that
  and not `_GTK_WORKAREAS_D0`, and `get_work_area()` intersected it with each monitor, so
  a panel at the bottom of a low monitor cut the work area of a taller monitor beside it
  at the same height. A window the application maximises (`ShowWindow(SW_MAXIMIZE)`, a
  maximise button it draws itself) is sized from `rcWork`, so it first stopped there and
  reached the monitor's bottom only when the window manager placed it. A side of the
  rectangle that lies inside several monitors now belongs to the monitor that a panel
  explains with the least thickness; monitors at the same distance are all cut as
  before, a single monitor and a window manager with `_GTK_WORKAREAS_D0` are unchanged.
  The panels' `_NET_WM_STRUT_PARTIAL` cannot give the answer: Plasma 5.27 on X11 sets a
  strut of zeros for a panel whose edge is not the edge of the X screen, and under a
  Wayland session the panels are no X windows. Measured with
  `projects/workarea-546/workarea.exe` (`GetMonitorInfo`, window rectangle after
  `SW_MAXIMIZE`) on Xwayland with two outputs of 1024x600 and 1024x800 side by side and
  `_NET_WORKAREA` set by hand: for `0,0,2048,560` the second monitor's work area ends at
  800 instead of 560 and the maximised window at 804 instead of 564, the first monitor
  keeps 560; a panel at the bottom or right of the second monitor, at the left of the
  first and at the top of both give the expected work areas; one monitor with a 44 px
  panel keeps 1036. A monitor with a panel of its own that another monitor's panel hides
  in the single rectangle gets its whole area.
- **win32u / winex11**: a top-level window the window manager raised on its own (a click
  under X11) is brought to the top of the win32 Z-order as well, as Windows does on
  activation, and the win32 order that results is applied back to the X stacking. An
  application may keep another of its windows above the activated one from
  `WM_WINDOWPOSCHANGING` — Cubase 15 implements *Always on Top* for its tool windows that
  way (the Audio Performance monitor carries neither `WS_EX_TOPMOST` nor an owner) — and
  Wine then saw no Z-order change at all: `set_active_window` never touched the Z-order,
  so the project window already sat below the monitor in win32 terms while KWin had just
  raised it over the monitor. `winex11` had no way to express a sibling-relative order
  either: `XConfigureWindow` with `CWSibling` is refused with `BadMatch` under a
  reparenting window manager, and a pure raise is dropped for managed windows (upstream
  `69e3a51b3dc`). The driver now sends the EWMH `_NET_RESTACK_WINDOW` message for a
  window the win32 order puts below a visible sibling, on every Z-order change and, flagged
  by win32u, after a window-manager raise; a change of `_NET_CLIENT_LIST_STACKING` is
  checked for the active window too, since a click on the frame never reaches Wine.
  Verified with Cubase's monitor against clicks into the inactive and the active project
  window, the monitor and the KWin title bar (12/12 keep the monitor above); the user32
  window tests are unchanged. With the project window in KWin fullscreen that was not
  enough: KWin stacks the active fullscreen window in a layer of its own, which no
  `_NET_RESTACK_WINDOW` request crosses. While the win32 order keeps an ownerless, visible
  tool window of the same process directly above a managed window, `winex11` therefore also
  makes it transient for that window (`WM_TRANSIENT_FOR`), which KWin carries into the
  fullscreen layer, and drops the hint again when the order changes or the window is hidden
  or destroyed; a tool window has no taskbar entry to lose, and KWin minimises it together
  with its main window. Measured with `scripts/repro-432-fullscreen-ontop.sh` (workspace) on
  KWin X11: above the active fullscreen main window in 0 of 4 steps before, 6 of 6 after;
  confirmed by the user in Cubase Pro 15.0.30. Cubase hides the monitor itself while another
  application is active and shows it again on the next click into a Cubase window. On a
  single monitor, with a fullscreen window that is not maximized as well (Wine clips the
  cursor only to such a window, `clip_fullscreen_window()` skips maximized windows with a
  caption; Cubase's project window maximized and then put in fullscreen is not clipped), a
  tool window kept above stayed visible but could not be clicked: the Expose rectangles
  of a window growing to fullscreen include the area beneath the tool window, and
  `X11DRV_Expose()` passed them to `update_window_zorder`, which moved the fullscreen window
  above the tool window in the win32 order while X kept the opposite. With the cursor
  clipped to the fullscreen window (its monitor is the whole virtual screen), every click
  arrives at the clip window and win32 hit-testing picks the target, so the clicks went to
  the fullscreen window. An Expose beneath the window's transient tool window no longer
  changes the win32 order (same repro on one 1920x1080 screen: 0 of 3 clicks reach the
  tool window before, 3 of 3 after; issue 570).
- **win32u / winex11**: the Z-order resync after a window-manager raise no longer counts a
  window's own owned popups as predecessors. `sync_zorder_after_wm_raise()` looked for the
  first visible window above the clicked top-level and, if there was one, requested
  `HWND_TOP` with `SWP_WINE_ZORDER_SYNC`; an owned popup above its owner is the normal
  win32 order (`swp_owner_popups()` puts it back there on every Z-order change of the
  owner), so the request changed nothing in win32 and still made the driver send
  `_NET_RESTACK_WINDOW(Below, popup)` to the window manager — on every click, as long as one
  visible owned popup sat above the main window. vatSys (giang17/wine issue 21, 32-bit
  WinForms, the map drawn with Direct2D) flickered on nearly every map click once one of its
  owned forms (Jurisdiction, Error Window, the OzStrips form) had ended up above the main
  window; in the clean launches all of them sat below it. The window manager keeps owned
  windows above their owner anyway (`WM_TRANSIENT_FOR`, set by winex11 for owned windows).
  The predecessor walk in win32u and the two in winex11 (`sync_window_position()` for the
  sibling of a managed window, `net_client_list_stacking_notify()`) now skip windows owned by
  the window, directly or through the owner chain; an unmanaged window still counts them for
  "top", since it must not be raised over its own popups, and ownerless predecessors keep the
  behaviour of the entry above. Measured with `scripts/repro-517-owned-popup-resync.c` (main
  window with a child, 8 clicks into the child on `:99` with kwin_x11): one owned popup above
  the main window — resync and `_NET_RESTACK_WINDOW` on 8 of 8 clicks before, 0 of 8 after,
  the popup stays above in `_NET_CLIENT_LIST_STACKING`; the Cubase pattern (ownerless tool
  window held above from `WM_WINDOWPOSCHANGING`) — 8 resyncs, 15 restack requests and the
  tool window above after every click, before and after alike; with both windows the restack
  now names the tool window instead of the popup. The reporter's build with the equivalent
  win32u change: 0 resyncs in 26 map clicks against 9 of 13 before, no flicker. user32 `win`
  tests: the same five failures before and after.
  A click into a child of the active window (the map, not the main window itself) went
  through the `WM_MOUSEACTIVATE` branch of `process_mouse_message()` and resynced as an
  activation, i.e. with `SetWindowPos(HWND_TOP)`, although the window was active before the
  click and Windows leaves the Z-order alone. Once owned `WS_EX_APPWINDOW` windows counted as
  predecessors (group transients, entry below), every plain map click in vatSys moved the main
  window to the top, `swp_owner_popups()` lifted the owned windows back above it, and the map
  was erased and repainted in full — the map flicker the reporter still saw on Plasma 6.7.5
  under XWayland with no change of the X stacking (giang17/wine issue 29). Such a click now
  takes the path of a click into the window itself and only re-applies the win32 place.
  Measured with `projects/appwindow-taskbar-test/childclick.c` (main window with a child map,
  two owned `WS_EX_APPWINDOW` windows over it, five clicks into the map on `:99` with
  kwin_x11): `WM_WINDOWPOSCHANGING` to the main window, `WM_ERASEBKGND` and full-size
  `WM_PAINT` to the map 5/5/5 before, 0/0/0 after, also with the map focusing itself on
  `WM_MOUSEMOVE` as vatSys does — the same messages as Windows 10 19045 in the reference VM
  (`selfclick`: `WM_MOUSEACTIVATE` to the map and the main window, `WM_LBUTTONDOWN`, no
  Z-order or paint message); vatSys map clicks resync as "already active" (3 of 3); the
  Cubase pattern of `repro-517` (`tool`, `both`) keeps the tool window above after 8 of 8
  clicks. user32 `msg` tests: identical failure lines; `win`: no new failure.
  The re-application itself no longer touches the win32 Z-order either: it passed the nearest
  *visible* predecessor as insert-after, and with windows that are never shown between that
  predecessor and the main window (vatSys owns several, between its ATIS window and the main
  window) the call moved the main window above them, ran `swp_owner_popups()` and invalidated
  the whole window on every map click — the full map repaint the reporter still measured on
  Plasma 6.7.5 after the change above, found and analysed by the reporter. It now passes
  `SWP_NOZORDER`; the driver works the X sibling out of the win32 order anyway. `childclick.c`
  with three never-shown owned windows (`hidden`): `WM_WINDOWPOSCHANGED`, `WM_ERASEBKGND` and
  full `WM_PAINT` 5/5/5 before, 0/0/0 after, one restack request per click before and after;
  Windows 10 19045 sends none of them with the same Z-order. vatSys map clicks: no
  `swp_owner_popups()`, no post-move invalidation; `repro-517` keeps the owned and the tool
  window above after 8 of 8 clicks.
- **winex11**: a click into the main window no longer drops it behind windows of other
  applications. The resync of the entries above asked the window manager to put the raised
  window *below* its win32 predecessor (`_NET_RESTACK_WINDOW`, `Below`). KWin applies that to
  an internal order in which the predecessor still has the place where it was last raised
  itself, whatever is shown because of a transient relation, so the main window landed there,
  behind everything that had come to the front since (vatSys with its VSCS window open and a
  terminal behind it, giang17/wine issue 41; not limited to Wayland). `raise_predecessors()` raises
  the windows of the same process that win32 has above the active window instead, only when
  `_NET_CLIENT_LIST_STACKING` shows one of them below it, only once X and win32 agree on the
  active window, and once per user input. Windows that are transient for the main window —
  owned ones, and the tool window directly above it from the fullscreen case — need no
  request at all. A raise without a sibling is used because KWin 5.27 drops a window to the
  bottom when it is asked to put it above the window it is directly above already. A Z-order
  the application sets between its other windows keeps the `Below` request. Measured on `:99`
  with kwin_x11 5.27.11 and a window of another application over the main window
  (`projects/appwindow-taskbar-test`): two owned `WS_EX_APPWINDOW` windows (`run-foreign.sh`) — the
  clicked main window behind the foreign window after 5 of 5 clicks before, in front after 5
  of 5 now, as with unmodified Wine, and no request instead of one per click; two main windows
  and two tool windows the application keeps above them (`run-twomains.sh`, the Cubase
  pattern) — wrong after 9 of 9 clicks before, right after 9 of 9 now. `repro-517`,
  `repro-432` with and without fullscreen, `childclick` and `latemain` keep their order; user32
  `win` and `msg` tests without a new failure. vatSys on a desktop with two monitors: five
  clicks into the map of the active main window put it behind the foreign window before, none
  of them does now; Cubase 15 keeps its Audio Performance monitor above the project window
  and the MixConsole (issue 736)
- **winex11**: a window no longer drops behind the main window of its application when it is raised
  while a menu is open. In the standalone applications of KORG M1 Le and MS-20 (JUCE 5.4.7) a
  click into a combo box of the *Audio Settings* window put that window behind the main window,
  and only the drop-down list stayed visible. JUCE raises the window with
  `SetWindowPos(HWND_TOP)` while it shows the topmost list and its four shadow windows, and
  the driver passed the resulting place on as `_NET_RESTACK_WINDOW`, `Below` a shadow window.
  The window manager does not manage that window (override-redirect); KWin does not find it among
  its clients and lowers the window behind the others of the application instead
  (`X11Window::restackWindow()`, kwin 5.27 and 6.7). `get_visible_predecessor()` in winex11 now
  passes over windows the window manager does not manage, also those of another process, and
  nothing is requested when no other window is above. Measured on `:99` with kwin_x11 5.27.11:
  the window in front after 0 of 4 clicks before and 4 of 4 now, with the popup in the same and
  in another process (`projects/popup-restack-816` in the workspace); M1 Le and MS-20 keep *Audio Settings*
  in front with each of its four combo boxes open (issue 816)
- **winex11**: an owned popup that is an ordinary application window — neither topmost nor a
  tool window, not layered, click-through or `WS_EX_NOACTIVATE` — is managed by the window
  manager even when it is shown without activation. Before, such a popup without caption,
  frame, system menu or `WS_EX_APPWINDOW` was override-redirect, and KWin draws override-redirect
  windows in a layer above every managed window, whatever their X stacking order
  (`Workspace::updateXStackingOrder()`, kwin 5.27 and 6.7): Fender Studio Pro 8's save query on
  quit (`#32770`, `WS_EX_TOPMOST`) opened below its video player and plug-in windows
  (`CCLShadowWindowClass`, style `0x9e000000`, ex style `0`), and the application looked frozen
  until the video player was closed (issue 568). The styles of all top-level windows were
  recorded while Studio Pro 8, REAPER with a JUCE 8 plug-in, Ableton Live 12 and FL Studio were
  operated (`scripts/window-style-census.sh`): every menu, tooltip, drop-down list, drag image
  and framework popup carries at least one of these extended styles — Win32 menus and tooltips
  `WS_EX_TOPMOST`, JUCE menus and WebView2 popups `WS_EX_TOOLWINDOW`, Studio Pro's small CCL
  popups `WS_EX_LAYERED`, Live's popups `WS_EX_NOACTIVATE` — and stays override-redirect; FL
  Studio's browser, channel rack and settings windows match the rule and were managed in the
  recording already. Measured with `scripts/repro-568-unmanaged-stacking.sh` (an owned popup
  shown without activation, a topmost captioned window over it, then destroyed; `:99` with
  kwin_x11): the popup is managed and lies between the main window and the topmost window in
  `_NET_CLIENT_LIST_STACKING` in 3 of 3 runs, and above the main window once the topmost window
  is gone. In Studio Pro 8 the query shows above the video player and the plug-in window, and
  Studio Pro, REAPER, Live 12 and FL Studio worked with their menus, drop-downs and tooltips
  and quit cleanly (user check). user32 `win`, `input` and `msg` tests: no new failure (two
  mouse-input failures in `win` and eight hotkey failures in `msg` came and went between runs
  of the previous build as well). An earlier attempt that restacked the override-redirect
  windows below the frames in X changed nothing on screen under KWin and is reverted
  (`a8d19f0bb18`). Wine's own popup menus (class `#32768`) are excluded from the rule: they
  are created as owned `WS_POPUP` with ex style `0` and get `WS_EX_TOPMOST` only when shown,
  while `create_whole_window()` decides at creation — the census above saw them after they were
  shown. Managed, a click on a menu item let KWin activate the menu window, the owner lost the
  activation and the menu closed before the item was chosen: in REAPER on Plasma Wayland the
  menu bar and right-click menus opened, but no item could be clicked, while shortcuts worked
  (issue 629). With the class excluded, menu items work again in REAPER (user check, Plasma
  Wayland)
- **winex11**: a captionless popup with a system menu that is a tool window and is shown without
  activation is no longer managed by the window manager, unless it is layered, click-through and
  not topmost. JUCE up to 8.0.1 gives every window without a title bar `WS_POPUP | WS_SYSMENU`
  and shows it with `SW_SHOWNA`; its popup menus (ex style `0x80`, topmost only later) and the
  shadow strips around them were managed because of the system menu. With focus follows mouse
  KWin focused a menu as the pointer entered it and then the window the pointer left it for, and
  JUCE closes a menu once the focus is on a window that is not its own: a plug-in menu in a host
  frame closed as soon as the pointer moved over it and back. Measured with a JUCE 7.0.9 test app
  that embeds its editor in a plain Win32 frame (`:99`, kwin_x11, focus follows mouse): the menu
  stays open in 4 of 20 rounds before and 20 of 20 after; with click to focus, and without the
  frame, 20 of 20 before and after. The shadow strips JUCE keeps around a main window are tool
  windows with a system menu too (ex style `0x800a0`, layered, click-through, not topmost) and
  stay managed: Mosen333/wine `134d557f1c2` and `bf709f42fec` (Martin Osenkov), which this change
  follows, made them override-redirect as well, and Dexed's shadow strips then stayed on screen on
  another virtual desktop. The decision is taken when the window is created and on every
  `SetWindowPos()` before it is shown, so `WS_EX_TOPMOST` cannot tell a JUCE menu from a
  shadow; the shadows around a menu are decided again when their X window is created anew for
  per-pixel alpha, by then topmost. In a recorded working session (Cubase 15, FL Studio, REAPER,
  Studio Pro 8, Live 12 and five other applications, 240 windows) the only windows the rule
  changes are the menus and menu shadows of a JUCE plug-in in FL Studio; Cubase's Audio
  Performance monitor (issue 431) has no system menu (issue 769)
- **win32u**: the palette messages of an activation are sent only on a palettized display.
  `set_active_window()` sent `WM_QUERYNEWPALETTE` to every newly active window and, when the
  window answered, broadcast `WM_PALETTEISCHANGING`. Wine's own user32 message tests, which
  also run on Windows, never require the message: `dlls/user32/tests/msg.c` lists
  `WM_QUERYNEWPALETTE` 35 times, 33 times as `optional` and twice as `wine_only`, and two of the
  optional entries carry the note that the message should not be sent. Both messages serve the
  realization of a logical palette, which only a palettized display has. WinForms answers
  the message in `Control.WmQueryNewPalette` with `Invalidate(true)`, so under Wine every
  activation erased and repainted the whole window with its children. vatSys (giang17/wine
  issue 21) calls `SetFocus` on its map child on every `WM_MOUSEMOVE`; each time the pointer
  came back onto the map from a popup the main window was activated and the Direct2D map
  flickered. `is_palette_display()` now checks `RASTERCAPS` of the display DC once per process
  (winex11 reports `RC_PALETTE` only for a palettized visual) and both messages are skipped
  otherwise. Measured on a TrueColor display, 11 activations alternating between two windows:
  11 `WM_QUERYNEWPALETTE` before, 0 after. user32 `msg` tests: the same failure lines before
  and after; the `test_msg_setpos` steps that expect `WM_ACTIVATEAPP` where Wine sent
  `WM_QUERYNEWPALETTE` now pass inside their `todo_wine` blocks (9 steps).
- **win32u / winex11 / wineserver**: owned `WS_EX_APPWINDOW` windows get their own taskbar
  entry, and owned windows follow their owner as on Windows. vatSys (giang17/wine issue 29)
  owns its strip windows and VSCS and gives them `WS_EX_APPWINDOW`; on Windows each has a
  taskbar button, under KDE none had one, because winex11 set `WM_TRANSIENT_FOR` to the owner
  and task managers never list a transient window. winex11 now makes such windows transient
  for the root window — a group transient (NETWM 7.3) — with the owner as group leader: KWin
  keeps a group transient above every window of its group mapped before it, so the owner
  never comes above them, and task managers list it (Plasma 5 X11 model
  `xwindowtasksmodel.cpp:224` skips only transients for a known non-root window; the Plasma 6
  Wayland model takes KWin's parent window, which a group transient does not have). The first
  version of this change (issue 531) left the windows without any transient hint and had the
  driver restack the owner after every raise; under KWin on Wayland each of those corrections
  was a visible frame — the map click flicker of issue 517 came back — and an owner the
  application activated during a move of an owned window (vatSys focuses its map on
  `WM_MOUSEMOVE`) stayed above that window for good (giang17/wine issue 29, issue 538).
  Measured with `projects/appwindow-taskbar-test/run-538.sh` on kwin_x11: with the group
  transient the owned windows lie above the owner from the first map, and the driver's
  stacking corrections after clicks and activations of the owner drop from 13 to 0 for
  `tbtest` and from 11 to 0 for vatSys. Known cost of the group transient: KWin also keeps
  it above the owned windows mapped before it, so an older owned window cannot be raised
  above a younger one (vatSys VSCS, mapped before the strips, stays below them where they
  overlap; the order changes with the map order after a minimise and restore). Taking the
  owner's transient relation away in issue 531 also exposed where Wine's own owner Z-order
  differed from
  Windows 10 (measured with `projects/appwindow-taskbar-test/ownerz.c` in the reference VM):
  `SetWindowPos(owner, HWND_TOP)` and showing the owner now lift all its owned windows above
  it, also those below it because the owner was set with `GWLP_HWNDPARENT` after creation;
  `ShowWindow` minimising the owner sends `WM_SHOWWINDOW(SW_PARENTCLOSING)` to its owned
  windows and leaving the minimised state `SW_PARENTOPENING`, so they hide and come back with
  it; `SW_HIDE` keeps the Z-order place of a top-level window that is neither active nor an
  owner. On the X side the driver restacks such a window below its win32 predecessor after
  the map (KWin stacks a window mapped without activation below the active one) and the owner
  below it, and repeats the stacking check once the window manager confirms an activation;
  the server's expose heuristic no longer moves a window above a window it owns, nor above a
  same-owner `WS_EX_APPWINDOW` sibling. Measured: `ownerz` order, visibility and messages
  identical to Windows 10 under kwin_x11 (and under the null driver on the 11.20 experiment);
  vatSys with six taskbar entries, the strips and VSCS above the map after activation,
  minimise and restore. user32 tests on the 11.20 experiment with the same changes: `win` no
  new failure and five `todo_wine` checks succeeding, `msg` identical failure lines.
  Smoke-tested on the desktop with Ableton Live 12, the KM88 Editor, FL Studio 2026 and
  Cubase 15 (its tool windows are ownerless and unaffected).
  A group transient is related only to the group members the window manager managed before
  it (KWin `X11Window::checkGroup()`, the same in 5.27 and 6.7): an owned window shown before
  its owner — vatSys shows VSCS and ATIS behind its splash screen and the main window after
  it — stayed unrelated to the owner, and KWin raised the main window above those two on
  every click and activation while OzStrips, shown later, stayed above (giang17/wine issue
  29, issue 548). Such a window now takes the owner as `WM_HINTS` group leader only while
  the owner is visible, and showing or hiding the owner rebuilds the hints of the owned
  windows mapped before it, so KWin regroups them behind the owner and keeps them above it
  from then on. Measured with `latemain.c` (owner shown 2 s after two owned windows) on
  kwin_x11: the owner lies below them from the first snapshot and the driver's corrections
  over five click rounds drop from 8 to 0; vatSys's main window, shown after VSCS and the
  strip windows, is never above them after the start over map clicks and activations
  (`run-vatsys-clicks.sh`, `xprop -spy`), where before every click raised and lowered it.
  UTAU 0.4.19 has the same pattern with a 1x1 owner that skips the taskbar (KDE bug 514758):
  its project window now has `WM_TRANSIENT_FOR` set to the root window and its own taskbar
  entry, which stays while it is minimised (Plasma 5.27.12 on X11).
- **Owned windows after their owner is hidden and shown again (winex11)**: an owned window
  without `WS_EX_APPWINDOW` is transient for its owner (`WM_TRANSIENT_FOR`). When the owner
  was hidden and shown again KWin did not take the relation up again, although the property
  still named the owner's window, and raised the activated owner above the windows it owns —
  the same for a window owned by a dialog after the dialog was hidden and shown. Writing the
  property again with the same value changed nothing. The driver now removes
  `WM_TRANSIENT_FOR` from the mapped windows a window owns when it is hidden and rebuilds
  their hints when it is shown, as it does for the window group of owned `WS_EX_APPWINDOW`
  windows. Nothing changes for a window whose owner was never shown or is on another thread.
  Measured with `scripts/repro-508-owned-toplevels.sh --driver x11` from KWin's window list
  (KWin 5.27, Plasma Wayland session through Xwayland): 4 of 22 checks failed before, none
  now, also with the main window maximized; on kwin_x11 (stacking from
  `_NET_CLIENT_LIST_STACKING`) 2 of 9 before, none now (issue 588). A window that loses its
  owner at run time (`SetWindowLongPtr(GWLP_HWNDPARENT, 0)` and a frame change) no longer
  keeps `WM_TRANSIENT_FOR`: KWin listed the former owner as its parent, now none; the
  relation the driver itself gives an ownerless tool window is kept (issue 589)
- **winex11**: a window shown without activation no longer flashes in the taskbar. KWin marks
  every normal window it does not activate on map with `_NET_WM_STATE_DEMANDS_ATTENTION`;
  Windows flashes a taskbar button only on `FlashWindowEx()` or when another process keeps the
  foreground. The driver now removes the state once per map when the map did not ask for
  activation or the foreground belongs to the same process, unless `FlashWindowEx()` set it.
  vatSys's strip windows and VSCS came up flashing on every start.
- **winex11**: a window with an area that is mapped without activation keeps the hint not to
  focus it (`_NET_WM_USER_TIME` 0), as upstream sets it. The fork leaves the hint out so that FL
  Studio comes to the front when it starts, and it did so for every managed window with a caption
  and without an owner while another window of the process held the foreground. KWin then gave such a window
  the focus: a top-level window that a second thread showed with `SW_SHOWNOACTIVATE` took the
  foreground from the main window of the process, which keeps it on Windows 10 and in Wine 11.0
  and 12.0-rc2. The exception now covers only a window without an area, the 0x0
  `TApplication` window of a Delphi application, mapped while the main form holds the
  foreground. FL Studio 2026 comes to the front over a window that had the focus as before (on
  `:99` with kwin_x11), and without the exception it stays behind it. Of the 51 scenarios of
  `attach3` (calls in four threads against Windows 10) 32 are as on Windows, 27 before; the
  other 19 first differ in a `SetActiveWindow()` step. `msg.c:5690` of the user32 `msg` test, an
  overlapped window shown with `SWP_SHOWWINDOW`, failed in every run and passes now (issue 773)
- **winex11**: a full-screen popup of the application in the foreground that is shown without
  activation leaves the activation with the main window. `window_set_wm_state()` requested the
  activation for every full-screen window it mapped, whatever the application asked for, so a menu
  drawn in a window of the size of the screen deactivated its owner. A popup with an owner, or
  one with `WS_EX_TOOLWINDOW` or `WS_EX_NOACTIVATE`, is now left out while a window of its process
  holds the foreground; the ownerless full-screen window of a game is activated as before.
  Test program with nine cases on `:99` with kwin_x11 against Windows 10: the owner kept the
  activation in none of the five cases with such a popup before and in all five after, and the popup
  is on top; the two controls are unchanged, and the two ownerless cases still differ from Windows on
  purpose. user32 `win`, `input` and `msg` have no new failure. The report comes from
  dguedry/vstenv (Komplete Kontrol 2.9.6, menus closing at once), not reproduced with it:
  version 3.5.5 asks for the activation itself (issue 752)
- **win32u**: `GetGlyphOutline()` with a matrix that mirrors or turns the glyph no longer depends on the FreeType
  version (backport of upstream merge request 13024, Paul Gofman, not merged yet). A negative value of the matrix
  was passed on without its sign in the upper 32 bits, -1.0 became +65535.0. FreeType 2.13.2 ignores those bits,
  2.15.0 does not: with it 140 of 160 cases (`projects/glyph-outline-mirror-812`: eight matrices, five formats, two
  sizes) were wrong, black boxes up to 1.9 million pixels high and empty bitmaps, now none, as on Windows 10.
  WineHQ bug 61115 reports long spikes instead of text in Sure Cuts A Lot 6 Pro and Easy Cut Studio 6 (not
  checked here). `gdi32_test font`: 0 failures with both versions (issue 812)
- **win32u**: `GetTextMetrics()` no longer ends the process for a font whose size rounds down to 0
  pixels per em when it is created with a width of its own. The check for a too large width
  divided by the text height, which is 0 for Emmentaler-Brace, a music notation font with a cell 24 times
  as high as its em, at an `lfHeight` from 1 to 11. Windows 10 returns the height 0 too; height, ascent and
  descent are the same in 108 of 108 combinations of height and width. The comctl32 `status` test,
  which asks for every installed font in small sizes, ended there and passes now (issue 745)
- **win32u**: GDI text of an application that leaves the font height at 0 has the size it has on Windows. The
  default was a cell height of 16 pixels, on Windows it is an em height of 16: Segoe UI came out 16
  pixels high instead of 21, Arial 16 instead of 18, and a width given with it was ignored. Measured on Windows
  10 with ten outline font names, for which 0 gives the metrics of -16, with and without a scaled mapping mode. A
  height that is less than a pixel after scaling no longer selects that default: at a scale of
  1/10 text with a height from 1 to 9 was 16 pixels high, on Windows it is 2, now 1. Bitmap fonts are
  unchanged. gdi32 `font` and `mapping`, gdiplus `font` and `graphics` pass (found with issue 745)
- **win32u**: a process with a user interface starts in 16 ms instead of 57. Each one opened and parsed all
  fonts of the host and the prefix, about 1500 files here, and started fontconfig for it, 43 ms every
  time; it counts where an application starts many processes, such as an installer with a helper per
  file. Now one process records the font list in shared memory and the others take it over, after they
  have checked that the font directories, the fontconfig configuration, the registry keys, the locale and the
  environment are the same; otherwise the fonts are parsed as before. The font list is identical with and without
  it (trace of all faces, and 8918 lines of a program that enumerates every font), 17 kinds
  of changes to the fonts within a session are noticed, and gdi32 `font`, gdiplus `font` and dwrite `font`
  and `layout` give the same results in a new prefix. A font file that is overwritten in place, without a
  change to its directory, is noticed in the next session only. Nothing is stored on disk;
  `WINE_FONT_LIST_CACHE=0` turns it off (issue 696)
- **winex11, win32u**: a minimized window that is restored from the task bar is no longer minimized
  again when the application calls `SetWindowPos()` before it has handled the restore. The window
  manager had already mapped the window, but `WS_MINIMIZE` was still set, and the position change
  asked for the iconic state again. A test program that calls it from posted messages
  (`projects/wm-restore-688`, KWin) stayed minimized in 11 of 11 runs before and is restored in 12 of
  12 now; the same messages without the call were never affected. A disabled window stays
  minimized, as on Windows 10 after Alt+Tab and `SC_RESTORE`; its X window is minimized again too,
  where it was left on the screen before. user32 `input`, `win` and `msg` have no new failure. The
  report comes from dguedry/vstenv (Cubase 14 took many clicks to restore), not reproduced with
  Cubase (issue 688)
- **winex11**: asking for the window properties that dcomp, dxgi, d2d1 and dwmapi set on the
  windows they render to no longer changes the caller's last error. In a process that never
  set one, the name has no atom and the lookup failed with `ERROR_FILE_NOT_FOUND`, which stayed
  as the last error of the user32 call that led there: `EnableWindow( hwnd, FALSE )` returned
  with error 2 (its `WS_DISABLED` change re-sends the window manager hints, which ask for
  `__wine_dcomp_popup_parent`), and the user32 `win` test failed `win.c:3779` in every run.
  With the change it failed in none of 3 runs, and no line appeared that the fork did not
  show before (issue 587)
- **win32u**: the full repaint the fork forces after a window moves or resizes
  (`RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN`) reaches a child window only when it is moved
  as part of a layout: inside a `DeferWindowPos` batch, or while another window's position
  change is still in progress, as when a dialog places its controls from its own resize. A
  child moved on its own keeps its update region and the copied bits, as on Windows. Reaper's
  Preferences dialog grown by 240x160 in twelve steps keeps 10 485 stale pixels without the
  repaint (old frame lines of its group boxes, cut buttons), 8 142 with it inside batches
  only, and none with the layout rule; SynthEdit 1.5's MDI canvas dragged by its title bar,
  the case of issue 260, leaves the same 0 and 33 pixels for a full repaint with and without
  it. The user32 `win` test passes `win.c:10986` (`test_update_region`) in 3 of 3 runs instead
  of failing in every one, and the `msg` test goes from 115 to 101 failures with no new one
  (issue 587)
- **winex11**: a null foreground follows the window manager to a foreign client: the desktop
  window becomes the foreground. JUCE closes its `WS_EX_TOPMOST` menus only once
  `GetForegroundWindow()` leaves the process, and with the foreground stuck at NULL the KM88
  Editor's menus stayed above every other window (issue 85). A report of an X window that no
  longer exists is ignored: during the user32 `win` test KWin named a destroyed window of the
  test process right before `None`, the desktop process took the foreground and the test could
  not take it back (`win.c:3240`, 8 of 14 runs before, 0 of 10 after). A null foreground still
  follows the focus to `xmessage` (issue 587)
- **win32u / winex11**: the window manager gets the application's minimum and maximum track
  size as `PMinSize`/`PMaxSize`. `set_size_hints()` sent them only for windows that are not
  resizable; a resizable window got position and gravity only, so the window manager shrank it
  below the `ptMinTrackSize` of `WM_GETMINMAXINFO` during an interactive resize, win32 clamped
  every step back to the minimum (`DefWindowProc`, `WM_WINDOWPOSCHANGING`) and asked for the
  clamped size, which the interactive resize overrode — after the release the X window stayed
  small while win32 kept the minimum, and the edges win32 placed outside the visible window could
  not be grabbed (vatSys VSCS, 610x318 minimum, X window 430 px wide, giang17/wine issue 21).
  `get_min_max_info()` now caches the track sizes it obtains in the window structure, and the
  driver reads them through `NtUserCallHwndParam_GetMinMaxTrack` in raw pixels without sending a
  message (the hints are updated under the driver's own lock, where application code must not
  run); `PMinSize` goes out for every resizable window, `PMaxSize` only when the application set a
  maximum. Measured with `scripts/repro-521-min-track-size.c` (minimum 400x300) on kwin_x11: an
  interactive corner drag left the X window at 92x41 against win32's 400x300 before (19 `mismatch
  config` warnings), and at 392x266 — the minimum less the frame — after, no mismatch. A
  `ptMaxTrackSize` of 32767 or more on both axes counts as no maximum (on one axis it is that
  limit): Chromium and Electron answer `INT_MAX` instead of leaving the default, mapping that
  size from the window position left the `int` range, and the maximum came out anywhere down to
  the minimum — the window manager got minimum = maximum, took `_NET_WM_ACTION_RESIZE` away and
  kept the window at that size, also when maximizing (Waves COSMOS 17 fixed at 320x500, 1057 of
  1236 hint requests; the repro with `INT_MAX`: "maximum size: 392 by 2147483642" after a corner
  drag before, no maximum after, a real maximum of 900x900 still arrives as 892x866; issue 607)
- **winex11**: `_NET_WM_STATE` requests wait while a state change of the window manager is
  applied. When the window manager changes a window's state, win32u sends the matching
  `WM_SYSCOMMAND` and the application may place its window several times on the way: Electron
  answers `SC_RESTORE` with a `SetWindowPlacement()` to its own remembered normal bounds before
  the window manager's rect is applied. If those bounds cover a monitor, the intermediate rect
  asked for `_NET_WM_STATE_FULLSCREEN`; the request was dropped a moment later but the window
  manager still carried it out, the late answer was taken for a fullscreen the window manager
  had set on its own, and that state is kept on every maximize. Waves COSMOS 17 (normal bounds
  saved as the full monitor) ended up fullscreen after a drag on the title bar of its maximized
  window and could no longer be moved, resized or brought out of fullscreen. The driver now
  marks the window whose state command win32u is applying, records the desired state only, and
  sends the result once the thread processes events again; a fullscreen state at or after the
  serial of a dropped fullscreen request no longer counts as the window manager's own. Measured
  with COSMOS on kwin_x11 (`scripts/608-cosmos-unmaximize-run.sh` in the workspace): the drag
  ended in FULLSCREEN without move and resize actions before, as a normal 1280x720 window with
  both in 3 of 3 runs after; fullscreen set by the window manager on a maximized window and
  Ableton Live's F11 round trip keep their results (issue 608)
- **winex11**: a window that the window manager keeps hidden is no longer minimized. mutter
  (GNOME) hides a decorated X11 window until its frames client, `mutter-x11-frames`, has drawn
  the frame, and a hidden window gets IconicState; `_NET_WM_STATE_HIDDEN`, which mutter and KWin
  set for a minimized window, is not set then. winex11 took every IconicState it had not asked
  for as a minimize and sent `SC_MINIMIZE`. While the frames client is slow, as when it has just
  been started, that reached the application: in a reported log the Arturia Software Center
  2.13.0 setup (Inno Setup) answered by hiding its wizard for good, on the first start after
  login, and the Plugin Alliance installer lost its next dialog (the `msi` entry, issue 762).
  On a window manager that supports `_NET_WM_STATE_HIDDEN`, an IconicState without it is now
  left to the window manager, and the driver waits for it to show the window instead of mapping
  the window again. Measured with GNOME Shell 46 as the X11 window manager and its frames client
  stopped for 2 s (`projects/wm-iconic-frame-765/run.sh` in the workspace): a test window that
  hides itself on `SC_MINIMIZE`, as the Inno Setup wizard does, was gone before and is shown
  without `SC_MINIMIZE` in 3 of 3 runs after; a minimize by mutter or by KWin still reaches the
  application, and restoring the window after it still works (issue 765)
- **wineserver**: hit tests and rectangle mapping work at negative screen coordinates when the
  window's DPI differs from the monitor's. `scale_dpi()` (`server/user.h`) multiplied the
  signed coordinate by an unsigned DPI, so a negative value wrapped around (−780 at 120 → 96
  DPI became 35790769) and `is_point_in_window()` missed every window whose point lay left of
  or above the primary monitor: `WindowFromPoint()` returned NULL, mouse messages went to the
  desktop thread, and the window got neither `WM_SETCURSOR` nor clicks there. Only a DPI-unaware
  (or system-aware) window on a winecfg DPI above 96 with a second monitor at negative
  coordinates reaches the mapping; at 96 DPI `map_dpi_point()` returns before scaling. vatSys
  maximised on a second monitor whose top is at −144 (giang17/wine issue 26, problem 1): the
  band from the client top (−95) to y = 0 — the MenuStrip and the top of the map — took no
  input, so the menus were dead and the pointer kept the map cursor until it left the window at
  the top. The multiplication is now done in signed 64 bits, the form of upstream merge request
  12210 (open, Rémi Bernon). Measured with `projects/menuhit-533/menuhit.exe` (DPI-unaware,
  menu bar, 28 px strip child, map child) at 120 DPI on a nested weston with two Xwayland
  outputs and the primary on the right, window at x = −1000: before, six pointer positions over
  menu bar, strip and map all missed (`WindowFromPoint()` NULL, no `WM_MOUSEMOVE`) and a click
  on the menu bar did nothing; after, `HTMENU`, strip and map hits at the expected logical
  points and the click opened the popup — the same on 11.0 and 11.20. Positive coordinates
  were unaffected before and after.
- **win32u**: a window that loses its window surface for direct drawing no longer gets the
  surface's pixels copied over its client area when a pixel format is set on it. The switch
  happens in the first window position change after the client surface was attached, the
  window DC draws over the attached client window, and the copy landed on top of a frame
  the application had already presented; Dorico 6's Qt toolbar popups (top levels drawn
  through a composition swapchain) came up black in one of four openings when the first
  GL swap won that race. Upstream (11.20) makes the same copy.
- **win32u**: GDI output of a child window that presents offscreen no longer paints over the
  presented frame. The DCs of a window with a pixel format draw straight into the top-level's
  X drawable, which is harmless while the GL or Vulkan client window sits attached on top; a
  child renders offscreen, though, and its frame reaches the top-level only through the copy
  of each present, so the erase that `RedrawWindow(RDW_ERASE)` brings after every resize step
  painted over it until the next present. vatSys presents its Direct3D 11 map about three
  times a second during a modal resize, and the map went blank for most of a drag resize
  (giang17/wine issue 29): 312 of 1801 frames with wined3d on an Xvfb display, 466 of 1172
  with DXVK on the X11 desktop (NVIDIA), against 0 of 2638 screen dumps on Windows 10, where
  the presented frame stays. A window that has presented by such a copy now has its DCs
  bound to the top-level surface, whose flush leaves the child's client area alone; a window
  whose content is GDI drawing keeps direct drawing. After the change: 0 blank frames with
  both renderers, the SynthEdit 1.5 module panel click delivers its pixels and the MDI
  canvases show no episode in the resize measurement, user32 `dce` and opengl32 `opengl`
  pass, user32 `msg` fails in the same places as before.
- **win32u / wineserver**: GDI on a child of a window that presents through an offscreen
  client surface reads and inverts the presented frame. Such a window reaches the screen
  through a copy of each frame into the top-level's X window, and without `WS_CLIPCHILDREN`
  that copy covers its child windows; the window surface of the top-level never holds the
  frame, so the DC of a child returned the surface's initial colour (`GetPixel()` 000000 where
  Windows 10 returns the presented 303030) and XOR output inverted that colour. A system
  caret in a child of a window with a `DXGI_SWAP_EFFECT_DISCARD` swap chain, hidden and shown
  every 10 ms between presents 20 ms apart, was visible in 586 of 750 screen samples, on
  Windows 10 in 1 of 91. A window now tells the server that it presents by copy; the server
  leaves the windows below it out of the surface region unless it clips its children, and
  their DCs are bound to the X drawable, where the frames are. After the change the caret
  shows in 17 of 750 samples, `GetPixel()` returns 303030, and `PatBlt(DSTINVERT)` every
  10 ms differs from the frame in 214 of 450 samples (Windows 10: 29 of 54, before: 306 to
  369 of 450); with `WS_CLIPCHILDREN`, with a SEQUENTIAL or FLIP_SEQUENTIAL swap chain and
  for GDI on the presenting window itself nothing changes, those cases keep their path and
  stay within the spread of the earlier runs. Wine 11.0 reads the
  frame only until the first `SetWindowPos()` of the top-level and the surface's initial
  colour afterwards. The flip model, where Windows shows no GDI output of such a child at
  all (0 of 51 samples), still shows it. user32 `dce` and opengl32 `opengl` pass (issue 712).
- **wineserver, win32u, dxgi**: a top-level window no longer paints over the frames of a flip
  model swap chain below a child with `WS_EX_TRANSPARENT`. Such a child is not clipped out of
  what its parent draws, and with it nothing below it was. Windows 10 paints over GDI output
  and blit model content there too, but never over the flip model (`FLIP_SEQUENTIAL`,
  `FLIP_DISCARD`), whose frames the compositor puts on top; in the fork all of them end up in
  the same surface. The floating windows of Pro Tools 2026.11 are a top-level with a swap
  chain of its own around a transparent container with a Qt 6 window (`FLIP_DISCARD`), and
  Pro Tools invalidates the top-level alone after each move: "MIDI Operations" went empty
  with the first step while the Learn tab was open, and flickered with the Clips tab. dxgi
  now reports the window of such a swap chain with its first present, and the server keeps
  its area out of the visible region of the windows around it. Of 420 captured frames of the
  moving window 364 were empty, now none; the flip model cases of a test program that
  Windows keeps (12 with a transparent container, 8 of them painted over before) all stay.
  user32 `dce` and opengl32 `opengl` pass, dxgi and user32 `win` fail in the same lines as
  before. Direct3D 12 swap chains are not covered (issue 814)
- **win32u**: `EndPaint()` restores the whole caret of a window whose class has `CS_OWNDC`.
  The caret of such a window is drawn through the window's own DC. `BeginPaint()` hid it before
  that DC was limited to the update region, and `EndPaint()` showed it again while the limit
  was still in place, so a caret that reaches beyond the update region came back only inside
  it; the next paint then inverted the rest. With a caret of 31 rows and an update region of
  17, the lower 14 rows were restored after every second paint only (4 of 8), and after every
  paint for a window without `CS_OWNDC`, as on Windows 10 for both (8 of 8, the window redraws
  its update region). `EndPaint()` now releases the DC first. Pro Tools 2026.11 draws the name
  field of its rename dialog at 320x17 through D2D and keeps the edit control behind it at
  640x34, with `CS_OWNDC` and a caret of 31 rows, and invalidates the drawn field every 10 ms:
  a light line of 14 px blinked below the field, visible in 87 to 96 of 180 frames at 60 fps,
  now in 0 to 2 (Xvfb). A rebuild of the dialog shows the line in 0 of 750 screen samples
  instead of 365. On a desktop with KWin and an NVIDIA card the whole caret still shows in 4 to
  8 of 180 frames: in 21 of 1236 paints a present of the dialog's swap chain fell between
  `BeginPaint()` and `EndPaint()`, and the caret then stays until the next present. With the
  same sequence Windows 10 shows the caret rows inside the field in about half of the samples,
  so nothing further was changed in Wine; switching HiDPI off in Pro Tools removes the line
  (see Tested Applications). The cases of the test program in which the window redraws its update region or the
  background is erased give the same rows as Windows 10 at every step. Not changed: for a
  window that does not redraw its update region, Windows leaves the caret rows inside that
  region untouched in `BeginPaint()` and inverts them in `EndPaint()`, with or without
  `CS_OWNDC`; Wine hides and shows the whole caret, as before. user32 `dce` and `edit` and
  comctl32 `edit` pass (issue 711).
- **user32 (cursor and icon images)**: an icon loaded or copied at a smaller size than its image
  is resampled the way Windows does it instead of being stretched in the default `BLACKONWHITE`
  mode, which ANDed together every source pixel that falls on one output pixel: a 256x256 image
  shown at 16x16 came out almost black, exactly the bitwise AND of each 16x16 block. Measured on
  Windows 10 22H2 with an image whose pixels carry their position (`CreateIconFromResourceEx`,
  `LoadImage` and `CopyImage`, DIB and PNG alike): along each axis an output pixel takes the
  source pixel at the centre of its span when the source is more than twice as large (2.5, 2.67,
  3, 4, 5, 5.33, 8 and 16 to 1), and the average of each pair at exactly 2 to 1; Wine now gives
  the same values at all these ratios. Between 1 and 2 to 1 Windows blends with a slightly wider
  filter, Wine blends the two nearest pixels and stays within half a pixel (64 to 48).
  Monochrome images and enlarging are unchanged. Pro Tools 2026.11 shows its session document
  icon, which exists only as a 256x256 PNG, at 16x16 in the captions of its Edit and Mix
  windows: almost black before, now the dark page with the light blue ring as on Windows (mean
  deviation from the Windows capture 4.2 per channel, from a block-centre sample 0.0). user32
  `cursoricon`, with a new test that passes on Windows 10 as well, and comctl32 `imagelist` pass
  (issue 714).
- **user32 (DPI hosting behaviour of a thread)**: `SetThreadDpiHostingBehavior()` keeps the
  value for the calling thread and returns the previous one, and `GetThreadDpiHostingBehavior()`
  returns it; both were stubs that returned `DPI_HOSTING_BEHAVIOR_DEFAULT`. A probe of seven
  calls (the initial value, set and read back, a second thread, the values 2 and -1) gives what
  Windows 10 gives, including `DPI_HOSTING_BEHAVIOR_INVALID` with `ERROR_INVALID_PARAMETER` for a
  value out of range. Windows do not record the behaviour they were created with
  (`GetWindowDpiHostingBehavior()` is still a stub). Taken from Mosen333/wine (Martin Osenkov, branch `d2d1-dcomp-11.23-plugins`, LGPL).
  `user32_test sysparams` fails in the same 8 lines before and after (issue 769)
- **comctl32 (tracking tooltips)**: a tracking tooltip disappears when its tool is deleted and when
  the control is deactivated. `TTM_DELTOOL` hid only a tooltip that the mouse had brought up; a
  tracked one stayed on the screen, and as its tool was gone, `TTM_TRACKACTIVATE(FALSE)` did not
  hide it any more either. `TTM_ACTIVATE(FALSE)` left it on the screen as well, and
  `TTM_TRACKACTIVATE(TRUE)` showed one on a deactivated control. In WinForms these are
  `ToolTip.Show()` followed by `RemoveAll()`, `SetToolTip(control, null)` or `Active = false`. The
  strip tooltips of the vatSys plug-in OzStrips stayed until the next one was shown; its trace has
  the tool deleted before the tracking ends (giang17/wine issue 47).
  `TTM_GETCURRENTTOOL` returns the tracked tool, also during `TTN_SHOW`, `TTN_POP` and
  `WM_WINDOWPOSCHANGING`. Without it `ToolTip.Show(text, control, point)` on a control that has no
  text from `SetToolTip()` appeared next to the pointer instead of at the point, and the `Popup`
  event was never raised. A changed text (`TTM_UPDATETIPTEXT`, `TTM_SETTOOLINFO`) is shown at once
  and not with the next change of the position; without a text the tracking ends.
  All of it follows Windows 10, version 5.82 and version 6. In the twelve message sequences of a
  test program that concern showing and hiding, 25 of 49 steps differed and 3 do now, in both
  versions: tracking a second tool while the first one is shown, which Windows ignores. `TTM_POP`
  hides a tracking tooltip since April (`d9e0e588582`, VSTGUI plug-ins such as Serum 2), confirmed
  by the same measurement. The comctl32 `tooltips` test covers the changes and passes on
  Windows 10, x86_64 and i386. With .NET Framework 4.8 this also needed the focus hint of
  winex11 for a tooltip without an owner window: the exception that lets FL Studio come to the
  front when it starts took the border of the tooltip for a caption, KWin gave it the focus, and
  WinForms hid it after about 12 ms (issue 744). A WinForms test program with fourteen cases now
  gives the results of Windows 10 with Wine Mono and with .NET 4.8 (issue 743)
- **win32u / winex11**: an offscreen Vulkan surface (a child window presenting through DXVK or
  vkd3d) shows the frame it has just presented, not the one before. Such a surface reaches the
  top-level through a copy of its composite-redirected client window right after the host
  present, and on NVIDIA the frame lands in that window 4 to 9 ms later, so the copy took the
  previous frame; an application that presents only when something changes stayed one frame
  behind until it presented again. In vatSys's strip windows with DXVK the selection marker
  followed a selection made on the map only after the next click or scroll in the strip window
  (giang17/wine issue 27); wined3d presents child swap chains through GDI and was not affected.
  `vkQueueWaitIdle()` and `vkWaitForPresentKHR()` both return before the frame is there; the
  window's XDamage event marks it, and the render thread now waits for that event (at most
  100 ms) before the copy, as the GL path waits for its swap. Single presents of a D3D11 child:
  DXVK 64-bit and 32-bit 0 of 6 correct before, 6 of 6 after, wined3d 6 of 6 before and after.
  Continuous presents: 60.2 fps with vsync before and after; without vsync 0.15 ms more per
  frame. Without libXdamage nothing changes.
- **win32u / winex11**: a process that registered the keyboard with `RIDEV_INPUTSINK` gets keys while
  a non-Wine window is active, as on Windows — dinput registers it that way for `DISCL_BACKGROUND`
  keyboards. X delivers core key events only to the focused client, so vatSys's push-to-talk (a
  DirectInput 8 keyboard with `DISCL_BACKGROUND`) only worked while a vatSys window had the focus
  (giang17/wine issue 28, issue 536). win32u now tells the driver when the process gets or loses such a
  keyboard (new `pSetRawKeyboardSink()`, `WINE_GDI_DRIVER_VERSION` 109), and winex11 then selects
  `XI_RawKeyPress/Release` on the root window; a raw key is only sent while no Wine window is the
  foreground, so the key reaches sinks as `RIM_INPUTSINK` and no application gets a `WM_KEYDOWN`.
  Processes without a keyboard sink never select raw keys. Measured on Xvfb with kwin_x11: keys typed
  into a native X window arrive (before: nothing), held keys once down and once up, keys into the
  probe and into a second Wine process are not doubled, a probe without `RIDEV_INPUTSINK` gets nothing.
  Under Xwayland the X server only sees keys typed into Wayland windows if the compositor forwards
  them (KDE: System Settings → Applications → Legacy X11 App Support, `XwaylandEavesdrops`).
  Confirmed by the reporter with vatSys on Plasma 6.7.5 Wayland (Xwayland 24.1.14, a build of
  `d2d1-dcomp-11.20`) with that option at modifier keys only: push-to-talk transmits while a
  Wayland window, an X11 window or vatSys itself has the focus.
- **winex11**: a tablet that is removed before the thread reads its button event no longer ends the
  process. wintab opened the device of the event to query its buttons; without the device the X
  server answers `XI_BadDevice`, and Xlib's default handler exits. The error is expected now, and
  the device is not opened any more, since the query only sends its id. The devel branch had the
  same with every pointer device, and a second defect, both in `update_device_mapping()`, which came
  with Wine 11.17: it opened the device the pointer had switched to, so unplugging a mouse whose
  event was still unread ended the process, and it closed it again, which makes the X server delete
  the events wintab selected for that device: no pen input after the pointer had moved from the mouse
  to the pen (WineHQ bug 59772 reports that for wine-staging and Proton). Measured on Xvfb with an
  XTEST device that wintab takes for a stylus (`projects/xi-device-gone-796` in the workspace):
  removed while the window's thread sleeps, 5 of 5 runs ended on both branches and none does now;
  with an ordinary XTEST pointer the same on the devel branch, while 11.0 was not affected; five
  clicks with the pen gave 0 packets on the devel branch and give 15, as on 11.0. With a Gaomon
  tablet, one run each: pulling the plug after taps of the pen ended the process on both branches
  and does not now, and 15 s of drawing after a click with the mouse gave 1 packet on the devel
  branch and give 1735, with pressure and the side buttons of the pen (issue 796)
- **win32u**: the menu bar of a captioned window is measured and drawn through the
  undocumented non-client theming messages, as on Windows: `WM_UAHMEASUREMENUITEM`
  (0x0094) per item with an item size of 0x16, `WM_UAHINITMENU` (0x0093) before measuring
  and painting, `WM_UAHDRAWMENU` (0x0091) for the bar background and `WM_UAHDRAWMENUITEM`
  (0x0092) per item with a `DRAWITEMSTRUCT` in window coordinates and the states
  `ODS_SELECTED`, `ODS_GRAYED|ODS_DISABLED` and `ODS_INACTIVE`. `DefWindowProc` measures
  and draws the default, so an application that does not handle the messages gets the
  previous result; one that does can override the size and paint the bar itself (the line
  below the bar stays, as on Windows). A single owner-drawn item takes the whole bar back
  to the classic path, again as measured on Windows 10 (32-bit processes included).
  The bar is laid out as on Windows: the items start at the top of the bar and are
  `SM_CYMENU - 1` tall, the extra row of `SM_CYMENU` is the line below the bar, and
  `GetMenuBarInfo` reports the bar as ending where the items end. Wine kept that row as
  a border above the items and drew the line on the first client row, where the
  non-client clip cut it off: the last row of a bar an application paints itself was
  never painted (a light line under Live's dark bar) and the line below the bar never
  visible. Same client area as before, the `todo_wine` on `rcBar` in the user32 menu
  test from 2012 passes.
  Ableton Live 12 makes its menu bar 4 px taller this way and adds the same 4 px when
  sizing its main window; without the measure message the window grew until it hit the
  maximum height and lost its frame (Wine bug 57955), and without the draw messages its
  bar stayed light instead of the dark bar Live paints on Windows. This replaces two
  earlier workarounds for the same bug (suppressed reentrant size-only
  `WM_WINDOWPOSCHANGED`, lifted `window == visible` decoration gate in winex11), both
  removed; transparent (0x00) surface init for ARGB popups; the system arrow is shown
  again when an application hides the cursor and sets none; a new X window gets a shared
  arrow cursor, so an embedded surface of another process (WebView2) that never sets one is
  not left blank once the window manager reparents its toplevel — the arrow is created on
  the shared display connection and synced before the window's own connection uses it,
  since a flush alone let that `XDefineCursor` reach the server first and Xlib ended the
  process with `BadCursor` at its first window (9 of 20 `wineboot` runs in an Arch Linux
  container on Xvfb, 0 of 20 with the sync); cursors are process-local in
  Wine, so a `WM_WINE_SETCURSOR` for an out-of-process child window (WebView2, bridged
  plug-ins) arrived with a handle the receiving process rejected and the previous cursor
  stayed — the owner now publishes each cursor's first frame in a named section and the
  receiver builds a proxy from it; the owned DC of a window hosted below a window of
  another process refreshes its visible region on every `GetDC`, since the move of that
  foreign ancestor never marks it dirty in this process (a composition blit through the
  stale DC landed where the pane had been, over the area the host had just erased);
  `DisplayConfigGetDeviceInfo` answers `DISPLAYCONFIG_DEVICE_INFO_GET_SDR_WHITE_LEVEL`
  with the nominal 1000 (80 nits) instead of failing — SynthEdit 1.5 asks for it about
  twice a second while idle; `WM_ACTIVATEAPP` carries the thread of the previous
  foreground window when the activation comes from another process instead of 0 — with
  0, Dorico 5's audio engine process and Dorico blocked on each other as soon as a
  plug-in editor opened; the CBT hook and the activation messages go out once per
  activation, as on Windows — a window that activates itself again from its `WM_ACTIVATE`
  handler got a second round and recursed until the stack was gone (Wine bug 46274; the
  fix wine-staging carries as `user32-recursive-activation`, with the mark cleared on
  every exit and only by the call that set it). The drawing messages go out only while a visual style is active, as on Windows,
  where they come from the themed non-client painting: Cubase 15 paints its bar through
  them with the theme's MENU class (`OpenThemeData( NULL, L"MENU" )`, `DrawThemeTextEx()`),
  and without an active style that handle is NULL and the bar came up without text. The
  measure message is sent either way, because the size the owner answers with is what the
  window's geometry is built on (Live's main window grows to the maximal height without
  it). Ableton Live's dark bar therefore needs a visual style enabled in winecfg; its
  window geometry does not.
- **win32u**: backport of the Wine 11.21 series for menu bars that are rebuilt while a menu
  opens (Wine bug 10845, the application menu of Propellerhead Reason; five commits by Rémi
  Bernon plus the six test commits of the series, cherry-picked with their origin). A bar
  whose height an item change invalidated is laid out again before it is used: by
  `GetMenuItemRect()` and `MenuItemFromPoint()` (before: an empty item rectangle, no item
  under the pointer), by the item selection of menu tracking and by `HiliteMenuItem()`,
  which now selects the item even when it already has the focus; `get_menu_bar_height()`
  takes the height from `NtUserDrawMenuBarTemp()`. An application that rebuilds its bar in
  `WM_INITMENU` gets a valid rectangle for the selected item and no extra
  `WM_NCCALCSIZE`. One addition of the fork on top: laying out the bar sends the measure
  and init messages above to the owner, which must not happen while the menu is locked, so
  `GetMenuItemRect()` and `MenuItemFromPoint()` lay out an invalid bar before they lock the
  menu (with the series alone the user32 menu test aborted with `BUG: holding USER lock`).
  The height is also laid out again at every `get_menu_bar_height()` call, where the series
  did so only when the items changed (Ableton Live 12, started maximised, had its bar on
  five lines, window top to client 141 px instead of 53; Notepad++ 8.9.8.1 has it on eight
  rows at every window size, 179 px instead of 53, Wine bug 60669). That is upstream's own
  follow-up from Wine 11.22, `b94b54c62b7` by Rémi Bernon, carried as a backport; until
  then the fork laid the bar out again when the width differed or when the window had got
  or lost `WS_CAPTION` since, and the backport took the place of both conditions (same
  line as on the rolling branch). Checked with the user32 menu test in
  both architectures and the menus of Live 12, FL Studio 2026 and Cubase 15; for the
  backport of `b94b54c62b7` with Notepad++, REAPER 7.78 and Cubase Pro 15 through start,
  1000x640, maximised, restored, 560x640 and 1300x800 (window and client sizes as before,
  one row, two at a client width of 560) and with F11 from the maximised window in
  Live 12 (`projects/menubar-592` in the workspace). Wine 12.0-rc3 took the
  `NtUserDrawMenuBarTemp()` commit of the series back (`ca34ce600d9` by Rémi Bernon, Wine
  bug 61027, a distorted menu bar in Lazarus 4.8), carried as a backport: the function
  draws the bar, so computing its height in `WM_NCCALCSIZE` sent `WM_DRAWITEM` to the
  owner of an owner-drawn item, and `WM_UAHDRAWMENU` and `WM_UAHDRAWMENUITEM` to the owner
  of a themed bar. `get_menu_bar_height()` lays the bar out itself again and adds the row
  of the line below it, which had come with the return value of `NtUserDrawMenuBarTemp()`.
  A window with one owner-drawn item in its bar got 6 `WM_DRAWITEM` inside `WM_NCCALCSIZE`
  while it was created and its frame changed five times, none after; the eight cases of
  `menubar-od-test` with a themed bar 5 `WM_UAHDRAWMENU` and 15 `WM_UAHDRAWMENUITEM` each,
  3 and 9 after. The client area
  stays 49 px below the window top and the non-client height 53; REAPER through the window
  states above as before (`projects/upstream-120rc3-backports` and
  `projects/menubar-od-test` in the workspace)
- **wineserver**: a top-level's surface flush no longer overwrites child windows that
  belong to a *different process*. Such a child draws straight into the top-level's
  drawable while the owner flushes its own surface over it with a delay — a black
  one-frame flash over embedded panels whenever the two overlap. Its client rect is now
  subtracted from the surface region, the treatment GL and Vulkan children already
  receive. Affects any application that embeds out-of-process content: FL Studio's hub,
  Ableton Live 12 (WebView2), CEF-based plugin GUIs. Trade-off: a foreign child that stops
  painting without a geometry change leaves its last frame on screen until something
  moves. `WINE_DISABLE_FOREIGN_CHILD_CLIP=1` restores the previous behaviour. The owner
  recomputes that region only itself, so a foreign child that is shown, moved or resized
  after the region was taken now prods the owner's top-level (win32u, the same
  `update_window_state` that window creation already uses) — FL Studio's Browser window,
  open at start with the Sounds tab, went black for ~0.5 s after every activation change
  until it was hidden and shown once, because Chromium's child grew into it after FL had
  taken the region. A foreign child that ends with its thread or process is destroyed by
  the server, which prods the owner as well: before, the last picture of a process that
  was gone stayed in the window of its host (a green child window of an ended client
  process in a blue host window read `00ff00` where it had been, now `ff0000` as on
  Windows 10). A foreign window below a `WS_EX_TRANSPARENT` window of the owner is
  subtracted as well: the transparent window itself does not obscure anything for GDI, but
  the region walk used to skip its whole subtree. WinForms gives a control with
  `BackColor=Transparent` that style, and Power BI Desktop 2.158 hosts each of its WebView2
  views in one; dragging its window by the title bar erases the whole form on every step
  (`RedrawWindow(RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN)` plus `UpdateWindow()`), and
  the flush put that `COLOR_BTNFACE` over the views — 32 grey frames in 195 drag steps of a
  15 fps capture, now none
- **wineserver**: a window that is given a parent of another thread through `SetParent()`
  shares that thread's input only when it is a `WS_CHILD` window, as on Windows. A
  `WS_POPUP` window reparented this way keeps its own thread input: its activation
  deactivates the other thread's window through the foreground switch (a notify,
  `WM_WINE_SETACTIVEWINDOW`) instead of making that window the "previous" of
  `set_active_window()` and sending it `WM_NCACTIVATE`/`WM_ACTIVATE` synchronously. FL
  Studio's bit bridge (`ilbridge.exe`, a 32-bit plug-in in the 64-bit host) reparents the
  plug-in's popup window into FL's frame while FL's main thread waits for the bridge in a
  plain `WaitForMultipleObjects()`; the synchronous send never returned and both processes
  sat there (WineHQ bug 44827, the soft lock on showing the GUI of a bit-bridged plug-in;
  the same hang on un-parenting the window again, with "External window" enabled).
  Measured against Windows 10 with `projects/setparent-bridge-probe` (host blocking in
  `WaitForSingleObject()`, client reparenting across processes): `SetParent()` returns in
  50 ms there with the host's thread input left separate, and the host gets the same
  four deactivation messages once its own thread pumps again; a `WS_CHILD` window created
  under the foreign parent blocks and attaches on both. The editor at 0,0 that
  giang17/wine issue 23 reports is the parent-relative origin of a window that was
  un-parented again, the position Windows gives it too
- **wineserver, win32u**: a thread keeps the foreground when its thread input is attached
  to another thread's or detached from it. The foreground input of a desktop is not a
  reference: when the foreground thread was attached to another thread
  (`AttachThreadInput()`, or a `WS_CHILD` window created in a window of that thread), its
  queue moved to the other input, its own input was destroyed, and the desktop had no
  foreground input any more; when it was detached again, the active window moved to its
  new input and the foreground stayed with the old one. `GetForegroundWindow()` returned
  NULL while the thread still had its active window and the X focus, and nothing set it
  again until the window manager activated the window anew. The foreground now follows the
  queue when the active window it takes along becomes the active window of the new input.
  Measured with the reproduction from giang17/wine issue 49 (five variants, one visible
  window): after attach + detach and after the cross-thread child window the foreground
  was NULL, on the fork as on wine-stable 11.0 and vanilla wine-12.0-rc2, and stays the
  window now, as on Windows 10 in all five; with the attach alone a server trace showed 27
  foreground queries without a foreground input until the desktop thread of winex11 set
  it again, none now. In a sequence of nine attach, activate and detach steps with hidden
  windows of two more threads, 5 steps differed from Windows 10 before and 2 do now: in
  those, `SetFocus()` in a thread that has no active window takes the foreground from
  another thread, where Windows leaves it. With the foreground kept, a deactivation sent
  for a foreground switch can reach a thread after it attached to the thread that took the
  foreground; the handler of that internal message no longer deactivates the active window
  when it is the foreground window (`user32:input` failed with 6 failures in
  `test_attach_input` without this, and has none in 4 runs with it; `user32:win` and
  `user32:msg` fail in the same lines as before). The report ties the state to Ableton
  Live 12 on Xwayland: Live re-centres the pointer while a knob is dragged, Xwayland
  ignores a pointer warp while the cursor is visible, and Live leaves the cursor visible
  while the session has no foreground window, so the knob runs across its range on a few
  pixels of mouse travel (4 of 4 drags in that state, 0 of 88 with a foreground window,
  according to the report)
- **wineserver, win32u**: `SetFocus()` in a thread without an active window leaves the
  foreground with another thread of the process where Windows does. The call activates the
  top-level window, and Wine made that a foreground switch in every case. Windows 10 decides
  by two things: whether the thread has taken the foreground before (with `SetFocus()`,
  `SetForegroundWindow()`, by showing a window, or through a click on one of its windows),
  and whether the thread that holds the foreground confirmed it (`SetActiveWindow()` of that
  thread, also for the window that is active already, `SetForegroundWindow()`, a click). A
  thread that has not taken the foreground yet takes it; a thread that has takes it only
  from a holder that got it with `SetFocus()` and did not confirm it; otherwise the window
  becomes the active window of the thread only. The server keeps both states and answers
  the request of `SetFocus()` accordingly, for the threads of one process, which is what
  was measured. Measured with 51 scenarios of calls in four threads, each run twice on
  Windows 10: 10 were as on Windows before and 27 are now; of the others, 17 first differ
  in a `SetActiveWindow()` step (Wine never takes the foreground there) and 7 at
  `ShowWindow( SW_SHOWNOACTIVATE )` under kwin_x11. The sequence of nine attach, activate
  and detach steps from the entry above is as on Windows in all nine now. On the devel
  branch `user32:input` failed `input.c:5073`, `5074`, `5078` and `5079` (the cyclic part of
  `test_AttachThreadInput()`, which 11.0 does not have) in 4 of 4 runs since the foreground
  is kept across `AttachThreadInput()`, and in 0 of 6 now; `user32:win` and `user32:msg`
  show no failing line that did not fail before, on both branches (issue 771)
- **wineserver, win32u**: `SetActiveWindow()` of a thread that does not hold the foreground
  takes it where Windows does. Wine changed the active window of the thread and nothing
  else, so a window never became the foreground window this way. Windows 10 applies the rule
  of the entry above between the threads of a process: a thread that has not taken the
  foreground before takes it, a thread that has only from a holder that did not confirm it,
  and a take by `SetActiveWindow()` confirms the foreground and leaves the thread its right
  to take it again. The server decides it on the request of `SetActiveWindow()`, for the
  threads of one process, which is what was measured; the foreground of another process
  stays where it is, and so it does for the calls from inside Wine (the activation of
  another window when one is hidden or destroyed, a click on the close button handled by
  winex11, on the devel branch a restore by the window manager). A visible window that
  becomes the foreground window this way is activated on the X side as well. Of the 51
  scenarios of the entry above, 32 were as on Windows before and the 19 others first
  differed in a `SetActiveWindow()` step; all 51 are as on Windows in the run of the build
  tree, 50 in the runs of the installed 11.0 and devel builds. The one left, `j-visible`
  with visible windows of two threads, varies from run to run (kwin_x11 on Xvfb) in a
  `SetFocus()` step inside the foreground input, see the next entry: it differs from
  Windows in 5 of 8 runs without the change and 4 of 8 with it on 11.0, and in 8 of 8 and
  7 of 9 on the devel branch. `user32:input`, `user32:win` and `user32:msg` fail in the
  same lines before and after on 11.0. On the devel branch `user32:win` and `user32:msg`
  fail in the lines they failed in before; `user32:input` fails `input.c:4559` to `4585`
  (a click on a layered window) in 4 of 9 runs, as in 2 of 10 runs the day before without
  the change, and in a run with the server trace `input.c:4559` and `4565` failed while
  none of the 20 `SetActiveWindow()` calls of the test took the foreground (issue 772)
- **wineserver, win32u, explorer**: `AllowSetForegroundWindow()` is implemented, and the owner of
  a notification icon may take the foreground after a click on the icon. The server refuses
  `SetForegroundWindow()` to a process that is not in the foreground and whose last input is
  older than that of the foreground (upstream since Wine 11.0), and `AllowSetForegroundWindow()`
  was a stub that returned TRUE. A click on a tray icon goes to the shell, so the owner of the
  icon has no input: the `SetForegroundWindow()` that a tray menu calls before
  `TrackPopupMenu()` failed with `ERROR_ACCESS_DENIED` from the second or third click on, once
  another process had input, and an application that checks the result shows no menu (Electron's
  tray, Splice according to Mosen333/wine, where the failure was found). Now a process that may
  take the foreground itself passes that on: the threads of the other process count as having had
  input at that moment, until the foreground has input again; explorer does this for the owner
  of an icon before it relays a mouse button message. Measured against Windows 10 with a probe of
  three processes, the clicks coming from a process of their own: the call in the callback
  succeeds 3 of 3 times with a visible and with a hidden owner window, as on Windows (15 of 15
  each over five runs); with a callback that does nothing the foreground stays with the shell on
  both; a background process fails to take the foreground after a click into another window and
  succeeds once the clicked process has called `AllowSetForegroundWindow()` for it; the function
  returns FALSE with `ERROR_ACCESS_DENIED` to a process that may not take the foreground and with
  `ERROR_INVALID_PARAMETER` for a process id that does not exist. With a hidden owner window and
  explorer's standalone tray window, the foreground was back with that window 300 ms later in 2
  of 15 clicks (KWin on the test display; not seen with a visible owner). The explorer commit of
  Mosen333/wine sets the foreground from explorer instead, which also moves it to an owner that
  does not ask for it. The 51 scenarios of the foreground probe of issue 771 are as on Windows
  with the change. Not checked with Splice (issue 769)
- **winex11**: the thread of the foreground window gives the foreground up to the active
  window of the window manager only after `_NET_ACTIVE_WINDOW` changed, not whenever the two
  differ. Every thread tracks the property and its own pending activation request on its own
  X connection. A thread attached to the input of another one can make a window of that
  thread the foreground window (`SetFocus()`, `SetActiveWindow()`); the request then goes
  out on the connection of the caller, and the thread that owns the window has none pending.
  When it handled a state change of the window before the window manager had answered (the
  `ConfigureNotify` of the raise is enough), it still knew the previous active window, took
  that for a switch by the window manager and gave the foreground back. The window manager
  then activated the requested window, the caller followed it, and the two threads requested
  the two windows in turn; which one ended up as the foreground window depended on the
  timing. This is what the `j-visible` scenario of the entry above showed (kwin_x11 on
  Xvfb): in ten traced runs the owning thread took the foreground back in each, the
  `SetFocus()` step sent 5 to 13 activation requests instead of one, and 4 runs ended with
  the wrong window. A thread now notes that the property changed while it
  owned the foreground window and compares only then; with no foreground window the active
  window is followed as before. `j-visible` differed from Windows 10 in 5 of 8 runs of the
  build tree before and in none of 16 after, and in none of 8 runs of the installed build;
  the step sends one request. On the devel branch it differed in 7 of 9 runs before and in
  none of 8 after. All 51 scenarios are as on Windows in two full runs of the build tree and
  one each of the installed 11.0 and devel builds. Switching the active window from outside
  (clicks on the windows of three threads, an activation request without a click, a foreign
  client and back) moves the foreground the same way in 3 runs before and 6 after on 11.0
  and in the run on the devel branch, and `user32:input`, `user32:win` and `user32:msg` fail
  in the same lines before and after on 11.0 (issue 776)
- **wineserver**: the list of the siblings from a given window (`NtUserBuildHwndList()`,
  behind `EnumChildWindows()`) and `FindWindowEx()` from a given child stop at a window that
  is not linked into its parent's z-order. Destroying a window from another thread first
  unlinks it (`set_parent` with no parent); the walk from such a window to the end of the
  children list never got there — it went round the parent's unlinked list, and the server
  with it, at 100 % of a core with every client waiting. Closing Power BI Desktop 2.158 hung
  this way in two of four tries: its WebView2 host thread unlinks a `Chrome_WidgetWin_0`
  while the main thread enumerates that window's siblings
- **winex11, wineserver**: `ClipCursor()` holds the pointer in a plug-in editor that is embedded
  into the window of a Linux host and does not have the X focus, as long as a mouse button is
  pressed. Before, only the server kept the cursor inside the rectangle while the X pointer
  moved on, and each `WM_INPUT` delta contained all the motion before it: 30 steps of 2 px
  added up to 990 instead of 60. Knobs that clip the cursor and turn by the deltas ran away: a
  drag of 60 px took "Length" of Sweet Audio Scintillate from 1.00 s to "Infinite" in REAPER
  through yabridge. 20 px now change a knob by 10 %, the same as in the Windows build of
  REAPER. The pointer is free again when the button is released (issue 753)
- **wineserver**: the children of a window without `WS_CLIPCHILDREN` move along when the window
  is moved while it still has something to repaint. The bits of a moved window are copied except
  where its update region is; without `WS_CLIPCHILDREN` that region covers the children too, which
  have nothing to paint themselves, so their old pixels stayed at the new place. In a test
  program all 46800 pixels of the child were wrong after the move, now none, also with a
  `WS_EX_TRANSPARENT` child and one with a window region. Windows 10 lets the children repaint
  instead. FL Studio with Serum, Serum 2, Dexed and a VSTGUI synth did not show the fault. Found
  and first fixed, in win32u, by Martin Osenkov in Mosen333/wine (issue 769)
- **wineserver**: `NtUnlockFile()` on a range that is not locked returns
  `STATUS_RANGE_NOT_LOCKED` instead of `STATUS_FILE_LOCK_CONFLICT` (backport of 93939c06591
  from Wine 11.12, Alexandre Julliard). Sweet Audio Scintillate 1.1.1 unlocks a settings file
  twice and takes any other error of the second call for a failure: `IPluginBase::initialize()`
  returned `kResultFalse`, and REAPER reported that the plug-in could not be loaded, through
  yabridge as well as the Windows build. It now loads and opens its editor (issue 757)
- **win32u**: a `HWND_MESSAGE` window created while `explorer` is still setting up the
  desktop is a message-only window. `explorer` creates the desktop window first and the
  message window once the graphics driver has set up the desktop; a thread that asked for
  the desktop window in between kept a desktop without a message window, and every
  `HWND_MESSAGE` window it created from then on (ole32's apartment window, for one) became a
  hidden top-level window with an X window, window manager notifications included. Such a
  thread now waits for `explorer` to become idle, like the process that started it, and
  asks again. A program that creates a `HWND_MESSAGE` window from a new thread every 10 ms
  from the moment `explorer.exe` exists in a prefix that was not running got 137 and 134
  top-level windows out of 288 with wine-stable 11.0, all in the first 1.4 s, and none out
  of 290 with the change (three runs, two more as a 32-bit process); the message window is
  still the one `explorer` creates (issue 586)
- **win32u**: backport of 5ac766de7d7 from Wine 11.20 (Rémi Bernon): `wglGetPixelFormat()`,
  `wglSetPixelFormat()` and `wglSetPixelFormatWINE()` use the window's pixel format only
  for a window of the calling process; for a window of another process — the desktop
  window included, which belongs to `explorer.exe` — they use the DC's own format. Before,
  `SetPixelFormat()` on such a DC failed and no context could be created on it. Checked
  with Wine 11.21's `opengl32` test, built from the devel tree: in
  `test_other_process_window_process()`, where a second process sets a format on, creates a
  context for, clears and swaps a window the test owns, 13 checks per run failed before and
  1 after, 64- and 32-bit on llvmpipe; the remaining one (`GL_DOUBLEBUFFER` of a
  single-buffered format reads 1) fails the same way for a window of the own process. The
  other failures of the newer test against this branch are the same before and after. On
  the NVIDIA driver the block fails as with Wine 11.21, three read-backs of the first case,
  plus that `GL_DOUBLEBUFFER` check. On the screen DC (`GetDC(NULL)`) `SetPixelFormat()` now
  succeeds and a context clears and swaps, as with Wine 11.21 (wine-stable 11.0:
  `SetPixelFormat()` returns FALSE, `wglCreateContext()` NULL). Plug-in bridges that create
  their own window and reparent it into the host (yabridge, FL Studio's `ilbridge.exe`)
  render into a window of their own process and take the unchanged path; the test case for
  that (`test_other_process_parent()`) gives the same results before and after (issue 464)
- **win32u / winex11 / winewayland**: backport of dd5f1b7ef90, 8ca623237ee and 022c1ed06cb from
  Wine 11.19 (Rémi Bernon): the EGL backend offers each double-buffered pixel format a second
  time as sRGB-capable. Before, `wglChoosePixelFormatARB()` with
  `WGL_FRAMEBUFFER_SRGB_CAPABLE_ARB = 1` returned no format at all, and a program that
  insists on one got no OpenGL context (Euro Truck Simulator 2, WineHQ bug 60343). A test
  program that asks for 8 alpha bits and sRGB gets 21 formats on the NVIDIA driver and 6 on
  llvmpipe instead of 0, and a 3.2 core context, 64- and 32-bit; without the sRGB request it
  gets the same first format as before. One change of the fork on top: winex11 built the
  attribute list with `EGL_GL_COLORSPACE_SRGB` and passed NULL, as Wine 12.0-rc2 does; with the
  list the default framebuffer reports `GL_SRGB` as its colour encoding on NVIDIA instead of
  `GL_LINEAR`. Every sRGB window format can be made current on X11, 75 on NVIDIA and 50 on
  llvmpipe; on winewayland with NVIDIA 35 of 91 cannot, all of them 16-bit ones, and the same 35
  fail without sRGB. Wine's `opengl32` test: 0 failures (issue 749)
- **win32u / winex11**: backport of the commit of upstream merge request 12489 (Jason A.
  Donenfeld, `4d351f5d3cd`, not merged as of 15.11.2026): the driver gets a `pFlushDisplay`
  entry, `XFlush( gdi_display )` in winex11, that win32u calls when it flushes the window
  surfaces and when a DC is released; `WINE_GDI_DRIVER_VERSION` goes to 110 on this branch.
  GDI calls on a DC without a window surface — a child window inside a top-level of another
  process — queue X requests that only `X11DRV_ProcessEvents()` flushed, and since Wine
  10.17 (`d3cb94b543e`) win32u calls it only when the thread's own X connection has events.
  The output of such a child stayed in the Xlib buffer of its process until that held
  16 KB or the process exited: a second process that fills its child with `FillRect()`
  every 32 ms showed 5.2 s after the first fill or, in some runs, at once (the delay follows
  `XLIBBUFFERSIZE`: 0.5 to 0.6 s with 2 KB, 2.6 s with 8 KB). With the change it shows
  0.1 s after the first fill in 5 of 5 runs; Windows 10 22H2 shows it at its one reading
  after 3.5 s in 3 of 3 runs (`scripts/repro-433-layered-target.sh` in the workspace, place
  `childg`; issue 604)
- **winex11**: the GLX calls whose X errors are caught run without the display lock. This is
  the GLX path, which winex11 takes with `UseEGL`=`N` or without libEGL; with EGL, the
  default, the test program below runs 60 s with 2 and with 8 threads. Creating
  a context (`x11drv_context_create()`) and setting the swap interval
  (`set_swap_interval()`) made their GLX call between `X11DRV_expect_error()` and
  `X11DRV_check_error()`, which keep `gdi_display` locked with `XLockDisplay()`. The GL
  library takes a lock of its own and then sends a request, so a second thread inside the
  library waited for the display lock while the first, holding it, waited for the library.
  With Mesa, which sends through xcb, a thread in `glXCreateWindow()` had asked Xlib to hand
  back the socket and waited for the display lock, and the thread in
  `glXCreateContextAttribsARB()` waited for the socket: the d2d1 tests, which create devices
  on some twenty threads, hung in 2 of 70 runs on Xvfb with llvmpipe (prefix with
  `UseEGL`=`N`), every other thread
  queued behind `wgl_lock`, the user lock of win32u and `XGetDefault()` (issue 617). With the
  NVIDIA driver `glXMakeContextCurrent()` waited for the display lock while
  `glXSwapIntervalEXT()` under it waited for a lock of the driver. The display lock is now
  released for the two calls; the error callback stays installed and the mutex of
  `X11DRV_expect_error()` stays held. A test program in which several threads create a window
  with a pixel format and a context, clear once and release both
  (`scripts/repro-617-glx-context-race.c` in the workspace) got stuck on Xvfb with 8 threads
  after 12 to 20 s in 3 of 3 runs and now runs three times 60 s with about 11,100 rounds each;
  on the NVIDIA card (580.178.04, `UseEGL`=`N`) 2 threads got stuck after 4 to 8 rounds in 3 of 3 runs and
  now make 3,217 rounds in 30 s, 8 threads got stuck after 3 rounds and now run twice 90 s
  with 7,515 and 8,128 rounds. A context of version 9.9 is still refused and the swap
  interval still set on both, and the d2d1 tests ran 40 times in a row without a hang.
  Upstream has the same code at Wine 11.22.
- **Virtual-desktop compositor (winex11)**: windows inside a Wine virtual desktop get
  real per-pixel alpha, which the plain desktop drawable cannot provide. A small
  XDamage-driven compositor assembles frames off screen and composites them through an
  ARGB overlay onto an opaque child window, so translucent plugin popups and drop shadows
  blend correctly instead of showing black or leftover pixels
- **File drops that open a dialog (winex11)**: an application that shows a modal dialog
  from `IDropTarget::Drop()` (an import or overwrite prompt after a file is dropped from a
  file manager) hung in the drop: the dialog appeared unpainted and took neither mouse nor
  keyboard input. winex11 called `Drop()` from its XdndDrop event handler, and no X event
  is processed while an event handler runs. The drop is now posted as a driver message and
  performed from the message loop; `XdndFinished` goes to the source after it, as before.
  Measured with a test window whose `Drop()` shows a message box and a GTK 3 drag source
  under KWin: before, and on Wine 11.0, the box answered neither a click nor Return until
  the process was ended; now the click closes it and the source sees the drag end. A
  `Drop()` that returns at once and a drop on a `WM_DROPFILES` window behave as before.
  WineHQ bug 46522 describes the hang for FormatFactory, Audacity, Ableton Live 9 and Total
  Commander; none of them was tested here (issue 686)
- **Drops on child windows and `DragLeave()` after a drop (user32)**: backports of
  e0d2ddb409c from Wine 11.9 (Bernhard Übelacker, WineHQ bug 59425) and 8ca473d0c6a from
  Wine 11.14 (Zhou Zhang). A file dropped on a child window that accepts files
  (`DragAcceptFiles()`) while its top-level window does not was delivered as `WM_DROPFILES`
  to the top-level window, with the point in that window's coordinates; it now goes to the
  child (test window: before in the main window at 246,183, now in the child at 146,83).
  And a drop target got `DragLeave()` right after a successful `Drop()`; now it gets it
  only when the drag leaves the window or is cancelled (issue 698)
- **Closing a window while a menu is open (winex11)**: a close request from the window
  manager that arrived while a context menu was open (`wmctrl -c`) ran the application's
  close handling inside the menu loop, which keeps the mouse capture: a "save changes?" box
  shown from `WM_CLOSE` appeared but took no clicks until Escape was pressed. winex11 now
  ends the menu of the thread before it posts `SC_CLOSE`, the order Windows 10 shows for a
  click on the close button and for Alt+F4 (test window under KWin with `wmctrl -c`: before,
  and on Wine 11.0, the click on No did nothing; now it closes the window). Under KWin a
  user does not reach this path: a click on the close button only closes the menu, since
  winex11 grabs the pointer while a menu is open (a second click closes the window; Windows
  10 does both with one click), and Alt closes the menu before F4 arrives, on Wine 11.0 as
  well. dguedry/vstenv reports the hang for Cubase 14 with a click on the close button under
  Cinnamon (issue 685)
- **Keyboard input into out-of-process content (wineserver, winex11)**: a process that
  translates keys for a window owned by *another* process now has the whole thread input
  family attached, derives the AltGr modifier from the passed key state rather than from a
  process-global cache of the last X11 event, and posts a finished IME result string as
  WM_CHAR as well. Together these make typing work in embedded WebView2 fields, including
  AltGr characters such as `@`, `\` and `€` on non-US layouts
- **Lock keys (winex11)**: when the CapsLock, NumLock or ScrollLock state of X differs from
  Wine's, the driver sets the toggle bit directly instead of sending a lock key press and
  release before the next key. Wine starts with every toggle off, so with NumLock on at
  login (Plasma's default) every application saw a NumLock press nobody made, in its window
  messages, low-level hooks and raw input; DirectInput 8 reads raw input, and vatSys's key
  binding dialog captured NumLock instead of the key pressed. With any `WH_KEYBOARD_LL` hook
  on the desktop the mismatch never settled (WineHQ bug 60059): the pair came before every
  key press and release, and with CapsLock typed text changed case at random. Measured with
  a 32-bit DirectInput 8 test, ten keys, NumLock on: before 1 fake `DIK_NUMLOCK` without a
  hook and 20 with one, the toggle left off; now 0 and the toggle on, as on Windows 11. A
  lock key changed while no Wine window had the focus is no longer replayed to hooks
- **Idle wake-ups of the SDL controller bus (winebus)**: the `winedevice.exe` that hosts
  `winebus.sys` kept one thread waking about 900 times per second for as long as a
  wineserver ran, also with no game controller attached. SDL is initialised there without
  its video subsystem, and without one `SDL_WaitEventTimeout()` does not block: it polls
  its event queue every millisecond until the timeout. While the SDL bus has no device,
  the thread now polls once and sleeps 20 ms; with a controller attached it waits as
  before. Measured with SDL 2.30.0 in an idle prefix: 922 to 933 wake-ups per second
  before, 50 now (0.9 % of a core on the desktop before, 0.1 % now; 3.4 % on an i7-5600U
  before). With a virtual Xbox 360 pad attached 911, unchanged; a hotplugged pad reached
  `sdl_add_device()` 61 ms after udev announced it (63 ms before), and its button and
  stick changes reached XInput within 3 ms. Builds without SDL do not have the thread
- **Application compatibility layers (win32u)**: an entry under
  `Software\Microsoft\Windows NT\CurrentVersion\AppCompatFlags\Layers` (HKCU or HKLM) named
  after the full path of the executable applies, as on Windows. Wine looked up only the
  file name, which Windows 10 22H2 ignores (measured with a test program); the file name
  and the default value stay as Wine extensions. The vatSys plugins OzStrips and Maestro
  write `DPIUNAWARE` under the full path of `vatSys.exe`. Without it vatSys became system
  aware later in its run, and from wine-11.16 on its strip bays stayed empty: their
  panels, created under the WinForms parking window while the process was still unaware,
  could not be moved into the system-aware bay forms, because `SetParent()` refuses
  windows of different DPI awareness. With only the full-path entry, vatSys on 11.20 now
  creates the four strip bay devices again (six `DXGID3D10CreateDevice` instead of two)
  and leaves no panel in the parking window. Windows created before the process awareness
  is set follow it once it is set since the next entry, so the reparenting succeeds
  without a layer as well. The `HIGHDPIAWARE` layer (the "Application" choice of the high
  DPI override) makes the process per monitor aware, version 1 (`0x12`), as measured on
  Windows 10 22H2 in 32 and 64 bit (`projects/dpi-layer-507`); Wine made it system aware.
  `SetProcessDPIAware()` returns TRUE without changing the last error once the awareness
  is set, by a layer or an earlier call; it left `ERROR_ACCESS_DENIED` behind
- **DPI awareness of windows created before the process sets it (win32u, server)**: a
  window created while the process DPI awareness is still unset takes the awareness once
  the process sets it, as on Windows. Measured on Windows 10 22H2
  (`projects/dpi-process-503-probe`): every window of the process created before
  `SetProcessDPIAware()` or `SetProcessDpiAwarenessContext()` reports the process
  awareness afterwards, whatever thread context it was created under and on whichever
  thread, children included; a window whose awareness is already higher keeps it (a
  system-aware window stays system aware when the process declares itself unaware). Wine
  fixed the awareness at creation. WinForms applications that load WPF late (vatSys)
  create their first forms unaware, WPF then calls `SetProcessDPIAware()`, and from
  wine-11.16 on `SetParent()` refuses to move the earlier, unaware panels into the later,
  system-aware forms (`ERROR_INVALID_STATE`), which left the vatSys strip bays empty
  without a `DPIUNAWARE` layer. Now the `create_window` request carries
  `NTUSER_DPI_CONTEXT_FLAG_PROCESS` while the process awareness is unset, the server
  marks the window (children and reparented windows take the mark of their parent), and
  the new request `set_process_dpi_awareness` raises the marked windows of the process
  when it sets its awareness. Window rectangles are not rescaled (not measured on
  Windows; at 96 dpi there is nothing to rescale). Covered by `user32/tests/sysparams.c`
  (`test_dpi_context`, `test_SetProcessDpiAwarenessContext`); the test program's
  results for Windows 10, Wine before and after lie next to it in the project
- **Direct2D window targets with DXVK (winex11)**: the window of an `ID2D1HwndRenderTarget`
  renders offscreen when its swap chain is a Vulkan one. d2d1 marks such a window so that a
  child is attached to its top-level instead, because wined3d presents it through GDI and
  the blit of an offscreen window never comes. DXVK presents through the Vulkan swap chain,
  and attached, the window stayed black: vatSys's strip bays and its VSCS panel on X11 (and
  under Xwayland, as reported), while its map, a Vulkan child without the mark, rendered.
  Now they render offscreen like the map. OpenGL surfaces, wined3d's default renderer,
  keep the attached path
- **GDI present for a Direct2D window target with child windows (d2d1)**: an
  `ID2D1HwndRenderTarget` whose window has child windows when it is created gets no DXGI
  swap chain on a device that is not wined3d. It renders into a GDI-compatible texture, and
  `EndDraw()` blits the texture's DC to a window DC taken with `DCX_USESTYLE`, which clips
  the children of a `WS_CLIPCHILDREN` window — the way the DC render target presents.
  vatSys's VSCS window is such a child, with WinForms children (the Add Freq panel, the
  Text page) on top of it. wined3d presents a child window's swap chain through GDI and
  winex11 blits an offscreen Vulkan surface, so the children stay visible there; winewayland
  attaches DXVK's Vulkan client surface as a `wl_subsurface` above the top-level surface
  that holds the GDI children, and they were covered (reported with 11.20 + DXVK +
  winewayland; measured in a Plasma Wayland login and reproduced with a test program in a
  nested weston: 0 of the 12 800 pixels of a red GDI grandchild visible, all of them with
  this change, the wined3d and winex11 runs unchanged). The path costs one GPU-to-CPU copy
  per present (VSCS repaints every 500 ms); only windows with children at creation time and
  only `B8G8R8A8` targets take it. `WINE_D2D1_HWND_GDI_PRESENT=0` disables it, `=1` takes it
  on wined3d too, `=2` for every window target
- **Minimised windows under the Wayland driver (winewayland)**: backport of 7310a48e3d1,
  3972b7b5337 and 8d64701d80b from Wine 11.8 (WineHQ bug 59577). Minimising sets
  `WS_MINIMIZE` and moves the window to (-32000,-32000); the driver did not tell the
  compositor and kept a 160x24 surface that stayed so on every configure, so a window
  minimised from its title bar remained a bar that could be neither clicked nor restored
  (Notepad on KWin 5.27, Plasma Wayland). Now the driver minimises through
  `xdg_toplevel_set_minimized`, sends no `unset_maximized`/`unset_fullscreen` for a minimised
  window, and restores it with `SC_RESTORE` when the compositor sends a configure;
  3972b7b5337 fixes a use-after-release of the window rects in the configure handler. On
  KWin 5.27 the window comes back through Alt+Tab, a click on its task bar entry does not
  restore it (the same with Wine 11.20, which has the three commits). Only the Wayland driver
  is affected; the fork default is winex11 through Xwayland
- **Fractional scaling under the Wayland driver (winewayland)**: backport of 1632129903c and
  204d2fb3453 from Wine 11.12 (`wp_fractional_scale_v1`). The driver took the scale of a
  surface from the DPI of the process, so on an output scaled by the compositor a window
  was passed on at its pixel size in logical units and drawn larger and scaled up: a
  900x600 window as 900x600 logical units on an output at 125 %, 1125x750 on the screen. It
  now takes the scale the compositor announces per surface: the same window is 720x480
  logical units and 900x600 pixels on the screen, a maximized window has the pixel size of
  the output (1094x704 for 875x563 logical units), and the viewport of an OpenGL client
  surface is scaled the same way. Measured from the protocol trace in a nested KWin 5.27 at
  scale 1.25, with the same values as Wine 11.21; at scale 1 nothing changes. Only the
  Wayland driver is affected (issue 506)
- **Buffer swaps of windows that are not shown, under the Wayland driver (winewayland)**:
  with a swap interval other than zero `eglSwapBuffers()` waits for the frame callback of
  the previous swap — NVIDIA's egl-wayland without a timeout — and a compositor does not
  send the callback for a surface that is not shown. When a window was hidden, minimized or
  destroyed, the next `SwapBuffers()` did not return: the rendering thread stopped, a hidden
  child window stayed frozen after it was shown again, and a Direct3D device (wined3d
  presents from its command thread) was never released, so the process stayed after its
  windows were gone — vatSys after a clean close, in 2 of 2 runs. The driver now sets the
  EGL swap interval to zero and throttles itself: it requests a frame callback before each
  swap and waits for it at the next one for at most 100 ms; once a callback is missed the
  swaps go on every 16 ms until it arrives. Measured on KWin 5.27 with NVIDIA 580 and
  egl-wayland 1.1.18: a visible window stays at 60 frames per second, a hidden or minimized
  one goes on at 58-61 instead of none, a second window drawn by the same thread keeps its
  rate, and vatSys ends after a clean close in 3 of 3 runs. A Vulkan swapchain in FIFO mode
  (DXVK with a sync interval) blocks in `vkQueuePresentKHR()` the same way and is not
  changed. Only the Wayland driver is affected (issue 510)
- **Owned windows under the Wayland driver (winewayland)**: a managed window with an owner
  was an `xdg_toplevel` unrelated to the toplevel of its owner — the driver never called
  `xdg_toplevel_set_parent()` — so the compositor raised an activated owner above the
  windows it owns: vatSys's VSCS, strip bays and Error Window went behind its maximized main
  window. The driver now sets the nearest mapped owner as the parent, when the toplevel is
  created and again for all windows of the process when a toplevel gets its first buffer or
  goes away, so an owned window shown before its owner and an owner hidden and shown again
  are covered. It keeps track of the parent the compositor has for each window and drops a
  relation that would close a cycle (a protocol error) before setting a new one, as the
  owner of a window can change without the driver being told. Measured on KWin 5.27 from
  its window list: owned windows have their owner as parent and stay above it after it is
  activated, also maximized; in vatSys the six owned windows and a dialog stay above the
  main window. An owned window with `WS_EX_APPWINDOW` gets a parent too — Wayland has no
  group transient as used under winex11 — and whether a task bar still lists it is not
  measured. Only the Wayland driver is affected (issue 508)
- **Scroll bar size (win32u)**: the default `ScrollHeight` and `ScrollWidth` are 17 px
  (-255 twips) as on Windows — measured on Windows 10 22H2, where
  `HKCU\Control Panel\Desktop\WindowMetrics` carries -255 and
  `GetSystemMetrics(SM_CYHSCROLL)` returns 17 — instead of 16 px (-240), unchanged since the
  metrics became scalable (a657e5f6efa, 2013). WinForms sizes an auto-sized horizontal
  `TrackBar` to `SM_CYHSCROLL * 8 / 3`: 42 px instead of 45, and the sliders of vatSys's
  Display Settings, which paint their value from row `Height / 2 + 10`, cut the digits. The
  default goes into a new prefix; an existing prefix keeps the value in its registry
  (`reg add "HKCU\Control Panel\Desktop\WindowMetrics" /v ScrollHeight /d -255 /f`, the
  same for `ScrollWidth`, brings it in line)
- **Glyphs FreeType refuses (win32u)**: a glyph `FT_Load_Glyph()` rejects is drawn empty
  with the advance from `hmtx` instead of failing, and the ABC widths of a glyph that still
  fails are zero: `GetTextExtentPoint32()`, `GetCharABCWidths()` and the `DrawText()`
  measurement left them uninitialised, and whatever the stack held became the width.
  TerminusTTF-Bold 4.39 has a `.notdef` whose instruction count exceeds
  `maxp.maxSizeOfInstructions` (`FT_Err_Too_Many_Hints`), every control character maps to
  it, and WinForms measures a tab for the shortcut column of every drop-down menu: vatSys's
  menus opened across the screen, 30 849 px wide with Wine 11.20 and 32 475 217 px wide and
  blank with 11.0 (WineHQ bug 60548 reports the same menus with the same font). Windows
  draws nothing for the glyph and advances 8 px at 16 px (measured on Windows 10); so does
  Wine now
- **Embedded bitmap strikes in GDI metrics (win32u)**: `GetGlyphOutline(GGO_METRICS)`,
  `GetCharWidth32()`, `GetCharABCWidths()`, `GetTextExtentPoint32()` and the `DrawText()`
  measurement take the advance of a font's embedded bitmap strike when the face has one at
  the current ppem, and the ClearType rasterisation draws the strike's pixels as the mono
  one already did; the grey formats keep the outline. Before, every glyph was loaded with
  `FT_LOAD_NO_BITMAP` for everything but `GGO_BITMAP`, so a face whose strike is wider than
  its hinted outline was measured narrower than it was drawn. Windows 10 reports the
  strike's advance for `GGO_METRICS`, the ABC widths and `DrawText(DT_CALCRECT)` under every
  quality and font smoothing setting and draws the strike for NONANTIALIASED, DEFAULT and
  CLEARTYPE quality (reference VM; `GetCharWidth32()` and `GetTextExtentPoint32()` on that
  build still report the outline, on the reporter's Windows the strike — Wine now gives the
  strike throughout). TerminusTTF-Bold 4.39, shipped with vatSys, has strikes at 12 to
  28 ppem, and those at 14 and 18 ppem are one pixel wider than the hinted outline: vatSys
  sizes its strip fields from `TextRenderer.MeasureText("_")` on the 18 px font (reporter's
  reading of the IL) and draws them with DirectWrite, whose GDI-compatible layout already
  took the strike (10 px per glyph), so every field was one pixel per character too narrow
  and the callsign ran past its box. Wine's own Tahoma and Tahoma Bold carry strikes at 8 to
  16 ppem that Microsoft's Tahoma does not have, with advances that differ from Windows
  (11 ppem: `i` 2 px against 3, `g` 6 against 7); faces from the Wine data directory keep
  their strike for the mono rasterisation only, as before. Remaining difference: Windows
  trims the strike to its ink for the ABC split and the black box (`_` at 18 px: 1/8/1 and
  8x1 against 0/10/0 and 10x18 here)
- **Web fonts among the host fonts (win32u)**: WOFF and WOFF2 files are left out of the GDI
  font list. fontconfig lists them, FreeType unpacks them, and win32u registered them under
  the `Fonts` key like any other host font, but dwrite cannot open them:
  `IDWriteGdiInterop::CreateFontFaceFromHdc()` failed with `DWRITE_E_FILEFORMAT` for such a
  face, the call JUCE 8 maps the font GDI picked back with. They are not among the formats
  Microsoft documents for `AddFontResource()` either. With Debian's `roboto-fontface`
  package 4 of 3445 faces ("Roboto Cn", from `.woff2` files) got no DirectWrite face, none
  does now, and the other faces are the same. Values an earlier start left under the
  `Fonts` key are removed at the first start. A family that the host has only as a web font
  is no longer offered; fonts an application loads from memory are not checked (issue 763)
- **win32u (`SPI_GETFONTSMOOTHINGCONTRAST`)**: the contrast is reported as 1400, the default of
  Windows, while none is stored. The answer was 0, which was also written into the registry of
  every new prefix; a stored 0 counts as unset now. JavaFX divides by the value, so all its LCD
  text was drawn black and unsmoothed, visible in the Steinberg Download Assistant (issue 319)
- **win32u (menu item bitmaps)**: a 32-bit bitmap in a menu item is blended with its alpha
  channel. It was copied, and the transparent part of an icon came out black (issue 194)
- **win32u (device contexts from before the first pixel format)**: when the first pixel format
  is set on a window, the DCs it has already handed out are bound anew. They went on painting
  into the window surface, which is no longer copied to that area; a composition target in an
  embedded window was updated only on `WM_PAINT` (issue 366)
- **wineserver (cursor after `ShowCursor()`)**: the pointer comes back when an application that
  had hidden it shows it again, also when no cursor is set at that moment. WebView2 content
  hides the pointer while a slider is dragged, and it stayed away until it had left the window
  and entered it again (issue 104)
- **wineserver (`AttachThreadInput()` and pending input)**: a thread that is attached to
  another thread's input takes its mouse capture and the hardware messages it has not read yet
  along. They stayed with the old input and were lost. JUCE attaches every thread it creates to
  the message thread; Minimal Audio Current starts 16 of them from the mouse-down handler of
  its favourite button, the button-up message was lost, and the button reacted to every second
  click only (issue 353)
- **dwmapi (`DwmGetCompositionTimingInfo()`)**: `qpcVBlank` is the vertical blank to come, not
  the last one. Ableton Live 12 accepts only a value that lies ahead, rejected every sample and
  ran its compositor timer with a rate that was not a number; it now measures 60.00024 Hz
  (issue 120)
- **winex11 (hidden top-level windows)**: a top-level window that is not shown renders
  offscreen, so what OpenGL draws into it can be read back. HALion Sonic renders its Anima 3D
  view into a hidden window and copies it into the editor; the view showed old screen content
  upside down or a plain colour (issue 341)
- **winex11 (activation and window state)**: the main window of FL Studio no longer opens
  behind the other windows: its frame was mapped with the hint not to focus it, because a child
  window of it held the foreground (issue 52). `_NET_ACTIVE_WINDOW` requests carry a time
  stamp; mutter ignores those without one, and the window could not be activated again (issue
  76, from shibco/ableton-linux). A mapped window is not handed to the window manager any more:
  an open drop-down list turned into a decorated dialog under the pointer and swallowed the
  first click (issue 111, from shibco/ableton-linux). A `_NET_WM_STATE` request the window
  manager does not answer is dropped when fullscreen changes; Ableton Live 12 kept its
  fullscreen geometry without decorations on the way out, with the menu bar 34 pixels off its
  hit test (issue 130)
- **winex11 (virtual desktop)**: an application survives when the virtual desktop it runs in is
  torn down or replaced. Four X errors ended the process in that case, among them one on the
  window that confines the pointer and one on a colour map that was already gone. A process
  that starts while the desktop is being created no longer ends up outside of it, and the
  shadow of a popup keeps no opaque seam after it has been moved over the edge of the desktop
  (issue 143). Reproduced with the Kurzweil KM88 editor

### Runtime and system libraries (ntdll, sockets, C runtime, COM, crypto)

- **msxml3**: the SAX writer (`MXXMLWriter`) accepts `putDocumentLocator()`, and with indentation
  enabled it no longer writes a newline before the first element or indents the end tag of an
  element with text, which changed the text content (backport of 7981b37f728 from Wine 11.4 and
  of 138e23626e3 and 75b3d038b58 from Wine 11.11). The Analysis Services engine of Power BI
  Desktop (`msmdsrv.exe` 17.0) rewrites its `msmdsrv.ini` through `SAXXMLReader` into an
  indenting `MXXMLWriter`: the `E_NOTIMPL` from `putDocumentLocator()` aborted the parse and the
  engine exited before it opened its port, and with the old indentation `<Port>0</Port>` came
  back as `0` followed by a line break and a tab, so the next start rejected the file
  (`msmdsrv_Failed_ini.bak`). The engine now starts and listens; the next stop was
  `ImpersonateAnonymousToken()` (ntdll, below)
- **ntdll (process exit watchdog)**: a process whose `exit()` did not finish within 31/64 s was
  SIGKILLed by the wineserver, exit status 137 instead of what the application returned, output
  complete. Measured with `d2d1_curve_edge_aa.exe` on `:99` (llvmpipe): 27 of 170 runs.
  `ExitProcess()` has the server kill the other threads with SIGQUIT; in those runs the signal
  hit the wined3d CS thread inside `_int_free()` with the lock of its glibc malloc arena taken
  (it was deleting GL shader programs: Mesa `st_release_variants()` → `ralloc_free()`), its
  `pthread_exit()` ran the TLS destructors, the one of `libEGL_nvidia` called `free()` on the
  same arena and blocked for good, and the main thread's `exit()` blocked in Mesa's
  `builtin_builder` destructor, freeing a chunk of that arena as well. The Unix exit path now
  arms a 300 ms watchdog before `exit()` (SIGALRM, `_exit()` with the process's own status):
  40 of 40 runs end with status 0, the hung ones 300 ms after the hang starts instead of 480 ms
  later by SIGKILL. `WINE_EXIT_WATCHDOG_MS` sets the time, 0 restores the old behaviour (3 of
  20 runs with status 137). The deadlock itself, between glibc's arena lock, Mesa's destructors
  and the asynchronous thread kill, is not resolved; the kernel32 process tests fail at the
  same places with and without the watchdog (issue 574)
- **ntdll (threads end before exit())**: with the NVIDIA driver a program that had used Direct2D,
  Direct3D or OpenGL sometimes ended with `Fatal glibc error: pthread_mutex_lock.c:460
  (__pthread_mutex_lock_full): assertion failed: robust || (oldval & FUTEX_OWNER_DIED) == 0`
  as its last line in the terminal. Seen with Pianoteq 9 standalone, reproduced with
  `d2d1_curve_edge_aa.exe`: 7 of 75 runs, 10 of 60 with unmodified Wine 11.0, 0 of 75 with Mesa's
  EGL instead of NVIDIA's; the output of the program was complete and its exit status 0.
  `ExitProcess()` ends the wined3d CS thread, whose `pthread_exit()` runs the TLS destructor of
  `libEGL_nvidia`; that releases the GL context while the main thread is already in the exit
  handler of the same driver, waiting for a lock both of them take. The Unix exit path now waits
  until the threads it had killed are gone before it calls `exit()`, at most 150 ms and within
  the time of the watchdog above: 0 of 159 runs, and 0 of 162 on Wine 12.0-rc3 (5 of 75 there
  without the change). The wait takes about 20 ms in the median; a thread that blocks itself for
  good (7 of the 159) is left to the watchdog (issue 818)
- **ntdll**: `NtImpersonateAnonymousToken()` lets the thread impersonate a new token for the
  anonymous logon SID (S-1-5-7) at `SecurityImpersonation` level, without privileges, as
  measured on Windows 10 19045; the stub returned `STATUS_NOT_IMPLEMENTED`, also upstream as of
  Wine 11.20. Windows lists only the untrusted mandatory label as group and uses logon session
  `0x3e6`; here the anonymous logon SID is the only group, because the server takes the primary
  group from the group list. The Analysis Services engine of Power BI Desktop calls
  `ImpersonateAnonymousToken()` right after `listen()` and stopped with "Invalid function"; it
  now keeps listening and writes its port file
- **mshtml**: `IHTMLTextAreaElement::disabled` is implemented (backport of f4880b7ee65 from
  Wine 11.12, with its test); the stub returned `E_NOTIMPL`. Power BI Desktop shows its error
  dialog as an HTML page in the WinForms web browser control, which stays 2x2 pixels until the
  page script reports its size; the jQuery UI focus search read `textarea.disabled`, the
  exception aborted the script, and the invisible modal dialog locked the main window. The
  dialog now opens at its size and can be closed
- **mshtml**: a document in IE10 or IE11 mode gets an agent style sheet that sets
  `min-width` and `min-height` to 0, the minimum size IE 10 and 11 give flex items. Gecko
  implements the automatic minimum size of the flexbox spec, the item's content size, and a
  page written for IE that sizes a flex item to its container and lets a child scroll had that
  item run out of the container instead. Power BI Desktop's options dialog: the options pane
  grew to 1052 px in a 668 px dialog body and ran over the footer, where the transparent box
  took every click meant for OK and Cancel (a hit-test probe found the click on the pane's
  `SECTION`, not on the button); now the pane scrolls and the buttons work. The sheet changes
  nothing for other elements, whose automatic minimum is zero already, and any rule of the
  page overrides it; the mshtml `style`, `dom` and `events` tests give the same results with
  and without it
- **mshtml**: a `canvas` element has `getContext()`; `getContext("2d")` returns a context with
  the `font` property and `measureText()`, whose `TextMetrics` result carries the text width
  measured with GDI (CSS font shorthand: style, weight, size in `px` or `pt`, family list with
  the generic families mapped to Arial, Times New Roman and Courier New). No drawing method is
  defined, so a script testing for one still finds it missing; other context types return
  `null`. Before, `CANVAS` was a plain `HTMLElement`: the HTML ribbon of Power BI Desktop's
  classic Power Query editor measures its button and tab labels this way, stopped with "Object
  doesn't support this property or method" and left the editor on its loading spinner. The
  mshtml `script` test passes with the three objects (`HTMLCanvasElement`,
  `CanvasRenderingContext2D`, `TextMetrics`) taken off its todo lists and a test of the
  measuring calls added (issue 562)
- **msi**: a commit that changes the size of the string references saves every table again. The
  string pool sets two or three bytes per reference for the whole database, three once it holds
  more than 65535 strings. Only the tables loaded in the session were written; the others kept
  the old size, their rows read back empty, and every call returned success. In a test database
  a table of 9000 rows came back as 6000 bad ones after another table had grown. The missing
  tables are now read before anything is written. dguedry/vstenv describes the defect for the
  setups of Native Instruments (Kontakt 8 8.15.2, Absynth 5); they were not run here (issue 750)
- **msi**: a `DELETE` query deletes the rows it selected. Every deleted row moves the ones after
  it up, and the rows were deleted from the first to the last: without a `WHERE` clause half of
  the table stayed, with one that selects several rows others were deleted in their place (of 1
  to 8, deleting the odd ones left 2 3 5 6 8). They are now deleted from the last to the first.
  Wine 12.0-rc2 empties a table but leaves 5 6 7 8 in the second case. Both `msi` changes come
  with tests that pass on Windows 10, 64- and 32-bit, and the other `msi` tests have no failures
  (issue 750)
- **msi**: the next dialog of an installer stays on the screen when the window manager minimizes
  the one before. msi keeps the centre of the last dialog for the next one and took it from every
  `WM_MOVE`, also from the one a minimized dialog sends with the place of its icon,
  (-32000,-32000), read unsigned. On GNOME the first dialog of the Plugin Alliance Installation
  Manager 1.4.0 setup was set to IconicState right after Wine activated it; the welcome dialog
  then went to (32767,32767), was never mapped, and msiexec waited for a dialog that was not on
  the screen. A minimized dialog no longer moves the centre, and the coordinates are read
  signed. With the first dialog minimized as soon as it is shown, the welcome dialog is at
  (711,338) and mapped in 3 of 3 runs, before (one run) at (32767,32767) and unmapped. Wine
  12.0-rc2 has the same code; what Windows does with a minimized setup dialog was not measured
  (issue 762)
- **winhttp**: a WebSocket ping with data no longer breaks the connection. winhttp answered a
  ping with an empty pong and left the data of the ping in the stream, where the next receive
  took it for a frame header: `WinHttpWebSocketReceive()` failed with
  `ERROR_WINHTTP_INVALID_SERVER_RESPONSE`, an asynchronous session got
  `WINHTTP_CALLBACK_STATUS_REQUEST_ERROR`, and the connection was lost. A server that puts data
  into its keep-alive pings lost every winhttp client at the first one; a ping without data
  went through. The data is now read and sent back with the pong (RFC 6455, 5.5.3), also when
  the pong of an asynchronous session is queued. With a server that sends pings with 3, 0 and
  125 bytes, each followed by a text message, the first receive failed before; now the three
  messages arrive and the pongs carry the same data. The new test passes on Windows 10,
  64- and 32-bit, synchronous and asynchronous. A ping with more than 125 bytes, which RFC 6455
  does not allow, fails the receive; what Windows does with one was not measured. Wine 12.0-rc2
  has the same defect (issue 751)
- **uiribbon**: `IUIFramework::Initialize()`, `LoadUI()`, `GetView()` and `Destroy()` succeed
  instead of returning `E_NOTIMPL`; the application gets `IUIApplication::OnViewChanged()` for
  a ribbon view of height 0, the framework object and the view each have the `IPropertyStore`
  on which applications set the ribbon colours and `UI_PKEY_Viewable`, and
  `UIRibbonImageFromBitmapFactory` (registered, but without an implementation) wraps a bitmap
  in an `IUIImage`. The ribbon markup is not read, no command is created and nothing is drawn:
  an application that relies on the native ribbon for its commands gets an empty one. Power BI
  Desktop's classic Power Query editor ("Transform data") failed with "Could not initialize
  ribbon framework"; it draws its ribbon in HTML and opens with these calls answered
  (issue 562)
- **uninstaller**: `uninstaller --remove <key>` exits with 1 when no uninstall entry matches
  the key; it exited with 0, like a completed removal, after reporting the miss in a message
  box (on stderr with `--silent`). Scripts that remove packages one by one could not tell a
  miss from a removal: removing "Wine Mono Runtime" also removes "Wine Mono Windows Support",
  and the following call for the second GUID returned 0 as well. A matching entry still
  returns 0, also through the 32-bit `uninstaller.exe`, which restarts the 64-bit one
  (issue 576)
- **powershell**: Wine's `powershell.exe` is a stub that returns 0 for every command, and
  installers that ask PowerShell yes/no questions took that as "yes" (the Native Access
  installer looped on "Native Access is running"). The fork runs the subset installers and
  launchers use and returns 1 for anything it did not execute: `Start-Process`/`start` (also
  on the right of `$p =`/`$p +=`, with `-FilePath`, `-ArgumentList`, `-Verb`, `-WindowStyle`,
  `-WorkingDirectory`, `-Wait`, `-PassThru`), `Wait-Process` and `New-Item -ItemType
  Directory`, from `-Command`, `-File` or a bare command line; a script that started a
  process returns the exit code of the first awaited process that failed (Native Access and
  its NTKDaemon setup, Minimal Hub; issues 293, 314). It also answers version queries:
  `$PSVersionTable.PSVersion`, `$Host.Version` and `(Get-Host).Version` with their members,
  quoted strings, numbers and the `-f` operator are written to stdout as PowerShell
  5.1.19041.6456 on Windows 10 22H2 formats them, and a `& { ... }` block runs its body.
  Waves Central 17.1.5 asks `'{0}.{1}' -f $PSVersionTable.PSVersion.Major,
  $PSVersionTable.PSVersion.Minor` at start and stopped at "Waves Central cannot access
  PowerShell"; it now continues to its licence dialog. 14 of 16 query forms give the same
  bytes as the reference VM and 13 also the same exit code: comparisons and `Write-Host`
  return 1 without output, and a script with a statement the subset skipped returns 1 where
  PowerShell reports the last statement (issue 595). It answers the size of a directory tree
  as well: `Get-ChildItem [-Recurse] [-Force] <path> | Measure-Object -Sum Length`, with the
  aliases `ls`, `gci`, `dir`, `measure`, `select` and shortened parameter names, followed by
  `| Select-Object -ExpandProperty Sum` or written as `( ... ).Sum`, writes the sum of the
  file sizes (`Count`: the number of files; hidden entries only with `-Force`). Waves
  Central asks for its cache size with `ls -r "<dir>" | measure -s Length | Select
  -ExpandProperty Sum` and takes anything but a number for 0; the subset returned 1 without
  output. 21 calls give the same stdout bytes and exit code as PowerShell 5.1 on Windows 10
  22H2, 64- and 32-bit (issue 601). And it answers one property of the instances of a WMI
  class or of a registry key: `(Get-CimInstance -Class <class>).<property>` and
  `Get-ItemProperty <key> | Select-Object -ExpandProperty <value>`, each in both spellings,
  with `Get-WmiObject`, `-Namespace`, `-Filter`, `-Query`, `-Name`, `Get-ItemPropertyValue`
  and the aliases `gcim`, `gwmi`, `gp`, `gpv`, for the drives `HKLM:` and `HKCU:` and
  `Registry::<root key>`. Every value is written on a line of its own (array elements, the
  strings of a `REG_MULTI_SZ` and the bytes of a `REG_BINARY` one per line, a
  `REG_EXPAND_SZ` expanded). SoundFlow 6.2.4, which Pro Tools 2026.11 starts, takes the MD5
  of the first line of `(Get-CimInstance -Class Win32_ComputerSystemProduct).UUID` as its
  machine hash; the subset returned 1 without output, SoundFlow logged "App client has
  machine hash: undefined", and its server rejected the login Pro Tools hands over with
  "Missing machineHash argument". It now logs a hash of 32 hex digits. 64 of 69 calls match
  PowerShell 5.1 on Windows 10 22H2 in exit code, in whether stderr is empty and, where the
  value does not belong to the machine, in stdout (64-bit; 63 before the registry had
  `DisplayVersion`, see the wine.inf entry). The five others: a date from
  `Get-CimInstance`, which PowerShell writes in the format of the locale (left out, exit
  code 1), and four calls with a class that does not exist, which `wbemprox` answers with
  an empty result, so no error is written (issue 717). A script with parameters, functions
  or control flow is no longer taken line by line: it is parsed as a whole and carried out
  by an interpreter if every command, parameter, member and type in it is one the
  interpreter has, and left to the subset above otherwise. The interpreter binds the
  arguments behind `-File <script>` to `param()` by position and name, runs functions,
  `if`/`elseif`/`else`, `while`, `foreach`, `switch`, `try`/`catch`/`finally`, `throw`,
  `return` and `exit`, follows `$ErrorActionPreference` and `-ErrorAction`, and has the
  commands installers use on services (`Get-Service` with `.Status`, `.Start()`, `.Stop()`
  and `.WaitForStatus()`, `New-Service`, `Start-Service`, `Stop-Service`,
  `Restart-Service`, `Get-CimInstance Win32_Service`, `Invoke-CimMethod` with `Change`),
  on processes (`Get-Process`, `Stop-Process`, `Wait-Process`, `Start-Process`), on files
  (`Test-Path`, `New-Item`, `Remove-Item`, `Join-Path`, `Split-Path`) and for programs
  (`& <exe>` and by name, with `$LASTEXITCODE`, `2>$null` and `| Out-Null`). The Installer
  Helper of Softube Central 3.1.0 runs `powershell.exe -File service.ps1 stop` before it
  installs; the subset did not pass the argument on, skipped 45 statements of the 88-line
  script and returned 1, the helper showed "The Installer Helper could not be stopped
  (error 1)", and Softube Central was not installed. The setup now completes: `stop`
  returns 0, `pace-running` 1, the helper installs PACE License Support, and `start <exe>`
  registers the `SoftubeInstallerDaemon` service and starts it. 73 of 73 calls (script
  parameters, control flow, error handling, expressions, programs, files, a test service
  that is created, started, stopped, changed and removed, and Softube's script without a
  service) match PowerShell 5.1 on Windows 10 22H2 in exit code, in stdout and in whether
  stderr is empty, 64- and 32-bit; 2 of 73 did before. The 21 and 69 calls of the two
  references above give the same results as before (issue 695, giang17/wine issue 50)
- **taskkill**: `/t` takes a process for the parent only if it was not created after the
  child. A process keeps the ID of a parent that has exited, and Wine hands freed IDs out
  again: Waves Central was started by process 0020, which exited, and 0020 later went to
  `instl.exe`, a child of Waves Central. The two parent IDs formed a cycle, and the
  installer's `taskkill /im COSMOS.exe /t /f` walked it at 100 % CPU without end, so a
  product installation stopped at "Closing COSMOS"; `taskkill /pid X /t` also terminated a
  process whose stale parent ID was X. With a reproduced cycle `taskkill /t` now ends after
  about 63 ms (before: not within 10 s, 4 of 4 runs), and a real parent/child tree is still
  terminated (issue 596)
- **robocopy**: implemented in place of the stub that returned 16 and did nothing. It copies
  a directory (`/S`, `/E` for the tree), removes what the source does not have (`/PURGE`,
  `/MIR`), moves (`/MOV`, `/MOVE`), excludes (`/XO`, `/XN`, `/XC` for an older, a newer and
  a changed file -- same time, other size -- and `/XF`, `/XD` by name with wildcards or by
  full path; an excluded file stays in the source with `/MOV`, `/MOVE`), copies a file that
  differs only in its attributes (`/IT`), accepts `/IS` and `/MT[:n]` (the copy runs in one
  thread), accepts `/COPY:DATSOUX`, `/DCOPY:DATEX` and `/COPYALL` (data, attributes and times
  are copied in any case; with the security flag a file with the same size and time is
  copied again as "Changed", like on Windows; the auditing flag ends with 16 unless the
  process can enable `SeSecurityPrivilege`, which a Wine process always can, so Wine behaves
  like an elevated administrator), retries a failed copy (`/R:n`, `/W:n`), takes
  file patterns after the two directories and the logging switches
  `/NS /NC /NFL /NDL /NP /NJS /NJH`, and returns
  robocopy's exit code mask (1 copied, 2 extra files or directories, 4 mismatch, 8 failed,
  16 fatal). Any other option still ends with 16 and changes nothing. Waves Central 17.1.5
  clears its cache with a batch script that saves two folders with `robocopy ... /e` and
  mirrors an empty folder over `AppData\Local\Waves Audio` with `robocopy ... /mir`; with
  the stub nothing was deleted (6.0 GB after one product installation). The post-install
  scripts of Plugin Alliance plug-ins (Installation Manager 1.4.0, e.g. DS Audio Tantra 2 and
  Thorn) move the presets out of `%TEMP%` with `robocopy ... /E /MOVE /MT ... /is /it`; with
  the three switches rejected as invalid parameters no preset arrived. With "All plugins"
  installed, 53 of 67 calls use `/E /MOVE /MT ... /xo /xc /xn` (Lindell, Unfiltered Audio
  with the Battalion sample library, Louder Than Liftoff, Swivel, fiedler, Knif, Pro Audio
  DSP, Manley, THX, bx_oberhausen) and 3 `/COPYALL` (the NKS files of Battalion); they ended with 16 at
  `/xc` and `/COPYALL` and moved nothing. 104 calls give the same exit code and the same
  tree afterwards (names, sizes, attributes, write times) as robocopy on Windows 10 22H2 run
  as an elevated administrator, with the 64-bit and the 32-bit program; before `/XN`, `/XC`,
  `/COPY`, `/DCOPY` and `/COPYALL` 22 of them ended with 16. Not elevated, Windows ends the
  six calls with `/COPYALL` or `/COPY:...U` with 16. The console output is English and
  follows robocopy's layout without being byte-identical (issues 597, 598, 674, 675)
- **ntdll / kernelbase / wineserver**: the hidden and system attributes of a file stay where
  Windows keeps them. `SetFileTime()` (`FileBasicInformation` with `FileAttributes` 0, which
  means "unchanged") removed them and made a read-only file writable; `CopyFile()` dropped
  them from the copy; together with read-only they were never stored, because the extended
  attribute `user.DOSATTRIB` cannot be written to a file without write permission; and a
  read-only file could not be opened with `FILE_WRITE_ATTRIBUTES` (`ERROR_ACCESS_DENIED`),
  so `SetFileTime()` on it failed. wine-stable 11.0 gives the same results as the fork did;
  upstream solved the last point in Wine 11.22 (`1a796c367ca`), the other three are open there.
  A test program with 33 cases gives the result of Windows 10 22H2 in 32 of them (before:
  14), 64- and 32-bit. Not changed: `CopyFile()` over a hidden file from a source that is
  not hidden succeeds, Windows refuses it with `ERROR_ACCESS_DENIED` (issue 600)
- **ntdll**: MADV_FREE for MEM_RESET (improved page reclaim behaviour)
- **ntdll**: the heap enabled the LFH frontend only for size classes up to 1K; blocks between
  1K and 16K stayed in the backend heap, whose free path writes the free-list links over the
  first 16 user bytes of a freed block (the vtable pointer of a C++ object). Windows 10 19045
  switches every class up to 16K once the frontend is active, after ~2040 allocations or 18
  live blocks, and keeps the content of freed LFH blocks, so use-after-free bugs on such
  objects are silent there and threw `std::__non_rtti_object` under Wine. Measured with
  a probe on both sides, test in `kernel32/tests/heap.c` (`test_lfh_activation`)
- **Unix pipes and sockets on the standard handles (ntdll)**: a FIFO or Unix socket
  inherited on fds 0-2 — the journald stream socket of a desktop launcher, `wine app |
  tee` — reads as `FILE_TYPE_PIPE`, but it is a plain file object and every named-pipe
  call on it failed: `SetNamedPipeHandleState()` with `ERROR_INVALID_HANDLE`,
  `GetNamedPipeHandleState()`/`GetNamedPipeInfo()` with `ERROR_INVALID_FUNCTION`,
  `PeekNamedPipe()` with `ERROR_NOT_SUPPORTED`, `FlushFileBuffers()` with
  `ERROR_INVALID_PARAMETER`. libuv's `uv_pipe_open()` turned the first into `EBADF`, and
  Electron applications started from a `.desktop` file aborted with "Uncaught Exception:
  Error: open EBADF" while creating `process.stderr` (Native Access). ntdll now answers
  these calls for such a descriptor as Windows 10 does for an anonymous pipe: byte mode
  and blocking waits are accepted, message mode is refused with `ERROR_INVALID_PARAMETER`,
  `FilePipeLocalInformation` reports the real buffer size and the bytes pending, the
  closing state once the writer is gone, `PeekNamedPipe()` returns the bytes available
  (copied without consuming them, `tee()` for a FIFO and `MSG_PEEK` for a socket),
  `ERROR_BROKEN_PIPE` on an empty pipe without writer and `ERROR_ACCESS_DENIED` on the
  write end, `FileNameInformation` is an empty name, and a flush succeeds. Only
  `PIPE_NOWAIT` is still refused (`ERROR_NOT_SUPPORTED`; Windows accepts it), because it
  would need `O_NONBLOCK` on a file description the other end shares. Real named pipes
  are untouched, the server still handles them
- **ntdll heap**: the first-fit walk in `find_free_block()` tries 16 blocks of the first
  free list and then continues with the next list, where every block is large enough.
  With many free blocks of nearly the same size the walk took thousands of steps for each
  allocation; blocks of 1 KiB and more are hit hardest, because their LFH bins need
  thousands of live blocks before they are enabled. Dorico 6, ten mode switches: 399 → 9.9
  steps per call, 15.5 % → 0.3 % of the process samples in the walk, 9 % less CPU time,
  2 % more anonymous memory. `kernel32:heap` passes unchanged on both architectures
- **ntdll**: `GetUserPreferredUILanguages()` and its process, thread and system variants
  returned a one-entry dummy list with the current locale and printed a `FIXME` on every
  call. JUCE 8.0.4 asks for the user's display language for every piece of text it shapes
  (twice, for the size and the buffer): with the Cymatics Hotline editor open the message
  came 552 times per second and made up 98 % of the log. Wine 11.17/11.18 implemented the
  family (Alexandre Julliard, `c1197354dfc` to `1350cc58cdc`, cherry-picked with their
  origin): the lists come from `HKCU\Control Panel\Desktop\PreferredUILanguages` and
  `MuiCached\MachinePreferredUILanguages`, fall back to the user's and the system's UI
  language, and resource lookup walks that list with en-US as the last resort. The message
  is gone and the answer is the real list; notepad and winecfg titles under `de_DE` and
  `en_US` unchanged, `kernel32:locale` passes
- **ntdll (debugger attach, wow64)**: attaching winedbg to a 32-bit process — `attach`,
  `bt all` — killed it with a page fault on execute access at an address like
  `0xffbb11b0`. A 64-bit debugger creates its break-in thread at its own
  `DbgUiRemoteBreakin`, and a thread of a wow64 process starts in 32-bit code, so it ran at
  the low half of the 64-bit address (only the old wow64 had a workaround). Backport of
  a9dd4878b14 from Wine 11.22 (Alexandre Julliard, Wine bug 59803): a thread whose entry
  point lies above 4 GB stays in 64-bit code, and the break-in thread is created without
  the thread attach notifications. It replaces the fork's earlier fix, which started the
  thread at the `DbgUiRemoteBreakin` of the 32-bit ntdll; winedbg now shows the break-in
  thread of a 32-bit process at the start of `RtlUserThreadStart`. A 32-bit program in
  `Sleep()` survives `bt all`, an attach/detach and an attach with the 32-bit winedbg,
  vatSys 1.4.20 (86 threads) `bt all` and an attach/detach; without the fix the 32-bit
  program dies in 2 of 2 steps. 64-bit processes and the automatic crash handler, which
  does not attach this way, are unchanged
- **ntdll (file creation time)**: `struct stat` has no birth time on Linux, and Wine reported
  the modification time as `CreationTime` — for a directory that moves whenever an entry is
  created, renamed or removed in it, while a Windows directory keeps its creation time.
  `statx()` with `STATX_BTIME` now supplies the creation time where the file system records
  one (measured on ext4), for `NtQueryInformationFile` (basic, all, network-open and stat
  information), `NtQueryAttributesFile`/`NtQueryFullAttributesFile` and the directory
  listings; without it the modification time stays the fallback. D16 Group plug-ins (Echolite
  1.0.0 and Frontier, JUCE 7.0.8) bind their activation to the creation time of their folder
  under `AppData\Roaming\D16 Group` and write the key into that folder, so every activation
  invalidated itself: "Plug-in requires activation" on the next load (WineHQ bug 51870, cause
  WineHQ bug 36958). They now stay activated across re-insertion and host restarts; a key
  created before this change needs one more activation. A creation time set through
  `SetFileTime`/`NtSetInformationFile` was ignored; Linux cannot set a birth time, so ntdll
  now keeps it in the extended attribute `user.WINECREATIONTIME`, which takes precedence when
  reading and moves with the file on a rename. kernelbase follows Windows for the two calls
  that touch it: `CopyFileW` no longer hands the source's creation time to the copy, and
  `ReplaceFileW` gives the result the creation time of the replaced file. Measured against
  Windows 10 19045 with a probe program (ten cases): Wine now agrees
  in all but one — NTFS name tunneling, where a file recreated under a deleted name within
  seconds keeps the old creation time, is not emulated. `test_file_creation_time` in
  `kernel32/tests/file.c` covers the rest; `ntdll:file` and `kernel32:file` pass on both
  architectures with 0 failures
- **ntdll (attributes of a file)**: listing a directory takes 0.71 ms for the about 800 entries of
  `system32` instead of 1.75 ms, less than unmodified Wine 11.0 (1.27 ms) and 12.0-rc3 (1.17 ms).
  Wine asks for the extended attributes of every file one by one, and the creation time of the
  entry above had added one attribute and a `statx()`, five system calls for a file where
  Wine 11.0 makes three. Now one `statx()` returns the birth time together with the
  other fields, and one `listxattr()` tells which of the three attributes exist, so a file
  without any takes two calls. A dump of attributes, times, reparse tags and file IDs by listing,
  by name and by handle is the same before and after, with links, sockets, hidden files and set
  creation times among the files; `ntdll:file`, `ntdll:directory`, `kernel32:file` and
  `kernel32:volume` pass (issue 827)
- **ntdll (exceptions through Unix frames)**: an exception that has to pass a frame of
  Unix code on the Windows stack — the C++ code of a Winelib program such as yabridge's
  `yabridge-host.exe.so` — ended in a stack overflow of that thread instead of reaching a
  handler. Two defects, both on the way through such a frame: the DWARF decoder did not
  read the operand of `DW_CFA_GNU_args_size`, which GCC emits at calls with stack
  arguments, decoded the rest of the frame's unwind information as nonsense and faulted;
  and the dispatcher called the frame's C++ personality routine from libstdc++ as an
  exception handler, which it is not, and faulted on its answer. Each fault was dispatched
  again on the same thread. Waves Flow Motion in Bitwig through yabridge: inside the
  plug-in's `IPlugView::attached()` the GUI thread ran 608 times through yabridge's frame
  and overflowed its stack, and the editor never opened; in REAPER for Windows under Wine
  the same `attached()` stops with an access violation (WineHQ bug 60350 describes the
  first defect). The decoder now reads the operands of the GNU and `DW_CFA_val_offset`
  opcodes and stops at an unknown one, and a personality routine outside every module is
  no longer called. A Winelib test program whose C++ frame calls a function that raises an
  exception overflowed its stack and now reaches the unhandled exception filter;
  `ntdll:exception` gives the same results before and after
- **ntdll (read-only views under `mlockall()`)**: a read-only view of a section that was
  mapped while `mlockall(MCL_FUTURE)` was in effect did not follow later writes to the
  section. On Linux such a view is a private mapping, and Wine created it readable and
  writable; the kernel fills a locked writable private mapping with copies of its pages,
  which no longer change with the file. The view is now mapped without write access, as on
  the other platforms, and stays a private mapping (from Kuenec, giang17/wine pull request
  36). The shared session memory of win32u is such a view in every process, and upstream
  WineASIO calls `mlockall(MCL_FUTURE)` when the host initialises the driver; the report
  is FL Studio 2026 ending at random after "Failed to get shared session object for window
  class". A test program that maps a read-only view after the call and writes through a
  writable view of the same section read the old content before and reads the new one
  now; `ntdll:virtual`, `ntdll:file`, `kernel32:virtual` and `kernel32:file` have 0
  failures before and after on both architectures
- **ntdll (xmm6–xmm15 across a system call)**: backport of 1d50ae9762c from Wine 12.0-rc2
  (Alexandre Julliard, WineHQ bug 60504). The system call dispatcher saves the floating-point
  state with `xsavec`, and its fast return path reloads MXCSR and xmm6–xmm15 from that frame.
  `xsavec` leaves out a state component the processor holds in its initial configuration:
  with every xmm register zero and MXCSR at its default the SSE area of the frame was not
  written, and the registers came back with what an earlier system call had left there —
  they are callee-saved in the Win64 ABI, so compiled code that kept a zero in one of them
  across a call into the system saw it change. The dispatcher now stores MXCSR and
  xmm6–xmm15 itself when `xsavec` reports the SSE component as not saved. The report is
  from an AMD Ryzen 5 7600X. A reproduction after it (a pattern in xmm6–xmm15, `Sleep(0)`,
  all sixteen registers zeroed, `Sleep(0)`) reads zero registers before and after the
  backport on an Intel Core Ultra 7 265, 3 of 3 runs each, so that processor does not show
  the defect; `ntdll:exception` passes there with 0 failures in 5425 tests after it
- **ntdll (guard page at the stack base)**: backport of 45d4eab6918 from Wine 12.0-rc3
  (Alexandre Julliard, WineHQ bug 60892). `is_inside_thread_stack()` took an address for
  part of the stack when it lay in `(DeallocationStack, StackBase]`, so a guard page that
  begins exactly at the `StackBase` of a thread, memory of another allocation, was handled
  as stack growth: its first access raised no `STATUS_GUARD_PAGE_VIOLATION`, and
  `Tib.StackLimit` changed (a regression of de89ce1bfed, Wine 6.11). The range is now
  `[DeallocationStack, StackBase)`. A thread that puts three guard pages at its `StackBase`
  and accesses each once has counted 0, 1 and 2 exceptions after the three accesses before
  the backport and 1, 2 and 3 after it, as for an allocation elsewhere, and `StackLimit`
  stays (`projects/upstream-120rc3-backports` in the workspace); `ntdll:virtual` and
  `ntdll:exception` have 0 failures after it on both architectures
- **ntdll (`RtlVirtualUnwind2()` with NULL outputs)**: backport of a55cddce983 from Wine 11.8
  (Paul Gofman). On x64 `RtlVirtualUnwind2()` wrote the handler through its output
  pointer without checking it for NULL, and cleared the handler data also for an unwind without
  a handler type. The patch notes of the downstream Cabinet (`Mark12870/cabinet`, section
  `yabridge-teardown-guard.patch`) trace a stack overflow of yabridge's plug-in host to this:
  a plug-in that faults in its own destructor sends the dispatcher down the collided-unwind
  path, which passes a NULL `HandlerData`, and the dispatch recurses until the main thread's
  stack is gone; they name this commit as the upstream fix. That scenario was not run here.
  The new cases in `ntdll:unwind` end the x86_64 test process before its summary with the
  ntdll deployed before the backport (exit 5); after the backport the run passes 455166 tests with 0 failures
- **rstrtmgr**: the Restart Manager works. All its functions were stubs that returned success, so an installer
  was told that nobody uses its files, and an update of a program whose DLL another process had
  loaded ended with "DeleteFile failed; code 5": the updater of FL Cloud Plugins while FL Studio runs.
  `RmGetList()` names the processes that have a file open or loaded, `RmShutdown()` asks them with
  `WM_QUERYENDSESSION`, `WM_ENDSESSION` and `WM_CLOSE` and gives them 30 s, `RmRestart()` starts the ones that called
  `RegisterApplicationRestart()`, which keeps its command line now. Measured against Windows 10: of
  15 cases with a process that uses a file, all but one have the same return values, list entries and
  messages (a console program ends with exit code 0 instead of 0xC000013A), from 32-bit and
  64-bit callers; of a process with eight kinds of windows the same ones are asked and closed. That updater
  (Inno Setup 6.7.1) shows the page with the application, closes it, replaces the DLL and restarts it as
  on Windows. FL Studio itself refuses to be closed that way, because hidden helper windows of it answer
  0; Windows asks hidden windows too. The updater then says so instead of failing on the file. Wine's own
  processes and services are never listed; services and `RmAddFilter()` are not supported (issue 677)
- **ntdll, wineserver**: `NtQueryInformationFile()` answers `FileProcessIdsUsingFileInformation`, the processes
  that have a handle to a file or a view of it (issue 677)
- **virtdisk, mountmgr.sys**: an ISO image can be attached as a drive. `OpenVirtualDisk()` returned
  `ERROR_CALL_NOT_IMPLEMENTED`, `AttachVirtualDisk()` and `GetVirtualDiskPhysicalPath()` were stubs.
  `NTKDaemon.exe` of Native Access mounts the products it downloads as an ISO image with these
  functions and then looks for the volume whose device has the product name "Virtual DVD-ROM" and the
  number from `\\.\CDROM<n>`. The image is attached through UDisks2 as a read-only loop device and
  mounted where removable media go, which the default policy of UDisks2 allows to an active local
  session without a password; mountmgr creates a CD drive for it that reports the vendor, product and
  bus type of Windows 10. An attachment ends with `DetachVirtualDisk()` or when its handle is closed,
  also by the end of the process (gone within 500 ms after a kill), unless it was attached with
  `ATTACH_VIRTUAL_DISK_FLAG_PERMANENT_LIFETIME`. Measured against Windows 10 22H2
  (`projects/virtdisk-iso-735`: the call sequence of the daemon, flags, access masks, error codes, two
  handles on one image): of 133 result lines 127 are the same, 14 were before; a 32-bit caller gives the
  same lines, and five runs in a row leave no mount, loop device or drive letter behind. The six that
  differ: Wine reports 221 instead of 110 as the longest file name of a CDFS volume, fewer volume
  flags and the archive attribute for its files; `ATTACH_VIRTUAL_DISK_FLAG_NO_LOCAL_HOST` creates a
  volume without a drive letter where Windows creates none; and Windows keeps an image from being
  written to or deleted as long as a handle of its virtual disk is open, Wine as long as it is
  attached. On `Monark.iso` of Native Instruments (UDF 1.50) the drive has the label and all three
  files of the image; it is mounted with `unhide`, without which the UDF driver of Linux left out the
  library package, which the image marks as hidden. `AttachVirtualDisk()` takes 63 to 96 ms here. The
  `WM_DEVICECHANGE` broadcast for the new drive is sent from the device thread now: a thread that owns a
  window waited 6.1 s in `AttachVirtualDisk()` for its own window. If the D-Bus system bus cannot be
  reached, `AttachVirtualDisk()` returns `ERROR_CALL_NOT_IMPLEMENTED`; VHD images are not supported. The
  virtdisk tests pass on Windows 10 and in the fork. With it come the backports of `b88f5b1a53d` (the
  bus types after `BusTypeRAID`, Wine 11.2) and `c36a288fb3b` (the name
  `OPEN_VIRTUAL_DISK_VERSION_UNSPECIFIED`, Wine 11.17). On the 12.0 branch the device of a CD volume
  opens its Unix device since Wine 11.18, which the user cannot read for a loop device; the device of
  an attached image opens the image file there, and 126 of the 133 lines are as on Windows
  (`GetFileType()` of the handle of the virtual disk is 1 instead of 0). The setup of that image, run
  from the attached drive with `/s`, ends with exit code 100 after 2.1 s and installs the same 392
  files (64.0 MB) as from the files extracted with 7-Zip; started without the hidden library package it
  had installed nothing after 301 s. The loop device has autoclear set once it is mounted, so it goes
  away with the unmount also when Wine ends while an image is attached and the image is unmounted by
  hand later. An installation through Native Access with daemon 1.33.1, of the product that is
  delivered as `Native_Browser_Preview_Library.iso` (8.5 GB, UDF): the daemon starts the setup on the
  attached image 88 ms after the download has ended, the setup ends with exit code 100 after 103 s
  with 116462 files (8.6 GB) installed, and the image is detached; no mount, loop device or drive
  letter is left (issue 735)
- **ole32**: RevokeDragDrop no longer touches drop targets owned by other processes
  (fixes a crash when closing plugin windows)
- **ole32**: `RevokeDragDrop()` and a drag no longer dereference the public window property
  `OleDropTargetInterface`. Wine released whatever pointer the property held and sent the
  drag notifications to it; anyone can change that property, so a window whose property
  had been overwritten got a `Release()` on a foreign object or a page fault, and the
  registered drop target was never released. Windows 10 22H2 keeps its own record and uses
  the property only as the mark of a registered window: with the property overwritten
  `RevokeDragDrop()` returns S_OK and releases the registered target, with it removed it
  fails with `DRAGDROP_E_NOTREGISTERED`, and a drop target destroyed without a revoke does
  not crash it. ole32 now keeps the pointer in a property of its own
  (`WineDropTargetInterface`) and guards the final `Release()`. A test program of twelve
  cases (property untouched, overwritten, removed, set to NULL, set before registering,
  restored, unmapped address, destroyed target, window destroyed without revoke, and a
  drag with the property untouched, overwritten and removed) gives the results of Windows 10 on both architectures; before, the
  cases with the unmapped address and the destroyed target crashed, the revoke released
  the other object instead of the registered one, and the drag went to the other object.
  One known difference remains: after a drag over a
  window whose property names another object Windows no longer releases the registered
  target on revoke, the fork does. Wine merge request 12752 (open as of 07.12.2026)
  reworks the same functions (issue 692)
- **ole32/combase**: releasing the last stub of an interface no longer hangs a single-threaded
  apartment while a call on that interface is still running in it. `rpc_unregister_interface()`
  waited in `RpcServerUnregisterIf()` for the running calls, which the waiting thread itself has
  to execute; CoDisconnectObject() inside a call followed by the release of another object of the
  same interface was enough. The InstallShield custom action host `ISBEW64.exe` hung this way
  during the upgrade of PACE License Support 5.9.0 to 5.10.4 from the Pro Tools 2026.11 setup.
  Windows 10 22H2 returns from the release at once, completes the running call and fails a
  later call on the disconnected object with `RPC_E_DISCONNECTED`. When the current thread is a
  single-threaded apartment or inside an RPC call, and for CoDisconnectObject(), the registration
  now stays in place and is reused (the RPC runtime keeps a pointer to it). A test program with
  an out-of-process client gives the results of Windows 10 in 64- and 32-bit code; before, Wine
  11.0 and the fork hung in the release, and a later call failed with `RPC_S_UNKNOWN_IF` (issue 703)
- **kernelbase, powrprof, concrt140**: exports that Pro Tools 2026.11 needs. Its copy protection
  resolves a second import table of `AAE.dll` and `opencv_world4100.dll` itself and stops the load
  ("Could not find imported function in specified DLL") where Wine's loader would bind a stub.
  `GetProcessorSystemCycleTime()` handles sizes and groups like Windows 10 22H2 and reports zero
  cycles (it counts DPC and interrupt time, which Wine does not have); `PowerDuplicateScheme()`,
  `PowerDeleteScheme()`, `PowerWriteFriendlyName()` and `PowerWriteDCValueIndex()` are stubs that
  report success like the existing `PowerWriteACValueIndex()`, with the parameter checks and the
  `LocalAlloc()` buffer of Windows, but store no scheme; concrt140 exports the thirteen
  `Concurrency::*EventGuid` data objects with the values of Windows 10; user32 gains
  `SkipPointerFrameMessages()` as a stub like its neighbours (needed by the plug-in Pro Tools
  Sketch; `GetPointerFrameTouchInfo()`, `GetPointerFrameTouchInfoHistory()` and
  `GetPointerPenInfoHistory()`, stubs on the 11.0 branch, are implemented upstream since
  `564cae8afa3`). A static check of the 971 modules under `Program Files\Avid` and
  `Common Files\Avid` (`scripts/pe-import-check.py`) finds no missing export in such a table
  any more; Pro Tools reaches its dashboard and creates a session (issue 704)
- **kernelbase**: `GetFileVersionInfo()` reads the version from the file itself again. Since Wine
  7.17 the file was mapped as an image, and for a native DLL in the system directory that maps
  Wine's builtin of the same name: the caller got the builtin's version, or none where it has no
  version resource. Installers decided on it in both directions. The setup of Avid Cloud Client
  Services 25.12 put `msvcp110`, `msvcr110` and `atl110` of Visual C++ 2012 Update 4 back to
  11.0.50727, and the 12.0.40664 package left a native `msvcr120.dll` at 12.0.21005 while it
  updated the DLLs next to it, because the builtin calls itself 12.0.40664. Update 4 stays in
  place now and all files of the 2013 package are updated. Applications that load the builtin
  did not notice; it matters where an override selects the native DLL (issue 791)
- **kernelbase**: `GetApplicationUserModelId()` and `GetApplicationUserModelIdFromToken()` were not
  exported, so a call through `api-ms-win-appmodel-runtime-l1-1-0` ended the process as an
  unimplemented function. The UA Cloud Helper of Universal Audio's UA Connect 1.11.2 calls it after
  every plugin install; the files were in place, but the helper exited and UA Connect restarted it
  after about 5 s. Both now return `APPMODEL_ERROR_NO_APPLICATION`, as Windows does for a process
  that does not run from a package, with the parameter, handle and token-access errors of Windows
  10 22H2; `GetCurrentApplicationUserModelId()` also rejects a NULL length. `kernelbase_test process`
  matches Windows for x86_64 and i386, apart from a process handle without query access, which Wine
  accepts because the server checks no right on it when it opens the token (todo). The helper still
  exits right after an install, now at the next step of its install notification: the WinRT class
  `Windows.Data.Xml.Dom.XmlDocument` does not exist in Wine, upstream neither (issue 724)
- **kernel32: `CreateThread()` is a function of its own** instead of an import thunk into
  kernelbase. The 64-bit thunk is the hot-patch prefix followed by a rip-relative `jmp`; a hooking
  library that copies the first instructions of a function to a trampoline without relocating
  them copies that jump, and the copy jumps through whatever lies at the same distance from the
  trampoline. According to the source of the change the copy protection of the Soundtoys 5
  plug-ins hooks `CreateThread()` this way and FL Studio crashed loading a project with them.
  That crash is not reproduced: manub5 reports for Soundtoys 5.5.5.19885 in FL Studio 26.2.3
  (giang17/wine issue 55) that Decapitator plays without a crash in 3 of 3 runs with this change
  and in 3 of 3 on a build of `d2d1-dcomp-11.22` without it, where all 23 plug-ins also loaded in
  5 of 5 sessions and the entry of `CreateThread()` was not modified at any sample. An older
  version and a saved project that is opened again are not tested. A probe that copies the
  whole instructions covering the first 12 bytes of the entry and calls the copy faults with `c0000005` before and gets a
  running thread after; 32-bit code is not affected, before or after. The other 783 `-import`
  exports of kernel32 keep their thunks. Taken from Mosen333/wine (Martin Osenkov, branch `d2d1-dcomp-11.23-plugins`, LGPL).
  `kernel32_test thread`: 927 tests without a failure, before and after (issue 769)
- **shell32 (shell items and libraries)**: three things a file browser built on `IShellItem`
  asks for. `CLSID_ShellLibrary` can be created (`REGDB_E_CLASSNOTREG` before); Wine has no
  libraries, so `LoadLibraryFromItem()` and `LoadLibraryFromKnownFolder()` fail with
  `ERROR_FILE_NOT_FOUND` and the other methods are stubs (Windows 10 returns `E_NOTIMPL` for an
  ordinary folder and `E_NOINTERFACE` for a known folder that is no library).
  `IShellItem::BindToHandler()` supports `BHID_EnumItems` (`MK_E_NOOBJECT` before) and returns an
  `IEnumShellItems` over the children of a folder, hidden items included, and an enumerator
  without items for an empty folder, as Windows 10 does for a test folder of four entries and an
  empty one. `IShellItem2::GetBool(PKEY_Volume_IsRoot)` answers (`E_NOTIMPL` before) with the
  values of Windows 10 for a drive root, a folder and a file. According to the source of the
  change the editor of TX16Wx did not open ("Frame not initialized") and its browser showed
  every folder empty; manub5 confirms with TX16Wx 3.8.0d that the browser lists drives, folders
  and files (giang17/wine issue 53). A prefix created before this
  change gets the class with its next prefix update (`wineboot -u`). The three commits are taken
  from Mosen333/wine (Martin Osenkov, branch `d2d1-dcomp-11.23-plugins`, LGPL); the empty folder
  and the hidden items are a correction on top. `shell32_test shlfolder` (2332 tests) and
  `shellole` (260 tests) without a failure; the `BHID_EnumItems` check there left its
  `todo_wine` (issue 769)
- **shell32**: `IShellItem2::GetUInt64(PKEY_Size)` returns the size of a file, also above 4 GB, and
  `ERROR_NOT_FOUND` for a folder, a drive and the computer folder, as on Windows 10; it was a stub, and
  the browser of TX16Wx showed 0 for every file (report by manub5, giang17/wine issue 53, who
  confirms 1 K, 100 K and 5 M for three files). Windows keeps the size from the creation of the item until `Update()`, here the
  current one is read. `shell32_test shlfolder` and `shellole` have no failure
- **msxml3**: a schema in which a type derived by extension declares an attribute of its base type again
  is accepted when both declarations have the same type definition, and the one of the extension counts,
  as with MSXML 6 on Windows 10. Before, `XMLSchemaCache::add()` failed with `E_FAIL`. The schema of
  TX16Wx repeats six attributes this way (report by manub5, giang17/wine issue 53, WineHQ bug 61117); its
  projects needed the next entry as well. Windows rejects an attribute that is declared
  twice in one type or attribute group, or again with another type, and so does this branch. The change is
  in the bundled libxml2, which only msxml3 links. `projects/msxml-dup-attribute-61117/windows-package/dup.js`,
  31 schemas validated against six documents each: 29 as on Windows 10, 16 before; still different are
  `use="prohibited"` in an extension, which Windows applies, and two elements of one name with different
  types, which Windows rejects. `msxml3_test schema`, `domdoc`, `saxreader`, `xmldoc`: 0 failures
- **msxml3**: a saved project of TX16Wx 3.8.0d loads again; before, the plug-in showed
  "CWLib::com_error ... msxml.cpp:158" and came back empty, and saving the project then lost its contents
  (report by manub5, giang17/wine issue 53). A program with a group, a region and a sample comes back with the
  same 17882 bytes of plug-in state, 4602 before. Three things were missing. A schema with an `xs:include` that
  cannot be found was rejected; MSXML 6 ignores the include and fails only if a type is missing (a change in the
  bundled libxml2). A second `add()` for a namespace replaced the first document instead of being combined with
  it, and a document without a target namespace did not get the one it was added for; TX16Wx adds the included
  document first and the schema after it. The SAX reader refused the property `schemas` and the feature
  `schema-validation`. With `validateOnLoad` set to `FALSE` the documents are now compiled on use or by
  `validate()`, which was a stub, and a script can set the property. `projects/msxml-schema-include-53`
  (`include.js`, `files.js`), 86 cases on Windows 10 22H2: error codes aside, the 44 with schemas in memory agree except for 4 in which
  `xs:import` names another namespace of the cache; includes of a schema loaded from a file are still not found. The
  SAX reader does not validate and does not supply default values from the schema. The checks added to `msxml6_test
  schema` and `saxreader` pass on Windows 10 and here, x86_64 and i386, 14 of those in `schema` failed before
- **msxml3**: the WinRT class `Windows.Data.Xml.Dom.XmlDocument` did not exist. The cloud helper of
  UA Connect 1.11.2 builds its install notification from one outside its try block and ended with an
  uncaught `winrt::hresult_class_not_registered` after every plugin install. The class is now a wrapper
  around an MSXML 6.0 document, registered for `msxml6.dll` as on Windows; it keeps white space and
  selects with XPath. `GetXml()`, the errors of `LoadXml()` for an unclosed tag, several root elements
  and an empty document, the empty results of `SelectSingleNode()` and `GetAttribute()` and the
  interfaces of each node type match Windows 10 22H2 (`msxml6_test winrt`, 332 checks, x86_64 and
  i386; `CreateElement()` does not reject an invalid name, todo). `Attributes`, the namespace methods
  of an element, loading from a buffer, saving and the asynchronous loads are stubs.
  The helper now reaches `CreateToastNotification()`, still a stub in wpnapps, catches its `E_NOTIMPL`,
  logs it and keeps running: checked with the install of a UADx demo in `~/.wine`. `wine.inf` registers
  `msxml6.dll` when a prefix is updated; in a prefix not updated since, `wine reg add
  'HKLM\Software\Microsoft\WindowsRuntime\ActivatableClassId\Windows.Data.Xml.Dom.XmlDocument' /v
  DllPath /d 'C:\windows\system32\msxml6.dll' /f`, once with `/reg:64` and once with `/reg:32`
  (issue 724)
- **crypt32**: verifying a signature hashes the signed attributes in the order the signer
  emitted them. The encoder sorts a SET OF into DER order, but a signer may emit the
  attributes unsorted and the signature covers the order it used, so re-encoding produced a
  different hash and verification failed with TRUST_E_CERT_SIGNATURE. Affects any
  application that checks its own Authenticode signature at startup; FL Studio 2026 reported
  that the program could not be verified and exited. Backport of a358d7ecf13 and its test
  840a939ee52 from Wine 11.21 (Michael Nelson, Wine bug 60273): when verifying, the decoded
  attributes are encoded without sorting them. It replaces the fork's earlier fix, which
  hashed the bytes of the message as received. `WinVerifyTrust()` on `FL64.exe` and
  `FLEngine_x64.dll` of FL Studio 26.1.7 returns 0 where Wine 11.0 returns
  TRUST_E_CERT_SIGNATURE, FL Studio starts, and `crypt32_test msg` passes its 1032 tests on
  both architectures (Wine 11.0 fails the new one)
- **crypt32 (certificate-only PKCS12)**: `PFXImportCertStore()` refused a PKCS12 blob that holds
  certificates but no private key, which Windows imports: the Unix side required
  `gnutls_pkcs12_simple_parse()` to return a key. Backport of 0b66fb0932f, its test 30bc071df74
  and 986f9b66de3 from Wine 11.4 (Tatsuyuki Ishi, WineHQ bug 52330): a blob without a key is read
  bag by bag into a store of certificates, and the MAC is checked before the store is parsed.
  The downstream builds of this branch for Cabinet (`Mark12870/wine-d2d1-dcomp`) carried the two
  commits as a patch of their own; its notes give iZotope licences as such blobs, with Product
  Portal failing an activation with "Response Validation Failed" and an authorised plug-in loading
  in trial mode. iZotope was not run here. `crypt32_test store` passes its 587 tests with
  0 failures on both architectures; the crypt32 deployed before the backport fails the import of the cert-only
  blob with ERROR_INVALID_PARAMETER
- **ncrypt**: `NCryptImportKey()` knew only RSA key blobs and failed every import with a
  parameter list with `NTE_NOT_SUPPORTED`. .NET imports an ECDSA public key (`ECDsa.ImportFromPem()`,
  `ImportSubjectPublicKeyInfo()`) as `BCRYPT_ECCPUBLIC_BLOB` with the P-256 magic and one
  `NCRYPTBUFFER_ECC_CURVE_NAME` parameter, so it threw `CryptographicException 0x80090029`.
  SoundFlow 6.2.4, which Pro Tools 2026.11 starts, checks the signature of its feature
  configuration with a P-256 key and could not load the configuration; after the login Pro Tools
  showed "SoundFlow is having trouble starting" under Dashboard > Learn > Tutorials. Backport of
  the ncrypt series from Wine 11.1 to 11.21 (Hans Leidekker, Piotr Caban, Elizabeth Figura):
  0a13e4af4bc, c5ec9b277d7, 4426edc42a5, f16ee9c3ea6, 6f0403ada50, c30414f652c, dc3e79b4258,
  fed526584da, f0d380f2ba0, 4404cd751bc, 62d82e3761d and 20202612034 -- ECDSA P-256/P-384/P-521
  keys, `NCryptDecrypt()`, the OAEP and no-padding flags of `NCryptEncrypt()`, reference-counted
  provider handles, and the builtin no longer prefers a native `ncrypt.dll`. The move of bcrypt to
  SymCrypt (b77b0a29b9e) is not backported, so RSA encryption without padding still fails, now with
  `NTE_INTERNAL_ERROR` from bcrypt instead of `NTE_NOT_SUPPORTED` (its three test checks stay todo).
  Against Windows 10 22H2, `NCryptImportKey()` in six blob forms (64- and 32-bit) and a .NET 10
  reproduction of SoundFlow's import match, except the generic ECDSA magic with a curve name, which
  Windows accepts and Wine rejects, upstream as well; .NET does not use that form. `ncrypt_test`
  passes its 453 tests on both architectures. Pro Tools shows the four tutorials (issue 722)
- **bcrypt**: `BCryptEncrypt()` with `BCRYPT_PAD_NONE` (raw RSA) works with an RSA public key. It
  returned `STATUS_NOT_IMPLEMENTED`; THE OVEN (Plugin Alliance) checks an RSA signature itself
  with it (a 2048-bit `RSAPUBLICBLOB`, a 256-byte block, then SHA-256) and showed "Signature
  integrity check failed with the error code 7" after its activation and on the next start of
  its editor. gnutls has no raw RSA operation; bcrypt exports modulus and exponent and computes
  the power itself (Montgomery multiplication). Lengths and status codes as upstream since Wine
  11.11 (SymCrypt). In the bcrypt test the ten checks of the encryption without padding, todo
  before, pass on both architectures, and the result equals the Windows ciphertext of the test.
  THE OVEN activates and opens without the message. Decryption with `BCRYPT_PAD_NONE` is still
  missing (issue 774)
- **ws2_32**: `SIO_ADDRESS_LIST_SORT` was undefined and every call got WSAEOPNOTSUPP;
  Chromium issues it for every resolution that returns an IPv6 address and discards the
  result on failure (FL Studio 2026's WebView2 hit it 35 times in 18 minutes). Addresses
  are sorted per RFC 6724 §6 with the default policy table. Known difference: with a
  reachable IPv4 network Windows 10 22H2 sorts a global IPv4 address before 127.0.0.1, the
  fork sorts the loopback first (rule 8); the test no longer asserts that order (issue 603)
- **iphlpapi**: `GetAdaptersInfo()` reported one `IP_ADDR_STRING` more than needed for
  every IPv4 address of the host, loopback's included. Windows 10 reports the adapters
  times `sizeof(IP_ADAPTER_INFO)` plus one `IP_ADDR_STRING` only for each address of an
  adapter beyond its first, measured with one and two adapters and with a second address
  on one. Nuendo 15 sizes its second call as a whole number of `IP_ADAPTER_INFO`
  structures, got `ERROR_BUFFER_OVERFLOW`, and crashed on Studio > ADR API network setup.
  The lease times in `IP_ADAPTER_INFO` stay 32-bit in 32-bit code, so the structure keeps
  Windows' 640 bytes there after `time_t` became 64-bit on i386 in Wine 11.19
- **nsi, netapi32**: every NSI request -- the interface, address and route data behind
  iphlpapi -- is a round trip into `nsiproxy.sys`, which runs in a `winedevice.exe` process,
  so even a LUID to index lookup costs about 30 µs where Windows spends a system call. Applications that poll interface data in a loop pay seconds
  for it: JUCE's `MACAddress::findAllAddresses()` issues about 40 requests per call and
  reaches `Netbios()` through a `LoadLibrary`/`FreeLibrary` pair, which reloaded netapi32
  together with iphlpapi, dnsapi, nsi and netutils every time, and the KORG Collection
  engines (JUCE 5.4.7) call it about 570 times per engine load. netapi32 now stays loaded
  once it is loaded, as msvcrt, ddraw and winegstreamer do, and `nsi.dll` answers an
  identical request from a cache for 20 ms: for the NDIS interface and index/LUID tables
  and the IPv4/IPv6 unicast and forward tables; the neighbour, TCP and UDP tables are not
  cached. `WINE_NSI_CACHE_MS` sets the lifetime in milliseconds, 0 switches the cache off.
  One such JUCE call took 5.3 ms, takes 2.0 ms with netapi32 staying loaded and 0.04 ms
  with the cache (99.7 % hits over 5000 calls). KORG LegacyCell shows its window after
  4.6 s instead of 13.1 s (8.8 s with netapi32 staying loaded alone), M1 after 2.5 s
  instead of 7.2 s without the cache. `ipconfig /all` prints the same bytes with and
  without the cache (issue 313)
- **nsiproxy.sys, iphlpapi**: the adapter list only grew. The interface table of
  `nsiproxy.sys` added every interface the host reported and never removed one, so each
  interface that had existed since the `winedevice.exe` of the prefix started stayed an
  adapter: the bridges and veth pairs of containers, VPN interfaces, unplugged USB
  adapters. An interface that came back under its old name got a second entry, and its
  address was reported for the index of the one that was gone. The table now drops the
  entries whose index is gone or has another name, and the lookups by index, LUID and name
  check theirs with `if_indextoname()`. Measured with ten bridges created and removed
  again during one Wine session on a host with 8 interfaces: `GetAdaptersAddresses()`
  listed 18 adapters, now 8; with one bridge created again under its name it listed two
  adapters of that name, the address at the dead one, and `GetUnicastIpAddressTable()`
  reported the old index, now both report the new one. A listing also reads
  `/proc/net/dev` once instead of once per interface, and `GetAdaptersAddresses()` takes
  the adapter GUID from the table it fetched instead of one request per adapter. After the
  ten bridges had come and gone, `GetAdaptersAddresses()` takes 475-483 µs instead of
  1192-1245 µs and `GetIfTable2()` 178-186 µs instead of 372-381 µs (the fork's cache for
  these requests switched off with `WINE_NSI_CACHE_MS=0`). With it comes the backport of
  08dbf01aaa3 from Wine 11.8 (Michał Durak): no NULL dereference when `if_nameindex()`
  fails. WineHQ bug 60465 describes the growing list (issue 689)
- **wbemprox, nsiproxy.sys, propsys**: `root\StandardCimv2` has the class
  `MSFT_NetAdapter`. The namespace connected but held no class, so the query of wyDay's
  TurboActivate for the MAC addresses of the hardware adapters returned nothing; its error 28
  asks to enable the network adapters (reported by vstenv for the Mastering The Mix
  installer, not run here). All adapters but the loopback are listed. Which of them are
  hardware comes from `nsiproxy.sys`, which called every interface but the loopback one: on
  Linux an interface now counts as hardware when it has a device in sysfs
  (`/sys/class/net/<name>/device`), also in `HardwareInterface` and `ConnectorPresent` of
  `GetIfTable2()`. Bridges, veth pairs and tunnels get a `ROOT\NET` device ID, which such
  queries leave out, so that a licence is not bound to a container's interface. On a laptop
  with three network devices and nine Docker interfaces the query returned 0 adapters before
  and the three devices after. In a container whose only interface is a veth no adapter
  counts as hardware. `Win32_UTCTime` exists beside `Win32_LocalTime`, and `propsys` knows
  twelve more names of Bluetooth and association endpoint properties (types as documented by
  Microsoft), among them `System.Devices.Aep.CanPair` and `System.Devices.Present`.
- **sensapi**: `IsNetworkAlive()` returned TRUE and left the last error of an earlier call
  in place. Windows 10 22H2 sets it to 0 on every call with a flags pointer (TRUE with
  `NETWORK_ALIVE_LAN` on a network, FALSE with flags 0 without a network card) and fails a
  NULL pointer with `ERROR_INVALID_PARAMETER`, in 64- and 32-bit code; the function now
  does the same and keeps reporting a LAN. KORG Software Pass 1.3.16 reads
  `GetLastError()` right after the call: with a stale `ERROR_INVALID_HANDLE` there it
  showed "No Internet Connection" and made no request (Wine 11.0, March 2026), so whether
  it went online depended on what an earlier call had left; on this branch it read 0 and
  was online before the change as well. `IsDestinationReachableA/W()` returned TRUE without
  filling the `QOCINFO` or setting the last error; Windows 10 22H2 returns FALSE with
  `ERROR_CALL_NOT_IMPLEMENTED` and leaves the `QOCINFO` alone, with and without a network,
  and so do they now (issues 682, 697)
- **advapi32 / sechost, services**: `QueryServiceConfig2()` failed with
  `ERROR_INVALID_LEVEL` for `SERVICE_CONFIG_FAILURE_ACTIONS`, and the service manager
  dropped the failure actions `ChangeServiceConfig2()` handed it. The custom action of WiX
  `util:ServiceConfig` reads the failure actions of a service that existed before the
  installation (a NULL buffer first, then one of the returned size) and aborts with
  `Failed to get current service config info` on any error other than
  `ERROR_INSUFFICIENT_BUFFER`; dguedry/vstenv describes that stop for the setup of iLok
  License Support 6, which runs through since `rundll32` reports Windows 10 (see there). The
  service manager now keeps the reset
  period, the actions, the reboot message and the command, writes them to the registry
  values `FailureActions`, `RebootMessage` and `FailureCommand` in the format Windows 10
  writes, and reads them at start -- also a `FailureActions` value an installer wrote
  itself, so the PACE license service of an existing prefix reports its three restart
  actions. As measured on Windows 10 22H2 in 64- and 32-bit code: the needed size is the
  caller's `SERVICE_FAILURE_ACTIONS` (40 or 20 bytes for a service without failure
  actions) plus actions and strings, laid out in that order; the A function reports the
  size of the W data; a NULL string keeps the stored string and an empty one deletes it;
  without `lpsaActions` actions and reset period stay, with it and `cActions` 0 both are
  deleted; an unknown action type fails with `ERROR_INVALID_PARAMETER`, a restart action
  on a handle without `SERVICE_START` and a reboot action without the shutdown privilege
  enabled with `ERROR_ACCESS_DENIED`. The test program's 233 compared lines per
  architecture match the Windows result, registry values included; before, every query
  failed and nothing was stored. `sc failure` opens the service with `SERVICE_START` and
  enables the shutdown privilege, as its restart and reboot actions need. A failing
  service still triggers none of the actions (issue 683)
- **advapi32 / sechost, services (configuration levels)**: `QueryServiceConfig2()` failed
  with `ERROR_INVALID_LEVEL` for the failure actions flag, the service SID type, the required
  privileges, the triggers, the preferred node and the launch protection (levels 4, 5, 6, 8,
  9, 12); `ChangeServiceConfig2()` refused 4 and 6, failed for 8, 9 and 12 with
  `RPC_S_INVALID_TAG` and accepted 5 without storing it. The service manager now keeps these
  settings, writes them to the registry as Windows 10 does (`FailureActionsOnNonCrashFailures`,
  `ServiceSidType`, `RequiredPrivileges`, `PreferredNode`, the key `TriggerInfo` with one
  subkey per trigger) and reads them at start, also where an installer wrote them itself: the
  PACE license service of an existing prefix reports its flag and its named pipe trigger with
  two data items. They are stored and reported only -- no trigger starts or stops a service,
  and the service token does not depend on the SID type or the privilege list. Sizes, buffer
  layout (the item data of the triggers lies at the end of the needed size in reverse order),
  accepted values and trigger types, limits and error codes follow Windows 10 22H2 in 64- and
  32-bit code; the test program's 939 compared lines per architecture match, registry values
  and a query after a restart of the service manager included. Not like Windows: a privilege
  list with an unknown name returns success there or `ERROR_INVALID_HANDLE`, changing from
  call to call, and success here (nothing is stored in either case); setting a launch
  protection was not measured and fails with `ERROR_NOT_SUPPORTED`; level 11, undocumented
  and one zero byte on Windows 10, keeps failing with `ERROR_INVALID_LEVEL`. `winsvc.h` gets
  the constants and structures of the levels 8, 9 and 12 (issue 701). A new service reports a
  preshutdown timeout of 10000 ms like Windows 10 since 1709 instead of the 180000 ms of
  earlier Windows versions (issue 702)
- **rundll32, regsvr32**: DLLs that run in these programs see the version of the prefix instead
  of Windows 8. `rundll32.exe` had no manifest and the one of `regsvr32.exe` declared no Windows
  version, so `GetVersionEx()` returned 6.2.9200 in a Windows 10 prefix. WiX runs .NET custom
  actions in `rundll32.exe`: `SetCompatibleOSVersion` in the setup of iLok License Support 6.0.3
  logged `OSVersion=6 >= 10 == False` and the setup ended with 1603 (reported by manub5,
  giang17/wine issue 56). The manifests now declare Windows 8.1 and 10, and nothing else is
  added, as measured in 64- and 32-bit code on Windows 10 22H2: no DPI awareness in either program,
  version 5 of the common controls in `rundll32.exe`. `msiexec.exe` stays as it is, Windows reports 6.0.6000 there.
  The silent setup completes in 3 of 3 new prefixes and registers `PaceLicenseDServices` with its
  failure actions, in 0 of 3 before (issue 821). The silent upgrade from 5.7.1 to 6.0.3 completes
  in 3 of 3 prefixes as well, but waits for a click on a message box that a script of the 5.7.1
  package opens while it is removed; Wine 12.0-rc3 shows it too when 5.7.1 is removed, Windows was
  not measured (tested by manub5 with build 1664). An activation made on that build is not tested
- **sc**: `sc.exe` prints its results on the standard output and has the `config` command.
  An error only went to Wine's debug output before, and scripts search for its text: the
  setup of Avid Cloud Client Services 25.12, which Pro Tools asks for, runs `SC QUERY` for five
  services, waits for "does not exist" and otherwise tries 30 rounds per service. Its MSI took
  173 s and takes 2 to 3 s now, and `sc config <service> start= delayed-auto`, which it calls
  afterwards, takes effect. Lines, exit codes, refused parameters and the state line of a
  running service follow Windows 10 22H2: 73 of 79 calls match, 1 did before. `create` takes
  `start= delayed-auto`, a list in `depend=` and `type= interact`, and refuses unknown
  parameters and values; `queryex` is new. The message itself comes in the language of the
  system, as on Windows, so the Avid script still waits on a system that is not English. Not
  there: `qc`, `qdescription`, `qfailure`, a list of all services, a server name, and `tag=`
  (issue 790)
- **services**: `ChangeServiceConfig()` without a list of dependencies keeps those the service
  has. Every other change, such as that of the start type, removed `DependOnService` and
  `DependOnGroup`; Windows 10 keeps them (issue 790)
- **services**: when the service manager starts, it waits (up to 5 s) until the named pipes
  that the start triggers of the running auto-start services name exist, before the prefix
  counts as started. Windows starts a service with such a trigger when a client opens the
  pipe, so a client only opens the pipe; triggers are not acted on here, the service runs
  as an auto-start service, and the first program of a prefix ran while the services were
  still initialising. PACE License Services (iLok) reports `SERVICE_RUNNING` at once and
  creates its two pipes 0.58 s later; Pro Tools 2026.11, started as the first program,
  opened the pipe 0.13 s too early, once, and showed "Error 2000: An iLok background
  component ... is not running". The wait takes 0.33 to 0.39 s here, and 5 of 5 cold starts
  of Pro Tools reach the dashboard (issue 709)
- **sapi**: the placeholder voice token `Wine Default Voice` carried no attributes, so a
  .NET Framework application enumerating voices got an `InstalledVoice` with `Name == null`
  and `Culture == null`, and every `SpeechSynthesizer.Speak()` failed in the voice matching
  of System.Speech 4.8: `NullReferenceException` in `Helpers.CompareInvariantCulture()`
  (from `InstalledVoice.FirstEnabled()`, when no default voice is resolvable, as with
  Wine's sapi whose category reported no default) or `ArgumentNullException` from
  `String.IndexOf(null)` in `VoiceSynthesis.MatchVoice()` (when one is). The token now
  carries a name, `Language=409`, gender, age and vendor, but deliberately no CLSID: Wine's
  engine is a stub, and a token pointing at it captured the output silently (0 bytes even
  for an SSML prompt that names another voice), whereas without it System.Speech disables
  the token on first use and a real voice wins, or reports "No voice installed on the
  system" when there is none. `ISpObjectTokenCategory::GetDefaultTokenId()` reads
  `DefaultTokenId` under HKCU and HKLM before `DefaultDefaultTokenId`, and
  `ISpDataKey::EnumValues()` is implemented (upstream MR 9733). A native voice remains
  necessary for audio, and the MS Speech SDK 5.1 voices did not speak with this alone:
  their engine (`spttseng.dll`) takes its pronunciations from lexicon classes of
  Microsoft's `sapi.dll` (`SpLexicon` with its user lexicon, `SpCompressedLexicon`) and a
  `SpPhoneConverter`, none of which Wine's sapi has. Creating the engine failed, through
  `ISpVoice` with `REGDB_E_CLASSNOTREG`, while System.Speech went on with the half
  initialised engine and rendered every word as the same 0.52 s of samples. Those classes
  read the SDK's undocumented `.lxa` files and stay native, registered to a renamed copy
  of the SDK's `sapi.dll` (Wine substitutes its builtin for a file named `sapi.dll`); they
  need three object token methods that were stubs or missing, now implemented after
  Microsoft's 5.1 `sapi.dll` (69 probe results identical): `ISpObjectTokenInit::
  InitFromDataKey()`, `ISpObjectToken::MatchesAttributes()` (attribute values compared
  case-insensitively, in token enumeration too) and `GetStorageFileName()` (path kept
  under `<token>\<caller CLSID>\Files`, a new file created empty and reported with
  `S_FALSE`). `ISpVoice` output is then byte-identical to that of Microsoft's complete
  5.1 `sapi.dll`, and vatSys 1.4.20's ATIS pattern (System.Speech into a 48 kHz stream)
  speaks, as do `SelectVoice()` and `<phoneme>` prompts. System.Speech itself needs SAPI
  5.3 interfaces and does not start with the 5.1 `sapi.dll` as a whole. Windows 10 ships no
  default voice in the registry either, but its SAPI picks one when a category without
  `DefaultTokenId` is enumerated or asked for its default (the first token whose `Language`
  contains the user's UI language, else the first token) and stores it under HKCU;
  System.Speech, which enumerates the voices when a `SpeechSynthesizer` is constructed, reads
  only that value and otherwise compares the voices with the thread's UI culture by walking
  `CultureInfo.Parent` up to a neutral culture, which never ends for the invariant culture.
  vatSys sets the invariant UI culture, so saving an ATIS hung forever in
  `SpeechSynthesizer.Speak()`. `GetDefaultTokenId()` and `EnumTokens()` now store the
  default as Windows does, and `SetDefaultTokenId()` is implemented.
  [scripts/speechsdk51-setup.sh](scripts/speechsdk51-setup.sh) prepares a 64-bit prefix
  for the SDK voices: it installs the SDK from `SpeechSDK51.exe` in Windows 2000 mode (its
  MSI installs the runtime only there), returns to the previous Windows version, and points
  the four classes at the renamed copy of the SDK's `sapi.dll`; `--check` reports the state.
  In a fresh prefix with .NET 4.8, the vatSys ATIS pattern then speaks without any further
  registration step
- **msvcp**: the stream classes' move constructors and move assignment were exported as
  stubs, so a C++ application calling one aborted with "Call to unimplemented function" —
  Ableton Live's indexer did, on startup in a fresh prefix, so Live restarted it in a loop
  and its browser stayed empty. Implemented for msvcp110, msvcp120, msvcp140 and msvcp_win;
  Live no longer needs a native VC runtime in the prefix
- **msvcp (money facet ids)**: `msvcp100`, `msvcp110`, `msvcp120` and `msvcp140` did not
  export the `std::locale::id` objects of `money_get`, `money_put` and `moneypunct` — twelve
  per DLL, comments in the spec files, upstream as well; `msvcp_win` exported them as stubs.
  Since msvcp100 these ids and `intl` are all the DLL holds of the money facets, the code of
  the classes is in the application. Wine's loader sets an import without implementation to a
  stub, so a module with an ordinary import directory loads anyway (`Kontakt 8.vst3` imports
  eight of the ids from `MSVCP140.dll`). The PACE wrapper of oeksound soothe3 1.0.6 resolves
  the imports of the protected module itself and stopped after the iLok activation with
  "soothe3 could not be loaded … Could not find imported function in specified DLL" — in a
  message box without owner, which lay below REAPER's windows, so that the host looked hung.
  Of the 844 functions in the module's original import table the eight money ids were the
  only ones without an export. The twelve objects are defined and exported now (forwarded
  from `msvcp_win`); soothe3 loads in REAPER 7.82 and draws its editor on the test display,
  Kontakt 8 loads and shows its editor as before (issue 654)
- **msvcp (`set_rdbuf`)**: `basic_ios::set_rdbuf()` was a stub in msvcp100 to msvcp140 and in
  `msvcp_win`, upstream as well. Kontakt 8 calls it when a preset is clicked in its browser, so
  the standalone or the plug-in host ended with "unimplemented function
  msvcp140.dll.?set_rdbuf@?$basic_ios@…"; Kontakt 7 and Komplete Kontrol import it too. It
  stores the new buffer and, unlike `rdbuf()`, leaves the stream state alone. The test passes
  in 32 and 64 bit and with Microsoft's `msvcp140` 14.52; in Kontakt 8.13.1 a click on a preset
  makes four calls and the program keeps running. A native VC runtime is not needed for this
  (issue 734)
- **msvcp (hyperbolic helpers)**: `_FSinh`, `_Sinh`, `_LSinh`, `_FCosh`, `_Cosh` and `_LCosh`, and
  the mangled `_Ctr`/`_Ctraits` members that map to them, were stubs in msvcp60 to msvcp140 and
  in `msvcp_win`. The Kaixo Spektral VST3 demo aborted with "unimplemented function
  msvcp140.dll._FSinh" (giang17/wine issue 37). Backport of the six commits of upstream merge
  request 10942 from Wine 11.10 (`fcb4ce047a2`, `3d1bb905d09`, `03f9037eb21`, `9bd34b1c628`,
  `ac8f33323bb`, `2ab1f5057e4`, WineHQ bug 59453): each returns `y * sinh(x)` or
  `y * cosh(x)`. A test program gets 2·sinh(1) and 2·cosh(1) from all six exports of
  `msvcp140` in 32 and 64 bit; Spektral itself was not run here
- **ucrtbase (complex math)**: `cabs`, `cabsf`, `conj`, `conjf`, `cexpf`, `csqrtf`, `cpow`
  and the MSVC multiplication helpers `_Cmulcc`, `_Cmulcr`, `_FCmulcc` and `_FCmulcr` were
  stubs, upstream as well. Nuendo 15's plug-in set imports all ten, and opening its
  Ambisonics Mixing template aborted with "unimplemented function ucrtbase.dll.cabsf" as
  soon as the VST MultiPanner loaded. The C99 functions are ported from musl like the
  existing `cexp` and `carg`; their edge cases (errno, `_matherr`, Inf and NaN) were
  measured on Windows 10 in both architectures, and `cpow` takes `pow()` for a real base
  and exponent as Windows does (`cpow(2, 3)` is exactly 8)
- **msvcrt/ucrtbase (`_hypot`, `_hypotf`)**: both returned the musl result without a math
  error, so an overflow reached neither `errno` nor the application's `_matherr` handler,
  and `cabs`/`cabsf` inherited that. Measured on Windows 10 through ucrtbase and
  msvcrt.dll in both architectures: `_hypot` reports `_OVERFLOW` with `ERANGE` everywhere,
  handing `_matherr` the magnitudes scaled by 2^-600 on x86_64 and by the larger one on
  i386, where every subnormal result — an exact one such as `_hypot(1e-320, 0)` included —
  is reported as `_UNDERFLOW` without touching `errno`; `_hypotf` reports `_OVERFLOW` on
  x86_64 only, with the arguments as passed. Inf and NaN arguments are not reported
- **advapi32 (credential attributes)**: `CredWriteW` dropped `CREDENTIAL.Attributes`, and
  `CredReadW`/`CredEnumerateW` returned none. Steinberg's License Engine marks its stored
  refresh token with an attribute (`isUtf-8`) and discards a token without it ("1.1 Format
  refresh token detecting -- resetting"), so closing the Activation Manager signed the user
  out and every Steinberg product opened its login page at start. The attributes are now
  stored with the credential and returned by the read, enumerate and ANSI functions; a
  conformance test in `dlls/advapi32/tests/cred.c` covers the round trip
- **dbghelp (minidumps)**: with `MiniDumpScanMemory`, `MiniDumpWriteDump()` scans the thread
  stacks it writes for pointers into the loaded modules and sets `ModuleReferencedByMemory` on
  those modules before the `ModuleCallback`, as MSDN describes. The common crash-handler callback
  keeps only the modules with that flag; Wine never set it, so the minidumps Steinberg's crash
  handler writes (Cubase 13/15, HALion Sonic and The Grand 3 standalones; dump type
  `MiniDumpScanMemory | MiniDumpWithIndirectlyReferencedMemory`) carried an empty module list, and
  no crash address outside the EXE could be attributed. A dump of the own process is written on
  the calling thread, with that thread in the thread list and only the other threads suspended
  (backport of bcff0d4155f from Wine 11.21, Wine bug 60547), so the callbacks run on the thread
  that called `MiniDumpWriteDump()`, as the upstream test expects of Windows. A crash handler that
  suspended the other threads before the dump no longer hangs on the loader lock inside dbghelp:
  ntdll's Wine entry points for the system-info stream are resolved when the DLL attaches, and the
  version information of the own process's modules is read from the mapped images instead of
  through `GetFileVersionInfoW()`, which loads each file through the loader. The debug entry
  points that every builtin module resolves in ntdll on its first debug check (`winecrt0`) are
  found through the PEB module list and ntdll's export table instead of through
  `GetModuleHandleW()`/`GetProcAddress()`, which both take the loader lock, so the first debug
  check of a module no longer waits for a suspended thread either: a crash-handler probe that
  holds the loader lock in another thread writes its dump without having used dbghelp before,
  64- and 32-bit. This part is in a static library and reaches a module when it is rebuilt.
  Conformance tests in `dlls/dbghelp/tests/minidump.c`
- **avrt (MMCSS)**: `AvSetMmThreadCharacteristics`, `AvSetMmThreadPriority` and
  `AvRevertMmThreadCharacteristics` were stubs. A thread that registers for the `Pro Audio`,
  `Audio`, `Capture` or `Playback` task is now scheduled `SCHED_FIFO` (priority 3 at
  `AVRT_PRIORITY_NORMAL`, 5 at `AVRT_PRIORITY_CRITICAL`, the level of a JACK client thread),
  and the revert puts it back to `SCHED_OTHER`. Ableton Live 12 registers its audio workers
  this way (26 on a 20-core machine) and waits in every audio cycle for the slowest of them;
  as ordinary threads they lost the race against the GUI often enough that Live's CPU meter
  showed 140–4900 % on an empty set and jackdbus logged hundreds of xruns per minute, with
  the fix 6–8 % and none after the engine start. Needs a non-zero `RLIMIT_RTPRIO` in the
  Wine process (the `audio` group's `rtprio` limit); otherwise, and with
  `WINE_AVRT_RTPRIO=0`, the threads keep their previous priority. `WINE_AVRT_RTPRIO=<n>`
  sets the CRITICAL level. Other MMCSS tasks (`Games`, `Window Manager`, …) are left alone:
  Windows caps MMCSS threads through `SystemResponsiveness`, Linux has no such limit.
  `mmdevapi` registers its own pump thread (`audio_client_timer`, the last stage before the
  device) the same way, so a WASAPI client's mix is not handed to the hardware by a thread
  that ranks below the client's audio threads; Cubase 15 through its built-in ASIO driver had
  six `Audio Realtime` threads at SCHED_FIFO 4 and the pump at nice -19 before.
- **winealsa (mmdevapi)**: `IAudioClient::Start()` on a render stream whose ALSA device ran
  dry after `Stop()` recovers the device before writing to it. In that state
  `snd_pcm_avail_update()` returns `-EPIPE`, and `alsa_start()` passed the value on as an
  unsigned frame count; after alsa-lib's `snd_pcm_recover: underrun occurred` the retried write
  read past the end of the stream buffer, and `mmdevapi` stopped at its assertion
  (`unix call 6 returned status c0000005`). The window lies between the device running dry and
  the next period of the stream's timer, which recovers it. Studio Pro 8 hit it when closing
  its main window and when loading a project. A client that stops and restarts a 30 ms
  shared-mode stream at random phases aborted within the first 100 of 1000 rounds in three of
  three runs before, and ran all rounds after. Upstream has the same code (wine-11.20 and
  master of 2026-10-19)
- **winealsa (MIDI input)**: system exclusive input that arrives while the application has no
  buffer queued is kept and handed to the next buffer it adds, instead of being dropped. An
  application typically queues a few buffers and adds each one again from its `MIM_LONGDATA`
  callback; when that callback is slow, a dump at full MIDI speed finds the queue empty for a
  moment. FM-Alive DX Manager (255-byte buffers) got 3590 and 3846 bytes of 4104-byte Yamaha DX11
  voice banks that arrived complete at the ALSA port, and its Patch Viewer never finished
  syncing; now all five banks list their 32 voices. A test client with three 255-byte buffers
  whose callback pauses 400 ms at the start of each message, fed 4104-byte dumps in 256-byte
  events every 82 ms through `Midi Through`, received 3589 bytes of each before and all of them
  after, 64- and 32-bit (`projects/midi-sysex-647` in the workspace). The pending bytes are
  delivered from the record thread, at most 256 KiB per port, and dropped on `midiInStop()`,
  `midiInReset()` and close; nothing is kept for an application that never queued a buffer.
  Upstream has the same code (master of 2026-11-20, wine-11.22-138)
- **mmdevapi, winmm, winepulse (audio formats)**: in shared mode `IAudioClient::IsFormatSupported()`
  compares channel count and sample rate with the mix format and returns `S_FALSE` with the
  closest format when they differ. With the Pulse driver it returned `S_OK` for any number of
  channels. TONEX Modeler (IK Multimedia TONEX CS 2.4.2) asks for 64 channels on a stereo input,
  and after the `S_OK` its `Initialize()` failed: "Couldn't open the input device!" (reported by
  manub5, giang17/wine issue 57; on a build of the 11.22 branch, which has the check, the Modeler
  opens the input). `Initialize()` now returns `AUDCLNT_E_UNSUPPORTED_FORMAT` as well for another
  rate or channel count, unless the program sets `AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM`, or
  `AUDCLNT_STREAMFLAGS_RATEADJUST` for another rate. winmm sets the first flag and leaves the
  conversion of rate and channels to the audio client. The Pulse driver accepts 24-bit PCM.
  Backports of f8470906c25, af737dab8d9, 8b1e971fb9e, 3eda8f91607, bb465ced5a3, c3a1bc86134,
  9c554d2df99, e237972495d, a55f488c75b and 5a992a78cf4 (Giovanni Mascellani) and 12154421e34
  (Bernhard Übelacker) from Wine 11.3 to 11.6, without their changes to the tests. Measured with
  virtual stereo devices at 48000 Hz on the Pulse and the ALSA driver: 24 PCM formats from 8000 to
  96000 Hz open with `waveOutOpen()` and `waveInOpen()` as before; the winmm `wave` and the dsound
  `dsound` and `dsound8` tests have no failures before and after; the mmdevapi `capture` test of
  12154421e34 ended early before and has no failures now. REAPER plays through WASAPI in shared
  mode, WaveOut and DirectSound. TONEX itself was not run here (issue 823)
- **msvcrt (ucrtbase)**: the tmpnam() family returns names in the temporary directory as
  the UCRT does (`<temp>\u<pid>.<n>`, one prefix letter per function, base 36), instead
  of the `\s<pid>.<n>` form in the drive root that only the classic msvcrt.dll uses.
  Measured on Windows 10. libzmq builds its signaller socket pair from `_wtmpnam_s()` and
  `_wmkdir()`; with the root form a process whose current drive is `Z:` cannot create
  the directory and Native Instruments Kontakt 7 aborted at start-up when launched from
  a Unix working directory. Upstream since wine-11.19 (`d8e85ca62a5`, MR 12102)
- **AF_UNIX sockets (ws2_32, wineserver, ntdll)**: Unix-domain socket support, based on
  the long-standing wine-staging patch set plus hardening and five conformance fixes of
  our own — a socket is given its family before bind, a bound socket is reported as a
  reparse point by GetFileAttributes and can be opened and queried through CreateFile with
  FSCTL_GET_REPARSE_POINT, and an address carrying only the family (namelen 2) is accepted
  and leaves the socket unnamed, as measured on Windows. With these the ws2_32 AF_UNIX
  conformance tests run at all (upstream they skip) and pass. A connect to a path without a
  socket file fails with WSAECONNREFUSED and one below a missing directory with WSAENETDOWN,
  blocking and nonblocking, as measured on Windows 10 22H2 (before: WSAEINVAL and error 2;
  FL Cloud Plugins probes its install helper this way and logged error 10022). Needed by applications that talk to a local helper over a Unix socket;
  FL Studio's Cloud plugins install normally instead of spinning on a socket that never
  appears
- **wineserver (opening files)**: the server no longer loses memory with every file it opens.
  The AF_UNIX patch resolves the Unix name of a file for sockets as well and had left the
  older call in place, so `realpath()` ran twice for each regular file or directory and the first
  result was never freed. In 20 runs of a program that creates and deletes 4 KB files for a
  quarter of a second each the data segment of the wineserver grew by 13.6 MB, now by 0.3 MB as in
  Wine 11.0; creating, writing, reading and deleting such a file takes 67.9 µs instead of 72.5 µs
  (Wine 11.0: 68.2 µs) (issue 827)
- **ws2_32 (length of a Unix socket address)**: `bind()` no longer overwrites the stack of the caller when
  the length of an AF_UNIX address is above the 110 bytes of `sockaddr_un`. A program that passed
  `sizeof(struct sockaddr_storage)`, 128 bytes, could crash after a successful `bind()`, one that passed 200
  bytes crashed in it. The code came with the AF_UNIX patch. Windows 10 ignores what is behind
  `sockaddr_un`, ends the path at its null or with the given length, and accepts a path that fills all 108
  bytes without a null. `connect()` paid no attention to the length, and such a path failed with `WSAEINVAL`.
  In 44 cases with lengths from 1 to 60000 bytes `bind()`, `getsockname()` and `connect()` now return
  what they return on Windows 10, in 64-bit and 32-bit processes; `ConnectEx()` follows the same rule and was
  not measured there. `test_afunix_length()` in `ws2_32/tests/sock.c` passes on Windows 10 and on both
  architectures here (issue 828)
- **WebSocket Protocol Component (websocket)**: `websocket.dll` implements the client and
  server side of the WebSocket Protocol Component API, whose exports upstream are stubs:
  handle creation and property validation, the client and server handshakes (random
  `Sec-WebSocket-Key`, SHA-1/base64 `Sec-WebSocket-Accept`, subprotocol and extension
  selection), the `WebSocketGetAction()`/`WebSocketCompleteAction()` send and receive action
  queues, masking (with the zero-key form used when masking is disabled), fragmentation by
  send and receive buffer size, streaming UTF-8 validation, ping/pong with an automatic pong
  on a received ping, and the close handshake. Buffers follow the layout the .NET Framework
  `WebSocketProtocolComponent` expects — a receive area at the start of the allocated buffer,
  a send area after it, received payloads unmasked in place — so
  `System.Net.WebSockets.ClientWebSocket` works. The conformance test in
  `dlls/websocket/tests` was first run with the native `websocket.dll`; the builtin
  reproduces that trace line by line (200 checks, no structural difference once addresses,
  keys and masks are normalised). Not mirrored: a fragmented message whose first frame
  carries a reserved bit without a negotiated extension, which native delivers as a custom
  message and the builtin rejects as a protocol error. NinjaTrader 8 logged on and then
  stopped with "The type initializer for 'System.Net.WebSockets.WebSocketProtocolComponent'
  threw an exception" at `fixme:websocket:WebSocketCreateClientHandle … stub`; its
  simulation data connection now comes up
- **GDI+ font metrics and text baseline (gdiplus)**: three things, measured against Windows
  10 with Terminus (TTF) Bold 4.39, the font vatSys ships. `GdipCreateFontFamilyFromName()`
  finds a family whose only face is bold (backport of e6e9d7627c0 from Wine 11.17): the
  lookup compared the face's full name "Terminus (TTF) Bold" with the family name and
  failed, and .NET fell back to GenericSansSerif, Tahoma here. A font that sets
  `USE_TYPO_METRICS` (OS/2 `fsSelection` bit 7) reports its typographic metrics as cell
  ascent, descent and line spacing — 833/167/1090 for Terminus, as Windows reports them,
  where hhea says 849/183/1122. `GdipDrawString()` places the baseline where Windows GDI+
  does: at the cell ascent scaled to the em size and rounded, or at GDI's hinted ascent
  (`tmAscent`) when the font has a VDMX table and that is larger — not at `tmAscent`
  unconditionally (94 of 94 family and size pairs on Windows 10, 69 of 70 under Wine
  afterwards; before, the digits of 16 px Terminus sat one row lower than on Windows). With
  the three and the 45 px slider, the digits under vatSys's brightness sliders are complete,
  as on Windows
- **GDI+ text metrics from the outline (gdiplus, win32u)**: gdiplus selects its fonts with
  `ANTIALIASED_QUALITY`, and a font selected with that quality keeps the outline's advances
  for `GGO_METRICS` and the measurements built on it where the strike metrics above would
  take the embedded bitmap strike. GDI+ on Windows measures the outline's advances
  regardless of a strike (Windows 10: 9.0 px per character for Terminus (TTF) Bold at 18 px
  and 7.0 at 14 px, where the strikes are 10 and 8 px wide; the reporter's Windows: 180.00
  for 20 characters at 18 px) and rasterises the outline, as Wine's gdiplus does through
  `GGO_GRAY8_BITMAP`; with the strike's advance in the measurement and the outline in the
  rasterisation, vatSys's connection window wrapped its "Disconnect" button — a 100 × 30 px
  `Graphics.DrawString()` with a default `StringFormat` in the application's own button
  class — after nine characters, "Disconnec" / "t", once connected. For GDI itself the
  reporter's Windows reports the outline for ANTIALIASED quality (9 px and ABC 0/8/1 at
  18 px against 10 px for DEFAULT and CLEARTYPE), which Wine gives now; DEFAULT quality,
  the `TextRenderer` measurement of the strip fields, keeps the strike
- **ntdll (wake-up of a terminated waiter)**: a wake-up is no longer lost when the thread it
  goes to has been ended with `TerminateThread()`. `RtlWakeAddressSingle()` wakes the first
  thread waiting on an address, and the release of a critical section — the loader lock, for
  example — passes the lock on with that wake-up. The queue entry of a terminated thread stayed
  linked, so the wake-up could go to the dead thread, and the free lock had no owner until the
  5 second timeout of another waiter ran out (`err:sync:RtlpWaitForCriticalSection` with
  `blocked by 0000`). A terminated thread now takes its entry out of the queue or, when the
  wake-up has already been spent on it, hands it on to the next waiter on the same address;
  32-bit threads are covered as well. Seen when Fender Studio Pro 8 quits: `dspshell.dll`
  terminates its worker thread after a 5 second timeout of its own while the worker waits for
  the loader lock, and nine more threads then waited another 5 seconds. The process is gone
  8.6 s after Ctrl+Q instead of 14.1 s. In a test program that terminates the first of two
  threads waiting for a critical section, the second one got the section after 4950 ms
  (64-bit) and 4945 ms (32-bit), on unmodified Wine 11.0 as well, and gets it after at most
  1 ms now (issue 287)
- **shell32 (`IFileOperation::DeleteItem()`)**: `IFileOperation::DeleteItem()` and
  `DeleteItems()` are implemented; Wine had stubs that return `E_NOTIMPL`. A deletion goes
  through `SHFileOperationW()` with the flags of the operation, so `FOF_ALLOWUNDO` moves the
  file to the trash, and the progress sinks get `PreDeleteItem()` and `PostDeleteItem()`.
  `DeleteItems()` takes an `IShellItemArray`. The Steinberg Library Manager removes replaced
  and obsolete VST Sound containers this way and ignores the error: it logged the deletion as
  done, copied the old container over the link to the new one, and the content update never
  completed. With the change, all 27 files of a MediaBay content update went to the trash, and
  the Library Manager reports nothing left to install or update (issue 346)
- **msi (cost of a feature's children)**: `MsiGetFeatureCost()` with `MSICOSTTREE_CHILDREN`
  read the list of child features as features and followed arbitrary memory. The setup of
  Cubase 13 asks for two features this way and crashed before its first dialog (issue 324)
- **comdlg32 (folder picker)**: the dialog stays open when the folder that was typed does not
  exist. It reported "file does not exist" and returned the folder nevertheless; the Cubase hub
  then called it write-protected (issue 328)
- **pwrshsip, wintrust, msisip (signed PowerShell scripts)**: `WinVerifyTrust()` checks the
  Authenticode signature of `.ps1`, `.psm1` and `.psd1` files. Wine had no subject interface
  package for them, and Steinberg's `Setup.exe` stopped with "preinstall.ps1: not trusted". The
  new `pwrshsip.dll` finds the signature and verifies the hash; it does not create or remove
  signatures. For MSI packages the hash is still not checked, now with a `FIXME` that says so
  (issue 317)
- **secur32 (`DecryptMessage()`)**: for an incomplete message the function returns the right
  number of missing bytes (backport from Wine 11.6, Nikolay Sivov). Minimal Hub received only a
  part of the answer to its `oauth/token` request and waited for the rest forever
- **shell32, winemenubuilder (long path of a shortcut)**: `IShellLink::GetPath()` returns the
  long path unless `SLGP_SHORTPATH` or `SLGP_RAWPATH` asks for another form, and shortcuts are
  started with it. MSI writes the 8.3 name into a shortcut whose target is `[!file]`, and an
  application started that way saw the short name as its own path: the standalone versions of
  The Grand 3, HALion Sonic and Groove Agent SE stopped with "Skin file not found" (issue 320)
- **msvcrt (C++ exceptions on older threads)**: a thread that existed before
  `vcruntime140_1.dll` was loaded finds the handler of its first C++ exception. Its state read
  as 0 instead of -2, the search missed the catch block, and the process ended in
  `terminate()`. FL Studio loads the DLL from a worker thread, and the KORG ARP 2600 plug-in,
  which throws and catches an exception on the main thread, took it down. Upstream has the same
  change since Wine 11.20 (`86b80d02b66`)
- **vcruntime140 (`__C_specific_handler_noexcept()`)**: the handler of `noexcept` functions
  with `__try` blocks is implemented. With the stub, the first exception in such a function
  recursed until the stack was full, and the Steinberg Library Manager hung when the MediaBay
  installer started it (issue 316)
- **msacm32**: a process that exits no longer spins on an audio codec that cannot be closed,
  seen when FL Studio quits. Opening and closing a driver from several threads left freed
  entries in its list, and the exit retried the same entry forever; the lists are protected by
  a lock now, and the exit gives up on such an entry (issue 374). `acmDriverAdd()` with a
  driver name returns the driver it has added instead of an error
- **start**: a long URL no longer overwrites the stack. `start.exe` copied everything behind
  the last separator into a buffer of `MAX_PATH` characters without a check, so `start
  studiopro://…` with a login code of 430 characters crashed and the login never reached the
  application (issue 306)
- **winmm, winealsa, mmdevapi (MIDI devices after start-up)**: a MIDI device that is plugged in
  or switched on while an application runs is found without a restart. The devices are counted
  again on every query, a port that comes back gets its old number, and trailing devices that
  are gone are left out of the count. Applications are notified the way Windows does it, with
  device interface events that Ableton Live 12 waits for and a general device change message
  that JUCE uses (giang17/wine issue 7, issue 378)
- **mmdevapi, winealsa (audio devices with many channels)**: a device with more than 32
  channels no longer overruns a channel map of 32 entries; PipeWire's ALSA plug-in offers such
  devices. `GetSharedModeEnginePeriod()` returns `E_POINTER` for a NULL argument, which the
  built-in ASIO driver of Steinberg passes when a device cannot be opened
- **ws2_32 (network list)**: `WSALookupServiceBegin()`, `WSALookupServiceNext()` and
  `WSALookupServiceEnd()` list the connected networks (namespace `NS_NLA`). They were stubs;
  Chromium asks for the list at start, logged an error per process and treated the connection
  as unknown. Other namespaces still fail, now with `WSASERVICE_NOT_FOUND` (issue 282)
- **wmic, wbemprox (file versions)**: `wmic datafile where name="…" get Version /value` works:
  the `datafile` alias, the `WHERE` clause and `/value` (backport) were missing, and the output
  is ANSI text also when it goes into a pipe. The query looks only at the drive and the
  directory it names; it used to walk every drive, with `Z:` the whole file system of the host.
  Native Access reads the version of its daemon this way (issue 368)
- **ntdll (queue of `RtlWaitOnAddress()`)**: the lock of a wait queue spins for a moment before
  it yields, and there are 1024 queues with a better distribution instead of 256, so threads
  that wait for different addresses share a lock less often (three commits by Marc-Aurel Zent,
  upstream merge request 10829)
- **advapi32 (`CloseThreadWaitChainSession()`)**: the function is exported as a stub like its
  neighbours. The Grand 3 calls it on exit, and the missing export ended every run in a crash
  dialog (issue 321)

### Video and Media Foundation

- **Media Foundation video playback (mf, evr, winegstreamer)**: playing and scrubbing
  video on a DAW timeline exercises paths a straight play-to-the-end never reaches. The
  session asked for a new sample on *every* call of its delivery routine instead of one at
  a time, so a topology rebuild produced 5155 requests in one second and the samples piled
  up on a transform input that was not consuming yet, until the picture stopped; sample
  requests now run on a work queue of their own per stream. The renderer accepts samples
  that arrive while paused, the presenter reinstalls its allocator notification after an
  output type renegotiation and no longer pulls mixer output through a NULL mixer pointer
  during teardown, and the session is told when a scrub has been carried out. Together
  these fix seeking, looping, timeline jumps, playback stalling after 20-35 seconds,
  stuttering after a large seek, and a black picture after a window toggle in Fender
  Studio Pro 8. A presentation clock whose time source is replaced while it runs starts
  the new source at its current time, as Windows does (measured on Windows 10): Studio
  Pro installs its own time source right after each session start, and the video stayed
  black from the clip start on and after a loop wrap because that source was never started.
  The presenter rounds the wait for a sample that is not due yet up to whole milliseconds
  instead of down: a remainder under 1 ms became a zero wait, and it examined the same
  sample again and again until the clock moved on (18 000-181 000 passes for about 300
  frames of a 30 fps clip, 2 500-7 700 with the change, frame rate unchanged)
- **Source reader row order (mfreadwrite)**: with advanced video processing enabled, the
  source reader converts through the video processor MFT, which emits bottom-up RGB
  whenever its output type leaves `MF_MT_DEFAULT_STRIDE` open — correct for the standalone
  MFT, measured on Windows — while the reader's caller gets top-down samples from native
  and a media type without the stride, so it cannot learn otherwise. Fender Studio Pro 8's
  timeline thumbnails came out upside down. The reader now hands the processor a copy of
  the output type with the stride pinned, which the processor keeps for every later
  re-creation of its conversion pipeline (a stream change upstream, a new input type set
  through the exposed transform), and strips the stride again from the type it reports.
  The earlier form of this fix pinned the stride only for the duration of the
  `SetOutputType()` call, so the first re-negotiation fell back to bottom-up; a test now
  drives both re-negotiations through a decoder-plus-processor chain and checks the row
  order of the delivered samples (4 failures before, 0 after; the suite is otherwise
  unchanged at 3062 tests, 219 todo)
- **Video players that drive the H.264 decoder themselves (wined3d, d3d11, d2d1,
  winegstreamer)**: Cubase 15 does not render video through the EVR. It drives the H.264
  decoder MFT directly: it enumerates it, hands it a DXGI device manager, receives NV12
  Direct3D 11 textures, reads each frame back and draws it through a Direct2D effect of
  its own with a YCbCr-to-RGB pixel shader. Four things were missing for that: wined3d
  could allocate planar NV12 textures only in its Vulkan renderer (the OpenGL renderer now
  keeps one texture per plane and creates plane views on them); `CheckFormatSupport`
  never reported `D3D11_FORMAT_SUPPORT_CPU_LOCKABLE`, and the application polls that bit
  and does not upload a frame without it; `ID2D1DeviceContext::DrawImage` dropped every
  custom effect with "Unhandled effect" (effects with a single draw transform and bitmap
  inputs are now drawn through the application's pixel shader); and the decoder's pool of
  ten D3D samples ran empty, because the player decodes about twelve frames ahead and
  holds the sample of every frame in that window until it has been shown — thirteen at a
  time, fifteen around a restart (the pool now grows to 32 on demand). The decoder also
  returned every frame four inputs late: one held by `h264parse` until the next access
  unit starts, two kept by `nvh264dec` to pipeline decoding against display because the
  transform answered the latency query as not live, one by the DPB bookkeeping of
  GStreamer's H.264 decoder base class. The transform now reports itself as live, which
  drops the two pipelining frames and with them the decoder restart the player performed
  at every keyframe, where the picture went black for 0.7 s. Where neither NVDEC nor
  VA-API serves the H.264 MFT and gst-libav's `avdec_h264` decodes instead, the live
  answer also makes libav choose slice threading over frame threading, which returned the
  first frame seventeen inputs late with the sixteen threads Wine allows it; a single-slice
  stream then decodes on one thread (11 ms per 4K frame on a 16-thread desktop, still real
  time at 30 fps). The video window shows the picture in stop and play
- **ProRes video in Cubase and Nuendo (d2d1 bitmap formats)**: Steinberg decodes ProRes with
  its own `VideoCodec-Apple-ProRes.dll` on the CPU, uploads the v210 output into an
  `R10G10B10A2_UNORM` texture and converts it with a one-input Direct2D custom effect. At
  start-up the video engine asks `ID2D1DeviceContext::IsDxgiFormatSupported()` for the whole
  DXGI range and builds that path only when the 10-bit format gets a yes. Wine answered from
  a table of seven bitmap formats; Windows 10 accepts fifteen (measured for every format and
  alpha mode, with and without `D2D1_BITMAP_OPTIONS_TARGET`, in both architectures, test
  `test_dxgi_format_support`): `R10G10B10A2_UNORM`, `R8_UNORM`, `R8G8_UNORM` and
  `BC1`/`BC2`/`BC3_UNORM` are bitmap formats but not target formats, and `B8G8R8X8_UNORM` is
  not a target format either. With the no, the engine decoded the first frame of the Nuendo 15
  demo clip four times, dropped it and never asked for another: the player stayed black (the
  clip itself opens with eight seconds of black, so the first frame is not the evidence —
  the file position of the `.mov` handle during playback is). With the table from this
  branch the clip plays in Nuendo 15 and in Cubase 15, which ships the same codec
- **winegstreamer**: GStreamer plugins are loaded through its plugin scanner helper again
  instead of inside the application. Initialization has passed `--gst-disable-registry-fork`
  since 2010. The helper is a separate `gst-plugin-scanner` process started with fork and
  exec; with it disabled, every plugin whose file changed since the registry cache was
  written is loaded in-process by the first GStreamer user after a package update. Loading a plugin runs its class
  registration, and that is not free: the `openni2` plugin from gst-plugins-bad calls
  `openni::OpenNI::initialize()`, whose PrimeSense driver starts a thread that waits with
  `select()`. A process holding more than 1024 descriptors — Cubase 15 does once its video
  engine runs on `nvcodec` — then dies in glibc's `FD_SET` check with
  `bit out of range 0 - FD_SETSIZE`. With the helper, the plugin loads in the scanner, a
  crash there blacklists the plugin, and the application never sees it (measured with a
  forced full rescan: media source created, two streams, where the same run aborted before)
- **winegstreamer (caps of a decoder)**: no raw format is derived from the caps of a pad before
  the first frame has fixed them. The result was the same, but every video that was loaded
  printed a critical GStreamer assertion

### WinRT classes and prefix defaults (wine.inf)

- **winecfg (ProductName as in wine.inf)**: choosing a Windows version in winecfg wrote
  `ProductName` under `HKLM\Software\Microsoft\Windows NT\CurrentVersion` as
  `Microsoft Windows 10`, while wine.inf installs `Windows 10 Pro` and Windows 10 itself has
  no "Microsoft" prefix there (`Windows 10 Education`, measured on 22H2; the prefixed form is
  the WMI caption). Steinberg's setup bootstrapper (SetupBootstrapper 3.14.0.6526, shipped
  with Cubase 13.0.55 and MediaBay 1.3.100) gets Windows 8 from `Environment.OSVersion` (no `supportedOS` in its
  manifest) and lifts that to Windows 10 only if `ProductName` starts with "Windows 10" —
  so in a prefix whose version had been set in winecfg it rejected the operating system.
  winecfg now writes the wine.inf value for Windows 10 and no prefix from Vista on
  (Windows 7, Windows 8.1, Windows 11); Windows XP and 2000 keep it. A prefix that already
  carries the old value needs the version set once more in winecfg
- **wine.inf, winecfg (DisplayVersion, ReleaseId)**: `HKLM\Software\Microsoft\Windows
  NT\CurrentVersion` had neither value. Windows 10 22H2 (19045.6456) has `DisplayVersion`
  = `22H2` and `ReleaseId` = `2009`, both `REG_SZ`, in the 64-bit and the 32-bit view.
  wine.inf installs the two values (backport of f923f455557 from Proton, Paul Gofman, with
  `22H2` in place of Proton's `21H1` to go with build 19045), and winecfg writes them when
  the Windows version is changed: `22H2`/`2009` for Windows 10, `21H2`/`2009` for Windows 11
  (after public reports, not measured), none for the other versions. SoundFlow 6.2.4,
  which Pro Tools 2026.11 starts, asks for `DisplayVersion` through PowerShell
  (`Get-ItemProperty ... | Select-Object -ExpandProperty 'DisplayVersion'`) for a version
  text; the call now prints `22H2` like on Windows instead of failing. An existing prefix
  gets the values with its next update; in a prefix set to a version older than Windows 10
  that update adds them as well (as it does with `UBR`), until the version is set once more
  in winecfg (issue 718)
- **wintypes**: `RoResolveNamespace()` looks up the `.winmd` files in `system32\WinMetadata`
  (backport of 5542cd8541f and 03d18c456aa from Wine 11.19, with their tests). The stub
  returned `RO_E_METADATA_NAME_NOT_FOUND` for every namespace, and the .NET Framework resolves
  a Windows Runtime type through this call: Power BI Desktop 2.158 stopped at start-up with
  `Could not find Windows Runtime type 'Windows.Storage.StorageFile'` (WineHQ bug 57410, an
  empty main window and a 2x2 "Something went wrong" dialog). `StorageFile` resolves; the
  start then failed on `Windows.Storage.Streams.IInputStreamReference`, which no installed
  `.winmd` defined — the next entry
- **windows.*.winmd (widl, include)**: eight more Windows Runtime metadata files are generated
  and installed — Windows.Foundation, Windows.Foundation.Collections,
  Windows.Foundation.Metadata, Windows.Storage.Streams, Windows.Storage.FileProperties,
  Windows.Networking.Connectivity, Windows.UI.Core and Windows.UI.Xaml.Interop — and
  `windows.storage.fileproperties.idl` carries the content property classes (backport of
  13289668fd1 from Wine 11.11). widl writes only the types of one IDL into its `.winmd`, so of
  the Windows.* types the ten installed files refer to, 37 were defined in none of them; with
  eighteen files the set holds 381 type definitions instead of 202, and 31 references stay
  open (parameterized interfaces, which widl does not write, the Windows.Foundation.Metadata
  attribute classes, `EventRegistrationToken`, `AsyncStatus`, `Windows.UI.Input.PointerPoint`).
  widl itself needed three fixes to produce the files: the class column of the MethodImpl
  table was written with the index width of the table that the class index happened to name
  (backport of 8b963e98fe4 from Wine 11.17; `windows.networking.connectivity.winmd` had four
  rows 8 bytes wide and every table after them shifted), the contract attribute of a method
  is taken from the class (an interface without one crashed widl on `windows.foundation.idl`;
  from Tao Wen's change for Power BI Desktop, taowen/wine f2ca524b98f), and a property with a
  setter only is registered on the setter, as midlrt does (`ICoreWindow2.PointerPosition`
  crashed widl on `windows.ui.core.idl`). Power BI Desktop 2.158 resolves
  `Windows.Storage.StorageFile`, `Windows.Storage.FileProperties.StorageItemContentProperties`
  and `Windows.Foundation.Metadata.ApiInformation` from these files and starts without the
  `.winmd` of a Windows installation (measured on the devel branch, whose local NTLM sign-in
  it also needs); `Windows.System.Launcher` and `IStorageItemProperties` are still defined in
  no IDL
- **windows.security.authentication.web.core**: WebAuthenticationCoreManager
  implementation, for applications that probe the WinRT web-account API on startup
- **wpnapps**: `Windows.UI.Notifications.ToastNotificationManager` and `ToastNotification` as
  stubs (backport of the module from Wine 11.20 to 11.23: a3b13e4119a, 59416cf5848,
  1ffc0ab69ef, 843145ff044, 550275d7029, f343ca6085b, 6845d758102 and 35ac2ef6bc9, with its
  tests and `notificationactivationcallback.idl`, ef09b8f635f). Without the class
  `RoGetActivationFactory()` failed, and Pro Tools 2026.11 does not check that result: on
  every quit `DFW.dll` called `CreateToastNotifierWithId()` through the NULL factory, and
  Pro Tools ended with an access violation and its crash reporter (15 of 15 quits). With
  the stub notifier it quits in 2 s without a fault, 3 of 3. An existing prefix gets the two
  classes registered with its next update (issue 706)
- **windows.globalization**: `Windows.Globalization.Calendar` for the Gregorian calendar —
  every `ICalendar` field, `Add*` and `*AsString` method with 12- and 24-hour clocks, both
  factory interfaces and `ITimeZoneOnCalendar` with IANA time zone ids, mapped through the
  CLDR table onto the Windows time zone rules. The conformance test holds the behaviour
  measured on Windows 10: range 0001–9999 in local time, the day clamped when a month or
  year changes, daylight-saving gaps rejected by `put_Hour()` but skipped by `AddDays()`,
  and the current offset kept in a repeated hour. Other calendar systems return
  `E_NOTIMPL`, and time zone names come from the Windows time zone data instead of ICU
  ("W. Europe Daylight Time", "GMT+2"). Cubase 13 and 15 construct one in `headtracking.dll`
  at load time
- **No visual style by default (wine.inf)**: upstream activates the Light theme in every
  new prefix. This branch creates new prefixes with `ThemeActive=0`: the classic look with
  the win32u default colours (button face, menu and scroll bar 212 208 200), which is what
  Reaper's own dialogs look like on Linux. The theme stays installed and can be switched on
  in winecfg — see the note on the visual style above
- **Direct2D for JUCE 8.0.13+ (ntdll, wine.inf)**: JUCE 8.0.13 and later pick their
  renderer with `GetProcAddress(GetModuleHandleA("ntdll"), "wine_get_version") != nullptr`
  and fall back to GDI whenever that succeeds, which bypasses this entire stack — a JUCE
  plugin then never creates a device context and never gets a composition swapchain. This
  branch hides that one export inside the plug-in hosts, so those plugins take the Direct2D
  path again. **On by default for the DAWs listed in `wine.inf`**, off elsewhere — see the
  note above
- **OpenGL through GLX for vatSys (wine.inf)**: through EGL the NVIDIA driver serialises the
  OpenGL calls that touch an object (`glBindBufferBase`, `glDrawArrays` and others) over all
  threads of a process, shared contexts or not; through GLX they wait far less. A test
  without Wine made 7.4 M `glBindBufferBase` calls per second with one thread and 0.11 to 0.12 M
  per thread with four through EGL, on NVIDIA 580.196.07 and 620.73.04 alike (NVIDIA/egl-x11
  issue 53: the lock is in the driver, no change announced). vatSys draws each map window on
  a thread of its own with a Direct3D 11 device of its own; with traffic in four map windows
  all of them fall to 8.7 to 8.9 frames per second through EGL and run at 51.6 to 58.4
  through GLX, 58.2 with DXVK (issue 764). `wine.inf` (section `[GlxApps]`) therefore sets
  `UseEGL=N` under `HKCU\Software\Wine\AppDefaults\vatSys.exe\X11 Driver`; a value that is
  already set is kept, and `Y` brings EGL back. On an RTX 3080 (NVIDIA 620.85.2, Xwayland)
  vatSys ran through GLX for 450 s with the main map, a TCU and a ground window at 55.5 to
  59.0 frames per second per 30 s, the zoom tool included (giang17/wine issue 46). On Mesa
  (llvmpipe on Xvfb) both ways give the same picture and, with four map windows, the same
  rates (main map 54.9 and 55.7 through GLX, 53.1 through EGL, the others 57.2 to 58.7);
  with the main map alone GLX ran at 143 and 148 frames per second against 59.8 through EGL:
  the GLX path waits until the swap is done, which on Xvfb is at once, while the EGL path
  waits for the next frame itself (read from the code). Real Mesa hardware was not
  measured. Plug-in hosts keep EGL: REAPER with the editors of two JUCE plug-ins gave the
  same frame rates both ways and took more CPU through GLX (issue 764)
