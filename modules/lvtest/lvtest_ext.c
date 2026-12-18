/* lvtest_ext.c — UK9 (11.11.2026):
 * testovaci orchestrace a vzorkovani OSTATNICH produkcnich modulu (crop_rec, lvplay, mlv_lite, ui). Vlozeno do lvtest.c (#include za cscan_core.c),
 * sdili jeho staticke ukazatele T (lvplay tapi) a LF (lvfix api). Produkcni modul nese jen produkt + read-only stav / produktove API, ktere test vola;
 * co test meri a vyhodnocuje, je tady. Bez lvtest se z tohoto souboru nic nevola (prod sada = tytez .mo bez lvdbg/lvtest).
 *
 * Pripojeni: ext_attach / ext_detach vola lvtest.c (t0_attach / lvtest_deinit) „UK9-1“. */

extern volatile int __attribute__((weak)) lvfix_dbgkit;   /* debug kit (lvdbg) — FXC3 jen s nim, jako driv v lvplay */
#define EXT_DBGKIT (&lvfix_dbgkit && lvfix_dbgkit)

/* ── PB2/PB4: HLIDAC OBRAZU PREHRAVACE (driv lvplay.c PB2/PB4/FXC3, UK6 PL_PROBE) — tapi v7 set_probe ──
 * PB2 (09.10., rano 4.1K po prepnuti z 1080p = „rozsypany sum“, odpoledne 5.7K podruhe po sobe = „jen cerno“; dekoder 0 chyb,
 * LV CISTE, v PnnSUM zadna stopa): 2×/s vzorek prave zobrazeneho RAW (slot kruhu, 16×12 bloku po 8 px) a LCD YUV
 * (get_yuv422_vram, 16×12 bodu): prumer + lok = prumerny rozdil sousednich pixelu stejne barvy (sum ⇒ velky, cerno ⇒ prumer u cerne).
 * RAW dobre + LCD spatne ⇒ cesta develop/zobrazeni; RAW spatne ⇒ dekod/cteni. Chovani prehravace beze zmeny.
 * PB4 (09.10. vecer, autotest T0: M09-1706 a M09-1729 = RAW 0/0/0 vzdy, ale FX67: dekoder zapsal CELY snimek (ukazatel WR = ocekavany konec)
 * ⇒ dekoder vyrobil nuly; HW cas ∝ pixelum (rozmery ze Setupu) ⇒ cas nic nedokazuje). CO DOSTAL NA VSTUPU: velikost, prvni bajty,
 * hlavicka LJ92 SOF3 (presnost P, vyska Y, sirka X, slozek Nf), promile nul v prvnich 4 kB. Zdroj se cte, dokud ho drzi dekoder (pl_bst 3).
 * Souhrn sezeni cte T0/T1/T2 pres tapi stat (lvplay_tprobe.stat), radky vzorku jdou do PnnSUM (jen s debug kitem). UK9: kod 1:1 z lvplay fx592. */
#define PB2_N 64
static uint32_t pb2_t[PB2_N], pb2_n = 0, pb2_last = 0, pb2_vw = 0, pb2_vh = 0, pb2_vp = 0, pb2_va = 0;
static uint16_t pb2_k[PB2_N], pb2_rmn[PB2_N], pb2_ra[PB2_N], pb2_rmx[PB2_N], pb2_rl[PB2_N]; static uint8_t pb2_sl[PB2_N], pb2_ya[PB2_N], pb2_yl[PB2_N], pb2_nk[PB2_N];
/* FX67: kam dekoder zapsal (LF->dec_diag): ukazatel WR pred START / po dokonceni − cil (dst), stav WR; souhrn sezeni pro lvtest */
static int32_t pb2_w0[PB2_N], pb2_w1[PB2_N]; static uint8_t pb2_wst[PB2_N];
static uint32_t pb4_sz, pb4_b0, pb4_b4, pb4_zm, pb4_P, pb4_Y, pb4_X, pb4_Nf; static int pb4_have = 0;
static uint32_t pb4c_n, pb4c_min, pb4c_max;   /* T1: velikosti snimku u vzorku prave hraneho klipu (stejne vsechny ⇒ prazdny klip: 5 b/px, 09.10.) */
static uint32_t pb2_ssz[PB2_N], pb2_sb0[PB2_N], pb2_sb4[PB2_N]; static uint16_t pb2_szm[PB2_N], pb2_sY[PB2_N], pb2_sX[PB2_N]; static uint8_t pb2_sP[PB2_N], pb2_sNf[PB2_N];
static uint32_t pb2s_n, pb2s_rz, pb2s_lb, pb2s_ra, pb2s_rl, pb2s_ya, pb2s_yl; static int32_t pb2s_wr, pb2s_wexp;
static uint8_t pb2_dy[PB2_N], pb2_dz[PB2_N];   /* PB2D: Y prumer zobrazovaneho bufferu, zmena otisku proti minulemu vzorku (1 zmena, 0 stejny, 2 prvni / bez displeje) */
static uint32_t fxc_n = 0, fxc_15 = 0, fxc_6 = 0, fxc_ji = 0, fxc_last = 0, fxc_k17 = 0;   /* FXC3 (jen kit): vzorky 110C0 / konfig EEKO u snimku PB2 */
static void pb2d_reset(void) { pb2d_n = pb2d_iv = pb2d_chg = pb2d_max = pb2d_maxt = pb2d_off = pb2d_ach = pb2d_h = pb2d_tch = pb2d_a = pb2d_have = 0; }
static void pb2_disp(uint32_t q, uint32_t now, uint32_t t0)   /* PB2D: otisk zobrazovaneho bufferu (192 bodu jako LZ1 lw_tick; LCD 720x480 UYVY = 360 slov / radek) */
{
    const uint32_t a = disp_addr(); pb2_dy[q] = 255; pb2_dz[q] = 2;
    if (!a || !display_is_on()) { pb2d_off++; pb2d_have = 0; return; }
    const volatile uint32_t *p = (const volatile uint32_t *)(a | 0x40000000u); uint32_t h = 2166136261u, ys = 0;
    for (uint32_t y = 0; y < 12u; y++) for (uint32_t x = 0; x < 16u; x++) { const uint32_t w = p[(20u + 40u * y) * 360u + 11u + 22u * x]; h = (h ^ w) * 16777619u; ys += ((w >> 8) & 0xFFu) + (w >> 24); }
    pb2_dy[q] = (uint8_t)(ys / 384u); pb2d_n++;
    if (pb2d_have) { pb2d_iv++; if (a != pb2d_a) pb2d_ach++;
        if (h != pb2d_h) { pb2d_chg++; pb2d_tch = now; pb2_dz[q] = 1; }
        else { pb2_dz[q] = 0; if (now - pb2d_tch > pb2d_max) { pb2d_max = now - pb2d_tch; pb2d_maxt = pb2d_tch - t0; } } }
    else { pb2d_tch = now; pb2d_have = 1; }
    pb2d_h = h; pb2d_a = a;
}
static void pb2_sess_reset(void) { pb2d_reset(); fxc_n = fxc_15 = fxc_6 = fxc_ji = fxc_last = fxc_k17 = 0; pb2_n = 0; pb2_last = 0; pb4c_n = pb4c_min = pb4c_max = 0; pb2s_n = pb2s_rz = pb2s_lb = pb2s_ra = pb2s_rl = pb2s_ya = pb2s_yl = 0; pb2s_wr = pb2s_wexp = 0; }
static inline void pb2_unpack8(const uint16_t *q, uint32_t *v)   /* = lvplay raw_unpack8 (8 px RAW 14 b ze 7 slov) */
{
    v[0] = q[0] >> 2; v[1] = (q[0] & 3u) << 12 | q[1] >> 4; v[2] = (q[1] & 0xFu) << 10 | q[2] >> 6; v[3] = (q[2] & 0x3Fu) << 8 | q[3] >> 8;
    v[4] = (q[3] & 0xFFu) << 6 | q[4] >> 10; v[5] = (q[4] & 0x3FFu) << 4 | q[5] >> 12; v[6] = (q[5] & 0xFFFu) << 2 | q[6] >> 14; v[7] = q[6] & 0x3FFFu;
}
static void pb2_raw(const uint8_t *img, uint32_t W, uint32_t H, uint32_t pitch, uint32_t q)   /* img = pixel (0,0), roztec pitch (D_PITCH) */
{
    uint32_t v[8], lo = 0xFFFFu, hi = 0, a = 0, l = 0;
    for (uint32_t gy = 0; gy < 12u; gy++) {
        const uint16_t *r = (const uint16_t *)(img + ((2u * gy + 1u) * H / 24u) * pitch);
        for (uint32_t gx = 0; gx < 16u; gx++) {
            pb2_unpack8(r + ((2u * gx + 1u) * W / 32u / 8u) * 7u, v);
            for (int i = 0; i < 8; i++) { a += v[i]; if (v[i] < lo) lo = v[i]; if (v[i] > hi) hi = v[i];
                if (i < 6) l += v[i] > v[i + 2] ? v[i] - v[i + 2] : v[i + 2] - v[i]; }
        }
    }
    pb2_rmn[q] = (uint16_t)lo; pb2_rmx[q] = (uint16_t)hi; pb2_ra[q] = (uint16_t)(a / (192u * 8u)); pb2_rl[q] = (uint16_t)(l / (192u * 6u));
}
static void pb2_yuv(uint32_t q)   /* UYVY: Y pixelu x na bajtu 2x+1 */
{
    struct vram_info *vi = get_yuv422_vram(); pb2_ya[q] = pb2_yl[q] = 255;
    if (!vi || !vi->vram || vi->width < 64 || vi->height < 32 || vi->pitch < 2 * vi->width) return;
    pb2_vw = (uint32_t)vi->width; pb2_vh = (uint32_t)vi->height; pb2_vp = (uint32_t)vi->pitch; pb2_va = (uint32_t)vi->vram;
    const volatile uint8_t *b = (const volatile uint8_t *)((uint32_t)vi->vram | 0x40000000u); uint32_t a = 0, l = 0;
    for (uint32_t gy = 0; gy < 12u; gy++) {
        const volatile uint8_t *r = b + ((2u * gy + 1u) * pb2_vh / 24u) * pb2_vp;
        for (uint32_t gx = 0; gx < 16u; gx++) { uint32_t x = ((2u * gx + 1u) * pb2_vw / 32u) & ~1u, y0 = r[2u * x + 1u], y1 = r[2u * x + 5u];
            a += y0; l += y0 > y1 ? y0 - y1 : y1 - y0; }
    }
    pb2_ya[q] = (uint8_t)(a / 192u); pb2_yl[q] = (uint8_t)(l / 192u > 255u ? 255u : l / 192u);
}
static int pb2_due(void) { uint32_t now = (uint32_t)get_ms_clock(); return pb2_n < PB2_N && (!pb2_n || now - pb2_last >= 500u); }
static void pb4_probe(const uint8_t *src, uint32_t sz)   /* PB4: hned po dekodu, kdyz bude vzorek PB2 */
{
    pb4_have = 0;
    if (!pb2_due() || !src || sz < 64u) return;
    const volatile uint8_t *q = (const volatile uint8_t *)src;   /* pl_sb = nekesovany alias (zapsala ctecka DMA) */
    pb4_sz = sz; pb4_b0 = (uint32_t)q[0] << 24 | (uint32_t)q[1] << 16 | (uint32_t)q[2] << 8 | q[3]; pb4_b4 = (uint32_t)q[4] << 24 | (uint32_t)q[5] << 16 | (uint32_t)q[6] << 8 | q[7];
    uint32_t n = sz < 4096u ? sz : 4096u, z = 0; for (uint32_t i = 0; i < n; i++) if (!q[i]) z++;
    pb4_zm = z * 1000u / n; pb4_P = pb4_Y = pb4_X = pb4_Nf = 0;
    for (uint32_t i = 0; i + 10u < 512u && i + 10u < sz; i++) if (q[i] == 0xFFu && q[i + 1] == 0xC3u) {   /* SOF3: FF C3 Lf(2) P Y(2) X(2) Nf */
        pb4_P = q[i + 4]; pb4_Y = (uint32_t)q[i + 5] << 8 | q[i + 6]; pb4_X = (uint32_t)q[i + 7] << 8 | q[i + 8]; pb4_Nf = q[i + 9]; break; }
    pb4_have = 1;
}
/* ── GM1 (FX871, RECON pro galerii v Canon 720p): mapa LCD ↔ zobrazeny klip v sezeni PL720 (pas HP1 B: LCD vyska C·27/80, develop C·107/120 radku
 * IN-A [R+E+M ]; posun develop ↔ slot neni zmeren, proto galerie v 720p zatim odmita). A_PL7 1 ozbroji (jen LCD 720 x 480),
 * pri 4. vzorku PB2 sezeni (~1,5–2 s proudu, uloha sezeni, jednou) se ulozi profil radku a sloupcu LCD (Y z UYVY, necache) a zobrazeneho klipu (RAW slotu);
 * A_PL7 2 (tick lvtest) hleda r(y) = a + b·y a c(x) = a + b·x s nejvyssi R² (jen kladna korelace) ⇒ radek GM1. Jen cteni, nic nezapisuje, verdikt neovlivni. ── */
#define GM_RY 1104   /* radky klipu (HFR max 1080) */
#define GM_RX 260    /* bloky 8 px klipu (1920 / 8 = 240) */
static int gm_want = 0, gm_have = 0; static uint32_t gm_W, gm_H, gm_vh, gm_ms;
static uint16_t gm_ly[480], gm_lx[360], gm_ry[GM_RY], gm_rx[GM_RX];
/* GM1 VYPNUTO (FX885, 04.12.2026): recon hotovy FX871–FX884; gm_take bezi v uloze sezeni prehravace a blokuje dekoder 224–1384 ms [M R3],
 * FX884 [M] v 4/7 sezenich casti 24 pauza dekodu 364–516 ms ~1 s po navratu ze zpomaleni (obraz 2x stal) ⇒ vyp. Kod zustava (archivace pri uklidu). */
static const int gm1_on = 0;
static void gm_arm(int on) { gm_want = (on && gm1_on) ? 1 : 0; gm_have = 0; }
static void gm_take(const struct lvplay_tframe *f)   /* uloha sezeni (SHOWN): ~19 tis. rozbaleni 8 px + 86 tis. bajtu LCD, jednou za krok */
{
    struct vram_info *vi = get_yuv422_vram(); gm_want = 0;
    if (!vi || !vi->vram || vi->width != 720 || vi->height < 400 || vi->height > 480 || vi->pitch < 1440 || !f->img || f->W < 640u || f->W > 8u * GM_RX || f->H < 64u || f->H > GM_RY) return;
    const uint32_t t0 = (uint32_t)get_ms_clock(), vp = (uint32_t)vi->pitch, W = f->W, H = f->H, P = f->pitch, nb = W / 8u;
    const volatile uint8_t *b = (const volatile uint8_t *)((uint32_t)vi->vram | 0x40000000u);
    gm_vh = (uint32_t)vi->height;
    for (uint32_t y = 0; y < gm_vh; y++) { const volatile uint8_t *r = b + y * vp; uint32_t a = 0; for (uint32_t k = 0; k < 90u; k++) a += r[2u * (8u * k + 4u) + 1u]; gm_ly[y] = (uint16_t)a; }   /* 90 bodu Y */
    for (uint32_t x = 0; x < 360u; x++) { uint32_t a = 0; for (uint32_t y = 2; y < gm_vh; y += 4u) a += b[y * vp + 4u * x + 1u]; gm_lx[x] = (uint16_t)a; }   /* sloupec 2x, 120 radku */
    uint32_t v[8];
    for (uint32_t r = 0; r < H; r++) { const uint16_t *q = (const uint16_t *)(f->img + r * P); uint32_t a = 0;
        for (uint32_t k = 0; k < 12u; k++) { pb2_unpack8(q + ((2u * k + 1u) * nb / 24u) * 7u, v); a += v[0] + v[1] + v[2] + v[3] + v[4] + v[5] + v[6] + v[7]; }
        gm_ry[r] = (uint16_t)(a / 96u); }
    for (uint32_t c = 0; c < nb; c++) { uint32_t a = 0;
        for (uint32_t j = 0; j < 24u; j++) { pb2_unpack8((const uint16_t *)(f->img + ((2u * j + 1u) * H / 48u) * P) + c * 7u, v); a += v[0] + v[1] + v[2] + v[3] + v[4] + v[5] + v[6] + v[7]; }
        gm_rx[c] = (uint16_t)(a / 192u); }
    gm_W = W; gm_H = H; gm_ms = (uint32_t)get_ms_clock() - t0; gm_have = 1;
}
static uint32_t gm_r2(const uint16_t *L, int nl, int li, int ls, const uint16_t *R, int nr, int rs, int pair, int32_t a, int32_t bq)
{   /* R² x1000 (jen kladna korelace) profilu L (LCD, souradnice i·li, krok ls) proti R (klip, index = souradnice / rs; pair = soucet 2 radku = obe faze Bayer) v modelu klip = a + bq·lcd / 1024 */
    int64_t sx = 0, sy = 0, sxx = 0, syy = 0, sxy = 0; int n = 0;
    for (int i = 0; i < nl; i += ls) {
        const int32_t c = a + ((bq * i * li) >> 10); if (c < 0) continue;
        const int32_t j = c / rs; if (j + 1 >= nr) continue;
        const int32_t x = L[i], y = pair ? R[j] + R[j + 1] : R[j];
        sx += x; sy += y; sxx += x * x; syy += y * y; sxy += x * y; n++;
    }
    if (n < 40) return 0u;
    const int64_t num = n * sxy - sx * sy, dx = n * sxx - sx * sx, dy = n * syy - sy * sy;
    if (num <= 0 || dx <= 0 || dy <= 0) return 0u;
    uint64_t m = (uint64_t)num; if ((uint64_t)dx > m) m = (uint64_t)dx; if ((uint64_t)dy > m) m = (uint64_t)dy;
    int sh = 0; while ((m >> sh) > 0x3FFFFFFFull) sh++;
    const uint64_t nn = (uint64_t)num >> sh, den = ((uint64_t)dx >> sh) * ((uint64_t)dy >> sh) / 1000u;
    return den ? (uint32_t)(nn * nn / den) : 0u;
}
typedef struct { int32_t a, bq; uint32_t r2; } gm_fit_t;
static void gm_fit(const uint16_t *L, int nl, int li, const uint16_t *R, int nr, int rs, int pair, int32_t alo, int32_t ahi, gm_fit_t *o, gm_fit_t *o2)
{   /* hrube b 2,40–2,90 po 0,02 a a po 3 (kazdy 5. bod LCD), druhy vrchol (|a - a*| > 40), jemne b po 0,004 a a po 1 (vsechny body) */
    o->r2 = 0; o->a = 0; o->bq = 2705; o2->r2 = 0; o2->a = 0; o2->bq = 0;
    for (int32_t bq = 2458; bq <= 2970; bq += 20) for (int32_t a = alo; a <= ahi; a += 3) { const uint32_t r = gm_r2(L, nl, li, 5, R, nr, rs, pair, a, bq); if (r > o->r2) { o->r2 = r; o->a = a; o->bq = bq; } }
    for (int32_t bq = 2458; bq <= 2970; bq += 20) for (int32_t a = alo; a <= ahi; a += 3) { if (a - o->a <= 40 && o->a - a <= 40) continue;
        const uint32_t r = gm_r2(L, nl, li, 5, R, nr, rs, pair, a, bq); if (r > o2->r2) { o2->r2 = r; o2->a = a; o2->bq = bq; } }
    const int32_t a0 = o->a, b0 = o->bq;
    for (int32_t bq = b0 - 24; bq <= b0 + 24; bq += 4) for (int32_t a = a0 - 4; a <= a0 + 4; a++) { const uint32_t r = gm_r2(L, nl, li, 1, R, nr, rs, pair, a, bq); if (r >= o->r2) { o->r2 = r; o->a = a; o->bq = bq; } }
}
static void gm_log(void)   /* A_PL7 2: radek GM1 (INFO) */
{
    if (!gm1_on) { t0_log("   GM1 (recon mapa galerie 720p): vypnuto (FX885: blokoval dekoder prehravace)\n"); return; }
    if (!gm_have) { t0_log("   GM1 (recon mapa galerie 720p): bez vzorku (%s)\n", hdmi_code >= 5 ? "HDMI" : "sezeni bez 4. vzorku PB2 / LCD neni 720x480 / klip mimo rozsah"); return; }
    gm_have = 0;
    uint32_t sum = 0; for (uint32_t r = 0; r < gm_H; r++) sum += gm_ry[r];
    const uint32_t ra = sum / gm_H, t0 = (uint32_t)get_ms_clock();
    if (ra <= 2047u + DARK_MARGIN) { t0_log("   GM1 (recon mapa galerie 720p): tmava scena (RAW prum %d) ⇒ nehodnoceno\n", (int)ra); return; }
    gm_fit_t r, r2, c, c2;
    gm_fit(gm_ly, (int)gm_vh, 1, gm_ry, (int)gm_H, 1, 1, -420, 220, &r, &r2);
    gm_fit(gm_lx, 360, 2, gm_rx, (int)(gm_W / 8u), 8, 0, -200, 200, &c, &c2);
    const int rb = r.bq * 1000 / 1024, cb = c.bq * 1000 / 1024;   /* b x1000 */
    t0_log("   GM1 (recon mapa galerie 720p, INFO): klip %dx%d, LCD 720x%d, profil %d ms, fit %d ms | radky klipu r(y) = a + b*y: b %d.%03d, r(0) %d, r(78) %d, r(118) %d, r(240) %d, R2 %d (2. vrchol %d u r(0) %d)"
           " | sloupce klipu c(x) = a + b*x: b %d.%03d, c(0) %d, c(360) %d, R2 %d (2. vrchol %d u c(0) %d)\n",
           (int)gm_W, (int)gm_H, (int)gm_vh, (int)gm_ms, (int)((uint32_t)get_ms_clock() - t0), rb / 1000, rb % 1000, (int)r.a, (int)(r.a + r.bq * 78 / 1024), (int)(r.a + r.bq * 118 / 1024), (int)(r.a + r.bq * 240 / 1024),
           (int)r.r2, (int)r2.r2, (int)r2.a, cb / 1000, cb % 1000, (int)c.a, (int)(c.a + c.bq * 360 / 1024), (int)c.r2, (int)c2.r2, (int)c2.a);   /* 21 konverzi = 21 argumentu */
}
static void pb2_step(const struct lvplay_tframe *f)   /* po zobrazeni snimku: 1. hned, pak po 500 ms */
{
    uint32_t now = (uint32_t)get_ms_clock();
    if (pb2_n >= PB2_N || (pb2_n && now - pb2_last < 500u)) return;
    uint32_t q = pb2_n++; pb2_last = now;
    if (EXT_DBGKIT) {   const uint32_t v = (uint32_t)shamem_read(0xC0F110C0u); fxc_n++; fxc_last = v; if (v == 0x15u) fxc_15++; else if (v == 6u) fxc_6++; else fxc_ji++;
        if (MEM(0x41E80564u) != 0x17u) fxc_k17++; }   /* FXC3 (jen cteni) */
    pb2_t[q] = now - f->t_start; pb2_k[q] = (uint16_t)f->k; pb2_sl[q] = (uint8_t)f->slot; pb2_nk[q] = (uint8_t)f->nkeys;
    pb2_raw(f->img, f->W, f->H, f->pitch, q); pb2_yuv(q); pb2_disp(q, now, f->t_start);
    pb2_ssz[q] = pb4_have ? pb4_sz : 0; pb2_sb0[q] = pb4_b0; pb2_sb4[q] = pb4_b4; pb2_szm[q] = (uint16_t)pb4_zm;   /* PB4 */
    pb2_sY[q] = (uint16_t)pb4_Y; pb2_sX[q] = (uint16_t)pb4_X; pb2_sP[q] = (uint8_t)pb4_P; pb2_sNf[q] = (uint8_t)pb4_Nf;
    if (pb4_have) { if (!pb4c_n || pb4_sz < pb4c_min) pb4c_min = pb4_sz; if (pb4_sz > pb4c_max) pb4c_max = pb4_sz; pb4c_n++; }
    pb4_have = 0;
    {   uint32_t d[10] = { 0 }; if (LF) LF->dec_diag(d, 10);   /* FX67: posledni dekod = prave zobrazeny snimek */
        pb2_w0[q] = (int32_t)((d[2] & 0x3FFFFFFFu) - (d[0] & 0x3FFFFFFFu)); pb2_w1[q] = (int32_t)((d[3] & 0x3FFFFFFFu) - (d[0] & 0x3FFFFFFFu)); pb2_wst[q] = (uint8_t)d[4];
        pb2s_wr = pb2_w1[q]; pb2s_wexp = (int32_t)((f->H - 1u) * f->pitch + f->W * 14u / 8u); }
    if (gm1_on && gm_want && q >= 3u && (pls_ph < 0 || pls_ph >= 5)) gm_take(f);   /* GM1 (FX871): sezeni PL720, jednou; FX872 az po mereni rychlosti (gm_take blokoval dekod 224–1384 ms uvnitr okna [M R3]) */
    pb2s_n++; if (!pb2_rmx[q]) pb2s_rz++; if (pb2_ya[q] < 8u) pb2s_lb++;
    pb2s_ra += pb2_ra[q]; pb2s_rl += pb2_rl[q]; pb2s_ya += pb2_ya[q]; pb2s_yl += pb2_yl[q];
}
/* zapis do souhrnu PnnSUM prehravace — jako makro SP v lvplay (buffer jen s debug kitem; bez nej log == 0) */
#define PB_SP(...) do { if (f->log && *f->log_n < f->log_sz - 2) { *f->log_n += snprintf(f->log + *f->log_n, f->log_sz - *f->log_n, __VA_ARGS__); \
                        if (*f->log_n > f->log_sz - 2) *f->log_n = f->log_sz - 2; } } while (0)
static void pb2_clip_end(const struct lvplay_tframe *f)   /* driv zacatek lvplay pb2_dump + nulovani na jeho konci (T1: velikosti za klip) */
{
    if (fxc_n) PB_SP("FXC3 110C0 vzorku %d: 0x15 %d, 6 %d, jine %d, posl %x | konfig ne 17 %d\n", (int)fxc_n, (int)fxc_15, (int)fxc_6, (int)fxc_ji, (unsigned)fxc_last, (int)fxc_k17);
    if (pb2_n) { uint32_t ra = 0, rl = 0, ya = 0, yl = 0;
        PB_SP("PB2 OBRAZ (t ms od startu | k snimek, s slot | RAW min/prum/max, lok = prum. |p(x)-p(x+2)| | LCD Y prum, lok | nk = klaves dosud"
           " | W = ukazatel WR dekoderu pred START → po konci, minus cil; ocekavany konec +%d; st = stav WR) LCD %dx%d roztec %d @%x:\n",
           (int)((f->H - 1u) * f->pitch + f->W * 14u / 8u), (int)pb2_vw, (int)pb2_vh, (int)pb2_vp, (unsigned)pb2_va);
        for (uint32_t q = 0; q < pb2_n; q++) { ra += pb2_ra[q]; rl += pb2_rl[q]; ya += pb2_ya[q]; yl += pb2_yl[q];
            PB_SP(" %d k%d s%d | R %d/%d/%d lok %d | Y %d lok %d | nk %d | W %d → %d st %x | ZDROJ %d B %08x %08x nul %d/1000 SOF3 P%d %dx%d Nf%d | DISP Y %d zm %d\n", (int)pb2_t[q], pb2_k[q], pb2_sl[q],
               pb2_rmn[q], pb2_ra[q], pb2_rmx[q], pb2_rl[q], pb2_ya[q], pb2_yl[q], pb2_nk[q], (int)pb2_w0[q], (int)pb2_w1[q], pb2_wst[q],
               (int)pb2_ssz[q], (unsigned)pb2_sb0[q], (unsigned)pb2_sb4[q], pb2_szm[q], pb2_sP[q], pb2_sX[q], pb2_sY[q], pb2_sNf[q], pb2_dy[q], pb2_dz[q]); }   /* PB2D: + 2 konverze = 2 argumenty */
        PB_SP("PB2 souhrn (%d vzorku): RAW prum %d lok %d | LCD Y prum %d lok %d\n", (int)pb2_n, (int)(ra / pb2_n), (int)(rl / pb2_n), (int)(ya / pb2_n), (int)(yl / pb2_n)); }
    pb2_n = 0; pb2_last = 0; pb4c_n = pb4c_min = pb4c_max = 0;   /* T1: velikosti za klip */
}
/* ── PB1 / PB7 (driv lvplay, jen s debug kitem; tapi v11 udalosti DECODED + READ / FRAME) ──
 * PB1 (08.10., vyzkum rychlosti prehravani: 5.7K CF dekod 49 ms, zobrazeno 16,3 sn/s ⇒ ~12 ms/snimek mimo HW dekod): casova osa — rezie volani
 * dec_live (tt − hw), cekani dekoderu na buffer (wait), stari bufferu (age), zahozene stare / predcasne. 48 po sobe jdoucich dekodu
 * (od 30. v realnem case) + 48 cteni, souhrn. PB7 (FX527, „klip se zastavi, zvuk jede, obraz stoji“): otisk OBSAHU dekodovaneho snimku
 * (64 slov v prvnich 2 MB oblasti slotu, nekesovane; sum senzoru ⇒ dva ruzne snimky nikdy shodne). Radky PnnSUM pri CLIP_END, formaty beze zmeny. */
#define TL_N 48
#define PB1_NB 8   /* >= PL_NSB lvplay (buffery ctecky) */
static volatile uint32_t pb1_bt[PB1_NB];   /* cas, kdy ctecka buffer dokoncila */
static uint16_t tl_k[TL_N], tl_ck[TL_N], tl_w[TL_N], tl_tt[TL_N], tl_hw[TL_N], tl_age[TL_N], tl_fl[TL_N]; static uint32_t tl_t[TL_N], tl_n = 0;
static uint16_t tr_k[TL_N], tr_dt[TL_N], tr_ck[TL_N]; static uint8_t tr_fi[TL_N]; static uint32_t tr_t[TL_N]; static volatile uint32_t tr_n = 0;
static uint32_t tl_wsum = 0, tl_ovsum = 0, tl_cnt = 0; static volatile uint32_t tl_ok0 = 0;   /* dekodu v sezeni pri startu klipu */
static uint8_t tl_lk[TL_N], tl_lkm[TL_N]; static uint32_t tl_lksum = 0, tl_lkus = 0;   /* FX67: pokusu TryLock a ms v nem (LF->dec_diag) */
static uint32_t tl_end = 0, tl_late0 = 0, tl_early0 = 0, tl_dcw0 = 0;
static uint32_t pb7_n = 0, pb7_same = 0, pb7_run = 0, pb7_max = 0, pb7_maxk = 0, pb7_maxt = 0, pb7_h = 0, pb7_k = 0xFFFFFFFFu, pb7_runk = 0, pb7_runt = 0;
static void pb1_dec(const struct lvplay_tframe *f)   /* DECODED (uloha sezeni): po dec_live, zdroj jeste drzi dekoder */
{
    const int rec = (f->fl & 7u) == 1u && f->ok - tl_ok0 >= 30u;   /* realny cas, bez pauzy, ne 1. snimek, od 30. dekodu klipu */
    const uint32_t tt = (uint32_t)get_ms_clock() - f->t0, wait = tl_end && rec ? f->t0 - tl_end : 0, age = f->slot < PB1_NB ? f->t0 - pb1_bt[f->slot] : 0;
    uint32_t d[10] = { 0 }; if (LF) LF->dec_diag(d, 10);   /* FX67 */
    if (rec) { tl_wsum += wait; tl_ovsum += tt > f->hw_us / 1000u ? tt - f->hw_us / 1000u : 0; tl_cnt++; tl_lksum += d[8]; tl_lkus += d[9];
        if (tl_n < TL_N) { const uint32_t q = tl_n++; tl_k[q] = (uint16_t)f->k; tl_lk[q] = (uint8_t)d[8]; tl_lkm[q] = (uint8_t)(d[9] / 1000u > 255u ? 255u : d[9] / 1000u); tl_ck[q] = (uint16_t)f->ck;
            tl_w[q] = (uint16_t)wait; tl_tt[q] = (uint16_t)tt; tl_hw[q] = (uint16_t)(f->hw_us / 1000u); tl_age[q] = (uint16_t)(age > 65535u ? 65535u : age); tl_t[q] = f->t0 - f->t_start;
            tl_fl[q] = (uint16_t)(((f->late - tl_late0) & 0xFu) | ((f->early - tl_early0) & 0xFu) << 4 | ((f->dcw - tl_dcw0) > 255u ? 255u : (f->dcw - tl_dcw0)) << 8); } }
    tl_end = (uint32_t)get_ms_clock(); tl_late0 = f->late; tl_early0 = f->early; tl_dcw0 = f->dcw;
}
static void pb1_read(const struct lvplay_tframe *f)   /* READ (uloha ctecky): buffer dokoncen */
{
    if (f->slot < PB1_NB) pb1_bt[f->slot] = (uint32_t)get_ms_clock();
    if ((f->fl & 3u) == 1u && f->ok - tl_ok0 >= 30u && tr_n < TL_N) { const uint32_t q = tr_n++; tr_k[q] = (uint16_t)f->k; tr_dt[q] = (uint16_t)f->dt; tr_fi[q] = (uint8_t)f->fi; tr_t[q] = f->t0 - f->t_start; tr_ck[q] = (uint16_t)f->ck; }
}
static void pb7_frame(const struct lvplay_tframe *f)   /* FRAME: novy dekodovany snimek (img = necache pixel (0,0) slotu) */
{
    if (f->k == pb7_k) return;
    const uint32_t u = (uint32_t)f->img; uint32_t h = 0;
    for (uint32_t i = 0; i < 64u; i++) h = (h << 7 | h >> 25) ^ MEM((u + i * 32749u + 1024u) & ~3u);
    if (pb7_n && h == pb7_h) { if (!pb7_run) { pb7_runk = f->k; pb7_runt = (uint32_t)get_ms_clock() - f->t_start; } pb7_run++; pb7_same++;
        if (pb7_run > pb7_max) { pb7_max = pb7_run; pb7_maxk = pb7_runk; pb7_maxt = pb7_runt; } }
    else pb7_run = 0;
    pb7_n++; pb7_h = h; pb7_k = f->k;
}
/* DS1 (18.12.): zaznam posledniho HW dekodu >= 100 ms z lvfix — syrove (8 slov / radek, rozklad tools/ds1_decode.py); po vypisu [2] = 0 */
#define DS1_SZ 568   /* DS3 (FX1101): + stopa dispecera 152 slov */
extern volatile uint32_t __attribute__((weak)) lvfix_ds1[10];
extern volatile uint32_t *volatile lvfix_ds1_rec __attribute__((weak));
static uint32_t ds1_ts = 0;   /* start proudu (z LVPLAY_TP_DECODED; CLIP_END t_start nenese) */
static void ds1_print(const struct lvplay_tframe *f)
{
    if (!lvfix_ds1 || !&lvfix_ds1_rec) return;
    volatile uint32_t *const R = lvfix_ds1_rec;
    PB_SP("DS1 pomale HW dekody (od bootu): nad 40 ms %d, od 100 ms %d, max %d us | zaznam %d | ts %d\n", (int)lvfix_ds1[0], (int)lvfix_ds1[1], (int)lvfix_ds1[3], (int)lvfix_ds1[2], (int)ds1_ts);
    PB_SP("DS4 DEC_START (od bootu): pod 1 ms %d, 1-20 ms %d, 20-40 ms %d, od 40 ms %d, max %d us\n", (int)lvfix_ds1[5], (int)lvfix_ds1[6], (int)lvfix_ds1[7], (int)lvfix_ds1[8], (int)lvfix_ds1[4]);
    if (!lvfix_ds1[2] || !R) return;
    for (int i = 0; i < DS1_SZ; i += 8) PB_SP("DS1 %d: %x %x %x %x %x %x %x %x\n", i, (int)R[i], (int)R[i + 1], (int)R[i + 2], (int)R[i + 3], (int)R[i + 4], (int)R[i + 5], (int)R[i + 6], (int)R[i + 7]);
    lvfix_ds1[2] = 0;
}
static void pb1_sess(void) { tl_n = 0; tr_n = 0; tl_wsum = tl_ovsum = tl_cnt = tl_lksum = tl_lkus = 0; tl_ok0 = 0; pb7_n = pb7_same = pb7_run = pb7_max = pb7_maxk = pb7_maxt = pb7_h = pb7_runk = pb7_runt = 0; pb7_k = 0xFFFFFFFFu; }
static void pb1_clip_end(const struct lvplay_tframe *f)   /* driv lvplay pb1_dump: radky PB1 pred PB2 + nulovani */
{
    const uint32_t c = tl_cnt ? tl_cnt : 1u;
    PB_SP("PB1 %s — %s: v realnem case (od 30. sn.) %d dekodu: rezie volani mimo HW prum %d ms, cekani mezi dekody prum %d ms | TryLock prum %d.%d pokusu, %d ms\n",
          f->tag ? f->tag : "-", f->clip ? f->clip : "-", (int)tl_cnt, (int)(tl_ovsum / c), (int)(tl_wsum / c), (int)(tl_lksum / c), (int)(tl_lksum * 10u / c % 10u), (int)(tl_lkus / c / 1000u));
    if (tl_n) { PB_SP("PB1 TL dekod (t ms od startu | k snimek, ck hodiny | w = od konce minuleho dekodu | tt volani | hw | age = buffer cekal | l/e/n = zahozene stare / predcasne / bez bufferu | lk = pokusu TryLock / ms):\n");
        for (uint32_t q = 0; q < tl_n; q++) PB_SP(" %d k%d ck%d w%d tt%d hw%d age%d l%d e%d n%d lk%d/%d\n", (int)tl_t[q], tl_k[q], tl_ck[q], tl_w[q], tl_tt[q], tl_hw[q], tl_age[q], tl_fl[q] & 0xF, (tl_fl[q] >> 4) & 0xF, tl_fl[q] >> 8, tl_lk[q], tl_lkm[q]); }
    if (tr_n) { PB_SP("PB1 TL cteni (t ms | karta | k snimek, ck hodiny pri dokonceni | dt ms):\n");
        for (uint32_t q = 0; q < tr_n; q++) PB_SP(" %d %s k%d ck%d dt%d\n", (int)tr_t[q], tr_fi[q] ? "B" : "A", tr_k[q], tr_ck[q], tr_dt[q]); }
    ds1_print(f);
    tl_n = 0; tr_n = 0; tl_wsum = tl_ovsum = tl_cnt = tl_lksum = tl_lkus = 0; tl_ok0 = f->ok;
}
static int ext_pb_ev(int ev, const struct lvplay_tframe *f)   /* uloha sezeni prehravace (READ: uloha ctecky) — nic neblokovat */
{
    switch (ev) {
        case LVPLAY_TP_DECODED:  ds1_ts = f->t_start; pb4_probe(f->src, f->src_sz); if (EXT_DBGKIT) pb1_dec(f); return 0;
        case LVPLAY_TP_SHOWN:    pls_shown(f); pb2_step(f); return 0;   /* FX872: rychlost PL720 v uloze sezeni */
        case LVPLAY_TP_CLIP_N:   return (int)(pb2_n + tl_cnt + tr_n);
        case LVPLAY_TP_CLIP_END: pb1_clip_end(f); pb2_clip_end(f);
            PB_SP("PB7 obsah dekodu: snimku %d, shodnych s predchozim %d, nejdelsi beh %d (od k %d, t %d ms od startu proudu)\n", (int)pb7_n, (int)pb7_same, (int)pb7_max, (int)pb7_maxk, (int)pb7_maxt); return 0;
        case LVPLAY_TP_SESS:     pb2_sess_reset(); pb1_sess(); return 0;
        case LVPLAY_TP_READ:     if (EXT_DBGKIT) pb1_read(f); return 0;
        case LVPLAY_TP_FRAME:    if (EXT_DBGKIT) pb7_frame(f); return 0;
    }
    return 0;
}
static void ext_pb_stat(struct lvplay_tstat *s)
{
    s->pb2_n = pb2s_n; s->pb2_rzero = pb2s_rz; s->pb2_lblack = pb2s_lb;
    s->pb2_ra = pb2s_ra; s->pb2_rl = pb2s_rl; s->pb2_ya = pb2s_ya; s->pb2_yl = pb2s_yl;
    s->wr_rel = pb2s_wr; s->wr_exp = pb2s_wexp;
    s->pb4_n = pb4c_n; s->pb4_min = pb4c_min; s->pb4_max = pb4c_max;
}
static const struct lvplay_tprobe ext_pb = { .ev = ext_pb_ev, .stat = ext_pb_stat };

/* ── pripojeni (lvtest.c: t0_attach po T->set_tick, lvtest_deinit pred T->set_tick(0)) ── */
static void ext_attach(void) { if (T) T->set_probe(&ext_pb); }   /* opakovane volani neskodi (t0_attach se vola i z menu) */
static void ext_detach(void) { if (T) T->set_probe(0); }
