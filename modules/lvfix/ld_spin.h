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
/* While one of our overlays is up, Canon must not draw (focus box, icons) and the ML focus box eraser / redraw must not touch the text:
 * canon_gui_hold in the core (gui-common.h). Weak: with an older core nothing happens (the module still loads). */
extern void __attribute__((weak)) canon_gui_hold(int owner, int level);
extern int __attribute__((weak)) canon_gui_held(void);
extern volatile uint32_t __attribute__((weak)) canon_gui_hold_c[12];
uint8_t bmp_getpixel(int x, int y);
static inline void ld_hold(int owner, int level) { if (&canon_gui_hold) canon_gui_hold(owner, level); }
extern void __attribute__((weak)) canon_gui_hold_keep(void);
static inline void ld_hold_keep(void) { if (&canon_gui_hold_keep) canon_gui_hold_keep(); }
/* Diagnostics of a full screen overlay on HDMI: 4 points in the bands around the LCD window and 1 point in it, in the REAL and IDLE BMP buffer:
 * [0] samples, [1] passes with a band point not black in real, [2] in idle, [3] window point not black in real, [4] in idle. */
static inline void ld_probe(volatile uint32_t pb[5])
{
    static const short pt[4][2] = { { 360, -26 }, { 360, 506 }, { -116, 240 }, { 836, 240 } };
    const uint8_t *r = bmp_vram_real(), *i = bmp_vram_idle();
    if (!r || !i) return;
    uint32_t br = 0, bi = 0;
    for (int k = 0; k < 4; k++) { const int o = pt[k][0] + pt[k][1] * BMPPITCH; if (r[o] != COLOR_BLACK) br = 1; if (i[o] != COLOR_BLACK) bi = 1; }
    const int w = 360 + 100 * BMPPITCH;
    pb[0]++; pb[1] += br; pb[2] += bi; pb[3] += r[w] != COLOR_BLACK; pb[4] += i[w] != COLOR_BLACK;
}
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
 * erased with COLOR_BLACK (the overlay background).
 * With every dot step the text is compared with what was drawn (every 2nd pixel of every 2nd row): the check points of the overlays leave
 * out the middle of the screen, where the focus box is. Returns 1 = the text is damaged => the caller redraws everything. */
static inline uint32_t ld_sum(int x, int y, int w, int h)
{
    uint32_t s = 5381u;
    for (int j = 1; j < h; j += 2) for (int i = 0; i < w; i += 2) s = s * 33u + bmp_getpixel(x + i, y + j);
    return s;
}
static inline int ld_text(int f, int cx, int y, const char *s, uint32_t now, int full)
{
    static int last = -1; static uint32_t sum = 0, sh = 0;
    uint32_t h = 5381u; for (const char *p = s; *p; p++) h = h * 33u + (uint8_t)*p;
    if (!full && h != sh) return 1;   /* another text => draw everything, nothing is damaged */
    sh = h;
    const int ph = (int)((now / 400u) & 3u);
    if (!full && ph == last) return 0;
    last = ph;
    char b[72]; snprintf(b, sizeof(b), "%s...", s);
    const int x = cx - bmp_string_width(f, b) / 2, xd = x + bmp_string_width(f, s);
    if (full) bmp_printf(f, x, y, "%s", s);
    const uint32_t c = ld_sum(x, y, xd - x, fontspec_height(f));
    if (full) sum = c;
    else {
        if (&canon_gui_hold_c[0]) canon_gui_hold_c[4]++;
        if (c != sum) { if (&canon_gui_hold_c[0]) { canon_gui_hold_c[5]++; canon_gui_hold_c[6] = now; } return 1; }
    }
    bmp_fill(COLOR_BLACK, xd, y, bmp_string_width(f, "..."), fontspec_height(f));
    if (ph) bmp_printf(f, xd, y, "%s", ph == 1 ? "." : ph == 2 ? ".." : "...");
    return 0;
}
#endif
