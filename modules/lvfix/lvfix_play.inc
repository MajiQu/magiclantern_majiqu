/* ═══ PL1 — PREHRAVAC MLV v kamere (03.10.) ═══════════════════════════════════════════════════════════════════
 * Jadro = SER30 (dekod v zivem LV ser_dec_live, WR primo na pozici x 266 / y 61 / roztec 3640, LV cesta TB1 + SV_SEQ,
 * hook e2 bere ser_show = posledni hotovy snimek). Novinky: ovladani jako u novych kamer (pauza, krokovani, posun ±5 s,
 * dalsi/predchozi klip, realny cas / vsechny snimky, smycka), OSD v cernych pruzich letterboxu, info z MLV bloku,
 * WB z klipu (Kelvin), cteni s opakovanim a zmensovanim kusu (SD .M00 diagnostika), sken po 512 B.
 * Ovladani: SET pauza/prehrat · joystick ◀▶ / zadni kolecko = snimek · horni kolecko = ±5 s · joystick ▲▼ = klip
 *           INFO = OSD · Q = rychlost · RATE = smycka · MENU / PLAY / kos = konec (zpet do LV). Kolecka (jen rezim M): horni = klip, zadni = +-5 s.
 * Log: ML/LOGS/PnnSUM.TXT (1 soubor na sezeni, zapis az na konci). */
extern int show_cpu_usage_flag;
static uint32_t pl_tq0 = 0;
static volatile uint32_t pl_keys[16], pl_nkeys = 0;
static volatile int pl_keys_free = 0;
static volatile int pl_switching = 0;   /* PL12: prepnuti klipu do zobrazeni 1. snimku ⇒ OSD „Nacitam“ */
static volatile int pl_hold_dir = 0; static volatile uint32_t pl_hold_t0 = 0, pl_dial_n[2];   /* PL8: drzeni joysticku ⇒ zrychlene posouvani; kolecka pres expozici */   /* PL7: po konci proudu klavesy hned volne (kos/menu nesel ~4 s) */
#define PL_T(tag) SP("CAS %s: %d ms od Prehrat\n", tag, (int)((uint32_t)get_ms_clock() - pl_tq0))   /* ML src/tasks.c (exportovano) */
static int pl_menu_sel = 0, pl_rt = 1, pl_loop = 0, pl_osd = 1;
static volatile int pl_req = 0, pl_pause = 0, pl_clip_req = -1, pl_cur_clip = -1, pl_loading = 0, pl_streaming = 0, pl_need1 = 0, pl_dec_busy = 0, pl_rescan_req = 0;
static volatile int32_t pl_seek_k = -1;
static volatile uint32_t pl_gen = 1, pl_t_base = 0, pl_fr_base = 0, pl_cur_k = 0, pl_cur_fr = 0, pl_eof = 0, pl_skip = 0, pl_t_start = 0, pl_key_t = 0, pl_clear = 0;
static volatile uint32_t pl_W = 0, pl_H = 0;
static uint32_t pl_sgen[2];
static int pl_warm = 0;
static char pl_stat[48] = "SET = play";
static char pl_ph[48] = "";
static char pl_msg[64] = ""; static volatile uint32_t pl_msg_t = 0;
#define PL_MSG(...) do { snprintf(pl_msg, sizeof(pl_msg), __VA_ARGS__); pl_msg_t = (uint32_t)get_ms_clock() | 1u; SP("HLASKA: %s\n", pl_msg); } while (0)
typedef struct { uint32_t fpsn, fpsd, nfr, iso, shut_us, focal, apert, wbmode, kelvin, bpp, black, white, vcls; uint16_t y, mo, d, h, mi; char lens[33]; } pl_info_t;
static pl_info_t pl_inf;
static uint8_t *pl_hbuf = 0;   /* nekesovany, 8 kB: hlavicky + sken */
/* ── cteni s diagnostikou: 4 rezimy (cele / 1 MB / 256 kB / 64 kB kusy), po chybe znovu otevrit ── */
static FILE *pl_f[2];
static const uint32_t pl_chunk[4] = { 0u, 1u << 20, 256u << 10, 64u << 10 };
static volatile uint32_t rd_mode[2], rd_okm[2][4], rd_badm[2][4], rd_dead[2], rd_reopen[2]; static volatile int rd_lastr[2][4];
static uint32_t pl_scan_err[2], pl_scan_off[2], pl_scan_n[2]; static int pl_scan_r[2];
/* SD (B:) zamceny chybovy priznak: sdReadBlk 0xFF6BC848 (Ghidra 03.10.) — drv = 0x39960 (literal ROM 0x6BC360), dev = MEM(drv+4);
 * po 1 chybe prenosu (160 MHz OC) dev+0x50 = 1 a dev+0x4C = 1 ⇒ kazde dalsi cteni vrati 0 bloku az do restartu (SER2/3/30).
 * Oprava: 0x50 = 0, 0x4C = 1 ⇒ Canon pri dalsim cteni sam SD_ReConfiguration (FUN_006bb368) pod svym mutexem (jako sd_uhs sd_reset). */
static volatile int sd_alt_fb = 0;
static volatile uint32_t sd_clr = 0, sd_slowed = 0, sd_f38 = 0, sd_f4c = 0, sd_f50 = 0;
static uint32_t sd_dev(void) { uint32_t d = MEM(0x39960u + 4u); return (d >= 0x1000u && d < 0x40000000u && !(d & 3u)) ? d : 0; }
static void sd_regs_sp(const char *tag) { SP("SD %s: dev %x 38=%x 4c=%x 50=%x | C0400600..28:", tag, (unsigned)sd_dev(), sd_dev() ? (unsigned)MEM(sd_dev() + 0x38u) : 0, sd_dev() ? (unsigned)MEM(sd_dev() + 0x4Cu) : 0, sd_dev() ? (unsigned)MEM(sd_dev() + 0x50u) : 0);
    for (uint32_t a = 0xC0400600u; a <= 0xC0400628u; a += 4u) SP(" %x", (unsigned)MEM(a)); SP("\n"); }
static void pl_sd_fix(void)
{
    uint32_t d = sd_dev(); if (!d) return;
    sd_f38 = MEM(d + 0x38u); sd_f4c = MEM(d + 0x4Cu); sd_f50 = MEM(d + 0x50u);
    if (sd_f50) { MEM(d + 0x50u) = 0; MEM(d + 0x4Cu) = 1; sd_clr++; }
}
/* PL4: TAKT SD JEN PRO PREHRAVANI. sd_uhs (160 MHz preset nalezeny brute-force pro ZAPIS; pro 192/240 MHz ma sd_uhs pro cteni
 * vlastni nizsi hodnoty ReadClock5D3 ⇒ cteni na vysokem taktu je zname slabe misto). Hodnoty do registru C04006xx zapisuje hook
 * sd_setup_mode_in pri kazde rekonfiguraci z jeho statickeho pole uhs_vals[9] ⇒ najdeme ho v pameti modulu podle tabulky uhs_regs
 * (C0400600,04,10,14,18,24,28,1C,20) a pole sdr50_700D hned za ni; uhs_vals = jediny jiny vyskyt aktualnich 160 MHz hodnot v okoli.
 * Prepnuti = prepsat uhs_vals na sdr50 (96 MHz) + dev+0x4C = 1 ⇒ Canon sam rekonfiguruje pri dalsim cteni. Po konci zpet 160 + rekonfigurace. */
static int pl_sdclk = 1;   /* menu: 0 = 160 MHz (OC), 1 = 96 MHz pri prehravani, 2 = TEST 160 MHz alt (sdr_160MHz1) s navratem na 96 pri chybach */
static uint32_t *sd_uhs_regs = 0, *sd_uhs_vals = 0, sd_vals_save[9]; static int sd_switched = 0, sd_find_r = 0;
static const uint32_t sd_regs_pat[9] = { 0xC0400600u, 0xC0400604u, 0xC0400610u, 0xC0400614u, 0xC0400618u, 0xC0400624u, 0xC0400628u, 0xC040061Cu, 0xC0400620u };
static const uint32_t sd_v50[9]  = { 3u, 3u, 4u, 0x1D000301u, 0u, 0x201u, 0x201u, 0x100u, 4u };   /* sd_uhs sdr50_700D (96 MHz) */
static const uint32_t sd_v1601[9] = { 3u, 2u, 1u, 0x1D000001u, 0u, 0x201u, 0x201u, 0x100u, 1u };   /* sdr_160MHz1 */
static const uint32_t sd_v192[9]  = { 8u, 3u, 4u, 0x1D000301u, 0u, 0x201u, 0x201u, 0x100u, 4u };   /* sdr_192MHz */
static int sd_eq(uint32_t a, const uint32_t *v) { for (int k = 0; k < 9; k++) if (MEM(a + 4u * k) != v[k]) return 0; return 1; }
static int sd_find_uhs(void)   /* PL5: poradi statickych poli GCC neni dane (PL4: -2) ⇒ konst. tabulku poznat podle sousedu */
{
    if (sd_uhs_vals) return 1;
    uint32_t me = (uint32_t)&pl_sdclk & ~0x40000000u, lo = me > 0x02000000u ? me - 0x02000000u : 0x00100000u, hi = me + 0x02000000u;
    if (hi > 0x1FF00000u) hi = 0x1FF00000u;
    uint32_t cur[9]; for (int k = 0; k < 9; k++) cur[k] = MEM(sd_regs_pat[k]);
    int ntab = 0;
    for (uint32_t a = lo; a < hi; a += 4u) {
        if (MEM(a) != 0xC0400600u || MEM(a + 4u) != 0xC0400604u || (uint32_t *)a == sd_regs_pat || a == ((uint32_t)sd_regs_pat & ~0x40000000u)) continue;
        int ok = 1; for (int k = 2; k < 9; k++) if (MEM(a + 4u * k) != sd_regs_pat[k]) { ok = 0; break; }
        if (!ok) continue;
        ntab++;
        uint32_t *cand = 0; int nc = 0, nconst = 0;
        for (uint32_t b = a > 0x40000u ? a - 0x40000u : a; b < a + 0x40000u; b += 4u) {
            if (!sd_eq(b, cur)) continue;
            if (b == ((uint32_t)cur & ~0x40000000u) || b == (uint32_t)cur) continue;
            int is_const = sd_eq(b - 36u, sd_v1601) || sd_eq(b + 36u, sd_v1601) || sd_eq(b - 36u, sd_v192) || sd_eq(b + 36u, sd_v192) || sd_eq(b - 36u, sd_v50) || sd_eq(b + 36u, sd_v50);
            if (is_const) { nconst++; continue; }
            cand = (uint32_t *)b; nc++;
        }
        SP("SD uhs: regs @%x, shod s registry %d konst + %d kandidatu (@%x) | registry %x %x %x %x %x %x %x %x %x\n", (unsigned)a, nconst, nc, (unsigned)cand,
           (unsigned)cur[0], (unsigned)cur[1], (unsigned)cur[2], (unsigned)cur[3], (unsigned)cur[4], (unsigned)cur[5], (unsigned)cur[6], (unsigned)cur[7], (unsigned)cur[8]);
        if (nc == 1) { sd_uhs_regs = (uint32_t *)a; sd_uhs_vals = cand; sd_find_r = 1; return 1; }
        sd_find_r = -10 - nc;
    }
    if (!ntab) sd_find_r = -1;
    SP("SD uhs: NEPOUZITO (%d, tabulek %d) v %x..%x\n", sd_find_r, ntab, (unsigned)lo, (unsigned)hi);
    return 0;
}
static void sd_clock_play(int on)   /* 1 = 96 MHz na prehravani, 0 = zpet */
{
    if (on) sd_alt_fb = 0;
    uint32_t d = sd_dev();
    if (on) {
        if (sd_switched || !pl_sdclk || !sd_find_uhs() || !d) return;
        const uint32_t *v = pl_sdclk == 2 ? sd_v1601 : sd_v50;
        for (int k = 0; k < 9; k++) { sd_vals_save[k] = sd_uhs_vals[k]; sd_uhs_vals[k] = v[k]; }
        MEM(d + 0x50u) = 0; MEM(d + 0x4Cu) = 1; sd_switched = 1;
        SP("SD: prehravani na %s (uhs_vals, rekonfigurace pri dalsim cteni)\n", pl_sdclk == 2 ? "TEST 160 MHz alt (sdr_160MHz1)" : "96 MHz (sdr50)");
    } else {
        if (!sd_switched) return;
        for (int k = 0; k < 9; k++) sd_uhs_vals[k] = sd_vals_save[k];
        if (d) { MEM(d + 0x50u) = 0; MEM(d + 0x4Cu) = 1; }
        sd_switched = 0;
        if (pr_path[1][0]) { FILE *f = FIO_OpenFile(pr_path[1], O_RDONLY | O_SYNC); if (f) { FIO_ReadFile(f, pl_hbuf ? pl_hbuf : (uint8_t *)0, pl_hbuf ? 512 : 0); FIO_CloseFile(f); } }   /* vynutit rekonfiguraci hned */
        sd_regs_sp("po navratu 160 MHz");
    }
}
static int pl_open(int fi)
{
    if (pl_f[fi]) { FIO_CloseFile(pl_f[fi]); pl_f[fi] = 0; }
    if (pr_path[fi][0]) pl_f[fi] = FIO_OpenFile(pr_path[fi], O_RDONLY | O_SYNC);
    return pl_f[fi] != 0;
}
static int pl_rd1(int fi, uint32_t off, uint8_t *dst, uint32_t sz)   /* 1 = OK, jinak navrat FIO (<= 0 nebo kratke cteni) */
{
    FILE *f = pl_f[fi]; if (!f) return -1000;
    if (FIO_SeekSkipFile(f, (int64_t)off, SEEK_SET) != (int64_t)off) return -1001;
    uint32_t c = pl_chunk[rd_mode[fi]];
    if (!c) { int r = FIO_ReadFile(f, dst, sz); return r == (int)sz ? 1 : (r > 0 ? -2000 - (r >> 10) : r); }
    for (uint32_t o = 0; o < sz; o += c) {
        uint32_t n = sz - o < c ? sz - o : c; int r = FIO_ReadFile(f, dst + o, n);
        if (r != (int)n) return r > 0 ? -3000 - (int)(o >> 16) : r;
    }
    return 1;
}
static int pl_read(int fi, uint32_t off, uint8_t *dst, uint32_t sz)
{
    if (rd_dead[fi]) return 0;
    for (int t = 0; t < 4 && !pr_stop; t++) {
        uint32_t m = rd_mode[fi]; int r = pl_rd1(fi, off, dst, sz);
        if (r == 1) { rd_okm[fi][m]++; return 1; }
        rd_badm[fi][m]++; rd_lastr[fi][m] = r;
        if (fi == 1) {   /* SD: odemknout chybovy priznak; opakovane chyby ⇒ nizsi takt */
            pl_sd_fix();
            if (sd_switched && pl_sdclk == 2 && !sd_alt_fb && rd_badm[1][0] + rd_badm[1][1] + rd_badm[1][2] + rd_badm[1][3] >= 3u) {   /* PL7: TEST alt ⇒ pri 3 chybach zpet na 96 */
                for (int k = 0; k < 9; k++) sd_uhs_vals[k] = sd_v50[k];
                sd_alt_fb = 1; PL_MSG("SD 160 alt: errors - back to 96 MHz"); }
            /* PL2: automaticke snizeni taktu VYP (zpomalilo by REC na SD az do restartu); chyby se obnovuji (P00: 43/43 obnoveno) */
        }
        msleep(20); pl_open(fi); rd_reopen[fi]++;
        if (m < 3u && rd_badm[fi][m] >= 2u && !rd_okm[fi][m]) rd_mode[fi] = m + 1u;   /* rezim nikdy neuspel ⇒ mensi kusy */
        else if (m == 3u && rd_badm[fi][3] >= 6u && !rd_okm[fi][3] && fi == 0) { rd_dead[fi] = 1; return 0; }
    }
    return 0;
}
/* ── sken VIDF po 512 B (SER30 po 64 kB: A 233 sn. za 856 ms), pri chybe znovu otevrit ── */
static int pl_scan_f(const char *path, uint32_t fsize, int fid)
{
    uint32_t n0 = pv_n, fo = 0; int retry = 0; uint8_t *buf = pl_hbuf;
    pl_scan_err[fid] = 0; pl_scan_r[fid] = 0;
    FILE *f = FIO_OpenFile(path, O_RDONLY | O_SYNC); if (!f) { pl_scan_err[fid] = 1; return -1; }
    while (fo + 32u <= fsize && pv_n < PV_N) {
        int got = (FIO_SeekSkipFile(f, (int64_t)fo, SEEK_SET) == (int64_t)fo) ? FIO_ReadFile(f, buf, 512) : -1000;
        if (got < 32) {
            pl_scan_r[fid] = got;
            if (fid == 1) pl_sd_fix();
            if (retry++ < 3) { FIO_CloseFile(f); msleep(20); f = FIO_OpenFile(path, O_RDONLY | O_SYNC); if (!f) { pl_scan_err[fid] = 2; break; } continue; }
            pl_scan_err[fid] = 3; break;
        }
        retry = 0;
        uint32_t bs = *(uint32_t *)(buf + 4);
        if (bs < 16u || bs > 0x4000000u) { pl_scan_err[fid] = 4; break; }
        if (!memcmp(buf, "VIDF", 4)) { uint32_t fs = *(uint32_t *)(buf + 28); pv_off[pv_n] = fo + 32u + fs; pv_sz[pv_n] = bs - 32u - fs; pv_fr[pv_n] = *(uint32_t *)(buf + 16); pv_fi[pv_n] = (uint8_t)fid; pv_n++; }
        fo += bs;
    }
    pl_scan_off[fid] = fo; pl_scan_n[fid] = pv_n - n0;
    if (f) FIO_CloseFile(f);
    return (int)(pv_n - n0);
}
/* ── hlavicky MLV: MLVI RAWI EXPO LENS RTCI WBAL (do prvniho VIDF) ── */
static int pl_head(ser_mlv_t *m)
{
    memset(&pl_inf, 0, sizeof(pl_inf)); pl_inf.fpsn = 24000; pl_inf.fpsd = 1001;
    FILE *f = FIO_OpenFile(m->path, O_RDONLY | O_SYNC); if (!f) return 0;
    int got = FIO_ReadFile(f, pl_hbuf, 8192); FIO_CloseFile(f);
    if (got < 64 || memcmp(pl_hbuf, "MLVI", 4)) return 0;
    uint32_t fo = 0;
    while (fo + 32u <= (uint32_t)got) {
        uint8_t *h = pl_hbuf + fo; uint32_t bs = *(uint32_t *)(h + 4);
        if (bs < 16u || bs > 0x4000000u || !memcmp(h, "VIDF", 4)) break;
        int whole = fo + bs <= (uint32_t)got;
        if (!memcmp(h, "MLVI", 4) && whole) { pl_inf.vcls = *(uint16_t *)(h + 32); pl_inf.nfr = *(uint32_t *)(h + 36);
            if (*(uint32_t *)(h + 44) && *(uint32_t *)(h + 48)) { pl_inf.fpsn = *(uint32_t *)(h + 44); pl_inf.fpsd = *(uint32_t *)(h + 48); } }
        if (!memcmp(h, "RAWI", 4) && whole) { m->xr = *(uint16_t *)(h + 16); m->yr = *(uint16_t *)(h + 18); pl_inf.bpp = *(uint32_t *)(h + 44); pl_inf.black = *(uint32_t *)(h + 48); pl_inf.white = *(uint32_t *)(h + 52); }
        if (!memcmp(h, "EXPO", 4) && whole) { pl_inf.iso = *(uint32_t *)(h + 20); pl_inf.shut_us = *(uint32_t *)(h + 32); }
        if (!memcmp(h, "LENS", 4) && whole) { pl_inf.focal = *(uint16_t *)(h + 16); pl_inf.apert = *(uint16_t *)(h + 20); memcpy(pl_inf.lens, h + 32, 32); pl_inf.lens[32] = 0; }
        if (!memcmp(h, "RTCI", 4) && whole) { pl_inf.mi = *(uint16_t *)(h + 18); pl_inf.h = *(uint16_t *)(h + 20); pl_inf.d = *(uint16_t *)(h + 22); pl_inf.mo = *(uint16_t *)(h + 24) + 1u; pl_inf.y = *(uint16_t *)(h + 26) + 1900u; }
        if (!memcmp(h, "WBAL", 4) && whole) { pl_inf.wbmode = *(uint32_t *)(h + 16); pl_inf.kelvin = *(uint32_t *)(h + 20); }
        fo += bs;
    }
    m->vcls = pl_inf.vcls;
    return 1;
}
/* PL13: ML printf nezna zarovnani %-Ns / %-Nd (vypise doslova „-14s“) ⇒ vlastni doplneni mezerami */
static const char *pl_pad(const char *src, int w) { static char rb[6][72]; static int ri = 0; char *o = rb[ri++ % 6]; int n = 0; while (src[n] && n < 70) { o[n] = src[n]; n++; } while (n < w && n < 70) o[n++] = ' '; o[n] = 0; return o; }
static const char *pl_base(const char *p) { const char *b = p; for (const char *q = p; *q; q++) if (*q == '/') b = q + 1; return b; }
static int pl_fmt_ok(ser_mlv_t *m) { return (pl_inf.vcls & 0x20u) && m->xr == 1920u && m->yr == 2340u; }   /* jen 1x3 LJ92 (geometrie LV cesty) */
static uint32_t pl_kelvin(void) { return (pl_inf.wbmode == 9u && pl_inf.kelvin >= 2500u && pl_inf.kelvin <= 10000u) ? pl_inf.kelvin : 5500u; }
/* nacteni klipu c: hlavicky, sken A (+ B .M00), razeni, otevreni souboru. Vola ctecka (nebo sezeni pred startem uloh). */
/* PL6: CACHE INDEXU SNIMKU (ML/DATA/<klip>.IDX): sken A+B trval 1–2 s (B na 96 MHz 1,0–1,3 s) ⇒ podruhe ~10 ms.
 * Klic = velikost .MLV + velikost .M00 + cas souboru. */
#define PLI_MAGIC 0x31494C50u   /* "PLI1" */
static void pl_idx_name(char *o, int n, const char *path) { const char *b = pl_base(path); int l = 0; char nm[16]; while (b[l] && b[l] != '.' && l < 8) { nm[l] = b[l]; l++; } nm[l] = 0; snprintf(o, n, "ML/DATA/%s.IDX", nm); }
static int pl_idx_load(ser_mlv_t *m)
{
    char fn[40]; pl_idx_name(fn, sizeof(fn), m->path);
    FILE *f = FIO_OpenFile(fn, O_RDONLY | O_SYNC); if (!f) return 0;
    uint32_t h[6]; int ok = FIO_ReadFile(f, h, sizeof(h)) == (int)sizeof(h) && h[0] == PLI_MAGIC && h[1] == m->size && h[2] == m->span && h[3] == m->ts && h[4] > 0u && h[4] <= PV_N;
    if (ok) { uint32_t n = h[4];
        ok = FIO_ReadFile(f, pv_off, n * 4u) == (int)(n * 4u) && FIO_ReadFile(f, pv_sz, n * 4u) == (int)(n * 4u) && FIO_ReadFile(f, pv_fr, n * 4u) == (int)(n * 4u) && FIO_ReadFile(f, pv_fi, n) == (int)n;
        if (ok) pv_n = n; }
    FIO_CloseFile(f);
    if (!ok) pv_n = 0;
    return ok;
}
static void pl_idx_save(ser_mlv_t *m)
{
    char fn[40]; pl_idx_name(fn, sizeof(fn), m->path);
    FIO_CreateDirectory("ML/DATA");
    FILE *f = FIO_CreateFile(fn); if (!f) return;
    uint32_t h[6] = { PLI_MAGIC, m->size, m->span, m->ts, pv_n, 0 };
    FIO_WriteFile(f, h, sizeof(h)); FIO_WriteFile(f, pv_off, pv_n * 4u); FIO_WriteFile(f, pv_sz, pv_n * 4u); FIO_WriteFile(f, pv_fr, pv_n * 4u); FIO_WriteFile(f, pv_fi, pv_n);
    FIO_CloseFile(f);
}
static void pl_merge(uint32_t na);
static int pl_load(int c)
{
    pl_loading = 1; snprintf(pl_ph, sizeof(pl_ph), "reading clip...");
    for (int q = 0; q < 2; q++) { if (pl_f[q]) { FIO_CloseFile(pl_f[q]); pl_f[q] = 0; } rd_mode[q] = 0; rd_dead[q] = 0; }
    pv_n = 0;
    if (c < 0 || c >= ser_nmlv) { pl_loading = 0; return 0; }
    ser_mlv_t *m = &ser_mlv[c]; pr_m = m; pl_cur_clip = c; pl_menu_sel = c;
    uint32_t t0 = (uint32_t)get_ms_clock();
    if (!pl_head(m)) { PL_MSG("%s: cannot read header", pl_base(m->path)); pl_loading = 0; return 0; }
    if (!pl_fmt_ok(m)) { PL_MSG("%s: %dx%d not supported (1x3 LJ92 only)", pl_base(m->path), m->xr, m->yr); pl_loading = 0; return 0; }
    pl_W = m->xr; pl_H = m->yr;
    snprintf(pr_path[0], sizeof(pr_path[0]), "%s", m->path);
    snprintf(pr_path[1], sizeof(pr_path[1]), "%s", m->path); pr_path[1][0] = 'B'; { int l = strlen(pr_path[1]); pr_path[1][l - 3] = 'M'; pr_path[1][l - 2] = '0'; pr_path[1][l - 1] = '0'; }
    { uint32_t sz; m->span = (FIO_GetFileSize(pr_path[1], &sz) == 0) ? sz : 0; }
    int na = 0, nb = -5, cached = pl_idx_load(m);
    if (cached) { for (uint32_t i = 0; i < pv_n; i++) { if (pv_fi[i]) nb = nb < 0 ? 1 : nb + 1; else na++; } if (!m->span) nb = -5; }
    else na = pl_scan_f(m->path, m->size, 0);
    uint32_t t1 = (uint32_t)get_ms_clock();
    if (!cached && m->span) { sd_regs_sp("pred skenem B"); nb = pl_scan_f(pr_path[1], m->span, 1); sd_regs_sp("po skenu B"); SP("SD odemceni priznaku: %d (posledni 38=%x 4c=%x 50=%x)\n", (int)sd_clr, (unsigned)sd_f38, (unsigned)sd_f4c, (unsigned)sd_f50); }
    if (nb <= 0) pr_path[1][0] = 0;
    if (!cached) { pl_merge((uint32_t)(na > 0 ? na : 0)); if (pv_n && (!m->span || !pl_scan_err[1] || pl_scan_err[1] == 4u) && (!pl_scan_err[0] || pl_scan_err[0] == 4u)) pl_idx_save(m); }
    SP("INDEX: %s (%d ms)\n", cached ? "z cache ML/DATA" : "sken + ulozeno", (int)((uint32_t)get_ms_clock() - t0));
    uint32_t gaps = 0; for (uint32_t i = 1; i < pv_n; i++) if (pv_fr[i] != pv_fr[i - 1] + 1u) gaps++;
    SP("KLIP %s %dx%d vcls %x bpp %d black %d white %d | fps %d/%d | ISO %d cas %d us | %d mm f/%d.%d %s | WB rezim %d %d K | %04d-%02d-%02d %02d:%02d\n",
       m->path, m->xr, m->yr, (unsigned)pl_inf.vcls, (int)pl_inf.bpp, (int)pl_inf.black, (int)pl_inf.white, (int)pl_inf.fpsn, (int)pl_inf.fpsd, (int)pl_inf.iso, (int)pl_inf.shut_us,
       (int)pl_inf.focal, (int)(pl_inf.apert / 100u), (int)((pl_inf.apert / 10u) % 10u), pl_inf.lens, (int)pl_inf.wbmode, (int)pl_inf.kelvin, pl_inf.y, pl_inf.mo, pl_inf.d, pl_inf.h, pl_inf.mi);
    SP("SKEN A: %d VIDF (%d ms, chyba %d navrat %d @%x) | B %s: %d VIDF (%d ms, chyba %d navrat %d @%x z %x) | celkem %d, snimky %d..%d, mezer %d\n",
       na, (int)(t1 - t0), (int)pl_scan_err[0], pl_scan_r[0], (unsigned)pl_scan_off[0], m->span ? "M00" : "-", nb, (int)((uint32_t)get_ms_clock() - t1), (int)pl_scan_err[1], pl_scan_r[1],
       (unsigned)pl_scan_off[1], (unsigned)m->span, (int)pv_n, (int)(pv_n ? pv_fr[0] : 0), (int)(pv_n ? pv_fr[pv_n - 1] : 0), (int)gaps);
    if (m->span && nb <= 0) PL_MSG("SD (.M00) unreadable - CF frames only");
    else if (m->span && pl_scan_err[1] && pl_scan_err[1] != 4u) PL_MSG("SD (.M00) read interrupted - frames missing");
    pl_open(0); if (pr_path[1][0]) pl_open(1);
    pl_fr_base = pv_n ? pv_fr[0] : 0; pl_t_base = (uint32_t)get_ms_clock(); pl_eof = 0; pl_cur_k = 0; pl_cur_fr = pl_fr_base;
    pl_loading = 0; pl_ph[0] = 0;
    return pv_n > 0;
}
static void pl_merge(uint32_t na)   /* PL11: A [0,na) a B [na,n) jsou kazdy serazene ⇒ slit O(n) (insertion sort pro 16k snimku az ~s) */
{
    int sorted = 1; for (uint32_t i = 1; i < pv_n; i++) if (i != na && pv_fr[i] < pv_fr[i - 1]) { sorted = 0; break; }
    if (!sorted || na >= pv_n) { pv_sort(); return; }
    uint32_t n = pv_n; uint8_t *t = malloc(n * 13u + 16u); if (!t) { pv_sort(); return; }
    uint32_t *to = (uint32_t *)t, *tz = to + n, *tf = tz + n; uint8_t *ti = (uint8_t *)(tf + n);
    uint32_t i = 0, j = na, k = 0;
    while (i < na || j < n) {
        uint32_t q = (j >= n || (i < na && pv_fr[i] <= pv_fr[j])) ? i++ : j++;
        to[k] = pv_off[q]; tz[k] = pv_sz[q]; tf[k] = pv_fr[q]; ti[k] = pv_fi[q]; k++;
    }
    memcpy(pv_off, to, n * 4u); memcpy(pv_sz, tz, n * 4u); memcpy(pv_fr, tf, n * 4u); memcpy(pv_fi, ti, n);
    free(t);
}
static uint32_t pl_find_fr(uint32_t fr)   /* prvni index s pv_fr >= fr (pv serazene) */
{
    uint32_t lo = 0, hi = pv_n; while (lo < hi) { uint32_t mid = (lo + hi) / 2u; if (pv_fr[mid] < fr) lo = mid + 1u; else hi = mid; }
    return lo < pv_n ? lo : (pv_n ? pv_n - 1u : 0);
}
static uint32_t pl_fps100(void) { return pl_inf.fpsd ? pl_inf.fpsn * 100u / pl_inf.fpsd : 2400u; }
static uint32_t pl_fr_ms(uint32_t dfr) { return (uint32_t)((uint64_t)dfr * 1000u * pl_inf.fpsd / (pl_inf.fpsn ? pl_inf.fpsn : 24000u)); }
static void pl_seek(int32_t k, int pause) { if (!pv_n) return; if (k < 0) k = 0; if (k >= (int32_t)pv_n) k = (int32_t)pv_n - 1; pl_pause = pause; pl_gen++; pl_seek_k = k; }
/* PL4: SPOLECNY POOL 3 ZDROJOVYCH BUFFERU pro obe ctecky (max 2 na kartu) + dekoder = ridici uloha.
 * PL3 (P00): 1 buffer na kartu ⇒ CF cetla dalsi snimek az po dekodu predchoziho (44 + 50 ms) ⇒ ~10 sn/s z CF; displej 8,3 sn/s.
 * Ted dekoder pri dekodu drzi 1 buffer, ctecky plni zbyle 2 ⇒ dekoder (50 ms) neceka. Pamet +4,25 MB (3 × 4,75 MB misto 2 × 5 MB). */
#define PL_NSB 3
#define PL_SBSZ (4864u * 1024u)
static uint8_t *pl_sb[PL_NSB]; static volatile uint32_t pl_bst[PL_NSB], pl_bk[PL_NSB], pl_bg[PL_NSB]; static volatile int pl_bfi[PL_NSB];   /* stav 0 volny, 1 plni se, 2 plny, 3 dekoduje */
static volatile int32_t pl_want_k = 0, rd_pos[2] = { -1, -1 };
static volatile uint32_t rd_pgen[2];   /* generace, ke ktere patri rd_pos */
static volatile int pl_hold = 0, rd_idle[2] = { 1, 1 }, rd_live[2] = { 0, 0 };
#define rd_runn (rd_live[0] | rd_live[1])
static volatile uint32_t rd_avg[2] = { 50u, 100u }, pl_late = 0, pl_toobig = 0, pl_early = 0, pl_ahead[2];
static volatile uint32_t pl_play_ms = 0, pl_play_shown = 0, pl_play_gap = 0, rd_hist[2][6], rd_ms_min[2];
static void rd_hist_add(int fi, uint32_t dt) { static const uint32_t lim[5] = { 60u, 100u, 150u, 300u, 1000u }; int b = 0; while (b < 5 && dt >= lim[b]) b++; rd_hist[fi][b]++; if (dt < rd_ms_min[fi]) rd_ms_min[fi] = dt; }
static uint32_t pl_clock_k(uint32_t lead)   /* index snimku podle hodin (realny cas), pv_n = za koncem */
{
    uint32_t now = (uint32_t)get_ms_clock();
    uint32_t tf = pl_fr_base + (uint32_t)((uint64_t)(now - pl_t_base + lead) * pl_inf.fpsn / ((uint64_t)pl_inf.fpsd * 1000u));
    if (!pv_n || tf > pv_fr[pv_n - 1]) return pv_n;
    return pl_find_fr(tf);
}
static int pl_card_cnt(int fi) { int n = 0; for (int b = 0; b < PL_NSB; b++) if (pl_bfi[b] == fi && (pl_bst[b] == 1u || pl_bst[b] == 2u)) n++; return n; }
static void pl_flush_stale(uint32_t g) { for (int b = 0; b < PL_NSB; b++) if (pl_bst[b] == 2u && pl_bg[b] != g) pl_bst[b] = 0; }
static void pl_reader_task(void *arg)
{
    int fi = (int)arg; uint32_t lg = 0;
    rd_live[fi] = 1;
    while (!pr_stop) {
        if (pl_hold || pl_loading || !pv_n || !pr_path[fi][0] || rd_dead[fi]) { rd_idle[fi] = 1; msleep(10); continue; }
        uint32_t g = pl_gen;
        if (g != lg) { lg = g; rd_pos[fi] = -1; }
        int32_t base = pl_want_k;
        if (pl_pause || pl_need1) {   /* pauza / skok: jen presne pozadovany snimek, kdyz je na teto karte */
            if (pl_pause && !pl_need1) { rd_idle[fi] = 1; msleep(10); continue; }
            if (base < 0 || base >= (int32_t)pv_n || pv_fi[base] != fi || (rd_pgen[fi] == g && rd_pos[fi] >= base)) { rd_idle[fi] = 1; msleep(5); continue; }
        } else {
            if (pl_rt) { int32_t c = (int32_t)pl_clock_k(rd_avg[fi] + 70u); if (c > base) base = c; }
            if (base <= rd_pos[fi]) base = rd_pos[fi] + 1;
            while (base < (int32_t)pv_n && pv_fi[base] != fi) base++;
            if (base >= (int32_t)pv_n) { rd_idle[fi] = 1; msleep(10); continue; }
            if (pl_rt && (uint32_t)base > pl_clock_k(rd_avg[fi] + 250u)) { rd_idle[fi] = 1; pl_ahead[fi]++; msleep(3); continue; }   /* PL6: necist moc dopredu */
        }
        /* volny buffer (max 2 na kartu) */
        int b = -1;
        if (pl_card_cnt(fi) < 2) { uint32_t st = cli(); for (int q = 0; q < PL_NSB; q++) if (pl_bst[q] == 0u) { b = q; pl_bst[q] = 1u; pl_bfi[q] = fi; break; } sei(st); }
        if (b < 0) { rd_idle[fi] = 1; rd_wait++; msleep(3); continue; }
        rd_idle[fi] = 0;
        if (pv_sz[base] > PL_SBSZ) { pl_toobig++; pl_bst[b] = 0; rd_pos[fi] = base; rd_pgen[fi] = g; continue; }
        uint32_t t0 = (uint32_t)get_ms_clock();
        int ok = pl_read(fi, pv_off[base], pl_sb[b], pv_sz[base]);
        uint32_t dt = (uint32_t)get_ms_clock() - t0;
        if (!ok) { rd_bad[fi]++; pl_bst[b] = 0; rd_pos[fi] = base; rd_pgen[fi] = g; continue; }
        rd_n[fi]++; rd_ms_sum[fi] += dt; if (dt > rd_ms_max[fi]) rd_ms_max[fi] = dt; rd_hist_add(fi, dt);
        rd_avg[fi] = (rd_avg[fi] * 7u + (dt > 1000u ? 1000u : dt)) / 8u;
        if (g != pl_gen) { pl_bst[b] = 0; rd_pos[fi] = base; rd_pgen[fi] = g; continue; }   /* mezitim pauza/skok/klip ⇒ zahodit */
        pl_bk[b] = (uint32_t)base; pl_bg[b] = g; pl_bst[b] = 2u; rd_pos[fi] = base; rd_pgen[fi] = g;
    }
    rd_idle[fi] = 1; rd_live[fi] = 0;
}
static void pl_end_or_loop(void)
{
    if (pl_loop) { pl_want_k = 0; pl_fr_base = pv_fr[0]; pl_t_base = (uint32_t)get_ms_clock(); pl_gen++; pl_need1 = 1; pr_loops++; }
    else { pl_eof = 1; pl_pause = 1; pl_gen++; }
}
static void pl_dec_task(void *unused)
{
    pr_run = 1;
    uint32_t slot = 1, tlast = (uint32_t)get_ms_clock();
    while (!pr_stop) {
        {   uint32_t tn = (uint32_t)get_ms_clock(); if (!pl_pause && !pl_loading && pv_n && pl_clip_req < 0) pl_play_ms += tn - tlast; tlast = tn; }
        if (pl_clip_req >= 0) {   /* jiny klip: zastavit ctecky, nacist, znovu */
            pl_hold = 1; pl_gen++;
            uint32_t tw = (uint32_t)get_ms_clock();
            while ((!rd_idle[0] || !rd_idle[1]) && (uint32_t)get_ms_clock() - tw < 8000u) msleep(10);
            for (int b = 0; b < PL_NSB; b++) pl_bst[b] = 0;
            int c = pl_clip_req; pl_clip_req = -1; pl_switching = 1;
            if (pl_load(c)) { uint32_t kk = pl_kelvin(); if ((uint32_t)lens_info.kelvin != kk || lens_info.wb_mode != 9) lens_set_kelvin((int)kk); }
            pl_want_k = 0; pl_cur_k = 0; pl_eof = 0; pl_need1 = 1; pl_gen++; pl_hold = 0;   /* PL11: pauza zustava (v pauze ⇒ 1. snimek noveho klipu a stat), jinak hraje dal */
            continue;
        }
        if (pl_hold_dir && pl_streaming && !pl_quit) {   /* PL11: drzeni ◀▶ — po 0,25 s opakovat, dalsi krok az po zobrazeni predchoziho; krok 1→3→8→24→48 */
            uint32_t tn = (uint32_t)get_ms_clock(), h = tn - pl_hold_t0;
            static uint32_t lr = 0;
            if (h > 250u && tn - lr >= 40u && !pl_need1 && pl_seek_k < 0) {
                int32_t st = h < 1000u ? 4 : h < 2000u ? 8 : h < 3000u ? 24 : 48;   /* PL12: pri drzeni rovnou po 4 (po 1 = kratky klik) */
                lr = tn; pl_eof = 0; pl_key_t = tn; pl_seek((int32_t)pl_cur_k + pl_hold_dir * st, 1);
            }
        }
        if (pl_seek_k >= 0) { pl_want_k = pl_seek_k; pl_seek_k = -1; pl_fr_base = pv_fr[pl_want_k]; pl_t_base = (uint32_t)get_ms_clock(); pl_eof = 0; pl_need1 = 1; pl_gen++; }
        if (!pv_n || pl_loading) { msleep(20); continue; }
        uint32_t g = pl_gen;
        pl_flush_stale(g);
        if (pl_pause && !pl_need1) { dc_wait++; msleep(10); continue; }
        int pick = -1;
        if (pl_need1 || !pl_rt) {   /* presne pl_want_k (skok, krok, vsechny snimky) */
            if (!pl_need1) { int32_t w = (int32_t)pl_cur_k + 1; if (w >= (int32_t)pv_n) { pl_end_or_loop(); continue; } pl_want_k = w; }
            int32_t w = pl_want_k; int wf = pv_fi[w];
            for (int b = 0; b < PL_NSB; b++) if (pl_bst[b] == 2u && (int32_t)pl_bk[b] == w) pick = b;
            if (pick < 0 && (rd_dead[wf] || !pr_path[wf][0] || (rd_pgen[wf] == g && rd_pos[wf] >= w))) { pl_cur_k = (uint32_t)w; pl_need1 = 0; pl_skip++; continue; }
            if (pick < 0) for (int b = 0; b < PL_NSB; b++) if (pl_bst[b] == 2u && (int32_t)pl_bk[b] < w) pl_bst[b] = 0;   /* starsi nez chceme ⇒ uvolnit */
        } else {   /* realny cas: nejblizsi novejsi nez zobrazeny */
            uint32_t ck = pl_clock_k(0);
            if (ck >= pv_n) { pl_end_or_loop(); continue; }
            pl_want_k = (int32_t)ck;
            for (int b = 0; b < PL_NSB; b++) if (pl_bst[b] == 2u && pl_bk[b] <= pl_cur_k) { pl_bst[b] = 0; pl_late++; }
            for (int b = 0; b < PL_NSB; b++) if (pl_bst[b] == 2u && (pick < 0 || pl_bk[b] < pl_bk[pick])) pick = b;
            if (pick >= 0 && pl_bk[pick] > pl_clock_k(55u) && pl_bk[pick] > pl_cur_k + 1u) { pl_early++; msleep(2); continue; }   /* PL6: jeste neni cas ⇒ pockat (jinak predbehne snimky ze SD ⇒ pozde) */
            if (pick >= 0 && pl_bk[pick] + 3u < ck) {   /* hodne stary a je novejsi ⇒ ten */
                int nb = -1; for (int b = 0; b < PL_NSB; b++) if (b != pick && pl_bst[b] == 2u && pl_bk[b] > pl_bk[pick] && (nb < 0 || pl_bk[b] < pl_bk[nb])) nb = b;
                if (nb >= 0) { pl_bst[pick] = 0; pl_late++; pick = nb; }
            }
        }
        if (pick < 0) { dc_wait++; msleep(2); continue; }
        pl_bst[pick] = 3u; pl_dec_busy = 1;
        uint32_t k = pl_bk[pick], t0 = (uint32_t)get_ms_clock(), tus = 0;
        int r = ser_dec_live(pl_sb[pick], pv_sz[k], pr_ring[slot] + 61u * D_PITCH + pr_xoff, pl_W, pl_H, D_PITCH, &tus);
        pl_bst[pick] = 0;
        uint32_t tt = (uint32_t)get_ms_clock() - t0;
        if (r == 1 && pl_bg[pick] == g) {
            ser_show = (uint32_t)pr_ring[slot] & ~0x40000000u;
            if (!pl_pause && pl_rt && k > pl_cur_k) { pl_play_shown++; pl_play_gap += k - pl_cur_k - 1u; }
            pl_cur_k = k; pl_cur_fr = pv_fr[k]; pr_ok++; slot = (slot + 1u) % PR_NB; pl_need1 = 0; pl_switching = 0;
        }
        else if (r != 1) { pr_bad++; pr_last_err = (uint32_t)r; msleep(20); if (pl_need1) { pl_cur_k = k; pl_need1 = 0; } }
        pr_dsum += tus; if (tus > pr_dmax) pr_dmax = tus; pr_tsum += tt; if (tt > pr_tmax) pr_tmax = tt;
        pl_dec_busy = 0;
    }
    pr_run = 0;
}
/* ── sezeni: pamet, 1. klip, (1× od zapnuti) referencni dekod v pauze + kontrola umisteni, proud, uklid ── */
static void pl_session(void)
{
    static uint8_t *raw_bufs[PR_NB]; uint32_t nb = 0; const uint32_t RB = D_PITCH * (D_ROWS + 64u);
    uint8_t *hraw = 0, *csrc_raw = 0, *csrc_raw2 = 0;
    uint32_t om = lens_info.wb_mode, ok = lens_info.kelvin, wb_set = 0;
    pr_stop = 0;   /* PL3: po 1. sezeni zustal pr_stop = 1 ⇒ pl_read nic necetl ⇒ 2. spusteni skoncilo hned (P01/P02) */
    snprintf(pl_ph, sizeof(pl_ph), "memory...");
    static uint8_t *sbraw[PL_NSB];
    hraw = malloc(8192u + 64u); for (int b = 0; b < PL_NSB; b++) sbraw[b] = malloc(PL_SBSZ + 0x1000u);
    csrc_raw = sbraw[0]; csrc_raw2 = sbraw[1];
    while (nb < PR_NB) { uint8_t *p = malloc(RB + 0x1000u); if (!p) break; raw_bufs[nb++] = p; }
    SP("PAMET: hlavicky %x zdroj %x %x %x (po %d B) kruh %d x %d B ⇒ celkem %d kB\n", (unsigned)hraw, (unsigned)sbraw[0], (unsigned)sbraw[1], (unsigned)sbraw[2], (int)PL_SBSZ, (int)nb, (int)RB,
       (int)((PL_NSB * (PL_SBSZ + 0x1000u) + nb * (RB + 0x1000u)) >> 10));
    SP("PAMET kruh: %x %x %x\n", nb > 0 ? (unsigned)raw_bufs[0] : 0, nb > 1 ? (unsigned)raw_bufs[1] : 0, nb > 2 ? (unsigned)raw_bufs[2] : 0);
    {   /* PL10: kontrola prekryvu s pameti, kterou FIRE pouziva bez alokace (pool A/B 0x0B600000..0x0CE00000, 0x10700000..0x11F00000) */
        int bad = 0;
        for (uint32_t k = 0; k < PL_NSB + PR_NB; k++) {
            uint32_t a0 = ((uint32_t)(k < PL_NSB ? (void *)sbraw[k] : (void *)raw_bufs[k - PL_NSB])) & ~0x40000000u, sz = k < PL_NSB ? PL_SBSZ + 0x1000u : RB + 0x1000u;
            if (!a0) continue;
            if ((a0 < 0x0CE00000u && a0 + sz > 0x0B600000u) || (a0 < 0x11F00000u && a0 + sz > 0x10700000u)) { bad++; SP("PREKRYV s FIRE oblasti: buffer %d @%x\n", (int)k, (unsigned)a0); }
        }
        if (bad) { PL_MSG("memory conflict - playback cancelled"); goto out; }
    }
    if (!hraw || !sbraw[0] || !sbraw[1] || !sbraw[2] || nb < PR_NB) { PL_MSG("not enough memory - restart camera"); goto out; }
    sync_caches();
    pl_hbuf = (uint8_t *)((((uint32_t)hraw + 63u) & ~63u) | 0x40000000u);
    for (int b = 0; b < PL_NSB; b++) { pl_sb[b] = (uint8_t *)((((uint32_t)sbraw[b] + 0xFFFu) & ~0xFFFu) | 0x40000000u); pl_bst[b] = 0; }
    pr_sb[0] = pl_sb[0];
    for (uint32_t k = 0; k < nb; k++) { pr_ring[k] = (uint8_t *)((((uint32_t)raw_bufs[k] + 0xFFFu) & ~0xFFFu) | 0x40000000u); memset(pr_ring[k], 0, RB); }
    for (int q = 0; q < 2; q++) { rd_n[q] = rd_ms_sum[q] = rd_ms_max[q] = rd_bad[q] = rd_reopen[q] = 0; for (int m = 0; m < 4; m++) { rd_okm[q][m] = rd_badm[q][m] = 0; rd_lastr[q][m] = 0; } pr_sfull[q] = 0; }
    sd_clock_play(1);   /* PL4: SD na 96 MHz uz pro sken */
    if (!pl_load(pl_menu_sel)) {   /* vybrany nejde ⇒ prvni prehratelny */
        int c = -1; for (int i = 0; i < ser_nmlv && c < 0; i++) if (i != pl_menu_sel && pl_load(i)) c = i;
        if (c < 0) { if (!pl_msg_t) PL_MSG("no playable clip (1x3 LJ92)"); goto out; }
    }
    PL_T("klip nacten");
    uint32_t W = pl_W, H = pl_H, tus;
    /* 1. snimek */
    snprintf(pl_ph, sizeof(pl_ph), "first frame...");
    if (pv_sz[0] > PL_SBSZ || pl_read(pv_fi[0], pv_off[0], pr_sb[0], pv_sz[0]) != 1) { PL_MSG("cannot read first frame"); goto out; }
    if (!pl_warm) {   /* PL6: nejdriv rovnou zive (kalibrace 7,7 s jen kdyz zivy dekod selze) */
        int r0 = ser_dec_live(pr_sb[0], pv_sz[0], pr_ring[0] + 61u * D_PITCH + pr_xoff, W, H, D_PITCH, &tus);
        SP("1. SNIMEK studeny start zive: navrat %d za %d us ⇒ %s\n", r0, (int)tus, r0 == 1 ? "bez kalibrace" : "KALIBRACE");
        if (r0 == 1) pl_warm = 1;
    }
    if (!pl_warm) {   /* SER30 postup: reference v pauze LV (rozteč 3360) + kontrola primeho zapisu na pozici */
        uint32_t lk; int err, tl;
        snprintf(pl_ph, sizeof(pl_ph), "decoder calibration...");
        PauseLiveView(); msleep(500);
        dec_rdch = 0x2Bu; dec_wrch = 0x21u; dec_full = 1;
        int dr0 = ser_decode(pr_sb[0], pv_sz[0], pr_ring[2], W, H, 1, 0, &tus, &err, &tl, &lk);
        dec_full = 0;
        ResumeLiveView();
        { uint32_t t = (uint32_t)get_ms_clock(); while ((!lv || LV_PAUSED) && (uint32_t)get_ms_clock() - t < 8000u) msleep(100); }
        msleep(1500);
        { int b = ser_bounce(), h = ser_check(); (void)b; if (!h) { ser_bounce(); if (!ser_check()) { PL_MSG("LiveView did not recover"); goto out; } } }
        SP("REFERENCE (pauza LV): navrat %d maska %x\n", dr0, (unsigned)dec_mask);
        static const uint32_t xo[2] = { 266u, 280u }; int placed = -1;
        for (int q = 0; q < 2 && placed < 0; q++) {
            uint8_t *rb = pr_ring[q]; memset(rb, 0, RB);
            int r = ser_dec_live(pr_sb[0], pv_sz[0], rb + 61u * D_PITCH + xo[q], W, H, D_PITCH, &tus);
            uint32_t bad = 0;
            for (uint32_t row = 0; row < 2340u; row++) {
                volatile uint32_t *a32 = (volatile uint32_t *)(pr_ring[2] + row * 3360u); volatile uint8_t *pb = rb + (61u + row) * D_PITCH + xo[q];
                for (uint32_t kk = 0; kk < 3360u / 4u; kk += 7u) { uint32_t w = a32[kk]; uint8_t *wb = (uint8_t *)&w; if (pb[4*kk] != wb[0] || pb[4*kk+1] != wb[1] || pb[4*kk+2] != wb[2] || pb[4*kk+3] != wb[3]) { bad++; break; } }
            }
            SP("UMISTENI x %d: navrat %d za %d us | neshodnych radku %d / 2340\n", (int)xo[q], r, (int)tus, (int)bad);
            if (r == 1 && bad == 0u) placed = q;
        }
        if (placed < 0) { PL_MSG("decoder placement failed"); goto out; }
        pr_xoff = xo[placed]; pl_warm = 1;
        if (placed != 0) { memset(pr_ring[0], 0, RB); ser_dec_live(pr_sb[0], pv_sz[0], pr_ring[0] + 61u * D_PITCH + pr_xoff, W, H, D_PITCH, &tus); }
        memset(pr_ring[2], 0, RB);
    } else {
        int r = ser_dec_live(pr_sb[0], pv_sz[0], pr_ring[0] + 61u * D_PITCH + pr_xoff, W, H, D_PITCH, &tus);
        SP("1. SNIMEK (zive LV, bez kalibrace): navrat %d za %d us\n", r, (int)tus);
        if (r != 1) { PL_MSG("decoder failed (%d)", r); goto out; }
    }
    { uint32_t kk = pl_kelvin(); lens_set_kelvin((int)kk); wb_set = 1; SP("WB: klip rezim %d %d K ⇒ nastaveno %d K (puvodne rezim %d %d K)\n", (int)pl_inf.wbmode, (int)pl_inf.kelvin, (int)kk, (int)om, (int)ok); }
    msleep(300);
    PL_T("pred proudem");
    /* proud */
    pr_stop = 0; pr_ok = pr_bad = pr_rsum = pr_rmax = pr_dsum = pr_dmax = pr_tsum = pr_tmax = pr_last_err = pr_loops = 0;
    rd_wait = dc_wait = 0; pl_skip = 0; pl_gen++; pl_play_ms = pl_play_shown = pl_play_gap = 0;
    for (int q = 0; q < 2; q++) { rd_ms_min[q] = 0xFFFFFFFFu; for (int b = 0; b < 6; b++) rd_hist[q][b] = 0; }
    ser_show = (uint32_t)pr_ring[0] & ~0x40000000u; ser_show_last = 0; ser_show_new = 0; ser_shown_n = 0;
    pl_cur_k = 0; pl_cur_fr = pv_fr[0]; pl_pause = 0; pl_need1 = 0; pl_want_k = 0; pl_late = 0; pl_hold = 0; rd_pos[0] = rd_pos[1] = -1; rd_avg[0] = 50u; rd_avg[1] = 100u; pl_toobig = 0; pl_early = 0; pl_ahead[0] = pl_ahead[1] = 0; for (int b = 0; b < PL_NSB; b++) pl_bst[b] = 0;
    pl_fr_base = pv_fr[0]; pl_t_base = (uint32_t)get_ms_clock();
    {   static ser_var_t v; v = ser_TB1; v.fl |= SV_SEQ; v.frames = 200000u; v.name = "PREHRAVAC";
        task_create("pl_rdA", 0x1e, 0x2000, pl_reader_task, (void *)0);
        task_create("pl_rdB", 0x1e, 0x2000, pl_reader_task, (void *)1);
        task_create("pl_dec", 0x1e, 0x2000, pl_dec_task, 0);
        pl_ph[0] = 0; PL_T("proud start"); bmp_fill(COLOR_EMPTY, 0, 0, 720, 480); pl_streaming = 1; pl_t_start = (uint32_t)get_ms_clock(); pl_key_t = pl_t_start;
        ser_variant(&v);
        uint32_t dt = (uint32_t)get_ms_clock() - pl_t_start; if (!dt) dt = 1;
        pl_streaming = 0; pl_keys_free = 1;
        pr_stop = 1; { uint32_t t = (uint32_t)get_ms_clock(); while ((pr_run || rd_runn) && (uint32_t)get_ms_clock() - t < 3000u) msleep(20); }
        uint32_t n = pr_ok + pr_bad; if (!n) n = 1;
        SP("VERDIKT PL1: %d s | dekodovano %d (%d.%d sn/s), chyb %d (posl. %d) | dekod prum %d max %d us | preskoceno (realny cas) %d, pozde %d | smycek %d | displej %d sn., novych %d\n",
           (int)(dt / 1000u), (int)pr_ok, (int)(pr_ok * 1000u / dt), (int)((pr_ok * 10000u / dt) % 10u), (int)pr_bad, (int)pr_last_err, (int)(pr_dsum / n), (int)pr_dmax,
           (int)pl_skip, (int)pl_late, (int)pr_loops, (int)ser_shown_n, (int)ser_show_new);
        for (int q = 0; q < 2; q++) {
            SP("CTENI %s: OK %d chyb %d, prum %d max %d ms | rezim %d%s | reopen %d | po rezimech (cele/1M/256k/64k) OK %d/%d/%d/%d chyb %d/%d/%d/%d navrat %d/%d/%d/%d\n",
               q ? "B (SD .M00)" : "A (CF)", (int)rd_n[q], (int)rd_bad[q], rd_n[q] ? (int)(rd_ms_sum[q] / rd_n[q]) : 0, (int)rd_ms_max[q], (int)rd_mode[q], rd_dead[q] ? " MRTVE" : "", (int)rd_reopen[q],
               (int)rd_okm[q][0], (int)rd_okm[q][1], (int)rd_okm[q][2], (int)rd_okm[q][3], (int)rd_badm[q][0], (int)rd_badm[q][1], (int)rd_badm[q][2], (int)rd_badm[q][3],
               rd_lastr[q][0], rd_lastr[q][1], rd_lastr[q][2], rd_lastr[q][3]);
        }
        {   uint32_t pm = pl_play_ms ? pl_play_ms : 1u, f100 = pl_fps100();
            SP("REALNY CAS: prehravano %d ms (bez pauz), zobrazeno %d sn. = %d.%d sn/s z %d.%02d (%d pct), vynechano mezi zobrazenymi %d, prilis velkych %d | dekoder cekal na cas %d x2 ms, ctecka A/B cekala (dopredu) %d/%d x3 ms\n", (int)pm, (int)pl_play_shown,
               (int)(pl_play_shown * 1000u / pm), (int)((pl_play_shown * 10000u / pm) % 10u), (int)(f100 / 100u), (int)(f100 % 100u), (int)((uint64_t)pl_play_shown * 10000000u / ((uint64_t)pm * (f100 ? f100 : 1u))), (int)pl_play_gap, (int)pl_toobig, (int)pl_early, (int)pl_ahead[0], (int)pl_ahead[1]);
            for (int q = 0; q < 2; q++) SP("CAS CTENI %s: min %d ms | <60 %d, <100 %d, <150 %d, <300 %d, <1000 %d, >=1000 %d\n", q ? "B" : "A", rd_ms_min[q] == 0xFFFFFFFFu ? -1 : (int)rd_ms_min[q],
               (int)rd_hist[q][0], (int)rd_hist[q][1], (int)rd_hist[q][2], (int)rd_hist[q][3], (int)rd_hist[q][4], (int)rd_hist[q][5]); }
        SP("KOLECKA (pres expozici): horni %d, zadni %d\n", (int)pl_dial_n[0], (int)pl_dial_n[1]);
        SP("KLAVESY (posl. 16, 5/6 = zadni kolecko, 7/8 = horni, 29 = Q):"); for (uint32_t q = pl_nkeys > 16u ? pl_nkeys - 16u : 0; q < pl_nkeys; q++) SP(" %d", (int)pl_keys[q & 15u]); SP(" | celkem %d\n", (int)pl_nkeys);
        sd_regs_sp("konec"); SP("SD odemceni priznaku celkem %d, alt ⇒ 96 %d\n", (int)sd_clr, (int)sd_alt_fb);
        ser_flush();   /* PL5: hned (PL4: foťák vypnut pred koncem ⇒ chybel VERDIKT) */
        SP("cekani: ctecka %d x4 ms, dekoder %d x3 ms ⇒ uzke misto %s | ulohy dobehly %s\n", (int)rd_wait, (int)dc_wait, rd_wait > dc_wait ? "DEKOD" : "CTENI", (pr_run || rd_runn) ? "NE" : "ano");
    }
    ser_show = 0;
out:
    if (!rd_runn) sd_clock_play(0);
    if (wb_set) ser_wb_restore(om, ok);
    pl_streaming = 0;
    if (!pr_run && !rd_runn) {
        for (uint32_t k = 0; k < nb; k++) free(raw_bufs[k]);
        for (int b = 0; b < PL_NSB; b++) if (sbraw[b]) { free(sbraw[b]); sbraw[b] = 0; }
        if (hraw) free(hraw); (void)csrc_raw; (void)csrc_raw2;
        pl_hbuf = 0;
    } else SP("ulohy stale bezi ⇒ pamet nevracim\n");
}
static int pl_raw_ok = 1;
static void pl_raw(int on)   /* PL5: misto ser_raw (pevne 4 s + 1 s mereni): vypnout ⇒ cekat jen do zastaveni ch4; zapnout ⇒ necekat */
{
    int r = menu_set_value_from_script("Movie", "RAW video", on);
    if (on) { SP("RAW video := 1 (navrat %d, bez cekani)\n", r); return; }
    uint32_t t = (uint32_t)get_ms_clock(), quiet = 0;
    msleep(200);
    while ((uint32_t)get_ms_clock() - t < 4000u && quiet < 15u) { if (MEM(0xC0F04400u) & 1u) quiet = 0; else quiet++; msleep(10); }
    SP("RAW video := 0 (navrat %d) ch4 %s po %d ms\n", r, quiet >= 15u ? "stoji" : "BEZI DAL", (int)((uint32_t)get_ms_clock() - t));
    pl_raw_ok = quiet >= 15u;
}
static void pl_task(void *unused)
{
    pl_tq0 = (uint32_t)get_ms_clock(); pl_nkeys = 0; pl_keys_free = 0; pl_dial_n[0] = pl_dial_n[1] = 0;
    ser_fpfx = "P"; ser_sn = 0; ser_vi = 0; ser_abort = 0; ser_nv = 1;
    {   uint32_t sz; int i; char fn[32];
        for (i = 0; i < 99; i++) { snprintf(fn, sizeof(fn), "ML/LOGS/P%02dSUM.TXT", i); if (FIO_GetFileSize(fn, &sz) != 0) break; }
        ser_idx = i; }
    ser_t_start = (uint32_t)get_ms_clock(); ser_on = 1; pl_msg[0] = 0; pl_msg_t = 0;
    SP("PL14 prehravac MLV | soubor P%02d | klip %d/%d %s | KONFIG: rychlost %s, SD takt %s, smycka %d, osd %d, warm %d, lvfix_on %d, wd_menu %d, FAST_HOOKS %d, PV_N %d, PR_NB %d, xoff %d\n",
       ser_idx, pl_menu_sel + 1, ser_nmlv, pl_menu_sel < ser_nmlv ? ser_mlv[pl_menu_sel].path : "-", pl_rt ? "realny cas" : "vsechny snimky", pl_sdclk == 2 ? "160alt" : pl_sdclk ? "96" : "160", pl_loop, pl_osd, pl_warm,
       (int)lvfix_on, (int)wd_menu, (int)FAST_HOOKS, PV_N, PR_NB, (int)pr_xoff);
    SP("PREDIKCE PL1: CF klip ~16 dek. sn/s (SER30 16,4), realny cas 23,976p ⇒ preskoceno ~1/3; sken A po 512 B < 856 ms (SER30 po 64 kB); SD .M00: cele cteni selze (SER30 88/88), "
       "PRICINA (Ghidra sdReadBlk): zamceny priznak dev+0x50 po 1 chybe prenosu pri 160 MHz ⇒ odemceni 0x50=0/0x4C=1 ⇒ cteni B znovu projdou (chyby obcas); pri chybovosti > 20 pct ⇒ 96 MHz a 0 chyb\n");
    ser_flush();
    uint32_t c4 = 0; for (int k = 0; k < 20; k++) { if (MEM(0xC0F04400u) & 1u) c4++; msleep(10); }
    int was_raw = c4 > 0;
    if (was_raw) { snprintf(pl_ph, sizeof(pl_ph), "RAW video off..."); pl_raw(0); } PL_T("raw vyp");
    if (was_raw && !pl_raw_ok) { pl_raw(0); }   /* PL9: 2. pokus */
    if (was_raw && !pl_raw_ok) PL_MSG("cannot stop RAW video - try again");
    else if (!pl_quit) pl_session();
    if (was_raw) { snprintf(pl_ph, sizeof(pl_ph), "RAW video on..."); pl_raw(1); }
    SP("KONEC t=%d ms\n", (int)get_ms_clock()); ser_flush();
    snprintf(pl_stat, sizeof(pl_stat), "P%02d: %d frames, %d errors", ser_idx, (int)pr_ok, (int)pr_bad);
    ser_on = 0; ser_fpfx = "S"; pl_ph[0] = 0;
    pl_on = 0; pl_quit = 0; pl_clear = 1;
}
/* ── rl_task: seznam klipu pri otevreni menu + spoustec ── */
static void pl_rescan(void)
{
    ser_nmlv = 0; ser_mlv_scan();
    for (int i = 0; i < ser_nmlv; i++) for (int j = i + 1; j < ser_nmlv; j++) if (ser_mlv[j].ts > ser_mlv[i].ts) { ser_mlv_t t = ser_mlv[i]; ser_mlv[i] = ser_mlv[j]; ser_mlv[j] = t; }   /* nejnovejsi prvni */
    for (int i = 0; i < ser_nmlv; i++) {
        char m00[56]; uint32_t sz; snprintf(m00, sizeof(m00), "%s", ser_mlv[i].path); m00[0] = 'B'; { int l = strlen(m00); m00[l - 3] = 'M'; m00[l - 2] = '0'; m00[l - 1] = '0'; }
        ser_mlv[i].span = (FIO_GetFileSize(m00, &sz) == 0) ? sz : 0;
    }
    if (pl_menu_sel >= ser_nmlv) pl_menu_sel = 0;
}
static char pl_why[64] = "";
static int pl_ready(void)   /* PL1b: jako ser_ok_lv + pset_armed + init_gate, ale s DUVODEM (PL1: jen „neni 1x3 LV s FIRE“) */
{
    uint32_t r6804 = (uint32_t)shamem_read(0xC0F06804u);
    const char *w = !lv ? "no LiveView" : LV_PAUSED ? "LiveView paused" : RECORDING ? "recording" : lv_dispsize != 1 ? "zoom x5/x10 - back to x1" :
                    gui_menu_shown() ? "menu open" : !lvfix_on ? "1x3 LV fix is OFF" : r6804 != 0x0962011Bu ? "1x3 preset not active" :
                    !pset_armed ? "LV fix not ready - toggle LiveView" : 0;
    if (w) snprintf(pl_why, sizeof(pl_why), "%s [6804 %x a%d f%d d%d]", w, (unsigned)r6804, (int)pset_armed, (int)lvfix_on, (int)lv_dispsize);
    else pl_why[0] = 0;
    return w == 0;
}
static void pl_wlog(const char *t)   /* PL1d: kratky denik cekani (ML/LOGS/PLWAIT.TXT, append) */
{
    FILE *f = FIO_CreateFileOrAppend("ML/LOGS/PLWAIT.TXT"); if (!f) return;
    char b[128]; int n = snprintf(b, sizeof(b), "t=%d %s\n", (int)get_ms_clock(), t); FIO_WriteFile(f, b, n); FIO_CloseFile(f);
}
static void pl_ctl_tick(uint32_t now)   /* PL8: z rl_task (10×/s) behem proudu */
{
    static uint32_t last_rep = 0, cool = 0; static int dial_init = 0; static uint8_t s0 = 0, a0 = 0;
    if (!pl_streaming || pl_quit) { dial_init = 0; pl_hold_dir = 0; return; }
    /* drzeni ◀▶: po 0,4 s opakovat, krok roste 1 → 3 → 8 → 24 snimku (kazdy dalsi az po zobrazeni predchoziho) */
    (void)last_rep;   /* PL11: drzeni ◀▶ presunuto do dekoderu (rl_task tika jen po 100 ms) */
    /* kolecka: Canon je v LV posle rovnou jako zmenu casu (horni) / clony (zadni), ne jako klavesu ⇒ zachytit zmenu a vratit puvodni */
    if (shooting_mode != SHOOTMODE_M) { dial_init = 0; return; }   /* v Av/Tv/P meni cas/clonu automatika ⇒ jen M */
    if (!dial_init) { s0 = lens_info.raw_shutter; a0 = lens_info.raw_aperture; dial_init = 1; return; }
    if (now - cool < 350u) return;
    uint8_t s = lens_info.raw_shutter, a = lens_info.raw_aperture;
    if (s && s0 && s != s0) {   /* horni kolecko ⇒ dalsi / predchozi klip */
        int dir = s > s0 ? 1 : -1; cool = now; pl_dial_n[0]++; pl_key_t = now;
        lens_set_rawshutter(s0);
        if (ser_nmlv > 1) { int c = pl_cur_clip + dir; if (c < 0) c = ser_nmlv - 1; if (c >= ser_nmlv) c = 0; pl_clip_req = c; pl_switching = 1; pl_gen++; }
    } else if (a && a0 && a != a0) {   /* zadni kolecko ⇒ ±5 s */
        int dir = a > a0 ? 1 : -1; cool = now; pl_dial_n[1]++; pl_key_t = now;
        lens_set_rawaperture(a0);
        uint32_t d = pl_inf.fpsd ? 5u * pl_inf.fpsn / pl_inf.fpsd : 120u, f = pl_cur_fr;
        f = dir > 0 ? f + d : (f > d ? f - d : 0);
        pl_eof = 0; pl_seek((int32_t)pl_find_fr(f), pl_pause);
    }
}
static void pl_step(uint32_t now)
{
    pl_ctl_tick(now);
    static int menu_was = 0; static uint32_t ok_since = 0, req_t = 0;
    int ms = gui_menu_shown();
    if (ms && !menu_was && !pl_on && !ser_on) pl_rescan();
    menu_was = ms;
    if (!pl_req || pl_on) { ok_since = 0; req_t = 0; return; }
    if (!req_t) { req_t = now ? now : 1u; pl_wlog("PREHRAT pozadavek"); }   /* PL5: now|1 bylo now+1 ⇒ now - req_t = -1 ⇒ okamzite „ZRUSENO 60 s“ */
    {   static char lastw[64] = ""; if (!pl_ready() && !gui_menu_shown() && strcmp(lastw, pl_why)) { snprintf(lastw, sizeof(lastw), "%s", pl_why); pl_wlog(pl_why); } }
    if (now - req_t > 60000u) { pl_req = 0; snprintf(pl_stat, sizeof(pl_stat), "cancelled: %s", pl_why); pl_wlog("ZRUSENO 60 s"); return; }
    if (!pl_ready()) { ok_since = 0; if (!gui_menu_shown()) snprintf(pl_stat, sizeof(pl_stat), "waiting: %s", pl_why);
        if (lv && !gui_menu_shown()) { bmp_printf(FONT(FONT_MED, COLOR_YELLOW, COLOR_BLACK), 20, 30, "Waiting (%d s): %s", (int)((60000u - (now - req_t)) / 1000u), pl_pad(pl_why, 44));
                                       bmp_printf(FONT(FONT_SMALL, COLOR_WHITE, COLOR_BLACK), 20, 60, "PLAY = cancel                                     "); }
        return; }
    if (!ok_since) { ok_since = now | 1u; return; }
    if (now - ok_since < 1500u) return;   /* PL9: PL7/8 300 ms ⇒ start uprostred reinitu LV po zavreni menu (6804 kratce ne-1x3 ~0,6–1,7 s) ⇒ RAW nesel vypnout, dekod timeout 9 */
    pl_req = 0; pl_quit = 0; pl_on = 1; pl_wlog("START");
    if (!ser_nmlv) pl_rescan();
    task_create("lvfix_play", 0x1f, 0x4000, pl_task, 0);
}
/* ── OSD v cernych pruzich (obraz LCD ~ radky 98..381) ── */
static void pl_tc(char *o, int n, uint32_t ms) { uint32_t s = ms / 1000u; snprintf(o, n, "%02d:%02d", (int)(s / 60u), (int)(s % 60u)); }
/* PL12 OSD: jednoduche a prehledne, jen v cernych pruzich (obraz LCD ~ r. 98..381).
 * Nahore: stav + klip n/N, pod tim info o klipu. Dole: cas nad casovou osou, osa uplne dole.
 * INFO: zakladni → + napoveda (a vyvojove udaje) → skryte (pri stisku klavesy / pauze se na chvili ukaze). */
static const char *pl_clipno(void) { static char b[48]; snprintf(b, sizeof(b), "%s   %d/%d", pr_m ? pl_base(pr_m->path) : "-", pl_cur_clip + 1, ser_nmlv); return pl_pad(b, 26); }
static const char *pl_mode_txt(void) { static char b[32]; snprintf(b, sizeof(b), "%s%s", pl_rt ? "real time" : "all frames", pl_loop ? "  loop" : ""); return pl_pad(b, 24); }
static void pl_bars_clear(void) { bmp_fill(COLOR_EMPTY, 0, 0, 720, 96); bmp_fill(COLOR_EMPTY, 0, 384, 720, 96); }
static void pl_draw(uint32_t now)
{
    if (pl_clear) { pl_clear = 0; if (!gui_menu_shown()) bmp_fill(COLOR_EMPTY, 0, 0, 720, 480); return; }
    if (!pl_on || gui_menu_shown() || !lv) return;
    {   static int qc = 0; if (pl_quit) { if (!qc) { qc = 1; bmp_fill(COLOR_EMPTY, 0, 0, 720, 480); } return; } qc = 0; }
    static uint32_t tl = 0; if (now - tl < 100u) return; tl = now;
    const int FG = COLOR_WHITE, BG = COLOR_BLACK, DIM = COLOR_GRAY(70);
    if (!pl_streaming) {   /* priprava: cerne pozadi (bez blikani LV) + Nacitam */
        static uint32_t bf = 0; if (now - bf > 500u) { bf = now; bmp_fill(BG, 0, 0, 720, 480); }
        static const char sp[4] = { '|', '/', '-', '\\' }; char c2[2] = { sp[(now / 150u) & 3u], 0 };
        bmp_printf(FONT(FONT_LARGE, FG, BG), 270, 210, "Loading %s ", c2);
        if (pl_ph[0]) bmp_printf(FONT(FONT_SMALL, DIM, BG), 270, 250, "%s", pl_pad(pl_ph, 30));   /* vyvoj: faze */
        if (pl_msg_t) bmp_printf(FONT(FONT_MED, COLOR_ORANGE, BG), 20, 420, "%s", pl_pad(pl_msg, 44));
        return;
    }
    static int last_vis = -1;
    int vis = pl_osd ? pl_osd : ((pl_pause || now - pl_key_t < 2500u || pl_switching || (pl_msg_t && now - pl_msg_t < 3000u)) ? 1 : 0);
    if (vis != last_vis) { pl_bars_clear(); last_vis = vis; }
    if (!vis) return;
    /* nahore — 1 radek (PL14): stav, klip n/N, info; pri prehravani tlumene barvy (nizsi „opacita“) */
    int playing = !pl_pause && !pl_switching && !pl_loading;
    int fg = playing ? COLOR_GRAY(55) : FG, dim = playing ? COLOR_GRAY(40) : DIM;
    const char *st = (pl_switching || pl_loading) ? "..." : pl_eof ? "[]" : pl_pause ? "||" : ">";
    bmp_printf(FONT(FONT_MED, (pl_switching || pl_loading || pl_pause) ? COLOR_YELLOW : fg, BG), 16, 12, "%s", pl_pad(st, 3));
    {   static char nb[32]; snprintf(nb, sizeof(nb), "%s %d/%d", pr_m ? pl_base(pr_m->path) : "-", pl_cur_clip + 1, ser_nmlv);
        bmp_printf(FONT(FONT_MED, fg, BG), 56, 12, "%s", pl_pad(nb, 15)); }
    if (pl_switching || pl_loading) bmp_printf(FONT(FONT_SMALL, COLOR_YELLOW, BG), 262, 18, "%s", pl_pad("Loading...", 54));
    else {
        uint32_t f100 = pl_fps100(); static char ib[80];
        snprintf(ib, sizeof(ib), "%dx%d %d.%02dp ISO%d 1/%d f%d.%d %dK %02d.%02d %02d:%02d", (int)pl_W, (int)pl_H, (int)(f100 / 100u), (int)(f100 % 100u), (int)pl_inf.iso,
                 pl_inf.shut_us ? (int)(1000000u / pl_inf.shut_us) : 0, (int)(pl_inf.apert / 100u), (int)((pl_inf.apert / 10u) % 10u), (int)pl_kelvin(), pl_inf.d, pl_inf.mo, pl_inf.h, pl_inf.mi);
        bmp_printf(FONT(FONT_SMALL, dim, BG), 262, 18, "%s", pl_pad(ib, 54));
    }
    if (vis == 2) {   /* vyvojove udaje */
        uint32_t el = now - pl_t_start; if (!el) el = 1;
        bmp_printf(FONT(FONT_SMALL, DIM, BG), 16, 48, "frame %d (%d/%d)  decode %d.%d fps  SD %s                    ",
                   (int)pl_cur_fr, (int)pl_cur_k + 1, (int)pv_n, (int)(pr_ok * 1000u / el), (int)((pr_ok * 10000u / el) % 10u),
                   !pr_path[1][0] ? "-" : rd_dead[1] ? "ERROR" : rd_okm[1][0] + rd_okm[1][1] + rd_okm[1][2] + rd_okm[1][3] ? "OK" : "?");
    }
    /* dole: zprava / napoveda, cas, osa */
    if (pl_msg_t && now - pl_msg_t < 4000u) bmp_printf(FONT(FONT_MED, COLOR_ORANGE, BG), 20, 392, "%s", pl_pad(pl_msg, 44));
    else if (vis == 2) {
        bmp_printf(FONT(FONT_SMALL, DIM, BG), 20, 390, "SET pause   <> frame (hold = fast)   ^v / top dial = clip              ");
        bmp_printf(FONT(FONT_SMALL, DIM, BG), 20, 408, "rear dial +-5 s   Q speed   RATE loop   INFO   MENU / trash = exit      ");
    } else bmp_fill(BG, 0, 388, 720, 38);
    char a[16], b[16];
    uint32_t fr0 = pv_n ? pv_fr[0] : 0, frl = pv_n ? pv_fr[pv_n - 1] : 0;
    uint32_t cur = (!pl_switching && pl_cur_fr >= fr0) ? pl_cur_fr - fr0 : 0, tot = frl - fr0 + 1u;
    if (pl_switching) { snprintf(a, sizeof(a), "--:--"); snprintf(b, sizeof(b), "--:--"); }
    else { pl_tc(a, sizeof(a), pl_fr_ms(cur)); pl_tc(b, sizeof(b), pl_fr_ms(tot)); }
    bmp_printf(FONT(FONT_MED, fg, BG), 20, 432, "%s ", a);
    bmp_printf(FONT(FONT_SMALL, dim, BG), 290, 440, "%s", pl_mode_txt());
    bmp_printf(FONT(FONT_MED, fg, BG), 640, 432, "%s", b);
    {   const int x0 = 20, w = 680, y = 466;
        int p = tot > 1u ? (int)((uint64_t)cur * (uint32_t)w / (tot - 1u)) : 0; if (p > w) p = w;
        static int lp = -1;
        if (lp >= 0 && lp != p) bmp_fill(BG, x0 + lp - 2 < x0 ? x0 : x0 + lp - 2, y - 4, 5, 14);
        lp = p;
        bmp_fill(COLOR_GRAY(30), x0, y, w, 6);
        if (p > 0) bmp_fill(fg, x0, y, p, 6);
        bmp_fill(pl_pause ? COLOR_YELLOW : fg, x0 + p - 2 < x0 ? x0 : x0 + p - 2, y - 4, 5, 14);
    }
}
/* ── klavesy ── */
static unsigned int pl_keypress(unsigned int key)
{
    if (pl_keys_free) return 1;
    if (pl_on && key) pl_keys[pl_nkeys++ & 15u] = key;   /* PL6: ktere klavesy prichazeji (kolecka/Q nefungovaly) */
    if (!pl_on) { if (pl_req && !gui_menu_shown() && key == MODULE_KEY_PLAY) { pl_req = 0; pl_clear = 1; snprintf(pl_stat, sizeof(pl_stat), "cancelled: %s", pl_why[0] ? pl_why : "-"); } return 1; }   /* PL1d: MENU uz nerusi (otevreni menu = kontrola stavu) */
    uint32_t now = (uint32_t)get_ms_clock();
    switch (key) {
        case MODULE_KEY_MENU: case MODULE_KEY_PLAY: case MODULE_KEY_TRASH:
            pl_quit = 1; return 0;
        case 0: case MODULE_KEY_UNPRESS_SET: case MODULE_KEY_UNPRESS_UDLR:
            pl_hold_dir = 0; return 0;
    }
    if (!pl_streaming) return 0;   /* priprava: ostatni klavesy ignorovat */
    pl_key_t = now;
    switch (key) {
        case MODULE_KEY_PRESS_SET: case MODULE_KEY_JOY_CENTER:
            if (pl_eof) { pl_seek(0, 0); }
            else if (pl_pause) { pl_seek((int32_t)pl_cur_k + 1, 0); }
            else { pl_pause = 1; pl_gen++; }
            return 0;
        case MODULE_KEY_PRESS_RIGHT: case MODULE_KEY_WHEEL_DOWN:
            pl_eof = 0; pl_seek((int32_t)pl_cur_k + 1, 1); if (key == MODULE_KEY_PRESS_RIGHT) { pl_hold_dir = 1; pl_hold_t0 = now; } return 0;
        case MODULE_KEY_PRESS_LEFT: case MODULE_KEY_WHEEL_UP:
            pl_eof = 0; pl_seek((int32_t)pl_cur_k - 1, 1); if (key == MODULE_KEY_PRESS_LEFT) { pl_hold_dir = -1; pl_hold_t0 = now; } return 0;
        case MODULE_KEY_WHEEL_RIGHT: case MODULE_KEY_WHEEL_LEFT: {
            uint32_t d = pl_inf.fpsd ? 5u * pl_inf.fpsn / pl_inf.fpsd : 120u, f = pl_cur_fr;
            f = key == MODULE_KEY_WHEEL_RIGHT ? f + d : (f > d ? f - d : 0);
            pl_eof = 0; pl_seek((int32_t)pl_find_fr(f), pl_pause); return 0; }
        case MODULE_KEY_PRESS_UP: case MODULE_KEY_PRESS_DOWN: {
            if (ser_nmlv < 2) { PL_MSG("only one clip"); return 0; }
            int c = pl_cur_clip + (key == MODULE_KEY_PRESS_DOWN ? 1 : -1);
            if (c < 0) c = ser_nmlv - 1; if (c >= ser_nmlv) c = 0;
            pl_clip_req = c; pl_switching = 1; pl_gen++; return 0; }
        case MODULE_KEY_INFO:
            pl_osd = pl_osd == 1 ? 2 : pl_osd == 2 ? 0 : 1; return 0;   /* PL12: zakladni → + napoveda → skryte */
        case MODULE_KEY_Q:
            pl_rt = !pl_rt; pl_seek((int32_t)pl_cur_k, pl_pause); PL_MSG("speed: %s", pl_rt ? "real time" : "all frames (slow)"); return 0;
        case MODULE_KEY_RATE:
            pl_loop = !pl_loop; PL_MSG("loop %s", pl_loop ? "on" : "off"); return 0;
    }
    return 1;
}
/* ── menu ── */
static MENU_UPDATE_FUNC(pl_menu_upd)
{
    if (!lvfix_on) MENU_SET_WARNING(MENU_WARN_NOT_WORKING, "Needs 1x3 LV fix ON and 1x3 LiveView.");
    MENU_SET_RINFO("%s", pl_on ? "running" : pl_req ? "starting..." : pl_stat);
}
static MENU_UPDATE_FUNC(pl_sel_upd)
{
    if (pl_menu_sel >= ser_nmlv) { MENU_SET_VALUE("%s", ser_nmlv ? "?" : "no MLV on CF"); return; }
    ser_mlv_t *m = &ser_mlv[pl_menu_sel];
    MENU_SET_VALUE("%s", pl_base(m->path));
    MENU_SET_RINFO("%d MB%s", (int)(m->size >> 20), m->span ? " +SD" : "");
}
static MENU_SELECT_FUNC(pl_sel_sel)
{
    if (!ser_nmlv) return;
    pl_menu_sel += delta; if (pl_menu_sel < 0) pl_menu_sel = ser_nmlv - 1; if (pl_menu_sel >= ser_nmlv) pl_menu_sel = 0;
}
static MENU_SELECT_FUNC(pl_play_sel)
{
    if (pl_on) { pl_quit = 1; return; }
    if (!lvfix_on) { snprintf(pl_stat, sizeof(pl_stat), "enable 1x3 LV fix"); return; }
    pl_req = 1; snprintf(pl_stat, sizeof(pl_stat), "starting...");
    gui_stop_menu();
}
#define PL_MENU_ENTRY \
    { .name = "1x3 MLV player", .select = menu_open_submenu, .update = pl_menu_upd, \
      .help = "Plays 1x3 MLV clips through the LiveView pipeline (desqueezed, full frame). Needs 1x3 LV fix ON.", \
      .help2 = "SET pause, <> frame (hold = fast), ^v / top dial clip, rear dial +-5 s, INFO, Q, RATE, MENU/PLAY/trash exit.", \
      .children = (struct menu_entry[]) { \
        { .name = "Play",  .select = pl_play_sel, .update = pl_menu_upd, .help = "Closes the menu and plays the selected clip.", .help2 = "During playback: MENU / PLAY / trash = exit to LiveView." }, \
        { .name = "Clip",     .select = pl_sel_sel, .update = pl_sel_upd, .help = "Clips on CF, newest first. +SD = card spanning (.M00 on SD)." }, \
        { .name = "Speed", .priv = &pl_rt, .max = 1, .choices = CHOICES("all frames", "real time"), .help = "Real time: skips frames the decoder cannot keep up with. All frames: slower, every frame." }, \
        { .name = "Loop",   .priv = &pl_loop, .max = 1, .choices = CHOICES("OFF", "ON"), .help = "OFF: stops on the last frame (SET = play again)." }, \
        { .name = "SD clock",  .priv = &pl_sdclk, .max = 2, .choices = CHOICES("160 MHz (OC)", "96 MHz playback", "TEST 160 alt"), .help = "Reading .M00 from SD at 160 MHz causes errors (1-3 s recovery each).", .help2 = "96 MHz only during playback, back to 160 MHz for recording." }, \
        { .name = "CPU usage", .priv = &show_cpu_usage_flag, .max = 3, .choices = CHOICES("OFF", "Percentage", "Busy tasks (ABS)", "Busy tasks (REL)"), .help = "Same as Debug > Show CPU usage." }, \
        { .name = "OSD",      .priv = &pl_osd, .max = 2, .choices = CHOICES("hidden", "basic", "+ help"), .help = "INFO during playback cycles: basic, + help, hidden." }, \
        MENU_EOL } },
