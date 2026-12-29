# Rendering quality: the same picture on Wine, this fork and Windows

The programs behind "Rendering quality" in the main README.

| File | Purpose |
|---|---|
| `render.cpp` | Windows program that draws two pictures of 280x240 pixels with Direct2D and writes them as PPM |
| `compare.py` | counts the pixels that differ from the picture of another system |

Needed: MinGW-w64, Python 3, a TrueType font and, for the reference, a Windows installation.

```sh
x86_64-w64-mingw32-g++ -O2 -static -o render.exe render.cpp -ld2d1 -ldwrite -lwindowscodecs -lole32 -luuid
WINEPREFIX=~/.wine-a wine render.exe shapes shapes-a.ppm
WINEPREFIX=~/.wine-a wine render.exe text text-a.ppm OpenSans-Regular.ttf
./compare.py shapes shapes-windows.ppm shapes-a.ppm
./compare.py text text-windows.ppm text-a.ppm
```

- Use one prefix for each Wine build, a prefix that two builds share is updated by each of them.
- The program draws into an opaque WIC bitmap. It opens no window, so window manager and display have no part in the
  result. Antialiasing and text settings are the defaults of Direct2D and DirectWrite on that system.
- The font comes from a file, so every system draws the same glyphs. The main README uses Open Sans Regular 1.10.
- `text` prints the DirectWrite parameters. Windows 10 reports gamma 1.8, contrast 0.5 and ClearType level 1.

Pixels of `shapes` with a channel that differs from Windows 10 (19045, WARP) by more than 16 and more than 64 of 255,
on an NVIDIA RTX 2000 Ada:

| | more than 16 | more than 64 |
|---|---|---|
| Wine 11.0 | 8,405 | 6,597 |
| Wine 12.0-rc3 | 6,819 | 5,595 |
| this fork | 645 | 243 |

The 243 pixels are at the edges of the stripes in the lowest bar.

Weight of the text, that is the sum of the differences in brightness to the background, in percent of Windows 10:

| | light text | dark text | pixels with a coloured fringe |
|---|---|---|---|
| Wine 11.0 and this fork, new prefix | 83 % | 96 % | 0 |
| this fork, only `FontSmoothingType` 2 | 83 % | 96 % | 5,847 |
| this fork after `wine-font-setup.sh` | 98 % | 93 % | 5,994 |
| Windows 10 | 100 % | 100 % | 6,219 |

On Wine 11.0 and 12.0-rc3 `FontSmoothingType` 2 does not change the picture.

## The fruit of FL Studio

FL Studio 2026 (26.1.4, trial) with Settings > About open, in copies of one prefix, on Xvfb (llvmpipe) with `kwin_x11`. The
settings window is dragged by its title bar, six times 400 pixels to the right and back, and the screen is captured 60 times a
second for 12 seconds. Left of the settings window lies the main window, which stands still. There each frame is
compared with the still picture: the fruit and its shadow are one connected patch of changed pixels, and a patch of 30 pixels
or more that is not connected with it counts as a rest of an earlier picture. Rests over the settings window are not counted.

| | frames with rests |
|---|---|
| Wine 12.0-rc3 | 79 of 720, 50 of 720 |
| this fork, `d2d1-dcomp-11.0` | 0 of 720, 0 of 696 |
| this fork, `d2d1-dcomp-12.0-rc3` | 1 of 720, 2 of 720, 1 of 720 |

At rest, at rest while another window draws 60 times a second, and in ten changes between two tabs, no frame showed an
incomplete fruit on Wine 12.0-rc3 and on `d2d1-dcomp-12.0-rc3`. The fruit swings while the window is dragged; that is FL
Studio's own animation. FL Studio 2026 stops on unmodified Wine 11.0 at its signature check, which Wine 11.21 corrected.
