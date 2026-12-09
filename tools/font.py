#!/usr/bin/env python3
"""Makes src/sp_font_data.h: four sizes of Lato Black as 4-bit coverage.

    python3 tools/font.py

Lato is under the SIL Open Font License (see LICENSE.lato); only the drawn
glyphs go into the firmware. Needs Pillow and the Lato files of the system
(fonts-lato)."""
import os
from PIL import Image, ImageDraw, ImageFont

HERE = os.path.dirname(os.path.abspath(__file__))
LATO = '/usr/share/fonts/truetype/lato/'
ASCII = ''.join(chr(c) for c in range(32, 127))
FONTS = [            # name, file, size in pixels, letters
    ('s', 'Lato-Black.ttf', 10, ASCII),
    ('m', 'Lato-Black.ttf', 14, ASCII),
    ('l', 'Lato-BlackItalic.ttf', 22, ASCII),
    ('n', 'Lato-Black.ttf', 30, ' 0123456789.:-+x%,smRINGSTEPWAVL/'),
]

out = ['/* sp_font_data.h -- Lato Black, drawn by tools/font.py; do not edit */',
       'typedef struct { uint16_t off; uint8_t w, h; int8_t ox, oy; uint8_t adv; } sp_glyph_t;',
       'typedef struct { const sp_glyph_t *g; const uint8_t *data; const char *chars; uint8_t n, height, base; } sp_font_t;']
for name, file, size, chars in FONTS:
    f = ImageFont.truetype(LATO + file, size)
    asc, desc = f.getmetrics()
    data = bytearray()
    glyphs = []
    for ch in chars:
        adv = round(f.getlength(ch))
        box = f.getbbox(ch)                       # relative to the origin at the top of the ascent
        if not box or box[2] <= box[0] or box[3] <= box[1]:
            glyphs.append((0, 0, 0, 0, 0, adv))
            continue
        w, h = box[2] - box[0], box[3] - box[1]
        im = Image.new('L', (w, h), 0)
        ImageDraw.Draw(im).text((-box[0], -box[1]), ch, font=f, fill=255)
        px = im.tobytes()
        off = len(data)
        for y in range(h):
            row = [min(15, (px[y * w + x] + 8) // 17) for x in range(w)]
            if len(row) & 1:
                row.append(0)
            for x in range(0, len(row), 2):
                data.append(row[x] << 4 | row[x + 1])
        glyphs.append((off, w, h, box[0], box[1], adv))
    assert len(data) < 65536, (name, len(data))
    out.append('static const uint8_t font_%s_data[%d] = {' % (name, len(data)))
    for i in range(0, len(data), 24):
        out.append('    ' + ','.join(str(b) for b in data[i:i + 24]) + ',')
    out.append('};')
    out.append('static const sp_glyph_t font_%s_g[%d] = {' % (name, len(glyphs)))
    for g in glyphs:
        out.append('    {%d, %d, %d, %d, %d, %d},' % g)
    out.append('};')
    esc = chars.replace('\\', '\\\\').replace('"', '\\"')
    out.append('static const sp_font_t font_%s = { font_%s_g, font_%s_data, "%s", %d, %d, %d };'
               % (name, name, name, esc if chars != ASCII else '', len(chars), asc + desc, asc))
    print(name, file, size, 'px:', len(data), 'bytes, line', asc + desc)
out.append('static const sp_font_t *const sp_fonts[4] = { &font_s, &font_m, &font_l, &font_n };')
open(os.path.join(HERE, '..', 'src', 'sp_font_data.h'), 'w').write('\n'.join(out) + '\n')
