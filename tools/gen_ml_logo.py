#!/usr/bin/env python3
"""LOGO1 (10.11.2026, user): ikona ML (fotoaparat + „ML“ + dioda) z /ml_5d/logo.png bez textu „Magic Lantern“ ⇒ RLE pro lvfix (cerne pozadi):
tmave body loga (telo, pismena ML) ⇒ bila (1), cervena dioda ⇒ 2 (blika), svetle/pruhledne ⇒ nic (pozadi je cerne).
Vystup: modules/lvfix/lvfix_logo.inc — pole {y, x, delka, barva} a rozmery. Pouziti: python3 tools/gen_ml_logo.py <logo.png> <vystup.inc>"""
import sys
from PIL import Image
src, out = sys.argv[1], sys.argv[2]
im = Image.open(src).convert('RGBA'); W, H = im.size; px = im.load()
op = lambda x, y: px[x, y][3] > 128
cols = [x for x in range(W) if any(op(x, y) for y in range(H))]
xe = next(x for x in range(cols[0], W) if x not in cols)          # konec ikony = 1. pruhledny sloupec (pak text)
x0 = cols[0]; rows = [y for y in range(H) if any(op(x, y) for x in range(x0, xe))]; y0 = rows[0]
def cls(x, y):
    r, g, b, a = px[x, y]
    if a <= 128: return 0
    if r > 150 and g < 100: return 2
    return 1 if r + g + b < 300 else 0
runs = []
for y in range(y0, rows[-1] + 1):
    x = x0
    while x < xe:
        c = cls(x, y)
        if not c: x += 1; continue
        s = x
        while x < xe and cls(x, y) == c: x += 1
        runs.append((y - y0, s - x0, x - s, c))
w, h = xe - x0, rows[-1] - y0 + 1
with open(out, 'w') as f:
    f.write('/* GENEROVANO tools/gen_ml_logo.py z logo.png (LOGO1 10.11.2026) — nemenit rucne. {y, x, delka, barva 1 = bila, 2 = dioda} */\n')
    f.write('#define ML_LOGO_W %d\n#define ML_LOGO_H %d\n#define ML_LOGO_N %d\n' % (w, h, len(runs)))
    f.write('static const uint8_t ml_logo_rle[ML_LOGO_N][4] = {\n')
    for i in range(0, len(runs), 8):
        f.write('    ' + ', '.join('{%d,%d,%d,%d}' % r for r in runs[i:i + 8]) + ',\n')
    f.write('};\n')
print('ikona %dx%d, behu %d (dioda %d)' % (w, h, len(runs), sum(1 for r in runs if r[3] == 2)))
