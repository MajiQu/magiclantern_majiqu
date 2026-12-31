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
    tl_n = 0; tr_n = 0; tl_wsum = tl_ovsum = tl_cnt = tl_lksum = tl_lkus = 0; tl_ok0 = f->ok;
}
static int ext_pb_ev(int ev, const struct lvplay_tframe *f)   /* uloha sezeni prehravace (READ: uloha ctecky) — nic neblokovat */
{
    switch (ev) {
        case LVPLAY_TP_DECODED:  pb4_probe(f->src, f->src_sz); if (EXT_DBGKIT) pb1_dec(f); return 0;
        case LVPLAY_TP_SHOWN:    pls_shown(f); p7c_shown(f); pb2_step(f); return 0;   /* FX872: rychlost PL720 v uloze sezeni */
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
