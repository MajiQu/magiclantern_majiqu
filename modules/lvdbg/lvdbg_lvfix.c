/* lvdbg_lvfix.c — diagnostika lvfix PRESUNUTA do debug kitu (UK8, 11.11.2026; nastroj /ml_5d/uklid_C/kitgen.py).
 * Kod je doslova z lvfix (stejne formatovaci retezce a podminky spusteni); stav lvfix cte pres tabulku lvfix_dst
 * (jmena = makra v lvfix_dst_kit.h). Bez kitu nic z toho v prod neexistuje. Zapis na kartu jen pres brany lvfix (fio_ok).
 * LVFIX_BUILD = git describe tehoz stromu (Makefile lvdbg; lvdbg a lvfix z jednoho commitu — kontrola hash tabulky pri attach). */
#include "lvfix_decl.h"
#include "../lvfix/lvfix_dst.h"
#include "lvfix_dst_kit.h"
#include "lvfix_inl.h"

static volatile uint32_t rg_used = 0;   /* UK8: z rozdelene deklarace lvfix */
/* PL71 (04.10.): MERENI startu klipu — prvnich 24 STOPu kazdeho klipu (fl, rows, wait, okno STOP→START PRED snimkem) a LVR
 * zapsany JEDNIM FIO_WriteFile z nekesovaneho bufferu (PL70: logy vadnych klipu useknute hned za hlavickou). */
#define PM_N 24
static uint32_t pm_f[PM_N], pm_w[PM_N];
static char *rl_buf = 0;
static uint32_t rl_len = 0;
#define RL_BUF_SZ 65536u
static void rl_app(const void *p, int n) { if (!rl_buf || n <= 0) return; if (rl_len + (uint32_t)n > RL_BUF_SZ) n = (int)(RL_BUF_SZ - rl_len); memcpy(rl_buf + rl_len, p, n); rl_len += (uint32_t)n; }
static uint32_t og2_state(void);   /* OG3: sezeni << 16 | selhanych startu << 8 | stav automatu (lvfix_og.inc) — LVR */
extern volatile uint32_t __attribute__((weak)) mlvl_sdw[6];      /* SDW1: mlv_lite SD zapisovac pri spanning (startu, nevytvoren, kod, soubor nevytvoren, hlavicka, REC zastaven SDR1) — od zapnuti */
extern int __attribute__((weak)) sd_require_cfg(void);
extern volatile uint32_t __attribute__((weak)) mlvl_wr[8];       /* FX304: mlv_lite zapis per vlakno (CF, SD): kB, ms zapis, ms mimo zapis, zapisu */
extern volatile uint32_t __attribute__((weak)) mlvl_wg[32];      /* FX307: mlv_lite zapisy podle velikosti skupiny + duvod konce skupiny (per vlakno 16 slov) */
extern volatile uint32_t __attribute__((weak)) mlvl_linkcap_n;
extern volatile uint32_t __attribute__((weak)) mlvl_blk[3];       /* BLK1: cerna klipu zmerena / zapsana do RAWI / nahrazeno pevnou — popis u deklarace v mlv_lite */
static void hflat_log(void);
extern volatile int crop_x5w_skip __attribute__((weak)), crop_x5w_wr __attribute__((weak)), crop_x5w_recn __attribute__((weak));   /* FX467 */   /* crop_rec F1 (jen do KONFIG) */
extern int crop_mood_pblrb(void) __attribute__((weak));   /* PBLK3: (R % << 8) | B % kroku G */
extern volatile int crop_pblk_n __attribute__((weak)), crop_pblk_rst __attribute__((weak));
static volatile int rl_fps1k = 0, rl_hfr = 0, rl_cpi = -1, rl_ab = 0, rl_h34 = 0;   /* HFR1: klip — fps z casovacu, cil HFR crop_rec a crop_preset_index pri startu REC (jen LVR); FPS1: + casovace radku */
static volatile uint32_t hk_us_all[HK_N], hk_us_slow[HK_N], hk_win_all = 0, hk_win_slow = 0;
static wl_t wl_buf[3];
static uint32_t ml_t[16], ml_d[16], ml_c[16], ml_b[16], ms_t[16], ms_c[16], ml_can = 0, ml_n = 0;   /* MOD65: prumerna osa listu */
static uint32_t sio0[12], sio1[12], sio_ok = 0;
#define TBX_CAP 2u
/* MOD50 — PO SNIMCICH pri REC: vystupni velikost kodéru JPCORE (TTL ctx 0x315dc+0x34 = 0x31610, pise ji jen
 * JpCoreCompleteCBR ff3dcbc8) + vysledek cekani. H1 stale give ⇒ stejna hodnota 2x po sobe; H2 preteceni ⇒ odlehla velikost. */
#define FR_N 420
static uint32_t fr_t[FR_N], fr_f[FR_N], fr_sz[FR_N];
static uint32_t fr_us[FR_N], fr_st[FR_N], fr_hk[FR_N], fr_cn[FR_N];   /* MOD61: nase hooky v okne, Canon cast (START - konec naseho cekani) */   /* MOD60: cas STOP listu (us) a nasledujiciho START listu */
static void lvr_stop(uint32_t fl, uint32_t r, uint32_t w)   /* UK8 C2: tap stop (kit) — PL71 + MOD50 po snimcich */
{
    if (RECORDING && pm_n < PM_N) { uint32_t k = pm_n++; pm_f[k] = (fl & 0xFFu) | ((r & 0xFFFu) << 8) | ((w > 0xFFFu ? 0xFFFu : w) << 20); pm_w[k] = hd_lastwin; }   /* PL71 */
    if (!fr_on || fr_n >= FR_N) return;
    uint32_t i = fr_n++;
    fr_t[i] = (uint32_t)get_ms_clock();
    fr_us[i] = hd_tstop; fr_st[i] = 0; fr_hk[i] = 0; fr_cn[i] = 0;
    fr_f[i] = fl | ((r & 0xFFFu) << 4) | ((w > 0xFFFFu ? 0xFFFFu : w) << 16);
    fr_sz[i] = MEM(0x00031610u);
}
static volatile uint32_t sw_tend = 0;
static void lvr_win(void)   /* UK8 C2: tap win (kit) — MOD61 mereni okna STOP→START */
{
    if (!fr_on) { win_on = 0; return; }   /* MOD65: znovu, ale casuje JEN rov (listy ~13/okno). MOD63: mereni casu vypnuto (rusi). MOD62: MOD61 otevrel okno i mimo REC a nikdy nezavrel ⇒ mereni ve vsech hoocich trvale ⇒ freeze */
    sw_tend = (uint32_t)get_us_clock();
    hk_acc = 0; hk_cnt = 0; for (int i = 0; i < HK_N; i++) hk_cur[i] = 0;
    wl_cur.n = 0; win_t0 = sw_tend; sw_lastw = 0; win_on = 1;
}
static void win_close(uint32_t t, uint32_t fi)   /* na START listu */
{
    if (!win_on) return;
    win_on = 0;
    uint32_t canon = t - sw_tend, hk = hk_acc;
    if (fi < 420u) { fr_hk[fi] = hk; fr_cn[fi] = canon; }
    for (int i = 0; i < HK_N; i++) hk_us_all[i] += hk_cur[i];
    hk_win_all++;
    if (canon >= 2700u) { for (int i = 0; i < HK_N; i++) hk_us_slow[i] += hk_cur[i]; hk_win_slow++; }
    wl_cur.canon = canon; wl_cur.hk = hk;
    /* MOD65: slot 0 = nejpomalejsi okno, slot 2 = nejrychlejsi, slot 1 = prvni „stredni“ (2400–2600) */
    if (!wl_buf[0].n || canon > wl_buf[0].canon) wl_buf[0] = wl_cur;
    if (!wl_buf[2].n || canon < wl_buf[2].canon) wl_buf[2] = wl_cur;
    if (!wl_buf[1].n && canon >= 2400u && canon < 2600u) wl_buf[1] = wl_cur;
    for (uint32_t j = 0; j < wl_cur.n && j < 16u; j++) { ml_t[j] += wl_cur.t[j]; ml_d[j] += wl_cur.d[j]; ml_c[j]++; ml_b[j] = wl_cur.b[j];
        if (canon >= 2700u) { ms_t[j] += wl_cur.t[j]; ms_c[j]++; } }
    ml_can += canon; ml_n++;
}
static void lvr_start(uint32_t t)   /* UK8 C2: tap start (kit) — MOD60 cas START listu, MOD61 konec okna */
{
    if (fr_on && fr_n > 0 && fr_n <= FR_N && !fr_st[fr_n - 1]) fr_st[fr_n - 1] = t;   /* MOD60 */
    if (fr_on && fr_n > 0) win_close(t, fr_n - 1);   /* MOD61 */
}
static const char *tm_text(int *len)   /* FX446: text mereni do LVR (po kazdem klipu; kumulativne od zapnuti) */
{
    static char tb[1300];
    int m = snprintf(tb, sizeof(tb), "FX446 TTLM 1x3: snimku %d | dalsi STOP behem TTL: ne %d (chyb %d), ano %d (chyb %d) | STOP listu s bezicim TTL %d\n"
                     "FX446 hist start TTL-STOP po 2 ms: %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d\n"
                     "FX446 hist delka TTL po 2 ms: %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d\n",
                     (int)tm_all, (int)(tm_tab[0][0] + tm_tab[0][1]), (int)tm_tab[0][1], (int)(tm_tab[1][0] + tm_tab[1][1]), (int)tm_tab[1][1], (int)tm_run,
                     (int)tm_hs[0], (int)tm_hs[1], (int)tm_hs[2], (int)tm_hs[3], (int)tm_hs[4], (int)tm_hs[5], (int)tm_hs[6], (int)tm_hs[7], (int)tm_hs[8], (int)tm_hs[9], (int)tm_hs[10], (int)tm_hs[11], (int)tm_hs[12], (int)tm_hs[13], (int)tm_hs[14], (int)tm_hs[15], (int)tm_hs[16], (int)tm_hs[17], (int)tm_hs[18], (int)tm_hs[19], (int)tm_hs[20], (int)tm_hs[21], (int)tm_hs[22], (int)tm_hs[23],
                     (int)tm_hd[0], (int)tm_hd[1], (int)tm_hd[2], (int)tm_hd[3], (int)tm_hd[4], (int)tm_hd[5], (int)tm_hd[6], (int)tm_hd[7], (int)tm_hd[8], (int)tm_hd[9], (int)tm_hd[10], (int)tm_hd[11], (int)tm_hd[12], (int)tm_hd[13], (int)tm_hd[14], (int)tm_hd[15], (int)tm_hd[16], (int)tm_hd[17], (int)tm_hd[18], (int)tm_hd[19], (int)tm_hd[20], (int)tm_hd[21], (int)tm_hd[22], (int)tm_hd[23]);   /* 54 konverzi = 54 argumentu */
    if (m > (int)sizeof(tb) - 1) m = (int)sizeof(tb) - 1;
    for (uint32_t i = 0; i < tm_evn && i < 8u && m < (int)sizeof(tb) - 150; i++)
        m += snprintf(tb + m, sizeof(tb) - m, "FX446 chyba #%d: start %d us po STOP, delka %d us, dalsi STOP behem TTL %d (pocet %d), sz %d, snimek %d\n", (int)i, (int)tm_ev[i][0], (int)tm_ev[i][1], (int)tm_ev[i][2], (int)tm_ev[i][4], (int)tm_ev[i][3], (int)tm_ev[i][5]);   /* 7 konverzi = 7 argumentu */
    if (m > (int)sizeof(tb) - 1) m = (int)sizeof(tb) - 1;
    *len = m; return tb;
}
#define RG_CAP 3u
#define RL_NS   20
static uint32_t rl_hn = 0, rl_lastrow = 0xFFFFFFFFu;
static uint32_t rl_s[RL_NS][9];
static int rl_ns = 0;
static void rl_add(const volatile char *row)
{
    uint32_t e = CS_W;
    while (e > 0 && row[e - 1u] == ' ') e--;
    if (!rl_hist) return;   /* UK8 C1: pool jen s kitem */
    for (uint32_t k = 0; k < e; k++) rl_hist[(rl_hn++) % RL_HIST] = row[k];
    rl_hist[(rl_hn++) % RL_HIST] = '\n';
}
static void rl_capture(void)
{
    cs_find();
    if (!cs_buf || !cs_idx) return;
    const volatile char *cb = (const volatile char *)cs_buf;
    uint32_t row = (MEM(cs_idx) % (CS_W * CS_H)) / CS_W;
    if (rl_lastrow == 0xFFFFFFFFu) {
        for (uint32_t r = 1; r <= CS_H - 1u; r++) rl_add(cb + ((row + r) % CS_H) * CS_W);
        rl_lastrow = row; return;
    }
    while (rl_lastrow != row) { rl_add(cb + rl_lastrow * CS_W); rl_lastrow = (rl_lastrow + 1u) % CS_H; }
}
static void rl_sample(uint32_t t)
{
    if (rl_ns >= RL_NS) return;
    uint32_t *v = rl_s[rl_ns++];
    v[0] = t; v[1] = RECORDING; v[2] = sw_n; v[3] = sw_w; v[4] = sw_max; v[5] = sw_to; v[6] = sw_low; v[7] = hd_n; v[8] = hd_skip;
}
/* MOD63: rozdily citacu za REC log (co se substituuje KAZDY snimek, kolik volani ma ktery hook) */
#define CS_NV 27
static uint32_t cs0[CS_NV + 14], ps0[PSET_N];
static void cs_snap(uint32_t *o)
{
    uint32_t v[CS_NV] = { engio_calls, h3_seen, h3_sub, h4_eseen, h4_esub, h4_seen, h4_sub, prod_seen, p84_seen, p84_sub,
        e24_a_seen, e24_a_sub, e24_s_seen, e24_s_sub, edo_hits, edo_fsub, rov_hits, sed_hits,
        cs_sum(x4_sub, 4), cs_sum(pset_subn, PSET_N), cs_sum(dset_subn, DSET_N), geo_lists,
        ps_rov, ps_eng, eng_win, rov_win, sed_win };
    for (int i = 0; i < CS_NV; i++) o[i] = v[i];
    for (int i = 0; i < 14; i++) o[CS_NV + i] = hk_calls[i];
}
static const char *cs_nm[CS_NV + 14] = { "engio_calls","h3_seen","h3_sub","h4_eseen","h4_esub","h4_seen(rov)","h4_sub(rov)","prod_seen","p84_seen","p84_sub",
    "e24_a_seen","e24_a_sub","e24_s_seen","e24_s_sub","edo_hits","edo_fsub","rov_hits","sed_hits","x4_sub","pset_sub","dset_sub","geo_lists","pset_pres_rov","pset_pres_engio","engio_v_okne","rov_v_okne","sed_v_okne",
    "call_sslt","call_engio","call_b4","call_edo","call_gen","call_rov","call_sed","call_ssd","call_vbuf","call_pya_gr","call_pya_aw","call_vbt","call_sel","call_vsp" };
static int rs1_text(char *b, int n);   /* RS1 (FX349, definice u r0_rec_cbr) */
static int p25_rec_text(char *b, int n);   /* P25 (definice za ob_tick) */
static void rl_write(uint32_t t0)
{
    int lvr_tall, lvr_tml; tasks_count(&lvr_tall, &lvr_tml);   /* CL6 */
    char fn[32]; uint32_t sz; int i;
    for (i = 0; i < 100; i++) { snprintf(fn, sizeof(fn), "ML/LOGS/LVR%02d.TXT", i); if (FIO_GetFileSize(fn, &sz) != 0) break; }
    if (i >= 100) { NotifyBox(4000, "LVR00..99 plne - smaz ML/LOGS/LVR*"); return; }
    if (!rl_buf) { NotifyBox(4000, "LVR: bez bufferu"); return; }
    rl_len = 0;
    FILE *f = (FILE *)1;   /* PL71: vse do rl_buf, na kartu az na konci jednim zapisem */
    char b[768]; int n;   /* CL7: hlavicka > 320 (CL2/CL6 pole) — snprintf vraci plnou delku ⇒ rl_app cetl za bufferem */
    n = snprintf(b, sizeof(b), LVFIX_BUILD " %s | REC start t=%d ms | start-skip %d | early-abort %d | rov preskoceno %d listu %d rychle %d prenauc %d | ZAHOZENO %d (z toho fl0 %d, fl4/8 %d; skip_fn %x) | flicker OFF %d/%d tab=%x +4=%x puvodni=%x | abort ch4 %d (selhal %d) | fix=%d arb=%d | konzole @%x idx @%x (idx=%d) | CL2 fio blok %d (za REC %d) | CL6 uloh %d/%d (ML %d)\n",
                 fn, (int)t0, (int)rs_sk, (int)sw_early, (int)rc_skip, (int)rc_used, (int)rc_fast, (int)rc_relearn, (int)sk_n, (int)sk_n0, (int)sk_n4, (unsigned)sk_fn, (int)flk_n, (int)flk_rest, (unsigned)flk_cur, (unsigned)flk_cur4, (unsigned)flk_orig, (int)sw_ab, (int)sw_abf, (int)lvfix_on, 0 /* UK5: arb44 = konstanta 0 (format logu beze zmeny) */, (unsigned)cs_buf, (unsigned)cs_idx, cs_idx ? (int)MEM(cs_idx) : -1, (int)fio_blk, (int)fio_blk_rec, lvr_tall, (int)task_max, lvr_tml);
    rl_app(b, n);
    n = snprintf(b, sizeof(b), "FX76 PAMET pri REC: malloc %d, AllocateMemory %d\n", GetFreeMemForMalloc(), GetFreeMemForAllocateMemory());   /* 10.10.: SD „File create error / Write error“ po FX74/75 (+17 kB) — halda? */
    rl_app(b, n);
    n = lvg_konfig(b, (int)sizeof(b) - 2); b[n++] = '\n';   /* LVG1: citace od zapnuti pri tomto klipu */
    rl_app(b, n);
    if (&mlvl_mem[0] != 0)
    {
        n = snprintf(b, sizeof(b), "MEM1 mlv_lite pamet (od zapnuti): realokaci %d (bez pameti %d), bity stavu posledni %x | uvolneno po REC %d, RAW vyp %d | obnova v klidu %d | REC: realokace pri startu %d, odmitnuto %d | start REC shoot %d MB SRM %d MB\n",
                     (int)mlvl_mem[0], (int)mlvl_mem[1], (unsigned)mlvl_mem[2], (int)mlvl_mem[3], (int)mlvl_mem[4], (int)mlvl_mem[5], (int)mlvl_mem[6], (int)mlvl_mem[7], (int)mlvl_mem[8], (int)mlvl_mem[9]);
        rl_app(b, n);
    }
    if (&mlvl_blk[0] != 0)
    {
        n = snprintf(b, sizeof(b), "BLK1 cerna klipu (14 b): zmerena %d, zapsana %d | pevna od zapnuti %d | FIRE %d\n",
                     (int)mlvl_blk[0], (int)mlvl_blk[1], (int)mlvl_blk[2], lvfix_on ? 1 : 0);
        rl_app(b, n);
    }
    if (&mlvl_bits[0] != 0)
    {
        static const int an[5] = { 14, 8, 9, 10, 12 };   /* crop_rec bitdepth ⇒ bity analog */
        n = snprintf(b, sizeof(b), "BIT1 hloubka klipu: kontejner %d b, efektivni %d b (digitalni zisk), analog crop_rec %d b (bitdepth %d), white %d, output_format %d\n",
                     (int)mlvl_bits[0], (int)mlvl_bits[1], mlvl_bits[2] < 5u ? an[mlvl_bits[2]] : -1, (int)mlvl_bits[2], (int)mlvl_bits[3], (int)mlvl_bits[4]);
        rl_app(b, n);
        hflat_log();   /* HFLAT1 */
        n = snprintf(b, sizeof(b), "PBLK1 Preview black N %d (podil R %d B %d kroku G, procent): zapisu za REC %d, navratu 0x7800 %d\n", &crop_mood_pblk ? crop_mood_pblk() : -1, &crop_mood_pblrb ? (crop_mood_pblrb() >> 8) & 0xFF : -1, &crop_mood_pblrb ? crop_mood_pblrb() & 0xFF : -1, &crop_pblk_n ? (int)crop_pblk_n : -1, &crop_pblk_rst ? (int)crop_pblk_rst : -1);
        rl_app(b, n);
    }
    n = rs1_text(b, sizeof(b)); if (n > (int)sizeof(b) - 1) n = (int)sizeof(b) - 1; rl_app(b, n);   /* FX349 RS1 */
    n = snprintf(b, sizeof(b), "HFR1 klip: fps x1000 %d (casovace pri startu REC) | crop_rec HFR cil %d (0 = fps Canonu) | crop_preset %d | ds %d | zahozeno na startu %d | FPS1 radek A %d B %d HEAD3 0x%x HEAD4 0x%x\n",
                 rl_fps1k, rl_hfr, rl_cpi, (int)lv_dispsize, (int)rs_sk, rl_ab >> 16, rl_ab & 0xFFFF, rl_h34 >> 16, rl_h34 & 0xFFFF);
    rl_app(b, n);
    if (rl_cpi == 12 || rl_cpi == 13) {   /* OG3: klip Crop mood 5.8K / 5.7K 1.53 (nebo starych Presets 12/13) */
        n = snprintf(b, sizeof(b), "OG3 klip: rezim %d (cfg %d) | fps cil x1000 %d, B %d, hak reg %d | zaznam mlv_lite %dx%d | raw_info %dx%d roztec %d buf %x | OG2 sezeni %d, start selhal %d, stav %d (0 OFF 1 ON 2 STOP 3 FAULT)\n",
                     &crop_mood_og ? crop_mood_og(0) : -1, &crop_mood_og ? crop_mood_og(5) : -1, &crop_mood_og ? crop_mood_og(2) : -1, &crop_mood_og ? crop_mood_og(3) : -1,
                     &crop_mood_og ? crop_mood_og(4) : -1, &mlvl_rx ? (int)mlvl_rx : -1, &mlvl_ry ? (int)mlvl_ry : -1,
                     (int)raw_info.width, (int)raw_info.height, (int)raw_info.pitch, (unsigned)raw_info.buffer, (int)(og2_state() >> 16), (int)((og2_state() >> 8) & 0xFFu), (int)(og2_state() & 0xFFu));
        rl_app(b, n);
    }
    if (rl_hfr >= 45000) {   /* HFR60: klip radku s kratsim ctenim — sada + RAW pri STOPu (fl 0 = ch4 hotovy pred STOP listem) */
        n = hfr_text(b, (int)sizeof(b) - 120); if (n > (int)sizeof(b) - 120) n = (int)sizeof(b) - 120;
        n += snprintf(b + n, sizeof(b) - n, " | klip: snimku %d, zahozeno %d, roztrzenych %d, ch4 bezel pri STOPu (r < ch4_low) celkem %d, okno STOP->START posl. %d us max %d us\n",
                      (int)rs_n, (int)rs_sk, (int)rs_tear, (int)sw_low, (int)hd_lastwin, (int)hd_max);
        if (n > (int)sizeof(b) - 1) n = (int)sizeof(b) - 1;
        rl_app(b, n); }
    if (c169_own) {   /* C169: klip 3x3 16:9 se skutecnym orezem nahledu */
        n = c169_text(b, (int)sizeof(b) - 2); if (n > (int)sizeof(b) - 2) n = (int)sizeof(b) - 2;
        b[n++] = '\n'; rl_app(b, n); }
    n = snprintf(b, sizeof(b), "BPP1 RAW hloubka: roztec ch4 klipu %d (posledni %d, SetEDmac(4) %d) => %d b | ld_ok %d\n", (int)sw_p4clip, (int)sw_pitch4, (int)sw_p4n,
                 (int)(sw_p4clip * 8u / 2080u), (int)lvfix_ld_ok);
    rl_app(b, n);
    n = p25_rec_text(b, sizeof(b)); if (n > (int)sizeof(b) - 1) n = (int)sizeof(b) - 1; rl_app(b, n);   /* P25 */
    {   /* FX250: paka HP tohoto klipu + okno klipu (START − STOP vc. cekani) + okno MIMO REC 16 s pred REC */
        static uint16_t hh[256]; for (int k = 0; k < 256; k++) hh[k] = 0;
        uint32_t nw = 0, wmax = 0, nbad = 0;
        for (uint32_t i = 1; i < fr_n && i < FR_N; i++) { if (!fr_st[i] || !fr_us[i]) continue; const uint32_t d = fr_st[i] - fr_us[i]; if (d >= 100000u) continue;
            nw++; if (d > wmax) wmax = d; uint32_t k = d < 1500u ? 0u : (d - 1500u) / 10u; if (k > 255u) k = 255u; hh[k]++;
            if ((fr_f[i] & 2u) || (((fr_f[i] >> 4) & 0xFFFu) < LM->ch4_early)) nbad++; }
        uint32_t med = 0, p95 = 0, c = 0;
        for (uint32_t k = 0; k < 256u && nw; k++) { c += hh[k]; if (!med && c * 2u >= nw) med = 1500u + k * 10u + 5u; if (!p95 && c * 100u >= nw * 95u) { p95 = 1500u + k * 10u + 5u; break; } }
        const uint32_t fs = rs_n ? rs_n : (fr_n ? fr_n : 1u);   /* FX251: jmenovatel = vsechny snimky klipu (fr_* jen prvnich ~15 s) */
        n = snprintf(b, sizeof(b), "FX250 HP %d (klip %d, ABAB 0, snimku klipu %d, roztrzenych v klipu %d) | rychla vetev rov: listu %d, preskoceno %d (%d/100 sn) | EDO v okne za REC %d/100 sn | okno prvnich %d sn med %d p95 %d max %d us (vadnych %d) | mimo REC 16 s pred REC (%d): max/s",
                     (int)(rq.on | hp_log_on), (int)hp_clip, (int)rs_n, (int)rs_tear, (int)(rq.n ? rq.n : hp_log_n), (int)rq.hit, (int)(rq.hit * 100u / fs), (int)(eng_rwin * 100u / fs), (int)nw, (int)med, (int)p95, (int)wmax, (int)nbad, (int)ow_snap_ok);
        static const char *const ow_nm[4] = { "", " | >2600/s", " | >2700/s", " | pyramida/s" };
        for (int q = 0; q < 4; q++) {
            if (q && n < (int)sizeof(b) - 24) n += snprintf(b + n, sizeof(b) - n, "%s", ow_nm[q]);
            for (int j = 0; j < 16 && n < (int)sizeof(b) - 16; j++) n += snprintf(b + n, sizeof(b) - n, " %d", (int)ow_snap[j][q]);
        }
        if (n > (int)sizeof(b) - 2) n = (int)sizeof(b) - 2;
        b[n++] = '\n';
        rl_app(b, n);
        /* FX252 CM53: posledni faze mimo REC (po REC: s pyr >2700 max hit miss mism) */
        n = snprintf(b, sizeof(b), "FX252 CM53 mimo REC (crop_rec %d, faze %d s, celkem %d):", &crop_aclive ? 1 : 0, (int)CM_PH_S, (int)cm_n);
        {   const uint32_t c0 = cm_n > 12u ? cm_n - 12u : 0u;
            for (uint32_t j = c0; j < cm_n && n < (int)sizeof(b) - 48; j++) { const cmph_t *q = &cm_r[j % CM_RN]; n += snprintf(b + n, sizeof(b) - n, " [%d: %d %d %d %d %d %d %d]", (int)q->post, (int)q->s, (int)q->pyr, (int)q->n27, (int)q->wmax, (int)q->hit, (int)q->miss, (int)q->mism); } }
        if (n > (int)sizeof(b) - 2) n = (int)sizeof(b) - 2;
        b[n++] = '\n';
        rl_app(b, n);
    }
    { int tml = 0; const char *tmt = tm_text(&tml); rl_app(tmt, tml); }   /* FX446 TTLM do LVR */
    n = snprintf(b, sizeof(b), "\n=== PO REC (PL68): cbr %d obnov %d | pred: full/s %d rows %d pyramida %d duvod %x (1 pset 2 gate 4 full 8 rows 10 frozen 20 pyramida) | reinit %d | po reinitu full/s %d pyramida %d ===\n",
                 (int)pr_cbr, (int)pr_n, (int)(pr_full0 & 0xFFFFu), (int)pr_rows0, (int)pr_pyr0, (unsigned)pr_why, (int)pr_bounce, pr_full1 ? (int)(pr_full1 & 0xFFFFu) : -1, (int)pr_pyr1);
    if (n >= (int)sizeof(b)) n = (int)sizeof(b) - 1;
    rl_app(b, n);
    {   /* CL9: jmena uloh ML (CL8: po „Raw detect error“ ML 20 → 21 natrvalo = visici uloha — ktera?) */
        tattr_t a; n = snprintf(b, sizeof(b), "ULOHY ML:");
        for (int id = 1; id <= (int)task_max && n < (int)sizeof(b) - 40; id++) {
            if (is_taskid_valid(1, id, &a) != 0) continue;
            const char *nm = a.name ? a.name : "?";
            if (task_is_ml(nm)) n += snprintf(b + n, sizeof(b) - n, " %s(%d/%d)", nm, a.state, a.wait_id);
        }
        n += snprintf(b + n, sizeof(b) - n, "\n"); if (n >= (int)sizeof(b)) n = (int)sizeof(b) - 1;
        rl_app(b, n);
    }
    n = snprintf(b, sizeof(b), "\n=== DIS1 dual ISO: seen %d c0 %x lv %d prep %d | listy jedno ISO %d dual %d recovery %d | Timer B preset %d nativ %d posl %x | haky 3x3 %d ===\n",
                 DIS_RD(crop_diso_seen), (unsigned)DIS_RD(crop_diso_c0), DIS_RD(crop_diso_lv), DIS_RD(crop_diso_prep), DIS_RD(crop_diso_n1), DIS_RD(crop_diso_nd), DIS_RD(crop_diso_nk),
                 DIS_RD(crop_diso_tbn), DIS_RD(crop_diso_tbnat), (unsigned)DIS_RD(crop_diso_tbv), DIS_RD(crop_diso_hkn));
    rl_app(b, n);
    n = snprintf(b, sizeof(b), "\n=== CITACE (kumulativni od zapnuti) ===\nt_ms rec stop_listu cekano max_us to br start_listu zh\n");
    rl_app(b, n);
    for (int k = 0; k < rl_ns; k++) {
        uint32_t *v = rl_s[k];
        n = snprintf(b, sizeof(b), "%d %d %d %d %d %d %d %d %d\n", (int)(v[0] - t0), (int)v[1], (int)v[2], (int)v[3], (int)v[4], (int)v[5], (int)v[6], (int)v[7], (int)v[8]);
        rl_app(b, n);
    }
    n = snprintf(b, sizeof(b), "\n=== PO SNIMCICH (STOP list) n=%d: i t_ms fl rows wait_us jp_size stop_us start_minus_stop_us canon_us nase_hooky_us ===\nfl: 1=cekano 2=TIMEOUT 4=brzo(r<1500) 8=mimo 16=abort selhal 0=RAW hotovy\n", (int)fr_n);
    rl_app(b, n);
    {   static char fb[4096]; int fl = 0;   /* po blocich — mene zapisu behem REC */
        for (uint32_t k = 0; k < fr_n && k < FR_N; k++) {
            fl += snprintf(fb + fl, sizeof(fb) - fl, "%d %d %d %d %d %x %d %d %d %d\n", (int)k, (int)(fr_t[k] - t0), (int)(fr_f[k] & 0xFu),
                           (int)((fr_f[k] >> 4) & 0xFFFu), (int)(fr_f[k] >> 16), (unsigned)fr_sz[k],
                           (int)(fr_us[k] - fr_us[0]), fr_st[k] ? (int)(fr_st[k] - fr_us[k]) : -1, (int)fr_cn[k], (int)fr_hk[k]);   /* MOD60/61 */
            if (fl > (int)sizeof(fb) - 64) { rl_app(fb, fl); fl = 0; }
        }
        if (fl) rl_app(fb, fl);
    }
    {   static const char *hn[HK_N] = { "sslt","engio","b4","edo","gen","rov","sed","ssd","vbuf","pya_gr","pya_aw","vbt","sel","vsp" };
        n = snprintf(b, sizeof(b), "\n=== NASE HOOKY V OKNE STOP->START: prumer us na okno (vse n=%d | pomala canon>=2700 n=%d) ===\n", (int)hk_win_all, (int)hk_win_slow);
        rl_app(b, n);
        for (int i = 0; i < HK_N; i++) {
            n = snprintf(b, sizeof(b), "%s %d %d\n", hn[i], hk_win_all ? (int)(hk_us_all[i] / hk_win_all) : 0, hk_win_slow ? (int)(hk_us_slow[i] / hk_win_slow) : 0);
            rl_app(b, n);
        }
        n = snprintf(b, sizeof(b), "\n=== PRUMERNA OSA LISTU (oken %d, canon prumer %d us): idx list t_prumer t_pomala(>=2700) rov_us ===\n", (int)ml_n, ml_n ? (int)(ml_can / ml_n) : 0);
        rl_app(b, n);
        for (int j = 0; j < 16; j++) if (ml_c[j]) { n = snprintf(b, sizeof(b), "%d %x %d %d %d\n", j, (unsigned)ml_b[j], (int)(ml_t[j] / ml_c[j]), ms_c[j] ? (int)(ms_t[j] / ms_c[j]) : -1, (int)(ml_d[j] / ml_c[j])); rl_app(b, n); }
        for (int c = 0; c < 3; c++) {
            wl_t *x = &wl_buf[c]; if (!x->n) continue;
            n = snprintf(b, sizeof(b), "\n=== OKNO %s: canon=%d us nase(rov)=%d us, listu %d (list t_od_konce_cekani_us rov_us) ===\n", c == 0 ? "NEJPOMALEJSI" : (c == 1 ? "STREDNI" : "NEJRYCHLEJSI"), (int)x->canon, (int)x->hk, (int)x->n);
            rl_app(b, n);
            for (uint32_t j = 0; j < x->n && j < WL_N; j++) { n = snprintf(b, sizeof(b), "%x %d %d\n", (unsigned)x->b[j], (int)x->t[j], (int)x->d[j]); rl_app(b, n); }
        }
    }
    {   uint32_t c1[CS_NV + 14]; cs_snap(c1);   /* MOD63 */
        n = snprintf(b, sizeof(b), "\n=== CITACE ZA REC LOG (snimku %d): jmeno rozdil na_snimek_x100 ===\n", (int)fr_n);
        rl_app(b, n);
        for (int i = 0; i < CS_NV + 14; i++) {
            uint32_t d = c1[i] - cs0[i];
            n = snprintf(b, sizeof(b), "%s %d %d\n", cs_nm[i], (int)d, fr_n ? (int)(d * 100u / fr_n) : 0);
            rl_app(b, n);
        }
        for (int q = 0; q < PSET_N; q++) { n = snprintf(b, sizeof(b), "pset %x sub %d\n", (unsigned)pset_reg[q], (int)(pset_subn[q] - ps0[q])); rl_app(b, n); }
    }
    n = snprintf(b, sizeof(b), "\n=== SetEDmac(4) VOLAJICI (volajici posl_cil celkem za_REC) used=%d over=%d ===\n", (int)s4_used, (int)s4_over);
    rl_app(b, n);
    for (uint32_t k = 0; k < s4_used && k < S4_N; k++) {
        n = snprintf(b, sizeof(b), "%x %x %d %d\n", (unsigned)s4_ca[k], (unsigned)s4_d[k], (int)s4_n[k], (int)s4_nrec[k]);
        rl_app(b, n);
    }
    for (uint32_t c = 0; (*lvdbg_lvd->rg) && c < RG_CAP && c < rg_used; c++) {   /* MOD59 */
        rg_t *x = &(*lvdbg_lvd->rg)[c];
        static char tb2[4096]; int tl = 0;
        tl += snprintf(tb2 + tl, sizeof(tb2) - tl, "\n=== OSA #%d %s: snimek i=%d, udalost na vzorku %d z %d (150 us) ===\ndt_us bezi(b0=ch4,b1=0A,b2=0B,b3=12,b4=13,b5=15,b6=18) p4 p0A p0B p12 p13 p15 p18 cil4\n",
                       (int)c, x->kind ? "TIMEOUT" : "NORMAL", (int)x->fi, (int)x->trig, (int)x->tot);
        uint32_t cnt = x->tot < RG_N ? x->tot : RG_N, st = x->tot - cnt;
        for (uint32_t j = 0; j < cnt; j++) {
            uint32_t i = (st + j) % RG_N;
            tl += snprintf(tb2 + tl, sizeof(tb2) - tl, "%d %x %x %x %x %x %x %x %x %x\n", (int)x->dt[i], (unsigned)x->a[i],
                           (unsigned)x->p[i][0], (unsigned)x->p[i][1], (unsigned)x->p[i][2], (unsigned)x->p[i][3],
                           (unsigned)x->p[i][4], (unsigned)x->p[i][5], (unsigned)x->p[i][6], (unsigned)x->p[i][7]);
            if (tl > (int)sizeof(tb2) - 128) { rl_app(tb2, tl); tl = 0; }
        }
        if (tl) rl_app(tb2, tl);
    }
    for (uint32_t c = 0; tbx && c < TBX_CAP; c++) {   /* MOD52: TB sonda po timeoutu */
        tbx_t *x = &tbx[c]; if (!x->n) continue;
        static char tb[4096]; int tl = 0;
        tl += snprintf(tb + tl, sizeof(tb) - tl, "\n=== TB PO TIMEOUTU #%d: snimek i=%d dst0=%x | START list +%d us | SetEDmac(4) +%d us -> %x | n=%d ===\ndt_us bezi ptr cil (ptr-dst0)/3808 (ptr-cil)/3808\n",
                       (int)c, (int)x->fi, (unsigned)x->dst0, (int)x->tstart, (int)x->tsed, (unsigned)x->dsed, (int)x->n);
        for (uint32_t i = 0; i < x->n && i < TBX_N; i++) {
            uint32_t pp = x->p[i] & 0x3FFFFFFFu, d0 = x->dst0 & 0x3FFFFFFFu, dc = x->d[i] & 0x3FFFFFFFu;
            tl += snprintf(tb + tl, sizeof(tb) - tl, "%d %d %x %x %d %d\n", (int)x->dt[i], (int)x->a[i], (unsigned)x->p[i], (unsigned)x->d[i],
                           (int)((int)(pp - d0) / 3808), (int)((int)(pp - dc) / 3808));
            if (tl > (int)sizeof(tb) - 96) { rl_app(tb, tl); tl = 0; }
        }
        if (tl) rl_app(tb, tl);
    }
    const char *am = get_assert_msg();
    if (am && am[0]) { rl_app("\n=== POSLEDNI ASSERT ===\n", 25); rl_app((void *)am, strlen(am)); }
    else rl_app("\n=== POSLEDNI ASSERT: zadny ===\n", 32);
    n = snprintf(b, sizeof(b), "\n=== KONZOLE ML od startu REC -20 radku (%d B) ===\n", (int)rl_hn);
    rl_app(b, n);
    if (rl_hn <= RL_HIST) rl_app(rl_hist, rl_hn);
    else { uint32_t st = rl_hn % RL_HIST; rl_app(rl_hist + st, RL_HIST - st); rl_app(rl_hist, st); }
    if (cs_buf && cs_idx) {   /* rozpracovany radek */
        char t[CS_W + 2]; const volatile char *cb = (const volatile char *)cs_buf;
        uint32_t row = (MEM(cs_idx) % (CS_W * CS_H)) / CS_W, e = CS_W;
        while (e > 0 && cb[row * CS_W + e - 1u] == ' ') e--;
        for (uint32_t k = 0; k < e; k++) t[k] = cb[row * CS_W + k];
        t[e] = '\n'; rl_app(t, e + 1u);
    }
    {   /* PL72: ADTG/CMOS hooky crop_rec (CM7) — rozdil za logovane snimky */
        char q[300]; uint32_t d[12], nf = fr_n ? fr_n : 1u; for (int k = 0; k < 12; k++) d[k] = sio1[k] - sio0[k];   /* K2: 200 ⇒ 300 (konec radku se useknul) */
        int m = snprintf(q, sizeof(q), "\n=== SIO (PL72/CM7) ok %d ver %d snimku %d | ADTG volani/sn %d slov/sn %d shodnych %d zmenenych %d us/sn %d | CMOS volani/sn %d slov/sn %d shodnych %d zmenenych %d us/sn %d | 1. zmena klic %x | K2 REC c. %d ===\n",
            (int)sio_ok, (int)sio1[11], (int)nf, (int)(d[0] / nf), (int)(d[1] / nf), (int)d[2], (int)d[3], (int)(d[4] / nf), (int)(d[5] / nf), (int)(d[6] / nf), (int)d[7], (int)d[8], (int)(d[9] / nf), (unsigned)sio1[10],
            &crop_sio_nrec ? (int)crop_sio_nrec : -1);
        rl_app(q, m);
    }
    {   /* PL71: START KLIPU */
        char q[96]; int m = snprintf(q, sizeof(q), "\n=== START KLIPU (PL71) prvnich %d STOPu: i fl rows wait win_pred ===\n", (int)pm_n); rl_app(q, m);
        for (uint32_t k = 0; k < pm_n && k < PM_N; k++) { m = snprintf(q, sizeof(q), "%d %d %d %d %d\n", (int)k, (int)(pm_f[k] & 0xFFu), (int)((pm_f[k] >> 8) & 0xFFFu), (int)(pm_f[k] >> 20), (int)pm_w[k]); rl_app(q, m); }
    }
    if (RECORDING) { NotifyBox(3000, "LVR odlozen (REC)"); return; }   /* zapis nikdy za REC */
    f = FIO_CreateFile(fn);
    if (!f) { NotifyBox(4000, "Zapis logu selhal"); return; }
    { int wr = FIO_WriteFile(f, rl_buf, rl_len); FIO_CloseFile(f); if (wr != (int)rl_len) NotifyBox(4000, "LVR zapis %d/%d", wr, (int)rl_len); }
    rl_last = i;   /* SB2: bez beep() (Sound OFF ⇒ pipalo ~3 s po kazdem klipu) */
    NotifyBox(5000, "Stahovani logu dokonceno\n%s", fn);
}
static void o4_log(void);   /* FX188 */
static void o4_evlog(uint32_t i)   /* FX190: 1 radek na vadny snimek (z rl_task, a1a_put = fio_ok, ne REC, ne po vypinaci) */
{
    static char b[560]; const o4ev_t *e = &o4_ev[i];
    snprintf(b, sizeof(b), "t=%d FX190 vadny snimek #%d (sn %d): od e2_hook %d us | RD start %d us po e2_hook (-1 = nezacal) | RD stav %x ukazatel %x zdroj %x | ch13 %x ch14 %x | e11 timeout celkem %d | HP navrat %x | slurpu %d | kopie bezi %d | rewindu %d | FX256 e11 tiku %d 1. tik %d us tiche %d stare %d | HPTimer zahozeno v snimku %d bity %x\n",
             (int)e->t, (int)i + 1, (int)e->fr, (int)e->age, e->st == 0xFFFFFFFFu ? -1 : (int)e->st, (unsigned)e->rds, (unsigned)e->rdp, (unsigned)e->src, (unsigned)e->c13, (unsigned)e->c14,
             (int)e->to, (unsigned)e->hpr, (int)e->sl, (int)e->cpb, (int)e->rw, (int)e->tk, e->t1 == 0xFFFFFFFFu ? -1 : (int)e->t1, (int)e->xs, (int)e->old, (int)e->dd, (unsigned)e->hb);
    a1a_put(b);
}
static void a1a_log_stop(void)
{
    static char b[640]; const uint32_t *v = a1a_lv, dt = v[1] ? v[1] : 1u, f10 = dt >= 100000u ? v[0] * 10u / (dt / 1000u) : v[0] * 10000u / dt;
    snprintf(b, sizeof(b), "t=%d FX170 A1 STOP #%d %s duvod %x | %d ms, snimku %d (%d.%d sn/s) | pozadavek->konec %d ms | RD abort %d rewind %d | latch>3,5ms %d max %d us | V1 cely %d 6336 %d jiny %d | konec V 1733 %d jiny %d | alloc %d/s | wmiss %d P on %d | po konci: 383D4 %x a1win %d lv %d pauza %d ds %d | starty %d stopy %d kill %d\n",
             (int)get_ms_clock(), (int)(a1a_nstop + a1a_nkill), a1a_lkill ? "KILL" : "ok", (unsigned)v[13], (int)v[1], (int)v[0], (int)(f10 / 10u), (int)(f10 % 10u), (int)v[2], (int)v[3], (int)v[4],
             (int)v[5], (int)v[6], (int)v[7], (int)v[8], (int)v[9], (int)v[10], (int)v[11], (int)v[12], (int)v[14], (int)v[15],
             (unsigned)a1s_rb1, &crop_x5_a1win ? crop_x5_a1win : -1, lv ? 1 : 0, LV_PAUSED ? 1 : 0, (int)lv_dispsize, (int)a1a_non, (int)a1a_nstop, (int)a1a_nkill);
    a1a_put(b);
    {   static char c2[1200];   /* FX172: sada + cas RD (1635 = G8, 1636 = plochy) + a1T (dlazdice, poradi, vystup, kopie) */
        snprintf(c2, sizeof(c2), "t=%d FX172 a1 sada %d: RD %d..%d us | a1T RD L %d R %d | AW7->RD %d..%d us ord ok %d bad %d | dq A %d/%d/%d B %d/%d/%d | kopie ok %d to %d skip %d fail %d stara %d %d..%d us posl %d zamek max %d | uloha kopie alive %d konce %d | dump %d | FX173 kopie %s casnych %d | LCD cte %d zavod %d (%d..%d us po AW) | sutr %d iso %d | cerna %d | FX175 cerny start %d (naplneni %d, zahozeni %d) | FX178 zoom 5x %d (%d ms) menu bez bounce %d zi %d | FX179 cerno zoom %d (GetRead %d) | FX180 navrat z 10x %d (%d ms) | FX182 LCD 112C8 %x 11308 %x 11314 %x 1192C %x\n",
                 (int)get_ms_clock(), (int)x5a1_wt, (int)e3_rdmin, (int)e3_rdmax, (int)a1t_rd[0], (int)a1t_rd[1], (int)a1t_dtmin, (int)a1t_dtmax, (int)a1t_ord_ok, (int)a1t_ord_bad,
                 (int)a1t_dq[0][0], (int)a1t_dq[0][1], (int)a1t_dq[0][2], (int)a1t_dq[1][0], (int)a1t_dq[1][1], (int)a1t_dq[1][2],
                 (int)x5cp_n, (int)x5cp_to, (int)x5cp_skip, (int)x5cp_fail, (int)x5cp_stale, (int)x5cp_min, (int)x5cp_max, (int)x5cp_last, (int)x5cp_lk_max, (int)x5cp_alive, (int)x5cp_nq, (int)a1t_dumpn,
                 x5a1_wt != 1636u ? "-" : a1t_mode ? "CASNA" : "POZDNI", (int)a1t_kne, (int)a1t_gr, (int)a1t_race, (int)a1t_grdmin, (int)a1t_grdmax, (int)lens_info.raw_shutter, (int)lens_info.raw_iso, (int)a1t_nclr, (int)a1t_nblk, (int)a1t_nfill, (int)a1t_ninv,
                 &crop_zm_n ? crop_zm_n : -1, &crop_zm_t ? crop_zm_t : -1, &crop_nb_n ? crop_nb_n : -1, &crop_zi_ret ? crop_zi_ret : -1, (int)a1t_nzb, (int)a1t_nzbg, &crop_zm_xn ? crop_zm_xn : -1, &crop_zm_xt ? crop_zm_xt : -1,
                 (unsigned)shamem_read(0xC0F112C8u), (unsigned)shamem_read(0xC0F11308u), (unsigned)shamem_read(0xC0F11314u), (unsigned)shamem_read(0xC0F1192Cu));
        a1a_put(c2); }
    if (X5_35(x5a1_wt)) {   /* FX244: + 1803; CZ3: kde ch4 skoncil (FX203: V1 „jiny“ ve vsech snimcich 3.5K) — je RAW cely? */
        static char c6[300];
        snprintf(c6, sizeof(c6), "t=%d CZ3 V1 3.5K sada %d CZ10 %s (RD ze slurpu %d, zaloha %d): cely %d jiny %d | CZ7 cekani na RAW pred STOP: on %d n %d dotekalo %d (max %d B) cekani max %d us prumer %d us strop %d | vypisu %d\n", (int)get_ms_clock(), (int)x5a1_wt, cz10_b ? "B" : "A", (int)cz10_gsl, (int)cz10_gto,
                 (int)v1_cnt[0], (int)v1_cnt[2], (int)cz7_on, (int)cz7_n, (int)cz7_nmv, (int)cz7_mvmax, (int)cz7_wmax, cz7_n ? (int)(cz7_wsum / cz7_n) : 0, (int)cz7_to, (int)cz_dumpn);
        a1a_put(c6); }
    o4_log();
}
static void o4_log(void)   /* FX188: radky O4 / RAW2 / kopie + PH0 — za STOP a jednou po 30 s a1 (log i bez STOPu) */
{
    if (x5a1_wt == 1641u) {   static char c5[300];   /* FX191 2K: presun pyramidy, cerny start */
        snprintf(c5, sizeof(c5), "t=%d FX191 2K sada 1641: pyramida FIRE AW+GR L0 %d L1 %d L2 %d L3 %d L4 %d mimo %d | cerny druh %d | snimku %d\n",
                 (int)get_ms_clock(), (int)o4_pyn[0], (int)o4_pyn[1], (int)o4_pyn[2], (int)o4_pyn[3], (int)o4_pyn[4], (int)o4_pyskip, (int)a1t_blk_kind, (int)e3_done);
        a1a_put(c5); }
    if (x5_o4(x5a1_wt)) {   static char c3[1200];   /* FX185 O4: RD (R1/R2), sonda trhliny ch4, readback deskriptoru, kopie; CZ3: + 1799 */
        snprintf(c3, sizeof(c3), "t=%d FX185 O4 %s (R1 vadne %d): snimku O4 %d geo bad %d | RD A %d B start %d hotovo %d skip %d nedojelo %d mezera A->B max %d us | ch4 konec A: posl %d min %d max %d n %d necinny %d | ch4 konec RD: posl %d min %d max %d n %d necinny %d | RAW %x | rb 0C %x 10 %x 14 %x 18 %x 1C %x 20 %x 28 %x | kopie: dev bezi %d | dump %d | KONTROLA SADY h %d te2 V %d dev V %d (slot +44 %x +144 %d, haky sl %d sd %d te2 %d) | FX186 pyramida FIRE %d: AW+GR L0 %d L1 %d L2 %d L3 %d L4 %d mimo %d | job %x %x %x %x %x | VERDIKT %s\n",
                 (int)get_ms_clock(), o4_cur == 1u ? "R1" : "R2", (int)o4_r1bad, (int)o4_nfr, (int)o4_geo_bad, (int)o4_nA, (int)o4_nB, (int)o4_nBd, (int)o4_bskip, (int)o4_unf, (int)o4_bgap,
                 (int)o4_c4[0][0], (int)o4_c4[0][1], (int)o4_c4[0][2], (int)o4_c4n[0][0], (int)o4_c4n[0][1], (int)o4_c4[1][0], (int)o4_c4[1][1], (int)o4_c4[1][2], (int)o4_c4n[1][0], (int)o4_c4n[1][1],
                 (unsigned)o4_rawb, (unsigned)o4_rb[0], (unsigned)o4_rb[1], (unsigned)o4_rb[2], (unsigned)o4_rb[3], (unsigned)o4_rb[4], (unsigned)o4_rb[5], (unsigned)o4_rb[6], (int)o4_cpdv, (int)o4_dumpn,
                 x5w_find(x5a1_wt) ? (int)x5w_find(x5a1_wt)->h : -1, (int)O4_H,   /* CZ3: h sady (1280 / 1216) */ (int)x5hh_rb[2], (unsigned)x5hh_rb[0], (int)x5hh_rb[2], (int)x5hh_sl, (int)x5hh_sd, (int)x5hh_te2,
                 (int)o4_pyr, (int)o4_pyn[0], (int)o4_pyn[1], (int)o4_pyn[2], (int)o4_pyn[3], (int)o4_pyn[4], (int)o4_pyskip,
                 (unsigned)o4_job[0], (unsigned)o4_job[1], (unsigned)o4_job[2], (unsigned)o4_job[3], (unsigned)o4_job[4],
                 (o4_nfr && !o4_geo_bad && (!o4_pyr || (o4_pyn[1] + 8u >= o4_nfr && !o4_pyskip)) && o4_unf <= 3u && !o4_bskip && !x5cp_to && !x5cp_fail && x5cp_n + 3u >= o4_nfr && x5w_find(x5a1_wt) && x5hh_rb[2] == x5w_find(x5a1_wt)->h - 16u) ? "OK" : "VADA");   /* CZ3: vystup V = h − 16 (1264 / 1200) */
        a1a_put(c3);
        snprintf(c3, sizeof(c3), "t=%d FX187 RAW2 on %d aktivni %d: fs0 %x sz %d gen %d (mlv_lite %d) | slurp RAW1 %d RAW2 %d mimo %d novy fs0 %d | RD z RAW1 %d RAW2 %d | ch4 pri konci RD: v ctenem %d jinde %d (konec A %d/%d) | V1 cely %d 6336 %d jiny %d\n",
                 (int)get_ms_clock(), (int)raw2_on, (int)r2_act, (unsigned)r2_fs, &mlvl_fs0_sz ? (int)mlvl_fs0_sz : -1, (int)r2_gen, &mlvl_fs0 ? 1 : 0, (int)r2_n[0], (int)r2_n[1], (int)r2_skip, (int)r2_inv,
                 (int)r2_rd[0], (int)r2_rd[1], (int)o4_c4n[1][0], (int)o4_c4x[1], (int)o4_c4n[0][0], (int)o4_c4x[0], (int)v1_cnt[0], (int)v1_cnt[1], (int)v1_cnt[2]);
        a1a_put(c3);
        snprintf(c3, sizeof(c3), "t=%d FX188 kopie %s: start po AW %d..%d us, rezerva konec kopie->LCD %d..%d us, zavod %d, LCD bez cerstve kopie %d | casna: kopii %d, cekani max %d tiku, timeout %d | RAW zdroj behem RD zmenen/stejny: RAW1 %d/%d RAW2 %d/%d | snimku %d | FX190 vadnych %d, rewind %d (pri nedojetem RD %d, posl. %d us po e2_hook, RD bezel %d), HP chyba %d, e11 ok %d timeout %d\n",
                 (int)get_ms_clock(), o4_ck ? "CASNA (B)" : "POZDNI (A)", (int)o4_csmin, (int)o4_csmax, (int)o4_mgmin, (int)o4_mgmax, (int)o4_race, (int)o4_nocp,
                 (int)o4_ekick, (int)o4_etmax, (int)o4_eto, (int)o4_rch[0], (int)o4_rsm[0], (int)o4_rch[1], (int)o4_rsm[1], (int)e3_done,
                 (int)o4_evn, (int)o4_rwn, (int)o4_rwunf, (int)o4_rwage, (int)o4_rwrd, (int)o4_hpbad, (int)e11_ok, (int)e11_to);
        a1a_put(c3);
        {   static char c5[1400];   /* FX252 rozklad kopie R; FX254: 720 → 1400 (+ FX253/FX254 pole) */
            int m = snprintf(c5, sizeof(c5), "t=%d FX252 KOPIE R: kopii %d | probuzeni max %d (>5 ms %d) | zamek max %d | EDMAC max %d (>5 ms %d) | CBR->uloha max %d (>5 ms %d) | zavod pravy %d / pozdni probuzeni %d | bez kopie zadana %d / nezadana %d (vynech. develop bezi %d, skip %d) | nejhorsi [t ms wake/lock/edma/post kick-po-AW fl]:",
                             (int)get_ms_clock(), (int)cpx_n, (int)cpx_wmax, (int)cpx_w5, (int)cpx_lmax, (int)cpx_emax, (int)cpx_e5, (int)cpx_pmax, (int)cpx_p5, (int)o4_race_t, (int)o4_race_l, (int)o4_nocp_k, (int)o4_nocp_s, (int)o4_cpdv, (int)x5cp_skip);
            if (m < (int)sizeof(c5) - 260) m += snprintf(c5 + m, sizeof(c5) - m, " | FX253 HP casovace (kumul., paka %d): OVERRUN e11 %d kopie %d e38 %d cz10 %d | chyba %d %d %d %d | hned %d %d %d %d | posl %x |",
                          (int)hpk_on, (int)hpk_ovr[0], (int)hpk_ovr[1], (int)hpk_ovr[2], (int)hpk_ovr[3], (int)hpk_err[0], (int)hpk_err[1], (int)hpk_err[2], (int)hpk_err[3],
                          (int)hpk_now[0], (int)hpk_now[1], (int)hpk_now[2], (int)hpk_now[3], (unsigned)hpk_last);
            if (m < (int)sizeof(c5) - 260) m += snprintf(c5 + m, sizeof(c5) - m, " FX254 priorita kopie %x (sezeni %d, restartu %d) | kumul. %x: kopii %d >5 ms %d max %d zavod %d bez %d | %x: kopii %d >5 ms %d max %d zavod %d bez %d |",
                          (unsigned)kp_cur, (int)kp_nses, (int)kp_rst, (unsigned)kp_lo, (int)kp_n[0], (int)kp_w5[0], (int)kp_wmax[0], (int)kp_rt[0], (int)kp_nc[0],
                          (unsigned)kp_hi, (int)kp_n[1], (int)kp_w5[1], (int)kp_wmax[1], (int)kp_rt[1], (int)kp_nc[1]);
            for (int i = 0; i < 6 && m < (int)sizeof(c5) - 64; i++) if (cpx_w[i].t) m += snprintf(c5 + m, sizeof(c5) - m, " [%d %d/%d/%d/%d %d %d]", (int)cpx_w[i].t, (int)cpx_w[i].wake, (int)cpx_w[i].lock, (int)cpx_w[i].edma, (int)cpx_w[i].post, (int)cpx_w[i].kaw, (int)cpx_w[i].fl);
            if (m > (int)sizeof(c5) - 2) m = (int)sizeof(c5) - 2;
            c5[m++] = '\n'; c5[m] = 0;
            a1a_put(c5); }
        if (cps_n) {   /* CPS1 */
            static char c7[300];
            snprintf(c7, sizeof(c7), "t=%d CPS1 kopie R za prehravani: kopii %d (dekoder bezel pri startu %d) | >5 ms %d (z toho dekoder pri startu %d) | posl: %d us dekoder %x | 19 stav %x prenos %d B | 11 stav %x prenos %d B | 21 %x 2B %x\n",
                     (int)get_ms_clock(), (int)cps_n, (int)cps_d0n, (int)cps_slow, (int)cps_slowd0, (int)cps_s[0], (unsigned)cps_s[1], (unsigned)cps_s[2], (int)cps_s[3], (unsigned)cps_s[4], (int)cps_s[5], (unsigned)cps_s[6], (unsigned)cps_s[7]);
            a1a_put(c7);
            if (cps_cn_ok) {   /* CPS2: snimek spojeni pri 1. blokaci (3 radky, kazdy jeden snprintf) */
                int m = snprintf(c7, sizeof(c7), "CPS2 beh kanalu 00-0F %x 10-1F %x 20-2F %x | PACK32 08090 %x 08094 %x 08264 %x 08268 %x 08100 %x 08114 %x 08398 %x 082D4 %x\n",
                                 (unsigned)cps_run[0], (unsigned)cps_run[1], (unsigned)cps_run[2], (unsigned)cps_pk[0], (unsigned)cps_pk[1], (unsigned)cps_pk[2], (unsigned)cps_pk[3], (unsigned)cps_pk[4], (unsigned)cps_pk[5], (unsigned)cps_pk[6], (unsigned)cps_pk[7]);
                a1a_put(c7); (void)m;
                static char c8[1100]; int k = snprintf(c8, sizeof(c8), "CPS2 stin C0F05000+:");
                for (int i = 0; i < 88 && k < (int)sizeof(c8) - 12; i++) k += snprintf(c8 + k, sizeof(c8) - k, " %x", (unsigned)cps_cn[i]);
                if (k > (int)sizeof(c8) - 2) k = (int)sizeof(c8) - 2;
                c8[k++] = '\n'; c8[k] = 0; a1a_put(c8);
            } }
        {   static char c6[2700];   /* FX256 recon retezu e11 + ISR HPTimer DryOS (za sezeni); FX258: + sev L/R a predcasny kick kopie R */
            int m = snprintf(c6, sizeof(c6), "t=%d FX256 HPTimer: ISR zahozeno za sezeni %d (celkem %d) bity %x maska %x | e11 tiche konce %d stare tiky %d (posl. %d us) tiku/snimek max %d | zavod pravy v menu %d",
                     (int)get_ms_clock(), (int)(HPT_DISC - hpt_d0), (int)HPT_DISC, (unsigned)HPT_BITS, (unsigned)HPT_MASK, (int)e11_xs, (int)e11_old, (int)e11_oldage, (int)e11_tkmax, (int)o4_race_tm);
            m += snprintf(c6 + m, sizeof(c6) - m, " | FX261 JAS (pasivne): klip %d g_reg x1000 %d stin 42748 %x | Y x10 pred %d za %d (n %d) tma pred %d za %d | FX260 ziva faze LCD: n %d adr %x vel %x (max %x) pool %x | DEV ukazatel max ziva %x a1 %x | FX259 zadrzeno (stary ukazatel) %d timeout %d (paka %d) | FX258 sev (mimo/REC): kopii %d/%d predcasne %d/%d kick<3ms %d/%d 3-8ms %d/%d | skok %d/%d posun %d/%d (textura %d/%d) | skoky [t rec kaw pre sev/zaklad posun-3 n]:",
                          (int)jas_klip, (int)jas_g, (unsigned)jas_rb, (int)jy_ps, jy_rk ? (int)(jy_rs / jy_rk) : -1, (int)jy_rk, (int)jy_pt, jy_rk ? (int)(jy_rt / jy_rk) : -1,
                          (int)lgr_n, (unsigned)lgr_a, (unsigned)lgr_sz, (unsigned)lgr_szmax, (unsigned)lgr_pool, (unsigned)lgr_dmax[0], (unsigned)lgr_dmax[1],
                          (int)o4_estale, (int)o4_eto, (int)pk_on, (int)sm_n[0], (int)sm_n[1], (int)sm_pre[0], (int)sm_pre[1], (int)sm_k3[0], (int)sm_k3[1], (int)sm_k8[0], (int)sm_k8[1], (int)sm_jmp[0], (int)sm_jmp[1], (int)sm_sh[0], (int)sm_sh[1], (int)sm_tex[0], (int)sm_tex[1]);
            for (uint32_t j = 0; j < 12u && j < sm_jn && m < (int)sizeof(c6) - 64; j++) { const smj_t *q = &sm_j[(sm_jn - 1u - j) % 12u];
                m += snprintf(c6 + m, sizeof(c6) - m, " [%d %d %d %d %d/%d %d %d]", (int)q->t, (int)q->rec, (int)q->kaw, (int)q->pre, (int)q->seam, (int)q->base, (int)q->sh - 3, (int)q->n); }
            if (m < (int)sizeof(c6) - 200) { m += snprintf(c6 + m, sizeof(c6) - m, " | FX267 Y x10 po 0,5 s pred REC:");
                for (int i = 0; i < 6; i++) m += snprintf(c6 + m, sizeof(c6) - m, " %d", (int)jt_pfz[i]);
                m += snprintf(c6 + m, sizeof(c6) - m, " | za REC:");
                for (int i = 0; i < 16 && m < (int)sizeof(c6) - 12; i++) m += snprintf(c6 + m, sizeof(c6) - m, " %d", jt_rn[i] ? (int)(jt_racc[i] / jt_rn[i]) : -1);
                m += snprintf(c6 + m, sizeof(c6) - m, " | FX268 dolni pulka pred:");
                for (int i = 0; i < 6 && m < (int)sizeof(c6) - 12; i++) m += snprintf(c6 + m, sizeof(c6) - m, " %d", (int)jb_pfz[i]);
                m += snprintf(c6 + m, sizeof(c6) - m, " za:");
                for (int i = 0; i < 16 && m < (int)sizeof(c6) - 12; i++) m += snprintf(c6 + m, sizeof(c6) - m, " %d", jt_rn[i] ? (int)(jb_racc[i] / jt_rn[i]) : -1);
                m += snprintf(c6 + m, sizeof(c6) - m, " | REC rezim pred RECORDING %d ms", (jrm_t && jrec_t) ? (int)(jrec_t - jrm_t) : -9999); }
            if (m < (int)sizeof(c6) - 260) { m += snprintf(c6 + m, sizeof(c6) - m, " | FX269 vlasek paka %d zacerneno %d (radek %d) vynech %d | FX270 REC bez nahledu %d (paka %d) | FX268 EDMAC v DEV (sken %d) [ch st adr +C +10 +14 +18]:", (int)vl_on, (int)vl_n, (int)vl_r, (int)vl_skip, (int)r0_np_n, (int)r0_np, (int)ecs_done);
                for (uint32_t j = 0; j < ecs_n && j < 4u && m < (int)sizeof(c6) - 64; j++) m += snprintf(c6 + m, sizeof(c6) - m, " [%x %x %x %x %x %x %x]", (unsigned)ecs_r[j][0], (unsigned)ecs_r[j][1], (unsigned)ecs_r[j][2], (unsigned)ecs_r[j][3], (unsigned)ecs_r[j][4], (unsigned)ecs_r[j][5], (unsigned)ecs_r[j][6]); }
            if (m < (int)sizeof(c6) - 300) { m += snprintf(c6 + m, sizeof(c6) - m, " | FX266 VRAM spodni hrana out %d bot %d (n %d) [b0 L r-6..r+1 Y.U.V | b0 R]:", (int)vr_out, (int)vr_bot, (int)vr_n);
                for (int b = 0; b < 2; b++) for (int i = 0; i < 8 && m < (int)sizeof(c6) - 20; i++) m += snprintf(c6 + m, sizeof(c6) - m, " %x.%x.%x", (unsigned)vr_y[b][i], (unsigned)vr_u[b][i], (unsigned)vr_v[b][i]); }
            if (m > (int)sizeof(c6) - 2) m = (int)sizeof(c6) - 2;
            c6[m++] = '\n'; c6[m] = 0;
            a1a_put(c6); lgr_n = 0; lgr_szmax = 0; lgr_dmax[0] = 0; lgr_dmax[1] = 0; } }   /* FX260: ziva faze se sbira mezi sezenimi ⇒ nulovat az po vypisu */
    if (ph0_on) {   static char c4[400];   /* FX185 PH0: zmenene bloky (256 KB) oblasti FIRE poolu A 0x4B600000 / B 0x50700000 podle kategorie (maska b0..31, b32..61; pocet porovnani) */
        snprintf(c4, sizeof(c4), "t=%d FX185 PH0 A: O4 %x %x a1 %x %x zive %x %x jinak %x %x | B: O4 %x %x a1 %x %x zive %x %x jinak %x %x | porovnani O4 %d a1 %d zive %d jinak %d\n",
                 (int)get_ms_clock(), (unsigned)ph0_m[0][0][0], (unsigned)ph0_m[0][0][1], (unsigned)ph0_m[0][1][0], (unsigned)ph0_m[0][1][1], (unsigned)ph0_m[0][2][0], (unsigned)ph0_m[0][2][1],
                 (unsigned)ph0_m[0][3][0], (unsigned)ph0_m[0][3][1], (unsigned)ph0_m[1][0][0], (unsigned)ph0_m[1][0][1], (unsigned)ph0_m[1][1][0], (unsigned)ph0_m[1][1][1], (unsigned)ph0_m[1][2][0],
                 (unsigned)ph0_m[1][2][1], (unsigned)ph0_m[1][3][0], (unsigned)ph0_m[1][3][1], (int)ph0_nc[0], (int)ph0_nc[1], (int)ph0_nc[2], (int)ph0_nc[3]);
        a1a_put(c4); }
}
static struct { uint32_t v, c, x5, r08, r14, r04, r3c, n0, t0, n2, t2; } p25r;
static void __attribute__((noinline)) p25_rec(int ph)   /* rs1_cap (rl_task): REC start (0) / konec (2) — pocet a cas posledniho STOP listu (1x3 x1 sw_n / hd_tstop, 1x1 x5 r0_n / r0_tstop) */
{
    if (ph == 0) {
        memset(&p25r, 0, sizeof(p25r)); p25r.v = 1u; p25r.c = &crop_p25 ? (uint32_t)crop_p25 : 0u; p25r.x5 = (&crop_preset_index && crop_preset_index == 3 && lv_dispsize == 5) ? 1u : 0u;
        p25r.r08 = (uint32_t)shamem_read(0xC0F06008u); p25r.r14 = (uint32_t)shamem_read(0xC0F06014u); p25r.r04 = (uint32_t)shamem_read(0xC0F06804u); p25r.r3c = (uint32_t)shamem_read(0xC0F0713Cu);
        p25r.n0 = p25r.x5 ? r0_n : sw_n; p25r.t0 = p25r.x5 ? r0_tstop : hd_tstop;
    } else if (ph == 2 && p25r.v == 1u) {
        p25r.v = 2u; p25r.n2 = p25r.x5 ? r0_n : sw_n; p25r.t2 = p25r.x5 ? r0_tstop : hd_tstop;
    }
}
static int __attribute__((noinline)) p25_rec_text(char *b, int n)
{
    if (!p25r.v) return snprintf(b, n, "P25 klip: nezachycen\n");
    p25p_t p; p25_pred((int)p25r.c, (int)p25r.x5, &p);
    const int A = (int)(p25r.r08 & 0xFFFFu) + 1, B = (int)(p25r.r14 & 0xFFFFu) + 1, fp = p25_fps1k((uint32_t)p.a, (uint32_t)p.b);
    const uint32_t dn = (p25r.v == 2u && p25r.t0) ? p25r.n2 - p25r.n0 : 0u, dt = (p25r.v == 2u && p25r.t0) ? p25r.t2 - p25r.t0 : 0u;
    const int fm = p25_fpsm(dn, dt), d = fm && fp ? fm - fp : 0;
    return snprintf(b, n, "P25 klip: kod %d (%s) | casovace pri startu REC A %d B %d (pred %d %d) 6804 %x 713C %x => fps x1000 %d | STOPu %d za %d us => zmereno fps x1000 %d (predikce %d, rozdil %d) => %s\n",
                    (int)p25r.c, p25r.x5 ? "1x1" : "1x3", A, B, p.a, p.b, (unsigned)p25r.r04, (unsigned)p25r.r3c, p25_fps1k((uint32_t)A, (uint32_t)B), (int)dn, (int)dt, fm, fp, d,
                    !fm ? "nemereno" : (d >= -25 && d <= 25) ? "OK" : "LISI");
}
/* RS1 (FX349, pasivne): stav REC rezimu z rl_task na hrane REC (nezavisle na mlv_lite CBR / R0) ⇒ do LVR. FX349 [M] klip 8: odhalil falesnou pojistku R0 (FX350). */
static struct { uint32_t v, v1, v2; int32_t dtp, ka1; uint32_t npre, hold, keepm, npcur, wait, nto, es2a, keep, a1st, x5, wt, x5on, o4, kill0;
                uint32_t a1st1, keep1, es2n1, kill1, hold2, kill2, nhto2; } rs1;
static volatile uint32_t r0_nfail = 0;   /* RS1: R0 souhrn se nezapsal (BOOTFIX nejde otevrit) */
static void rs1_cap(int ph, uint32_t now)
{
    p25_rec(ph);   /* P25: STOPy klipu (start / konec REC) */
    if (ph == 0) {
        memset(&rs1, 0, sizeof(rs1)); rs1.v = 1u;
        rs1.dtp = (r0_tprep && (int32_t)(now - r0_tprep) < 10000) ? (int32_t)(now - r0_tprep) : -1; rs1.ka1 = r0_ka1;
        rs1.npre = r0_npre; rs1.hold = r0_hold; rs1.keepm = r0_keepm; rs1.npcur = r0_npcur; rs1.wait = r0_wait; rs1.nto = r0_nto;
        rs1.es2a = es2_act; rs1.keep = r5_keep; rs1.a1st = a1a_st; rs1.x5 = x5_act(); rs1.wt = x5a1_wt; rs1.x5on = x5a1_on; rs1.o4 = o4_cur;
        rs1.kill0 = a1a_nkill;
    } else if (ph == 1 && rs1.v && !rs1.v1) {
        rs1.v1 = 1u; rs1.a1st1 = a1a_st; rs1.keep1 = r5_keep; rs1.es2n1 = es2_n; rs1.kill1 = a1a_nkill;
    } else if (ph == 2 && rs1.v && !rs1.v2) {
        rs1.v2 = 1u; rs1.hold2 = r0_hold; rs1.kill2 = a1a_nkill; rs1.nhto2 = r0_nhto;
    }
}
static int rs1_text(char *b, int n)
{
    if (!rs1.v) return snprintf(b, n, "RS1 stav REC: nezachycen\n");
    return snprintf(b, n, "RS1 stav REC (start): PREPARING pred %d ms, klip %d, hold %d, keep maska %x (100 keep 1 np 2 r5 4 a1 8 sada 10 x5 20 o4 40 x5a1), a1 ON pred %d ms, np %d, cekani %d ms, nedobehl %d | es2 %d r5_keep %d a1 stav %d x5 %d wt %d x5a1 %d o4 %d"
                    " | +1 s: zachyceno %d a1 stav %d r5_keep %d es2 n %d kill %d -> %d | konec REC: zachyceno %d hold %d kill %d pojistka R0 %d | R0 zapis selhal %d\n",
                    (int)rs1.dtp, (int)rs1.npre, (int)rs1.hold, (unsigned)rs1.keepm, (int)rs1.ka1, (int)rs1.npcur, (int)rs1.wait, (int)rs1.nto,
                    (int)rs1.es2a, (int)rs1.keep, (int)rs1.a1st, (int)rs1.x5, (int)rs1.wt, (int)rs1.x5on, (int)rs1.o4,
                    (int)rs1.v1, (int)rs1.a1st1, (int)rs1.keep1, (int)rs1.es2n1, (int)rs1.kill0, (int)rs1.kill1,
                    (int)rs1.v2, (int)rs1.hold2, (int)rs1.kill2, (int)rs1.nhto2, (int)r0_nfail);
}
static void r0_tc_copy(uint32_t *t) { for (int q = 0; q < 16; q++) t[q] = (&mlvl_tc[0] != 0) ? mlvl_tc[q] : 0u; }
static void r0_log(uint32_t now)   /* 1 radek po klipu 1x1 (rl_task, mimo REC a po STOPPED, fio_ok) */
{
    static char b[1024]; uint32_t t[16]; r0_tc_copy(t);   /* FX276: 720 → 900 (+ cerna BMP); FX299: 1024 (+ predano a1c) */
    const uint32_t tn = t[4];
    int n = snprintf(b, sizeof(b), "t=%d R0 REC 1x1 %s: klip %d | x5_act %d preset %d | zaznam %dx%d | a1 pred REC %d cekani %d ms nedobehl %d | STOP x5 %d ch4 bezi %d inv %d radky %d..%d (RAW %d) plny %d / -3..31 %d / -32..255 %d / horsi %d",
                     (int)now, LVFIX_BUILD, (int)r0_npre, (int)(r0_mode & 0xFFFFu), (int)(r0_mode >> 16), &mlvl_rx ? mlvl_rx : -1, &mlvl_ry ? mlvl_ry : -1,
                     (int)r0_was, (int)r0_wait, (int)r0_nto, (int)r0_n, (int)r0_run, (int)r0_inv, r0_rmin == 0xFFFFFFFFu ? -1 : (int)r0_rmin, (int)r0_rmax, (int)raw_info.height,
                     (int)r0_b[0], (int)r0_b[1], (int)r0_b[2], (int)r0_b[3]);
    if (n < (int)sizeof(b) - 80) n += snprintf(b + n, sizeof(b) - n, " | X5W1 skip %d wr %d rec %d", &crop_x5w_skip ? crop_x5w_skip : -1,
                                            &crop_x5w_wr ? crop_x5w_wr : -1, &crop_x5w_recn ? crop_x5w_recn : -1);   /* FX467 crop_rec paka L3 (weak) */
    if (n > (int)sizeof(b) - 1) n = (int)sizeof(b) - 1;
    n += snprintf(b + n, sizeof(b) - n, " | slurp po STOP n %d %d..%d us pozde %d ch4 bezi %d | T_c klip n %d prum %d min %d max %d nad 41,7 ms %d | prum %d kB | snimku %d buffer_full %d chyb %d | T_c menu n %d posl %d min %d max %d vynech a1 %d | hold to %d | FX276 cerna BMP bez nahledu %d (kresleni %d, znovu %d, paka %d, FX299 predano a1c %d) | R4b1 v2 fiktivni RD: arm %d give %d hpbad %d | komprese cekala n %d prum %d max %d us bez cekani %d termin %d\n",
                  (int)r0_sln, r0_slmin == 0xFFFFFFFFu ? -1 : (int)r0_slmin, (int)r0_slmax, (int)r0_sllate, (int)r0_slb,
                  (int)tn, tn ? (int)(t[5] / tn) : 0, (int)t[6], (int)t[7], (int)t[8], tn ? (int)(t[9] / tn) : 0, (int)t[11], (int)t[12], (int)t[14],
                  (int)t[0], (int)t[1], (int)t[2], (int)t[3], (int)t[10], (int)r0_nhto, (int)r0_npcur, (int)r0_blk_n, (int)r0_blk_re, (int)r0_npblk, (int)r0_hand,
                  (int)r4b_arm, (int)r4b_give, (int)r4b_hpbad, (int)r4b_n, r4b_n ? (int)(r4b_sum / r4b_n) : 0, (int)r4b_max, (int)r4b_nw, (int)r4b_to);
    if (n > (int)sizeof(b) - 1) n = (int)sizeof(b) - 1;
    FILE *f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT"); if (!f) { r0_nfail++; return; }   /* RS1: driv tise ztraceno */
    r0_nlog++; FIO_WriteFile(f, b, (size_t)n); FIO_CloseFile(f);
    {   static char c[640]; uint32_t a[16]; for (int q = 0; q < 16; q++) a[q] = (&mlvl_a38[0] != 0) ? mlvl_a38[q] : 0u;   /* FX232: R5 + R5-0 (1. neshoda VIDF) */
        int m = snprintf(c, sizeof(c), "  R5 O4 za REC: on %d keep pri PREPARING %d | engio za REC %d | TTL bezi pri STOP %d ⇒ snimek bez a1 %d, rollback bez C0F37/08 %d (paka %d) | DSUNPACK stop po RD %d (paka %d) | ch4 cekani pred slurpem n %d prum %d max %d us timeout %d | RD cekal na slurp %d (paka %d) na TTL %d (max STOP+%d us) vynechan TTL %d buffer %d roztrzen %d (bez TTL %d) | REC rezim STOPu %d cekani %d ms (to %d) | T_c odhad %d us termin STOP+%d us | rezervace %d, komprese pustena RD %d / terminem %d | zdroj RD cil slurpu %d bez %d | ch4 bezel pri RD (bez abortu) %d V1 %d | kopie 0x1D/0x21 %d busy %d zamek %d | A3803 neshod %d: slot %d ptr %x size %d st %d fn %d hdr fn %d bs %d fc %d t %d | sous %x %d / %x %d | fs %x %x\n",
                     1, (int)(r5_res ? 1 : 0), (int)r5_eng, (int)r5_ttlstop, (int)r5_lskip, (int)r5_rbskip, 1, (int)r5_xoffn, 1, (int)r5_c4w, r5_c4w ? (int)(r5_c4wsum / r5_c4w) : 0, (int)r5_c4wmax, (int)r5_c4wto, 0, 0, (int)r5_tw, (int)r5_twmax, (int)r5_rdskip, (int)r5_bufskip, (int)r5_tear, (int)r5_tear_st, (int)r5_rmstops, (int)r0_wait, (int)r5_twait, (int)r5_tc, (int)r5_dl, (int)r5_res, (int)r5_rdgive, (int)r5_dlgive, (int)r5_srcn, (int)r5_srcno,
                     (int)r5_ch4, (int)r5_v1, (int)r5cp_n, (int)r5cp_busy, (int)r5cp_lkfail,
                     (int)a[0], (int)a[1], (unsigned)a[2], (int)a[3], (int)a[4], (int)a[5], (int)a[6], (int)a[7], (int)a[8], (int)a[9], (unsigned)a[10], (int)a[11], (unsigned)a[12], (int)a[13], (unsigned)a[14], (unsigned)a[15]);
        if (m > (int)sizeof(c) - 1) m = (int)sizeof(c) - 1;
        f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT"); if (f) { FIO_WriteFile(f, c, (size_t)m); FIO_CloseFile(f); } }
    {   static char g[360];   /* FX320 */
        int m = snprintf(g, sizeof(g), "  FX320 HEAD1 7050 %x (crop akt %d) | TTL pri STOP %d po 64 sn. %d %d %d %d | termin pri RD: odklad max %d ms, pusteno koncem RD %d / STOPem %d, vynuceno %d | TTL start − konec RD n %d prum %d0 max %d0 us, > 1 ms %d\n",
                         (unsigned)shamem_read(0xC0F07050u), &crop_h1_cur ? crop_h1_cur : -1, (int)r5_ttlstop, (int)r5_ttlq[0], (int)r5_ttlq[1], (int)r5_ttlq[2], (int)r5_ttlq[3],
                         (int)r5_dlremax, (int)r5_dlrd, (int)r5_dlstop, (int)r5_dlforce, (int)r5_gn, r5_gn ? (int)(r5_gs / r5_gn) : 0, (int)r5_gmax, (int)r5_g1);
        if (m > (int)sizeof(g) - 1) m = (int)sizeof(g) - 1;
        f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT"); if (f) { FIO_WriteFile(f, g, (size_t)m); FIO_CloseFile(f); } }
    {   static char p[420];   /* FX321 */
        uint32_t q[6], l[4]; for (int k = 0; k < 6; k++) q[k] = (&mlvl_cpb[0] != 0) ? mlvl_cpb[k] : 0u; for (int k = 0; k < 4; k++) l[k] = (&mlvl_lag[0] != 0) ? mlvl_lag[k] : 0u;
        int m = snprintf(p, sizeof(p), "  FX321 klip ES2 %d (zvyseni %d prio %x): dotazu %d, zvyseno %d vraceno %d chyb %d (ret %d) run_prio %x -> %x | TTL pri STOP: HW hotovo %d (max %d us pred STOP) / HW bezi %d, z toho do latche hotovo %d / bezi %d | konec SW − HW n %d prum %d max %d us, > 1 ms %d\n",
                         (int)(es2_act ? es2_clip : 0u), (int)es2_act, R5_CPRIO, (int)r5_cpbn, (int)q[0], (int)q[1], (int)q[2], (int)q[3], (unsigned)q[4], (unsigned)q[5],
                         (int)r5_hws, (int)r5_hwsmax, (int)r5_hwr, (int)r5_hwl, (int)r5_hwlr, (int)l[0], l[0] ? (int)(l[1] / l[0]) : 0, (int)l[2], (int)l[3]);   /* 19 konverzi = 19 argumentu */
        if (m > (int)sizeof(p) - 1) m = (int)sizeof(p) - 1;
        f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT"); if (f) { FIO_WriteFile(f, p, (size_t)m); FIO_CloseFile(f); } }
    {   static char tmb[900];   /* FX446 TTLM */
        int m = snprintf(tmb, sizeof(tmb), "  FX446 TTLM 1x3: snimku %d | dalsi STOP behem TTL: ne %d (chyb %d), ano %d (chyb %d) | STOP listu s bezicim TTL %d\n"
                         "  FX446 hist start TTL-STOP po 2 ms: %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d\n"
                         "  FX446 hist delka TTL po 2 ms: %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d\n",
                         (int)tm_all, (int)(tm_tab[0][0] + tm_tab[0][1]), (int)tm_tab[0][1], (int)(tm_tab[1][0] + tm_tab[1][1]), (int)tm_tab[1][1], (int)tm_run,
                         (int)tm_hs[0], (int)tm_hs[1], (int)tm_hs[2], (int)tm_hs[3], (int)tm_hs[4], (int)tm_hs[5], (int)tm_hs[6], (int)tm_hs[7], (int)tm_hs[8], (int)tm_hs[9], (int)tm_hs[10], (int)tm_hs[11], (int)tm_hs[12], (int)tm_hs[13], (int)tm_hs[14], (int)tm_hs[15], (int)tm_hs[16], (int)tm_hs[17], (int)tm_hs[18], (int)tm_hs[19], (int)tm_hs[20], (int)tm_hs[21], (int)tm_hs[22], (int)tm_hs[23],
                         (int)tm_hd[0], (int)tm_hd[1], (int)tm_hd[2], (int)tm_hd[3], (int)tm_hd[4], (int)tm_hd[5], (int)tm_hd[6], (int)tm_hd[7], (int)tm_hd[8], (int)tm_hd[9], (int)tm_hd[10], (int)tm_hd[11], (int)tm_hd[12], (int)tm_hd[13], (int)tm_hd[14], (int)tm_hd[15], (int)tm_hd[16], (int)tm_hd[17], (int)tm_hd[18], (int)tm_hd[19], (int)tm_hd[20], (int)tm_hd[21], (int)tm_hd[22], (int)tm_hd[23]);   /* 6 + 24 + 24 = 54 konverzi = 54 argumentu */
        if (m > (int)sizeof(tmb) - 1) m = (int)sizeof(tmb) - 1;
        f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT"); if (f) { FIO_WriteFile(f, tmb, (size_t)m); FIO_CloseFile(f); } }
    for (uint32_t i = 0; i < tm_evn && i < 8u; i++) {   /* FX446: prvnich 8 chyb komprese v 1x3 */
        static char tme[140];
        int m = snprintf(tme, sizeof(tme), "  FX446 chyba #%d: start %d us po STOP, delka %d us, dalsi STOP behem TTL %d (pocet %d), sz %d, snimek %d\n", (int)i, (int)tm_ev[i][0], (int)tm_ev[i][1], (int)tm_ev[i][2], (int)tm_ev[i][4], (int)tm_ev[i][3], (int)tm_ev[i][5]);   /* 7 konverzi = 7 argumentu */
        if (m > (int)sizeof(tme) - 1) m = (int)sizeof(tme) - 1;
        f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT"); if (f) { FIO_WriteFile(f, tme, (size_t)m); FIO_CloseFile(f); } }
    {   static char h2[1100];   /* FX322; FX325 */
        int m = snprintf(h2, sizeof(h2), "  FX322 HW brana (klip ES2 %d, zapnuto %d): propusteno %d (stop vstupu komprese %d) | RD v propustenem: dobehl %d, > 6 ms %d, bezi ve STOP %d | TTL_Stop behem RD %d / po RD %d | RD po terminu %d, zaseknuty zrusen %d, vzorky:",
                         (int)(es2_act ? es2_clip : 0u), (int)r5_hwgon, (int)r5_hwgn, (int)r5_hwgw, (int)r5_hwgrd, (int)r5_hwgbad, (int)r5_hwghang, (int)r5_hwgsr, (int)r5_hwgsa, (int)r5h_n, (int)r5_rdstkn);   /* 11 konverzi = 11 argumentu */
        for (uint32_t k = 0; k < r5h_k && k < R5H_N && m < (int)sizeof(h2) - 1; k++)
            m += snprintf(h2 + m, sizeof(h2) - m, " [sn %d rd %d us la %d st %d 3C %d zdroj %x posun termin %d konec %d bezi %d zrusen %d ch13 %d ch14 %d ch4 %d zapis %d cil %x]", (int)r5h[k][11], (int)r5h[k][0], (int)r5h[k][1], (int)r5h[k][2], (int)r5h[k][3], (unsigned)r5h[k][10], (int)r5h[k][4], (int)r5h[k][5], (int)r5h[k][6], (int)r5h[k][7], (int)r5h[k][8], (int)r5h[k][9], (int)r5h[k][12], (int)r5h[k][13], (unsigned)r5h[k][14]);   /* 15 konverzi = 15 argumentu */
        if (m < (int)sizeof(h2) - 1) m += snprintf(h2 + m, sizeof(h2) - m, " | zdroje RD %x %d, %x %d, %x %d, %x %d, jine %d", (unsigned)r5s_a[0], (int)r5s_c[0], (unsigned)r5s_a[1], (int)r5s_c[1], (unsigned)r5s_a[2], (int)r5s_c[2], (unsigned)r5s_a[3], (int)r5s_c[3], (int)r5s_x);   /* 9 konverzi = 9 argumentu */
        if (m < (int)sizeof(h2) - 1) m += snprintf(h2 + m, sizeof(h2) - m, "\n");
        if (m > (int)sizeof(h2) - 1) m = (int)sizeof(h2) - 1;
        f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT"); if (f) { FIO_WriteFile(f, h2, (size_t)m); FIO_CloseFile(f); } }
    if (es2_act) {   static char h3[300];   /* FX326 */
        int m = snprintf(h3, sizeof(h3), "  FX326 neuplne %d, z toho RD predchoziho intervalu >= 4,8 ms po ISR %d | RD >= 4,8 ms celkem %d (max %d us):", (int)es2_pc_n, (int)es2_pc_late, (int)g1_rd48, (int)g1_rdmax);   /* 4 konverze = 4 argumenty */
        for (uint32_t k = 0; k < es2_pc_n && k < 4u && m < (int)sizeof(h3) - 1; k++)
            m += snprintf(h3 + m, sizeof(h3) - m, " [sn %d hw %d st %d brana %d fl %x]", (int)es2_pc[k][0], (int)es2_pc[k][1], (int)es2_pc[k][2], (int)es2_pc[k][3], (unsigned)es2_pc[k][4]);   /* 5 konverzi = 5 argumentu */
        if (m < (int)sizeof(h3) - 1) m += snprintf(h3 + m, sizeof(h3) - m, "\n");
        if (m > (int)sizeof(h3) - 1) m = (int)sizeof(h3) - 1;
        f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT"); if (f) { FIO_WriteFile(f, h3, (size_t)m); FIO_CloseFile(f); } }
    {   static char e[380];   /* FX246 ES; FX272 abort ch4 */
        int m = snprintf(e, sizeof(e), "  ES early slurp: paka %d brana %d ret %d site %x | zbrojeno ve STOP %d (%d..%d us po STOP), ch4 jeste bezel %d | slurp ML preskocen %d, z toho proud uz tekl %d | ztraceno %d, jiny cil %d (abort %d) | termin min %d us | FX272 ch4 abort po cekani %d nezabral %d (paka %d) | CB1 ch4 ve STOP bezel %d, abort %d nezabral %d dotekl %d\n",
                     1, (int)es_ok, es_ret, (unsigned)es_site, (int)es_arm, (int)es_tmin, (int)es_tmax, (int)es_busy, (int)es_skip, (int)es_flow, (int)es_lost, (int)es_mis, (int)es_mab, (int)R5_DLMIN, (int)r5_c4abn, (int)r5_c4abf, 1, (int)cb1_n, (int)cb1_ab, (int)cb1_f, (int)cb1_mv);
        if (m > (int)sizeof(e) - 1) m = (int)sizeof(e) - 1;
        f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT"); if (f) { FIO_WriteFile(f, e, (size_t)m); FIO_CloseFile(f); } }
    if (&mlvl_wr[0] != 0) {   static char w4[520];   /* FX310: 300 nestacilo (FX309 usekly konec radku) */   /* FX304: zapis na karty za klip (mlv_lite vlakno 0 CF, 1 SD) — rychlost ve FIO_WriteFile a cas mimo zapis */
        uint32_t q[8]; for (int k = 0; k < 8; k++) q[k] = mlvl_wr[k];
        int m = snprintf(w4, sizeof(w4), "  FX304 zapis CF %d kB %d ms (MB/s x10 %d) mimo %d ms n %d | SD %d kB %d ms (MB/s x10 %d) mimo %d ms n %d | x5_act %d | FX308 prisunuto CAPTURING %d (paka %d) | FX309 keep maska %x (100 keep 1 np 2 r5 4 a1 8 sada 10 x5 20 o4 40 x5a1) a1 ON pred %d ms | R0 ztracen %d (maska %x) | TTL odlozen za RD %d vynucen %d\n",
                         (int)q[0], (int)q[1], q[1] ? (int)((q[0] >> 10) * 10000u / q[1]) : 0, (int)q[2], (int)q[3], (int)q[4], (int)q[5], q[5] ? (int)((q[4] >> 10) * 10000u / q[5]) : 0, (int)q[6], (int)q[7], (int)x5_act(),
                         &mlvl_linkcap_n ? (int)mlvl_linkcap_n : -1, &mlvl_linkcap ? (int)mlvl_linkcap : -1, (unsigned)r0_keepm, (int)r0_ka1, (int)r0_lost, (unsigned)r0_lostm, (int)r5_dldefer, (int)r5_dlforce);
        if (m > (int)sizeof(w4) - 1) m = (int)sizeof(w4) - 1;
        f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT"); if (f) { FIO_WriteFile(f, w4, (size_t)m); FIO_CloseFile(f); } }
    if (&mlvl_sdw[0] != 0) {   static char w5[200];   /* SDW1 (FX541 klip 5: SD 0 kB, bez .M00): ktera cesta mlv_lite vynechala SD — pasivne, kumulativne od zapnuti */
        int m = snprintf(w5, sizeof(w5), "  SDW1 SD zapisovac (od zapnuti): startu se spanning %d | nevytvoren %d (kod %x) | SD soubor nevytvoren %d | hlavicka nezapsana %d | SDR1 Require SD card %d, REC zastaven %d\n",
                         (int)mlvl_sdw[0], (int)mlvl_sdw[1], (unsigned)mlvl_sdw[2], (int)mlvl_sdw[3], (int)mlvl_sdw[4], &sd_require_cfg ? sd_require_cfg() : -1, (int)mlvl_sdw[5]);
        if (m > (int)sizeof(w5) - 1) m = (int)sizeof(w5) - 1;
        f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT"); if (f) { FIO_WriteFile(f, w5, (size_t)m); FIO_CloseFile(f); } }
    if (&mlvl_wg[0] != 0) for (int t = 0; t < 2; t++) {   static char w7[300];   /* FX307: zapisy podle poctu snimku ve skupine (n / kB / ms) + duvod konce skupiny */
        uint32_t g[16]; for (int k = 0; k < 16; k++) g[k] = mlvl_wg[16 * t + k];
        int m = snprintf(w7, sizeof(w7), "  FX307 skupiny %s: 1 sn n %d %d kB %d ms | 2 sn n %d %d kB %d ms | 3 sn n %d %d kB %d ms | 4+ sn n %d %d kB %d ms | konec: nepripraven %d nesouvisly %d fronta %d | zkraceno pred pretecenim %d\n",
                         t ? "SD" : "CF", (int)g[0], (int)g[4], (int)g[8], (int)g[1], (int)g[5], (int)g[9], (int)g[2], (int)g[6], (int)g[10], (int)g[3], (int)g[7], (int)g[11], (int)g[12], (int)g[13], (int)g[14], (int)g[15]);
        if (m > (int)sizeof(w7) - 1) m = (int)sizeof(w7) - 1;
        f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT"); if (f) { FIO_WriteFile(f, w7, (size_t)m); FIO_CloseFile(f); } }
    if (es2_act) {   static char e2[900];   /* FX314P: delsi */   /* FX301 ES2 (zbrojeni ch4 v ISR) + ES2b + interval STOP — jen klip 3.3K 16:9 Full */
        int m = snprintf(e2, sizeof(e2), "  FX301 ES2 zbrojeno v ISR %d (dt %d..%d us vuci STOP, n %d) | pozde %d bez vsync %d ch4 bezel %d bez cile %d | CBR registrace %d | ES2b abort %d nezabral %d dotekalo %d | interval STOP-41708 n %d %d..%d us mimo 300 us %d | FX304 RD pozde vynechan %d (prah %d us) | FX314P ctx %x (+10 %x +30 %x +40 %x) +3C po VD → bez AW7 %d / ale AW7 %d, bez +3C → bez AW7 %d / ok %d, neovereno %d | FX306 klip ES2 %d | neuplny bez nahledu %d | r. 9/10/levyOB cely %d %d %d | neuplne [c4 r9 r10 OB]: %d %d %d %d | %d %d %d %d | %d %d %d %d | %d %d %d %d (n %d)\n",
                         (int)es2_n, (int)es2_dtmin, (int)es2_dtmax, (int)es2_dtn, (int)es2_late, (int)es2_nov, (int)es2_busy, (int)es2_nd0, (int)es2_reg, (int)es2_ab_n, (int)es2_ab_f, (int)es2_ab_mv,
                         (int)es2_ivn, (int)es2_ivmin, (int)es2_ivmax, (int)es2_ivbad, (int)r5_rdlate_n, (int)R5_RDLATE,
                         (unsigned)EVF_CTX, evf_ctx ? (unsigned)MEM(EVF_CTX + 0x10u) : 0u, evf_ctx ? (unsigned)MEM(EVF_CTX + 0x30u) : 0u, evf_ctx ? (unsigned)MEM(EVF_CTX + 0x40u) : 0u, (int)aw_ag, (int)aw_d1, (int)aw_d0, (int)aw_ok, (int)aw_nv,
                         (int)es2_clip, (int)es2_skrd_n, (int)es2_ref[1], (int)es2_ref[2], (int)es2_ref[3],
                         (int)es2_pk[0][0], (int)es2_pk[0][1], (int)es2_pk[0][2], (int)es2_pk[0][3], (int)es2_pk[1][0], (int)es2_pk[1][1], (int)es2_pk[1][2], (int)es2_pk[1][3],
                         (int)es2_pk[2][0], (int)es2_pk[2][1], (int)es2_pk[2][2], (int)es2_pk[2][3], (int)es2_pk[3][0], (int)es2_pk[3][1], (int)es2_pk[3][2], (int)es2_pk[3][3], (int)es2_pk_n);
        if (m > (int)sizeof(e2) - 1) m = (int)sizeof(e2) - 1;
        f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT"); if (f) { FIO_WriteFile(f, e2, (size_t)m); FIO_CloseFile(f); }
        {   static char e3[512]; const uint32_t nn = awt_n ? awt_n : 1u;   /* FX316: aw7_dl + vzorkovane casy okna ISR→START (us; prumer z awt_n vzorku, max); FX317 420 → 512 (radek FX317 ~400) */
            m = snprintf(e3, sizeof(e3), "  FX316 aw7_dl aktivni %d (prah %d0 us) ctx %x (tabulka %x, shod %d) +30 %x +40 %x | vynulovano %d ponechano %d neovereno %d | casy n %d: engio okno prum %d max %d (volani %d) e2_hookA prum %d max %d e2_hook prum %d max %d rollback prum %d max %d v1 prum %d max %d a1p prum %d max %d\n",
                         (int)aw7_act, (int)AW7_HMIN, (unsigned)evf_ctx, (unsigned)EVF_CBRT, (int)evf_ctx_m, evf_ctx ? (unsigned)MEM(EVF_CTX + 0x30u) : 0u, evf_ctx ? (unsigned)MEM(EVF_CTX + 0x40u) : 0u,
                         (int)aw7_clr, (int)aw7_keep, (int)aw7_nv, (int)awt_n, (int)(awt_eng / nn), (int)awt_engmax, (int)awt_engn, (int)(awt_hA / nn), (int)awt_hAmax, (int)(awt_h / nn), (int)awt_hmax,
                         (int)(awt_rb / nn), (int)awt_rbmax, (int)(awt_v1 / nn), (int)awt_v1max, (int)(awt_a1p / nn), (int)awt_a1pmax);
            if (m > (int)sizeof(e3) - 1) m = (int)sizeof(e3) - 1;
            f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT"); if (f) { FIO_WriteFile(f, e3, (size_t)m); FIO_CloseFile(f); }
            m = snprintf(e3, sizeof(e3), "  FX317 bez otisku %d, bez v1_stop %d | H (ISR ch4 -> START hak) n %d >3,5 ms %d >3,7 ms %d >4,0 ms %d max %d us | RD po ISR n %d >4,5 ms %d >4,8 ms %d max %d us | VD (+3C) pred START hakem %d, pred RD %d; RD >4,5 ms s VD pred START %d bez %d | STOP hak R0..R4b prum %d max %d us\n",
                         (int)g1_hashn, (int)g1_v1n,
                         (int)g1_hn, (int)g1_h35, (int)g1_h37, (int)g1_h40, (int)g1_hmax, (int)g1_rdn, (int)g1_rd45, (int)g1_rd48, (int)g1_rdmax,
                         (int)g1_vdst, (int)g1_vdrd, (int)g1_lvd, (int)g1_lnvd, (int)(awt_r0 / nn), (int)awt_r0max);   /* FX317: 17 konverzi = 17 argumentu */
            if (m > (int)sizeof(e3) - 1) m = (int)sizeof(e3) - 1;
            f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT"); if (f) { FIO_WriteFile(f, e3, (size_t)m); FIO_CloseFile(f); } } }
    for (uint32_t k = 0; k < r5w_n && k < R5W_N; k++) {   /* FX238 hlidac TTL */
        static char g[400]; const volatile uint32_t *w = r5w[k];
        const int m = snprintf(g, sizeof(g), "  R5W #%d TTL %d bezi %d us | RD19 st %d cteno %d dl %x | WR11 st %d zapsano %d dl %x | +3 ms: cteno %d zapsano %d st %x | stavy %x (1 RD2A 2 ch4 4 1D 8 21 16 ch13 32 ch14) RD2A %d ch4 %d | 08060 %x 37270 %x\n",
                           (int)k, (int)w[12], (int)w[0], (int)w[1], (int)w[2], (unsigned)w[3], (int)w[4], (int)w[5], (unsigned)w[6], (int)w[13], (int)w[14], (unsigned)w[15], (unsigned)w[7], (int)w[8], (int)w[9], (unsigned)w[10], (unsigned)w[11]);
        f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT"); if (f) { FIO_WriteFile(f, g, (size_t)(m > (int)sizeof(g) - 1 ? (int)sizeof(g) - 1 : m)); FIO_CloseFile(f); }
    }
    if (r5_trn) {   /* FX234: osa REC — 4 snimky na radek; casy v 0,1 ms po STOP (sl slurp, rd start..konec RD, tt TTL start..konec), c4 radky ch4 pri STOP, fl viz r5t_t */
        static char d[700]; const uint32_t nn = r5_trn < R5_TRN ? r5_trn : R5_TRN;   /* FX312: delsi zaznam; FX314P jeste delsi */
        for (uint32_t j0 = 0; j0 < nn; j0 += 4u) {
            int m = snprintf(d, sizeof(d), "  R5T");
            for (uint32_t j = j0; j < j0 + 4u && j < nn; j++) {
                uint32_t fi = j;
                if (j >= 40u && r5_trn > R5_TRN) { const uint32_t base = r5_trn - 8u; for (uint32_t q = 0; q < 8u; q++) if (40u + ((base + q - 40u) & 7u) == j) { fi = base + q; break; } }
                const r5t_t *e = &r5_tr[j];
                m += snprintf(d + m, sizeof(d) - m, " | #%d sl %d w %d c4 %d rd %d..%d tt %d..%d fl %x r %d hw %d e %d n %d a %d k %d st %d la %d ds %d sd %d x %x", (int)fi, e->sl == 0xFFFFu ? -1 : (int)(e->sl / 10u), (int)e->x, (int)e->c4,
                              e->rg == 0xFFFFu ? -1 : (int)(e->rg / 10u), e->re == 0xFFFFu ? -1 : (int)(e->re / 10u), e->ts == 0xFFFFu ? -1 : (int)(e->ts / 10u), e->te == 0xFFFFu ? -1 : (int)(e->te / 10u), (int)e->fl,
                              e->c4r == 0xFFFFu ? -1 : (int)e->c4r, e->hw == 0xFFFFu ? -1 : (int)(e->hw / 10u), e->c4e == 0xFFFFu ? -1 : (int)e->c4e, (int)e->n7, (int)e->a7, e->kc == 0xFFFFu ? -1 : (int)(e->kc / 10u), (int)e->st, (int)e->la, (int)e->ds, (int)e->sd, (unsigned)e->x3);   /* FX303: r = c4r, hw v 0,1 ms; FX309: e = c4 pri konci RD; FX312: n7, a7, kopie LCD */
                if (m > (int)sizeof(d) - 2) { m = (int)sizeof(d) - 2; break; }
            }
            d[m++] = '\n';
            f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT"); if (f) { FIO_WriteFile(f, d, (size_t)m); FIO_CloseFile(f); }
        }
    }
}
static void r0_log_menu(uint32_t now)   /* R0A: T_c v pohotovosti (mlv_lite meri pomer v ML menu kazde 2 s) — 1 radek po zavreni menu */
{
    static char b[240]; uint32_t t[16]; r0_tc_copy(t);
    int n = snprintf(b, sizeof(b), "t=%d R0A T_c menu %s: n %d posl %d us min %d max %d | velikost %d B | zaznam %dx%d | vynech a1 %d | x5_act %d preset %d\n",
                     (int)now, LVFIX_BUILD, (int)t[0], (int)t[1], (int)t[2], (int)t[3], (int)t[13], &mlvl_rx ? mlvl_rx : -1, &mlvl_ry ? mlvl_ry : -1, (int)t[10],
                     (int)x5_act(), &crop_preset_index ? crop_preset_index : -1);
    if (n > (int)sizeof(b) - 1) n = (int)sizeof(b) - 1;
    FILE *f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT"); if (!f) return;
    r0_nlog++; FIO_WriteFile(f, b, (size_t)n); FIO_CloseFile(f);
}
static uint32_t og2_state(void) { return ((og2_nses & 0xFFFFu) << 16) | ((og2_nfail & 0xFFu) << 8) | (og2_st & 0xFFu); }   /* OG3: pro LVR */
static void lvr_init(void)   /* UK8 C2: kit pri initu lvfix (hooks.init) — buffer LVR jen s kitem */
{
    rl_buf = (char *)fio_malloc(RL_BUF_SZ);   /* PL71 */
}
/* UK8 C2: REC log LVR, R0 / O4 radky — kit (lvdbg) dostava udalosti DIAG_EV; telo = drivejsi kod rl_task / r0_tick / a1a_tick beze zmeny */
static void lvr_ev(int ev, uint32_t now)
{
    static uint32_t t0 = 0, ts = 0;
    const int rec = (ev & LVFIX_EV_F_REC) ? 1 : 0;
    switch (ev & 0xFF) {
    case LVFIX_EV_LVR_START:
        rl_hn = 0; rl_lastrow = 0xFFFFFFFFu; rl_ns = 0;
        fr_n = 0; fr_on = 1;   /* MOD50 */
        cs_snap(cs0); for (int q = 0; q < PSET_N; q++) ps0[q] = pset_subn[q];   /* MOD63/64 */
        /* PL65: sk_fn nastaven uz pri startu modulu (lvfix_init), gating SK_OK() */
        /* MOD60: HP sonda MOD59 vypnuta (rusi casovani) */
        t0 = now; ts = now; rs1_cap(0, now);   /* FX349 RS1 */
        rl_fps1k = fps_get_current_x1000(); rl_hfr = &crop_mood_hfr ? crop_mood_hfr(0) : -1; rl_cpi = &crop_preset_index ? crop_preset_index : -1;   /* HFR1 (rl_task, ne hak) */
        rl_ab = &crop_mood_hfr ? crop_mood_hfr(2) : 0; rl_h34 = &crop_mood_hfr ? crop_mood_hfr(3) : 0;   /* FPS1: casovace bezicího radku Frame rate (RAM crop_rec) */
        { uint32_t *q = crop_rec_sio_stats(); sio_ok = q ? 1u : 0u; if (q) for (int k = 0; k < 12; k++) sio0[k] = q[k]; }   /* PL72 */
        rl_capture(); rl_sample(now);
        break;
    case LVFIX_EV_LVR_RECEND:
        rs1_cap(2, now);   /* FX349 RS1 */
        break;
    case LVFIX_EV_LVR_RUN:
        rl_capture();
        if (rec && now - t0 >= 1000u) rs1_cap(1, now);   /* FX349 RS1: REC + 1 s (jednou) */
        if (now - ts >= 1000u) { ts = now; rl_sample(now); }
        break;
    case LVFIX_EV_LVR_END:
        fr_on = 0; rg_run = 0; msleep(20);   /* MOD59: sonda stop */
        rl_capture(); rl_sample(now);
        { uint32_t *q = crop_rec_sio_stats(); if (q) for (int k = 0; k < 12; k++) sio1[k] = q[k]; }   /* PL72 */
        { rg_t *m = (*lvdbg_lvd->rg); (*lvdbg_lvd->rg) = 0; if (m) free(m); }
        break;
    case LVFIX_EV_LVR_WRITE:
        if (DBG(DBG_RECLOG)) rl_write(t0);
        break;
    case LVFIX_EV_R0LOG:  r0_log(now); break;
    case LVFIX_EV_R0MENU: r0_log_menu(now); break;
    case LVFIX_EV_A1STOP: a1a_log_stop(); break;
    case LVFIX_EV_O4LOG:  o4_log(); break;
    case LVFIX_EV_O4EV:   o4_evlog((uint32_t)ev >> 16); break;
    }
}
static char hf_lb[600];
static void hflat_log(void)
{
    const int n = snprintf(hf_lb, sizeof(hf_lb), "HFLAT4 Hiv H flat %d (0 Off 1 Smooth 2 Flat): seen %d sub %d bad %d chg %d slotu %d | T0 src %x med e/o %d/%d min %d max %d dist %d head %x %x %x %x | T1 src %x med e/o %d/%d min %d max %d dist %d head %x %x %x %x\n",
        &crop_mood_hflat ? crop_mood_hflat() : -1, (int)hf_seen, (int)hf_sub, (int)hf_bad, (int)hf_chg, (int)hf_nsl,
        (unsigned)hf_src[0], (int)hf_med[0][0], (int)hf_med[0][1], (int)hf_min[0], (int)hf_max[0], (int)hf_dist[0], hf_head[0][0], hf_head[0][1], hf_head[0][2], hf_head[0][3],
        (unsigned)hf_src[1], (int)hf_med[1][0], (int)hf_med[1][1], (int)hf_min[1], (int)hf_max[1], (int)hf_dist[1], hf_head[1][0], hf_head[1][1], hf_head[1][2], hf_head[1][3]);
    rl_app(hf_lb, n);
}

/* ═══ UK8: vstup kitu (rucne psany; vse vyse je presunuto z lvfix kitgen.py) ═══════════════════════════════════════════════════
 * lvdbg.c vola pri attach (slot 0): kontrola, ze tabulka stavu lvfix je z tehoz zdroje (hash + pocet), pak tapy presunute diagnostiky. */
int lvdbg_lvfix_attach(const struct lvfix_diag *d, struct lvfix_diag_hooks *h)
{
    if (!d || !d->dst || d->dst_hash != LVFIX_DST_HASH || d->dst_n != LVFIX_DST_N) return -1;
    lvdbg_lvd = d->dst;
    h->ev = lvr_ev; h->stop = lvr_stop; h->win = lvr_win; h->start = lvr_start;
    return 0;
}
void lvdbg_lvfix_init(void) { if (lvdbg_lvd) lvr_init(); }   /* z hooks.init (cam_dump_init lvfix) */
