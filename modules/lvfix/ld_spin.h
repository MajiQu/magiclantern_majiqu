#ifndef _ld_spin_h_
#define _ld_spin_h_
/* ld_spin.h - shared loading indicator for lvfix, lvplay and crop_rec (drawn at the bottom centre, with a short grey status
 * text in the middle of the screen).
 * 8 dots (r 2) on a circle R 10 around (cx, cy): the head + 1 in colour c1, the next 2 in c2, the rest black; 1 step / 125 ms
 * (one turn per second, driven by the clock). Every dot is redrawn in its own colour each time => no erasing and no flicker.
 * Occupies cx +- 12, cy +- 12.
 * LD_SPIN_Y = bottom centre (below the watchdog check point x 360 y 440 => the lowest dot ends at y 436); LD_TXT_Y = grey text
 * in the middle (line y 228.., a short centred text does not touch the check points x 100 / 620 at y 240).
 * SPDX-License-Identifier: GPL-2.0-or-later */
#define LD_SPIN_X 360
#define LD_SPIN_Y 424
#define LD_TXT_Y  228
static inline void ld_spin(int cx, int cy, int c1, int c2, uint32_t now)
{
    static const int8_t o[8][2] = { { 0, -10 }, { 7, -7 }, { 10, 0 }, { 7, 7 }, { 0, 10 }, { -7, 7 }, { -10, 0 }, { -7, -7 } };
    static const int8_t hw[5] = { 1, 2, 2, 2, 1 };   /* half widths of the dot rows, r 2 (dy -2..2) */
    const int h = (int)((now / 125u) & 7u);
    for (int i = 0; i < 8; i++) {
        const int d = (h - i + 8) & 7, c = d < 2 ? c1 : d < 4 ? c2 : COLOR_BLACK;   /* d 0 = head, 1.. tail */
        for (int k = 0; k < 5; k++) bmp_fill(c, cx + o[i][0] - hw[k], cy + o[i][1] - 2 + k, 2 * hw[k] + 1, 1);
    }
}
/* Grey text + growing dots (0-3, 1 step / 400 ms, driven by the clock).
 * The base is anchored so that the text including "..." is centred (x = cx - width(text...) / 2) => the text does not move
 * while dots are added.
 * full 1: draw the text (after the background was cleared); 0: redraw only the dot area when the phase changes. Dots are
 * erased with COLOR_BLACK (the cover background). */
static inline void ld_text(int f, int cx, int y, const char *s, uint32_t now, int full)
{
    static int last = -1;
    const int ph = (int)((now / 400u) & 3u);
    if (!full && ph == last) return;
    last = ph;
    char b[72]; snprintf(b, sizeof(b), "%s...", s);
    const int x = cx - bmp_string_width(f, b) / 2, xd = x + bmp_string_width(f, s);
    if (full) bmp_printf(f, x, y, "%s", s);
    bmp_fill(COLOR_BLACK, xd, y, bmp_string_width(f, "..."), fontspec_height(f));
    if (ph) bmp_printf(f, xd, y, "%s", ph == 1 ? "." : ph == 2 ? ".." : "...");
}
#endif
