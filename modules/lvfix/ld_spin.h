#ifndef _ld_spin_h_
#define _ld_spin_h_
/* LD2 (10.11.2026, user: „misto Loading animovana ikona nacitani, tecky ktere se dohaneji; trochu mensi, vsude dole uprostred;
 * uprostred sedym mensim textem, co se deje“): spolecne pro lvfix, lvplay, crop_rec.
 * 8 tecek (r 2) na kruhu R 10 kolem (cx, cy): hlava + 1 barvou c1, dalsi 2 c2, zbytek cerna; 1 krok / 125 ms (otacka 1 s, podle casu).
 * Kazda tecka se pokazde prekresli svou barvou ⇒ bez mazani a blikani. Zabira cx ± 12, cy ± 12.
 * LD_SPIN_Y = dole uprostred (pod kontrolnim bodem hlidacu x 360 y 440 ⇒ spodni tecka konci y 436); LD_TXT_Y = sedy text uprostred
 * (radek y 228.., kratky text na stredu nezasahne kontrolni body x 100 / 620 na y 240). */
#define LD_SPIN_X 360
#define LD_SPIN_Y 424
#define LD_TXT_Y  228
static inline void ld_spin(int cx, int cy, int c1, int c2, uint32_t now)
{
    static const int8_t o[8][2] = { { 0, -10 }, { 7, -7 }, { 10, 0 }, { 7, 7 }, { 0, 10 }, { -7, 7 }, { -10, 0 }, { -7, -7 } };
    static const int8_t hw[5] = { 1, 2, 2, 2, 1 };   /* polosirky radku kruhu r 2 (dy -2..2) */
    const int h = (int)((now / 125u) & 7u);
    for (int i = 0; i < 8; i++) {
        const int d = (h - i + 8) & 7, c = d < 2 ? c1 : d < 4 ? c2 : COLOR_BLACK;   /* d 0 = hlava, 1.. ocas */
        for (int k = 0; k < 5; k++) bmp_fill(c, cx + o[i][0] - hw[k], cy + o[i][1] - 2 + k, 2 * hw[k] + 1, 1);
    }
}
/* LD4 (10.11.2026, user: „vsude ty tecky animovane, jak jsme meli predtim“): sedy text + nabihajici tecky (0–3, 1 krok / 400 ms podle casu).
 * Zaklad ukotven tak, aby text vcetne „...“ byl na stredu (x = cx − sirka(text...) / 2) ⇒ pri pribyvani tecek se text nehybe.
 * full 1: nakreslit text (po smazani podkladu); 0: jen pri zmene faze prekreslit oblast tecek. Tecky maze COLOR_BLACK (podklad krytu). */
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
