/* lvtest_ext.c — UK9 (11.11.2026, user: „hlavne at je vse v jinych modulech … jen at to nespini samotne moduly, musi to byt separatne“):
 * testovaci orchestrace a vzorkovani OSTATNICH produkcnich modulu (crop_rec, lvplay, mlv_lite, ui). Vlozeno do lvtest.c (#include za cscan_core.c),
 * sdili jeho staticke ukazatele T (lvplay tapi) a LF (lvfix api). Produkcni modul nese jen produkt + read-only stav / produktove API, ktere test vola;
 * co test meri a vyhodnocuje, je tady. Bez lvtest se z tohoto souboru nic nevola (prod sada = tytez .mo bez lvdbg/lvtest).
 *
 * Pripojeni: ext_attach() / ext_detach() vola lvtest.c (t0_attach / lvtest_deinit) — memory research_2026_11_11_uklid/KRIZOVE.md „UK9-1“. */

extern volatile int __attribute__((weak)) lvfix_dbgkit;   /* debug kit (lvdbg) — FXC3 jen s nim, jako driv v lvplay */
#define EXT_DBGKIT (&lvfix_dbgkit && lvfix_dbgkit)

/* ── PB2/PB4: HLIDAC OBRAZU PREHRAVACE (driv lvplay.c PB2/PB4/FXC3, UK6 PL_PROBE) — tapi v7 set_probe ──
 * PB2 (09.10., user: rano 4.1K po prepnuti z 1080p = „rozsypany sum“, odpoledne 5.7K podruhe po sobe = „jen cerno“; dekoder 0 chyb,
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
static uint32_t fxc_n = 0, fxc_15 = 0, fxc_6 = 0, fxc_ji = 0, fxc_last = 0, fxc_k17 = 0;   /* FXC3 (jen kit): vzorky 110C0 / konfig EEKO u snimku PB2 */
static void pb2_sess_reset(void) { fxc_n = fxc_15 = fxc_6 = fxc_ji = fxc_last = fxc_k17 = 0; pb2_n = 0; pb2_last = 0; pb4c_n = pb4c_min = pb4c_max = 0; pb2s_n = pb2s_rz = pb2s_lb = pb2s_ra = pb2s_rl = pb2s_ya = pb2s_yl = 0; pb2s_wr = pb2s_wexp = 0; }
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
    pb2_raw(f->img, f->W, f->H, f->pitch, q); pb2_yuv(q);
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
            PB_SP(" %d k%d s%d | R %d/%d/%d lok %d | Y %d lok %d | nk %d | W %d → %d st %x | ZDROJ %d B %08x %08x nul %d/1000 SOF3 P%d %dx%d Nf%d\n", (int)pb2_t[q], pb2_k[q], pb2_sl[q],
               pb2_rmn[q], pb2_ra[q], pb2_rmx[q], pb2_rl[q], pb2_ya[q], pb2_yl[q], pb2_nk[q], (int)pb2_w0[q], (int)pb2_w1[q], pb2_wst[q],
               (int)pb2_ssz[q], (unsigned)pb2_sb0[q], (unsigned)pb2_sb4[q], pb2_szm[q], pb2_sP[q], pb2_sX[q], pb2_sY[q], pb2_sNf[q]); }
        PB_SP("PB2 souhrn (%d vzorku): RAW prum %d lok %d | LCD Y prum %d lok %d\n", (int)pb2_n, (int)(ra / pb2_n), (int)(rl / pb2_n), (int)(ya / pb2_n), (int)(yl / pb2_n)); }
    pb2_n = 0; pb2_last = 0; pb4c_n = pb4c_min = pb4c_max = 0;   /* T1: velikosti za klip */
}
static int ext_pb_ev(int ev, const struct lvplay_tframe *f)   /* uloha sezeni prehravace — nic neblokovat */
{
    switch (ev) {
        case LVPLAY_TP_DECODED:  pb4_probe(f->src, f->src_sz); return 0;
        case LVPLAY_TP_SHOWN:    pb2_step(f); return 0;
        case LVPLAY_TP_CLIP_N:   return (int)pb2_n;
        case LVPLAY_TP_CLIP_END: pb2_clip_end(f); return 0;
        case LVPLAY_TP_SESS:     pb2_sess_reset(); return 0;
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
