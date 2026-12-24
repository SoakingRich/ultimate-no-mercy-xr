"""Bakes the VR menu's letters (assets/InterVariable.ttf, SIL Open Font License: assets/Inter_OFL.txt) into src/main/arcade_xr_font.h."""
import os
from PIL import Image, ImageDraw, ImageFont
R = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..')
out = ['// Made by tools/xr_font.py from assets/InterVariable.ttf (Inter, SIL Open Font License 1.1). Coverage bytes, characters 32-126.', '#pragma once', '#include <cstdint>',
       'struct XrGlyph { uint32_t at; int16_t w, h, x, y; float adv; };', 'struct XrFont { const XrGlyph* g; const uint8_t* px; int ascent; };']
for name, size, weight in (('small', 26, 550), ('body', 34, 600), ('title', 52, 750)):
    f = ImageFont.truetype(os.path.join(R, 'assets', 'InterVariable.ttf'), size); ax = f.get_variation_axes()
    f.set_variation_by_axes([weight if b'eight' in a['name'] or 'eight' in str(a['name']) else a['default'] for a in ax])
    px, gl = bytearray(), []
    for c in range(32, 127):
        x0, y0, x1, y1 = f.getbbox(chr(c)); w, h = max(0, x1 - x0), max(0, y1 - y0)
        if w and h:
            im = Image.new('L', (w, h)); ImageDraw.Draw(im).text((-x0, -y0), chr(c), font=f, fill=255); d = im.tobytes()
        else: w = h = 0; d = b''
        gl.append('{%d,%d,%d,%d,%d,%.2ff}' % (len(px), w, h, x0, y0, f.getlength(chr(c)))); px += d
    out.append('static const XrGlyph xrg_%s[95] = {%s};' % (name, ','.join(gl)))
    out.append('static const uint8_t xrp_%s[] = {' % name); out += [','.join(map(str, px[i:i + 64])) + ',' for i in range(0, len(px), 64)]; out.append('};')
    out.append('static const XrFont xrf_%s{xrg_%s, xrp_%s, %d};' % (name, name, name, f.getmetrics()[0]))
open(os.path.join(R, 'src', 'main', 'arcade_xr_font.h'), 'w', newline='\n').write('\n'.join(out) + '\n')
