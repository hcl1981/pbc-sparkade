#!/usr/bin/env python3
"""Turns the frames tools/host saves (*.ppm) into PNGs.

    tools/shot.py a.ppm b.ppm ...                one PNG per frame, beside it
    tools/shot.py --sheet out.png a.ppm b.ppm    all in one picture, side by side
    --corners    marks red what the panel's round corners hide (radius 42);
                 nothing that matters may be red
    --zoom 2     enlarge
"""
import sys
from PIL import Image

R = 42


def hidden(x, y, w=240, h=280):
    cx = R if x < R else (w - 1 - R if x > w - 1 - R else None)
    cy = R if y < R else (h - 1 - R if y > h - 1 - R else None)
    return cx is not None and cy is not None and (x - cx) ** 2 + (y - cy) ** 2 > R * R


def load(path, corners):
    im = Image.open(path).convert('RGB')
    if corners:
        px = im.load()
        for y in range(im.height):
            for x in range(im.width):
                if hidden(x, y):
                    r, g, b = px[x, y]
                    px[x, y] = (min(255, 150 + r // 3), g // 4, b // 4)
    return im


if __name__ == '__main__':
    a = sys.argv[1:]
    corners = '--corners' in a
    zoom = int(a[a.index('--zoom') + 1]) if '--zoom' in a else 1
    sheet = a[a.index('--sheet') + 1] if '--sheet' in a else None
    skip = {'--corners', '--zoom', '--sheet', sheet, str(zoom) if '--zoom' in a else None}
    files = [f for f in a if f not in skip]
    ims = [load(f, corners) for f in files]
    if zoom > 1:
        ims = [i.resize((i.width * zoom, i.height * zoom), Image.NEAREST) for i in ims]
    if sheet:
        gap = 6
        out = Image.new('RGB', (sum(i.width for i in ims) + gap * (len(ims) - 1), max(i.height for i in ims)), (40, 40, 40))
        x = 0
        for i in ims:
            out.paste(i, (x, 0))
            x += i.width + gap
        out.save(sheet)
        print(sheet)
    else:
        for f, i in zip(files, ims):
            o = f.rsplit('.', 1)[0] + '.png'
            i.save(o)
            print(o)
