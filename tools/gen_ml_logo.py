#!/usr/bin/env python3
"""LOGO1/LOGO2 (10.11.2026, user): ikona ML (fotoaparat + „ML“ + dioda) z logo.png BEZ textu „Magic Lantern“, puvodni barvy na cernem pozadi:
tmave telo = cerne pozadi (nekresli se), bily vnitrek s cernym ML, cervena dioda, bily OBTAH kolem tela.
LOGO2 (user po FX578: „kostrbate“, „dole chybi obtah“ — logo.png je dole oriznute): obtah se GENERUJE rovnomerne kolem celeho tela
(vzdalenost <= 1,5 px bila, <= 2,0 seda 80, <= 2,6 seda 60 = vyhlazeni), vnitrek podle jasu zdroje (bila / seda 80 / seda 60).
Barvy: 1 bila, 2 dioda, 3 seda 80, 4 seda 60 (vse drzi izolovana paleta uvodni obrazovky jadra). Vystup src/boot_logo.h.
Pouziti: python3 tools/gen_ml_logo.py <logo.png> <src/boot_logo.h>"""
import sys, math
from PIL import Image
src, out = sys.argv[1], sys.argv[2]
im = Image.open(src).convert('RGBA'); W, H = im.size; px = im.load()
op = lambda x, y: px[x, y][3] > 128
cols = [x for x in range(W) if any(op(x, y) for y in range(H))]
xe = next(x for x in range(cols[0], W) if x not in cols)          # konec ikony = 1. pruhledny sloupec (pak text)
x0 = cols[0]; P = 3; w, h = xe - x0 + 2 * P, H + 2 * P
def src_px(x, y):   # souradnice s okrajem P
    sx, sy = x - P + x0, y - P
    return px[sx, sy] if 0 <= sx - x0 < xe - x0 and 0 <= sy < H else (0, 0, 0, 0)
red = lambda p: p[3] > 128 and p[0] > 150 and p[1] < 100
dark = lambda p: p[3] > 128 and not red(p) and sum(p[:3]) < 300
body = [[dark(src_px(x, y)) or red(src_px(x, y)) for x in range(w)] for y in range(h)]
# zvenku dosazitelne (pres ne-telo) = okoli; nedosazitelne ne-telo = vnitrek (svetly obdelnik s ML)
out_r = [[False] * w for _ in range(h)]; st = [(0, 0)]; out_r[0][0] = True
while st:
    x, y = st.pop()
    for dx, dy in ((1, 0), (-1, 0), (0, 1), (0, -1)):
        u, v = x + dx, y + dy
        if 0 <= u < w and 0 <= v < h and not out_r[v][u] and not body[v][u]: out_r[v][u] = True; st.append((u, v))
bp = [(x, y) for y in range(h) for x in range(w) if body[y][x]]
def cls(x, y):
    p = src_px(x, y)
    if red(p): return 2
    if body[y][x]: return 0
    if not out_r[y][x]:   # vnitrek: jas zdroje
        l = sum(p[:3]) / 3 if p[3] > 128 else 0
        return 1 if l >= 200 else 3 if l >= 140 else 4 if l >= 90 else 0
    d = min(math.hypot(x - u, y - v) for (u, v) in bp if abs(x - u) <= 3 and abs(y - v) <= 3) if any(abs(x - u) <= 3 and abs(y - v) <= 3 for (u, v) in bp) else 9
    return 1 if d <= 1.5 else 3 if d <= 2.0 else 4 if d <= 2.6 else 0
grid = [[cls(x, y) for x in range(w)] for y in range(h)]
runs = []
for y in range(h):
    x = 0
    while x < w:
        c = grid[y][x]
        if not c: x += 1; continue
        s = x
        while x < w and grid[y][x] == c: x += 1
        runs.append((y, s, x - s, c))
with open(out, 'w') as f:
    f.write('/* GENEROVANO tools/gen_ml_logo.py z logo.png (LOGO2 10.11.2026) — nemenit rucne. {y, x, delka, barva 1 bila, 2 dioda, 3 seda 80, 4 seda 60} */\n')
    f.write('#define ML_LOGO_W %d\n#define ML_LOGO_H %d\n#define ML_LOGO_N %d\n' % (w, h, len(runs)))
    f.write('static const uint8_t ml_logo_rle[ML_LOGO_N][4] = {\n')
    for i in range(0, len(runs), 8):
        f.write('    ' + ', '.join('{%d,%d,%d,%d}' % r for r in runs[i:i + 8]) + ',\n')
    f.write('};\n')
print('ikona %dx%d, behu %d' % (w, h, len(runs)))
