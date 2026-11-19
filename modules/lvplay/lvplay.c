/*
 * lvplay — PREHRAVAC MLV v kamere pro 5D3.123 (samostatny modul od 05.10.2026, driv lvfix_play.inc v lvfix).
 *
 * Prehrava 1x3 (1920×2340) a nativni 1080p klipy LJ92 z CF (+ .M00 na SD) pres HW cestu lvfix: HW dekoder Canonu
 * dekoduje snimek do slotu RAW, lvfix ho podstrci LV ceste (Shrek ⇒ SSLT ⇒ develop ⇒ LCD) ⇒ Canon develop + desqueeze
 * zdarma. Bez nacteneho lvfix (lvfix_get_api = 0) se prehravac nespusti.
 *
 * Tady: MLV soubory (seznam, index .IDX, cteni CF/SD s opakovanim), planovani dekodu, galerie (.THM/.TH3), OSD, klavesy,
 * menu, prepnuti rezimu LV pro klip jineho typu (crop_rec crop_mood_play), obrazovka „Loading“.
 * HW cesta, geometrie IN-A, HW dekoder a nouzovy uklid jsou v lvfix ⇒ ../lvfix/lvfix_api.h.
 *
 * Log: ML/LOGS/PnnSUM.TXT (1 soubor na sezeni), PLWAIT.TXT (cekani na start). UI anglicky, logy a komentare cesky.
 * ⚠️ ML `snprintf` umi jen %d %x %08x %s — zadne %u ani sirky typu %-8d (pl_pad).
 */

#include <module.h>
#include <dryos.h>
#include <property.h>
#include <propvalues.h>
#include <bmp.h>
#include <mem.h>
#include <menu.h>
#include <config.h>
#include <vram.h>
#include <raw.h>
#include <patch.h>
#include <notify_box.h>
#include <beep.h>
#include <lens.h>
#include <edmac.h>
#include <powersave.h>
#include "../lvfix/lvfix_api.h"
#include "lvplay_tapi.h"

#ifndef LVPLAY_BUILD
#define LVPLAY_BUILD "dev"
#endif

/* ── lvfix: API (weak — bez lvfix 0) a sdileny stav sezeni ── */
extern const struct lvfix_api *lvfix_get_api(int ver) __attribute__((weak));
extern volatile int __attribute__((weak)) lvfix_a1cover;   /* FX296: lvfix kryje zivou fazi 1x1 do startu a1 ⇒ BMP nemazat do pruhledna */
#define A1COVER() (&lvfix_a1cover && lvfix_a1cover)
static const struct lvfix_api *lf = 0;           /* 0 = lvfix chybi / jina verze ⇒ prehravac neaktivni */
static struct lvfix_play_state pl_ps_dummy;      /* do pripojeni k lvfix (cteni stavu v menu/klavesach) */
static struct lvfix_play_state *ps = &pl_ps_dummy;
#define pl_on        (ps->on)
#define pl_quit      (ps->quit)
#define pl_shut      (ps->shut)
#define pl_gui_grab  (ps->gui_grab)
#define xs_on        (ps->ui_lock)
#define ser_show     (ps->show)
#define ser_show_last (ps->show_last)
#define ser_show_new (ps->show_new)
#define ser_shown_n  (ps->shown_n)
static int fire_on(void)    { return lf && lf->fire_on(); }    /* lvfix aktivni (1x3 FIRE) */
static int fire_cfg(void)   { return lf && lf->fire_cfg(); }   /* prepinac „1x3 LV fix“ */
static int fire_tgt13(void) { return lf && lf->tgt13(); }
static int fire_armed(void) { return lf && lf->armed(); }
static void hw_st(uint32_t *arm, uint32_t *st, uint32_t *left, uint32_t *bounce_req)   /* stav HW cesty (diagnostika, cekani) */
{
    if (lf) lf->hw_status(arm, st, left, bounce_req); else *arm = *st = *left = *bounce_req = 0;
}
static int hw_idle(void) { uint32_t a, st, left, br; hw_st(&a, &st, &left, &br); return !br && !st; }   /* HW cesta stoji, zadny reinit LV ve fronte */

/* CL2: pojistka zapisu na kartu jako v lvfix (za REC a 6 s po klavese zaznamu nic) */
static FILE *pl_fcreate(const char *p) { return (!lf || lf->fio_ok()) ? FIO_CreateFile(p) : 0; }
extern volatile int __attribute__((weak)) lvfix_dbgkit;
#define PL_DBGKIT (&lvfix_dbgkit && lvfix_dbgkit)   /* RC1: logy (append) jen s debug kitem; cache soubory (IDX/THM/PLREST) zustavaji */
static FILE *pl_fappend(const char *p) { return (PL_DBGKIT && (!lf || lf->fio_ok())) ? FIO_CreateFileOrAppend(p) : 0; }
/* PB9 (FX77, 10.10.): vsechny zapisy lvplay (vc. PLSHUT/PLWAIT/PLREST/THM/IDX) jdou timto makrem pres branu lvfix fio_ok — od FX77 i po vypinaci 0 */
#define FIO_CreateFile(p)         pl_fcreate(p)
#define FIO_CreateFileOrAppend(p) pl_fappend(p)
/* UK6 (11.11., user: test a diagnostika ne v produktu): sondy obrazu / dekodu / GUI jen s debug kitem.
 * UK9: hlidac obrazu PB2/PB4 (T0/T1/T2) je v lvtest (lvtest_ext.c) — lvplay jen hlasi snimky pripojenemu vzorkovaci (tapi v7 set_probe). */
static const struct lvplay_tprobe *pl_tprobe = 0;   /* 0 = nic se nemeri (prod) */
static int pl_tp(int ev, const struct lvplay_tframe *f) { return pl_tprobe ? pl_tprobe->ev(ev, f) : 0; }
/* U3: mazani (klipy z galerie, PLREST, nahledy, indexy) a mkdir ML/DATA stejnou branou */
static int pl_fremove(const char *p) { return (!lf || lf->fio_ok()) ? FIO_RemoveFile(p) : -1; }
static int pl_fmkdir(const char *p)  { return (!lf || lf->fio_ok()) ? FIO_CreateDirectory(p) : -1; }
#define FIO_RemoveFile(p)         pl_fremove(p)
#define FIO_CreateDirectory(p)    pl_fmkdir(p)

/* ── souhrn sezeni v RAM, prepis celeho souboru (preziti zamrznuti); lvfix sem pise logy HW cesty ──
 * LP2: buffer az pri 1. prehravani (pl_mem_once), pred tim SP nic nedela. */
#define PL_LOG_SZ 49152
static char *pl_log = 0; static int ser_sn = 0;
#define SP(...) do { if (pl_log && ser_sn < PL_LOG_SZ - 2) { ser_sn += snprintf(pl_log + ser_sn, PL_LOG_SZ - ser_sn, __VA_ARGS__); \
                     if (ser_sn > PL_LOG_SZ - 2) ser_sn = PL_LOG_SZ - 2; } } while (0)
static int ser_idx = 0;
static void ser_flush(void)
{
    if (!pl_log || !PL_DBGKIT) return;
    char fn[32]; snprintf(fn, sizeof(fn), "ML/LOGS/P%02dSUM.TXT", ser_idx);
    FILE *f = FIO_CreateFile(fn); if (!f) return;
    FIO_WriteFile(f, pl_log, ser_sn); FIO_CloseFile(f);
}

/* ── rezim LV sezeni: UI cast deskriptoru (HW cast = lf->hw_mode) ──
 * GL5: vse, cim se sezeni prehravace/galerie lisi podle bezici LV, je na JEDNOM miste. UI (galerie, popisky, OSD) pracuje
 * v souradnicich LCD/BMP a ve slotu jen pres lg->… ⇒ novy rezim = novy deskriptor, ne nove vetve v UI. Rezim se resi jen
 * pri prehrani klipu jineho typu (pl_kind_of ⇒ prepnuti, PX1). lg_13 = 1x3 FIRE, lg_nat = nativ 1080p. Mimo sezeni lg_13. */
struct ser_mlv_s;
struct lv_geo {
    int kind; const char *name;
    uint32_t r6804;                                    /* 6804 bezici LV daneho rezimu */
    int (*fits)(struct ser_mlv_s *m);                  /* klip jde prehrat v tomto rezimu (po pl_head) */
    uint32_t (*doff)(void);                            /* cil dekodu ve slotu (bajty) */
    void (*cell)(int c, uint32_t *xa, int *ra, uint32_t *h);   /* dlazdice galerie ⇒ slot: x px (nasobek 8), radek, vyska */
    void (*clear)(uint8_t *slot);                      /* galerie: cely viditelny slot na cerno */
    void (*wipe)(uint8_t *slot);                       /* pred prehranim: co klip nepokryje */
    int (*enter)(void);                                /* start sezeni: nacteni geometrie (1 OK, 0 = zprava uz nastavena) */
    int border;                                        /* tloustka ramecku vyberu (radky slotu) */
    int resample;                                      /* 1 = nahled svisle prevzorkovat na vysku bunky */
    int fire_pools;                                    /* 1 = FIRE pouziva pool A/B bez alokace ⇒ kontrola prekryvu */
    int calib;                                         /* 1 = smi kalibrovat dekoder (pauza LV + porovnani) */
    int thm_on_play;                                   /* 1 = .THM z 1. snimku pri prehravani */
    int gal_any;                                       /* 1 = studeny start galerie s jakymkoli klipem (gal_fit) */
    const char *no_clip;                               /* hlaska: zadny prehratelny klip */
};
static const struct lv_geo lg_13, lg_nat, lg_x5;   /* PLAY1: lg_x5 = 1x1 v a1 */
static const struct lv_geo * volatile lg = &lg_13;
#define pl_nat (lg->kind == LVM_NAT)
static void pl_set_lg(const struct lv_geo *g) { lg = g; if (lf) lf->hw_mode(g->kind); }

/* ── seznam klipu na CF (PL74: dynamicky, kapacita ×2, ~330 B/klip) ── */
typedef struct ser_mlv_s { char path[48]; uint32_t size, ts, span; uint16_t xr, yr; uint32_t vcls, nv, voff[32], vsz[32]; uint8_t mk, inf_ok, inf_bpp, inf_d, inf_mo, inf_h, inf_mi; uint16_t inf_y, inf_rw; uint32_t inf_nfr, inf_fps1k; } ser_mlv_t;   /* 2K32: inf_rw = sirka RAW bufferu zaznamu (RAWI; 0 = neznama) — 1x1 vs 3x3 se stejnymi rozmery */   /* FX288: inf_* = hlavicka (1 nactena, 2 nejde) pro dolni listu galerie */   /* PL74: mk = oznaceni v galerii (jde se seznamem pri razeni) */
#define SER_MLV_N 4096   /* PL74: jen pojistka */
static ser_mlv_t *ser_mlv = 0; static int ser_nmlv = 0, ser_mlv_cap = 0, ser_mlv_total = 0;   /* total = vsech .MLV na karte */
static int ser_mlv_grow(void)   /* PL74: kapacita ×2 (od 64); pri nedostatku pameti 0 ⇒ seznam drzi nejnovejsi (puvodni chovani) */
{
    if (ser_mlv_cap >= SER_MLV_N) return 0;
    int nc = ser_mlv_cap ? ser_mlv_cap * 2 : 64; ser_mlv_t *n = malloc((size_t)nc * sizeof(ser_mlv_t));
    if (!n) return 0;
    if (ser_mlv) memcpy(n, ser_mlv, (size_t)ser_nmlv * sizeof(ser_mlv_t));   /* stary blok NEuvolnit: menu (GUI uloha) muze prave cist ⇒ unik max ~1× seznam, kapacita drzi cele sezeni */
    ser_mlv = n; ser_mlv_cap = nc; return 1;
}
static void ser_mlv_scan(void)
{
    static struct fio_file fd, ff; char dir[32];
    struct fio_dirent *d = FIO_FindFirstEx("A:/DCIM/", &fd);
    ser_mlv_total = 0;
    if (IS_ERROR(d)) { SP("C: A:/DCIM nelze cist\n"); return; }
    int nd = 0;
    do {
        if (!(fd.mode & 0x10) || fd.name[0] == '.' || nd >= 4) continue;
        nd++; snprintf(dir, sizeof(dir), "A:/DCIM/%s/", fd.name);
        struct fio_dirent *e = FIO_FindFirstEx(dir, &ff);
        if (IS_ERROR(e)) continue;
        do {
            int l = strlen(ff.name);
            if (l < 5 || strcmp(ff.name + l - 4, ".MLV")) continue;
            int slot = -1; ser_mlv_total++;
            if (ser_nmlv < ser_mlv_cap || ser_mlv_grow()) slot = ser_nmlv++;
            else { for (int i = 0; i < ser_nmlv; i++) if (ser_mlv[i].ts < ff.timestamp && (slot < 0 || ser_mlv[i].ts < ser_mlv[slot].ts)) slot = i; }
            if (slot < 0) continue;
            snprintf(ser_mlv[slot].path, sizeof(ser_mlv[slot].path), "%s%s", dir, ff.name);
            ser_mlv[slot].size = ff.size; ser_mlv[slot].ts = ff.timestamp; ser_mlv[slot].span = 0; ser_mlv[slot].mk = 0; ser_mlv[slot].xr = ser_mlv[slot].yr = 0; ser_mlv[slot].inf_ok = 0; ser_mlv[slot].inf_rw = 0;
        } while (FIO_FindNextEx(e, &ff) == 0);
        FIO_FindClose(e);
    } while (FIO_FindNextEx(d, &fd) == 0);
    FIO_FindClose(d);
}

/* ── index snimku klipu (VIDF v .MLV A: a .M00 B:, serazeny podle cisla snimku) ── */
#define PV_N 16384   /* PL11: 4096 → 16384 (~11 min pri 24 sn/s) */
static uint32_t *pv_off = 0, *pv_sz = 0, *pv_fr = 0, pv_n = 0; static uint8_t *pv_fi = 0;   /* LP2: PV_N × 13 B az pri 1. prehravani; PVA1 (FX594): 4 samostatne bloky */
/* AU1 (08.10.) ZVUK — index AUDF (mlv_snd: blok = 1/5 s, 48 kHz 16 bit stereo = 38 400 B dat za hlavickou 0x100, cislo audio snimku od 0).
 * au_off[k] = offset dat audio snimku k v souboru au_fi[k] (0 A .MLV, 1 B .M00); AU_NONE = chybi ⇒ ticho. Ulozeno podle cisla snimku
 * (A a B se prekryvaji, spanning) ⇒ zadne trideni. Alokace s pv (pl_mem_once), drzet do vypnuti. */
#define AU_N 4096   /* ~13,6 min pri 5 blocich/s (PV_N ~11 min) */
#define AU_NONE 0xFFFFFFFFu
static uint32_t *au_off = 0, au_n = 0, au_bsz = 0; static uint8_t *au_fi = 0;
static uint32_t au_fmt = 0, au_ch = 0, au_rate = 0, au_bits = 0;   /* WAVI */
static uint32_t au_sc_bad = 0, au_sc_out = 0, au_sc_n = 0, au_sc_fnmin = 0xFFFFFFFFu, au_sc_frmin = 0xFFFFFFFFu;   /* sken: jina velikost, mimo AU_N, pocet, min. cislo */
static uint32_t au_sc_tsa[2], au_sc_tsv[2];   /* sken: timestamp (us, lo/hi) AUDF s min. cislem a VIDF s min. cislem snimku */
static int32_t au_t0_us = 0;   /* zacatek audio stopy (AUDF 0) − 1. snimek videa, us (z timestampu MLV) */
static void au_idx_reset(void) { if (au_off) for (uint32_t i = 0; i < AU_N; i++) au_off[i] = AU_NONE; au_n = 0; au_bsz = 0; au_sc_bad = au_sc_out = au_sc_n = 0; au_sc_fnmin = au_sc_frmin = 0xFFFFFFFFu; au_t0_us = 0; }
#define AU_BMAX 65536u   /* max. dat jednoho AUDF (1 buffer DAC) */
static int au_clip_ok(void) { return au_n && au_bsz && au_bsz <= AU_BMAX && au_fmt == 1u && au_bits == 16u && (au_ch == 1u || au_ch == 2u) && au_rate == 48000u && !(au_bsz % (au_ch * 2u)); }
static void au_wavi(const uint8_t *h) { au_fmt = *(uint16_t *)(h + 16); au_ch = *(uint16_t *)(h + 18); au_rate = *(uint32_t *)(h + 20); au_bits = *(uint16_t *)(h + 30); }
static void pv_sort(void)   /* podle cisla snimku (insertion sort; pl_merge ho vola jen pri neserazenych castech) */
{
    for (uint32_t i = 1; i < pv_n; i++) {
        uint32_t o = pv_off[i], z = pv_sz[i], fr = pv_fr[i]; uint8_t fi = pv_fi[i]; int j = (int)i - 1;
        while (j >= 0 && pv_fr[j] > fr) { pv_off[j + 1] = pv_off[j]; pv_sz[j + 1] = pv_sz[j]; pv_fr[j + 1] = pv_fr[j]; pv_fi[j + 1] = pv_fi[j]; j--; }
        pv_off[j + 1] = o; pv_sz[j + 1] = z; pv_fr[j + 1] = fr; pv_fi[j + 1] = fi;
    }
}

/* ── proud: kruh slotu RAW (cil dekodu = zdroj HW cesty), zdroje, statistika ── */
#define PR_NB 3
static uint8_t *pr_ring[PR_NB]; static ser_mlv_t *pr_m; static uint32_t pr_xoff = 266u;
static volatile int pr_stop = 0, pr_run = 0;
static volatile uint32_t pr_ok = 0, pr_bad = 0, pr_rsum = 0, pr_rmax = 0, pr_dsum = 0, pr_dmax = 0, pr_tsum = 0, pr_tmax = 0, pr_last_err = 0, pr_loops = 0;
static char pr_path[2][64]; static uint8_t *pr_sb[1];
static volatile uint32_t rd_n[2], rd_ms_sum[2], rd_ms_max[2], rd_bad[2], rd_wait = 0, dc_wait = 0;

void PauseLiveView(void); int ResumeLiveView(void);
static void ser_wb_restore(uint32_t om, uint32_t ok)   /* SER24: obnova WB s overenim (SER22 obnova na AWB se neulozila) */
{
    for (int t = 0; t < 3; t++) {
        if (om == 9u) lens_set_kelvin((int)ok);
        else { lens_set_kelvin_value_only((int)ok); int x = (int)om; prop_request_change_wait(PROP_WB_MODE_LV, &x, 4, 1000); }
        msleep(500);
        if (lens_info.wb_mode == om && (om != 9u || lens_info.kelvin == ok)) break;
    }
    SP("WB fotaku obnoveno: mode %d kelvin %d (chteno %d / %d)\n", (int)lens_info.wb_mode, (int)lens_info.kelvin, (int)om, (int)ok);
}

static void pl_tasks_dump(void);   /* CL5: definice u klaves */
static int pl_lv_reveal(void);     /* J2: definice u PX6 (pl_fire_wait) */
static void pl_stall_check(uint32_t now);   /* PS1: definice u klaves */
/* ═══ PL1 — PREHRAVAC MLV v kamere (03.10.) ═══════════════════════════════════════════════════════════════════
 * Jadro = SER30 (dekod v zivem LV ser_dec_live, WR primo na pozici x 266 / y 61 / roztec 3640, LV cesta TB1 + SV_SEQ,
 * hook e2 bere ser_show = posledni hotovy snimek). Novinky: ovladani jako u novych kamer (pauza, krokovani, posun ±5 s,
 * dalsi/predchozi klip, realny cas / vsechny snimky, smycka), OSD v cernych pruzich letterboxu, info z MLV bloku,
 * WB z klipu (Kelvin), cteni s opakovanim a zmensovanim kusu (SD .M00 diagnostika), sken po 512 B.
 * Ovladani: SET pauza/prehrat · joystick ◀▶ / zadni kolecko = snimek · horni kolecko = ±5 s · joystick ▲▼ = klip
 *           INFO = OSD · Q = rychlost · RATE = smycka · MENU / PLAY / kos = konec (zpet do LV). Kolecka (jen rezim M): horni = klip, zadni = +-5 s.
 * Log: ML/LOGS/PnnSUM.TXT (1 soubor na sezeni, zapis az na konci). */
extern int show_cpu_usage_flag;
static uint32_t pl_tq0 = 0; static volatile uint32_t pl_kl_n = 0;   /* KL1: klaves spolknuto pod krytem v sezeni */
static volatile uint32_t pl_keys[16], pl_nkeys = 0;
static volatile int pl_keys_free = 0;
static volatile uint32_t pl_rawk[16], pl_nrawk = 0; static int pl_keypress_raw_n = 0;   /* AU3: surove BGMT kody (hlidac) */
static volatile int pl_switching = 0;
static volatile int pl_clk_wait = 0, pl_revealed = 1;   /* PL32: hodiny realneho casu az od zobrazeni 1. snimku */
static volatile int pl_del_dlg = 0, pl_del_yes = 0, pl_del_req = -1;   /* PL17: kos = smazat klip (No/Yes), 2× kos = konec */
static volatile int pl_gal_selm = 0, pl_del_cnt = 0, pl_del_all = 0; static volatile uint32_t pl_gal_mver = 0;
/* DEL1 (user 14.11.: „behem odstranovani problikava SELECT, at je tam po celou dobu Deleting, idealne tecky, pripadne kolik z kolika“): mazani bezi = pl_del_n > 0
 * (k-ty z n); galerie misto SELECT / hlasky ukazuje „Deleting k/n“ s animovanymi teckami po celou dobu (driv hlaska pl_msg jen 4 s ⇒ mezi klipy SELECT). */
static volatile int pl_del_k = 0, pl_del_n = 0;
/* DLC1 (FX647, user 16.11.: „pri deleting klasicky nas overlay … s vyjimkou abort MENU, styl jako u fatal erroru“): mazani pod krytem xs (cerna + text + tecky,
 * zamek klaves KL1); jedina vyjimka MENU = dorazit rozmazany klip a skoncit (radek „Press [MENU] to stop deleting“ jako fatal_set_line). Vypinac: konec smycky (pravidlo 1/2). */
static volatile int pl_del_stop = 0, pl_del_cov = 0;
static void pl_del_text(char *b, int sz, uint32_t now, int dots)
{
    static const char *const d[4] = { "   ", ".  ", ".. ", "..." };
    const char *t = dots ? d[(now / 350u) & 3u] : "";
    if (pl_del_n > 1) snprintf(b, sz, "Deleting %d/%d%s", pl_del_k, pl_del_n, t); else snprintf(b, sz, "Deleting%s", t);
}   /* PL73: RATE = rezim vyberu, SET oznacit, Q vse */
static void pl_mk_clear(void) { for (int i = 0; i < ser_nmlv; i++) ser_mlv[i].mk = 0; pl_gal_mver++; }   /* PL74: oznaceni = ser_mlv[i].mk (dřív bitova maska ⇒ strop 32) */
static int pl_mk_count(void) { int k = 0; for (int i = 0; i < ser_nmlv; i++) k += ser_mlv[i].mk != 0; return k; }
static volatile int pl_mode = 0, pl_gal_start = 0, pl_gal_sel = 0, pl_gal_dirty = 0, pl_gal_old = -1, pl_gal_busy = 0;   /* PL15: 0 prehravac, 1 galerie */
static volatile int pl_dec_clip = 0, pl_dec_top = 0, pl_dec_row0 = 0, pl_dec_set = 0, pl_dec_y0 = 0, pl_dec_y1 = 480;   /* DC2 */
static CONFIG_INT("lvplay.playbtn", pl_playbtn, 1); static volatile int pl_req_key = 0;   /* PL15: PLAY v 1x3 LV ⇒ galerie prehravace (config) */   /* PL12: prepnuti klipu do zobrazeni 1. snimku ⇒ OSD „Nacitam“ */
static volatile int pl_ap_moved = 0; static volatile uint8_t pl_ap_orig = 0;   /* PL21: puvodni clona (vratit na konci) */
static volatile int pl_hold_dir = 0; static volatile uint32_t pl_hold_t0 = 0, pl_dial_n[2];   /* PL8: drzeni joysticku ⇒ zrychlene posouvani; kolecka pres expozici */   /* PL7: po konci proudu klavesy hned volne (kos/menu nesel ~4 s) */
#define PL_T(tag) SP("CAS %s: %d ms od Prehrat\n", tag, (int)((uint32_t)get_ms_clock() - pl_tq0))   /* ML src/tasks.c (exportovano) */
#define PL_TA(tag) SP("CAS %s: %d ms od Prehrat (t=%d)\n", tag, (int)((uint32_t)get_ms_clock() - pl_tq0), (int)get_ms_clock())   /* FX291: + absolutni cas (osa s PLWAIT) */
#define PL_TW(tag) do { PL_TA(tag); pl_wlog("CAS " tag); } while (0)   /* OV1: faze sezeni i do PLWAIT (append hned) — P*SUM se zapisuje az na konci,
                                                                         * hang P07 [M 09.11.] po nem nezanechal nic; jen faze mimo cteni klipu */
/* FX291 ZRYCHLENI PREPINANI (research_2026_10_20_rychle_prepinani SYNTEZA §3 body 2/3/4/7): kazdy bod zkratil jiny usek osy sezeni.
 * Uklid 07.11. (pred STABLE_13): vsechny body rozhodnuty kamerou (FX290–FX298 [M]) ⇒ trvale zapnute; UK6 (11.11.): i jejich citace pryc (jen log).
 *   2: SDU1 cte na 96 MHz samo (hacek sdReadBlk pred kazdym kusem; P05 FX289 [M]: po skenu B 4c=0, registry 160 → 96) ⇒ bez vynucene rekonfigurace SD
 *   3: RAW video uz VYP (predane z minuleho sezeni, menu 0, ch4 stoji) ⇒ bez pl_raw(0) ≥ 350 ms, sonda 100 ms
 *   4: WB klipu = WB fotaku ⇒ bez nastaveni + 300 ms; obnova ≥ 500 ms jen kdyz se WB opravdu lisi
 *   7: po uspesnem PX6 (pl_lv_goto overil zdravy FIRE / 6804 3× stejny) start hned, ne po 250 ms
 * FX292 (FX291 [M] 11 sezeni + research_2026_10_20_rychle_prepinani/BOD1_NAVRAT_JEDNIM_RESTARTEM.md varianta A):
 *   9: uklid ML/DATA jen 1× po startu (mazani v prehravaci maze .IDX/.THM/.TH3 samo; FX291 [M] 360–440 ms / sezeni)
 * FX298 (memory research_2026_10_21_fx298/NAVRH.md; user 21.10.: „odchod z 1x3 do 1x1 a 3x3 musi byt rychly, at neblokuje prehravac“):
 *   D-SE: stream_end bez lv_bounce, kdyz hned nasleduje restart PX6 do NE-1x3 rezimu (konec sezeni = bounce, FX580) (FX297 [M] 311–336 ms)
 *   D-XM: navrat — pl_xmode 50 ms po pozadavku (driv 200, duvod v kodu neuveden; hw_idle zustava)
 *   C2: cil 3x3 = 6804 nativu (lg_nat) 2× po 20 ms (driv 4× stejny po 100 ms a >= 300 ms; cil 397–400 [M]), puvodni kriterium jako pojistka
 *   A: cil 1x1 = crop_rec dokoncil vstup do x5 (crop_x5e_n) 2× po 20 ms (cil 814–906 [M]); RAW ZAP pred logy
 *   B: cekani na FIRE = 12 plnych snimku v rade + min 300 ms (FX298 ABAB [M] rozhodl, od RC4 vzdy) (E2 [M] 1. plny 125 ms, zdravy 1096–1723) */
extern volatile int __attribute__((weak)) lvfix_nobnc;            /* lvfix FX298: stream_end bez bounce (nuluje lvfix) */
extern volatile uint32_t __attribute__((weak)) crop_x5e_n;        /* crop_rec FX298: pocet dokoncenych vstupu do x5 (polling, za set_lv_zoom 5) */
extern int __attribute__((weak)) lvfix_fire_run_ok(int n);        /* lvfix FX298: FIRE nabity + posledni n snimku developu plnych v rade */
extern volatile uint32_t __attribute__((weak)) lvfix_ext;         /* lvfix HDMI H1: != 0 ⇒ externi vystup; bit 0 HDMI, 1 AV, 2 ML ext_monitor_hdmi, 3 cesta EEKO, 4 HPD HDMI, 5 HPD AV */
extern volatile uint32_t __attribute__((weak)) lvfix_h2;          /* lvfix H2: 1 = na HDMI bezi FIRE 1x3 (Crop mood → HDMI preview: Same as LCD / Fill width) */
extern volatile uint32_t __attribute__((weak)) lvfix_x5h;         /* lvfix X5H: 1x1 Full (a1) smi na HDMI 1080 (Debug → 1x1 Full on HDMI, overeno, bez pojistky) */
extern volatile uint32_t __attribute__((weak)) lvfix_raw_hold;    /* lvfix PH3: RAW vypnul prehravac (drzi REC/LV) ⇒ sada HDMI s topologii 3 smi zustat */
#define PH_HOLD (&lvfix_raw_hold && lvfix_raw_hold)
static void ph_hold(int on) { if (&lvfix_raw_hold) lvfix_raw_hold = on ? 1u : 0u; }
extern volatile uint32_t __attribute__((weak)) mlvl_mem[11];      /* mlv_lite MEM1: [10] = drzi pamet (1 shoot | 2 SRM) — jen log GL12 */

/* ═══ PH1 (06.11.2026, user 05.11.: „zkus to, rozjed ten port“) — PREHRAVAC NA HDMI 1080 ═══
 * Proc obraz jde sam: HW cesta = zdroj z pameti ⇒ Shrek ⇒ SSLT ⇒ develop; EEKO pocita a spousti LCD i HDMI vetev kazdy snimek (cmd2 vzdy TFT=1 i HDMI=1
 * [R FF343F98], memory research_2026_11_02_hdmi2 §1) ⇒ plátno HDMI ukazuje totez co LCD, at je zdroj senzor nebo slot. Zdravi HW cesty se meri v developu
 * (fire_healthy / ser_check = otisk develop bufferu), ne na LCD; LCD buffery CPU pise jen lvfix bars_clear a ten na externim vystupu stoji (ho_ext) [K].
 * ⇒ 1x3: plátno H2 (Same as LCD / Fill width, lvfix_h2 1 = FIRE bezi i na HDMI); 3x3: nativni plátno Canonu 1620×1080 @150,0.
 * OSD: lvplay kresli v souradnicich LCD 0..720 × 0..480. Na HDMI 1080 je BMP 960×540 (x −120..839, y −30..509, ×2 na HDMI) a obraz nativu 3x3
 * = BMP −45..765 × −30..510 = LCD ×9/8 (stejne meritko jako ML menu MF1, bmp_zoom_hdmi_fit) ⇒ vsechno kresleni lvplay jde pres ph_*.
 * PH3 (user 05.11.: „rozhrani prizpusobit na 16:9 display“): dve ukotveni — k OBRAZOVCE (vychozi: lisy, texty u kraju, osa, napoveda, dialogy, Loading)
 * = LCD x ×4/3 na celou BMP −120..840 (HDMI 0..1920), y ×9/8; k OBRAZU nativu 3x3 (ph_img 1: popisky dlazdic galerie, pruhy DC2) = ×9/8 na −45..765.
 * Sirka textu v souradnicich LCD = ×3/4 resp. ×8/9 (vystredeni / zarovnani vpravo sedi), obdelnik od x <= 0 / do x + w >= 720 az ke kraji BMP.
 * 1x1 (a1) na HDMI nebezi (crop_rec 1x1 ⇒ Centre [M FX485]) ⇒ pl_p5_ok 0. AV / HDMI 480p / zrcadleni (hdmi_code < 5) ⇒ dal jen LCD.
 * Paka pl_hdmi (config lvplay.hdmi, menu „HDMI output“): 0 = jako FX503 (na HDMI „player is LCD only“). LCD (hdmi_code < 5): ph_* = identita. */
static CONFIG_INT("lvplay.hdmi", pl_hdmi, 1);   /* PH5 (rozhodnuti usera pred STABLE_13): vychozi ZAP — FX505/506/509 [M] 1x3 + 3x3 + galerie na HDMI hraji */
#define PH_HD() (hdmi_code >= 5)                                    /* BMP HDMI 1080 (960×540) — urcuje souradnice, nezavisle na pace */
static int pl_ext(void) { return &lvfix_ext && lvfix_ext; }        /* externi vystup (lvfix H1/HP1) */
static int pl_hd_ok(void) { return pl_hdmi && PH_HD() && !(pl_ext() && (lvfix_ext & 0x22u)); }   /* prehravac smi na externim vystupu: jen HDMI 1080, bez AV */
static int ph_img = 0;   /* PH3: 1 = kresleni ukotvene k obrazu nativu 3x3 (jen uvnitr pl_gal_badges / pl_dec_bars) */
/* C169-H (05.11. noc, memory research_2026_11_05_ph/C169H_SYNTEZA.md): lvfix na HDMI 1080 v nativu 3x3 16:9 (crop_mood_c169: Crop mood 3x3 16:9 / prepis
 * prehravace 2 | 0x2000) prepise radek (1,0) ⇒ plátno 1920×1080 = pas zaznamu RAW 133..1212 pres CELOU obrazovku (T0; T3 test r. 136,5..1211).
 * Obraz = obrazovka ⇒ ukotveni k obrazu = ukotveni k obrazovce (×4/3), galerie 4×3 / Q 5×4 v pasu, radek slotu z pasu (gn_row). Zachyceno pri startu sezeni. */
extern volatile uint32_t __attribute__((weak)) lvfix_c169h;   /* lvfix C169-H: 1 T0 / 2 T3 = sada (1,0) zapsana a vlastnena, 0 = nativ 3:2 */
static int pl_w169s = 0;   /* C169-H sezeni (1 / 2), zachyceno v pl_step pri startu sezeni */
static int pl_w169(void) { return PH_HD() && pl_w169s; }
static int ph_x(int x) { return PH_HD() ? ((ph_img && !pl_w169()) ? -45 + x * 9 / 8 : -120 + x * 4 / 3) : x; }
static int ph_y(int y) { return PH_HD() ? -30 + y * 9 / 8 : y; }
static void ph_rect(int *x, int *y, int *w, int *h, int edge)     /* LCD obdelnik ⇒ BMP; edge: od x <= 0 / do x + w >= 720 az ke kraji BMP */
{
    if (!PH_HD()) return;
    const int x0 = (edge && *x <= 0) ? BMP_W_MINUS : ph_x(*x), x1 = (edge && *x + *w >= 720) ? BMP_W_PLUS : ph_x(*x + *w);
    const int y0 = ph_y(*y), y1 = ph_y(*y + *h);
    *x = x0; *y = y0; *w = x1 - x0; *h = y1 - y0;
}
static void ph_fill(uint8_t c, int x, int y, int w, int h) { ph_rect(&x, &y, &w, &h, 1); bmp_fill(c, x, y, w, h); }
static void ph_draw_rect(int c, int x, int y, int w, int h) { ph_rect(&x, &y, &w, &h, 0); bmp_draw_rect(c, x, y, w, h); }
static int ph_sw(int f, const char *s) { const int w = bmp_string_width(f, s); return PH_HD() ? ((ph_img && !pl_w169()) ? w * 8 / 9 : w * 3 / 4) : w; }   /* sirka v souradnicich LCD */
#define bmp_fill(c, x, y, w, h)       ph_fill((c), (x), (y), (w), (h))
#define bmp_draw_rect(c, x, y, w, h)  ph_draw_rect((c), (x), (y), (w), (h))
#define bmp_string_width(f, s)        ph_sw((f), (s))
#define bmp_printf(f, x, y, ...)      (bmp_printf)((f), ph_x(x), ph_y(y), __VA_ARGS__)
#define bmp_getpixel(x, y)            (bmp_getpixel)(ph_x(x), ph_y(y))
/* FX525 (user FX524: „pri zapinani play text pod neni vycentrovany … jeden vic vlevo a druhy vic vpravo“): ld_dots (lvfix_api.h) je inline PRED makry ph_*
 * ⇒ „Loading“ se kreslil v souradnicich BMP bez prepoctu, texty pod nim (a LD_X) s prepoctem ⇒ na HDMI posun proti sobe (PX4 podtitul o 30 px BMP vlevo,
 * xs_draw „Loading“ o sirku/8 vpravo). Ted pres ph_x / ph_y jako ostatni kresleni; LCD: ph_* = identita (beze zmeny). */
static void ph_ld_spin(int cx, int cy, int c1, int c2, uint32_t now) { ld_spin(ph_x(cx), ph_y(cy), c1, c2, now); }   /* LD2: ikona nacitani (HDMI souradnice) */
#define ld_spin(cx, cy, c1, c2, now)  ph_ld_spin((cx), (cy), (c1), (c2), (now))
/* PH1 sonda platna HDMI (konec EDMAC0 C0F04008; FX498 [M] mrtve platno = 1 zmena / 74 tiku) odstranena UK6 11.11. — otazka zodpovezena. */
static int pl_hd_ses = -1;   /* HDMI pri startu sezeni (-1 = mimo sezeni); zmena vystupu za sezeni ⇒ konec */
/* PK1 (11.10.2026, bisekce DIODY po vypnuti): S6T (STABLE_6) 9/9 ciste a B1 (FX95D, lvplay = prazdna nahrazka) 8/8 ciste se stejnym
 * nastavenim (Beep ON, SD OC 160, RAW, 1x3) ⇒ dioda potrebuje lvplay. Mimo prehravani lvplay dela jen: pl_tick z rl_task lvfix 10×/s
 * (sd_watchdog = zapis do ovladace SD pri zamku; pl_step = stavovy automat + pl_rescan CF pri otevreni menu; pl_draw), klavesove CBR,
 * pl_power pri vypinaci (jen promenne). A/B prepinace PK1 (tick: nic / bez sd_watchdog / bez pl_step+pl_draw; klavesy: CBR hned vraci 1)
 * odstraneny pri uklidu 07.11. (pred STABLE_13): vychozi a na karte 0 = normal = PB12 [M BOOTFIX FX541]. */
static CONFIG_INT("lvplay.mute", pl_mute, 0);   /* AU2: ztlumeno tlacitkem nad RATE (Creative photo), drzi do odtlumeni (i po vypnuti) */
static int pl_snd = 5;   /* AU1: zvuk 0 = VYP, 1..5 hlasitost (5 = Canon pri prehravani WAV, FF139138) */
static int pl_menu_sel = 0, pl_rt = 1, pl_loop = 0, pl_osd = 0;   /* PU6: vychozi OSD = auto skryti (user) */
/* HFR2 (user 29.10.: „E v realtime, ale mit moznost si zapnout slow motion; pri toceni slow motion se vypina zvuk ⇒ na tlacitko vyp/zap zvuku“):
 * HFR klip (> 30,5 sn/s) — 0 realny cas se zvukem (vychozi pri kazdem startu prehravace), 1 slow motion 23,976 bez zvuku. Tlacitko zvuku (Creative photo)
 * u HFR klipu prepina tohle misto mute; jen pri Speed = real time (all frames hraje tempem dekoderu). */
static int pl_slow = 0;
static volatile int pl_req = 0, pl_pause = 0, pl_clip_req = -1, pl_cur_clip = -1, pl_loading = 0, pl_streaming = 0, pl_need1 = 0, pl_dec_busy = 0;
static volatile int32_t pl_seek_k = -1;
static volatile uint32_t pl_gen = 1, pl_t_base = 0, pl_fr_base = 0, pl_cur_k = 0, pl_cur_fr = 0, pl_eof = 0, pl_skip = 0, pl_t_start = 0, pl_key_t = 0, pl_clear = 0;
static volatile uint32_t pl_W = 0, pl_H = 0;
static int pl_warm = 0;
static char pl_stat[48] = "SET = play";
static char pl_ph[48] = "";
static char pl_msg[64] = ""; static volatile uint32_t pl_msg_t = 0;
#define PL_MSG(...) do { snprintf(pl_msg, sizeof(pl_msg), __VA_ARGS__); pl_msg_t = (uint32_t)get_ms_clock() | 1u; SP("HLASKA: %s\n", pl_msg); } while (0)
#define PE1_TEXT "No clips on the card"   /* PE1 (u pl_step): prazdna karta */
typedef struct { uint32_t v0off, v0sz, fpsn, fpsd, nfr, iso, shut_us, focal, apert, wbmode, kelvin, bpp, black, white, vcls, diso, rh, rw, rp, ay1; int32_t disov; uint16_t y, mo, d, h, mi, cx, cy; char lens[33]; } pl_info_t;
static pl_info_t pl_inf;
static uint32_t pl_x5g[5];   /* PLAY1: x5_geo pri startu sezeni 1x1: roztec, RAW vyska, RAW sirka, radku nad r. 0, radku od r. 0 (definice funkci u lg_x5) */
static uint32_t pl_x5_doff(void); static uint32_t pl_x5_show(void);
extern volatile int __attribute__((weak)) mlvl_rx, mlvl_ry, mlvl_sx, mlvl_sy;   /* PLAY1: mlv_lite FX193 ramovani zaznamu v bezicim rezimu (res, cropPos) */
static int pl_x5_why = 0;   /* PLAY1: duvod nepasovani 1x1 klipu: 1 1x3, 2 jina sirka RAW / format, 3 vetsi nez ramecek rezimu, 4 mimo slot */
static uint8_t *pl_hbuf = 0;   /* nekesovany, 8 kB: hlavicky + sken */
/* ── cteni s diagnostikou: 4 rezimy (cele / 1 MB / 256 kB / 64 kB kusy), po chybe znovu otevrit ── */
static FILE *pl_f[2];
static const uint32_t pl_chunk[4] = { 0u, 1u << 20, 256u << 10, 64u << 10 };
static volatile uint32_t rd_mode[2], rd_okm[2][4], rd_badm[2][4], rd_dead[2], rd_reopen[2]; static volatile int rd_lastr[2][4];
static uint32_t pl_scan_err[2], pl_scan_off[2], pl_scan_n[2]; static int pl_scan_r[2];
/* SD (B:) zamceny chybovy priznak: sdReadBlk 0xFF6BC848 (Ghidra 03.10.) — drv = 0x39960 (literal ROM 0x6BC360), dev = MEM(drv+4);
 * po 1 chybe prenosu (160 MHz OC) dev+0x50 = 1 a dev+0x4C = 1 ⇒ kazde dalsi cteni vrati 0 bloku az do restartu (SER2/3/30).
 * Oprava: 0x50 = 0, 0x4C = 1 ⇒ Canon pri dalsim cteni sam SD_ReConfiguration (FUN_006bb368) pod svym mutexem (jako sd_uhs sd_reset). */
static volatile uint32_t sd_clr = 0, sd_f38 = 0, sd_f4c = 0, sd_f50 = 0;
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
static int pl_sdclk = 1;   /* menu (jen debug kit, neuklada se): 0 = 160 MHz (OC), 1 = 96 MHz pri prehravani; adresa = kotva hledani v sd_find_uhs.
                            * Volba 2 „TEST 160 alt“ (PL7, sdr_160MHz1 s navratem na 96 pri chybach) odstranena pri uklidu 07.11. */
static uint32_t *sd_uhs_regs = 0, *sd_uhs_vals = 0, sd_vals_save[9]; static int sd_switched = 0, sd_find_r = 0;
static const uint32_t sd_regs_pat[9] = { 0xC0400600u, 0xC0400604u, 0xC0400610u, 0xC0400614u, 0xC0400618u, 0xC0400624u, 0xC0400628u, 0xC040061Cu, 0xC0400620u };
static const uint32_t sd_v50[9]  = { 3u, 3u, 4u, 0x1D000301u, 0u, 0x201u, 0x201u, 0x100u, 4u };   /* sd_uhs sdr50_700D (96 MHz) */
static const uint32_t sd_v1601[9] = { 3u, 2u, 1u, 0x1D000001u, 0u, 0x201u, 0x201u, 0x100u, 1u };   /* sdr_160MHz1 — jen rozpoznani konst. tabulek sd_uhs */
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
    uint32_t d = sd_dev();
    if (on) {
        if (sd_switched || !pl_sdclk || !d) return;
        if (pl_sdclk == 1 && menu_get_value_from_script("Movie", "SD Overclock") == 1 && !MEM(d + 0x50u)) {   /* FX291 bod 2 */
            SP("SD: SDU1 cte na 96 MHz samo (hacek sdReadBlk pred kazdym kusem) ⇒ bez vynucene rekonfigurace (FX291)\n"); return; }
        if (!sd_find_uhs()) return;
        for (int k = 0; k < 9; k++) { sd_vals_save[k] = sd_uhs_vals[k]; sd_uhs_vals[k] = sd_v50[k]; }
        MEM(d + 0x50u) = 0; MEM(d + 0x4Cu) = 1; sd_switched = 1;
        SP("SD: prehravani na 96 MHz (sdr50) (uhs_vals, rekonfigurace pri dalsim cteni)\n");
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
        if (fi == 1) {   /* SD: odemknout chybovy priznak */
            pl_sd_fix();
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
        if (!memcmp(buf, "VIDF", 4)) { uint32_t fs = *(uint32_t *)(buf + 28); pv_off[pv_n] = fo + 32u + fs; pv_sz[pv_n] = bs - 32u - fs; pv_fr[pv_n] = *(uint32_t *)(buf + 16); pv_fi[pv_n] = (uint8_t)fid;
            if (pv_fr[pv_n] < au_sc_frmin) { au_sc_frmin = pv_fr[pv_n]; au_sc_tsv[0] = *(uint32_t *)(buf + 8); au_sc_tsv[1] = *(uint32_t *)(buf + 12); }   /* AU1 */
            pv_n++; }
        else if (!memcmp(buf, "AUDF", 4) && au_off) {   /* AU1: audio snimek — data za frameSpace (mlv_snd 0x100 od zacatku bloku) */
            uint32_t fs = *(uint32_t *)(buf + 20), fn = *(uint32_t *)(buf + 16), dsz = bs - 24u - fs; au_sc_n++;
            if (!au_bsz) au_bsz = dsz; else if (dsz != au_bsz) au_sc_bad++;
            if (fn < au_sc_fnmin) { au_sc_fnmin = fn; au_sc_tsa[0] = *(uint32_t *)(buf + 8); au_sc_tsa[1] = *(uint32_t *)(buf + 12); }
            if (fn < AU_N) { au_off[fn] = fo + 24u + fs; au_fi[fn] = (uint8_t)fid; if (fn + 1u > au_n) au_n = fn + 1u; } else au_sc_out++; }
        else if (!memcmp(buf, "WAVI", 4) && !au_rate) au_wavi(buf);
        fo += bs;
    }
    pl_scan_off[fid] = fo; pl_scan_n[fid] = pv_n - n0;
    if (f) FIO_CloseFile(f);
    return (int)(pv_n - n0);
}
/* ── hlavicky MLV: MLVI RAWI EXPO LENS RTCI WBAL (do prvniho VIDF) ── */
static uint32_t pl_push_of(uint32_t black, uint32_t white);   /* BPP1 (nize) */
static int pl_head(ser_mlv_t *m)
{
    memset(&pl_inf, 0, sizeof(pl_inf)); pl_inf.fpsn = 24000; pl_inf.fpsd = 1001; au_fmt = au_ch = au_rate = au_bits = 0;
    FILE *f = FIO_OpenFile(m->path, O_RDONLY | O_SYNC); if (!f) return 0;
    int got = FIO_ReadFile(f, pl_hbuf, 8192); FIO_CloseFile(f);
    if (got < 64 || memcmp(pl_hbuf, "MLVI", 4)) return 0;
    uint32_t fo = 0;
    while (fo + 32u <= (uint32_t)got) {
        uint8_t *h = pl_hbuf + fo; uint32_t bs = *(uint32_t *)(h + 4);
        if (bs >= 64u && bs <= 0x4000000u && !memcmp(h, "VIDF", 4)) { uint32_t fs = *(uint32_t *)(h + 28); pl_inf.v0off = fo + 32u + fs; pl_inf.v0sz = bs - 32u - fs; pl_inf.cx = *(uint16_t *)(h + 20); pl_inf.cy = *(uint16_t *)(h + 22); break; }   /* PL87: cropPosX/Y (mlv_lite: data od (cx/8*14 B, cy r.) RAW bufferu) */   /* PL15: 1. snimek (nahled bez skenu) */
        if (bs < 16u || bs > 0x4000000u) break;
        int whole = fo + bs <= (uint32_t)got;
        if (!memcmp(h, "MLVI", 4) && whole) { pl_inf.vcls = *(uint16_t *)(h + 32); pl_inf.nfr = *(uint32_t *)(h + 36);
            if (*(uint32_t *)(h + 44) && *(uint32_t *)(h + 48)) { pl_inf.fpsn = *(uint32_t *)(h + 44); pl_inf.fpsd = *(uint32_t *)(h + 48); } }
        if (!memcmp(h, "RAWI", 4) && whole) { m->xr = *(uint16_t *)(h + 16); m->yr = *(uint16_t *)(h + 18); pl_inf.bpp = *(uint32_t *)(h + 44); pl_inf.rh = *(uint32_t *)(h + 28); pl_inf.rw = *(uint32_t *)(h + 32); m->inf_rw = (uint16_t)pl_inf.rw; pl_inf.rp = *(uint32_t *)(h + 36);   /* PLAY1: RAW buffer zaznamu; 2K32: i do seznamu (galerie, .THM) */ pl_inf.black = *(uint32_t *)(h + 48); pl_inf.white = *(uint32_t *)(h + 52); pl_inf.ay1 = *(uint32_t *)(h + 72); }   /* FX302: RAWI raw_info.active_area.y1 (horni OB pruh zaznamu) */
        if (!memcmp(h, "EXPO", 4) && whole) { pl_inf.iso = *(uint32_t *)(h + 20); pl_inf.shut_us = *(uint32_t *)(h + 32); }
        if (!memcmp(h, "LENS", 4) && whole) { pl_inf.focal = *(uint16_t *)(h + 16); pl_inf.apert = *(uint16_t *)(h + 20); memcpy(pl_inf.lens, h + 32, 32); pl_inf.lens[32] = 0; }
        if (!memcmp(h, "RTCI", 4) && whole) { pl_inf.mi = *(uint16_t *)(h + 18); pl_inf.h = *(uint16_t *)(h + 20); pl_inf.d = *(uint16_t *)(h + 22); pl_inf.mo = *(uint16_t *)(h + 24) + 1u; pl_inf.y = *(uint16_t *)(h + 26) + 1900u; }
        if (!memcmp(h, "WBAL", 4) && whole) { pl_inf.wbmode = *(uint32_t *)(h + 16); pl_inf.kelvin = *(uint32_t *)(h + 20); }
        if (!memcmp(h, "WAVI", 4) && whole) au_wavi(h);   /* AU1 */
        if (!memcmp(h, "DISO", 4) && whole) { pl_inf.diso = *(uint32_t *)(h + 16); pl_inf.disov = *(int32_t *)(h + 20); }   /* DIS1: dual ISO klip (dual_iso v PREPARING) */
        fo += bs;
    }
    if (!pl_inf.v0sz) {   /* PL88: 1. VIDF za prvnimi 8 kB (M04-1950: crop „@0,0“ ⇒ does not fit) ⇒ projit retez bloku v souboru */
        FILE *f2 = FIO_OpenFile(m->path, O_RDONLY | O_SYNC); int n = 0;
        for (; f2 && n < 512; n++) {
            if (FIO_SeekSkipFile(f2, (int64_t)fo, SEEK_SET) != (int64_t)fo || FIO_ReadFile(f2, pl_hbuf, 32) != 32) break;
            uint8_t *h = pl_hbuf; uint32_t bs = *(uint32_t *)(h + 4);
            if (bs >= 64u && bs <= 0x4000000u && !memcmp(h, "VIDF", 4)) { uint32_t fs = *(uint32_t *)(h + 28); pl_inf.v0off = fo + 32u + fs; pl_inf.v0sz = bs - 32u - fs; pl_inf.cx = *(uint16_t *)(h + 20); pl_inf.cy = *(uint16_t *)(h + 22); break; }
            if (bs < 16u || bs > 0x4000000u) break;
            fo += bs;
        }
        if (f2) FIO_CloseFile(f2);
        SP("HLAVICKA %s: 1. VIDF %s (bloku za 8 kB %d, @%x, crop %d,%d)\n", m->path, pl_inf.v0sz ? "nalezen" : "NENALEZEN", n, (unsigned)fo, pl_inf.cx, pl_inf.cy);
    }
    m->vcls = pl_inf.vcls;
    m->inf_nfr = pl_inf.nfr; m->inf_fps1k = pl_inf.fpsd ? (uint32_t)((uint64_t)pl_inf.fpsn * 1000u / pl_inf.fpsd) : 0u; m->inf_bpp = (uint8_t)(pl_inf.bpp == 14u ? 14u - pl_push_of(pl_inf.black, pl_inf.white) : pl_inf.bpp);   /* FX288: info pro galerii; BD1: SKUTECNE bity
                                     * (crop_rec Bit depth / lossless 12–8 b = RAWI 14 + nizsi white: 8 b 2250 ⇒ 14 − 6) */
    m->inf_y = pl_inf.y; m->inf_mo = (uint8_t)pl_inf.mo; m->inf_d = (uint8_t)pl_inf.d; m->inf_h = (uint8_t)pl_inf.h; m->inf_mi = (uint8_t)pl_inf.mi; m->inf_ok = 1;
    return 1;
}
/* PL13: ML printf nezna zarovnani %-Ns / %-Nd (vypise doslova „-14s“) ⇒ vlastni doplneni mezerami */
static const char *pl_pad(const char *src, int w) { static char rb[6][72]; static int ri = 0; char *o = rb[ri++ % 6]; int n = 0; while (src[n] && n < 70) { o[n] = src[n]; n++; } while (n < w && n < 70) o[n++] = ' '; o[n] = 0; return o; }
static const char *pl_base(const char *p) { const char *b = p; for (const char *q = p; *q; q++) if (*q == '/') b = q + 1; return b; }
/* FX4 (06.10., TODO #17): 1x3 klip = vyssi nez siroky (1x3 2.46 1920×2340, 16:9 1360×2296; 3x3 1920×1080/1280). Driv jen 1920×2340
 * ⇒ 16:9 klip sel do nativu (3x3) a krajni sloupce se roztahly. */
static int pl_tall(ser_mlv_t *m) { return m->yr > m->xr; }
/* OG3 (02.11.2026, memory research_2026_11_02_og3/SYNTEZA.md): klip Crop mood 5.8K (5784x3856) / 5.7K 1.53 (1920x3760) — prehravac zatim neumi (dekod do platna
 * RAW geometrie = OG5) ⇒ jasna hlaska misto zavadejicich „play it in 1x3 / 1x1“; vsechny dnesni rezimy maji sirku ≤ 4096 a vysku ≤ 2340 ⇒ beze zmeny.
 * AF1 (FX669): 5.7K 1.53 uz hraje (pl_af nize) ⇒ hlaska jen 5.8K (a vysoky klip, ktery AF nesplni). */
static int pl_fullres(ser_mlv_t *m) { return m->xr > 4096u || m->yr > 2400u; }
static int32_t pl_13base = 0;   /* FX4: (cy+1)·D_PITCH + cx/8·14 − 266 (posun vuci kalibrovanemu pr_xoff klipu 1920 @152,60) */
static uint32_t pl_dec_n = 780u;   /* FX4: radku 1x3 klipu po decimaci 3:1 (vyska/3) */
static int pl_nat_fit(ser_mlv_t *m)   /* PL87: klip se vejde do nativni LV cesty (radky 0..H-1 vstupu IN-A, 2080 px) */
{
    uint32_t H = lf->nat_H() ? lf->nat_H() : 1290u;
    return pl_inf.v0sz && m->xr >= 640u && !(m->xr & 7u) && !(pl_inf.cx & 7u) && pl_inf.cx + m->xr <= 2080u && pl_inf.cy + 1u + 64u < H && pl_inf.cy + 1u + m->yr <= D_ROWS + 64u && !pl_tall(m);   /* spodek pod H ořízne IN-A — jako zivy nahled (1x3 taky: 2280 z 2400) */
}
static int pl_13_fit(ser_mlv_t *m)   /* FX4: obecny 1x3 vyrez (2.46, 16:9, 2.39 …) — vejde se do slotu 1x3 */
{ return pl_tall(m) && pl_inf.v0sz && m->xr >= 640u && !(m->xr & 7u) && !(pl_inf.cx & 7u) && pl_inf.cx + m->xr <= 2080u && pl_inf.cy + 1u + m->yr <= D_ROWS + 64u; }
/* AF1 (FX669, memory research_2026_11_17_og_rec_play/B_PLAY_SYNTEZA.md §0, §3, §5 krok 1, §7): klip Crop mood „5.7K 1.53“ (1x3 anamorf. fullres 1920x3760,
 * RAW 2080x3820 roztec 3640 [M LVR 04.11.]) je vyssi nez slot 1x3 (D_ROWS + 64 r.) ⇒ hraje v NATIVU 1080p 3x3 cestou DC2: RD lvfix cte kazdy 3. radek slotu
 * (api hw_rd 3, row0) ⇒ 1920 x 1253 ctvercovych px, develop/Shrek nativni 2080 px (DEAD_END 30/32 se netyka, lvfix beze zmeny). Snimek 6,59–6,62 MB [M]
 * > PL_SBSZ_13 ⇒ sezeni AF ma zdroje PL_SBSZ_X5 a slot podle klipu (pl_session), 2 sloty. Galerie: AF dal sede pole (gal_fit) — beze zmeny. */
#define PL_AF_HMAX 3840u   /* AF: vyska klipu — obraz yr/3 musi byt v radcich IN-A nativu (H ~1288) a WR dekoderu yb = H − 1 <= 4095 [K ROM] */
static int pl_af(ser_mlv_t *m) { return pl_tall(m) && !pl_13_fit(m) && pl_inf.v0sz && m->xr >= 640u && !(m->xr & 7u) && !(pl_inf.cx & 7u) && pl_inf.cx + m->xr <= 2080u && m->yr <= PL_AF_HMAX; }   /* po pl_head(m) */
static uint32_t pl_rb_rows = 0;   /* AF1: radku slotu kruhu alokovanych v sezeni (roztec D_PITCH; 1x1 x5 = 0) */
static int pl_af_ses = 0, pl_af_rlc = -1;   /* AF1: sezeni ma sloty AF (2 sloty, zdroj PL_SBSZ_X5); klip, kvuli kteremu uz byl restart sezeni (pojistka proti smycce) */
static uint32_t pl_sbsz, pl_pitch, pl_nring, pl_ring_sz;   /* AF1 / PL58D: predbezna deklarace — definice s hodnotou u PL_SBSZ / PH4 (nize) */
static int gn_row(int by);   /* GL4 (nize u galerie): radek BMP ⇒ radek IN-A / slotu v nativu */
/* AF1: umisteni AF klipu v nativu. Obraz (yr/3 radku) na stred radku IN-A viditelnych na LCD (gn_row 0..480 [M FX289 37..1310]; obraz se neorezava),
 * top LICHY (faze Bayer jako DC2: Shrek r. k nese fazi raw r. k−1). Klip od radku slotu R0 = cy + 1 (jako nativ), posunuty o sudy pocet radku, kdyz by ctecka
 * zacinala pred slotem (R0 − 3·top < 0; obsah cteneho radku R0 − 3·top + 3k = radek klipu 3(k − top) na posunu R0 nezavisi). Vrati potrebnych radku slotu
 * (zapis dekoderu R0 + yr, cteni RD od R0 − 3·top: (H + 62) radku krok 3 [K lvfix RD hak DC2: hi = s2 + (yb·3 + 1)·xb, yb = H + 61]). */
static int pl_af_geo(ser_mlv_t *m, uint32_t H, int *top, int *r0)
{
    const int n = (int)(m->yr / 3u), v0 = gn_row(0), v1 = gn_row(480);
    int t = (v1 - v0 >= n) ? v0 + (v1 - v0 - n) / 2 : ((int)H - n) / 2;
    if (t + n > (int)H + 61) t = (int)H + 61 - n;
    if (t < 1) t = 1;
    t |= 1;
    int R = (int)pl_inf.cy + 1; while (R < 3 * t) R += 2;
    *top = t; *r0 = R;
    const int wr = R + (int)m->yr, rd = R - 3 * t + 3 * ((int)H + 61) + 1;
    return wr > rd ? wr : rd;
}
/* PL58D (FX680; FX678 PL58C + user „sev bych nerad“ ⇒ SEV NIKDY; R5800 [M]: HW dekoder 5.8K 5784x3856 umi — pauza 224 ms, zive LV 231 ms, WR presne, obsah A = B):
 * klip Crop mood „5.8K 3:2“ (1x1 open gate 5784x3856 @144,66, LJ92 14 b) hraje v NATIVU 1080p 3x3 cestou KOMPAKT:
 *  - dekoder pise do 1 velkeho slotu (klip na sve pozici ve „virtualnim RAW“ s rozteci klipu xb = 10 122 B, 1 blok SRM, srm_malloc PRVNI) — slot se NIKDY nezobrazuje;
 *  - po dokonceni dekodu CPU vybere presne to, co by cetl zivy nahled 5.8K Full (radek j IN-A = RAW PL_OG_R0 + 3j, dlazdice 14 B (8 px) kazdych 42 B (24 px)
 *    od PL_OG_C0, 260 dlazdic = 3640 B), do kompaktniho bufferu 3640 B x (H + 62) r. = obycejny nativni slot (RD lvfix beze zmeny, zadny vzor v lvfix);
 *  - 2 kompaktni buffery: kopie jde do toho, ktery RD prave NEcte; zdroj RD (ser_show) se prepne az po cele kopii + clean D-cache ⇒ sev / pul snimku 0.
 *  Dalsi kopie do drive zobrazeneho bufferu zacne az po dalsim dekodu (>= 224 ms) ⇒ RD (1 VD) ho davno docetl. Dekod a kopie jdou po sobe (dekoder nikdy
 *  neprepise slot, ze ktereho se kopiruje). Zdroje 2 x PL_SBSZ_OG ze shoot (tmp_malloc). Nikdy shoot_malloc_suite (DEAD_END 15), nic mimo alokaci (DEAD_END 14).
 *  2 velke sloty (vzor RD nad slotem jako FX678) ne: 2. blok SRM v nativu za prehravace nezmeren a FX678 [user] ukazal sev = dostal jen 1 slot. */
static int pl_og_ses = 0;   /* PL58D: sezeni ma slot / zdroje / rozteč 5.8K a kompaktni buffery */
static int pl_og(ser_mlv_t *m) { return lf && !pl_tall(m) && pl_inf.v0sz && pl_inf.bpp == 14u && m->xr > 4096u && m->xr <= 6144u && !(m->xr & 7u) && !(pl_inf.cx & 7u) && m->yr >= 1000u && m->yr <= 4096u; }   /* po pl_head(m) */
#define PL_OG_R0 (-23)    /* = lvfix og2_r0 (CFA2 [M FX653 ABAB], HLAVNI_POZNATEK_OG2_ruzova_faze_Bayer): radek RAW pro radek 0 IN-A — menit jen spolu s lvfix */
#define PL_OG_C0 (-518)   /* = lvfix og2_c0: bajtovy posun zacatku radku (−296 px) — menit jen spolu s lvfix */
#define PL_OG_RDL (259u * 42u + 14u)   /* 10 892 B: rozsah cteni 1 radku vzoru (260 dlazdic po 14 B se skokem 42 B) */
/* PL58D: geometrie slotu 5.8K. Klip od radku slotu h0 (nejmensi, aby vzor nezacinal pred slotem); s0 = posun radku 0 IN-A / dlazdice 0 ve slotu.
 * Vrati bajtu slotu (cteni vzoru (H + 62) r. krok 3 + zapis dekoderu h0 + yr radku). */
static uint32_t pl_og_geo(ser_mlv_t *m, uint32_t H, uint32_t *P, uint32_t *h0, uint32_t *s0)
{
    const int32_t p = (int32_t)(m->xr / 8u * 14u), cxb = (int32_t)(pl_inf.cx / 8u * 14u), cy = (int32_t)pl_inf.cy;
    int32_t k = 0; while ((k - cy + PL_OG_R0) * p + PL_OG_C0 - cxb < 0) k++;
    *s0 = (uint32_t)((k - cy + PL_OG_R0) * p + PL_OG_C0 - cxb);
    const uint32_t rd = *s0 + 3u * (H + 61u) * (uint32_t)p + PL_OG_RDL, wr = ((uint32_t)k + m->yr) * (uint32_t)p;
    *P = (uint32_t)p; *h0 = (uint32_t)k;
    return rd > wr ? rd : wr;
}
static uint8_t *pl_ogc[2]; static uint32_t pl_ogc_i = 0, pl_ogc_rows = 0, pl_ogc_show = 0, pl_og_s0 = 0, pl_ogc_n = 0, pl_ogc_us = 0, pl_ogc_max = 0;   /* PL58D kompakt */
#define OG_W(x) (*(const volatile uint32_t *)(x))
#define OG_H(x) ((uint32_t)*(const volatile uint16_t *)(x))
static inline void pl_og_tile(uint8_t *d, const uint8_t *q)   /* 14 B (8 px) z nekesovaneho slotu: 4 cteni a 4 zapisy (slova, kde je zarovnano; obe adresy sude) */
{
    uint32_t h0, h1, h2, h3, h4, h5, h6;
    if (!((uint32_t)q & 2u)) { const uint32_t a = OG_W(q), b = OG_W(q + 4), c = OG_W(q + 8); h0 = a & 0xFFFFu; h1 = a >> 16; h2 = b & 0xFFFFu; h3 = b >> 16; h4 = c & 0xFFFFu; h5 = c >> 16; h6 = OG_H(q + 12); }
    else { const uint32_t b = OG_W(q + 2), c = OG_W(q + 6), e = OG_W(q + 10); h0 = OG_H(q); h1 = b & 0xFFFFu; h2 = b >> 16; h3 = c & 0xFFFFu; h4 = c >> 16; h5 = e & 0xFFFFu; h6 = e >> 16; }
    if (!((uint32_t)d & 2u)) { *(uint32_t *)d = h0 | h1 << 16; *(uint32_t *)(d + 4) = h2 | h3 << 16; *(uint32_t *)(d + 8) = h4 | h5 << 16; *(uint16_t *)(d + 12) = (uint16_t)h6; }
    else { *(uint16_t *)d = (uint16_t)h0; *(uint32_t *)(d + 2) = h1 | h2 << 16; *(uint32_t *)(d + 6) = h3 | h4 << 16; *(uint32_t *)(d + 10) = h5 | h6 << 16; }
}
static volatile uint32_t pl_pwr_ev;   /* (definice nize u hacku vypinace) */
static uint32_t pl_og_pack(const uint8_t *slot)   /* PL58D: dekodovany slot ⇒ kompaktni buffer, ktery RD necte; vrati jeho adresu pro ser_show (az po cele kopii) */
{
    if (pl_pwr_ev) return pl_ogc_show;   /* pravidlo 1: po vypinaci nic (ani sync_caches) — zobrazeny zustava */
    const uint32_t t0 = (uint32_t)get_us_clock(), P = pl_pitch, Hn = lf->nat_H() ? lf->nat_H() : 1288u, rows = Hn + 62u < pl_ogc_rows ? Hn + 62u : pl_ogc_rows;
    uint8_t *d0 = (uint8_t *)((uint32_t)pl_ogc[pl_ogc_i] & ~0x40000000u);   /* zapis pres kesovany alias (rychle), pak clean D-cache */
    const uint8_t *s0 = (const uint8_t *)(((uint32_t)slot | 0x40000000u) + pl_og_s0);   /* cteni nekesovane (data zapsal DMA dekoderu) */
    for (uint32_t j = 0; j < rows; j++) {
        const uint8_t *q = s0 + j * 3u * P; uint8_t *d = d0 + j * D_PITCH;
        for (uint32_t k = 0; k < 260u; k++, q += 42, d += 14) pl_og_tile(d, q);
    }
    sync_caches();   /* clean D-cache ⇒ cely kompaktni snimek v RAM PRED prepnutim RD */
    pl_ogc_show = (uint32_t)pl_ogc[pl_ogc_i] & ~0x40000000u; pl_ogc_i ^= 1u;
    const uint32_t dt = (uint32_t)get_us_clock() - t0; pl_ogc_n++; pl_ogc_us += dt; if (dt > pl_ogc_max) pl_ogc_max = dt;
    return pl_ogc_show;
}
static int pl_fmt_ok(ser_mlv_t *m) { return (pl_inf.vcls & 0x20u) && lg->fits(m); }   /* LJ92 + vejde se do bezici LV (GL5 deskriptor); 1x3 1920×2340, PL87: v nativu klipy 1080p (3x3) */
/* PX1 (04.10.) — PREHRAVANI ODKUDKOLI: typ klipu z hlavicky (1 = 1x3 1920x2340, 2 = 1080p nativ, 0 = nehratelny);
 * jiny nez bezici LV ⇒ crop_rec crop_mood_play() prepne rezim (prekryv „Applying“ + zoom bounce = overena cesta CM33–CM35),
 * po konci prehravani se vrati puvodni. Bez crop_rec (weak) = chovani PL90. */
extern int __attribute__((weak)) crop_mood_play(int mode); int display_is_on(void);
extern int __attribute__((weak)) crop_preset_index;   /* crop_rec: efektivni preset, 1 = 1x3 */
static void pl_wlog(const char *t);
static void fxc_log(int kde);   /* FXC sonda mixeru (definice za pl_wlog) */
static volatile int pl_xm_state = 0, pl_xm_want = 0, pl_xm_active = 0, pl_xm_checked = 0, pl_relaunch = -1, pl_raw_carry = 0, pl_xm_restore = 0;
static volatile int pl_raw_after = 0;   /* PX6: RAW video zapnout az po navratu rezimu */
static volatile int pl_xm_r = -99;   /* FX291: navrat posledniho pl_lv_goto (start hned jen po uspechu) */
static volatile uint32_t pl_lg_trs = 0, pl_lg_tcil = 0, pl_lg_hivt = 0, pl_fw_h1 = 0;   /* FX291 znacky: restart, cekani na cil, 1. hivt_ready v priprave, 1. zdravy FIRE */
static volatile int pl_lg_fast = 0;   /* FX298: cil PX6 rozhodnut 1 = A (x5 crop_rec), 2 = C2 (6804 nativu), 0 = puvodni kriterium */
static volatile uint32_t pl_xr_ms = 0;   /* FX292 znacka: navrat — od pozadavku (pl_xm_restore) do startu ulohy pl_xmode */
static volatile uint32_t pl_xm_t = 0, pl_xm_n = 0; static volatile int pl_xm_dark = 0;   /* PX5: displej zhasnut kvuli navratu */ static int pl_xm_orig = 0;   /* PX2: rezim pred 1. prepnutim (1 = 1x3, 2 = 3x3, 0 = jiny) */
static int pl_kind_of(ser_mlv_t *m) { return !(pl_inf.vcls & 0x20u) ? LVM_NONE : pl_13_fit(m) ? LVM_13 : (pl_nat_fit(m) || pl_af(m) || pl_og(m)) ? LVM_NAT : LVM_NONE; }   /* po pl_head(m); GL5: = lg->kind rezimu, kde hraje; AF1: 5.7K 1.53 v nativu; PL58D: 5.8K v nativu */
/* HFR1 (28.10., R9 K2): 3x3 40p (crop_rec jen casovace, 6804 nativni) NENI LV prehravace — nativni cesta PL87 (RD H + 62 r., sady pyramidy) merena jen
 * ve 24p (okno H3→VD 40p 3,3 ms) ⇒ klip 1080p (i 40p) i galerie se prehraji ve 3x3 24p overenou cestou PX1 (crop_mood_play 2) a po konci navrat (PX5). */
extern int __attribute__((weak)) crop_mood_hfr(int cfg);
extern int __attribute__((weak)) crop_mood_og(int cfg);   /* OG3: crop_rec — 1 / 2 = LV bezi v Crop mood 5.8K / 5.7K 1.53 (prehravac v nem nehraje) */
static volatile uint32_t pl_og_take = 0;   /* PL-OG (FX652): kolikrat jsme vzali PLAY v LV 5.8K / 5.7K 1.53 (Crop mood OG) — pl_ready */
static int lv_mode_of(uint32_t r6804) { return fire_tgt13() ? LVM_13 : (r6804 == lg_nat.r6804 && !(&crop_mood_hfr && crop_mood_hfr(0))) ? LVM_NAT : LVM_NONE; }   /* GL5: bezici (cileny) rezim LV */
/* C169 (02.11., user: 3x3 16:9 = skutecny orez nahledu): lvfix v nativu 3x3 16:9 orizne LCD na radky RAW 133..1212 (= zaznam, crop y 132; memory
 * research_2026_11_02_3x3crop/R1_SYNTEZA.md). Klip 16:9 v tom pasu hraje v orezu (pas mimo klip neni videt); galerie a klipy 3:2 by byly useknute
 * ⇒ prepnout do nativu 3:2 overenou cestou PX1 (crop_mood_play 2: prepis vypne C169, crop_rec restartuje), po konci navrat PX5 (crop_rec dotaz C169). */
extern int __attribute__((weak)) crop_mood_c169(void);
#define C169_CY 132u     /* crop y zaznamu 3x3 16:9 (klip radek 0 = RAW 133) */
#define C169_RH 1080u    /* radku pasu */
extern volatile uint32_t __attribute__((weak)) lvfix_c169_ok;   /* lvfix: C169 povolen (hradlo, LV fix ON, bez HDMI, bez pojistky) */
static volatile int pl_xm_169 = 0;   /* C169: cil prepnuti PX1 = 3x3 S orezem 16:9 (crop_mood_play 2 | 0x2000) */
static int pl_c169(void) { return &crop_mood_c169 && crop_mood_c169(); }
static int pl_c169_can(void) { return &crop_mood_c169 && &lvfix_c169_ok && lvfix_c169_ok; }
static int pl_hd169(void) { return pl_ext() && pl_hd_ok() && &lvfix_c169h && pl_c169_can(); }   /* C169-H: na HDMI 1080 lvfix umi 3x3 16:9 pres celou obrazovku (lvfix_c169_ok na HDMI = C169-H) */
static int pl_c169_fit(const ser_mlv_t *m) { return m->yr && m->yr <= C169_RH && pl_inf.cy >= C169_CY && pl_inf.cy + m->yr <= C169_CY + C169_RH; }   /* po pl_head(m) */
static int pl_p5_ok(void);   /* P5 */
/* PLAY54 (19.11., user: klip 5.4K 2.39 / 2.35 v prehravaci neni az ke stranam, zive LV ano): klip 1808×2268 / 1808×2300 hraje v LV s geometrii klipu
 * (crop_mood_play 1 | g << 16 ⇒ cteni 0x093A011B + lvfix te2 13X c13x_t[g] ⇒ LCD 720×300 jako zive LV) misto ramu 2.46 (684×283, boky PH4 cerne).
 * Jen LCD (HDMI: te2 13X tam ma zalozni platno ⇒ beze zmeny) a jen s crop_rec, ktery klic umi (weak crop_mood_13_geo). Ostatni orezy 13X / 2.46 / 4.1K beze zmeny.
 * Pojistka smycky restartu: crop_rec klic po prepnuti nepotvrdi (pl_geo_now() != g) ⇒ pl_g13_bad++; po PL_G13_MAX do vypnuti chovani jako driv (2.46) + log. */
extern int __attribute__((weak)) crop_mood_13_geo(int w, int h);
#define PL_G13_MAX 2
static int pl_g13_bad = 0, pl_g13_req = -1, pl_g13_rlc = -1;   /* nepotvrzeni klice; klic posledniho prepnuti do 1x3 (-1 = bez prepnuti); klip posledniho restartu PX8 s klicem 1/2 */
static int pl_g13_ok(void) { return &crop_mood_13_geo && !pl_ext() && pl_g13_bad < PL_G13_MAX; }
static void pl_g13_miss(const char *kde, int g, int lv)
{
    pl_g13_bad++;
    SP("PLAY54 POJISTKA %s: klic crop_rec %d, pozadovano %d (%d/%d)%s\n", kde, lv, g, pl_g13_bad, PL_G13_MAX, pl_g13_bad >= PL_G13_MAX ? " => 2.39/2.35 dal v ramu 2.46 do vypnuti" : "");
}
static int pl_xm_can(int k) { return &crop_mood_play != 0 && (k == 2 || ((k == 1 || k == 3) && fire_cfg()) || ((k & 0xFF) == 4 && pl_p5_ok())
                                     || ((k & 0xFFFF) == 1 && ((k >> 16) == 1 || (k >> 16) == 2) && fire_cfg() && pl_g13_ok())); }   /* PX8: 3 = 1x3 16:9; P5: 4 | preset << 16 = 1x1; PLAY54: 1 | g << 16 */
/* PX8 (08.10., user: „4.1K neni roztazeno jako nahled LV“): lvfix kresli LCD podle pomeru crop_rec (crop_rec_ratio, FX7/FX62): 16:9 = orez
 * 278/1360 + H 9/17, V 3/17 ⇒ 720×399; ostatni (2.46/2.39/2.35) = cely vstup ⇒ 714×283. EEKO prevezme te2 jen pri initu LCD cesty ⇒ klip
 * jine tridy = restart sezeni s prepnutim (crop_mood_play 3 = 1x3 16:9, 1 = 1x3 2.46), stejna cesta jako PX1 1x3 ⇄ 3x3 („Loading“).
 * Galerie pocita s 2.46 ⇒ z 16:9 taky prepnout. Trida klipu: 1x3 pomer sirka·3/vyska (4.1K 1360×2296 ⇒ 1,78). */
extern int __attribute__((weak)) crop_rec_ratio(void);
static int pl_geo_of(ser_mlv_t *m)   /* PLAY54: nejdriv klic crop_rec podle rozmeru (jen 2.39 / 2.35, jen LCD), jinak trida podle pomeru (3 = 16:9, 0 = ram 2.46) */
{
    const int g = pl_g13_ok() ? crop_mood_13_geo((int)m->xr, (int)m->yr) : -1;
    if (g == 1 || g == 2) return g;
    uint32_t a = m->yr ? m->xr * 300u / m->yr : 0; return (a >= 170u && a <= 185u) ? 3 : 0;
}
static int pl_tgt13(int g) { return g == 3 ? 3 : ((g == 1 || g == 2) && pl_g13_ok()) ? (1 | (g << 16)) : g ? 0x23 : 1; }   /* PLAY54: kod crop_mood_play 1x3 podle klice geometrie; 0x23 = orez 13X bez prepisu prehravace (cil zadneho klipu) */
static int pl_geo_now(void) { const int g = &crop_rec_ratio ? crop_rec_ratio() : 0; return g > 0 ? g : 0; }   /* 13X: klic geometrie crop_rec (3 = 16:9; 1/2/4/5/6 = orez te2
                                                                                                                   * 2.39/2.35/2.20/2:1/UHD ⇒ galerie i klipy prepnout do 2.46 / 16:9 — LCD v orezu ukazuje jen pas;
                * PLAY54: na LCD klip 2.39 / 2.35 hraje v LV 2.39 / 2.35 (pl_tgt13), ostatni beze zmeny) */
/* 25x (29.10.2026): Crop mood 1x3 Frame rate 25 = cteni 2296 r. a sada FIRE lm_1x3_25 (lvfix). HW cesta prehravace (pad IN-A, RD 2342 r., 38870, galerie) je kalibrovana
 * jen na 1x3 24p ⇒ z 25x LV vzdy prepnout (crop_mood_play: cm_play_ovr ⇒ crop_p25_req 0 ⇒ restart do 24p; navrat PX5 vrati 25p — dotaz P25 v crop_rec). Klipy 25p
 * (1832×2234 @ 192 — 25c, 1320×2228) se vejdou do 1x3 24p slotu (pl_13_fit) a hraji tam jako ostatni 1x3 (2.46 trida, uzsi klip = uzky cerny okraj jako 2.39). */
extern int __attribute__((weak)) crop_p25;
static int pl_p25x(void) { return &crop_p25 && crop_p25 == 1; }
/* P5 (20.10., user „implementace pro vsechny momentalni mody do prehravace“): CIL = kod crop_mood_play rezimu, ve kterem klip hraje: 1 1x3 2.46, 3 1x3 16:9,
 * 2 3x3, 4 | preset << 16 = Crop mood 1x1 presetu klipu s Preview Full (crop_rec prepis jen v RAM). Klip jineho cile nez bezici rezim ⇒ prepnout tou PX1/PX6
 * cestou (vyber + zoom bounce crop_rec, u 1x1 cile pak polling crop_rec x1 → x5 a automat a1), po konci zpet (PX5). 1x1 klip = LJ92, ne vyssi nez siroky, RAW >= 3000 px
 * (RAWI; 3.3K x5 3424 / 3.5K 3744) a rozmery zaznamu = preset (cm_p11t w×h). Paka pl_p5 (.data) 0 = chovani FX275 (z 1x1 nikam, 1x1 klip hlaska). */
extern int __attribute__((weak)) crop_mood_p11_find(int w, int h, int rw);
extern int __attribute__((weak)) crop_mood_p11_now(void);
extern int __attribute__((weak)) crop_mood_is11(void);
extern const char * __attribute__((weak)) crop_mood_p11_name(int i);
static volatile uint32_t __attribute__((used, section(".data"))) pl_p5 = 1;
static volatile uint32_t pl_p5_sw = 0, pl_p5_rel = 0, pl_p5_ret = 0, pl_p5_skip3 = 0, pl_p5_loop = 0;
/* FX278 (FX277 [M] 20.10.: z galerie 1x3 → 1x1 klip „A1 START NELZE … brana raw 0“ 2×, PLWAIT „nepripraveno 12 s ⇒ ZRUSENO“, RAW video zustalo VYP):
 * restart sezeni prenasel RAW VYP (pl_raw_carry, PX1 pro 1x3 ⇄ 3x3), automat a1 ale bez ziveho RAW nenastartuje ⇒ cil 1x1 = RAW zpet ON pred prepnutim. */
static volatile int pl_rl_tgt = 0; static volatile uint32_t pl_p5_rawon = 0, pl_p5_rawfix = 0;
/* FX279 (FX278 [M] 20.10.: 1x3 → prehravac → 1x1 klip ⇒ ERR70 RscMgr Memory.c:568 = prepsana hlavicka haldy, „RAW video := 0 … ch4 stoji po 1881 ms“; RAW buffer
 * 0x4D31A000..0x4DD795A0 prekryva hlavu ExMem1 U1 0x4D600000 [reference_FIRE_pamet_squatting]): prechod do 1x1 VZDY s RAW VYP (slurp ch4 nebezi pri bourani LV FIRE ani pri
 * vstupu do x5) a RAW ZAP az v cilovem 1x1 (automat a1 potrebuje zivy RAW). Paka pl_p5rw (.data) 0 = FX278 (bez vypinani pred prepnutim). */
static volatile uint32_t __attribute__((used, section(".data"))) pl_p5rw = 1;
static volatile uint32_t pl_p5_roff = 0, pl_p5_ron = 0;
static volatile int pl_p5_lt = 0; static volatile uint32_t pl_p5_lt_t = 0;   /* posledni cil, do ktereho se prepnulo (pojistka: nepotvrzeny cil ⇒ ne znovu dokola, 20 s) */
static int pl_p5_again(int t) { if (t && t == pl_p5_lt && (uint32_t)get_ms_clock() - pl_p5_lt_t < 20000u) { pl_p5_loop++; return 1; } return 0; }   /* prepnuti do 1x1 / restart sezeni kvuli cili / navraty z 1x1 prepisu / klip pusten bez ramecku mlv_lite */
static int pl_p5_ok(void) { return pl_p5 && (!pl_ext() || (pl_hd_ok() && &lvfix_x5h && lvfix_x5h)) && &crop_mood_play && &crop_mood_p11_find && &crop_mood_p11_now && &crop_mood_is11 && &crop_mood_p11_name && lf && lf->ver >= 8; }   /* PH1: na externim vystupu ne (crop_rec 1x1 ⇒ Centre, a1 nebezi); X5H: na HDMI 1080 s 1x1 Full (lvfix_x5h) ano */
static int pl_p11_of(ser_mlv_t *m) { return (pl_p5_ok() && (pl_inf.vcls & 0x20u) && !pl_tall(m) && pl_inf.rw >= 3000u) ? crop_mood_p11_find((int)m->xr, (int)m->yr, (int)pl_inf.rw) : -1; }   /* po pl_head(m) */
static int pl_tgt_of(ser_mlv_t *m) { const int k = pl_kind_of(m); if (k == LVM_13) return pl_tgt13(pl_geo_of(m)); if (k == LVM_NAT) return 2;   /* PLAY54: 1 | g << 16 pro 2.39 / 2.35 */ const int i = pl_p11_of(m); return i >= 0 ? (4 | (i << 16)) : 0; }
static int pl_tgt_now(uint32_t r6) { const int i = pl_p5_ok() ? crop_mood_p11_now() : -1; if (i >= 0) return 4 | (i << 16); const int c = lv_mode_of(r6); return c == LVM_13 ? (pl_p25x() ? 0x13 : pl_tgt13(pl_geo_now())) : c == LVM_NAT ? 2 : 0; }   /* 25x: 0x13 = 1x3 25p ⇒ zadny cil nesedi ⇒ prepnout; 13X: 0x23 = orez 1x3 ⇒ prepnout; PLAY54: LV 2.39 / 2.35 na LCD = 1 | g << 16 (cil klipu toho orezu) */
static volatile int pl_relaunch_gal = 0, pl_gal_relaunch_req = 0;
/* PX2 (04.10.) — JEDNA SOUVISLA OBRAZOVKA „Loading“ (user: po vstupu do prehravace uz zadne dalsi nacitani / LV / Applying):
 * cerna + ikona nacitani + obecny sedy text (LD3 10.11.: „Opening player“ / „Loading“ / „Loading live view“). Bezi od rozhodnuti o prepnuti
 * (start / klip jineho typu / konec s navratem) pres restart LV a pripravu sezeni az do 1. snimku (pl_revealed) nebo do
 * dokonceni navratu. Technika = boot screen PL43–PL49 / crop_rec CM35: hlidac 10 ms (BMP zapnuta, kontrolni body cerne,
 * jinak prekreslit do skryteho bufferu), clrscr / canon fb enable / NotifyBox / bmp_off = bx lr (adresy podle symbolu). */
static volatile int pl_xs_style = 0;   /* PX4: obrazovka predana prehravaci (kresli pl_draw, zadna uloha navic) */
static volatile uint32_t xs_ms[3], xs_tfail = 0;   /* FX293 znacky xs_stop: cekani na ulohu, unpatch ×4, front buffer (BMP_LOCK); FX294: pl_loading nevznikla */
static volatile int xs_run = 0;   /* xs_on = ps->ui_lock (lvfix pak klavesy necha prehravaci) */ static volatile uint32_t xs_t0 = 0; static char xs_sub[64] = "";   /* KRYT2: 64 (podtitul Waiting = duvod + PLAY = cancel) */
static volatile int pw_cov;   /* KRYT2 P3: kryt drzi cekani na pripravenost (definice u PE1) */
static void cov_keep(void); static int cov_fg(void); static int cov_fg2(void); static void img_tick(uint32_t now); static int img_ready(void);
static uint32_t img_n = 0, img_ok_t = 0;   /* PC2: zmen zobrazeneho bufferu od pripravenosti rezimu, cas pripravenosti (definice u cov_tick) */
static uint32_t xs_addr[4]; static int xs_ret[4] = { -1, -1, -1, -1 };
static volatile uint32_t ov1_n = 0;   /* OV1: sezeni bez prepnuti rezimu spustena pod chranenym Loading (od zapnuti) */
static volatile uint32_t xs_rd_n = 0, xs_bmpoff_n = 0;   /* PH3: za epizodu Loading — prekresleni po poruse kontrolnich bodu, BMP vypnuta (log PLWAIT pri xs_stop) */
/* CW1 (research_2026_11_09_creative86c [R]): Canon sklada VSECHNA okna (i dialog 86) do offscreen bitmapy [0x32334+4] i pri zavrene gate; gate hradli jen kopii
 * offscreen → displej a refresh whole (ScreenUnlock 0xFF477AF4) dela flip displej ⇄ offscreen + gate 0. Offscreen = ML idle (premisa, overuje radek CW1).
 * Pasivni hlidac (jen cteni RAM, existujici smycky xs_task / pl_gui / pl_draw, 0 slotu, 0 uloh, po vypinaci nic): flipy, zmeny real, gate 1→0. */
static volatile uint32_t pl_pwr_ev;   /* (definice nize u hacku vypinace) */
static volatile uint32_t pl_tfail = 0;   /* RV1 (revize B2): task_create selhal (tabulka uloh plna) — od zapnuti */
extern volatile uint32_t __attribute__((weak)) lvfix_x5cp_tfail;   /* RV1 (D1): lvfix — uloha kopie O4 nevznikla */
static volatile uint32_t cw_n = 0, cw_flip = 0, cw_realch = 0, cw_g10 = 0, cw_dpx = 0, cw_real = 0, cw_gate = 1, cw_tflip = 0, cw_t1 = 0, cw_dmg = 0;
static uint32_t cw_vs(uint32_t p) { return ((p & 0xFFFu) == 0x100u) ? p - 0x70F8u : p; }   /* okno LCD v BMP ⇒ zacatek bitmapy 960×540 (= BMP_VRAM_START) */
static uint32_t cw_px(uint32_t bm) { return (bm > 0x1000u && bm < 0x20000000u) ? MEM(bm + 0x10u) : 0u; }   /* bitmapa WinSys: +0x10 pixely [R] */
static void cw_tick(void)
{
    if (!PL_DBGKIT || pl_shut || pl_pwr_ev) return;   /* UK6: CW1 citace jen pro souhrn kitu */
    const uint32_t d = cw_px(MEM(0x32334u)), r = (uint32_t)bmp_vram_real(), g = MEM(0x32334u + 0x2Cu);
    if (!d) return;
    if (cw_dpx && d != cw_dpx) { cw_flip++; cw_tflip = (uint32_t)get_ms_clock(); }
    if (cw_real && r != cw_real) cw_realch++;
    if (cw_gate && !g) cw_g10++;
    cw_dpx = d; cw_real = r; cw_gate = g; cw_n++;
}
/* PC1 (user 09.11. po FX564: „ML overlay se tam kresli, Loading musi mit cerne pozadi pres cele … zakryt vse krome sestaveneho obrazu behem prechodu“):
 * KRYT PRECHODU = izolace palety jako uvodni obrazovka jadra (src/boot_screen.c bs_palette): po dobu krytu je KAZDY index krome naseho textu (vc. 0 = pruhledna)
 * kryci cerna ⇒ nic, co do BMP nakresli ML (overlaye, lisy, ramecky), Canon nebo kdokoli jiny, neni videt a zive LV neprosvita. Text krytu ma vlastni indexy
 * CV_W / CV_G (Canonem nepouzite 0x1C/0x1D, 03604d61 — ML bile texty by jinak zustaly videt); bez izolace (HDMI: paleta kryje jen LCD [jadro HF3], tabulka Canonu
 * jeste prazdna, ML menu) se kresli COLOR_WHITE / GRAY(60) jako driv. Canon paletu pri zmene GUI / restartu LV prepise ⇒ cov_keep (stin indexu 0) izoluje znovu.
 * Konec: nejdriv BMP (nas text pryc), pak paleta Canonu z jeho kopie LCD_Palette[3c+2] (jako boot_screen_end). Po vypinaci nic. */
#define CV_W 0x1C
#define CV_G 0x1D
static volatile int cov_want = 0, cov_iso = 0, cov_rdw = 0;
static volatile uint32_t cov_w = 0, cov_k = 0, cov_n = 0, cov_re = 0, cov_ho_t = 0, cov_ho_n = 0, cov_ho_lv = 0, cov_ho_fb = 0, cov_orph = 0;
static int cov_fg(void) { return cov_iso ? CV_W : COLOR_WHITE; }
static int cov_fg2(void) { return cov_iso ? CV_G : COLOR_GRAY(60); }
/* FX568 [M user: „po kliknuti text bily, pak se v rychlosti vypne a zapne obrazovka a naskoci Loading fialovy + ML overlaye“; log: stin registru beze zmeny
 * (Canon prepsal 0×), text ve druhem bufferu 0 px ⇒ H3 ❌]: PB6 Pause/Resume LV vypne a zapne displej a Canon pri zapnuti nahraje paletu ZE SVE TABULKY
 * LCD_Palette[3c+2] (z ni bere i jadro bmp_on / palette_disable(0)) mimo stin, ktery hlidame ⇒ izolace pryc. Ted po dobu krytu izolovane hodnoty i v teto
 * tabulce (jako pu_hb_pal pro PU_HB) ⇒ kazde znovunacteni nahraje cernou + nas text; originaly Canonu v cov_orig (zmeni-li Canon tabulku za krytu, cov_keep
 * novou hodnotu prevezme jako original); na konci krytu tabulka i registry zpet. Barvy pevne 0xAAYYUUVV (FX566 [M]: paleta GUI 86 nema bilou na indexu 1). */
static uint32_t cov_orig[256];   /* hodnoty Canonu pred izolaci (1 kB .bss) */
static volatile uint32_t cov_tab = 0, cov_dsp = 0;   /* Canon zmenil svou tabulku za krytu (×), prechody displej/LV pauza za krytu (×) */
static uint32_t cov_val(int c) { return c == CV_W ? 0x03EB0000u : c == CV_G ? 0x03930000u : 0x03000000u; }   /* bila Y 235, seda Y 147, kryci cerna (jako intro lvfix) */
static void cov_pal(int iso)
{
    if (((uint32_t)LCD_Palette[0] & 0xF0000000u) != 0xC0000000u) return;   /* tabulka Canonu (registr, -, hodnota) jeste neni (jako jadro bs_palette) */
    for (int c = 0; c < 0x100; c++) {
        if (iso && !cov_iso) cov_orig[c] = (uint32_t)LCD_Palette[3 * c + 2];   /* prvni izolace: originaly Canonu */
        const uint32_t v = iso ? cov_val(c) : cov_orig[c];
        LCD_Palette[3 * c + 2] = (int)v;   /* i tabulka Canonu (znovunacteni po zapnuti displeje / bmp_on nahraje totez) */
        EngDrvOut(LCD_Palette[3 * c], v); EngDrvOut(LCD_Palette[3 * c + 0x300], v);
    }
    cov_k = cov_val(0); cov_w = cov_val(CV_W);
}
static int cov_can(void) { return !PH_HD() && !gui_menu_shown() && ((uint32_t)LCD_Palette[0] & 0xF0000000u) == 0xC0000000u; }
static void cov_set(int iso) { if (iso == cov_iso) return; cov_pal(iso); cov_iso = iso; cov_rdw = 1; if (iso) cov_n++; }   /* zmena barev textu ⇒ cele prekreslit */
extern void kryt_yield(void) __attribute__((weak));   /* KRYT2 (lvfix): sluzba krytu vrati paletu Canonu a ustoupi */
extern int kryt_keylock(void) __attribute__((weak));   /* KRYT2 + KL1 (lvfix): kryt lvfix bezi a polyka klavesy (KRYT2 / uvodni obrazovka / a1c) */
extern int kryt_a1_tgt(void) __attribute__((weak));   /* KRYT2 (lvfix): cil = 1x1 s a1 (ne Centre) */
extern int kryt_og(void) __attribute__((weak));   /* KRYT2 (lvfix) FX682: 5.8K / 5.7K 1.53 s nahledem z RAM — 1 = bude, 1. snimek jeste ne; 0 = nebude; 2 = hotov / FAULT */
static void cov_begin(void) { if (pl_shut || pl_pwr_ev) return; if (&kryt_yield) kryt_yield(); cov_want = 1; if (cov_can()) cov_set(1); }   /* KRYT2: ustup PRED ulozenim originalu (jinak cerne „originaly“) */
static void cov_keep(void)   /* z hlidace Loading (10 ms), pl_gui(1) a pl_tick (10×/s); jen cteni stinu registru + pripadne znovu izolovat */
{
    if (!cov_want || pl_shut || pl_pwr_ev) return;
    if (!cov_can()) { cov_set(0); return; }   /* ML menu / HDMI: paletu Canonu zpet (menu se musi videt) */
    if (!cov_iso) { cov_set(1); return; }
    {   int chg = 0;   /* Canon zapsal do sve tabulky novou paletu (zmena GUI) ⇒ prevzit jako original, znovu izolovat */
        for (int c = 0; c < 0x100; c++) { const uint32_t t = (uint32_t)LCD_Palette[3 * c + 2]; if (t != cov_val(c)) { cov_orig[c] = t; chg = 1; } }
        if (chg) { cov_pal(1); cov_tab++; return; } }
    {   static int ld = -1, lp = -1; const int d = display_is_on() ? 1 : 0, pz = LV_PAUSED ? 1 : 0;   /* zapnuti displeje / konec pauzy LV ⇒ hned znovu (Canon nacita paletu) */
        if ((ld >= 0 && d != ld) || (lp >= 0 && pz != lp)) { cov_pal(1); cov_dsp++; }
        ld = d; lp = pz; }
    const uint32_t v = (uint32_t)shamem_read(LCD_Palette[0]), vw = (uint32_t)shamem_read(LCD_Palette[3 * CV_W]);
    if ((v && v != cov_k) || (vw && vw != cov_w)) { cov_pal(1); cov_re++; }   /* prepsano (Canon / jadro bmp_on ⇒ palette_disable(0)); FX565 [M user: fialovy Loading + ML
                                                                              * overlaye pri navratu]: Canon index 0 = 0 ⇒ podle nej nepoznat, proto i nas CV_W (Canon 03604d61) */
}
static void cov_bmp_on(void) { bmp_on(); if (cov_iso) cov_pal(1); }   /* jadro bmp_on() vraci CELOU paletu Canonu (palette_disable(0)) ⇒ pod krytem hned znovu izolovat */
/* (FX568: hypoteza H3 „text zustal ve druhem bufferu Canonu, flip ho ukaze“ ❌ [M: 0 px u vsech koncu krytu] ⇒ cisteni druheho bufferu odstraneno) */
static void cov_stop(void) { cov_want = 0; if (!pl_shut && !pl_pwr_ev) cov_set(0); }   /* volajici uz nas text smazal (BMP EMPTY / cerna) */
/* F1 (research_2026_11_09_creative86c P2): Loading driv kreslil do idle (= Canon offscreen) a kopiroval idle → real BEZ zamku WinSys ⇒ co Canon mezi nasim
 * fill a kopii slozil do offscreen (dialog 86 / pruhledna okna LV), kopie vynesla na displej. Ted primo do zobrazene BMP (real): cela cerna jen pri prvnim
 * kresleni a pri poskozeni (kontrolni body), podtitul jen svym pruhem, tecky jako driv ⇒ cerna pres cernou neblikne, Canon offscreen nepouzivame.
 * full: 0 = tecky, 1 = cela obrazovka (+ podtitul), 2 = jen pruh podtitulu. Na HDMI ph_fill (x <= 0 / >= 720) pokryje celou sirku plátna. */
static uint32_t xs_real = 0;   /* PC1: zobrazeny buffer pri poslednim celem kresleni — Canon pri restartu LV flipne displej ⇄ offscreen [R + M FX564 CW1: 1 flip / sezeni s prepnutim] */
static int xs_bad(void)
{
    if ((uint32_t)bmp_vram_real() != xs_real) return 1;   /* po flipu je na displeji druhy buffer bez naseho textu ⇒ cele znovu */
    static const short px[8][2] = { { 4, 4 }, { 715, 4 }, { 4, 475 }, { 715, 475 }, { 360, 40 }, { 360, 440 }, { 100, 240 }, { 620, 240 } };
    for (int k = 0; k < 8; k++) if (bmp_getpixel(px[k][0], px[k][1]) != COLOR_BLACK) return 1;
    return 0;
}
static void del_menu_line(int fnt, int y)   /* DLC1: „Press [MENU] to stop deleting“ — tlacitko jako SET u fatalni hlasky (debug.c fatal_set_line) */
{
    /* FX648 [M user FX647: ramecek nebyl videt]: za krytu je kazdy index krome CV_W / CV_G kryci cerna ⇒ ramecek kreslit barvou krytu.
     * UI2 (FX650, user 17.11.: „prijde mi vetsi nez u hlasky fatal error“): ramecek + MENU barvou textu (cov_fg2, sedy kryt) jako u Fatal error (cely radek
     * jednou barvou; driv bily ramecek u sedeho textu), okraj vedle MENU 5 px misto 7 (MENU je o 18 px sirsi nez SET).
     * UI3 (FX651, user 17.11. po FX650: „ubral bych drobet od zhora a zdola“): ramecek o 2 px nizsi nahore i dole (vnitrni 4 px nad / pod textem misto 6). */
    const int wc = cov_fg2(), fk = FONT(FONT_MED, wc, COLOR_BLACK);
    const char *a = "Press ", *k = "MENU", *b = " to stop deleting";
    const int wa = bmp_string_width(fnt, a), wk = bmp_string_width(fnt, k) + 10, wb = bmp_string_width(fnt, b), h = fontspec_height(fnt) + 8;
    const int x = 360 - (wa + wk + wb) / 2;
    bmp_printf(fnt, x, y, "%s", a);
    bmp_draw_rect_chamfer(wc, x + wa - 1, y - 5, wk + 2, h + 2, 2, 0);
    bmp_draw_rect_chamfer(wc, x + wa, y - 4, wk, h, 1, 0);
    bmp_printf(fk, x + wa + 5, y, "%s", k);
    bmp_printf(fnt, x + wa + wk, y, "%s", b);
}
static void xs_draw(int full, uint32_t now)
{
    int f2 = FONT(FONT_MED, cov_fg2(), COLOR_BLACK);   /* PC1: barvy krytu */
    if (full == 1) { BMP_LOCK( bmp_fill(COLOR_BLACK, 0, 0, 720, 480); ) xs_real = (uint32_t)bmp_vram_real(); }
    {   char sb[64]; snprintf(sb, sizeof(sb), "%s", xs_sub); const int err = pl_msg_t && !strcmp(sb, pl_msg);   /* LD4: chybova hlaska bez tecek */
        if (full == 2) BMP_LOCK( bmp_fill(COLOR_BLACK, 0, LD_TXT_Y, 720, fontspec_height(f2)); )
        if (sb[0] && err) { if (full) BMP_LOCK( bmp_printf(f2, 360 - bmp_string_width(f2, sb) / 2, LD_TXT_Y, "%s", sb); ) }
        else if (sb[0]) BMP_LOCK( ld_text(f2, 360, LD_TXT_Y, sb, now, full != 0); ) }   /* LD2: sedy text uprostred; LD4: + animovane tecky */
    ld_spin(LD_SPIN_X, LD_SPIN_Y, cov_fg2(), cov_iso ? CV_G : COLOR_GRAY(40), now);   /* LD2: ikona nacitani dole uprostred (seda) */
    if (full && pl_del_cov && !pl_del_stop && pl_del_n > 1) BMP_LOCK( del_menu_line(f2, LD_TXT_Y + 70); )   /* DLC1 */
}
static void xs_task(void *unused)
{
    char last[64] = "\x01"; uint32_t ls = 0;
    while (xs_on && !pl_shut && !pl_pwr_ev) {   /* pravidlo 1 (audit kryt U5): po vypinaci uz ani kreslit, ani bmp_on (EngDrvOut) — driv smycka bezela dal */
        uint32_t now = (uint32_t)get_ms_clock();
        cw_tick(); cov_keep(); img_tick(now);   /* CW1; PC1; PC2 */
        if (!gui_menu_shown()) {
            if (!bmp_is_on()) { cov_bmp_on(); xs_bmpoff_n++; }
            const int chg = strcmp(last, xs_sub) != 0, rdw = cov_rdw, bad = xs_bad() || rdw; cov_rdw = 0;   /* F1: prekresleni = jen skutecne poskozeni (driv i 1. pruchod a zmena podtitulu) */
            if (bad || chg) { snprintf(last, sizeof(last), "%s", xs_sub); xs_draw(bad ? 1 : 2, now); ls = now; if (bad) xs_rd_n++; }
            else if (now - ls >= 175u) { xs_draw(0, now); ls = now; }   /* jen tecky */
        }
        msleep(10);
    }
    xs_run = 0;
}
static void gl86e_stub(int also_redraw); static void gl86e_arm(void);   /* GL86E (nize u GL86) */
static void xs_start(const char *sub)
{
    snprintf(xs_sub, sizeof(xs_sub), "%s", sub);
    xs_t0 = (uint32_t)get_ms_clock() | 1u;
    if (xs_on) return;
    xs_addr[0] = (uint32_t)&clrscr; xs_addr[1] = (uint32_t)&canon_gui_enable_front_buffer; xs_addr[2] = (uint32_t)&NotifyBox; xs_addr[3] = (uint32_t)&bmp_off;
    for (int i = 0; i < 4; i++) if (i != 1) xs_ret[i] = patch_instruction(xs_addr[i], MEM(xs_addr[i]), 0xE12FFF1Eu, "lvfix: player Loading");
    gl86e_arm();   /* GL86E: enable = stub (drzi se az do konce GUI 86, pri prepnuti klipu uz drzeny) */
    canon_gui_disable_front_buffer(0);
    xs_on = xs_run = 1;
    cov_begin(); cov_rdw = 0;   /* PC1: izolace palety PRED prvnim kreslenim (cela obrazovka okamzite kryci cerna) */
    if (!gui_menu_shown()) xs_draw(1, (uint32_t)get_ms_clock());   /* hned, at neni videt ani jeden snimek mezistavu */
    void *t = task_create("pl_loading", 0x1a, 0x1000, xs_task, 0);
    if ((uint32_t)t < 0x10000u) { xs_run = 0; xs_tfail++; }   /* FX294: uloha nevznikla (FX293 [M] galerie z 1x1: „loading 1“ pri 101/104 ML 21 ⇒ uloha neexistuje) ⇒ xs_stop by cekal 300 ms na nic */
}
/* FX527 CR86 (memory research_2026_11_07_creative86): lvplay otevira gate kompozitoru Canonu — kdy pri GUI 86 mimo menu (dialog Creative picture muze jit do BMP).
 * Misto: 0 xs_stop, 1 pl_gui(0), 2 pl_xm_task navrat, 3 quiet restart. Jen citac + cas (RAM), chovani beze zmeny. */
void canon_gui_enable_front_buffer(int);
static volatile uint32_t pl_fbo[4] = { 0 }, pl_fbo86[4] = { 0 }, pl_fbo86_t[4] = { 0 };
static void pl_fb_enable(int s)
{
    pl_fbo[s]++;
    if (*(volatile int *)0x26574 == 86 && !gui_menu_shown()) { pl_fbo86[s]++; pl_fbo86_t[s] = (uint32_t)get_ms_clock(); }   /* CURRENT_GUI_MODE (= PL_GUIMODE) */
    canon_gui_enable_front_buffer(0);
}
extern volatile uint32_t lvfix_cr86[] __attribute__((weak));   /* FX527: lvfix CR86 (L1/L0/P/M/N, FBW, PL42) */
extern volatile uint32_t lvfix_pz7[] __attribute__((weak));    /* FX527: lvfix PZ7 otisk zdroje kopie zoomu HDMI */
/* PB7 (FX527, user FX526: „klip se po 1–3 s zastavi, zvuk jede, obraz stoji“): otisk OBSAHU dekodovaneho snimku (64 slov v prvnich 2 MB oblasti klipu
 * slotu, nekesovane). Sum senzoru ⇒ dva ruzne snimky nikdy shodne; shodny s predchozim dekodem (jine k) ⇒ obsah klipu / dekodu stoji. */
static uint32_t pb7_n = 0, pb7_same = 0, pb7_run = 0, pb7_max = 0, pb7_maxk = 0, pb7_maxt = 0, pb7_h = 0, pb7_k = 0xFFFFFFFFu, pb7_runk = 0, pb7_runt = 0;
static void pb7_reset(void) { pb7_n = pb7_same = pb7_run = pb7_max = pb7_maxk = pb7_maxt = pb7_h = pb7_runk = pb7_runt = 0; pb7_k = 0xFFFFFFFFu; }
/* GL86 (FX528; user FX526: Creative picture pri prepnuti klipu; CR86 [M FX526/527]: unik L1 3× vzdy ~200 ms po predani Loading pri vstupu do sezeni 3x3 —
 * MLEV_REDRAW pri GUI 86 mimo menu s nepatchnutym canon_gui_enable_front_buffer ⇒ _redraw_do docasne otevre gate a Canon vykresli dialog 86 [K+R]).
 * Start sezeni: xs_stop(0) sundaval patche (enable/clrscr/NotifyBox/bmp_off = bx lr) PRED pl_gui(1) ⇒ prekresleni po prevzeti GUI 86 slo do BMP.
 * Ted: pri predani patche DRZET (uloha Loading konci kvuli tabulce uloh) a sundat az pri odkryti obrazu (1. snimky / galerie / pauza / 3 s), pri pl_gui(0)
 * nebo pri konci sezeni. Po vypinaci nic (patche zustanou jako pri vypnuti za Loading). Paka pl_gl86 rozhodnuta (FX528) ⇒ vzdy drzet
 * (vetev 0 = jako FX527 odstranena pri uklidu 07.11.). */
static volatile int xs_keep = 0, xs_hold = 0; static volatile uint32_t gl86_n = 0, gl86_un = 0, gl86_ms = 0, gl86_t0 = 0;
/* GL86E (08.11.2026; user po FX560: „po PLAY nejdriv nas Loading, pak kdyz se zobrazi obraz, na ms blikne Creative picture; obcas i pri prepinani klipu“).
 * [M] okamzik = odkryti obrazu: GL86 tam sundaval i patch canon_gui_enable_front_buffer, Canon ale dal drzi dialog GUI 86 (= Creative picture) ⇒ jadro
 * _redraw_do (zebra.c: docasne enable + dialog_redraw + idle_kill_flicker) ho na ms vykreslilo pres kompozitor [K + R memory research_2026_11_07_creative86].
 * [K grep 08.11.] gate kompozitoru (WINSYS_BMP_DIRTY_BIT_NEG) nuluje JEN canon_gui_enable_front_buffer, ROM nikdy [R] ⇒ jedno uzke hrdlo pro vsechny volajici.
 * Ted: enable = stub (B do lvplay: jen citac + LR volajiciho a navrat — vola se i z GUI ulohy, pravidlo 4) po CELOU dobu, kdy prehravac drzi GUI 86
 * (od Loading pres odkryti az do pl_gui(0)); sundat az kdyz Canon dialog 86 opravdu skoncil (GUI rezim != 86 a jiny handler dialogu, strop 1 s).
 * Po vypinaci nic (patch zustane; Canon pri vypnuti kresli s gate zavrenym jako pri cisteni snimace, PL27). Pozn.: lvfix CR86 „P“ pozna jen bx lr ⇒ redraw
 * pri drzenem stubu pocita jako L1 (= zablokovany pokus, ne unik). */
static volatile uint32_t gl86e_n[3] = { 0 }, gl86e_lr[4] = { 0 }, gl86e_li = 0, gl86e_t = 0;   /* n: 0 Loading/drzeni xs, 1 GUI 86 po odkryti (= driv blik), 2 jinde */
static volatile int gl86e_pret = -99; static volatile uint32_t gl86e_ins = 0, gl86e_rb = 0, gl86e_try = 0;
static volatile uint32_t gl86e_wait = 0, gl86e_waitmax = 0, gl86e_cap = 0, gl86e_rel = 0, gl86e_h = 0;
static void __attribute__((noinline)) gl86e_stub(int also_redraw)
{
    const uint32_t lr = (uint32_t)__builtin_return_address(0);
    const int k = (xs_on || xs_hold) ? 0 : pl_gui_grab ? 1 : 2;
    (void)also_redraw;
    gl86e_n[k]++;
    if (k) { gl86e_lr[gl86e_li++ & 3u] = lr; gl86e_t = (uint32_t)get_ms_clock(); }
}
static void gl86e_arm(void)   /* patch enable ⇒ B gl86e_stub (ARM, +-32 MB; jinak bx lr jako driv); uz drzeny ⇒ nic; jen mimo vypinac */
{
    xs_addr[1] = (uint32_t)&canon_gui_enable_front_buffer;
    if (xs_ret[1] == 0 || pl_shut) return;
    const uint32_t at = xs_addr[1], to = (uint32_t)&gl86e_stub;
    const int32_t off = ((int32_t)to - (int32_t)(at + 8u)) >> 2;
    gl86e_ins = (!(to & 3u) && off >= -0x800000 && off < 0x800000) ? (0xEA000000u | ((uint32_t)off & 0x00FFFFFFu)) : 0xE12FFF1Eu;
    gl86e_try++;
    xs_ret[1] = gl86e_pret = patch_instruction(at, MEM(at), gl86e_ins, "lvplay: GL86E enable pri GUI 86");
    gl86e_rb = MEM(at);   /* readback (pravidlo 14) */
}
static void gl86e_release(void)   /* enable zpet: jen mimo Loading, po skutecnem konci GUI 86 (pl_gui(0)) nebo pojistkou na konci; po vypinaci nikdy */
{
    if (xs_ret[1] != 0 || xs_on || pl_shut) return;
    unpatch_memory(xs_addr[1]); xs_ret[1] = -1; gl86e_rel++;
}
static void xs_unpatch(void)   /* GL86: drzene patche Loading sundat (gate neotevirat — pri GUI 86 ho drzi pl_gui) */
{
    if (!xs_hold) return;
    for (int i = 0; i < 4; i++) if (xs_ret[i] == 0 && !(i == 1 && pl_gui_grab)) { unpatch_memory(xs_addr[i]); xs_ret[i] = -1; if (i == 1) gl86e_rel++; }   /* GL86E: enable drzi dal */
    xs_hold = 0; gl86_un++; gl86_ms = (uint32_t)get_ms_clock() - gl86_t0;
}
static void xs_stop(int reveal_lv)   /* reveal_lv = 1: zpet na zive LV (konec); 0 = predani prehravaci (on kresli dal) */
{
    if (!xs_on) return;
    xs_on = 0; pw_cov = 0;   /* KRYT2 P3 */
    {   static char t[200]; snprintf(t, sizeof(t), "PH3 Loading \"%s\": %d ms, poskozeni %d, BMP vyp %d, hdmi_code %d, predano %d (F1 primo do real) | PC1 paleta %d, Canon prepsal %d x, tabulka %d x, displej %d x", xs_sub, (int)((uint32_t)get_ms_clock() - xs_t0),
                              (int)xs_rd_n, (int)xs_bmpoff_n, hdmi_code, !reveal_lv, (int)cov_iso, (int)cov_re, (int)cov_tab, (int)cov_dsp); pl_wlog(t); xs_rd_n = xs_bmpoff_n = 0; }
    const uint32_t t0 = (uint32_t)get_ms_clock();   /* FX293 znacky: FX292 [M] pred proudem → xs stop 305–342 ms */
    for (int i = 0; i < 30 && xs_run; i++) msleep(5);
    const uint32_t t1 = (uint32_t)get_ms_clock();
    if (xs_keep && !reveal_lv) { xs_hold = 1; gl86_n++; gl86_t0 = (uint32_t)get_ms_clock(); }   /* GL86: patche drzet do odkryti */
    else for (int i = 0; i < 4; i++) if (xs_ret[i] == 0 && !(i == 1 && pl_gui_grab)) { unpatch_memory(xs_addr[i]); xs_ret[i] = -1; if (i == 1) gl86e_rel++; }   /* GL86E */
    xs_keep = 0;
    const uint32_t t2 = (uint32_t)get_ms_clock();
    if (!xs_hold) pl_fb_enable(0);   /* FX527 CR86; GL86: s drzenymi patchi by enable byl bx lr — gate zavre pl_gui(1) */
    xs_ms[0] = t1 - t0; xs_ms[1] = t2 - t1; xs_ms[2] = (uint32_t)get_ms_clock() - t2;
    if (reveal_lv) {   /* PC1: konec krytu — nejdriv BMP (nas text pryc), pak paleta Canonu */
        if (cov_iso && lv && lv_dispsize == 5 && !gui_menu_shown() && !(lf && lf->x5_geo(0, 0)) && !(&kryt_a1_tgt && !kryt_a1_tgt())) {   /* Centre: a1c cernou neprevezme (FX571 +800 ms) */ bmp_fill(COLOR_BLACK, 0, 0, 720, 480); cov_stop();   /* PC2: jen kdyz a1 jeste nebezi (pojistka) */ cov_ho_t = (uint32_t)get_ms_clock() | 1u; cov_ho_n++; }   /* 1x1: cerna
                                     * predana lvfix a1c (FX296: kryje do zivych snimku a1; pod ui_lock nekryje) — pojistka v cov_tick */
        else { if (cov_iso) bmp_fill(COLOR_EMPTY, 0, 0, 720, 480); cov_stop(); pl_lv_reveal(); }
    }
}
static uint32_t pl_noff = 0;   /* PL87: cil dekodu v nativu = (cy + 1) radku + cx px (1x3: cy 60 ⇒ r. 61, cx 152 ⇒ 266 B — tentyz vztah) */
#define PL_DOFF() (lg->doff())   /* GL5 */
static uint32_t pl_13_doff(void) { return (uint32_t)(pl_13base + (int32_t)pr_xoff); }   /* FX4: klip 1920 @152,60 ⇒ 61·D_PITCH + pr_xoff jako driv */
static uint32_t pl_nat_doff(void) { return pl_noff; }
static uint32_t pl_kelvin(void) { return (pl_inf.wbmode == 9u && pl_inf.kelvin >= 2500u && pl_inf.kelvin <= 10000u) ? pl_inf.kelvin : 5500u; }
/* nacteni klipu c: hlavicky, sken A (+ B .M00), razeni, otevreni souboru. Vola ctecka (nebo sezeni pred startem uloh). */
/* PL6: CACHE INDEXU SNIMKU (ML/DATA/<klip>.IDX): sken A+B trval 1–2 s (B na 96 MHz 1,0–1,3 s) ⇒ podruhe ~10 ms.
 * Klic = velikost .MLV + velikost .M00 + cas souboru. */
#define PLI_MAGIC 0x32494C50u   /* "PLI2" (AU1: + index AUDF; stare PLI1 ⇒ jednou znovu sken) */
static void pl_idx_name(char *o, int n, const char *path) { const char *b = pl_base(path); int l = 0; char nm[16]; while (b[l] && b[l] != '.' && l < 8) { nm[l] = b[l]; l++; } nm[l] = 0; snprintf(o, n, "ML/DATA/%s.IDX", nm); }
/* PL16: ML FIO_ReadFile do KESOVANE pameti umi max 8 kB (jinak ASSERT count <= 8192, PL15 pad pl_dec) ⇒ po kusech */
static int pl_fread(FILE *f, void *dst, uint32_t n)
{
    if ((uint32_t)dst & 0x40000000u) return FIO_ReadFile(f, dst, n);
    uint8_t *d = (uint8_t *)dst; uint32_t got = 0;
    while (got < n) { uint32_t c = n - got > 8192u ? 8192u : n - got; int r = FIO_ReadFile(f, d + got, c); if (r <= 0) break; got += (uint32_t)r; if ((uint32_t)r < c) break; }
    return (int)got;
}
static int pl_idx_load(ser_mlv_t *m)
{
    char fn[40]; pl_idx_name(fn, sizeof(fn), m->path);
    FILE *f = FIO_OpenFile(fn, O_RDONLY | O_SYNC); if (!f) return 0;
    uint32_t h[6]; int ok = FIO_ReadFile(f, h, sizeof(h)) == (int)sizeof(h) && h[0] == PLI_MAGIC && h[1] == m->size && h[2] == m->span && h[3] == m->ts && h[4] > 0u && h[4] <= PV_N;
    if (ok) { uint32_t n = h[4];
        ok = pl_fread(f, pv_off, n * 4u) == (int)(n * 4u) && pl_fread(f, pv_sz, n * 4u) == (int)(n * 4u) && pl_fread(f, pv_fr, n * 4u) == (int)(n * 4u) && pl_fread(f, pv_fi, n) == (int)n;
        if (ok) pv_n = n;
        if (ok && h[5] && au_off) {   /* AU1: [au_n, au_bsz, au_t0_us, 0] + au_off[au_n] + au_fi[au_n] */
            uint32_t a[4]; ok = h[5] <= AU_N && pl_fread(f, a, 16) == 16 && a[0] == h[5] && pl_fread(f, au_off, a[0] * 4u) == (int)(a[0] * 4u) && pl_fread(f, au_fi, a[0]) == (int)a[0];
            if (ok) { au_n = a[0]; au_bsz = a[1]; au_t0_us = (int32_t)a[2]; } else { au_idx_reset(); pv_n = 0; } } }
    FIO_CloseFile(f);
    if (!ok) pv_n = 0;
    return ok;
}
static void pl_idx_save(ser_mlv_t *m)
{
    char fn[40]; pl_idx_name(fn, sizeof(fn), m->path);
    FIO_CreateDirectory("ML/DATA");
    FILE *f = FIO_CreateFile(fn); if (!f) return;
    uint32_t h[6] = { PLI_MAGIC, m->size, m->span, m->ts, pv_n, au_n };
    FIO_WriteFile(f, h, sizeof(h)); FIO_WriteFile(f, pv_off, pv_n * 4u); FIO_WriteFile(f, pv_sz, pv_n * 4u); FIO_WriteFile(f, pv_fr, pv_n * 4u); FIO_WriteFile(f, pv_fi, pv_n);
    if (au_n) { uint32_t a[4] = { au_n, au_bsz, (uint32_t)au_t0_us, 0 }; FIO_WriteFile(f, a, 16); FIO_WriteFile(f, au_off, au_n * 4u); FIO_WriteFile(f, au_fi, au_n); }   /* AU1 */
    FIO_CloseFile(f);
}
static void pl_merge(uint32_t na);
/* BPP1 (16.10.2026): klipy se snizenym signalem (crop_rec Bit depth 12/10/9/8 = white 6000/2840/2550/2250, ML lossless 12…8 b = white 5586…2269)
 * dekoduje HW jako 14 b ⇒ nahled o 2–6 EV tmavsi. ISO push C0F42744 (ML lv-img-engio ISO_PUSH_REGISTER_D5: cele EV na kanal, za odbockou RAW —
 * stejny registr kompenzuje crop_rec za REC 0x02/04/05/06) = round(log2((16200 − black) / (white − black))). 14b klip ⇒ 0 ⇒ zadny zapis. */
static volatile uint32_t pl_push = 0, pl_push_w = 0, pl_push_n = 0, pl_push_re = 0, pl_push_pre = 0;
static volatile uint32_t pl_push_spn = 0, pl_push_spfix = 0;   /* FX355: zapisy ISO push v CBR_VSYNC_SETPARAM / z toho registr jiny (Canon prepsal) */
/* FX194: ISO push vzdy (paka pl_push_on rozhodnuta, 0 = bez push odstraneno pri uklidu 07.11.) */
static volatile uint32_t pl_push_stop = 0;   /* FX197 R2: 1 = sezeni konci (pred stream_end / restartem LV) ⇒ zadny dalsi zapis z ticku */
static uint32_t pl_push_of(uint32_t black, uint32_t white)
{
    if (white <= black + 16u || white >= 15000u || black >= 4096u) return 0;
    uint32_t r16 = (16200u - black) * 16u / (white - black), n = 0;   /* 16 × pomer */
    while (n < 7u && r16 >= (23u << n)) n++;   /* 23/16 ≈ √2 ⇒ zaokrouhleni log2 */
    return n;
}
static void pl_push_tick(void)   /* z pl_tick (rl_task lvfix 10×/s, ne z haku GUI) */
{
    if (pl_push_stop) return;   /* FX197 R2: obnova probehla synchronne v pl_push_end; restart LV vraci registr Canonu */
    uint32_t want = (pl_streaming && pl_mode == 0 && lv && !RECORDING) ? pl_push : 0u;   /* BPN1: v galerii nikdy ([M] fx580 P01: galerie +6 EV po 8b klipu) */
    want = want | (want << 8) | (want << 16) | (want << 24);
    if (want == pl_push_w) { if (want && (uint32_t)shamem_read(0xC0F42744u) != want) { EngDrvOutLV(0xC0F42744u, want); pl_push_re++; } return; }
    if (!pl_push_w) pl_push_pre = (uint32_t)shamem_read(0xC0F42744u);
    EngDrvOutLV(0xC0F42744u, want ? want : pl_push_pre); pl_push_w = want; pl_push_n++;
}
static void pl_push_end(void)   /* FX197 R2: pred stream_end — puvodni hodnota (jednou), pak uz nic (Canon pri restartu LV nastavi svou) */
{
    pl_push_stop = 1;
    if (pl_push_w && !pl_pwr_ev) { EngDrvOutLV(0xC0F42744u, pl_push_pre); pl_push_w = 0; pl_push_n++; }   /* RV1 (B1): po vypinaci nic */
}
static volatile int32_t pl_last_nb = -5;   /* PB10: VIDF v .M00 posledniho sezeni */
static volatile uint32_t sd_wd_n = 0, sd_wd_t = 0;   /* PB11: hlidac zamku ovladace SD (sd_watchdog u pl_tick) */
static int pl_load(int c)
{
    pl_loading = 1; snprintf(pl_ph, sizeof(pl_ph), "reading clip...");
    for (int q = 0; q < 2; q++) { if (pl_f[q]) { FIO_CloseFile(pl_f[q]); pl_f[q] = 0; } rd_mode[q] = 0; rd_dead[q] = 0; }
    pv_n = 0;
    if (c < 0 || c >= ser_nmlv) { pl_loading = 0; return 0; }
    ser_mlv_t *m = &ser_mlv[c]; pr_m = m; pl_cur_clip = c; pl_menu_sel = c;
    uint32_t t0 = (uint32_t)get_ms_clock();
    if (!pl_head(m)) { PL_MSG("%s: cannot read header", pl_base(m->path)); pl_loading = 0; return 0; }
    if (pl_streaming && pl_p5_ok()) {   /* P5: 1x1 klip jineho presetu / 1x1 klip v 1x3 / 3x3 / 1x3 nebo 3x3 klip v 1x1 sezeni ⇒ konec sezeni, prepnout, znovu */
        const int t = pl_tgt_of(m), nt = pl_tgt_now((uint32_t)shamem_read(0xC0F06804u));
        if (t && t != nt && ((t & 0xFF) == 4 || lg->kind == LVM_X5) && pl_xm_can(t) && !pl_p5_again(t)) {
            pl_relaunch = c; pl_rl_tgt = t; pl_p5_rel++; xs_start("Loading clip"); pl_quit = 1;   /* LD3/LD4: obecny text */   /* FX278: cil restartu */
            SP("P5 KLIP %s %dx%d RAW %d ⇒ RESTART sezeni v cili %x (ted %x)\n", m->path, m->xr, m->yr, (int)pl_inf.rw, (unsigned)t, (unsigned)nt); pl_loading = 0; return 0; } }
    if (lg->kind != LVM_X5 && !pl_fmt_ok(m) && pl_streaming && pl_kind_of(m) && pl_kind_of(m) != lg->kind && pl_xm_can(pl_kind_of(m))) {   /* PX1: jiny rezim ⇒ konec sezeni, prepnout LV, znovu; PLAY1: z 1x1 ne */
        pl_relaunch = c; xs_start("Loading clip"); pl_quit = 1; SP("PX1 KLIP %s typ %d ⇒ RESTART sezeni v jinem rezimu\n", m->path, pl_kind_of(m)); pl_loading = 0; return 0; }
    if (pl_fmt_ok(m) && pl_streaming && pl_kind_of(m) == LVM_13 && lg->kind == LVM_13) {   /* PLAY54: pojistka smycky — 2. restart PX8 tehoz klipu 2.39 / 2.35 = klic nepotvrzen */
        const int g = pl_geo_of(m), gn = pl_geo_now();
        if ((g == 1 || g == 2) && g != gn && pl_g13_rlc == c) pl_g13_miss("PX8 znovu tyz klip", g, gn);
        if (pl_geo_of(m) == pl_geo_now()) pl_g13_rlc = -1; }
    if (pl_fmt_ok(m) && pl_streaming && pl_kind_of(m) == LVM_13 && lg->kind == LVM_13 && pl_geo_of(m) != pl_geo_now() && pl_xm_can(pl_tgt13(pl_geo_of(m)))) {   /* PX8 (lg 1x3 ⇒ PLAY1 nedotceno); PLAY54: cil s klicem 2.39 / 2.35 */
        pl_g13_rlc = (pl_geo_of(m) == 1 || pl_geo_of(m) == 2) ? c : -1;
        pl_relaunch = c; xs_start("Loading clip"); pl_quit = 1;
        SP("PX8 KLIP %s %dx%d trida %d, LV %d ⇒ RESTART sezeni s geometrii klipu\n", m->path, m->xr, m->yr, pl_geo_of(m), pl_geo_now()); pl_loading = 0; return 0; }
    if (pl_fmt_ok(m) && pl_streaming && lg->kind == LVM_NAT && pl_kind_of(m) == LVM_NAT && pl_c169() && !pl_c169_fit(m) && pl_xm_can(2)) {   /* C169: klip mimo pas orezu */
        pl_relaunch = c; xs_start("Loading clip"); pl_quit = 1;
        SP("C169 KLIP %s %dx%d crop y %d mimo pas 3x3 16:9 ⇒ RESTART sezeni v nativu 3:2\n", m->path, m->xr, m->yr, (int)pl_inf.cy); pl_loading = 0; return 0; }
    if (pl_fmt_ok(m) && pl_streaming && lg->kind == LVM_NAT && pl_kind_of(m) == LVM_NAT && !pl_c169() && pl_c169_can() && pl_c169_fit(m) && pl_xm_can(2)) {   /* C169: klip 16:9 bez orezu */
        pl_relaunch = c; xs_start("Loading clip"); pl_quit = 1;
        SP("C169 KLIP %s %dx%d crop y %d v pasu 3x3 16:9 ⇒ RESTART sezeni s orezem\n", m->path, m->xr, m->yr, (int)pl_inf.cy); pl_loading = 0; return 0; }
    if (!pl_fmt_ok(m)) { if (pl_af(m)) PL_MSG("%s: 5.7K 1.53 clip - plays in 1080p LiveView only", pl_base(m->path));   /* AF1: sem jen kdyz prepnuti do nativu nejde */
        else if (pl_fullres(m)) PL_MSG("%s: %dx%d - playback not supported yet", pl_base(m->path), m->xr, m->yr);   /* OG3; AF1: 5.7K 1.53 hraje (nativ), sem jen 5.8K */
        else if (lg->kind == LVM_X5) { if (pl_tall(m)) PL_MSG("%s: 1x3 clip - play it in 1x3 LiveView", pl_base(m->path));   /* PLAY1 */
            else if (pl_x5_why == 3) PL_MSG("%s: %dx%d - set Crop mood to this size (now %dx%d)", pl_base(m->path), m->xr, m->yr, &mlvl_rx ? mlvl_rx : 0, &mlvl_ry ? mlvl_ry : 0);
            else PL_MSG("%s: %dx%d (raw %dx%d) - other 1x1 mode (now %dx%d)", pl_base(m->path), m->xr, m->yr, (int)pl_inf.rw, (int)pl_inf.rh, (int)pl_x5g[2], (int)pl_x5g[1]);
            SP("PLAY1 KLIP NEPASUJE (duvod %d) %s: %dx%d @%d,%d bpp %d RAW %dx%d roztec %d | zivy RAW %dx%d roztec %d dosah %d | ramecek rezimu %dx%d @%d,%d\n", pl_x5_why, m->path, m->xr, m->yr, pl_inf.cx, pl_inf.cy, (int)pl_inf.bpp, (int)pl_inf.rw, (int)pl_inf.rh, (int)pl_inf.rp,
               (int)pl_x5g[2], (int)pl_x5g[1], (int)pl_x5g[0], (int)pl_x5g[4], &mlvl_rx ? mlvl_rx : -1, &mlvl_ry ? mlvl_ry : -1, &mlvl_sx ? mlvl_sx : -1, &mlvl_sy ? mlvl_sy : -1); }
        else if (!pl_tall(m) && pl_inf.rw >= 3000u && pl_ext() && !pl_p5_ok()) PL_MSG("%s: 1x1 clip - HDMI 1x1 off, use LCD", pl_base(m->path));   /* PH5: lvfix_x5h 0 (paka / pojistka / radek INFO) */
        else if (!pl_tall(m) && pl_inf.rw >= 3000u && pl_p5_ok() && (pl_inf.vcls & 0x20u) && crop_mood_p11_find((int)m->xr, (int)m->yr, (int)pl_inf.rw) < 0) PL_MSG("%s: %dx%d - no 1x1 playback yet", pl_base(m->path), m->xr, m->yr);   /* PH5: preset bez sady pro tento vystup (P5X0 FX649: X0 na HDMI — X0 Full nema geometrii X5H) */
        else if (!pl_tall(m) && (m->xr > 2080u || pl_inf.rw >= 3000u)) PL_MSG("%s: 1x1 clip - play it in its Crop mood 1x1 mode", pl_base(m->path));   /* PLAY1; FX510: + RAW x5 (sirka >= 3000) = 1x1 i pro 2K 1920 [M FX509 M06-1847 1920x1080 @824,438] */
        else if (pl_nat && pl_tall(m)) PL_MSG("%s: 1x3 clip - play it in 1x3 LiveView", pl_base(m->path));
        else if (pl_nat) PL_MSG("%s: %dx%d @%d,%d does not fit 1080p LiveView", pl_base(m->path), m->xr, m->yr, pl_inf.cx, pl_inf.cy);
        else PL_MSG("%s: %dx%d not supported (1x3 LJ92 only)", pl_base(m->path), m->xr, m->yr);
        SP("ODMITNUTO %s: %dx%d @%d,%d bpp %d typ %d geo %d tall %d full %d | lg %d nat %d hdmi %d\n", pl_base(m->path), (int)m->xr, (int)m->yr, (int)pl_inf.cx, (int)pl_inf.cy,
           (int)pl_inf.bpp, pl_kind_of(m), pl_geo_of(m), pl_tall(m), pl_fullres(m), (int)lg->kind, (int)pl_nat, (int)hdmi_code);   /* FX508 (FX507: HLASKA urizla pl_msg[64], bez tridy) */
        pl_loading = 0; return 0; }
    const int og = pl_nat && pl_og(m); uint32_t og_h0 = 0, og_s0 = 0;   /* PL58D: 5.8K v nativu */
    if (pl_nat && og != pl_og_ses) {   /* sezeni 5.8K ma rozteč slotu 10 122 B, 2 zdroje 23 MiB a kompakt; jiny klip v nem (a 5.8K v jinem sezeni) ⇒ restart sezeni (jako AF1) */
        SP("PL58D KLIP %s %dx%d: klip 5.8K %d, sezeni 5.8K %d ⇒ %s\n", pl_base(m->path), m->xr, m->yr, og, pl_og_ses, pl_streaming && pl_af_rlc != c ? "RESTART sezeni" : "NEHRAJE");
        if (pl_streaming && pl_af_rlc != c) { pl_af_rlc = c; pl_relaunch = c; xs_start("Loading clip"); pl_quit = 1; pl_loading = 0; return 0; }   /* LD3: obecny text */
        PL_MSG("%s: not enough player memory", pl_base(m->path)); pl_loading = 0; return 0; }
    if (og) {
        uint32_t P = 0; const uint32_t Hn = lf->nat_H() ? lf->nat_H() : 1288u, need = pl_og_geo(m, Hn, &P, &og_h0, &og_s0);
        if (need > pl_ring_sz || P != pl_pitch || Hn + 62u > pl_ogc_rows || !pl_ogc[0] || !pl_ogc[1]) {   /* nikdy dekod / kopie mimo slot ani kompakt (DEAD_END 14); zdroje 5.8K zajistuje pl_og_ses */
            SP("PL58D KLIP %s: potreba %d B slotu roztec %d, %d r. kompaktu (sezeni %d B, roztec %d, %d r.) ⇒ NEHRAJE\n", pl_base(m->path), (int)need, (int)P, (int)(Hn + 62u),
               (int)pl_ring_sz, (int)pl_pitch, (int)pl_ogc_rows);
            PL_MSG("%s: not enough player memory", pl_base(m->path)); pl_loading = 0; return 0; }
        pl_af_rlc = -1; pl_og_s0 = og_s0;
    }
    const int af = pl_nat && pl_af(m); int af_top = 0, af_r0 = 0;   /* AF1: 5.7K 1.53 v nativu */
    if (af) {
        const uint32_t Hn = lf->nat_H() ? lf->nat_H() : 1288u, need = (uint32_t)pl_af_geo(m, Hn, &af_top, &af_r0);
        if (need > pl_rb_rows || !pl_af_ses) {   /* B_PLAY §7 PAST: AF snimek nikdy do mensiho slotu / zdroje (sezeni AF = zdroj PL_SBSZ_X5; zapis mimo alokaci = DEAD_END 14) */
            SP("AF1 KLIP %s %dx%d @%d,%d: potreba %d r. slotu (sezeni %d r., sloty AF %d, zdroj %d B) ⇒ %s\n", pl_base(m->path), m->xr, m->yr, (int)pl_inf.cx, (int)pl_inf.cy,
               (int)need, (int)pl_rb_rows, pl_af_ses, (int)pl_sbsz, pl_streaming && pl_af_rlc != c ? "RESTART sezeni se slotem AF" : "NEHRAJE");
            if (pl_streaming && pl_af_rlc != c) { pl_af_rlc = c; pl_relaunch = c; xs_start("Loading clip"); pl_quit = 1; pl_loading = 0; return 0; }   /* LD3: obecny text */
            PL_MSG("%s: not enough player memory", pl_base(m->path)); pl_loading = 0; return 0; }
        pl_af_rlc = -1;
    }
    pl_W = m->xr; pl_H = m->yr;
    pl_noff = og ? og_h0 * pl_pitch : (uint32_t)(af ? af_r0 : (int)pl_inf.cy + 1) * D_PITCH + pl_inf.cx / 8u * 14u;   /* AF1: radek klipu R0 (pl_af_geo); PL58D: klip od radku h0, sloupec 0 */
    if (og) SP("PL58D 5.8K v nativu: %s %dx%d @%d,%d, roztec %d, klip od radku slotu %d, radek 0 IN-A ve slotu +%d B, slot %d B, kompakt 2 x %d r., H %d\n", pl_base(m->path), m->xr, m->yr,
               (int)pl_inf.cx, (int)pl_inf.cy, (int)pl_pitch, (int)og_h0, (int)og_s0, (int)pl_ring_sz, (int)pl_ogc_rows, (int)lf->nat_H());
    pl_13base = (int32_t)pl_noff - 266; pl_dec_n = m->yr / 3u;   /* FX4 */
    if (!pl_nat) SP("1x3 umisteni %s: %dx%d crop %d,%d ⇒ offset %d (+pr_xoff %d − 266)\n", pl_base(m->path), m->xr, m->yr, pl_inf.cx, pl_inf.cy, (int)(pl_13base + (int32_t)pr_xoff), (int)pr_xoff);
    if (pl_nat) SP("NATIV umisteni %s: crop %d,%d ⇒ radek %d, x %d B (offset %d)\n", pl_base(m->path), pl_inf.cx, pl_inf.cy, pl_inf.cy + 1, pl_inf.cx / 8 * 14, (int)pl_noff);
    if (lg->kind == LVM_X5) SP("PLAY1 umisteni %s: %dx%d crop %d,%d RAW %dx%d ⇒ radek RAW %d (slot %d), x %d B, offset %d, ps.show +%d (roztec %d)\n", pl_base(m->path), m->xr, m->yr, pl_inf.cx, pl_inf.cy,
                               (int)pl_inf.rw, (int)pl_inf.rh, pl_inf.cy, (int)(pl_inf.cy + pl_x5g[3]), pl_inf.cx / 8 * 14, (int)pl_x5_doff(), (int)pl_x5_show(), (int)pl_x5g[0]);
    pl_dec_clip = af;   /* DC2: v nativu RD kazdy 3. radek; od AF1 jen klip 5.7K 1.53 (1x3 klipy, ktere se vejdou do 1x3, hraji v 1x3 — lg_nat_fits) */
    if (pl_dec_clip) {
        pl_dec_top = af_top;   /* LICHY: Shrek r. k nese fazi raw r. k−1 (pl_af_geo) */
        pl_dec_row0 = af_r0 - 3 * af_top;
        pl_dec_y0 = -1;   /* pruhy BMP dopocita pl_dec_tick (mapovani galerie) */
        SP("DC2 AF1 5.7K 1.53 v nativu: H %d, LCD = radky IN-A %d..%d, obraz = radky IN-A %d..%d, klip od radku slotu %d (cy + 1 = %d), ctecka od radku %d krok 3 | slot %d r., zdroj %d B, kruh %d\n",
           (int)lf->nat_H(), gn_row(0), gn_row(480), pl_dec_top, pl_dec_top + (int)pl_dec_n - 1, af_r0, (int)pl_inf.cy + 1, pl_dec_row0, (int)pl_rb_rows, (int)pl_sbsz, (int)pl_nring);
    }
    snprintf(pr_path[0], sizeof(pr_path[0]), "%s", m->path);
    snprintf(pr_path[1], sizeof(pr_path[1]), "%s", m->path); pr_path[1][0] = 'B'; { int l = strlen(pr_path[1]); pr_path[1][l - 3] = 'M'; pr_path[1][l - 2] = '0'; pr_path[1][l - 1] = '0'; }
    { uint32_t sz; m->span = (FIO_GetFileSize(pr_path[1], &sz) == 0) ? sz : 0; }
    au_idx_reset();   /* AU1 */
    int na = 0, nb = -5, cached = pl_idx_load(m);
    if (cached) { for (uint32_t i = 0; i < pv_n; i++) { if (pv_fi[i]) nb = nb < 0 ? 1 : nb + 1; else na++; } if (!m->span) nb = -5; }
    else na = pl_scan_f(m->path, m->size, 0);
    uint32_t t1 = (uint32_t)get_ms_clock();
    if (!cached && m->span) { sd_regs_sp("pred skenem B"); nb = pl_scan_f(pr_path[1], m->span, 1); sd_regs_sp("po skenu B"); SP("SD odemceni priznaku: %d (posledni 38=%x 4c=%x 50=%x)\n", (int)sd_clr, (unsigned)sd_f38, (unsigned)sd_f4c, (unsigned)sd_f50); }
    if (nb <= 0) pr_path[1][0] = 0;
    pl_last_nb = nb;   /* PB10: pro tapi (SD cast klipu) */
    if (!cached && au_n && au_sc_fnmin != 0xFFFFFFFFu && au_sc_frmin != 0xFFFFFFFFu && au_rate) {   /* AU1: posun zvuku z timestampu MLV (us od startu zaznamu) */
        uint64_t ta = ((uint64_t)au_sc_tsa[1] << 32) | au_sc_tsa[0], tv = ((uint64_t)au_sc_tsv[1] << 32) | au_sc_tsv[0];
        int64_t d = (int64_t)ta - (int64_t)tv - (int64_t)au_sc_fnmin * 1000000 * (int64_t)au_bsz / ((int64_t)au_rate * (au_ch ? au_ch : 1u) * (au_bits ? au_bits / 8u : 2u));
        au_t0_us = (d > 2000000 || d < -2000000) ? 0 : (int32_t)d;
        SP("ZVUK casy: AUDF %d ts %d us, VIDF %d ts %d us ⇒ posun %d us%s\n", (int)au_sc_fnmin, (int)ta, (int)au_sc_frmin, (int)tv, (int)d, au_t0_us != (int32_t)d ? " (MIMO ±2 s ⇒ 0)" : "");
    }
    if (!cached) { pl_merge((uint32_t)(na > 0 ? na : 0)); if (pv_n && (!m->span || !pl_scan_err[1] || pl_scan_err[1] == 4u) && (!pl_scan_err[0] || pl_scan_err[0] == 4u)) pl_idx_save(m); }
    SP("INDEX: %s (%d ms)\n", cached ? "z cache ML/DATA" : "sken + ulozeno", (int)((uint32_t)get_ms_clock() - t0));
    uint32_t gaps = 0; for (uint32_t i = 1; i < pv_n; i++) if (pv_fr[i] != pv_fr[i - 1] + 1u) gaps++;
    SP("KLIP %s %dx%d vcls %x bpp %d black %d white %d | fps %d/%d | ISO %d cas %d us | DISO %d %d | %d mm f/%d.%d %s | WB rezim %d %d K | %04d-%02d-%02d %02d:%02d\n",
       m->path, m->xr, m->yr, (unsigned)pl_inf.vcls, (int)pl_inf.bpp, (int)pl_inf.black, (int)pl_inf.white, (int)pl_inf.fpsn, (int)pl_inf.fpsd, (int)pl_inf.iso, (int)pl_inf.shut_us, (int)pl_inf.diso, (int)pl_inf.disov,
       (int)pl_inf.focal, (int)(pl_inf.apert / 100u), (int)((pl_inf.apert / 10u) % 10u), pl_inf.lens, (int)pl_inf.wbmode, (int)pl_inf.kelvin, pl_inf.y, pl_inf.mo, pl_inf.d, pl_inf.h, pl_inf.mi);
    pl_push = pl_push_of(pl_inf.black, pl_inf.white);   /* BPP1 */
    SP("BPP1 jas klipu: white %d black %d => ISO push %d EV (C0F42744 %x, zapisu %d, obnov %d)\n", (int)pl_inf.white, (int)pl_inf.black, (int)pl_push,
       (unsigned)shamem_read(0xC0F42744u), (int)pl_push_n, (int)pl_push_re);
    SP("SKEN A: %d VIDF (%d ms, chyba %d navrat %d @%x) | B %s: %d VIDF (%d ms, chyba %d navrat %d @%x z %x) | celkem %d, snimky %d..%d, mezer %d\n",
       na, (int)(t1 - t0), (int)pl_scan_err[0], pl_scan_r[0], (unsigned)pl_scan_off[0], m->span ? "M00" : "-", nb, (int)((uint32_t)get_ms_clock() - t1), (int)pl_scan_err[1], pl_scan_r[1],
       (unsigned)pl_scan_off[1], (unsigned)m->span, (int)pv_n, (int)(pv_n ? pv_fr[0] : 0), (int)(pv_n ? pv_fr[pv_n - 1] : 0), (int)gaps);
    {   uint32_t miss = 0; for (uint32_t i = 0; i < au_n; i++) if (au_off[i] == AU_NONE) miss++;   /* AU1 */
        SP("ZVUK klip: WAVI fmt %d, %d kan., %d Hz, %d bit | AUDF %d (sken %d, blok %d B, jina vel. %d, mimo %d, chybi %d) | posun %d us | %s\n", (int)au_fmt, (int)au_ch, (int)au_rate, (int)au_bits,
           (int)au_n, (int)au_sc_n, (int)au_bsz, (int)au_sc_bad, (int)au_sc_out, (int)miss, (int)au_t0_us, au_clip_ok() ? "PREHRAJE" : "bez zvuku"); }
    if (m->span && nb <= 0 && m->span >= (1u << 20)) PL_MSG("SD (.M00) unreadable - CF frames only");   /* PL89: .M00 bez snimku (jen hlavicka, M04-1950: 512 B) neni chyba */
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
static int pl_hfr(void) { return pl_inf.fpsd && (uint64_t)pl_inf.fpsn * 1000u > 30500ull * pl_inf.fpsd; }   /* HFR2: klip > 30,5 sn/s */
static int pl_slow_on(void) { return pl_slow && pl_rt && pl_hfr(); }   /* HFR2: hodiny prehravace 24000/1001 misto fps klipu */
static uint32_t pl_fr_ms(uint32_t dfr) { return (uint32_t)((uint64_t)dfr * 1000u * pl_inf.fpsd / (pl_inf.fpsn ? pl_inf.fpsn : 24000u)); }
static void pl_seek(int32_t k, int pause) { if (!pv_n) return; if (k < 0) k = 0; if (k >= (int32_t)pv_n) k = (int32_t)pv_n - 1; pl_pause = pause; pl_gen++; pl_seek_k = k; }
/* PL4: SPOLECNY POOL 3 ZDROJOVYCH BUFFERU pro obe ctecky (max 2 na kartu) + dekoder = ridici uloha.
 * PL3 (P00): 1 buffer na kartu ⇒ CF cetla dalsi snimek az po dekodu predchoziho (44 + 50 ms) ⇒ ~10 sn/s z CF; displej 8,3 sn/s.
 * Ted dekoder pri dekodu drzi 1 buffer, ctecky plni zbyle 2 ⇒ dekoder (50 ms) neceka. Pamet +4,25 MB (3 × 4,75 MB misto 2 × 5 MB). */
#define PL_NSB 3
#define PL_SBSZ_13 (4864u * 1024u)
#define PL_SBSZ_OG (23552u * 1024u)   /* PL58D: 23 MiB — snimek 5.8K 20,6–22,9 MB [M] (R5800 1. VIDF 21 376 960 B); vetsi = „prilis velky“ (preskocen) */
#define PL_SBSZ_X5 (7424u * 1024u)   /* PLAY1: 3.3K 16:9 VIDF ~5,9 MB (0,98 B/px [M 5.7K]), sum az ~7 MB.
 * FX531 [M]: 3 × 11 MB = vetsi snimky se nacetly („prilis velkych“ 0), ale HW dekoder na nich hlasi chybu (dec_mask ≠ 0 ⇒ −100; M07-0010 42 chyb,
 * plynulost 11,6 → 9,1 sn/s) ⇒ zpet 7,25 MB (preskoceni je levnejsi nez chybny dekod). Mez vstupu dekoderu = TODO v1.1. */
static uint32_t pl_sbsz = PL_SBSZ_13, pl_pitch = D_PITCH, pl_nring = 3u, pl_nsb = PL_NSB;   /* PL58D: pl_nsb = zdroju pouzitelnych ctecka (5.8K 2) */   /* PLAY1: 1x3/nativ beze zmeny (4,75 MB, 3640, 3 sloty); 1x1 x5: 7,25 MB, roztec RAW, 2 sloty */
#define PL_SBSZ pl_sbsz
static uint8_t *pl_sb[PL_NSB]; static volatile uint32_t pl_bst[PL_NSB], pl_bk[PL_NSB], pl_bg[PL_NSB]; static volatile int pl_bfi[PL_NSB];
/* PB1 (08.10., user: „vyzkum rychlosti prehravani, u 5.7K lepsi snimky“) — HLIDAC casove osy: 5.7K CF dekod 49 ms (strop ~20 sn/s),
 * ale zobrazeno 16,3 sn/s ⇒ ~12 ms/snimek mimo HW dekod. Kde: rezie volani dec_live (tt − hw), cekani dekoderu na buffer (wait),
 * stari bufferu (age), zahozene stare / predcasne. 48 po sobe jdoucich dekodu (od 30. v realnem case) + 48 cteni, souhrn. Chovani beze zmeny. */
#define TL_N 48
static volatile uint32_t pl_bt[PL_NSB];   /* cas, kdy ctecka buffer dokoncila */
static uint16_t tl_k[TL_N], tl_ck[TL_N], tl_w[TL_N], tl_tt[TL_N], tl_hw[TL_N], tl_age[TL_N], tl_fl[TL_N]; static uint32_t tl_t[TL_N], tl_n = 0;
static uint16_t tr_k[TL_N], tr_dt[TL_N], tr_ck[TL_N]; static uint8_t tr_fi[TL_N]; static uint32_t tr_t[TL_N]; static volatile uint32_t tr_n = 0;
static uint32_t tl_wsum = 0, tl_ovsum = 0, tl_cnt = 0; static volatile uint32_t tl_ok0 = 0;   /* pr_ok pri startu klipu */   /* stav 0 volny, 1 plni se, 2 plny, 3 dekoduje */
static uint8_t tl_lk[TL_N], tl_lkm[TL_N]; static uint32_t tl_lksum = 0, tl_lkus = 0;   /* FX67: pokusu TryLock a ms v nem (lf->dec_diag) */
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
    int32_t el = (int32_t)(now - pl_t_base) + (int32_t)lead; if (el < 0) el = 0;   /* PL33: nikdy zaporne */
    const int sl = pl_slow_on();   /* HFR2 */
    const uint32_t cn = sl ? 24000u : pl_inf.fpsn, cd = sl ? 1001u : pl_inf.fpsd;
    uint32_t tf = pl_fr_base + (uint32_t)((uint64_t)(uint32_t)el * cn / ((uint64_t)cd * 1000u));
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
        if (pl_card_cnt(fi) < 2) { uint32_t st = cli(); for (int q = 0; q < (int)pl_nsb; q++) if (pl_bst[q] == 0u) { b = q; pl_bst[q] = 1u; pl_bfi[q] = fi; break; } sei(st); }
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
        pl_bt[b] = (uint32_t)get_ms_clock();   /* PB1 */
        if (PL_DBGKIT && pl_rt && !pl_pause && pr_ok - tl_ok0 >= 30u && tr_n < TL_N) { uint32_t q = tr_n++; tr_k[q] = (uint16_t)base; tr_dt[q] = (uint16_t)dt; tr_fi[q] = (uint8_t)fi; tr_t[q] = t0 - pl_t_start; tr_ck[q] = (uint16_t)pl_clock_k(0); }
        pl_bk[b] = (uint32_t)base; pl_bg[b] = g; pl_bst[b] = 2u; rd_pos[fi] = base; rd_pgen[fi] = g;
    }
    if (pl_f[fi]) { FIO_CloseFile(pl_f[fi]); pl_f[fi] = 0; }   /* PL30: soubory zustavaly otevrene i po konci prehravani */
    rd_idle[fi] = 1; rd_live[fi] = 0;
}
/* ═══ PL15 GALERIE NAHLEDU: nahledy se skladaji do RAW platna (1920×2340, 14 bit) v jednom slotu kruhu a jdou stejnou HW cestou
 * jako video ⇒ barevne, s desqueeze, ramecek vyberu vzdy sedi. Mrizka 3×2, bunka 640×1170 px, nahled 600×1100 (ulozeny 300×550 px =
 * 150×275 Bayer ctveric, ×2 nejblizsi soused). Cache ML/DATA/<klip>.THM (uint16, ~330 kB, klic velikost + cas). */
/* FX286 GALBIG (user 20.10.: „nezvetsit nahledy? ted je to zbytecne zmacknute v 2.39“): bunky ~2,41:1 (klipy jsou vetsinou 2.39/2.35/2.46) —
 * velka mrizka 2×2 (nahled 896×1100 platna = LCD 336×139,6), mala 3×3 (576×704 = LCD 216×89,3); klip CELY (pruhy GAL_BLACK, zadny orez).
 * Sirka nahledu nasobek 64 px ⇒ radek 1568 / 1008 B = nasobek 16 ⇒ DMA w·h % 16 pro libovolnou vysku. Nova magie cache (PLTA/PLTB) ⇒ 1× pregenerovat.
 * Paka gal_big (.data) 0 = rozlozeni FX285 (3×2 608×1100 / 4×3 464×720, vyrez stredu). [E /ml_5d/builds/FX286_GALBIG/geom.txt] */
static volatile uint32_t __attribute__((used, section(".data"))) gal_big = 0;
/* FX288 (user 20.10.: „vyuzit vic vysky, dole nic neni; hlavne videt vic dlazdic“; FX287 2.4:1 ⇒ zpet gal_big 0) — GALERIE VZDY VE 3x3 (nativ 1080p):
 * obraz pres cele LCD 720×480 (mapovani GL4 zmerene 60×: x 0→160, 720→2063, r 0→37, 480→1310); v 1x3 jen pas 2.46 (BMP 96..384).
 * Mrizka 3×3 / Q 4×4 (driv 3×2 / 4×3), dlazdice 228×126 (nahled 1.63 svisle orezany na stred) / 174×91, dole lista s info vybraneho klipu.
 * 0 = galerie v bezicim 1x3 / 3x3 jako FX285. Jen s gal_big 0 (nahledy 608 / 464 px siroke). */
static volatile uint32_t __attribute__((used, section(".data"))) gal_full = 1;
static int gal_fh(void) { return gal_full && !gal_big && lg->kind == LVM_NAT; }
#define GAL_FH_Y0 42
static uint32_t gal_inf_n = 0;   /* FX288: nactenych hlavicek pro info */
static uint32_t pu_hb_get(void);   /* FX289: kryti INFO do souhrnu (pu_hb_val je definovana az u OSD) */
#define GT_QW (gal_big ? 224u : 150u)
#define GT_QH 275u
#define GAL_BLACK 2047u
#define GAL_SEL 16000u
static uint16_t *gt_buf = 0; static void *gt_raw = 0;   /* GT_QW*GT_QH*4, vzdy pres nekesovany alias */
static inline void raw_unpack8(const uint16_t *q, uint32_t *v)
{
    v[0] = q[0] >> 2; v[1] = (q[0] & 3u) << 12 | q[1] >> 4; v[2] = (q[1] & 0xFu) << 10 | q[2] >> 6; v[3] = (q[2] & 0x3Fu) << 8 | q[3] >> 8;
    v[4] = (q[3] & 0xFFu) << 6 | q[4] >> 10; v[5] = (q[4] & 0x3FFu) << 4 | q[5] >> 12; v[6] = (q[5] & 0xFFFu) << 2 | q[6] >> 14; v[7] = q[6] & 0x3FFFu;
}
static inline void raw_pack8(uint16_t *q, const uint32_t *v)
{
    q[0] = (uint16_t)(v[0] << 2 | v[1] >> 12); q[1] = (uint16_t)((v[1] & 0xFFFu) << 4 | v[2] >> 10); q[2] = (uint16_t)((v[2] & 0x3FFu) << 6 | v[3] >> 8);
    q[3] = (uint16_t)((v[3] & 0xFFu) << 8 | v[4] >> 6); q[4] = (uint16_t)((v[4] & 0x3Fu) << 10 | v[5] >> 4); q[5] = (uint16_t)((v[5] & 0xFu) << 12 | v[6] >> 2);
    q[6] = (uint16_t)((v[6] & 3u) << 14 | v[7]);
}
static void gal_fill_blocks(uint8_t *slot, int row, uint32_t b0, uint32_t nb, uint32_t val)   /* GL4: absolutni radek slotu, b0 = 8px blok od zacatku radku */
{
    uint32_t v[8]; uint16_t blk[7]; for (int k = 0; k < 8; k++) v[k] = val; raw_pack8(blk, v);
    uint16_t *r = (uint16_t *)(((uint32_t)slot & ~0x40000000u) + (uint32_t)row * D_PITCH) + b0 * 7u;
    for (uint32_t b = 0; b < nb; b++) memcpy(r + b * 7u, blk, 14);
}
/* PL18: CPU zapis do obrazove pameti jen ~10 MB/s (PL17: clear 809 ms, blit 1105 ms / 6 nahledu) ⇒ kopirovani EDMAC
 * (ML edmac_copy_rectangle_adv, kanaly 0x19/0x11; RAW video je pri prehravani vyp). Nahled se uklada uz ZABALENY v rozliseni
 * platna (608×1100 px = 1064 B × 1100 r., .THM „PLT2“ ~1,17 MB) ⇒ cteni z karty primo do nekesovaneho bufferu + 1 DMA. */
#define GT_W (gal_big ? 896u : 608u)   /* FX286: 896 (= 224 ctveric × 4 px); FX285 608 */
#define GT_H 1100u
#define GT_BPR (GT_W / 8u * 14u)   /* 1568 B (FX285 1064 B) na radek; × 1100 % 16 == 0 (podminka EDMAC) */
#define GT_SZ (GT_BPR * GT_H)
void *edmac_copy_rectangle_adv(void *dst, void *src, int src_width, int src_x, int src_y, int dst_width, int dst_x, int dst_y, int w, int h);
static uint8_t *gal_stg = 0, *gal_blk = 0;   /* nekesovane: staging nahledu (pl_sb[1]) a cerna dlazdice (pl_sb[2]) */
static int gal_blk_ok = 0;
static volatile uint32_t gal_dma_n = 0;
static void gal_dma_abs(uint8_t *slot, uint32_t xb, int row, uint8_t *src, uint32_t w, uint32_t h)   /* GL4: xb bajty od zacatku radku slotu, absolutni radek */
{
    edmac_copy_rectangle_adv((void *)((uint32_t)slot | 0x40000000u), (void *)((uint32_t)src | 0x40000000u), (int)w, 0, 0, (int)D_PITCH, (int)xb, row, (int)w, (int)h);
    gal_dma_n++;
}
static void gal_dma(uint8_t *slot, uint32_t xb, int y, uint8_t *src, uint32_t w, uint32_t h) { gal_dma_abs(slot, pr_xoff + xb, 61 + y, src, w, h); }   /* xb = bajty od zacatku obrazu, y obrazovy radek (muze byt < 0) */
static void gal_blk_make(void)   /* cerna dlazdice 1064 × 1100 (1× za sezeni, CPU pres kesovany alias) */
{
    if (gal_blk_ok) return;
    uint16_t *c = (uint16_t *)((uint32_t)gal_blk & ~0x40000000u); uint32_t v[8]; for (int q = 0; q < 8; q++) v[q] = GAL_BLACK;
    raw_pack8(c, v); for (uint32_t b = 1; b < GT_BPR / 14u; b++) memcpy(c + b * 7u, c, 14);
    for (uint32_t r = 1; r < GT_H; r++) memcpy((uint8_t *)c + r * GT_BPR, c, GT_BPR);
    sync_caches(); gal_blk_ok = 1;
}
/* PH3 (05.11. noc; FX505 [M] HDMI: 4.1K 16:9 v ramu 5.7K ⇒ „boky = posledni pixel roztazeny do stran“; #17 06.10. [M] totez v nativu): kruh je od alokace NULOVY
 * a RAW 0 lezi hluboko pod cernou (2047) — develop ho cerne nezobrazi; galerie maze cernou urovni GAL_BLACK 2047 a je cerna [M] ⇒ vse mimo obdelnik klipu
 * (radky nad/pod, boky) zabalenou 2047. Dekoder pise jen obdelnik (EDMAC xb = W·14/8, skip do rozteci) ⇒ staci 1× za sezeni. CPU pres nekesovany alias. */
static void pl_slot_black(uint8_t *slot, uint32_t doff, uint32_t W, uint32_t H, uint32_t sz)
{
    static uint8_t blk[D_PITCH]; static int ok = 0;   /* 1 radek slotu = 260 × 14 B cerne */
    if (!slot || pl_pitch != D_PITCH) return;
    if (!ok) { uint32_t v[8]; for (int q = 0; q < 8; q++) v[q] = GAL_BLACK; raw_pack8((uint16_t *)blk, v); for (uint32_t b = 1; b < D_PITCH / 14u; b++) memcpy(blk + b * 14u, blk, 14); ok = 1; }
    const uint32_t r0 = doff / D_PITCH, c0 = doff % D_PITCH, cw = W * 14u / 8u, rows = sz / D_PITCH, c1 = c0 + cw;
    for (uint32_t y = 0; y < rows; y++) {
        uint8_t *row = slot + y * D_PITCH;
        if (y < r0 || y >= r0 + H || c1 > D_PITCH) memcpy(row, blk, D_PITCH);
        else { memcpy(row, blk, c0); memcpy(row + c1, blk + c1, D_PITCH - c1); }
    }
}
/* PH4 (FX506 [M user]: klip 1808×2268 po prepnuti v sezeni ⇒ vedle klipu zase roztazeny pixel): cerneni pri KAZDE zmene obdelniku klipu 1x3 (start sezeni
 * i prepnuti klipu bez restartu — 2.39 / 2.20 / 5.7K sdili ramec 2.46), ne jen pri startu a ≠ 1920×2340. Vola rozhodovaci smycka (ctecky stoji, dekod je tataz uloha). */
static uint32_t pl_ring_sz = 0, pl_blk_doff = 0xFFFFFFFFu, pl_blk_wh = 0, pl_blk_n = 0;
static void pl_ring_black(void)
{
    if (!pl_ring_sz || (lg->kind != LVM_13 && !(pl_nat && pl_af_ses))) return;   /* AF1: i nativ se sloty AF (ctecka DC2 cte i radky nad / pod klipem; jiny klip v sezeni AF = jiny obdelnik) */
    const uint32_t d = PL_DOFF(), wh = (pl_W << 16) | pl_H;
    if (d == pl_blk_doff && wh == pl_blk_wh) return;
    const uint32_t tb = (uint32_t)get_ms_clock();
    for (int i = 0; i < PR_NB; i++) pl_slot_black(pr_ring[i], d, pl_W, pl_H, pl_ring_sz);   /* AF1: nealokovany 3. slot (pr_ring 0) pl_slot_black preskoci */
    pl_blk_doff = d; pl_blk_wh = wh; pl_blk_n++;
    SP("PH4 cerna 2047 mimo klip %dx%d @%d B: %d slotu za %d ms (#%d v sezeni)\n", (int)pl_W, (int)pl_H, (int)d, (int)pl_nring, (int)((uint32_t)get_ms_clock() - tb), (int)pl_blk_n);
}
static int gal_xtiles(uint32_t width, uint32_t *xs)   /* FX286: pozice dlazdic GT_BPR pres sirku (posledni zarovnana na konec); FX285 1064 B ⇒ 0/1064/2128/sirka−1064 */
{
    const uint32_t w = GT_BPR; int n = 0; uint32_t x = 0;
    while (n < 7) { if (x + w >= width) { xs[n++] = width - w; break; } xs[n++] = x; x += w; }
    return n;
}
static void gal_nat_clear(uint8_t *slot)   /* GL4: nativ — cely slot (vc. leveho okraje a radku nad obrazem, jsou na LCD videt) */
{
    static const int ny[3] = { 0, 1100, (int)(D_ROWS + 64u) - 1100 }; uint32_t nx[8]; const int nn = gal_xtiles(D_PITCH, nx);   /* FX286 */
    for (int a = 0; a < 3; a++) for (int b = 0; b < nn; b++) gal_dma_abs(slot, nx[b], ny[a], gal_blk, GT_BPR, GT_H);
}
static void gal_13_clear(uint8_t *slot)   /* dlazdice DMA pres obraz (sirka 3360 B, 2340 r.) */
{
    static const int ys[3] = { -61, 1039, 2340 - 1100 }; uint32_t xs[8]; const int nn = gal_xtiles(3360u, xs);   /* PL23: i radky nad obrazem; FX286: sloupce podle GT_BPR */
    for (int a = 0; a < 3; a++) for (int b = 0; b < nn; b++) gal_dma(slot, xs[b], ys[a], gal_blk, GT_BPR, GT_H);
}
#define gal_clear(slot) (lg->clear(slot))   /* GL5 */
/* PL22: 2 mrizky se stejnou plochou: G0 3×2 (608×1100), G1 4×3 (400×720, .TH3 „PLT3“ odvozeny z velkeho). FIRE nahled ukaze ~2272 r. */
static volatile int pl_gal_grid = 0;
#define GT3_W (gal_big ? 576u : 464u)   /* PL25: 464 (mezera = jen ramecek; pomer +17 pct); FX286: 576 (3×3) */
#define GT3_H (gal_big ? 704u : 720u)   /* FX286: 704 ⇒ pomer jako velky (2,42 vs 2,41) */
#define GT3_BPR (GT3_W / 8u * 14u)   /* 1008 B (FX285 812 B); × vyska % 16 == 0 */
#define GT3_SZ (GT3_BPR * GT3_H)
/* C169-H galerie 16:9 (pas 1904 × 1080 r. pres celou HDMI obrazovku): 4×3 (nahled 608 → 448 stred, rozestup 472) / Q 5×4 (464 → 352, rozestup 368);
 * radky jako 3x3 na LCD (126 / 91 LCD = 284 / 204 r. slotu). Mezera >= 16 px (ramecky 8 px se neprekryvaji), krajni ramecky ve viditelnych sloupcich 8..1895. */
static int gal_w169(void) { return gal_fh() && pl_w169(); }
static int gal_cols(void) { return gal_big ? (pl_gal_grid ? 3 : 2) : gal_w169() ? (pl_gal_grid ? 5 : 4) : (pl_gal_grid ? 4 : 3); }   /* FX286: 2×2 / 3×3 */
static int gal_per(void) { return gal_big ? (pl_gal_grid ? 9 : 4) : gal_w169() ? (pl_gal_grid ? 20 : 12) : gal_fh() ? (pl_gal_grid ? 16 : 9) : (pl_gal_grid ? 12 : 6); }   /* FX288: ve 3x3 o radek vic */
static uint32_t gal_tw(void) { return pl_gal_grid ? GT3_W : GT_W; }
static uint32_t gal_cwp(void) { return gal_w169() ? (pl_gal_grid ? 352u : 448u) : gal_fh() && pl_gal_grid ? 432u : gal_tw(); }   /* FX289: 4×4 ve 3x3 — 4 × (464 + 2×8) = 1920 > 1903 viditelnych px ⇒ orez 464 → 432 (stred) */
static uint32_t gal_th(void) { return pl_gal_grid ? GT3_H : GT_H; }
static void gal_cell(int c, uint32_t *x0, int *y0)   /* PL23: FIRE ukaze radky BUFFERU ~0..2271 = obraz −61..2210 ⇒ mrizka od −40; y0 SUDE (faze Bayer, jinak fialova) */
{
    if (gal_big) {   /* FX286: okraje 24 px jako FX285 (levy ramecek viditelny, pravy konci 1896 + ramecek) */
        if (pl_gal_grid) { *x0 = (uint32_t)(c % 3) * 648u + 24u; *y0 = -20 + (c / 3) * 744; }   /* 3×3: 24 / 672 / 1320 (+576 ⇒ 1896) */
        else { *x0 = (uint32_t)(c % 2) * 976u + 24u; *y0 = -20 + (c / 2) * 1124; }   /* 2×2: 24 / 1000 (+896 ⇒ 1896) */
        return; }
    if (pl_gal_grid) { *x0 = (uint32_t)(c % 4) * 480u + 8u; *y0 = -20 + (c / 4) * 744; }   /* PL24: viditelne ~buffer 21..2290 ⇒ od −20 (buffer 41), ramecek 12 r. */
    else { *x0 = (uint32_t)(c % 3) * 632u + 24u; *y0 = -20 + (c / 3) * 1124; }   /* GL11 (user: v 3×2 neni videt leva hrana ramecku): bylo 640·c + 16 ⇒ levy ramecek
                                                                                      * RAW 160..167 = hrana LCD (develop od RAW ~154); ted +8 dovnitr, pravy konci 1903 (driv 1911) */
}
static uint8_t *gal_cur = 0;   /* staging s nahledem pro aktualni mrizku */
/* GL4 (04.10.) — GALERIE I V NATIVU 3x3 (user: galerie globalni, bez zbytecneho prepinani senzoru). Rozlozeni je definovane
 * v souradnicich LCD/BMP (tytez obdelniky jako v 1x3: gal_cell ⇒ x·720/1920, 96 + (61 + y0 − 21)·288/2270 — popisky beze zmeny).
 * V nativu se obdelnik prevede zpet na slot (ctverecne pixely, ~2,6 r./px misto 7,9) a nahled 1x3 tvaru se svisle prevzorkuje.
 * Prevod BMP ⇒ slot = mapovani ML (bm2lv, lv2raw — totez co zebry), radek slotu = raw y + 1 (dekod na cy + 1, PL87);
 * nesedi-li rozsah (napr. hodnoty z 1x3), posledni platne, jinak predpoklad: klip 1920×1280 @152,32 = cele LCD. */
static struct trans2d gn_b2l, gn_l2r; static int gn_src = 0;   /* 0 predpoklad, 1 ML mapovani */
static int gn_px_m(const struct trans2d *b, const struct trans2d *a, int bx) { int lx = ((bx * b->sx) >> 10) + b->tx; return ((lx * a->sx) >> 10) + a->tx; }
static int gn_row_m(const struct trans2d *b, const struct trans2d *a, int by) { int ly = ((by * b->sy) >> 10) + b->ty; return ((ly * a->sy) >> 10) + a->ty + 1; }
static int gn_px(int bx) { return gn_src ? gn_px_m(&gn_b2l, &gn_l2r, bx) : 160 + bx * 1903 / 720; }   /* FX289: predpoklad = zmerene GL4 [M 60×] (driv 152 + ·1920/720 ⇒ krajni ramecky mimo LCD) */
static int gn_row(int by)   /* FX289: [M] r 0→37, 480→1310 (driv 33 / 1313); C169-H: LCD y ×9/4 = radek HDMI = radek developu pasu (develop = slot − 37) */
{
    if (pl_w169()) return pl_w169s == 2 ? 37 + (100 * 637 + by * 9 * 637 / 4) / 640 : 133 + by * 9 / 4;   /* T0 develop 96 + Y; T3 vystup inst1 100 + Y (×637/640) */
    return gn_src ? gn_row_m(&gn_b2l, &gn_l2r, by) : 37 + by * 1273 / 480;
}
static void gal_nat_map(void)   /* pri startu nativniho sezeni */
{
    struct trans2d b = bm2lv, a = lv2raw;
    int ok = b.sx > 0 && b.sy > 0 && a.sx > 0 && a.sy > 0;
    int p0 = ok ? gn_px_m(&b, &a, 0) : 0, p1 = ok ? gn_px_m(&b, &a, 720) : 0, r0 = ok ? gn_row_m(&b, &a, 0) : 0, r1 = ok ? gn_row_m(&b, &a, 480) : 0;
    ok = ok && p0 >= 0 && p0 <= 300 && p1 >= 1800 && p1 <= 2200 && r0 >= -60 && r0 <= 150 && r1 >= 1150 && r1 <= 1450;
    if (PH_HD()) { ok = 0; gn_src = 0; }   /* C169-H/PH3: na HDMI ML bm2lv mapuje LCD 0..720 na HDMI 240..1680, popisky (ph_img) ale na obraz 150..1770 / celou obrazovku ⇒ vzorec */
    if (ok) { gn_b2l = b; gn_l2r = a; gn_src = 1; }
    SP("GL4 NATIV mapovani BMP⇒slot: ML %s (x 0→%d, 720→%d, r 0→%d, 480→%d) ⇒ pouzito %s: x 0→%d 720→%d, r 0→%d 480→%d\n", ok ? "PLATNE" : "neplatne",
       p0, p1, r0, r1, gn_src ? "ML" : "predpoklad", gn_px(0), gn_px(720), gn_row(0), gn_row(480));
}
static void gal_cell_bm(int c, int *bx, int *by, int *cw, int *ch)   /* obdelnik dlazdice na LCD (spolecny 1x3 i nativ) */
{
    uint32_t x0; int y0; gal_cell(c, &x0, &y0);
    *bx = (int)(x0 * 720u / 1920u); *by = 96 + (61 + y0 - 21) * 288 / 2270; *cw = (int)(gal_tw() * 720u / 1920u); *ch = (int)(gal_th() * 288u / 2270u);
    if (gal_fh()) { const int r = c / gal_cols(); *ch = pl_gal_grid ? 91 : 126; *by = GAL_FH_Y0 + r * (*ch + 8);
        if (gal_w169()) { const int xd = pl_gal_grid ? 39 + (c % 5) * 368 : 20 + (c % 4) * 472; *bx = xd * 720 / 1903; *cw = (int)(gal_cwp() * 720u / 1903u); }   /* C169-H: sloupce developu ⇒ slot 192/560/928/1296/1664, 176/648/1120/1592 */
        else if (pl_gal_grid) { *bx = 10 + (c % 4) * 357 / 2; *cw = (int)(gal_cwp() * 720u / 1903u); } }   /* FX289: bx 10 / 188 / 367 / 545 ⇒ slot 184 / 656 / 1128 / 1600 */   /* FX288: radky pres celou vysku (3×126 / 4×91 + mezery 8 ⇒ do 436 / 430; dole lista 448..480) */
}
static void gal_badge_clr(void) { if (gal_fh()) bmp_fill(COLOR_EMPTY, 0, 32, 720, 448 - 32); else bmp_fill(COLOR_EMPTY, 0, 96, 720, 288); }   /* FX288: ve 3x3 cela plocha mezi listami */
/* absolutni pozice dlazdice ve slotu: x px (nasobek 8), radek (licha faze = jako obraz), vyska — GL5: lg->cell */
static void gal_13_cell(int c, uint32_t *xa, int *ra, uint32_t *h)   /* 1x3: rozlozeni gal_cell JE v souradnicich slotu */
{
    uint32_t x0; int y0; gal_cell(c, &x0, &y0);
    *xa = pr_xoff / 14u * 8u + x0; *ra = 61 + y0; *h = gal_th();
}
static void gal_nat_cell(int c, uint32_t *xa, int *ra, uint32_t *h)   /* nativ: obdelnik LCD ⇒ slot (gn_px/gn_row) */
{
    int bx, by, cw, ch; gal_cell_bm(c, &bx, &by, &cw, &ch);
    int x = gn_px(bx); if (x < 8) x = 8;
    int r = gn_row(by) | 1; if (r < 5) r = 5;
    int hh = (gn_row(by + ch) - r) & ~3; if (hh < 32) hh = 32; if (hh > (int)gal_th()) hh = (int)gal_th();
    *xa = (uint32_t)x & ~7u; *ra = r; *h = (uint32_t)hh;
}
#define gal_geo(c, xa, ra, h) (lg->cell((c), (xa), (ra), (h)))   /* GL5 */
static void gal_border(uint8_t *slot, int c, uint32_t val)   /* CPU (malo dat), po DMA vzdy sync_caches pred volanim */
{
    uint32_t xa, th; int ra; gal_geo(c, &xa, &ra, &th);
    uint32_t b0 = xa / 8u - 1u, nbk = gal_cwp() / 8u + 2u; int bt = lg->border;   /* FX289: gal_cwp */   /* GL5; GL4: v nativu 4 r. (~1,5 px na LCD jako 12 r. v 1x3) */
    for (int y = ra - bt; y < ra; y++) gal_fill_blocks(slot, y, b0, nbk, val);
    for (int y = ra + (int)th; y < ra + (int)th + bt; y++) gal_fill_blocks(slot, y, b0, nbk, val);
    for (int y = ra; y < ra + (int)th; y++) { gal_fill_blocks(slot, y, b0, 1, val); gal_fill_blocks(slot, y, b0 + nbk - 1u, 1, val); }
}
static uint8_t *gal_vres(uint8_t *src, uint32_t bpr, uint32_t sh, uint32_t dh, uint32_t r0, uint32_t cx, uint32_t obpr)   /* GL4: svisle prevzorkovani zabaleneho nahledu (pary radku = faze Bayer) */
{
    uint8_t *dst = (((uint32_t)src & ~0x40000000u) == ((uint32_t)pl_sb[0] & ~0x40000000u)) ? gal_stg : pl_sb[0];
    sync_caches();
    const uint8_t *sc = (const uint8_t *)(((uint32_t)src & ~0x40000000u) + r0 * bpr); uint8_t *dc = (uint8_t *)((uint32_t)dst & ~0x40000000u);
    for (uint32_t r = 0; r < dh; r++) { uint32_t sp = (r / 2u) * (sh / 2u) / (dh / 2u), sr = 2u * sp + (r & 1u); memcpy(dc + r * obpr, sc + sr * bpr + cx, obpr); }   /* FX289: + vodorovny orez */
    sync_caches(); return dst;
}
static void gal_blit(uint8_t *slot, int c)   /* staging ⇒ bunka */
{
    uint32_t xa, h; int ra; gal_geo(c, &xa, &ra, &h);
    uint8_t *src = gal_cur ? gal_cur : gal_stg; uint32_t bpr = gal_tw() / 8u * 14u, obpr = gal_cwp() / 8u * 14u;
    if (lg->resample) { uint32_t sh = gal_th(), r0 = 0;
        if (gal_fh()) { int bx, by, cw, ch; gal_cell_bm(c, &bx, &by, &cw, &ch); const uint32_t sp = ((uint32_t)ch * 2270u * (gal_w169() ? 27u : 32u) / (288u * 32u)) & ~1u; if (sp < sh) { r0 = ((sh - sp) / 2u) & ~1u; sh = sp; } }   /* FX288: bunka nizsi nez nahled ⇒ orez na stred (sude = faze Bayer), bez deformace */
        src = gal_vres(src, bpr, sh, h, r0, (bpr - obpr) / 28u * 14u, obpr); }   /* FX289: orez sirky na stred (cele bloky 8 px) */
    else obpr = bpr;
    gal_dma_abs(slot, xa / 8u * 14u, ra, src, obpr, h);
}
static void gal_placeholder(uint32_t val)   /* sede pole do stagingu (velikost podle mrizky) */
{
    uint32_t bpr = gal_tw() / 8u * 14u, th = gal_th();
    uint16_t *c = (uint16_t *)((uint32_t)gal_stg & ~0x40000000u); uint32_t v[8]; for (int q = 0; q < 8; q++) v[q] = val;
    raw_pack8(c, v); for (uint32_t b = 1; b < bpr / 14u; b++) memcpy(c + b * 7u, c, 14);
    for (uint32_t r = 1; r < th; r++) memcpy((uint8_t *)c + r * bpr, c, bpr);
    sync_caches(); gal_cur = gal_stg;
}
static void gal_pack_stg(uint8_t *stg)   /* gt_buf (150×275 ctveric) ⇒ zabaleny nahled 608×1100 v stg (kesovany zapis + sync) */
{
    uint16_t *c = (uint16_t *)((uint32_t)stg & ~0x40000000u); uint32_t v[8];
    for (uint32_t r = 0; r < GT_H; r++) {
        uint32_t qy = r / 4u; if (qy >= GT_QH) qy = GT_QH - 1u;
        const uint16_t *tq = gt_buf + qy * GT_QW * 4u + (r & 1u) * 2u; uint16_t *row = (uint16_t *)((uint8_t *)c + r * GT_BPR);
        for (uint32_t b = 0; b < GT_W / 8u; b++) {
            uint32_t qa = b * 2u, qb = qa + 1u; if (qa >= GT_QW) qa = GT_QW - 1u; if (qb >= GT_QW) qb = GT_QW - 1u;
            const uint16_t *a = tq + qa * 4u, *bq = tq + qb * 4u;
            v[0] = a[0]; v[1] = a[1]; v[2] = a[0]; v[3] = a[1]; v[4] = bq[0]; v[5] = bq[1]; v[6] = bq[0]; v[7] = bq[1];
            raw_pack8(row + b * 7u, v);
        }
    }
    sync_caches();
}
/* GL1 (04.10.): vzorkovani se SPRAVNYM pomerem stran (dřív 1x3 2.46 smacknuto do bunky ~1.61) a pro libovolny klip (3x3 taky).
 * Bunka 600×1100 platna = na LCD 225 × 139,6 px (mapovani PL73: x·720/1920, y·288/2270) ⇒ pomer GAL_CASP/1000.
 * Zdroj: W×H, sx = 3 pro 1x3 (anamorfni, 3× desqueeze), 1 pro 3x3 ⇒ vyrez stredu (vyplnit bunku), jen sude souradnice (faze Bayer). */
#define GAL_CASP (gal_big ? 2408u : 1612u)   /* FX286: 336 / 139,56 LCD px = 2,408 */
static int gal_sx(uint32_t W, uint32_t H) { return W * 5u < H * 6u ? 3 : 1; }   /* 1x3 = vyssi nez siroky (1920×2340); 3x3 1920×1080/1280 */
static uint32_t gal_s_min, gal_s_max, gal_s_avg, gal_s_sat;   /* GL2: statistika posledniho vzorkovani (diagnostika + platnost) */
static int gal_valid(void) { return gal_s_avg >= GAL_BLACK - 300u && gal_s_avg <= 15000u && gal_s_max - gal_s_min >= 64u && gal_s_sat < GT_QW * GT_QH * 2u; }   /* GL2: cerny / preexponovany / plochy ⇒ nevalidni (sede pole) */
/* BPN1 (10.11.2026, user: „nektere nahledy se negeneruji, jine jsou jakoby preexponovane“; [M] fx580 P01: M10-1830 white 2250 ⇒ min 2047 max 2063 NEVALIDNI):
 * klipy se snizenym signalem (crop_rec Bit depth / ML lossless 12…8 b: hlavicka bpp 14, white 6000…2250). Nahled = RAW do slotu, develop bez push ⇒ skoro
 * cerny a plochy. Vzorky nad cernou posunout o tolik EV jako prehravani (pl_push_of, BPP1) ⇒ nahled jasny jako prehrani; 14b klip ⇒ 0 EV ⇒ beze zmeny. */
static uint32_t gal_nb = 0, gal_nsh = 0, gal_norm_n = 0;
/* BPN2 (10.11., user FX581: „8b nahledy maji fialovy tint, jak instagram filtr“): pivot posunu = cerna, kterou odecita HW develop — 2048 = nativni C0F08560 0x800
 * [K ROM engio tabulky; HLAVNI_POZNATEK_cerveny_zavoj_12b_C0F08560: posun cerne × push ⇒ zavoj po WB], ne 2047 z hlavicky: (2048 − 2047) × 2^N = +63 DN u 8 b zvedlo
 * stiny a po WB (zisk R, B > G) fialovy zavoj. Prehravani (HW push az za odectenim cerne) = (v − 2048) × 2^N ⇒ nahled = prehrani. */
#define GAL_BLACK_HW 2048u
static void gal_nset(void) { gal_nb = GAL_BLACK_HW; gal_nsh = pl_push_of(pl_inf.black, pl_inf.white); if (gal_nsh) gal_norm_n++; }   /* pl_inf = klip nahledu (pl_head / pl_load) */
static inline uint16_t gal_nv(uint32_t q) { if (!gal_nsh || q <= gal_nb) return (uint16_t)q; q = gal_nb + ((q - gal_nb) << gal_nsh); return (uint16_t)(q > 16383u ? 16383u : q); }
static void gal_thumb_from_p(const uint8_t *img, uint32_t W, uint32_t H, int sx, uint32_t pitch);
static void gal_thumb_from(const uint8_t *img, uint32_t W, uint32_t H, int sx) { gal_thumb_from_p(img, W, H, sx, D_PITCH); }
static volatile uint32_t gal_fit_n = 0, gal_fit_qw = 0, gal_fit_qh = 0;   /* FX286: posledni vyrez obrazu v ctvericich (diagnostika) */
static void gal_thumb_fit(const uint8_t *img, uint32_t W, uint32_t H, uint32_t sasp, uint32_t pitch)   /* FX286: klip CELY do bunky GAL_CASP, mimo obraz GAL_BLACK */
{
    uint32_t v[8], qw = GT_QW, qh = GT_QH, qx0 = 0, qy0 = 0;
    if (sasp >= GAL_CASP) { qh = GT_QH * GAL_CASP / (sasp ? sasp : 1u); if (qh < 2u) qh = 2u; if (qh > GT_QH) qh = GT_QH; qy0 = (GT_QH - qh) / 2u; }   /* sirsi ⇒ pruhy nahore/dole */
    else { qw = GT_QW * sasp / GAL_CASP; if (qw < 2u) qw = 2u; if (qw > GT_QW) qw = GT_QW; qx0 = (GT_QW - qw) / 2u; }   /* uzsi (16:9, 3:2) ⇒ pruhy po stranach */
    gal_fit_n++; gal_fit_qw = qw; gal_fit_qh = qh;
    sync_caches();   /* slot zapsal HW (DMA) ⇒ zahodit pripadne zastarale radky cache */
    uint32_t mn = 0xFFFFu, mx = 0, sat = 0; uint64_t sum = 0, N = 0;
    for (uint32_t qy = 0; qy < GT_QH; qy++) {
        const int iny = qy >= qy0 && qy < qy0 + qh;
        const uint32_t y = iny ? 2u * ((qy - qy0) * (H / 2u) / qh) : 0u;
        const uint16_t *r0 = (const uint16_t *)(img + y * pitch), *r1 = (const uint16_t *)(img + (y + 1u) * pitch);
        for (uint32_t qx = 0; qx < GT_QW; qx++) {
            uint16_t *o = gt_buf + (qy * GT_QW + qx) * 4u;
            if (!iny || qx < qx0 || qx >= qx0 + qw) { o[0] = o[1] = o[2] = o[3] = (uint16_t)GAL_BLACK; continue; }
            const uint32_t x = 2u * ((qx - qx0) * (W / 2u) / qw), b = x / 8u, i = x & 7u;
            raw_unpack8(r0 + b * 7u, v); o[0] = gal_nv(v[i]); o[1] = gal_nv(v[i + 1u]);   /* BPN1 */
            raw_unpack8(r1 + b * 7u, v); o[2] = gal_nv(v[i]); o[3] = gal_nv(v[i + 1u]);
            for (int k = 0; k < 4; k++) { const uint32_t q = o[k]; sum += q; if (q < mn) mn = q; if (q > mx) mx = q; if (q >= 16000u) sat++; }
            N += 4u;
        }
    }
    gal_s_min = mn; gal_s_max = mx; gal_s_avg = N ? (uint32_t)(sum / N) : 0u; gal_s_sat = sat;   /* statistika jen z obrazu (pruhy by ji tahly k cerne) */
}   /* img = kesovany alias pixelu (0,0), roztec D_PITCH ⇒ gt_buf */
static void gal_thumb_from_p(const uint8_t *img, uint32_t W, uint32_t H, int sx, uint32_t pitch)   /* FX279: + roztec (1x1 dekod s prirozenou rozteci W·14/8) */
{
    uint32_t v[8], x0 = 0, y0 = 0, ws = W, hs = H, sasp = W * (uint32_t)sx * 1000u / H;
    gal_nset();   /* BPN1: i pro gal_thumb_fit */
    if (gal_big) { gal_thumb_fit(img, W, H, sasp, pitch); return; }   /* FX286: cely klip s pruhy */
    if (sasp > GAL_CASP) { ws = H * GAL_CASP / (1000u * (uint32_t)sx); x0 = ((W - ws) / 2u) & ~1u; }
    else { hs = W * (uint32_t)sx * 1000u / GAL_CASP; y0 = ((H - hs) / 2u) & ~1u; }
    sync_caches();   /* slot zapsal HW (DMA) ⇒ zahodit pripadne zastarale radky cache */
    for (uint32_t qy = 0; qy < GT_QH; qy++) {
        uint32_t y = y0 + 2u * (qy * (hs / 2u) / GT_QH);
        const uint16_t *r0 = (const uint16_t *)(img + y * pitch), *r1 = (const uint16_t *)(img + (y + 1u) * pitch);
        for (uint32_t qx = 0; qx < GT_QW; qx++) {
            uint32_t x = x0 + 2u * (qx * (ws / 2u) / GT_QW), b = x / 8u, i = x & 7u; uint16_t *o = gt_buf + (qy * GT_QW + qx) * 4u;
            raw_unpack8(r0 + b * 7u, v); o[0] = gal_nv(v[i]); o[1] = gal_nv(v[i + 1u]);   /* BPN1 */
            raw_unpack8(r1 + b * 7u, v); o[2] = gal_nv(v[i]); o[3] = gal_nv(v[i + 1u]);
        }
    }
    uint32_t mn = 0xFFFFu, mx = 0, sat = 0; uint64_t sum = 0, N = GT_QW * GT_QH * 4u;
    for (uint32_t k = 0; k < N; k++) { uint32_t q = gt_buf[k]; sum += q; if (q < mn) mn = q; if (q > mx) mx = q; if (q >= 16000u) sat++; }
    gal_s_min = mn; gal_s_max = mx; gal_s_avg = (uint32_t)(sum / N); gal_s_sat = sat;
}
static const uint8_t *gal_img(uint8_t *slot) { return (const uint8_t *)(((uint32_t)slot & ~0x40000000u) + 61u * D_PITCH + pr_xoff); }
#define GAL_MAG_BIG   (gal_big ? 0x47544C50u : 0x48544C50u)   /* BPN2: „PLTG“/„PLTH“ (pivot 2048 ⇒ 1× pregenerovat); BPN1: „PLTC“/„PLTE“ (nahledy 8–12 b normalizovane ⇒ 1× pregenerovat); FX286: „PLTA“ (vetsi nahledy ⇒ 1× pregenerovat); stare: GL7: „PLT8“ (nahledy 4.1K z prehravani posunute ⇒ vse 1× pregenerovat); GL2: „PLT6“ (GL1 PLT4 bez kontroly platnosti ⇒ pregenerovat), GL1: „PLT4“ (dřív PLT2 16 B hlavicka, smacknuty pomer) ⇒ stare .THM se pregeneruji */
#define GAL_MAG_SMALL (gal_big ? 0x49544C50u : 0x4A544C50u)   /* BPN2: „PLTI“/„PLTJ“; BPN1: „PLTD“/„PLTF“; FX286: „PLTB“; stare: GL7: „PLT9“; GL2: „PLT7“, GL1: „PLT5“ (dřív PLT3) */
static void gal_thm_name(char *o, int n, const char *path) { pl_idx_name(o, n, path); int l = strlen(o); if (l > 3) { o[l - 3] = 'T'; o[l - 2] = 'H'; o[l - 1] = 'M'; } }
static uint32_t gal_l_flag, gal_l_st, gal_l_st2;   /* GL2: hlavicka posledniho nacteneho .THM (diagnostika kurzoru) */
static int gal_thm_load(ser_mlv_t *m, uint8_t *stg)   /* PLT4 ⇒ stg (nekesovany, primo z karty); 1 OK, 2 nevalidni, 0 neni */
{
    char fn[40]; gal_thm_name(fn, sizeof(fn), m->path);
    FILE *f = FIO_OpenFile(fn, O_RDONLY | O_SYNC); if (!f) return 0;
    uint32_t h[8]; int ok = pl_fread(f, h, sizeof(h)) == (int)sizeof(h) && h[0] == GAL_MAG_BIG && h[1] == m->size && h[2] == m->ts && h[3] == GT_SZ;
    if (ok) ok = FIO_ReadFile(f, (void *)((uint32_t)stg | 0x40000000u), GT_SZ) == (int)GT_SZ;
    if (ok && !m->xr) { m->xr = (uint16_t)h[4]; m->yr = (uint16_t)(h[4] >> 16); }
    if (ok && !m->inf_rw) m->inf_rw = (uint16_t)(h[5] >> 16);   /* 2K32 */
    if (ok && !m->inf_bpp) m->inf_bpp = (uint8_t)(h[5] >> 8 & 0x1Fu);   /* BD1: bity (0 = cache pred FX588 ⇒ hlavicka klipu v galerii) */
    if (ok) { gal_l_flag = h[5]; gal_l_st = h[6]; gal_l_st2 = h[7]; }
    FIO_CloseFile(f); return ok ? (h[5] & 1u ? 2 : 1) : 0;   /* GL2: 2 = v cache, ale nevalidni */
}
static void gal_thm_save(ser_mlv_t *m, uint8_t *stg)
{
    char fn[40]; gal_thm_name(fn, sizeof(fn), m->path); FIO_CreateDirectory("ML/DATA");
    FILE *f = FIO_CreateFile(fn); if (!f) return;
    uint32_t h[8] = { GAL_MAG_BIG, m->size, m->ts, GT_SZ, (uint32_t)m->xr | (uint32_t)m->yr << 16, (gal_valid() ? 0u : 1u) | (uint32_t)(m->inf_bpp & 0x1Fu) << 8 | (uint32_t)m->inf_rw << 16, gal_s_avg | gal_s_max << 16, gal_s_min | (gal_s_sat > 0xFFFFu ? 0xFFFFu : gal_s_sat) << 16 };
    FIO_WriteFile(f, h, sizeof(h)); FIO_WriteFile(f, (void *)((uint32_t)stg | 0x40000000u), GT_SZ); FIO_CloseFile(f);
}
static volatile uint32_t gal_ok_t = 0;   /* PC1: 1. stranka galerie dokreslena (cas) ⇒ odkryt krytu (user FX565: „lupa ⇒ problikne LV, pak az klipy“) */
static volatile uint32_t gal_gen_n = 0, gal_cache_n = 0, gal_ms = 0, gal_play_n = 0, gal_t_clear = 0, gal_t_load = 0, gal_t_blit = 0, gal_t_gen = 0;
static int gal_thm_exists(ser_mlv_t *m)   /* GL7: i magie (stary posunuty nahled ⇒ prehravani ho prepise spravnym) */
{
    char fn[40]; uint32_t sz, h = 0; gal_thm_name(fn, sizeof(fn), m->path);
    if (FIO_GetFileSize(fn, &sz) != 0 || sz != 32u + GT_SZ) return 0;
    FILE *f = FIO_OpenFile(fn, O_RDONLY | O_SYNC); if (!f) return 0;
    int ok = pl_fread(f, &h, 4) == 4 && h == GAL_MAG_BIG; FIO_CloseFile(f); return ok;
}
/* GL7 (08.10., user: „nahledy 1x3 4.1K se generuji po leve strane s prazdnou casti“): pri prehravani se nahled bral z gal_img
 * (radek 61 + pr_xoff = umisteni 5.7K @152,60), ale snimek lezi na PL_DOFF (4.1K @432,62 ⇒ o 280 px vpravo, 2 r. niz) ⇒ img = skutecny zacatek. */
static void gal_thumb_save_img(const uint8_t *img, uint8_t *stg, ser_mlv_t *m, int wipe)
{
    gal_thumb_from(img, m->xr, m->yr, gal_sx(m->xr, m->yr)); gal_pack_stg(stg); gal_thm_save(m, stg);
    if (wipe) { memset((void *)((uint32_t)stg & ~0x40000000u), 0, GT_SZ); sync_caches(); }   /* PL19: staging v kruhu ⇒ vycistit (okraj slotu je videt: barevna linka nahore) */
}
static void gal_thumb_save_from(uint8_t *slot, uint8_t *stg, ser_mlv_t *m, int wipe) { gal_thumb_save_img(gal_img(slot), stg, m, wipe); }   /* galerie: dekod na pr_xoff, radek 61 */
static void gal_th3_name(char *o, int n, const char *path) { gal_thm_name(o, n, path); int l = strlen(o); if (l > 1) o[l - 1] = '3'; }
static int gal_th3_load(ser_mlv_t *m, uint8_t *stg)
{
    char fn[40]; gal_th3_name(fn, sizeof(fn), m->path);
    FILE *f = FIO_OpenFile(fn, O_RDONLY | O_SYNC); if (!f) return 0;
    uint32_t h[8]; int ok = pl_fread(f, h, sizeof(h)) == (int)sizeof(h) && h[0] == GAL_MAG_SMALL && h[1] == m->size && h[2] == m->ts && h[3] == GT3_SZ;
    if (ok) ok = FIO_ReadFile(f, (void *)((uint32_t)stg | 0x40000000u), GT3_SZ) == (int)GT3_SZ;
    if (ok && !m->xr) { m->xr = (uint16_t)h[4]; m->yr = (uint16_t)(h[4] >> 16); }
    if (ok && !m->inf_rw) m->inf_rw = (uint16_t)(h[5] >> 16);   /* 2K32 */
    if (ok && !m->inf_bpp) m->inf_bpp = (uint8_t)(h[5] >> 8 & 0x1Fu);   /* BD1: bity (0 = cache pred FX588 ⇒ hlavicka klipu v galerii) */
    if (ok) { gal_l_flag = h[5]; gal_l_st = h[6]; gal_l_st2 = h[7]; }
    FIO_CloseFile(f); return ok ? (h[5] & 1u ? 2 : 1) : 0;
}
static void gal_th3_from_big(uint8_t *big, uint8_t *small, ser_mlv_t *m)   /* zabaleny 608×1100 ⇒ 400×720 (ctverice nejblizsi soused), ulozit .TH3 */
{
    sync_caches();
    const uint8_t *bc = (const uint8_t *)((uint32_t)big & ~0x40000000u); uint16_t *sc = (uint16_t *)((uint32_t)small & ~0x40000000u); uint32_t v[8], u[8];
    for (uint32_t r = 0; r < GT3_H; r++) {
        uint32_t qy = gal_big ? (r / 2u) * GT_QH / (GT3_H / 2u) : 19u + (r / 2u) * 236u / 360u, br = qy * 4u + (r & 1u);   /* GL1: velky 1,61 ⇒ maly 1,905 = stred 236 z 275 ctveric (bez natazeni); FX286: stejny pomer ⇒ cela vyska */
        const uint16_t *brow = (const uint16_t *)(bc + br * GT_BPR); uint16_t *srow = (uint16_t *)((uint8_t *)sc + r * GT3_BPR);
        for (uint32_t b = 0; b < GT3_W / 8u; b++) {
            for (uint32_t k = 0; k < 4u; k++) {
                uint32_t qx = (b * 4u + k) * (gal_big ? GT_QW : 150u) / (GT3_W / 2u), x = qx * 4u;   /* FX286: 224 ctveric ⇒ 288 paru */
                raw_unpack8(brow + (x / 8u) * 7u, u);
                v[2u * k] = u[x & 7u]; v[2u * k + 1u] = u[(x & 7u) + 1u];
            }
            raw_pack8(srow + b * 7u, v);
        }
    }
    sync_caches();
    char fn[40]; gal_th3_name(fn, sizeof(fn), m->path);
    FILE *f = FIO_CreateFile(fn); if (!f) return;
    uint32_t h[8] = { GAL_MAG_SMALL, m->size, m->ts, GT3_SZ, (uint32_t)m->xr | (uint32_t)m->yr << 16, (gal_l_flag & 0xE0FFu) | (uint32_t)(m->inf_bpp & 0x1Fu) << 8 | (uint32_t)m->inf_rw << 16, gal_l_st, gal_l_st2 };
    FIO_WriteFile(f, h, sizeof(h)); FIO_WriteFile(f, (void *)((uint32_t)small | 0x40000000u), GT3_SZ); FIO_CloseFile(f);
}
static int gal_make_big(ser_mlv_t *m, uint8_t *tmp);
static int gal_fit(ser_mlv_t *m)   /* GL1: dekodovatelny do slotu na pozici prehravace (x pr_xoff, radek 61) */
{
    return (pl_inf.vcls & 0x20u) && m->xr >= 64u && m->yr >= 64u && !(m->xr & 7u) && pr_xoff + m->xr / 8u * 14u <= D_PITCH && 61u + m->yr <= D_ROWS + 64u;   /* slot = D_PITCH × (D_ROWS + 64), 1x3: 61 + 2340 = 2401 */
}
/* FX279 GAL11 (user 20.10. „1x1 nahledy jen sede, nejspise se negeneruji“): gal_fit (1x3 slot: pr_xoff 266 + xr·14/8 ≤ D_PITCH 3640) 1x1 klip
 * (3264 px = 5712 B) nikdy nesplni ⇒ sede pole. 1x1 = LJ92, sirsi nez 2080 px, ne vyssi nez siroky, 14 bit: dekod s prirozenou rozteci xb = W·14/8 (off1b 0,
 * zapis presne xb·H B) do volneho slotu kruhu, kdyz xb·H ≤ slot (D_PITCH·(D_ROWS+64) = 8 757 840 B; 3.3K/3K 2.39/2.35, 2.8K, 2.5K), jinak do docasne
 * alokace (3.3K 16:9, 3K 16:9, 3.5K; uvolnit hned); 1. snimek > PL_SBSZ ⇒ docasny zdroj. Slot po dekodu cely cerne (gal_nat_clear, DMA) ⇒ okraje 1x3 bez zbytku.
 * Nahled = vyrez stredu se spravnym pomerem (sx 1, bez desqueeze) jako u 3x3. Paka gal11_on (.data) 0 = FX278 (sede). [E /ml_5d/analysis_gal11/geom.txt] */
static volatile uint32_t __attribute__((used, section(".data"))) gal11_on = 1;
static volatile uint32_t gal11_n = 0, gal11_slot = 0, gal11_tmp = 0, gal11_nomem = 0, gal11_fail = 0;
static volatile uint32_t gg1_n = 0;   /* GG1 (08.11.): start galerie v nativu bez zahrivaciho snimku (zadny klip do slotu 1x3: sirka <= 1928 px / 1. snimek <= PL_SBSZ) */
/* GA1 (17.11., user FX683 „generovani nahledu nejde min. v 5.7K 1.53 a 5.8K“; memory research_2026_11_17_galerie/SYNTEZA.md): + 5.7K 1.53 (pl_af: vyska 3760 > slot 1x3
 * ⇒ gal_fit 0; nahled s desqueeze sx 3) a 5.8K (pl_og: cil 39 MB = 1 blok SRM jako slot PL58D [M HW 226–228 ms, 0 chyb]). Vyluky OG3 / AF1 byly pred R5800 / PL58D. */
static int gal_is11(ser_mlv_t *m) { return gal11_on && lg->kind != LVM_X5 && (pl_inf.vcls & 0x20u) && pl_inf.bpp == 14u && !(m->xr & 7u) && m->yr >= 64u && pl_inf.v0sz
                                           && ((m->xr > 2080u && !pl_tall(m) && !pl_fullres(m)) || pl_af(m) || pl_og(m)); }
static int gal_make11(ser_mlv_t *m, uint8_t *tmp)   /* nahled 1x1 / 5.7K 1.53 / 5.8K klipu do gal_stg (po pl_head(m)); 1 OK, 0 sede */
{
    const uint32_t xb = m->xr / 8u * 14u, need = xb * m->yr, rb = D_PITCH * (D_ROWS + 64u), sz = pl_inf.v0sz;
    const int sx = gal_sx(m->xr, m->yr), og = pl_og(m);   /* GA1: 5.7K 1.53 = 1x3 (sx 3); 5.8K = cil ze SRM */
    uint8_t *sraw = 0, *draw = 0, *src = pl_sb[0], *dst = tmp; int ok = 0, inslot = 0; uint32_t tus = 0;
    if (pl_shut || pl_pwr_ev) goto out;   /* pravidlo 1: po vypinaci ani cteni karty */
    if (og) { draw = srm_malloc(need + 0x1000u); if (!draw) { gal11_nomem++; goto out; } dst = (uint8_t *)((((uint32_t)draw + 0xFFFu) & ~0xFFFu) | 0x40000000u); gal11_tmp++; }   /* GA1: ~39 MB = 1 blok SRM, PRVNI jako PL58D */
    if (sz > PL_SBSZ) { sraw = og ? tmp_malloc(sz + 0x2000u) : malloc(sz + 0x2000u); if (!sraw) { gal11_nomem++; goto out; } src = (uint8_t *)((((uint32_t)sraw + 0xFFFu) & ~0xFFFu) | 0x40000000u); }   /* +0x2000: zarovnani + CreateMemorySuite zaokrouhli na 4 kB; GA1: 5.8K zdroj 21–23 MB ze shoot (malloc >= 20 MB by vzal SRM) */
    if (!og) {
        if (need <= rb) { inslot = 1; gal11_slot++; }
        else { draw = malloc(need + 0x1000u); if (!draw) { gal11_nomem++; goto out; } dst = (uint8_t *)((((uint32_t)draw + 0xFFFu) & ~0xFFFu) | 0x40000000u); gal11_tmp++; }
    }
    sync_caches();
    {   FILE *f = FIO_OpenFile(m->path, O_RDONLY | O_SYNC); if (!f) goto out;
        ok = FIO_SeekSkipFile(f, (int64_t)pl_inf.v0off, SEEK_SET) == (int64_t)pl_inf.v0off && FIO_ReadFile(f, src, sz) == (int)sz;
        FIO_CloseFile(f); }
    if (pl_shut || pl_pwr_ev) ok = 0;   /* GA1: 5.8K = ~0,25 s cteni + 0,23 s dekod ⇒ po vypinaci dekod nezacinat */
    if (ok) ok = lf->dec_live(src, sz, dst, m->xr, m->yr, xb, &tus) == 1;   /* roztec = xb (off1b 0) ⇒ zapis presne need B od dst */
    if (ok) { gal_thumb_from_p((const uint8_t *)((uint32_t)dst & ~0x40000000u), m->xr, m->yr, sx, xb); gal_pack_stg(gal_stg); gal_thm_save(m, gal_stg); gal11_n++; gal_gen_n++; }
    else gal11_fail++;
    if (inslot) gal_nat_clear(tmp);   /* slot pak muze byt platnem / cilem videa 1x3 ⇒ cely cerny (DMA, jako nativ) */
    if (ok) { gal_l_flag = gal_valid() ? 0u : 1u; gal_l_st = gal_s_avg | gal_s_max << 16; gal_l_st2 = gal_s_min; }
    SP("GL11 NAHLED %s %s %dx%d (zdroj %d B%s) dekod do %s %d B: %s (+%d EV BPN1) min %d prum %d max %d sat %d (dek %d us) | celkem %d, slot %d, docasne %d, bez pameti %d, chyb %d\n",
       sx == 3 ? "1x3" : "1x1", pl_base(m->path), m->xr, m->yr, (int)sz, sraw ? " docasny" : "", inslot ? "slotu" : og ? "SRM" : "alokace", (int)need, !ok ? "CHYBA" : gal_valid() ? "OK" : "NEVALIDNI", (int)gal_nsh,
       (int)gal_s_min, (int)gal_s_avg, (int)gal_s_max, (int)gal_s_sat, (int)tus, (int)gal11_n, (int)gal11_slot, (int)gal11_tmp, (int)gal11_nomem, (int)gal11_fail);
    if (!pl_shut && lf && lf->fio_ok()) ser_flush();   /* FX282: souhrn hned (galerie se casto opousti vypnutim — FX280 [M] P01 jen hlavicka) */
out:
    if (draw) free(draw);
    if (sraw) free(sraw);
    if (!ok || !gal_valid()) { gal_placeholder(GAL_BLACK); return 0; }
    return 1;
}
static int gal_make(ser_mlv_t *m, uint8_t *tmp)   /* PL22: podle mrizky; vysledek v gal_cur */
{
    if (!pl_gal_grid) { gal_cur = gal_stg; return gal_make_big(m, tmp); }
    int c3 = gal_th3_load(m, pl_sb[0]); if (c3 == 2) { gal_placeholder(GAL_BLACK); return 0; } if (c3) { gal_cur = pl_sb[0]; gal_cache_n++; return 1; }
    int cb = gal_thm_load(m, gal_stg); if (cb == 2) { gal_placeholder(GAL_BLACK); return 0; } if (cb) { gal_th3_from_big(gal_stg, pl_sb[0], m); gal_cur = pl_sb[0]; gal_cache_n++; return 1; }
    if (!tmp) { gal_placeholder(GAL_BLACK); return -1; }
    int r = gal_make_big(m, tmp);
    if (r == 1) { gal_th3_from_big(gal_stg, pl_sb[0], m); gal_cur = pl_sb[0]; } else gal_placeholder(GAL_BLACK);
    return r;
}
static int gal_make_big(ser_mlv_t *m, uint8_t *tmp)   /* nahled do gal_stg: cache (PLT2), jinak 1. snimek ⇒ dekod do tmp ⇒ vzorkovani ⇒ ulozit */
{
    { int cb = gal_thm_load(m, gal_stg); if (cb == 2) { gal_placeholder(GAL_BLACK); return 0; } if (cb) { gal_cache_n++; return 1; } }
    if (!tmp) { gal_placeholder(GAL_BLACK); return -1; }   /* 1. pruchod jen cache */
    {   const int hd = pl_head(m);
        if (hd && !gal_fit(m) && gal_is11(m)) return gal_make11(m, tmp);   /* FX279: 1x1 klip */
        if (!hd || !gal_fit(m) || !pl_inf.v0sz || pl_inf.v0sz > PL_SBSZ) { gal_placeholder(GAL_BLACK); return 0; } }   /* GL1: i 3x3 klipy (dřív pl_fmt_ok = jen 1920×2340) */
    FILE *f = FIO_OpenFile(m->path, O_RDONLY | O_SYNC); if (!f) { gal_placeholder(GAL_BLACK); return 0; }
    int ok = FIO_SeekSkipFile(f, (int64_t)pl_inf.v0off, SEEK_SET) == (int64_t)pl_inf.v0off && FIO_ReadFile(f, pl_sb[0], pl_inf.v0sz) == (int)pl_inf.v0sz;
    FIO_CloseFile(f);
    uint32_t tus = 0;
    if (ok) ok = lf->dec_live(pl_sb[0], pl_inf.v0sz, tmp + 61u * D_PITCH + pr_xoff, m->xr, m->yr, D_PITCH, &tus) == 1;
    if (!ok) { gal_placeholder(GAL_BLACK); return 0; }
    gal_thumb_save_from(tmp, gal_stg, m, 0); gal_gen_n++;
    gal_l_flag = gal_valid() ? 0u : 1u; gal_l_st = gal_s_avg | gal_s_max << 16; gal_l_st2 = gal_s_min;
    SP("GL2 NAHLED %s %dx%d black %d white %d (+%d EV BPN1): min %d prum %d max %d sat %d ⇒ %s (dek %d us)\n", pl_base(m->path), m->xr, m->yr, (int)pl_inf.black, (int)pl_inf.white, (int)gal_nsh, (int)gal_s_min, (int)gal_s_avg, (int)gal_s_max, (int)gal_s_sat, gal_valid() ? "OK" : "NEVALIDNI", (int)tus);
    if (!gal_valid()) { gal_placeholder(GAL_BLACK); return 0; }   /* GL2: ulozeno s priznakem nevalidni ⇒ priste rovnou sede */
    return 1;
}
static int pl_delete_clip(ser_mlv_t *m)   /* PL17: .MLV + .M00..M09 na A: i B: + ML/DATA .IDX/.THM */
{
    char p[64]; uint32_t sz; int n = 0, l;
    for (int card = 0; card < 2; card++) for (int e = -1; e < 10; e++) {
        snprintf(p, sizeof(p), "%s", m->path); p[0] = card ? 'B' : 'A'; l = strlen(p);
        if (e >= 0) { p[l - 3] = 'M'; p[l - 2] = '0'; p[l - 1] = (char)('0' + e); } else if (card) continue;
        if (FIO_GetFileSize(p, &sz) == 0 && FIO_RemoveFile(p) == 0) n++;
    }
    pl_idx_name(p, sizeof(p), m->path); FIO_RemoveFile(p);
    gal_thm_name(p, sizeof(p), m->path); FIO_RemoveFile(p);
    gal_th3_name(p, sizeof(p), m->path); FIO_RemoveFile(p);
    return n;
}
static void pl_rescan(void);
/* PL22: KOLECKA — v LV posila Canon kolecka jako klavesy jen v GUI rezimu 86 (= ML menu v LV, consts.h GUIMODE_ML_MENU);
 * jinak je rovnou meni na cas/clonu (PL8–21 cteni pres expozici: s manualnim sklem / na kraji rozsahu nefunguje, PL21 ujizdelo).
 * Stejne jako ML menu: Canon kresleni do predniho BMP vypnout, rezim 86, po konci rezim 0 + zapnout. */
void SetGUIRequestMode(int mode); void redraw(void); void bmp_on(void); void bmp_off(void);
static volatile uint32_t pl_wheel_n = 0;   /* pl_gui_grab = ps->gui_grab (cte i lvfix) */
/* GL12 (FX328 [M] P07: galerie 45 s hlucha — za celou dobu zadna BGMT kolecka ani tlacitka, jen PLAY na konci): pasivne GUI rezim Canonu za sezeni
 * (prvni po zabrani 86, zmen, posledni, epizod / ms mimo 86 pri zabranem GUI) + expozice start ⇒ konec (kolecka sla do casu/clony?) */
static uint32_t pl_gm_grab = 0, pl_gm_got = 0, pl_gm_ch = 0, pl_gm_last = 0, pl_gm_lostn = 0, pl_gm_lostms = 0, pl_gm_lt = 0; static uint8_t pl_ex_s0 = 0, pl_ex_a0 = 0;
/* FBG1 (02.11., user FX476: pri vstupu s prepnutim rezimu obcas problikne Canon dialog „Creative picture“ = dialog GUI 86): vypnuti kresleni Canonu
 * je synchronni priznak (WINSYS_BMP_DIRTY_BIT_NEG), ale Canon ho po zoomu / restartu LV obcas sam vrati (crop_rec CM35 ho po bounce proto nastavuje znovu)
 * ⇒ HYPOTEZA: vraci ho az po nasem SetGUIRequestMode(86). Prvni 2 s po zabrani ho hlidac v dekoderu obnovi a zapise (P*SUM „FBG1“). */
int canon_gui_front_buffer_disabled(void);
static uint32_t pl_fbg_t0 = 0, pl_fbg_n = 0, pl_fbg_first = 0;
static void fbg_tick(void)   /* z dekoderu sezeni; po vypinaci nic */
{
    if (!pl_fbg_t0 || !pl_gui_grab || pl_shut) return;   /* pl_shut = vypinac za prehravani (nastavi se hned) */
    const uint32_t el = (uint32_t)get_ms_clock() - pl_fbg_t0;
    if (el > 2000u) { pl_fbg_t0 = 0; return; }
    if (!canon_gui_front_buffer_disabled()) { canon_gui_disable_front_buffer(0); if (!pl_fbg_n) pl_fbg_first = el; pl_fbg_n++; }
}
static void pl_gui(int on)
{
    if (on && !pl_gui_grab && lv && !RECORDING && !pl_shut) {
        const uint32_t h0 = (uint32_t)get_current_dialog_handler();   /* GL86E: handler pred 86 (LV) */
        canon_gui_disable_front_buffer(0); SetGUIRequestMode(86); cw_t1 = (uint32_t)get_ms_clock();
        for (int i = 0; i < 20; i++) { msleep(10); cw_tick(); cov_keep(); }   /* PC1: vznik GUI 86 muze nahrat paletu Canonu ⇒ znovu izolovat hned */   /* CW1: driv msleep(200) — tytez 200 ms, vzorek flipu / gate po 10 ms (vznik dialogu 86) */
        pl_gui_grab = 1;
        {   const uint32_t h = (uint32_t)get_current_dialog_handler(); gl86e_h = (*(volatile int *)0x26574 == 86 && h != h0) ? h : 0u; }
        gl86e_arm();   /* GL86E: kdyz enable pri Loading drzel cizi patch (crop_rec cm_ov) ⇒ vzit ho ted */
        pl_fbg_t0 = (uint32_t)get_ms_clock() | 1u; pl_fbg_n = 0; pl_fbg_first = 0;   /* FBG1 */   /* PL34: bez bmp_off/on (0,2 s skryta vrstva ⇒ probliklo zive LV); kresleni Canonu je vypnute */
    } else if (!on && pl_gui_grab && !pl_pwr_ev) {   /* RV1 (revize B1): po vypinaci GUI / BMP / patche nevracet (pravidlo 1) */
        xs_unpatch();   /* GL86: drzene patche Loading (clrscr / NotifyBox / bmp_off); enable drzi GL86E do konce 86 */
        if (!cov_want) bmp_off();   /* PC1: pod krytem ne (bmp_off = cela paleta pruhledna ⇒ zive LV) */
        SetGUIRequestMode(0); msleep(100);
        {   /* GL86E: gate az po SKUTECNEM konci dialogu 86 (driv pevnych 100 ms) — GUI rezim != 86 a jiny handler, strop 1 s */
            const uint32_t t0 = (uint32_t)get_ms_clock() - 100u; int w = 0;
            while (w < 90 && !pl_shut && (*(volatile int *)0x26574 == 86 || (gl86e_h && (uint32_t)get_current_dialog_handler() == gl86e_h))) { msleep(10); w++; cw_tick(); }   /* CW1 */
            gl86e_wait = (uint32_t)get_ms_clock() - t0;
            if (gl86e_wait > gl86e_waitmax) gl86e_waitmax = gl86e_wait;
            if (w >= 90) gl86e_cap++;
        }
        gl86e_release();   /* pri Loading (prepnuti klipu) zustane drzeny — sunda ho xs_stop po konci sezeni */
        if (!lf->fb_bounce()) pl_fb_enable(1);
        if (!cov_want) bmp_on(); else if (!bmp_is_on()) cov_bmp_on();   /* PC1: bmp_on vraci paletu Canonu ⇒ pod krytem jen kdyz BMP opravdu vypnuta, a hned izolovat */
        pl_gui_grab = 0;
    }
}
static void pl_gui_release(void) { pl_gui(0); }
static int pl_slot_of(uint32_t a) { for (int k = 0; k < PR_NB; k++) if (((uint32_t)pr_ring[k] & ~0x40000000u) == (a & ~0x40000000u)) return k; return -1; }
/* GL1: stav dlazdic pro popisky v BMP (pl_gal_badges): 0 nahled, 1 ceka na vygenerovani, 2 bez nahledu (sede pole v BMP) */
#define GAL_NC 20   /* max. dlazdic na stranku: C169-H Q 5×4 (driv 16 = 4×4) */
static volatile uint8_t gal_cst[GAL_NC]; static volatile uint32_t gal_cver = 0, gal_ckey[GAL_NC], gal_cstat[GAL_NC];   /* FX288: 4×4 */
static void gal_set_st(int c, int r, ser_mlv_t *m)   /* GL2: prekreslit i kdyz se jen dozvime rozliseni (z .THM) — dřív popisky jen 1. radku */
{
    uint8_t st = r == 1 ? 0 : r < 0 ? 1 : 2; uint32_t k = (st | (uint32_t)m->xr << 2 | (uint32_t)m->yr << 18) ^ (uint32_t)(m - ser_mlv + 1) * 2654435761u;   /* GL6: dřív index << 30 = jen 2 bity ⇒ shoda klice o 4 klipy vedle ⇒ bez prekresleni */
    gal_cst[c] = st; gal_cstat[c] = r < 0 ? 0 : (gal_l_st & 0xFFFFu) | (gal_l_st >> 16) << 16;
    if (gal_ckey[c] != k) { gal_ckey[c] = k; gal_cver++; }
}   /* GL2: vzdy (rozliseni z .THM se dozvime az pri nacteni — stejny stav ⇒ dřív bez prekresleni ⇒ popisky jen 1. radku) */
static void pl_gal_tick(uint32_t *slotp)   /* z dekoderu: vykresli / aktualizuj galerii (PL18: DMA) */
{
    static int canvas = -1, page_drawn = -1;
    int n = ser_nmlv; if (n < 1) { msleep(20); return; }
    if (pl_gal_sel >= n) pl_gal_sel = n - 1;
    if (pl_gal_sel < 0) pl_gal_sel = 0;
    int per = gal_per();
    int page = pl_gal_sel / per;
    static int grid_drawn = -1; if (grid_drawn != pl_gal_grid) { pl_gal_dirty = 1; grid_drawn = pl_gal_grid; }
    if (canvas < 0 || ser_show != (((uint32_t)pr_ring[canvas]) & ~0x40000000u)) pl_gal_dirty = 1;
    if (page != page_drawn) pl_gal_dirty = 1;
    if (pl_gal_dirty) {
        pl_gal_dirty = 0; pl_gal_busy = 1; uint32_t t0 = (uint32_t)get_ms_clock();
        int shown = pl_slot_of(ser_show), fresh = (canvas < 0 || ser_show != (((uint32_t)pr_ring[canvas]) & ~0x40000000u));
        if (fresh) { canvas = (int)*slotp; if (canvas == shown) canvas = (canvas + 1) % PR_NB; }
        int tmp = 0; while (tmp == canvas || tmp == shown) tmp++;
        gal_blk_make();
        gal_clear(pr_ring[canvas]);
        gal_t_clear = (uint32_t)get_ms_clock() - t0; gal_t_load = gal_t_blit = gal_t_gen = 0;
        ser_show = (uint32_t)pr_ring[canvas] & ~0x40000000u;
        int miss[GAL_NC] = { 0 }; gal_cver++;
        for (int c = 0; c < per && !pl_quit && pl_mode == 1; c++) {   /* 1. pruchod: cache (rychle), chybejici = sede pole */
            int i = page * per + c; if (i >= n) break;
            uint32_t ta = (uint32_t)get_ms_clock();
            int r = gal_make(&ser_mlv[i], 0); miss[c] = r < 0; gal_set_st(c, r, &ser_mlv[i]);
            uint32_t tb = (uint32_t)get_ms_clock();
            gal_blit(pr_ring[canvas], c);
            gal_t_load += tb - ta; gal_t_blit += (uint32_t)get_ms_clock() - tb;
        }
        gal_cver++;   /* GL6: popisky (jina uloha) mohly kreslit pred nactenim rozliseni z .THM ⇒ po 1. pruchodu vzdy prekreslit */
        sync_caches();
        for (int c = 0; c < per; c++) { int i = page * per + c; if (i >= n) break; gal_border(pr_ring[canvas], c, i == pl_gal_sel ? GAL_SEL : GAL_BLACK); }
        sync_caches(); pl_gal_old = pl_gal_sel;
        for (int c = 0; c < per && !pl_quit && pl_mode == 1; c++) {   /* 2. pruchod: chybejici dopocitat (mezi nimi reagovat na vyber) */
            if (!miss[c]) continue;
            if (page != pl_gal_sel / per || grid_drawn != pl_gal_grid) break;
            if (pl_gal_old != pl_gal_sel) { if (pl_gal_old >= 0 && pl_gal_old / per == page) gal_border(pr_ring[canvas], pl_gal_old % per, GAL_BLACK); gal_border(pr_ring[canvas], pl_gal_sel % per, GAL_SEL); sync_caches(); pl_gal_old = pl_gal_sel; }
            int i = page * per + c; if (i >= n) break;
            uint32_t tg = (uint32_t)get_ms_clock();
            int r = gal_make(&ser_mlv[i], pr_ring[tmp]);
            gal_blit(pr_ring[canvas], c); gal_set_st(c, r, &ser_mlv[i]);
            sync_caches(); gal_border(pr_ring[canvas], c, i == pl_gal_sel ? GAL_SEL : GAL_BLACK); sync_caches();
            gal_t_gen += (uint32_t)get_ms_clock() - tg;
        }
        gal_cver++;   /* GL6: totez po 2. pruchodu */
        page_drawn = page; pl_gal_busy = 0; if (!gal_ok_t) gal_ok_t = (uint32_t)get_ms_clock() | 1u;   /* PC1 */
        gal_ms = (uint32_t)get_ms_clock() - t0;
        *slotp = (uint32_t)tmp;   /* prehravac pak dekoduje mimo platno */
        return;
    }
    if (pl_gal_old != pl_gal_sel) {   /* PL19: dvojity buffer — kopie platna (DMA) do druheho slotu, ramecek tam, pak prepnout (bez trhani) */
        int oth = 0; while (oth == canvas) oth++;
        edmac_copy_rectangle_adv((void *)((uint32_t)pr_ring[oth] | 0x40000000u), (void *)((uint32_t)pr_ring[canvas] | 0x40000000u), (int)D_PITCH, 0, 0, (int)D_PITCH, 0, 0, (int)D_PITCH, 2400);
        gal_dma_n++;
        sync_caches();
        if (pl_gal_old >= 0 && pl_gal_old / per == page) gal_border(pr_ring[oth], pl_gal_old % per, GAL_BLACK);
        gal_border(pr_ring[oth], pl_gal_sel % per, GAL_SEL); sync_caches();
        ser_show = (uint32_t)pr_ring[oth] & ~0x40000000u; canvas = oth;
        { int t = 0; while (t == canvas) t++; *slotp = (uint32_t)t; }
        pl_gal_old = pl_gal_sel;
        {   int c = pl_gal_sel % per, i = pl_gal_sel; if (i < n) SP("GL2 KURZOR %s bunka %d stav %d %dx%d prum %d max %d\n", pl_base(ser_mlv[i].path), c, gal_cst[c], ser_mlv[i].xr, ser_mlv[i].yr, (int)(gal_cstat[c] & 0xFFFFu), (int)(gal_cstat[c] >> 16)); }
        return;
    }
    if (gal_fh() && !pl_shut && !pl_quit && pl_gal_sel < n && !ser_mlv[pl_gal_sel].inf_ok) { ser_mlv_t *m = &ser_mlv[pl_gal_sel]; const uint8_t b0 = m->inf_bpp; gal_inf_n++; if (!pl_head(m)) m->inf_ok = 2; if (m->inf_bpp != b0) gal_cver++; return; }   /* BD2: bity ⇒ popisky znovu; FX288: info vybraneho klipu (hlavicka 8 kB; z cache .THM neni) */
    if (!pl_shut && !pl_quit && pl_mode == 1) {   /* BD1: bity do horniho popisku — bunka stranky bez bitu (cache .THM pred FX588) ⇒ 1 hlavicka za pruchod */
        const int bp = gal_per(), b0 = pl_gal_sel / bp * bp;
        for (int i = b0; i < b0 + bp && i < n; i++) { ser_mlv_t *mb = &ser_mlv[i];
            if (mb->inf_bpp || mb->inf_ok) continue;
            gal_inf_n++; if (!pl_head(mb)) mb->inf_ok = 2; if (mb->inf_bpp) gal_cver++; return; }   /* gal_cver ⇒ popisky znovu (GL6) */
    }
    msleep(10);
}
static void pl_gal_enter(int sel) { gal_blk_ok = 0; gal_ok_t = 0; pl_push = 0;   /* BPN1: push minuleho klipu neplati (dalsi klip ho nastavi v pl_load) */   /* PL19: pl_sb[2] mezitim plnila ctecka ⇒ „cerna“ dlazdice = data videa (sum za nahledy) */ pl_gal_sel = sel; pl_hold = 1; pl_pause = 1; pl_gen++; pl_gal_old = -1; pl_gal_dirty = 1; pl_mode = 1; }
static volatile int pl_gal_wipe = 0;
static void pl_gal_wipe_now(void)   /* PL24: radky nad obrazem (−61..0) ve vsech slotech na cerno — jinak zbytky galerie nad videem (barevny pruh ~2 pct) */
{
    if (!gal_blk || !gal_blk_ok) return;
    for (int k = 0; k < PR_NB; k++) if (pr_ring[k]) lg->wipe(pr_ring[k]);   /* GL5; AF1: sezeni AF ma jen 2 sloty */
}
static void gal_13_wipe(uint8_t *slot) { uint32_t xs[8]; const int nn = gal_xtiles(3360u, xs); for (int b = 0; b < nn; b++) gal_dma(slot, xs[b], -61, gal_blk, GT_BPR, 62); }   /* FX286: sloupce podle GT_BPR (1568 × 62 % 16 = 0) */
/* GL4: nativ — klip nepokryje radky nad sebou ani levy okraj ⇒ cely slot (gal_nat_clear) */
static int lg_nat_enter(void)   /* PL87: nativni geometrie (stin IN-A + sady pyramidy = lf->nat_enter) + GL4 mapovani galerie */
{
    char msg[64]; msg[0] = 0;
    if (!lf->nat_enter(msg, sizeof(msg))) { PL_MSG("%s", msg); return 0; }
    gal_nat_map();   /* GL4 */
    return 1;
}
static int lg_nat_fits(struct ser_mlv_s *m) { return pl_nat_fit(m) || pl_af(m) || pl_og(m); }   /* PL58D: + 5.8K */   /* DC2 volba „1x3 in 1080p“ odebrana (user 21.10.: v prehravaci nikdy horsi kvalita); AF1: DC2 jen pro 5.7K 1.53 (v 1x3 se nevejde) */
static int lg_13_fits(struct ser_mlv_s *m) { return pl_13_fit(m); }
static const struct lv_geo lg_13 = {
    .kind = LVM_13, .name = "1x3", .r6804 = LVFIX_R6804_13, .fits = lg_13_fits, .doff = pl_13_doff,
    .cell = gal_13_cell, .clear = gal_13_clear, .wipe = gal_13_wipe, .enter = 0,
    .border = 12, .resample = 0, .fire_pools = 1, .calib = 1, .thm_on_play = 1, .gal_any = 0, .no_clip = "no playable clip (1x3 LJ92)" };
static const struct lv_geo lg_nat = {
    .kind = LVM_NAT, .name = "1080p", .r6804 = LVFIX_R6804_NAT, .fits = lg_nat_fits, .doff = pl_nat_doff,
    .cell = gal_nat_cell, .clear = gal_nat_clear, .wipe = gal_nat_clear, .enter = lg_nat_enter,
    .border = 4, .resample = 1, .fire_pools = 0, .calib = 0, .thm_on_play = 0, .gal_any = 1, .no_clip = "no playable 1080p clip" };
/* PLAY1 (FX271, research_2026_10_19_prehravac_1x1): 1x1 klip hraje v BEZICIM 1x1 nahledu Full (automat a1 lvfix: O4 / K5 Full REC / 2K / 3.5K). Slot = replika
 * ziveho RAW bufferu: roztec RAW (x5_geo o[0]), radek 0 RAW = ps.show = slot + o[3] radku (RD a1 cte i nad nim, r0 < 0), obraz klipu na cropPos (cx/8·14 B, cy r.)
 * = presne odkud mlv_lite komprimoval [K mlv_lite lossless_compress_raw_rectangle(raw, width, cx, cy)] ⇒ a1 ukaze klip tak, jak nahled ukazal zaznam
 * (pomer, ramovani, faze Bayer). Klip musi byt z TEHOZ rezimu (RAW sirka × vyska z RAWI = zivy RAW); jinak hlaska (prepinani rezimu az P5). */
/* FX302 R4: radek klipu v BEZICIM RAW = cropPosY + (horni OB ted − horni OB pri zaznamu). crop_rec u 3.3K 16:9 Full zacina zachytavani o N r. horniho OB niz (x5 skip_top 60 − N)
 * ⇒ klip FX301 (y1 60, cy 60) i FX302 (y1 10, cy 10) lezi na tychz radcich senzoru; posun konce (cut dole) y1 nemeni ⇒ beze zmeny. RAWI bez y1 / mimo x5 ⇒ cy. */
extern int __attribute__((weak)) crop_rec_top_n(void);   /* PX0 (FX647): N horniho OB posunu ZIVE sady (3.3K crop_33k_top_ap / X0 crop_x0_top_ap) */
static int pl_x5_cy(void)
{
    const int ap = &crop_rec_top_n ? crop_rec_top_n() : 0, y1 = (int)pl_inf.ay1;   /* PX0: driv jen crop_33k_top_ap ⇒ X0 klipy „mimo ramecek“ (duvod 3) */
    if (y1 < 2 || y1 > 200) return (int)pl_inf.cy;
    const int c = (int)pl_inf.cy + (60 - ap) - y1;
    return c >= 0 ? c : (int)pl_inf.cy;
}
static int pl_x5_fit(struct ser_mlv_s *m)
{
    const uint32_t hmax = pl_x5g[4] > pl_x5g[1] ? pl_x5g[4] : pl_x5g[1];   /* slot ma max(RAW vyska, dosah RD) radku od r. 0 */
    pl_x5_why = 0;
    if (!pl_x5g[0] || !pl_inf.v0sz || !(pl_inf.vcls & 0x20u)) { pl_x5_why = 2; return 0; }
    if (pl_tall(m)) { pl_x5_why = 1; return 0; }
    if (pl_inf.rw != pl_x5g[2] || pl_x5g[0] != pl_x5g[2] * 14u / 8u || m->xr < 64u || m->yr < 16u || (m->xr & 7u) || (pl_inf.cx & 7u)) { pl_x5_why = 2; return 0; }   /* RAW sirka = rezim (roztec slotu); vyska jen dosahem (cteni se zkracuje dole [M FX243]) */
    if (pl_inf.cx + m->xr > pl_x5g[2] || (uint32_t)pl_x5_cy() + m->yr > hmax) { pl_x5_why = 4; return 0; }   /* FX302: radek v bezicim RAW */
    {   const int i = pl_p11_of(m); if (i >= 0 && i == crop_mood_p11_now()) { pl_p5_skip3++; return 1; } }   /* P5: bezi preset klipu (K5/O4 ramecek = jeho zaznam) */
    if (&mlvl_rx && &mlvl_ry && &mlvl_sx && &mlvl_sy && mlvl_rx >= 64 && mlvl_ry >= 16   /* ramecek nahledu = zaznam rezimu [feedback_nahled_rameckem]: klip musi lezet uvnitr, jinak by nahled usekl */
        && ((int)pl_inf.cx < mlvl_sx || pl_x5_cy() < mlvl_sy || (int)(pl_inf.cx + m->xr) > mlvl_sx + mlvl_rx || pl_x5_cy() + (int)m->yr > mlvl_sy + mlvl_ry)) { pl_x5_why = 3; return 0; }
    return 1;
}
static uint32_t pl_x5_show(void) { return pl_x5g[3] * pl_x5g[0]; }   /* ps.show − zacatek slotu */
static uint32_t pl_x5_doff(void) { return (pl_x5g[3] + (uint32_t)pl_x5_cy()) * pl_x5g[0] + pl_inf.cx / 8u * 14u; }   /* FX302: + normalizace horniho OB */
static uint32_t pl_show_off(void) { return lg->kind == LVM_X5 ? pl_x5_show() : 0u; }
static void lg_x5_wipe(uint8_t *slot) { (void)slot; }   /* galerie v 1x1 neni */
static const struct lv_geo lg_x5 = {
    .kind = LVM_X5, .name = "1x1", .r6804 = 0, .fits = pl_x5_fit, .doff = pl_x5_doff,
    .cell = 0, .clear = 0, .wipe = lg_x5_wipe, .enter = 0,
    .border = 4, .resample = 0, .fire_pools = 1, .calib = 0, .thm_on_play = 0, .gal_any = 0, .no_clip = "no 1x1 clip from this Crop mood mode" };
static int pl_x5_live(void) { return lf && lv && !LV_PAUSED && !RECORDING && lv_dispsize == 5 && lf->x5_geo(0, 0) != 0; }   /* 1x1 nahled Full bezi (a1 ON) */

static void pl_gal_play(void) { pl_gal_wipe = 1; pl_pause = 0; pl_switching = 1; pl_clip_req = pl_gal_sel; pl_gen++; pl_mode = 0; }
static void pl_end_or_loop(void)
{
    if (pl_loop) { pl_want_k = 0; pl_fr_base = pv_fr[0]; pl_t_base = (uint32_t)get_ms_clock(); pl_gen++; pl_need1 = 1; pr_loops++; }
    else { pl_eof = 1; pl_pause = 1; pl_gen++; }
}
/* ── AU1 (08.10.) ZVUK V PREHRAVACI — ASIF DAC jako Canon pri prehravani WAV (Ghidra FF139138):
 *   SetSamplingRate(rate, 1) → FF10E968 SetASIFDACModeInterleaveINT16 (C0920210 = 6 + ASIF ctx+0x28 = 1) → PowerAudioOutput
 *   (reproduktor / sluchatka podle AudioIC) → SetAudioVolumeOut → StartASIFDMADAC(b0, n0, b1, n1, cbr, 0); konec: StopASIFDMADAC
 *   + FF13758C (Unpower — volaji ho Canon SoundDevStopOut FF111698 / SoundDevStandbyOut).
 * Callback vola Canon uloha „ASIF“ (FF10E1F8; preruseni jen probudi semafor) ⇒ smi FIO (jako ML wav_play). Kod 2 = DAC dohral buffer,
 * dalsi je volny (Canon StartOutCBR FF111314 i WAV cbr FF1376D4 pri 2 podavaji dalsi), kod 1 = DMA dobehlo bez dalsiho, 3 = stop.
 * ⚠️ ASIF ma JEDINY slot callbacku pro ADC i DAC (ctx 0x24404 +8) ⇒ bezi-li jeste Canon vstup (ADC), jeho udalosti chodi k nam
 * ⇒ filtr podle stavu ctx+0xC (0x24410): DAC = 0x10x, ADC = 0x00x. Canon vstup tim prijde o callback (stejne jako pri mlv_snd REC).
 * Synchronizace: zvuk startuje z pozice hodin videa (pl_t_base / pl_fr_base) + posun z timestampu MLV; kazdy skok/pauza/klip = stop
 * a novy start. Jen realny cas (pl_rt). Hlidac: Canon stav pred/po, kody callbacku, drift (prehrano vs hodiny), podteceni. */
extern void StartASIFDMADAC(void *buf1, int n1, void *buf2, int n2, void (*cbr)(void *, int, int), void *arg);
extern void StopASIFDMADAC(void (*cbr)(void *, int, int), void *arg);
extern void SetNextASIFDACBuffer(void *buf, int n);
extern void SetSamplingRate(int rate, int unk);
extern void PowerAudioOutput(void);
extern void SetAudioVolumeOut(int vol);
#define AU_ASIF_CTX 0x24404u      /* ASIF.c ctx (iRamff10e3f8): +4 inicializovano, +8 callback, +0xC stav udalosti */
#define AU_AIC_CTX  0x24988u      /* AudioIC.c ctx (iRamff137114): +0xC inicializovano */
#define AU_SDEV_CTX 0x24460u      /* SoundDevice ctx (iRamff11123c): +0xC m_fStarted */
static void (*const au_dac_st16)(void) = (void (*)(void))0xFF10E968;   /* SetASIFDACModeInterleaveINT16 */
static void (*const au_dac_mo16)(void) = (void (*)(void))0xFF10E98C;   /* SetASIFDACModeSingleINT16 */
static void (*const au_unpower)(void) = (void (*)(void))0xFF13758C;    /* Unpower vystupu (par k PowerAudioOutput) */
/* AU2 (08.10., P01: SD klip 3× podteceni, cteni max 211 ms > 0,2 s bufferu): 4 buffery v kruhu — v DAC hraje i, ceka i+1, pripravene
 * i+2, i+3. Callback (i dohral) HNED poda i+2 a az pak docte blok do i ⇒ cteni smi trvat ~0,4 s misto 0,2 s. */
#define AU_NB 4
static uint8_t *au_raw = 0, *au_buf[AU_NB]; static FILE *au_f[2];
static volatile int au_run = 0, au_busy = 0, au_stall = 0, au_end = 0, au_fin = 0, au_ok[AU_NB];
static volatile uint32_t au_nb = 0, au_len[AU_NB], au_played = 0, au_cb[8], au_cb_adc = 0, au_rd_err = 0, au_rd_max = 0, au_fed = 0;
static volatile int32_t au_dr_min = 0, au_dr_max = 0, au_dr_last = 0;
static uint32_t au_t_start = 0, au_key_t = 0, au_key_fr = 0, au_t_stop = 0, au_starts = 0, au_stops = 0, au_under = 0, au_ends = 0, au_pow = 0, au_vol = 0, au_bps = 0, au_skip_max = 0;
static int au_dma = 0, au_logged = 0, au_dis = 0;   /* au_dis: v tomto sezeni zvuk nejde (pamet / ASIF) */
static void au_state_sp(const char *tag)   /* hlidac: Canon zvuk (pred startem / po konci) */
{
    SP("ZVUK %s: ASIF init %d cb %x stav %x | SoundDev 0C %d 10 %d 14 %d 18 %d | AudioIC 0C %d 10 %d 14 %d 18 %d 24 %d vol %d | ASIF 118 %x 120 %x 20C %x 210 %x 220 %x\n", tag,
       (int)MEM(AU_ASIF_CTX + 4u), (unsigned)MEM(AU_ASIF_CTX + 8u), (unsigned)MEM(AU_ASIF_CTX + 0xCu),
       (int)MEM(AU_SDEV_CTX + 0xCu), (int)MEM(AU_SDEV_CTX + 0x10u), (int)MEM(AU_SDEV_CTX + 0x14u), (int)MEM(AU_SDEV_CTX + 0x18u),
       (int)MEM(AU_AIC_CTX + 0xCu), (int)MEM(AU_AIC_CTX + 0x10u), (int)MEM(AU_AIC_CTX + 0x14u), (int)MEM(AU_AIC_CTX + 0x18u), (int)MEM(AU_AIC_CTX + 0x24u), (int)*(uint8_t *)(AU_AIC_CTX + 8u),
       (unsigned)MEM(0xC0920118u), (unsigned)MEM(0xC0920120u), (unsigned)MEM(0xC092020Cu), (unsigned)MEM(0xC0920210u), (unsigned)MEM(0xC0920220u));
}
/* data audio snimku blk od bajtu off do dst (blk mimo stopu / chybi ⇒ ticho); vola start i callback */
static uint32_t au_fill(uint8_t *dst, int32_t blk, uint32_t off)
{
    uint32_t len = au_bsz - off;
    FILE *f = (blk >= 0 && (uint32_t)blk < au_n && au_off[blk] != AU_NONE) ? au_f[au_fi[blk]] : 0;
    if (!f) { memset(dst, 0, len); return len; }
    uint32_t t0 = (uint32_t)get_ms_clock(), pos = au_off[blk] + off;
    int r = (FIO_SeekSkipFile(f, (int64_t)pos, SEEK_SET) == (int64_t)pos) ? FIO_ReadFile(f, dst, len) : -1;
    uint32_t dt = (uint32_t)get_ms_clock() - t0; if (dt > au_rd_max) au_rd_max = dt;
    if (r != (int)len) { au_rd_err++; if (r < 0) r = 0; memset(dst + r, 0, len - (uint32_t)r); }
    return len;
}
static void au_cbr(void *arg, int code, int n)
{
    uint32_t st = MEM(AU_ASIF_CTX + 0xCu);   /* udalost, kvuli ktere uloha ASIF vola (pred volanim se nenuluje) */
    au_cb[code & 7]++;
    if (!(st & 0x100u)) { au_cb_adc++; return; }   /* ADC (Canon vstup) — ne nase */
    if (!au_run) return;
    if (code == 1) { au_stall = 1; return; }       /* DAC dobehl bez dalsiho bufferu: podteceni nebo konec stopy */
    if (code != 2) return;
    au_busy = 1;
    int i = au_fin, j = (i + 2) % AU_NB;   /* i dohral, i+1 hraje, j = dalsi pripraveny */
    au_played += au_len[i];
    int32_t d = (int32_t)((uint64_t)au_played * 1000u / au_bps) - (int32_t)((uint32_t)get_ms_clock() - au_t_start);
    au_dr_last = d; if (d < au_dr_min) au_dr_min = d; if (d > au_dr_max) au_dr_max = d;
    if (au_ok[j]) { if (au_run) { SetNextASIFDACBuffer(au_buf[j], (int)au_len[j]); au_fed++; } }
    else au_end = 1;   /* konec stopy: nic nepodat ⇒ dohraje, pak kod 1 */
    if (au_run && au_nb < au_n) { au_len[i] = au_fill(au_buf[i], (int32_t)au_nb, 0); au_ok[i] = 1; au_nb++; } else au_ok[i] = 0;
    au_fin = (i + 1) % AU_NB;
    au_busy = 0;
}
static void au_stop_cbr(void *arg, int code, int n) { }
static void au_close(void) { for (int q = 0; q < 2; q++) if (au_f[q]) { FIO_CloseFile(au_f[q]); au_f[q] = 0; } }
static void au_stop(void)
{
    if (!au_dma) return;
    au_run = 0;
    { uint32_t t = (uint32_t)get_ms_clock(); while (au_busy && (uint32_t)get_ms_clock() - t < 500u) msleep(5); }
    if (!au_stall) StopASIFDMADAC(au_stop_cbr, 0);   /* Canon SoundDevStopOut taky jen kdyz jeste bezi (po kodu 1 ne) */
    au_dma = 0; au_stops++; au_t_stop = (uint32_t)get_ms_clock();
}
static void au_start(void)
{
    if (!au_raw) { au_raw = malloc(AU_NB * AU_BMAX + 64u); sync_caches(); if (!au_raw) { SP("ZVUK: neni pamet\n"); au_dis = 1; return; }
        au_buf[0] = (uint8_t *)((((uint32_t)au_raw + 31u) & ~31u) | 0x40000000u); for (int q = 1; q < AU_NB; q++) au_buf[q] = au_buf[q - 1] + AU_BMAX; }   /* nekesovany alias: FIO i DAC primo */
    if (!MEM(AU_ASIF_CTX + 4u) || !MEM(AU_AIC_CTX + 0xCu)) { SP("ZVUK: ASIF/AudioIC neinicializovano (%d/%d) ⇒ bez zvuku\n", (int)MEM(AU_ASIF_CTX + 4u), (int)MEM(AU_AIC_CTX + 0xCu)); au_dis = 1; return; }
    for (int q = 0; q < 2; q++) if (!au_f[q] && pr_path[q][0]) au_f[q] = FIO_OpenFile(pr_path[q], O_RDONLY | O_SYNC);
    if (!au_logged) { au_logged = 1; au_state_sp("pred startem"); }
    au_bps = au_rate * au_ch * 2u;
    SetSamplingRate((int)au_rate, 1);
    if (au_ch == 2u) au_dac_st16(); else au_dac_mo16();
    if (!au_pow) { PowerAudioOutput(); au_pow = 1; }   /* sluchatka: Canon ceka ~200 ms (DelayHeadPhoneOut) ⇒ jen 1× za sezeni */
    SetAudioVolumeOut(pl_snd); au_vol = (uint32_t)pl_snd;
    /* pozice: cas videa (od 1. snimku) − posun zvuku */
    uint32_t tc = (uint32_t)get_ms_clock(), kt = pl_t_base, kf = pl_fr_base;
    int64_t tv_us = (int64_t)(kf - pv_fr[0]) * pl_inf.fpsd * 1000000 / (pl_inf.fpsn ? pl_inf.fpsn : 24000u) + (int64_t)(int32_t)(tc - kt) * 1000;
    int64_t pos = (tv_us - au_t0_us) * (int64_t)au_bps / 1000000; pos -= pos % (int64_t)(au_ch * 2u);
    int64_t blk = pos >= 0 ? pos / au_bsz : -((-pos + au_bsz - 1) / au_bsz);
    uint32_t off = (uint32_t)(pos - blk * (int64_t)au_bsz);
    if (blk >= (int64_t)au_n) { au_end = 1; au_key_t = kt; au_key_fr = kf; return; }   /* za koncem stopy ⇒ do dalsiho skoku nic */
    au_len[0] = au_fill(au_buf[0], (int32_t)blk, off); au_ok[0] = 1;
    for (int q = 1; q < AU_NB; q++) { int64_t b = blk + q; au_ok[q] = b < (int64_t)au_n; au_len[q] = au_ok[q] ? au_fill(au_buf[q], (int32_t)b, 0) : 0; }
    /* cteni trvalo ⇒ preskocit tolik dat v 1. bufferu (jinak by zvuk byl o dobu cteni pozadu) */
    uint32_t sk = ((uint32_t)get_ms_clock() - tc) * au_bps / 1000u; sk -= sk % (au_ch * 2u); if (sk + 4096u > au_len[0]) sk = 0; if (sk > au_skip_max) au_skip_max = sk;
    au_nb = (uint32_t)(blk + AU_NB); au_fin = 0; au_played = 0; au_stall = 0; au_end = 0; au_busy = 0;
    au_len[0] -= sk; au_dr_last = 0;
    au_key_t = kt; au_key_fr = kf; au_run = 1; au_dma = 1; au_starts++;
    au_t_start = (uint32_t)get_ms_clock();
    StartASIFDMADAC(au_buf[0] + sk, (int)au_len[0], au_ok[1] ? au_buf[1] : 0, au_ok[1] ? (int)au_len[1] : 0, au_cbr, 0);
}
/* rizeni z ulohy prehravace (pl_dec_loop, kazde kolo): zvuk ma hrat ⇔ realny cas, hraje, nic se nemeni */
static void au_tick(void)
{
    int want = pl_snd && !pl_mute && au_clip_ok() && pl_rt && !pl_slow_on() && pl_streaming && !pr_stop && !pl_quit && pl_mode == 0 && !pl_pause && !pl_eof && !pl_loading && !pl_switching
               && !pl_need1 && !pl_clk_wait && pl_clip_req < 0 && pl_seek_k < 0 && pl_del_req == -1 && !pl_del_dlg && pv_n;
    if (au_dma && (!want || au_key_t != pl_t_base || au_key_fr != pl_fr_base || au_stall)) {
        if (au_stall && !au_end && want) au_under++;
        if (au_end) au_ends++;
        au_stop();
    }
    if (!want || au_dis) { au_end = 0; return; }
    if (au_end && au_key_t == pl_t_base && au_key_fr == pl_fr_base) return;   /* stopa dohrala ⇒ do dalsiho skoku ticho */
    if (!au_dma && (uint32_t)get_ms_clock() - au_t_stop >= 150u) au_start();
    if (au_dma && au_vol != (uint32_t)pl_snd) { SetAudioVolumeOut(pl_snd); au_vol = (uint32_t)pl_snd; }
}
static void au_session_end(void)   /* uloha prehravace, po konci proudu */
{
    if (pl_shut) { au_run = 0; return; }   /* vypinani: zadny uklid (PL24) */
    au_stop(); au_close(); au_dis = 0;
    if (au_pow) { au_unpower(); au_pow = 0; }
    if (au_starts || au_logged) {
        SP("ZVUK AU1: startu %d, zastaveni %d, podteceni %d, konec stopy %d | callback kody 1:%d 2:%d 3:%d 4:%d, ADC udalosti %d | podano %d bufferu, cteni max %d ms, chyb %d, preskok max %d B | drift posl. %d ms (min %d, max %d)\n",
           (int)au_starts, (int)au_stops, (int)au_under, (int)au_ends, (int)au_cb[1], (int)au_cb[2], (int)au_cb[3], (int)au_cb[4], (int)au_cb_adc, (int)au_fed, (int)au_rd_max, (int)au_rd_err, (int)au_skip_max,
           (int)au_dr_last, (int)au_dr_min, (int)au_dr_max);
        au_state_sp("po konci");
    }
    au_starts = au_stops = au_under = au_ends = au_fed = au_rd_max = au_rd_err = au_cb_adc = au_skip_max = 0; au_dr_min = au_dr_max = 0; for (int i = 0; i < 8; i++) au_cb[i] = 0; au_logged = 0;
    if (au_raw) { free(au_raw); au_raw = 0; }
}
/* RC13 (03.11.): pasivni sonda ZP1 (YUV pasu v nativu 4×/s) odstranena — otazka zodpovezena: pas mimo klip 3x3 16:9 = stara VRAM [M FX474]
 * ⇒ oprava „to169“ (orez, pas cerny); podklad research_2026_11_02_3x3crop/R2. FBG1 hlidac (fbg_tick) zustava (funkcni pojistka). */
static void pb2_dump(void)
{
    {   struct lvplay_tframe f = { .W = pl_W, .H = pl_H, .pitch = D_PITCH, .log = pl_log, .log_n = &ser_sn, .log_sz = PL_LOG_SZ }; pl_tp(LVPLAY_TP_CLIP_END, &f); }   /* UK9: FXC3 + PB2 radky + nulovani klipu (vzorkovac lvtest) */
    SP("FBG1 Canon kresleni po zabrani GUI 86: obnoveno %d (prvni po %d ms) | prepnuto prehravacem %d\n", (int)pl_fbg_n, (int)pl_fbg_first, pl_xm_active);
    SP("PB7 obsah dekodu: snimku %d, shodnych s predchozim %d, nejdelsi beh %d (od k %d, t %d ms od startu proudu)\n", (int)pb7_n, (int)pb7_same, (int)pb7_max, (int)pb7_maxk, (int)pb7_maxt);
    if (&lvfix_pz7) SP("PZ7 zdroj kopie zoomu HDMI: vzorku %d, zmen %d, nejdelsi beh beze zmeny %d kopii (od t %d ms od startu proudu), posledni beh %d\n",
                       (int)lvfix_pz7[0], (int)lvfix_pz7[1], (int)lvfix_pz7[2], lvfix_pz7[3] ? (int)(lvfix_pz7[3] - pl_t_start) : -1, (int)lvfix_pz7[4]);
    if (&lvfix_cr86) SP("CR86 (kumul. t=%d): L1 %d L0 %d P %d M %d N %d | L t %d %d %d %d | FBW %d max %d ms posl %d | PL42 otevreni %d pri 86 %d posl %d\n",
                        (int)get_ms_clock(), (int)lvfix_cr86[0], (int)lvfix_cr86[1], (int)lvfix_cr86[2], (int)lvfix_cr86[3], (int)lvfix_cr86[4], (int)lvfix_cr86[5], (int)lvfix_cr86[6], (int)lvfix_cr86[7], (int)lvfix_cr86[8],
                        (int)lvfix_cr86[9], (int)lvfix_cr86[10], (int)lvfix_cr86[11], (int)lvfix_cr86[12], (int)lvfix_cr86[13], (int)lvfix_cr86[14]);
    SP("GL86: drzeno %d sundano %d posledni drzeni %d ms\n", (int)gl86_n, (int)gl86_un, (int)gl86_ms);
    SP("GL86E enable blokovano (kumul.): Loading %d, GUI 86 po odkryti %d, jinde %d | LR %x %x %x %x posl t %d | patch ret %d pokusu %d ins %x rb %x ted %x | odchod 86 konec %d ms (max %d, strop %d x), sundano %d, h86 %x\n",
       (int)gl86e_n[0], (int)gl86e_n[1], (int)gl86e_n[2], (unsigned)gl86e_lr[0], (unsigned)gl86e_lr[1], (unsigned)gl86e_lr[2], (unsigned)gl86e_lr[3], (int)gl86e_t,
       gl86e_pret, (int)gl86e_try, (unsigned)gl86e_ins, (unsigned)gl86e_rb, (unsigned)MEM((uint32_t)&canon_gui_enable_front_buffer), (int)gl86e_wait, (int)gl86e_waitmax, (int)gl86e_cap, (int)gl86e_rel, (unsigned)gl86e_h);
    {   const uint32_t dpx = cw_px(MEM(0x32334u)), opx = cw_px(MEM(0x32338u)), re = (uint32_t)bmp_vram_real(), id = (uint32_t)bmp_vram_idle();   /* CW1: premisa ML idle = Canon offscreen */
        SP("CW1 konfig: dpx %x opx %x real %x idle %x | idle=opx %d real=dpx %d | gate %d | flipu %d, zmen real %d, gate 1>0 %d (vzorku %d, kumul.) | posl flip t=%d, pl_gui(1) t=%d | Loading poskozen po predani %d\n",
           (unsigned)dpx, (unsigned)opx, (unsigned)re, (unsigned)id, (cw_vs(id) & 0x3FFFFFFFu) == (opx & 0x3FFFFFFFu), (cw_vs(re) & 0x3FFFFFFFu) == (dpx & 0x3FFFFFFFu),   /* FX564 [M]: Canon uklada nekesovanou adresu (0x40000000) */ (int)MEM(0x32334u + 0x2Cu), (int)cw_flip, (int)cw_realch, (int)cw_g10, (int)cw_n, (int)cw_tflip, (int)cw_t1, (int)cw_dmg); }
    SP("PC1 kryt (kumul.): izolaci palety %d, Canon prepsal %d x, Canon zmenil tabulku %d x, displej/pauza LV %d x, ted %d | predano lvfix a1 %d (prevzal %d, pojistka 800 ms %d) | bez vlastnika %d\n",
       (int)cov_n, (int)cov_re, (int)cov_tab, (int)cov_dsp, (int)cov_iso, (int)cov_ho_n, (int)cov_ho_lv, (int)cov_ho_fb, (int)cov_orph);
    SP("CR86 lvplay otevreni gate (kumul.) xs/pl_gui0/navrat/quiet: %d %d %d %d | pri GUI 86: %d %d %d %d | posl t %d %d %d %d\n", (int)pl_fbo[0], (int)pl_fbo[1], (int)pl_fbo[2], (int)pl_fbo[3],
       (int)pl_fbo86[0], (int)pl_fbo86[1], (int)pl_fbo86[2], (int)pl_fbo86[3], (int)pl_fbo86_t[0], (int)pl_fbo86_t[1], (int)pl_fbo86_t[2], (int)pl_fbo86_t[3]);
}
/* PB1: vypis casove osy posledniho klipu (pri prepnuti klipu a na konci sezeni) + nulovani */
static void pb1_dump(const char *tag)
{
    uint32_t c = tl_cnt ? tl_cnt : 1u;
    SP("PB1 %s — %s: v realnem case (od 30. sn.) %d dekodu: rezie volani mimo HW prum %d ms, cekani mezi dekody prum %d ms | TryLock prum %d.%d pokusu, %d ms\n",
       tag, pr_m ? pl_base(pr_m->path) : "-", (int)tl_cnt, (int)(tl_ovsum / c), (int)(tl_wsum / c), (int)(tl_lksum / c), (int)(tl_lksum * 10u / c % 10u), (int)(tl_lkus / c / 1000u));
    if (tl_n) { SP("PB1 TL dekod (t ms od startu | k snimek, ck hodiny | w = od konce minuleho dekodu | tt volani | hw | age = buffer cekal | l/e/n = zahozene stare / predcasne / bez bufferu | lk = pokusu TryLock / ms):\n");
        for (uint32_t q = 0; q < tl_n; q++) SP(" %d k%d ck%d w%d tt%d hw%d age%d l%d e%d n%d lk%d/%d\n", (int)tl_t[q], tl_k[q], tl_ck[q], tl_w[q], tl_tt[q], tl_hw[q], tl_age[q], tl_fl[q] & 0xF, (tl_fl[q] >> 4) & 0xF, tl_fl[q] >> 8, tl_lk[q], tl_lkm[q]); }
    if (tr_n) { SP("PB1 TL cteni (t ms | karta | k snimek, ck hodiny pri dokonceni | dt ms):\n");
        for (uint32_t q = 0; q < tr_n; q++) SP(" %d %s k%d ck%d dt%d\n", (int)tr_t[q], tr_fi[q] ? "B" : "A", tr_k[q], tr_ck[q], tr_dt[q]); }
    pb2_dump();   /* PB2 */
    tl_n = 0; tr_n = 0; tl_wsum = tl_ovsum = tl_cnt = tl_lksum = tl_lkus = 0; tl_ok0 = pr_ok;
}
/* LP2 (05.10.) — DEKODER BEZI V ULOZE SEZENI (driv vlastni uloha pl_dec). Tabulka uloh DryOS je plna od startu (101/104),
 * prehravac bral 4 ⇒ ted 3 (lvplay + 2 ctecky). Proud HW cesty (lvfix stream_poll) se hlida tady na zacatku kazdeho kola
 * (po >= 20 ms, pri pr_stop hned) — konec proudu = konec smycky. Hlidac zaseknuti (PS2) bezi z rl_task (pl_step). */
static void pl_dec_loop(void)
{
    pr_run = 1;
    uint32_t slot = pl_nring > 1u ? 1u : 0u, tlast = (uint32_t)get_ms_clock(), tpoll = tlast;   /* PL58D: 5.8K 1 slot (zobrazuje se kompakt, ne slot) */
    for (;;) {
        {   uint32_t tn = (uint32_t)get_ms_clock();
            if (pr_stop || tn - tpoll >= 20u) { tpoll = tn; if (lg->kind == LVM_X5 ? lf->x5_poll(tn) : lf->stream_poll(tn)) break; if (pr_stop) { msleep(20); continue; } }   /* pr_stop jen s quit/shut ⇒ poll brzy skonci; PLAY1: x5 = konec a1 / quit */
            if (!pl_pause && !pl_loading && pv_n && pl_clip_req < 0) pl_play_ms += tn - tlast;
            tlast = tn; }
        au_tick();   /* AU1 */
        if (pl_gal_relaunch_req) { pl_gal_relaunch_req = 0; pl_relaunch = pl_cur_clip; pl_relaunch_gal = 1; xs_start("Loading gallery"); pl_quit = 1;   /* FX281 (user): galerie = jen „Loading“; LD3 */ SP("PX8 GALERIE ⇒ RESTART sezeni (%s)\n", gal_full && !gal_big ? "FX288 do 3x3" : "z 1x3 16:9 do 2.46"); }
        if (pl_del_req >= 0 || pl_del_req == -2) {   /* PL17: smazat klip — zastavit ctecky, zavrit soubory, smazat, znovu seznam; PL73: −2 = vsechny oznacene */
            int c = pl_del_req; pl_del_req = -1;
            pl_del_stop = 0; pl_del_cov = 1; if (!xs_on) { xs_start(c == -2 ? "Deleting clips" : "Deleting clip"); xs_keep = 1; }   /* DLC1: kryt hned (klavesy KL1) */
            pl_hold = 1; pl_gen++;
            { uint32_t tw = (uint32_t)get_ms_clock(); while ((!rd_idle[0] || !rd_idle[1]) && (uint32_t)get_ms_clock() - tw < 8000u) msleep(10); }
            for (int b = 0; b < PL_NSB; b++) pl_bst[b] = 0;
            for (int q = 0; q < 2; q++) if (pl_f[q]) { FIO_CloseFile(pl_f[q]); pl_f[q] = 0; }
            au_stop(); au_close();   /* AU1 */
            if (c == -2) {
                uint32_t t0 = (uint32_t)get_ms_clock(); int tot = pl_del_all ? ser_mlv_total : pl_mk_count(), k = 0, ok = 0, nf = 0, first = -1, pass = 0;
                pl_del_k = 0; pl_del_n = tot > 0 ? tot : 1;   /* DEL1 */
                for (;;) {   /* PL74: „vse na karte“ ⇒ po davce znovu seznam a dalsi davka, dokud karta neni prazdna */
                    int dn = 0;
                    for (int i = 0; i < ser_nmlv && !pl_del_stop && !pl_shut && !pl_pwr_ev; i++) if (pl_del_all || ser_mlv[i].mk) {   /* DLC1: MENU / vypinac = konec po tomto klipu */
                        k++; if (k > pl_del_n) pl_del_n = k; pl_del_k = k; SP("MAZU %d/%d\n", k, pl_del_n);   /* DEL1: stav pro galerii (driv hlaska na 4 s) */
                        if (pl_del_n > 1) snprintf(xs_sub, sizeof(xs_sub), "Deleting %d/%d", k, pl_del_n);   /* DLC1: postup na krytu (tecky kresli ld_text) */
                        int nd = pl_delete_clip(&ser_mlv[i]); nf += nd; if (nd > 0) { ok++; dn++; }
                        if (pl_del_all) SP("%s ", pl_base(ser_mlv[i].path)); else SP("SMAZANO (vyber) %s: souboru %d\n", ser_mlv[i].path, nd);
                        if (first < 0) first = i;   /* kurzor pak na misto prvniho smazaneho */
                    }
                    if (!pl_del_all || !dn || ++pass >= 64 || pl_del_stop || pl_shut || pl_pwr_ev) break;
                    pl_rescan(); if (ser_nmlv < 1) break;
                }
                SP("\nSMAZANI VYBERU%s: klipu %d/%d, souboru %d, davek %d, %d ms | DLC1 kryt %d, MENU stop %d, vypinac %d\n", pl_del_all ? " (VSE NA KARTE)" : "", ok, tot, nf, pass + 1, (int)((uint32_t)get_ms_clock() - t0),
                   (int)pl_del_cov, (int)pl_del_stop, (int)(pl_shut || pl_pwr_ev));
                pl_mk_clear(); pl_gal_selm = 0; pl_del_all = 0;   /* DEL1: vyber zavrit PRED koncem stavu mazani ⇒ SELECT uz neblikne */
                if (ok >= tot) PL_MSG("Deleted %d clip%s", ok, ok == 1 ? "" : "s"); else if (pl_del_stop) PL_MSG("Stopped: deleted %d of %d clips", ok, tot); else PL_MSG("Deleted %d of %d clips", ok, tot);
                pl_del_n = 0;
                c = first < 0 ? 0 : first;
            } else if (c < ser_nmlv) {
                char nm[20]; snprintf(nm, sizeof(nm), "%s", pl_base(ser_mlv[c].path));
                pl_del_k = 1; pl_del_n = 1;   /* DEL1 */
                int nd = pl_delete_clip(&ser_mlv[c]);
                SP("SMAZANO %s: souboru %d\n", ser_mlv[c].path, nd);
                if (nd > 0) PL_MSG("Deleted %s", nm); else PL_MSG("Delete failed");
                pl_del_n = 0;
            }
            if (pl_del_cov) { pl_del_cov = 0; if (xs_on && !pl_shut && !pl_pwr_ev) { xs_stop(0); xs_unpatch(); bmp_fill(COLOR_EMPTY, 0, 0, 720, 480); cov_stop(); } }   /* DLC1: jako odkryti sezeni (GL86); po vypinaci nic */
            pl_rescan();
            if (ser_nmlv < 1) { pl_quit = 1; continue; }
            if (c >= ser_nmlv) c = ser_nmlv - 1;
            if (pl_mode == 1) { pl_gal_sel = c; pl_gal_dirty = 1; pl_gal_old = -1; }
            else { pl_pause = 1; pl_switching = 1; pl_clip_req = c; }
            continue;
        }
        if (pl_mode == 1) { if (!pl_hold) pl_hold = 1; for (int b = 0; b < PL_NSB; b++) if (pl_bst[b] == 2u) pl_bst[b] = 0;
            if (!rd_idle[0] || !rd_idle[1]) { msleep(5); continue; }
            pl_gal_tick(&slot); continue; }   /* PL15: galerie */
        if (pl_clip_req >= 0) {   /* jiny klip: zastavit ctecky, nacist, znovu */
            pl_hold = 1; pl_gen++; au_stop(); au_close();   /* AU1 */
            if (tl_cnt || tr_n || pl_tp(LVPLAY_TP_CLIP_N, 0)) pb1_dump("prepnuti klipu");   /* PB1, PB2 (UK9: vzorku klipu u vzorkovace) */
            uint32_t tw = (uint32_t)get_ms_clock();
            while ((!rd_idle[0] || !rd_idle[1]) && (uint32_t)get_ms_clock() - tw < 8000u) msleep(10);
            for (int b = 0; b < PL_NSB; b++) pl_bst[b] = 0;
            int c = pl_clip_req; pl_clip_req = -1; pl_switching = 1;
            SP("PREPNUTI klip %d -> %d t=%d dek %d ctecky idle %d/%d (cekano %d ms)\n", pl_cur_clip, c, (int)get_ms_clock(), (int)pr_ok, rd_idle[0], rd_idle[1], (int)((uint32_t)get_ms_clock() - tw));   /* PS1 */
            if (pl_gal_wipe) { pl_gal_wipe = 0; pl_gal_wipe_now(); }
            if (pl_load(c)) { pl_ring_black();   /* PH4: novy obdelnik klipu (2.39 / 2.20 / 5.7K v ramu 2.46 bez restartu) */
                              uint32_t kk = pl_kelvin(); if ((uint32_t)lens_info.kelvin != kk || lens_info.wb_mode != 9) lens_set_kelvin((int)kk); }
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
        if (pl_clk_wait) {   /* PL32: start — cekat, az LV cesta zobrazi 1. snimek, pak hodiny od nej (jinak skok o ~0,5 s) */
            if (!ser_shown_n) { msleep(3); continue; }
            pl_fr_base = pv_fr[pl_cur_k]; pl_t_base = (uint32_t)get_ms_clock(); pl_clk_wait = 0;
        }
        uint32_t g = pl_gen;
        pl_flush_stale(g);
        fbg_tick();   /* FBG1 */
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
        static uint32_t tl_end = 0, tl_late0 = 0, tl_early0 = 0, tl_dcw0 = 0; const int tl_on = PL_DBGKIT, tl_rec = tl_on && pl_rt && !pl_pause && !pl_need1 && pr_ok - tl_ok0 >= 30u;   /* PB1 (jen kit) */
        uint32_t tl_ckv = pl_clock_k(0), tl_wait = tl_end && tl_rec ? t0 - tl_end : 0, tl_agev = t0 - pl_bt[pick];
        int r = lf->dec_live(pl_sb[pick], pv_sz[k], pr_ring[slot] + PL_DOFF(), pl_W, pl_H, pl_pitch, &tus);   /* PLAY1: roztec slotu */
        if (pl_tprobe) { struct lvplay_tframe f = { .src = pl_sb[pick], .src_sz = pv_sz[k] }; pl_tprobe->ev(LVPLAY_TP_DECODED, &f); }   /* PB4 (UK9 vzorkovac): zdroj jeste drzi dekoder */
        pl_bst[pick] = 0;
        uint32_t tt = (uint32_t)get_ms_clock() - t0;
        if (tl_on) { uint32_t tl_d[10] = { 0 }; lf->dec_diag(tl_d, 10);   /* FX67 */
        if (tl_rec) { tl_wsum += tl_wait; tl_ovsum += tt > tus / 1000u ? tt - tus / 1000u : 0; tl_cnt++; tl_lksum += tl_d[8]; tl_lkus += tl_d[9];
            if (tl_n < TL_N) { uint32_t q = tl_n++; tl_k[q] = (uint16_t)k; tl_lk[q] = (uint8_t)tl_d[8]; tl_lkm[q] = (uint8_t)(tl_d[9] / 1000u > 255u ? 255u : tl_d[9] / 1000u); tl_ck[q] = (uint16_t)tl_ckv; tl_w[q] = (uint16_t)tl_wait; tl_tt[q] = (uint16_t)tt; tl_hw[q] = (uint16_t)(tus / 1000u);
                tl_age[q] = (uint16_t)(tl_agev > 65535u ? 65535u : tl_agev); tl_t[q] = t0 - pl_t_start;
                tl_fl[q] = (uint16_t)(((pl_late - tl_late0) & 0xFu) | ((pl_early - tl_early0) & 0xFu) << 4 | ((dc_wait - tl_dcw0) > 255u ? 255u : (dc_wait - tl_dcw0)) << 8); } }
        tl_end = (uint32_t)get_ms_clock(); tl_late0 = pl_late; tl_early0 = pl_early; tl_dcw0 = dc_wait; }
        if (r == 1 && pl_bg[pick] == g) {
            if (k == 0 && lg->thm_on_play && pr_m && gt_buf && !gal_thm_exists(pr_m)) { int sh = pl_slot_of(ser_show), st = 0; while (st == (int)slot || st == sh) st++;   /* PL18: staging = volny slot kruhu */
                gal_thumb_save_img((const uint8_t *)(((uint32_t)pr_ring[slot] & ~0x40000000u) + PL_DOFF()), pr_ring[st], pr_m, 1); gal_play_n++; }   /* GL7 */
            ser_show = pl_og_ses ? pl_og_pack(pr_ring[slot]) : ((uint32_t)pr_ring[slot] & ~0x40000000u) + pl_show_off();   /* PLAY1: v 1x1 radek 0 RAW; PL58D: kompakt az po cele kopii */
            if (PL_DBGKIT && k != pb7_k) {   /* FX527 PB7: otisk obsahu (64 slov, prvni 2 MB oblasti klipu; nekesovane); UK6 jen kit */
                const uint32_t u = (((uint32_t)pr_ring[slot] & 0x1FFFFFFFu) | 0x40000000u) + PL_DOFF(); uint32_t h = 0;
                for (uint32_t i = 0; i < 64u; i++) h = (h << 7 | h >> 25) ^ MEM((u + i * 32749u + 1024u) & ~3u);
                if (pb7_n && h == pb7_h) { if (!pb7_run) { pb7_runk = k; pb7_runt = (uint32_t)get_ms_clock() - pl_t_start; } pb7_run++; pb7_same++;
                    if (pb7_run > pb7_max) { pb7_max = pb7_run; pb7_maxk = pb7_runk; pb7_maxt = pb7_runt; } }
                else pb7_run = 0;
                pb7_n++; pb7_h = h; pb7_k = k; }
            if (pl_tprobe && lg->kind != LVM_X5) { struct lvplay_tframe f = { .img = pr_ring[slot] + PL_DOFF(), .k = k, .slot = slot, .W = pl_W, .H = pl_H, .pitch = pl_pitch, .t_start = pl_t_start, .nkeys = pl_nkeys };
                pl_tprobe->ev(LVPLAY_TP_SHOWN, &f); }   /* PB2 (UK9 vzorkovac; roztec D_PITCH) */
            if (!pl_pause && pl_rt && k > pl_cur_k) { pl_play_shown++; pl_play_gap += k - pl_cur_k - 1u; }
            if (pl_need1 && pl_rt && !pl_pause) { pl_fr_base = pv_fr[k]; pl_t_base = (uint32_t)get_ms_clock(); }   /* PL33: bez +42 (zaporny rozdil ⇒ hned „konec klipu“) */   /* PL32: hodiny od zobrazeneho snimku (skok/klip/smycka) */
            pl_cur_k = k; pl_cur_fr = pv_fr[k]; pr_ok++; slot = (slot + 1u) % pl_nring; pl_need1 = 0; pl_switching = 0;   /* PLAY1: 1x1 = 2 sloty */
        }
        else if (r != 1) { pr_bad++; pr_last_err = (uint32_t)r; msleep(20); if (pl_need1) { pl_cur_k = k; pl_need1 = 0; } }
        pr_dsum += tus; if (tus > pr_dmax) pr_dmax = tus; pr_tsum += tt; if (tt > pr_tmax) pr_tmax = tt;
        pl_dec_busy = 0;
    }
    pr_run = 0;
}
/* ── sezeni: pamet, 1. klip, (1× od zapnuti) referencni dekod v pauze + kontrola umisteni, proud, uklid ── */
/* Konec sezeni BEZ Pause/Resume (FX576, uklid FX580; memory HLAVNI_POZNATEK_prazdny_REC_po_prehravaci_ILIM_2026_11_10): prazdny 1. REC po prehravaci
 * (FX72 09.10. ⇒ PB6 = Pause/Resume LV na konci kazdeho sezeni, LCD zhasl) byl orez C0F085B0 vraceny lvfixem po dekodu, ne stav LV ⇒ PB6 pryc
 * [M FX575 9/9 PLNY, FX576 T2 All 97/97 + 30 sezeni bez P/R]. 1x3 / nativ: stream_end S bounce; 1x1: a1 bezi dal. */
static volatile uint32_t pl_end_n = 0;
static int pl_nobnc_ok(void)   /* FX298 D-SE: po proudu hned restart PX6 do jineho rezimu, ktery NENI 1x3 (relaunch do 1x3 bounce potrebuje, BOD1 §4d) */
{
    if (pl_shut || RECORDING || !lv) return 0;   /* po vypinaci (pl_pwr_ev, deklarace nize) bounce odpadne taky — pravidlo 1 */
    if (pl_relaunch < 0 || pl_relaunch >= ser_nmlv) return 0;   /* konec sezeni ⇒ bounce ve stream_end (FX580: bez PB6) */
    int t;   /* cilova trida: 1 = 1x3, 2 = 3x3, 4 = 1x1 */
    if (pl_relaunch_gal) t = (gal_full && !gal_big) ? 2 : 1;
    else if (pl_rl_tgt) t = (pl_rl_tgt & 0xFF) == 4 ? 4 : (pl_rl_tgt & 0xFF) == 2 ? 2 : 1;
    else t = pl_kind_of(&ser_mlv[pl_relaunch]) == LVM_13 ? 1 : 2;   /* PX1 / PX8 */
    const int cur = lg->kind == LVM_13 ? 1 : lg->kind == LVM_X5 ? 4 : 2;
    return t != 1 && t != cur;   /* jiny NE-1x3 rezim ⇒ PX6 restartuje LV stejne */
}
static void pl_session(void)
{
    static uint8_t *raw_bufs[PR_NB]; uint32_t nb = 0, RB = D_PITCH * (D_ROWS + 64u), NBW = PR_NB;
    const int x5 = lg->kind == LVM_X5;   /* PLAY1 */
    pl_sbsz = PL_SBSZ_13; pl_pitch = D_PITCH; pl_nring = PR_NB;
    if (x5) {   /* PLAY1: slot = replika RAW (roztec RAW × (radky nad r. 0 + max(RAW vyska, dosah RD))), 2 sloty, zdroje 7,25 MB */
        uint32_t g[5] = { 0 }; if (!lf->x5_geo(g, 5)) { PL_MSG("1x1 preview not running - wait for the picture"); return; }
        for (int q = 0; q < 5; q++) pl_x5g[q] = g[q];
        pl_pitch = g[0]; RB = g[0] * (g[3] + (g[4] > g[1] ? g[4] : g[1]) + 2u); NBW = 2u; pl_nring = 2u; pl_sbsz = PL_SBSZ_X5;
        SP("PLAY1 1x1: roztec %d, RAW %dx%d, RD nad r. 0 %d r. / od r. 0 %d r. ⇒ slot %d B x %d, zdroj %d B x %d\n", (int)g[0], (int)g[2], (int)g[1], (int)g[3], (int)g[4], (int)RB, (int)NBW, (int)pl_sbsz, PL_NSB);
    }
    for (int k = 0; k < PR_NB; k++) pr_ring[k] = 0;   /* PLAY1: zadne stare ukazatele (1x1 jen 2 sloty) */
    pl_af_ses = 0; pl_og_ses = 0; pl_rb_rows = 0; pl_nsb = PL_NSB;
    if (!x5 && !pl_gal_start && pl_nat && pl_menu_sel >= 0 && pl_menu_sel < ser_nmlv) {   /* AF1 / PL58D: klip, kterym sezeni zacina, urci slot PRED alokaci (B_PLAY §7 PAST a) */
        uint8_t *hb = malloc(8192u + 64u);
        if (hb) {
            sync_caches(); uint8_t *ob = pl_hbuf; pl_hbuf = (uint8_t *)((((uint32_t)hb + 63u) & ~63u) | 0x40000000u);   /* jako PX1 v pl_step */
            ser_mlv_t *m = &ser_mlv[pl_menu_sel];
            if (pl_head(m) && (pl_inf.vcls & 0x20u)) {
                if (pl_og(m)) {   /* PL58D: 5.8K — slot = horni mez pl_og_geo pro H <= Hb (1 blok SRM, jen dekoder), kompakt 2 x 3640 x (Hb + 62), zdroje 2 x PL_SBSZ_OG; pl_load overi presne */
                    const uint32_t Hb = lf->nat_H() > 1290u ? lf->nat_H() : 1290u; uint32_t P = 0, h0 = 0, s0 = 0;
                    RB = pl_og_geo(m, Hb, &P, &h0, &s0); NBW = 1u; pl_nring = 1u; pl_sbsz = PL_SBSZ_OG; pl_nsb = 2u; pl_pitch = P; pl_og_ses = 1; pl_ogc_rows = Hb + 62u;
                    SP("PL58D SEZENI 5.8K %s %dx%d @%d,%d (1. VIDF %d B): CESTA KOMPAKT (sev 0: dekod do 1 slotu SRM, ktery se nezobrazuje; RD cte kompakt 2 x %d B, prepnuti az po cele kopii;"
                       " 2 sloty SRM ne — 2. blok SRM za prehravace nezmeren, FX678 [user] sev) | slot %d B (roztec %d, klip od r. %d, radek 0 IN-A +%d B), zdroj %d B x %d (H nativu %d)\n",
                       pl_base(m->path), m->xr, m->yr, (int)pl_inf.cx, (int)pl_inf.cy, (int)pl_inf.v0sz, (int)(pl_ogc_rows * D_PITCH), (int)RB, (int)P, (int)h0, (int)s0, (int)pl_sbsz, (int)pl_nsb, (int)lf->nat_H());
                } else if (pl_af(m)) {   /* slot = horni mez pl_af_geo pro H <= Hb: cy + 1 + 3·(Hb + 62) + 70 (pl_load overi presne a pripadne 1× restartuje) */
                    const uint32_t Hb = lf->nat_H() > 1290u ? lf->nat_H() : 1290u, rows = pl_inf.cy + 3u * Hb + 257u;
                    RB = D_PITCH * rows; NBW = 2u; pl_nring = 2u; pl_sbsz = PL_SBSZ_X5; pl_af_ses = 1;
                    SP("AF1 SEZENI 5.7K 1.53 %s %dx%d @%d,%d (1. VIDF %d B): slot %d r. = %d B x %d, zdroj %d B x %d (H nativu %d)\n", pl_base(m->path), m->xr, m->yr, (int)pl_inf.cx, (int)pl_inf.cy,
                       (int)pl_inf.v0sz, (int)rows, (int)RB, (int)NBW, (int)pl_sbsz, PL_NSB, (int)lf->nat_H());
                }
            }
            pl_hbuf = ob; free(hb);
        }
    }
    uint8_t *hraw = 0, *csrc_raw = 0, *csrc_raw2 = 0;
    uint32_t om = lens_info.wb_mode, ok = lens_info.kelvin, wb_set = 0;
    pr_stop = 0;   /* PL3: po 1. sezeni zustal pr_stop = 1 ⇒ pl_read nic necetl ⇒ 2. spusteni skoncilo hned (P01/P02) */
    snprintf(pl_ph, sizeof(pl_ph), "memory...");
    static uint8_t *sbraw[PL_NSB];
    const int mlh = &mlvl_mem[0] ? (int)mlvl_mem[10] : -1;   /* GL12: drzi mlv_lite jeste pamet? (FX328 [M] P06/P07 zdroj i kruh ze SRM, ostatni sezeni shoot) */
    const int og = pl_og_ses; const uint32_t ral = og ? 0x3Fu : 0xFFFu;   /* PL58D: slot 5.8K = cely blok SRM (41 058 304 B) ⇒ zarovnani 64 B misto 4 kB */
    static uint8_t *ogc_raw[2]; ogc_raw[0] = ogc_raw[1] = 0; pl_ogc[0] = pl_ogc[1] = 0; pl_ogc_i = 0; pl_ogc_show = 0; pl_ogc_n = pl_ogc_us = pl_ogc_max = 0;   /* PL58D kompakt */
    if (og) { uint8_t *p = srm_malloc(RB + ral + 1u); if (p) raw_bufs[nb++] = p; }   /* PL58D (B_PLAY §2): velky slot ze SRM PRVNI (dekoder do SRM [M R5800]), pak zdroje ze shoot */
    hraw = malloc(8192u + 64u); for (int b = 0; b < PL_NSB; b++) sbraw[b] = b >= (int)pl_nsb ? 0 : og ? tmp_malloc(PL_SBSZ + 0x1000u) : malloc(PL_SBSZ + 0x1000u);
    gt_raw = malloc(GT_QW * GT_QH * 8u + 64u); sync_caches(); gt_buf = gt_raw ? (uint16_t *)((((uint32_t)gt_raw + 31u) & ~31u) | 0x40000000u) : 0;   /* PL16: nekesovany alias ⇒ prime cteni z karty */
    csrc_raw = sbraw[0]; csrc_raw2 = sbraw[1];
    if (og) for (int c = 0; c < 2; c++) { ogc_raw[c] = malloc(pl_ogc_rows * D_PITCH + 64u); if (ogc_raw[c]) pl_ogc[c] = (uint8_t *)((((uint32_t)ogc_raw[c] + 63u) & ~63u) | 0x40000000u); }   /* PL58D: kompakt (zobrazuje RD) */
    else while (nb < NBW) { uint8_t *p = malloc(RB + 0x1000u); if (!p) break; raw_bufs[nb++] = p; }
    SP("PAMET: hlavicky %x zdroj %x %x %x (po %d B) kruh %d x %d B ⇒ celkem %d kB\n", (unsigned)hraw, (unsigned)sbraw[0], (unsigned)sbraw[1], (unsigned)sbraw[2], (int)PL_SBSZ, (int)nb, (int)RB,
       (int)((pl_nsb * (PL_SBSZ + 0x1000u) + nb * (RB + ral + 1u)) >> 10));
    SP("PAMET kruh: %x %x %x\n", nb > 0 ? (unsigned)raw_bufs[0] : 0, nb > 1 ? (unsigned)raw_bufs[1] : 0, nb > 2 ? (unsigned)raw_bufs[2] : 0);
    SP("GL12 PAMET: mlv_lite pri alokaci prehravace drzi %d (0 nic, 1 shoot, 2 SRM, 3 obe, -1 bez exportu) | PVA1 index snimku %s, dlazdice %s\n", mlh,
       pv_off ? "OK" : "CHYBI", gt_buf ? "OK" : "CHYBI");
    if (lg->fire_pools) {   /* PL10: kontrola prekryvu s pameti, kterou FIRE pouziva bez alokace (pool A/B 0x0B600000..0x0CE00000, 0x10700000..0x11F00000); PL87: v nativu FIRE neni */
        int bad = 0;
        for (uint32_t k = 0; k < PL_NSB + nb; k++) {   /* PLAY1: jen alokovane (raw_bufs je static) */
            uint32_t a0 = ((uint32_t)(k < PL_NSB ? (void *)sbraw[k] : (void *)raw_bufs[k - PL_NSB])) & ~0x40000000u, sz = k < PL_NSB ? PL_SBSZ + 0x1000u : RB + 0x1000u;
            if (!a0) continue;
            if ((a0 < 0x0CE00000u && a0 + sz > 0x0B600000u) || (a0 < 0x11F00000u && a0 + sz > 0x10700000u)) { bad++; SP("PREKRYV s FIRE oblasti: buffer %d @%x\n", (int)k, (unsigned)a0); }
        }
        if (bad) { PL_MSG("memory conflict - playback cancelled"); goto out; }
    }
    if (!hraw || !sbraw[0] || !sbraw[1] || (pl_nsb > 2u && !sbraw[2]) || nb < NBW || (og && (!pl_ogc[0] || !pl_ogc[1])) || !gt_buf || !pv_off) { PL_MSG("not enough memory - restart camera"); goto out; }
    PL_TW("pamet");   /* FX291 znacka; OV1 i PLWAIT */
    sync_caches();
    pl_hbuf = (uint8_t *)((((uint32_t)hraw + 63u) & ~63u) | 0x40000000u);
    for (int b = 0; b < PL_NSB; b++) { pl_sb[b] = sbraw[b] ? (uint8_t *)((((uint32_t)sbraw[b] + 0xFFFu) & ~0xFFFu) | 0x40000000u) : 0; pl_bst[b] = 0; }   /* PL58D: sezeni 5.8K jen 2 zdroje (ctecky berou < pl_nsb) */
    pr_sb[0] = pl_sb[0]; gal_stg = pl_sb[1]; gal_blk = pl_sb[2]; gal_blk_ok = 0;   /* PL18: v galerii ctecky stoji ⇒ zdroje 1/2 volne */
    for (uint32_t k = 0; k < nb; k++) { pr_ring[k] = (uint8_t *)((((uint32_t)raw_bufs[k] + ral) & ~ral) | 0x40000000u); memset(pr_ring[k], 0, RB); }
    pl_ring_sz = RB; pl_blk_doff = 0xFFFFFFFFu; pl_blk_wh = 0; pl_blk_n = 0;   /* PH4: kruh je novy (nulovy) ⇒ obdelnik zatim nevycernen */
    pl_rb_rows = (x5 || og) ? 0u : RB / D_PITCH;   /* AF1: kontrola v pl_load (klip AF nikdy do mensiho slotu); PL58D: 5.8K kontroluje pl_ring_sz */
    if (og) SP("PL58D PAMET: slot %x (%d B, SRM), kompakt %x %x (po %d B), zdroj %x %x (po %d B) ⇒ celkem %d kB\n", (unsigned)raw_bufs[0], (int)RB, (unsigned)ogc_raw[0], (unsigned)ogc_raw[1],
               (int)(pl_ogc_rows * D_PITCH), (unsigned)sbraw[0], (unsigned)sbraw[1], (int)PL_SBSZ, (int)((RB + 64u + 2u * (pl_ogc_rows * D_PITCH + 64u) + 2u * (PL_SBSZ + 0x1000u)) >> 10));
    for (int q = 0; q < 2; q++) { rd_n[q] = rd_ms_sum[q] = rd_ms_max[q] = rd_bad[q] = rd_reopen[q] = 0; for (int m = 0; m < 4; m++) { rd_okm[q][m] = rd_badm[q][m] = 0; rd_lastr[q][m] = 0; } }
    PL_TA("memset");   /* FX291 znacka */
    sd_clock_play(1);   /* PL4: SD na 96 MHz uz pro sken */
    SP("GL5 REZIM %s: ramecek %d r., prevzorkovani %d, FIRE pooly %d, kalibrace %d, .THM pri prehrani %d, galerie jakykoli klip %d, 6804 %x\n", lg->name, lg->border, lg->resample, lg->fire_pools, lg->calib, lg->thm_on_play, lg->gal_any, (unsigned)lg->r6804);
    if (lg->enter && !lg->enter()) goto out;   /* GL5: geometrie rezimu (nativ: stin IN-A + mapovani + sady pyramidy) */
    PL_TA("rezim");   /* FX291 znacka */
    uint32_t fsz0 = 0; int pl_badclip = -1, nowarm = 0;   /* GG1 */
    if (x5 && pl_gal_start) { pl_gal_start = 0; SP("PLAY1: galerie v 1x1 neni ⇒ prehrat klip\n"); }   /* PLAY1 */
    if (!pl_gal_start) {
        if (!pl_load(pl_menu_sel)) {   /* vybrany nejde ⇒ prvni prehratelny */
            int c = -1; for (int i = 0; i < ser_nmlv && c < 0; i++) if (i != pl_menu_sel && pl_load(i)) c = i;
            if (c < 0) { if (!pl_msg_t) PL_MSG("%s", ser_nmlv ? lg->no_clip : PE1_TEXT); goto out; }   /* PE1 */
        }
        snprintf(pl_ph, sizeof(pl_ph), "first frame...");
        int big = pv_sz[0] > PL_SBSZ, rr = big ? 0 : pl_read(pv_fi[0], pv_off[0], pr_sb[0], pv_sz[0]);
        if ((big || rr != 1) && x5) { SP("1. SNIMEK NEJDE (1x1): %s | velikost %d B (max %d), cteni %d\n", pr_m ? pr_m->path : "-", (int)pv_sz[0], (int)PL_SBSZ, rr); PL_MSG("cannot read first frame"); goto out; }   /* PLAY1: bez galerie */
        if (big || rr != 1) {   /* PL74: vadny klip ⇒ do galerie (kurzor na nem, jde smazat), ne konec prehravace */
            pl_badclip = pl_cur_clip;
            SP("1. SNIMEK NEJDE: %s | velikost %d B (max %d), cteni %d ⇒ GALERIE\n", pr_m ? pr_m->path : "-", (int)pv_sz[0], (int)PL_SBSZ, rr);
            pl_menu_sel = pl_cur_clip; pl_gal_start = 1;
        } else fsz0 = pv_sz[0];
    }
    if (pl_gal_start) {   /* PL15: start do galerie — bez skenu, jen 1. snimek prvniho prehratelneho klipu (studeny dekod); PL74: necitelny ⇒ dalsi */
        int c = -1, nh = 0, lh = -1;   /* GG1: citelnych hlavicek, posledni citelna */
        for (int i = 0; i < ser_nmlv && c < 0; i++) {
            ser_mlv_t *m = &ser_mlv[i];
            if (i == pl_badclip || !pl_head(m)) continue;
            nh++; lh = i;
            if (!(lg->gal_any ? gal_fit(m) : pl_fmt_ok(m)) || !pl_inf.v0sz || pl_inf.v0sz > PL_SBSZ) continue;   /* GL4: v nativu jakykoli (jen zahrati dekoderu) */
            FILE *f = FIO_OpenFile(m->path, O_RDONLY | O_SYNC); int ok = 0;
            if (f) { ok = FIO_SeekSkipFile(f, (int64_t)pl_inf.v0off, SEEK_SET) == (int64_t)pl_inf.v0off && FIO_ReadFile(f, pr_sb[0], pl_inf.v0sz) == (int)pl_inf.v0sz; FIO_CloseFile(f); }
            if (ok) c = i; else SP("GALERIE start: 1. snimek %s necitelny ⇒ dalsi\n", m->path);
        }
        if (c < 0 && (lg->calib || !nh)) { PL_MSG("%s", ser_nmlv ? "no clip with readable first frame" : PE1_TEXT); goto out; }   /* PE1; GG1: 1x3 (zahrati = kalibrace pr_xoff) a bez citelne hlavicky beze zmeny */
        if (c < 0) {   /* GG1 (user 08.11.: 1 klip 1x1 3.3K, lupa ⇒ zpet do LV; [M FX561 P03/P05] + [K] gal_fit pusti jen sirku <= 1928 px): v nativu (calib 0) je 1. snimek
                        * jen test dekoderu a 1. kresleni galerie ho prepise platnem ve slotu 1; nahledy 1x1 dela GL11 (gal_make11) samo ⇒ start bez zahrati. */
            const int s1 = (pl_menu_sel >= 0 && pl_menu_sel < ser_nmlv) ? pl_menu_sel : 0;
            pr_m = &ser_mlv[s1]; pl_W = pr_m->xr; pl_H = pr_m->yr; pv_n = 0; nowarm = 1; gg1_n++;
            pl_noff = 61u * D_PITCH + pr_xoff; pl_13base = (int32_t)(61u * D_PITCH); pl_dec_n = 780u;   /* neutralni (jako pred FX4); pred dekodem klipu je nastavi pl_load */
            SP("GG1 GALERIE start BEZ zahrati: klipu %d, citelnych hlavicek %d, zadny do slotu (sirka <= 1928 px, 1. snimek <= %d B) | posledni %s %dx%d 1. snimek %d B | #%d\n",
               ser_nmlv, nh, (int)PL_SBSZ, pl_base(ser_mlv[lh].path), (int)ser_mlv[lh].xr, (int)ser_mlv[lh].yr, (int)pl_inf.v0sz, (int)gg1_n);
        } else {
            ser_mlv_t *m = &ser_mlv[c]; pr_m = m; pl_W = m->xr; pl_H = m->yr; pv_n = 0;
            pl_noff = pl_nat_fit(m) ? (pl_inf.cy + 1u) * D_PITCH + pl_inf.cx / 8u * 14u : 61u * D_PITCH + pr_xoff;   /* GL4: pl_load se v galerii nevola */
            pl_13base = (int32_t)((pl_inf.cy + 1u) * D_PITCH + pl_inf.cx / 8u * 14u) - 266; pl_dec_n = m->yr / 3u;   /* FX4 */
            fsz0 = pl_inf.v0sz;
            SP("GALERIE start: klipu %d, 1. snimek z %s (%d B)\n", ser_nmlv, m->path, (int)fsz0);
        }
    }
    PL_TW("klip nacten");
    if (!x5) pl_ring_black();   /* FX4: boky mimo mensi klip, ne stare snimky; PH3: CERNA 2047, ne 0 (0 develop roztahne krajni pixel); PH4: kazdy obdelnik (pl_ring_black) */
    uint32_t W = pl_W, H = pl_H, tus;
    if (!pl_warm && !nowarm) {   /* PL6: nejdriv rovnou zive (kalibrace 7,7 s jen kdyz zivy dekod selze); GG1: bez zahrati zadny dekod */
        int r0 = lf->dec_live(pr_sb[0], fsz0, pr_ring[0] + PL_DOFF(), W, H, pl_pitch, &tus);   /* PLAY1: roztec slotu */
        SP("1. SNIMEK studeny start zive: navrat %d za %d us ⇒ %s\n", r0, (int)tus, r0 == 1 ? "bez kalibrace" : "KALIBRACE");
        if (r0 == 1) pl_warm = 1;
        else if (!lg->calib) { PL_MSG("decoder failed (%d)", r0); goto out; }   /* PL87: kalibrace (pauza LV + 1x3 umisteni) jen v 1x3 */
    }
    if (!pl_warm && !nowarm) {   /* SER30 postup: reference v pauze LV (rozteč 3360) + kontrola primeho zapisu na pozici */
        snprintf(pl_ph, sizeof(pl_ph), "decoder calibration...");
        PauseLiveView(); msleep(500);
        uint32_t mask = 0;
        int dr0 = lf->dec_paused(pr_sb[0], fsz0, pr_ring[2], W, H, &tus, &mask);
        ResumeLiveView();
        { uint32_t t = (uint32_t)get_ms_clock(); while ((!lv || LV_PAUSED) && (uint32_t)get_ms_clock() - t < 8000u) msleep(100); }
        msleep(1500);
        { int b = lf->lv_reinit(), h = lf->lv_check(); (void)b; if (!h) { lf->lv_reinit(); if (!lf->lv_check()) { PL_MSG("LiveView did not recover"); goto out; } } }
        SP("REFERENCE (pauza LV): navrat %d maska %x\n", dr0, (unsigned)mask);
        const uint32_t cxb = pl_inf.cx / 8u * 14u, prow = W / 8u * 14u, r0w = pl_inf.cy + 1u;   /* FX4: rozmery klipu (driv 1920×2340 natvrdo) */
        const uint32_t xo[2] = { cxb, cxb + 14u }; int placed = -1;
        for (int q = 0; q < 2 && placed < 0; q++) {
            uint8_t *rb = pr_ring[q]; memset(rb, 0, RB);
            int r = lf->dec_live(pr_sb[0], fsz0, rb + r0w * D_PITCH + xo[q], W, H, D_PITCH, &tus);
            uint32_t bad = 0;
            for (uint32_t row = 0; row < H; row++) {
                volatile uint32_t *a32 = (volatile uint32_t *)(pr_ring[2] + row * prow); volatile uint8_t *pb = rb + (r0w + row) * D_PITCH + xo[q];
                for (uint32_t kk = 0; kk < prow / 4u; kk += 7u) { uint32_t w = a32[kk]; uint8_t *wb = (uint8_t *)&w; if (pb[4*kk] != wb[0] || pb[4*kk+1] != wb[1] || pb[4*kk+2] != wb[2] || pb[4*kk+3] != wb[3]) { bad++; break; } }
            }
            SP("UMISTENI x %d: navrat %d za %d us | neshodnych radku %d / %d\n", (int)xo[q], r, (int)tus, (int)bad, (int)H);
            if (r == 1 && bad == 0u) placed = q;
        }
        if (placed < 0) { PL_MSG("decoder placement failed"); goto out; }
        pr_xoff = xo[placed] - cxb + 266u; pl_warm = 1;   /* FX4: pr_xoff vztazeny ke klipu @152 (jako driv) */
        if (placed != 0) { memset(pr_ring[0], 0, RB); lf->dec_live(pr_sb[0], fsz0, pr_ring[0] + PL_DOFF(), W, H, D_PITCH, &tus); }
        memset(pr_ring[2], 0, RB);
    } else if (!nowarm) {   /* GG1 */
        int r = lf->dec_live(pr_sb[0], fsz0, pr_ring[0] + PL_DOFF(), W, H, pl_pitch, &tus);   /* PLAY1 */
        SP("1. SNIMEK (zive LV, bez kalibrace): navrat %d za %d us\n", r, (int)tus);
        if (r != 1) { PL_MSG("decoder failed (%d)", r); goto out; }
    }
    if (!pl_gal_start && lg->thm_on_play && pr_m && gt_buf && !gal_thm_exists(pr_m)) { gal_thumb_save_from(pr_ring[0], pr_ring[2], pr_m, 1); gal_play_n++; }   /* PL16/18 */
    {   uint32_t kk = pl_kelvin(); const int same = (uint32_t)lens_info.wb_mode == 9u && (uint32_t)lens_info.kelvin == kk;   /* FX291 bod 4 */
        if (!same) { lens_set_kelvin((int)kk); wb_set = 1; } else wb_set = 2;   /* 2 = WB videna, beze zmeny */
        SP("WB: klip rezim %d %d K ⇒ %s %d K (puvodne rezim %d %d K)\n", (int)pl_inf.wbmode, (int)pl_inf.kelvin, same ? "uz nastaveno (FX291: bez zmeny a bez 300 ms)" : "nastaveno", (int)kk, (int)om, (int)ok);
        if (!same) msleep(300); }
    PL_TW("pred proudem"); if (!pl_shut && lf && lf->fio_ok()) ser_flush();   /* OV1: souhrn do teto chvile (ctecky jeste nebezi) — hang dal v sezeni zanecha P*SUM */
    /* proud */
    pr_stop = 0; pr_ok = pr_bad = pr_rsum = pr_rmax = pr_dsum = pr_dmax = pr_tsum = pr_tmax = pr_last_err = pr_loops = 0;
    tl_n = 0; tr_n = 0; tl_wsum = tl_ovsum = tl_cnt = tl_lksum = tl_lkus = 0; tl_ok0 = 0; pl_tp(LVPLAY_TP_SESS, 0);   /* PB1, PB2 (UK9: vzorkovac) */
    rd_wait = dc_wait = 0; pl_skip = 0; pl_gen++; pl_play_ms = pl_play_shown = pl_play_gap = 0;
    for (int q = 0; q < 2; q++) { rd_ms_min[q] = 0xFFFFFFFFu; for (int b = 0; b < 6; b++) rd_hist[q][b] = 0; }
    if (pl_og_ses) pl_og_pack(pr_ring[0]);   /* PL58D: 1. snimek (dekodovany vyse) ⇒ kompakt; RD nikdy necte slot dekoderu */
    ser_show = pl_og_ses ? pl_ogc_show : ((uint32_t)pr_ring[0] & ~0x40000000u) + pl_show_off(); ser_show_last = 0; ser_show_new = 0; ser_shown_n = 0;   /* PLAY1 */
    pl_cur_k = 0; pl_cur_fr = pv_fr[0]; pl_pause = 0; pl_need1 = 0; pl_want_k = 0; pl_late = 0; pl_hold = 0; rd_pos[0] = rd_pos[1] = -1; rd_avg[0] = 50u; rd_avg[1] = 100u; pl_toobig = 0; pl_early = 0; pl_ahead[0] = pl_ahead[1] = 0; for (int b = 0; b < PL_NSB; b++) pl_bst[b] = 0;
    pl_fr_base = pv_fr[0]; pl_t_base = (uint32_t)get_ms_clock();
    pl_mode = 0; if (pl_gal_start) pl_gal_enter(pl_menu_sel);   /* PL15 */
    if (pl_badclip >= 0 && pl_badclip < ser_nmlv) PL_MSG("%s: cannot read first frame", pl_base(ser_mlv[pl_badclip].path));   /* PL74: hlaska az v galerii (jinak by vyprsela pri startu) */
    pl_clk_wait = 1;
    {
        if (xs_on) { pl_xs_style = 1; xs_keep = 1; xs_stop(0); }   /* GL86: patche drzet az do odkryti */   /* PX4: PX3 pl_dec = 5 (task_create SELHAL ⇒ stojici 1. snimek, galerie mrtva) — slot drzela uloha pl_loading (jako PL57 lvfix_cbars) ⇒ predat obrazovku pl_draw a ulohu ukoncit PRED ulohami prehravace */
        PL_TA("xs stop");   /* FX292 znacka: FX291 [M] pred proudem → proud start 310–390 ms jen v casti sezeni */
        SP("FX293 xs_stop: cekani na ulohu %d ms, unpatch %d ms, front buffer %d ms (posledni volani) | FX294 pl_loading nevznikla celkem %d | OV1 Loading bez prepnuti %d (od zapnuti)\n", (int)xs_ms[0], (int)xs_ms[1], (int)xs_ms[2], (int)xs_tfail, (int)ov1_n);
        { int a, m; tasks_count(&a, &m); SP("CL6 uloh pred startem prehravace %d/%d (ML %d) | RV1 task_create selhal %d (lvplay) %d (lvfix x5cp)\n", a, (int)task_max, m, (int)pl_tfail, &lvfix_x5cp_tfail ? (int)lvfix_x5cp_tfail : -1); }
        void *ta = task_create("pl_rdA", 0x1e, 0x2000, pl_reader_task, (void *)0);
        void *tb = task_create("pl_rdB", 0x1e, 0x2000, pl_reader_task, (void *)1);
        SP("ULOHY: pl_rdA %x pl_rdB %x | dekoder v uloze sezeni (LP2) | loading %d\n", (unsigned)ta, (unsigned)tb, (int)xs_run);   /* PL61 */
        if ((uint32_t)ta < 0x10000u || (uint32_t)tb < 0x10000u) { pl_tasks_dump(); PL_MSG("cannot start player tasks (%x) - restart camera", (unsigned)((uint32_t)ta < 0x10000u ? ta : tb)); pl_quit = 1; }   /* PX4: radeji konec nez zamrzly obraz */
        pl_ph[0] = 0; PL_T("proud start"); pb7_reset(); if (&lvfix_pz7) for (int i = 0; i < 8; i++) lvfix_pz7[i] = 0;   /* FX527 PB7/PZ7 za sezeni */ pl_gui(1); pl_revealed = 0; pl_push_stop = 0; pl_streaming = 1;   /* FX197 R2 */   /* PL33: cerny prekryv az do rozjezdu */ pl_t_start = (uint32_t)get_ms_clock(); pl_key_t = pl_t_start;
        if (x5 ? lf->x5_attach(1) : lf->stream_begin("PREHRAVAC", 200000u)) {   /* HW cesta se zdrojem ser_show; dekoder plni kruh; PLAY1: 1x1 = pripojit k bezicimu a1 */
            pl_dec_loop();
            PL_TW("konec proudu");   /* FX291 znacka; OV1 i PLWAIT */
            if (pl_pwr_ev) return;   /* RV1 (revize B1): vypinac za prehravani ⇒ ZADNY uklid — pl_fast_stop uz vypnul HW smerovani; stream_end
                                      * (ser_var_end: bounce az 20×250 ms + polling), pl_gui(0), EngDrvOutLV, x5_attach by bezely po vypinaci (pravidlo 1) */
            au_session_end();   /* AU1: pred stream_end (LV restart) */
            pl_push_end();      /* FX197 R2 */
            if (x5) { lf->x5_attach(0); msleep(100); pl_gui_release(); }   /* 100 ms: RD posledniho snimku ze slotu dobehne pred free */   /* PLAY1: zdroj a1 zpet zivy RAW (bez reinitu LV); GUI jako cl->release */
            else { if (&lvfix_nobnc && pl_nobnc_ok()) lvfix_nobnc = 1; lf->stream_end(); }   /* FX298 D-SE */
            PL_TA("stream_end");   /* FX291 znacka */
        } else { if (x5) PL_MSG("1x1 preview stopped - try again"); au_session_end(); pl_push_end(); }
        uint32_t dt = (uint32_t)get_ms_clock() - pl_t_start; if (!dt) dt = 1;
        pl_streaming = 0; pl_keys_free = 1;
        pr_stop = 1; { uint32_t t = (uint32_t)get_ms_clock(); while ((pr_run || rd_runn) && (uint32_t)get_ms_clock() - t < 3000u) msleep(20); }
        PL_TA("ulohy stoji");   /* FX291 znacka */
        uint32_t n = pr_ok + pr_bad; if (!n) n = 1;
        SP("VERDIKT PL1: %d s | dekodovano %d (%d.%d sn/s), chyb %d (posl. %d) | dekod prum %d max %d us | preskoceno (realny cas) %d, pozde %d | smycek %d | displej %d sn., novych %d\n",
           (int)(dt / 1000u), (int)pr_ok, (int)(pr_ok * 1000u / dt), (int)((pr_ok * 10000u / dt) % 10u), (int)pr_bad, (int)pr_last_err, (int)(pr_dsum / n), (int)pr_dmax,
           (int)pl_skip, (int)pl_late, (int)pr_loops, (int)ser_shown_n, (int)ser_show_new);
        SP("PB1 DEKODER (cele sezeni): volani dec_live prum %d max %d ms, HW prum %d ms\n", (int)(pr_tsum / n), (int)pr_tmax, (int)(pr_dsum / n / 1000u));
        if (pl_og_ses) SP("PL58D KOMPAKT: kopii %d, prum %d us, max %d us | RD vzdy z kompaktu (slot dekoderu nikdy zobrazen) ⇒ sev 0\n", (int)pl_ogc_n, pl_ogc_n ? (int)(pl_ogc_us / pl_ogc_n) : 0, (int)pl_ogc_max);
        pb1_dump("konec sezeni");
        for (int q = 0; q < 2; q++) {
            SP("CTENI %s: OK %d chyb %d, prum %d max %d ms | rezim %d%s | reopen %d | po rezimech (cele/1M/256k/64k) OK %d/%d/%d/%d chyb %d/%d/%d/%d navrat %d/%d/%d/%d\n",
               q ? "B (SD .M00)" : "A (CF)", (int)rd_n[q], (int)rd_bad[q], rd_n[q] ? (int)(rd_ms_sum[q] / rd_n[q]) : 0, (int)rd_ms_max[q], (int)rd_mode[q], rd_dead[q] ? " MRTVE" : "", (int)rd_reopen[q],
               (int)rd_okm[q][0], (int)rd_okm[q][1], (int)rd_okm[q][2], (int)rd_okm[q][3], (int)rd_badm[q][0], (int)rd_badm[q][1], (int)rd_badm[q][2], (int)rd_badm[q][3],
               rd_lastr[q][0], rd_lastr[q][1], rd_lastr[q][2], rd_lastr[q][3]);
        }
        {   extern volatile int __attribute__((weak)) crop_push_seen, crop_push_sub;   /* FX354: crop_rec engio C0F42744 */
            if (pl_push) SP("FX354 ISO push konec: %d EV | tick zapisu %d obnov %d | crop_rec engio C0F42744 videno %d nahrazeno %d | FX355 setparam zapisu %d opraveno %d | registr %x\n", (int)pl_push, (int)pl_push_n, (int)pl_push_re,
                            &crop_push_seen ? crop_push_seen : -1, &crop_push_sub ? crop_push_sub : -1, (int)pl_push_spn, (int)pl_push_spfix, (unsigned)shamem_read(0xC0F42744u)); }
        {   uint32_t pm = pl_play_ms ? pl_play_ms : 1u, f100 = pl_fps100();
            SP("REALNY CAS: prehravano %d ms (bez pauz), zobrazeno %d sn. = %d.%d sn/s z %d.%02d (%d pct), vynechano mezi zobrazenymi %d, prilis velkych %d | dekoder cekal na cas %d x2 ms, ctecka A/B cekala (dopredu) %d/%d x3 ms\n", (int)pm, (int)pl_play_shown,
               (int)(pl_play_shown * 1000u / pm), (int)((pl_play_shown * 10000u / pm) % 10u), (int)(f100 / 100u), (int)(f100 % 100u), (int)((uint64_t)pl_play_shown * 10000000u / ((uint64_t)pm * (f100 ? f100 : 1u))), (int)pl_play_gap, (int)pl_toobig, (int)pl_early, (int)pl_ahead[0], (int)pl_ahead[1]);
            for (int q = 0; q < 2; q++) SP("CAS CTENI %s: min %d ms | <60 %d, <100 %d, <150 %d, <300 %d, <1000 %d, >=1000 %d\n", q ? "B" : "A", rd_ms_min[q] == 0xFFFFFFFFu ? -1 : (int)rd_ms_min[q],
               (int)rd_hist[q][0], (int)rd_hist[q][1], (int)rd_hist[q][2], (int)rd_hist[q][3], (int)rd_hist[q][4], (int)rd_hist[q][5]); }
        SP("GALERIE: nahledu vytvoreno %d (+ %d pri prehravani), z cache %d, posledni vykresleni %d ms (clear %d, nacteni %d, blit %d, generovani %d) | DMA kopii %d | FX279 1x1 nahledu %d (slot %d, docasne %d, bez pameti %d, chyb %d, paka %d) | FX286 velke nahledy %d (mrizka %dx%d / %dx%d, bunka %dx%d / %dx%d, vlozeno %d, posl. %dx%d ctveric)\n", (int)gal_gen_n, (int)gal_play_n, (int)gal_cache_n, (int)gal_ms, (int)gal_t_clear, (int)gal_t_load, (int)gal_t_blit, (int)gal_t_gen, (int)gal_dma_n, (int)gal11_n, (int)gal11_slot, (int)gal11_tmp, (int)gal11_nomem, (int)gal11_fail, (int)gal11_on,
           (int)gal_big, gal_big ? 2 : 3, gal_big ? 2 : 2, gal_big ? 3 : 4, gal_big ? 3 : 3, (int)GT_W, (int)GT_H, (int)GT3_W, (int)GT3_H, (int)gal_fit_n, (int)gal_fit_qw, (int)gal_fit_qh);
        SP("GG1 galerie bez zahrivaciho snimku (od startu): %d\n", (int)gg1_n);
        SP("FX288 GALERIE 3x3 cela vyska: paka %d, sezeni %s, mrizka %dx%d (Q %d), info hlavicek %d | FX289 sirka dlazdice %d px, mapovani %s, INFO kryti %x\n", (int)gal_full, pl_nat ? "nativ 3x3" : "1x3 / 1x1", gal_cols(), gal_per() / gal_cols(), (int)pl_gal_grid, (int)gal_inf_n,
           (int)gal_cwp(), gn_src ? "ML" : "zmerene GL4", (unsigned)pu_hb_get());
        SP("KOLECKA: jako klavesy %d (GUI 86 %s) | pres expozici horni %d, zadni %d\n", (int)pl_wheel_n, pl_gui_grab ? "ano" : "ne", (int)pl_dial_n[0], (int)pl_dial_n[1]);
        SP("GL12 GUI rezim (pasivne): po zabrani %d (zabrano %d), zmen %d, posledni %d, mimo 86 pri zabranem GUI %d x / %d ms | expozice cas %d clona %d ⇒ %d %d\n",
           (int)pl_gm_grab, (int)pl_gm_got, (int)pl_gm_ch, (int)pl_gm_last, (int)pl_gm_lostn, (int)(pl_gm_lostms + (pl_gm_lt ? (uint32_t)get_ms_clock() - pl_gm_lt : 0u)),
           (int)pl_ex_s0, (int)pl_ex_a0, (int)lens_info.raw_shutter, (int)lens_info.raw_aperture);
        SP("KLAVESY (posl. 16, 5/6 = zadni kolecko, 7/8 = horni, 29 = Q):"); for (uint32_t q = pl_nkeys > 16u ? pl_nkeys - 16u : 0; q < pl_nkeys; q++) SP(" %d", (int)pl_keys[q & 15u]); SP(" | celkem %d | KL1 spolknuto pod krytem %d\n", (int)pl_nkeys, (int)pl_kl_n);
        SP("SUROVE BGMT (posl. 16, 23 = Creative photo):"); for (uint32_t q = pl_nrawk > 16u ? pl_nrawk - 16u : 0; q < pl_nrawk; q++) SP(" %x", (unsigned)pl_rawk[q & 15u]); SP(" | celkem %d, mute stisku %d, mute %d\n", (int)pl_nrawk, pl_keypress_raw_n, pl_mute);
        sd_regs_sp("konec"); SP("SD odemceni priznaku celkem %d\n", (int)sd_clr);
        if (pl_nat) lf->nat_report();   /* PL88: denik sad (STOP = c13 ⇒ sada Shreku; DEV = zprava developu L0 ⇒ ktera sada, substituce) */
        if (!pl_shut) ser_flush();   /* PL5: hned; PL24: ne pri vypinani */
        PL_TA("flush");   /* FX291 znacka */
        SP("cekani: ctecka %d x4 ms, dekoder %d x3 ms ⇒ uzke misto %s | ulohy dobehly %s\n", (int)rd_wait, (int)dc_wait, rd_wait > dc_wait ? "DEKOD" : "CTENI", (pr_run || rd_runn) ? "NE" : "ano");
    }
    ser_show = 0;
out:
    if (pl_shut) { pl_streaming = 0; return; }   /* PL24 */
    if (!rd_runn) sd_clock_play(0);
    PL_TA("sd zpet");   /* FX291 znacka */
    {   const int diff = (uint32_t)lens_info.wb_mode != om || (uint32_t)lens_info.kelvin != ok;   /* FX291 bod 4: obnova jen pri skutecnem rozdilu (i po zmene klipu v sezeni) */
        if (wb_set && diff) ser_wb_restore(om, ok);
        else if (wb_set) { SP("WB fotaku = puvodni (mode %d kelvin %d) ⇒ obnova vynechana (FX291)\n", (int)om, (int)ok); } }
    PL_TA("wb zpet");   /* FX291 znacka */
    pl_streaming = 0;
    if (!pr_run && !rd_runn) {
        for (uint32_t k = 0; k < nb; k++) free(raw_bufs[k]);
        for (int c = 0; c < 2; c++) { if (ogc_raw[c]) free(ogc_raw[c]); ogc_raw[c] = 0; pl_ogc[c] = 0; }   /* PL58D */
        for (int b = 0; b < PL_NSB; b++) if (sbraw[b]) { free(sbraw[b]); sbraw[b] = 0; }
        if (hraw) free(hraw); (void)csrc_raw; (void)csrc_raw2;
        if (gt_raw) { free(gt_raw); gt_raw = 0; } gt_buf = 0;
        pl_hbuf = 0;
    } else SP("ulohy stale bezi ⇒ pamet nevracim\n");
}
/* PL24: VYPNUTI FOTAKU BEHEM PREHRAVANI zamrzlo (baterka). ML pri PROP_TERMINATE_SHUT_REQ ulozi config (RAW video uz VYP!)
 * a zavola deinit modulu ⇒ tady hned zrusit HW smerovani (ser_emergency), zbytek uklidu preskocit (zadny reinit LV, FIO, GUI).
 * Obnova RAW video / WB podle ML/DATA/PLREST.TXT pri dalsim startu. */
static volatile uint32_t pl_shut_ms = 0, pl_shut_hard = 0, pl_shut_gui = 0;
static volatile uint32_t pl_byp_n = 0;
static volatile uint32_t pl_pwr_ev = 0, pl_pwr_t = 0, pl_pwr_ms = 0, pl_pwr_hard = 0; static int pl_evhook_ret = -99;
/* FX354 (26.10. [M]: prehrani 12b klipu „rychle nepravidelne blika“ — RAW stale 2082 ve 13 vzorcich, LCD Y 6 ↔ 21–23): Canon C0F42744 prepisuje kazdy snimek
 * v engio seznamu, pl_push_tick (rl_task 10×/s) ho jen dohani ⇒ stridani. Pravidlo 7: zivy registr jen synchronne v engio haku ⇒ crop_rec engio_write_hook
 * nahradi hodnotu v seznamu touto (0 = nic). Tick zustava jen pro prvni zapis / nouzi (citac pl_push_re ukaze, zda Canon jeste prepisuje mimo seznam). */
static int pl_push_want(void) { const uint32_t w = (pl_streaming && pl_mode == 0 && lv && !RECORDING && !pl_push_stop && !pl_pwr_ev) ? pl_push : 0u;   /* pravidlo 1: po vypinaci 0 */ return (int)(w | (w << 8) | (w << 16) | (w << 24)); }
int lvplay_iso_push(void) { return pl_push_want(); }   /* FX354: cte crop_rec engio_write_hook */
/* FX355 (26.10. [M] FX354: ve 3x3 prehravani dal blika — crop_rec engio hak tam neni nainstalovan (bez presetu), C0F42744 videno 0 za 3x3, tick obnov 81):
 * zapis v CBR_VSYNC_SETPARAM = evfSetParamInterrupt (5D3 CONFIG_EVF_STATE_SYNC, hdr_step) — tentyz synchronni bod, kde ML sam nastavuje digitalni ISO
 * (digic_iso_step, lv-img-engio.c). Jen EngDrvOutLV, nic dalsiho (preruseni). */
static unsigned int pl_push_setparam(unsigned int ctx)
{
    (void)ctx;
    const uint32_t w = (uint32_t)pl_push_want();
    if (w) { if ((uint32_t)shamem_read(0xC0F42744u) != w) pl_push_spfix++; EngDrvOutLV(0xC0F42744u, w); pl_push_spn++; }
    return 0;
}
#define PL_GUIMODE (*(volatile int *)0x26574)   /* 5D3 consts.h CURRENT_GUI_MODE */
/* PL27 kruh stavu vypinani (sh_*, SH_EV): vypis PLSHUT.TXT odstranen 07.11. (PL38, pravidla 1/2), kruh od te doby nikdo necetl ⇒ UK6 11.11. pryc. */
/* PL28: VYPINAC. Log PL27: Canon zastavi LV (lv=0 @25988) DRIV nez ML deinit (@26103, uz s cistenim snimace) ⇒ deinit je pozde,
 * LV se zastavi s nasim smerovanim a cisteni cykli. Vypinac prijde do ML jako GUI udalost 95/91/89 (START_AS_CHECK, OPEN_SLOT_COVER,
 * LOCK_OFF), kterou ML modulum nepreda (powersave vetev) ⇒ hacek na ML handle_common_events_startup (0x861D0, 5D3_123.sym; vola se
 * pro KAZDOU udalost jako prvni) ⇒ dokoncit snimek a vratit smerovani Canonu jeste za behu LV. */
/* FX35: hacek presunut do lvfix (fx_pwr_hook) — ML dovoli na adresu jen jeden; lvplay dostava udalost pres client.power. */
static void pl_fast_stop(void)   /* PL31: OKAMZITE vypnout vsechna nase presmerovani (zadne cekani, zadny EDMAC abort, zadne FIO).
                                  * PL29/30 (jen e3_left=1) ⇒ substituce engio + HP timer 200 us (AbortEDmac ch4) bezely dal, kdyz Canon
                                  * zastavoval LV ⇒ fotak „vypnuty“, ale zaseknuty (nesel znovu zapnout bez baterky). */
{
    pl_shut = 1; pl_quit = 1; pr_stop = 1;
    au_run = 0;   /* AU1: callback uz nic nepoda ⇒ DAC sam dobehne (≤ 0,4 s), zadne cekani */
    lf->hw_fast_stop();   /* HW smerovani + HP timery + e2_finish (lvfix), bez cekani/FIO */
    pl_byp_n++;
}
static void pl_power(int p)   /* FX35: hacek vypinace vlastni lvfix (fx_pwr_hook) a vola tohle — driv PL28 vlastni hacek zde */
{
    pl_pwr_ev = (uint32_t)p; pl_pwr_t = (uint32_t)get_ms_clock();
    /* PB12 (10.10. vecer): PB11 tady volal pl_sd_fix() (dev+0x50=0, 0x4C=1 = Canon ma SD REKONFIGUROVAT) presne ve chvili, kdy Canon zacina
     * karty zavirat ⇒ do ovladace SD po vypinaci NESAHAT (user: „po rozdeleni modulu spolu komunikovaly“ = cl->power/cl->tick z lvfix). */
    if (pl_on && !pl_shut) pl_fast_stop();
}
static void pl_shutdown_now(void)   /* PL25: ne natvrdo uprostred snimku (PL24 ser_emergency ⇒ stale zamrznuti), ale konec na hranici snimku jako normalne */
{
    if (pl_pwr_t && pl_shut) return;   /* PL28/29: uz zastaveno vypinacem ⇒ zadne cekani ani ser_emergency */
    pl_shut = 1;
    if (!pl_on) return;
    /* PL27: jako ML — behem cisteni snimace GUI rezim NEMENIT (ML close_canon_menu: if (sensor_cleaning) return); jinak vratit 0 */
    if (pl_gui_grab) { if (!sensor_cleaning) { SetGUIRequestMode(0); canon_gui_enable_front_buffer(0); pl_shut_gui = 1; } else pl_shut_gui = 2; pl_gui_grab = 0; }
    pl_quit = 1; pr_stop = 1;
    if (!pl_streaming) return;
    lf->hw_finish_soon();   /* posledni snimek ⇒ e2_finish vrati smerovani Canonu */
    uint32_t t = (uint32_t)get_ms_clock(), arm, st, left, br;
    for (;;) { hw_st(&arm, &st, &left, &br); if (!(left || arm) || (uint32_t)get_ms_clock() - t >= 300u) break; msleep(5); }
    pl_shut_ms = (uint32_t)get_ms_clock() - t;
    if (left || arm) { pl_shut_hard = 1; lf->hw_emergency(); }
}
static void pl_rest_write(int was_raw, uint32_t om, uint32_t ok)
{
    FIO_CreateDirectory("ML/DATA"); FILE *f = FIO_CreateFile("ML/DATA/PLREST.TXT"); if (!f) return;
    char b[48]; int n = snprintf(b, sizeof(b), "%d %d %d\n", was_raw, (int)om, (int)ok); FIO_WriteFile(f, b, n); FIO_CloseFile(f);
}
static void pl_rest_boot(void)   /* rl_task: jednou po startu v LV — obnovit RAW video / WB po vypnuti behem prehravani */
{
    static int done = 0; if (done || !lv || gui_menu_shown() || pl_on) return;
    done = 1;
    uint32_t sz; if (FIO_GetFileSize("ML/DATA/PLREST.TXT", &sz) != 0) return;
    char b[48]; memset(b, 0, sizeof(b)); read_file("ML/DATA/PLREST.TXT", b, sizeof(b) - 1);
    int raw = 0, om = -1, ok = 0; char *p = b;
    raw = atoi(p); while (*p && *p != ' ') p++; while (*p == ' ') p++; om = atoi(p); while (*p && *p != ' ') p++; while (*p == ' ') p++; ok = atoi(p);
    FIO_RemoveFile("ML/DATA/PLREST.TXT");
    if (raw) menu_set_value_from_script("Movie", "RAW video", 1);
    if (om >= 0 && ok > 0 && ((uint32_t)om != lens_info.wb_mode || (om == 9 && (uint32_t)ok != lens_info.kelvin))) ser_wb_restore((uint32_t)om, (uint32_t)ok);
}
static int pl_raw_ok = 1;
static uint32_t ph_rec_eat = 0, ph_hold_clr = 0;   /* PH3: pohlcene klavesy REC/LV pri vyjimce RAW; vyjimka zrusena pojistkou v klidu */
static void pl_raw(int on)   /* PL5: misto ser_raw (pevne 4 s + 1 s mereni): vypnout ⇒ cekat jen do zastaveni ch4; zapnout ⇒ necekat */
{
    if (!on) ph_hold(1);   /* PH3: PRED vypnutim — lvfix necha sadu HDMI s topologii 3 (REC/LV drzi pl_keypress) */
    int r = menu_set_value_from_script("Movie", "RAW video", on);
    if (on) { ph_hold(0); SP("RAW video := 1 (navrat %d, bez cekani) | PH3 vyjimka RAW zrusena, REC/LV pohlceno %d\n", r, (int)ph_rec_eat); return; }
    uint32_t t = (uint32_t)get_ms_clock(), quiet = 0;
    msleep(200);
    while ((uint32_t)get_ms_clock() - t < 4000u && quiet < 15u) { if (MEM(0xC0F04400u) & 1u) quiet = 0; else quiet++; msleep(10); }
    SP("RAW video := 0 (navrat %d) ch4 %s po %d ms\n", r, quiet >= 15u ? "stoji" : "BEZI DAL", (int)((uint32_t)get_ms_clock() - t));
    if (lg->kind == LVM_13) fxc_log(2);   /* FXC: H2 — LCD cesta po RAW VYP uvnitr bezici 1x3 */
    pl_raw_ok = quiet >= 15u;
}
/* PL16: uklid ML/DATA — .IDX/.THM klipu, ktere uz na CF nejsou (smazane) */
static int pl_cleanup_data(void)
{
    static char dirs[8][16]; int nd = 0, rm = 0;
    {   static struct fio_file fd; struct fio_dirent *d = FIO_FindFirstEx("A:/DCIM/", &fd);
        if (IS_ERROR(d)) return -1;
        do { if ((fd.mode & 0x10) && fd.name[0] != '.' && nd < 8) snprintf(dirs[nd++], sizeof(dirs[0]), "%s", fd.name); } while (FIO_FindNextEx(d, &fd) == 0);
        FIO_FindClose(d); }
    static char del[64][16]; int ndel = 0;
    {   static struct fio_file ff; struct fio_dirent *e = FIO_FindFirstEx("ML/DATA/", &ff);
        if (IS_ERROR(e)) return 0;
        do {
            int l = strlen(ff.name); if (l < 5 || (strcmp(ff.name + l - 4, ".IDX") && strcmp(ff.name + l - 4, ".THM") && strcmp(ff.name + l - 4, ".TH3"))) continue;
            char nm[16]; int k = 0; while (k < l - 4 && k < 12) { nm[k] = ff.name[k]; k++; } nm[k] = 0;
            int found = 0; for (int i = 0; i < nd && !found; i++) { char p[48]; uint32_t sz; snprintf(p, sizeof(p), "A:/DCIM/%s/%s.MLV", dirs[i], nm); found = FIO_GetFileSize(p, &sz) == 0; }
            if (!found && ndel < 64) snprintf(del[ndel++], sizeof(del[0]), "%s", ff.name);
        } while (FIO_FindNextEx(e, &ff) == 0);
        FIO_FindClose(e); }
    for (int i = 0; i < ndel; i++) { char p[40]; snprintf(p, sizeof(p), "ML/DATA/%s", del[i]); if (FIO_RemoveFile(p) == 0) rm++; }
    return rm;
}
/* LP2 (05.10.): index snimku (PV_N × 13 B = 208 kB) a souhrn sezeni (48 kB) driv v .bss od startu fotaku (volne pri startu jen ~212 kB,
 * TODO #1) ⇒ alokace az pri 1. prehravani a pak drzet do vypnuti (cte je i rl_task — uvolneni by byl soubeh).
 * PVA1 (FX594, memory project_T2_FX591_prehravac_pamet_pv_off_2026_11_11): index = 4 samostatne bloky (3 × 64 kB + 16 kB) misto jednoho 208 kB.
 * pl_mem_once bezi na zacatku pl_task jeste pri RAW ON (mlv_lite drzi shoot + SRM) ⇒ jen AllocateMemory; v ~11 % startu je jeho nejvetsi blok
 * po nacteni modulu 334 128 B [M BOOTFIX 18/168] a po dalsich alokacich < 208 kB ⇒ T2 FX591 [M]: 25/25 sezeni „not enough memory“, az do restartu.
 * Invariant beze zmeny: pv_off != 0 ⇔ vsechny 4 platne (castecny uspech se uvolni a zkusi pri dalsim prehrani). */
static struct lvfix_client pl_client;
static int pl_mem_once(void)
{
    if (!pv_off) {
        uint32_t *o = malloc(PV_N * 4u), *z = malloc(PV_N * 4u), *f = malloc(PV_N * 4u); uint8_t *i = malloc(PV_N);
        if (o && z && f && i) { pv_sz = z; pv_fr = f; pv_fi = i; pv_off = o; }
        else { if (o) free(o); if (z) free(z); if (f) free(f); if (i) free(i); }
    }
    if (!au_off) { uint8_t *b = malloc(AU_N * 5u); if (b) { au_off = (uint32_t *)b; au_fi = (uint8_t *)(au_off + AU_N); au_idx_reset(); } }   /* AU1: 20 kB */
    if (!pl_log && PL_DBGKIT) { pl_log = malloc(PL_LOG_SZ); pl_client.log = pl_log; }   /* UK6: souhrn jen s debug kitem; bez nej SP (i lvfix SP pres client.log) nic nedela */
    return pv_off != 0;
}
static void pl_task(void *unused)
{
    pl_mem_once();
    pl_evhook_ret = 1;   /* FX35: hacek vypinace v lvfix (client.power) */
    pl_tq0 = (uint32_t)get_ms_clock(); pl_kl_n = 0; pl_nkeys = 0; pl_nrawk = 0; pl_keypress_raw_n = 0; pl_keys_free = 0; gal_gen_n = gal_cache_n = gal_play_n = 0; pl_dial_n[0] = pl_dial_n[1] = 0; pl_wheel_n = 0;
    gal_ms = gal_t_clear = gal_t_load = gal_t_blit = gal_t_gen = 0; gal_dma_n = 0;   /* GL12: za sezeni (dřív z minuleho — P06 ukazal casy P05) */
    pl_gm_grab = pl_gm_got = pl_gm_ch = pl_gm_lostn = pl_gm_lostms = pl_gm_lt = 0; pl_gm_last = (uint32_t)PL_GUIMODE; pl_ex_s0 = lens_info.raw_shutter; pl_ex_a0 = lens_info.raw_aperture;   /* GL12 */
    ser_sn = 0;
    if (PL_DBGKIT) {   /* UK6: cislo souhrnu P%02dSUM jen pro log kitu */
        uint32_t sz; int i; char fn[32];
        for (i = 0; i < 99; i++) { snprintf(fn, sizeof(fn), "ML/LOGS/P%02dSUM.TXT", i); if (FIO_GetFileSize(fn, &sz) != 0) break; }
        ser_idx = i; }
    lf->session(1); pl_msg[0] = 0; pl_msg_t = 0;   /* lvfix: HW cesta pro sezeni, logy HW cesty do tohoto souhrnu */
    SP("PL34 prehravac MLV (lvplay " LVPLAY_BUILD ", lvfix API %d) | soubor P%02d | klip %d/%d %s | KONFIG: rezim %s, rychlost %s, SD takt %s, smycka %d, osd %d, warm %d, lvfix_on %d, PV_N %d, PR_NB %d, xoff %d, FX288 galerie 3x3 %d (velke 2.4 %d), FX291 SD OC eff %d | PH1 HDMI (paka %d hdmi_code %d ext %x h2 %d x5h %d p5 %d) sezeni na HDMI %d | PH3 vyjimka RAW %d, UI 16:9 (obrazovka x4/3, obraz x9/8) | C169H sezeni %d (lvfix %d, mozno %d) mrizka %dx%d | konec bez P/R %d x\n",
       lf->ver, ser_idx, pl_menu_sel + 1, ser_nmlv, pl_menu_sel < ser_nmlv ? ser_mlv[pl_menu_sel].path : "-", lg->kind == LVM_X5 ? "1x1 a1 (PLAY1)" : pl_nat ? "NATIV 1080p (PL87)" : "1x3 FIRE", pl_slow_on() ? "slow motion 23,976 (HFR2)" : pl_rt ? "realny cas" : "vsechny snimky", pl_sdclk ? "96" : "160", pl_loop, pl_osd, pl_warm,
       (int)fire_on(), PV_N, PR_NB, (int)pr_xoff, (int)gal_full, (int)gal_big, menu_get_value_from_script("Movie", "SD Overclock"),
       pl_hdmi, hdmi_code, (unsigned)(pl_ext() ? lvfix_ext : 0u), (int)(&lvfix_h2 ? lvfix_h2 : 0u), (int)(&lvfix_x5h ? lvfix_x5h : 0u), pl_p5_ok(), pl_hd_ses, (int)PH_HOLD,
       pl_w169s, &lvfix_c169h ? (int)lvfix_c169h : -1, pl_hd169(), gal_cols(), gal_per() / gal_cols(), (int)pl_end_n);
    SP("PREDIKCE PL1: CF klip ~16 dek. sn/s (SER30 16,4), realny cas 23,976p ⇒ preskoceno ~1/3; sken A po 512 B < 856 ms (SER30 po 64 kB); SD .M00: cele cteni selze (SER30 88/88), "
       "PRICINA (Ghidra sdReadBlk): zamceny priznak dev+0x50 po 1 chybe prenosu pri 160 MHz ⇒ odemceni 0x50=0/0x4C=1 ⇒ cteni B znovu projdou (chyby obcas); pri chybovosti > 20 pct ⇒ 96 MHz a 0 chyb\n");
    ser_flush();
    const int r_carry = pl_raw_carry, r_menu = menu_get_value_from_script("Movie", "RAW video");   /* FX291 bod 3 */
    const int r_off = r_carry && r_menu == 0, r_ns = r_off ? 10 : 20;   /* RAW uz VYP (predane z minuleho sezeni) ⇒ kratsi sonda */
    uint32_t c4 = 0; for (int k = 0; k < r_ns; k++) { if (MEM(0xC0F04400u) & 1u) c4++; msleep(10); }
    int was_raw = c4 > 0 || pl_raw_carry; pl_raw_carry = 0;   /* PX1: RAW vypnulo predchozi sezeni (restart v jinem rezimu) */
    const int r_skip = r_off && !c4;   /* FX291: menu 0 a ch4 stoji ⇒ pl_raw(0) by jen cekal ≥ 350 ms */
    SP("FX291 RAW: predano %d, menu %d, ch4 %d/%d ⇒ %s\n", r_carry, r_menu, (int)c4, r_ns, r_skip ? "uz VYP, pl_raw(0) vynechano" : was_raw ? "vypnout" : "nebylo");
    if (lg->kind == LVM_X5) SP("PLAY1 1x1: RAW video VYP jako 1x3 (dekoder sdili PACK32 s zivym RAW), ch4 %d/%d, RAW automatu a1 uvolnen pri rezervaci\n", (int)c4, r_ns);   /* PLAY1 */
    SP("PX1 rezim LV: %s%s | klip %d | geo LV %d pozadovano %d\n", lg->kind == LVM_X5 ? "1x1 (a1)" : pl_nat ? "nativ 1080p" : "1x3", pl_xm_active ? " (PREPNUTO prehravacem, po konci zpet)" : "", pl_menu_sel,
       pl_geo_now(), pl_g13_req);   /* PLAY54: klic crop_rec bezici LV a klic posledniho prepnuti (-1 = bez prepnuti) */
    if ((pl_g13_req == 1 || pl_g13_req == 2) && pl_geo_now() != pl_g13_req) pl_g13_miss("start sezeni", pl_g13_req, pl_geo_now());   /* PLAY54: crop_rec klic nepotvrdil */
    pl_g13_req = -1;
    if (pl_p5_ok()) { const int i = crop_mood_p11_now(); SP("P5 rezim sezeni: 1x1 preset %d %s | prepnuti do 1x1 %d, restartu sezeni %d, navratu %d, bez ramecku mlv_lite %d, pojistka smycky %d (paka %d) | FX278 RAW ON pred 1x1 %d, RAW po zruseni %d | FX279 RAW VYP pred 1x1 %d, ZAP v 1x1 %d (paka %d)\n", i, i >= 0 ? crop_mood_p11_name(i) : "-", (int)pl_p5_sw, (int)pl_p5_rel, (int)pl_p5_ret, (int)pl_p5_skip3, (int)pl_p5_loop, (int)pl_p5, (int)pl_p5_rawon, (int)pl_p5_rawfix, (int)pl_p5_roff, (int)pl_p5_ron, (int)pl_p5rw); }
    SP("PL-OG PLAY prevzato v LV 5.8K / 5.7K 1.53: %d x od zapnuti (OG ted %d)\n", (int)pl_og_take, &crop_mood_og ? crop_mood_og(0) : -1);   /* FX652 */
    pl_rest_write(was_raw, lens_info.wb_mode, lens_info.kelvin);   /* PL24 */
    if (was_raw && !r_skip) { snprintf(pl_ph, sizeof(pl_ph), "RAW video off..."); pl_raw(0); } else if (r_skip) pl_raw_ok = 1; PL_TW("raw vyp");
    if (was_raw && !pl_raw_ok) { pl_raw(0); }   /* PL9: 2. pokus */
    if (was_raw && !pl_raw_ok) PL_MSG("cannot stop RAW video - try again");
    else if (!pl_quit) pl_session();
    if (pl_shut) { pl_on = 0; pl_set_lg(&lg_13); return; }   /* PL24: vypinani — nic dalsiho (zadne FIO/GUI/prop) */
    pl_gui(0);   /* PL22: pojistka */
    if (pl_ap_moved) { msleep(200); lens_set_rawaperture(pl_ap_orig); SP("CLONA vracena na %d\n", (int)pl_ap_orig); pl_ap_moved = 0; }   /* PL21 */
    int relaunch = pl_relaunch; pl_relaunch = -1;
    if (relaunch >= 0 && relaunch < ser_nmlv) { pl_raw_carry = was_raw; if (was_raw && (pl_rl_tgt & 0xFF) == 4) SP("P5 restart do 1x1 (cil %x): RAW VYP pres prepnuti, ZAP az v 1x1 (pl_xm_task)\n", (unsigned)pl_rl_tgt); }   /* PX1: hned dalsi sezeni ⇒ RAW nechat vypnute; FX279: i pro cil 1x1 (FX278 RAW ON PRED prepnutim ❌ — PX6 bod 4 „RAW az v cilovem rezimu“) */
    else { relaunch = -1;
        pl_end_n++; SP("KONEC SEZENI bez Pause/Resume (%d x): %s\n", (int)pl_end_n, lg->kind == LVM_X5 ? "1x1 a1 bezi dal" : "stream_end s bounce");   /* FX580 */
        PL_TA("konec");   /* FX291 znacka */
        if (pl_shut || pl_pwr_ev) { pl_on = 0; pl_set_lg(&lg_13); return; }   /* FX292: vypinac na konci sezeni ⇒ NIC (zadne RAW ON, uklid FIO_RemoveFile, PLREST) */
        if (was_raw && pl_xm_active && !pl_shut && crop_mood_play(0x800) > 0) pl_raw_after = 1;   /* PX6: RAW az po navratu rezimu */
        else if (was_raw) { snprintf(pl_ph, sizeof(pl_ph), "RAW video on..."); pl_raw(1); } }
    pl_rl_tgt = 0;   /* FX278 */
    if (pl_shut || pl_pwr_ev) { pl_on = 0; pl_set_lg(&lg_13); return; }   /* FX292: po vypinaci zadny uklid / FIO */
    {   static int cl_done = 0;   /* FX292 bod 9: 1× po startu (klipy smazane mimo prehravac); mazani v prehravaci uklidi samo (pl_delete_clip) */
        if (!cl_done) { int rm = pl_cleanup_data(); cl_done = 1; SP("UKLID ML/DATA: smazano %d souboru po smazanych klipech\n", rm); }
        else SP("UKLID ML/DATA vynechan (FX292: uz po startu)\n"); }
    PL_TA("uklid");   /* FX291 znacka */
    SP("KONEC t=%d ms\n", (int)get_ms_clock()); ser_flush();
    if (relaunch < 0 && !pl_raw_after) FIO_RemoveFile("ML/DATA/PLREST.TXT");   /* PL24: normalni konec ⇒ neni co obnovovat; PX1: pri restartu plati dal */
    pl_mode = 0; pl_gal_start = 0;
    snprintf(pl_stat, sizeof(pl_stat), "P%02d: %d frames, %d errors", ser_idx, (int)pr_ok, (int)pr_bad);
    lf->session(0); pl_ph[0] = 0;
    pl_xs_style = 0;
    if (relaunch < 0 && pl_xm_active && !pl_shut && crop_mood_play(0x800) <= 0) { crop_mood_play(0); pl_xm_active = 0; pl_xm_dark = 0; }   /* PX5: puvodni rezim = ten, co bezi (3x3 ⇒ 3x3) ⇒ nic; PC1: kryt odkryje pojistka PX2 (xs_stop(1)) */
    else if (relaunch < 0 && pl_xm_active && !pl_shut && !pl_xm_dark) { xs_start("Loading live view"); pl_xm_dark = 1; }   /* PC1: navrat pod krytem (driv zhasnuty displej) */
    if (relaunch >= 0) { pl_menu_sel = relaunch; pl_gal_start = pl_relaunch_gal; pl_req_key = 0; pl_xm_checked = 0; pl_req = 1; }   /* PX8: i do galerie */
    pl_relaunch_gal = 0;   /* PX1: pl_step prepne rezim a spusti (pl_req PRED pl_on = 0 ⇒ zadny navrat mezi tim) */
    if (lg->kind == LVM_X5) lf->x5_attach(0);   /* PLAY1: konec rezervace a1 (i po neuspesnem startu) */
    xs_unpatch();   /* GL86: pojistka (pl_gui(1) nevzal GUI) — po vypinaci sem nedojde (navrat vyse) */
    if (!pl_gui_grab) gl86e_release();   /* GL86E: pojistka */
    pl_on = 0; pl_set_lg(&lg_13); pl_quit = 0; pl_clear = 1; pl_keys_free = 0; pl_hd_ses = -1;
    lf->bars_burst((uint32_t)get_ms_clock());   /* PL40: po prehravaci hned mazat pruhy */
}
/* PX6 (04.10.) — JEDEN UNIVERZALNI PRECHOD pro vsechny zmeny rezimu prehravacem (vstup, klip jineho typu, NAVRAT):
 *   1) vybrat cil (crop_mood_play | 0x200: jen cm_sync, bez restartu) — cil 1x3 ⇒ lvfix se pripravi >= 1,2 s (PL82/PX3)
 *   2) restart LV = zoom bounce bez prekryvu crop_rec (crop_mood_play | 0x100; CM33 cesta)
 *   3) pockat na cil: 1x3 ⇒ zdravy FIRE (kriterium boot screen/PL80, jinak 1x lv_bounce), jiny ⇒ 6804 ustaleny
 *   4) teprve pak RAW video (pri navratu) a odkryt (Loading pri vstupu / zhasnuty displej pri odchodu).
 * PX5 navrat pres Pause/Resume (CM40) + RAW zapnute PRED restartem ⇒ 3x3 rozbite (user); tataz zmena 1x3 ⇒ 3x3 zoom bouncem
 * pri restartu sezeni (RAW vypnute) byla ve stejnem behu cista (PLWAIT klipy 1, 7) ⇒ navrat jde ted presne tou cestou.
 * Novy rezim = jen radek v pl_kind_of (typ klipu) a crop_mood_play (cm_sync); prechod se nemeni. */
static int pl_fw_nw = 0;   /* FX298 B: 0 puvodni, 1 nove kriterium splneno, 2 nove nesplneno (rozhodl zdravy) */
static int pl_fire_wait(void)   /* PX6 krok 3: zdravy FIRE po restartu LV; 1 = zdravy, 2 = zdravy po bounce, 0 = nezdravy */
{
    int bounced = 0; uint32_t tb = (uint32_t)get_ms_clock();
    pl_fw_h1 = 0; pl_fw_nw = 0;   /* FX291 znacka: 1. zdravy (kolik z min. 1200 ms je navic); FX298 B znacka */
    const int nw = &lvfix_fire_run_ok != 0;   /* RC4: vzdy nove kriterium (FX298 B ABAB [M]: 12 v rade rozhodlo 4/4, zdravy 0); 0 jen bez lvfix_fire_run_ok */
    for (;;) {
        if (pl_shut || pl_pwr_ev) return 0;   /* FX292: po vypinaci NIC (zadny lv_bounce) */
        uint32_t el = (uint32_t)get_ms_clock() - tb;
        int healthy = fire_on() && lf->healthy();
        if (healthy && !pl_fw_h1) pl_fw_h1 = el | 1u;
        if (nw && el >= 300u && fire_on() && lvfix_fire_run_ok(12)) { pl_fw_nw = 1; return 1 + bounced; }   /* FX298 B: 12 plnych v rade */
        if (el >= 1200u && healthy) { pl_fw_nw = nw ? 2 : 0; return 1 + bounced; }   /* dv_s_* 1×/s ⇒ aspon 1 cela sekunda po restartu */
        if (el >= 3500u) { if (bounced) return 0; if (lf->lv_bounce()) bounced = 1; tb = (uint32_t)get_ms_clock(); continue; }
        msleep(100);
    }
}
/* J2 (02.11., test FX473: po navratu z prehravace ve 3x3 16:9 Canon pruh zmizel, zustal odsazeny pruhledny bar, 2× kos ho vratil):
 * navrat na zive LV = smazat BMP prehravace a pozadat o plne prekresleni — redraw() posle MLEV_REDRAW ⇒ _redraw_do v GUI uloze (dialog LV Canonu
 * vc. pruhu 16:9 + crop_set_dirty ⇒ ML cropmarks a lvinfo), totez co zavreni ML menu. Spolecne pro vsechny vystupy: xs_stop (konec z nacitani),
 * navrat PX6, konec sezeni (driv BEZ prekresleni ⇒ J2) a PB8 (T2). Vola se jen z uloh lvplay / rl_task, nic neblokuje; po vypinaci nic
 * (pravidlo 1), pri otevrenem menu ne (prekresli ho menu samo). Navrat 1 = prekresleni vyzadano. */
static int pl_lv_reveal(void)
{
    if (pl_shut || pl_pwr_ev || gui_menu_shown()) return 0;
    bmp_fill(COLOR_EMPTY, 0, 0, 720, 480); redraw();
    return 1;
}
static int pl_lv_goto(int w, uint32_t *tprep, int *health)   /* w: 1 = 1x3, 2 = 3x3, 0 = puvodni; navrat crop_mood_play (-2 = 1x3 nezdravy) */
{
    uint32_t tp = (uint32_t)get_ms_clock(); int hz = -1, r;
    int to13 = 0;
    const int f169 = w & 0x2000; w &= ~0x2000;   /* C169: 3x3 s orezem 16:9 — crop_rec cm_play_169 */
    if (crop_mood_play(w | 0x200 | f169) == 0) to13 = &crop_preset_index && crop_preset_index == 1;   /* 1) vyber */
    pl_lg_hivt = 0;   /* FX291 znacka: 1. hivt_ready v priprave (podklad pro hradlo pripravenosti, SYNTEZA bod 5) */
    if (to13) while (((uint32_t)get_ms_clock() - tp < 1200u || (!lf->hivt_ready() && (uint32_t)get_ms_clock() - tp < 3000u)) && !pl_shut && !pl_pwr_ev) { if (!pl_lg_hivt && lf->hivt_ready()) pl_lg_hivt = ((uint32_t)get_ms_clock() - tp) | 1u; msleep(50); }
    *tprep = (uint32_t)get_ms_clock() - tp;
    if (pl_shut || pl_pwr_ev) { *health = -1; return -3; }   /* FX292: po vypinaci zadny restart LV */
    const uint32_t trs = (uint32_t)get_ms_clock(), x5n0 = &crop_x5e_n ? crop_x5e_n : 0u;   /* FX298 A: vstupy do x5 PRED restartem */
    r = crop_mood_play(w | 0x100 | f169);                                                            /* 2) restart */
    pl_lg_trs = (uint32_t)get_ms_clock() - trs; const uint32_t tcil = (uint32_t)get_ms_clock();   /* FX291 znacka */
    if (r >= 0 && to13) {                                                                            /* 3) cil */
        hz = pl_fire_wait();
        if (!hz) r = -2;
    } else if (r >= 0) {
        const int x5 = (w & 0xFF) == 4 || (!w && &crop_mood_is11 && crop_mood_is11());   /* P5: 1x1 ⇒ po bounce polling crop_rec x1 → x5 (jako start LV v 1x1) */
        uint32_t tb = (uint32_t)get_ms_clock(), last = 0, tl = 0; int same = 0, ok2 = 0;
        const int f3 = !x5 && (w & 0xFF) == 2, f1 = x5 && &crop_x5e_n;   /* FX298 C2 (cil 3x3) / A (cil 1x1) */
        pl_lg_fast = 0;
        while ((uint32_t)get_ms_clock() - tb < (x5 ? 6000u : 2000u) && !pl_shut && !pl_pwr_ev) {   /* 6804 dvakrat po sobe stejny, LV bezi, x1 (P5: 1x1 cil x5); FX292: vypinac ⇒ konec */
            const uint32_t tn = (uint32_t)get_ms_clock(), v = (uint32_t)shamem_read(0xC0F06804u);
            if (f3 || f1) {   /* FX298: znamy cil (6804 nativu / dokonceny vstup crop_rec do x5) 2× po 20 ms; puvodni kriterium dal po 100 ms jako pojistka */
                const int c = f3 ? (v == lg_nat.r6804 && lv && !LV_PAUSED && lv_dispsize == 1) : (crop_x5e_n != x5n0 && lv && !LV_PAUSED && lv_dispsize == 5);
                ok2 = c ? ok2 + 1 : 0;
                if (ok2 >= 2 && tn - tb >= 40u) { pl_lg_fast = f3 ? 2 : 1; break; }
            }
            if (!(f3 || f1) || tn - tl >= 100u) { tl = tn;
                same = (v == last && lv && !LV_PAUSED && lv_dispsize == (x5 ? 5 : 1)) ? same + 1 : 0; last = v;
                if (same >= 3 && tn - tb >= 300u) break; }
            msleep((f3 || f1) ? 20 : 100);
        }
    }
    pl_lg_tcil = (uint32_t)get_ms_clock() - tcil;   /* FX291 znacka */
    *health = hz;
    return r;
}
static void pl_xm_task(void *unused)   /* PX1: prepnuti rezimu (blokuje ~1–4 s) mimo rl_task */
{
    int w = pl_xm_want, hz; uint32_t tp;
    if (pl_shut || pl_pwr_ev) { pl_xm_state = 0; return; }   /* FX292: po vypinaci NIC */
    if (!w) { xs_start("Loading live view"); pl_xm_dark = 1; }   /* navrat pod krytem PC1 (driv zhasnuty displej); kdyz uz kryt bezi (konec sezeni), jen podtitul */
    const int to11 = (w & 0xFF) == 4 && pl_p5rw; int roff = 0;   /* FX279 */
    if (to11 && !pl_raw_carry) { uint32_t c = 0; for (int k = 0; k < 10; k++) { if (MEM(0xC0F04400u) & 1u) c++; msleep(10); }
        if (c) { pl_raw(0); roff = 1; pl_p5_roff++; pl_wlog("P5 RAW VYP pred prepnutim do 1x1"); } }
    int r = pl_lv_goto(w | ((w == 2 && pl_xm_169) ? 0x2000 : 0), &tp, &hz);   /* C169 */
    if (pl_shut || pl_pwr_ev) { pl_xm_state = 0; return; }   /* FX292: vypinac behem prepnuti ⇒ zadne RAW ZAP, display_on, FIO */
    if (!w && pl_lg_fast == 1 && pl_raw_after) { pl_raw_after = 0; pl_raw(1); FIO_RemoveFile("ML/DATA/PLREST.TXT"); }   /* FX298 A: RAW hned v cilovem x5, ne az po logech */
    if (to11 && (roff || pl_raw_carry)) { pl_raw(1); pl_raw_carry = 0; pl_p5_ron++; pl_wlog(r >= 0 ? "P5 RAW ZAP v cilovem 1x1" : "P5 RAW ZAP (prepnuti selhalo)"); }   /* FX279: a1 potrebuje zivy RAW */
    uint32_t full, rows, armed; lf->fire_stats(&full, &rows, &armed);
    if ((w & 0xFF) == 4 && r >= 0) pl_p5_sw++; else if (!w && r > 0 && &crop_mood_is11 && crop_mood_is11()) pl_p5_ret++;   /* P5 */
    if (w && r >= 0) { pl_p5_lt = w; pl_p5_lt_t = (uint32_t)get_ms_clock(); } else if (!w) pl_p5_lt = 0;   /* P5: pojistka smycky */
    if ((w & 0xFF) == 1 || (w & 0xFF) == 3) fxc_log(1);   /* FXC: stav ořezové / LCD cesty po prepnuti do 1x3 */
    { char t[112]; snprintf(t, sizeof(t), "PX6 rezim %x: priprava %d ms, navrat %d, FIRE %s (full %d rows %d armed %d) 6804 %x", (unsigned)w, (int)tp, r, hz < 0 ? "-" : hz == 1 ? "zdravy" : hz == 2 ? "zdravy po bounce" : "NEZDRAVY",
                           (int)full, (int)rows, (int)armed, (unsigned)shamem_read(0xC0F06804u)); pl_wlog(t); }
    { char t[124]; snprintf(t, sizeof(t), "FX291 PX6 casy: restart %d ms, cil %d ms (%s, 1. zdravy FIRE po %d ms), hivt v priprave %d ms", (int)pl_lg_trs, (int)pl_lg_tcil,
                           hz < 0 ? (pl_lg_fast == 1 ? "FX298 A x5" : pl_lg_fast == 2 ? "FX298 C2 6804" : "puvodni") : pl_fw_nw == 1 ? "FX298 B 12 v rade" : pl_fw_nw == 2 ? "B: rozhodl zdravy" : "zdravy (B sudy)",
                           hz < 0 ? 0 : (int)pl_fw_h1, (int)pl_lg_hivt); pl_wlog(t); }
    pl_xm_r = r;   /* FX291 bod 7 */
    if (!w) { char t[80]; snprintf(t, sizeof(t), "FX292 navrat: start ulohy %d ms po pozadavku (FX298 pojistka 50 ms + hw_idle)", (int)pl_xr_ms); pl_wlog(t); }
    if (!w) {
        pl_xm_active = 0;
        if (pl_raw_after) { pl_raw_after = 0; pl_raw(1); FIO_RemoveFile("ML/DATA/PLREST.TXT"); }   /* 4) RAW az v cilovem rezimu */
        pl_xm_dark = 0; if (!lf->fb_bounce()) pl_fb_enable(2);   /* quiet restart crop_rec Canon kresleni vypnul */
        if (!display_is_on()) display_on();   /* pojistka: Canon displej sam zhasl */
        if (!xs_on && !A1COVER()) pl_lv_reveal();   /* FX296: navrat do 1x1 ⇒ cerny kryt lvfix az do zivych snimku a1; PC1: s krytem odkryje xs_stop(1) (pojistka PX2) */
        pl_xm_n++; pl_xm_t = (uint32_t)get_ms_clock() | 1u; pl_xm_state = 0; return;
    }
    if (r == -2) { pl_req = 0; pl_xm_active = 1; snprintf(pl_stat, sizeof(pl_stat), "cancelled: 1x3 preview not ready"); pl_xm_restore = (uint32_t)get_ms_clock() | 1u; pl_xm_state = 0; return; }
    if (r >= 0) pl_xm_active = 1; else xs_stop(1);
    pl_xm_n++;
    pl_xm_t = (uint32_t)get_ms_clock() | 1u; pl_xm_state = 2;
}
/* ── rl_task: seznam klipu pri otevreni menu + spoustec ── */
static void pl_rescan(void)
{
    ser_nmlv = 0; ser_mlv_scan(); pl_mk_clear();   /* PL73: indexy se preradi ⇒ oznaceni neplati */
    for (int i = 0; i < ser_nmlv; i++) { int b = i; for (int j = i + 1; j < ser_nmlv; j++) if (ser_mlv[j].ts > ser_mlv[b].ts) b = j; if (b != i) { ser_mlv_t t = ser_mlv[i]; ser_mlv[i] = ser_mlv[b]; ser_mlv[b] = t; } }   /* nejnovejsi prvni; PL74: max n kopii (stovky klipu) */
    /* PB10 (10.10.): ZADNY pristup na SD (B:) mimo sezeni — stat .M00 tady bezel pri 160 MHz OC a po 1 chybe prenosu zamkl ovladac SD
     * (dev+0x50 ⇒ „File create error“ spanningu pri dalsim REC, visici zapisovac, dioda; T1/T2 to delaly pred kazdym REC). span se zjisti
     * az v sezeni (pl_load) po prepnuti na 96 MHz; do te doby 0 = neznamo (menu bez „+SD“). */
    for (int i = 0; i < ser_nmlv; i++) ser_mlv[i].span = 0;
    if (pl_menu_sel >= ser_nmlv) pl_menu_sel = 0;
}
static char pl_why[64] = "";
volatile uint32_t pl_c2_take = 0;   /* PL-C2: kolikrat jsme vzali PLAY v 1x1 bez beziciho nasleho nahledu (Centre / Half na HDMI) */
static int pl_ready(void)   /* PL1b: jako ser_ok_lv + pset_armed + init_gate, ale s DUVODEM (PL1: jen „neni 1x3 LV s FIRE“) */
{
    if (pl_ext() && !pl_hd_ok()) { snprintf(pl_why, sizeof(pl_why), "%s", !pl_hdmi ? "HDMI: player is LCD only" : "AV / HDMI 480p: player is LCD only"); return 0; }   /* HDMI H1: PLAY v LV ⇒ Canon prehravani; PH1: HDMI 1080 s pakou ano */
    uint32_t r6804 = (uint32_t)shamem_read(0xC0F06804u);
    if (pl_x5_live() && !gui_menu_shown()) { pl_why[0] = 0; return 1; }   /* PLAY1: 1x1 nahled Full bezi */
    /* PL-C (user 08.11. pri brane: „kdyz nekdo nahrava v Centre a pak da PLAY, at se to prepne na Full a hraje — at to je vsude stejne“):
     * v 1x1 s nahledem Centre nas develop nebezi (x5_geo 0) ⇒ pl_ready vracelo 0 („1x1: waiting for preview (Full)“) a klavesa PLAY propadla
     * Canonu ⇒ otevrel se Canon prohlizec. Prepnuti uz umime: sezeni si rezim klipu nastavuje samo (P5 = cm_play_ovr 4: 1x1 preset klipu
     * s Preview Full, jen RAM ⇒ vypnuti behem prehravani vraci puvodni rezim) a vetev `pl_p5_ok()` v pl_xm rozhoduje „cil != bezici“ i z 1x1.
     * Staci tedy klavesu vzit. Jen pro Preview Centre (cm_fr 4 / 0) — „ceka na Full“ pri rozjezdu nahledu se chova jako dosud. */
    /* PL-C2 (08.11. po testu FX552 [M]): rozhoduje SKUTECNY stav, ne nastaveni. Puvodni test na „Preview = Centre“ selhal, protoze user mel
     * nastaveno Preview = Half (KONFIG „Preview 3.3K 2“) a na HDMI se Half jen CHOVA jako Centre (znama mez „HDMI za behu v 1x1 ⇒ Centre“).
     * Podminka: jsme v 1x1 (ds 5), nas develop nebezi (pl_x5_live vyse uz nesedi) a nic nebrani ⇒ klavesu vzit; sezeni si Full nastavi samo (P5). */
    /* PL-C3 (FX554 [M] + FX553 P00SUM bitove totez): PL-C2 platilo i PO nasem prepnuti na Full (pl_xm_state 2, pl_xm_active), nez a1 nabehl ⇒ pl_x5_live 0 ⇒
     * deskriptor lg_nat v x5 ⇒ „START nativ 1080p“ ⇒ RAW nejde vypnout (ch4 BEZI DAL 2×) ⇒ „cannot stop RAW video“. Uspesny tok 07.11. [M] tu cekal
     * „1x1: waiting for preview (Full)“ ~1 s do „START 1x1 (a1)“. PL-C2 tedy jen pro PREVZETI klavesy (zadny pozadavek, zadne prepnuti). */
    if (!pl_req && pl_xm_state == 0 && !pl_xm_active && lv && !LV_PAUSED && !RECORDING && !gui_menu_shown() && lv_dispsize == 5) { pl_why[0] = 0; pl_c2_take++; return 1; }
    /* PL-OG (user 17.11. po FX651: „u 5.8K pri PLAY znovu nativni Canon — ve vsech modech to musi hodit na nas prehravac“): v LV Crop mood 5.8K / 5.7K 1.53
     * (crop_mood_og(0) != 0) nebezi FIRE ani nas develop ⇒ nize „needs 1x3 or 1080p LiveView“ a klavesa propadla Canonu (TEST_V10 C 04.11. [M]). Prepnuti z OG
     * uz umime: sezeni (rl_task, PX1 / P5) vezme cil klipu (1x3 / 3x3 / 1x1 preset; klip 5.8K / 5.7K 1.53 ⇒ 3x3 + hlaska) a po konci crop_mood_play dotaz
     * vrati cm_ogc (navrat do 5.8K). Jako PL-C2 tedy jen prevzit klavesu — zadny pozadavek ani prepnuti tady (GUI hak, pravidlo 4). */
    if (!pl_req && pl_xm_state == 0 && !pl_xm_active && lv && !LV_PAUSED && !RECORDING && !gui_menu_shown() && lv_dispsize == 1 && &crop_mood_og && crop_mood_og(0) && is_movie_mode()) { pl_why[0] = 0; pl_og_take++; return 1; }
    const char *w = !lv ? "no LiveView" : LV_PAUSED ? "LiveView paused" : RECORDING ? "recording" : (lv_dispsize == 5 && !gui_menu_shown()) ? "1x1: waiting for preview (Full)" : lv_dispsize != 1 ? "zoom x5/x10 - back to x1" :
                    gui_menu_shown() ? "menu open" :
                    !fire_on() ? (r6804 == lg_nat.r6804 ? 0 : lf->fire_mode(r6804) ? (pl_ext() && !(&lvfix_h2 && lvfix_h2) ? "HDMI preview Native: use Same as LCD / Fill width" : "1x3 LV fix is OFF") : "needs 1x3 or 1080p LiveView (crop OFF)") :   /* PL87: nativ 1080p; PH1: 1x3 na HDMI jen s plátnem H2 */
                    !lf->fire_mode(r6804) ? "1x3 preset not active" : !fire_armed() ? "LV fix not ready - toggle LiveView" : 0;
    if (w) snprintf(pl_why, sizeof(pl_why), "%s [6804 %x a%d f%d d%d]", w, (unsigned)r6804, (int)fire_armed(), (int)fire_on(), (int)lv_dispsize);
    else pl_why[0] = 0;
    return w == 0;
}
static void pl_wlog(const char *t)   /* PL1d: kratky denik cekani (ML/LOGS/PLWAIT.TXT, append) */
{
    if (!PL_DBGKIT || !lf || pl_shut || pl_pwr_ev || !lf->fio_ok()) return;   /* OV1: pravidlo 2 — zapis jen pres fio_ok, po vypinaci nic; UK6: bez kitu hned zpet */
    FILE *f = FIO_CreateFileOrAppend("ML/LOGS/PLWAIT.TXT"); if (!f) return;
    char b[256]; int n = snprintf(b, sizeof(b), "t=%d %s\n", (int)get_ms_clock(), t); if (n > (int)sizeof(b) - 1) { n = (int)sizeof(b) - 1; b[n - 1] = '\n'; }   /* FX565 [M]: 128 B uriznul radek PH3 i s koncem radku */
    FIO_WriteFile(f, b, n); FIO_CloseFile(f);
}
/* FXC (audit research_2026_11_09_kryt_audit §4; user FX566/FX567: „1. pruchod 1x3 po studenem startu mixer“): pasivni sonda — jen cteni (MMIO pres shamem_read,
 * kod a stav EEKO pres nekesovanou adresu 0x41E…), 0 haku / uloh / slotu. kde 1 = pl_xm_task pred „PX6“ s cilem 1x3, kde 2 = po RAW VYP v sezeni 1x3.
 * Predikce zdravy 1x3: 110C0 15, 11934 8d9076f, 11590 46c03b7, 112C8 25a77, 11308 101040, kod 2d01d201 2801d201, konfig 17, spust 17, 6804 962011b.
 * H1 (stara I-cache EEKO) ⇒ mixer s kde 1 110C0 6 / 11934 2ff047f / konfig 7 a kodem v DRAM spravnym; H2 (RAW VYP uvnitr 1x3) ⇒ kde 1 0x15, kde 2 6. */
static void fxc_log(int kde)
{
    if (!PL_DBGKIT || pl_shut || pl_pwr_ev) return;   /* UK6: sonda jen s debug kitem (vystup jde jen do PLWAIT) */
    char t[200]; snprintf(t, sizeof(t), "FXC1 kde %d | 110C0 %x 11934 %x | 11590 %x 112C8 %x 11308 %x | kod %x %x | konfig %x spust %x mi %x | 6804 %x", kde,
        (unsigned)shamem_read(0xC0F110C0u), (unsigned)shamem_read(0xC0F11934u), (unsigned)shamem_read(0xC0F11590u), (unsigned)shamem_read(0xC0F112C8u), (unsigned)shamem_read(0xC0F11308u),
        (unsigned)MEM(0x41E176B8u), (unsigned)MEM(0x41E18B08u), (unsigned)MEM(0x41E80564u), (unsigned)MEM(0x41E80568u), (unsigned)((MEM(0x41E8054Cu) << 16) | (MEM(0x41E80550u) & 0xFFFFu)),
        (unsigned)shamem_read(0xC0F06804u));
    pl_wlog(t);
}
static void pl_ctl_tick(uint32_t now)   /* PL8: z rl_task (10×/s) behem proudu */
{
    static uint32_t last_rep = 0, cool = 0; static int dial_init = 0; static uint8_t s0 = 0, a0 = 0;
    if (!pl_streaming || pl_quit) { dial_init = 0; pl_hold_dir = 0; return; }
    /* drzeni ◀▶: po 0,4 s opakovat, krok roste 1 → 3 → 8 → 24 snimku (kazdy dalsi az po zobrazeni predchoziho) */
    (void)last_rep;   /* PL11: drzeni ◀▶ presunuto do dekoderu (rl_task tika jen po 100 ms) */
    /* kolecka: Canon je v LV posle rovnou jako zmenu casu (horni) / clony (zadni), ne jako klavesu ⇒ zachytit zmenu a vratit puvodni */
    if (pl_gui_grab || shooting_mode != SHOOTMODE_M) { dial_init = 0; return; }   /* PL22: kolecka chodi jako klavesy (GUI 86); expozice jen zaloha. v Av/Tv/P ⇒ nic */
    if (!dial_init) {
        s0 = lens_info.raw_shutter; a0 = lens_info.raw_aperture; dial_init = 1;
        /* PL21: clona na kraji rozsahu (napr. f/1.7 uplne otevrena) ⇒ zadni kolecko jednim smerem nic nezmeni ⇒ na dobu prehravani doprostred */
        /* PL22: centrovani clony (PL21) zruseno — s adapterem se nastaveni neudrzelo ⇒ smycka „ujizdi doprava“ */
        return;
    }
    if (now - cool < 350u) return;
    uint8_t s = lens_info.raw_shutter, a = lens_info.raw_aperture;
    if (pl_del_dlg && ((s && s0 && s != s0) || (a && a0 && a != a0))) {   /* PL18: kolecka v dialogu smazani = No/Yes */
        cool = now; if (s != s0) lens_set_rawshutter(s0); if (a != a0) lens_set_rawaperture(a0); pl_del_yes = !pl_del_yes; return;
    }
    if (s && s0 && s != s0) {   /* horni kolecko ⇒ dalsi / predchozi klip */
        int dir = s > s0 ? 1 : -1; cool = now; pl_dial_n[0]++; pl_key_t = now;
        lens_set_rawshutter(s0);
        if (pl_mode == 1) { int c = pl_gal_sel + dir * 6; if (c < 0) c = 0; if (c >= ser_nmlv) c = ser_nmlv - 1; pl_gal_sel = c; }   /* PL15: galerie = stranka */
        else if (ser_nmlv > 1) { int c = pl_cur_clip + dir; if (c < 0) c = ser_nmlv - 1; if (c >= ser_nmlv) c = 0; pl_clip_req = c; pl_switching = 1; pl_gen++; }
    } else if (a && a0 && a != a0) {   /* zadni kolecko ⇒ ±5 s */
        int dir = a > a0 ? 1 : -1; cool = now; pl_dial_n[1]++; pl_key_t = now;
        lens_set_rawaperture(a0);
        if (pl_mode == 1) { int c = pl_gal_sel + dir; if (c < 0) c = 0; if (c >= ser_nmlv) c = ser_nmlv - 1; pl_gal_sel = c; return; }
        uint32_t d = pl_inf.fpsd ? 5u * pl_inf.fpsn / pl_inf.fpsd : 120u, f = pl_cur_fr;
        f = dir > 0 ? f + d : (f > d ? f - d : 0);
        pl_eof = 0; pl_seek((int32_t)pl_find_fr(f), pl_pause);
    }
}
/* FX297 (pasivni znacka; research_2026_10_20_sensor_switch R4 pripsal PLWAIT 1597–1669 ms pojistce 1500 — [M] FX295 to byl restart a1 po klavese PLAY): start z ML menu
 * (pozadavek bez klavesy a bez PX prepnuti) ceka pevne 1500 ms (PL9: reinit LV po zavreni menu se zmenou). Kolikrat se behem cekani zmenil 6804 / LV stal ⇒ podklad kriteria klidu. */
static uint32_t pl_mw_on = 0, pl_mw_r6 = 0, pl_mw_n = 0, pl_mw_last = 0, pl_mw_pz = 0;
/* PE1 (user 08.11.2026: „kdyz otevre uzivatel prehravac a nema zadne nahravky, dal bych tam jasnou hlasku a ne neco random“).
 * [M FX561 P00/P01] prazdna karta ⇒ sezeni stejne zacalo (RAW VYP, 53 MB, memset, reset LV ~3,4 s) a skoncilo hlaskou „no 1x1 clip from this Crop mood mode“.
 * Ted: PLAY bez klipu ⇒ sezeni vubec nezacit, v LV 3 s hlaska (bmp_printf 10×/s — NotifyBox v 1x1 Full LV neni videt). */
static volatile uint32_t pe1_t = 0, pe1_n = 0;
/* KRYT2 P3 (user 09.11. 19:15 „jj kryt i stav waiting“; navrh U8): cekani na pripravenost pod krytem Loading (driv zluty text „Waiting (60 s)“ pres zive LV) —
 * podtitul = duvod + „PLAY = cancel“; PLAY zrusi; 12 s ⇒ zrusit a duvod ukazat v zivem LV po odkryti (jako PE1). Odkryti = PX2 (predikat obrazu / 4 s). */
static volatile int pw_cov = 0, pw_msg = 0; static volatile uint32_t pw_n = 0, pw_cancel = 0; static char pw_txt[64] = "";
static const char *pe1_txt = PE1_TEXT;
static void pe1_cancel(uint32_t now)   /* PE1: pozadavek zrusit (jeste nic nezacalo) + hlaska v LV */
{
    pl_req = 0; pl_req_key = 0; pl_xm_checked = 0; pl_gal_start = 0; pe1_t = now | 1u; pe1_n++; pe1_txt = PE1_TEXT;
    char t[64]; snprintf(t, sizeof(t), "PE1 PLAY bez klipu na karte (%d x) ⇒ hlaska, sezeni nezacato", (int)pe1_n); pl_wlog(t);
}
static void pl_step(uint32_t now)
{
    pl_rest_boot();   /* PL24 */
    if (pl_on && PL_DBGKIT) {   /* GL12 pasivne (jen kit) */
        const uint32_t gm = (uint32_t)PL_GUIMODE;
        if (gm != pl_gm_last) { pl_gm_last = gm; pl_gm_ch++; }
        if (pl_gui_grab && !pl_gm_got) { pl_gm_got = 1; pl_gm_grab = gm; }
        if (pl_gui_grab && gm != 86u) { if (!pl_gm_lt) { pl_gm_lt = now | 1u; pl_gm_lostn++; } }
        else if (pl_gm_lt) { pl_gm_lostms += now - pl_gm_lt; pl_gm_lt = 0; } }
    if (pl_on && !pl_shut && (sensor_cleaning || ml_shutdown_requested)) {   /* GUI rezim jen logovat (adresa „not sure“) */   /* PL27: pojistka — GUI uz NEmenit, jen ukoncit prehravani */
        pl_gui_grab = 0; pl_shutdown_now(); }
    pl_ctl_tick(now);
    if (pl_on) pl_stall_check(now);   /* PS1/LP2: hlidac zaseknuti — z rl_task, nezavisle na dekoderu */
    static int menu_was = 0; static uint32_t ok_since = 0, req_t = 0;
    int ms = gui_menu_shown();
    if (ms && !menu_was && !pl_on) pl_rescan();
    menu_was = ms;
    if (!pl_on && !pl_req && pl_xm_active && !pl_xm_restore && pl_xm_state != 1) pl_xm_restore = now | 1u;   /* PX1: konec / zruseni ⇒ vratit rezim (PX5: bez obrazovky, jako odchod z menu) */
    if (!pl_on && !pl_req && pl_xm_restore && pl_xm_state != 1) {   /* PX1: navrat puvodniho rezimu po prehravani */
        if (!lv || RECORDING) { pl_xm_restore = 0; pl_xm_want = 0; pl_xm_169 = 0; crop_mood_play(0); pl_xm_active = 0; pl_xm_dark = 0;   /* PC1: kryt odkryje pojistka PX2 */
                                if (pl_raw_after) { pl_raw_after = 0; pl_raw(1); FIO_RemoveFile("ML/DATA/PLREST.TXT"); } }   /* mimo LV: jen nastaveni (start LV ho pouzije) */
        else if (!gui_menu_shown() && !LV_PAUSED && (lv_dispsize == 1 ? hw_idle() : (pl_p5_ok() && lv_dispsize == 5)) && (int32_t)(now - pl_xm_restore) > 50) {   /* FX298 D-XM: 200 → 50 */   /* P5: + z 1x1 (a1 zastavi crop_rec cm_a1_off); FX278: se znamenkem */
            pl_xr_ms = now - pl_xm_restore;   /* FX292 znacka: pozadavek navratu → start ulohy */
            pl_xm_restore = 0; pl_xm_want = 0; pl_xm_169 = 0; pl_xm_state = 1;
            if ((uint32_t)task_create("pl_xmode", 0x1a, 0x1000, pl_xm_task, 0) < 0x10000u) { pl_xm_state = 0; pl_xm_restore = (now + 1000u) | 1u; pl_tfail++; } }   /* RV1 (B2): navrat zkusit znovu za ~1 s */
    }
    if (pl_xm_state == 2 && !pl_req) pl_xm_state = 0;
    if (pl_xm_dark && pl_xm_restore && (int32_t)(now - (uint32_t)pl_xm_restore) > 6000) {   /* FX293: se znamenkem — restore = now|1 = now+1 ⇒ bez znamenka −1 = 0xFFFFFFFF ⇒ pojistka v 1. tiku (FX292 [M] t=64547 91 ms po KONEC, old-20261020-190632 +102 ms) ⇒ displej + RAW ZAP pred navratem */ pl_xm_dark = 0; if (xs_on) xs_stop(1); pl_wlog("PX5 navrat nezacal 6 s ⇒ kryt pryc");
        if (pl_raw_after) { pl_raw_after = 0; pl_raw(1); } }   /* PX5: pojistka — nikdy nenechat zhasnuto */
    {   static uint32_t idle_t = 0; const int idle = xs_on && !pl_on && !pl_req && !pl_xm_active && !pl_xm_restore && pl_xm_state == 0;   /* PX2 pojistka = PC1 odkryti navratu */
        if (!idle) idle_t = 0; else if (!idle_t) idle_t = now | 1u;
        const uint32_t settle = (lv && lv_dispsize == 1 && !fire_on()) ? 300u : 0u;   /* PC1 (user FX565: „3x3 … dole na chvili bily pruh“): 3x3 aspon 300 ms pod krytem */
        const int ready = idle && (int32_t)(now - idle_t) >= (int32_t)settle && img_ready(), cap = idle && (int32_t)(now - idle_t) > (lv_dispsize == 5 ? 3500 : (&kryt_og && kryt_og()) ? 9000 : 4000);   /* PC2: obraz pripraven / pojistka 4 s
                                     * (1x1 3,5 s: a1 po navratu nabiha 1,65–2,68 s po konci navratu [M FX569]; bez nahledu Full a1 nenabehne ⇒ cerna lvfix a1c / 800 ms) */
        if (xs_on && !pl_on && (ready || cap || (int32_t)(now - xs_t0) > 20000)) {
            char t[160]; snprintf(t, sizeof(t), "PC2 odkryti navratu: %s | od konce navratu %d ms, rezim pripraven po %d ms, snimku %d | ds %d | OG %d",
                                  ready ? "obraz pripraven" : cap ? "POJISTKA (4 s, OG 9 s)" : "pojistka 20 s", idle_t ? (int)(now - idle_t) : -1,
                                  (img_ok_t && idle_t) ? (int)(img_ok_t - idle_t) : -1, (int)img_n, (int)lv_dispsize, &kryt_og ? kryt_og() : -1); pl_wlog(t);   /* FX682: + stav nahledu z RAM */
            idle_t = 0; xs_stop(1); } }   /* PX2: pojistky; FX278: se znamenkem (xs_start z jine ulohy) */
    if (pl_ext() && !pl_hd_ok()) {   /* HDMI H1 (R10 A2): na externim vystupu nespoustet, bezici sezeni ukoncit; PH1: HDMI 1080 s pakou pl_hdmi smi */
        if (pl_on && !pl_quit) pl_quit = 1;
        if (pl_req && !pl_on) { pl_req = 0; snprintf(pl_stat, sizeof(pl_stat), "cancelled: HDMI (player is LCD only)"); }
    }
    if (pl_on && pl_hd_ses >= 0 && pl_hd_ses != (pl_ext() ? 1 : 0) && !pl_quit) { pl_quit = 1; SP("PH1 VYSTUP SE ZMENIL za sezeni (HDMI %d ⇒ %d, ext %x hdmi_code %d) ⇒ konec\n", pl_hd_ses, pl_ext() ? 1 : 0, (unsigned)(pl_ext() ? lvfix_ext : 0u), hdmi_code); }   /* PH1: souradnice OSD i plátno patri vystupu */
    {   static uint32_t idle_n = 0;   /* PH3: vyjimka RAW nikdy nesmi zustat (REC/LV by byl blokovany): RAW zase ON ⇒ hned, klid prehravace 3 s ⇒ pryc */
        if (PH_HOLD) {
            const int idle = !pl_on && !xs_on && !pl_req && !pl_xm_active && !pl_xm_restore && pl_xm_state == 0 && !pl_raw_after && !pl_raw_carry;
            if (menu_get_value_from_script("Movie", "RAW video") > 0) { ph_hold(0); idle_n = 0; }
            else if (idle && ++idle_n >= 30u) { ph_hold(0); idle_n = 0; ph_hold_clr++; pl_wlog("PH3 vyjimka RAW zrusena pojistkou (klid 3 s, RAW VYP)"); }
            else if (!idle) idle_n = 0;
        } else idle_n = 0; }
    if (!pl_req || pl_on) { ok_since = 0; req_t = 0; if (!pl_req) { pl_req_key = 0; pl_xm_checked = 0; } return; }
    if (pl_xm_state == 1) { ok_since = 0; return; }   /* PX1: prave se prepina (prekryv crop_rec) */
    if (!pl_xm_checked && pl_xm_state == 0 && &crop_mood_play && lv && !LV_PAUSED && !RECORDING && !gui_menu_shown() && (lv_dispsize == 1 || (pl_p5_ok() && lv_dispsize == 5)) && is_movie_mode()) {   /* P5: + z 1x1 */
        pl_xm_checked = 1;   /* PX1: typ vybraneho klipu (galerie = 1x3) vs bezici rezim */
        pl_g13_req = -1;     /* PLAY54: kontrola klice na startu sezeni jen po prepnuti z TOHOTO rozhodnuti */
        if (pl_req_key || !ser_nmlv) { pl_rescan(); if (pl_req_key) pl_menu_sel = 0; }
        if (!ser_nmlv && !pl_xm_active) { ok_since = 0; pe1_cancel(now); return; }   /* PE1: pred PX1 (zadne prepnuti rezimu kvuli prazdne karte, i galerie z menu) */
        int want = 0, wgeo = 0, wt = 0, c169x = 0, to169 = 0;   /* P5: wt = cil (kod crop_mood_play); C169: c169x = z orezu do nativu 3:2 (galerie / klip 3:2),
                                                                 * to169 = klip 3x3 16:9 ⇒ 3x3 s orezem (pas mimo klip cerny, ne stara VRAM — ZP1 FX474 [M]) */
        uint32_t r6 = (uint32_t)shamem_read(0xC0F06804u);
        if (pl_gal_start && gal_full && !gal_big) { const int g169 = pl_hd169();   /* C169-H: na HDMI galerie v pasu 16:9 pres celou obrazovku */
            c169x = lv_mode_of(r6) == LVM_NAT && pl_c169() && !g169; to169 = g169 && !(lv_mode_of(r6) == LVM_NAT && pl_c169());
            want = (lv_mode_of(r6) == LVM_NAT && !c169x && !to169) ? LVM_NONE : LVM_NAT; wt = want == LVM_NAT ? 2 : 0; }   /* FX288: galerie vzdy ve 3x3 (cela vyska LCD) */
        else if (pl_gal_start) { int cur = lv_mode_of(r6); c169x = cur == LVM_NAT && pl_c169(); want = c169x ? LVM_NAT : (cur == LVM_13 && (pl_geo_now() != 0 || pl_p25x())) ? LVM_13 : cur ? LVM_NONE : LVM_13; wt = want == LVM_13 ? 1 : want == LVM_NAT ? 2 : 0; }   /* 25x: z 1x3 25p ⇒ 1x3 24p */   /* GL4: galerie v bezicim rezimu (1x3 / 3x3), jinak 1x3; PX8: z 1x3 16:9 ⇒ 1x3 2.46; P5: z 1x1 ⇒ 1x3 */
        else if (pl_menu_sel < ser_nmlv) {
            uint8_t *raw = malloc(8192u + 64u);
            if (raw) { sync_caches(); uint8_t *ob = pl_hbuf; pl_hbuf = (uint8_t *)((((uint32_t)raw + 63u) & ~63u) | 0x40000000u);
                       if (pl_head(&ser_mlv[pl_menu_sel])) { want = pl_kind_of(&ser_mlv[pl_menu_sel]); if (want == LVM_13) wgeo = pl_geo_of(&ser_mlv[pl_menu_sel]); wt = pl_p5_ok() ? pl_tgt_of(&ser_mlv[pl_menu_sel]) : 0;
                                                             c169x = want == LVM_NAT && lv_mode_of(r6) == LVM_NAT && pl_c169() && !pl_c169_fit(&ser_mlv[pl_menu_sel]);
                                                             to169 = want == LVM_NAT && !pl_c169() && pl_c169_can() && pl_c169_fit(&ser_mlv[pl_menu_sel]); }
                       if (want == LVM_NONE && &crop_mood_og && crop_mood_og(0) && lv_mode_of(r6) == LVM_NONE) { want = LVM_NAT; if (pl_p5_ok()) wt = 2; }   /* OG3: klip mimo prehravac (5.8K / 5.7K 1.53) z LV 5.8K / 5.7K ⇒ 3x3 (overena cesta PX1) a hlaska u klipu, ne 60 s „Waiting“ */
                       pl_hbuf = ob; free(raw); }
        }
        int need = want != LVM_NONE && (lv_mode_of(r6) != want || (want == LVM_13 && (pl_geo_now() != wgeo || pl_p25x())));   /* GL5; PX8: i trida geometrie; 25x: z 1x3 25p vzdy */
        int wm = want == LVM_13 ? pl_tgt13(wgeo) : want;   /* crop_mood_play: 1 1x3 2.46, 3 1x3 16:9, 2 3x3; PLAY54: 1 | g << 16 = 1x3 2.39 / 2.35 */
        if (pl_p5_ok()) { const int nt = pl_tgt_now(r6); need = wt && wt != nt && !pl_p5_again(wt); wm = wt;   /* P5: cil vs bezici rezim (i 1x1 preset / z 1x1) */
            char t[96]; snprintf(t, sizeof(t), "P5 klip %d cil %x (ted %x) ds %d ⇒ %s", pl_menu_sel, (unsigned)wt, (unsigned)nt, (int)lv_dispsize, need && pl_xm_can(wm) ? "PREPNOUT" : "ne"); pl_wlog(t); }
        if (c169x || to169) { need = 1; wm = 2; }   /* C169: galerie / klip 3:2 z orezu ⇒ nativ 3:2; klip 16:9 bez orezu ⇒ 3x3 s orezem (2 | 0x2000) */
        { char t[96]; snprintf(t, sizeof(t), "PX1 klip %d typ %d geo %d (LV %d), 6804 %x tgt13 %d c169 %d/%d ⇒ %s", pl_menu_sel, want, wgeo, pl_geo_now(), (unsigned)r6, fire_tgt13(), c169x, to169, need && pl_xm_can(wm) ? "PREPNOUT" : "ne"); pl_wlog(t); }
        if (need && pl_xm_can(wm)) {
            pl_xm_169 = to169; pw_cov = 0;   /* KRYT2 P3: prepnuti rezimu ma vlastni Loading a 12 s (PLAY ho nerusi) */
            if (!pl_xm_active) pl_xm_orig = lv_mode_of(r6);
            { char s[24]; snprintf(s, sizeof(s), "%s", xs_on && xs_sub[0] ? xs_sub : "Opening player"); xs_start(s); }   /* PX2; LD3 (user 10.11.): obecne — vstup „Opening player“, restart sezeni nechava „Loading“ */
            pl_req_key = 0;   /* vyber uz je v pl_menu_sel; po prepnuti 1,5 s ustaleni */
            pl_xm_want = wm; pl_xm_state = 1; ok_since = 0;
            pl_g13_req = (wm & 0xFFFF) == 1 ? (wm >> 16) & 0xFF : (wm & 0xFFFF) == 3 ? 3 : -1;   /* PLAY54: klic, ktery ma crop_rec po prepnuti hlasit (kontrola na startu sezeni) */
            if ((uint32_t)task_create("pl_xmode", 0x1a, 0x1000, pl_xm_task, 0) < 0x10000u) {   /* RV1 (B2): uloha nevznikla ⇒ nezustat v „Opening player“ */
                pl_xm_state = 0; pl_req = 0; pl_tfail++; xs_stop(1); PL_MSG("cannot start player tasks - restart camera"); }
            return; }
    }
    if (!req_t) { req_t = now ? now : 1u; pl_wlog("PREHRAT pozadavek");   /* PL5: now|1 bylo now+1 ⇒ now - req_t = -1 ⇒ okamzite „ZRUSENO 60 s“ */
        pl_mw_on = (!pl_req_key && pl_xm_state == 0) ? 1u : 0u; pl_mw_r6 = (uint32_t)shamem_read(0xC0F06804u); pl_mw_n = 0; pl_mw_last = 0; pl_mw_pz = 0; }   /* FX297 */
    if (pl_mw_on) { if (pl_xm_state != 0 || pl_req_key) pl_mw_on = 0;
        else { const uint32_t r6 = (uint32_t)shamem_read(0xC0F06804u); if (r6 != pl_mw_r6) { pl_mw_r6 = r6; pl_mw_n++; pl_mw_last = now - req_t; } if (!lv || LV_PAUSED) pl_mw_pz++; } }
    {   static char lastw[64] = ""; if (!pl_ready() && !gui_menu_shown() && strcmp(lastw, pl_why)) { snprintf(lastw, sizeof(lastw), "%s", pl_why); pl_wlog(pl_why); } }
    if (pl_xm_state == 2 && (int32_t)(now - pl_xm_t) > 12000 && !pl_ready()) { pl_req = 0; pl_xm_state = 0; snprintf(pl_stat, sizeof(pl_stat), "cancelled: %s", pl_why); pl_wlog("PX1 po prepnuti nepripraveno 12 s ⇒ ZRUSENO");   /* FX278: se znamenkem — pl_xm_t pise pl_xm_task po „now“ tohoto tiku (FX277 [M] zruseno po 46 ms) */
        if (pl_raw_carry) { pl_raw_carry = 0; pl_p5_rawfix++; if (pl_xm_active) pl_raw_after = 1; else pl_raw(1); }   /* FX278: nikdy nenechat RAW video VYP */
        if (pl_xm_active) pl_xm_restore = now | 1u; else xs_stop(1); return; }
    if (now - req_t > 60000u) { pl_req = 0; if (pl_xm_active) pl_xm_restore = now | 1u; snprintf(pl_stat, sizeof(pl_stat), "cancelled: %s", pl_why); pl_wlog("ZRUSENO 60 s"); return; }
    if (!pl_ready()) { ok_since = 0; if (!gui_menu_shown()) snprintf(pl_stat, sizeof(pl_stat), "waiting: %s", pl_why);
        if (lv && !gui_menu_shown() && (!xs_on || pw_cov)) {   /* KRYT2 P3: cekani pod krytem (pod Loading prepnuti PX1 beze zmeny — ma vlastni 12 s) */
            char w[40]; int k = 0; while (pl_why[k] && k < 38 && !(pl_why[k] == ' ' && pl_why[k + 1] == '[')) { w[k] = pl_why[k]; k++; } w[k] = 0;   /* bez ladici casti „[6804 …]“ */
            char sub[64]; snprintf(sub, sizeof(sub), "Please wait");   /* LD3: duvod w jen do logu; LD4: s teckami (PLAY dal rusi) */
            if (!xs_on) { xs_start(sub); pw_cov = 1; pw_n++; { char t[96]; snprintf(t, sizeof(t), "KRYT2 P3 Waiting pod krytem (%d x): %s", (int)pw_n, w); pl_wlog(t); } }
            else if (strcmp(xs_sub, sub)) snprintf(xs_sub, sizeof(xs_sub), "%s", sub);
            if ((int32_t)(now - req_t) > 12000) { pl_req = 0; pw_cancel++; snprintf(pl_stat, sizeof(pl_stat), "cancelled: %s", pl_why); snprintf(pw_txt, sizeof(pw_txt), "%s", w); pw_msg = 1;
                                                   pl_wlog("KRYT2 P3 Waiting 12 s ⇒ ZRUSENO (duvod v LV po odkryti)"); } }
        return; }
    if (pw_cov) { pw_cov = 0; xs_sub[0] = 0; }   /* KRYT2 P3: pripraveno pod krytem ⇒ sezeni pokracuje pod tymz Loading (OV1), bez duvodu */
    const int go = pl_xm_state == 2 && pl_xm_r >= 0;   /* FX291 bod 7: PX6 uz overil cil (zdravy FIRE / 6804 3× stejny) ⇒ bez 250 ms */
    if (!ok_since) { ok_since = now | 1u; if (!go) return; }
    if (!go && now - ok_since < ((pl_req_key || pl_xm_state == 2) ? 250u : 1500u)) return;   /* PX2: po nasem prepnuti (synchronni zoom bounce) neni co ustalovat */   /* PL15: z tlacitka PLAY (bez menu) neni reinit LV ⇒ kratke cekani */   /* PL9: PL7/8 300 ms ⇒ start uprostred reinitu LV po zavreni menu (6804 kratce ne-1x3 ~0,6–1,7 s) ⇒ RAW nesel vypnout, dekod timeout 9 */
    if (!ser_nmlv) pl_rescan();   /* PE1: jeste nic nezacalo (RAW bezi, pamet ani rezim beze zmeny) */
    if (!ser_nmlv && !pl_xm_active) {   /* PE1: prazdna karta ⇒ sezeni nezacit (pri prepnutem rezimu prehravacem radeji normalni cesta + hlaska v sezeni) */
        ok_since = 0; pe1_cancel(now); return;   /* pojistka, kdyz blok PX1 nebezel (jiny stav LV) */
    }
    int pl_req_key_was = pl_req_key; if (pl_req_key) pl_menu_sel = 0;
    pl_gal_selm = 0; pl_del_all = 0; pl_mk_clear();   /* PL73 */
    {   const int x5 = pl_x5_live();   /* PLAY1: 1x1 nahled Full ⇒ lg_x5; a1 rezervovat PRED pl_on (jinak ho ps.on zastavi, duvod 32) */
        if (x5 && !lf->x5_attach(2)) { ok_since = 0; return; }   /* a1 prave nebezi ⇒ dalsi tik */
        pl_set_lg(x5 ? &lg_x5 : fire_on() ? &lg_13 : &lg_nat); }   /* GL5 deskriptor rezimu; GL4: galerie i v nativu */   /* PL87: rezim sezeni (pl_ready prosel: 1x3 FIRE nebo nativ 1080p); galerie jen 1x3 */
    if (pl_mw_on) { char t[128]; snprintf(t, sizeof(t), "FX297 menu 1500: od pozad. %d ms, ready +%d, 6804 zmen %d (posl. +%d), LV pauza %d tiku",
                                    (int)(now - req_t), (int)(ok_since - req_t), (int)pl_mw_n, (int)pl_mw_last, (int)pl_mw_pz); pl_wlog(t); pl_mw_on = 0; }
    pl_xm_state = 0; pl_req = 0; pl_req_key = 0; pl_quit = 0; pl_slow = 0;
    pl_hd_ses = pl_ext() ? 1 : 0;   /* PH1: vystup sezeni */
    pl_w169s = (PH_HD() && lg == &lg_nat && &lvfix_c169h) ? (int)lvfix_c169h : 0;   /* C169-H: rozlozeni galerie / OSD 16:9 po celou dobu sezeni */
    if (!xs_on && !pl_xs_style) { xs_start("Opening player"); ov1_n++; }   /* OV1 (user 09.11.: „text Loading ukazoval primo obraz … overlaye musi zakryt rekonfiguraci“; P07 [M] = PLAY primo z LV
                                                               * bez prepnuti rezimu): i takove sezeni pod chranenym Loading jako po prepnuti (patche clrscr / NotifyBox / bmp_off / enable,
                                                               * hlidac, predani pri „pred proudem“, drzeni do odkryti). Driv pl_draw jen bmp_fill 1× za 500 ms bez patchu ⇒ smazani BMP
                                                               * behem RAW VYP / GUI 86 ukazalo zive LV pod textem. */
    pl_on = 1; pl_wlog(lg->kind == LVM_X5 ? "START 1x1 (a1)" : pl_nat ? "START nativ 1080p" : pl_gal_start ? "START galerie" : "START");
    if (!ser_nmlv || pl_gal_start || pl_req_key_was) pl_rescan();
    if ((uint32_t)task_create("lvplay", 0x1e, 0x4000, pl_task, 0) < 0x10000u) {   /* LP2: priorita dekoderu (driv pl_dec 0x1e, rizeni 0x1f) */
        /* RV1 (revize B2): tabulka uloh plna ⇒ sezeni nezacalo; vratit stav jako zruseni pred startem (vyse: pl_xm_restore / xs_stop) */
        pl_on = 0; pl_tfail++;
        if (lg->kind == LVM_X5) lf->x5_attach(0);   /* uvolnit rezervaci a1 (x5_attach(2) vyse) */
        if (pl_xm_active) pl_xm_restore = now | 1u; else xs_stop(1);
        PL_MSG("cannot start player tasks - restart camera");
    }
}
/* ── OSD v cernych pruzich (obraz LCD ~ radky 98..381) ── */
static void pl_tc(char *o, int n, uint32_t ms) { uint32_t s = ms / 1000u; snprintf(o, n, "%02d:%02d", (int)(s / 60u), (int)(s % 60u)); }
/* PL12 OSD (PU2–PU4 08.10.): pruhledne lisy pres obraz. Nahore vlevo info o klipu, vpravo klip n/N. Dole cas | ikona stavu | delka, osa.
 * INFO: zakladni → + napoveda (blok uprostred, s vyvojovymi udaji) → skryte (pri stisku klavesy / pauze se na chvili ukaze). */
static void pl_dec_bars_img(void);
static void pl_dec_bars(void) { ph_img = 1; pl_dec_bars_img(); ph_img = 0; }   /* PH3: pruhy kolem obrazu ⇒ ukotveni k obrazu */
static void pl_dec_bars_img(void)   /* DC2: mimo obraz cte RD pamet okolo snimku ⇒ cerne pruhy BMP (jen prehravani, ne galerie) */
{
    if (pl_dec_set <= 1 || pl_mode != 0 || pl_dec_y0 < 0) return;
    if (pl_dec_y0 > 0) bmp_fill(COLOR_BLACK, 0, 0, 720, pl_dec_y0);
    if (pl_dec_y1 < 480) bmp_fill(COLOR_BLACK, 0, pl_dec_y1, 720, 480 - pl_dec_y1);
}
static void pl_bars_clear(void)
{
    int a = (pl_dec_y0 > 96) ? pl_dec_y0 : 96, b = (pl_dec_y0 >= 0 && pl_dec_y1 < 384) ? pl_dec_y1 : 384;   /* DC2: i pripadne pruhy decimace */
    bmp_fill(COLOR_EMPTY, 0, 0, 720, a); bmp_fill(COLOR_EMPTY, 0, b, 720, 480 - b);
    pl_dec_bars();
}
/* PL73: znacky vyberu v BMP (paleta ⇒ barva nezavisla na Bayer fazi platna). Mapovani platno ⇒ BMP: sirka 1920 ⇒ 720,
 * viditelne radky bufferu ~21..2290 (PL24) ⇒ BMP 96..384 (obraz 1x3 2.46 mezi pruhy). Bunka: gal_cell (y0 = obraz, buffer = 61 + y0). */
static uint32_t pl_badge_key = 0xFFFFFFFFu; static int pl_badge_on = 0;
/* GL8 (user: „u nahledu nahore nad binningem ratio“): pomer obrazu po desqueeze (sirka·sx / vyska) */
static void gal_ratio(char *o, int n, ser_mlv_t *m, int sx)
{
    uint32_t a = m->yr ? (m->xr * (uint32_t)sx * 100u + m->yr / 2u) / m->yr : 0;   /* FX279: zaokrouhlit (user „casto 2.38“: 3264/1366 = 2,3895 ⇒ oriznuti 2.38) */
    if (a >= 175u && a <= 180u) snprintf(o, n, "16:9"); else if (a >= 148u && a <= 152u) snprintf(o, n, "3:2"); else if (a >= 132u && a <= 134u) snprintf(o, n, "4:3");
    else snprintf(o, n, "%d.%02d", (int)(a / 100u), (int)(a % 100u));
}
/* FX282 (user 20.10.: „v galerii u ratio nahore napis pred to kolik K je klip“): 1x1 = jmeno presetu Crop mood („3.3K 2.39“, „2.8K 16:9“, „2K 16:9“),
 * 1x3 = jmeno presetu Crop mood podle rozmeru (25c: crop_mood_13_name — 4.1K 16:9 orezanim davalo „4.0K“), jinak sirka po desqueeze v K s 1 desetinou orezanim, 3x3 1920 = „1080p“. */
extern const char * __attribute__((weak)) crop_mood_13_name(int w, int h);
extern const char * __attribute__((weak)) crop_mood_og_name(int w, int h);   /* GA1: crop_rec cm_ogt (5.8K 3:2 / 5.7K 1.53) */
/* 2K32: 1x1 preset klipu pro galerii. 1x1 2K 3:2 a 3x3 „1080p 3:2“ maji oba 1920×1280 ⇒ rozhoduje sirka RAW (RAWI: 1x1 x5 ≥ 3000, 3x3 2080);
 * neznama (stary .THM) a 1920×1280 ⇒ 3x3 (ty klipy vznikaji odjakziva). Prehravani (pl_p11_of) bere RAW sirku z hlavicky vzdy. */
extern int __attribute__((weak)) crop_mood_p11_gal(int w, int h, int rw);   /* FX648: jako p11_find + X0 (4K / UHD / 3K Full) — jen jmeno v galerii */
static int gal_p11(ser_mlv_t *m)
{
    if (!pl_p5_ok()) return -1;
    if (m->inf_rw ? m->inf_rw < 3000u : (m->xr == 1920u && m->yr == 1280u)) return -1;
    return &crop_mood_p11_gal ? crop_mood_p11_gal((int)m->xr, (int)m->yr, (int)m->inf_rw) : crop_mood_p11_find((int)m->xr, (int)m->yr, (int)m->inf_rw);   /* FX648 [M user]: X0 klipy byly „3x3“ */
}   /* 25c: jmeno 1x3 presetu z crop_rec (5.7K / 4.1K, 25p 5.5K / 4.0K) */
static void gal_klabel(char *o, int n, ser_mlv_t *m, int sx)
{
    char ar[12]; gal_ratio(ar, sizeof(ar), m, sx);
    const int i11 = sx == 1 ? gal_p11(m) : -1;
    const char *n13 = (sx == 3 && &crop_mood_13_name) ? crop_mood_13_name((int)m->xr, (int)m->yr) : 0;
    const char *nog = &crop_mood_og_name ? crop_mood_og_name((int)m->xr, (int)m->yr) : 0;   /* GA1 (user FX683: u 5.8K popisek „5.7K“ = orez sirky 5784 ve fallbacku) */
    const uint32_t w = m->xr * (uint32_t)sx;
    if (nog) snprintf(o, n, "%s", nog);
    else if (i11 >= 0) snprintf(o, n, "%s", crop_mood_p11_name(i11));
    else if (n13) snprintf(o, n, "%s", n13);
    else if (sx == 1 && w == 1920u) snprintf(o, n, "1080p %s", ar);
    else snprintf(o, n, "%d.%dK %s", (int)(w / 1000u), (int)(w / 100u % 10u), ar);
    if (m->inf_bpp >= 8u && m->inf_bpp <= 16u) { const int l = strlen(o); if (l < n - 5) snprintf(o + l, n - l, " %db", (int)m->inf_bpp); }   /* BD1 (user 10.11.): bity za pomer */
}
static void pl_gal_badges_img(void);
static void pl_gal_badges(void) { ph_img = 1; pl_gal_badges_img(); ph_img = 0; }   /* PH3: popisky lezi na dlazdicich (obraz nativu 3x3) */
static void pl_gal_badges_img(void)   /* GL1: popisky dlazdic (rezim uprostred, rozliseni dole; 4×3 jen rezim), sede pole bez nahledu, znacky vyberu (PL73) */
{
    int n = ser_nmlv, per = gal_per(), page = n ? pl_gal_sel / per : 0;
    if (pl_del_dlg) { pl_badge_key = 0xFFFFFFFFu; return; }   /* dialog prekryva stred; po zavreni prekreslit */
    uint32_t key = pl_gal_mver * 2654435761u ^ (uint32_t)page << 1 ^ (uint32_t)pl_gal_grid << 9 ^ (uint32_t)pl_gal_selm << 10 ^ (uint32_t)n << 11 ^ gal_cver * 40503u;
    if (key == pl_badge_key) return;
    pl_badge_key = key;
    if (pl_badge_on) { gal_badge_clr(); pl_badge_on = 0; }
    int cw, ch;
    for (int c = 0; c < per; c++) {
        int i = page * per + c; if (i >= n) break;
        int bx, by, cw_, ch_; gal_cell_bm(c, &bx, &by, &cw_, &ch_); cw = cw_; ch = ch_;   /* FX288: vyska bunky z rozlozeni */
        ser_mlv_t *m = &ser_mlv[i]; int st = gal_cst[c];
        if (st == 2) bmp_fill(COLOR_GRAY(35), bx, by, cw, ch);   /* user: nevalidni nahled sede (RAW pole by po WB bylo ruzove) */
        if (m->xr && m->yr) {
            int sx = gal_sx(m->xr, m->yr); char md[8], rs[24];
            snprintf(md, sizeof(md), "%s", sx == 3 ? "1x3" : (gal_p11(m) >= 0 || m->xr > 4096u) ? "1x1" : "3x3");   /* FX278: 1x1 klip (rozmery presetu Crop mood) — drive „3x3“; FX669: 5.8K = 1x1 */
            snprintf(rs, sizeof(rs), "%dx%d", (int)m->xr * sx, (int)m->yr);
            int fm = pl_gal_grid ? FONT_MED : FONT_LARGE;
            int tw = bmp_string_width(FONT(fm, COLOR_WHITE, COLOR_BLACK), md), th = fontspec_height(fm);
            bmp_printf(SHADOW_FONT(FONT(fm, COLOR_WHITE, COLOR_BLACK)), bx + (cw - tw) / 2, by + (ch - th) / 2, "%s", md);
            {   char ar[28]; gal_klabel(ar, sizeof(ar), m, sx);   /* GL8; GL10 (user): pomer k HORNI strane (zrcadlove k rozliseni dole), stejne pismo; FX282: + K */
                int aw = bmp_string_width(FONT(FONT_SMALL, COLOR_WHITE, COLOR_BLACK), ar);
                bmp_printf(SHADOW_FONT(FONT(FONT_SMALL, COLOR_WHITE, COLOR_BLACK)), bx + (cw - aw) / 2, by + (pl_gal_grid ? 3 : 6), "%s", ar); }
            {   int rw = bmp_string_width(FONT(FONT_SMALL, COLOR_WHITE, COLOR_BLACK), rs);   /* GL2: i ve 4×3 (user) */
                bmp_printf(SHADOW_FONT(FONT(FONT_SMALL, COLOR_WHITE, COLOR_BLACK)), bx + (cw - rw) / 2, by + ch - fontspec_height(FONT_SMALL) - (pl_gal_grid ? 3 : 6), "%s", rs); }
        } else if (st == 2) {
            const char *t = "no preview"; int tw = bmp_string_width(FONT(FONT_SMALL, COLOR_WHITE, COLOR_GRAY(35)), t);
            bmp_printf(FONT(FONT_SMALL, COLOR_GRAY(80), COLOR_GRAY(35)), bx + (cw - tw) / 2, by + (ch - fontspec_height(FONT_SMALL)) / 2, "%s", t);
        }
        if (pl_gal_selm) {
            int mk = m->mk;
            if (pl_gal_grid) {   /* GL10 (user): ve 4×3 (3 radky) mensi ctverecek 18×18, fajfka tloustka 2 */
                int qx = bx + 5, qy = by + 4;
                bmp_fill(mk ? COLOR_YELLOW : COLOR_BLACK, qx, qy, 18, 18);   /* user 27.10.: oznaceny = zluty, cerna fajfka */
                bmp_draw_rect(COLOR_WHITE, qx, qy, 18, 18); bmp_draw_rect(COLOR_WHITE, qx + 1, qy + 1, 16, 16);
                if (mk) { for (int k = 0; k < 4; k++) bmp_fill(COLOR_BLACK, qx + 4 + k, qy + 9 + k, 2, 2);
                          for (int k = 0; k < 8; k++) bmp_fill(COLOR_BLACK, qx + 7 + k, qy + 12 - k, 2, 2); }
            } else {
                int qx = bx + 8, qy = by + 6;
                bmp_fill(mk ? COLOR_YELLOW : COLOR_BLACK, qx, qy, 26, 26);
                bmp_draw_rect(COLOR_WHITE, qx, qy, 26, 26); bmp_draw_rect(COLOR_WHITE, qx + 1, qy + 1, 24, 24);
                if (mk) {   /* fajfka: kratke rameno (6,13)→(10,17), dlouhe (10,17)→(19,8), tloustka 3 */
                    for (int k = 0; k <= 4; k++) bmp_fill(COLOR_BLACK, qx + 6 + k, qy + 12 + k, 3, 3);
                    for (int k = 0; k <= 9; k++) bmp_fill(COLOR_BLACK, qx + 10 + k, qy + 16 - k, 3, 3);
                }
            }
        }
    }
    pl_badge_on = 1;
}
static void pl_dec_tick(void)   /* DC2: decimace jen pri prehravani 1x3 klipu v nativu (galerie = plna platna) */
{
    if (!pl_on) { pl_dec_set = 0; return; }
    int want = (pl_dec_clip && pl_nat && pl_mode == 0 && pl_streaming) ? 3 : 1;
    if (want == pl_dec_set) return;
    if (want > 1 && pl_dec_y0 < 0) {   /* BMP radky, kde je obraz: gn_row(y) = radek IN-A */
        int y0 = -1, y1 = 480;
        for (int y = 0; y < 480; y++) { int r = gn_row(y); if (r >= pl_dec_top && r < pl_dec_top + (int)pl_dec_n) { if (y0 < 0) y0 = y; y1 = y + 1; } }
        pl_dec_y0 = y0 < 0 ? 0 : y0; pl_dec_y1 = y1;
        SP("DC2 BMP obraz y %d..%d (gn_src %d)\n", pl_dec_y0, pl_dec_y1, (int)gn_src);
    }
    lf->hw_rd((uint32_t)want, want > 1 ? pl_dec_row0 : 0); pl_dec_set = want;
    if (want > 1 && pl_revealed) pl_dec_bars();
}
/* PU2 (08.10., user): lisy prehravace PRUHLEDNE pres obraz, nahore 32 / dole 48 px; kryti = test PU1 „A“ = COLOR_TRANSPARENT_BLACK
 * (paleta 0x00000000). PU4: test kryti (menu „Bar opacity test“, sloty palety 27–32) odstranen — vybrano. */
#define PU_TOP_H 32   /* PU2: horni lista */
#define PU_BOT_H 48   /* PU2: spodni lista */
#define TB COLOR_TRANSPARENT_BLACK   /* PU2: pozadi lisu a textu prehravace */
/* PU4 (08.10., user: „napovedu do stejne pruhledneho bloku na stredu“): blok napovedy uprostred obrazovky, OSD „+ help“ */
#define PU_HLP_X 144
#define PU_HLP_W 432
#define PU_HLP_Y 130
#define PU_HLP_H 220
static int pu_help_on = 0, pu_gal_bars = 0;   /* GL9: lisy galerie nakresleny */
static int pu_hlp_h = PU_HLP_H;   /* FX293 (user 20.10.: „u infa v galerii at dole neni prazdne odsazeni“): vyska bloku = obsah; prehravac 220 (11 radku + vyvoj. udaje), galerie 16·radku + 20 */
static int pl_gal_help = 0;   /* FX285: legenda ovladani galerie (INFO) */
/* PU3 (08.10., user: „pozadi prvku je jen oramovani, ne jednotny podklad“): plochu po nakresleni neco smaze (zustane jen pozadi textu)
 * ⇒ kazdych 200 ms dobarvit JEN prazdne pixely (COLOR_EMPTY) na TB — texty se neprekresluji ⇒ zadne blikani. PU4: i blok napovedy. */
static void pu_fill_holes(int x0, int y0, int w, int h)
{
    uint8_t *bv = bmp_vram(); if (!bv) return;
    ph_rect(&x0, &y0, &w, &h, 1);   /* PH1: souradnice LCD ⇒ BMP (na LCD identita) */
    for (int y = y0; y < y0 + h; y++) { uint8_t *r = bv + y * BMPPITCH; for (int x = x0; x < x0 + w; x++) if (r[x] == COLOR_EMPTY) r[x] = TB; }
}
/* FX284 (user 20.10.: „odebrat ovladani ze spodu, presunout pod info a stylizovat stejne jako u klipu, prepinani malych/velkych nahledu na Q“):
 * galerie = jen horni lista 2 radky (info / ovladani), spodni lista pryc; ovladani jako napoveda prehravace (klavesa bile, akce tlumene, sipky kreslene). */
#define PU_GTOP_H 48
static char gal_bk2[128];   /* FX288: klic dolni listy galerie (3x3) */
static void gal_fps_str(char *o, int n, uint32_t f)   /* fps klipu: 25 / 23.98 (jen 2 mista, kdyz staci) / 39.982 */
{
    if (f % 1000u == 0) snprintf(o, n, "%d fps", (int)(f / 1000u)); else if (f % 10u == 0) snprintf(o, n, "%d.%02d fps", (int)(f / 1000u), (int)(f % 1000u / 10u));
    else snprintf(o, n, "%d.%03d fps", (int)(f / 1000u), (int)(f % 1000u));
}
static void gal_info_text(char *o, int n, const ser_mlv_t *m)   /* FX288 (user 20.10.): 1 radek — datum a cas, delka, fps, bity */
{
    o[0] = 0; if (!m || m->inf_ok != 1) return;
    char p[4][24]; int np = 0;
    if (m->inf_y >= 2000u) snprintf(p[np++], 24, "%d.%d.%d  %02d:%02d", (int)m->inf_d, (int)m->inf_mo, (int)m->inf_y, (int)m->inf_h, (int)m->inf_mi);
    if (m->inf_nfr && m->inf_fps1k) { const uint32_t sec = (uint32_t)((uint64_t)m->inf_nfr * 1000u / m->inf_fps1k); snprintf(p[np++], 24, "%d:%02d", (int)(sec / 60u), (int)(sec % 60u)); }
    if (m->inf_fps1k) gal_fps_str(p[np++], 24, m->inf_fps1k);
    if (m->inf_bpp) snprintf(p[np++], 24, "%d-bit", (int)m->inf_bpp);
    for (int i = 0; i < np; i++) { const int k = strlen(o); if (k >= n - 1) break; snprintf(o + k, n - k, "%s%s", i ? "     " : "", p[i]); }
}
static int __attribute__((unused)) pu_hk(int x, int y, const char *k, const char *a, int fg, int dim)   /* FX284: klavesa + akce; vraci x za segmentem (FX285 nepouzito) */
{
    if (k && k[0]) { bmp_printf(FONT(FONT_SMALL, fg, TB), x, y, "%s", k); x += bmp_string_width(FONT(FONT_SMALL, fg, TB), k) + 5; }
    bmp_printf(FONT(FONT_SMALL, dim, TB), x, y, "%s", a); return x + bmp_string_width(FONT(FONT_SMALL, dim, TB), a) + 11;
}
/* FX286 (user 20.10.: „mensi opacitu pri INFO, jak v prehravaci tak primo ve videu, cca 2× tolik, at je to vice citelne“): pozadi bloku napovedy / legendy
 * = vlastni index palety 27 (volne 27–37, PU1) s kryti o 2 stupne vyssim nez lisy (A = 0x00000000 ⇒ C = 0x02000000; 0x03000000 = plna cerna).
 * Paleta se nastavi pri vykresleni bloku a 1× za s (Canon ji muze prepsat). Paka pu_hb_val (.data): 0 = jako lisy (FX285). */
#define PU_HB 27
static volatile uint32_t __attribute__((used, section(".data"))) pu_hb_val = 0x01000000u;   /* FX289 (user: „info pozadi vic pruhledne“): FX287/288 0x02000000 */
static uint32_t pu_hb_get(void) { return pu_hb_val; }
static void pu_hb_pal(void) { const int i = PU_HB; const uint32_t v = pu_hb_val; LCD_Palette[i * 3 + 2] = v; EngDrvOut(LCD_Palette[i * 3], v); EngDrvOut(LCD_Palette[i * 3 + 0x300], v); }
static void pu_fill_holes_c(int x0, int y0, int w, int h, int col)
{
    uint8_t *bv = bmp_vram(); if (!bv) return;
    ph_rect(&x0, &y0, &w, &h, 1);   /* PH1 */
    for (int y = y0; y < y0 + h; y++) { uint8_t *r = bv + y * BMPPITCH; for (int x = x0; x < x0 + w; x++) if (r[x] == COLOR_EMPTY) r[x] = (uint8_t)col; }
}
static void pu_help_hide(void) { if (pu_help_on) { pu_help_on = 0; bmp_fill(COLOR_EMPTY, PU_HLP_X, PU_HLP_Y, PU_HLP_W, pu_hlp_h); } }
/* PU4 (user: misto „real time / all frames“ ikona play/pause, velka jako maly text): 12 px vysoka (= FONT_SMALL), 10 px siroka, stred cx.
 * k: 1 play (trojuhelnik), 2 pause (2 sloupky), 3 stop (ctverec, konec klipu), 0 nic. Kresli jen pixely ikony (bez mazani) ⇒ bez blikani. */
/* PU10: plne trojuhelnicky sipek (napoveda misto < > ^ v): d 0 vlevo, 1 vpravo (5×9), 2 nahoru, 3 dolu (9×5); x,y = levy horni roh radku textu (12 px) */
static void pu_arrow(int d, int x, int y, int col)
{
    if (d < 2) for (int r = 0; r < 9; r++) { int m = r < 5 ? r : 8 - r; bmp_fill(col, d ? x : x + 4 - m, y + 1 + r, m + 1, 1); }
    else for (int r = 0; r < 5; r++) { int m = d == 2 ? r : 4 - r; bmp_fill(col, x + 4 - m, y + 3 + r, 2 * m + 1, 1); }
}
static void pu_icon(int k, int cx, int y, int col)
{
    int x = cx - 5;
    if (k == 1) for (int r = 0; r < 10; r++) { int m = r < 5 ? r : 9 - r; bmp_fill(col, cx - 4, y + 1 + r, ((m + 1) * 8 + 2) / 5, 1); }   /* PU5: play mensi (user) — 8×10, svisle na stred */
    else if (k == 2) { bmp_fill(col, x, y, 4, 12); bmp_fill(col, x + 6, y, 4, 12); }
    else if (k == 3) bmp_fill(col, x, y + 1, 10, 10);
    else if (k == 4) {   /* AU2: ztlumeno — reproduktor + krizek, 13×10 */
        bmp_fill(col, x, y + 4, 3, 4); bmp_fill(col, x + 3, y + 3, 1, 6); bmp_fill(col, x + 4, y + 2, 1, 8); bmp_fill(col, x + 5, y + 1, 1, 10);
        for (int i = 0; i < 5; i++) { bmp_fill(col, x + 8 + i, y + 3 + i, 1, 1); bmp_fill(col, x + 12 - i, y + 3 + i, 1, 1); } }
    else if (k == 6 || k == 7) {   /* PU10: opakovani (smycka) 11×11 — horni rameno s plnou sipkou vpravo, dolni vlevo; 7 = preskrtnute (loop VYP) */
        bmp_fill(col, x + 1, y + 2, 7, 1); bmp_fill(col, x + 1, y + 2, 1, 5);      /* horni rameno + levy bok */
        bmp_fill(col, x + 7, y, 1, 5); bmp_fill(col, x + 8, y + 1, 1, 3); bmp_fill(col, x + 9, y + 2, 1, 1);      /* ▶ */
        bmp_fill(col, x + 4, y + 8, 7, 1); bmp_fill(col, x + 10, y + 4, 1, 5);     /* dolni rameno + pravy bok */
        bmp_fill(col, x + 4, y + 6, 1, 5); bmp_fill(col, x + 3, y + 7, 1, 3); bmp_fill(col, x + 2, y + 8, 1, 1);  /* ◀ */
        if (k == 7) for (int i = 0; i < 11; i++) bmp_fill(col, x + i, y + 10 - i, 1, 1); }      /* preskrtnuti */
    else if (k == 5) {   /* PU8: reproduktor hraje — telo + 2 vlny, 12×10 */
        bmp_fill(col, x, y + 4, 3, 4); bmp_fill(col, x + 3, y + 3, 1, 6); bmp_fill(col, x + 4, y + 2, 1, 8); bmp_fill(col, x + 5, y + 1, 1, 10);
        bmp_fill(col, x + 7, y + 3, 1, 1); bmp_fill(col, x + 8, y + 4, 1, 4); bmp_fill(col, x + 7, y + 8, 1, 1);
        bmp_fill(col, x + 9, y + 1, 1, 1); bmp_fill(col, x + 10, y + 2, 1, 1); bmp_fill(col, x + 11, y + 3, 1, 6); bmp_fill(col, x + 10, y + 9, 1, 1); bmp_fill(col, x + 9, y + 10, 1, 1); }
}
static void pl_draw(uint32_t now)
{
    pl_dec_tick();
    if (pl_clear) { pl_clear = 0; if (!gui_menu_shown() && !xs_on) { bmp_fill(A1COVER() ? COLOR_BLACK : COLOR_EMPTY, 0, 0, 720, 480); pu_help_on = 0; } return; }   /* FX296 */
    if (pw_msg && !xs_on && !pl_on && lv && !gui_menu_shown()) { pw_msg = 0; pe1_t = now | 1u; pe1_txt = pw_txt; }   /* KRYT2 P3: duvod zruseneho cekani az v zivem LV */
    if (pe1_t) {   /* PE1: hlaska prazdne karty v zivem LV 3 s, pak oblast smazat */
        const int busy = pl_on || xs_on || gui_menu_shown() || !lv;
        if (busy || now - pe1_t > 3000u) { if (!busy) bmp_fill(A1COVER() ? COLOR_BLACK : COLOR_EMPTY, 0, 36, 720, 44); pe1_t = 0; }
        else { const int f = FONT(FONT_LARGE, COLOR_YELLOW, COLOR_BLACK); bmp_printf(f, 360 - bmp_string_width(f, pe1_txt) / 2, 40, "%s", pe1_txt); return; }
    }
    if (!pl_on || gui_menu_shown() || !lv) return;
    {   static int qc = 0; if (pl_quit) { if (!qc) { qc = 1;
            if (!xs_on && pl_relaunch < 0) { xs_start("Loading live view"); if (pl_xm_active && crop_mood_play(0x800) > 0) pl_xm_dark = 1; }   /* PC1: kazdy odchod hned pod krytem — driv se zmenou rezimu
                                     * zhasnuti (PX5/CM40), bez zmeny pruhledna BMP ⇒ (do FX580 reset LV PB6) a nabeh 1x1 na oci; odkryje pojistka PX2 az nic nebezi */
            else if (!xs_on) bmp_fill(COLOR_EMPTY, 0, 0, 720, 480);
            pu_help_on = 0; } return; } qc = 0; }
    static uint32_t tl = 0; if (now - tl < 100u) return; tl = now;
    const int FG = COLOR_WHITE, BG = COLOR_BLACK, DIM = COLOR_GRAY(70);
    if (pl_on && (!pl_revealed || now - pl_t_start < 5000u)) cw_tick();   /* CW1: priprava, Loading a 1. s po odkryti (10×/s) */
    if (pl_streaming && !pl_revealed) {   /* PL33: odkryt az se obraz rozjede (2 nove snimky) nebo galerie / pauza / 3 s */
        if ((pl_mode == 1 ? (gal_ok_t && now - gal_ok_t >= 60u) : (ser_show_new >= 2u || pl_pause)) || now - pl_t_start > (pl_mode == 1 ? 6000u : 3000u)) {   /* PC1: galerie az dokreslena
                                     * (+ 60 ms = displej uz ukazuje platno), pojistka 6 s; driv hned pri vstupu (pl_mode 1 / pl_pause) ⇒ problikle LV */ xs_stop(0); xs_unpatch(); pl_xs_style = 0;   /* GL86 */ bmp_fill(COLOR_EMPTY, 0, 0, 720, 480); cov_stop();   /* PC1: az po smazani textu */ pu_help_on = 0; pl_revealed = 1; pl_dec_bars(); if (pl_mode == 1) gal_cver++;   /* PC1: popisky galerie znovu (odkryti smazalo BMP) */
            pl_wlog(pl_mode == 1 ? "ODKRYTO galerie" : ser_show_new >= 2u ? "ODKRYTO obraz" : "ODKRYTO pauza / 3 s"); }   /* PX2: predani; DC2 pruhy; OV1: faze do PLWAIT */
    }
    if (!pl_streaming || !pl_revealed) {   /* priprava: cerne pozadi (bez blikani LV) + Nacitam */
        if (xs_on || pl_xs_style) {   /* PX4: sezeni po prepnuti rezimu ⇒ dal tataz obrazovka „Loading“ (po predani bez ulohy, z rl_task) */
            const char *sb = pl_msg_t ? pl_msg : "";   /* LD3: faze (memory…, first frame…, RAW video…) jen do logu; na krytu obecny text, chyby ano */
            if (sb[0] && strcmp(xs_sub, sb)) snprintf(xs_sub, sizeof(xs_sub), "%s", sb);
            if (!xs_on) { static char ls[40] = ""; const int chg = strcmp(ls, xs_sub) != 0, rdw = cov_rdw, bad = xs_bad() || rdw; cov_rdw = 0;   /* F1: cela cerna jen pri poskozeni (driv slepe 1× za 500 ms) */
                          if (chg) { snprintf(ls, sizeof(ls), "%s", xs_sub); }
                          xs_draw(bad ? 1 : chg ? 2 : 0, now); if (bad) cw_dmg++; }
            return;
        }
        static uint32_t bf = 0; const int rf = now - bf > 500u; if (rf) { bf = now; bmp_fill(BG, 0, 0, 720, 480); }   /* PX4: bez prepnuti puvodni vzhled (user) */
        ld_spin(LD_SPIN_X, LD_SPIN_Y, COLOR_GRAY(60), COLOR_GRAY(40), now);   /* LD2: ikona nacitani dole uprostred (seda) */
        ld_text(FONT(FONT_MED, DIM, BG), 360, LD_TXT_Y, "Opening player", now, rf);   /* LD3: obecny text (faze jen do logu); LD4: animovane tecky */
        if (pl_msg_t) bmp_printf(FONT(FONT_MED, COLOR_YELLOW, BG), 20, 420, "%s", pl_pad(pl_msg, 44));
        return;
    }
    if (pl_del_cov) return;   /* DLC1: za mazani kresli jen kryt (pl_loading) — lista / galerie az po odkryti */
    {   /* PU11 (08.10., user: „popup pri odstraneni hezky cisty s polopruhlednym pozadim“): jednolity pruhledny panel (TB jako lisy),
         * nadpis + podtitul na stred, tlacitka No / Yes (vybrane plne: No bile, Yes cervene; druhe jen obrys). Pri otevreni / zmene
         * volby plne prekresleni, jinak co 300 ms doplnit diry pozadi a texty (bez mazani ⇒ neblika). */
        enum { DX = 180, DY = 168, DW = 360, DH = 136, BW = 104, BH = 30, BY = DY + 88, BX0 = 360 - 12 - BW, BX1 = 360 + 12 };
        static int was = 0, ly = -1; static uint32_t lr = 0;
        if (pl_del_dlg) {   /* FX290 (user 20.10.): pozadi jako INFO blok (PU_HB, pu_hb_val) */
            int full = !was || ly != pl_del_yes;
            if (full || now - lr >= 300u) {
                lr = now;
                if (!was) { pu_help_hide(); pu_hb_pal(); bmp_fill(PU_HB, DX, DY, DW, DH); } else { pu_hb_pal(); pu_fill_holes_c(DX, DY, DW, DH, PU_HB); }   /* napoveda by panel prekryvala */
                was = 1;
                int n = ser_nmlv, c = pl_mode == 1 ? pl_gal_sel : pl_cur_clip; char t1[48], t2[48];
                if (pl_del_cnt > 0) { snprintf(t1, sizeof(t1), pl_del_cnt >= n ? "Delete ALL %d clips?" : "Delete %d clip%s?", pl_del_cnt, pl_del_cnt == 1 ? "" : "s");
                                      snprintf(t2, sizeof(t2), "%s", pl_del_all ? "whole card, CF + SD" : "marked clips, CF + SD"); }   /* PL73 */
                else { snprintf(t1, sizeof(t1), "Delete clip?"); snprintf(t2, sizeof(t2), "%s", c >= 0 && c < n ? pl_base(ser_mlv[c].path) : "-"); }
                bmp_printf(FONT(FONT_MED, FG, PU_HB), 360 - bmp_string_width(FONT(FONT_MED, FG, PU_HB), t1) / 2, DY + 18, "%s", t1);
                bmp_printf(FONT(FONT_SMALL, DIM, PU_HB), 360 - bmp_string_width(FONT(FONT_SMALL, DIM, PU_HB), t2) / 2, DY + 54, "%s", t2);
                if (full) { ly = pl_del_yes; bmp_fill(PU_HB, BX0 - 2, BY - 2, BW + 4, BH + 4); bmp_fill(PU_HB, BX1 - 2, BY - 2, BW + 4, BH + 4); }
                for (int k = 0; k < 2; k++) {
                    int x = k ? BX1 : BX0, sel = k == pl_del_yes, bg = sel ? (k ? COLOR_RED : COLOR_WHITE) : PU_HB, fg = sel ? (k ? COLOR_WHITE : COLOR_BLACK) : COLOR_GRAY(70);
                    const char *bt = k ? "Yes" : "No";
                    if (sel) bmp_fill(bg, x, BY, BW, BH); else { bmp_draw_rect(COLOR_GRAY(50), x, BY, BW - 1, BH - 1); }
                    bmp_printf(FONT(FONT_MED, fg, bg), x + (BW - bmp_string_width(FONT(FONT_MED, fg, bg), bt)) / 2, BY + (BH - fontspec_height(FONT_MED)) / 2, "%s", bt);
                }
            }
        } else if (was) { was = 0; ly = -1; bmp_fill(COLOR_EMPTY, DX, DY, DW, DH); }
    }
    {   static int lm = -1; if (lm != pl_mode) { pu_help_hide(); pu_gal_bars = 0; pl_bars_clear(); if (lm == 1 && pl_badge_on) { gal_badge_clr(); pl_badge_on = 0; } pl_badge_key = 0xFFFFFFFFu; lm = pl_mode; } }   /* PL73: + znacky vyberu */
    if (pl_mode == 1) {   /* PL15: galerie. GL9 (08.10., user: „pocet a nazev klipu doprava, stejne jako v prehravaci“): pruhledne lisy 32/48 px
                           * jako prehravac — nahore vlevo info vybraneho klipu (rozliseni po desqueeze, pomer, MB, +SD), vpravo nazev + n/N; dole napoveda.
                           * Texty se prekresluji bez mazani (driv pl_bars_clear kazdou 1 s = blik), lisa jen pri vstupu + dopln. der. */
        static uint32_t lt = 0, lh = 0; static char lk[200]; static int lselm = -1;
        if (!pu_gal_bars) { pu_gal_bars = 1; bmp_fill(TB, 0, 0, 720, PU_TOP_H); bmp_fill(COLOR_EMPTY, 0, PU_TOP_H, 720, PU_GTOP_H - PU_TOP_H); bmp_fill(COLOR_EMPTY, 0, 480 - PU_BOT_H, 720, PU_BOT_H); lk[0] = 0; lselm = -1; gal_bk2[0] = 0; }   /* FX284: dole nic; FX285: nahore zase 1 radek; FX288: ve 3x3 dole lista info */
        if (now - lh >= 200u) { lh = now; pu_fill_holes(0, 0, 720, PU_TOP_H); if (gal_fh()) pu_fill_holes(0, 480 - PU_TOP_H, 720, PU_TOP_H); if (pu_help_on) { pu_hb_pal(); pu_fill_holes_c(PU_HLP_X, PU_HLP_Y, PU_HLP_W, pu_hlp_h, PU_HB); } }
        int n = ser_nmlv, sel = pl_gal_sel < n ? pl_gal_sel : 0; char ib[64], nb[48], k[200];
        if (n) { ser_mlv_t *m = &ser_mlv[sel]; int sx = gal_sx(m->xr, m->yr); char ar[28]; gal_klabel(ar, sizeof(ar), m, sx);   /* FX282: + K */
            if (m->xr && m->yr) snprintf(ib, sizeof(ib), "%dx%d  %s  %d MB%s", (int)m->xr * sx, (int)m->yr, ar, (int)(m->size >> 20), m->span ? " +SD" : "");
            else snprintf(ib, sizeof(ib), "%d MB%s", (int)(m->size >> 20), m->span ? " +SD" : ""); }
        else snprintf(ib, sizeof(ib), "no clips");
        snprintf(nb, sizeof(nb), "%s %d/%d%s", n ? pl_base(ser_mlv[sel].path) : "-", n ? sel + 1 : 0, n, ser_mlv_total > n ? "+" : "");   /* PL74: + = na karte jich je vic */
        snprintf(k, sizeof(k), "%s|%s|%d", ib, nb, pl_gal_selm);
        int chg = strcmp(k, lk) != 0;
        if (chg || now - lt > 1000u) { lt = now;
            if (chg) { snprintf(lk, sizeof(lk), "%s", k); bmp_fill(TB, 0, 8, 720, 16); }
            bmp_printf(FONT(FONT_SMALL, DIM, TB), 16, 10, "%s", ib);
            bmp_printf(FONT(FONT_SMALL, FG, TB), 704 - bmp_string_width(FONT(FONT_SMALL, FG, TB), nb), 10, "%s", nb);
            if (!gal_fh() && lselm != pl_gal_selm) { lselm = pl_gal_selm; bmp_fill(pl_gal_selm ? TB : COLOR_EMPTY, 0, 36, 720, 28); }
            if (pl_gal_selm && !gal_fh() && !pl_del_n) {   /* PL73; FX288: ve 3x3 v dolni liste; DEL1: pri mazani radek patri „Deleting“ */
                int nm = pl_mk_count();
                if (nm >= n && ser_mlv_total > n) bmp_printf(FONT(FONT_MED, COLOR_RED, TB), 16, 38, "SELECT  ALL %d clips on card", ser_mlv_total);   /* PL74 */
                else bmp_printf(FONT(FONT_MED, nm ? COLOR_RED : COLOR_YELLOW, TB), 16, 38, "SELECT  %d/%d marked   ", nm, n);
            }
        }
        {   static int ldn = 0, lsm = 0;   /* DEL1: velke nahledy — „Deleting k/n“ s teckami na radku SELECT (y 38) po celou dobu mazani */
            if (pl_del_n && !gal_fh()) { static uint32_t ldt = 0; if (!ldn) { lsm = pl_gal_selm; bmp_fill(TB, 0, 36, 720, 28); }
                if (now - ldt >= 100u) { ldt = now; char bd[48]; pl_del_text(bd, sizeof(bd), now, 1); bmp_printf(FONT(FONT_MED, COLOR_YELLOW, TB), 16, 38, "%s", pl_pad(bd, 28)); } }
            else if (ldn && !gal_fh()) { if (!pl_gal_selm) bmp_fill(COLOR_EMPTY, 0, 36, 720, 28); lselm = lsm; lk[0] = 0; lt = 0; }   /* konec: radek pryc / SELECT znovu */
            ldn = pl_del_n; }
        {   const uint32_t bk = pl_badge_key; pl_gal_badges();   /* FX285: popisky dlazdic prekreslene ⇒ legendu znovu navrch */
            static int hsel = -1;
            if (pl_gal_help && !pl_del_dlg) {   /* FX285 (user 20.10.: „INFO jen zobrazovat a schovavat legendu jako pri prehravani klipu, Q prepina nahledy“) */
                static const char * const hk[11] = { "SET", "", "", "top dial", "rear dial", "Q", "RATE", "trash", "zoom", "INFO", "MENU, PLAY" };
                static const char * const ha[11] = { "play clip", "previous / next clip", "row up / down", "page", "previous / next clip", "small / large previews", "select clips", "delete clip", "play clip", "legend on / off", "exit" };
                static const char * const sk[6] = { "SET", "Q", "trash", "RATE", "zoom", "INFO" };
                static const char * const sa[6] = { "mark / unmark", "all / none", "delete marked", "done (end select)", "play clip", "legend on / off" };
                static uint32_t lht = 0;
                const int x0 = PU_HLP_X + 16, xa = x0 + 15 * 8, y0 = PU_HLP_Y + 12, full = !pu_help_on || hsel != pl_gal_selm || bk != pl_badge_key;
                const int nr = pl_gal_selm ? 6 : 11, hh = 16 * nr + 20;   /* FX293: 12 px nad 1. a pod poslednim radkem (FONT_SMALL 12 px, krok 16) — 196 / 116 px misto 220 */
                if (full) { if (pu_help_on && pu_hlp_h > hh) { bmp_fill(COLOR_EMPTY, PU_HLP_X, PU_HLP_Y + hh, PU_HLP_W, pu_hlp_h - hh); pl_badge_key = 0xFFFFFFFFu; }   /* mensi blok (SELECT) ⇒ zbytek smazat, popisky dlazdic pod nim znovu */
                    pu_help_on = 1; hsel = pl_gal_selm; pu_hlp_h = hh; pu_hb_pal(); bmp_fill(PU_HB, PU_HLP_X, PU_HLP_Y, PU_HLP_W, hh); }   /* FX286: krytejsi pozadi */
                if (full || now - lht >= 1000u) { lht = now;   /* staticky text: pri zmene / 1× za s */
                    for (int r = 0; r < nr; r++) {
                        bmp_printf(FONT(FONT_SMALL, FG, PU_HB), x0, y0 + r * 16, "%s", pl_gal_selm ? sk[r] : hk[r]);
                        bmp_printf(FONT(FONT_SMALL, DIM, PU_HB), xa, y0 + r * 16, "%s", pl_pad(pl_gal_selm ? sa[r] : ha[r], 32));
                    }
                    if (!pl_gal_selm) { pu_arrow(0, x0, y0 + 16, FG); pu_arrow(1, x0 + 10, y0 + 16, FG); pu_arrow(2, x0, y0 + 32, FG); pu_arrow(3, x0 + 12, y0 + 32, FG); }   /* ◀ ▶ / ▲ ▼ */
                }
            } else if (pu_help_on) { pu_help_hide(); hsel = -1; pl_badge_key = 0xFFFFFFFFu; }   /* schovat ⇒ popisky dlazdic pod blokem znovu */
        }
        if (gal_fh()) {   /* FX288 (user 20.10.: „max na jeden radek“): dolni lista — info vybraneho klipu / SELECT / zprava; vpravo generovani */
            static uint32_t bt2 = 0; char bt[96]; int bc = DIM;
            if (pl_del_n) { pl_del_text(bt, sizeof(bt), now, 0); bc = COLOR_YELLOW; }   /* DEL1: po celou dobu mazani (klic bez tecek ⇒ lista se nemaze) */
            else if (pl_msg_t && now - pl_msg_t < 4000u) { snprintf(bt, sizeof(bt), "%s", pl_msg); bc = COLOR_YELLOW; }
            else if (pl_gal_selm) { const int nm = pl_mk_count(); bc = COLOR_YELLOW; (void)nm;   /* user 27.10.: oznacovani zlute (drive cervene pri oznacenych) */
                if (nm >= n && ser_mlv_total > n) snprintf(bt, sizeof(bt), "SELECT  ALL %d clips on card", ser_mlv_total); else snprintf(bt, sizeof(bt), "SELECT  %d/%d marked", nm, n); }
            else gal_info_text(bt, sizeof(bt), n ? &ser_mlv[sel] : 0);
            char k2[128]; snprintf(k2, sizeof(k2), "%s|%d|%d", bt, bc, (int)pl_gal_busy);
            const int ch2 = strcmp(k2, gal_bk2) != 0;
            if (ch2 || now - bt2 > (pl_del_n ? 100u : 1000u)) { bt2 = now;
                if (ch2) { snprintf(gal_bk2, sizeof(gal_bk2), "%s", k2); bmp_fill(TB, 0, 480 - PU_TOP_H, 720, PU_TOP_H); }
                if (pl_del_n) pl_del_text(bt, sizeof(bt), now, 1);   /* DEL1: tecky (pevna sirka 3 znaky ⇒ bez mazani listy) */
                bmp_printf(FONT(FONT_SMALL, bc, TB), 16, 480 - PU_TOP_H + 10, "%s", bt);
                if (pl_gal_busy) { const char *g = "Generating previews..."; bmp_printf(FONT(FONT_SMALL, COLOR_YELLOW, TB), 704 - bmp_string_width(FONT(FONT_SMALL, COLOR_YELLOW, TB), g), 480 - PU_TOP_H + 10, "%s", g); } }
            return; }
        {   static int lb = -1; if (pl_gal_busy) bmp_printf(FONT(FONT_SMALL, COLOR_YELLOW, TB), 20, 414, "Generating previews...");
            else if (lb) bmp_fill(COLOR_EMPTY, 20, 410, 300, 22);
            lb = pl_gal_busy; }
        if (pl_msg_t && now - pl_msg_t < 4000u) bmp_printf(FONT(FONT_MED, COLOR_YELLOW, TB), 20, 392, "%s", pl_pad(pl_msg, 44));
        return;
    }
    static int last_vis = -1;
    /* PU6 (08.10., user: „at to zmizi chvili po tom, co se snizi opacita“): auto OSD — po klavese 2,5 s plne, pak tlumene (idle), ve 4 s pryc */
    int vis = pl_osd ? pl_osd : ((pl_pause || now - pl_key_t < 4000u || pl_switching || (pl_msg_t && now - pl_msg_t < 3000u)) ? 1 : 0);
    /* PU2 (08.10., user): video pres celou vysku, lisy PRUHLEDNE pres obraz — nahore 0..31, dole 432..479, krytí A = COLOR_TRANSPARENT_BLACK
     * (test PU1: A nejlepsi); text ma stejne pozadi ⇒ zadny tmavsi obdelnik kolem pismen. Mimo lisy jen docasne zpravy/napoveda (taky TB). */
    if (vis != last_vis) { if (vis != 2) pu_help_hide(); pl_bars_clear(); last_vis = vis; if (vis) { bmp_fill(TB, 0, 0, 720, PU_TOP_H); bmp_fill(TB, 0, 480 - PU_BOT_H, 720, PU_BOT_H); } }
    if (!vis) return;
    {   static uint32_t lh = 0; if (now - lh >= 200u) { lh = now;   /* PU3 */
            pu_fill_holes(0, 0, 720, PU_TOP_H); pu_fill_holes(0, 480 - PU_BOT_H, 720, PU_BOT_H);
            if (pu_help_on) { pu_hb_pal(); pu_fill_holes_c(PU_HLP_X, PU_HLP_Y, PU_HLP_W, pu_hlp_h, PU_HB); } } }
    /* nahore — 1 radek: PU4 (user) vlevo info o klipu, vpravo nazev + poradi, oboje malym pismem; pri prehravani tlumene barvy */
    int playing = !pl_pause && !pl_switching && !pl_loading;
    int idle = playing && now - pl_key_t > 2500u;   /* PL18: po chvili bez klaves jeste tlumeneji */
    int fg = idle ? COLOR_GRAY(18) : playing ? COLOR_GRAY(40) : FG, dim = idle ? COLOR_GRAY(10) : playing ? COLOR_GRAY(28) : DIM;   /* PL20: tlumeneji */
    {   int ld = pl_switching || pl_loading; static char ib[80], nb[48], lk[132];
        if (ld) snprintf(ib, sizeof(ib), "Loading...");
        else {
            uint32_t f100 = pl_fps100();
            snprintf(ib, sizeof(ib), "%dx%d %d.%02dp ISO%d%s 1/%d f%d.%d %dK %02d.%02d %02d:%02d", (int)pl_W, (int)pl_H, (int)(f100 / 100u), (int)(f100 % 100u), (int)pl_inf.iso, pl_inf.diso ? " DUAL" : "",
                     pl_inf.shut_us ? (int)(1000000u / pl_inf.shut_us) : 0, (int)(pl_inf.apert / 100u), (int)((pl_inf.apert / 10u) % 10u), (int)pl_kelvin(), pl_inf.d, pl_inf.mo, pl_inf.h, pl_inf.mi);
        }
        snprintf(nb, sizeof(nb), "%s %d/%d", pr_m ? pl_base(pr_m->path) : "-", pl_cur_clip + 1, ser_nmlv);
        {   char k[132]; snprintf(k, sizeof(k), "%s|%s", ib, nb); if (strcmp(lk, k)) { snprintf(lk, sizeof(lk), "%s", k); bmp_fill(TB, 0, 8, 720, 16); } }   /* zmena textu ⇒ smazat radek */
        bmp_printf(FONT(FONT_SMALL, ld ? COLOR_YELLOW : dim, TB), 16, 10, "%s", ib);
        bmp_printf(FONT(FONT_SMALL, fg, TB), 704 - bmp_string_width(FONT(FONT_SMALL, fg, TB), nb), 10, "%s", nb);
    }
    if (vis == 2 && !pl_del_dlg) {   /* PU4: napoveda (ovladani + aktualni rychlost/smycka) a vyvojove udaje v jednolitem pruhlednem bloku uprostred */
        static const char * const hk[11] = { "SET", "", "    top dial", "rear dial",   /* PU10: sipky kreslene (pu_arrow) */ "Q", "RATE", "Creative photo", "INFO", "zoom", "trash", "MENU, PLAY" };
        static const char * const ha[11] = { "pause / play", "frame (hold = fast)", "previous / next clip", "-5 s / +5 s", 0, 0, 0, "OSD: basic, + help, auto hide", "gallery", "delete clip", "exit" };
        const int x0 = PU_HLP_X + 16, xa = x0 + 15 * 8, y0 = PU_HLP_Y + 12;
        static int lkey = -1; static uint32_t lt = 0; int key = pl_rt | (pl_loop << 1) | (pl_mute << 2) | (pl_slow << 3) | (pl_hfr() << 4), full = 0;   /* HFR2 */
        if (!pu_help_on) { pu_help_on = 1; pu_hlp_h = PU_HLP_H; pu_hb_pal(); bmp_fill(PU_HB, PU_HLP_X, PU_HLP_Y, PU_HLP_W, PU_HLP_H); full = 1; }   /* FX286: krytejsi pozadi */
        if (full || key != lkey || now - lt >= 1000u) {   /* staticky text: jen pri zmene / 1× za s (kdyby ho neco smazalo) */
            lkey = key; lt = now;
            for (int i = 0; i < 11; i++) {
                const char *t = ha[i] ? ha[i] : i == 4 ? (pl_slow_on() ? "speed: slow motion" : pl_rt ? "speed: real time" : "speed: all frames") : i == 5 ? (pl_loop ? "loop: ON" : "loop: OFF")
                              : (pl_rt && pl_hfr()) ? (pl_slow ? "slow motion: ON" : "slow motion: OFF") : (pl_mute ? "mute: ON" : "mute: OFF");   /* HFR2 */
                bmp_printf(FONT(FONT_SMALL, FG, PU_HB), x0, y0 + i * 16, "%s", hk[i]);
                bmp_printf(FONT(FONT_SMALL, DIM, PU_HB), xa, y0 + i * 16, "%s", pl_pad(t, 32));
            }
            pu_arrow(0, x0, y0 + 16, FG); pu_arrow(1, x0 + 10, y0 + 16, FG);           /* ◀ ▶ */
            pu_arrow(2, x0, y0 + 32, FG); pu_arrow(3, x0 + 12, y0 + 32, FG);           /* ▲ ▼ + „top dial“ */
        }
        uint32_t el = now - pl_t_start; if (!el) el = 1; char db[72];
        snprintf(db, sizeof(db), "frame %d (%d/%d)  decode %d.%d fps  SD %s",
                 (int)pl_cur_fr, (int)pl_cur_k + 1, (int)pv_n, (int)(pr_ok * 1000u / el), (int)((pr_ok * 10000u / el) % 10u),
                 !pr_path[1][0] ? "-" : rd_dead[1] ? "ERROR" : rd_okm[1][0] + rd_okm[1][1] + rd_okm[1][2] + rd_okm[1][3] ? "OK" : "?");
        bmp_printf(FONT(FONT_SMALL, COLOR_GRAY(50), PU_HB), x0, y0 + 11 * 16 + 8, "%s", pl_pad(db, 50));
    }
    /* dole: zprava, cas, ikona stavu, osa */
    if (pl_msg_t && now - pl_msg_t < 4000u) bmp_printf(FONT(FONT_MED, COLOR_YELLOW, TB), 20, 392, "%s", pl_pad(pl_msg, 44));
    else bmp_fill(COLOR_EMPTY, 0, 388, 720, 480 - PU_BOT_H - 388);   /* PU2: mimo lisu nic (driv cerny obdelnik) */
    char a[16], b[16];
    uint32_t fr0 = pv_n ? pv_fr[0] : 0, frl = pv_n ? pv_fr[pv_n - 1] : 0;
    uint32_t tot = frl - fr0 + 1u, cur = pl_switching ? 0u : pl_eof ? tot - 1u : pl_cur_fr >= fr0 ? pl_cur_fr - fr0 : 0u;   /* FX530: konec klipu = osa i cas na konci (realny cas mohl posledni snimky preskocit) */
    if (pl_switching) { snprintf(a, sizeof(a), "--:--"); snprintf(b, sizeof(b), "--:--"); }
    else { pl_tc(a, sizeof(a), pl_fr_ms(cur)); pl_tc(b, sizeof(b), pl_fr_ms(tot)); }
    {   char t[40]; snprintf(t, sizeof(t), "%s / %s", a, b);   /* PU8 (user): „ted / celkem“; PU9: cas uprostred, play vlevo, reproduktor vpravo */
        static int lw = -1; int w = bmp_string_width(FONT(FONT_SMALL, fg, TB), t);
        if (w != lw) { lw = w; bmp_fill(TB, 200, 440, 320, 14); }   /* jina delka (hodina+) ⇒ smazat zbytky */
        bmp_printf(FONT(FONT_SMALL, fg, TB), 360 - w / 2, 442, "%s", t); }
    {   int ik = (pl_switching || pl_loading) ? 0 : pl_eof ? 3 : pl_pause ? 2 : 1; static int lik = -1;   /* PU4: ikona misto „real time / all frames“ */
        if (ik != lik) { lik = ik; bmp_fill(TB, 17, 440, 16, 16); }   /* PU9: vlevo, zarovnane se zacatkem osy (x 20) */
        pu_icon(ik, 25, 442, pl_pause && !pl_eof ? COLOR_YELLOW : fg);
        static int lsp = -1; int sp = !au_clip_ok() ? 0 : (pl_mute || !pl_snd || pl_slow_on()) ? 4 : 5;   /* HFR2: slow motion = bez zvuku */   /* PU8: reproduktor vpravo — 5 hraje, 4 ztlumeno, 0 klip bez zvuku */
        if (sp != lsp) { lsp = sp; bmp_fill(TB, 684, 440, 20, 16); }
        if (sp) pu_icon(sp, 692, 442, fg);
        static int llp = -1; int lp = pl_loop ? 6 : 7;   /* PU10 (user): opakovani pred reproduktorem, preskrtnute = loop VYP (RATE) */
        if (lp != llp) { llp = lp; bmp_fill(TB, 662, 440, 20, 16); }
        pu_icon(lp, 670, 442, fg); }
    {   const int x0 = 20, w = 680, y = 466;
        int p = tot > 1u ? (int)((uint64_t)cur * (uint32_t)w / (tot - 1u)) : 0; if (p > w) p = w;
        static int lp = -1;
        if (lp >= 0 && lp != p) bmp_fill(TB, x0 + lp - 2 < x0 ? x0 : x0 + lp - 2, y - 4, 5, 14);
        lp = p;
        bmp_fill(COLOR_GRAY(30), x0, y, w, 6);
        if (p > 0) bmp_fill(fg, x0, y, p, 6);
        bmp_fill(pl_pause ? COLOR_YELLOW : fg, x0 + p - 2 < x0 ? x0 : x0 + p - 2, y - 4, 5, 14);
    }
}
/* CL5 (05.10.) — task_create pl_dec = 5 (STABLE_2, GL6, CL4: po vice REC / Raw detect error) = zadny volny slot uloh.
 * Kdo je drzi: vypis ulohy ML (male jmeno) — id, priorita, stav (0 ready 1 wait 2 susp), wait_id (0 sleep 1 sem 2 flag 3 sendmq 4 recvmq 5 mutex). */
static void pl_tasks_dump(void)   /* CL6: i ulohy Canonu (jen jmena), tattr_t/task_is_ml v lvfix.c */
{
    tattr_t a; int nall = 0, nml = 0;
    SP("ULOHY ML (task_max %d): jmeno pri stav wait\n", (int)task_max);
    for (int id = 1; id <= (int)task_max; id++) {
        if (is_taskid_valid(1, id, &a) != 0) continue;
        nall++;
        const char *nm = a.name ? a.name : "?";
        if (!task_is_ml(nm)) continue;
        nml++; SP("  %s %x %d %d\n", nm, a.pri, a.state, a.wait_id);
    }
    SP("ULOHY CANON:");
    for (int id = 1; id <= (int)task_max; id++) {
        if (is_taskid_valid(1, id, &a) != 0) continue;
        const char *nm = a.name ? a.name : "?";
        if (!task_is_ml(nm)) SP(" %s", nm);
    }
    SP("\nULOHY celkem %d, z toho ML %d\n", nall, nml);
}
/* PS1 (05.10.) — HLIDAC ZASEKNUTI PREHRAVACE. STABLE_7: po prepinani klipu (2121 → 2120 → 2121) prehravac uvizl, user vypnul
 * (pl_shut ⇒ „NOUZOVY UKLID“), souhrn useknuty ⇒ nevime, kdo stal. Vola se z pl_step (rl_task lvfix, 100 ms) — NEZAVISLE
 * na dekoderu (LP2: dekoder je ve smycce ulohy sezeni). Prehrava se (ne pauza/nacitani/konec klipu) a 3 s zadny novy dekodovany snimek ⇒ 1× za epizodu stav do souhrnu (RAM). */
static void pl_stall_check(uint32_t now)
{
    static uint32_t last_ok = 0, t_ok = 0, logged = 0;
    if (!pl_streaming || pl_pause || pl_loading || !pv_n || pl_quit || pl_eof || pl_mode == 1) { t_ok = now; last_ok = pr_ok; logged = 0; return; }
    if (pr_ok != last_ok || !t_ok) { last_ok = pr_ok; t_ok = now ? now : 1u; logged = 0; return; }   /* PS2: 1. volani (t_ok 0) = falesny STALL v PS1 */
    if (logged || now - t_ok < 3000u) return;
    logged = 1;
    SP("PL STALL %d ms (t=%d): dek %d klip %d k %d/%d want %d need1 %d hold %d gen %d sw %d clk %d shown %d rt %d | ctecky idle %d/%d dead %d/%d pos %d/%d pgen %d/%d mode %d/%d B %s"
       " | buf st %d/%d/%d k %d/%d/%d g %d/%d/%d | dec_busy %d run %d rdrun %d\n",
       (int)(now - t_ok), (int)now, (int)pr_ok, pl_cur_clip, (int)pl_cur_k, (int)pv_n, (int)pl_want_k, pl_need1, pl_hold, (int)pl_gen, pl_switching, (int)pl_clk_wait,
       (int)ser_shown_n, (int)pl_rt, rd_idle[0], rd_idle[1], (int)rd_dead[0], (int)rd_dead[1], (int)rd_pos[0], (int)rd_pos[1], (int)rd_pgen[0], (int)rd_pgen[1],
       (int)rd_mode[0], (int)rd_mode[1], pr_path[1][0] ? "ano" : "ne", (int)pl_bst[0], (int)pl_bst[1], (int)pl_bst[2], (int)pl_bk[0], (int)pl_bk[1], (int)pl_bk[2],
       (int)pl_bg[0], (int)pl_bg[1], (int)pl_bg[2], pl_dec_busy, (int)pr_run, (int)rd_runn);
}
/* ── klavesy ── */
/* AU3 (08.10., user: „creative button nefunguje“): Ghidra gui_massive_event_loop FF1A7BBC — BGMT kod → GUI udalost: 0x12 → 0x10000012
 * = IDLEHandler PRESS_MAGNIFY_BUTTON (= ML BGMT_PRESS_ZOOM_IN, kalibrace), 0x23 → 0x10000018 = PRESS_PICTURE_EDIT (Creative photo,
 * nad RATE); ML 5D3 gui.h ma BGMT_PICSTYLE 0x13 (→ 0x10000013, v IDLE nic) ⇒ modul tlacitko nedostal (preklad 0 ⇒ pl_keypress ho
 * spolkl). ⇒ surova udalost (bez zmeny jadra ML): param 0x23 = mute. Posledni surove kody do PnnSUM (hlidac). */
#define PL_BGMT_CREATIVE 0x23
static unsigned int pl_keypress_raw(unsigned int raw)
{
    struct event *e = (struct event *)raw;
    if (!lf || !pl_on || !e || (pl_keys_free && pl_on)) return 1;
    if (e->type == 0) pl_rawk[pl_nrawk++ & 15u] = (uint32_t)e->param;
    if (e->type == 0 && e->param == PL_BGMT_CREATIVE && pl_streaming && pl_rt && pl_hfr()) {   /* HFR2: HFR klip — realny cas se zvukem / slow motion bez zvuku (jen priznak + pl_seek, jako Q) */
        pl_slow = !pl_slow; pl_keypress_raw_n++; pl_key_t = (uint32_t)get_ms_clock(); pl_seek((int32_t)pl_cur_k, pl_pause);
        PL_MSG("%s", pl_slow ? "slow motion 23.976 fps (no sound)" : "real time"); return 0; }
    if (e->type == 0 && e->param == PL_BGMT_CREATIVE && pl_streaming) {   /* mute ZAP/VYP, drzi do odtlumeni */
        pl_mute = !pl_mute; pl_keypress_raw_n++; pl_key_t = (uint32_t)get_ms_clock();
        PL_MSG("sound %s", pl_mute ? "muted" : !pl_snd ? "off in menu" : !au_clip_ok() ? "on (clip has no sound)" : "on"); return 0; }
    return 1;
}
/* FX297 (export, lvfix weak): klavesu PLAY mimo sezeni pl_keypress SPOLKNE (pod Loading, zruseni cekani, start prehravace) ⇒ Canon LV nekonci ⇒ lvfix (jeho CBR muze
 * bezet drive) nezastavi a1 — prehravac 1x1 se pripoji k bezicimu a1 (x5_attach 2). Tytez podminky jako nize, jen cteni (pl_ready v 1x1 = x5_geo). */
int lvplay_takes_play(void)
{
    if (!lf || pl_on) return 0;
    if (xs_on) return 1;
    if (gui_menu_shown()) return 0;
    return pl_req || (pl_playbtn && pl_ready());
}
/* FX526 export (crop_rec weak, cm_hp_rearm_tick): prehravac drzi LV — sezeni, pozadavek, Loading, prepnuti / restart sezeni, navrat rezimu (PX5/PX6), zhasnuty displej navratu */
int lvplay_busy(void) { return pl_on || pl_req || xs_on || pl_xm_active || pl_xm_restore || pl_xm_want || pl_relaunch >= 0 || pl_relaunch_gal || pl_xm_dark; }
/* KL1 (10.11.2026, user: „pri kazdem nasem overlayi zamek“): uvnitr sezeni klavesy spolknout pod Loading (xs_on: klip / galerie jineho rezimu, navrat
 * do LV) a za pripravy („Opening player“ do rozjezdu proudu; driv MENU / PLAY / kos sezeni ukoncily uprostred pripravy). Pojistka: priprava
 * > 10 s od startu sezeni ⇒ ukonceni zase jde (zaseknuty klip). Uvolneni tlacitek dal (pl_hold_dir). Mimo sezeni Loading zamyka uz PX2 / KRYT2 P3. */
static int pl_unpress(unsigned int k)
{
    return k == MODULE_KEY_UNPRESS_HALFSHUTTER || k == MODULE_KEY_UNPRESS_FULLSHUTTER || k == MODULE_KEY_UNPRESS_SET || k == MODULE_KEY_UNPRESS_UDLR
        || k == MODULE_KEY_UNPRESS_FLASH_MOVIE || k == MODULE_KEY_UNPRESS_DP;
}
static unsigned int pl_keypress(unsigned int key)
{
    if (!lf) return 1;   /* bez lvfix nic */
    if (PH_HOLD && (key == MODULE_KEY_REC || key == MODULE_KEY_LV)) { ph_rec_eat++; return 0; }   /* PH3: RAW vypnul prehravac ⇒ Canon H.264 REC nesmi zacit (okno NV12 / sada T3) */
    if (pl_keys_free && pl_on) return 1;   /* PL20: jen do konce sezeni (PL19: zustalo 1 ⇒ dalsi PLAY = Canon / mlv_play) */
    if (pl_on && key) pl_keys[pl_nkeys++ & 15u] = key;   /* PL6: ktere klavesy prichazeji (kolecka/Q nefungovaly) */
    if (!pl_on && xs_on && key) {   /* PX2: prepinani rezimu pod „Loading“ */
        if (pw_cov && pl_req && key == MODULE_KEY_PLAY) { pl_req = 0; pw_cancel++; snprintf(pl_stat, sizeof(pl_stat), "cancelled: %s", pl_why[0] ? pl_why : "-"); }   /* KRYT2 P3: PLAY = zrusit cekani (odkryje PX2) */
        return 0; }
    if (!pl_on) {
        if (pl_req && !gui_menu_shown() && key == MODULE_KEY_PLAY) { pl_req = 0; pl_clear = 1; snprintf(pl_stat, sizeof(pl_stat), "cancelled: %s", pl_why[0] ? pl_why : "-"); return 0; }
        if (!pl_req && pl_playbtn && key == MODULE_KEY_PLAY && pl_ready()) { pl_gal_start = 0; pl_menu_sel = 0; pl_req_key = 1; pl_req = 1; return 0; }   /* PL16: PLAY v 1x3 LV ⇒ rovnou prehravac nejnovejsiho klipu (galerie jen lupa); jinde Canon */
        return 1; }   /* PL1d: MENU uz nerusi (otevreni menu = kontrola stavu) */
    uint32_t now = (uint32_t)get_ms_clock();
    if (pl_del_cov && key == MODULE_KEY_MENU) { if (!pl_del_stop) { pl_del_stop = 1; cov_rdw = 1; } return 0; }   /* DLC1: MENU = stop mazani (radek s tlacitkem zmizi pri prekresleni) */
    if (key && !pl_unpress(key) && (xs_on || (!pl_streaming && (int32_t)(now - pl_tq0) < 10000))) { pl_kl_n++; return 0; }   /* KL1 */
    if (pl_del_dlg) {   /* PL17: dialog smazani */
        switch (key) {
            case MODULE_KEY_TRASH: pl_del_dlg = 0; pl_quit = 1; return 0;   /* 2× kos = konec */
            case MODULE_KEY_MENU: case MODULE_KEY_PLAY: pl_del_dlg = 0; pl_quit = 1; return 0;
            case MODULE_KEY_PRESS_LEFT: case MODULE_KEY_PRESS_RIGHT: case MODULE_KEY_WHEEL_UP: case MODULE_KEY_WHEEL_DOWN: case MODULE_KEY_WHEEL_LEFT: case MODULE_KEY_WHEEL_RIGHT:
                pl_del_yes = !pl_del_yes; return 0;
            case MODULE_KEY_PRESS_SET: case MODULE_KEY_JOY_CENTER:
                if (pl_del_yes) pl_del_req = pl_del_cnt > 0 ? -2 : pl_mode == 1 ? pl_gal_sel : pl_cur_clip;   /* PL73: −2 = oznacene */
                pl_del_dlg = 0; return 0;
            case MODULE_KEY_INFO: case MODULE_KEY_Q: pl_del_dlg = 0; return 0;   /* zrusit */
        }
        return 0;
    }
    switch (key) {
        case MODULE_KEY_MENU: case MODULE_KEY_PLAY:
            pl_quit = 1; return 0;
        case MODULE_KEY_TRASH:   /* PL17: kos = dialog smazani (pri priprave = konec) */
            if (!pl_streaming || pl_switching || pl_loading) { pl_quit = 1; return 0; }
            if (pl_mode == 0 && !pl_pause) { pl_pause = 1; pl_gen++; }
            pl_del_cnt = pl_mode == 1 && pl_gal_selm ? pl_mk_count() : 0;   /* PL73: oznacene ⇒ hromadne, jinak vybrany klip */
            pl_del_all = pl_del_cnt > 0 && pl_del_cnt >= ser_nmlv && ser_mlv_total > ser_nmlv;   /* PL74: vse oznaceno a na karte jich je vic nez seznam ⇒ smazat celou kartu */
            if (pl_del_all) pl_del_cnt = ser_mlv_total;
            pl_del_yes = 0; pl_del_dlg = 1; pl_key_t = now; return 0;
        case 0: case MODULE_KEY_UNPRESS_SET: case MODULE_KEY_UNPRESS_UDLR:
            pl_hold_dir = 0; return 0;
    }
    if (!pl_streaming) return 0;   /* priprava: ostatni klavesy ignorovat */
    pl_key_t = now;
    if (pl_mode == 1) {   /* PL15: galerie */
        int n = ser_nmlv, c = pl_gal_sel;
        switch (key) {
            case MODULE_KEY_PRESS_LEFT: case MODULE_KEY_WHEEL_UP: c--; break;   /* zadni kolecko ±1 */
            case MODULE_KEY_PRESS_RIGHT: case MODULE_KEY_WHEEL_DOWN: c++; break;
            case MODULE_KEY_PRESS_UP: c -= gal_cols(); break;
            case MODULE_KEY_PRESS_DOWN: c += gal_cols(); break;
            case MODULE_KEY_WHEEL_LEFT: c -= gal_per(); break;   /* horni kolecko = stranka */
            case MODULE_KEY_WHEEL_RIGHT: c += gal_per(); break;
            case MODULE_KEY_INFO: pl_gal_help = !pl_gal_help; return 0;   /* FX285 (user): INFO = legenda zap / vyp (mrizka jen Q); PL22: driv 3×2 ↔ 4×3 */
            case MODULE_KEY_RATE: pl_gal_selm = !pl_gal_selm; pl_mk_clear(); SP("GALERIE vyber %s\n", pl_gal_selm ? "ZAP" : "VYP"); return 0;   /* PL73: rezim vyberu */
            case MODULE_KEY_Q:
                if (pl_gal_selm && n > 0) { int all = pl_mk_count() >= n; for (int i = 0; i < n; i++) ser_mlv[i].mk = !all; pl_gal_mver++; }   /* PL73: vse ↔ nic (i dalsi stranky) */
                else if (!pl_gal_selm) { pl_gal_grid = !pl_gal_grid; pl_gal_old = -1; }   /* FX284 (user): male ↔ velke nahledy na Q */
                return 0;
            case MODULE_KEY_PRESS_SET: case MODULE_KEY_JOY_CENTER:
                if (pl_gal_selm) { if (c >= 0 && c < n) { ser_mlv[c].mk = !ser_mlv[c].mk; pl_gal_mver++; } return 0; }   /* PL73: oznacit / odznacit */
                pl_gal_play(); return 0;
            case MODULE_KEY_PRESS_ZOOMIN: pl_gal_play(); return 0;
            default: return 0;
        }
        if (c < 0) c = 0;
        if (c >= n) c = n - 1;
        pl_gal_sel = c; return 0;
    }
    if (key == MODULE_KEY_PRESS_ZOOMIN) { if (gal_full && !gal_big && lg->kind != LVM_NAT && (lg->kind != LVM_X5 || pl_p5_ok()) && pl_xm_can(2)) { pl_gal_relaunch_req = 1; return 0; }   /* FX288: galerie ve 3x3 ⇒ restart sezeni */
        if (lg->kind == LVM_X5) { if (pl_p5_ok() && pl_xm_can(1)) { pl_gal_relaunch_req = 1; return 0; } PL_MSG("gallery: 1x3 / 1080p only"); return 0; }   /* PLAY1; P5: galerie ⇒ 1x3 */
        if (lg->kind == LVM_13 && pl_geo_now() != 0 && pl_xm_can(1)) { pl_gal_relaunch_req = 1; return 0; }   /* PX8: galerie jen v 2.46 (13X: i z orezu) */
        if (lg->kind == LVM_NAT && pl_c169() && !pl_hd169() && pl_xm_can(2)) { pl_gal_relaunch_req = 1; return 0; }   /* C169: galerie v nativu 3:2 (v orezu 16:9 useknuta); C169-H: na HDMI galerie v pasu */
        if (lg->kind == LVM_NAT && (pl_af_ses || pl_og_ses)) { pl_gal_relaunch_req = 1; return 0; }   /* AF1 / PL58D: sezeni AF / 5.8K ma 1–2 sloty jine roztece, galerie potrebuje 3 sloty D_PITCH ⇒ restart sezeni do galerie */
        pl_gal_enter(pl_cur_clip); return 0; }   /* GL4: galerie i v nativu */   /* PL87 */   /* PL15: lupa ⇒ galerie */
    switch (key) {
        case MODULE_KEY_PRESS_SET: case MODULE_KEY_JOY_CENTER:
            if (pl_eof) { pl_seek(0, 0); }
            else if (pl_pause) { pl_seek((int32_t)pl_cur_k + 1, 0); }
            else { pl_pause = 1; pl_gen++; }
            return 0;
        case MODULE_KEY_PRESS_RIGHT:
            pl_eof = 0; pl_seek((int32_t)pl_cur_k + 1, 1); pl_hold_dir = 1; pl_hold_t0 = now; return 0;
        case MODULE_KEY_PRESS_LEFT:
            pl_eof = 0; pl_seek((int32_t)pl_cur_k - 1, 1); pl_hold_dir = -1; pl_hold_t0 = now; return 0;
        case MODULE_KEY_WHEEL_DOWN: case MODULE_KEY_WHEEL_UP: {   /* PL22: zadni kolecko = ±5 s (GUI rezim 86 ⇒ prichazi jako klavesa) */
            uint32_t d = pl_inf.fpsd ? 5u * pl_inf.fpsn / pl_inf.fpsd : 120u, f = pl_cur_fr;
            f = key == MODULE_KEY_WHEEL_DOWN ? f + d : (f > d ? f - d : 0);
            pl_wheel_n++; pl_eof = 0; pl_seek((int32_t)pl_find_fr(f), pl_pause); return 0; }
        case MODULE_KEY_PRESS_UP: case MODULE_KEY_PRESS_DOWN: case MODULE_KEY_WHEEL_LEFT: case MODULE_KEY_WHEEL_RIGHT: {   /* ▲▼ a horni kolecko = klip */
            if (key == MODULE_KEY_WHEEL_LEFT || key == MODULE_KEY_WHEEL_RIGHT) pl_wheel_n++;
            if (ser_nmlv < 2) { PL_MSG("only one clip"); return 0; }
            int c = pl_cur_clip + ((key == MODULE_KEY_PRESS_DOWN || key == MODULE_KEY_WHEEL_RIGHT) ? 1 : -1);
            if (c < 0) c = ser_nmlv - 1;
            if (c >= ser_nmlv) c = 0;
            pl_clip_req = c; pl_switching = 1; pl_gen++; return 0; }
        case MODULE_KEY_INFO: {   /* PU7 (user: „napoveda az na druhy klik“ — auto ⇒ basic nic nezmenilo): INFO = napoveda ZAP/VYP, navrat na predchozi rezim */
            static int prev = 0; if (pl_osd == 2) pl_osd = prev; else { prev = pl_osd; pl_osd = 2; } return 0; }
        case MODULE_KEY_Q:
            pl_rt = !pl_rt; pl_seek((int32_t)pl_cur_k, pl_pause); PL_MSG("speed: %s", pl_rt ? "real time" : "all frames (slow)"); return 0;
        case MODULE_KEY_RATE:
            pl_loop = !pl_loop; PL_MSG("loop %s", pl_loop ? "on" : "off"); return 0;
    }
    return 0;   /* PL22: v GUI rezimu 86 nic nepoustet Canonu */
}
/* ── menu ── */
static MENU_UPDATE_FUNC(pl_menu_upd)
{
    if (!lf) { MENU_SET_WARNING(MENU_WARN_NOT_WORKING, "Needs the lvfix module (1x3 LV fix)."); return; }
    if (!fire_on() && !pl_xm_can(2) && (uint32_t)shamem_read(0xC0F06804u) != lg_nat.r6804) MENU_SET_WARNING(MENU_WARN_NOT_WORKING, "Needs 1x3 LiveView (LV fix ON) or 1080p LiveView (crop OFF).");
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
static MENU_SELECT_FUNC(pl_gal_sel_menu)
{
    if (pl_on || !lf) return;
    if (!fire_on() && (uint32_t)shamem_read(0xC0F06804u) != lg_nat.r6804 && !pl_xm_can(gal_full ? 2 : 1)) { snprintf(pl_stat, sizeof(pl_stat), "gallery: 1x3 or 1080p LiveView"); return; }   /* GL4 */   /* PX1: jinak prepne do 1x3 */
    pl_gal_start = 1; pl_req = 1; snprintf(pl_stat, sizeof(pl_stat), "starting...");
    gui_stop_menu();
}
static MENU_SELECT_FUNC(pl_play_sel)
{
    if (pl_on) { pl_quit = 1; return; }
    if (!lf) return;
    if (!fire_on() && !pl_xm_can(2) && (uint32_t)shamem_read(0xC0F06804u) != lg_nat.r6804) { snprintf(pl_stat, sizeof(pl_stat), "needs 1x3 or 1080p LiveView"); return; }   /* PL87 */
    pl_gal_start = 0; pl_req = 1; snprintf(pl_stat, sizeof(pl_stat), "starting...");
    gui_stop_menu();
}
/* REL2a (28.10.) + MNU1: testovaci polozky (CPU, SD takt) jen s debug kitem (lvdbg ⇒ lvfix_dbgkit); bez nej skryte = release. */
static MENU_UPDATE_FUNC(pl_dbg_upd) { entry->shidden = !PL_DBGKIT; }
/* MNU2 (user 28.10.: „player menu je pro vyvoj, ne pro uzivatele; ukazat jen s explicitnim nastavenim, ne v Movie“): cele menu v Debug, jen s debug kitem.
 * Uzivatel prehrava tlacitkem PLAY (lvplay.playbtn vychozi 1 = MLV player) a galerie lupou — bez menu. */
static MENU_UPDATE_FUNC(pl_top_upd) { pl_menu_upd(entry, info); }   /* PLM1: viditelnost horni polozky se rozhodne v initu (update bezi az pri 1. vykresleni) */
static struct menu_entry lvplay_menu[] = {
    { .name = "1x3 MLV player", .select = menu_open_submenu, .update = pl_top_upd,
      .help = "Plays MLV clips. LV switches to the clip's mode and back after.",
      .help2 = "SET pause, <> frame, ^v clip, rear dial +-5 s, trash delete, MENU exit.",
      .children = (struct menu_entry[]) {
        { .name = "Play",  .select = pl_play_sel, .update = pl_menu_upd, .help = "Closes the menu and plays the selected clip.", .help2 = "During playback: MENU / PLAY = exit, trash = delete clip (twice = exit)." },
        { .name = "Gallery", .select = pl_gal_sel_menu, .update = pl_menu_upd, .help = "Opens the clip gallery (previews). Also: zoom button during playback." },
        { .name = "PLAY button", .priv = &pl_playbtn, .max = 1, .choices = CHOICES("Canon playback", "MLV player"), .help = "In movie LiveView the PLAY button starts the MLV player.", .help2 = "LV switches to the clip's mode and back (also from 5.8K)." },
        { .name = "HDMI output", .priv = &pl_hdmi, .max = 1, .choices = CHOICES("LCD only", "ON"), .help = "ON: MLV player also on an HDMI 1080 monitor (1x3, 3x3 and 1x1 clips).",
          .help2 = "1x3: HDMI preview = Same as LCD / Fill width. 1x1: 1x1 Full on HDMI." },   /* PH1; PH5 texty */
        { .name = "Clip",     .select = pl_sel_sel, .update = pl_sel_upd, .help = "Clips on CF, newest first. +SD = card spanning (.M00 on SD)." },
        { .name = "Speed", .priv = &pl_rt, .max = 1, .choices = CHOICES("all frames", "real time"), .help = "Real time: skips frames the decoder can't keep up with." },
        { .name = "Mute",   .priv = &pl_mute, .max = 1, .choices = CHOICES("OFF", "ON"), .help = "Mutes the player until you unmute it (kept after power off).", .help2 = "Creative photo button (above RATE). HFR: real time / slow motion." },   /* HFR2 */
        { .name = "Sound",  .priv = &pl_snd, .max = 5, .choices = CHOICES("OFF", "1", "2", "3", "4", "5"), .help = "Clip sound through the speaker, or headphones when connected.", .help2 = "Real time speed only. Volume 1-5 (5 = Canon playback level)." },
        { .name = "Loop",   .priv = &pl_loop, .max = 1, .choices = CHOICES("OFF", "ON"), .help = "OFF: stops on the last frame (SET = play again)." },
        { .name = "SD clock",  .priv = &pl_sdclk, .update = pl_dbg_upd, .max = 1, .choices = CHOICES("160 MHz (OC)", "96 MHz playback"), .help = "Reading .M00 from SD at 160 MHz causes errors (1-3 s recovery each).", .help2 = "96 MHz only during playback, back to 160 MHz for recording." },
        { .name = "CPU usage", .priv = &show_cpu_usage_flag, .update = pl_dbg_upd, .max = 3, .choices = CHOICES("OFF", "Percentage", "Busy tasks (ABS)", "Busy tasks (REL)"), .help = "Same as Debug > Show CPU usage." },
        { .name = "OSD",      .priv = &pl_osd, .max = 2, .choices = CHOICES("auto hide", "basic", "+ help"), .help = "INFO during playback cycles: basic, + help, auto hide.", .help2 = "Auto hide: bars on key or pause, fade after 2.5 s, gone at 4 s." },
        MENU_EOL } },
};

/* ── TESTOVACI ROZHRANI pro modul lvtest (lvplay_tapi.h, 09.10.) — akce jako menu / klavesy uzivatele, stav jen ke cteni ── */
static void (*pl_ttick)(uint32_t now) = 0;   /* != 0 = lvtest pripojen */
static void tapi_set_tick(void (*t)(uint32_t now)) { pl_ttick = t; }
static int tapi_clips(void) { if (lf && !pl_on && !pl_req) pl_rescan(); return ser_nmlv; }
static int tapi_clip(int i, struct lvplay_tclip *c)   /* hlavicka jako PX1 v pl_step (docasny buffer, jen mimo sezeni) */
{
    memset(c, 0, sizeof(*c));
    if (!lf || pl_on || pl_req || i < 0 || i >= ser_nmlv) return 0;
    ser_mlv_t *m = &ser_mlv[i]; int ok = 0;
    uint8_t *raw = malloc(8192u + 64u); if (!raw) return 0;
    sync_caches(); uint8_t *ob = pl_hbuf; pl_hbuf = (uint8_t *)((((uint32_t)raw + 63u) & ~63u) | 0x40000000u);
    if (pl_head(m)) { ok = 1; c->black = pl_inf.black;   /* PB7 (tapi v3) */
        c->kind = !(pl_inf.vcls & 0x20u) ? TK_NONE : pl_tall(m) ? (pl_13_fit(m) ? (pl_geo_of(m) == 3 ? TK_41 : TK_57) : TK_NONE) : pl_nat_fit(m) ? TK_NAT : TK_NONE; }
    pl_hbuf = ob; free(raw);
    snprintf(c->name, sizeof(c->name), "%s", pl_base(m->path)); snprintf(c->path, sizeof(c->path), "%s", m->path); c->W = m->xr; c->H = m->yr; c->span = m->span;
    return ok;
}
static int tapi_play(int i)   /* = pl_play_sel s vybranym klipem */
{
    if (!lf || pl_on || pl_req || i < 0 || i >= ser_nmlv) { snprintf(pl_why, sizeof(pl_why), "test: busy or bad clip %d/%d", i, ser_nmlv); return 0; }
    if (!fire_on() && !pl_xm_can(2) && (uint32_t)shamem_read(0xC0F06804u) != lg_nat.r6804) { snprintf(pl_why, sizeof(pl_why), "needs 1x3 or 1080p LiveView"); return 0; }
    pl_menu_sel = i; pl_gal_start = 0; pl_req_key = 0; pl_req = 1; snprintf(pl_stat, sizeof(pl_stat), "starting (test)...");
    return 1;
}
static void tapi_goto_clip(int i)   /* = ▲▼ / horni kolecko */
{
    if (!pl_on || !pl_streaming || pl_mode != 0 || i < 0 || i >= ser_nmlv) return;
    pl_key_t = (uint32_t)get_ms_clock(); pl_clip_req = i; pl_switching = 1; pl_gen++;
}
static void tapi_quit(void) { if (pl_on) pl_quit = 1; else if (pl_req) { pl_req = 0; snprintf(pl_stat, sizeof(pl_stat), "cancelled (test)"); } }   /* = MENU / PLAY */
static void tapi_stat(struct lvplay_tstat *s)
{
    memset(s, 0, sizeof(*s));   /* UK9: pb2_* / wr_* / pb4_* jen od vzorkovace */
    s->on = pl_on; s->req = pl_req; s->streaming = pl_streaming; s->switching = pl_switching;
    s->idle = lf && !pl_on && !pl_req && pl_xm_state == 0 && !pl_xm_restore && !pl_xm_active && !xs_on && pl_relaunch < 0 && pl_ready()
              && !(&kryt_keylock && kryt_keylock());   /* KRYT2 + KL1: za krytu lvfix tlacitka spolknuta (REC testu = falesne BGMT_LV) ⇒ test ceka na odkryti */
    s->cur_clip = pl_cur_clip; s->pfile = ser_idx; s->dec_ok = pr_ok; s->dec_bad = pr_bad;
    if (pl_tprobe) pl_tprobe->stat(s);   /* UK9: PB2/PB4 */
    s->b_frames = pl_last_nb; { uint32_t d = sd_dev(); s->sd_f50 = d ? MEM(d + 0x50u) : 0xFFFFFFFFu; s->sd_f4c = d ? MEM(d + 0x4Cu) : 0xFFFFFFFFu; }   /* PB10 */
    s->sd_unlocks = sd_wd_n;   /* PB11 */
    snprintf(s->why, sizeof(s->why), "%s", pl_on || !pl_why[0] ? pl_stat : pl_why);
}
static int tapi_find(const char *name) { for (int i = 0; i < ser_nmlv; i++) if (!strcmp(pl_base(ser_mlv[i].path), name)) return i; return -1; }
/* PB8 (tapi v4, T2 STABLE test): prepnuti rezimu LV mimo sezeni — tataz cesta jako PX (pl_lv_goto), docasna uloha jako pl_xm_task */
static volatile int tx_busy = 0, tx_ret = -99, tx_hz = -1, tx_w = 0; static volatile uint32_t tx_ms = 0;
static void tapi_xm_task(void *unused)
{
    uint32_t tp, t0 = (uint32_t)get_ms_clock(); int hz;
    int r = pl_lv_goto(tx_w, &tp, &hz);
    if (!lf->fb_bounce()) pl_fb_enable(3);   /* quiet restart crop_rec Canon kresleni vypnul (jako pl_xm_task) */
    if (!display_is_on()) display_on();
    pl_lv_reveal();
    { char t[112]; snprintf(t, sizeof(t), "PB8 test rezim %d: priprava %d ms, navrat %d, FIRE %s, 6804 %x", tx_w, (int)tp, r, hz < 0 ? "-" : hz == 1 ? "zdravy" : hz == 2 ? "zdravy po bounce" : "NEZDRAVY", (unsigned)shamem_read(0xC0F06804u)); pl_wlog(t); }
    tx_ret = r; tx_hz = hz; tx_ms = (uint32_t)get_ms_clock() - t0; tx_busy = 0;
}
static int tapi_lv_goto(int w)
{
    if (!lf || pl_on || pl_req || tx_busy || pl_xm_state || pl_xm_active || RECORDING || !lv || gui_menu_shown()) return 0;
    if (w && !pl_xm_can(w & ~0x1000)) return 0;   /* T2v9: 0x1000 = crop_rec prepis jako vyber v menu (projde pl_lv_goto do crop_mood_play) */
    tx_w = w; tx_busy = 1; tx_ret = -99; tx_hz = -1; tx_ms = 0;
    if ((uint32_t)task_create("pl_xmode", 0x1a, 0x1000, tapi_xm_task, 0) < 0x10000u) { tx_busy = 0; pl_tfail++; return 0; }   /* RV1 (B2) */
    return 1;
}
static void tapi_lv_goto_stat(int *busy, int *ret, int *health, uint32_t *ms) { *busy = tx_busy; *ret = tx_ret; *health = tx_hz; *ms = tx_ms; }
static void tapi_sd_fix(void) { if (!pl_on) pl_sd_fix(); }   /* PB10: mimo sezeni; v sezeni to dela cteni B samo */
static void tapi_set_probe(const struct lvplay_tprobe *p) { pl_tprobe = p; }   /* v7 (UK9) */
static const struct lvplay_tapi lvplay_tapi_v1 = {
    .ver = LVPLAY_TAPI_VER, .set_tick = tapi_set_tick, .clips = tapi_clips, .clip = tapi_clip, .play = tapi_play,
    .goto_clip = tapi_goto_clip, .quit = tapi_quit, .stat = tapi_stat, .find = tapi_find, .lv_goto = tapi_lv_goto, .lv_goto_stat = tapi_lv_goto_stat, .sd_fix = tapi_sd_fix,
    .set_probe = tapi_set_probe,
};
const struct lvplay_tapi *lvplay_get_tapi(int ver) { return ver == LVPLAY_TAPI_VER ? &lvplay_tapi_v1 : 0; }   /* poradi initu modulu neni dane ⇒ bez podminky na lf (akce lf kontroluji) */

/* ── modul: pripojeni k lvfix, menu, klavesy ── */
/* PB11 (10.10., T3/T4 fx78: dev+0x50 = 1 uz 33 s po bootu pri sd_uhs 160 MHz ⇒ SD cteni vraci nuly, spanning „File create error“, logy nuly,
 * vypnuti nedobehne = dioda; bez pretaktovani / bez modulu vse ciste): HLIDAC ZAMKU — mimo sezeni a mimo REC odemknout (0x50 = 0, 0x4C = 1 ⇒
 * Canon pri dalsim pristupu SD_ReConfiguration pod svym mutexem, totez dela prehravac pri cteni B). Pocet v tapi sd_unlocks + PLWAIT. */
static void sd_watchdog(uint32_t now)
{
    if (pl_on || RECORDING || pl_pwr_ev) return;   /* PB12: po vypinaci nikdy (Canon pri zavirani karty muze 0x50 nastavit sam; nase 0x4C=1 = rekonfigurace uprostred vypinani) */
    uint32_t d = sd_dev(); if (!d || MEM(d + 0x50u) != 1u) return;
    pl_sd_fix(); sd_wd_n++; sd_wd_t = now;
    if (sd_wd_n <= 20u) { char t[64]; snprintf(t, sizeof(t), "PB11 SD zamek odemknut #%d t=%d", (int)sd_wd_n, (int)now); pl_wlog(t); }
}
/* GD3 (user 28.10.: „pri global draw ON, napr. pri nasem prehravaci nez se nastartuje, overlay tam problikava“): ML smycka kresli overlaye
 * (cropmarks, histogram, FC…) i behem prepnuti LV do rezimu klipu a navratu ⇒ po celou dobu aktivity prehravace overlaye VYP citacem jadra
 * idle_globaldraw_dis/en (get_global_draw ho respektuje, jako mlv_lite za REC); uvolnit 1,5 s po konci (LV se ustali). Jen promenna. */
extern void idle_globaldraw_dis(void);
extern void idle_globaldraw_en(void);
static void pl_gd_guard(uint32_t now)
{
    static int dis = 0; static uint32_t idle_t = 0;
    if (pl_req || pl_on || pl_xm_state || pl_xm_active || pl_xm_restore) { idle_t = 0; if (!dis) { idle_globaldraw_dis(); dis = 1; } return; }
    if (!dis) return;
    if (!idle_t) { idle_t = now | 1u; return; }
    if ((int32_t)(now - idle_t) >= 1500) { idle_globaldraw_en(); dis = 0; idle_t = 0; }
}
/* PC2 (user FX569: „obraz se ukaze az cca 1 s po tom, co zmizi Loading — at Loading konci az bude obraz pripraven, dynamicky, vsude pri vstupu do LV“):
 * odkryti NAVRATU az kdyz (a) rezim je pripraven — 1x3: FIRE zdravy (lf->healthy), 1x1: a1 zivy (lf->x5_geo ≠ 0 = a1 ON a ≥ 2 snimky), jinak (3x3 / nativ):
 * LV bezi — a (b) ZOBRAZENY buffer je zivy: ≥ 3 zmeny otisku (64 necache vzorku jako lvfix LVG2, adresa z 0x24758 / 0x2475C) od chvile, kdy (a) plati.
 * Pojistka 4 s od dokonceni navratu. Jen cteni; vzorkuje hlidac Loading (10 ms) i pl_tick (10×/s). */
static uint32_t img_la = 0, img_lh = 0;
static uint32_t img_disp(void) { const uint32_t p = MEM(0x24758u + (pl_ext() ? 4u : 0u)); return (p >= 0x1000u && p < 0x20000000u && !(p & 3u)) ? MEM(p + 4u) : 0u; }
static int img_mode_ok(void)
{
    if (!lf || !lv || LV_PAUSED || !display_is_on() || gui_menu_shown()) return 0;
    if (lf->fire_mode((uint32_t)shamem_read(0xC0F06804u))) return lf->healthy();   /* 1x3 FIRE */
    if (lv_dispsize == 5) return (&kryt_a1_tgt && !kryt_a1_tgt()) ? 1 : lf->x5_geo(0, 0) != 0;   /* 1x1 (a1); Centre (a1 se necili) ⇒ LV bezi (FX571 [M]: driv POJISTKA 3,5 s) */
    if (&kryt_og && kryt_og() == 1) return 0;   /* FX682 (user FX681: po navratu z PLAY do 5.8K ruzovy sum [M PLWAIT: odkryto 709 324, OG2 start ~712 900]): az 1. snimek z RAM */
    return 1;
}
static void img_tick(uint32_t now)
{
    if (pl_shut || pl_pwr_ev || !xs_on || pl_on) { img_n = 0; img_ok_t = 0; return; }
    if (!img_mode_ok()) { img_n = 0; img_ok_t = 0; img_la = 0; return; }
    if (!img_ok_t) img_ok_t = now | 1u;
    const uint32_t a = img_disp(); if (!a) return;
    const volatile uint32_t *q = (const volatile uint32_t *)((a & 0x1FFFFFFFu) | 0x40000000u);
    uint32_t h = 2166136261u; for (uint32_t i = 0; i < 64u; i++) h = (h ^ q[i * 977u]) * 16777619u;
    if (img_la && (a != img_la || h != img_lh) && img_n < 1000u) img_n++;
    img_la = a; img_lh = h;
}
static int img_ready(void) { return img_n >= 3u; }
static void cov_tick(uint32_t now)   /* PC1 z rl_task (10×/s): izolaci drzet; 1x1 predani lvfix s pojistkou; kryt bez vlastnika nikdy nenechat */
{
    if (pl_shut || pl_pwr_ev) return;
    cov_keep(); img_tick(now);   /* PC2 */
    if (cov_ho_t) {   /* lvfix a1c prevzal cernou (a1 jeste nezivy) ⇒ jeho; jinak po 800 ms odkryt sami */
        if (A1COVER()) { cov_ho_t = 0; cov_ho_lv++; }
        else if ((int32_t)(now - cov_ho_t) > 800) { cov_ho_t = 0; cov_ho_fb++; pl_lv_reveal(); }
    }
    if (cov_want && !xs_on && !pl_xs_style && !pl_on && !pl_req && !pl_xm_active && !pl_xm_restore && pl_xm_state == 0) {   /* napr. sezeni skoncilo pred odkrytim bez PB6 */
        bmp_fill(COLOR_EMPTY, 0, 0, 720, 480); cov_stop(); pl_lv_reveal(); cov_orph++; pl_wlog("PC1 kryt bez vlastnika ⇒ odkryto");
    }
}
static void pl_tick(uint32_t now) { if (pl_pwr_ev) return; pl_gd_guard(now);   /* GD3 */ cov_tick(now);   /* PC1 */ sd_watchdog(now); pl_step(now); pl_draw(now); pl_push_tick();   /* BPP1 */ if (pl_ttick) pl_ttick(now); }   /* PB12: po vypinaci nic (ani kresleni) */   /* z rl_task lvfix (10×/s); lvtest: tick testu */
static struct lvfix_client pl_client = {   /* .log az pl_mem_once */
    .tick = pl_tick, .release = pl_gui_release, .shutdown = pl_shutdown_now, .power = pl_power,   /* FX11, FX35 */
    .log_cap = PL_LOG_SZ, .log_len = &ser_sn, .log_flush = ser_flush,
};
static unsigned int lvplay_init(void)
{
    if (!is_camera("5D3", "1.2.3")) { printf("lvplay: only for 5D3 1.2.3 => disabled\n"); return 1; }   /* U0: dekoder / LV rezimy jen pro 5D3 1.2.3 */
    lf =&lvfix_get_api ? lvfix_get_api(LVFIX_API_VER) : 0;
    if (lf) { ps = lf->ps; lf->set_client(&pl_client); }
    else printf("lvplay: lvfix missing (or other API version) => player inactive\n");
    /* PLM1 (11.11., user v PROD: „1x3 MLV player na konci Debug vidim na vterinu, pak zmizi“): skryt uz pri registraci.
     * Skryvani v .update probehlo az pri 1. vykresleni (polozka probliknuta). ML inicializuje moduly abecedne
     * (src/module.c „sort modules“) ⇒ lvdbg (kit, lvfix_get_dbg ⇒ lvfix_dbgkit) je hotovy pred lvplay. */
    lvplay_menu[0].shidden = !PL_DBGKIT;
    menu_add("Debug", lvplay_menu, COUNT(lvplay_menu));   /* MNU2: z Movie, jen s debug kitem */
    {   /* PK1/FX360: 1 radek initu do BOOTFIX pri startu (lvfix pripojen, cas initu = osa startu); A/B prepinace PK1 odstraneny 07.11. */
        FILE *f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT");
        if (f) { char b[96]; int n = snprintf(b, sizeof(b), "PK1 lvplay | lvfix %s | t %d ms\n", lf ? "ok" : "chybi", (int)get_ms_clock());   /* FX360: cas initu (osa startu) */
                 FIO_WriteFile(f, b, n); FIO_CloseFile(f); }
    }
    return 0;
}

MODULE_CONFIGS_START()
    MODULE_CONFIG(pl_playbtn)   /* PL15 */
    MODULE_CONFIG(pl_hdmi)      /* PH1 */
    MODULE_CONFIG(pl_mute)      /* AU2 */
MODULE_CONFIGS_END()

MODULE_CBRS_START()
    MODULE_CBR(CBR_VSYNC_SETPARAM, pl_push_setparam, 0)   /* FX355: ISO push 12b klipu synchronne (evfSetParamInterrupt) */
    MODULE_CBR(CBR_KEYPRESS_RAW, pl_keypress_raw, 0)   /* AU3: PRED CBR_KEYPRESS (ten nepreklopene kody spolkne jako 0) */
    MODULE_CBR(CBR_KEYPRESS, pl_keypress, 0)   /* PL1 */
MODULE_CBRS_END()

MODULE_INFO_START()
    MODULE_INIT(lvplay_init)
    /* FX11: bez vlastniho deinit — ukonceni vola lvfix (cl->shutdown) jako PS2 */
MODULE_INFO_END()
