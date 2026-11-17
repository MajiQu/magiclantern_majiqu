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
static int r58_run(const struct lvplay_tframe *f);   /* R58 (nize) */
static int r58_want(void);   /* R58B (nize): dotaz FULLRES_Q */
static int ext_pb_ev(int ev, const struct lvplay_tframe *f)   /* uloha sezeni prehravace — nic neblokovat (vyjimka FULLRES: pred alokaci sezeni) */
{
    switch (ev) {
        case LVPLAY_TP_DECODED:  pb4_probe(f->src, f->src_sz); return 0;
        case LVPLAY_TP_SHOWN:    pb2_step(f); return 0;
        case LVPLAY_TP_CLIP_N:   return (int)pb2_n;
        case LVPLAY_TP_CLIP_END: pb2_clip_end(f); return 0;
        case LVPLAY_TP_SESS:     pb2_sess_reset(); return 0;
        case LVPLAY_TP_FULLRES:  return r58_run(f);   /* R58 (v8): jen kdyz je „5.8K decode test“ ON, jinak 0 = prehravac pokracuje jako driv */
        case LVPLAY_TP_FULLRES_Q: return r58_want();  /* R58B (v9): ON ⇒ prehravac prepne do 3x3 i z 1x3 / 1x1 */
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
/* ── R58 (FX669, 17.11.2026; memory research_2026_11_17_og_rec_play/B_PLAY_SYNTEZA.md §1, §5 krok 2): RECON HW DEKODERU NA 1 SNIMKU 5.8K (5784x3856) ──
 * Otazka pred prehravanim 5.8K: dekoduje HW dekoder 5D3 snimek 20–23 MB siroky 5784 px? Nikdy mereno: nejvetsi dekodovany snimek <= 7,25 MB, nejsirsi 4096 px [M];
 * FX531 7,25–11 MB v zivem x5 ⇒ −100 (maska 0x3131C ≠ 0, dekoder ale dobehl). Hypotezy [O]: H-SIZE (vnitrni mez ~8 MB) vs H-LV (dlouhy dekod v zivem LV).
 * Jen RUCNE: menu „5.8K decode test“ = ON (jednorazove, neuklada se) a PLAY, kdyz je nejnovejsi klip 5.8K ⇒ prehravac prepne do 3x3 (RAW video VYP) a PRED
 * alokaci sezeni zavola LVPLAY_TP_FULLRES ⇒ r58_run (uloha prehravace, smi blokovat ~6 s pod krytem „Opening player“), pak sezeni konci bez prehravani:
 *   pamet: cil xb·H = 39 030 432 B srm_malloc (1 blok SRM 0x2728000 B) PRVNI, zdroj 1. VIDF tmp_malloc (shoot); 1. VIDF z .MLV (CF);
 *   A = dec_paused (PauseLiveView, plny zamek jako kalibrace SER30, roztec ze Setupu = xb); B = dec_live (zive LV, roztec xb) jen kdyz A proslo;
 *   pred kazdym dekodem cil vyplnen 0xA5 (nezapsane misto); mereni: navrat, maska, HW us, ukazatel WR po (dec_diag), 16 radku: podil 0xA5A5 a min/prum/max px
 *   zvlast x < 4096 a x >= 4096, otisk radku (A vs B), vyrezy 64x64 px (x 2048 a 4096, stred vysky) z A do R58nn.BIN (offline srovnani tools/lj92_decode.py).
 * Bezpecnost: EDMAC WR nezapise vic nez xb·H od cile (yb = H − 1); navrat > 0 = timeout semaforu 500 ms v lvfix (dekoder mozna bezi dal) ⇒ pamet se NEUVOLNI
 * (do restartu), dalsi dekod nebezi, hlaseni „TIMEOUT - restart camera“; po vypinaci nic (ani Resume, zapis, free). Nic v lvfix/lvplay se nemeni (jen tapi v8). */
void PauseLiveView(void); int ResumeLiveView(void);
static int r58_arm = 0;   /* menu „5.8K decode test“ (neuklada se; po 1 pokusu zpet OFF) */
static volatile int r58_show = 0, r58_ok = 0; static char r58_res[64] = "", r58_fn[24] = "";
#define R58_LB 6144u    /* log (fio_malloc pri behu — zadna .bss, feedback_blob_modulu) */
#define R58_CW 64u      /* vyrez: px */
#define R58_CR 112u     /* vyrez: B na radek (64 px · 14 b) */
static char *r58_lb = 0; static int r58_n = 0;
#define R58_AP(...) do { if (r58_lb && r58_n < (int)R58_LB - 2) { r58_n += snprintf(r58_lb + r58_n, R58_LB - r58_n, __VA_ARGS__); \
                         if (r58_n > (int)R58_LB - 2) r58_n = R58_LB - 2; } } while (0)
struct r58_st { uint32_t a5[2], hw[2], mn[2], mx[2], sum[2], np[2], h; };   /* [0] x < 4096, [1] x >= 4096 */
static void r58_stats(const uint8_t *img, uint32_t xb, uint32_t W, uint32_t H, struct r58_st *s)   /* img nekesovany; xb sude ⇒ radky 16b zarovnane */
{
    const uint32_t xs = 4096u / 8u * 14u;   /* 7168 B = pixel x 4096 */
    memset(s, 0, sizeof(*s)); s->mn[0] = s->mn[1] = 0xFFFFu; uint32_t h = 2166136261u;
    for (uint32_t k = 0; k < 16u; k++) {
        const volatile uint16_t *r = (const volatile uint16_t *)(img + ((2u * k + 1u) * H / 32u) * xb);
        for (uint32_t i = 0; i < xb / 2u; i++) { const uint32_t v = r[i], z = 2u * i >= xs; s->hw[z]++; if (v == 0xA5A5u) s->a5[z]++; h = (h ^ v) * 16777619u; }
        for (uint32_t g = 0; g < W / 8u; g += 3u) {   /* kazda 3. skupina 8 px (14 B = 7 slov) */
            uint16_t q[7]; uint32_t v[8]; for (uint32_t j = 0; j < 7u; j++) q[j] = r[g * 7u + j];
            pb2_unpack8(q, v); const uint32_t z = g * 14u >= xs;
            for (int j = 0; j < 8; j++) { if (v[j] < s->mn[z]) s->mn[z] = v[j]; if (v[j] > s->mx[z]) s->mx[z] = v[j]; s->sum[z] += v[j]; s->np[z]++; }
        }
    }
    s->h = h;
}
static int r58_wr_ok(const uint32_t *d, uint32_t need) { return (d[3] & 0x3FFFFFFFu) - (d[0] & 0x3FFFFFFFu) == need; }   /* ukazatel WR po = cil + xb·H */
static int r58_full(const struct r58_st *s) { return s->a5[0] * 100u <= s->hw[0] && s->a5[1] * 100u <= s->hw[1]; }   /* nezapsano <= 1 % (0xA5A5 jako data ~1/65536) */
static void r58_log_dec(const char *tag, int r, uint32_t mask, uint32_t tus, uint32_t wms, const uint32_t *d, uint32_t need, const struct r58_st *s)
{
    R58_AP("R58 %s: navrat %d maska %x | HW %d us, volani %d ms | WR kanal %x: %x -> %x (po - cil %d, ocekavano %d ⇒ %s) stav %x | RD %x stav %x | zamek %d pokusu %d us\n",
           tag, r, (unsigned)mask, (int)tus, (int)wms, (unsigned)d[1], (unsigned)d[2], (unsigned)d[3], (int)((d[3] & 0x3FFFFFFFu) - (d[0] & 0x3FFFFFFFu)), (int)need,
           r58_wr_ok(d, need) ? "PRESNE" : "JINAK", (unsigned)d[4], (unsigned)d[5], (unsigned)d[6], (int)d[8], (int)d[9]);
    R58_AP("R58 %s obsah (16 radku): x < 4096 px min %d prum %d max %d, nezapsano (A5A5) %d / %d | x >= 4096 px min %d prum %d max %d, nezapsano %d / %d | otisk %x\n",
           tag, (int)s->mn[0], s->np[0] ? (int)(s->sum[0] / s->np[0]) : -1, (int)s->mx[0], (int)s->a5[0], (int)s->hw[0],
           (int)s->mn[1], s->np[1] ? (int)(s->sum[1] / s->np[1]) : -1, (int)s->mx[1], (int)s->a5[1], (int)s->hw[1], (unsigned)s->h);
}
static void r58_boot(const char *t)   /* R58B: 1 radek do BOOTFIX (jako PK1; jen pres fio_ok, po vypinaci nic) */
{
    if (cs_pwr() || !LF || !LF->fio_ok()) return;
    FILE *fb = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT"); if (!fb) return;
    char b[160]; const int n = snprintf(b, sizeof(b), "t=%d %s\n", (int)get_ms_clock(), t); FIO_WriteFile(fb, b, n); FIO_CloseFile(fb);
}
static int r58_want(void) { return r58_arm && (st == ST_OFF || st == ST_DONE); }   /* jen rucne, ne za autotestu; dotaz z ticku prehravace — nic neblokovat */
static int r58_run(const struct lvplay_tframe *f)   /* LVPLAY_TP_FULLRES (uloha prehravace, pred alokaci sezeni); 1 = zpracovano */
{
    if (!f || !f->path) return 0;
    if (!r58_want()) {   /* R58B: duvod do PnnSUM (+ BOOTFIX, kdyz byl test zapnuty) */
        const char *why = !r58_arm ? "5.8K decode test OFF" : "bezi autotest";
        if (f->log && *f->log_n < f->log_sz - 2) { *f->log_n += snprintf(f->log + *f->log_n, f->log_sz - *f->log_n, "R58 skipped: %s (klip %s)\n", why, f->path);
                                                   if (*f->log_n > f->log_sz - 2) *f->log_n = f->log_sz - 2; }
        if (r58_arm) { char t[96]; snprintf(t, sizeof(t), "R58 skipped: %s (klip %s)", why, f->path); r58_boot(t); }
        return 0; }
    r58_arm = 0; r58_show = 0; r58_ok = 0; r58_fn[0] = 0;
    {   char t[120]; snprintf(t, sizeof(t), "R58 armed => start: klip %s %dx%d, 1. VIDF %d B, lv %d", f->path, (int)f->W, (int)f->H, (int)f->src_sz, (int)lv); r58_boot(t); }
    const uint32_t W = f->W, H = f->H, sz = f->src_sz, xb = W / 8u * 14u, need = xb * H, t0 = (uint32_t)get_ms_clock();
    void *dm = 0, *sm = 0; uint8_t *dst = 0, *src = 0, *cb = 0; int keep = 0, rA = -99, rB = -99, okA = 0, okB = 0, got = -1;
    uint32_t mA = 0, tusA = 0, tusB = 0, wA = 0, wB = 0, dA[10] = { 0 }, dB[10] = { 0 }, P = 0, Y = 0, X = 0, Nf = 0, y0 = 0;
    struct r58_st sa, sb; memset(&sa, 0, sizeof(sa)); memset(&sb, 0, sizeof(sb));
    r58_lb = fio_malloc(R58_LB + 2u * R58_CW * R58_CR + 64u); r58_n = 0;   /* log + vyrezy (nekesovane ⇒ primo FIO_WriteFile) */
    cb = r58_lb ? (uint8_t *)r58_lb + R58_LB : 0;
    R58_AP("R58 lvtest %s | 5.8K decode test (B_PLAY §5 krok 2) | klip %s %dx%d @%d,%d | 1. VIDF @%d %d B | cil xb %d x %d r. = %d B | lv %d pauza %d | KONFIG: A dec_paused, B dec_live jen po A OK, vypln A5, timeout lvfix 500 ms\n",
           LVTEST_BUILD, f->path, (int)W, (int)H, (int)f->cx, (int)f->cy, (int)f->v0off, (int)sz, (int)xb, (int)H, (int)need, (int)lv, (int)LV_PAUSED);
    if (!LF || cs_pwr() || !LF->fio_ok() || !lv || LV_PAUSED || RECORDING || (W & 7u) || W <= 4096u || W > 8192u || H < 64u || H > 4096u || sz < (1u << 20) || sz > (32u << 20)) {
        R58_AP("R58 NELZE: podminky (lvfix %d, vypinac %d, W %d, H %d, snimek %d B)\n", LF ? 1 : 0, cs_pwr(), (int)W, (int)H, (int)sz);
        snprintf(r58_res, sizeof(r58_res), "not run (conditions)"); goto done; }
    dm = srm_malloc(need + 0x1000u); sm = dm ? tmp_malloc(sz + 0x2000u) : 0;   /* B_PLAY §2: velky cil (srm) PRVNI, pak zdroj (shoot) */
    R58_AP("R58 PAMET: cil srm_malloc %d B ⇒ %x, zdroj tmp_malloc %d B ⇒ %x\n", (int)(need + 0x1000u), (unsigned)dm, (int)(sz + 0x2000u), (unsigned)sm);
    if (!dm || !sm) { snprintf(r58_res, sizeof(r58_res), "not enough memory"); goto done; }
    sync_caches();
    dst = (uint8_t *)((((uint32_t)dm + 0xFFFu) & ~0xFFFu) | 0x40000000u); src = (uint8_t *)((((uint32_t)sm + 0xFFFu) & ~0xFFFu) | 0x40000000u);   /* 4 kB: CreateMemorySuite zaokrouhli */
    {   const uint32_t tr = (uint32_t)get_ms_clock(); FILE *fp = FIO_OpenFile(f->path, O_RDONLY | O_SYNC);
        if (fp) { if (FIO_SeekSkipFile(fp, (int64_t)f->v0off, SEEK_SET) == (int64_t)f->v0off) got = FIO_ReadFile(fp, src, sz); FIO_CloseFile(fp); }
        for (uint32_t i = 0; i + 10u < 512u && i + 10u < sz && got == (int)sz; i++) if (src[i] == 0xFFu && src[i + 1] == 0xC3u) {   /* SOF3: FF C3 Lf(2) P Y(2) X(2) Nf (jako PB4) */
            P = src[i + 4]; Y = (uint32_t)src[i + 5] << 8 | src[i + 6]; X = (uint32_t)src[i + 7] << 8 | src[i + 8]; Nf = src[i + 9]; break; }
        R58_AP("R58 CTENI 1. VIDF: %d / %d B za %d ms | LJ92 SOF3 P %d, Y %d, X %d, Nf %d\n", got, (int)sz, (int)((uint32_t)get_ms_clock() - tr), (int)P, (int)Y, (int)X, (int)Nf); }
    if (got != (int)sz) { snprintf(r58_res, sizeof(r58_res), "cannot read the first frame"); goto done; }
    /* A: dec_paused (LV v pauze, plny zamek) */
    memset(dst, 0xA5, need);
    PauseLiveView(); msleep(500);
    {   const uint32_t ta = (uint32_t)get_ms_clock(); rA = LF->dec_paused(src, sz, dst, W, H, &tusA, &mA); wA = (uint32_t)get_ms_clock() - ta; LF->dec_diag(dA, 10); }
    if (cs_pwr()) return 1;   /* pravidlo 1: po vypinaci nic (ani Resume, zapis, free) */
    ResumeLiveView();
    if (rA > 0) keep = 1;   /* timeout semaforu ⇒ dekoder mozna bezi dal ⇒ pamet drzet */
    {   const uint32_t tw = (uint32_t)get_ms_clock(); while ((!lv || LV_PAUSED) && (uint32_t)get_ms_clock() - tw < 8000u && !cs_pwr()) msleep(100); }
    if (cs_pwr()) return 1;
    msleep(1500);
    r58_stats(dst, xb, W, H, &sa); r58_log_dec("A dec_paused", rA, mA, tusA, wA, dA, need, &sa);
    okA = rA == 0 && mA == 0 && r58_wr_ok(dA, need) && r58_full(&sa);
    y0 = (H / 2u - R58_CW / 2u) & ~1u;   /* vyrezy z A (i neuspesneho — co dekoder zapsal) */
    if (cb) for (uint32_t c = 0; c < 2u; c++) for (uint32_t r = 0; r < R58_CW; r++)
        memcpy(cb + (c * R58_CW + r) * R58_CR, dst + (y0 + r) * xb + (c ? 4096u : 2048u) / 8u * 14u, R58_CR);
    /* B: dec_live (zive LV, RAW VYP) — jen po uspesnem A */
    if (okA && !keep && lv && !LV_PAUSED && !RECORDING) {
        memset(dst, 0xA5, need);
        const uint32_t tb = (uint32_t)get_ms_clock(); rB = LF->dec_live(src, sz, dst, W, H, xb, &tusB); wB = (uint32_t)get_ms_clock() - tb; LF->dec_diag(dB, 10);
        if (cs_pwr()) return 1;
        if (rB > 1) keep = 1;   /* timeout (ser_dec_live: 1 OK, −100 maska, < 0 pred startem, > 1 semafor) */
        r58_stats(dst, xb, W, H, &sb); r58_log_dec("B dec_live", rB, dB[7], tusB, wB, dB, need, &sb);
        okB = rB == 1 && r58_wr_ok(dB, need) && r58_full(&sb);
        R58_AP("R58 A vs B: otisk 16 radku %s\n", sa.h == sb.h ? "SHODNY" : "RUZNY");
    } else R58_AP("R58 B dec_live: NEBEZI (%s)\n", !okA ? "A neproslo" : keep ? "A timeout" : "LV / REC");
    {   const char *v;   /* VERDIKT = rozhodovaci pravidlo README FX669 */
        if (rA > 0) v = "A TIMEOUT (> 500 ms) ⇒ dekoder 5.8K nedobehl, restart; dalsi = Ghidra casu dekoderu";
        else if (rA < 0) v = "A NEPROBEHLO (dekoder / zamek / pamet suite)";
        else if (mA) v = "H-SIZE: maska i v pauze LV ⇒ HW dekoder 5.8K NEUMI ⇒ prehravani 5.8K jen hlaska";
        else if (!r58_wr_ok(dA, need) || !r58_full(&sa)) v = sa.a5[1] * 100u > sa.hw[1] && sa.a5[0] * 100u <= sa.hw[0] ? "MEZ SIRKY: x < 4096 zapsano, x >= 4096 ne" : "A NEUPLNY zapis (WR / obsah)";
        else if (rB > 1) v = "H-LV TIMEOUT: v pauze OK, zive LV nedobehl ⇒ restart; 5.8K jen dekod v pauze";
        else if (rB == -100) v = "H-LV: v pauze OK, v zivem LV maska ⇒ 5.8K dekod jen v pauze / mezi VD";
        else if (!okB) v = "B NEUPLNY / jiny navrat ⇒ zive LV rusi dekod";
        else if (sa.h != sb.h) v = "A i B OK, ale obsah RUZNY ⇒ zive LV meni data";
        else v = "HW UMI 5.8K (pauza i zive LV, obsah shodny) ⇒ dalsi krok PLAY 5.8K (B_PLAY §5 krok 3)";
        r58_ok = okA && okB && sa.h == sb.h;
        R58_AP("R58 VERDIKT: %s | A %d ms HW, B %d ms HW | celkem %d ms\n", v, (int)(tusA / 1000u), (int)(tusB / 1000u), (int)((uint32_t)get_ms_clock() - t0));
        if (r58_ok) snprintf(r58_res, sizeof(r58_res), "OK %d ms (paused) / %d ms (live)", (int)(tusA / 1000u), (int)(tusB / 1000u));
        else if (keep) snprintf(r58_res, sizeof(r58_res), "TIMEOUT - restart camera");
        else if (rA == 0 && mA) snprintf(r58_res, sizeof(r58_res), "FAIL paused: mask %x", (unsigned)mA);
        else if (okA) snprintf(r58_res, sizeof(r58_res), "paused OK %d ms, live FAIL %d", (int)(tusA / 1000u), rB);
        else snprintf(r58_res, sizeof(r58_res), "FAIL paused: %d mask %x", rA, (unsigned)mA); }
done:
    if (keep) R58_AP("R58 PAMET DRZENA do restartu (cil %x, zdroj %x): dekoder mozna bezi (timeout)\n", (unsigned)dm, (unsigned)sm);
    else { if (sm) free(sm); if (dm) free(dm); }   /* srm_free vrati blok SRM Canonu, kdyz ho nikdo jiny nedrzi */
    if (f->log && *f->log_n < f->log_sz - 2) { *f->log_n += snprintf(f->log + *f->log_n, f->log_sz - *f->log_n, "R58 5.8K decode test: %s (navrat A %d maska %x %d us, B %d %d us) ⇒ R58nn.TXT\n",
                                                                       r58_res, rA, (unsigned)mA, (int)tusA, rB, (int)tusB);
                                               if (*f->log_n > f->log_sz - 2) *f->log_n = f->log_sz - 2; }   /* jako PB_SP (PnnSUM jen s debug kitem) */
    if (r58_lb && !cs_pwr() && LF && LF->fio_ok()) {
        uint32_t fs; int i; char fn[24];
        for (i = 0; i < 100; i++) { snprintf(fn, sizeof(fn), "ML/LOGS/R58%02d.TXT", i); if (FIO_GetFileSize(fn, &fs) != 0) break; }
        if (i < 100) { FILE *fo = FIO_CreateFile(fn); if (fo) { FIO_WriteFile(fo, r58_lb, r58_n); FIO_CloseFile(fo); snprintf(r58_fn, sizeof(r58_fn), "%s", fn + 8); }
            if (cb && got == (int)sz) { snprintf(fn, sizeof(fn), "ML/LOGS/R58%02d.BIN", i);   /* hlavicka 8 slov + vyrez x 2048 + vyrez x 4096 (64 r. po 112 B, 14 b zabalene) */
                uint32_t *hd = (uint32_t *)(cb + 2u * R58_CW * R58_CR); hd[0] = 0x43383552u; hd[1] = W; hd[2] = H; hd[3] = xb; hd[4] = y0; hd[5] = 2048u; hd[6] = 4096u; hd[7] = R58_CW;
                FILE *fb = FIO_CreateFile(fn); if (fb) { FIO_WriteFile(fb, hd, 32); FIO_WriteFile(fb, cb, 2u * R58_CW * R58_CR); FIO_CloseFile(fb); } } }
    }
    if (r58_lb) { fio_free(r58_lb); r58_lb = 0; }
    {   char t[120]; snprintf(t, sizeof(t), "R58 vysledek: %s | A %d maska %x %d us, B %d %d us | %s", r58_res, rA, (unsigned)mA, (int)tusA, rB, (int)tusB, r58_fn[0] ? r58_fn : "-"); r58_boot(t); }
    r58_show = 1;   /* hlaseni az po navratu LV (r58_tick) */
    return 1;
}
static void r58_tick(uint32_t now)   /* z t0_tick (rl_task 10×/s): vysledek az kdyz prehravac skoncil a LV je zpet */
{
    (void)now;
    {   static int arm0 = 0;   /* R58B: zapnuti / vypnuti polozky do BOOTFIX (FX671: „user zapnul, recon nebezel“ — dolozit stav) */
        if (r58_arm != arm0 && !cs_pwr()) { arm0 = r58_arm; r58_boot(r58_arm ? "R58 armed: 5.8K decode test ON (ceka na PLAY s klipem 5.8K, v jakemkoli rezimu LV)" : "R58 disarmed"); } }
    if (!r58_show || cs_pwr() || !T || gui_menu_shown()) return;
    struct lvplay_tstat s; T->stat(&s); if (!s.idle) return;
    r58_show = 0; NotifyBox(10000, "5.8K decode test: %s\nLog ML/LOGS/%s", r58_res, r58_fn[0] ? r58_fn : "-"); beep_times(r58_ok ? 1 : 3);
}
static const struct lvplay_tprobe ext_pb = { .ev = ext_pb_ev, .stat = ext_pb_stat };

/* ── pripojeni (lvtest.c: t0_attach po T->set_tick, lvtest_deinit pred T->set_tick(0)) ── */
static void ext_attach(void) { if (T) T->set_probe(&ext_pb); }   /* opakovane volani neskodi (t0_attach se vola i z menu) */
static void ext_detach(void) { if (T) T->set_probe(0); }
