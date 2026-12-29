# Wine Font Setup Guide

Fonts a Wine prefix needs for plugin GUIs: correct Unicode symbol rendering
(Serum 2 rating stars, menu arrows) and no crashes from plugins that expect
system font files to exist.

**[wine-font-setup.sh](../scripts/wine-font-setup.sh)** does the routine part — MS Core Fonts,
the symbol fallback fonts with their FontLink entries, this branch's text
rendering switches, and the system UI font once Segoe UI is in the prefix — and
`--check` reports without changing anything:

```bash
scripts/wine-font-setup.sh --prefix ~/.wine
scripts/wine-font-setup.sh --prefix ~/.wine --check
scripts/wine-font-setup.sh --prefix ~/.wine --segoe-from /path/to/Windows/Fonts
```

Release builds newer than `build-11.0-1693-g68fff8c164` have the script in `bin/`, where it uses the
Wine next to it. In the source tree it uses the `wine` of `PATH`; name another one with `--wine`.

The last form also installs Segoe UI, and Malgun Gothic for FL Studio's flat sign,
from a copy you provide (section 2b).

This guide explains what the script sets and why, shows the manual commands, and
covers the one thing it deliberately leaves out (the Serum 2 tooltip font).

## Prerequisites

Required font files on the host:
- `DejaVuSans.ttf` — `/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf`
- `NotoSansSymbols2-Regular.ttf` — `/usr/share/fonts/truetype/noto/NotoSansSymbols2-Regular.ttf`
- **MS Core Fonts** (Arial, Verdana, Times New Roman, ...) — `/usr/share/fonts/truetype/msttcorefonts/`

If not present:
```bash
sudo apt install fonts-dejavu-core fonts-noto-core ttf-mscorefonts-installer
```

The script locates them through fontconfig, so other distribution paths work too.

The MS Core Fonts are the one item that cannot be packaged everywhere: the
licence allows redistribution only as the original, unmodified installers, so
Fedora has no package for them and cannot have one. See
[Where the MS Core Fonts cannot be packaged](#where-the-ms-core-fonts-cannot-be-packaged)
for what the script does there instead.

## 0. MS Core Fonts (Arial, Verdana, etc.) — plugin stability

**Problem (discovered 2026-04-03):** some plugins ship their own D3D9/OpenGL rendering
engine (`engine_x64.dll`) that loads fonts directly by file path from
`C:\windows\Fonts\` during DLL initialisation. If the expected font file is missing,
the engine returns a NULL font object and crashes immediately with an access violation
(`c0000005`) before any rendering occurs. The plugin reports as "failed to initialize"
with no useful error message.

**Known affected plugin:** FL Studio "Fruity Delay 3" — `engine_x64.dll` checks for
`Arialbd.ttf` (Arial Bold) and `Verdana.ttf` with `PathFileExistsW` and `CreateFileW`,
direct file system access rather than GDI/DWrite enumeration. The files must physically
exist in the prefix' Fonts directory.

**Important:** Wine does not auto-register fonts from the Fonts directory into the
registry, and `wineboot -u` does not pick them up either. Programs using GDI font APIs
need the registry entries.

### Fix

```bash
# 1. Copy the MS Core Fonts into the prefix:
cp /usr/share/fonts/truetype/msttcorefonts/*.ttf ~/.wine/drive_c/windows/Fonts/

# 2. Register them for GDI/DWrite:
for f in /usr/share/fonts/truetype/msttcorefonts/*.ttf; do
  name=$(basename "$f" .ttf)
  wine reg add "HKLM\\Software\\Microsoft\\Windows NT\\CurrentVersion\\Fonts" \
    /v "$name (TrueType)" /t REG_SZ /d "$(basename "$f")" /f 2>/dev/null
done
```

### Where the MS Core Fonts cannot be packaged

On a distribution without an msttcorefonts package the absence shows up as two
separate failures, and they need two separate answers.

| | What breaks | What fixes it |
|---|---|---|
| **By path** | `PathFileExistsW(C:\windows\Fonts\Arialbd.ttf)` returns 0, the plugin crashes in its own engine | any parseable TTF at that path |
| **By name** | `FindFamilyName("Arial")` misses; JUCE 5-7 then take family 0 of the collection, Steinberg's framework dereferences NULL | an entry in the GDI `FontSubstitutes` key |

The second one is not fixed by the first. The value name in the `Fonts` key is
not the family: `load_registry_fonts()` hands the path to `add_font_resource()`
and win32u reads the family out of the file, so a Liberation face copied to
`arial.ttf` is registered as *Liberation Sans*. Only the substitute key makes
*Arial* resolvable — for GDI, and for this branch's dwrite, which looks a missing
family up there (`dlls/dwrite/font.c`, `collection_find_substitute_family()`).

`wine-font-setup.sh` applies both when the genuine fonts are not on the host:
Liberation Sans, Serif and Mono under the Arial, Times New Roman and Courier New
file names (those three are metric compatible, so line breaks and dialog layouts
do not move), DejaVu for the rest, plus the matching substitute entries.
Measured on a prefix with no MS Core Fonts (2026-09-21): before, four of the
families report `exists=0`; afterwards all of them resolve to their stand-in.

Two things the stand-ins deliberately leave alone. The symbol faces (Webdings,
Wingdings) — pointing them at a Latin face draws letters where the application
asked for symbols, and Wine ships its own anyway. And Tahoma, which Wine also
ships and which the FontLink chain of section 1 is keyed on.

**Registering the stand-ins is not optional.** A file that only sits in the Fonts
directory satisfies `PathFileExistsW`, but Wine drops the host copy of the same
face over it and never loads the prefix one, so the family disappears from the
collection: measured 2026-09-21, Liberation Serif and Liberation Mono gone and
`Times New Roman` resolving to Tahoma, the system message font dwrite falls back
to.

For the genuine files there is `--winetricks`, which runs `winetricks -q
corefonts`. It is opt-in because it downloads them and accepts the Microsoft
EULA on the caller's behalf, and because the download is the fragile part — it
goes to third party mirrors with the checksums pinned inside winetricks, and the
local downloader is in the path too (a snap confined `aria2c` cannot write to
`~/.cache/winetricks`; `WINETRICKS_DOWNLOADER=curl` gets around that). The step
runs before the FontLink entries of section 1 on purpose: winetricks starts wine
several times, and a start whose code page does not match the record under
`HKCU\Software\Wine\Fonts\Codepages` makes Wine rewrite the SystemLink key
with its own defaults.

Neither route covers **Segoe UI** — there is no package and no winetricks verb
for it. Section 2b describes what depends on it and how `--segoe-from` installs it.
While the family is missing, the script points it at Wine's Tahoma in the
`FontSubstitutes` key, so that a lookup by name succeeds: TX16Wx throws on a miss and
leaves its editor empty (giang17/wine issue 53). Tahoma runs as wide as Segoe UI (0.999
of its width over four interface strings). A later run with the genuine family in the
prefix removes the entry, because the font enumeration of GDI follows it before it looks
for the family, and the system UI font would stay at Tahoma. The entry does not replace
the genuine family for Cubase 15 and Nuendo 15; that was not tested.

### Consolas

Consolas is not one of the MS Core Fonts, so a prefix with the complete set still
lacks it. iZotope Neutron 3 and Neutron 4.3.0 crash while opening their window then, with
a read at address `0x10` right after a failed lookup of `C:\windows\Fonts\Consolas.ttf`
(Neutron 3: giang17/wine issue 51; Neutron 4.3.0, which goes through the values under the
`Fonts` key first: WineHQ bug 50847 comment 9). Neutron 4.6.0 (reported in the same issue)
and Neutron 5 Elements 5.3.0 open without Consolas.

`wine-font-setup.sh` copies DejaVu Sans Mono to `C:\windows\Fonts\Consolas.ttf`,
registers it as `Consolas (TrueType)` and adds the family substitute `Consolas` ->
`DejaVu Sans Mono`. It does nothing when `Consolas (TrueType)` is already registered.
For the genuine font:

```bash
WINEPREFIX=~/.wine winetricks consolas
```

This also works after the stand-in: winetricks points the same value at its own
`consola.ttf`, and the substitute is consulted only while no Consolas family is
installed.

### Debugging font-related plugin crashes

If a plugin fails to initialise with no error message, check for missing fonts:

```bash
# Run with relay trace, filter for the plugin's thread:
WINEDEBUG=+relay,+loaddll,+seh wine "/path/to/DAW.exe" 2>&1 | tee /tmp/debug.log

# After the crash, look for PathFileExistsW/CreateFileW calls to Fonts/:
grep "PathFileExistsW\|CreateFileW.*Fonts" /tmp/debug.log | grep "retval=00000000\|retval=fffff"
```

Signs of a font-related crash:
- `PathFileExistsW(... L"C:/windows/Fonts/SomeFont.ttf")` returning 0
- `CreateFileW(... L"C:\\windows\\Fonts\\SomeFont.ttf")` returning `ffffffffffffffff`
- Followed immediately by `EXCEPTION_ACCESS_VIOLATION` with `info[1]` near 0x00 (NULL+offset)

### Which font is the application actually using?

The section above finds a *missing* font file. This one answers the other
question: the application starts, but is it drawing with the typeface you
expect — and does anything on screen fall back to a substitute?

```bash
WINEDEBUG=+font,+dwrite wine "/path/to/App.exe" 2>&1 | tee /tmp/font.log
```

Three greps carry the answer:

```bash
# 1. Faces the application loaded from its own resources (no file path):
grep 'insert_face_in_family_list.*from (null)' /tmp/font.log

# 2. Every family DirectWrite was asked for:
grep FindFamilyName /tmp/font.log \
    | sed -E 's/.*FindFamilyName [0-9A-F]+, (L"[^"]*").*/\1/' | sort | uniq -c

# 3. Families actually selected through GDI:
grep 'font_SelectFont L"' /tmp/font.log \
    | sed -E 's/.*SelectFont (L"[^"]*").*/\1/' | sort | uniq -c
```

A lookup in (2) succeeded when — and only when — a `GetFontFamily` follows it
immediately: `create_matching_font()` in `dlls/dwrite/analyzer.c` returns
`E_FAIL` directly after `FindFamilyName` when the family does not exist, so a
lookup *without* a following `GetFontFamily` is a miss. If (2) lists nothing but
the family the application asked for, the fallback path was never entered and no
font is missing. A second, unrelated family name appearing there is the fallback
stepping in — that is what a font setup problem looks like from the log.

Two warnings in that log read like causes and are not:

- `warn:dwrite:factory_create_system_fontset Failed to add font file, hr 0x88985003`
  — registry entries under the Fonts key that hold a bare file name instead of a
  path. DirectWrite expands those to `C:\windows\fonts\<name>`
  (`dlls/dwrite/main.c`), which is not where Wine keeps its own bitmap fonts.
  They are `.fon` files DirectWrite cannot use anyway.
- Hundreds of `warn:font:... unable to parse font, falling back to FreeType`
  for `.fon` files — Wine parses those on every start, in every prefix.

## 1. Symbol fallback fonts and GDI FontLink

Serum 2's rating stars (U+2B50 range) and menu arrows are drawn through two different
paths: the VSTGUI interface goes through DirectWrite, where this branch's fallback
mapping for Miscellaneous Symbols and Arrows (U+2B00-2BFF, commit `31a86766fe5`) finds a
symbol font by itself; the native Win32 menus go through GDI, which resolves missing
glyphs through the `FontLink\SystemLink` registry chain of the menu font, Tahoma. That
chain needs the fallback fonts in the prefix and two registry entries.

```bash
# Fonts into the prefix (GDI reads them from here):
cp /usr/share/fonts/truetype/dejavu/DejaVuSans.ttf ~/.wine/drive_c/windows/Fonts/
cp /usr/share/fonts/truetype/noto/NotoSansSymbols2-Regular.ttf ~/.wine/drive_c/windows/Fonts/

# ... and under the Fonts key. A build of this branch from 2026-12-17 on lists
# the files of the Fonts directory in DirectWrite by itself; before that
# DirectWrite listed its system fonts from the key alone, Wine dropped the host
# copies of both faces over the files above, and without the two values the
# family Noto Sans Symbols2 was gone for DirectWrite:
wine reg add "HKLM\\SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Fonts" \
  /v "DejaVuSans (TrueType)" /t REG_SZ /d "DejaVuSans.ttf" /f
wine reg add "HKLM\\SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Fonts" \
  /v "NotoSansSymbols2-Regular (TrueType)" /t REG_SZ /d "NotoSansSymbols2-Regular.ttf" /f

# Tahoma (menu font) -> DejaVu Sans (arrows) + Noto Sans Symbols2 (stars),
# placed BEFORE Wine's standard CJK fallbacks so they are tried first:
wine reg add \
  "HKLM\\SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\FontLink\\SystemLink" \
  /v "Tahoma" /t REG_MULTI_SZ \
  /d "DejaVuSans.ttf,DejaVu Sans\0NotoSansSymbols2-Regular.ttf,Noto Sans Symbols2\0MSGOTHIC.TTC,MS UI Gothic\0MINGLIU.TTC,PMingLiU\0SIMSUN.TTC,SimSun\0GULIM.TTC,Gulim\0YUGOTHM.TTC,Yu Gothic UI\0MSJH.TTC,Microsoft JhengHei UI\0MSYH.TTC,Microsoft YaHei UI\0MALGUN.TTF,Malgun Gothic\0SEGUISYM.TTF,Segoe UI Symbol" /f

# DejaVu Sans itself -> Noto Sans Symbols2 (for the symbols it lacks):
wine reg add \
  "HKLM\\SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\FontLink\\SystemLink" \
  /v "DejaVu Sans" /t REG_MULTI_SZ \
  /d "NotoSansSymbols2-Regular.ttf,Noto Sans Symbols2" /f
```

> **The entries can be reset by Wine itself.** `win32u` rewrites the `SystemLink`
> chain with its own defaults whenever the codepage record it keeps under
> `HKCU\Software\Wine\Fonts\Codepages` does not match the running process
> (`update_codepage()` in `dlls/win32u/font.c`) — in a fresh prefix, after a locale
> change, and it was observed here after a `wineboot -u` on 2026-04-03. The code page
> follows `LC_CTYPE`, so a single Wine process started under `LC_ALL=C` (or `LANG=en_US`
> on a `de_DE` desktop) is enough: it records `1252,437`, the next process records
> `1252,850` again, and each rewrite drops the entries (measured 2026-09-02 in a scratch
> prefix; the culprits here were measurement scripts exporting `LC_ALL=C` for `awk`).
> Since 2026-09-02 this branch therefore carries the two entries in win32u's own
> defaults (`system_link_tahoma_symbols_non_cjk`), so the rewrite keeps them. On stock
> Wine the stars revert to tofu boxes; `wine-font-setup.sh --check` tells whether the
> entries are still in place, and re-running the script restores them, it is
> idempotent.

### BarlowSemiCondensed — no manual copying needed

Older guides had BarlowSemiCondensed copied to `~/.local/share/fonts/` by hand (the
"Serum 2 font fix" in yabridge guides). Since commit `5ade4a26d7d` (`dwrite: Implement
IDWriteFontSet::GetMatchingFonts`) this is not necessary: Wine finds the font in Serum 2's
skin folder (`Skins/Default/Fonts/`) through VSTGUI's custom font collection. Verified
with the fonts deleted from `~/.local/share/fonts/` — Serum 2 still displays them.

### BitPDisp-10 tooltip font (Serum 2)

Serum 2 draws its tooltips in the proprietary bitmap font `BitPDisp-10`, which the
Windows installer provides and a manual installation lacks. Without it DirectWrite falls
back to Tahoma, pixelated and aliased. The setup script leaves this one out on purpose:
it is a renamed substitute, not a font the prefix is missing. Workaround — DejaVu Sans
Mono with the family name changed:

```bash
# 1. Generate the font (needs python3-fonttools):
python3 -c "
from fontTools.ttLib import TTFont
font = TTFont('/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf')
for rec in font['name'].names:
    if rec.nameID in (1, 4, 6):  # Family, Full, PostScript
        rec.string = 'BitPDisp-10'
font.save('/tmp/BitPDisp-10.ttf')
"

# 2. Into Serum 2's skin fonts folder (VSTGUI custom collection):
SKIN_FONTS="$HOME/.wine/drive_c/users/$USER/Documents/Xfer/Serum 2 Presets/Skins/Default/Fonts"
cp /tmp/BitPDisp-10.ttf "$SKIN_FONTS/BitPDisp-10.ttf"

# 3. And into fontconfig (DirectWrite's system collection):
cp /tmp/BitPDisp-10.ttf ~/.local/share/fonts/BitPDisp-10.ttf
fc-cache -f
```

## 2. Text rendering switches

The subpixel, linear-blend, outline and enhanced-contrast switches of this branch are
registry values read once at startup and therefore live in the prefix; the script sets
them, and `--contrast N` picks the enhanced-contrast value. What each does, with the
measurements, is in `PATCHES.md` under *Font Setup*.

## 2b. System UI font: Segoe UI 9pt instead of Wine's Tahoma

Menus, dialogs, captions and status bars of every application in the prefix —
plain Win32, Qt (Dorico 5, the Cubase dialogs), VSTGUI popups — draw with the six
LOGFONTs under `HKCU\Control Panel\Desktop\WindowMetrics`. Wine's defaults name
Tahoma 8pt, derived from `DEFAULT_GUI_FONT` (`MS Shell Dlg` → Tahoma), and in a
prefix that never got the real Tahoma that is Wine's own clone,
`share/wine/fonts/tahoma.ttf`. Its outlines were never drawn for 11–12 px; with the
outline switch of section 2 the interface text therefore looks cramped (Dorico 5,
2026-09-08: the letterforms of the menu text match the clone, not Segoe UI, and the
process had `tahoma.ttf` mapped). Windows 10 reports Segoe UI 9pt for all six.

`wine-font-setup.sh` switches the six values once the Segoe UI family is in the
prefix (the check reports it); without the family it leaves them alone, since GDI
would fall back to the clone anyway. `--no-uifont` skips the step.

The family itself is proprietary, so the script does not fetch it.
`--segoe-from DIR` copies `segoeui*.ttf` and `segui*.ttf` from a directory you
provide — `C:\Windows\Fonts` of a Windows installation you are licensed to use —
registers them under their full names and then switches the six values in the same
run. Steinberg's Cubase 15 and Nuendo 15 need the family regardless of the UI font:
their framework looks Segoe UI up in the DirectWrite system collection and crashes
in `hubservice.dll` when it is missing
([Steinberg setup guide](steinberg-setup-guide.md)).

From the same directory `--segoe-from` takes `malgun.ttf` (Malgun Gothic) when it is
there, and `--check` reports whether the prefix has it. FL Studio 2026 needs that file
for the flat sign (♭, U+266D) in the chord names of the piano roll's chord progression
tool. FL draws that text with its own font code, not through DirectWrite or GDI, and
opens the fonts by file name: `C:\windows\Fonts\segoeui.ttf` for the interface, and
for a glyph that file lacks a fixed list of further files — `msyh.ttc`, `malgun.ttf`,
`batang.ttc`, `msgothic.ttc`, `arial.ttf`, `tahoma.ttf`, `seguiemj.ttf`. Segoe UI has
no flat sign, on Windows 10 `malgun.ttf` is the first file of that list that has one,
and a Wine prefix has none of them, so every flat shows as a box. Font substitutes,
fontconfig aliases and Wine's DirectWrite fallback are not on that path. Measured
2026-11-17 with FL Studio 26.1.7: genuine `segoeui.ttf` alone shows ♯ and boxes for
♭, with genuine `malgun.ttf` added both symbols render (wine-dev issue 618).
`msgothic.ttc` (MS Gothic) has ♭ as well; the script does not copy it.

The six values by hand:

```bash
# LOGFONTW, 92 bytes: height -12 (9pt at 96 dpi), weight 400, DEFAULT_CHARSET, face "Segoe UI"
LF=f4ffffff0000000000000000000000009001000000000001000000005300650067006f006500200055004900000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000
for v in CaptionFont SmCaptionFont MenuFont StatusFont MessageFont IconFont; do
    wine reg add 'HKCU\Control Panel\Desktop\WindowMetrics' /v $v /t REG_BINARY /d $LF /f
done
```

The height is stored at the prefix' system DPI (`LogPixels`): -12 at 96 dpi, -15 at
120 dpi; a positive value means points (older prefixes carry `08000000` = 8pt).
Applications read the metrics when they start — restart them, the wineserver can
stay. Wine's own default is the same blob with `f5ffffff` (-11 = 8pt) and the face
`Tahoma`; the registry backup the script writes (`user.reg.bak-<stamp>`) holds the
previous values.

## 3. Verification

```bash
scripts/wine-font-setup.sh --prefix ~/.wine --check

# or by hand:
wine reg query "HKLM\\SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\FontLink\\SystemLink" /v "Tahoma"
wine reg query "HKLM\\SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\FontLink\\SystemLink" /v "DejaVu Sans"
ls -la ~/.wine/drive_c/windows/Fonts/{DejaVuSans,NotoSansSymbols2}*.ttf
fc-list | grep -i "noto.*symbol"
```

## 4. Testing

Start Serum 2 in Reaper and check:

1. Preset Browser → RATING column: stars instead of tofu boxes
2. Rating dropdown "(any rating)" → stars in the list
3. MENU button → "Note Exp.: XYZ → Macro 1, 2, 3": arrows instead of tofu

## Rollback

```bash
wine reg delete "HKLM\\SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\FontLink\\SystemLink" /v "Tahoma" /f
wine reg delete "HKLM\\SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\FontLink\\SystemLink" /v "DejaVu Sans" /f
rm -f ~/.wine/drive_c/windows/Fonts/DejaVuSans.ttf ~/.wine/drive_c/windows/Fonts/NotoSansSymbols2-Regular.ttf
wine reg delete "HKLM\\SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Fonts" /v "DejaVuSans (TrueType)" /f
wine reg delete "HKLM\\SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Fonts" /v "NotoSansSymbols2-Regular (TrueType)" /f

# system UI font back to Wine's default (Tahoma 8pt), or restore user.reg.bak-<stamp>
LF=f5ffffff0000000000000000000000009001000000000001000000005400610068006f006d00610000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000
for v in CaptionFont SmCaptionFont MenuFont StatusFont MessageFont IconFont; do
    wine reg add 'HKCU\Control Panel\Desktop\WindowMetrics' /v $v /t REG_BINARY /d $LF /f
done
```

**Summary:** six rendering paths, six separate fixes:

| Path | Font | Fix |
|------|------|-----|
| Direct file access (plugin engines) | Arial, Verdana, ... | MS Core Fonts into `Fonts/` + registry |
| DWrite/D2D1 (VSTGUI GUI) | BarlowSemiCondensed, symbols | `analyzer.c` fallback mapping U+2B00-2BFF (in the branch) |
| GDI (native Win32 menus) | Tahoma → DejaVu Sans | FontLink registry → Noto Sans Symbols2 |
| Serum 2 tooltips | BitPDisp-10 (proprietary) | DejaVu Sans Mono with a renamed family |
| System UI font (menus, dialogs — Win32, Qt, VSTGUI) | Tahoma 8pt = Wine's clone | `WindowMetrics` → Segoe UI 9pt once the family is in the prefix (2b) |
| FL Studio 2026 own font code (files opened by name) | `segoeui.ttf`, then `malgun.ttf` and further files | genuine `malgun.ttf` into `Fonts/` via `--segoe-from` (2b) |
