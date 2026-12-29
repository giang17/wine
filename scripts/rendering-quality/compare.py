#!/usr/bin/env python3
# compare.py -- compares the pictures of render.exe with the ones of a reference system.
#   compare.py shapes reference.ppm picture.ppm [...]     pixels with a channel that differs by more than 16 / 64 of 255
#   compare.py text reference.ppm picture.ppm [...]       weight of the light and the dark text in percent of the reference,
#                                                         and pixels with a coloured fringe (the line in colour is left out)
import sys
W, H = 280, 240
BACK, INK = ((0x1b, 0x1f, 0x27), (0xf4, 0xf5, 0xf7)), ((0xe6, 0xe9, 0xef), (0x1b, 0x1f, 0x27))
def read(name):
    magic, size, top, px = open(name, "rb").read().split(b"\n", 3)
    assert magic == b"P6" and size.split() == [b"280", b"240"] and len(px) == W * H * 3, name
    return [px[i:i + 3] for i in range(0, len(px), 3)]
def text(pic):
    out = []
    for half in (0, 1):
        back, ink = BACK[half], INK[half]; weight = fringe = 0
        for p in pic[half * 120 * W:(half * 120 + 90) * W]:
            weight += abs(sum(k * (a - b) for k, a, b in zip((.2126, .7152, .0722), p, back)))
            cover = [(a - b) / (c - b) for a, b, c in zip(p, back, ink)]; fringe += max(cover) - min(cover) > 0.15
        out.append((weight, fringe))
    return out
kind, ref = sys.argv[1], read(sys.argv[2])
for name in sys.argv[2:] if kind == "text" else sys.argv[3:]:
    pic = read(name)
    if kind == "text":
        r, t = text(ref), text(pic)
        print(f"{name:42} light text {100 * t[0][0] / r[0][0]:5.1f} %  dark text {100 * t[1][0] / r[1][0]:5.1f} %  fringes {t[0][1]:5} {t[1][1]:5}")
    else:
        d = [max(abs(a - b) for a, b in zip(p, q)) for p, q in zip(ref, pic)]
        print(f"{name:42} >16: {sum(v > 16 for v in d):5}  >64: {sum(v > 64 for v in d):5}  largest {max(d):3}")
