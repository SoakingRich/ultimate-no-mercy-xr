"""Draws docs/images/controls.svg, the picture of the Touch controllers in the README: xr_controls.py <out.svg>"""
import sys
from xml.sax.saxutils import escape as E
INK, DIM, LINE, CARD, BACK, RED, KEY = '#f2f4f8', '#aeb6c6', '#66708a', '#232839', '#141826', '#ff5a5f', '#ffffff'
o = []
def box(x, y, w, h, r, f=CARD, s=LINE, t=3, more=''): o.append(f'<rect x="{x}" y="{y}" width="{w}" height="{h}" rx="{r}" fill="{f}" stroke="{s}" stroke-width="{t}" {more}/>')
def disc(x, y, r, f=CARD, s=LINE, t=3): o.append(f'<circle cx="{x}" cy="{y}" r="{r}" fill="{f}" stroke="{s}" stroke-width="{t}"/>')
def text(x, y, s, size=22, c=INK, a='start', b=400): o.append(f'<text x="{x}" y="{y}" font-size="{size}" fill="{c}" text-anchor="{a}" font-weight="{b}">{E(s)}</text>')
def label(px, py, side, y, key, lines):
    """a control at px, py; its words on the left (0) or the right (1) at height y"""
    e, a, d = (390, 'end', -14) if side == 0 else (1010, 'start', 14)
    k = e + (40 if side == 0 else -40)
    o.append(f'<path d="M{px} {py} L{k} {y} L{e} {y}" fill="none" stroke="{RED}" stroke-width="2.5"/>'); disc(px, py, 6, RED, RED, 0)
    text(e + d, y + 2, key, 25, KEY, a, 700)
    for i, l in enumerate(lines): text(e + d, y + 32 + 27 * i, l, 21, DIM, a)
W, H = 1400, 860
box(0, 0, W, H, 28, BACK, BACK, 0)
text(W / 2, 58, 'Controls', 36, INK, 'middle', 700)
cy = 400
for h, x in ((0, 575), (1, 825)):
    d = 1 if h else -1
    box(x - 46 - d * 8, cy - 212, 92, 84, 28)                                # trigger
    o.append(f'<path d="M{x-46} {cy+10} L{x-40+d*-16} {cy+290} Q{x-d*16} {cy+336} {x+40-d*16} {cy+290} L{x+46} {cy+10} Z" fill="{CARD}" stroke="{LINE}" stroke-width="3" stroke-linejoin="round"/>')
    disc(x, cy - 50, 112)                                                    # face
    box(x - d * 42 - 11, cy + 78, 22, 92, 11, LINE, INK, 2)                  # grip
    disc(x - d * 40, cy - 76, 40, BACK, INK); disc(x - d * 40, cy - 76, 22, LINE, INK, 2)
    for (bx, by, n) in ((x + d * 50, cy - 92, 'B' if h else 'Y'), (x + d * 34, cy - 26, 'A' if h else 'X')):
        disc(bx, by, 24, BACK, INK); text(bx, by + 8, n, 23, INK, 'middle', 700)
    if not h: box(x + 24, cy - 14, 34, 20, 9, BACK, INK, 2); text(x, cy + 390, 'LEFT', 22, DIM, 'middle', 700)
    else: text(x, cy + 390, 'RIGHT', 22, DIM, 'middle', 700)
L, R = 575, 825
label(L + 8, cy - 180, 0, 150, 'Left trigger', ['Duck, or reverse a grapple', 'Pin him when he is down'])
label(L - 74, cy - 92, 0, 256, 'Y', ['Taunt. Finisher when SPECIAL is lit'])
label(L - 58, cy - 26, 0, 362, 'X + left stick', ['The other taunts'])
label(L + 40, cy - 60, 0, 468, 'Left stick', ['Walk. Click it in: VR menu'])
label(L + 41, cy - 4, 0, 574, 'Menu button', ['Pause'])
label(L + 42, cy + 124, 0, 680, 'Both grips', ['Turn and resize the ring'])
label(R - 8, cy - 180, 1, 150, 'Right trigger', ['Block strikes', 'Pick him up when he is down'])
label(R + 74, cy - 92, 1, 256, 'B', ['Strike. Tap: weak, hold: strong'])
label(R + 58, cy - 26, 1, 362, 'A', ['Grapple. Tap: weak, hold: strong'])
label(R - 40, cy - 60, 1, 468, 'Right stick', ['Down: run, climb a turnbuckle', 'Left: pick up a weapon', 'Up: in or out of the ring, tag', 'Right: switch opponent'])
label(R - 42, cy + 124, 1, 680, 'Right grip', ['Move the ring'])
open(sys.argv[1], 'w', encoding='utf8', newline='\n').write(f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {W} {H}" font-family="Segoe UI, Helvetica, Arial, sans-serif" role="img" aria-label="What each button on the Quest controllers does">\n' + '\n'.join(o) + '\n</svg>\n')
