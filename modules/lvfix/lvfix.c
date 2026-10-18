/*
 * lvfix — SAMOSTATNY MODUL OPRAVY 1x3 NAHLEDU (2026-09-27), vyrobeny z cam_dump LVFIX3
 * (= FIRE B1527 lean: cela scena, ~23 fps, HW desqueeze, cerne pruhy) BEZ diagnostiky:
 *   - zadny zaznam konzole, zadny RAW dump (vyzkumne sondy cam_dump odstraneny 05.10.2026)
 *   - prepinac v menu Movie -> "1x3 LV fix"; OFF = pasivni (nativni asintes_orig)
 *   - pojistka: je-li nacten cam_dump (ma tutez opravu), lvfix se NEaktivuje (dvoji hooky)
 * Puvodni hlavicka cam_dump nize.
 *
 * cam_dump — minimalni PASIVNI ctecka LV pipeline pro 5D3.123
 *
 * Prepsano 2026-08-27 od nuly. Predchozi cam_dump mel 16 500 radku a ~1000 buildu
 * nanosu; tenhle ma pod 150 a NIC NEZAPISUJE do pipeline — jen cte MMIO shadow a RAM.
 * Jmeno modulu i jmena logu jsou zamerne stejna jako driv, aby navazujici skripty
 * (`analyze_run.sh`, pretahovani z karty) fungovaly beze zmeny.
 *
 * Vystup: ML/LOGS/pt0<DDHHMMSS>_READER.TXT — prepisuje se CELY kazdych 500 ms,
 * takze prezije i tvrde zatuhnuti (feedback_robustni_ctecka_misto_uzkych_karet).
 *
 * Sloupce (proc zrovna tyhle):
 *   req/app  = 0x01E8053C +0x28 / +0x2c — `lv_path_transition_busy()` je `req != app`
 *   mi1      = +0x10 — index rezimu: X1=1 · x5=5 · X10=6
 *   6804     = readout (3x3 = 0528011b · 1x3 = 0962011b · x5 = 056601eb)
 *   08184    = HIV okno V · 38024 = okno nahledu na RAW bufferu
 *   11394    = develop OUT · 1a00c = vstup resizeru
 *   11548/4C/5C = LESRSZ instance 4 (stav / pomer / rozmery)
 *   11ac8/CC = display resizer (v X1 bypass)
 *   3b054    = okno kompozitoru
 *   g0/g1    = g_config[0]/[1] (hradlo EEKO quadu)
 *
 * ⚠️ ML `snprintf` umi jen %d %x %08x %s — zadne %u ani sirky typu %-8d.
 */

#include <module.h>
#include <dryos.h>
#include <property.h>
#include <propvalues.h>
#include <bmp.h>
#include <mem.h>
#include <exmem.h>
#include <menu.h>
#include <config.h>
#include <vram.h>
#include "lvfix_api.h"   /* rozhrani pro lvplay (prehravac); task/ld_dots pomucky */
#include "lvfix_mode.h"  /* deskriptor rezimu nahledu (06.10. refaktor) */
#define LM (&lm_1x3_24)     /* krok 1: jediny rezim, konstantni ukazatel ⇒ gcc slozi na konstanty */

/* PL71 (04.10.): MERENI startu klipu — prvnich 24 STOPu kazdeho klipu (fl, rows, wait, okno STOP→START PRED snimkem) a LVR
 * zapsany JEDNIM FIO_WriteFile z nekesovaneho bufferu (PL70: logy vadnych klipu useknute hned za hlavickou). */
#define PM_N 24
static volatile uint32_t pm_n = 0, hd_lastwin = 0;
static uint32_t pm_f[PM_N], pm_w[PM_N];
static char *rl_buf = 0; static uint32_t rl_len = 0;
#define RL_BUF_SZ 65536u
static void rl_app(const void *p, int n) { if (!rl_buf || n <= 0) return; if (rl_len + (uint32_t)n > RL_BUF_SZ) n = (int)(RL_BUF_SZ - rl_len); memcpy(rl_buf + rl_len, p, n); rl_len += (uint32_t)n; }

/* PL68 (04.10.): OBNOVA FIRE PO NAHRAVANI. mlv_lite po kazdem klipu restartuje LV (cleanup: hack_liveview(1) + ResumeLiveView);
 * FIRE po startu LV nabehne nezdravy (BOOTFIX: develop ~6 celych sn./s) — pri zapnuti to opravuje boot screen reinitem, po REC nic
 * (watchdog v PL buildech VYP) ⇒ 2. klip se spanningem rozpadly (T1 04.10.: i bez OC SD). Po MLV_REC_EVENT_STOPPED zmerit zdravi
 * (stejne kriterium jako boot screen) a nezdravy FIRE reinitovat (lv_bounce). Vysledek do LVR klipu. */
static volatile uint32_t pr_state = 0, pr_t = 0, pr_cbr = 0, pr_n = 0, pr_bounce = 0, pr_full0 = 0, pr_rows0 = 0, pr_full1 = 0, pr_why = 0;
static volatile uint32_t pr_pyr0 = 0, pr_pyr1 = 0, pyr_watch_until = 0;   /* FX61: opakovani pyramidy za s pri 1. kontrole / po poslednim reinitu */
static volatile uint32_t rr_recend = 0;   /* PL83: cas konce posledniho REC (zamek „Please wait“) */
#include <raw.h>
/* LVFIX3 — PREPINAC V MENU (Overlay): LV fix 1x3 ON/OFF. OFF = vsechny hooky pasivni, te2 radky + okno histogramu
 * vraceny ⇒ nativni asintes_orig chovani (pro porovnani zaznamu). Zmena se plne projevi po restartu LV. */
static CONFIG_INT("lvfix.on39", lvfix_cfg, 1);   /* MOD39: novy klic ⇒ ON; PL35: konfigurace = lvfix_cfg */
static volatile int lvfix_hold = 0;   /* PL35: odklad FIRE po startu (obcasny pad hned po zapnuti — RscMgr Memory.c:568) */
/* PL79 (04.10.) — lvfix aktivni JEN kdyz crop_rec cili na 1x3 (crop_preset_index = efektivni preset Crop mood / Presets,
 * 1 = 1x3 5.7K). Zmereno (CMLV, user): restart LV z 1x3 do 3x3 s aktivnim lvfix ⇒ displej stoji (vram), s lvfix OFF
 * (rucne v menu) tentyz restart cisty. Takze zmena cile = presne to, co dela rucni „1x3 LV fix OFF“: lvfix_off_tick
 * vrati RAM zmeny, hooky jsou hradlovane lvfix_on, ctl_apply nearmuje (konec re-armu v nativu = 3x3 bez desqueeze).
 * Bez crop_rec (slaby symbol 0) = chovani jako driv. */
#define lvfix_on (lvfix_cfg && !lvfix_hold && lvfix_tgt13())
/* PL87 (04.10.) — PREHRAVAC v NATIVNIM 1080p (Crop mood 3x3 „1080p 3:2“ = crop_rec OFF, 6804 0x0528011B, lvfix_on 0).
 * HW cesta stejna jako 1x3 (dekod ⇒ DSUNPACK ⇒ Shrek IN-A ⇒ SSLT ⇒ develop ⇒ LCD), ale geometrie NENI z konstant 1x3 FIRE:
 * pad IN-A = nativni stin + 3 radky (stejny vztah jako 1x3: 0x08E50002 → 0x08E80002, 0x08E80000 → 0x08EB0000),
 * RD radku = H + 62 (1x3: 2280 + 62 = 2342), sady pyramidy A/B nauceny ze zprav developu pred testem (FIRE pool v nativu neni).
 * hw_nat = sezeni bezi v nativu; vsechny hodnoty 1x3 cesty zustavaji beze zmeny, kdyz hw_nat == 0. */
static volatile int pn_learn = 0;
static volatile uint32_t pn_80 = 0, pn_88 = 0, pn_90 = 0, pn_94 = 0;   /* nativni stin IN-A pred testem */
static volatile uint32_t pn_L0[2], pn_nL = 0, pn_span = 0;             /* adresy L0 sad A/B (zprava developu +0x1C) */
/* PL88: PL87 substituoval kazdy snimek (~4 pole) ⇒ strobo. V nativu Canon sady STRIDA (Shrek pise jednu, develop cte hotovou
 * z minuleho snimku) ⇒ substituce jen kdyz Shrek pise 2× po sobe tutez sadu (jako 1x3 FIRE). Denik po snimcich pro overeni. */
static volatile uint32_t pn_prev = 0, pn_same = 0, pn_chg = 0, pn_eq = 0;
#define PN_DN 96
static uint32_t pn_dt[PN_DN], pn_dv[PN_DN], pn_dx[PN_DN]; static volatile uint32_t pn_dn = 0;   /* t_us | typ<<31 (1 = zprava developu), hodnota, set|nsub<<8|same<<16 */
static inline void pn_d(uint32_t typ, uint32_t v, uint32_t x) { uint32_t i = pn_dn; if (i < PN_DN) { pn_dt[i] = ((uint32_t)get_us_clock() & 0x7FFFFFFFu) | (typ << 31); pn_dv[i] = v; pn_dx[i] = x; pn_dn = i + 1; } }
/* GL5 (05.10.) — GEOMETRIE HW CESTY podle rezimu LV sezeni prehravace (hw_geo; UI cast deskriptoru je v lvplay).
 * hg_13 = 1x3 FIRE (konstanty), hg_nat = nativ 1080p (stin IN-A + 3 radky, RD H + 62). Mimo sezeni hg_13 (= driv pl_nat 0);
 * rezim nastavuje lvplay pres API hw_mode. */
enum { LGP_80, LGP_88, LGP_94HI, LGR_80, LGR_88, LGR_90, LGR_94 };   /* pad IN-A (LGP_*) a navrat (LGR_*) */
#define PN_H() ((pn_94 >> 16) & 0x1FFFu)
struct hw_geo {
    int kind;                                          /* LVM_13 / LVM_NAT */
    uint32_t (*pad)(int k);                            /* hodnoty IN-A (LGP_* / LGR_*) */
    uint32_t (*rd_yb)(uint32_t yb);                    /* radku RD e2_hook (yb = 1x3 hodnota podle buildu) */
};
static uint32_t hg_13_pad(int k) { static const uint32_t v[7] = { 0x08E80002u, 0x00020130u, 0x08EB0000u, 0x08E50002u, 0x00020030u, 0u, 0x08E80000u }; return v[k]; }   /* FIRE hodnoty jako dosud */
static uint32_t hg_nat_pad(int k)   /* nativni stin + 3 radky (stejny vztah jako 1x3: 0x08E50002 → 0x08E80002, 0x08E80000 → 0x08EB0000) */
{
    switch (k) { case LGP_80: return pn_80 + 0x30000u; case LGP_88: return pn_88 | 0x100u; case LGP_94HI: return (PN_H() + 3u) << 16;
                 case LGR_80: return pn_80; case LGR_88: return pn_88; case LGR_90: return pn_90; default: return pn_94; }
}
static uint32_t hg_13_yb(uint32_t yb) { return yb; }
static uint32_t hg_nat_yb(uint32_t yb) { (void)yb; return PN_H() + 61u; }   /* PL87: H + 62 radku */
static const struct hw_geo hg_13 = { LVM_13, hg_13_pad, hg_13_yb }, hg_nat = { LVM_NAT, hg_nat_pad, hg_nat_yb };
/* ═══ X5A (FX152, 14.10.2026) — CESTA a1 v x5: HW cesta prehravace (TB = port 2 → IN-A) se zdrojem = CELY RAW snimek v RAM ═══
 * memory research_2026_10_14_3k3_nahled/R14 (okno 383D4/DC = souradnice RAW 1:1), R10 §2, FX149 [M stiny x5], FX151 (slw_x5).
 * [M FX149 stiny x5 2048] vstup IN-A 38024 = 0x05630357 = 3424 px × 1380 r. = CELY radek RAW (raw_info.pitch 5992 = 3424 × 14/8, ch4 xb 5992),
 * okno 383D4/DC (x 736..2828, y 554..1346) orezava UVNITR IN-A ⇒ zdroj z RAM = cely RAW od radku dy, rozteč 5992, IN-A/okno/SSLT/develop NATIVNI
 * (stejne jako prehravac 1x3: 38024 0x09050207 = 2080 × 2310, RD 2342 r. = vstup + 32, okno 383D4 0x001D0020 [M FX27]).
 * Pad IN-A = stin + 3 r. (38080 0x03150002 → 0x03180002 …, tentyz vztah jako 1x3/nativ). RD radku = vstup (38024 hi + 1) + 32 (jako 1x3).
 * [K ROM] STOP list x5 0xFF95FD6C = bitove tentyz obsah jako x1 0xFF95C360 (12 dvojic) ⇒ rollback na nem = tentyz bod jako PLAY2 v x1;
 * SSLT_DRV_Start/Stop FF344F84/FF344FE0 spolecne pro x1/x5 (5 volajicich LVx), latch C0F380F0 = 0 a C0F42000 = 1 jdou pres _EngDrvOut FF290C80
 * (emulace analysis_fx152/emu: stav 2D324 x5 2048, 0 assertu; p1 2 → 4 meni jen 38800=1 → 38808=1).
 * Vse runtime: x5a1_on = 0 mimo krok testeru ⇒ mimo test se nic nemeni. LVM_X5 jen lokalne (lvfix_api.h sdileny s lvplay beze zmeny). */
#define LVM_X5 3
static volatile uint32_t __attribute__((used, section(".data"))) x5a1_on = 0;      /* hradlo: krok testeru s HW cestou z RAM v x5 */
static volatile uint32_t __attribute__((used, section(".data"))) x5a1_dy = 0;      /* posun zdroje v radcich RAW (identita: 0) */
static volatile uint32_t __attribute__((used, section(".data"))) x5a1_rtop = 60;   /* DC2: radek RAW pro radek 0 okna (sudy = faze jako okno y1 554) */
static volatile uint32_t __attribute__((used, section(".data"))) x5a1_cnt = 0;     /* pasivni citac udalosti engio/STOP (jen za okna testeru) */
static volatile uint32_t x5a1_wt = 2048u;   /* FX160: cilova sirka kroku a1 (2048 / 1632) */
static volatile uint32_t x5a1_xb = 0, x5a1_rows = 0, x5a1_step = 1, x5a1_stop = 0, x5a1_stops = 0, x5a1_rd_ok = 0, x5a1_rd_bad = 0, x5a1_src = 0, x5a1_span = 0;
static volatile int32_t x5a1_r0 = 0;
static volatile uint32_t x5s_n[4], x5s_rn = 0; static uint32_t x5s_ring[32];   /* udalosti: 0 latch C0F380F0=0, 1 SSLT start, 2 SSLT stop, 3 STOP list x5 */
static inline void x5s_ev(uint32_t k) { x5s_n[k]++; uint32_t i = x5s_rn; if (i < 32u) { x5s_ring[i] = (k << 28) | ((uint32_t)get_us_clock() & 0x0FFFFFFFu); x5s_rn = i + 1u; } }
static uint32_t hg_x5_yb(uint32_t yb) { (void)yb; return x5a1_rows ? x5a1_rows - 1u : 0u; }
static const struct hw_geo hg_x5 = { LVM_X5, hg_nat_pad, hg_x5_yb };
static const struct hw_geo * volatile hg = &hg_13;
#define hw_nat (hg->kind == LVM_NAT)
#define PL_HW_ON (lvfix_on || hw_nat || x5a1_on)
static volatile uint32_t x5r_on = 0, x5r_l5 = 0, x5r_n1 = 0, x5r_n5 = 0, x5r_nall = 0;   /* X5R (FX149): pasivni citac STOP listu — viz sw_stop_wait */
/* X5Q (FX150R): ply_hook (zprava developu snimku n) jen zaznamena adresy urovni + citac + cas a pri x5g_arm == 2 probudi ulohu testeru (zadny zapis) */
static volatile uint32_t x5g_arm = 0, x5g_fc = 0, x5g_t = 0, x5g_got = 0, x5g_mm[4];
static void *x5g_sem = 0;
static inline uint32_t tb_80(void)   { return hg->pad(LGP_80); }      /* pad IN-A (H) */
static inline uint32_t tb_88(void)   { return hg->pad(LGP_88); }
static inline uint32_t tb_94hi(void) { return hg->pad(LGP_94HI); }    /* H + 3 */
static inline uint32_t tbr_80(void)  { return hg->pad(LGR_80); }      /* navrat */
static inline uint32_t tbr_88(void)  { return hg->pad(LGR_88); }
static inline uint32_t tbr_90(void)  { return hg->pad(LGR_90); }
static inline uint32_t tbr_94(void)  { return hg->pad(LGR_94); }
/* R169 (03.10.) — FIRE i pro 1x3 s pomerem (2.39/2.35/16:9) 24p: crop_rec pise 6804 = 0x093A011B (readout 2362 r.,
 * sirka stejna 0x11B = 2080 px, Timer B stejny 0xA27) a HEAD3 713C = 0x93A. Sada FIRE (08184 2309, SSLT 2272, DEV 2266,
 * HEAD3 0x930) lezi cela pod 2362 ⇒ beze zmeny. 25p (0x08D6/0x08F8, 2262/2296 r.) NE — 08184 2309 je nad readoutem. */
#define IS13V(v)  lm_is(LM, (uint32_t)(v))
#include <patch.h>
#include <notify_box.h>
#include <beep.h>
#include <lens.h>
#include <edmac.h>                     /* B1406: edmac_get_info() parsuje deskriptor */
extern uint32_t edmac_get_base(uint32_t channel);
static volatile int lvfix_blocked = 0;   /* 1 = nacten cam_dump ⇒ lvfix neaktivni */

/* ═══ DBG (08.10.) — LADICI PREPINACE (user: debug menu za modulem, release/debug). Hodnoty nastavuje JEN modul lvdbg
 * (menu Debug → „1x3 debug“, lvfix_dbg.h). Bez lvdbg = RELEASE: vse 0 ⇒ zadne logy/vypisy na kartu, hlidace ani OSD. */
#include "lvfix_dbg.h"
enum { DBG_LOG, DBG_LCDDUMP, DBG_SHREK, DBG_LAT, DBG_TASKS, DBG_FIRE, DBG_SMOOTH, DBG_FREEZE, DBG_M0, DBG_RECLOG, DBG_CARDGRD, DBG_OSD, DBG_N };
static int dbg_v[DBG_N];
#define DBG(i) (dbg_v[(i)])
/* CL1 (11.10.2026, user: „vycisti, odloz a rovnou vypni“ — 2 dny na lagu, ktery jsme si vyrobili sami): ciste MERICI bloky (ROM hacky FX65/FX66
 * HeadError/DeadLine, cteni FX36/FX38/FX39/FX41b/FX42/FX44/LAT v okne STOP, FX69 otisk stinu, FX72 souhrn, logy FX36/39/41b/42/44/48/63/65/66, TASKS)
 * jsou pod LVFIX_DIAG — vychozi 0 = neprekladaji se (uvolni 3 sloty patchu, ~10 nekeš. cteni v okne STOP). Nic se nemaze; -DLVFIX_DIAG=1 vrati.
 * Funkcni zasahy, zdravi FIRE (FX37 s13 = kriterium pyr_bad_s), KONFIG, M0, Card guard a REC log (LVR) zustavaji. lvdbg „Shrek hang guard“
 * a „Frame latency guard“ pri LVFIX_DIAG 0 nic nedelaji. */
#ifndef LVFIX_DIAG
#define LVFIX_DIAG 0
#endif

/* CL2 (05.10.) — POJISTKA ZAPISU NA KARTU pro cely lvfix. PL67 (04.10.): nas FIO zapis soubezne s mlv_lite (CF+SD) ⇒ „busy“,
 * REC nejde zastavit ani vypnout ⇒ baterka. CL1 brana: v 1x3 2/3 starty REC presne takhle; uvodni obrazovka (bs) pri strop 15 s
 * zapisovala BOOTFIX i za REC (bs_regs_log/be_dump bez hradla). Misto hradla v kazde funkci: kazde vytvoreni souboru lvfix jde
 * pres fio_ok() — za REC a 6 s po stisku klavesy zaznamu (PREPARING, mlv_lite zaklada soubory) se NEzapise nic, jen se pocita. */
static volatile uint32_t hm_kt = 0;           /* cas posledniho stisku klavesy zaznamu (LV/REC), viz hm_key() */
static volatile uint32_t r0_hold = 0;         /* R0 (REC 1x1): od PREPARING mlv_lite do STOPPED — a1 dole, lvfix nic nezapisuje (viz r0_rec_cbr) */
static volatile int r0_en = 1;                /* R0 paka: 0 = REC v 1x1 blokovany jako FX213 */
static volatile uint32_t r0_cbr = 0;          /* R0: callback PREPARING/STOPPED registrovan */
extern WEAK_FUNC(ret_0) int mlvl_rec_cf(void);                    /* R0: mlv_lite zapisuje na CF (samotnou nebo spanning CF+SD), ne jen na SD */
extern volatile uint32_t __attribute__((weak)) mlvl_a38[16];      /* FX232 R5-0: mlv_lite 1. neshoda VIDF frameNumber (ASSERT 3803) */
extern volatile uint32_t __attribute__((weak)) mlvl_tc[16];       /* R0: mlv_lite T_c (cas lossless komprese) — popis u mlvl_tc_note */
static volatile uint32_t fio_blk = 0, fio_blk_rec = 0;
static volatile uint32_t fx_pwr_ev;   /* FX35: 1. GUI udalost vypinace (95/91/89); definice u fx_pwr_hook */
static int fio_ok(void)
{
    if (ml_shutdown_requested) { fio_blk++; return 0; }   /* FX9 (#13): pri vypinani NIC na kartu (dioda / smycka vypinani, user 06.10.) */
    if (fx_pwr_ev) { fio_blk++; return 0; }                /* FX77 (10.10.): po 1. udalosti vypinace uz NIC — ml_shutdown_requested prijde az ~2 s po ni */
    if (RECORDING) { fio_blk++; fio_blk_rec++; return 0; }
    if (r0_hold) { fio_blk++; return 0; }   /* R0: PREPARING..STOPPED klipu 1x1 (mlv_lite zaklada / dopisuje soubory) */
    if (hm_kt && (uint32_t)get_ms_clock() - hm_kt < 6000u) { fio_blk++; return 0; }
    return 1;
}
/* DBG: kazdy soubor lvfix = diagnostika ⇒ jen s „Log to card“ (lvdbg). api->fio_ok pro lvplay (index, nahledy) zustava bez DBG. */
/* FX77 (10.10., chkdsk SD: exFAT poskozeny — duplicitni \ML\SETTINGS, vadna bitmapa; FIOGRD: lvfix_rlog psal BOOTFIX 290 ms PO vypinaci v kazdem behu):
 * ZADNY zapis na kartu po 1. udalosti vypinace — fio_ok() vyse (fx_pwr_ev); vsechna mista v lvfix jdou pres makra FIO_CreateFile* ⇒ fio_create/fio_append
 * nize. Vyjimky jen s DBG „Card guard“: FIOGRD (FX49) a VYPHANG (FX68) pisi v okne vypinani zamerne (diagnostika diody) ⇒ (FIO_CreateFileOrAppend)() mimo makro. */
static FILE *fio_create(const char *p)        { return (DBG(DBG_LOG) && fio_ok()) ? FIO_CreateFile(p) : 0; }
static FILE *fio_append(const char *p)        { return (DBG(DBG_LOG) && fio_ok()) ? FIO_CreateFileOrAppend(p) : 0; }
#define FIO_CreateFile(p)         fio_create(p)
#define FIO_CreateFileOrAppend(p) fio_append(p)

/* CL6 (05.10.) — POCET ULOH DryOS. CL5: prehravac „cannot start player tasks (5)“ = tabulka uloh PLNA (104/104, ML 24 / Canon 80),
 * prehravac potrebuje 4. Roste pocet s REC (unik), nebo je plna od startu? ⇒ pocet v BOOTFIX (konec uvodni obrazovky), v hlavicce
 * kazdeho LVR a pri startu prehravace. struct = task_attr_str (src/tasks.h), jen cteni. */
/* tattr_t, task_is_ml, tasks_count: lvfix_api.h (i pro lvplay) */

/* ══ B1306 — ZIVY LV BUFFER (oprava cele tridy mereni) ════════════════════════
 * Dosud se cetl GLOBAL `vram_lv.vram` primo. Jenze ten plni az `get_yuv422_vram()`
 * (src/vram.c:509) a cam_dump ji NIKDY nevolal ⇒ struktura drzela hodnotu, kterou
 * do ni zapsal nekdo jiny, naposledy kdovi kdy. V bezich to bylo porad
 * `0x0715E000` = CACHEABLE(YUV422_LV_BUFFER_1), jenze LV je na 5D3
 * **QUAD-bufferovane** (`YUV422_LV_BUFFER_1..4`, platform/5D3.123/consts.h:42)
 * a zobrazovany buffer urcuje `YUV422_LV_BUFFER_DISPLAY_ADDR` ⇒ hasovali jsme
 * a dumpovali JEDEN PEVNY buffer, do ktereho Canon zrovna nemusi zapisovat.
 * ⇒ „hash konstantni", „obraz zamrzl", „dva dumpy bajtove shodne" i nativni
 * baseline B1302 muze byt TOHLE, ne chovani kamery.
 * ⇒ [[feedback_chg_age_neni_ukazatel_zivosti]] — u kazdeho ukazatele se ptat,
 *    co jineho ho muze menit; tady to bylo „co jineho ho muze NEMENIT".
 * Ted se pred kazdym ctenim vezme AKTUALNE ZOBRAZOVANY buffer. */

/* ===== RAMPA 1 — zvednuti okna nahledu u ZDROJE ==============================
 * Paka: `param_1[+0x1c]` na vstupu `FUN_00344BD0` (SSLT dispatcher), PRED jeho
 * `memcpy(0x000567C8, param_1, 0x11c)`. Nativne **1280**.
 * Retez (odvozen 2026-08-27 z Ghidry, overen na cistem baseline):
 *     +0x1c=1280 -> FUN_0050AAFC: p[8] = 1280 + 38 = 1318
 *                -> FUN_0050A688: out[0x14] = 1317
 *                -> C0F38024 = 0x05250207     <- ZMERENO nativne
 * Senzor v 1x3 dava 2402 radku, okno bere 1318 => ~45 % spodku pada pod stul.
 *
 * PROC NAHORU: B85 (2026-07-03) tuhle paku uz testoval, ale **dolu** (1280->1170):
 * DRZELA, dosahla displeje, BEZ freeze — jen tearing dole (out < okno kompozitoru).
 * Nahoru ji nikdy nikdo nezkusil, a Bilal vysku VZDY ZVYSUJE.
 *
 * PREDIKCE (zapsana PRED testem):
 *   +0x1c = 1440  ->  p[8] = 1478  ->  C0F38024 = 0x05C50207  (hi16 = 1477 = 0x5C5)
 *   `C0F08184` mozna NENASLEDUJE (B1111: nejsou to proste zrcadla)
 *   `C0F3B054` zustane 0x4ff0777 (1280) => mozny tearing/stale pas, jako u B85 opacne
 *   Freeze NEcekam — pака je v opacnem smeru prokazane bezpecna. Kdyz prijde,
 *   je poprve verohodny, protoze zaklad je cisty.
 * ============================================================================= */
#define SSLT_HOOK_ADDR 0xFF344BD0
#define SSLT_HOOK_ORIG 0xE92D5FFF        /* stmdb sp!,{r0-r12,lr} */
/* ===== R009 — SLADENA SADA, OBE VETVE ROVINY NARAZ =========================
 * Rovina 1317 ma DVA nezavisle zdroje (nalez 2026-08-27):
 *   A) ROM pair-list 0xFF95BCD0:  C0F08184 · C0F37A70 · C0F37AD0 · C0F37B8C
 *   B) SSLT struct +0x1c (RAM):   -> C0F38024 · C0F383DC
 * Kazdy nas dosavadni pokus zvedl jen JEDNU:
 *   R001 jen B (+0x1c=1440)  -> registr dosedl, obraz BEZ ZMENY
 *   R008 jen A (08184=2117)  -> registr dosedl, rev=0, obraz ZMRZL
 * Obe naraz NIKDY. Tohle je ta prvni cela sada.
 *
 * Cil N = 1478 radku (nativ 1318, tedy +12 %). Proc zrovna 1478: je to hodnota,
 * o ktere z R001 VIME, ze ji vetev B unese a obraz u ni bezi 31 s zive.
 *     SSLT +0x1c = N - 38 = 1440
 *     C0F08184   = N - 1  = 1477 = 0x5C5
 *     C0F37A70/37AD0/37B8C = ((N-1)<<16) | 0x207 = 0x05C50207
 * Nizka hodnota je zamer: overit KOHERENCI, ne dosahnout FOV.
 *
 * Buffer neni prekazka: HD buffer pise EDMAC C0F04A00 a Canon ho jinde
 * programuje az na 3840x2881 B = 11,1 MB; nas cil pri plne vysce je 8,72 MB.
 * Nove sloupce `hdadr`/`hdsz` to zmeri primo.
 * ========================================================================== */
/* B1498 — VYSKA DEVELOPU JEDNIM CISLEM. B1497 DM: pyramida SSLT (SHREK) dopise
 * 0,2–0,5 ms PO startu dalsiho snimku ⇒ NotifyHeadErrorCBR ⇒ kazdy 2. snimek pryc.
 * 2352 -> 2256 radku SSLT = konec pyramidy ~1,5 ms driv (62 r/ms), FOV -4 %.
 * Odvozeno jako nativ: SSLT = ceil16(DEV_V+6), 08184 = SSLT+37, Preview_V = DEV_V+4. */
/* B1510: hypoteza PARITA PYRAMIDY — SSLT 2256 ⇒ L4 = 2256/16 = 141 (LICHE), nativ 1280 ⇒ 80,
 * drive 2352 ⇒ 147 (liche) ⇒ posledni radek L4 ceka na par z dalsiho snimku (Shrek done vzdy
 * r. ~15 dalsiho snimku, nezavisle na vysce). SSLT dělitelne 32 ⇒ 2272 (L4 = 142). */
#define DEV_V          (LM->dev_v)   /* = 2266, B1514: STROP — 2336 DeadLine 96 pct (B1511), 2304 DeadLine 51 pct (B1513), 2272 ~4 pct */
#define FAST_HOOKS     1              /* B1504: rychle hooky (rov/engio/edo) */
#define DSQ_NUM        (LM->dsq_num)  /* 16; B1520: desqueeze LCD (bylo 16/39 = 464 r.) */
#define DSQ_DEN        (LM->dsq_den)  /* 64; B1524: 16/32 (0,5 — bezpecne pasmo; 16/39 OK, 16/64+16/63 = stall) */
#define DSQ_DECIM      (LM->dsq_decim) /* 1; B1524: te2 +0x34 V decimace: 1 = /2 (nativ), 3 = /4 (B1474 /4·32/39 = 480 r. zil) */
#define DSQ_DIV        (LM->dsq_div)  /* 2; delitel odpovidajici DSQ_DECIM (1->2, 3->4) */
#define SSLT_SH_V      lm_sslt(LM)    /* = ceil32(DEV_V+6) = 2272 = 71*32 (L4 142) */
static uint32_t __attribute__((aligned(32))) sslt_sh[0x120 / 4];
static volatile uint32_t sslt_sh_n = 0;
#define SSL_N 8
static uint32_t ssl_t[SSL_N], ssl_68[SSL_N], ssl_ds[SSL_N], ssl_src[SSL_N], ssl_w[SSL_N][24];
static volatile uint32_t ssl_n = 0;

extern int __attribute__((weak)) crop_preset_index;   /* orig crop_rec: 1 = 1x3 */
extern int __attribute__((weak)) crop_lv_target;   /* PL81: rezim, ktery crop_rec v LV skutecne aplikuje (CM19) */
static inline int lvfix_tgt13(void)   /* PL79/PL81: aktivni jen pri 1x3; cil = aplikovany rezim (prepne se za zhasnutym displejem) */
{
    /* PL82: aktivni, kdyz 1x3 BEZI (crop_lv_target) NEBO je VYBRANE (crop_preset_index). Zapnout hned pri vyberu: priprava
     * (Hiv-V tabulka 1x/s, armovani, te2) v zivem nativu je bezpecna a potrebuje cas — PL81 (jen crop_lv_target) zapinal
     * 300 ms pred restartem ⇒ po bootu ve 3x3 FIRE nabehl polovicaty ⇒ rozsypany obraz, MENU ⇒ ERR70 Memory.c:568.
     * Vypnout az pri aplikaci (crop_lv_target) ⇒ 1x3 -> 3x3 bez sumu pod menu (PL81). */
    /* FX1 (06.10., TODO #21): FIRE sada je jen pro 1080p. crop_rec aplikuje 1x3 i v Canon 720p (is_supported_mode: 1080p || 720p)
     * ⇒ preset 1x3 + video 1280x720 + lvfix ⇒ LV zamrzne pri kazdem startu (jen baterka). Mimo 1080p video lvfix NIC. */
    if (video_mode_resolution != 0) return 0;   /* jen load+cmp: tgt13 je inline v REC hacich (rov/engio) */
    if (!&crop_preset_index) return 1;
    if (crop_preset_index == 1) return 1;
    return &crop_lv_target && crop_lv_target == 1;
}

/* ═══ X5T1 (11.10.2026) — 3.3K (x5): SIRSI DEVELOP NAHLEDU, krok k CELEMU zaberu (memory research_2026_10_11_x5_sirka/W_SET.md) ═══
 * crop_rec Crop mood 1x1 → „X5T1 preview width“: crop_x5_w_req (volba) / crop_x5_w (aplikovano pred restartem LV). Koherentni sada pri initu:
 *   SSLT stin S (0xFF9600BC) +0x14 = W+16 a master cfg (0xFF960060) +0x20/+0x3C = W+44 — Canon z nich odvodi 38070/78/7C/80/84/94/A0/A4,
 *   42014/4C/194 a pyramidu SSLT (W_SET §1, R11); okno 383D4/DC (W+44, stred 1784) pise crop_rec; 38024 uz cte celou sirku (0x357);
 *   slot SSDEV x5 (word0 5) H pole +0x13C/+0x150/+0x15C/+0x170/+0x1E4 = W, pyramida H pulenim (= x1 slot k1 pri W 1904), +0x178 lo = W/2+8;
 *   te2 radky x5 (LCD 720x480, klic 1152/768/5:8) ⇒ W, H ÷2·90/119, V ÷2·3/4 ⇒ 720x288, platno inst2 1/1; okno histogramu 0,0,720,287.
 *   Develop 1904x768x2 = 2,9 MB < 0x4A2000; pyramida L0 1904x784 < VBT sel 7 0x500000 (x1 nativ 1904x1280) ⇒ bez relokace.
 * Hradlo x5_act(): aplikovana sirka == sirka zapsana do te2 (jinak NIC — napr. po zapnuti). Mimo 3.3K / nativ = beze zmeny. */
extern int __attribute__((weak)) crop_x5_w;
extern int __attribute__((weak)) crop_x5_w_req;
extern int __attribute__((weak)) crop_cm_norec;   /* FX191 */
/* DIS1 (crop_rec, memory research_2026_10_16_dualiso_kompat): dual ISO — volby + citace jen pro log (cteni) */
extern int __attribute__((weak)) crop_diso_lv, crop_diso_tb, crop_diso_3x3, crop_diso_seen, crop_diso_c0, crop_diso_prep, crop_diso_n1, crop_diso_nd, crop_diso_nk, crop_diso_tbn, crop_diso_tbv, crop_diso_tbnat, crop_diso_hkn;
#define DIS_RD(x) (&(x) ? (int)(x) : -1)
extern volatile int __attribute__((weak)) mlvl_rx, mlvl_ry, mlvl_sx, mlvl_sy;   /* FX193: mlv_lite res_x/res_y/skip_x/skip_y (pasivni export) — kontrola ramovani v logu */
static volatile uint32_t x5t_w = 0;   /* sirka, pro kterou jsou te2 radky prepsane */
volatile uint32_t lvfix_te2w = 0;     /* FX178: zrcadlo x5t_w pro crop_rec (prechod do nativniho 5× ceka na te2 nativ) */
/* FX193 PRESNE NAHLEDY (user 16.10. odpoledne: „oprav nahledy at jsou presne k zobrazeni“; feedback_nahled_rameckem_odpovida_zaznamu): LCD orez te2 na PRESNY obdelnik
 * zaznamu mlv_lite (33K x5: sloupce 152 + (3264 − w)/2, radky 60 + (1836 − h)/2, focus box delta 0 = „centered zoom mode“ shoot.c). Orez +0x20 x0 / +0x24 y0 / +0x28 w / +0x2C h
 * = nativni orezovy blok LCD cesty x5 (C0F11930 = y0<<16|x0, C0F11934 = y1<<16|x1 [E]), H decim + frakce na 720 px, V frakce stejnym meritkem na RAW radek ⇒ 2.39/2.35 letterbox
 * (pruhy x5_bars_fill), 3K/2.8K/2.5K jen sirka zaznamu. Klic = sada × sirka × vyska zaznamu (crop_rec crop_x5_rec_req = w<<16 | h; 0 = beze zmeny = FX192).
 * Tabulka /ml_5d/analysis_presne_nahledy/gen_presne.py: 25 radku, emulace LCD retezce 0 assertu, vystup 720, vyska = out. SSLT/pyramida/develop/RD BEZE ZMENY. */
typedef struct { uint16_t set, w, h, x0, y0, cw, ch; uint8_t hd, hn, hdn, vd, vn, vdn; uint16_t out; } x5rc_t;
static const x5rc_t x5rc_tab[] = {
    { 1635u, 3264u, 1366u,    0u,   76u, 1632u,  456u, 1u,  15u,  17u, 0u,   2u,   3u, 304u },   /* 3.3K 2.39: RAW 160..3423 × 294..1661, zaznam 152..3415 × 294..1659 [E 0 assertu, 720×304] */
    { 1639u, 3264u, 1366u,    0u,   76u, 3264u,  456u, 3u,  15u,  17u, 0u,   2u,   3u, 304u },   /* 3.3K 2.39: RAW 142..3405 × 294..1661, zaznam 152..3415 × 294..1659 [E 0 assertu, 720×304] */
    { 1635u, 3264u, 1388u,    0u,   73u, 1632u,  462u, 1u,  15u,  17u, 0u,   2u,   3u, 308u },   /* 3.3K 2.35: RAW 160..3423 × 285..1670, zaznam 152..3415 × 284..1671 [E 0 assertu, 720×308] */
    { 1639u, 3264u, 1388u,    0u,   73u, 3264u,  462u, 3u,  15u,  17u, 0u,   2u,   3u, 308u },   /* 3.3K 2.35: RAW 142..3405 × 285..1670, zaznam 152..3415 × 284..1671 [E 0 assertu, 720×308] */
    { 1635u, 3072u, 1728u,   44u,   16u, 1536u,  576u, 1u,  15u,  16u, 0u,  45u,  64u, 405u },   /* 3K 16:9: RAW 248..3319 × 114..1841, zaznam 248..3319 × 114..1841 [E 0 assertu, 720×405] */
    { 1639u, 3072u, 1728u,  106u,   16u, 3072u,  576u, 3u,  15u,  16u, 0u,  45u,  64u, 405u },   /* 3K 16:9: RAW 248..3319 × 114..1841, zaznam 248..3319 × 114..1841 [E 0 assertu, 720×405] */
    { 1635u, 3072u, 1286u,   44u,   90u, 1536u,  428u, 1u,  15u,  16u, 0u,  45u,  64u, 300u },   /* 3K 2.39: RAW 248..3319 × 336..1619, zaznam 248..3319 × 334..1619 [E 0 assertu, 720×300] */
    { 1639u, 3072u, 1286u,  106u,   90u, 3072u,  428u, 3u,  15u,  16u, 0u,  45u,  64u, 300u },   /* 3K 2.39: RAW 248..3319 × 336..1619, zaznam 248..3319 × 334..1619 [E 0 assertu, 720×300] */
    { 1635u, 3072u, 1308u,   44u,   86u, 1536u,  436u, 1u,  15u,  16u, 0u,  45u,  64u, 306u },   /* 3K 2.35: RAW 248..3319 × 324..1631, zaznam 248..3319 × 324..1631 [E 0 assertu, 720×306] */
    { 1639u, 3072u, 1308u,  106u,   86u, 3072u,  436u, 3u,  15u,  16u, 0u,  45u,  64u, 306u },   /* 3K 2.35: RAW 248..3319 × 324..1631, zaznam 248..3319 × 324..1631 [E 0 assertu, 720×306] */
    { 1635u, 2880u, 1620u,   92u,   34u, 1440u,  540u, 0u,   2u,   4u, 0u,   3u,   4u, 405u },   /* 2.8K 16:9: RAW 344..3223 × 168..1787, zaznam 344..3223 × 168..1787 [E 0 assertu, 720×405] */
    { 1639u, 2880u, 1620u,  202u,   34u, 2880u,  540u, 1u,   2u,   4u, 0u,   3u,   4u, 405u },   /* 2.8K 16:9: RAW 344..3223 × 168..1787, zaznam 344..3223 × 168..1787 [E 0 assertu, 720×405] */
    { 1635u, 2880u, 1206u,   92u,  103u, 1440u,  402u, 0u,   2u,   4u, 0u,   3u,   4u, 301u },   /* 2.8K 2.39: RAW 344..3223 × 375..1580, zaznam 344..3223 × 374..1579 [E 0 assertu, 720×301] */
    { 1639u, 2880u, 1206u,  202u,  103u, 2880u,  402u, 1u,   2u,   4u, 0u,   3u,   4u, 301u },   /* 2.8K 2.39: RAW 344..3223 × 375..1580, zaznam 344..3223 × 374..1579 [E 0 assertu, 720×301] */
    { 1635u, 2880u, 1226u,   92u,  100u, 1440u,  408u, 0u,   2u,   4u, 0u,   3u,   4u, 306u },   /* 2.8K 2.35: RAW 344..3223 × 366..1589, zaznam 344..3223 × 364..1589 [E 0 assertu, 720×306] */
    { 1639u, 2880u, 1226u,  202u,  100u, 2880u,  408u, 1u,   2u,   4u, 0u,   3u,   4u, 306u },   /* 2.8K 2.35: RAW 344..3223 × 366..1589, zaznam 344..3223 × 364..1589 [E 0 assertu, 720×306] */
    { 1635u, 2560u, 1440u,  172u,   64u, 1280u,  480u, 0u,   9u,  16u, 0u,  27u,  32u, 405u },   /* 2.5K 16:9: RAW 504..3063 × 258..1697, zaznam 504..3063 × 258..1697 [E 0 assertu, 720×405] */
    { 1639u, 2560u, 1440u,  362u,   64u, 2560u,  480u, 1u,   9u,  16u, 0u,  27u,  32u, 405u },   /* 2.5K 16:9: RAW 504..3063 × 258..1697, zaznam 504..3063 × 258..1697 [E 0 assertu, 720×405] */
    { 1635u, 2560u, 1072u,  172u,  126u, 1280u,  356u, 0u,   9u,  16u, 0u,  27u,  32u, 300u },   /* 2.5K 2.39: RAW 504..3063 × 444..1511, zaznam 504..3063 × 442..1513 [E 0 assertu, 720×300] */
    { 1639u, 2560u, 1072u,  362u,  126u, 2560u,  356u, 1u,   9u,  16u, 0u,  27u,  32u, 300u },   /* 2.5K 2.39: RAW 504..3063 × 444..1511, zaznam 504..3063 × 442..1513 [E 0 assertu, 720×300] */
    { 1637u, 2560u, 1072u,    0u,   14u, 2032u,  356u, 1u,  90u, 127u, 0u,  31u,  32u, 344u },   /* 2.5K 2.39: RAW 766..2797 × 444..1511, zaznam 504..3063 × 442..1513 [E 0 assertu, 720×344] */
    { 1635u, 2560u, 1090u,  172u,  122u, 1280u,  364u, 0u,   9u,  16u, 0u,  27u,  32u, 307u },   /* 2.5K 2.35: RAW 504..3063 × 432..1523, zaznam 504..3063 × 432..1521 [E 0 assertu, 720×307] */
    { 1639u, 2560u, 1090u,  362u,  122u, 2560u,  364u, 1u,   9u,  16u, 0u,  27u,  32u, 307u },   /* 2.5K 2.35: RAW 504..3063 × 432..1523, zaznam 504..3063 × 432..1521 [E 0 assertu, 720×307] */
    { 1637u, 2560u, 1090u,    0u,   10u, 2032u,  364u, 1u,  90u, 127u, 0u,  31u,  32u, 352u },   /* 2.5K 2.35: RAW 766..2797 × 432..1523, zaznam 504..3063 × 432..1521 [E 0 assertu, 720×352] */
    { 1641u, 1920u, 1080u,   58u,   44u, 1920u, 1080u, 1u,   3u,   4u, 1u,   3u,   4u, 405u },   /* 2K 16:9: RAW 824..2743 × 438..1517, zaznam 824..2743 × 438..1517 [E 0 assertu, 720×405] */
    /* CZ1 3.5K (CENTER_Z, sada 1795, DEV 1792×576 ↔ RAW 152 + 2c, 60 + 3r [O r0 −75]; analysis_35k/emu_lcd_35k_crop.py): H ÷2·9/11, V 27/44 = 3·720/3520 (ctvercovy pixel) */
    /* CZ11: crop_rec cte ve 3.5K Fast/Full 1730 r. (crop_cz_cut 60) ⇒ max zaznam 1670 r. ⇒ zaznam 2.39 r. 158..1629, 2.35 r. 146..1643 ⇒ y0 43 → 33, 39 → 29 [E emu 0 assertu, 720×300/305] */
    { 1795u, 3520u, 1472u,   16u,   33u, 1760u,  490u, 1u,   9u,  11u, 0u,  27u,  44u, 300u },   /* 3.5K 2.39: RAW 184..3703 × 159..1628, zaznam 184..3703 × 158..1629 [E 0 assertu, 720×300] */
    { 1795u, 3520u, 1498u,   16u,   29u, 1760u,  498u, 1u,   9u,  11u, 0u,  27u,  44u, 305u },   /* 3.5K 2.35: RAW 184..3703 × 147..1640, zaznam 184..3703 × 146..1643 [E 0 assertu, 720×305] */
    /* CZ3 3.5K Full (sada 1799, LCD 3584 × 576 ↔ RAW 138 + c, 60 + 3r [O]; analysis_35k/emu_lcd_35k_full.py): H ÷4·9/11, V 27/44 */
    { 1799u, 3520u, 1472u,   46u,   33u, 3520u,  490u, 3u,   9u,  11u, 0u,  27u,  44u, 300u },   /* 3.5K 2.39 (CZ11): RAW 184..3703 × 159..1628 [E 0 assertu, 720×300] */
    { 1799u, 3520u, 1498u,   46u,   29u, 3520u,  498u, 3u,   9u,  11u, 0u,  27u,  44u, 305u },   /* 3.5K 2.35 (CZ11): RAW 184..3703 × 147..1640 [E 0 assertu, 720×305] */
};
#define X5RC_N ((int)(sizeof(x5rc_tab) / sizeof(x5rc_tab[0])))
static inline const x5rc_t *x5rc_find(uint32_t set, uint32_t rec) { if (!rec) return 0; for (int i = 0; i < X5RC_N; i++) if (x5rc_tab[i].set == set && x5rc_tab[i].w == (rec >> 16) && x5rc_tab[i].h == (rec & 0xFFFFu)) return &x5rc_tab[i]; return 0; }
extern int __attribute__((weak)) crop_x5_rec_req;   /* FX193: crop_rec (w<<16 | h zaznamu, 0 = beze zmeny) — volba v menu */
extern volatile int __attribute__((weak)) crop_cz_cut;   /* CZ11/CZ12: crop_rec — radku cteni senzoru mene ve 3.5K (vsechny Preview; jen log) */
extern int __attribute__((weak)) crop_x5_rec;       /* FX193: crop_rec — aplikovano tesne pred restartem LV */
static volatile uint32_t x5t_rec = 0, x5t_out = 0, x5t_out_run = 0, x5rc_n = 0, x5rc_miss = 0;   /* FX193: geometrie zaznamu v te2 radcich, vyska LCD vystupu (te2 radky / bezici LV) */
volatile uint32_t lvfix_te2rec = 0;   /* FX193: zrcadlo x5t_rec pro crop_rec (ceka pred initem x5 jako lvfix_te2w) */
static inline uint32_t x5_out_eff(void)   /* FX193: vyska vystupu LCD pro okno histogramu / pruhy; behem cekani na restart LV (volba v menu) mensi z bezici a nove — okno nesmi presahnout vystup (B1525 zasek LCD) */
{
    uint32_t o = x5t_out;
    int pend = (&crop_x5_w && &crop_x5_w_req && crop_x5_w != crop_x5_w_req) || (&crop_x5_rec && &crop_x5_rec_req && crop_x5_rec != crop_x5_rec_req);
    if (!pend) { x5t_out_run = o; return o; }   /* volaji ho tiky 10×/s ⇒ bezici geometrie = posledni bez cekani */
    if (x5t_out_run && x5t_out_run < o) o = x5t_out_run;
    return o;
}
/* X5T2: podporovane sirky developu (W_SET + pyr_emu.py emulace Canon FUN_0050c464 pro SSLT W+16). 3264 = cely zaznam: develop 769·6528 B = 5,0 MB
 * > nativni sel 0xD 0x4A2000 ⇒ pya_apply presune A/B na FIRE oblasti DEVA_BASE 0x4C580000 / DEVB_BASE 0x51680000 (0x880000, kanarek B1469):
 * l1 = +0x178 lo (lvlW1 − 12), pad = slova +0x60/+0x94/+0xC8/+0xFC/+0x130 slotu SSDEV, te2 H decim/frakce, V decim/frakce, platno inst2, vystup LCD. */
/* X5T7: sw = sirka SSLT/pyramidy/LCD (cely radek), wd = sirka pruchodu developem (slot +0x13C/+0x15C), wp = roztec vystupu (slot +0x150/+0x170),
 * tile = 0 jeden pruchod, 1 jen prava dlazdice napevno (T7a), 2 strídani dlazdic po snimcich (T7b) — memory research_2026_10_11_x5_sirka/TWO_PASS.md. */
typedef struct { uint32_t w, l1, pad[5], hd, hn, hdn, vd, vn, vdn, i2n, i2d, out, sw, wd, wp, tile, lw, rz, ab, l1b, h, at; } x5w_t;   /* FX172: at = a1T casove dlazdice L/R z RAW (tile 0!) */   /* FX161: h = vyska SSLT/L0 sady vysky (0 = nativ 784) */   /* X5L1: l1b = develop z pyramidy L1 (1 = +0x178 L2, 2 = +0x178 beze zmeny) */   /* X5T16: ab = proud B L0/L1 na A+0xB80 */   /* X5T8: lw = sirka radku pro LCD (0 = sw); X5T13: rz = inst1 H 2:1 */
#define X5WT_N 37
static const x5w_t x5wt[X5WT_N] = {
    /* X5T6 (BLACK_BAR_5D3.md): 2048 = HW sirka jednoho pruchodu developem 5D3 (FX109/110: data jen sloupce 0..2047; Bilal EOSM 2868). Pady = nativ x5,
     * l1 = lvlW1 1044 − 12; LCD H ÷2 → 1024 · 45/64 → 720, V ÷1 · 45/128 → 270; platno 15/16 (1920×720); develop 3,1 MB bez relokace; Black_Bar 2 (cisty pravy okraj). */
    { 2048u, 1032u, { 0x00580018u, 0x002C000Cu, 0x000C000Cu, 0x000A0008u, 0x00070004u }, 1u,  45u,  64u, 0u,  45u, 128u, 15u, 16u, 270u, 2048u, 2048u, 2048u, 0u },
    { 1904u,  960u, { 0x00680018u, 0x0034000Cu, 0x000C000Cu, 0x00080008u, 0x00040004u }, 1u,  90u, 119u, 1u,   3u,   4u, 1u, 1u, 288u, 1904u, 1904u, 1904u, 0u },   /* FX106 zive */
    { 2560u, 1288u, { 0x00580018u, 0x002C000Cu, 0x000C000Cu, 0x000A0008u, 0x00070004u }, 1u,   9u,  16u, 0u,   9u,  32u, 3u, 4u, 216u, 2560u, 2560u, 2560u, 0u },   /* FX107B: LCD jen ~80 % ⇒ v menu vypnuto */
    /* X5T3 (LCD_WIDTH_PATH.md): FX107B pas 63 % = radkova pamet V decim (÷4 ≤ 512 px; 512/816) nebo vstup 2048 px ⇒ V ÷1 a cele svisle zmenseni frakci:
     * H ÷4 → 816 · 15/17 → 720, V ÷1 · 15/68 → 169 (FX62 zije s V frakci 0,176). Zustane-li 63 % ⇒ mez 2048 na vstupu orezu/H decim. */
    { 3264u, 1640u, { 0x00180018u, 0x000C000Cu, 0x000C000Cu, 0x000A0008u, 0x00070004u }, 3u,  15u,  17u, 0u,  15u,  68u, 10u, 17u, 169u, 3264u, 3264u, 3264u, 0u },   /* develop 5,0 MB > 0x4A2000 ⇒ relokace (pya sel 0xD) */
    /* X5T7 dlazdice (TWO_PASS §2): pyramida/LCD plnych 3264 (jako 3264), develop 1984 px (< 2048), roztec vystupu 3264 (jako Canon slot k7 816/1716),
     * pady pro 1984 = pady 3264 (pyr_emu), l1 1000; spolecny buffer X = DEVA_BASE + 0x2000; prava dlazdice x0 = 1280 (presah 704 px). */
    { 3265u, 1000u, { 0x00180018u, 0x000C000Cu, 0x000C000Cu, 0x000A0008u, 0x00070004u }, 3u,  15u,  17u, 0u,  15u,  68u, 10u, 17u, 169u, 3264u, 1984u, 3264u, 1u },   /* T7a: jen prava napevno */
    { 3266u, 1000u, { 0x00180018u, 0x000C000Cu, 0x000C000Cu, 0x000A0008u, 0x00070004u }, 3u,  15u,  17u, 0u,  15u,  68u, 10u, 17u, 169u, 3264u, 1984u, 3264u, 2u },   /* T7b: stridani */
    /* X5T7b (FX112: T7a/T7b = SUM vlevo 0..1983, vystup NEposunut): rozlozit na 1 promennou — 3267 bez posunu (geometrie sirka ≠ roztec dava obraz?),
     * 3268 jen posun VYSTUPU job+0x18 (+2560 B: obraz z leve casti sceny se presune na sloupce 1280..3263?). */
    { 3267u, 1000u, { 0x00180018u, 0x000C000Cu, 0x000C000Cu, 0x000A0008u, 0x00070004u }, 3u,  15u,  17u, 0u,  15u,  68u, 10u, 17u, 169u, 3264u, 1984u, 3264u, 3u },   /* T7c: bez posunu */
    { 3268u, 1000u, { 0x00180018u, 0x000C000Cu, 0x000C000Cu, 0x000A0008u, 0x00070004u }, 3u,  15u,  17u, 0u,  15u,  68u, 10u, 17u, 169u, 3264u, 1984u, 3264u, 4u },   /* T7d: jen vystup */
    /* X5T8 (FX113: develop uzsi nez pyramida = sum; posun job+0x18 vystup NEposune): dlazdici vybira uz OKNO cteni (crop_rec 383D4/DC vpravo),
     * cely retez 1984 px (jako zive 1904/2048), roztec vystupu 3264, vystup posunut pres MEMNAVI AllocateWrite sel 0xD (+2560 B), LCD cte GetRead X 3264. */
    { 3269u, 1000u, { 0x00180018u, 0x000C000Cu, 0x000C000Cu, 0x000A0008u, 0x00070004u }, 3u,  15u,  17u, 0u,  15u,  68u, 10u, 17u, 169u, 1984u, 1984u, 3264u, 5u, 3264u },   /* T8a: prava dlazdice oknem (FX114 ZIVE) */
    /* X5T8b: dlazdice OKNEM se STRIDAJI po snimcich: hodiny = develop job (0xFF34310C, 1×/snimek), okno 383D4/DC (lvfix engio hak nahradi zapis crop_rec)
     * a posun zapisu AllocateWrite sel 0xD ve stejnem rytmu; faze (crop_x5_phase 0..3, menu, zive) kompenzuje zpozdeni okno → develop. */
    { 3270u, 1000u, { 0x00180018u, 0x000C000Cu, 0x000C000Cu, 0x000A0008u, 0x00070004u }, 3u,  15u,  17u, 0u,  15u,  68u, 10u, 17u, 169u, 1984u, 1984u, 3264u, 6u, 3264u },   /* T8b: strídani oknem */
    /* X5T9 (FX115: faze 0 = dlazdice prohozene, jina faze OK, ale vztah okno↔develop podle pocitani jobu muze mezi sezenimi ujet): dlazdice VAZANA NA SADU PYRAMIDY.
     * 3271 = L R L R, spolecny buffer X (jako 3270, bez faze); 3272 = L L R R + vystup A/B (DEVA/DEVB) ⇒ kazdy buffer strídave obe dlazdice, LCD necte rozepsany buffer. */
    { 3271u, 1000u, { 0x00180018u, 0x000C000Cu, 0x000C000Cu, 0x000A0008u, 0x00070004u }, 3u,  15u,  17u, 0u,  15u,  68u, 10u, 17u, 169u, 1984u, 1984u, 3264u, 7u, 3264u },   /* T9a: sync */
    { 3272u, 1000u, { 0x00180018u, 0x000C000Cu, 0x000C000Cu, 0x000A0008u, 0x00070004u }, 3u,  15u,  17u, 0u,  15u,  68u, 10u, 17u, 169u, 1984u, 1984u, 3264u, 8u, 3264u },   /* T9b: sync + 2 buffery */
    /* X5T10 (FX116: 2buf cisty, ale okraje „warp“ = kazdy buffer ma druhou pulku o 2 snimky starsi ⇒ zobrazeni skace v case tam a zpet; tiles sync = tearing):
     * L R L R + vystup A/B + po startu jobu EDMAC kopie nezapisovane casti (1280 px) z predchoziho bufferu ⇒ kazdy buffer ma obe nejnovejsi pulky, LCD necte rozepsany. */
    { 3273u, 1000u, { 0x00180018u, 0x000C000Cu, 0x000C000Cu, 0x000A0008u, 0x00070004u }, 3u,  15u,  17u, 0u,  15u,  68u, 10u, 17u, 169u, 1984u, 1984u, 3264u, 9u, 3264u },   /* T10: 2buf + kopie */
    /* X5T13 = T-A (12.10., H_REDUCE.md §7): JEDEN pruchod, develop LESRSZ inst1 ZMENSI vodorovne 2:1 ZA jadrem. Jediny rozdil proti „3264“ = pomer inst1 H
     * (EEKO tabulka 0x01E4C284 radek 5 [0]/[1] 1/1 → 160/80) + vystupni pole slotu 1632. EEKO cmd2 FUN_01e15178: vstup jadra = tab[0]·slot+0x15C / tab[1]
     * = 160·1632/80 = 3264 (1A00C jako „3264“); inst1 FUN_01e14bd6/01e05b70: 3264·80/160 = 1632, d 80 ⇒ p 6 / 819 (= Canon 720p 119/80). Pyramida/SSLT/okno/pady
     * = „3264“ (rz ⇒ pyramida H z sw, ne z wd); LCD 1632 ÷2 → 816 · 15/17 → 720, V ÷1 · 15/68 → 169, platno 1/1; vystup DEVA/DEVB jako „3264“. */
    { 3274u, 1640u, { 0x00180018u, 0x000C000Cu, 0x000C000Cu, 0x000A0008u, 0x00070004u }, 1u,  15u,  17u, 0u,  15u,  68u,  1u,  1u, 169u, 3264u, 1632u, 1632u, 0u, 1632u, 1u },   /* T-A: inst1 H 2:1 */
    /* X5T14 = V0a (12.10., PHOTO_STRIPES.md): FX120 T-A = mez v jadre ⇒ dlazdice; fork A nasel, proc FX113 „tile 0-shift“ (3267) dal SUM: off1b ctecky urovne
     * (slot blok l +0x1C) zustal pro sirku 1984 ⇒ rozteč cteni 1792+0xBA0 = 4768 B, SSLT 3264 zapisuje 2912+0xBA0 = 5888 B. Jedina zmena proti 3267:
     * off1b_l += ((sw>>l) − (wd>>l))·bpp_l/8 = 1120/1120/1280/640/320 ⇒ vyrez 1984 px z PLNE pyramidy. tile 10 = leva (bez posunu), tile 11 = prava
     * (job[0..4] += x5j_off, vystup AW sel 0xD +2560 jako FX114). Krok k 2 jobum za snimek ze stejne sady (bez casoveho svu). */
    { 3275u, 1000u, { 0x00180018u, 0x000C000Cu, 0x000C000Cu, 0x000A0008u, 0x00070004u }, 3u,  15u,  17u, 0u,  15u,  68u, 10u, 17u, 169u, 3264u, 1984u, 3264u, 10u },   /* V0a L */
    { 3276u, 1000u, { 0x00180018u, 0x000C000Cu, 0x000C000Cu, 0x000A0008u, 0x00070004u }, 3u,  15u,  17u, 0u,  15u,  68u, 10u, 17u, 169u, 3264u, 1984u, 3264u, 11u },   /* V0a R */
    /* X5T15 = V0b (PHOTO_STRIPES_C.md): geometrie V0a (plna pyramida, develop 1984, rozteč 3264, off1b), vystup A/B DEVA/DEVB jako „3264“ (ne spolecny X).
     * SsDevelopStage (DryOS state object, matice ROM 0xFF8055BC 5×5) — bunka (vstup 2 „path done“, stav 3 „bezi“) = Canon ssdevPathComplete 0xFF184450
     * presmerovana na x5d_done (RAM kopie matice, obj+0x10). tile 12 = PASIVNI (jen meri a vola Canon), tile 13 = po leve dlazdici 2. start
     * SSDEV_StartSsDevelopPath 0xFF34310C s pravou (job[0..4] += x5j_off, job[6]/[7] += 2560), Canon dokonceni az po prave ⇒ obe pulky z TEHOZ snimku. */
    { 3277u, 1000u, { 0x00180018u, 0x000C000Cu, 0x000C000Cu, 0x000A0008u, 0x00070004u }, 3u,  15u,  17u, 0u,  15u,  68u, 10u, 17u, 169u, 3264u, 1984u, 3264u, 12u },   /* V0b-0 pasivni */
    { 3278u, 1000u, { 0x00180018u, 0x000C000Cu, 0x000C000Cu, 0x000A0008u, 0x00070004u }, 3u,  15u,  17u, 0u,  15u,  68u, 10u, 17u, 169u, 3264u, 1984u, 3264u, 13u },   /* V0b-1 2 joby */
    /* X5T16 (FX122: V0a R cisty, L vlevo ~940 px vadne; V0b 2 joby = zamrz bez logu).
     * 3279 = 3275 + proud B urovni L0/L1 na A+0xB80 misto A+0x800: SSLT pise B na A+0x800 (S+0xA4/+0xA8, ROM 0xFF9600BC), develop cte B na A+0x800
     * (ROM tab 0xFF93F870) ⇒ radek plne sirky 2912 B > 0x800 ⇒ A prepise prvnich 864 B radku B (sloupce 0..~987). 0xB80: A [0,2912), B [2944,5856) < roztec 5888.
     * Zapis: x5_sslt (stin S), cteni: ply_hook (zprava cmd3 FF511004, L0B +0x20 / L1B +0x28) — jen kdyz zivy S (0x567C8) ma B − A = 0xB80.
     * 3280 = V0b DIAGNOSTIKA: 2. job jen JEDNOU (≥ 48 jobu po aktivaci), osa udalosti + stav EEKO LV cesty (0x41E806F0 +0x38), strazce 150 ms ⇒ post „path done“
     * pres handle[0x7F] (FF183D5C) ⇒ Canon dokonci; bez opravy AB (1 promenna proti 3278). */
    { 3279u, 1000u, { 0x00180018u, 0x000C000Cu, 0x000C000Cu, 0x000A0008u, 0x00070004u }, 3u,  15u,  17u, 0u,  15u,  68u, 10u, 17u, 169u, 3264u, 1984u, 3264u, 10u, 0u, 0u, 1u },   /* V0a L + AB */
    { 3280u, 1000u, { 0x00180018u, 0x000C000Cu, 0x000C000Cu, 0x000A0008u, 0x00070004u }, 3u,  15u,  17u, 0u,  15u,  68u, 10u, 17u, 169u, 3264u, 1984u, 3264u, 14u },   /* V0b 1-shot diag */
    /* X5AT (12.10., FX123: 2. kick hned po 0x30e se v EEKO ztrati — FUN_01e1b7d0 maze bit 8 az po odpovedi, case 0x20 pri stavu 8 kick jen „odlozi“ bez re-postu):
     * 3281 = R + AB, 3282 = V0b pasivni + AB (+ sonda detektoru startu), 3283 = V0b ODLOZENY kick 1× (odstup x5k_delay, HP timer → uloha lvfix_x5k,
     * detektor ch 0x0A C0F04A00 bit0 / C0F04A08, az 4 pokusy), 3284 = V0b odlozeny kick kazdy snimek (+ AB). */
    { 3281u, 1000u, { 0x00180018u, 0x000C000Cu, 0x000C000Cu, 0x000A0008u, 0x00070004u }, 3u,  15u,  17u, 0u,  15u,  68u, 10u, 17u, 169u, 3264u, 1984u, 3264u, 11u, 0u, 0u, 1u },   /* R + AB */
    { 3282u, 1000u, { 0x00180018u, 0x000C000Cu, 0x000C000Cu, 0x000A0008u, 0x00070004u }, 3u,  15u,  17u, 0u,  15u,  68u, 10u, 17u, 169u, 3264u, 1984u, 3264u, 12u, 0u, 0u, 1u },   /* V0b pasivni + AB */
    { 3283u, 1000u, { 0x00180018u, 0x000C000Cu, 0x000C000Cu, 0x000A0008u, 0x00070004u }, 3u,  15u,  17u, 0u,  15u,  68u, 10u, 17u, 169u, 3264u, 1984u, 3264u, 15u, 0u, 0u, 1u },   /* V0b odlozeny 1× + AB */
    { 3284u, 1000u, { 0x00180018u, 0x000C000Cu, 0x000C000Cu, 0x000A0008u, 0x00070004u }, 3u,  15u,  17u, 0u,  15u,  68u, 10u, 17u, 169u, 3264u, 1984u, 3264u, 16u, 0u, 0u, 1u },   /* V0b odlozeny + AB */
    /* X5L1 (12.10., research_2026_10_11_x5_sirka/FIRE_LIKE_L1.md) — „JAKO FIRE“: develop z pyramidy L1 (½ rozliseni, 1632 < mez jadra 2037) = 1 pruchod, cela sirka,
     * bez svu, Canon A/B, 0,61 Mpx/snimek (< nativ 0,88). SSLT/okno/pyramida = „3264“ + AB (proud B L1 ma stejny presah). Slot: pocet urovni +0x28 = 0, blok 0 ← blok 1
     * (p1 1, fmt 2, xb 1632, yb 392, off1b 0xBA0), pady bloku 0 8/8 (radek 14·(8+1632+8+16)/8 = 2912 B = rozteč SSLT), +0x178 = rozmery L2 (3285) / beze zmeny (3286),
     * vystup 1632×376; zprava cmd3 (ply_hook, po AB): adresy urovni posunute o 1 (L1 → blok 0). LCD 1632 ÷2·15/17 × ÷1·15/34 ⇒ 720×166. */
    { 3285u, 1640u, { 0x00180018u, 0x000C000Cu, 0x000C000Cu, 0x000A0008u, 0x00070004u }, 1u,  15u,  17u, 0u,  15u,  34u,  1u,  1u, 166u, 3264u, 1632u, 1632u, 0u, 1632u, 0u, 1u, 1u },   /* L1 base */
    { 3286u, 1640u, { 0x00180018u, 0x000C000Cu, 0x000C000Cu, 0x000A0008u, 0x00070004u }, 1u,  15u,  17u, 0u,  15u,  34u,  1u,  1u, 166u, 3264u, 1632u, 1632u, 0u, 1632u, 0u, 1u, 2u },   /* L1 base, +0x178 beze zmeny */
    /* X5L1c (12.10. noc, memory research_2026_10_12_noc_L1/NOC_L1_SYNTEZA.md): FX129 3285 = cmd2 OK, 0 jobu. Emulace EEKO (20/20 vs M0) ⇒ jedina hodnota
     * mimo rozsah = orez ctecky L0 C0F3AC04/AC38 = 0x7FFD7FFD = (pad 8 − okraj 14) >> 1 (okraj bloku 0 = 14, FUN_01e130ee). 1 promenna: sirka developu
     * 1632 → 1620 (Canon k4 1620×1080) ⇒ pady bloku 0 14/14 (x5_ssd_hook), radek ctecky dal 14+1620+14+16 = 1664 px = 2912 B = radek SSLT L1;
     * vystup 1620×376 (roztec 3240 B jako k4), LCD 1620 ÷2·15/17 → 714 (sirka jako FIRE). Pyramida/SSLT/okno/AB/+0x178/+0x188 = 3285. */
    { 3287u, 1640u, { 0x00180018u, 0x000C000Cu, 0x000C000Cu, 0x000A0008u, 0x00070004u }, 1u,  15u,  17u, 0u,  15u,  34u,  1u,  1u, 166u, 3264u, 1620u, 1620u, 0u, 1620u, 0u, 1u, 1u },   /* L1 1620, pady 14/14 */
    /* X5L1i (FX135 X5LCD: LCD cte vystup 1620 px (3240 B, ne zarovnano na 16 px) se smykem ~6 px/radek ⇒ duhovy sikmy pruh; 1904/2048 na LCD fungovaly):
     * 3288 = L1 sirka 1600 (3200 B, zarovnano na 64 B), pady bloku 0 24/24 (radek ctecky dal 24+1600+24+16 = 1664 px = 2912 B, orez (24−14)>>1 = 5, emulace OK),
     * LCD 1600 ÷2·9/10 → 720, V 376·9/20 → 169. */
    { 3288u, 1640u, { 0x00180018u, 0x000C000Cu, 0x000C000Cu, 0x000A0008u, 0x00070004u }, 1u,   9u,  10u, 0u,   9u,  20u,  1u,  1u, 169u, 3264u, 1600u, 1600u, 0u, 1600u, 0u, 1u, 1u },   /* L1 1600, pady 24/24 */
    /* FX160 (14.10., memory research_2026_10_14_zuzeni_sirky/SYNTEZA.md §4): sada 1632 pro G8 (RD gather 8/8 ⇒ 1 pruchod celou sirkou zaznamu, 24 sn/s).
     * SSLT S+0x14 1648 / mcfg 1676 (W+16 / W+44), pady pyr_emu (lvlW 1672/836/412/206/103), l1 = 836 − 12; LCD jako T-A: H ÷2 → 816 · 15/17 → 720, V ÷1 · 15/68 → 169.
     * Emulace EEKO cmd2 (analysis_fx160/emu_1632.py): 0 assertu, C0F1A00C 0x02FF065F, C0F04A10 0x03000CC0 (validace emulatoru na zivem 2048: 25/26 registru = kamera). */
    { 1632u,  824u, { 0x00780018u, 0x003C000Cu, 0x000C000Cu, 0x000A0008u, 0x00050004u }, 1u,  15u,  17u, 0u,  15u,  68u,  1u,  1u, 169u, 1632u, 1632u, 1632u, 0u },
    /* FX161 (14.10. noc, memory research_2026_10_14_vyska_a1/SYNTEZA.md §2): SADY VYSKY pro a1 (G8 1632 + DC2 krok 3 ⇒ cely snimek 3.3K). Sirka = 1632 (FX160 [M]),
     * h = vyska SSLT/L0: 1635 = V624 (DEV 1632×608 ↔ RAW 160..3415 × 66..1889 = 99,3 %, LCD V ÷1·2/3 → 720×405; user 14.10. „99,3 naprosto ok“ = hlavni),
     * 1634 = V608 (DEV 1632×592 ↔ RAW 86..1861 = 96,7 %, 720×394; L4 suda = zaloha). Emulace SSLT 24/29 + EEKO cmd2..cmd3 25/26 + LCD 11/11 vs kamera ⇒ 0 assertu. */
    { 1634u,  824u, { 0x00780018u, 0x003C000Cu, 0x000C000Cu, 0x000A0008u, 0x00050004u }, 1u,  15u,  17u, 0u,   2u,   3u,  1u,  1u, 394u, 1632u, 1632u, 1632u, 0u, 0u, 0u, 0u, 0u, 608u, 0u },   /* V608 */
    { 1635u,  824u, { 0x00780018u, 0x003C000Cu, 0x000C000Cu, 0x000A0008u, 0x00050004u }, 1u,  15u,  17u, 0u,   2u,   3u,  1u,  1u, 405u, 1632u, 1632u, 1632u, 0u, 0u, 0u, 0u, 0u, 624u, 0u },   /* V624 */
    /* FX172 a1T (PLAN.md §3.1): = 1635 (SSLT/pyramida/develop jadro 1632 × V624) + vystup develop rozteci 3264 (wp) a LCD cte cely radek 3264 (lw), H ÷4·15/17, V ÷1·2/3 → 405,
     * platno 10/17 (jako 3273); tile 0 (tile ≥ 12 = V0b matice, jine tile prepisuji job), at 1 = a1 cte RAW L/R pulku stridave, kopie druhe pulky (x5cp). [E] LCD + cmd2 0 assertu. */
    { 1636u,  824u, { 0x00780018u, 0x003C000Cu, 0x000C000Cu, 0x000A0008u, 0x00050004u }, 3u,  15u,  17u, 0u,   2u,   3u, 10u, 17u, 405u, 1632u, 1632u, 3264u, 0u, 3264u, 0u, 0u, 0u, 624u, 1u },   /* FX172 a1T */
    /* FX181 Half (memory research_2026_10_16_half_preview/PLAN.md A): stred 2032 px (< mez jadra ~2037) 1:1 bez G8, svisle krok 3 (h 400 ⇒ DEV 2032×384 = 1152 r. RAW),
     * pady/l1 z pyr_emu Ws 2048 (= radek 1904, l1 1024), LCD H ÷2·2/3 → 677, V ÷1 bypass → 384 (presny pomer 1,764), bez relokace (nativni sel 0xD 1,56 MB). [E] LCD + cmd2 0 assertu. */
    { 1637u, 1024u, { 0x00680018u, 0x0034000Cu, 0x000C000Cu, 0x00080008u, 0x00040004u }, 1u,  90u, 127u, 0u,  31u,  32u,  1u,  1u, 372u, 2032u, 2032u, 2032u, 0u, 0u, 0u, 0u, 0u, 400u, 0u },   /* FX181 Half; FX182 V 31/32; FX184: H 90/127 ⇒ 720×372 (VRAM vzdy 720/radek, 660 = smyk [M FX183]) */
    /* FX185 O4 (memory research_2026_10_16_o4_skladani/PLAN.md §2): = 1636 (sirka 1632, wp 3264, LCD 3264, H ÷4·15/17, V ÷1·2/3, platno 10/17) + vyska h 1280 ⇒ develop 1632 × 1264
     * = L pulka (DEV 0..607) + okraj 2 × 24 + R pulka (DEV 656..1263) pod sebou; at 2 = a1 cte oba bloky v 1 snimku, kopie R vpravo nahoru; LCD V = O4_H (608), ne h − 16.
     * [E] SSLT / EEKO cmd2..kick2 / LCD 0 assertu (h 1248..1344); pyramida v nativnich slotech 73–81 %; vystup 7,88 MB v DEVA/DEVB (rezerva 646 kB). */
    { 1639u,  824u, { 0x00780018u, 0x003C000Cu, 0x000C000Cu, 0x000A0008u, 0x00050004u }, 3u,  15u,  17u, 0u,   2u,   3u, 10u, 17u, 405u, 1632u, 1632u, 3264u, 0u, 3264u, 0u, 0u, 0u, 1280u, 2u },   /* FX185 O4 */
    /* FX191 2K 16:9 (memory research_2026_10_16_1x1_o4_rezimy §2): 1 blok 2032 px (= 1637 Half: pady/l1 Ws 2048, okno x 186..705) KROK 1 (kazdy radek), h 1184 ⇒ develop 2032×1168
     * [E cmd2 0 assertu: 1A00C 048F07EF, 04A10 04900FE0], LCD H ÷2·90/127, V ÷2·25/36 → 720×405 [E LCD 0 assertu: 11308 000A1924, 11314 024702CF, 1192C 048F07EF];
     * nativni vystupni buffery sel 0xD (4 750 816 ≤ 4 857 856 B), pyramida do slotu FIRE (L1 3,57 MB > 2,62 MB), bez kopie a bez RAW2 (RD vzdy pred ch4). */
    { 1641u, 1024u, { 0x00680018u, 0x0034000Cu, 0x000C000Cu, 0x00080008u, 0x00040004u }, 1u,  90u, 127u, 1u,  25u,  36u,  1u,  1u, 405u, 2032u, 2032u, 2032u, 0u, 0u, 0u, 0u, 0u, 1184u, 0u },   /* FX191 2K */
    /* CZ1 3.5K Fast (memory research_2026_10_16_35k_nahled §4): CENTER_Z x5 (RAW 3744×1790, rozteč 6552 B) = 1635 se sirkou 1792 (G8 polovina 3744 = 1872 ⊇ okno 52..1888 − pad),
     * h 592 ⇒ DEV 1792×576 ↔ RAW 60..1785 (krok 3, r0 −75 [O]); pady/l1 z pyr_emu Ws 1808 (pad 88/44/0/2/3, lvlW1 916 − 12); LCD H ÷2·45/56, V 29/48 → 720×348;
     * [E emu_cmd2_35k.py 0 assertu: 1A00C 023F06FF, 04A10 02400E00, 3ADB4 01280396]; vystup 2,06 MB v nativnich sel 0xD, pyramida v nativnich slotech (L0 56 % / L1 60 %). */
    { 1795u,  904u, { 0x00580018u, 0x002C000Cu, 0x000C000Cu, 0x000A0008u, 0x00070004u }, 1u,  45u,  56u, 0u,  29u,  48u,  1u,  1u, 348u, 1792u, 1792u, 1792u, 0u, 0u, 0u, 0u, 0u, 592u, 0u },   /* CZ1 3.5K Fast */
    /* CZ3 3.5K Full (O4 jako 1639): 2 × 1792 pod sebou (L DEV 0..575, okraj 2 × 24, R 624..1199), h 1216, wp 3584 (vystup 7168 B × 1201 = 8 608 768 ≤ DEVA − 0x2000), LCD cte 3584 × 576
     * (H ÷4·45/56, V 29/48 → 720×348, platno 15/28); pady/l1 = 1795 (Ws 1808). [E emu_cmd2_35k 1799 h1216 0 assertu: 1A00C 04AF06FF, 04A10 04B00E00; emu_lcd_35k_full 0 assertu]
     * pyramida do slotu FIRE (62 % / 67 % [E pyr_objem]), RAW2 fs0 11 741 184 ≥ RAW 11 728 080 [M CZ0], DEVA/DEVB/pyrA/pyrB v CENTER_Z nezive, bez prekryvu s RAW [M CZ0 FX203]. */
    { 1799u,  904u, { 0x00580018u, 0x002C000Cu, 0x000C000Cu, 0x000A0008u, 0x00070004u }, 3u,  45u,  56u, 0u,  29u,  48u, 15u, 28u, 348u, 1792u, 1792u, 3584u, 0u, 3584u, 0u, 0u, 0u, 1216u, 2u },   /* CZ3 3.5K Full */
};
static inline const x5w_t *x5w_find(uint32_t w) { for (int i = 0; i < X5WT_N; i++) if (x5wt[i].w == w) return &x5wt[i]; return 0; }
/* X5T8b: hodiny dlazdic */
extern int __attribute__((weak)) crop_x5_phase;
static volatile uint32_t x5_fc = 0, x5_wsub = 0, x5_aw_r = 0, x5_aw_l = 0;
static inline uint32_t x5_win_tile(void) { return x5_fc & 1u; }                                                   /* okno pro nasledujici listy */
static inline uint32_t x5_dev_tile(void) { uint32_t ph = (&crop_x5_phase) ? (uint32_t)crop_x5_phase : 0u; return (x5_fc + ph) & 1u; }   /* dlazdice developu */
/* X5T9 (12.10.) — DLAZDICE VAZANA NA SADU PYRAMIDY, ne na pocitani snimku. ROM: evfReadOutDoneInterrupt FF16C220 alokuje pyramidu sel 7..B (AllocateWrite)
 * PRED startem SSLT (FUN_00331178/00331750, nova sada ctx+0x78..); FUN_00183fc8 zapise do jobu 0x46690[0..4] adresy pyramidy snimku PRED AllocateWrite
 * sel 0xD (vystup developu). ⇒ pri AllocateWrite sel 7 urcime dlazdici a HNED zapiseme okno (MMIO + stin jako Canon EngDrvOut), dlazdici si zapamatujeme
 * pro sadu (A/B); pri AllocateWrite sel 0xD ji precteme podle sady job[0]. Faze (crop_x5_phase): bit0 = okno o 1 alokaci pozde, bit1 = prohodit. */
static volatile uint32_t x5_wt = 0, x5_tprev = 0, x5_c7 = 0, x5_tof[2], x5_w7[2], x5_dq[2][2], x5_j0bad = 0, x5_t7 = 0, x5_dtmin = 0xFFFFFFFFu, x5_dtmax = 0, x5_evn = 0;
static volatile uint8_t x5_ev[32];   /* posledni udalosti: 0x80|sada<<1|dlazdice = AW sel 7, 0x40|vystup<<2|sada job[0]<<1|dlazdice = AW sel 0xD */
static inline uint32_t x5_ph(void) { return (&crop_x5_phase) ? (uint32_t)crop_x5_phase : 0u; }
#define DEVA_BASE_X5 0x4C580000u   /* = DEVA_BASE / DEVB_BASE (definovane az u pya_apply) */
#define DEVB_BASE_X5 0x51680000u
/* X5T10 kopie: ML edmac_copy_rectangle_adv (kanaly 0x19/0x11 jako mlv_lite za REC), ve vlastni uloze (semafor nejde z preruseni); za REC NE (mlv_lite drzi kanaly). */
/* X5T11 (FX117: KAZDA kopie = „EDMAC timeout“ 1 s, n 16 / skip 168; SetEDmac 0x19/0x11 spravne) ⇒ jako mlv_lite: zamek prostredku EDMAC
 * (edmac_memcpy_res_lock = LockEngineResources kanalu 0x19/0x11 + spojeni 6) KOLEM kazde kopie (drzet jen ~ms ⇒ mlv_lite se pri REC nezablokuje),
 * vlastni cekani 100 ms bez NotifyBox, pri timeoutu AbortEDmac obou kanalu (FX117 je nechaval viset). */
extern void *edmac_copy_rectangle_cbr_start(void *dst, void *src, int src_width, int src_x, int src_y, int dst_width, int dst_x, int dst_y, int w, int h, void (*cbr_r)(void *), void (*cbr_w)(void *), void *cbr_ctx) __attribute__((weak));
extern void edmac_copy_rectangle_adv_cleanup(void) __attribute__((weak));
extern void edmac_memcpy_res_lock(void) __attribute__((weak));
extern void edmac_memcpy_res_unlock(void) __attribute__((weak));
static volatile uint32_t x5cp_pitch = 6528u;   /* CZ3: rozteč kopie (3.3K 6528, 3.5K Full 7168) */
static volatile uint32_t x5_cur_t = 0, x5_cur_po = 0, x5cp_src = 0, x5cp_dst = 0, x5cp_x = 0, x5cp_busy = 0, x5cp_n = 0, x5cp_skip = 0, x5cp_fail = 0, x5cp_last = 0, x5cp_max = 0;
static volatile uint32_t x5cp_req_t = 0, x5cp_stale = 0, x5_wm = 0, x5cp_flag = 0, x5cp_to = 0, x5cp_lk_last = 0, x5cp_lk_max = 0, x5cp_min = 0xFFFFFFFFu;
static void *x5cp_sem = 0, *x5cp_done = 0;
/* FX172 a1T (memory research_2026_10_16_fx172_a1T/PLAN.md): paky (.data, runtime) — a1t_en 1 = dlazdice L/R v sade 1636, a1t_b0 = zakladni posun zdroje RD v B (112 = 64 px ⇒ RAW 142..3405),
 * a1t_dump 1 = 1× za zapnuti vypis slozeneho vystupu A1T3264.YUV (3264×608 UYVY) po 10 s a1T. Citace: RD L/R, poradi AW sel 7 → RD (ord), vystup A/B × L/R/zive (dq). */
static volatile uint32_t __attribute__((used, section(".data"))) a1t_en = 1, a1t_b0 = 112, a1t_dump = 0;   /* FX174: vypis jen na vyzadani (produkt) */
static volatile uint32_t a1t_pi = 0, a1t_c = 0, a1t_n7 = 0, a1t_t7 = 0, a1t_ord_ok = 0, a1t_ord_bad = 0, a1t_dtmin = 0xFFFFFFFFu, a1t_dtmax = 0, a1t_rd[2], a1t_dq[2][3], a1t_dumped = 0, a1t_dumpn = 0;
/* FX172: geometrie kopie z tabulky (3273 = 2560 B × 768 beze zmeny, 1636 = 3264 B × 608); uloha lvfix_x5cp konci returnem 2 s po odchodu z 3273/1636 (slot ulohy 102/104 zpet) */
static volatile uint32_t x5cp_w = 2560u, x5cp_h = 768u, x5cp_quit = 0, x5cp_alive = 0, x5cp_off_t = 0, x5cp_nq = 0;
/* FX173 (FX172_VYSLEDEK „motion blur“): a1t_ck = cas kopie v 1636 (0 pozdni = FX172 pri startu jobu k, 1 casna = pri startu SSLT snimku k), a1t_ab 1 = ON sezeni 1636 stridaji
 * 1, 0, 1, 0 … (ABAB v jednom behu, NotifyBox ukaze rezim). Citace: a1t_gr = GetRead sel 0xD (LCD cte vystup), a1t_race = z toho buffer, do ktereho prave bezi kopie. */
static volatile uint32_t __attribute__((used, section(".data"))) a1t_ck = 0, a1t_ab = 0;   /* FX174: produkt = pozdni kopie (FX172), bez ABAB — FX173 [M] bez rozdilu, LCD cte o 1 snimek pozdeji */
static volatile uint32_t a1t_mode = 0, a1t_nses = 0, a1t_gr = 0, a1t_race = 0, a1t_grdmin = 0xFFFFFFFFu, a1t_grdmax = 0, a1t_taw = 0, a1t_kne = 0, a1t_nclr = 0;
/* FX175 „klik a nacist“ (user 16.10.: zrusit prepinani obrazu na zacatku): v 3.3K 16:9 (1635/1636) cte LCD v zive fazi x5 (nez a1 dava snimky) CERNY snimek — GetRead sel 0xD
 * presmerovan na A1T_BLK (UYVY cerna 0x3DC000 B = 6528 × 608 pro 1636 i 3264 × 608 pro 1635; DEVA + 0x4A4000 = za vystupem 1636 (+0x3CE000) i za relokovanym x1 (+0x4A26C0),
 * pred pyramidou A 0x4CE00000). Pojistka: nejvys 8 s od zacatku x5 zive faze / zavreni ML menu (a1 nenabehne ⇒ zivy obraz). Paka a1t_blank (.data). */
#define A1T_BLK (DEVA_BASE_X5 + 0x4A4000u)
#define A1T_BLK_SZ 0x3DC000u
static volatile uint32_t __attribute__((used, section(".data"))) a1t_blank = 1;
static volatile uint32_t a1t_blk_kind = 0;   /* FX191: 0 = A1T_BLK (4 MB), 1 = 2K (DEVA + 0x2000, 4,75 MB) */
static volatile uint32_t a1t_blk_ok = 0, a1t_blk_until = 0, a1t_full_ok = 0, a1t_nblk = 0, a1t_nfill = 0, a1t_ninv = 0;
static volatile uint32_t __attribute__((used, section(".data"))) h1d_on = 0;   /* FX183 recon: 1× vypis LCD + developu v Half (1637) po 10 s a1; FX185: 0 (FX184 [M user] 2 skoky obrazu — hypoteza vypis 5,6 MB) */
static volatile uint32_t h1d_done = 0;
/* FX185 O4 „skladani“ (memory research_2026_10_16_o4_skladani/PLAN.md): sada 1639 = L a R pulka pod sebou (1632 × 1264, okraj O4_M r.), 1 develop pruchod za snimek, kopie R bloku
 * (DEV r. O4_H + 2·O4_M ..) vpravo nahoru do tehoz bufferu (x5cp) ⇒ LCD 3264 × 608 jako 1636. Paky (.data, runtime): o4_ab 1 = ON sezeni stridaji R2, R1, R2 … (zacina R2);
 * o4_ab 0 ⇒ o4_rd (1 = R1 jeden deskriptor xn 1 se skokem off2b zpet, 2 = R2 dva ploche starty RD — 2. z CBR bloku A + HP 50 us, vzor SER13 T-C [M]);
 * o4_dump 1 = 1× za zapnuti vypis bufferu 6528 × 1264 (O4BUF.YUV) po 10 s a1; ph0_on 1 = pasivni hash oblasti FIRE poolu A/B (volna pamet pro RAW2 / cerny snimek). */
/* CZ3 (17.10.): O4 parametricky — 1639 = 3.3K (cisla FX185 [M]), 1799 = 3.5K CENTER_Z (2 × 1792, h 1216, RAW 3744 × 1790 rozteč 6552 [M CZ0 FX203]).
 * h = DEV r. bloku = LCD V (te2), m = okraj na blok, nb = RD r. na blok = (h + 73 + 1) / 2 (rows = y2 + 35, y2 = 30 + h + 8), xb = rozteč RAW,
 * db = sB − sA = (rB − rA)·xb + R pulka v RAW (wd·14/8); rB − rA = 3·(nb − h − 2m) = 63 v obou [O]; cpw = kopie / pulka vystupu (wd·2 B), wpb = rozteč vystupu (wp·2 B). */
typedef struct { uint16_t set, h, m, nb; uint32_t xb, db, cpw, wpb; } o4p_t;
static const o4p_t o4p_tab[2] = {
    { 1639u, 608u, 24u, 677u, 5992u, 63u * 5992u + 2856u, 3264u, 6528u },   /* rA −69 / rB −6, R1 off2b 0xFF4C4A78 [M FX185] */
    { 1799u, 576u, 24u, 645u, 6552u, 63u * 6552u + 3136u, 3584u, 7168u },   /* rA −75 / rB −12, R1 off2b 0xFF4517F0 [O geom] */
};
static inline const o4p_t *o4p_of(uint32_t w) { return (w == 1799u) ? &o4p_tab[1] : &o4p_tab[0]; }
static const o4p_t *volatile o4q = &o4p_tab[0];   /* sada O4 beziciho a1 sezeni (nastavi a1a_begin; te2 radky pripravuje o4p_of(volba) driv, nez sada bezi) */
static inline uint32_t x5_o4(uint32_t w) { return (w == 1639u || w == 1799u) ? 1u : 0u; }
static volatile uint32_t __attribute__((used, section(".data"))) cz_dump = 0;   /* CZ3: 1× vypis LCD ve 3.5K (cz_lcd_dump u ph0_tick); CZ12: VYP (~4 MB na kartu za zapnuti) */
static volatile uint32_t cz_dumped = 0, cz_dumpn = 0;
#define O4_H  ((uint32_t)o4q->h)
#define O4_M  ((uint32_t)o4q->m)
#define O4_NB ((uint32_t)o4q->nb)
#define O4_DB (o4q->db)
static volatile uint32_t __attribute__((used, section(".data"))) o4_ab = 0, o4_rd = 1, o4_dump = 0, ph0_on = 0, o4_pyr = 1;   /* FX189: vypis O4BUF a PH0 jen pro recon (produkt 0) */   /* FX186: R1 natrvalo (FX185 [M] R1 = R2), o4_pyr = pyramida do slotu FIRE */
/* FX229 O4L (memory research_2026_10_18_o4_rec/O4_LEAN_NAVRH.md): O4-lean K3 — vstup IN-A W 1736 (C0F38024 0x056301B1 pres crop_rec crop_x5_8024, zapis ve STOP x5 jako okno P1S)
 * + RD jen 3038 B z kazdeho radku (dnes cely radek 5992 B, IN-A z nej bere 1632 px) ⇒ RD ~½? Faze O/L po 10 s v jednom sezeni 1639 (6 fazi, zacina O), 1× za zapnuti;
 * lean RD JEN kdyz readback 38024 lo = 0x1B1 (W a RD vzdy z tehoz snimku). Okno 383D4/DC, SSLT, pyramida, develop, te2, kopie beze zmeny. Paka o4l_ab (.data), pracovni build 0. */
#define O4L_W  0x056301B7u   /* FX230: W 1760 (nasobek 16 px ⇒ radek 3080 B = 110 × 28 B, ≡ 0 mod 8) — FX229 W 1736 / 3038 B: RD nikdy nedojel [M], ukazatel stal presne na konci dat */
#define O4L_RL 3080u
static volatile uint32_t __attribute__((used, section(".data"))) o4l_ab = 2;   /* FX231: 2 = lean TRVALE ve Full 1639 (mimo REC, bez fazi/sond/vypisu; FX230 [M] RD 18,4 → 11,0 ms, obraz shodny); 1 = recon O/L (FX229/230); 0 = vyp */
static volatile uint32_t o4l_req = 0, o4l_sw = 0, o4l_nl = 0, o4l_mis = 0, o4l_bad = 0, o4l_rdn = 0, o4l_rdsum = 0, o4l_rdmin = 0xFFFFFFFFu, o4l_rdmax = 0, o4l_rbf = 0xFFFFFFFFu, o4l_rbq = 0, o4l_rb[4];
/* FX230: lean RD, ktery do STOP nedojel, se NEpocita do o4_unf (FX229: 24× ⇒ STOP 0x800 + o4_r1bad ⇒ zbytek zapnuti R2, serie O4L skoncila po 1 s faze L) — vlastni citac,
 * faze L se po 12 nedojetych vrati na O (stall). Ukazatel RD (C0F30A08) po 1 ms od startu ⇒ radky v case a konec dat i bez dokonceni RD (jen cteni). */
static volatile uint32_t o4l_ph = 0, o4l_cur = 0, o4l_unf = 0, o4l_unfend = 0, o4l_stl = 0, o4l_end = 0, o4l_a0 = 0, o4l_b0 = 0;
static volatile uint32_t o4l_hpon = 0, o4l_si = 0, o4l_inb = 0, o4l_lastp = 0, o4l_tgot = 0, o4l_r4 = 0, o4l_t4 = 0, o4l_r8 = 0, o4l_t8 = 0, o4l_rsn = 0;
static volatile uint32_t o4l_tes = 0, o4l_ten = 0, o4l_temin = 0xFFFFFFFFu, o4l_temax = 0, o4l_temiss = 0;
/* FX232 R5 (memory research_2026_10_18_o4_rec/REC_PLAN.md): O4 (Full 1639, lean) i ZA REC. r5_on: REC povolen i ve Full; v PREPARING a1 NEzastavit, jen RAW strana do
 * „REC rezimu“ (r5_rm: odbocka 0x12 ani P/H/RAW2 se nepisi ⇒ nativni RAW 0x10 pro raw detect mlv_lite i zaznam), zdroj RD = cil posledniho slurpu (mlv_lite stridani bufferu),
 * protokol „RD prvni“ (R4b2: rezervace ve STOP x5, komprese ceka na konec RD, termin = STOP + 44,6 ms − T_c − 0,7 ms ⇒ zaznam ma prednost), okno a1 i za REC (crop_rec
 * crop_x5_a1rec), kopie R bloku na vlastnich kanalech 0x1D → 0x21 (spojeni 6; 0x19/0x11 drzi za REC komprese). Jas za REC ~0,65× (bez 0x12/P/H) — OBWB pozdeji. */
static volatile uint32_t __attribute__((used, section(".data"))) r5_on = 1, r5_cp = 1;   /* experiment FX232; pracovni build 0 */
static volatile uint32_t r5_keep = 0, r5_rm = 0, r5_slr = 0, r5_done = 0, r5_srcn = 0, r5_srcno = 0, r5_ch4 = 0, r5_v1 = 0, r5_dl = 0, r5_tc = 0;
static volatile uint32_t r5_rdgive = 0, r5_dlgive = 0, r5_rmstops = 0, r5_res = 0, r5_twait = 0, r5_kill = 0, r5_eng = 0;
static volatile uint32_t r5cp_n = 0, r5cp_busy = 0, r5cp_lkfail = 0;
#define R5_RCH 0x1Du
#define R5_WCH 0x21u
static struct LockEntry *r5cp_lk = 0;
static volatile uint32_t o4_r1bad = 0, o4_cur = 0, o4_nses = 0, o4_barm = 0, o4_bsrc = 0, o4_sb = 0, o4_bfr = 0, o4_tA = 0, o4_bgap = 0, o4_rawb = 0, o4_rbn = 0;
static volatile uint32_t o4_nfr = 0, o4_nA = 0, o4_nB = 0, o4_nBd = 0, o4_bskip = 0, o4_unf = 0, o4_geo_bad = 0, o4_cpdv = 0, o4_dumped = 0, o4_dumpn = 0, o4_rb[7];
static volatile int32_t o4_c4[2][3];      /* ch4 (ML slurp snimku N+1) pri CBR RD: [0] konec bloku A (R2), [1] konec RD — radek RAW: posl., min, max */
static volatile uint32_t o4_c4n[2][2];    /* pocet vzorku (ch4 bezi), ch4 necinny */
static volatile uint32_t o4_pyn[5], o4_pyskip = 0, o4_job[5];   /* FX186: presmerovani sel 7..B (AW + GR) na uroven, mimo pool; job[0..4] developu pri AW sel 0xD (readback) */
#define PH0_NB 62u                       /* FX185 PH0 (ph0_tick u a1a_tick): bloky 256 KB oblasti FIRE poolu A/B */
static uint32_t ph0_h[2][PH0_NB], ph0_m[2][4][2], ph0_nc[4], ph0_t = 0, ph0_cat = 0, ph0_have = 0;
/* FX187 RAW2 (memory research_2026_10_16_raw2/SYNTEZA.md): druhy RAW buffer = mlv_lite fullsize_buffers[0] (pasivni export, 11 372 816 B pri 3.3K 14 b; mimo REC necinny).
 * v1_stop (STOP x5): r2_done = cil posledniho slurpu (hotovy snimek N); slr_hook: slurp N+1 do r2_done ^ 1 (jen z vychoziho RAW1, !REC, a1, 1639); e2_hook_in: RD z r2_done.
 * Nezavisle na poradi slurp × e2_hook_in (0,3–0,7 ms, nezaruceno). RAW2 plati az po 1. celem zapisu (r2_ok bit 1). Paka raw2_on (.data). */
extern volatile uint32_t __attribute__((weak)) mlvl_fs0, mlvl_fs0_sz, mlvl_fs0_gen;
static volatile uint32_t __attribute__((used, section(".data"))) raw2_on = 1;
static volatile uint32_t r2_act = 0, r2_fs = 0, r2_gen = 0, r2_tgt = 0, r2_done = 0, r2_wr = 0, r2_ok = 1, r2_n[2], r2_skip = 0, r2_inv = 0, r2_rd[2], r2_nact = 0;
static volatile uint32_t o4_c4x[2];   /* FX187: ch4 pri CBR RD mimo cteny buffer (= RAW2 funguje) */
/* FX188 recon: o4_ckab 1 = ON sezeni stridaji kopii POZDNI (A, z e2_hook_in snimku k+1 = FX185–187) a CASNOU (B, HP casovac po AW sel 0xD developu k, hned po konci zapisu);
 * citace: start kopie po AW, rezerva konec kopie → GetRead (LCD) tehoz bufferu, zavod (GetRead behem kopie do nej), bez kopie (GetRead bufferu bez cerstve kopie);
 * otisk RAW zdroje RD pri startu (e2_hook_in) a konci RD (CBR): zmena = buffer prepsan behem cteni (trhlina RAW) — zvlast RAW1 / RAW2. */
static volatile uint32_t __attribute__((used, section(".data"))) o4_ckab = 0;   /* FX189: produkt = CASNA kopie (FX188 [M] B zavod 0, user „uplne cisty“); 1 = ABAB test */
static volatile uint32_t o4_ck = 0, o4_cknses = 0, o4_cpbuf = 0, o4_cpend_buf = 0, o4_cpend_t = 0, o4_race = 0, o4_nocp = 0, o4_mgmin = 0xFFFFFFFFu, o4_mgmax = 0;
static volatile uint32_t o4_csmin = 0xFFFFFFFFu, o4_csmax = 0, o4_epo = 0, o4_etaw = 0, o4_etry = 0, o4_etmax = 0, o4_eto = 0, o4_erun = 0, o4_ekick = 0, o4_midl = 0;
static volatile uint32_t o4_h0 = 0, o4_hsrc = 0, o4_rch[2], o4_rsm[2];
/* FX190 recon „obcasne trhnuti“: vadny snimek O4 = RD do STOP neohlasil konec (o4_unf). Zaznam (max 12 za zapnuti) + radek do BOOTFIX hned z rl_task. */
typedef struct { uint32_t t, fr, age, st, rds, rdp, src, c13, c14, to, hpr, sl, cpb, rw; } o4ev_t;
static o4ev_t o4_ev[12];
static volatile uint32_t o4_evn = 0, o4_evp = 0, o4_thk = 0, o4_hpr = 0, o4_sl0 = 0, o4_rwn = 0, o4_rwunf = 0, o4_rwage = 0, o4_rwrd = 0, o4_hpbad = 0;
static void o4_rwnote(void)   /* FX190: e6_rewind v 1639 (ch13/14 bezi pri SSLT stop) — kdy a zda RD bezel */
{
    o4_rwn++; o4_rwage = (uint32_t)get_us_clock() - o4_thk; o4_rwrd = MEM(0xC0F30A00u) & 1u; if (o4_barm) o4_rwunf++;
}
static volatile uint32_t a1t_zb = 0, a1t_zb_t0 = 0, a1t_nzb = 0, a1t_nzbg = 0;   /* FX179: cerno pri prechodu cely zaber → 5× (od lupy do crop_zm_done + 200 ms) */   /* FX176: a1t_ninv = cerny snimek zahozen (LV vypnuto) */   /* FX174: a1t_nclr = cerne prave pulky (zive faze 1636) */
static void x5cp_rcbr(void *c) { (void)c; x5cp_flag = 1; give_semaphore(x5cp_done); }
static void x5cp_wcbr(void *c) { (void)c; }
static void *r5cp_start(void)   /* FX232: jako ML edmac_copy_rectangle_cbr_start (16 B/prenos, spojeni 6), ale kanaly 0x1D → 0x21 (volne pro 5D3 dle edmac-memcpy.c); kanaly musi stat */
{
    if ((x5cp_w * x5cp_h) & 15u) return 0;   /* ML: w·h mod 16 (jinak EDMAC nejde zastavit) */
    if (edmac_get_state(R5_RCH) || edmac_get_state(R5_WCH)) { r5cp_busy++; return 0; }
    const uint32_t s = (x5cp_src & 0x1FFFFFFFu) + x5cp_x, d = (x5cp_dst & 0x1FFFFFFFu) + x5cp_x;
    RegisterEDmacCompleteCBR(R5_RCH, x5cp_rcbr, 0); RegisterEDmacAbortCBR(R5_RCH, x5cp_rcbr, 0); RegisterEDmacPopCBR(R5_RCH, x5cp_rcbr, 0);
    RegisterEDmacCompleteCBR(R5_WCH, x5cp_wcbr, 0); RegisterEDmacAbortCBR(R5_WCH, x5cp_wcbr, 0); RegisterEDmacPopCBR(R5_WCH, x5cp_wcbr, 0);
    ConnectWriteEDmac(R5_WCH, 6u); ConnectReadEDmac(R5_RCH, 6u);
    struct edmac_info si; memset(&si, 0, sizeof(si)); si.xb = x5cp_w; si.yb = x5cp_h - 1u; si.off1b = x5cp_pitch - x5cp_w;
    struct edmac_info di = si;
    SetEDmac(R5_RCH, (void *)s, &si, 0x40001000);   /* EDMAC_16_BYTES_PER_TRANSFER (= ML edmac_memcpy_flags 5D3) */
    SetEDmac(R5_WCH, (void *)d, &di, 0x40001000);
    StartEDmac(R5_WCH, 0); StartEDmac(R5_RCH, 2);
    return (void *)d;
}
static void r5cp_cleanup(void)
{
    UnregisterEDmacCompleteCBR(R5_RCH); UnregisterEDmacAbortCBR(R5_RCH); UnregisterEDmacPopCBR(R5_RCH);
    UnregisterEDmacCompleteCBR(R5_WCH); UnregisterEDmacAbortCBR(R5_WCH); UnregisterEDmacPopCBR(R5_WCH);
}
static void x5cp_task(void)
{
    while (1) {
        if (take_semaphore(x5cp_sem, 0) != 0) continue;   /* bez timeoutu: po vypinaci zadna cinnost (hak job ma fx_pwr_ev) */
        if (x5cp_quit) { x5cp_alive = 0; return; }   /* FX172: konec ulohy (m0_tick, mimo 3273/1636 ≥ 2 s, bez rozpracovane kopie) */
        uint32_t t0 = (uint32_t)get_us_clock();
        const uint32_t own = (r5_cp && r5cp_lk) ? 1u : 0u;   /* FX232: vlastni kanaly 0x1D/0x21 (zamek kanalu + spojeni 6) — mimo kanaly TTL */
        if (own) { if (LockEngineResources(r5cp_lk) & 1u) { r5cp_lkfail++; x5cp_busy = 0; continue; } }
        else edmac_memcpy_res_lock();
        uint32_t t1 = (uint32_t)get_us_clock(); x5cp_lk_last = t1 - t0; if (x5cp_lk_last > x5cp_lk_max) x5cp_lk_max = x5cp_lk_last;
        /* X5T12 R1 (SAMEFRAME_REC.md): mlv_lite bere zamek PRED RECORDING ⇒ muzeme cekat cely REC a po nem kopirovat stara data tesne pred PauseLiveView
         * ⇒ po zamku znovu overit: LV bezi, nenahrava se, rezim 3273, zadost mladsi nez 50 ms. */
        if ((RECORDING && !(own && r5_keep)) || !lv || LV_PAUSED || (x5_wm != 3273u && x5_wm != 1636u && !x5_o4(x5_wm)) || t1 - x5cp_req_t > 50000u) { x5cp_stale++; if (own) UnLockEngineResources(r5cp_lk); else edmac_memcpy_res_unlock(); x5cp_busy = 0; continue; }   /* CZ3: + 1799; FX232: za REC jen vlastni kanaly */
        x5cp_flag = 0;
        void *r = own ? r5cp_start() : edmac_copy_rectangle_cbr_start((void *)x5cp_dst, (void *)x5cp_src, (int)x5cp_pitch, (int)x5cp_x, 0, (int)x5cp_pitch, (int)x5cp_x, 0, (int)x5cp_w, (int)x5cp_h, x5cp_rcbr, x5cp_wcbr, 0);   /* CZ3: rozteč sady */
        if (r) {
            uint32_t tw = (uint32_t)get_us_clock();
            while (!x5cp_flag && (uint32_t)get_us_clock() - tw < 100000u) take_semaphore(x5cp_done, 20);   /* stare „give“ jen probudi smycku */
            if (!x5cp_flag) { if (own) { AbortEDmac(R5_RCH); AbortEDmac(R5_WCH); } else { AbortEDmac(0x19u); AbortEDmac(0x11u); } x5cp_to++; }
            else { x5cp_n++; if (own) r5cp_n++; }
            if (own) r5cp_cleanup(); else edmac_copy_rectangle_adv_cleanup();
        } else x5cp_fail++;
        if (own) UnLockEngineResources(r5cp_lk); else edmac_memcpy_res_unlock();
        uint32_t dt = (uint32_t)get_us_clock() - t1;
        x5cp_last = dt; if (dt > x5cp_max) x5cp_max = dt; if (dt < x5cp_min) x5cp_min = dt;
        if (x5_o4(x5_wm)) { o4_cpend_buf = o4_cpbuf; o4_cpend_t = (uint32_t)get_us_clock(); }   /* FX188: kopie do o4_cpbuf hotova */
        x5cp_busy = 0;
    }
}
static void x5cp_kick(void)   /* z haku startu develop jobu k: develop k-1 je hotovy; kopie nezapisovane pulky (k-1 buffer → k buffer) */
{
    if (RECORDING || !x5cp_sem || !x5cp_alive || x5cp_busy || !&edmac_copy_rectangle_cbr_start || !&edmac_memcpy_res_lock) { x5cp_skip++; return; }
    uint32_t po = x5_cur_po & 1u;
    x5cp_dst = (po ? DEVB_BASE_X5 : DEVA_BASE_X5) + 0x2000u;
    x5cp_src = (po ? DEVA_BASE_X5 : DEVB_BASE_X5) + 0x2000u;
    {   const x5w_t *e = x5w_find(x5_wm); uint32_t wd = e ? e->wd : 1984u, wp = e ? e->wp : 3264u;   /* FX172: z tabulky (3273: 0/3968, 2560 × 768 = beze zmeny) */
        x5cp_x = x5_cur_t ? 0u : wd * 2u;   /* prava dlazdice [wp−wd,wp) ⇒ kopie [0,wp−wd); leva [0,wd) ⇒ kopie [wd,wp) */
        x5cp_w = (wp - wd) * 2u; x5cp_h = (e && e->h) ? e->h - 16u : 768u; }
    x5cp_pitch = 6528u;
    x5cp_req_t = (uint32_t)get_us_clock(); x5cp_busy = 1; give_semaphore(x5cp_sem);
}
static void x5cp_kick_e(void)   /* FX173 casna kopie (start SSLT snimku k, a1T): cerstva pulka developu k−1 (buffer cur_po) do druheho bufferu (k) na tutez pozici; develop k pak
                                 * zapise druhou pulku. LCD buffer k ted nezobrazuje (zobrazuje k−1 od dokonceni developu k−1, ~35 ms) ⇒ kopie hotova driv, nez ho LCD vezme. */
{
    if (RECORDING || !x5cp_sem || !x5cp_alive || x5cp_busy || !&edmac_copy_rectangle_cbr_start || !&edmac_memcpy_res_lock) { x5cp_skip++; return; }
    const x5w_t *e = x5w_find(x5_wm); uint32_t wd = e ? e->wd : 1632u, wp = e ? e->wp : 3264u, po = x5_cur_po & 1u;
    x5cp_src = (po ? DEVB_BASE_X5 : DEVA_BASE_X5) + 0x2000u;
    x5cp_dst = (po ? DEVA_BASE_X5 : DEVB_BASE_X5) + 0x2000u;
    x5cp_x = x5_cur_t ? (wp - wd) * 2u : 0u; x5cp_w = wd * 2u; x5cp_h = (e && e->h) ? e->h - 16u : 768u; x5cp_pitch = 6528u;   /* cerstva pulka: L [0,wd), R [wp−wd,wp) */
    x5cp_req_t = (uint32_t)get_us_clock(); x5cp_busy = 1; a1t_kne++; give_semaphore(x5cp_sem);
}
static void x5cp_kick_o4p(uint32_t po, uint32_t taw)   /* FX188: buffer po + cas AW jeho developu */   /* FX185 O4 (PLAN §4): z e2_hook_in a1 snimku k+1 — develop k (buffer cur_po) hotov ⇒ R blok (DEV r. O4_H + 2·O4_M .., levych 3264 B) do prave pulky
                                 * radku 0..O4_H−1 tehoz bufferu; LCD ho cte ~41 ms po AW k [M FX173] ⇒ okno ~17–30 ms, kopie 2,9–14 ms [M 1636] */
{
    if ((RECORDING && !(r5_keep && r5_cp && r5cp_lk)) || !x5cp_sem || !x5cp_alive || x5cp_busy || !&edmac_copy_rectangle_cbr_start || !&edmac_memcpy_res_lock) { x5cp_skip++; return; }   /* FX232: za REC jen vlastni kanaly */
    if (MEM(0xC0F04A00u) & 1u) { o4_cpdv++; return; }   /* vystup developu (ch 0x0A) jeste bezi ⇒ R blok neuplny, kopii vynechat */
    uint32_t b = ((po & 1u) ? DEVB_BASE_X5 : DEVA_BASE_X5) + 0x2000u, d = (uint32_t)get_us_clock() - taw;
    if (d < o4_csmin) o4_csmin = d;
    if (d > o4_csmax) o4_csmax = d;
    o4_cpbuf = b;
    x5cp_pitch = o4q->wpb; x5cp_src = b + (O4_H + 2u * O4_M) * o4q->wpb; x5cp_dst = b + o4q->cpw; x5cp_x = 0u; x5cp_w = o4q->cpw; x5cp_h = O4_H;   /* 1639 +0x415800 → +3264, 3264 B × 608; CZ3 1799 +0x444000 → +3584, 3584 B × 576 (w·h mod 16 = 0) */
    x5cp_req_t = (uint32_t)get_us_clock(); x5cp_busy = 1; a1t_kne++; give_semaphore(x5cp_sem);
}
/* FX188 casna kopie (sezeni B): HP casovac od AW sel 0xD developu k (O4) — ceka, az vystup developu (ch 0x0A) dobehne, pak kopie R bloku hned (~15–20 ms drive nez z e2_hook_in k+1).
 * Hotovo = kanal stoji a (byl viden v behu nebo ukazatel za r. 1200 bufferu). Max 60 × 300 us. Po vypinaci / mimo a1 / za REC nic (pravidlo 1). */
static void o4_etick(int last_expiry, void *priv)
{
    (void)last_expiry; (void)priv;
    if (fx_pwr_ev || !x5a1_on || !x5_o4(x5_wm) || (RECORDING && !r5_keep)) return;   /* CZ3: + 1799; FX232: za REC s R5 */
    uint32_t b = ((o4_epo & 1u) ? DEVB_BASE_X5 : DEVA_BASE_X5) + 0x2000u, run = MEM(0xC0F04A00u) & 1u, p = (MEM(0xC0F04A08u) & 0x1FFFFFFFu) | 0x40000000u;
    if (run) o4_erun = 1u;
    if (run || !(o4_erun || (p >= b + (2u * O4_H + 2u * O4_M - 64u) * o4q->wpb && p < b + 0x880000u))) {   /* CZ3: konec vystupu − 64 r. (1639: 1200 r. × 6528 jako drive) */
        if (++o4_etry < 60u) { SetHPTimerAfterNow(300, o4_etick, o4_etick, 0); return; }
        o4_eto++; return;
    }
    if (o4_etry > o4_etmax) o4_etmax = o4_etry;
    o4_ekick++; x5cp_kick_o4p(o4_epo, o4_etaw);
}
static void x5_win_write(uint32_t t)   /* okno 383D4/DC hned (MMIO + stin, jako x4_force / Canon FUN_ff290c80) */
{
    uint32_t x1 = t ? 349u : 29u, v1 = 0x822A8000u | x1, v2 = 0x85428000u | (x1 + 507u), sb = *(volatile uint32_t *)(0x00029B7Cu + 8u);
    *(volatile uint32_t *)0xC0F383D4u = v1; *(volatile uint32_t *)0xC0F383DCu = v2;
    if (sb) { *(volatile uint32_t *)((0xC0F383D4u & 0x3FFFFu) | sb) = v1; *(volatile uint32_t *)((0xC0F383DCu & 0x3FFFFu) | sb) = v2; }
}
static inline uint32_t x5_act(void)
{
    if (!&crop_preset_index || (crop_preset_index != 3 && crop_preset_index != 5) || !&crop_x5_w) return 0;
    uint32_t w = (uint32_t)crop_x5_w;
    if ((crop_preset_index == 5) != (w == 1795u || w == 1799u)) return 0;   /* CZ1/CZ3: sady 1795/1799 jen v CENTER_Z (3.5K), sady 33K jen v 3.3K */
    return (x5w_find(w) && w == x5t_w) ? w : 0u;
}
static inline uint32_t x5_full(uint32_t a) { return (a == 1635u || a == 1636u || a == 1637u || a == 1639u || a == 1641u || a == 1795u || a == 1799u) ? 1u : 0u; }   /* CZ1: + 3.5K Fast; CZ3: + 3.5K Full */   /* FX191: + 2K */   /* FX181: + Half; FX185: + O4 (Full24 test) */   /* FX172: „3.3K full“ (1635) i „3.3K full sharp“ (1636 a1T) — automat, klavesy, F10 */
static uint32_t __attribute__((aligned(32))) x5_S[0x120 / 4], x5_M[0x60 / 4];
/* FX161 (vyska_a1 §2): citace + readback sady vysky — SSLT stin (x5_sslt), slot SSDEV (x5_ssd_hook), radky te2 (x5_te2_tick) */
static volatile uint32_t x5hh_sl = 0, x5hh_sd = 0, x5hh_te2 = 0, x5hh_rb[4];
#define X5AB_OFF 0xB80u   /* X5T16: offset proudu B L0/L1 (Canon 0x800) */
static volatile uint32_t x5ab_sl = 0, x5ab_n = 0, x5ab_bad = 0, x5ab_skip = 0;
static volatile uint32_t x5l1_live = 0, x5l1_sub = 0, x5l1_n = 0, x5j_all = 0;   /* X5L1: slot predany EEKO je „L1 base“ (ply_hook posouva adresy urovni) */
static volatile uint32_t x5l1_rb[4];   /* X5L1c: readback slotu po zapisu: blok 0 +0x40 (xb), +0x60 (pady), +0x13C (wd), +0x150 (wp) */
static volatile uint32_t x5py_adr[10], x5py_n = 0;
/* X5L1k (FX137 [M]: vystup developu 3288 BITOVE stejny 30 s ⇒ zamrzly vstup; snimky: cmd3 vzdy sada A 0x4CE/0x4AE, zivy S SSLT vzdy sada B 0x520/0x500):
 * PASIVNI kruhy sad pyramidy — AllocateWrite (zapis SSLT) a GetRead (cteni develop) sel 7 (L0) / 8 (L1) a adresy L0/L1 ve zprave cmd3.
 * zaznam = (t ms & 0xFFFFF) << 12 | typ << 8 | sel << 4 | sada (1 = pool A 0x4AE00000, 2 = pool B 0x50000000, 3 = jiny); typ 1 AW, 2 GR, 3 cmd3 L0, 4 cmd3 L1. */
#define X5PR_N 48
static volatile uint32_t x5pr[X5PR_N], x5pr_n = 0;
static inline uint32_t x5pr_set(uint32_t a) { a &= 0x1FFFFFFFu; return (a >= 0x0AE00000u && a < 0x10000000u) ? 1u : (a >= 0x10000000u && a < 0x15500000u) ? 2u : 3u; }
static inline void x5pr_put(uint32_t typ, uint32_t sel, uint32_t set) { uint32_t i = x5pr_n; x5pr[i % X5PR_N] = ((((uint32_t)get_ms_clock()) & 0xFFFFFu) << 12) | (typ << 8) | ((sel & 0xFu) << 4) | (set & 0xFu); x5pr_n = i + 1u; }   /* X5L1d: adresy urovni L0..L4 A/B ze zpravy cmd3 (po AB, PRED posunem L1) — pro pasivni dump pyramidy v M0 */
static volatile uint32_t x5_sl_n = 0, x5_sl_w = 0, x5_sl_ign = 0, x5_dev_mv = 0;
/* X5L1r (FX143 [M]: HEADERROR 0x40 SMO FIFO kazdy snimek od Ws 2576, 2064 OK; casovace A/B bez vlivu; research_2026_10_13_SMO_FIFO/R1_ROM.md [K]:
 * delka radku urovne na proud = ((lvlW + pad) · vzorky · bpp >> 3) / 2 (FUN_0050db78, T874 = {10,12,14,16}), FX143 38464: 1904 B OK / 2352 B fail):
 * TEST formatu zapisu L0/L1 do deskriptoru S (+0x7C L0, +0x80 L1: 2 = 14 b nativ, 1 = 12 b, 0 = 10 b; driver sam prepocte 38434/38464/CLCSIZE).
 * Ctenari (develop cmd3, EEKO) NEprepnuti ⇒ obraz nesmysl — meri se jen SMO FIFO / ctx+3C / alloc (mez v bajtech na proud vs v pixelech).
 * 0xFF = beze zmeny (vychozi), nastavuje jen tester. */
static volatile uint32_t x5_fmt = 0xFFu, x5_fmt_n = 0;
/* X5L1u (FX147, R4_VYSKA [E+M]): skoky L2/L3/L4 v S (+0xD4/D8/DC = 0x370/0x40/0x20 z ROM pro sirku 1168) ⇒ pri 3288 L2 pres L3, L3 do L4, L4 o 0x550 B do sel 0x16
 * (pool A, cil kopie Canonu pri startu LV). 1 = skoky 0 (emulace FF344BD0 FX147: meni JEN 384CC/384FC/3852C, CLCSIZE beze zmeny). Nastavuje jen tester (Z7). */
static volatile uint32_t x5_skip0 = 0, x5_skip0_n = 0;
/* X5L1v (FX148, research_2026_10_14_3k3_nahled/R5_V_CHROMA.md [E+M]): V vystupu developu svisle 2× (cyan/magenta lemy) = H_SUSNEXT: SUSAN-0 ma „dalsi uroven“
 * (slot +0x178 = L2 196×824 ⇒ C0F3ADB4 0x00C40346), ale ctecky urovni 1–4 jsou v 3288 vypnute. 0 = dnes (196×824, +0x17C ROM), 1 = V0 bez dalsi urovne
 * (+0x178 = +0x17C = 0 jako Canon sloty k0/k7; emulace: jen ADB4 → 0x0E, ADB8 → 0, 0 assertu), 2 = V1 kontrola (+0x178 = 392×1608 ⇒ ADB4 0x01880656).
 * Jen pri initu (x5_ssd_hook — B1458: zapis sady za behu zabije develop). Nastavuje jen tester (Z3/Z5/Z6). */
static volatile uint32_t x5_vnx = 0, x5_vnx_n = 0, x5_vnx_ap = 0, x5_vnx_rb[2], x5_vnx_o17c = 0x00200020u, x5_vnx_have = 0;
/* X5L1v (FX148, R6_C_KANALY.md [K+E]): YC struktura pyramidy P6 = 6. argument SSLT_DRV_SetBaseParam (x5 0xFF9601D8 → FF690150 → C0F3817C..88).
 * 0 = ROM, 1 = [5] = 0 (C0F38184 bit 16), 2 = [7] = 0x4000 (C0F38188 lo — zisk C0?). Emulace p6_levers.py: kazda jen svuj registr, 0 assertu.
 * Kopie pri initu pres stack[1] (patch.h: 5./6. argument = stack[0]/[1]) jen kdyz tam je ROM adresa x5; jinak nic + citac. Nastavuje jen tester (Z8/Z9). */
static volatile uint32_t x5_p6v = 0, x5_p6_n = 0, x5_p6_bad = 0, x5_p6_seen = 0;
static uint32_t __attribute__((aligned(32))) x5_P6[16];
#define X5_P6_ROM 0xFF9601D8u
/* FX165 L1C (memory research_2026_10_15_ostry_nahled/R5 §3 — recon „Bayer L1“): S+0x68+4L = pocet slozek urovne L (0 = 1 slozka, 1 = YC, 2 = 4) [K SSLT_DRV_SetBaseParam + E].
 * 1 = L1 (S+0x6C, ROM 1) → 0 PRI INITU (Pause/Resume), develop beze zmeny (1 promenna). Emulace V624 (analysis_fx165_l1c/e1_sslt_l1c_v624.py): meni JEN
 * C0F38444 01010101 → 01010102 a C0F38494 0x620 → 0x310 (radek L1 na proud), 0 assertu. Vychozi 0, jen tester (krok Z12). */
static volatile uint32_t __attribute__((used, section(".data"))) x5_l1c = 0;
static volatile uint32_t x5_l1c_n = 0, x5_l1c_pre = 0xFFFFFFFFu;
static volatile uint32_t x5_iw = 0;   /* CZ3: sada, se kterou se naposledy inicializovala cesta x5 (0 = nativ) — cerny start 3.5K az po initu se sadou */
static void x5_sslt(uint32_t *regs, uint32_t *stack)
{
    if (regs[0] != 0xFF9600BCu) return;   /* x5 deskriptor S (x10 = 0xFF961DFC nesahat) */
    uint32_t w = x5_act();
    x5_iw = (w && regs[2] == 0xFF960060u) ? w : 0u;
    if (!w || regs[2] != 0xFF960060u) { if (w) x5_sl_ign++; return; }
    for (int k = 0; k < (int)(0x11Cu / 4u); k++) x5_S[k] = MEM(regs[0] + 4u * (uint32_t)k);
    for (int k = 0; k < (int)(0x5Cu / 4u); k++) x5_M[k] = MEM(regs[2] + 4u * (uint32_t)k);
    const x5w_t *e5 = x5w_find(w); if (e5) w = e5->sw;   /* X5T7: SSLT/pyramida vzdy cely radek */
    if (e5 && e5->ab) { x5_S[0xA4 / 4] = X5AB_OFF; x5_S[0xA8 / 4] = X5AB_OFF; x5ab_sl++; }   /* X5T16: proud B L0/L1 (ROM 0x800) */
    x5_S[0x14 / 4] = w + 16u;                       /* Ws: 1168 → 1920 */
    x5_M[0x20 / 4] = w + 44u; x5_M[0x3C / 4] = w + 44u;   /* okno: 1196 → 1948 */
    if (e5 && e5->h) { x5_S[0x1C / 4] = e5->h; x5_M[0x24 / 4] = e5->h + 8u; x5_M[0x40 / 4] = e5->h + 7u; x5hh_sl++; }   /* FX161: vyska (ROM 784 / 792 / 791), jen sady vysky */
    if (x5_fmt <= 2u) { x5_S[0x7C / 4] = x5_fmt; x5_S[0x80 / 4] = x5_fmt; x5_fmt_n++; }   /* X5L1r: TEST format L0/L1 */
    if (x5_skip0) { x5_S[0xD4 / 4] = 0u; x5_S[0xD8 / 4] = 0u; x5_S[0xDC / 4] = 0u; x5_skip0_n++; }   /* X5L1u: TEST skoky L2/L3/L4 = 0 */
    if (x5_p6v && stack) {   /* X5L1v: TEST YC struktura P6 (kopie, 1 pole) */
        x5_p6_seen++;
        if (stack[1] == X5_P6_ROM) {
            for (int k = 0; k < 16; k++) x5_P6[k] = MEM(X5_P6_ROM + 4u * (uint32_t)k);
            if (x5_p6v == 1u) x5_P6[5] = 0u; else if (x5_p6v == 2u) x5_P6[7] = 0x4000u;
            stack[1] = (uint32_t)x5_P6; x5_p6_n++;
        } else x5_p6_bad++;
    }
    if (x5_l1c) { x5_l1c_pre = x5_S[0x6C / 4]; x5_S[0x6C / 4] = 0u; x5_l1c_n++; }   /* FX165 L1C: TEST L1 1 slozka (ROM 1 = YC) */
    regs[0] = (uint32_t)x5_S; regs[2] = (uint32_t)x5_M;
    x5_sl_n++; x5_sl_w = w;
}

/* X5T7 — HACEK NA START DEVELOP JOBU (SSDEV_StartSsDevelopPath 0xFF34310C, orig 0xE92D4070 push {r4,r5,r6,lr}; r0 handle, r1 job 0x46690, 1× za snimek;
 * cmd3 nese jen adresy: job[0..4] = pyramida L0..L4 (L0 B = job[0] + 0x800), job[6] (+0x18) = develop OUT — TWO_PASS.md, precedens B1271).
 * Prava dlazdice (x0 = 1280): vstupy += 1280·0,875 / 640·1,75 / 320·4 / 160·4 / 80·4 B = 1120/1120/1280/640/320, vystup += 2·1280 = 2560 B.
 * Strídani (tile 2): parita = pool L0 sady (job[0] v poolu B ⇒ prava). Neprepsany job (Canon ho neobnovil) se pozna podle nasi posledni hodnoty a vrati. */
static const uint32_t x5j_off[7] = { 1120u, 1120u, 1280u, 640u, 320u, 0u, 2560u };
static uint32_t x5j_org[7], x5j_wr[7] = { 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu };
static volatile uint32_t x5j_n = 0, x5j_r = 0, x5j_l = 0, x5j_undo = 0, x5j_j0 = 0, x5j_j6 = 0, x5j_h85 = 0;
static volatile int x5j_ret = -99;
/* X5T15 V0b — 2 develop joby za snimek pres matici SsDevelopStage (overeno ROM 12.10.: matice 0xFF8055BC bunka 13 = {1, 0xFF184450}; dispecer FFA080AC
 * nastavi stav = next PRED volanim (BLX r3) ⇒ SetState 3 v handleru vyhraje; PathComplete vraci *(ctx[1]+8) = obj; typ obj[0] == MEM(0x22F08);
 * StartSsDevelopPath pri handle[0x85] == 1 jen posle cmd3 + kick, zadny priznak „bezi“). ctx 0x26408: [1]+8 = obj, [3] = handle. */
#define X5D_MAT_ROM 0xFF8055BCu
#define X5D_PC_ROM  0xFF184450u
static uint32_t x5d_mat[50];
static volatile uint32_t x5d_obj = 0, x5d_inst = 0, x5d_uninst = 0, x5d_bad = 0, x5d_pass = 0, x5d_inner = 0, x5d_h = 0, x5d_t0 = 0, x5d_t1 = 0;
static volatile uint32_t *x5d_job = 0;
static volatile uint32_t x5d_js = 0, x5d_n = 0, x5d_n2 = 0, x5d_fail = 0, x5d_skip = 0, x5d_hang = 0;
static volatile uint32_t x5d_dl = 0, x5d_dlmin = 0xFFFFFFFFu, x5d_dlmax = 0, x5d_dr = 0, x5d_drmin = 0xFFFFFFFFu, x5d_drmax = 0, x5d_r = 0;
/* X5T16 diagnostika 1-shot: osa (t us, udalost, hodnota) — 1 L done, 2 pred kickem, 3 po kicku, 4 navrat startu, 5 R done, 6 zmena stavu EEKO (engio hak),
 * 7 strazce post, 8 start jobu, 9 handle[0x85]; stav = MEM(0x41E806F0 + 0x38) (FUN_01e1b938: 4 kick, 8 bezi, 0x10 case 0x22, 1/2 dilci ulohy). */
#define X5D_EK 0x41E806F0u
static volatile uint32_t x5d_shot = 0, x5d_trk = 0, x5d_mode = 0, x5d_resc = 0, x5d_tl_n = 0, x5d_eklast = 0xFFFFFFFFu;
static uint32_t x5d_tl[48][3], x5d_ek1[16], x5d_ek3[16], x5d_ekw[16];
static void x5d_ev(uint32_t ev, uint32_t v) { uint32_t i = x5d_tl_n; if (i < 48u) { x5d_tl[i][0] = (uint32_t)get_us_clock(); x5d_tl[i][1] = ev; x5d_tl[i][2] = v; x5d_tl_n = i + 1u; } }
static void x5d_snap(uint32_t *b) { for (int k = 0; k < 16; k++) b[k] = MEM(X5D_EK + 4u * (uint32_t)k); }
static void x5d_poll(void) { uint32_t st = MEM(X5D_EK + 0x38u); if (st != x5d_eklast) { x5d_eklast = st; x5d_ev(6u, st); } }
/* X5AT odlozeny kick prave dlazdice: L done ⇒ stav 3 + HP timer x5k_delay us ⇒ semafor ⇒ uloha lvfix_x5k: start s posunutym jobem, pak az 3 ms
 * detektor ch 0x0A (C0F04A00 bit0 bezi nebo zmena adresy C0F04A08 = EEKO kanal naprogramoval ⇒ cesta startovala); nestart ⇒ dalsi pokus (max 4).
 * Ztraceny kick (stav 0xC) se po smazani bitu 8 zmeni na 4 ⇒ dalsi kick (4|4 == 4) ho spusti. */
#define X5K_E0 0xC0F04A00u
#define X5K_E8 0xC0F04A08u
static volatile uint32_t x5k_skip = 0, x5k_rty = 0;   /* x5k_rty: opakovat kick jen s overenym detektorem (X3) */
static volatile uint32_t x5k_delay = 3000u, x5k_pend = 0, x5k_arm = 0, x5k_n = 0, x5k_ok = 0, x5k_retry = 0, x5k_nost = 0, x5k_lat = 0, x5k_latmax = 0, x5k_att = 0, x5k_t0 = 0;
static void *x5k_sem = 0;
static void x5k_cb(int last_expiry, void *priv) { (void)last_expiry; (void)priv; if (x5k_sem) give_semaphore(x5k_sem); }
static int x5d_done(int a, int b, int c, int d)   /* bunka (vstup 2, stav 3); bezi v uloze stage (tamtez odkud Canon vola start) */
{
    uint32_t now = (uint32_t)get_us_clock();
    x5d_n++;
    const x5w_t *e = x5w_find(x5_wm);   /* predpocitany rezim (m0_tick) — zadne x5_act() v ceste dokonceni */
    if (x5d_pass) {   /* dokoncena PRAVA ⇒ Canon jednou za snimek */
        uint32_t dt = now - x5d_t1; x5d_dr = dt; if (dt < x5d_drmin) x5d_drmin = dt; if (dt > x5d_drmax) x5d_drmax = dt;
        x5d_pass = 0; x5d_n2++;
        if (x5d_trk) x5d_ev(5u, MEM(X5D_EK + 0x38u));
    } else {
        uint32_t dt = now - x5d_t0; x5d_dl = dt; if (dt < x5d_dlmin) x5d_dlmin = dt; if (dt > x5d_dlmax) x5d_dlmax = dt;
        volatile uint32_t *job = x5d_job;
        int one = (e && e->tile == 14u && !x5d_shot && x5d_js >= 48u) ? 1 : 0;   /* X5T16: 1-shot */
        int dly = (e && (e->tile == 16u || (e->tile == 15u && x5k_arm))) ? 1 : 0;   /* X5AT: odlozeny kick */
        if (dly && !fx_pwr_ev && lv && !LV_PAUSED && !RECORDING && job && x5d_h && x5d_obj && x5k_sem && !x5k_pend) {
            if (e->tile == 15u) x5k_arm = 0;
            x5d_pass = 1; x5k_pend = 1; x5d_t1 = now; x5k_t0 = now;
            MEM(x5d_obj + 0x1Cu) = 3u;   /* stav „bezi“ ⇒ dalsi „path done“ (prava) sem */
            SetHPTimerAfterNow((int)x5k_delay, x5k_cb, x5k_cb, 0);
            return (int)x5d_obj;
        }
        if (x5d_trk) x5d_ev(1u, MEM(X5D_EK + 0x38u));
        if (!fx_pwr_ev && e && (e->tile == 13u || one) && lv && !LV_PAUSED && !RECORDING && job && x5d_h && x5d_obj) {
            if (one) { x5d_shot = 1; x5d_trk = 12; x5d_tl_n = 0; x5d_eklast = 0xFFFFFFFFu; x5d_ev(1u, MEM(X5D_EK + 0x38u)); x5d_ev(9u, MEM(x5d_h + 0x214u)); x5d_snap(x5d_ek1); x5d_ev(2u, MEM(X5D_EK + 0x38u)); }
            uint32_t sv[8];
            for (int k = 0; k < 8; k++) sv[k] = job[k];
            for (int k = 0; k < 5; k++) job[k] = sv[k] + x5j_off[k];   /* L0..L4 + 1280 px */
            job[6] = sv[6] + 2560u; job[7] = sv[7] + 2560u;            /* reference (GetRead, ch 0x0A) i zapis (AllocateWrite, OUT1) */
            x5d_pass = 1; x5d_inner = 1; x5d_t1 = (uint32_t)get_us_clock();
            x5d_r = (uint32_t)((int (*)(void *, void *))0xFF34310Cu)((void *)x5d_h, (void *)job);   /* cmd3 + kick (payload se kopiruje) */
            x5d_inner = 0;
            if (x5d_trk) { x5d_ev(3u, MEM(X5D_EK + 0x38u)); x5d_ev(4u, x5d_r); x5d_snap(x5d_ek3); }
            for (int k = 0; k < 8; k++) job[k] = sv[k];
            if (x5d_r == 0u) { MEM(x5d_obj + 0x1Cu) = 3u; return (int)x5d_obj; }   /* stav zpet „bezi“ ⇒ dalsi „path done“ sem */
            x5d_pass = 0; x5d_fail++;   /* start selhal ⇒ normalni dokonceni */
        } else if (e && (e->tile == 13u || one)) x5d_skip++;
    }
    return ((int (*)(int, int, int, int))X5D_PC_ROM)(a, b, c, d);
}
/* X5L1c sonda (jen cteni): ctx 0x26408 (ROM FF1839E0): [0] = fronta jobu (FF4855E4(5): +8 kapacita, +0xC pocet), [1]+8 = obj SsDevelopStage (+0x1C stav,
 * typ obj[0] == MEM(0x22F08)). Predikce 3285: stav 3 trvale, fronta az 5; funkcni rezim: stav 1↔3, fronta 0–1. 0xFFFFFFFF = neplatny ukazatel. */
static uint32_t x5_stage(uint32_t *ty)
{
    uint32_t c1 = MEM(0x26408u + 4u); *ty = 0;
    if (c1 < 0x1000u || c1 >= 0x20000000u || (c1 & 3u)) return 0xFFFFFFFFu;
    uint32_t o = MEM(c1 + 8u);
    if (o < 0x1000u || o >= 0x20000000u || (o & 3u)) return 0xFFFFFFFFu;
    *ty = (MEM(o) == MEM(0x22F08u)) ? 1u : 0u;
    return MEM(o + 0x1Cu);
}
static uint32_t x5_jobq(uint32_t *cap)
{
    uint32_t q = MEM(0x26408u); *cap = 0;
    if (q < 0x1000u || q >= 0x20000000u || (q & 3u)) return 0xFFFFFFFFu;
    *cap = MEM(q + 8u);
    return MEM(q + 0xCu);
}
/* X5L1e (12.10. vecer, memory research_2026_10_12_L1_uroven/H4_SUSAN_TABULKY.md + FX131 L1DUMP): develop ze zakladu L1 (YC) = podstavec + magenta.
 * L1DUMP [M]: L1 slozka B = chroma se stredem ~4096; YC jednotka SUSAN urovne 1 ma v ROM tabulce AA08/AA0C = 0x10002000 (stred), Bayer tabulka jednotky 0
 * (blok 0, ted v YC rezimu) ma na odpovidajicim miste A450/A454 = 0. Tabulky NR posila ARM s KAZDYM jobem (FF34310C): job[0xF] == 1 ⇒ ROM, == 0 ⇒ ukazatele
 * job[0xA] C0F3D, job[0xB] SUSAN L0..L4 (blok 0xEF0: +0 L0 0x478, +0x478 L1, +0x764 L2, +0xA50 L3, +0xD3C L4), job[0xC] BI1|BI2, job[0xD] LUT, job[0xE] Postpro.
 * SERIE (jen 3287, zive bez restartu LV, tester): var 1 = P0 presne kopie ROM (nulova kontrola), 2 = P0 + A450/A454 = 0x10002000, 3 = P0 + A450..A45C = AA08..AA14 L1.
 * Hak na vstupu FF34310C (pred ctenim job[0xF]); navrat job[0xA..0xF] pri var 0 / mimo L1. Runtime volatile x5nr_var (tester), cetace seen/sub/rest. */
#define X5NR_SZ  (0xEF0u / 4u)
static uint32_t __attribute__((aligned(32))) x5nr_buf[3][X5NR_SZ], x5nr_bi[0x118u / 4u];
static volatile uint32_t x5nr_tst = 0;   /* X5L1g: 1 = tester ridi x5nr_var, jinak v L1 rezimu trvale var 4 (stred chroma, FX132/FX133 ABAB) */
static volatile uint32_t x5nr_var = 0, x5nr_ok = 0, x5nr_seen = 0, x5nr_sub = 0, x5nr_rest = 0, x5nr_f0 = 0xFFFFFFFFu, x5nr_sv = 0;
static uint32_t x5nr_svj[6], x5nr_wr[6] = { 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu }; static uint32_t *x5nr_job = 0;
/* X5L1f (FX132 [M]: puvodni job[0xF] = 0 ⇒ Canon v LV posila DYNAMICKE tabulky z ukazatelu jobu, ne ROM; P0 (ROM kopie) proto meni obraz; V2 A450/A454 = 0x10002000
 * posune chroma na 0 (U 90 → −1, V 69 → 1)). var 4 = ZIVE tabulky Canonu (job[0xA..0xF] beze zmeny) + jen blok SUSAN (job[0xB]) zkopirovany do dvojiteho bufferu
 * (zapis pres necache alias ⇒ EEKO cte RAM) s A450/A454 = 0x10002000 = 1 promenna proti OFF. Kontrola struktury zdroje: slovo 150 (A44C) = 0x0F2600B5. */
static uint32_t __attribute__((aligned(32))) x5nr_dyn[2][X5NR_SZ];
static volatile uint32_t x5p0_req = 0, x5p0_got = 0, x5p0_h = 0, x5p0_job[22];   /* X5L1u P0: kopie jobu Canonu PRED nasi substituci (x5_job_hook) */
static volatile uint32_t x5nr_s6 = 0, x5nr_s97 = 0, x5nr_s149 = 0, x5nr_saa0 = 0;   /* X5L1h readback zdroje */
static volatile uint32_t x5nr_db = 0, x5nr_dyn_n = 0, x5nr_dyn_bad = 0, x5nr_src = 0, x5nr_s151 = 0xFFFFFFFFu, x5nr_s152 = 0xFFFFFFFFu, x5nr_s150 = 0;
static int x5nr_fill(void)   /* 1× z testeru: kopie ROM tabulek (idx 0 = idx 1 = idx 2, overeno H4) + varianty; 1 = ROM sedi */
{
    static const uint32_t src[5] = { 0xFF942FD4u, 0xFF943D3Cu, 0xFF944600u, 0xFF944EC4u, 0xFF945788u }, len[5] = { 0x478u, 0x2ECu, 0x2ECu, 0x2ECu, 0x1B4u };
    uint32_t o = 0;
    for (int l = 0; l < 5; l++) { memcpy((uint8_t *)x5nr_buf[0] + o, (const void *)src[l], len[l]); o += len[l]; }
    memcpy((uint8_t *)x5nr_bi, (const void *)0xFF945CA4u, 0x8Cu); memcpy((uint8_t *)x5nr_bi + 0x8Cu, (const void *)0xFF945E48u, 0x8Cu);
    const uint32_t *l0 = x5nr_buf[0], *l1 = x5nr_buf[0] + 0x478u / 4u;   /* A400 = slovo 0x83; A44C = 150, A450 = 151; L1 AA00 = slovo 0x60 */
    if (l0[150] != 0x0F2600B5u || l0[151] || l0[152] || l0[153] || l0[154] || l1[0x60] != 0x1Fu || l1[0x61] != 0x0F2600B5u || l1[0x62] != 0x10002000u || l1[0x63] != 0x10002000u) return 0;
    memcpy(x5nr_buf[1], x5nr_buf[0], sizeof(x5nr_buf[0])); memcpy(x5nr_buf[2], x5nr_buf[0], sizeof(x5nr_buf[0]));
    x5nr_buf[1][151] = l1[0x62]; x5nr_buf[1][152] = l1[0x63];                                   /* var 2: A450/A454 ← AA08/AA0C */
    for (int k = 0; k < 4; k++) x5nr_buf[2][151 + k] = l1[0x62 + k];                              /* var 3: A450..A45C ← AA08..AA14 */
    sync_caches();
    return 1;
}
static void x5nr_job_set(uint32_t *job, int want)   /* z x5_job_hook (vstup FF34310C, job = r1) */
{
    if ((uint32_t)job < 0x1000u || ((uint32_t)job & 3u)) return;
    if (want >= 1 && want <= 18 && (want >= 4 || x5nr_ok)) {
        x5nr_seen++;
        for (int k = 0; k < 6; k++) if (job != x5nr_job || job[10 + k] != x5nr_wr[k]) x5nr_svj[k] = job[10 + k];   /* hodnota Canonu (nova nebo prvni) */
        x5nr_job = job; x5nr_sv = 1; x5nr_f0 = x5nr_svj[5];
        if (want <= 3) { job[10] = 0xFF940830u; job[11] = (uint32_t)x5nr_buf[want - 1]; job[12] = (uint32_t)x5nr_bi; job[13] = 0xFF941FD4u; job[14] = 0xFF941F7Cu; job[15] = 0u; }
        else {   /* var 4: zive tabulky Canonu, jen SUSAN blok s A450/A454 */
            uint32_t src = x5nr_svj[1]; x5nr_src = src;
            if (x5nr_svj[5] != 0u || src < 0x1000u || (src & 3u) || (src & 0x0FFFFFFFu) >= 0x20000000u) { x5nr_dyn_bad++; for (int k = 0; k < 6; k++) job[10 + k] = x5nr_svj[k]; }
            else {
                const uint32_t *sp = (const uint32_t *)src;   /* cist tak, jak Canon ukazatel dal (kes vidi jeho zapis) */
                x5nr_s150 = sp[150]; x5nr_s151 = sp[151]; x5nr_s152 = sp[152];
                if (sp[150] != 0x0F2600B5u) { x5nr_dyn_bad++; for (int k = 0; k < 6; k++) job[10 + k] = x5nr_svj[k]; }
                else {
                    x5nr_db ^= 1u;
                    uint32_t *d = (uint32_t *)((uint32_t)x5nr_dyn[x5nr_db] | 0x40000000u);   /* necache alias ⇒ sender necisti, EEKO cte RAM */
                    for (uint32_t k = 0; k < X5NR_SZ; k++) d[k] = sp[k];
                    d[151] = 0x10002000u; d[152] = 0x10002000u;
                    /* X5L1h sondy jasu (FX134: jas C2 = OFF, podstavec): 5 = A118 (slovo 6, zive 0x200 = obdoba YC A804) ×4, 6 = A284..A294 (Bayer cerne, slova 97..101) ×4,
                     * 7 = A448 (slovo 149) ← zive AA00 YC jednotky (sp[0x11E + 0x60]) */
                    if (want == 5) d[6] = 0x800u;
                    else if (want == 6) { for (int k = 97; k <= 101; k++) d[k] = 0x800u; }
                    else if (want >= 8 && want <= 10) { for (int k = 97; k <= 101; k++) d[k] = 768u + 256u * (uint32_t)(want - 8); }
                    else if (want >= 16 && want <= 18) d[98 + (want - 16)] = 0x1100u;   /* X5L1u S1 (R2 H_mix): cerna kanalu C (A288/A28C/A290) = stred C 0x1100; emulace FUN_01e1121a: 286 zapisu, 0 assertu, zmena jen dany registr */
                    else if (want >= 11) d[97 + (want - 11)] = 0x400u;   /* X5L1j: jedno slovo (FX136: 0x300 ≡ 0x200 bitove, 0x400 ⇒ Y 61 ploche, 0x500 ⇒ 71) */   /* X5L1i: rozmitani cerne 768/1024/1280 (FX135 Lb: 2048 ⇒ Y 61 konst.) */
                    else if (want == 7) d[149] = sp[0x11Eu + 0x60u];
                    x5nr_s6 = sp[6]; x5nr_s97 = sp[97]; x5nr_s149 = sp[149]; x5nr_saa0 = sp[0x11Eu + 0x60u];
                    for (int k = 0; k < 6; k++) job[10 + k] = x5nr_svj[k];
                    job[11] = (uint32_t)d; x5nr_dyn_n++;
                }
            }
        }
        for (int k = 0; k < 6; k++) x5nr_wr[k] = job[10 + k];
        x5nr_sub++;
    } else if (x5nr_sv && job == x5nr_job) { for (int k = 0; k < 6; k++) if (job[10 + k] == x5nr_wr[k]) job[10 + k] = x5nr_svj[k]; x5nr_sv = 0; x5nr_rest++; }
}
static void x5d_install(int want)   /* z x5_job_hook (uloha stage, 1×/snimek); 1 slovo obj+0x10 = atomicke */
{
    uint32_t c1 = MEM(0x26408u + 4u);
    if (c1 < 0x1000u || c1 >= 0x20000000u || (c1 & 3u)) return;
    uint32_t o = MEM(c1 + 8u);
    if (o < 0x1000u || o >= 0x20000000u || (o & 3u)) return;
    uint32_t m = MEM(o + 0x10u);
    if (want) {
        if (m == (uint32_t)x5d_mat) return;
        if (MEM(o) != MEM(0x22F08u) || MEM(o + 0x14u) != 5u || MEM(o + 0x18u) != 5u || m != X5D_MAT_ROM) { x5d_bad++; return; }
        for (int i = 0; i < 50; i++) x5d_mat[i] = MEM(X5D_MAT_ROM + 4u * (uint32_t)i);
        if (x5d_mat[26] != 1u || x5d_mat[27] != X5D_PC_ROM) { x5d_bad++; return; }
        x5d_mat[27] = (uint32_t)&x5d_done;
        x5d_obj = o; MEM(o + 0x10u) = (uint32_t)x5d_mat; x5d_inst++;
    } else if (m == (uint32_t)x5d_mat) { MEM(o + 0x10u) = X5D_MAT_ROM; x5d_uninst++; }
}
static void x5d_watch(void)   /* X5T16 strazce (rl_task 10×/s): prava dlazdice nedobehla do 150 ms ⇒ post „path done“ jako IPC callback (FF342C3C → handle[0x7F]) */
{
    if (!x5d_pass || fx_pwr_ev || !x5d_h) return;
    if ((uint32_t)get_us_clock() - x5d_t1 < 150000u) return;
    uint32_t f = MEM(x5d_h + 0x1FCu), a = MEM(x5d_h + 0x200u);
    x5d_snap(x5d_ekw); x5d_ev(7u, MEM(X5D_EK + 0x38u));
    if (f == 0xFF183D5Cu && !x5d_resc) { x5d_resc++; ((void (*)(uint32_t, uint32_t))f)(a, 0u); }
}
static void x5k_task(void)   /* X5AT */
{
    while (1) {
        if (take_semaphore(x5k_sem, 0) != 0) continue;
        if (!x5k_pend) continue;
        volatile uint32_t *job = x5d_job; uint32_t h = x5d_h;
        if (fx_pwr_ev || !job || !h || !x5d_pass || !x5d_obj || !lv || LV_PAUSED || RECORDING || MEM(x5d_obj + 0x1Cu) != 3u) { x5k_pend = 0; x5k_skip++; continue; }   /* zruseno (Cancel/restart LV) ⇒ nekickat */
        uint32_t sv[8], att, st = 0;
        for (int k = 0; k < 8; k++) sv[k] = job[k];
        for (att = 0; att < 4u && !st; att++) {
            uint32_t a0 = MEM(X5K_E8);
            for (int k = 0; k < 5; k++) job[k] = sv[k] + x5j_off[k];
            job[6] = sv[6] + 2560u; job[7] = sv[7] + 2560u;
            x5d_inner = 1; uint32_t tk = (uint32_t)get_us_clock(); x5d_t1 = tk;
            x5d_r = (uint32_t)((int (*)(void *, void *))0xFF34310Cu)((void *)h, (void *)job);
            x5d_inner = 0;
            for (int k = 0; k < 8; k++) job[k] = sv[k];
            if (x5d_r != 0u) break;
            while ((uint32_t)get_us_clock() - tk < 3000u) { if ((MEM(X5K_E0) & 1u) || MEM(X5K_E8) != a0) { st = 1; x5k_lat = (uint32_t)get_us_clock() - tk; break; } }
            if (!st) { if (!x5k_rty) { att++; break; } x5k_retry++; }   /* bez overeneho detektoru: 1 kick, uspech = R done */
        }
        x5k_att = att;
        if (st) { x5k_ok++; if (x5k_lat > x5k_latmax) x5k_latmax = x5k_lat; } else x5k_nost++;
        x5k_n++; x5k_pend = 0;
    }
}
static void x5k_need(void) { if (!x5k_sem) { x5k_sem = create_named_semaphore("lvfix_x5k", 0); if (x5k_sem) task_create("lvfix_x5k", 0x17, 0x800, x5k_task, 0); } }
/* X5AT sonda detektoru (krok X3, pasivni): po Canonove startu (pre-hak FF34310C) HP timer +250/500/1000/2000/4000 us: ch 0x0A bezi / adresa jina? */
static const uint16_t x5p_d[5] = { 250u, 500u, 1000u, 2000u, 4000u };
static volatile uint32_t x5p_on = 0, x5p_i = 0, x5p_a0 = 0, x5p_got = 0, x5p_n = 0, x5p_busy0 = 0, x5p_bin[6];
static void x5p_cb(int last_expiry, void *priv)
{
    (void)priv; uint32_t i = x5p_i;
    if (!x5p_got && ((MEM(X5K_E0) & 1u) || MEM(X5K_E8) != x5p_a0)) { x5p_got = 1; x5p_bin[i]++; return; }
    if (i + 1u < 5u) { x5p_i = i + 1u; SetHPTimerNextTick(last_expiry, x5p_d[i + 1u] - x5p_d[i], x5p_cb, x5p_cb, 0); }
    else if (!x5p_got) x5p_bin[5]++;
}
/* ═══ X5AT TESTER (12.10.) — menu Crop mood 1x1 → „X5 autotest“: kroky X1–X6 samy (crop_rec crop_x5_test = cesta zavreni menu), verdikty v kamere,
 * ML/LOGS/X5TSUM.TXT prepsan PRED kazdym krokem (pri zamrzu je videt kde). Rizikove kroky (X4/X5) na konci; selhani ⇒ STOP bez prepinani (restart LV by
 * s visicim kickem skoncil ERR70). */
extern int __attribute__((weak)) crop_x5_autotest;
extern int __attribute__((weak)) crop_x5_test(int w);
extern int __attribute__((weak)) crop_x5_cm(int m);
extern int __attribute__((weak)) crop_x5_test_end(void);
extern volatile int __attribute__((weak)) crop_l2, crop_l2_n1, crop_l2_skip;   /* FX169: L2 crop_rec (0815C jednou za hak), tester ABA */
static void l2_set(int v) { if (&crop_l2) crop_l2 = v; if (&crop_l2_n1) crop_l2_n1 = 0; if (&crop_l2_skip) crop_l2_skip = 0; }
static int l2_get(void) { return &crop_l2 ? (int)crop_l2 : -1; }   /* FX168: konec testeru ⇒ zpet preset uzivatele (crop_rec) */
extern int __attribute__((weak)) crop_x5_test_t(int w, int ta, int tb);   /* X5L1q (FX143): + TEST pridavky casovacu A/B (crop_rec, RAM, 0 = nativ) */
extern int __attribute__((weak)) crop_x5_ta;
extern volatile int __attribute__((weak)) crop_edo_once, crop_edo_n1, crop_edo_skip;
extern volatile int __attribute__((weak)) crop_a1_hold, crop_a1_live;   /* FX170 I2: crop_rec zada stop a1 / lvfix hlasi bezici a1 */
extern volatile int __attribute__((weak)) crop_x5_a1rec;   /* FX232 R5: okno a1 (y 30) i za REC */
extern volatile int __attribute__((weak)) crop_x5_8024, crop_x5_hy1, crop_x5_a1win;   /* FX161 paka B, FX162 TEST y1 okna (crop_rec) */   /* FX157 L1 (crop_rec): zapisy okna jednou za hak engio_write */
static void x5at_put(const char *t);   /* FX157: dopredna deklarace (definice nize) */
extern int GetBatteryLevel(void);      /* FX157: hlavicka testeru (extern i u FX95 nize) */
extern volatile int __attribute__((weak)) crop_f10, crop_x5_wn10;
extern int __attribute__((weak)) crop_zi_ret;
extern volatile int __attribute__((weak)) crop_zm, crop_zm_req, crop_zm_n, crop_zm_t, crop_menu_run, crop_nb_n, crop_zm_done, crop_zm_xreq, crop_zm_xn, crop_zm_xt;   /* FX178 (crop_rec): rezim zoomu, menu bez bounce */   /* FX177 (crop_rec): skryti Canon indikatoru zoomu v 1x1 */   /* FX171 F10 (crop_rec): okno X5C1 v x10, citac haku s potlacenou sadou */
static void x5_l1(int on) { if (&crop_edo_once) crop_edo_once = on ? 1 : 0; if (&crop_edo_n1) crop_edo_n1 = 0; if (&crop_edo_skip) crop_edo_skip = 0; }
static int x5_l1_get(void) { return &crop_edo_once ? (int)crop_edo_once : -1; }
static void l2_log(const char *tag)   /* FX169: stav paky L2 crop_rec + citace */
{
    char t[160];
    snprintf(t, sizeof(t), "  %s L2 crop_l2 %d: 0815C zapis za hak %d | vynechano za par %d | crop_rec %d\n", tag, l2_get(), &crop_l2_n1 ? (int)crop_l2_n1 : -1, &crop_l2_skip ? (int)crop_l2_skip : -1, &crop_l2 ? 1 : 0); x5at_put(t);
}
static void x5_l1_log(const char *tag)   /* FX157: citace paky L1 za krok (on=1 ≠ provedeno) */
{
    static char t[160];
    snprintf(t, sizeof(t), "  %s L1 crop_edo_once %d: zapis za hak %d | vynechano za par %d | crop_rec %d\n", tag, x5_l1_get(),
             &crop_edo_n1 ? (int)crop_edo_n1 : -1, &crop_edo_skip ? (int)crop_edo_skip : -1, &crop_edo_once ? 1 : 0); x5at_put(t);
}
extern int __attribute__((weak)) crop_x5_tb;
extern int __attribute__((weak)) crop_x5_bounce(void);   /* X5L1s (FX145): zoom bounce jako po zavreni ML menu (2x kos) */
extern int __attribute__((weak)) crop_x5_pr(void);       /* X5L1s: vynuceny Pause/Resume beze zmeny */
extern int __attribute__((weak)) crop_x5_dy;             /* X5L1t (FX146): TEST posun okna 383D4/DC (radky, <= 0) */
extern int __attribute__((weak)) crop_x5_h4;             /* X5L1t: TEST HEAD4 C0F07150 (0 = nativ) */
/* X5AT AUTOSTART (user 12.10.: „at se spusti hned po vlozeni karty, jako minule“ = vzor SERIE/DC1): znacka ML/DATA/X5AT.MRK „<build> cm=<puvodni> L1 V0B“
 * se pise PRI STARTU sady (po padu/zamrzu se netoci dokola). Novy build ⇒ znovu od L1. 1. zapnuti = L1 (projde-li bez zaseknuti ⇒ hned V0b), dalsi zapnuti = V0b,
 * pak nic. Fotak mimo Crop mood 1x1 ⇒ tester ho tam prepne sam a po posledni sade vrati puvodni rezim. */
#define X5AT_MRK "ML/DATA/X5AT.MRK"
static volatile uint32_t x5at_auto = 0, x5at_boot_done = 0, x5at_ok_since = 0;
static int x5at_cm0 = -1; static char x5at_mk[96];
static volatile uint32_t x5at_busy = 0;
/* X5AT P0 (FIRE_LIKE_TILES.md): pasivni hak na starteeko FF5139E0 (EEKO v resetu: C022320C = 6 → 7; kazde probuzeni EEKO, LV gmtStart FF333900) — jen citac.
 * Jen po dobu testeru (sloty patchu jsou vzacne), na konci unpatch. Odpovi: restartuje restart LV z crop_rec EEKO? (rozhoduje o V1 patchi pri resetu). */
static volatile uint32_t eek_n = 0, eek_t = 0, eek_ref = 0;
static int eek_ret = -99;
static void eek_hook(uint32_t *regs, uint32_t *stack, uint32_t pc) { (void)regs; (void)stack; (void)pc; if (fx_pwr_ev) return; eek_n++; eek_t = (uint32_t)get_ms_clock(); eek_ref = MEM(0x304D4u + 4u); }
/* X5L1n (FX139 [M]: 3275/3279/3274/3288 VSECHNY zamrzle, MEMNAVI alloc +24/s = jen 1 alokace/snimek ⇒ pyramida se nealokuje nikdy; H_AB ❌):
 * slot testeru (driv P0 starteeko) ⇒ PASIVNI hak na vstup evfReadOutDoneInterrupt FF16C1F4 (ARM push {r4-r8,lr}, overeno ROM): r0 = ctx, r7 volajiciho.
 * Skip alokace kdyz ctx+0x3C ≠ 0 (HeadError FF16AB64 / DeadLine FF16AB00, FF16ABD0) nebo r7&1; ctx+0x30 == 0 ⇒ jina vetev. Jen cteni + citace. */
#define X5EV_ADDR 0xFF16C1F4u
#define X5EV_ORIG 0xE92D41F0u
static volatile uint32_t x5ev_n = 0, x5ev_3c = 0, x5ev_r7 = 0, x5ev_30z = 0, x5ev_ctx = 0, x5ev_p3c = 0, x5ev_p30 = 0, x5ev_2c = 0, x5ev_38 = 0, x5ev_40 = 0;
/* X5L1o (FX140 [M]: nativ 3.3K ctx+3C = 0, alloc +192/s ZIVE; 3279/3288 ctx+3C ≠ 0 kazdy snimek, ZAMRZLE): OSA SNIMKU OD REKONFIGURACE — kruh se nuluje
 * v x5at_go PRED prepnutim; kazde volani readout-done: t ms, prirustek MEMNAVI alloc od minuleho volani (8 = pyramida + develop, 1 = jen develop), ctx+3C, r7&1. */
/* X5L1p (vyzkum research_2026_10_12_zamrz_pyramidy/SYNTEZA.md): ctx+0x3C nastavuje HW preruseni 0x6C HEADERROR (ISR FF4FA3C4 → NotifyHeadErrorCBR FF16AB64,
 * typ v C0F070DC & 0x7C: 0x04 CCD SHIFTER, 0x08 FIFO, 0x10 AF SHIFTER, 0x20 SMO SHIFTER, 0x40 SMO FIFO) nebo Blanking DeadLine (VD pri bezicim ReadOutDone).
 * Tester v kazdem kroku na 1,5 s prepne slot haku na vstup ISR (ARM push {r2-r6,lr} 0xE92D407C, overeno ROM): pocet, typ, perioda. Jen cteni. */
/* X5L1q (FX142 [M]: hak na VSTUP ISR FF4FA3C4 vratil 0x10 = E_PATCH_CACHE_COLLISION — I-cache idx 0x3C0 drzi SSLT hak FF344BD0 (0x4BD0 & 0x7E0)
 * ⇒ ISR cisla FX142 (0 volani) NEPLATNA, hak nebezel): hak UVNITR ISR na FF4FA45C `and r3, r0, #0x7C` (0xE200307C, overeno ROM; idx 0x440) —
 * r0 = C0F070DC, jak ho ISR precetla (FF4FA458) PRED ack ⇒ typ bez vlastniho cteni MMIO. Zaloha pri kolizi: vstup NotifyHeadErrorCBR FF16AB64
 * (push {r4,lr} 0xE92D4010, idx 0x360, FX65 instalovan) — jen pocet. */
#define X5HE_ADDR 0xFF4FA45Cu
#define X5HE_ORIG 0xE200307Cu
#define X5HC_ADDR 0xFF16AB64u
#define X5HC_ORIG 0xE92D4010u
/* X5L1q: Blanking DeadLine = CBR preruseni VD vyssi priority FF16AB00 (push {r3,r4,r5,lr} 0xE92D4038, overeno ROM, idx 0x300, FX65 instalovan):
 * r0 = ctx; ctx+0x38 ≠ 0 pri vstupu = VD prisel, kdyz jeste bezi handler ReadOutDone ⇒ CBR nastavi ctx+0x3C. Volani = VD (snimky), zasah = DeadLine. */
#define X5DL_ADDR 0xFF16AB00u
#define X5DL_ORIG 0xE92D4038u
/* ═══ X5T (FX153, 14.10.2026) — CASOVA OSA SNIMKU: KDY a KDO nastavi ctx+0x3C v a1 (memory research_2026_10_14_3k3_nahled/R15_A1_CTX3C.md) ═══
 * [K ROM] evfReadOutDone FF16C1F4: C218 ctx+0x38 = 1, C240 test ctx+0x3C|r7&1 (skip alokace sad), C3EC ctx+0x3C = 0, C560 Stop (STOP list x5, SSLT stop),
 * C568 Start (latch, SSLT start), C56C ctx+0x38 = 0; ML slurp (FX59 slr_hook) bezi az PO StateTransition (state-object.c CONFIG_EVF_STATE_SYNC).
 * Reference osy = STOP list x5 (sw_stop_wait — uz po vynulovani ctx+0x3C). Udalosti (v EXISTUJICICH hacich, jen cteni + citace, zadny zapis HW):
 * 0 STOP x5 | 1 SSLT stop | 2 latch 380F0=0 | 3 SSLT start | 4 start RD (e11) | 5 konec RD (CBR) | 6 slurp vstup | 7 slurp vystup (FX59)
 * | 8 HEADERROR ISR (okno 1 s) | 9 VD = DeadLine CBR (okno 1 s) | 10 vstup evfReadOutDone (okno 1 s).
 * aux: b0..19 offset ch4 v RAW bufferu >> 4 | b20 ch4 bezi | b21 ch13 bezi | b22 RD 0x2A bezi | b23 SHREK1 hotov 2D328 | b24 SHREK2 hotov 2D32C | b25..30 spec | b31 ctx+0x3C.
 * spec: 4 RD start = 1 timeout ch13; 6 slurp = ch4 bezi; 7 slurp vystup = b0 abort, b1 abort timeout, b2 FX59 hradlo zavrene; 8 ISR = (C0F070DC & 0x7C) >> 2
 * (0x20 = jen CBR zaloha, typ neznamy); 9 VD = 1 kdyz ctx+0x38 != 0 (DeadLine); 10 RO = b0 r7&1, b1 ctx+0x38.
 * Hradlo a1o_on (volatile .data, vychozi 0) jen v okne mereni testeru; po vypinaci nic (fx_pwr_ev; fx_pwr_hook nuluje a1o_on). */
#define A1O_NK 13   /* FX156: + 11 E2IN / 12 E2OUT (e2_hook v Canon retezu po SSTART) */
static volatile uint32_t x5q_ctx;   /* tentativni deklarace — definice nize (X5Q, zachycen v Z1) */
static volatile uint32_t __attribute__((used, section(".data"))) a1o_on = 0;
static volatile uint32_t a1o_stop = 0, a1o_rb = 0, a1o_rn = 0;
/* ═══ FX154 (x5t47, 14.10.2026) — a1_fast + OKNO STOP→START (memory research_2026_10_14_3k3_nahled/FX154_ROZBOR.md) ═══
 * [M FX153] a1: SSTOP 0,19 → LATCH 4,45 → SSTART 4,70 ms (zive 0,09 / 2,95 / 3,03), VD 3,89 ⇒ DeadLine ⇒ ctx+0x3C ⇒ zamrzly vystup.
 * Paka a1_fast (runtime .data, vychozi 0, jen krok testeru Z3) = NASE nenutna prace pryc z okna Stop→Start:
 *  F1 e38 (HP casovac 5 kHz; v a1 se SV_NO_CH4AB jen pocita ser_ch4_seen) VYP | F2 diagnosticka cteni MMIO (e7_regs/e7_block, ch13/14/RD/Shrek int, MEMNAVI, e32) VYP
 *  | F3 v TB kopie bloku Shrek A→B + pad B VYP (TB: IN-B se nestartuje, vystup A ← vstup A) | F4 e12 (PLAY12 engio + e12_list) od 4. snimku VYP
 *    (e2_hookA pri latchi prepisuje celou mapovanou sadu TB; [M prehravac x1/1x3] e12 subst 1 za sezeni).
 * OKNO (pasivni, jen pri a1o_on): poradi udalosti od STOP listu x5 do SSLT startu — listy (rov), SetEDmac (sed), SSLT stop/latch/start;
 *  po pozicich: id, pocet, dt od STOP (soucet/min/max), pocet engio zapisu od predchozi udalosti, pocet zmen id. Zadny zapis HW. */
static volatile uint32_t __attribute__((used, section(".data"))) a1_fast = 0;
#define A1F() (x5a1_on)   /* FX167 I0: F1–F4 natrvalo v a1 (produkt = jedine chovani, R4 §4); a1_fast jen do logu */
/* ═══ FX155 (x5t48, 14.10.2026) — RAW ch4 v a1: mereni per snimek + paka V1 (memory research_2026_10_14_3k3_nahled/R16_A1_RAW_POSUN.md) ═══
 * [M kruhy osy FX153/FX154] ch4 pise 19,75 us/radek i behem RD (RD ho nebrzdi), konec dat t_e 41,1–41,3 ms po STOP (= RO); proud snimku zacina
 * t_s = VD − 0,135 ms (3,7–3,9 ms po STOP). Zive: ML slurp (prearm ch4) 3,0–3,6 ms < t_s ⇒ ch4 cely. a1: slurp 3,5–4,0 ms + FX59 ceka 150 us a abortuje
 * ⇒ prearm PO t_s ⇒ novy prenos zacne uprostred proudu (k radku + rem B) ⇒ snimek posunuty (k liche ⇒ Bayer ⇒ purpur [M DEV Z3 dy +3]; rem % 14 ⇒ mozaika)
 * a pri STOP mu chybi presne tolik ⇒ ch4 „bezi“ ⇒ FX59 zase ceka a abortuje pozde ⇒ RETEZ (tentyz mechanismus jako PL69 v 1x3 REC 04.10.).
 * Paka V1 (runtime .data, vychozi 0, jen kroky a1 testeru): pri STOP x5 v a1, bezi-li ch4 (zbytek uz neprijde: proud skoncil ~0,3–0,5 ms pred STOP [M]),
 * HNED AbortEDmac(4), bez cekani v okne ⇒ ve slurpu ch4 stoji ⇒ FX59 neceka ⇒ ML prearmuje hned (~3,6 ms < t_s) ⇒ dalsi snimek cely (jako PL69).
 * Mereni (pasivni, pri x5a1_on): pri STOP ch4 bezi? + offset ⇒ chybejici bajty sf (0 = cely) + casy vstupu/vystupu slurpu, ktery ten prenos ozbrojil. */
static volatile uint32_t __attribute__((used, section(".data"))) a1_v1 = 0;
/* ═══ FX156 (x5t49, 14.10.2026) — memory research_2026_10_14_3k3_nahled/FX155_VYSLEDEK.md ═══
 * (1) a1_r0fix: [M FX154 Z3, FX155 Z3/Z5] DEV a1 proti zivemu dy +3 (corr 0,997, a1 r. j = zive r. j+3) nezavisle na podilu kratkych snimku ⇒ geometrie a1;
 *     lichy posun ⇒ prohozena radkova faze Bayer ⇒ purpur. Zdroj RD o 3 r. RAW vys (r0 = −3; cte 3 r. pred bufferem = cerna vyplň nad oknem 554).
 * (2) paka K (vychozi 0, jen kroky testeru): kratky snimek N = prenos ch4 ozbrojen az po startu proudu ⇒ v bufferu bajt proudu j lezi na offsetu j − sf(N)
 *     [M R16/FX155 P5: t_s = vystup slurpu − sf/xb·19,75 us, IQR 170]; sf zmeri v1_stop pri STOP(N), RD snimku N startuje az po STOP(N) (e2_hook pri SSTART)
 *     ⇒ zdroj RD = buf + r0·xb − sf ⇒ zarovnany snimek bez ohledu na cas slurpu. sf vzdy nasobek 8 B [M FX155], max 52 r. (< 60 r. cerne vyplne). */
static volatile int32_t __attribute__((used, section(".data"))) a1_r0fix = -3;
static volatile uint32_t __attribute__((used, section(".data"))) a1_k = 0;
/* FX158 G1 (memory research_2026_10_14_jas_a1/SYNTEZA.md): a1 0,65× tmavsi [M FX157] = RAW odbocka C0F37014 0x10 (CCD) je PRED digitalnim ziskem prepro
 * (SHAD_GAIN C0F08030 × C0F37AE4..) [K ML raw.c, ROM FF494248]; zivy develop ho ma. Paka (vychozi 0, jen kroky testeru): ve slr_hook (po zapisu ML 0x10
 * v raw_lv_vsync, pred ozbrojenim ch4) zapsat 0x12 = odbocka za ziskem (jako ML lv_raw_gain); jen x5a1_on, nikdy RECORDING; ML vraci 0x10 kazdy vsync. */
static volatile uint32_t __attribute__((used, section(".data"))) a1_g1 = 0;
static volatile uint32_t a1g1_n = 0;
/* FX164 (memory research_2026_10_14_jas_cela_vyska/SYNTEZA.md): proud odbocky 0x12 = plocha prepro 3744×1380 px pocitana 1D (9 041 760 B; ch4 floor 128 B = 9 041 664 [M FX158–163])
 * ⇒ RAW r. ≥ 1509 v a1 stoji. Paka a1_p = plocha 37A70/37B8C/37AD0 (nositele: init list FF95F6E4 [K]; STOP list FF95FD6C kazdy snimek resetuje jejich jednotky 37A60/37B7C,
 * START FF95FD04 je spousti ⇒ zapis pri STOP listu plati od dalsiho snimku) — 0x06C403A7 = 3744 × 1733 (max bez preteceni ch4: 1734 ⇒ 11 361 168 B > 11 360 832).
 * Zapis jako Canon EngDrvOut (MMIO + stin) jen kdyz x5a1_on, IN-A z portu 2 (3801C 0x22), !REC, !fx_pwr_ev; prvni STOP list bez podminky vrati ulozene nativni hodnoty.
 * a1_tap = hodnota odbocky C0F37014 v a1 (0 = puvodni G1; 0x10 CCD, 0x12 DEFCORRE, 0x04 SHADE, 0x08 HIVSHD — SetRawType FF33B07C [K]). Obe vychozi 0, jen tester. */
static volatile uint32_t __attribute__((used, section(".data"))) a1_tap = 0;
static volatile uint32_t __attribute__((used, section(".data"))) a1_p = 0;
static volatile uint32_t a1p_on = 0, a1p_seen = 0, a1p_sub = 0, a1p_rst = 0, a1p_bad = 0, a1p_pre[3], a1p_pon[3], a1p_prst[3], a1tap_n = 0;   /* FX165: readback zvlast pri 1. zapisu (pon) a pri navratu (prst) — FX164B post prepsal navratem */
static const uint32_t a1p_reg[3] = { 0xC0F37A70u, 0xC0F37B8Cu, 0xC0F37AD0u };
static inline void a1p_w(uint32_t r, uint32_t v) { uint32_t sb = *(volatile uint32_t *)(0x00029B7Cu + 8u); *(volatile uint32_t *)r = v; if (sb) *(volatile uint32_t *)((r & 0x3FFFFu) | sb) = v; }
/* FX165 H (memory research_2026_10_15_fx165_hiv SYNTEZA + R1 §3, FX164B_VYSLEDEK [M]: P 399× bez efektu, ch4 kratky i u odbocek 0x04/0x08 ⇒ spolecny nositel vysky = HIV):
 * HIV x5 = 08184 (V−1 = 0x563, jen init list) + V-tabulka ch 0x18 (desc RAM 0x329D8 xb 8 / yb 0x563 = 1380 × 8 B, SetEDmac kazdy snimek AZ PO START listu) [K+M].
 * Sada pro 1733 r. jen v a1: P + 08184 0x6C4 (MMIO + stin pri STOP listu) + kopie deskriptoru yb 0x6C4 a vlastni tabulka 1733 × 8 B (sed hak, klic desc 0x329D8).
 * FIRE MOD20 [M]: 08184 > radku ch 0x18 ⇒ HIV hladovi ⇒ stoji cely proud ⇒ sed hak substituuje JEN pri stinu 08184 == 0x6C4 (nikdy 08184 ≠ yb).
 * a1_h 0 vyp; 1 = I+M (r. 0..1379 kopie Canonu, dal zrcadlo 2·1379 − r); 2 = I+R (dal r. 1378/1379 dle parity). Vychozi 0, jen tester; P se zapisuje jen s H (krok P samo = FX164B Z5). */
static volatile uint32_t __attribute__((used, section(".data"))) a1_h = 0;
#define A1H_N0   1380u
#define A1H_N    1733u
#define A1H_N35  1700u   /* CZ6 3.5K: proud 0x12 3744 × 1700 = 11 138 400 B (89 r. pred koncem RAW) — FX206 [M]: s 1789 r. (rezerva ~2 r. do HEAD3 0x700) proud v kazdem 2. snimku
                          * pri STOP x5 jeste bezel (~30–38 r. chybi) ⇒ V1 abort uprostred proudu ⇒ zbytek na zacatek dalsiho snimku ⇒ posun (sum / zarolovany obraz s fialovou casti, CZ5 20–30 % N);
                          * 1700 r. ⇒ konec proudu ~1,9 ms pred STOP; r. 1700..1789 se v a1 neobnovuji (LCD orez konci r. 1670, REC a1 nepouziva). CZ1 puvodne 1789. */
#define A1H_NMAX 1789u   /* CZ10b: velikost alokace / horni mez n = max(3.3K 1733, 3.5K CZ1 1789) — FX207–210 omylem A1H_N35 (1700) ⇒ 3.3K a1h_prep(1733) −5 ⇒ 3.3K bez P+H (jas 0,65×) [M FX209/210] */
static volatile uint32_t a1h_n = A1H_N;   /* CZ1: radku vlastni V-tabulky / HIV (1733 3.3K, 3.5K A1H_N35 = 1700 od CZ6) — meni jen a1h_prep (a1h_on 0) */
#define A1H_DESC 0x000329D8u   /* desc V-tabulky ch 0x18 (literal ROM FF494960) [K]; H1st/H2nd maji 0x329AC ⇒ netknute */
static volatile uint32_t a1h_on = 0, a1h_seen = 0, a1h_sub = 0, a1h_rst = 0, a1h_bad = 0, a1h_notab = 0, a1h_vseen = 0, a1h_vsub = 0, a1h_vbad = 0, a1h_amis = 0;
static volatile uint32_t a1h_src = 0, a1h_csrc = 0, a1h_tab = 0, a1h_mode = 0, a1h_chk = 0, a1h_hdr = 0, a1h_crc = 0, a1h_pre84 = 0, a1h_post84 = 0, a1h_rst84 = 0;
static volatile uint32_t a1h_curad = 0, a1h_end = 0, a1h_e1733 = 0, a1h_e1380 = 0, a1h_eoth = 0, a1h_eothv = 0;
static volatile uint32_t a1h_cnz = 0xFFFFFFFFu, a1h_ccrc = 0;   /* CZ4: nenulova slova V-tabulky Canonu (r. 0..1379, 2760 slov; 3.3K [M FX165] = 0) + crc */
static uint32_t a1h_desc[11];
static void *a1h_mem = 0;
/* FX165 L2 (R3 [K]: IN-A OBWB pise v LV jen LVxx_SetPreproPath, EEKO v LV ne ⇒ zapis v a1 drzi do initu, navrat nutny): G 3803C/38040 (0x400 = 1,0, 2 kanaly na slovo),
 * O 38048/3804C. a1_l2 0 vyp / 1 = zapis chtenych a1l2_g / a1l2_o (16 b do obou pulslov) pri STOP listu x5 jen v a1 (hradlo nx), navrat ulozenych pre. Jen tester (krok L2K). */
static volatile uint32_t __attribute__((used, section(".data"))) a1_l2 = 0;
static volatile uint32_t a1l2_g = 0x400u, a1l2_o = 0u, a1l2_on = 0, a1l2_seen = 0, a1l2_sub = 0, a1l2_rst = 0, a1l2_lg = 0, a1l2_lo = 0, a1l2_pre[4], a1l2_post[4];
static const uint32_t a1l2_reg[4] = { 0xC0F3803Cu, 0xC0F38040u, 0xC0F38048u, 0xC0F3804Cu };
static volatile uint32_t x5a1_fr = 400u;   /* FX165: snimku na krok a1 (= X5A_FR; krok L2K 640) */
/* FX166 T1 (memory research_2026_10_15_integrace_a1 R6 §1, R1 §4/§5): recon integrace v testeru. a1_p1s = okno P1 (crop_x5_hy1 0 ⇒ y1 30) a e2_arm az v haku STOP listu x5
 * (crop_rec hak 0xFF290F98 pak zapise okno v dalsich listech TEHOZ okna STOP→START), 1. latch overi stin 383D4 (y1 30, jinak ceka snimek = wmiss), konec: okno zpet v e2_finish (hak);
 * a1_nore = konec a1 bez Pause/Resume; a1_lite = start-sonda (HEADERROR hak pres start i konec, bez merici faze); a1_sec = po sekundach; a1_menu = v a1_sec ML menu s 8..16. Vse jen tester. */
static volatile uint32_t __attribute__((used, section(".data"))) a1_p1s = 0, a1_nore = 0, a1_lite = 0, a1_sec = 0, a1_menu = 0;
/* FX170 I2 (memory research_2026_10_15_integrace_a1 R1 §2/§5, R6 I2): automat a1 v presetu „3.3K full 16:9“ (a1a_*, kod u enginu a1e_*). a1a_en 1 = produkt (0 = jen zivy vyrez 1:1
 * jako FX168), a1a_settle = ms klidu LV pred startem a1; x5at_autoen 0 = tester X5AT se po novem buildu NESPOUSTI sam (jen z menu crop_rec). */
static volatile uint32_t __attribute__((used, section(".data"))) a1a_en = 1, a1a_settle = 1000, x5at_autoen = 0;
#define A1A_OFF 0u
#define A1A_WAIT 1u
#define A1A_ON 2u
#define A1A_STOP 3u
#define A1A_FAULT 4u
static volatile uint32_t a1a_st = 0, a1a_kreq = 0, a1a_tk = 0, a1a_kkey = 0, a1a_why = 0, a1a_non = 0, a1a_nstop = 0, a1a_nkill = 0, a1a_nrec = 0;
/* CZ4 (17.10., user FX204: „pink noise preskakuje s pink tintem a obcas zelena“ ve 3.5K): test 1 promenne na sezeni a1 ve 3.5K (crop_rec „3.5K test“):
 * 0 Canon = FX204 (P+H, V-tabulka = kopie Canonu), 1 Zero = P+H s NULOVOU V-tabulkou (H_HIV: nativni 3.5K ma HIV 08180 0x80000000 = vyp, 3.3K 1 [M M0]; ruzovy sum = profil HIV [M B1511]),
 * 2 Off = bez P+H (odbocka 0x10, RAW pred HIV), 3 Row+1 = jako Canon, ale r0 −74 (H_PAR: faze Bayer po radcich). Zmena ⇒ nove sezeni (duvod 4096). */
extern volatile int __attribute__((weak)) crop_x5_hiv;
static volatile uint32_t a1a_hv = 0, a1a_s8180 = 0, a1a_s8180n = 0;   /* a1a_kreq/tk/kkey: lvfix_keypress (jen priznaky) */
static volatile uint32_t a1s_req = 0, a1s_ok = 0, a1s_wmiss = 0, a1s_rb0 = 0, a1s_rb1 = 0, a1s_end = 0, a1s_tarm = 0, a1s_tl = 0, a1s_te = 0, a1s_dl = 0;
static volatile uint32_t e2_rdab = 0, a1_late = 0, a1_latemax = 0;   /* FX166: RD jeste bezi pri STOP (abort) / latch > 3,5 ms po STOP x5 */
/* R4a (17.10., research_2026_10_17_nahled_za_rec §5, recon MIMO REC): RD a1 jen v kazdem k-tem snimku (Half 1637 / Full O4 1639) — co ukaze LCD ve snimku bez RD
 * (H_HOLD drzi posledni obraz / H_STALE skok zpet / H_GLITCH mozaika); faze k 1, 2, 3 po 10 s v ON sezeni, radek do BOOTFIX za fazi. Paka r4a_on (.data), za REC nikdy. */
static volatile uint32_t __attribute__((used, section(".data"))) r4a_on = 0;   /* FX227: 0 — R4a uzavren [M FX215 Full, FX226 Half: k 1 OK, k 2 zaseknuty snimek, k 3 ghosting] (R4a by kolidoval s C1) */
static volatile uint32_t r4a_k = 1, r4a_fc = 0, r4a_sk = 0, r4a_rds = 0, r4a_rdd = 0, r4a_latmax = 0, r4a_slmax = 0;
/* C1 (FX227, user 17.10. „nemohl to byt jiny problem, nemeli jsme to na dosah?“): MERENI konfliktu read conn 1 (RD nahledu a1 0x2A × lossless TTL RD1 0x19), dosud jen
 * [K] (lossless.c 0x30001; ROM ffa02f28 = MEM(C0F05000 + 4·conn) = idx kanalu: 0x2A = 0xE, 0x19 = 0x7). Mimo REC v Half 1637: 40 sond po 0,5 s, faze ABAB po 10;
 * mlv_lite (compress_task) zkomprimuje 1 snimek RAW bufferu ML (= totez cteni jako za REC) se startem A = hned po startu RD (soubezne), B = po e2_rd_done (seriove = „RD prvni“).
 * Vzorky RD 0x2A / TTL RD 0x19 (ukazatel, bezi) + C0F05024 pri startu a po 1,5 / 3 / 4,5 ms. 1× za zapnuti, radek do BOOTFIX za fazi. Paka c1_on (.data), za REC nikdy. */
static volatile uint32_t __attribute__((used, section(".data"))) c1_on = 0;   /* FX228: 0 — C1 zmeren [M FX227], v pracovnim buildu VYP */
extern int __attribute__((weak)) mlvl_c1_probe(void);
extern volatile uint32_t __attribute__((weak)) mlvl_c1[12];
static void *c1_sem = 0;
static volatile uint32_t c1_mode = 0, c1_arm = 0, c1_wait = 0, c1_fr = 0, c1_tf = 0, c1_rd0 = 0, c1_rd1 = 0, c1_rdn = 0, c1_synto = 0, c1_si = 0;
static volatile uint32_t c1_sp[4], c1_sr[4], c1_sc[4], c1_st[4];   /* vzorky: ukazatel RD 0x2A, bezi (bit 0 RD 0x2A, bit 1 TTL RD 0x19), C0F05024, ukazatel TTL RD */
static void c1_rdgo(uint32_t t);   /* e11_go: start RD (A = start sondy) */
static void c1_rdone(uint32_t t);  /* e2_rd_done: konec RD (B = start sondy) */
/* A0 (17.10., research_2026_10_17_nahled_za_rec/DRUHE_DVERE.md, emulace EEKO RawToSsraw [E 0 assertu]): „druhe dvere“ pro nahled za REC — RD a1 na READ CONN 0 + rozbalovac
 * UNPACK24 08070 (08BB8 1, 08074 0x20, 08260 0, 08BC0 1) misto conn 1 + DSUNPACK 08060 (conn 1 = lossless TTL za REC). Recon MIMO REC: v sezeni Half 1637 faze A (dnes) / B
 * (UNPACK24) po 10 s, radek do BOOTFIX za fazi; volba latchnuta 1× za snimek v e2_hookA (a0_fb). Paka a0_on (.data), za REC nikdy; konec sezeni vraci LV hodnoty. */
static volatile uint32_t __attribute__((used, section(".data"))) a0_on = 0;   /* FX225: VYP (test REC s zivym nahledem bez stridani sezeni A/B3) */
static volatile uint32_t a0_b = 0, a0_fb = 0, a0_used = 0, a0_rdmin = 0xFFFFFFFFu, a0_rdmax = 0, a0_rb[5], a0_rbn = 0;
/* A0 B2 (FX217, DRUHE_DVERE „FX216 vysledek + B2/B3“ [K ARM FF3C2F34 RawToSsrawToYuv]): FX216 B1 [M] UNPACK24 data cte (RD 240/240), ale do Shreku nic (rewind 239)
 * ⇒ Canon UNPACK24 zapina crossbar 37070[29:24] = 0x0E (pametovy vstup, konstanta ROM 0xFF9505E4), DSUNPACK 37074[13:8] = 0x0E (nas dnesni recept). B2 = B1 + 37070 pole. */
static volatile uint32_t a0_37070 = 0, a0_70w = 0, a0_70sv = 0;
/* A0 B4 (FX219, DRUHE_DVERE „FX218 posun ~372 px“): FX218 [M] B2 = obraz A posunuty o ~372 px RAW (konstantne, pretece do dalsiho radku, magenta). Ctverice UNPACK24 v ROM
 * {08074 rezim, 08078 ?, 08260, 08BC0} (DSUNPACK {08064, 08068, 08274, 08BA8}); EEKO 08078 nepise, init FF722374 0 ⇒ H_REG: 08078 v HW nenulovy. B4 = B2 + 08078 = 0. */
static volatile uint32_t a0_78sv = 0, a0_78 = 0, a0_78w = 0;
/* A0 B5/B6 (FX220, DRUHE_DVERE „FX219 roluje“): FX219 [M] posun v B ROLUJE v case (99/250/42/47 LCD px), B4 (08078) ❌ ⇒ zbytek ve vystupu UNPACK24 se predsadi dalsimu snimku
 * (u DSUNPACK ho maze reset 37270 + 08060 ve STOP). B5 = B2 + ve STOPu stop seznam Canonu FFA203A4 (08BC0 0, 08BB8 0, 37070 LV) pred stopem 08070;
 * B6 = B2 + RD jen po konec okna IN-A (y2 + 3 radku misto y2 + 35) — zbytek 0. */
static volatile uint32_t a0_b5n = 0, a0_b6n = 0;
/* A0 B7/B8 (FX221, DRUHE_DVERE „FX220 kumulace“): FX220 [M] zacatek B faze cisty (= A), pak posun ~1–3 px/sn kumuluje; B5/B6 ❌. B7 = B5 + ve STOPu UNPACK24 necinny jako A
 * (08074 0, C0F05020 0); B8 = B2 + uplne Canon „open“ EEKO FUN_01e13a72 case 0 [K disasm]: 08654 1, 08DB8 1, 08580 |= 0x11 (08214/08DB0 = 0 uz PLAY9); navrat ze stinu. */
static volatile uint32_t a0_b8sv = 0, a0_580 = 0, a0_654 = 0, a0_db8 = 0, a0_b8w = 0, a0_b7n = 0, a0_b8n = 0;
/* A0 B3 (FX222, DRUHE_DVERE „B3 presna sada“ + analysis_druhe_dvere/B3_REGISTRY.md): FX221 + video usera [M] B (UNPACK24 → IN-A) skace NAHODNE kazdy snimek; ROM: Canon UNPACK24
 * NIKDY do IN-A, vzdy IN-B se startem prijimac → 08BB8 → 08070 → RD ⇒ B3 = presna Canon kombinace jako CELE a1 sezeni (ser_fl bez SV_TB = ne-TB vetev PLAY: kopie bloku A→B,
 * pad B, 3881C 0x22 / 38120 2 / 38018 1, p2 0x40002) + Canon vstup IN-B z emulace EEKO core 01E1377C (Half 3424×473 → 2076×408, 0 assertu). Sezeni A / B3 se stridaji po 10 s
 * (automat STOP duvod 16384 ⇒ restart a1); radky LCD 10×/s do kruhu ⇒ ML/LOGS/A0L_<n>.BIN (offline posun mezi vzorky = nahodnost). */
static volatile uint32_t a0_s3 = 0, a0_next = 0, a0_swreq = 0, a0_b3n = 0, a0_nses = 0, a0_ln = 0;
static uint8_t *a0_lbuf = 0;   /* 64 × 1080 B (3 radky LCD × 360 Y), fio_malloc pri 1. pouziti */
static uint32_t x5a1_y1 = 0, x5a1_y2 = 0, x5a1_rawb = 0, x5a1_c4full = 0;   /* FX155: plny prenos ch4 = xb × (yb + 1) */

static inline void a1h_endnote(void)   /* konec V-tabulky PRAVE skonceneho snimku (adresa ch 0x18 vs tabulka, kterou dostal v tomto snimku) — 1 cteni MMIO; Canon abortuje ch 0x18 az ve StopPreproPath PO STOP listu [K FF494A04] */
{
    uint32_t b = a1h_curad & 0x1FFFFFFFu; a1h_curad = 0;
    if (!b) return;
    uint32_t a = MEM(0xC0F26808u) & 0x1FFFFFFFu, o = a - b;
    a1h_end = a;
    if (o == a1h_n * 8u) a1h_e1733++; else if (o == A1H_N0 * 8u) a1h_e1380++; else { a1h_eoth++; a1h_eothv = o; }   /* CZ1: e1733 = konec cele tabulky (a1h_n) */
}
static void a1p_ph(uint32_t nx)   /* P (+ H): plocha 37A70/37B8C/37AD0 a HIV 08184 — jen z nativu, navrat ulozenych */
{
    uint32_t want = (a1_p && nx && !RECORDING && !r5_rm) ? 1u : 0u;   /* FX232: REC rezim RAW (PREPARING..STOPPED) ⇒ nativ */
    if (want && a1_h && !(a1h_tab && a1h_mode == a1_h)) { a1h_notab++; want = 0u; }   /* H bez tabulky = nekoherentni sada ⇒ ani P */
    if (want) {
        a1p_seen++; if (a1_h) a1h_seen++;
        if (!a1p_on) {
            for (int k = 0; k < 3; k++) a1p_pre[k] = (uint32_t)shamem_read(a1p_reg[k]);
            if (a1p_pre[0] != 0x056303A7u || a1p_pre[1] != 0x056303A7u || a1p_pre[2] != 0x056303A7u) { a1p_bad++; return; }   /* jen z nativu */
            if (a1_h) { a1h_pre84 = (uint32_t)shamem_read(0xC0F08184u); if (a1h_pre84 != 0x563u) { a1h_bad++; return; } }   /* H jen z nativu 1380 r. */
        }
        for (int k = 0; k < 3; k++) a1p_w(a1p_reg[k], a1_p);
        if (a1_h) { a1p_w(0xC0F08184u, a1h_n - 1u); if (!a1h_on) a1h_post84 = (uint32_t)shamem_read(0xC0F08184u); a1h_on = 1; a1h_sub++; }   /* CZ1: 0x6C4 / 0x6FC */
        if (!a1p_on) for (int k = 0; k < 3; k++) a1p_pon[k] = (uint32_t)shamem_read(a1p_reg[k]);
        a1p_on = 1; a1p_sub++;
    } else if (a1p_on) {
        for (int k = 0; k < 3; k++) a1p_w(a1p_reg[k], a1p_pre[k]);
        if (a1h_on) { a1p_w(0xC0F08184u, 0x563u); a1h_on = 0; a1h_rst++; a1h_rst84 = (uint32_t)shamem_read(0xC0F08184u); }   /* ⇒ sed hak nesubstituuje ⇒ Canon 1380 r. */
        a1p_on = 0; a1p_rst++;
        for (int k = 0; k < 3; k++) a1p_prst[k] = (uint32_t)shamem_read(a1p_reg[k]);
    }
}
static void a1l2_stop(uint32_t nx)   /* L2: G/O IN-A (jen pri zmene chtene hodnoty), navrat ulozenych pre */
{
    if (a1_l2 && nx && !RECORDING) {
        a1l2_seen++;
        if (!a1l2_on) { for (int k = 0; k < 4; k++) a1l2_pre[k] = (uint32_t)shamem_read(a1l2_reg[k]); a1l2_lg = 0xFFFFFFFFu; a1l2_lo = 0xFFFFFFFFu; a1l2_on = 1; }
        uint32_t g = a1l2_g & 0xFFFFu, o = a1l2_o & 0xFFFFu;
        if (g != a1l2_lg || o != a1l2_lo) {
            uint32_t gg = g | (g << 16), oo = o | (o << 16);
            a1p_w(a1l2_reg[0], gg); a1p_w(a1l2_reg[1], gg); a1p_w(a1l2_reg[2], oo); a1p_w(a1l2_reg[3], oo);
            a1l2_lg = g; a1l2_lo = o; a1l2_sub++;
            for (int k = 0; k < 4; k++) a1l2_post[k] = (uint32_t)shamem_read(a1l2_reg[k]);
        }
    } else if (a1l2_on) {
        for (int k = 0; k < 4; k++) a1p_w(a1l2_reg[k], a1l2_pre[k]);
        a1l2_on = 0; a1l2_rst++;
        for (int k = 0; k < 4; k++) a1l2_post[k] = (uint32_t)shamem_read(a1l2_reg[k]);
    }
}
static void a1p_stop(int nx)   /* ze sw_stop_wait pri STOP listu x5 (x5a1_stop) — synchronne v haku engio (pravidlo 7); nx = dalsi snimek je a1 (stav HW cesty) */
{
    if (fx_pwr_ev) return;   /* pravidlo 1: po vypinaci nic (init list pri dalsim startu LV vrati nativ) */
    /* FX164b: hradlo NE ze stinu 3801C — a1 ho prepina pres hw_w (jen MMIO) ⇒ stin v a1 = 0x21 [M FX158–163 17/17] ⇒ FX164 by P nikdy nezapsal */
    a1h_endnote();   /* FX165: i v zivych/nativnich krocich serie (x5a1_stop) = reference 1380 */
    a1p_ph(nx ? 1u : 0u);
    a1l2_stop(nx ? 1u : 0u);
}
static void __attribute__((noinline)) a1h_sed(uint32_t *regs)   /* FX165: ze sed_hook — jen ch 0x18 V-tabulka (desc 0x329D8, priznak 0x40000000); lvfix_on je v 3.3K 0 ⇒ mimo sed_hook_b */
{
    if (regs[0] != 0x18u || regs[2] != A1H_DESC || regs[3] != 0x40000000u) return;
    a1h_vseen++;
    uint32_t sa = regs[1] & ~0x40000000u;
    if (!a1h_on) { a1h_src = sa; a1h_curad = sa; return; }                                                       /* pasivne: posledni Canon V-tabulka */
    if (!a1h_tab || (uint32_t)shamem_read(0xC0F08184u) != a1h_n - 1u) { a1h_vbad++; a1h_curad = sa; return; }      /* koherence 08184 == yb, jinak Canon */
    if (sa != a1h_csrc) a1h_amis++;                                                                              /* Canon zmenil tabulku (ISO/clona) — radku musi byt 1733 i tak */
    regs[1] = a1h_tab | 0x40000000u; regs[2] = (uint32_t)&a1h_desc[0]; a1h_vsub++; a1h_curad = a1h_tab;
}
/* FX160 G8 (memory research_2026_10_14_zuzeni_sirky/SYNTEZA.md §2b): mez developu ~2037 px = vstup jadra; HW skalovac pred nim neni ⇒ vodorovny vyber v nasem
 * ctecim EDMAC: z kazdych 16 px RAW ponechat 8 (8 px = 14 B = nejmensi sudy celek 14b baleni ⇒ faze Bayer beze zmeny), radek doplnit vyplni (prvnich 2996 B
 * dalsiho radku) na 5992 B ⇒ IN-A 3424 px i objem cteni beze zmeny; okno developu vybere obraz. Deskriptor: xn 214, xa 14, off2a = off2b = 14, ya = yb = 0,
 * xb 2996, off3 −2996 (+ (krok−1)·5992), yn = radku − 1, off1a = off1b = 0 (model sim_g8.py). Paka vychozi 0, jen kroky testeru; readback 0x0C/10/14/1C/24/28. */
static volatile uint32_t __attribute__((used, section(".data"))) a1_g8 = 0;
static volatile uint32_t a1g8_n = 0, a1g8_rb[6];
/* FX161 (vyska_a1 §2/§5): x5a1_rdw 1 = RD radku y2 + 3 + 32 (konec okna + dHW + vyplach) misto vstupu IN-A + 32 (1412) — V624 697, V608 681 ⇒ RD s G8 ~21 ms;
 * a1_8024 ≠ 0 = IN-A 38024 v kroku a1 (crop_rec crop_x5_8024, nastaveno po 1. snimku a1, nula pred Pause/Resume). Obe vychozi 0, jen kroky testeru. */
static volatile uint32_t __attribute__((used, section(".data"))) x5a1_rdw = 0;
static volatile uint32_t __attribute__((used, section(".data"))) a1_8024 = 0;
/* FX162 (vyska_a1/FX161_VYSLEDEK, H_TAIL): x5_live8024 ≠ 0 = IN-A 38024 i v ZIVE ceste a mezi kroky (crop_x5_8024 mimo a1; 0 = nativ 0x05630357);
 * x5_hy1 ≠ 0 = TEST y1 okna sady vysky (crop_x5_hy1). Obe vychozi 0, nastavuje jen tester pred restartem LV, na konci serie vzdy 0. */
static volatile uint32_t __attribute__((used, section(".data"))) x5_live8024 = 0;
static volatile uint32_t __attribute__((used, section(".data"))) x5_hy1 = 0;
/* FX163 (FX162 [M]: zive y1 30 = SMO FIFO, y1 714 OK): x5_a1sw 1 = v kroku a1 okno nahore (crop_x5_hy1 0 ⇒ y1 30) prepnute ZA BEHU pred branou a1, po a1 zpet na zive
 * x5_hy1 (pred Pause/Resume) — jako Canon posun zoomu x5 (poloha okna se meni za behu, velikost/sada ne). Vychozi 0, jen tester. */
static volatile uint32_t __attribute__((used, section(".data"))) x5_a1sw = 0;
static volatile uint32_t x5_a1sw_n = 0;
#define A1K_MAXR 120u
static volatile uint32_t a1k_sf = 0, a1k_n = 0, a1k_sum = 0, a1k_max = 0, a1k_inv = 0, a1k_big = 0, a1k_mis = 0;
#define V1_N 400u
typedef struct { uint32_t f; uint16_t tin, tout; } v1_e;   /* f: b0..23 sf B (0xFFFFFF = jiny stav) | b24 ch4 bezi pri STOP | b25 abort V1 | b26 slurp: ch4 bezel | b27 slurp: abort FX59 | b28 slurp viden */
static v1_e v1_a[V1_N];
static volatile uint32_t v1_cnt[3];   /* FX166: ch4 pri STOP cely / kratky o 6336 (P+H) / jiny — za cely krok */
static volatile uint32_t v1_bo = 0xFFFFFFFFu, v1_brun = 0;
static volatile uint32_t __attribute__((used, section(".data"))) cz7_on = 0;   /* CZ7: cekat na dotekani RAW pred STOP listem x5 ve 3.5K a1 — ❌ FX208 [M]: 0 B dotekalo v 941/941 snimcich (chybi ZACATEK, ne konec) + 51 us v okne ⇒ vyp */
static volatile uint32_t cz8_tstop = 0, cz8_n = 0, cz8_run = 0; static volatile int32_t cz8_so[16], cz8_dt[16];   /* CZ8: cas STOP x5 (vzdy), ch4 − baze pri STOP (vzdy, i nativ), slurp − STOP */
/* CZ9 (17.10., user volba A „zrychlit nas nahled“; FX209 [M]: slurp ML po ~3,0–3,4 ms ⇒ snimek bez zacatku): PASIVNI osa okna po snimcich — us od STOP x5 pro SSLT stop,
 * latch (C0F380F0=0), SSLT start (C0F42000=1), konec e2_hook_in, start RD, slurp ML; ch4 − baze pri STOP; 16 snimku (vypis v radku CZ5). Jen get_us_clock + zapis do RAM. */
typedef struct { uint16_t ss, la, st, eo, rd, sl; int32_t c4; } cz9_t;
static cz9_t cz9_r[16];
#define CZ9_EV(f) do { if (cz8_tstop) { uint32_t _d = (uint32_t)get_us_clock() - cz8_tstop; cz9_t *_e = &cz9_r[cz8_n & 15u]; if (!_e->f) _e->f = (uint16_t)(_d > 65535u ? 65535u : (_d ? _d : 1u)); } } while (0)
/* CZ10 (1 promenna, ABAB po sezenich a1 ve 3.5K): B = start RD (cteni RAW z RAM) az PO slurpu ML (ze slr_hook; zaloha HP casovac do 3,8 ms po STOP) — RD ~450 MB/s dnes startuje
 * ~2,9 ms po STOP, tesne pred slurpem (3.3K R4 [M]: RD0 2884, SLURP 3214) ⇒ hypoteza H_BUS: RD zdrzuje slurp. A = jako drive. Lichá sezeni A, suda B. */
static volatile uint32_t __attribute__((used, section(".data"))) cz10_on = 0;   /* CZ10: ❌ FX210 [M]: B (RD po slurpu) slurp neurychlil (A 0/967, B 0/521 celych), B trha nahore ⇒ vyp */
static volatile uint32_t cz10_b = 0, cz10_nses = 0, cz10_sl = 0, cz10_pend = 0, cz10_r13 = 0, cz10_gsl = 0, cz10_gto = 0;
static volatile uint32_t cz7_n = 0, cz7_nmv = 0, cz7_mvmax = 0, cz7_wmax = 0, cz7_wsum = 0, cz7_to = 0;
static volatile int32_t v1_so[16]; static volatile uint32_t v1_son = 0, v1_srun = 0;   /* CZ5: ch4 − baze RAW pri STOP x5 (posl. 16 snimku a1) + bezel (bity) */
static volatile int32_t slr_to[16]; static volatile uint32_t slr_ton = 0;               /* CZ5: cil slurpu ML (regs[0]) − Canon RAW (posl. 16, i nativ) */   /* CZ3: offset ch4 od baze RAW pri poslednim „jiny“ (0xFFFFFFFF = mimo) + bezel */
static volatile uint32_t v1_n = 0, v1_ts = 0, v1_full4 = 0, v1_rb = 0, v1_ab = 0, v1_abmax = 0, v1_pin = 0xFFFFu, v1_pout = 0xFFFFu, v1_pfl = 0, v1_sfh = 6336u;   /* CZ1: v1_sfh = ocekavany kratky ch4 s P+H */
static void v1_reset(uint32_t full, uint32_t rb)   /* jen z ulohy testeru, PRED x5a1_on */
{
    v1_n = 0; v1_ts = 0; v1_ab = 0; v1_abmax = 0; v1_pin = 0xFFFFu; v1_pout = 0xFFFFu; v1_pfl = 0; v1_full4 = full; v1_rb = rb & 0x1FFFFFFFu; v1_bo = 0xFFFFFFFFu; v1_brun = 0;
    v1_sfh = (full > 6552u * a1h_n) ? full - ((6552u * a1h_n) & ~127u) : 0u;
    cz7_n = 0; cz7_nmv = 0; cz7_mvmax = 0; cz7_wmax = 0; cz7_wsum = 0; cz7_to = 0;   /* CZ7 */   /* CZ1: proud 0x12 = plocha 3744 px (6552 B) × a1h_n, ch4 hlasi floor128 ⇒ 3.3K 6336, 3.5K 6608 */
    a1k_sf = 0; a1k_n = 0; a1k_sum = 0; a1k_max = 0; a1k_inv = 0; a1k_big = 0; a1k_mis = 0;   /* FX156 */
}
static void v1_stop(void)   /* ze sw_stop_wait (STOP list x5) jen pri x5a1_on && !fx_pwr_ev: 2 cteni MMIO + get_us_clock; AbortEDmac jen s pakou V1 a jen kdyz ch4 bezi */
{
    uint32_t t = (uint32_t)get_us_clock(), run = MEM(0xC0F04400u) & 1u, a = MEM(0xC0F04408u) & 0x1FFFFFFFu, full = v1_full4, rb = (r2_act && r2_tgt) ? r2_fs : v1_rb, sf = 0xFFFFFFu;   /* FX187: baze = cil ch4 */
    if (full && rb && a >= rb && a - rb <= full) { uint32_t o = a - rb; if (!run && o == full) sf = 0; else if (run && o < full) sf = full - o; }
    if (sf == 0xFFFFFFu) { a1k_sf = 0; a1k_inv++; v1_bo = (a >= rb) ? a - rb : 0xFFFFFFFFu; v1_brun = run; } else a1k_sf = sf;
    { uint32_t k = v1_son++ & 15u; v1_so[k] = (int32_t)(a - rb); if (run) v1_srun |= 1u << k; else v1_srun &= ~(1u << k); }   /* CZ5 */   /* FX156 K: chybejici bajty snimku N pro start RD snimku N (e2_hook); CZ3: posledni „jiny“ (FX203 3.5K: 166/166) */
    if (!sf) v1_cnt[0]++; else if (sf == v1_sfh) v1_cnt[1]++; else v1_cnt[2]++;   /* FX166; CZ1: v1_sfh (6336 / 6608) */
    uint32_t fl = (sf & 0xFFFFFFu) | (run << 24) | v1_pfl, i = v1_n;
    if (a1_v1 && run && (RECORDING || r5_rm)) r5_v1++;
    if (a1_v1 && run && !RECORDING && !r5_rm) { uint32_t ta = (uint32_t)get_us_clock(); AbortEDmac(4u); uint32_t d = (uint32_t)get_us_clock() - ta; v1_ab++; if (d > v1_abmax) v1_abmax = d; fl |= 1u << 25; }
    if (i < V1_N) { v1_a[i].f = fl; v1_a[i].tin = (uint16_t)(v1_pin > 0xFFFFu ? 0xFFFFu : v1_pin); v1_a[i].tout = (uint16_t)(v1_pout > 0xFFFFu ? 0xFFFFu : v1_pout); }
    v1_n = i + 1u; v1_pin = 0xFFFFu; v1_pout = 0xFFFFu; v1_pfl = 0; v1_ts = t;
    if (r2_act && r2_wr) { r2_done = r2_tgt & 1u; r2_ok |= 1u << r2_done; }   /* FX187: ch4 dopsal snimek N do cile posledniho slurpu ⇒ RD ho cte */
    r2_wr = 0;
}
#define V1_OUT(b) do { if (x5a1_on && v1_ts) { v1_pout = (uint32_t)get_us_clock() - v1_ts; v1_pfl |= (b); } } while (0)
static uint32_t a1k_take(uint32_t xb)   /* FX156 K: z e2_hook (X5A vetev) — sf spotrebovat jednou; vraci posun zdroje RD v B (0 = bez kompenzace) */
{
    uint32_t sf = a1k_sf; a1k_sf = 0;
    if (!a1_k || !sf) return 0u;
    if (sf & 7u) { a1k_mis++; return 0u; }
    if (sf > A1K_MAXR * xb) { a1k_big++; return 0u; }
    a1k_n++; a1k_sum += sf; if (sf > a1k_max) a1k_max = sf;
    if (v1_n && v1_n <= V1_N) v1_a[v1_n - 1u].f |= 1u << 29;   /* b29 = RD tohoto snimku kompenzovan */
    return sf;
}
static volatile uint32_t a1f_e12skip = 0, e38_tk = 0, a1w_want = 0, a1w_on = 0;   /* a1w_on = faze W (1 s): OKNO se meri jen tehdy (cena ~3 us/udalost) */
#define A1W_N 48
static uint32_t a1w_id[A1W_N], a1w_n[A1W_N], a1w_mis[A1W_N], a1w_s[A1W_N], a1w_mn[A1W_N], a1w_mx[A1W_N], a1w_ne[A1W_N];
static volatile uint32_t a1w_act = 0, a1w_p = 0, a1w_t0 = 0, a1w_ov = 0, a1w_fr = 0, a1w_eng = 0, a1w_eng0 = 0;
static void a1w_ev(uint32_t id)   /* FX154: z haku — 1 get_us_clock + citace, zadny zapis HW; po vypinaci nic */
{
    if (!a1w_act || !a1o_on || !a1w_on || fx_pwr_ev) return;
    uint32_t p = a1w_p, t = (uint32_t)get_us_clock() - a1w_t0;
    if (p >= A1W_N) { a1w_ov++; return; }
    if (a1w_n[p] && a1w_id[p] != id) a1w_mis[p]++;
    a1w_id[p] = id; a1w_n[p]++; a1w_s[p] += t; if (t < a1w_mn[p]) a1w_mn[p] = t; if (t > a1w_mx[p]) a1w_mx[p] = t;
    a1w_ne[p] += a1w_eng - a1w_eng0; a1w_eng0 = a1w_eng;
    a1w_p = p + 1u;
}
static volatile uint32_t a1o_n[A1O_NK], a1o_nd[A1O_NK], a1o_c3c[A1O_NK], a1o_dl[A1O_NK], a1o_dmin[A1O_NK], a1o_dmax[A1O_NK], a1o_dsum[A1O_NK], a1o_al[A1O_NK];
static volatile uint32_t a1o_c4[A1O_NK], a1o_c4min[A1O_NK], a1o_c4max[A1O_NK];
static uint32_t a1o_rk[32], a1o_rt[32], a1o_ra[32];
static void a1o_reset(void)   /* jen z ulohy testeru */
{
    a1o_on = 0;
    for (int k = 0; k < A1O_NK; k++) { a1o_n[k] = 0; a1o_nd[k] = 0; a1o_c3c[k] = 0; a1o_dl[k] = 0xFFFFFFFFu; a1o_dmin[k] = 0xFFFFFFFFu; a1o_dmax[k] = 0; a1o_dsum[k] = 0; a1o_al[k] = 0;
                                       a1o_c4[k] = 0xFFFFFFFFu; a1o_c4min[k] = 0xFFFFFFFFu; a1o_c4max[k] = 0; }
    a1o_rn = 0; a1o_stop = 0;
    a1o_rb = (uint32_t)raw_info.buffer & 0x1FFFFFFFu;
    a1w_act = 0; a1w_p = 0; a1w_ov = 0; a1w_fr = 0; a1w_eng = 0; a1w_eng0 = 0;   /* FX154: OKNO */
    for (int p = 0; p < A1W_N; p++) { a1w_id[p] = 0; a1w_n[p] = 0; a1w_mis[p] = 0; a1w_s[p] = 0; a1w_mn[p] = 0xFFFFFFFFu; a1w_mx[p] = 0; a1w_ne[p] = 0; }
}
static void a1o_ev(uint32_t k, uint32_t spec)   /* z haku (i ISR): ~10 cteni + get_us_clock, zadny zapis HW */
{
    if (!a1o_on || fx_pwr_ev || k >= A1O_NK) return;
    uint32_t t = (uint32_t)get_us_clock(), c = x5q_ctx, d;
    if (k == 0u) { d = a1o_stop ? t - a1o_stop : 0xFFFFFFFFu; a1o_stop = t; }   /* STOP: dt = perioda snimku */
    else d = a1o_stop ? t - a1o_stop : 0xFFFFFFFFu;
    uint32_t f = (c && MEM(c + 0x3Cu)) ? 1u : 0u;
    uint32_t a4 = MEM(0xC0F04408u) & 0x1FFFFFFFu, o4 = (a1o_rb && a4 >= a1o_rb && a4 - a1o_rb < 0x01000000u) ? a4 - a1o_rb : 0xFFFFFFFFu;
    uint32_t aux = (o4 == 0xFFFFFFFFu ? 0xFFFFFu : (o4 >> 4)) | ((MEM(0xC0F04400u) & 1u) << 20) | ((MEM(0xC0F26300u) & 1u) << 21) | ((MEM(0xC0F30A00u) & 1u) << 22)
                 | ((MEM(0x2D328u) ? 1u : 0u) << 23) | ((MEM(0x2D32Cu) ? 1u : 0u) << 24) | ((spec & 0x3Fu) << 25) | (f << 31);
    a1o_n[k]++; a1o_c3c[k] += f; a1o_dl[k] = d; a1o_al[k] = aux; a1o_c4[k] = o4;
    if (d != 0xFFFFFFFFu) { a1o_nd[k]++; a1o_dsum[k] += d; if (d < a1o_dmin[k]) a1o_dmin[k] = d; if (d > a1o_dmax[k]) a1o_dmax[k] = d; }
    if (o4 != 0xFFFFFFFFu) { if (o4 < a1o_c4min[k]) a1o_c4min[k] = o4; if (o4 > a1o_c4max[k]) a1o_c4max[k] = o4; }
    uint32_t i = a1o_rn & 31u; a1o_rk[i] = k; a1o_rt[i] = d; a1o_ra[i] = aux; a1o_rn++;
    if (k == 0u) { if (a1w_on) { a1w_t0 = t; a1w_p = 0; a1w_eng = 0; a1w_eng0 = 0; a1w_act = 1; a1w_fr++; } }   /* FX154: OKNO od STOP listu x5 (jen faze W) */
    else if (k <= 3u && a1w_act) { a1w_ev(0xA1000000u | k); if (k == 3u) a1w_act = 0; }   /* SSLT stop / latch / SSLT start; konec OKNA = SSLT start */
}
static volatile uint32_t x5he_n = 0, x5he_st = 0, x5he_or = 0, x5he_bits[5], x5he_t0 = 0, x5he_t1 = 0;
static volatile uint32_t x5he_rt[32];   /* FX166: casy prvnich 32 udalosti (start-sonda P1/P1S) */
static volatile uint32_t x5he_a13[6], x5he_a14[6];   /* X5L1t: adresa zapisu SSLT (EDMAC ch 0x13 C0F26308 / ch 0x14 C0F26408) v okamziku preteceni ⇒ radek */
static void x5he_hook(uint32_t *regs, uint32_t *stack, uint32_t pc)
{
    (void)stack; (void)pc;
    if (fx_pwr_ev) return;
    uint32_t st = regs[0], t = (uint32_t)get_us_clock();
    if (!x5he_n) x5he_t0 = t;
    { uint32_t i = x5he_n; if (i < 6u) { x5he_a13[i] = MEM(0xC0F26308u); x5he_a14[i] = MEM(0xC0F26408u); } }
    if (x5he_n < 32u) x5he_rt[x5he_n] = t;   /* FX166 */
    x5he_t1 = t; x5he_n++; x5he_st = st; x5he_or |= st;
    for (int b = 0; b < 5; b++) if (st & (4u << b)) x5he_bits[b]++;
    a1o_ev(8u, (st & 0x7Cu) >> 2);   /* FX153: osa (ctx+0x3C PRED CBR tohoto ISR) */
}
static void x5hc_hook(uint32_t *regs, uint32_t *stack, uint32_t pc)
{
    (void)regs; (void)stack; (void)pc;
    if (fx_pwr_ev) return;
    uint32_t t = (uint32_t)get_us_clock();
    if (!x5he_n) x5he_t0 = t;
    x5he_t1 = t; x5he_n++;
    a1o_ev(8u, 0x20u);   /* FX153: osa, zaloha CBR (typ neznamy) */
}
static volatile uint32_t x5dl_n = 0, x5dl_hit = 0, x5dl_38 = 0, x5dl_3c = 0, x5dl_ctx = 0;
static void x5dl_hook(uint32_t *regs, uint32_t *stack, uint32_t pc)
{
    (void)stack; (void)pc;
    if (fx_pwr_ev) return;
    uint32_t c = regs[0]; x5dl_n++; x5dl_ctx = c;
    if (c >= 0x1000u && c < 0x20000000u && !(c & 3u)) {
        uint32_t v = MEM(c + 0x38u);
        if (v) { x5dl_hit++; x5dl_38 = v; }
        if (MEM(c + 0x3Cu)) x5dl_3c++;
        a1o_ev(9u, v ? 1u : 0u);   /* FX153: osa — VD (ctx+0x3C PRED pripadnym DeadLine) */
    }
}
#define X5EVR_N 96
static volatile uint32_t x5evr[X5EVR_N], x5evr_n = 0, x5evr_alast = 0;
static void x5ev_hook(uint32_t *regs, uint32_t *stack, uint32_t pc)
{
    (void)stack; (void)pc;
    if (fx_pwr_ev) return;
    uint32_t c = regs[0]; x5ev_n++; x5ev_ctx = c;
    if (regs[7] & 1u) x5ev_r7++;
    if (c >= 0x1000u && c < 0x20000000u && !(c & 3u)) a1o_ev(10u, (regs[7] & 1u) | (MEM(c + 0x38u) ? 2u : 0u));   /* FX153: osa — ctx+0x3C PRI vyhodnoceni (C240) */
    {   /* X5L1o: osa */
        uint32_t sm = MEM(0x25E50u), al = (sm >= 0x1000u && sm < 0x20000000u && !(sm & 3u)) ? MEM(sm + 0xCCu) : 0u, da = al - x5evr_alast, i = x5evr_n;
        uint32_t f3c = (c >= 0x1000u && c < 0x20000000u && !(c & 3u)) ? (MEM(c + 0x3Cu) ? 1u : 0u) : 0u;
        x5evr_alast = al;
        if (i < X5EVR_N) { x5evr[i] = ((((uint32_t)get_ms_clock()) & 0xFFFFu) << 16) | ((da > 255u ? 255u : da) << 8) | (f3c << 1) | (regs[7] & 1u); x5evr_n = i + 1u; }
    }
    if (c >= 0x1000u && c < 0x20000000u && !(c & 3u)) {
        uint32_t v3c = MEM(c + 0x3Cu), v30 = MEM(c + 0x30u);
        if (v3c) x5ev_3c++;
        if (!v30) x5ev_30z++;
        x5ev_p3c = v3c; x5ev_p30 = v30; x5ev_2c = MEM(c + 0x2Cu); x5ev_38 = MEM(c + 0x38u); x5ev_40 = MEM(c + 0x40u);
    }
}
/* X5AT: assert EEKO (FUN_01e002d0 → hak MEM 0x01E80000 = 0x01E022D7 [M FX125] = FUN_01e022d6: priznak 0x01E80128 = 1, soubor/radek/cas 0x01E815C0..,
 * zaznam pro ARM *(0x01E80128+0x14): +0x20 radek, +0x24 jmeno souboru 32 zn.) — EEKO D-cache WB ⇒ nemusi byt videt, i tak cist. */
static void x5at_cpy(char *dst, int n, uint32_t ea) { int i = 0; if (ea >= 0x01E00000u && ea < 0x01F00000u) { const volatile char *c = (const volatile char *)(ea | 0x40000000u); for (; i < n - 1 && c[i] >= 0x20 && c[i] < 0x7F; i++) dst[i] = c[i]; } if (!i) dst[i++] = '-'; dst[i] = 0; }
static void x5at_ekas(char *t, int sz)
{
    char fn[40], rn[36]; uint32_t rl = 0, rp = MEM(0x41E80128u + 0x14u);
    x5at_cpy(fn, sizeof(fn), MEM(0x41E815C0u));
    rn[0] = '-'; rn[1] = 0;
    if (rp >= 0x01E00000u && rp < 0x01F00000u) { uint32_t r = MEM(rp | 0x40000000u); if (r >= 0x01E00000u && r < 0x01F00000u) { rl = MEM((r | 0x40000000u) + 0x20u); x5at_cpy(rn, sizeof(rn), r + 0x24u); } }
    snprintf(t, sz, "  EEKO assert priznak %x | %s r. %d (t %x) | zaznam %s r. %d\n", (unsigned)MEM(0x41E80128u), fn, (int)MEM(0x41E815C4u), (unsigned)MEM(0x41E815C8u), rn, (int)rl);
}
/* X5AT v3: surovy vypis assertu EEKO do ML/LOGS/X5EEKO.TXT — FUN_01e022d6: v kontextu ulohy se soubor/radek NEukladaji na 0x01E815C0, jen printf (UART)
 * + zaznam pro ARM (*(+0x14), kdyz +0x0C == 0xC) + VYPIS ZASOBNIKU 0x80 slov do *(+0x08) ⇒ navratove adresy ⇒ Ghidra urci funkci. Radek 0x01E80120..3F je
 * v RAM videt (priznak 1 [M FX127]). Adresy EEKO → ARM: BTCM 0x4000xxxx → 0xD0280000+, ATCM 0x0000xxxx → 0xD0288000+, RAM 0x01Exxxxx → |0x40000000. */
void display_on(void);   /* ML (deklarovano az nize u FX59) */
static uint32_t ek2arm(uint32_t x)
{
    if (x >= 0x40000000u && x < 0x40010000u) return 0xD0280000u + (x - 0x40000000u);
    if (x >= 0x100u && x < 0x8000u) return 0xD0288000u + x;
    if (x >= 0x01E00000u && x < 0x01F40000u) return x | 0x40000000u;
    return 0u;
}
static void x5at_ekdump(const char *tag)
{
    if (!fio_ok() || RECORDING) return;
    static char b[4096]; int m = 0;
    m += snprintf(b + m, sizeof(b) - m, "X5EEKO %s %s | t %d ms\nstav 0x01E80120..: ", LVFIX_BUILD, tag, (int)get_ms_clock());
    for (int k = 0; k < 8; k++) m += snprintf(b + m, sizeof(b) - m, " %x", (unsigned)MEM(0x41E80120u + 4u * (uint32_t)k));
    uint32_t sd = ek2arm(MEM(0x41E80128u + 8u)), rp = MEM(0x41E80128u + 0x14u), ra = ek2arm(rp), r = ra ? MEM(ra) : 0u, rr = ek2arm(r);
    m += snprintf(b + m, sizeof(b) - m, "\nzasobnik ptr %x → %x | zaznam pp %x → %x → p %x → %x\nzaznam (0x80 B):", (unsigned)MEM(0x41E80128u + 8u), (unsigned)sd, (unsigned)rp, (unsigned)ra, (unsigned)r, (unsigned)rr);
    if (rr) for (uint32_t k = 0; k < 32u; k++) m += snprintf(b + m, sizeof(b) - m, "%s %x", (k & 7u) ? "" : "\n ", (unsigned)MEM(rr + 4u * k));
    if (rr) { char nm[36]; int i = 0; const volatile char *c = (const volatile char *)(rr + 0x24u); for (; i < 32 && c[i] >= 0x20 && c[i] < 0x7F; i++) nm[i] = c[i]; nm[i] = 0; m += snprintf(b + m, sizeof(b) - m, "\nsoubor „%s“ radek %d", nm, (int)MEM(rr + 0x20u)); }
    m += snprintf(b + m, sizeof(b) - m, "\nzasobnik (0x80 slov, * = kod EEKO 0x01E0..0x01E4 lichy):");
    if (sd) for (uint32_t k = 0; k < 128u; k++) { uint32_t v = MEM(sd + 4u * k); m += snprintf(b + m, sizeof(b) - m, "%s %x%s", (k & 7u) ? "" : "\n ", (unsigned)v, (v >= 0x01E00000u && v < 0x01E4F684u && (v & 1u)) ? "*" : ""); if (m > (int)sizeof(b) - 40) break; }
    m += snprintf(b + m, sizeof(b) - m, "\n");
    FILE *f = fio_create("ML/LOGS/X5EEKO.TXT"); if (f) { FIO_WriteFile(f, b, m); FIO_CloseFile(f); }
}
static char x5at_st[96]; static volatile uint32_t x5at_col = 0, x5at_end = 0, x5at_t0 = 0;
static void x5at_osd(const char *st, uint32_t col) { int i = 0; for (; st[i] && i < (int)sizeof(x5at_st) - 1; i++) x5at_st[i] = st[i]; x5at_st[i] = 0; x5at_col = col; }
static void x5at_eek(char *t, int sz) { snprintf(t, sz, "  P0 EEKO start %d (posl %d ms) ref %d (ted %d) assert hak %x reset %x\n", (int)eek_n, (int)eek_t, (int)eek_ref, (int)MEM(0x304D4u + 4u), (unsigned)MEM(0x41E80000u), (unsigned)MEM(0xC022320Cu)); }
#define X5AT_BSZ 131072  /* FX165: 14 kroku (8 a1 + L2K + H/L1C radky) ⇒ odhad ~95 kB; FX164 81920: 7 kroku a1 (~7 kB) + zive/nativ ⇒ ~62 kB; FX161: 5 kroku a1 + 3 zive (FX160 38,6 kB za 4 + 2 ⇒ odhad ~50 kB); malloc pri spusteni testeru */
#define X5AT_BSZ_FX160 49152
#define X5AT_BSZ_OLD 40960   /* FX155: 40 kB (3 kroky a1 + radky V1); FX154: FX153 X5TSUM (24 kB .bss) pretekl v Z5 ⇒ 32 kB alokovany pri spusteni testeru (malloc), zaloha 4 kB static; .bss −20 kB */
static char x5at_bs[4096]; static char *x5at_b = 0; static int x5at_bsz = 0, x5at_drop = 0;
static int x5at_m = 0; static const char *x5at_fn = "ML/LOGS/X5TSUM.TXT";   /* samostatna sada V0b ⇒ X5TSUM2 (neprepsat assert L1) */
static void x5at_put(const char *t)
{
    if (!x5at_b) return;
    int l = (int)strlen(t);
    if (x5at_m + l >= x5at_bsz - 160) {   /* FX154: rezerva 160 B na znacku preteceni + zaverecny pocet (x5at_fin) */
        if (x5at_drop++) return;
        static const char ov[] = "LOG PRETEKL: dalsi radky zahozeny (pocet na konci)\n";
        l = (int)sizeof(ov) - 1; if (x5at_m + l >= x5at_bsz) return;
        memcpy(x5at_b + x5at_m, ov, (size_t)l); x5at_m += l;
    } else { memcpy(x5at_b + x5at_m, t, (size_t)l); x5at_m += l; }
    if (!fio_ok() || RECORDING) return;
    FILE *f = fio_create(x5at_fn); if (f) { FIO_WriteFile(f, x5at_b, x5at_m); FIO_CloseFile(f); }
}
static void x5at_fin(void)   /* FX154: zaverecny radek o preteceni (z rezervy) */
{
    if (!x5at_b || !x5at_drop) return;
    char t[64]; int l = snprintf(t, sizeof(t), "LOG: zahozeno %d radku (buffer %d B)\n", x5at_drop, x5at_bsz);
    if (l > 0 && l < (int)sizeof(t) && x5at_m + l < x5at_bsz) { memcpy(x5at_b + x5at_m, t, (size_t)l); x5at_m += l; }
    if (!fio_ok() || RECORDING) return;
    FILE *f = fio_create(x5at_fn); if (f) { FIO_WriteFile(f, x5at_b, x5at_m); FIO_CloseFile(f); }
}
static void x5at_pxp(uint32_t base, uint32_t pitch, uint32_t rows, uint32_t x0, uint32_t x1, uint32_t *mag, uint32_t *n, uint32_t *ym)   /* UYVY, chroma int8 */
{
    uint32_t sy = 0; *mag = 0; *n = 0;
    for (uint32_t y = 8u; y + 8u < rows; y += 12u) for (uint32_t x = x0; x < x1; x += 16u) {
        const volatile uint8_t *q = (const volatile uint8_t *)(base + y * pitch + (x & ~1u) * 2u);
        int u = (int8_t)q[0], v = (int8_t)q[2]; sy += q[1]; (*n)++;
        if (u > 60 && v > 60) (*mag)++;
    }
    *ym = *n ? sy / *n : 0u;
}
static void x5at_px(uint32_t base, uint32_t x0, uint32_t x1, uint32_t *mag, uint32_t *n, uint32_t *ym) { x5at_pxp(base, 6528u, 768u, x0, x1, mag, n, ym); }
static void x5at_edmac(const char *tag)   /* X5AT: stav (+0) a adresa (+8) vsech kanalu EDMAC (ML edmac_get_base) — kde vazne prava dlazdice */
{
    static const uint32_t eb[3] = { 0xC0F04000u, 0xC0F26000u, 0xC0F30000u };
    char t[320]; int m = snprintf(t, sizeof(t), "  EDMAC %s (ch:stav/adresa, jen stav!=0 nebo 0x0A):", tag);
    for (uint32_t ch = 0; ch < 48u; ch++) {
        uint32_t b = eb[ch >> 4] + ((ch & 0xFu) << 8), st = MEM(b), ad = MEM(b + 8u);
        if (st || ch == 0x0Au) m += snprintf(t + m, sizeof(t) - m, " %x:%x/%x", (unsigned)ch, (unsigned)st, (unsigned)ad);
        if (m > (int)sizeof(t) - 24) { t[m] = 0; x5at_put(t); m = snprintf(t, sizeof(t), "   "); }
    }
    m += snprintf(t + m, sizeof(t) - m, "\n"); x5at_put(t);
}
static int x5at_gr = 0;   /* X5L1q: navrat crop_x5_test(_t) posledniho prepnuti (x5at_go vraci -5, kdyz sirka neplati) */
static int x5at_go_t(uint32_t w, int ta, int tb)   /* X5L1q: sirka + TEST casovace A/B; bez crop_x5_test_t jen ta = tb = 0 */
{
    { uint32_t sm = MEM(0x25E50u); x5evr_alast = (sm >= 0x1000u && sm < 0x20000000u && !(sm & 3u)) ? MEM(sm + 0xCCu) : 0u; x5evr_n = 0; }   /* X5L1o: osa od rekonfigurace */
    int r = &crop_x5_test_t ? crop_x5_test_t((int)w, ta, tb) : ((ta || tb) ? -9 : crop_x5_test((int)w));
    x5at_gr = r;
    uint32_t t = (uint32_t)get_ms_clock();
    while ((uint32_t)get_ms_clock() - t < 5000u && !(lv && !LV_PAUSED && x5_act() == w) && !fx_pwr_ev) msleep(100);
    msleep(1500);
    { char t[160]; x5at_ekas(t, sizeof(t)); x5at_put(t); }   /* assert EEKO (X5L1o: P0 starteeko uz neni — slot ma hak readout-done) */
    return (lv && !LV_PAUSED && x5_act() == w) ? r : -5;
}
static int x5at_go(uint32_t w) { return x5at_go_t(w, 0, 0); }   /* X5L1q: casovace vzdy zpet na nativ */
static int x5at_alive(void) { return !fx_pwr_ev && lv && !RECORDING; }
/* X5L1s (user 11.–13.10.: „2x kos rozjede nahled, skoro cely, jen bez kontrastu“ — NIKDY nezmereno): krok „2x kos“ = user otevre a zavre ML menu
 * (5D3: kos = ML menu ⇒ po zavreni crop_rec cm_lv_apply / zoom bounce = reinit LV). Ceka max 60 s na otevreni a 60 s na zavreni; pak LV + 4,5 s,
 * aby M0 (m0_cur vynulovan, m0_seen prazdne, pripona m0_sfx „K1“/„K2“) zapsal registry SSLT + X5DEV/X5LCD/L0/L1 PO reinitu.
 * Navrat: 1 = probehlo, -6 = menu neotevreno, -7 = nezavreno, -5 = LV nebezi. */
static char m0_sfx[4] = "";
static int m0_nseen;
static uint32_t m0_cur;
static volatile uint32_t x5at_kos_t1 = 0, x5at_kos_t2 = 0;   /* doba otevreneho menu, doba do behu LV (ms) */
#define X5AT_KOS 1u   /* user: 2x kos (otevrit + zavrit ML menu) */
#define X5AT_ZB  2u   /* tester: zoom bounce x5 → x1 → x5 (crop_x5_bounce = tataz vetev jako po zavreni menu) */
#define X5AT_PR  3u   /* tester: vynuceny Pause/Resume (crop_x5_pr = cesta testeru FX139–FX144) */
static int x5at_spec(uint32_t typ, int n)
{
    uint32_t t;
    x5at_kos_t1 = 0;
    if (typ == X5AT_KOS) {
        t = (uint32_t)get_ms_clock();
        while (!gui_menu_shown() && (uint32_t)get_ms_clock() - t < 60000u && x5at_alive()) msleep(100);
        if (!gui_menu_shown()) return -6;
        t = (uint32_t)get_ms_clock();
        while (gui_menu_shown() && (uint32_t)get_ms_clock() - t < 60000u && !fx_pwr_ev) msleep(50);
        if (gui_menu_shown()) return -7;
        x5at_kos_t1 = (uint32_t)get_ms_clock() - t;
    }
    { uint32_t sm = MEM(0x25E50u); x5evr_alast = (sm >= 0x1000u && sm < 0x20000000u && !(sm & 3u)) ? MEM(sm + 0xCCu) : 0u; x5evr_n = 0; }   /* osa od zasahu */
    if (typ != X5AT_KOS) {
        int r = (typ == X5AT_ZB) ? (&crop_x5_bounce ? crop_x5_bounce() : -9) : (&crop_x5_pr ? crop_x5_pr() : -9);
        if (r < 0) return r;
    }
    { static const char * const spc[4] = { "X", "K", "B", "P" }; snprintf(m0_sfx, sizeof(m0_sfx), "%s%d", spc[typ & 3u], n & 7); }   /* ML snprintf nema %c */
    m0_nseen = 0; m0_cur = 0;
    t = (uint32_t)get_ms_clock();
    while ((uint32_t)get_ms_clock() - t < 8000u && !(lv && !LV_PAUSED) && !fx_pwr_ev) msleep(100);
    x5at_kos_t2 = (uint32_t)get_ms_clock() - t;
    msleep(4500);
    { char t2[160]; x5at_ekas(t2, sizeof(t2)); x5at_put(t2); }
    return (lv && !LV_PAUSED) ? 1 : -5;
}
/* X5L1k: zivost vystupu = otisk tychz adres v case (pravidlo: ne podle citacu jobu) */
static uint32_t x5at_hash(uint32_t base, uint32_t pitch, uint32_t w)
{
    uint32_t h = 2166136261u;
    for (uint32_t y = 8u; y < 368u; y += 6u) for (uint32_t x = 0; x < w * 2u; x += 32u) h = (h ^ *(const volatile uint32_t *)(base + y * pitch + x)) * 16777619u;
    return h;
}
static void x5at_live(char *t, int sz, const char *tag, uint32_t a, uint32_t b, uint32_t pitch, uint32_t w)
{
    uint32_t a0 = x5at_hash(a, pitch, w), b0 = b ? x5at_hash(b, pitch, w) : 0u; msleep(1000);
    uint32_t a1 = x5at_hash(a, pitch, w), b1 = b ? x5at_hash(b, pitch, w) : 0u;
    snprintf(t, sz, "  %s zivost (otisk tychz adres, 1 s): A %x→%x B %x→%x ⇒ %s\n", tag, (unsigned)a0, (unsigned)a1, (unsigned)b0, (unsigned)b1, (a0 != a1 || b0 != b1) ? "ZIVE" : "ZAMRZLE");
}
static void x5at_pr(char *t, int sz, const char *tag)   /* posledni zaznamy kruhu sad pyramidy */
{
    int m = snprintf(t, sz, "  %s sady (t mod 1000, typ sel sada; typ 1 AW 2 GR 3 cmd3L0 4 cmd3L1):", tag);
    uint32_t n = x5pr_n, s0 = n > 24u ? n - 24u : 0u;
    for (uint32_t i = s0; i < n && m < sz - 24; i++) { uint32_t v = x5pr[i % X5PR_N]; m += snprintf(t + m, sz - m, " %d:%d%d%d", (int)(((v >> 12) & 0xFFFFFu) % 1000u), (int)((v >> 8) & 0xFu), (int)((v >> 4) & 0xFu), (int)(v & 0xFu)); }
    if (m < sz - 2) { t[m++] = '\n'; t[m] = 0; }
}
/* X5L1c sonda (NOC_L1_SYNTEZA §6, jen cteni): ctecka urovne 0 ze stinu engio (jako 3A04C v M0) + readback slotu L1 + stav/fronta developu.
 * Predikce: 3279 orez 0x00020002 · 3285 0x7FFD7FFD (A i B), radek 0x01870B60, sirka 0x33F, roztec 0xBA0, stav 3 · 3287 orez 0, sirka 0x33F, stav 1↔3. */
static void x5at_sonda(char *t, int sz, const char *tag)
{
    uint32_t ty, cap, st = x5_stage(&ty), qn = x5_jobq(&cap);
    snprintf(t, sz, "  %s sonda: L0 orez A %x B %x radek %x sirka %x roztec %x | slot L1 sub %d +40 %x +60 %x +13C %d +150 %d | stav %d (typ %d) fronta %d/%d\n", tag,
             (unsigned)shamem_read(0xC0F3AC04u), (unsigned)shamem_read(0xC0F3AC38u), (unsigned)shamem_read(0xC0F3ABE0u), (unsigned)shamem_read(0xC0F3ABFCu), (unsigned)shamem_read(0xC0F3ABECu),
             (int)x5l1_sub, (unsigned)x5l1_rb[0], (unsigned)x5l1_rb[1], (int)x5l1_rb[2], (int)x5l1_rb[3], (int)st, (int)ty, (int)qn, (int)cap);
}
/* cekani ms se vzorkem stavu/fronty kazdych 100 ms: pocty stavu 1 / 3 / jiny, posledni stav, max a posledni fronta (vzorek „posledni + pocet“) */
static void x5at_stw(uint32_t ms, uint32_t *c, uint32_t *stl, uint32_t *qmx, uint32_t *ql)
{
    uint32_t t0 = (uint32_t)get_ms_clock(), ty, cap; c[0] = c[1] = c[2] = 0; *stl = 0xFFFFFFFFu; *qmx = 0; *ql = 0xFFFFFFFFu;
    while ((uint32_t)get_ms_clock() - t0 < ms && !fx_pwr_ev) {
        uint32_t st = x5_stage(&ty), q = x5_jobq(&cap);
        c[st == 1u ? 0 : st == 3u ? 1 : 2]++; *stl = st;
        if (q != 0xFFFFFFFFu && q > *qmx) *qmx = q;
        *ql = q;
        msleep(100);
    }
}
static volatile uint32_t x5at_x3n = 0, x5at_x2c = 0, x5at_x2b = 0;   /* X5L1g: serie ROM tabulek X3n (hotova) */
static volatile uint32_t x5at_suite = 1;   /* 1 = L1 (X1 + X2b), 2 = V0b (X3..X5) — po zaseknuti EEKO se uz nic dalsiho nezmeri ⇒ 2 behy */
static void x5at_mark(uint32_t suite)   /* X5AT: znacka „spusteno“ (zapis PRED sadou) */
{
    int l1 = (suite >= 1) || strstr(x5at_mk, " L1") != 0, vb = (suite == 2);
    snprintf(x5at_mk, sizeof(x5at_mk), "%s cm=%d%s%s\n", LVFIX_BUILD, x5at_cm0, l1 ? " L1" : "", vb ? " V0B" : "");
    if (!fio_ok() || RECORDING) return;
    FILE *f = fio_create(X5AT_MRK); if (f) { FIO_WriteFile(f, x5at_mk, strlen(x5at_mk)); FIO_CloseFile(f); }
}
static void x5at_boot(void)   /* jednou po startu (fio_ok + LV): ktera sada je na rade */
{
    char b[96]; int n = (int)strlen(LVFIX_BUILD);
    x5at_boot_done = 1; memset(b, 0, sizeof(b));
    if (!x5at_autoen) { x5at_auto = 0; return; }   /* FX170: produkt — tester jen z menu crop_rec (autostart by po novem buildu prebil automat a1) */
    if (read_file(X5AT_MRK, b, sizeof(b) - 1) <= 0 || strncmp(b, LVFIX_BUILD, (size_t)n) != 0 || b[n] != ' ') { x5at_auto = 1; x5at_mk[0] = 0; x5at_cm0 = -1; return; }
    memcpy(x5at_mk, b, sizeof(x5at_mk) - 1); x5at_mk[sizeof(x5at_mk) - 1] = 0;
    { char *c = strstr(b, "cm="); x5at_cm0 = c ? (c[3] == '-' ? -1 : c[3] - '0') : -1; if (x5at_cm0 > 3) x5at_cm0 = -1; }
    x5at_auto = !strstr(b, " L1") ? 1u : 0u;   /* X5L1c: autostart jen sada L1; V0b jen z menu (RUN V0b) */
}
/* ═══ X5L1u (FX147, 14.10.2026; memory research_2026_10_14_3k3_nahled/SYNTEZA.md §4) — SERIE „H_HOOK + S1 + skoky“, 1 promenna na krok ═══
 * Model D [K R1]: jedna prvotni porucha P se sama udrzuje (SSLT_DRV_Start bez priznaku dokonceni ⇒ StartEDmac bez nove velikosti) ⇒ 697 + 86 = 784.
 * H_HOOK [M R3, 2 body]: FX138 (BEZ haku testeru readout-done/ISR/DeadLine) po 2x kosi zivy, plna vyska, bez pasu; FX145 (S haky) pas od DEV r. 341 + SMO 24/s.
 * ⇒ pasivni sber BEZ haku testeru (stav 10×/s z ulohy testeru: MEMNAVI alloc, ctx+3C, priznaky SHREK 0x2D328/32C, ch13/ch14 bezi/stoji);
 *   haky jen Z1 (1 s: adresa ctx, pak pryc) a Z4 (= FX145: readout-done pres bounce + 1 s ISR + 1 s DeadLine, pak pryc).
 *   Z1 nativ (+ctx, P0 N) · Z2 3288 PR bez haku (+P0 L1) · Z3 bounce BEZ haku · Z4 bounce S haky · Z5 bounce BEZ haku
 *   · Z6 S1 ABAB zive bez prechodu (var 4 / 16 A288 / 17 A28C / 18 A290 = 0x1100, R2 H_mix) · Z7 PR + skoky L2/L3/L4 = 0 (R4) · Z8 nativ.
 * Vynechano: 2560 10 b — FX144 Z2 [M] uz zmeril (38464 0x690 = 1680 B, SMO FIFO 24/s, alloc +24) ⇒ bajtovy model R3 vyvracen existujicimi daty. */
static volatile uint32_t x5at_hk = 0;        /* runtime hradlo: 1 = readout-done hak po celou sadu (chovani FX146); FX147 = 0 (haky jen Z1/Z4) */
static volatile uint32_t x5at_x1 = 0;        /* krok X1 3279 (FX146: zdravi + AB) — FX147 vypnut (by instaloval hak pred serii) */
static volatile uint32_t x5q_ctx = 0;        /* ctx evfReadOutDone — adresa se meni beh od behu (X5TSUM 0x6A2B1C..0x6A2EB8) ⇒ zachycen v Z1 */
typedef struct { uint32_t n, ms, al, c3c, run13, run14, st13, st14, o13, o14, lf, l13, l14, f[4], p13[4], c13[4], p14[4], c14[4]; } x5q_t;
static void x5q_add(uint32_t *pv, uint32_t *pc, uint32_t *po, uint32_t v)
{
    for (int i = 0; i < 4; i++) if (pc[i] && pv[i] == v) { pc[i]++; return; }
    for (int i = 0; i < 4; i++) if (!pc[i]) { pv[i] = v; pc[i] = 1; return; }
    (*po)++;
}
/* pasivni vzorek 10×/s BEZ haku: kanal „stoji“ = ukazatel +8 stejny po 30 us (pri ~300 MB/s by se posunul o ~9 kB); per kategorie posledni + pocet */
static void x5at_poll(uint32_t ms, x5q_t *q)
{
    memset(q, 0, sizeof(*q));
    uint32_t sm = MEM(0x25E50u), ok = (sm >= 0x1000u && sm < 0x20000000u && !(sm & 3u)) ? 1u : 0u, a0 = ok ? MEM(sm + 0xCCu) : 0u;
    uint32_t cx = x5q_ctx, t0 = (uint32_t)get_ms_clock();
    while ((uint32_t)get_ms_clock() - t0 < ms && !fx_pwr_ev) {
        uint32_t a13 = MEM(0xC0F26308u), a14 = MEM(0xC0F26408u), s13 = MEM(0xC0F26300u), s14 = MEM(0xC0F26400u);
        uint32_t tu = (uint32_t)get_us_clock(); while ((uint32_t)get_us_clock() - tu < 30u) { }
        uint32_t b13 = MEM(0xC0F26308u), b14 = MEM(0xC0F26408u);
        uint32_t f = (MEM(0x2D328u) ? 1u : 0u) | (MEM(0x2D32Cu) ? 2u : 0u);
        q->f[f]++; q->lf = f;
        if (s13 & 1u) q->run13++;
        if (s14 & 1u) q->run14++;
        if (a13 == b13) { q->st13++; x5q_add(q->p13, q->c13, &q->o13, a13); }
        if (a14 == b14) { q->st14++; x5q_add(q->p14, q->c14, &q->o14, a14); }
        if (cx && MEM(cx + 0x3Cu)) q->c3c++;
        q->l13 = b13; q->l14 = b14; q->n++;
        msleep(100);
    }
    q->ms = (uint32_t)get_ms_clock() - t0;
    q->al = (ok ? MEM(sm + 0xCCu) : 0u) - a0;
}
static void x5at_qlog(const char *tag, const x5q_t *q)
{
    static char t[320]; uint32_t ms = q->ms ? q->ms : 1u;
    snprintf(t, sizeof(t), "  %s poll %d vzorku / %d ms: alloc +%d (%d/s) | ctx+3C!=0 %d (ctx %x) | SHREK 2D328/32C 00 %d 10 %d 01 %d 11 %d posl %d | bezi ch13 %d ch14 %d\n",
             tag, (int)q->n, (int)q->ms, (int)q->al, (int)(q->al * 1000u / ms), (int)q->c3c, (unsigned)x5q_ctx, (int)q->f[0], (int)q->f[1], (int)q->f[2], (int)q->f[3], (int)q->lf,
             (int)q->run13, (int)q->run14); x5at_put(t);
    snprintf(t, sizeof(t), "  %s stoji ch13 %d: %x x%d %x x%d %x x%d %x x%d jine %d | ch14 %d: %x x%d %x x%d %x x%d %x x%d jine %d | posl %x %x\n", tag,
             (int)q->st13, (unsigned)q->p13[0], (int)q->c13[0], (unsigned)q->p13[1], (int)q->c13[1], (unsigned)q->p13[2], (int)q->c13[2], (unsigned)q->p13[3], (int)q->c13[3], (int)q->o13,
             (int)q->st14, (unsigned)q->p14[0], (int)q->c14[0], (unsigned)q->p14[1], (int)q->c14[1], (unsigned)q->p14[2], (int)q->c14[2], (unsigned)q->p14[3], (int)q->c14[3], (int)q->o14,
             (unsigned)q->l13, (unsigned)q->l14); x5at_put(t);
}
/* vystup developu 3288 (DEVA/DEVB, 1600×376, roztec 3200): buffer, do ktereho se PRAVE NEPISE (logika M0), necache alias */
static uint32_t x5at_devbuf(void)
{
    uint32_t a08 = MEM(0xC0F04A08u) & 0x0FFFFFFFu, A = 0x0C580000u, B = 0x11680000u;
    return ((a08 >= A && a08 < A + 3200u * 768u + 0x10000u) ? B : A) | 0x40000000u;
}
/* Y p1/p50/p99 + U/V prumer a prumerna odchylka (×10) — radky 8..328 (nad pasem FX145 od ř. 340), vzorek kazdy 4. radek / 8. pixel; chroma int8 */
static void x5at_ystat(const char *tag, uint32_t base)
{
    static uint32_t h[256]; static char t[200];
    memset(h, 0, sizeof(h));
    int su = 0, sv = 0; uint32_t n = 0;
    for (uint32_t y = 8u; y < 328u; y += 4u) { const volatile uint8_t *p = (const volatile uint8_t *)(base + y * 3200u);
        for (uint32_t x = 0; x < 3200u; x += 16u) { h[p[x + 1u]]++; su += (int8_t)p[x]; sv += (int8_t)p[x + 2u]; n++; } }
    int um = n ? su / (int)n : 0, vm = n ? sv / (int)n : 0; uint32_t du = 0, dv = 0;
    for (uint32_t y = 8u; y < 328u; y += 4u) { const volatile uint8_t *p = (const volatile uint8_t *)(base + y * 3200u);
        for (uint32_t x = 0; x < 3200u; x += 16u) { int u = (int8_t)p[x] - um, v = (int8_t)p[x + 2u] - vm; du += (uint32_t)(u < 0 ? -u : u); dv += (uint32_t)(v < 0 ? -v : v); } }
    uint32_t c = 0, p1 = 0, p50 = 0, p99 = 0, k1 = n / 100u, k50 = n / 2u, k99 = n - n / 100u; int g1 = 0, g50 = 0, g99 = 0;
    for (uint32_t i = 0; i < 256u; i++) { c += h[i]; if (!g1 && c > k1) { p1 = i; g1 = 1; } if (!g50 && c > k50) { p50 = i; g50 = 1; } if (!g99 && c >= k99) { p99 = i; g99 = 1; } }
    snprintf(t, sizeof(t), "  %s DEV %x: Y p1 %d p50 %d p99 %d | U prumer %d odch %d | V prumer %d odch %d (x10) | n %d\n", tag, (unsigned)base, (int)p1, (int)p50, (int)p99,
             um, (int)(n ? du * 10u / n : 0u), vm, (int)(n ? dv * 10u / n : 0u), (int)n); x5at_put(t);
}
/* dump DEV (1600×376) + volitelne L0 (784×5888, adresa posledni zpravy cmd3 = sada, kterou cte develop) — offline pas / stridani sad (R3 §6.1) */
static void x5at_dump(const char *tag, int l0)
{
    static char t[200]; char fn[48];
    if (!fio_ok() || RECORDING || fx_pwr_ev) return;
    uint32_t dv = x5at_devbuf(), a0 = x5py_n ? (x5py_adr[0] & 0x1FFFFFFFu) : 0u;
    snprintf(fn, sizeof(fn), "ML/LOGS/X5U_%s_DEV.YUV", tag);
    FILE *g = fio_create(fn); if (g) { FIO_WriteFile(g, (void *)dv, 3200u * 376u); FIO_CloseFile(g); }
    if (l0 && a0 >= 0x00100000u && a0 + 784u * 5888u < 0x20000000u) {
        snprintf(fn, sizeof(fn), "ML/LOGS/X5U_%s_L0.BIN", tag);
        g = fio_create(fn); if (g) { FIO_WriteFile(g, (void *)(a0 | 0x40000000u), 784u * 5888u); FIO_CloseFile(g); }
    }
    snprintf(t, sizeof(t), "  dump %s: DEV %x L0 %x (zprav cmd3 %d) | ch13 %x ch14 %x\n", tag, (unsigned)dv, (unsigned)(l0 ? a0 : 0u), (int)x5py_n, (unsigned)MEM(0xC0F26308u), (unsigned)MEM(0xC0F26408u)); x5at_put(t);
}
/* P0 (R2 §5): tabulky jobu Canonu PRED nasi substituci (job[10..14]: C0F3D 0x7C4, SUSAN 0xEF0, BI 0x118, LUT 0x1000, Postpro 0x58) + slot developu 0x1F0
 * + Jukai RAM 0x2D31C/20 + stiny engio. Kopie CPU do necache bufferu (FIO = DMA, D-cache WB), pak X5TAB_<tag>.BIN / X5SLT_<tag>.BIN. Predikce [K]: N == L1 bitove. */
static void x5at_p0(const char *tag)
{
    static char t[320]; char fn[40];
    uint32_t g0 = x5p0_got, tw = (uint32_t)get_ms_clock();
    x5p0_req = 1;
    while (x5p0_got == g0 && (uint32_t)get_ms_clock() - tw < 500u && !fx_pwr_ev) msleep(20);
    x5p0_req = 0;
    const volatile uint32_t *j = x5p0_job;
    snprintf(t, sizeof(t), "  P0 %s job %s h %x: 0..9 %x %x %x %x %x %x %x %x %x %x | tabulky %x %x %x %x %x | F %x 10 %x 11 %x 12 %x 13 %x 14 %x\n", tag, x5p0_got != g0 ? "OK" : "NEZACHYCEN",
             (unsigned)x5p0_h, (unsigned)j[0], (unsigned)j[1], (unsigned)j[2], (unsigned)j[3], (unsigned)j[4], (unsigned)j[5], (unsigned)j[6], (unsigned)j[7], (unsigned)j[8], (unsigned)j[9],
             (unsigned)j[10], (unsigned)j[11], (unsigned)j[12], (unsigned)j[13], (unsigned)j[14], (unsigned)j[15], (unsigned)j[16], (unsigned)j[17], (unsigned)j[18], (unsigned)j[19], (unsigned)j[20]); x5at_put(t);
    uint32_t sb = MEM(0x26408u), sh = (sb >= 0x1000u && sb < 0x20000000u && !(sb & 3u)) ? MEM(sb + 0xCu) : 0u, d = (sh >= 0x1000u && sh < 0x20000000u && !(sh & 3u)) ? sh + 8u : 0u;
    if (d && MEM(d) != 5u) d = 0;
    snprintf(t, sizeof(t), "  P0 %s RAM 2D31C %x 2D320 %x | stin C0F2C044 %x A284..A294 %x %x %x %x %x A450 %x A454 %x | 2C058 %x 2C05C %x | slot %x +13C %d +144 %d +150 %d +178 %x +188 %d\n", tag,
             (unsigned)MEM(0x2D31Cu), (unsigned)MEM(0x2D320u), (unsigned)shamem_read(0xC0F2C044u), (unsigned)shamem_read(0xC0F3A284u), (unsigned)shamem_read(0xC0F3A288u), (unsigned)shamem_read(0xC0F3A28Cu),
             (unsigned)shamem_read(0xC0F3A290u), (unsigned)shamem_read(0xC0F3A294u), (unsigned)shamem_read(0xC0F3A450u), (unsigned)shamem_read(0xC0F3A454u), (unsigned)shamem_read(0xC0F2C058u),
             (unsigned)shamem_read(0xC0F2C05Cu), (unsigned)d, d ? (int)MEM(d + 0x13Cu) : -1, d ? (int)MEM(d + 0x144u) : -1, d ? (int)MEM(d + 0x150u) : -1, d ? (unsigned)MEM(d + 0x178u) : 0u, d ? (int)MEM(d + 0x188u) : -1); x5at_put(t);
    if (x5p0_got == g0 || !fio_ok() || RECORDING || fx_pwr_ev) return;
    static const uint32_t tl[5] = { 0x7C4u, 0xEF0u, 0x118u, 0x1000u, 0x58u };
    uint8_t *b = fio_malloc(0x2C00u); if (!b) return;
    uint32_t o = 0;
    for (int i = 0; i < 5; i++) { uint32_t a = j[10 + i]; int ok = (a >= 0x1000u && !(a & 3u) && (a < 0x60000000u || a >= 0xFF000000u));
        for (uint32_t k = 0; k < tl[i]; k += 4u) *(uint32_t *)(b + o + k) = ok ? *(const volatile uint32_t *)(a + k) : 0xDEADDEADu;
        o += tl[i]; }
    snprintf(fn, sizeof(fn), "ML/LOGS/X5TAB_%s.BIN", tag);
    FILE *g = fio_create(fn); if (g) { FIO_WriteFile(g, b, o); FIO_CloseFile(g); }
    if (d) { for (uint32_t k = 0; k < 0x1F0u; k += 4u) *(uint32_t *)(b + k) = MEM(d + k);
             snprintf(fn, sizeof(fn), "ML/LOGS/X5SLT_%s.BIN", tag); g = fio_create(fn); if (g) { FIO_WriteFile(g, b, 0x1F0u); FIO_CloseFile(g); } }
    fio_free(b);
}
/* = FX146: readout-done ven (vzdy), 1 s HEADERROR uvnitr ISR (zaloha CBR), 1 s DeadLine CBR, pak NIC zpet (FX147: zadny hak mimo okna) */
static void x5at_hkwin(const char *tag)
{
    static char u[256];
    if (!eek_ret) unpatch_memory(X5EV_ADDR);
    eek_ret = -98;
    if (fx_pwr_ev) return;
    x5he_n = 0; x5he_st = 0; x5he_or = 0; x5he_t0 = x5he_t1 = 0; for (int b = 0; b < 5; b++) x5he_bits[b] = 0;
    for (int b = 0; b < 6; b++) { x5he_a13[b] = 0; x5he_a14[b] = 0; }
    int hw = 0, hr = patch_hook_function(X5HE_ADDR, X5HE_ORIG, &x5he_hook, "lvfix: X5AT HEADERROR v ISR");
    if (hr) { hw = hr; hr = patch_hook_function(X5HC_ADDR, X5HC_ORIG, &x5hc_hook, "lvfix: X5AT HeadError CBR"); }
    msleep(1000);
    if (!hr && !fx_pwr_ev) unpatch_memory(hw ? X5HC_ADDR : X5HE_ADDR);
    uint32_t hn = x5he_n, per = hn > 1u ? (x5he_t1 - x5he_t0) / (hn - 1u) : 0u;
    x5dl_n = 0; x5dl_hit = 0; x5dl_38 = 0; x5dl_3c = 0; x5dl_ctx = 0;
    int dr = fx_pwr_ev ? -97 : patch_hook_function(X5DL_ADDR, X5DL_ORIG, &x5dl_hook, "lvfix: X5AT DeadLine");
    msleep(1000);
    if (!dr && !fx_pwr_ev) unpatch_memory(X5DL_ADDR);
    snprintf(u, sizeof(u), "  %s HEADERROR %s hak %d (ISR %d): 1 s volani %d | C0F070DC posl %x OR %x | CCD %d FIFO %d AF %d SMO %d SMOFIFO %d | perioda %d us\n",
             tag, hw ? "CBR" : "ISR", hr, hw, (int)hn, (unsigned)x5he_st, (unsigned)x5he_or, (int)x5he_bits[0], (int)x5he_bits[1], (int)x5he_bits[2], (int)x5he_bits[3], (int)x5he_bits[4], (int)per); x5at_put(u);
    snprintf(u, sizeof(u), "  %s preteceni: EDMAC ch13 %x %x %x %x | ch14 %x %x %x %x\n", tag, (unsigned)x5he_a13[0], (unsigned)x5he_a13[1], (unsigned)x5he_a13[2], (unsigned)x5he_a13[3],
             (unsigned)x5he_a14[0], (unsigned)x5he_a14[1], (unsigned)x5he_a14[2], (unsigned)x5he_a14[3]); x5at_put(u);
    snprintf(u, sizeof(u), "  %s DeadLine hak %d: 1 s VD %d | ctx+38!=0 (DeadLine) %d posl %x | ctx+3C!=0 pri VD %d | ctx %x | readout hak %d (ven)\n",
             tag, dr, (int)x5dl_n, (int)x5dl_hit, (unsigned)x5dl_38, (int)x5dl_3c, (unsigned)x5dl_ctx, eek_ret); x5at_put(u);
}
/* mereni kroku: pasivni poll 4 s, zivost (otisk tychz adres 1 s) vystupu developu a LCD, Y/U/V (3288), readback skoku/CLCSIZE, kruh sad pyramidy */
static void x5at_meas(const char *tag, int l1)
{
    static char u[300]; x5q_t q;
    uint32_t j0 = x5j_all;
    x5at_poll(4000u, &q); x5at_qlog(tag, &q);
    snprintf(u, sizeof(u), "  %s stav: joby %d/s | okno 383D4 %x 383DC %x | Ws %d 38464 %x 3844C %x 38434 %x | HEAD4 %x HEAD3 %x | 6008 %x 6014 %x | dispsize %d preset %d\n", tag,
             (int)((x5j_all - j0) * 1000u / (q.ms ? q.ms : 1u)), (unsigned)shamem_read(0xC0F383D4u), (unsigned)shamem_read(0xC0F383DCu), (int)x5_S[0x14 / 4], (unsigned)shamem_read(0xC0F38464u),
             (unsigned)shamem_read(0xC0F3844Cu), (unsigned)shamem_read(0xC0F38434u), (unsigned)shamem_read(0xC0F07150u), (unsigned)shamem_read(0xC0F0713Cu), (unsigned)shamem_read(0xC0F06008u),
             (unsigned)shamem_read(0xC0F06014u), (int)lv_dispsize, &crop_preset_index ? crop_preset_index : -1); x5at_put(u);
    if (l1) x5at_live(u, sizeof(u), tag, 0x4C580000u, 0x51680000u, 3200u, 1600u); else x5at_live(u, sizeof(u), tag, 0x4EE00000u, 0x54000000u, 2304u, 1152u);
    x5at_put(u);
    { struct vram_info *lv5 = get_yuv422_vram(); uint32_t lcd = lv5 ? (uint32_t)lv5->vram : 0u;
      if (lcd >= 0x40000000u && lcd < 0x60000000u) { x5at_live(u, sizeof(u), "LCD", lcd, 0u, 1440u, 720u); x5at_put(u); } }
    if (l1) x5at_ystat(tag, x5at_devbuf());
    snprintf(u, sizeof(u), "  %s readback: 384CC %x 384FC %x 3852C %x | S+D4 %x D8 %x DC %x skip0 %d (zapsano %d) | CLCSIZE 2D334 %x 2D338 %x | 6804 %x | x5_act %d SSLT hak %d\n", tag,
             (unsigned)shamem_read(0xC0F384CCu), (unsigned)shamem_read(0xC0F384FCu), (unsigned)shamem_read(0xC0F3852Cu), (unsigned)x5_S[0xD4 / 4], (unsigned)x5_S[0xD8 / 4], (unsigned)x5_S[0xDC / 4],
             (int)x5_skip0, (int)x5_skip0_n, (unsigned)MEM(0x2D334u), (unsigned)MEM(0x2D338u), (unsigned)shamem_read(0xC0F06804u), (int)x5_act(), (int)x5_sl_n); x5at_put(u);
    x5at_pr(u, sizeof(u), tag); x5at_put(u);
}
static void x5u_hdr(int k, const char *nm, int r)
{
    static char t[160];
    snprintf(t, sizeof(t), "KROK Z%d %s | x5_act %d | t %d ms | prepnuti %d (crop %d)\n", k, nm, (int)x5_act(), (int)get_ms_clock(), r, x5at_gr); x5at_put(t);
}
static void x5u_osd(int k, const char *nm) { static char t[96]; snprintf(t, sizeof(t), "X5 serie %d/8: %s", k, nm); x5at_osd(t, COLOR_YELLOW); }
static void x5at_ser_u(void)
{
    static char t[256]; int r;
    /* Z1 nativ: ctx (hak readout-done 1 s, pak pryc) + P0 N */
    x5u_osd(1, "nativ (+ctx, P0)"); r = x5at_go(0u); x5u_hdr(1, "nativ (+ctx, P0)", r);
    if (x5at_alive()) {
        uint32_t n0 = x5ev_n; int hr = patch_hook_function(X5EV_ADDR, X5EV_ORIG, &x5ev_hook, "lvfix: X5AT readout-done (ctx 1 s)");
        msleep(1000);
        if (!hr && !fx_pwr_ev) unpatch_memory(X5EV_ADDR);
        uint32_t c = x5ev_ctx; x5q_ctx = (c >= 0x1000u && c < 0x20000000u && !(c & 3u)) ? c : 0u;
        snprintf(t, sizeof(t), "  Z1 ctx: hak %d volani +%d ctx %x (hak PRYC)\n", hr, (int)(x5ev_n - n0), (unsigned)x5q_ctx); x5at_put(t);
        x5at_p0("N"); x5at_meas("Z1", 0);
    }
    /* Z2 3288 Pause/Resume (cesta testeru) BEZ haku — kontrola zamrzu (FX136/137 bez haku zamrzle) + P0 L1 */
    if (x5at_alive()) { x5u_osd(2, "3288 PR bez haku"); r = x5at_go(3288u); x5u_hdr(2, "3288 PR bez haku (+P0 L1)", r);
                        if (x5_act() == 3288u) { x5at_p0("L1"); x5at_meas("Z2", 1); } }
    /* Z3 / Z5 bounce BEZ haku (H_HOOK), Z4 bounce S haky (= FX145) — 1 promenna = haky testeru */
    for (int k = 3; k <= 5 && x5at_alive(); k++) {
        const int hk = (k == 4); char sf[8];
        x5u_osd(k, hk ? "bounce S haky (FX145)" : "bounce BEZ haku");
        if (x5_act() != 3288u) { x5u_hdr(k, "bounce: NE 3288 - preskakuji", -9); continue; }
        if (hk) eek_ret = fx_pwr_ev ? -97 : patch_hook_function(X5EV_ADDR, X5EV_ORIG, &x5ev_hook, "lvfix: X5AT readout-done sonda");
        r = x5at_spec(X5AT_ZB, k - 2);   /* M0 pripona B1 / B2 / B3 */
        x5u_hdr(k, hk ? "bounce S haky (readout-done pres bounce + 1 s ISR + 1 s DeadLine)" : "bounce BEZ haku testeru", r);
        if (hk) { snprintf(t, sizeof(t), "  Z4 readout-done hak %d (instalovan PRED bounce)\n", eek_ret); x5at_put(t); }
        if (r > 0) {
            snprintf(sf, sizeof(sf), "Z%d", k); x5at_meas(sf, 1);
            for (int i = 0; i < 3 && x5at_alive(); i++) { snprintf(sf, sizeof(sf), "B%d%d", k - 2, i + 1); x5at_dump(sf, 1); msleep(1000); }
            if (hk) {   /* osa readout-done od bounce: alloc / S preskok */
                uint32_t nn = x5evr_n > X5EVR_N ? X5EVR_N : x5evr_n; int m = snprintf(t, sizeof(t), "  Z4 osa %d snimku alloc:", (int)nn);
                for (uint32_t i = 0; i < nn && m < (int)sizeof(t) - 3; i++) { uint32_t d = (x5evr[i] >> 8) & 0xFFu; t[m++] = (char)('0' + (d > 9u ? 9u : d)); }
                t[m++] = '\n'; t[m] = 0; x5at_put(t);
                m = snprintf(t, sizeof(t), "  Z4 osa skip:");
                for (uint32_t i = 0; i < nn && m < (int)sizeof(t) - 3; i++) { uint32_t v = x5evr[i]; t[m++] = (v & 2u) ? 'S' : (v & 1u) ? 'r' : '.'; }
                t[m++] = '\n'; t[m] = 0; x5at_put(t);
            }
        }
        if (hk) x5at_hkwin("Z4");   /* vzdy: readout-done ven, ISR/DeadLine 1 s, pak zadny hak */
    }
    /* Z6 S1 (R2 §4): ABAB v TEMZE stavu bez prechodu LV — var 4 (Canon + stred chroma A450/A454) vs 16/17/18 = A288/A28C/A290 0x1100 */
    if (x5at_alive() && x5_act() == 3288u) {
        static const uint8_t vs[7] = { 4u, 16u, 4u, 17u, 4u, 18u, 4u };
        x5u_osd(6, "S1 cerna kanalu C (ABAB)"); x5u_hdr(6, "S1 cerna kanalu C (ABAB zive, bez prechodu)", 0);
        x5nr_var = 4u; x5nr_tst = 1;
        for (int i = 0; i < 7 && x5at_alive(); i++) {
            char sf[8]; uint32_t s0 = x5nr_dyn_n, b0 = x5nr_dyn_bad;
            x5nr_var = vs[i]; msleep(1500);
            const volatile uint32_t *dd = (const volatile uint32_t *)((uint32_t)x5nr_dyn[x5nr_db] | 0x40000000u);
            snprintf(sf, sizeof(sf), "S%d%d", i + 1, (int)vs[i]);
            snprintf(t, sizeof(t), "  Z6 %s var %d: kopie +%d bad +%d | kopie A284..A294 %x %x %x %x %x | zdroj sl 97 %x | stin A288 %x A28C %x A290 %x\n", sf, (int)vs[i],
                     (int)(x5nr_dyn_n - s0), (int)(x5nr_dyn_bad - b0), (unsigned)dd[97], (unsigned)dd[98], (unsigned)dd[99], (unsigned)dd[100], (unsigned)dd[101], (unsigned)x5nr_s97,
                     (unsigned)shamem_read(0xC0F3A288u), (unsigned)shamem_read(0xC0F3A28Cu), (unsigned)shamem_read(0xC0F3A290u)); x5at_put(t);
            x5at_ystat(sf, x5at_devbuf()); x5at_dump(sf, 0);
        }
        x5nr_tst = 0;   /* zpet: L1 rezim trvale var 4 */
    }
    /* Z7 Pause/Resume + skoky L2/L3/L4 v S = 0 (R4: L2..L4 dnes mimo sloty, L4 0x550 B do sel 0x16; emulace FX147: jen 384CC/384FC/3852C) */
    if (x5at_alive() && x5_act() == 3288u) {
        x5u_osd(7, "PR + skoky L2-L4 = 0");
        x5_skip0 = 1; r = x5at_spec(X5AT_PR, 1); x5u_hdr(7, "PR + skoky S+D4/D8/DC = 0", r);
        if (r > 0) x5at_meas("Z7", 1);
        x5_skip0 = 0;   /* plati do pristi konfigurace SSLT (Z8 nativ) */
    }
    /* Z8 nativ */
    if (x5at_alive()) { x5u_osd(8, "nativ"); r = x5at_go(0u); x5u_hdr(8, "nativ", r); x5at_meas("Z8", 0); }
}
/* ═══ X5L1v (FX148, 14.10.2026; memory research_2026_10_14_3k3_nahled SYNTEZA „Barvy po FX147“ + R5_V_CHROMA + R6_C_KANALY) — SERIE BARVY, 1 promenna na krok ═══
 * FX147 [M]: obraz sedy, cyan/magenta lemy = V svisle 2× (R3/R5); tabulky jobu N == L1 (P0). Vse po Pause/Resume (zamrzla sada A ⇒ L1 a DEV tehoz snimku, zarovnatelne).
 *   Z1 nativ (+ctx) · Z2 3288 zaklad · Z3 PR + V0 · Z4 PR zaklad · Z5 PR + V0 · Z6 PR + V1 · Z7 PR zaklad + P-SYN mrizka · Z8 PR + P6 [5]=0 · Z9 PR + P6 [7]=0x4000 · Z10 nativ.
 * Kazdy krok: readback pak (slot +0x178/+0x17C co develop dostal, stiny ADB4/ADB8, 38184/38188), mereni (x5at_meas), dump L1 + DEV (X5V_<krok>_L1.BIN / _DEV.YUV).
 * Vyhodnoceni offline /ml_5d/analysis_fx148/analyza.py (V na miste vs r/2, P-SYN matice, P6 na L1). */
static void x5v_rb(const char *tag)
{
    static char t[300];
    snprintf(t, sizeof(t), "  %s paky: V %d (apl %d, zmen %d) slot +178 %x +17C %x (o17c %x mam %d) | stin ADB4 %x ADB8 %x | P6 %d (zmen %d bad %d volani %d) stin 38180 %x 38184 %x 38188 %x\n",
             tag, (int)x5_vnx, (int)x5_vnx_ap, (int)x5_vnx_n, (unsigned)x5_vnx_rb[0], (unsigned)x5_vnx_rb[1], (unsigned)x5_vnx_o17c, (int)x5_vnx_have,
             (unsigned)shamem_read(0xC0F3ADB4u), (unsigned)shamem_read(0xC0F3ADB8u), (int)x5_p6v, (int)x5_p6_n, (int)x5_p6_bad, (int)x5_p6_seen,
             (unsigned)shamem_read(0xC0F38180u), (unsigned)shamem_read(0xC0F38184u), (unsigned)shamem_read(0xC0F38188u)); x5at_put(t);
}
/* dump DEV (1600×376, buffer do ktereho se prave nepise) + L1 sady, kterou cte develop (posledni zprava cmd3: x5py_adr[2] = proud A, B na +0xB80), 392 × 5888 B */
static void x5at_dumpv(const char *tag)
{
    static char t[200]; char fn[48];
    if (!fio_ok() || RECORDING || fx_pwr_ev) return;
    uint32_t dv = x5at_devbuf(), a1 = x5py_n ? (x5py_adr[2] & 0x1FFFFFFFu) : 0u;
    snprintf(fn, sizeof(fn), "ML/LOGS/X5V_%s_DEV.YUV", tag);
    FILE *g = fio_create(fn); if (g) { FIO_WriteFile(g, (void *)dv, 3200u * 376u); FIO_CloseFile(g); }
    if (a1 >= 0x00100000u && a1 + 392u * 5888u < 0x20000000u) {
        snprintf(fn, sizeof(fn), "ML/LOGS/X5V_%s_L1.BIN", tag);
        g = fio_create(fn); if (g) { FIO_WriteFile(g, (void *)(a1 | 0x40000000u), 392u * 5888u); FIO_CloseFile(g); }
    }
    snprintf(t, sizeof(t), "  dump %s: DEV %x L1 %x sada %d (zprav cmd3 %d) | ch13 %x ch14 %x\n", tag, (unsigned)dv, (unsigned)a1, (int)x5pr_set(a1), (int)x5py_n,
             (unsigned)MEM(0xC0F26308u), (unsigned)MEM(0xC0F26408u)); x5at_put(t);
}
/* P-SYN (R6 §4): synteticka mrizka do ZAMRZLE sady L1, kterou develop po PR cte kazdy snimek (SSLT pise druhou sadu) ⇒ prenosova matice YC developu nezavisle na scene.
 * Format L1 [M FX130–147, l1dump_decode 'lsb']: radek 5888 B, proud A (Y) +0, proud B (C, 4:2:2 po sloupcich: sude C0, liche C1) +0xB80, kazdy 1664 hodnot × 14 b LSB-first.
 * Mrizka: 5 blokovych radku × 78 r. (Y = 512/700/1000/2000/4000), 25 sloupcu × 60 px od x = 96 do 1596 (C0 = n + d[c/5], C1 = n + d[c%5], n = 4352 + (Y − 512)/2 = neutral
 * pyramidy, d = −1000/−500/0/+500/+1000); okraj Y 512, C 4352 — levy/pravy okraj jsou ve vystupu developu (L1 x ~31..1631) videt jako hrany ⇒ vodorovne zarovnani offline. Zapis JEN do [L1, L1 + 392 × 5888) a jen kdyz: adresa L1 stabilni, develop bezi (zpravy cmd3 pribyvaji) a ukazatele SSLT
 * ch13/ch14 nejsou v L0 ani L1 te sady (30 vzorku / 300 ms). Navrat: pristi PR (Z8) sadu prepise. */
static uint8_t __attribute__((aligned(32))) x5syn_ra[2912], x5syn_rb[2912];
static const uint16_t x5syn_y[5] = { 512u, 700u, 1000u, 2000u, 4000u };
static const int16_t x5syn_d[5] = { -1000, -500, 0, 500, 1000 };
static volatile uint32_t x5syn_n = 0;
#define X5SYN_X0 96u   /* prvni sloupec mrizky (sudy — par C0/C1) */
#define X5SYN_BW 60u   /* sirka bloku (suda) */
static void x5syn_pack(uint8_t *dst, uint32_t i, uint32_t v)   /* 14 b LSB-first bitovy proud (overeno offline proti l1dump_decode, analysis_fx148/pack_test) */
{
    uint32_t p = 14u * i, b = p >> 3, w = (v & 0x3FFFu) << (p & 7u);
    dst[b] |= (uint8_t)w; dst[b + 1u] |= (uint8_t)(w >> 8);
    if (b + 2u < 2912u) dst[b + 2u] |= (uint8_t)(w >> 16);
}
static void x5syn_row(uint32_t r)   /* jeden radek mrizky do x5syn_ra (Y) / x5syn_rb (C) */
{
    uint32_t br = r / 78u; if (br > 4u) br = 4u;
    memset(x5syn_ra, 0, sizeof(x5syn_ra)); memset(x5syn_rb, 0, sizeof(x5syn_rb));
    for (uint32_t x = 0; x < 1664u; x++) {
        uint32_t y = 512u, c = 4352u;
        if (x >= X5SYN_X0 && x < X5SYN_X0 + 25u * X5SYN_BW) {
            uint32_t bc = (x - X5SYN_X0) / X5SYN_BW; y = x5syn_y[br];
            int n = 4352 + ((int)y - 512) / 2, d = (x & 1u) ? x5syn_d[bc % 5u] : x5syn_d[bc / 5u], cv = n + d;
            c = (uint32_t)(cv < 0 ? 0 : cv > 16383 ? 16383 : cv);
        }
        x5syn_pack(x5syn_ra, x, y); x5syn_pack(x5syn_rb, x, c);
    }
}
static int x5at_psyn(char *t, int sz)
{
    if (!x5py_n) { snprintf(t, sz, "  P-SYN: zadna zprava cmd3 - NEZAPSANO\n"); return 0; }
    const uint32_t L1N = 392u * 5888u, L0N = 784u * 5888u;
    uint32_t a1 = x5py_adr[2] & 0x1FFFFFFFu, b1 = x5py_adr[3] & 0x1FFFFFFFu, a0 = x5py_adr[0] & 0x1FFFFFFFu, n0 = x5py_n, hit = 0, chg = 0;
    if (a1 < 0x00100000u || a1 + L1N >= 0x20000000u || b1 != a1 + 0xB80u) { snprintf(t, sz, "  P-SYN: adresy L1 %x B %x mimo - NEZAPSANO\n", (unsigned)a1, (unsigned)b1); return 0; }
    for (int i = 0; i < 30 && !fx_pwr_ev; i++) {
        uint32_t p13 = MEM(0xC0F26308u) & 0x1FFFFFFFu, p14 = MEM(0xC0F26408u) & 0x1FFFFFFFu;
        if ((p13 >= a1 && p13 < a1 + L1N) || (p14 >= a1 && p14 < a1 + L1N) || (p13 >= a0 && p13 < a0 + L0N) || (p14 >= a0 && p14 < a0 + L0N)) hit++;
        if ((x5py_adr[2] & 0x1FFFFFFFu) != a1) chg++;
        msleep(10);
    }
    uint32_t dn = x5py_n - n0;
    if (hit || chg || dn < 3u || fx_pwr_ev || !x5at_alive()) {
        snprintf(t, sz, "  P-SYN: NEZAPSANO - SSLT v sade developu %d / zmena adresy L1 %d / zprav cmd3 +%d (L1 %x sada %d, L0 %x)\n", (int)hit, (int)chg, (int)dn, (unsigned)a1, (int)x5pr_set(a1), (unsigned)a0);
        return 0;
    }
    volatile uint8_t *A = (volatile uint8_t *)(a1 | 0x40000000u);
    for (uint32_t r = 0; r < 392u && !fx_pwr_ev; r++) {
        x5syn_row(r);
        volatile uint32_t *da = (volatile uint32_t *)(A + r * 5888u), *db = (volatile uint32_t *)(A + r * 5888u + 0xB80u);
        const uint32_t *sa = (const uint32_t *)x5syn_ra, *sb = (const uint32_t *)x5syn_rb;
        for (uint32_t k = 0; k < 2912u / 4u; k++) { da[k] = sa[k]; db[k] = sb[k]; }
    }
    x5syn_n++;
    snprintf(t, sz, "  P-SYN: ZAPSANO L1 %x sada %d (L0 %x) | kontrola: SSLT v sade 0 / 30, adresa stabilni, zprav cmd3 +%d | mrizka Y 512/700/1000/2000/4000 x C0,C1 = n + (-1000..+1000)\n",
             (unsigned)a1, (int)x5pr_set(a1), (unsigned)a0, (int)dn);
    return 1;
}
static void x5v_osd(int k, const char *nm) { static char t[96]; snprintf(t, sizeof(t), "X5 serie %d/10: %s", k, nm); x5at_osd(t, COLOR_YELLOW); }
static void x5at_ser_v(void)
{
    static char t[320]; int r;
    x5_vnx = 0; x5_p6v = 0;
    /* Z1 nativ: ctx (hak readout-done 1 s, pak pryc) — pro pasivni citac ctx+3C */
    x5v_osd(1, "nativ"); r = x5at_go(0u); x5u_hdr(1, "nativ (+ctx)", r);
    if (x5at_alive()) {
        uint32_t n0 = x5ev_n; int hr = patch_hook_function(X5EV_ADDR, X5EV_ORIG, &x5ev_hook, "lvfix: X5AT readout-done (ctx 1 s)");
        msleep(1000);
        if (!hr && !fx_pwr_ev) unpatch_memory(X5EV_ADDR);
        uint32_t c = x5ev_ctx; x5q_ctx = (c >= 0x1000u && c < 0x20000000u && !(c & 3u)) ? c : 0u;
        snprintf(t, sizeof(t), "  Z1 ctx: hak %d volani +%d ctx %x (hak PRYC)\n", hr, (int)(x5ev_n - n0), (unsigned)x5q_ctx); x5at_put(t);
        x5v_rb("Z1"); x5at_meas("Z1", 0);
    }
    /* Z2..Z6: V paka (jen pri initu): zaklad / V0 / zaklad / V0 / V1 — Z2 = prepnuti na 3288 (init), dalsi Pause/Resume */
    static const uint8_t vk[5] = { 0u, 1u, 0u, 1u, 2u };
    static const char * const vn[3] = { "zaklad (dalsi uroven L2 196x824)", "V0 bez dalsi urovne (+178 = +17C = 0)", "V1 kontrola (+178 = 392x1608)" };
    for (int i = 0; i < 5 && x5at_alive(); i++) {
        int k = 2 + i; char sf[8];
        x5_vnx = vk[i];
        x5v_osd(k, vk[i] == 0u ? "3288 zaklad" : vk[i] == 1u ? "3288 V0" : "3288 V1");
        if (i == 0) r = x5at_go(3288u);
        else if (x5_act() == 3288u) r = x5at_spec(X5AT_PR, i);
        else { x5u_hdr(k, "NE 3288 - preskakuji", -9); continue; }
        x5u_hdr(k, vn[vk[i]], r);
        if (x5_act() != 3288u) continue;
        snprintf(sf, sizeof(sf), "Z%d", k); x5v_rb(sf); x5at_meas(sf, 1); x5at_dumpv(sf);
    }
    x5_vnx = 0;
    /* Z7 P-SYN: PR se zakladem (cista zamrzla sada), pak mrizka do sady, kterou develop cte */
    if (x5at_alive() && x5_act() == 3288u) {
        x5v_osd(7, "P-SYN mrizka (barevne bloky)");
        r = x5at_spec(X5AT_PR, 6); x5u_hdr(7, "PR zaklad + P-SYN synteticka mrizka do zamrzle sady L1", r);
        if (r > 0) {
            x5v_rb("Z7"); x5at_dumpv("Z7");
            if (x5at_psyn(t, sizeof(t))) { x5at_put(t); msleep(600); x5at_ystat("SYN", x5at_devbuf()); x5at_dumpv("SYN"); msleep(1000); x5at_dumpv("SYN2"); }
            else x5at_put(t);
        }
    }
    /* Z8 / Z9: YC struktura P6 (1 pole na krok), Pause/Resume */
    for (int i = 0; i < 2 && x5at_alive() && x5_act() == 3288u; i++) {
        int k = 8 + i; char sf[8];
        x5_p6v = (uint32_t)(i + 1);
        x5v_osd(k, i ? "P6 [7]=0x4000 (zisk C)" : "P6 [5]=0 (bit16)");
        r = x5at_spec(X5AT_PR, 7 - i);   /* M0 pripony P7 / P6 */
        x5u_hdr(k, i ? "PR + P6 [7] = 0x4000 (C0F38188 lo)" : "PR + P6 [5] = 0 (C0F38184 bit 16)", r);
        if (r > 0) { snprintf(sf, sizeof(sf), "Z%d", k); x5v_rb(sf); x5at_meas(sf, 1); x5at_dumpv(sf); }
    }
    x5_p6v = 0;
    /* Z10 nativ */
    if (x5at_alive()) { x5v_osd(10, "nativ"); r = x5at_go(0u); x5u_hdr(10, "nativ", r); x5v_rb("Z10"); x5at_meas("Z10", 0); }
}
/* ═══ X5R (FX149, 14.10.2026; memory research_2026_10_14_3k3_nahled/R9_FOTO_CESTA.md + R10_A1_PRIPRAVA.md) — RECON pro cestu a1 (develop Bayer z RAW v RAM) ═══
 * Stavba testeru a1 (HW cesta prehravace se zdrojem z RAM v x5) ZASTAVENA: M0 [M] ukazuje IN-A x5 = 792 r. (38080 0x03150002, 38094 0x03180000 = vyska okna
 * HEAD 383D4/DC), tj. okno se orezava UZ v HEAD (pred SMO FIFO) ⇒ port 2 musi dodat orezany proud (sirka okna W+44, u 2048 = 2092 px = 3661 B ⇒ lichy xb pro EDMAC)
 * nebo jit pres IN-B s vlastnim orezem (38870/3887C — vzorce EEKO 09e08 pro x5 neovereny). ⇒ nejdriv PASIVNI RECON (nic se nemeni, zadna HW cesta):
 * v kazdem rezimu (nativ / 2048 / 2560 / 3288): stiny blokov C0F08 / C0F37 / C0F38 (4 kB kazdy, binarne), SSLT stav 0x2D324, LV struktury a STOP listy x1/x5,
 * ch4 deskriptor + raw_info, citac STOP listu 2 s (ktery seznam ukoncuje snimek v x5), dumpy RAW (cely buffer) + LCD (+ DEV/L1 v 3288) ⇒ offline mapovani
 * okno HEAD ↔ RAW (x, y, Bayer faze) = podklad koherentni geometrie a1. Navrh HW cesty: /ml_5d/analysis_fx149/a1_hwpath_draft_NEPOUZITO.patch. */
static void x5r_sham(const char *tag)   /* 3 bloky stinu × 4 kB ⇒ X5R_<tag>_SHAM.BIN (C0F08000, C0F37000, C0F38000; shamem_read = jen RAM stin) */
{
    char fn[48]; static uint32_t w[1024];
    if (!fio_ok() || RECORDING || fx_pwr_ev) return;
    snprintf(fn, sizeof(fn), "ML/LOGS/X5R_%s_SHAM.BIN", tag);
    FILE *g = fio_create(fn); if (!g) return;
    static const uint32_t bb[3] = { 0xC0F08000u, 0xC0F37000u, 0xC0F38000u };
    for (int k = 0; k < 3; k++) { for (uint32_t i = 0; i < 1024u; i++) w[i] = (uint32_t)shamem_read(bb[k] + 4u * i); FIO_WriteFile(g, w, sizeof(w)); }
    FIO_CloseFile(g);
}
static uint32_t x5r_ptr(uint32_t s)   /* *(*(s+8)+0x14) s kontrolou ukazatele (RAM nebo ROM) */
{
    uint32_t q = MEM(s + 8u);
    return (q >= 0x1000u && (q < 0x20000000u || q >= 0xFF000000u) && !(q & 3u)) ? MEM(q + 0x14u) : 0u;
}
static void x5r_lcdmp(const char *tag)   /* zobrazovany LCD buffer (*(*(0x24758)+4), B1306) ⇒ X5R_<tag>_LCD.422 */
{
    char fn[48]; static char t[160];
    if (!fio_ok() || RECORDING || fx_pwr_ev) return;
    struct vram_info *v = get_yuv422_vram(); uint32_t w = v ? (uint32_t)v->width : 0u, pi = v ? (uint32_t)v->pitch : 0u, h = v ? (uint32_t)v->height : 0u;
    uint32_t p = MEM(0x24758u), a = (p >= 0x1000u && p < 0x20000000u && !(p & 3u)) ? (MEM(p + 4u) & 0x1FFFFFFFu) : 0u;
    if (a >= 0x00100000u && w && pi >= 2u * w && h && h <= 1200u) {
        snprintf(fn, sizeof(fn), "ML/LOGS/X5R_%s_LCD.422", tag); FILE *g = fio_create(fn); if (g) { FIO_WriteFile(g, (void *)(a | 0x40000000u), pi * h); FIO_CloseFile(g); } }
    snprintf(t, sizeof(t), "  %s LCD %x %dx%d pitch %d\n", tag, (unsigned)a, (int)w, (int)h, (int)pi); x5at_put(t);
}
static void x5r_rawdmp(const char *tag, uint32_t rb, uint32_t st, uint32_t rows)   /* cely RAW buffer (rows × rozteč) ⇒ X5R_<tag>_RAW.BIN */
{
    char fn[48]; static char t[160];
    if (!fio_ok() || RECORDING || fx_pwr_ev) return;
    uint32_t a = rb & 0x1FFFFFFFu, n = rows * st;
    if (a < 0x00100000u || !st || st > 16384u || !rows || rows > 4000u || a + n >= 0x1F000000u) { snprintf(t, sizeof(t), "  %s RAW dump vynechan (buf %x roztec %d radku %d)\n", tag, (unsigned)rb, (int)st, (int)rows); x5at_put(t); return; }
    snprintf(fn, sizeof(fn), "ML/LOGS/X5R_%s_RAW.BIN", tag); FILE *g = fio_create(fn);
    if (g) { FIO_WriteFile(g, (void *)(a | 0x40000000u), n); FIO_CloseFile(g); }
    snprintf(t, sizeof(t), "  %s RAW dump %x %d B (%d r. x %d)\n", tag, (unsigned)rb, (int)n, (int)rows, (int)st); x5at_put(t);
}
static void x5r_regs(const char *tag, struct edmac_info *pi4)   /* FX150R: vytazeno z x5r_step (FX149) beze zmeny — stiny, IN-B, SSLT, ch4/raw_info, STOP listy 2 s */
{
    static char t[420];
    uint32_t q1 = MEM(0x32570u + 8u), q5 = MEM(0x32958u + 8u), l1 = x5r_ptr(0x32570u), l5 = x5r_ptr(0x32958u);
    snprintf(t, sizeof(t), "  %s stin: 383D4 %x 383DC %x 38024 %x 38080 %x 38088 %x 38090 %x 38094 %x 3801C %x 38018 %x 38120 %x 3881C %x | 37A70 %x 37AD0 %x 37B8C %x 08184 %x | 6804 %x dispsize %d x5_act %d\n", tag,
             (unsigned)shamem_read(0xC0F383D4u), (unsigned)shamem_read(0xC0F383DCu), (unsigned)shamem_read(0xC0F38024u), (unsigned)shamem_read(0xC0F38080u), (unsigned)shamem_read(0xC0F38088u),
             (unsigned)shamem_read(0xC0F38090u), (unsigned)shamem_read(0xC0F38094u), (unsigned)shamem_read(0xC0F3801Cu), (unsigned)shamem_read(0xC0F38018u), (unsigned)shamem_read(0xC0F38120u),
             (unsigned)shamem_read(0xC0F3881Cu), (unsigned)shamem_read(0xC0F37A70u), (unsigned)shamem_read(0xC0F37AD0u), (unsigned)shamem_read(0xC0F37B8Cu), (unsigned)shamem_read(0xC0F08184u),
             (unsigned)shamem_read(0xC0F06804u), (int)lv_dispsize, (int)x5_act()); x5at_put(t);
    snprintf(t, sizeof(t), "  %s IN-B: 38870 %x 3887C %x 38878 %x 38884 %x 388A0 %x 388A4 %x 38880 %x 38888 %x 38890 %x 38894 %x | prepro/port2: 08060 %x 08064 %x 08214 %x 08274 %x 08BA8 %x 08DB0 %x 37010 %x 37274 %x 37074 %x 05024 %x\n", tag,
             (unsigned)shamem_read(0xC0F38870u), (unsigned)shamem_read(0xC0F3887Cu), (unsigned)shamem_read(0xC0F38878u), (unsigned)shamem_read(0xC0F38884u), (unsigned)shamem_read(0xC0F388A0u),
             (unsigned)shamem_read(0xC0F388A4u), (unsigned)shamem_read(0xC0F38880u), (unsigned)shamem_read(0xC0F38888u), (unsigned)shamem_read(0xC0F38890u), (unsigned)shamem_read(0xC0F38894u),
             (unsigned)shamem_read(0xC0F08060u), (unsigned)shamem_read(0xC0F08064u), (unsigned)shamem_read(0xC0F08214u), (unsigned)shamem_read(0xC0F08274u), (unsigned)shamem_read(0xC0F08BA8u),
             (unsigned)shamem_read(0xC0F08DB0u), (unsigned)shamem_read(0xC0F37010u), (unsigned)shamem_read(0xC0F37274u), (unsigned)shamem_read(0xC0F37074u), (unsigned)shamem_read(0xC0F05024u)); x5at_put(t);
    {   int m = snprintf(t, sizeof(t), "  %s SSLT 2D324:", tag); for (uint32_t a = 0x2D324u; a <= 0x2D360u; a += 4u) m += snprintf(t + m, sizeof(t) - m, " %x", (unsigned)MEM(a));
        m += snprintf(t + m, sizeof(t) - m, " | LV x1 32570+8 %x STOP %x (cek. ff95c360) | x5 32958+8 %x STOP %x\n", (unsigned)q1, (unsigned)l1, (unsigned)q5, (unsigned)l5); x5at_put(t); }
    struct edmac_info i4 = edmac_get_info(4u);
    uint32_t rb = MEM(0x25F1Cu + 0x34u), n4 = 0; for (int i = 0; i < 20; i++) { if (MEM(0xC0F04400u) & 1u) n4++; msleep(10); }
    snprintf(t, sizeof(t), "  %s ch4: xa %d xb %d xn %d ya %d yb %d yn %d off1a %d off1b %d off2a %d off2b %d off3 %d | bezi %d/20 adr %x | RAW buf (25F1C+34) %x | raw_info buf %x %dx%d pitch %d bpp %d akt %d,%d..%d,%d cerna %d\n", tag,
             (int)i4.xa, (int)i4.xb, (int)i4.xn, (int)i4.ya, (int)i4.yb, (int)i4.yn, (int)i4.off1a, (int)i4.off1b, (int)i4.off2a, (int)i4.off2b, (int)i4.off3, (int)n4, (unsigned)MEM(0xC0F04408u),
             (unsigned)rb, (unsigned)(uint32_t)raw_info.buffer, (int)raw_info.width, (int)raw_info.height, (int)raw_info.pitch, (int)raw_info.bits_per_pixel,
             (int)raw_info.active_area.x1, (int)raw_info.active_area.y1, (int)raw_info.active_area.x2, (int)raw_info.active_area.y2, (int)raw_info.black_level); x5at_put(t);
    /* citac STOP listu 2 s (pasivni) */
    x5r_l5 = l5; x5r_n1 = 0; x5r_n5 = 0; x5r_nall = 0; x5r_on = 1; msleep(2000); x5r_on = 0;
    snprintf(t, sizeof(t), "  %s STOP listy za 2 s: x1 (ff95c360) %d | x5 kandidat (%x) %d | vsech seznamu %d\n", tag, (int)x5r_n1, (unsigned)l5, (int)x5r_n5, (int)x5r_nall); x5at_put(t);
    if (pi4) *pi4 = i4;
}
static void x5r_step(int k, const char *tag, uint32_t w, int raw)
{
    int r;
    { static char o[96]; snprintf(o, sizeof(o), "X5 serie %d/5: recon %s", k, w ? (w == 2048u ? "2048" : w == 2560u ? "2560" : "3288") : "nativ"); x5at_osd(o, COLOR_YELLOW); }
    r = x5at_go(w); x5u_hdr(k, w ? "recon (pasivni)" : "nativ recon (pasivni)", r);
    if (!x5at_alive()) return;
    msleep(1000);
    struct edmac_info i4; x5r_regs(tag, &i4);
    uint32_t rb = MEM(0x25F1Cu + 0x34u);
    x5r_sham(tag); x5r_lcdmp(tag);
    if (raw) {
        uint32_t st = (int)raw_info.pitch > 0 ? (uint32_t)raw_info.pitch : 0u, rows = (int)raw_info.height > 0 ? (uint32_t)raw_info.height : 0u;
        if (!st) st = i4.xb;
        if (!rows) rows = i4.yb + 1u;
        x5r_rawdmp(tag, rb ? rb : (uint32_t)raw_info.buffer, st, rows);
        if (x5_act() == 3288u) x5at_dumpv(tag);
    }
}
static void x5at_ser_r(void)
{
    raw_lv_request();   /* RAW v LV (ch4) — aby buffer obsahoval zivy snimek; po serii raw_lv_release */
    msleep(500);
    x5r_step(1, "R1", 0u, 0);
    x5r_step(2, "R2", 2048u, 1);
    x5r_step(3, "R3", 2560u, 0);
    x5r_step(4, "R4", 3288u, 1);
    x5r_step(5, "R5", 0u, 0);
    raw_lv_release();
}

/* ═══ X5Q (FX150R, 14.10.2026; memory research_2026_10_14_3k3_nahled/R12_A1_GEOMETRIE.md §3) — RECON SVISLE GEOMETRIE RAW ↔ OKNO HEAD (L0) ZE STEJNEHO SNIMKU ═══
 * R12 [M FX149]: okno (L0 3288) ↔ RAW vodorovne ~1:1 (sx 0,98, L0 par 0 = RAW px 140), svisle NE (2D corr 0,17 pri sy 1 vs 0,91 pri 0,6–0,83), ALE L0 (zamrzly po PR)
 * a RAW (zivy) byly RUZNE snimky s jinou expozici. ⇒ v ZIVEM rezimu (2048; 3288 po bounce): ply_hook (zprava developu snimku n — RAW i L0 snimku n hotove) zaznamena
 * adresy urovni Canonu + citac + cas a probudi ulohu testeru; ta HNED zkopiruje PAS RAW (r. X5G_RR0..) a PAS L0 sady snimku n (r. X5G_LR0..) do fio_malloc bufferu
 * (casy, citac zprav a ukazatele ch4/ch13/ch14 pred/po = dukaz „tentyz snimek“), pak SENDVIC: RAW r. 0..X5G_RAWROWS-1, cela sada L0, LCD, pas RAW znovu (stabilita sceny).
 * + svisle registry cteni (stiny), zivy S 0x567C8 (0x11C B), EDMAC ch4/0x13/0x14, expozice (lens_info). Zadna HW cesta, zadna paka, NIC se nezapisuje do registru.
 * ADTG/CMOS crop_rec drzi jen v lokalnich promennych haku (citlive na casovani REC) ⇒ v README jen [K] ze zdroje. */
#define X5G_RR0 560u      /* pas RAW r. 560..959: pokryje L0 r. 200..263 pro H1 (sy 1) i H2 (sy ~0,67, L0 r. 0 ≈ RAW r. 650) */
#define X5G_RRN 400u
#define X5G_LR0 200u      /* pas L0 (okno) r. 200..263 */
#define X5G_LRN 64u
#define X5G_RAWROWS 1400u /* sendvic: RAW r. 0..1399 (platny obraz FX149 do ~1321) */
#define X5G_L0ROWS 784u
static void x5g_vregs(const char *tag)
{
    static char t[520];
    snprintf(t, sizeof(t), "  %s svisle: 06800 %x 06804 %x 06008 %x 06014 %x 0713C %x 07150 %x 07064 %x 2E02C %x 2E03C %x 08180 %x 08184 %x 08548 %x 08B64 %x 08B6C %x 37014 %x 37A70 %x | raw_info %dx%d pitch %d akt %d,%d..%d,%d buf %x\n", tag,
             (unsigned)shamem_read(0xC0F06800u), (unsigned)shamem_read(0xC0F06804u), (unsigned)shamem_read(0xC0F06008u), (unsigned)shamem_read(0xC0F06014u),
             (unsigned)shamem_read(0xC0F0713Cu), (unsigned)shamem_read(0xC0F07150u), (unsigned)shamem_read(0xC0F07064u), (unsigned)shamem_read(0xC0F2E02Cu),
             (unsigned)shamem_read(0xC0F2E03Cu), (unsigned)shamem_read(0xC0F08180u), (unsigned)shamem_read(0xC0F08184u), (unsigned)shamem_read(0xC0F08548u),
             (unsigned)shamem_read(0xC0F08B64u), (unsigned)shamem_read(0xC0F08B6Cu), (unsigned)shamem_read(0xC0F37014u), (unsigned)shamem_read(0xC0F37A70u),
             (int)raw_info.width, (int)raw_info.height, (int)raw_info.pitch, (int)raw_info.active_area.x1, (int)raw_info.active_area.y1,
             (int)raw_info.active_area.x2, (int)raw_info.active_area.y2, (unsigned)(uint32_t)raw_info.buffer); x5at_put(t);
    {   int m = snprintf(t, sizeof(t), "  %s S 0x567C8 (0x11C B):", tag);
        for (uint32_t o = 0; o < 0x11Cu; o += 4u) {
            m += snprintf(t + m, sizeof(t) - m, " %x", (unsigned)MEM(0x567C8u + o));
            if (m > (int)sizeof(t) - 16) { if (m < (int)sizeof(t) - 1) { t[m++] = '\n'; t[m] = 0; } x5at_put(t); m = snprintf(t, sizeof(t), "   "); }
        }
        if (m < (int)sizeof(t) - 1) { t[m++] = '\n'; t[m] = 0; } x5at_put(t); }
    {   static const uint32_t ch[3] = { 4u, 0x13u, 0x14u }, eb[2] = { 0xC0F04000u, 0xC0F26000u };
        for (int k = 0; k < 3; k++) {
            struct edmac_info e = edmac_get_info(ch[k]); uint32_t b = eb[ch[k] >> 4] + ((ch[k] & 0xFu) << 8);
            snprintf(t, sizeof(t), "  %s EDMAC %x: xa %d xb %d xn %d ya %d yb %d yn %d off1a %d off1b %d off2a %d off2b %d off3 %d | stav %x adr %x\n", tag, (unsigned)ch[k],
                     (int)e.xa, (int)e.xb, (int)e.xn, (int)e.ya, (int)e.yb, (int)e.yn, (int)e.off1a, (int)e.off1b, (int)e.off2a, (int)e.off2b, (int)e.off3,
                     (unsigned)MEM(b), (unsigned)MEM(b + 8u)); x5at_put(t);
        } }
    snprintf(t, sizeof(t), "  %s expozice: raw_shutter %d raw_iso %d raw_aperture %d | shutter %d iso %d iso_auto %d aperture %d (cil: M expozice, pevne ISO, staticka scena)\n", tag,
             (int)lens_info.raw_shutter, (int)lens_info.raw_iso, (int)lens_info.raw_aperture, (int)lens_info.shutter, (int)lens_info.iso, (int)lens_info.iso_auto, (int)lens_info.aperture); x5at_put(t);
}
static uint32_t x5g_l0pitch(int *nahr)   /* rozteč L0 z deskriptoru zapisu ch 0x13 (xb + off1b); mimo 1024..8192 ⇒ 5888 (3288) */
{
    struct edmac_info e = edmac_get_info(0x13u); uint32_t lp = (uint32_t)e.xb + (uint32_t)e.off1b;
    *nahr = 0; if (lp < 1024u || lp > 8192u) { lp = 5888u; *nahr = 1; }
    return lp;
}
static void x5g_wr(const char *nm, const void *src, uint32_t n)   /* zapis bloku na kartu jen pres fio_ok cestu lvfix */
{
    char fn[48];
    if (!fio_ok() || RECORDING || fx_pwr_ev || !src || !n) return;
    snprintf(fn, sizeof(fn), "ML/LOGS/%s", nm);
    FILE *g = fio_create(fn); if (g) { FIO_WriteFile(g, (void *)src, n); FIO_CloseFile(g); }
}
static void x5g_grab(const char *tag)
{
    static char t[480]; char nm[40];
    if (!fio_ok() || RECORDING || fx_pwr_ev) return;
    uint32_t rb = (uint32_t)raw_info.buffer & 0x1FFFFFFFu, rp = (int)raw_info.pitch > 0 ? (uint32_t)raw_info.pitch : 0u;
    int lpn; uint32_t lp = x5g_l0pitch(&lpn);
    if (!x5g_sem) x5g_sem = create_named_semaphore("lvfix_x5q", 0);
    uint8_t *bR = 0, *bL = 0;
    if (rb >= 0x00100000u && rp && rp <= 16384u && rb + (X5G_RR0 + X5G_RRN) * rp < 0x1F000000u) bR = fio_malloc(X5G_RRN * rp);
    bL = fio_malloc(X5G_LRN * lp);
    if (!x5g_sem || !bR || !bL) {
        snprintf(t, sizeof(t), "  %s Q grab VYNECHAN: sem %x bR %x bL %x | raw %x pitch %d | L0 pitch %d\n", tag, (unsigned)(uint32_t)x5g_sem, (unsigned)(uint32_t)bR, (unsigned)(uint32_t)bL, (unsigned)rb, (int)rp, (int)lp); x5at_put(t);
        if (bR) fio_free(bR); if (bL) fio_free(bL); return;
    }
    while (take_semaphore(x5g_sem, 10) == 0) ;   /* vyprazdnit */
    uint32_t fc0 = x5g_fc, ta = (uint32_t)get_us_clock();
    x5g_arm = 2u;
    int ok = take_semaphore(x5g_sem, 1000) == 0;
    uint32_t t0 = (uint32_t)get_us_clock(), fcw = x5g_fc, tw = x5g_t, a0 = x5g_mm[0] & 0x1FFFFFFFu, a1 = x5g_mm[1] & 0x1FFFFFFFu, l1a = x5g_mm[2] & 0x1FFFFFFFu;
    uint32_t c4a = MEM(0xC0F04408u), c13a = MEM(0xC0F26308u), c14a = MEM(0xC0F26408u);
    int okL = ok && a0 >= 0x00100000u && a0 + (X5G_LR0 + X5G_LRN) * lp < 0x1F000000u;
    if (ok) memcpy(bR, (void *)((rb + X5G_RR0 * rp) | 0x40000000u), X5G_RRN * rp);   /* nejdriv RAW (Canon ho prepisuje od dalsiho VD odshora) */
    uint32_t t1 = (uint32_t)get_us_clock(), c4b = MEM(0xC0F04408u), fc1 = x5g_fc;
    if (okL) memcpy(bL, (void *)((a0 + X5G_LR0 * lp) | 0x40000000u), X5G_LRN * lp);   /* sada snimku n se prepise az za 2 snimky */
    uint32_t t2 = (uint32_t)get_us_clock(), c13b = MEM(0xC0F26308u), c14b = MEM(0xC0F26408u), fc2 = x5g_fc;
    x5g_arm = 1u;
    snprintf(t, sizeof(t), "  %s Q grab: sem %d cekani %d us | zprava developu fc %d -> %d, od zpravy do kopie %d us\n", tag, ok, (int)(t0 - ta), (int)fc0, (int)fcw, (int)(t0 - tw)); x5at_put(t);
    snprintf(t, sizeof(t), "  %s Q RAW pas r. %d..%d pitch %d buf %x: kopie %d us | ch4 %x -> %x | fc %d\n", tag, (int)X5G_RR0, (int)(X5G_RR0 + X5G_RRN - 1u), (int)rp, (unsigned)rb, (int)(t1 - t0),
             (unsigned)c4a, (unsigned)c4b, (int)fc1); x5at_put(t);
    snprintf(t, sizeof(t), "  %s Q L0 sada %x (B %x, L1 %x) pas r. %d..%d pitch %d (nahradni %d): kopie %d us | ch13 %x -> %x ch14 %x -> %x | fc %d | %s\n", tag, (unsigned)a0, (unsigned)a1, (unsigned)l1a,
             (int)X5G_LR0, (int)(X5G_LR0 + X5G_LRN - 1u), (int)lp, lpn, (int)(t2 - t1), (unsigned)c13a, (unsigned)c13b, (unsigned)c14a, (unsigned)c14b, (int)fc2,
             (fc2 == fcw) ? "BEZ DALSI ZPRAVY BEHEM KOPIE" : "BEHEM KOPIE PRISLA DALSI ZPRAVA"); x5at_put(t);
    if (ok) { snprintf(nm, sizeof(nm), "X5Q_%s_RAWB.BIN", tag); x5g_wr(nm, bR, X5G_RRN * rp); }
    if (okL) { snprintf(nm, sizeof(nm), "X5Q_%s_L0B.BIN", tag); x5g_wr(nm, bL, X5G_LRN * lp); }
    fio_free(bR); fio_free(bL);
}
static void x5g_sand(const char *tag)   /* sendvic (staticka scena): RAW r. 0..1399 | cela sada L0 | LCD | pas RAW znovu — FIO primo ze zdroje, casy + citac zprav */
{
    static char t[420]; char nm[40], tg[12];
    if (!fio_ok() || RECORDING || fx_pwr_ev) return;
    uint32_t rb = (uint32_t)raw_info.buffer & 0x1FFFFFFFu, rp = (int)raw_info.pitch > 0 ? (uint32_t)raw_info.pitch : 0u;
    int lpn; uint32_t lp = x5g_l0pitch(&lpn);
    uint32_t ta = (uint32_t)get_us_clock(), fca = x5g_fc;
    snprintf(tg, sizeof(tg), "%sF", tag); x5r_rawdmp(tg, rb, rp, X5G_RAWROWS);   /* X5R_<tag>F_RAW.BIN */
    uint32_t tb = (uint32_t)get_us_clock(), fcb = x5g_fc, a0 = x5g_mm[0] & 0x1FFFFFFFu;
    int okL = a0 >= 0x00100000u && a0 + X5G_L0ROWS * lp < 0x1F000000u;
    if (okL) { snprintf(nm, sizeof(nm), "X5Q_%s_L0F.BIN", tag); x5g_wr(nm, (void *)(a0 | 0x40000000u), X5G_L0ROWS * lp); }
    uint32_t tc = (uint32_t)get_us_clock(), fcc = x5g_fc;
    x5r_lcdmp(tag);
    uint32_t td = (uint32_t)get_us_clock(), fcd = x5g_fc;
    if (rb >= 0x00100000u && rp && rb + (X5G_RR0 + X5G_RRN) * rp < 0x1F000000u) { snprintf(nm, sizeof(nm), "X5Q_%s_RAWB2.BIN", tag); x5g_wr(nm, (void *)((rb + X5G_RR0 * rp) | 0x40000000u), X5G_RRN * rp); }
    uint32_t te = (uint32_t)get_us_clock(), fce = x5g_fc;
    snprintf(t, sizeof(t), "  %s Q sendvic: RAW r. 0..%d %d ms (fc %d -> %d) | L0 cela sada %x %d r. x %d %d ms (fc %d) | LCD %d ms (fc %d) | RAW pas znovu %d ms (fc %d)\n", tag,
             (int)(X5G_RAWROWS - 1u), (int)((tb - ta) / 1000u), (int)fca, (int)fcb, (unsigned)(okL ? a0 : 0u), (int)X5G_L0ROWS, (int)lp, (int)((tc - tb) / 1000u), (int)fcc,
             (int)((td - tc) / 1000u), (int)fcd, (int)((te - td) / 1000u), (int)fce); x5at_put(t);
}
static void x5g_step(int k, const char *tag, uint32_t w, int mode)   /* mode 0 = registry + LCD, 1 = zive (grab + sendvic), 2 = 3288 po bounce (grab + sendvic + DEV/L1) */
{
    static char t[160]; int r;
    { static char o[96]; snprintf(o, sizeof(o), "X5 serie %d/5: geometrie %s", k, mode == 2 ? "3288 po bounce" : w == 2048u ? "2048 zive" : "nativ"); x5at_osd(o, COLOR_YELLOW); }
    r = x5at_go(w);
    if (mode == 2 && x5at_alive() && x5_act() == w) r = x5at_spec(X5AT_ZB, k);
    x5u_hdr(k, mode == 2 ? "geometrie 3288 po bounce (pasivni)" : mode == 1 ? "geometrie zive (pasivni)" : "geometrie nativ (pasivni)", r);
    if (!x5at_alive()) return;
    msleep(1000);
    x5g_fc = 0; x5g_arm = 1u;   /* citac zprav developu v kroku (ply_hook) */
    struct edmac_info i4; x5r_regs(tag, &i4);
    x5g_vregs(tag);
    x5r_sham(tag);
    if (mode && x5at_alive()) { x5g_grab(tag); x5g_sand(tag); if (mode == 2) x5at_dumpv(tag); }
    else x5r_lcdmp(tag);
    snprintf(t, sizeof(t), "  %s Q zprav developu v kroku %d (zivy rezim ~24/s)\n", tag, (int)x5g_fc); x5at_put(t);
    x5g_arm = 0u;
}
static void x5at_ser_q(void)
{
    raw_lv_request();   /* RAW v LV (ch4); po serii raw_lv_release */
    msleep(500);
    x5g_step(1, "Q1", 0u, 0);
    x5g_step(2, "Q2", 2048u, 1);
    if (x5at_alive()) { msleep(2000); x5g_step(3, "Q3", 2048u, 1); }   /* opakovatelnost: tentyz rezim znovu */
    x5g_step(4, "Q4", 3288u, 2);
    x5g_step(5, "Q5", 0u, 0);
    x5g_arm = 0u;
    raw_lv_release();
}
/* ═══ X5W (FX151, 14.10.2026; research_2026_10_14_3k3_nahled/R13_RAW_BUFFER.md §4) — FX59 I PRO x5 (paka slw_x5) ABAB + INTEGRITA RAW + SVISLA GEOMETRIE ═══
 * R13 [M FX150R + K]: „smeti“ v RAW bufferu x5 = platny 14b RAW posunuty o par B (ML edmac_raw_slurp prearmuje ZIVY ch4 kazdy vsync; abort FX59 jen v 1x3).
 * Integrita BEZ kopii: 10×/s 8 px OB okraje (px 32..39) na 4 radcich primo z necache RAM ⇒ posun baleni s ∈ {0,2,..,12} B (vsech 8 px = cerna 2047 ± 400);
 * + kontrolni soucet 64 B (r. 600, px 1000) = zivost RAW. Citace FX59 (slr_n, slw_busy, slw_ab, slw_to, slw_max) za okno kroku.
 * Geometrie (W7, 2048, slw_x5 1): PROUZKY ze stejneho snimku (ply_hook): RAW r. 0..1399 × 336 B (px 992..1183) a L0 proud A 784 r. × 392 B (bajty 224..615 = hodnoty
 * 128..351 ↔ RAW px 996..1442 dle FX150R: L0 sl. 0 = RAW px 740) — kusy po ≤ 120 kB (FX150R: fio_malloc 2,4 MB = NULL). Rozteč L0 2048 = 4880 B [M FX150R]. */
static volatile uint32_t slr_n, slw_busy, slw_ab, slw_to, slw_max;   /* FX151: tentativni deklarace — definice u slr_hook (FX59) */
static int slw_on;
static volatile int slw_x5;
#define X5W_OBX 32u   /* OB okraj px 32..39 = bajty 56..69 (aktivni plocha od px 146) */
#define X5W_NR 4
static const uint32_t x5w_rows[X5W_NR] = { 100u, 600u, 1100u, 1700u };
typedef struct { uint32_t n, smp, al, mis, unk, chg, run4, sh[7], mr[X5W_NR]; } x5w_st;
static int x5w_shift(uint32_t rb, uint32_t rp, uint32_t row)   /* posun baleni radku 0..12 B; −1 = zadny posun nedava cernou */
{
    uint32_t base = (rb + row * rp + X5W_OBX * 14u / 8u) | 0x40000000u;
    for (uint32_t sft = 0; sft < 14u; sft += 2u) {
        uint16_t w[7]; const volatile uint16_t *q = (const volatile uint16_t *)(base + sft);
        for (int i = 0; i < 7; i++) w[i] = q[i];
        const struct raw_pixblock *p = (const struct raw_pixblock *)w;
        uint32_t v[8] = { p->a, ((uint32_t)p->b_hi << 12) | p->b_lo, ((uint32_t)p->c_hi << 10) | p->c_lo, ((uint32_t)p->d_hi << 8) | p->d_lo,
                          ((uint32_t)p->e_hi << 6) | p->e_lo, ((uint32_t)p->f_hi << 4) | p->f_lo, ((uint32_t)p->g_hi << 2) | p->g_lo, p->h };
        int ok = 1; for (int i = 0; i < 8; i++) if (v[i] < 1647u || v[i] > 2447u) { ok = 0; break; }
        if (ok) return (int)sft;
    }
    return -1;
}
static void x5w_poll(uint32_t ms, x5w_st *w)   /* 10×/s: posun baleni 4 radku + zmena kontrolniho souctu + ch4 bezi */
{
    memset(w, 0, sizeof(*w));
    uint32_t rb = (uint32_t)raw_info.buffer & 0x1FFFFFFFu, rp = (int)raw_info.pitch > 0 ? (uint32_t)raw_info.pitch : 0u, prev = 0, t0 = (uint32_t)get_ms_clock();
    if (rb < 0x00100000u || !rp || rp > 16384u || rb + 1800u * rp >= 0x1F000000u) return;
    while ((uint32_t)get_ms_clock() - t0 < ms && x5at_alive()) {
        w->n++;
        if (MEM(0xC0F04400u) & 1u) w->run4++;
        for (int i = 0; i < X5W_NR; i++) {
            int sft = x5w_shift(rb, rp, x5w_rows[i]); w->smp++;
            if (sft == 0) w->al++; else if (sft > 0) { w->mis++; w->sh[sft / 2]++; w->mr[i]++; } else w->unk++;
        }
        uint32_t cs = 0; const volatile uint8_t *c = (const volatile uint8_t *)((rb + 600u * rp + 1750u) | 0x40000000u);
        for (int i = 0; i < 64; i++) cs = cs * 31u + c[i];
        if (w->n > 1u && cs != prev) w->chg++;
        prev = cs;
        msleep(100);
    }
}
static void x5w_log(const char *tag, const x5w_st *w, uint32_t dn, uint32_t db, uint32_t da, uint32_t dt)
{
    static char t[420];
    snprintf(t, sizeof(t), "  %s W integrita: %d vzorku x %d radku = %d | zarovnano %d | POSUNUTO %d (2 B %d, 4 B %d, 6 B %d, 8 B %d, 10 B %d, 12 B %d) | nezname %d | posunuto po radcich r100 %d r600 %d r1100 %d r1700 %d | zivost RAW %d/%d | ch4 bezi %d/%d\n",
             tag, (int)w->n, X5W_NR, (int)w->smp, (int)w->al, (int)w->mis, (int)w->sh[1], (int)w->sh[2], (int)w->sh[3], (int)w->sh[4], (int)w->sh[5], (int)w->sh[6], (int)w->unk,
             (int)w->mr[0], (int)w->mr[1], (int)w->mr[2], (int)w->mr[3], (int)w->chg, (int)(w->n ? w->n - 1u : 0u), (int)w->run4, (int)w->n); x5at_put(t);
    snprintf(t, sizeof(t), "  %s W FX59: slw_x5 %d slw_on %d | slurpu %d | ch4 bezel %d (podil %d/1000) | abort %d | timeout %d | max cekani %d us | raw_info %dx%d pitch %d cerna %d buf %x\n",
             tag, (int)slw_x5, slw_on, (int)dn, (int)db, dn ? (int)(db * 1000u / dn) : -1, (int)da, (int)dt, (int)slw_max,
             (int)raw_info.width, (int)raw_info.height, (int)raw_info.pitch, (int)raw_info.black_level, (unsigned)(uint32_t)raw_info.buffer); x5at_put(t);
}
#define X5W_RX0 1736u   /* RAW proužek: bajty 1736..2071 (px 992..1183) */
#define X5W_RXN 336u
#define X5W_RRN 1400u
#define X5W_LX0 224u    /* L0 proud A: bajty 224..615 */
#define X5W_LXN 392u
#define X5W_LRN 784u
#define X5W_NK 4        /* kusy: RAW 4 × 350 r. (117 600 B), L0 4 × 196 r. (76 832 B) */
static void x5w_wrk(const char *nm, uint8_t * const *b, uint32_t kb)   /* zapis kusu do 1 souboru jen pres fio_ok cestu lvfix */
{
    char fn[48];
    if (!fio_ok() || RECORDING || fx_pwr_ev) return;
    snprintf(fn, sizeof(fn), "ML/LOGS/%s", nm);
    FILE *g = fio_create(fn); if (!g) return;
    for (int k = 0; k < X5W_NK; k++) if (b[k]) FIO_WriteFile(g, b[k], kb);
    FIO_CloseFile(g);
}
static void x5w_geo(const char *tag, int i)   /* 1 snimek: proužky RAW + L0 proud A ze stejneho snimku (ply_hook), casy + citace + ukazatele */
{
    static char t[480]; char nm[40];
    if (!fio_ok() || RECORDING || fx_pwr_ev) return;
    uint32_t rb = (uint32_t)raw_info.buffer & 0x1FFFFFFFu, rp = (int)raw_info.pitch > 0 ? (uint32_t)raw_info.pitch : 0u;
    uint32_t w = x5_act(), lp = (w == 2048u) ? 4880u : (w == 3288u) ? 5888u : 0u;   /* [M FX150R] */
    uint8_t *bR[X5W_NK] = { 0 }, *bL[X5W_NK] = { 0 }; int okA = 1;
    const uint32_t rk = X5W_RRN / X5W_NK, lk = X5W_LRN / X5W_NK;
    for (int k = 0; k < X5W_NK; k++) { bR[k] = fio_malloc(rk * X5W_RXN); bL[k] = fio_malloc(lk * X5W_LXN); if (!bR[k] || !bL[k]) okA = 0; }
    if (!x5g_sem) x5g_sem = create_named_semaphore("lvfix_x5q", 0);
    if (!okA || !x5g_sem || !lp || rb < 0x00100000u || !rp || rb + X5W_RRN * rp >= 0x1F000000u) {
        snprintf(t, sizeof(t), "  %s W geo %d VYNECHAN: alokace %d sem %x L0 roztec %d raw %x pitch %d\n", tag, i, okA, (unsigned)(uint32_t)x5g_sem, (int)lp, (unsigned)rb, (int)rp); x5at_put(t);
        for (int k = 0; k < X5W_NK; k++) { if (bR[k]) fio_free(bR[k]); if (bL[k]) fio_free(bL[k]); }
        return;
    }
    while (take_semaphore(x5g_sem, 10) == 0) ;   /* vyprazdnit */
    uint32_t fc0 = x5g_fc, ta = (uint32_t)get_us_clock();
    x5g_arm = 2u;
    int ok = take_semaphore(x5g_sem, 1000) == 0;
    uint32_t t0 = (uint32_t)get_us_clock(), fcw = x5g_fc, tw = x5g_t, a0 = x5g_mm[0] & 0x1FFFFFFFu, c4a = MEM(0xC0F04408u), c13a = MEM(0xC0F26308u);
    int okL = ok && a0 >= 0x00100000u && a0 + X5W_LRN * lp < 0x1F000000u;
    if (ok) for (uint32_t r = 0; r < X5W_RRN; r++) memcpy(bR[r / rk] + (r % rk) * X5W_RXN, (void *)((rb + r * rp + X5W_RX0) | 0x40000000u), X5W_RXN);   /* nejdriv RAW */
    uint32_t t1 = (uint32_t)get_us_clock(), c4b = MEM(0xC0F04408u), fc1 = x5g_fc;
    if (okL) for (uint32_t r = 0; r < X5W_LRN; r++) memcpy(bL[r / lk] + (r % lk) * X5W_LXN, (void *)((a0 + r * lp + X5W_LX0) | 0x40000000u), X5W_LXN);
    uint32_t t2 = (uint32_t)get_us_clock(), c13b = MEM(0xC0F26308u), fc2 = x5g_fc;
    x5g_arm = 1u;
    snprintf(t, sizeof(t), "  %s W geo %d: sem %d cekani %d us | zprava fc %d -> %d, od zpravy %d us | RAW prouzek r. 0..%d b %d..%d roztec %d buf %x: %d us, ch4 %x -> %x, fc %d | L0 A %x r. 0..%d b %d..%d roztec %d: %d us, ch13 %x -> %x, fc %d | %s\n",
             tag, i, ok, (int)(t0 - ta), (int)fc0, (int)fcw, (int)(t0 - tw), (int)(X5W_RRN - 1u), (int)X5W_RX0, (int)(X5W_RX0 + X5W_RXN - 1u), (int)rp, (unsigned)rb, (int)(t1 - t0),
             (unsigned)c4a, (unsigned)c4b, (int)fc1, (unsigned)(okL ? a0 : 0u), (int)(X5W_LRN - 1u), (int)X5W_LX0, (int)(X5W_LX0 + X5W_LXN - 1u), (int)lp, (int)(t2 - t1),
             (unsigned)c13a, (unsigned)c13b, (int)fc2, (fc2 == fcw) ? "BEZ DALSI ZPRAVY" : "BEHEM KOPIE DALSI ZPRAVA"); x5at_put(t);
    if (ok) { snprintf(nm, sizeof(nm), "X5W_%s_%d_RAWS.BIN", tag, i); x5w_wrk(nm, bR, rk * X5W_RXN); }
    if (okL) { snprintf(nm, sizeof(nm), "X5W_%s_%d_L0S.BIN", tag, i); x5w_wrk(nm, bL, lk * X5W_LXN); }
    for (int k = 0; k < X5W_NK; k++) { fio_free(bR[k]); fio_free(bL[k]); }
}
static void x5w_step(int k, const char *tag, uint32_t w, int slw, int mode)   /* mode 0 = integrita, 1 = 3288 po bounce, 2 = integrita + geometrie */
{
    static char o[96]; int r;
    snprintf(o, sizeof(o), "%s slw_x5 %d", w == 0u ? "nativ" : mode == 1 ? "3288 po bounce" : mode == 2 ? "2048 geometrie" : "2048", slw); x5u_osd(k, o);
    slw_x5 = 0;   /* prepnuti rezimu vzdy bez paky; paka az v ustalenem LV */
    r = x5at_go(w);
    if (mode == 1 && x5at_alive() && x5_act() == w) r = x5at_spec(X5AT_ZB, k);
    x5u_hdr(k, o, r);
    if (!x5at_alive()) return;
    msleep(1000);
    slw_x5 = slw; slw_max = 0;
    msleep(1000);
    uint32_t n0 = slr_n, b0 = slw_busy, a0 = slw_ab, t0 = slw_to;
    x5w_st q; x5w_poll(4000u, &q);
    x5w_log(tag, &q, slr_n - n0, slw_busy - b0, slw_ab - a0, slw_to - t0);
    if (mode == 2) { x5g_fc = 0; x5g_arm = 1u; for (int i = 1; i <= 3 && x5at_alive(); i++) { x5w_geo(tag, i); msleep(1000); } x5g_arm = 0u; x5r_lcdmp(tag); }
    if (mode == 1 && x5at_alive()) x5at_dumpv(tag);
}
static void x5at_ser_w(void)
{
    raw_lv_request();   /* RAW v LV (ch4); po serii raw_lv_release */
    msleep(500);
    x5w_step(1, "W1", 0u, 0, 0);
    x5w_step(2, "W2", 2048u, 0, 0);
    x5w_step(3, "W3", 2048u, 1, 0);
    x5w_step(4, "W4", 2048u, 0, 0);
    x5w_step(5, "W5", 2048u, 1, 0);
    x5w_step(6, "W6", 3288u, 1, 1);
    x5w_step(7, "W7", 2048u, 1, 2);
    x5w_step(8, "W8", 0u, 0, 0);
    slw_x5 = 0; x5g_arm = 0u;
    raw_lv_release();
}
/* X5L1v: vyber serie (runtime): 1 = FX147 (H_HOOK + S1 + skoky), 2 = FX148 (barvy), 3 = FX149 (X5R recon a1, pasivni), 4 = FX150R (X5Q geometrie RAW ↔ L0, pasivni),
 * 5 = FX151 (X5W: FX59 i pro x5 ABAB + integrita RAW + geometrie proužky), 6 = FX152 (X5A: a1 identita 2048 — HW cesta z RAW v RAM) */
static volatile uint32_t x5at_sv = 7;   /* FX153: 7 = X5T (a1 ctx+3C: osa + okna RO/ISR/DL); x5at_ser_a1 = verze FX154 (a1_fast ABAB + OKNO; FX153 = git x5t46, FX152 = x5t45) */
static int x5at_ser_a1(void);   /* FX152: definice za ser_var_end (pouziva HW cestu prehravace) */
static volatile uint32_t x5a1_stopf;
static void x5at_task(void)
{
    static char t[480]; uint32_t mg, n, ym, mg2, n2, ym2;   /* FX154: static (zasobnik ulohy 4 kB), 480 B (hlavicka FX153 se uriznula na 255) */
    if (!x5at_b) { x5at_b = (char *)malloc(X5AT_BSZ); x5at_bsz = X5AT_BSZ; if (!x5at_b) { x5at_b = x5at_bs; x5at_bsz = (int)sizeof(x5at_bs); } }   /* FX154: alokace pri pouziti (ne .bss), drzi se do vypnuti */
    x5at_drop = 0;
    x5at_m = 0; x5at_t0 = (uint32_t)get_ms_clock(); x5at_end = 0;
    x5at_fn = (x5at_suite == 2) ? "ML/LOGS/X5TSUM2.TXT" : "ML/LOGS/X5TSUM.TXT";
    x5at_osd(x5at_suite == 1 ? "X5 autotest L1: start" : "X5 autotest V0b: start", COLOR_YELLOW);
    { uint32_t tw = (uint32_t)get_ms_clock(); while ((a1a_st == A1A_ON || a1a_st == A1A_STOP) && (uint32_t)get_ms_clock() - tw < 2000u) msleep(50); }   /* FX170: automat vidi x5at_busy ⇒ STOP a1; tester az po nem */
    if (&crop_x5_cm) {   /* X5AT autostart: puvodni rezim, znacka PRED vsim rizikovym, pak Crop mood 1x1 */
        if (x5at_cm0 < 0) x5at_cm0 = crop_x5_cm(-1);
        x5at_mark(x5at_suite);
        if (!&crop_preset_index || crop_preset_index != 3) {
            x5at_osd("X5 autotest: prepinam na Crop mood 1x1 (3.3K)", COLOR_YELLOW);
            crop_x5_cm(3);
            uint32_t tw = (uint32_t)get_ms_clock();
            while ((uint32_t)get_ms_clock() - tw < 6000u && !(lv && !LV_PAUSED && &crop_preset_index && crop_preset_index == 3)) msleep(100);
            msleep(1500);
        }
    }
    eek_ret = x5at_hk ? patch_hook_function(X5EV_ADDR, X5EV_ORIG, &x5ev_hook, "lvfix: X5AT readout-done sonda") : -96;   /* X5L1u: FX147 bez haku (-96 = zamerne neinstalovan) */
    snprintf(t, sizeof(t), "X5AT %s | sada %s | crop_preset %d | start %d ms | readout hak %d | KONFIG X5T serie %d FX169 L2 ABA (Z1-3 nativ 1/0/1, Z4-6 zive 1/0/1, Z7-9 a1 1/0/1) (V624 + G8 + P1 zive y1 554 / a1 y1 30, krok 3 rdw 1 r0 -69, V1 L1 bez K, jas a1 = 0x12 + P + H: Z2 zive / Z3a-f starty lite A B A B A B (A P1 tester, B P1S) / Z4 a1 P1S / Z5 a1 P1S bez PR + Z5L zive + Z5b a1 / Z6 a1 60 s / Z7 a1 + ML menu / Z8 zive / Z9 nativ; a1_r0fix %d jen krok 1) | L1 %d (crop_rec %d) | G1 %d G8 %d rdw %d 8024 %x (crop_rec %d) zive8024 %x y1 %d (crop_rec %d) a1sw %d tap %x P %x H %d L2 %d L1C %d fr %d p1s %d nore %d lite %d sec %d menu %d | bat %d teplota %d C | a1_v1 %d a1_k %d a1_fast %d a1o_on %d x5a1_on %d dy %d sn/krok %d RD vstup+32 | slw_x5 %d slw_on %d OB %d | V %d P6 %d hk %d x1 %d skip0 %d fmt %x nr %d | log %d B\n",
             LVFIX_BUILD, x5at_suite == 1 ? "L1" : "V0b", &crop_preset_index ? crop_preset_index : -1, (int)get_ms_clock(), eek_ret, (int)x5at_sv,
             (int)a1_r0fix, x5_l1_get(), &crop_edo_once ? 1 : 0, (int)a1_g1, (int)a1_g8, (int)x5a1_rdw, (unsigned)a1_8024, &crop_x5_8024 ? 1 : 0, (unsigned)x5_live8024, (int)x5_hy1, &crop_x5_hy1 ? 1 : 0, (int)x5_a1sw, (unsigned)a1_tap, (unsigned)a1_p, (int)a1_h, (int)a1_l2, (int)x5_l1c, (int)x5a1_fr, (int)a1_p1s, (int)a1_nore, (int)a1_lite, (int)a1_sec, (int)a1_menu, GetBatteryLevel(), (int)efic_temp * 60 / 100 - 65, (int)a1_v1, (int)a1_k, (int)a1_fast, (int)a1o_on, (int)x5a1_on, (int)x5a1_dy, 400 /* = X5A_FR (FX164) */, (int)slw_x5, slw_on, (int)X5W_OBX, (int)x5_vnx, (int)x5_p6v,
             (int)x5at_hk, (int)x5at_x1, (int)x5_skip0, (unsigned)x5_fmt, (int)x5nr_tst, x5at_bsz); x5at_put(t);
    { const x5w_t *v = x5w_find(1635u), *v8 = x5w_find(1634u);   /* FX161: efektivni konfigurace sad vysky */
      snprintf(t, sizeof(t), "  konfigurace vysky: 1635 h %d out %d V %d/%d sw %d wp %d | 1634 h %d out %d V %d/%d | X5A_FR %d | rdw %d 8024 %x\n",
               v ? (int)v->h : -1, v ? (int)v->out : -1, v ? (int)v->vn : -1, v ? (int)v->vdn : -1, v ? (int)v->sw : -1, v ? (int)v->wp : -1,
               v8 ? (int)v8->h : -1, v8 ? (int)v8->out : -1, v8 ? (int)v8->vn : -1, v8 ? (int)v8->vdn : -1, 400 /* = X5A_FR */, (int)x5a1_rdw, (unsigned)a1_8024); x5at_put(t); }
    { const x5w_t *a = x5w_find(3288u); uint32_t p0 = a ? ((a->sw >> 1) + 16u - a->wd) / 2u : 0u;   /* X5L1c: efektivni konfigurace sady L1 */
      snprintf(t, sizeof(t), "  konfigurace 3288 (wd %d wp %d lw %d, pady bloku 0 %d/%d) -> %s | crop_x5_test_t %d | autostart jen L1\n",
               a ? (int)a->wd : -1, a ? (int)a->wp : -1, a ? (int)a->lw : -1, (int)p0, (int)p0,
               x5at_sv >= 6u ? "X5T FX166 T1 INTEGRACE (L1 1): Z1 nativ / Z2 zive V624 / Z3a-f starty lite ABABAB / Z4 a1 P1S / Z5 a1 bez PR + Z5L + Z5b / Z6 a1 60 s / Z7 a1 + ML menu / Z8 zive / Z9 nativ; jas a1 0x12 + P + H"
             : x5at_sv == 5u ? "X5W FX59 x5: W1 nativ / W2 2048 slw 0 / W3 2048 slw 1 / W4 2048 slw 0 / W5 2048 slw 1 / W6 3288 po bounce slw 1 / W7 2048 slw 1 + geometrie / W8 nativ"
             : x5at_sv == 4u ? "X5Q GEOMETRIE: Q1 nativ / Q2 2048 zive (pas+sendvic) / Q3 2048 znovu / Q4 3288 po bounce (pas+sendvic+DEV/L1) / Q5 nativ (pasivni)"
                             : "X5R RECON a1: Z1 nativ / Z2 2048 (+RAW) / Z3 2560 / Z4 3288 (+RAW, DEV, L1) / Z5 nativ (pasivni)", &crop_x5_test_t ? 1 : 0); x5at_put(t); }
    x5at_eek(t, sizeof(t)); x5at_put(t);
    /* X1 / X2: dlazdice L / R z plne pyramidy + AB (spolecny buffer X) */
    static const uint32_t tw[2] = { 3279u, 3281u }, tx0[2] = { 0u, 1280u }, tx1[2] = { 1984u, 3264u };
    for (int k = 0; k < 1 && x5at_x1 && x5at_suite == 1 && x5at_alive(); k++) {   /* X5AT v2: jen X1 (zdravi + AB); X2 overen FX125; X5L1u: jen s x5at_x1 */
        snprintf(t, sizeof(t), "KROK X%d w %d start\n", k + 1, (int)tw[k]); x5at_put(t);
        snprintf(t, sizeof(t), "X5 autotest L1: X%d %d (leva dlazdice)", k + 1, (int)tw[k]); x5at_osd(t, COLOR_YELLOW);
        int r = x5at_go(tw[k]); msleep(2500);
        x5at_px(0x4C582000u, tx0[k], tx1[k], &mg, &n, &ym);
        snprintf(t, sizeof(t), "  X%d prepnuti %d | magenta %d/%d jas %d | AB cteni %d bad %d | %s\n", k + 1, r, (int)mg, (int)n, (int)ym, (int)x5ab_n, (int)x5ab_bad,
                 (r >= 0 && mg == 0u && ym > 8u) ? "OK" : "CHYBA"); x5at_put(t);
        x5at_sonda(t, sizeof(t), "X1"); x5at_put(t);   /* X5L1c: kontrola 3279 */
        { char u[256]; x5at_live(u, sizeof(u), "X1 3279", 0x4C582000u, 0u, 6528u, 1984u); x5at_put(u); x5at_pr(u, sizeof(u), "X1 3279"); x5at_put(u); }   /* X5L1k */
    }
    /* X5L1m: SERIE ZIVOSTI (FX138 [M]: 3279 i 3288 ZAMRZLE, zadny AllocateWrite sel 7/8 ⇒ evfReadOutDoneInterrupt preskakuje alokaci sad pyramidy
     * (ctx+0x3C HeadError/DeadLine). FX115/116 (3264 SSLT bez AB) byly zive ⇒ hypoteza H_AB: proud B SSLT na A+0xB80 (oprava AB) zpusobi HeadError/DeadLine.
     * 1 promenna = AB: 3275 (V0a L bez AB) / 3279 (V0a L + AB) / 3274 (T-A bez AB) / 3288 (L1 + AB). Kazdy: prepnuti, 2 s, zivost (otisk 1 s),
     * kruh sad, citace MEMNAVI alloc/free S=MEM(0x25E50) +0xCC/+0xD0 za 1 s. */
    /* X5L1u (FX147): serie H_HOOK + S1 + skoky (stara serie X5L1t H_H4 = git x5t39) */
    if (x5at_suite == 1 && x5at_alive()) { if (x5at_sv == 1u) x5at_ser_u(); else if (x5at_sv == 2u) x5at_ser_v(); else if (x5at_sv == 3u) x5at_ser_r(); else if (x5at_sv == 4u) x5at_ser_q(); else if (x5at_sv == 5u) x5at_ser_w(); else x5at_ser_a1(); }   /* X5L1v: FX148 barvy; X5R: FX149 recon a1 */
    if (&crop_x5_ta && &crop_x5_tb) { crop_x5_ta = 0; crop_x5_tb = 0; }   /* X5L1q: TEST casovace vzdy zpet i po prerusene serii (plati od pristiho restartu LV) */
    x5_fmt = 0xFFu;   /* X5L1r: TEST format pyramidy vzdy zpet (plati od pristi konfigurace SSLT) */
    m0_sfx[0] = 0;    /* X5L1s */
    if (&crop_x5_dy && &crop_x5_h4) { crop_x5_dy = 0; crop_x5_h4 = 0; }   /* X5L1t: TEST paky vzdy zpet */
    x5_skip0 = 0; x5nr_tst = 0; x5p0_req = 0;   /* X5L1u: TEST paky vzdy zpet (skoky od pristi konfigurace SSLT, S1 hned) */
    x5_vnx = 0; x5_p6v = 0;                     /* X5L1v: TEST paky vzdy zpet (od pristiho initu) */
    slw_x5 = 0;                                 /* FX151: FX59 pro x5 vzdy zpet na vychozi 0 */
    x5a1_on = 0; x5a1_cnt = 0; x5a1_dy = 0; x5a1_rtop = 60; x5a1_stop = 0; if (hg == &hg_x5) hg = &hg_13; x5_l1(0); a1_g1 = 0; a1_g8 = 0; x5a1_wt = 2048u; x5a1_rdw = 0; a1_8024 = 0; if (&crop_x5_8024) crop_x5_8024 = 0; x5_live8024 = 0; x5_hy1 = 0; x5_a1sw = 0; a1_tap = 0; a1_p = 0; a1_h = 0; a1_l2 = 0; x5_l1c = 0; x5a1_fr = 400u; a1_p1s = 0; a1_nore = 0; a1_lite = 0; a1_sec = 0; a1_menu = 0; if (&crop_x5_hy1) crop_x5_hy1 = 0; if (&crop_x5_a1win) crop_x5_a1win = 0;   /* FX166: + T1 paky; FX165: + H, L2, L1C, delka kroku; FX162: + zive 38024, y1; FX163: + a1sw; FX164: + tap, P; FX152: hradla a1 vzdy zpet (i po preruseni); FX157: + L1; FX158: + G1; FX160: + G8, sirka; FX161: + rdw, 38024 */
    a1o_on = 0;                                 /* FX153: osa vzdy zpet */
    a1_fast = 0; a1w_act = 0; a1w_want = 0; a1w_on = 0;   /* FX154: paka a OKNO vzdy zpet */
    a1_v1 = 0;                                  /* FX155: paka V1 vzdy zpet */
    /* X2b/X2c: „JAKO FIRE“ — develop z pyramidy L1. X5L1c (NOC_L1_SYNTEZA): nejdriv 3287 = sirka 1620 + pady bloku 0 14/14 (1 promenna proti 3285);
     * uspech ⇒ 10 s nechat zivy nahled (user se diva) a pak kontrola 3285 (predikce: orez L0 0x7FFD7FFD, stav 3, 0 jobu = zamrz ⇒ konec, dal se neprepina).
     * Zamrz 3287 ⇒ assert EEKO + STOP hned (restart LV po zamrzu developu = ERR70). V0b se uz neretezi (jen z menu RUN V0b). */
    static const uint32_t l1w[2] = { 3288u, 3285u };   /* X5L1j: hlavni L1 rezim = 3288 (1600, LCD rovne — FX136) */
    int l1ok = -1, l1stop = 0; uint32_t l1f = 0;
    for (int k = 0; k < 1 && x5at_suite == 1 && x5at_x2b && x5at_alive(); k++) {   /* X5L1g: kontrola 3285 (zamrz) vynechana; X5L1m: X2b vypnuto (serie zivosti) */
        if (k == 1 && l1ok != 1) break;   /* kontrola 3285 jen po uspechu 3287 (jeji zamrz konci sadu) */
        const x5w_t *le = x5w_find(l1w[k]);
        const char *xs = k ? "c" : "b";
        snprintf(t, sizeof(t), "KROK X2%s w %d start (develop z L1, sirka %d%s)\n", xs, (int)l1w[k], (int)le->wd, k ? ", kontrola: predikce zamrz" : ""); x5at_put(t);
        snprintf(t, sizeof(t), "X5 autotest L1: X2%s develop z L1 %d px (%d)", xs, (int)le->wd, (int)l1w[k]); x5at_osd(t, COLOR_YELLOW);
        uint32_t s0 = x5l1_sub, n0 = x5l1_n;
        int r = x5at_go(l1w[k]);
        snprintf(t, sizeof(t), "X2%s po prepnuti", xs); { char u[256]; x5at_sonda(u, sizeof(u), t); x5at_put(u); }
        uint32_t j0 = x5j_all, t0 = (uint32_t)get_ms_clock(), sc[3], stl, qmx, ql;
        x5at_stw(3000u, sc, &stl, &qmx, &ql);
        uint32_t ms = (uint32_t)get_ms_clock() - t0, nj = x5j_all - j0, fps10 = nj * 10000u / (ms ? ms : 1u);
        if (k == 0) l1f = fps10;
        x5at_pxp(0x4C580000u, le->wp * 2u, 376u, 0u, le->wd, &mg, &n, &ym); x5at_pxp(0x51680000u, le->wp * 2u, 376u, 0u, le->wd, &mg2, &n2, &ym2);
        int ok = (r >= 0 && fps10 >= 200u && x5l1_n > n0 && mg == 0u && mg2 == 0u && ym > 8u && ym2 > 8u);
        snprintf(t, sizeof(t), "  X2%s prepnuti %d | slot L1 %d zprava posun %d | %d ms joby %d (%d.%d/s) | A magenta %d/%d jas %d B magenta %d/%d jas %d | 1A00C %x hdsz %x | %s\n",
                 xs, r, (int)(x5l1_sub - s0), (int)(x5l1_n - n0), (int)ms, (int)nj, (int)(fps10 / 10u), (int)(fps10 % 10u), (int)mg, (int)n, (int)ym, (int)mg2, (int)n2, (int)ym2,
                 (unsigned)shamem_read(0xC0F1A00Cu), (unsigned)shamem_read(0xC0F04A10u), ok ? "OK" : (fps10 < 100u ? "ZAMRZ" : "CHYBA")); x5at_put(t);
        snprintf(t, sizeof(t), "  X2%s stav 3 s (100 ms): stav1 %d stav3 %d jiny %d posledni %d | fronta max %d posledni %d | 04A08 %x\n",
                 xs, (int)sc[0], (int)sc[1], (int)sc[2], (int)stl, (int)qmx, (int)ql, (unsigned)MEM(0xC0F04A08u)); x5at_put(t);
        snprintf(t, sizeof(t), "X2%s po mereni", xs); { char u[256]; x5at_sonda(u, sizeof(u), t); x5at_put(u); }
        { char u[256]; x5at_live(u, sizeof(u), "X2b", 0x4C580000u, 0x51680000u, le->wp * 2u, le->wd); x5at_put(u); x5at_pr(u, sizeof(u), "X2b"); x5at_put(u); }   /* X5L1k */
        l1ok = ok ? 1 : 0;
        x5at_ekas(t, sizeof(t)); x5at_put(t);
        if (!ok && fps10 < 100u) {   /* zamrz: assert + zasobnik EEKO a STOP */
            msleep(1500); x5at_ekas(t, sizeof(t)); x5at_put(t);
            x5at_ekdump(k ? "X2c 3285 zamrz" : "X2b 3287 zamrz"); x5at_put("  ⇒ surovy vypis assertu EEKO: ML/LOGS/X5EEKO.TXT\n"); l1stop = k + 1; break;
        }
        if (!ok) break;   /* bezi, jen obraz/ostatni ⇒ dal nic, navrat nativ */
        if (k == 0) {   /* uspech 3287: 10 s zivy nahled pro usera + 2. mereni stability */
            x5at_osd("X5 L1 BEZI - divej se na displej (10 s)", COLOR_GREEN1);
            uint32_t j1 = x5j_all, t1 = (uint32_t)get_ms_clock();
            x5at_stw(5000u, sc, &stl, &qmx, &ql);
            if (fio_ok() && !RECORDING) {   /* X5L1h: duhovy sum — vsechny 4 LCD buffery 720×480 UYVY (platform consts) */
                static const uint32_t db[4] = { 0x47000000u, 0x470AF000u, 0x4715E000u, 0x4B546800u };
                for (int b = 0; b < 4; b++) { char fn[40]; snprintf(fn, sizeof(fn), "ML/LOGS/X5LCD_%d.YUV", b); FILE *g = fio_create(fn); if (g) { FIO_WriteFile(g, (void *)db[b], 720u * 480u * 2u); FIO_CloseFile(g); } }
            }
            { uint32_t sc2[3], stl2, qmx2, ql2; x5at_stw(5000u, sc2, &stl2, &qmx2, &ql2); sc[0] += sc2[0]; sc[1] += sc2[1]; sc[2] += sc2[2]; if (qmx2 > qmx) qmx = qmx2; }
            uint32_t ms1 = (uint32_t)get_ms_clock() - t1, nj1 = x5j_all - j1;
            snprintf(t, sizeof(t), "  X2b drzeni %d ms joby %d (%d/s) | stav1 %d stav3 %d jiny %d | fronta max %d\n", (int)ms1, (int)nj1, (int)(nj1 * 1000u / (ms1 ? ms1 : 1u)),
                     (int)sc[0], (int)sc[1], (int)sc[2], (int)qmx); x5at_put(t);
        }
    }
    /* X5L1e: serie NR tabulek bloku 0 v 3287 zive (bez restartu LV) — jen kdyz 3287 bezi (joby ≥ 10/s), i pri „CHYBA“ (magenta) */
    if (!l1stop && l1f >= 100u && x5at_suite == 1 && x5at_alive() && (x5_act() == 3287u || x5_act() == 3288u)) {
        const x5w_t *ge = x5w_find(x5_act()); const uint32_t gw = ge ? ge->wd : 1620u, gp = ge ? ge->wp * 2u : 3240u;   /* X5L1j: geometrie mereni dle rezimu */
        static const uint8_t sv[6] = { 0, 1, 2, 1, 3, 0 };   /* OFF, P0, V2, P0, V3, OFF (prokladane) */
        x5nr_ok = (uint32_t)x5nr_fill();
        snprintf(t, sizeof(t), "KROK X3n serie NR tabulek bloku 0 (3287): OFF P0 V2 P0 V3 OFF | ROM sedi %d | buf %x bi %x\n", (int)x5nr_ok, (unsigned)x5nr_buf, (unsigned)x5nr_bi); x5at_put(t);
        x5nr_tst = 1; x5nr_var = 0;
        for (int k = 0; k < 6 && x5at_x3n && x5nr_ok && x5at_alive(); k++) {   /* X5L1g: X3n hotova (FX132/FX133) ⇒ vypnuto */
            x5nr_var = sv[k];
            snprintf(t, sizeof(t), "X5 NR serie krok %d/6: var %d", k + 1, (int)sv[k]); x5at_osd(t, sv[k] == 2u ? COLOR_GREEN1 : COLOR_YELLOW);
            uint32_t s0 = x5nr_sub; msleep(1200);
            uint32_t j0 = x5j_all, t0 = (uint32_t)get_ms_clock(); msleep(sv[k] == 2u ? 4000u : 1800u);
            uint32_t ms = (uint32_t)get_ms_clock() - t0, nj = x5j_all - j0;
            int sy = 0, su = 0, sv2 = 0, n = 0, sat = 0;
            for (int b = 0; b < 2; b++) {
                const uint32_t base = b ? 0x51680000u : 0x4C580000u;
                for (uint32_t y = 8u; y < 368u; y += 12u) for (uint32_t x = 0; x < gw; x += 16u) {
                    const volatile uint8_t *q = (const volatile uint8_t *)(base + y * gp + x * 2u);
                    int u = (int8_t)q[0], v = (int8_t)q[2]; sy += q[1]; su += u; sv2 += v; n++; if (v >= 120) sat++;
                }
            }
            if (!n) n = 1;
            snprintf(t, sizeof(t), "  N%d var %d | %d ms joby %d (%d/s) | Y %d U %d V %d satV %d/1000 | sub +%d rest %d f0 %x | stin A450 %x A454 %x A284 %x\n",
                     k + 1, (int)sv[k], (int)ms, (int)nj, (int)(nj * 1000u / (ms ? ms : 1u)), sy / n, su / n, sv2 / n, sat * 1000 / n,
                     (int)(x5nr_sub - s0), (int)x5nr_rest, (unsigned)x5nr_f0, (unsigned)shamem_read(0xC0F3A450u), (unsigned)shamem_read(0xC0F3A454u), (unsigned)shamem_read(0xC0F3A284u)); x5at_put(t);
            if (nj * 1000u < 10u * ms) { x5nr_var = 0; x5at_ekas(t, sizeof(t)); x5at_put(t); x5at_ekdump("X3n NR zamrz"); l1stop = 3; break; }
        }
        x5nr_var = 0; msleep(500);
        snprintf(t, sizeof(t), "  X3n konec: var 0 | seen %d sub %d rest %d\n", (int)x5nr_seen, (int)x5nr_sub, (int)x5nr_rest); x5at_put(t);
        /* X3d (X5L1f): zive tabulky Canonu + A450/A454 (var 4) proti OFF, ABAB, vypis obrazu v OFF a v C2 */
        static const uint8_t sd[11] = { 4, 11, 4, 12, 4, 13, 4, 14, 4, 15, 4 };   /* X5L1j: C2 + jednotlive slovo 97..101 (A284..A294) = 0x400, prokladane */
        snprintf(t, sizeof(t), "KROK X3L slova cerne po jednom (zive + C2, rezim %d): C2 w97 C2 w98 C2 w99 C2 w100 C2 w101 C2 (=0x400) | Canon job[A..F] %x %x %x %x %x %x\n", (int)x5_act(),
                 (unsigned)x5nr_svj[0], (unsigned)x5nr_svj[1], (unsigned)x5nr_svj[2], (unsigned)x5nr_svj[3], (unsigned)x5nr_svj[4], (unsigned)x5nr_svj[5]); x5at_put(t);
        for (int k = 0; k < 11 && l1stop != 3 && x5nr_ok && x5at_alive(); k++) {
            x5nr_var = sd[k];
            snprintf(t, sizeof(t), "X5 jas sonda krok %d/11: var %d", k + 1, (int)sd[k]); x5at_osd(t, COLOR_YELLOW);
            uint32_t s0 = x5nr_dyn_n; msleep(1200);
            uint32_t j0 = x5j_all, t0 = (uint32_t)get_ms_clock(); msleep(1800u);
            uint32_t ms = (uint32_t)get_ms_clock() - t0, nj = x5j_all - j0;
            int sy = 0, su = 0, sv2 = 0, n = 0, sat = 0;
            for (int b = 0; b < 2; b++) {
                const uint32_t base = b ? 0x51680000u : 0x4C580000u;
                for (uint32_t y = 8u; y < 368u; y += 12u) for (uint32_t x = 0; x < gw; x += 16u) {
                    const volatile uint8_t *q = (const volatile uint8_t *)(base + y * gp + x * 2u);
                    int u = (int8_t)q[0], v = (int8_t)q[2]; sy += q[1]; su += u; sv2 += v; n++; if (v >= 120) sat++;
                }
            }
            if (!n) n = 1;
            int sq = 0; { const uint32_t base = 0x4C580000u; for (uint32_t y = 8u; y < 368u; y += 12u) for (uint32_t x = 0; x < gw; x += 16u) { int yy = ((const volatile uint8_t *)(base + y * gp + x * 2u))[1] - 89; sq += yy * yy; } }
            snprintf(t, sizeof(t), "  L%d var %d | %d ms joby %d (%d/s) | Y %d U %d V %d satV %d/1000 | Yvar89 %d | dyn +%d bad %d | zdroj A118 %x A284 %x A448 %x AA00 %x\n",
                     k + 1, (int)sd[k], (int)ms, (int)nj, (int)(nj * 1000u / (ms ? ms : 1u)), sy / n, su / n, sv2 / n, sat * 1000 / n, sq / (n / 2 ? n / 2 : 1),
                     (int)(x5nr_dyn_n - s0), (int)x5nr_dyn_bad, (unsigned)x5nr_s6, (unsigned)x5nr_s97, (unsigned)x5nr_s149, (unsigned)x5nr_saa0); x5at_put(t);
            if ((k == 0 || (k & 1)) && fio_ok() && !RECORDING) {   /* vypis obrazu (X5NR_V4 C2, V8 768, V9 1024, V10 1280); (buffer, do ktereho se prave nepise) 1620×376 UYVY */
                uint32_t a08 = MEM(0xC0F04A08u) & 0x0FFFFFFFu, src = (a08 >= 0x0C580000u && a08 < 0x0C580000u + 0x200000u) ? 0x51680000u : 0x4C580000u;
                char fn[40]; snprintf(fn, sizeof(fn), "ML/LOGS/X5NR_V%d.YUV", (int)sd[k]);
                FILE *g = fio_create(fn); if (g) { FIO_WriteFile(g, (void *)src, gp * 376u); FIO_CloseFile(g); }
            }
            if (nj * 1000u < 10u * ms) { x5nr_var = 0; x5at_ekas(t, sizeof(t)); x5at_put(t); x5at_ekdump("X3d NR zamrz"); l1stop = 3; break; }
        }
        x5nr_var = 0; msleep(500);
        snprintf(t, sizeof(t), "  X3L konec: var 0 | dyn %d bad %d rest %d\n", (int)x5nr_dyn_n, (int)x5nr_dyn_bad, (int)x5nr_rest); x5at_put(t);
        /* X5L1g: dump ZIVYCH tabulek Canonu (podstavec jasu: kde je cerna/ofset po Ashramu?) — C0F3D 0x7C4 | SUSAN 0xEF0 | BI 0x118 | LUT 0x1000 | Postpro 0x58 */
        if (fio_ok() && !RECORDING) {
            static const uint32_t tl[5] = { 0x7C4u, 0xEF0u, 0x118u, 0x1000u, 0x58u };
            FILE *g = fio_create("ML/LOGS/X5TAB.BIN");
            if (g) { for (int i = 0; i < 5; i++) { uint32_t a = x5nr_svj[i]; if (a >= 0x1000u && !(a & 3u)) FIO_WriteFile(g, (void *)a, tl[i]); } FIO_CloseFile(g); }
            snprintf(t, sizeof(t), "  X5TAB.BIN: C0F3D %x SUSAN %x BI %x LUT %x Postpro %x (delky 7C4 EF0 118 1000 58)\n", (unsigned)x5nr_svj[0], (unsigned)x5nr_svj[1], (unsigned)x5nr_svj[2], (unsigned)x5nr_svj[3], (unsigned)x5nr_svj[4]); x5at_put(t);
        }
        x5nr_tst = 0;   /* zpet trvale var 4 */
    }
    /* X5L1i: X2c 3288 (L1 1600 = rozteč 3200 B zarovnana) — LCD bez smyku? 3 s mereni + 4 LCD buffery + 4 s pro oko */
    if (x5at_x2c && !l1stop && x5at_suite == 1 && x5at_alive()) {   /* X5L1j: 3288 je ted X2b */
        x5at_put("KROK X2c w 3288 start (L1 1600, LCD zarovnane)\n"); x5at_osd("X5 autotest: X2c L1 1600 (3288) - divej se na displej", COLOR_GREEN1);
        int r = x5at_go(3288u);
        uint32_t j0 = x5j_all, t0 = (uint32_t)get_ms_clock(), sc[3], stl, qmx, ql;
        x5at_stw(3000u, sc, &stl, &qmx, &ql);
        uint32_t ms = (uint32_t)get_ms_clock() - t0, nj = x5j_all - j0;
        x5at_pxp(0x4C580000u, 3200u, 376u, 0u, 1600u, &mg, &n, &ym); x5at_pxp(0x51680000u, 3200u, 376u, 0u, 1600u, &mg2, &n2, &ym2);
        snprintf(t, sizeof(t), "  X2c prepnuti %d | %d ms joby %d (%d/s) | A magenta %d/%d jas %d B magenta %d/%d jas %d | 1A00C %x hdsz %x 1192C %x | stav1 %d stav3 %d\n",
                 r, (int)ms, (int)nj, (int)(nj * 1000u / (ms ? ms : 1u)), (int)mg, (int)n, (int)ym, (int)mg2, (int)n2, (int)ym2,
                 (unsigned)shamem_read(0xC0F1A00Cu), (unsigned)shamem_read(0xC0F04A10u), (unsigned)shamem_read(0xC0F1192Cu), (int)sc[0], (int)sc[1]); x5at_put(t);
        if (fio_ok() && !RECORDING) {
            static const uint32_t db[4] = { 0x47000000u, 0x470AF000u, 0x4715E000u, 0x4B546800u };
            for (int b = 0; b < 4; b++) { char fn[40]; snprintf(fn, sizeof(fn), "ML/LOGS/X5LCD8_%d.YUV", b); FILE *g = fio_create(fn); if (g) { FIO_WriteFile(g, (void *)db[b], 720u * 480u * 2u); FIO_CloseFile(g); } }
        }
        if (nj * 1000u < 10u * ms) { x5at_ekas(t, sizeof(t)); x5at_put(t); x5at_ekdump("X2c 3288 zamrz"); l1stop = 3; }
        else x5at_stw(4000u, sc, &stl, &qmx, &ql);
    }
    if (l1stop == 3) { x5at_put("STOP: develop zamrzl (NR serie / 3288) ⇒ NEPREPINAM dal. Vypnout fotak, karta do PC.\n"); if (!eek_ret) unpatch_memory(X5EV_ADDR);
                       x5at_osd("X5 STOP: NR serie zamrz - vypni fotak, karta do PC", COLOR_RED); x5at_end = (uint32_t)get_ms_clock();
                       if (!display_is_on()) display_on(); NotifyBox(15000, "X5 autotest STOP (NR serie)\nvypni fotak, karta do PC"); x5at_busy = 0; return; }
    if (l1stop) { x5at_put(l1stop == 2 ? "KONEC: 3287 OK, kontrola 3285 zamrzla (= predikce) ⇒ NEPREPINAM dal (restart LV by skoncil ERR70). Vypnout fotak, karta do PC.\n"
                                       : "STOP: develop z L1 1620 (3287) zamrzl ⇒ NEPREPINAM dal (restart LV by skoncil ERR70). Vypnout fotak, karta do PC.\n");
                  if (!eek_ret) unpatch_memory(X5EV_ADDR);
                  if (l1stop == 2) x5at_osd("X5 HOTOVO: 3287 OK, 3285 zamrzl - vypni, karta do PC", COLOR_GREEN1);
                  else x5at_osd("X5 STOP: L1 1620 zamrzl - vypni fotak, karta do PC", COLOR_RED);
                  x5at_end = (uint32_t)get_ms_clock();
                  if (!display_is_on()) display_on();   /* v3: crop_rec LV restart displej zhasl — at je stav videt */
                  NotifyBox(15000, l1stop == 2 ? "X5 autotest HOTOVO\n3287 OK, 3285 zamrzl (predikce)\nvypni fotak, karta do PC" : "X5 autotest STOP (L1 1620)\nvypni fotak, karta do PC"); x5at_busy = 0; return; }
    /* X3: V0b pasivni + AB + sonda detektoru */
    int det = 0;
    if (x5at_suite == 2 && x5at_alive()) {
        x5at_put("KROK X3 w 3282 start (pasivni + sonda)\n"); x5at_osd("X5 autotest V0b: X3 pasivni + sonda (3282)", COLOR_YELLOW);
        for (int k = 0; k < 6; k++) x5p_bin[k] = 0;
        x5p_n = 0; x5p_busy0 = 0;
        int r = x5at_go(3282u);
        uint32_t j0 = x5d_js, d0 = x5d_n; x5p_on = 1; msleep(4000); x5p_on = 0; msleep(100);
        x5at_edmac("X3 srovnani (nahodny okamzik)");
        uint32_t nj = x5d_js - j0, nd = x5d_n - d0, ok = x5p_bin[0] + x5p_bin[1] + x5p_bin[2] + x5p_bin[3];   /* do 2000 us (okno x5k 3 ms) */
        det = (r >= 0 && x5p_n >= 20u && ok * 10u >= x5p_n * 9u && x5p_busy0 * 10u < x5p_n) ? 1 : 0;
        snprintf(t, sizeof(t), "  X3 prepnuti %d | joby %d done %d | sonda n %d bezel %d | start do 250/500/1000/2000/4000 us: %d %d %d %d %d, nikdy %d | dtL %d..%d | detektor %s\n",
                 r, (int)nj, (int)nd, (int)x5p_n, (int)x5p_busy0, (int)x5p_bin[0], (int)x5p_bin[1], (int)x5p_bin[2], (int)x5p_bin[3], (int)x5p_bin[4], (int)x5p_bin[5],
                 (int)(x5d_dlmin == 0xFFFFFFFFu ? -1 : (int)x5d_dlmin), (int)x5d_dlmax, det ? "OK" : "NESPOLEHLIVY"); x5at_put(t);
        x5k_rty = det ? 1u : 0u;
        if (!det) x5at_put("  ⇒ X4/X5 BEZ opakovani kicku (1 kick, uspech = dokonceni prave); detektor jen informativne\n");
    }
    /* X4: odlozeny 1-shot, odstup od nejbezpecnejsiho; prvni selhani ⇒ STOP */
    static const uint32_t dl[5] = { 6000u, 3000u, 1500u, 700u, 300u };
    uint32_t dmin = 0; int stop = 0;
    if (x5at_suite == 2 && x5at_alive()) {
        x5k_need();
        x5at_put("KROK X4 w 3283 start (odlozeny 1-shot)\n"); x5at_osd("X5 autotest V0b: X4 odlozeny 2. job (3283)", COLOR_YELLOW);
        int r = x5at_go(3283u);
        snprintf(t, sizeof(t), "  X4 prepnuti %d\n", r); x5at_put(t);
        for (int k = 0; k < 5 && r >= 0 && x5at_alive(); k++) {
            uint32_t n20 = x5d_n2, rs0 = x5d_resc, ns0 = x5k_nost, rt0 = x5k_retry;
            snprintf(t, sizeof(t), "  D %d us: pokus\n", (int)dl[k]); x5at_put(t);
            x5k_delay = dl[k]; x5k_arm = 1;
            uint32_t tw0 = (uint32_t)get_ms_clock();
            while ((uint32_t)get_ms_clock() - tw0 < 800u && x5d_n2 == n20 && x5d_resc == rs0) msleep(20);
            int ok = (x5d_n2 > n20 && x5d_resc == rs0 && (!x5k_rty || x5k_nost == ns0));
            snprintf(t, sizeof(t), "  D %d us: %s | prava done %d strazce %d | start lat %d us pokusu %d (opak %d) | dtR %d us | arm %d\n", (int)dl[k], ok ? "OK" : "SELHALO",
                     (int)(x5d_n2 - n20), (int)(x5d_resc - rs0), (int)x5k_lat, (int)x5k_att, (int)(x5k_retry - rt0), (int)x5d_dr, (int)x5k_arm); x5at_put(t);
            if (!ok) { x5at_edmac("pri selhani"); x5at_ekas(t, sizeof(t)); x5at_put(t); x5at_ekdump("X4 V0b selhani"); stop = 1; break; }
            dmin = dl[k]; msleep(800);
        }
    }
    /* X5: odlozeny kick kazdy snimek s rezervou */
    if (x5at_suite == 2 && !stop && dmin && x5at_alive()) {
        uint32_t dd = dmin * 2u; if (dd < 1000u) dd = 1000u; if (dd > 6000u) dd = 6000u;
        x5k_delay = dd;
        snprintf(t, sizeof(t), "KROK X5 w 3284 D %d us start (2 joby/snimek)\n", (int)dd); x5at_put(t); x5at_osd("X5 autotest V0b: X5 2 joby/snimek (3284)", COLOR_YELLOW);
        int r = x5at_go(3284u);
        uint32_t j0 = x5d_js, d0 = x5d_n, r0 = x5d_n2, ns0 = x5k_nost, rt0 = x5k_retry, h0 = x5d_hang, rs0 = x5d_resc, t0 = (uint32_t)get_ms_clock();
        msleep(8000);
        uint32_t ms = (uint32_t)get_ms_clock() - t0, nj = x5d_js - j0;
        x5at_px(0x4C580000u, 0u, 3264u, &mg, &n, &ym); x5at_px(0x51680000u, 0u, 3264u, &mg2, &n2, &ym2);
        int ok = (r >= 0 && nj * 1000u >= 20u * ms && x5d_n2 - r0 + 2u >= nj && (!x5k_rty || x5k_nost == ns0) && x5d_hang == h0 && x5d_resc == rs0 && mg == 0u && mg2 == 0u && ym > 8u && ym2 > 8u);
        snprintf(t, sizeof(t), "  X5 prepnuti %d | %d ms joby %d (%d/s) done %d prava %d | nestart %d opak %d visi %d strazce %d | lat max %d us dtL %d dtR %d..%d | A magenta %d jas %d B magenta %d jas %d | %s\n",
                 r, (int)ms, (int)nj, (int)(nj * 1000u / (ms ? ms : 1u)), (int)(x5d_n - d0), (int)(x5d_n2 - r0), (int)(x5k_nost - ns0), (int)(x5k_retry - rt0), (int)(x5d_hang - h0),
                 (int)(x5d_resc - rs0), (int)x5k_latmax, (int)x5d_dl, (int)(x5d_drmin == 0xFFFFFFFFu ? -1 : (int)x5d_drmin), (int)x5d_drmax, (int)mg, (int)ym, (int)mg2, (int)ym2, ok ? "OK" : "CHYBA"); x5at_put(t);
        if ((x5k_rty && x5k_nost != ns0) || x5d_resc != rs0 || x5d_hang != h0) stop = 1;
    }
    if (stop) { x5at_put("STOP: selhani druheho jobu ⇒ NEPREPINAM (restart LV by skoncil ERR70). Vypnout fotak (pripadne baterka), karta do PC.\n");
                x5at_osd("X5 autotest: STOP (V0b) - vypni fotak, karta do PC", COLOR_RED); }
    if (!stop && x5a1_stopf) { stop = 1; x5at_put("STOP (a1): LV se po kroku a1 nevratilo ⇒ NEPREPINAM. Vypnout fotak (dioda ⇒ baterka az po 30-60 s), karta do PC.\n");
                x5at_osd("X5 autotest: STOP (a1) - vypni fotak, karta do PC", COLOR_RED); }
    if (stop) { if (!display_is_on()) display_on(); NotifyBox(15000, "X5 autotest STOP\nvypni fotak, karta do PC"); }
    else if (x5at_alive()) { x5at_put("KROK X6 native start\n"); x5at_osd("X5 autotest: navrat native", COLOR_YELLOW); int r = x5at_go(0u); snprintf(t, sizeof(t), "  X6 prepnuti %d | KONEC\n", r); x5at_put(t);
                             if (&crop_x5_cm && x5at_cm0 >= 0 && x5at_cm0 != 3 && x5at_alive()) { crop_x5_cm(x5at_cm0); snprintf(t, sizeof(t), "  puvodni Crop mood %d vracen\n", x5at_cm0); x5at_put(t); }
                             else if (&crop_x5_test_end && x5at_alive()) { int re = crop_x5_test_end(); snprintf(t, sizeof(t), "  FX168 preset uzivatele vracen (crop_x5_test_end %d, sada %d)\n", re, (int)x5_act()); x5at_put(t); }
                             NotifyBox(10000, "X5 autotest HOTOVO\nkarta do PC: ML/LOGS/X5TSUM.TXT");
                             x5at_osd("X5 autotest: HOTOVO - karta do PC (X5TSUM.TXT)", COLOR_GREEN1); }
    x5at_fin();   /* FX154 */
    x5at_end = (uint32_t)get_ms_clock();
    if (!eek_ret) unpatch_memory(X5EV_ADDR);   /* P0 jen po dobu testeru */
    x5at_busy = 0;
}
/* FX168 I1: 1 radek stavu na LV sezeni v 3.3K x5 (BOOTFIX, 3 s po startu sezeni; max 20 na zapnuti) — boot test „3.3K full“ (R6 I1): sada, okno, L1, alloc/s.
 * Jen cteni + 1 append pres fio_append (fio_ok, DBG_LOG; po vypinaci ani za REC nic). */
static uint32_t x5ss_t = 0, x5ss_st = 0, x5ss_n = 0, x5ss_a0 = 0;
static void x5_sess_log(uint32_t now)
{
    int on = lv && !LV_PAUSED && !RECORDING && !fx_pwr_ev && &crop_preset_index && (crop_preset_index == 3 || crop_preset_index == 5) && lv_dispsize == 5;   /* CZ1: + 3.5K */
    if (!on) { x5ss_t = 0; x5ss_st = 0; return; }
    if (x5ss_st >= 3u || x5ss_n >= 20u) return;
    if (!x5ss_t) { x5ss_t = now ? now : 1u; x5ss_st = 1; return; }
    uint32_t S = MEM(0x25E50u), al = (S >= 0x1000u && S < 0x40000000u && !(S & 3u)) ? MEM(S + 0xCCu) : 0u;
    if (x5ss_st == 1u && now - x5ss_t >= 2000u) { x5ss_a0 = al; x5ss_st = 2; return; }
    if (x5ss_st != 2u || now - x5ss_t < 3000u) return;
    x5ss_st = 3; x5ss_n++;
    if (!fio_ok()) return;   /* FX193 */
    FILE *f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT"); if (!f) return;
    static char b[400]; int n = snprintf(b, sizeof(b), "t=%d FX168 X5 sezeni %d (%s): x5_act %d crop_x5_w %d req %d x5t_w %d | okno 383D4 %x 383DC %x a1win %d hy1 %d | SSLT vyska subst %d | L1 n1 %d skip %d | alloc %d/s | 6804 %x\n",
                         (int)now, (int)x5ss_n, LVFIX_BUILD, (int)x5_act(), &crop_x5_w ? crop_x5_w : -1, &crop_x5_w_req ? crop_x5_w_req : -1, (int)x5t_w,
                         (unsigned)shamem_read(0xC0F383D4u), (unsigned)shamem_read(0xC0F383DCu), &crop_x5_a1win ? crop_x5_a1win : -1, &crop_x5_hy1 ? crop_x5_hy1 : -1, (int)x5hh_sl,
                         &crop_edo_n1 ? crop_edo_n1 : -1, &crop_edo_skip ? crop_edo_skip : -1, (int)(al - x5ss_a0), (unsigned)shamem_read(0xC0F06804u));
    if (n > (int)sizeof(b) - 1) n = (int)sizeof(b) - 1;   /* FX196: static 400 + orez */
    if (n > 0) FIO_WriteFile(f, b, (size_t)n);
    {   uint32_t c2 = MEM(0x2D30Cu), hy = (c2 >= 0x1000u && c2 < 0x20000000u && !(c2 & 3u)) ? MEM(c2 + 0xACu) : 0xFFFFu;   /* FX193: ramovani = zaznam (predikce README) */
        n = snprintf(b, sizeof(b), "t=%d FX193 RAMOVANI sada %d zaznam %x (apl %x, te2 %x) out %d/%d hist y1 %d | LCD 11930 %x 11934 %x 112C8 %x 11308 %x 118B0 %x | mlv_lite %dx%d @ %d,%d | tab %d miss %d\n",
                     (int)now, (int)x5t_w, &crop_x5_rec_req ? (unsigned)crop_x5_rec_req : 0u, &crop_x5_rec ? (unsigned)crop_x5_rec : 0u, (unsigned)x5t_rec, (int)x5t_out, (int)x5_out_eff(), (int)hy,
                     (unsigned)shamem_read(0xC0F11930u), (unsigned)shamem_read(0xC0F11934u), (unsigned)shamem_read(0xC0F112C8u), (unsigned)shamem_read(0xC0F11308u), (unsigned)shamem_read(0xC0F118B0u),
                     &mlvl_rx ? mlvl_rx : -1, &mlvl_ry ? mlvl_ry : -1, &mlvl_sx ? mlvl_sx : -1, &mlvl_sy ? mlvl_sy : -1, (int)x5rc_n, (int)x5rc_miss);
        n = (n > (int)sizeof(b) - 1) ? (int)sizeof(b) - 1 : n; if (n > 0) FIO_WriteFile(f, b, (size_t)n); }
    FIO_CloseFile(f);
}
static void a1a_tick(uint32_t now);   /* FX170 I2: automat a1 (definice u enginu a1e_*) */
static void x5at_tick(void)   /* rl_task (m0_tick) */
{
    a1a_tick((uint32_t)get_ms_clock());   /* FX170 */
    x5_sess_log((uint32_t)get_ms_clock());   /* FX168 */
    {   /* X5AT v2: stav na displeji (jako lvtest/serie) — za behu a 60 s po konci */
        uint32_t now = (uint32_t)get_ms_clock();
        if ((x5at_busy || (x5at_end && now - x5at_end < 60000u)) && x5at_st[0] && lv && !gui_menu_shown() && !fx_pwr_ev && display_is_on())
            bmp_printf(FONT(FONT_MED, x5at_col ? x5at_col : COLOR_YELLOW, COLOR_BLACK), 10, 40, "%s  %d s ", x5at_st, (int)((now - x5at_t0) / 1000u));
    }
    if (!x5at_boot_done && lv && fio_ok() && !fx_pwr_ev) x5at_boot();   /* X5AT autostart */
    if (x5at_auto && !x5at_busy && &crop_x5_test && &crop_x5_cm && !fx_pwr_ev) {
        uint32_t now = (uint32_t)get_ms_clock(); char t[80];
        if (!lv || LV_PAUSED || RECORDING || gui_menu_shown() || !is_movie_mode()) { x5at_ok_since = 0; return; }
        if (!x5at_ok_since) { x5at_ok_since = now ? now : 1u; x5at_t0 = now; }
        if (now - x5at_ok_since < 5000u) {
            snprintf(t, sizeof(t), "X5 autotest %s: start za %d s (nesahat)", x5at_auto == 1 ? "L1" : "V0b", (int)((5000u - (now - x5at_ok_since)) / 1000u) + 1); x5at_osd(t, COLOR_YELLOW);
            if (display_is_on() && !gui_menu_shown()) bmp_printf(FONT(FONT_MED, COLOR_YELLOW, COLOR_BLACK), 10, 40, "%s ", x5at_st);
            return;
        }
        x5at_suite = x5at_auto; x5at_auto = 0; x5at_busy = 1;
        task_create("lvfix_x5at", 0x1e, 0x1000, x5at_task, 0);
        return;
    }
    if (!&crop_x5_autotest || !crop_x5_autotest || x5at_busy || !&crop_x5_test) return;
    if (!lv || LV_PAUSED || RECORDING || gui_menu_shown() || fx_pwr_ev) return;
    x5at_suite = (crop_x5_autotest == 2) ? 2u : 1u; crop_x5_autotest = 0; x5at_busy = 1;
    task_create("lvfix_x5at", 0x1e, 0x1000, x5at_task, 0);
}
static void x5_job_hook(uint32_t *regs, uint32_t *stack, uint32_t pc)
{
    (void)stack; (void)pc;
    const x5w_t *e = x5w_find(x5_act());
    uint32_t *job = (uint32_t *)regs[1];
    if (x5d_inner) return;   /* X5T15: nas 2. start (prava) — nic neposouvat */
    x5j_all++;   /* X5L1: develop joby Canonu (fps testeru) */
    if (x5p0_req && (uint32_t)job >= 0x1000u && !((uint32_t)job & 3u)) { for (int k = 0; k < 21; k++) x5p0_job[k] = job[k]; x5p0_h = regs[0]; x5p0_req = 0; x5p0_got++; }   /* X5L1u P0 */
    x5nr_job_set(job, (e && e->l1b && !RECORDING) ? (x5nr_tst ? (int)x5nr_var : 4) : 0);   /* X5L1e/g: L1 rezim = stred chroma (var 4), tester muze prepnout; jinak navrat */
    { int vb = (e && e->tile >= 12u) ? 1 : 0;   /* X5T15: matice jen ve V0b, jinak vratit ROM */
      if (vb || x5d_inst != x5d_uninst) x5d_install(vb);
      if (vb) { if (e->w != x5d_mode) { x5d_mode = e->w; x5d_js = 0; x5d_shot = 0; x5d_trk = 0; x5d_tl_n = 0; }   /* X5T16: nova aktivace */
                if (x5d_trk) { x5d_ev(8u, MEM(X5D_EK + 0x38u)); x5d_trk--; }
                if (x5d_pass) { x5d_hang++; }
                x5d_pass = 0; x5d_job = job; x5d_h = regs[0]; x5d_t0 = (uint32_t)get_us_clock(); x5d_js++;
                if (x5p_on && e->tile == 12u) { x5p_a0 = MEM(X5K_E8); if (MEM(X5K_E0) & 1u) x5p_busy0++; x5p_i = 0; x5p_got = 0; x5p_n++; SetHPTimerAfterNow(x5p_d[0], x5p_cb, x5p_cb, 0); }   /* X5AT sonda */
                return; } }
    if (e && e->at) { if (e->at == 1u && !a1t_mode && x5_cur_t <= 1u && a1t_en && x5cp_alive) x5cp_kick(); return; }   /* FX185: O4 (at 2) kopiruje z e2_hook_in */   /* FX173: pozdni kopie jen v rezimu 0 */   /* FX172 a1T: job beze zmeny; develop k-1 hotov ⇒ kopie nezapisovane pulky do bufferu k */
    if (e && e->tile == 10u) return;   /* X5T14 V0a L: job beze zmeny (cte levych 1984 px plne pyramidy) */
    if (e && e->tile >= 6u && e->tile <= 9u) { if (e->tile == 6u) x5_fc++; if (e->tile == 9u) x5cp_kick(); return; }   /* X5T8b: hodiny strídani (1 develop job = 1 snimek); X5T9: job beze zmeny */
    if (!e || !e->tile || e->tile == 5u || (uint32_t)job < 0x1000u || ((uint32_t)job & 3u)) return;   /* X5T8: tile 5 = okno, job beze zmeny */
    x5j_n++;
    for (int k = 0; k < 7; k++) if (x5j_off[k] && job[k] == x5j_wr[k]) { job[k] = x5j_org[k]; x5j_undo++; }   /* neobnoveny job ⇒ vratit */
    int right = (e->tile == 1 || e->tile == 4 || e->tile == 11) ? 1 : (e->tile == 3) ? 0 : (((job[0] & 0x0FFFFFFFu) >= 0x10000000u) ? 1 : 0);
    for (int k = 0; k < 7; k++) {
        if (!x5j_off[k] || (e->tile == 4 && k != 6) || (e->tile == 11 && k == 6)) continue;   /* X5T7b: tile 4 = jen vystup (k 6); X5T14: tile 11 vystup pres AW, ne job+0x18 (FX113) */
        if (right) { x5j_org[k] = job[k]; job[k] = x5j_org[k] + x5j_off[k]; x5j_wr[k] = job[k]; }
        else x5j_wr[k] = 0xFFFFFFFFu;
    }
    if (right) x5j_r++; else x5j_l++;
    x5j_j0 = job[0]; x5j_j6 = job[6];
    if (regs[0] >= 0x1000u && !(regs[0] & 3u)) x5j_h85 = MEM(regs[0] + 0x85u * 4u);
}
static void x5_job_hook_w(uint32_t *regs, uint32_t *stack, uint32_t pc) { if (fx_pwr_ev) return; x5_job_hook(regs, stack, pc); }

static volatile int      sslt_ret     = -1;
static volatile uint32_t sslt_hits    = 0;
static volatile uint32_t sslt_applied = 0;
static volatile uint32_t sslt_nat     = 0;

/* ===== R002 — POSUN OKNA NAHLEDU DOLU =======================================
 * R001 zvedl `C0F38024` (velikost) na 1477 a obraz se NEZMENIL. Duvod:
 * `C0F383D4 = (y1<<16)|x1` a `C0F383DC = (y2<<16)|x2` jsou ROHY okna na RAW
 * bufferu (Bilal je pouziva v `center_canon_preview`, ř. 3749-3750), a ty
 * zustaly nativni: y1=29, y2=1317 => okno se nepohnulo, jen se prekreslila
 * deklarovana velikost.
 *
 * Nativne (zmereno na cistem baseline):
 *     383D4 = 0x001D0020  -> y1 = 29,   x1 = 32
 *     383DC = 0x05250207  -> y2 = 1317, x2 = 519      (vyska okna 1288 radku)
 * Senzor v 1x3 dava 2402 radku ⇒ dolu je misto az do ~y2 = 2402.
 *
 * Tenhle test okno POSUNE o +800 radku, vyska zustava stejna:
 *     y1 = 829, y2 = 2117
 * PREDIKCE: nahled ukaze scenu o ~800 radku niz — tedy spodek, ktery jsme
 * nikdy nevideli. Musi to byt na prvni pohled videt. Vyska se nemeni, takze
 * zadny preteceni bufferu necekam a obraz ma dal tect.
 * ============================================================================ */
#define ENGIO_HOOK_ADDR 0xFF290C80
#define ENGIO_HOOK_ORIG 0xE5801000       /* str r1,[r0,#0x0] */

static volatile int      lst_ret  = -1;
static volatile uint32_t lst_hits = 0, lst_seen = 0, lst_subs = 0, lst_skip = 0, lst_nat = 0;

static volatile int      engio_ret  = -1;
static volatile uint32_t pan_seen   = 0;
static volatile uint32_t pan_subs   = 0;
static volatile uint32_t pan_nat_d4 = 0;
static volatile uint32_t pan_nat_dc = 0;
static volatile uint32_t prod_seen = 0, prod_subs = 0, prod_rev = 0, prod_nat = 0;
static volatile uint32_t plane_subs = 0, plane_rev = 0;
static volatile uint32_t p37_seen = 0, p37_last = 0, p37_ca = 0;
static volatile uint32_t f37_n = 0;              /* R028: cela rodina C0F37xxx */
static volatile uint32_t ed9_nat = 0, ed9_subs = 0, ed9_rev = 0;

/* ===== R014 — CELY DESKRIPTOR EDMAC#9, PASIVNE =============================
 * Kodovani nalezeno v ML `src/edmac.c` (`edmac_get_info`):
 *     base+0x0C = (yn<<16)|xn      base+0x10 = (yb<<16)|xb   <- "Size B"
 *     base+0x14 = (ya<<16)|xa      base+0x18 = off1b
 *     base+0x1C = off2b            base+0x20 = off1a
 *     base+0x24 = off2a            base+0x28 = off3
 * a `base(kanal) = {0xC0F04000,0xC0F26000,0xC0F30000}[ch>>4] + ((ch&0xF)<<8)`
 *   ⇒ kanal 9 = 0xC0F04900, kanal 24 (0x18) = 0xC0F04800.
 *
 * ⚠️ `C0F04910` NENI hlavni velikost — je to blok B (`yb`/`xb`). Bilaluv komentar
 * „Size B" to rika presne. Zapsat tam 1477 misto nativnich 159 byl 9x nesmysl
 * a shodilo to stavovy struct na nuly (R012).
 * Tenhle blok jen CTE cely deskriptor, aby se dalo urcit, ktere pole nese vysku
 * a jaka hodnota tam patri. Zadny zapis. */

static volatile uint32_t gen_hits, sel_hits;
static volatile uint32_t dg_poll_n = 0, dg_poll_first = 0, dg_poll_last = 0;
static volatile uint32_t dg_h_n = 0;
static volatile uint32_t dg_hda_chg = 0, dg_hda_last = 0, dg_hda_ms = 0;
static volatile uint32_t dg_hda_burst = 0, dg_hda_b_ms = 0;
 
static volatile uint32_t dg_rot_n = 0;
static volatile uint32_t dg_sb_n = 0;

 
static volatile uint32_t dg_ev_n = 0;

/* B1315 — vytazeno z `dg_tick`, aby sla sonda spustit i mimo poll:
 * po zapisu sady potrebujeme vzorky po 500 ms, ne az za dalsich 5 s. */

/* ===== B1291 — CELA PREVIEW SADA NARAZ ====================================
 * Sonda B1290 zmerila NASI vlastni tabulku offsetu (prosla vlastni kontrolou:
 * `C0F3B054` vyslo `dV=+6 dH=+7` = Bilaluv vzorec presne).
 * ⇒ [[reference_5d3_preview_sada_zmerena_2026_08_31]]
 *
 * Kazdy registr = `(Preview_V + dV) << 16 | (Preview_H + dH  |  Preview_H/4 + dH4)`.
 * Nativ: `Preview_V = 1273`, `Preview_H = 1904`.
 *
 * ⚠️ CO NEVIM (a proto nepisu rovnou 2339):
 * Je tahle sada VSTUPNI geometrii nahledove cesty (tak ji pouziva Bilal — u nej
 * `Preview_V` = vyska RAW), nebo VYSTUPNI (u nas je nativne 1273 = develop out − 1)?
 * Proto `+27` radku: dost na jednoznacny vysledek, malo na katastrofu.
 *   - okno se zvetsi a dole bude cerny pruh ⇒ sada je NASE a nezavisla na develop
 *     dodavce ⇒ boj se presouva na to, cim ji naplnit
 *   - ERR70 / freeze ⇒ sada je svazana s develop vystupem
 *
 * ⛔ `C0F383DC` a `C0F38024` (`dV=+44`) do sady ZAMERNE NEDAVAM — nesou hodnotu
 * `0x5250207` = **1317 = dodavka radku**, ne geometrii okna. Dopocitat je stejnym
 * vzorcem by byla dnesni chyba v jinem kabate.
 * ⛔ Registry se `lo` konstantnim (`=1792`, `=2`, `=0`) taky ne — u nich neni
 * jasne, jestli `lo` na V zavisi. Sada je proto ZAMERNE uzsi nez vsechno zmerene. */
#define PVS_V    1280u          /* B1321: nejmensi smysluplny krok (+7 nad nativ).
                                 * Cilem behu NENI videt efekt, ale zjistit, jestli
                                 * substituce v init okne SEDNE a obraz PREZIJE.
                                 * Az to projde, zvednout. (Drive 1600 — B1298: +327 nad nativ 1273.
                                 * B1297 dokazal, ze CELA sada (18/18) drzi
                                 * vcetne kompozitoru a LV u toho zije.
                                 * Podle Bilalovych komentaru je nahled OKNO
                                 * DO RAW BUFFERU („center/shift preview on RAW
                                 * buffer") ⇒ vetsi `Preview_V` by melo znamenat
                                 * cist z RAW VIC RADKU. +27 bylo na dukaz malo,
                                 * +327 je videt na prvni pohled. */
#define PVS_N    20   /* B1320: +C0F3ABE0 +C0F3AC14 (sonda B1319) */

static volatile uint32_t pvs_v_cur = PVS_V;
static volatile uint32_t pvs_blk_seen = 0, pvs_blk_sub = 0;
static volatile uint32_t pvs_sub_n = 0;
static volatile uint32_t pvs_sgl_seen = 0, pvs_sgl_sub = 0;
static volatile uint32_t pvs_late_done = 0, pvs_late_n = 0;

static volatile uint32_t pvs_ra_try = 0, pvs_ra_land = 0, pvs_ra_rev = 0;
static volatile int pvs_ra_burst_done = 0;

/* B1318 BUG z B1317: guard `!= pvs_tab[i][4]` (piš jen registr, který má ještě
 * NATIVNÍ hodnotu) je správný pro JEDNORÁZOVÝ zápis, ale zabíjí schodiště —
 * po kroku 1 už žádný registr nativní není ⇒ kroky 2..8 postaví k=0, `pvs_late_n=0`
 * a `engio_write` se vůbec nezavolá. B1317 tedy fakticky změřilo jen krok 1.
 * ⇒ `only_native=0` guard vypne (schodiště přepisuje vlastní předchozí hodnotu). */

 
  /* B1318: +1 = baseline (v=0) */ static volatile uint32_t pvs_st_n = 0;

/* B1318 — zivost tehoz bufferu ve dvou okamzicich (jedine platne mereni,
 * [[feedback_liveness_jen_ze_stejneho_bufferu]]). Vraci 1 = zije. */

 
static volatile uint32_t pvs_slow_n = 0;

/* B1320 — sledovani POMALE smrti po schodisti: 8 vzorku po ~3 s (~24 s).
 * Log `SLOW <cas> zije|ZAMRZLO`; prvni `ZAMRZLO` rika, ZA JAK DLOUHO po zapisu
 * obraz umrel. Bez toho by se pomala smrt (B1317: az ve 20,7 s) jevila jako
 * „schodiste proslo, vse zije". */

static volatile uint32_t pvs_fam_edo = 0, pvs_fam_eng = 0;
static volatile uint32_t pvs_subs = 0;
static volatile uint32_t pvs_seen[PVS_N], pvs_hit[PVS_N];

/* ===== R061 — ADRESA RAM PREDLOHY EDMAC#9 ==================================
 * R060 zmerilo, ze `ch9 mm` = same NULY, pritom `MEM()` je v `src/mem.h` (r.81)
 * OBYCEJNE `*(volatile uint32_t*)` — shadow dela az `MEMX()`. ⇒ cteni BYLO
 * prime a deskriptor EDMAC se z CPU proste NECTE (write-only).
 * ⇒ [[feedback_MEM_makro_na_C0F_je_shadow]] je pro `MEM` NEPRAVDA, opravit.
 *
 * Cestu ukazuje Bilal: jeho `EDMAC_9_Vertical_1/2` NEJSOU registry, ale
 * **adresy v ICU RAM** (EOSM 0x5976C/0x5979C, 700D 0x3E120/0x3E150,
 * 100D 0x77170/0x771A0) — vzdy DVOJICE po 0x30 = dvojity buffer predlohy.
 * Pise do predlohy, ne do registru — tentyz princip, ktery jako jediny
 * u nas kdy zabral (te2 cache, [[project_R044_PRULOM_cache_je_paka]]).
 *
 * A my tu adresu uz DRZIME V RUCE a jen ji nelogovali: `edo_hook` dostava
 * `regs[1]` = ukazatel na osmislovni buffer, ktery `EngDrvOuts` sype do
 * `C0F0490C`. Tenhle blok ho jen ZAPISE do logu, spolu s casem a `dispsize`,
 * aby se poznalo, ktery ze ctyr zapisu patri 1x3 X1. PASIVNE. */
static volatile uint32_t ed9r_n = 0;
/* okoli prvni predlohy: -0x10 .. +0x30 (aby byla videt i pripadna dvojice) */
static volatile uint32_t ed9_env_rev = 0;   /* kolikrat se predloha za behu zmenila */
static volatile int ed9_env_cap = 0;

static volatile uint32_t e9v_s = 0, e9v_pre = 0, e9v_post = 0, e9v_skip = 0;

#define EDO_HOOK_ADDR 0xFF290DA4
#define EDO_HOOK_ORIG 0xE92D47FC

static volatile int      edo_ret  = -1;
static volatile uint32_t edo_hits = 0, edo_ch9 = 0;

static volatile uint32_t edo_pla = 0, edo_plb = 0;
static volatile uint32_t blk_n = 0;

/* ══ R031: LOV NA C0F115xx — kdo v X1 zapisuje instanci C0F11548 ═════════════
 * R030 dokazal, ze FUN_ff68b91c se v X1 NEVOLA (hits=0), ale hodnota
 * 1154c=0x027D0280 v shadow JE ⇒ musela projit jednou ze dvou cest:
 *   ROV = engio_write pair-list (0xFF290F9C)  ... 12270 volani/beh
 *   EDO = EngDrvOuts blokovy zapis (0xFF290DA4) ... 7887 volani/beh
 * Filtrujeme obe na C0F115xx. Pasivni. */
static volatile uint32_t i15_n = 0;                      /* blokovy zapis */
static volatile uint32_t l15_n = 0;                      /* pair-list */

/* ══ R053: KDO JESTE PISE C0F04A08 ═════════════════════════════════════════
 * R052: `SetEDmac` substituci adresy provedl (`subs=4`) a nase adresa do registru
 * DORAZILA (t=4896 `hdadr=4801000`), ale pak se vratila na Canonovu a uz tam
 * zustala — prestoze vsechna dalsi volani `ch10` substituujeme.
 * ⇒ `SetEDmac` NENI jediny zapisovac. Sedi to i na R047, kde se adresa stridala
 *   mnohem casteji, nez kolik bylo volani `ch10`.
 * Filtr davame do VSECH TRI engio cest naraz — presne tak se za jedno kolo
 * rozhodlo u `C0F115xx` (L15/I15/S15). */
/* dopredne deklarace — `engio_hook` je v souboru driv nez definice techto
 * promennych (HDBUF vypadl z podminky, protoze `hd_addr != 0` uz znamena,
 * ze alokace probehla a paka je zapnuta) */
static volatile uint32_t hdb2_pre = 0, hdb2_a10 = 0, a10_seen = 0;   /* B1368/B1369 */
static volatile uint32_t te2_n;
/* R059: TimerB substituce — nativ se ZACHYTI v pollu (2599, ne 2600 — nehadat),
 * a substituuje se v okamziku, kdy hodnotu pise Canon/crop_rec. */
static volatile uint32_t fx_sub = 0, fx_lsub = 0;

static volatile uint32_t a08_sub = 0, a10_sub = 0;

/* ══ B1427 — LESRSZ instance 1: vstup 1274 -> 2340, pomer 637/640 -> 637/1170 ══
 * PROC TEPRVE TED: oktet `11548..11564` je na dead-listu z B1352 („drzi a presto
 * mrzne") — jenze tehdy byl PRODUCENT na 1274 a zapis 2340 delal sadu NEkoherentni.
 * Po B1426 je producent MERENE na 2340 (`hdsz=9240ee0`, `11394=923076f`,
 * EDMAC ch 0x0A/0x13/0x02 = 2340) a chybi uz jen tenhle clanek ⇒ je to NOVA bunka
 * matice, ne opakovani. Hodnoty NEJSOU vymyslene: Canon je sam nasazuje v 69 bezich
 * korpusu (`1155C=0x0923076F` + `1154C=0x027D0492` = 637/1170 -> 2340*637/1170 = 1274).
 * Substituce je SYNCHRONNI na engio chokepointu (blokovy zapis 8 slov na C0F11548),
 * tedy Bilaluv mechanismus, ne asynchronni prepis MMIO.
 * Slovo 1 = C0F1154C (pomer), slovo 5 = C0F1155C = ((V-1)<<16)|(H-1)
 * ⇒ [[reference_c0f1155c_writer_chain_2026_08_25]],
 *   [[project_1155C_2340_JE_NATIVNI_v_69_behech_2026_09_19]] */
#define LSZ_RUN_INIT 0   /* B1428: VYP natvrdo. B1427 zmeril `# LSZ seen=0` pri
                          * `EDO hits=16243` ⇒ blokovy zapis oktetu C0F11548 NEJDE
                          * pres EngDrvOuts, substituce by byla no-op. Nezapinat,
                          * dokud se nenajde skutecny zapisovac.
                          * ⇒ [[project_B1427_DUMP_ROZHODL_produkce_konci_na_1274_2026_09_19]] */
static volatile uint32_t __attribute__((used, section(".data"))) lsz_run = LSZ_RUN_INIT;
static volatile uint32_t lsz_seen=0, lsz_sub=0, lsz_pre5=0, lsz_post5=0,
                         lsz_pre1=0, lsz_post1=0, lsz_t=0;

static void edo_fast(uint32_t *regs);   /* B1507: definice az za rov_fast */
static void edo_hook_b(uint32_t *regs, uint32_t *stack, uint32_t pc)
{
    if (!lvfix_on) return;   /* LVFIX3 prepinac */
    if (RECORDING) return;   /* MOD69: za REC 0 substituci (MOD63/64 edo_fsub 0) — jako engio MOD68 */
    edo_fast(regs); return;
}

/* ===== R028 — KDO PISE ROVINU: SNIFFER PAIR-LISTU =========================
 * Dekompilace `LVx1_StartPreproPath` (0xFF49175C, 2026-08-28) ukazala, ze
 * per-snimkova prestavba rovinu NEPISE — sype jen stineni (`C0F37AE4/AF0/AFC/B08`)
 * a Hivshd/DEFM. ⇒ [[reference_startprepropath_nesaha_na_rovinu_2026_08_28]]
 *
 * A merenim uz vime, ze rovina nechodi ani jednou z cest, ktere hlidame:
 *     beh pt028141839:  P37 seen=0   (single write, `_EngDrvOut` 0xFF290C80)
 *                       PLA n=0 PLB n=0  (blok, `EngDrvOuts` 0xFF290DA4)
 * pritom oba hooky prokazatelne strili (`pan_seen=8`, `edo_hits=11482`).
 * ⇒ Zbyva treti cesta: PAIR-LIST pres `engio_write` 0xFF290F98 — presne format,
 *   v jakem ty listy v ROM lezi (`c0f37a6c 00000002 c0f37a70 05250207 ...`).
 *
 * Na 0xFF290F98 sahat NESMIME (kolize s hookem `crop_rec`, R006 => dva behy
 * zustaly ve 3x3). Reseni: hooknout NASLEDUJICI instrukci.
 *     ff290f98: e51fc15c  ldr ip,[pc,#-0x15c]
 *     ff290f9c: e8900006  ldm r0,{r1,r2}      <- r0 je porad pair list
 * Na `+4` tedy jeste plati r0 = seznam a `LR` = volajici (zadne BL mezitim).
 * Instrukce neni PC-relativni, takze je bezpecne ji presunout do trampoliny.
 * crop_rec si nechava F98, my bereme F9C — zadna kolize, obe se provedou.
 *
 * `rov_hits` pocita VSECHNY commity, aby nula u `rov_seen` byla dukaz, ne ticho
 * ⇒ [[feedback_diagnostika_vlastni_kanal]]. Cely hook je jen cteni. */
/* ═══ B1229 — DEKLARACE BILALOVYM ZPUSOBEM: SUBSTITUCE, NE ZAPIS ══════════
 * B1228-A: te2 radky samy nemrznou, **mrzne deklarace** (`engio_write(t4_edmac)`
 * + `engio_write(t4_prod)` z pollu) ⇒ [[project_B1228A_mrzne_DEKLARACE_ne_te2_2026_08_30]].
 *
 * Bilaluv `crop_rec.c` to dela jinak — a jeho vlastnimi slovy:
 *   „EDMAC_24_Redirect is required BEFORE increasing 0xC0F08184 value,
 *    otherwise RAW data would be corrupted"
 *   `switch (reg) { case 0xC0F08184: return (RAW_V - 1) + Preview_V_Recover; }`
 * Tedy: **substituce v okamziku Canonova zapisu** (navratovou hodnotou v hooku),
 * a **redirect MUSI platit driv** nez se zvedne `08184`.
 *
 * ROM 5D3 to potvrzuje: `LVx1_StartPreproPath` (0xFF491720) vola `SetEDmac(0x18,…)`
 * **vickrat** (Hiv H1st / H2nd) se ctvrtym argumentem `0x40000000` — tentyz marker,
 * na ktery ceka Bilal. Jednorazovy zapis z pollu proto nutne trefi spatny pruchod.
 *
 * Hodnota se NEHARDKODUJE: `RAW_V` se cte z `C0F06804` (hi16) a pouziva se
 * Bilalova formule `(RAW_V - 1) + PREVIEW_RECOVER`. Na 5D3 je v 1x3
 * `RAW_V = 0x962 = 2402` ⇒ zaklad 2401.
 * ⚠️ `PREVIEW_RECOVER` je u nej ciste trial-and-error (171/284/22/820) a je to
 * DRUHA promenna — tohle kolo jede na **0**, at je zmena mechanismu izolovana.
 *
 * Substituce se zkousi na VSECH TRECH cestach (single engio, pair-list, SetEDmac)
 * a kazda ma vlastni citac ⇒ z logu se pozna, kterou Canon opravdu pouziva. */
/* B1429 — hradlo RUNTIME, ne `#define`: pri `#define` se meni codegen napric
 * modulem a dvojce se pak nelisi 1 bajtem
 * ⇒ [[feedback_hradlo_pres_define_meni_codegen]]. Nazev makra zustava, vsech
 * 8 pouziti je v `if`/printf, zadne `#if`. */
/* ══ MASTER HRADLO CELE SADY (B1436) ═══════════════════════════════════════
 * Ridi te2 zapis, develop V I otevreni ingestu (E24). Musi byt deklarovane
 * DRIV nez prvni pouziti `E24_ON` (ř. ~1062), jinak se to neprelozi. */
#define TE2R_RUN_INIT 1 /* B1493 zpet */   /* B1460: ZAP — ale te2 radek se pise JEN PRED initem (TE2_PREINIT), ne za behu */
static volatile uint32_t te2p_n = 0, te2p_rows = 0, te2p_t = 0;
static volatile uint32_t __attribute__((used, section(".data"))) te2r_run = TE2R_RUN_INIT;

#define E24_RUN_INIT 1   /* B1436: ZAP — posledni chybejici clanek.
                          * B1435 zmeril: capture ch 0x04 = 2399, prepro ch 0x17
                          * cte 2339, ale ch 0x16 (= C0F08184) je 1317 => OREZ je
                          * na vystupu prepro, ne v resizerech (ty jen skaluji —
                          * instanci 1 jsme prenastavili a vyrez se nehnul).
                          * E24 zveda presne tohle pole (SetEDmac(0x18) -> prod_v()
                          * = 2401); dosedlo v B1429 (ch 0x16 = 9610010).
                          * ⇒ [[reference_KTERA_LESRSZ_instance_rozhoduje_ODPOVED_2026_09_19]] */
static volatile uint32_t __attribute__((used, section(".data"))) e24_run = E24_RUN_INIT;
/* B1448: E24 ODPOJENA od `te2r_run`. V B1436/B1437 byla pod spolecnym hradlem
 * s te2 a develop V, takze nesla otestovat sama. B1447 zmeril, ze zed je
 * `C0F08184 = 1317`, takze ted potrebujeme PRAVE JEN producenta + `08184`. */
#define E24_ON  (e24_run)
/* B1429: ZAP. Zmereno na korpusu: VSECH 69 behu, kde
                      * `C0F1155C` skocil nativne na 0x0923076F (2340) a resizer na
                      * 637/1170, ma `B1229: E24 size sub=2` — a soucasne `PROD subs=0`.
                      * ⇒ ten prechod nedelal crop_rec ani zapis do 08184, ale TAHLE
                      * paka (svisly rozmer v `SetEDmac(0x18)` -> prod_v() = 2401);
                      * `08184 = 2401` i `1155C = 2339` si Canon odvodil SAM.
                      * B1426/B1427/B1428 mely E24=0, proto prechod NIKDY nenastal
                      * (`08184` = 525 cely beh) a `ssd_wait` nemel na co cekat.
                      * Redirect adresy (pink tint, B1229) zustava VYPNUTY: E24_REDIR_ADDR=0.
                      * B1260 spadl na ERR70 pri V=1300 PRAVE PROTO, ze producent zvednuty
                      * nebyl — tady je zvednuty PRVNI a develop V az za nim.
                      * ⇒ [[project_1155C_2340_JE_NATIVNI_v_69_behech_2026_09_19]]
                      * Bylo B1405: VYP (pasivni recon). Bylo B1403: ZAP — otevreni ingestu (B946 set). #24 redirect je Canonem vyzadovana RAW ochrana PRED zvednutim 08184. Bylo: B1399 VYP (pasivni). B1260 spadl na ERR70 uz pri V=1300, ackoli nativni producent
                      * hlasi 1317 (`08184=0x525`). Vysvetleni: z 1317 radku RAW snimku je
                      * pro develop pouzitelnych jen ~1274 (zbytek = OB/rezie), takze
                      * develop ceka na radky, ktere nikdy neprijdou -> `TakeSemaphore(hAbortSem)`
                      * vyprsi -> abort. ⇒ Nahoru se nesmi bez ZVEDNUTEHO PRODUCENTA.
                      * V B1254 sice bylo `PROD_ON=1`, ale `08184` zustalo nativnich 525
                      * (zapis nedosedl) ⇒ nebyl to platny test. */
/* ═══ B1448 — ZVEDNOUT PRODUCENTA A TEPRVE POTOM `C0F08184` ════════════════
 * B1447 ZMERIL, ze capture buffer deklaruje `yb = 2399`, ale obsah ma
 * STRUKTURALNE 1317 radku (dva pruchody v case: 1375 a 1374 radku nad prahem,
 * souvisly usek src 324..1636 / 333..1673). To cislo sedi na `C0F08184 = 1317`
 * (`0x525`) ⇒ **zed je prepro okno, ne develop.**
 * ⇒ [[project_B1447_ZED_JE_C0F08184_1317_2026_09_20]]
 *
 * ⚠️ POZOR NA ZAMENU KANALU (B1233, mereno pozicne na `StartMem1Edmac`):
 *     EOSM: SetEDmac(0x12,…) SetEDmac(9,   r4[0xd],…,0x40000000) SetEDmac(8,   …)
 *     5D3 : SetEDmac(0x12,…) SetEDmac(0x18,r4[0xd],…,0x40000000) SetEDmac(0x0B,…)
 * Nas „EDMAC#24 redirect" (`C0F26808`) miri na `ch 0x18` = na 5D3 ekvivalent
 * Bilalova **#9**, ne jeho #24; presmerovat ho = zasah do darkframe/HIV kanalu
 * a zpusobuje PINK TINT (B1229). ⇒ `E24_REDIR_ADDR` zustava **0**.
 * Bilalovo poradi je v kodu presto dodrzeno spravne: zapis `08184` je hradlovan
 * na `e24_s_sub`, tedy **producent musi dosednout DRIV**.
 *
 * CO JE NA TOMHLE BEHU NOVE (a nikdy nebezelo):
 *   B1436: E24 + develop V + te2, BEZ `08184`  -> `08184` zustalo 1317
 *   B1437: E24 + develop V + te2 + `08184`     -> dosedlo, ale ZAMRZLO
 *   B1448: **jen E24 + `08184`**, develop V NATIVNI, te2 NETKNUTE
 * Duvod: komentar u `PROD_ON` rika „z 1317 radku je pro develop pouzitelnych
 * jen ~1274 (zbytek OB/rezie)" — a B1447 to potvrdil merenim. Kdyz develop
 * nechame na nativnich 1274, neceka na radky, ktere nedorazi.
 *
 * MERICI NASTROJ: profil capture z B1447 zustava ZAPNUTY — je to jediny
 * zpusob, jak uvidet, jestli obsah sahne pod radek 1650. */
#define PROD_RUN_INIT    1
static volatile uint32_t __attribute__((used, section(".data"))) prod_run = PROD_RUN_INIT;
#define PROD_ON          prod_run
#define PREVIEW_RECOVER  0
/* B1452: E24_ADDR uz NENI foto buffer 0x0188F800 (jiny format radku => pink),
 * ale NASE Hiv-V tabulka 16 B x 2402, viz blok B1452 nize. */
/* ═══ B1233 — REDIRECT ADRESY VYPNUT: mirili jsme na SPATNY KANAL ═════════
 * Porovnani `StartMem1Edmac` obou tel POZICNE (argumenty i priznaky sedi):
 *     EOSM: SetEDmac(0x12,*r4,…)  SetEDmac(**9**,r4[0xd],…,0x40000000)  SetEDmac(**8**,r4[0xf],…)
 *     5D3 : SetEDmac(0x12,*r4,…)  SetEDmac(**0x18**,r4[0xd],…,0x40000000) SetEDmac(**0x0B**,r4[0xf],…)
 * ⇒ **5D3 ch `0x18` = EOSM ch `9`** (tentyz argument `r4[0xd]`, tytez priznaky)
 *   a **5D3 ch `0x0B` = EOSM ch `8`** (jeho `_2`, o kterem sam psal
 *   „tweaking it has no effect?").
 *
 * Dusledek, ktery meni vyklad: nas „EDMAC#24 redirect" (`C0F26808`) miri na
 * kanal `0x18`, coz je na 5D3 **ekvivalent jeho EDMAC#9** — ne jeho EDMAC#24.
 * Jeho `EDMAC_24_Redirect` je na EOSM **jiny kanal** (programovany pres engio,
 * ne `SetEDmac`) a je to RAW producent. Presmerovavat buffer ch 0x18 do foto
 * bufferu je tedy zasah do darkframe/HIV kanalu — **a to velmi dobre vysvetluje
 * PINK TINT**, ktery se objevil presne s timhle redirectem (B1229).
 * ⇒ Adresu proto NEPRESMEROVAVAME; svisly rozmer (`struct+0x20`) zustava,
 *   protoze to je presne to, co Bilal na kanalu 9 dela — a uz to dosedlo
 *   (`C0F26810` 0x0525_0010 -> 0x0961_0010).
 * ⇒ [[project_B1232_edmac9_je_EOSM_specificke_2026_08_30]] */
/* ═══ B1452 — VLASTNI Hiv-V TABULKA 16 B x 2402 (odvozeno merenim B1451) ═════
 * B1451 zmeril: Canonova tabulka ch 0x18 je alokace PRESNE 1318 radku (heap
 * hlavicka 0x5268 = 1318*16+8 na radku 1318), za ni SOUSEDNI tabulka posunuta
 * o 8 B. Po zvednuti rozmeru na 2402 cte engine radky 1318+ z cizi alokace.
 * Tabulka je staticka (dump v 8,7 s == 31 s) ⇒ lze ji rozsirit:
 *   radky 0..1317 = kopie Canonovy, 1318..2401 = opakovani radku 1316/1317
 *   (tabulka se stridá po dvojicich, suda/licha).
 * Buffer z fio_malloc (DMA, bez cache). Substituce C0F26808 JEN pri hodnote
 * 0x01BD2C78 (hodnotovy klic), na vsech 3 cestach (pair-list, engio, SetEDmac).
 * Poradi: tabulka -> redirect dosedne (e24_a_sub) -> teprve pak 08184.
 * ⇒ [[project_B1451_vysledek_Hiv_tabulka_a_capture_ma_celou_vysku_2026_09_26]] */
#define HIVT_ON          1
#define HIVT_ROWS        (LM->hivt_rows)   /* 2402 */
#define HIVT_NAT         (LM->nat->hivt)   /* 0x01BD2C78 */
#define HIVT_KEY(v)      ((((uint32_t)(v)) & ~0x40000000u) == HIVT_NAT)
static volatile uint32_t hivt_ready = 0, hivt_addr = 0, hivt_try = 0, hivt_bad = 0;
static volatile uint32_t hivt_hdr = 0, hivt_t = 0, hivt_chk = 0, hivt_nomem = 0;
static volatile uint32_t arm_t = 0, hivt_last_try = 0;   /* B1459/B1460 */
#define E24_REDIR_ADDR   (HIVT_ON && hivt_ready)
#define HIVT_NEW(old)    (hivt_addr | (((uint32_t)(old)) & 0x40000000u))

/* ═══ B1454 — PREPRO SADA 1318 -> 2402 SPOLU S `08184` ═════════════════════
 * B1453: platna Hiv tabulka + `08184 = 2401` dosedlo a LV STEJNE zamrzlo ~15 s
 * po zapisu. Vsechno ostatni v prepro zustalo na 1318 (H-1 = 0x525).
 * Ghidra (5D3) + byte-grep ROM1.BIN (overeno 2026-09-26) — nositele 0x525:
 *   C0F37A70 / C0F37B8C / C0F37AD0 = 0x05250207  (ROM list 0x95bcd0: 0x95bf98/bfd8/c160)
 *   C0F2E02C = 0x05250207  (OhyITG, param blok ROM 0x95c890 +0x10 = 0x526)
 *   C0F08548 = 0x0525081C  (RSHD FUN_ff345680(0x820,0x526); lit 0x491a20 = 0x526)
 *   C0F08B64 = 0x05250207  (ROM 0x93f698)   C0F080B0 = 0x0525081F (ROM 0x963f4c)
 * Mem1 ch 0x12 VYRAZEN: v EDMAC recon B1453 chybi (addr=0,yb=0) + V183 "nestrili".
 * Mechanismus: HODNOTOVY KLIC hi16 == 0x525 -> 0x961, lo16 Canonovo.
 *   (1) jednim engio listem SPOLU s `08184` (vse naraz), jen registry, ktere
 *       zive maji hi16 0x525; (2) pak substituce na pair-listu i engio hooku,
 *       kdyby je Canon prepsal. C0F08548 je sdileny s AeWb (0x0f6f1854) —
 *       klic hi16 0x525 zajisti, ze se sahne jen na RSHD konfiguraci.
 * ⇒ [[project_B1453_tabulka_platna_08184_dosedlo_a_stejne_freeze_2026_09_26]] */
/* B1457: + DEVELOP VSTUP. B1456 zmeril (hash obsahu po 100 ms): po zapisu sady
 * capture dal vyrabi NOVY obsah (43/43 unikatnich), ale develop vystup jen
 * cykluje 9 starych snimku (pred zapisem 22/22) ⇒ zamrzne DEVELOP. Jeho vstupni
 * blok zustal na 1318: C0F38024 = C0F383DC = 0x05250207 (writer FUN_0068deb0,
 * hi = vstupni H-1; Ghidra + READER 38024/383dc = 5250207 = 2 zdroje).
 * Vystupni strana 38070/80/94 (1288) ZAMERNE nativni: develop ma znovu bezet a
 * vyrabet horni vyrez — FOV az v dalsim kroku. */
#define PSET_N    9
static const uint32_t pset_reg[PSET_N] = { 0xC0F37A70u, 0xC0F37B8Cu, 0xC0F37AD0u,
    0xC0F2E02Cu, 0xC0F08548u, 0xC0F08B64u, 0xC0F080B0u, 0xC0F38024u, 0xC0F383DCu };
static volatile uint32_t pset_armed = 0, pset_n_in_list = 0;
static volatile uint32_t ps_rov = 0, ps_eng = 0, in_win = 0, eng_win = 0, rov_win = 0, sed_win = 0;   /* MOD64 */
static volatile uint32_t pset_seen[PSET_N], pset_subn[PSET_N], pset_pre[PSET_N], pset_post[PSET_N];
static inline int pset_idx(uint32_t r)
{
    for (int i = 0; i < PSET_N; i++) if (pset_reg[i] == r) return i;
    return -1;
}
/* B1458 — SCHODISTE: hodnota se meni po krocich; klic = hi16 v rozsahu
 * nasich hodnot (0x524..0x961), cil = aktualni krok `stair_cur`. */
static volatile uint32_t stair_cur = 0x961u;
/* ═══ B1461 — VYSTUPNI BLOK DEVELOPU (pocet vyrobenych radku) ═══════════════
 * B1460: cela vstupni sada + deklarace 2340 (hdsz/11394/1A00C/1155C/1154C) pri initu,
 * develop ZIJE, ale 009_DEV ma scenu jen v hornich ~54 % = develop dal VYRABI 1274.
 * Bilalovy vzorce sedi na nativ 5D3 u 4 registru s Preview_V = 1278:
 *   38070 = (V+9)<<16|..  -> 0x0507 · 38080 = (V+7)<<16|2 -> 0x0505
 *   38094 = (V+10)<<16    -> 0x0508 · 42014 = (V+9)<<16|.. -> 0x0507 (B1442 zmereno)
 * Cil vystup 2340 ⇒ Preview_V 2344 ⇒ hi += 0x42A, lo16 Canonovo.
 * Klic: hi16 v nativnim pasmu 0x500..0x510 (x5 ma 0x2xx ⇒ nechyti se). */
#define DSET_N 5
static const uint32_t dset_reg[DSET_N] = { 0xC0F38070u, 0xC0F38080u, 0xC0F38094u, 0xC0F42014u, 0xC0F4204Cu };
static volatile uint32_t dset_seen[DSET_N], dset_subn[DSET_N], dset_last[DSET_N];
#define DSET_DELTA lm_dset_delta(LM)   /* B1498: bylo 0x42A (2344-1278) */
#define DSET_KEY(v)  (((((uint32_t)(v)) >> 16) >= LM->nat->dset_lo) && ((((uint32_t)(v)) >> 16) <= LM->nat->dset_hi))
#define DSET_MAP(v)  (((((uint32_t)(v)) >> 16) + DSET_DELTA) << 16 | (((uint32_t)(v)) & 0xFFFFu))
static inline int dset_idx(uint32_t r)
{
    for (int i = 0; i < DSET_N; i++) if (dset_reg[i] == r) return i;
    return -1;
}
/* ⚠️⚠️ POZOR PRI NAHRAVANI: HEAD4 C0F07150 je MENENY (0x527 -> 0x928) — pokud bude
 * problem se zaznamem RAW/MLV (vypadky snimku, zaseknuti, poskozene snimky),
 * je to PRVNI PODEZRELY. Vypnout: H4_ON 0. (user 2026-09-26)
 * B1484 — HEAD4 timer C0F07150 (CHYBEJICI CLEN SADY). asintes 1x3 zvedne HEAD3
 * (713C=0x94A), HEAD4 NECHA na 0x527 = nativni 08184+2 (1317 -> 1319). My prepro
 * protahli na 2390 r. (08184=0x955) ⇒ udalost HEAD4 prijde uprostred snimku.
 * Bilal/a1ex: HEAD3/HEAD4 VZDY s vyskou ("required for increasing vertical
 * resolution"). Cil = zachovat nativni vztah 5D3: HEAD4 = 08184 + 2 = 0x957.
 * E2 profil: nativne capture+Hiv kazdych 41,7 ms; HORI2 83 ms. */
/* B1491 — HEAD3 C0F0713C (asintes 0x94A = RAW_V-0x18 = PRED koncem snimku). Bilal:
 * HEAD3 = RAW_V+1 („image freeze when going above ... because of HeadTimer 3").
 * B1490: SSLT stin 2352 SAM zpusobi capture 2355 r. + kazdy 2. snimek pryc
 * (B1489 bez stinu 24/s). ⚠️ tez PODEZRELY PRI NAHRAVANI (jako HEAD4). Vyp: H3_ON 0. */
#define H3_NAT  (LM->h3_nat[0])   /* 0x94A */
#define H3_KEY(v) lm_h3_key(LM, (v))   /* R169: 1x3 s pomerem 24p ma HEAD3 0x93A (= RAW_V 2362) */
/* B1492: B1491 (0x963, +25 r.) = HORSI: capture kazdy 3. snimek (125 ms) + disco
 * mozaika ⇒ zavislost monotonni, jsme na hrane casovani ⇒ opacny smer: DRIV. */
#define H3_NEW  lm_h3(LM)   /* = 08184 + 43 = 0x930 */
static volatile uint32_t h3_seen = 0, h3_sub = 0, h3_last = 0;
#define H4_NAT  (LM->nat->h4)   /* 0x527 */
/* B1485: B1484 (0x957) = UPLNY FREEZE pri initu 1x3 — HEAD4 lezel ZA HEAD3 (0x94A,
 * Bilal: HEAD3 = strop, nad nim zamrzne) ⇒ udalost HEAD4 nikdy neprisla.
 * Ted presne Bilaluv vzorec HEAD4 = RAW_V - 0x3A = 0x962 - 0x3A = 0x928 (< HEAD3). */
/* B1502: NATIVNI VZTAH HEAD4 = 08184 + 2 (nativ 0x525 -> 0x527). B1484 (0x957 = 2389+2) lezel
 * ZA HEAD3 0x94A ⇒ freeze; ted je 08184 = ARM_ROWS-1 = 2293 ⇒ HEAD4 = 2295 < HEAD3 2378.
 * Hypoteza: HEAD4 = „konec LV okna" ⇒ dokonceni pyramidy (SHREK) jeste pred Stopem. */
#define H4_NEW  lm_h4(LM)   /* = ARM_ROWS+1 = 08184+2 = 2295 */
static volatile uint32_t l13_ms = 0, p84_late = 0;   /* B1499: cas posledniho 1x3 listu (rov) */
static volatile uint32_t h4_seen = 0, h4_sub = 0, h4_eseen = 0, h4_esub = 0, h4_last = 0;
#define PSET_KEY(v)  lm_pset_key(LM, (uint32_t)(v))   /* hi16 0x524..0x961 */
#define PSET_MAP(v)  ((stair_cur << 16) | (((uint32_t)(v)) & 0xFFFFu))

static volatile uint32_t e24_a_seen = 0, e24_a_sub = 0;   /* C0F26808 adresa */
static volatile uint32_t e24_s_seen = 0, e24_s_sub = 0;   /* C0F26810 velikost */
static volatile uint32_t e24_sed_seen = 0, e24_sed_sub = 0; /* SetEDmac(0x18) */
static volatile uint32_t p84_seen = 0, p84_sub = 0, p84_val = 0, p84_lsub = 0;
static volatile uint32_t w24_seen = 0, w24_sub = 0;
static uint32_t e24_st[12]; static volatile uint32_t e24_st_addr = 0;
static volatile int e24_st_cap = 0;
static uint32_t e24_pp[4], e24_pw[4][16];
static volatile uint32_t e24_np = 0;
static volatile uint32_t hd10_sub = 0, hd10_addr = 0, hd10_calls = 0, hd10_gate = 0;
static uint32_t hd10_r2[4];
static uint32_t hd10_cw[2][16], hd10_ca[2];
static volatile uint32_t hd10_ncap = 0;
static volatile uint32_t hd10_done = 0;
static volatile int hd10_cap = 0;
static uint32_t hd10_w[16];
static volatile uint32_t sedh_n[32];
static uint32_t sedh_r2[32], sedh_fl[32];
static volatile uint32_t e24_c18 = 0, e24_c12 = 0, e24_c0b = 0;
static uint32_t e24_pc[4];

/* Bilalova formule, RAW_V ze zivého readoutu */
static inline uint32_t prod_v(void)
{
    uint32_t rawv = (uint32_t)shamem_read(0xC0F06804u) >> 16;
    if (rawv < 0x400u || rawv > 0x1000u) return 0;      /* pojistka proti nesmyslu */
    return rawv - 1u + (uint32_t)PREVIEW_RECOVER;
}
/* B1487 — VELIKOST Hiv kanalu ch 0x18 MUSI = 08184 (nativne 0x525/0x525, Bilal
 * EDMAC_9_Vertical == 08184 == RAW_V-1+recover). Od B1463 bylo 08184 = stair_cur
 * (ARM_ROWS-1 = 0x955 = 2389), ale ch 0x18 dal prod_v() = 0x961 (2401) ⇒ Hiv cekal
 * na 12 radku, ktere prepro nikdy nevyzada ⇒ (hypoteza) nedokonceny Hiv = kazdy 2.
 * snimek ztraceny (B1480-B1486: capture 83 ms; E2 nativne 41,7 ms). Sekani zacalo
 * PRAVE v B1463 (B1459-B1462 s 08184 = 2401 mely DEVchg 1,00). */
static inline uint32_t hiv_v(void) { return pset_armed ? stair_cur : prod_v(); }
/* hradlo: jen zivy 1x3 readout v X1 (R006 — ne polozka menu) */
static inline int decl_gate(void)
{
    return lv && lv_dispsize == 1 && IS13V((uint32_t)shamem_read(0xC0F06804u));
}
/* B1464 — hradlo pro NACHYSTANE substituce pri initu: jen 6804 == 1x3.
 * B1463 TL: v x5/x10 je 6804 jine (1x3 flag 0) a pri navratu se 6804 prepne
 * DRIV nez lv_dispsize klesne na 1 ⇒ decl_gate() pri 2. initu selhal (08184=525,
 * SSLT stin n=1). 6804 samo 1x3 od x5/x10 spolehlive odlisi. */
static inline int init_gate(void)
{
    return lv && IS13V((uint32_t)shamem_read(0xC0F06804u));
}

static volatile uint32_t geo_n = 0, geo_seen = 0, geo_lists = 0;
static volatile uint32_t g94_seen = 0, ga0_seen = 0;

#define ROV_HOOK_ADDR 0xFF290F9Cu
#define ROV_HOOK_ORIG 0xE8900006u        /* ldm r0,{r1,r2} */
#define ROV_MAXPAIR   512                /* B1509: bylo 128 — ROM list 0xFF95BCD0 ma 196 paru, C0F37AD0 je na pozici 146 ⇒ nikdy nesubstituovan */

static volatile int      rov_ret  = -1;
static volatile uint32_t rov_hits = 0;   /* vsechny commity pair-listu */
static volatile uint32_t rov_seen = 0;   /* jen listy nesouci C0F37xxx */

/* B1504 — RYCHLE HOOKY. B1503 (nativ + nase hooky + DM): capture i nativne kazdy 2. snimek
 * + HeadError, zatimco E2 (bez cam_dump) plynule ⇒ hooky zdrzuji Canonovu pripravu snimku
 * (StartPreproPath posila nekolik pair-listu; puvodni rov_hook pro KAZDY par volal
 * init_gate() = shamem_read + desitky kontrol a logovani). Rychla cesta = jen registry,
 * ktere opravdu menime, gate 1x za list, zadne logovani. */
/* B1507 — 4 registry s NATIVNIM poctem radku v plne sade (shamem sken B1505, 1x3):
 *   C0F08B64 05250207 (=08184, v PSET, ale nikdy nedoselo — Canon je pise EngDrvOuts)
 *   C0F37AD0 05250207 (=08184, dtto)   C0F08B6C 051E0024 (=08184-7)   C0F2E03C 051D0204 (=08184-8)
 * Klic hi16 = nativni hodnota, cil = stair_cur (08184) - stejny offset. */
static volatile uint32_t x4_sub[4] = {0,0,0,0}, x4_seen[4] = {0,0,0,0};
static inline int x4_map(uint32_t r, uint32_t *pv)
{
    uint32_t v = *pv, hi = v >> 16; int k; uint32_t nat, off;
    switch (r) {
    case 0xC0F08B64u: k = 0; nat = 0x525u; off = 0; break;
    case 0xC0F37AD0u: k = 1; nat = 0x525u; off = 0; break;
    case 0xC0F08B6Cu: k = 2; nat = 0x51Eu; off = 7; break;
    case 0xC0F2E03Cu: k = 3; nat = 0x51Du; off = 8; break;
    default: return 0;
    }
    x4_seen[k]++;
    if (hi == nat) { *pv = ((stair_cur - off) << 16) | (v & 0xFFFFu); x4_sub[k]++; }
    return 1;
}
/* B1508 — B1507: 08B64/37AD0/08B6C nevidel ZADNY hook (seen 0/0/0) a maji stejnou hodnotu uz
 * ve 3x3 ⇒ Canon je zapise JEDNOU pri startu LV (pred armovanim) a pri initu 1x3 uz ne.
 * ⇒ zapsat je sami PRESNE ve chvili, kdy prochazi 1x3 list (synchronne s Canonovym initem),
 * stejne jako Canonuv EngDrvOut FUN_ff290c80: MMIO + stin ((reg&0x3FFFF) | MEM(0x29B7C+8)). */
static volatile uint32_t x4_force_n = 0, x4_force_w = 0;
static void x4_force(void)
{
    static const uint32_t rr[4] = { 0xC0F08B64u, 0xC0F37AD0u, 0xC0F08B6Cu, 0xC0F2E03Cu };
    static const uint32_t nat[4] = { 0x525u, 0x525u, 0x51Eu, 0x51Du }, off[4] = { 0, 0, 7, 8 };
    uint32_t sb = *(volatile uint32_t *)(0x00029B7Cu + 8u);
    x4_force_n++;
    if (!sb) return;
    for (int k = 0; k < 4; k++) {
        uint32_t v = (uint32_t)shamem_read(rr[k]);
        if ((v >> 16) != nat[k]) continue;
        uint32_t nv = ((stair_cur - off[k]) << 16) | (v & 0xFFFFu);
        *(volatile uint32_t *)rr[k] = nv;
        *(volatile uint32_t *)((rr[k] & 0x3FFFFu) | sb) = nv;
        x4_force_w++;
    }
}
/* MOD44: EDMAC arbitrazni tabulka C0F30E00..E90 (LVx1 list 0xFF95BCD0 par 17). E0C 0x1f2b1f2a: 2 prazdne sloty (0x1F)
 * ⇒ 0x242b242a = pridat 2 sloty kanalu ch4 (ID 0x24, INFERRED). Jen pri arb_on (menu, default OFF), uplatni se pri initu LV. */
static CONFIG_INT("lvfix.arb44", lvfix_arb, 0);
static volatile uint32_t arb_seen = 0, arb_sub = 0;
/* ═══ MOD66 — ZA REC PRESKAKOVAT PRAZDNE ENGIO LISTY V rov_fast ═══════════════════════════════
 * MOD65 FIRE vs nativ: rozdil v okne STOP→START do posledniho listu (+202 us) = prakticky jen nas rov_fast (~175 us/okno;
 * velke nekesovane listy 40453160/40452fa8 ~30 us kazdy — sken 2× cely list). Za REC jedine substituce = PSET (2/snimek).
 * ⇒ za RECORDING && lvfix_on list, ktery (a) neobsahuje citlivy registr (HEAD3/HEAD4/08184/C0F06804 klic/arbitraz)
 * a (b) 8× prosel bez substituce, se dal preskakuje. RECORDING ⇒ mlv_lite ho maze PRED koncovou reinit LV. */
#define RC_N 32
#define RC_LEARN 2u   /* MOD69: bylo 8 — MOD68 posledni timeout = snimek 8 (faze uceni, nase hooky 320 us) */
static uint32_t rc_a[RC_N], rc_scan[RC_N], rc_sub[RC_N], rc_crit[RC_N];
/* MOD67: listy s PSET substituci (velke nekesovane 40453160/40452fa8, 49+36 us v MOD66) ⇒ za REC jen zapamatovane pozice */
#define RC_P 6
static uint32_t rc_oth[RC_N], rc_np[RC_N], rc_pos[RC_N][RC_P], rc_hard[RC_N];
static volatile uint32_t rc_fast = 0, rc_relearn = 0;
static inline uint32_t pset_sum(void) { uint32_t t = 0; for (int i = 0; i < PSET_N; i++) t += pset_subn[i]; return t; }
static volatile uint32_t rc_used = 0, rc_skip = 0, rc_rec = 0;
static inline uint32_t rov_subsum(void)
{
    uint32_t t = h4_sub + h3_sub + arb_sub + p84_sub + e24_a_sub + e24_s_sub;
    for (int i = 0; i < PSET_N; i++) t += pset_subn[i];
    for (int i = 0; i < DSET_N; i++) t += dset_subn[i];
    for (int i = 0; i < 4; i++) t += x4_sub[i];
    return t;
}
static uint32_t rc_is_crit(uint32_t *b)
{
    for (uint32_t n = 0; n < ROV_MAXPAIR && b[2 * n] != 0xFFFFFFFFu; n++) {
        uint32_t r = b[2 * n];
        if (r == 0xC0F0713Cu || r == 0xC0F07150u || r == 0xC0F08184u || r == 0xC0F06804u || r == 0xC0F30E0Cu) return 1;
    }
    return 0;
}
static uint32_t rc_is_hard(uint32_t *b)   /* MOD67: geometricky klic / arbitraz ⇒ vzdy plny sken */
{
    for (uint32_t n = 0; n < ROV_MAXPAIR && b[2 * n] != 0xFFFFFFFFu; n++)
        if (b[2 * n] == 0xC0F06804u || b[2 * n] == 0xC0F30E0Cu) return 1;
    return 0;
}
static inline int rc_poskind(uint32_t r) { return (pset_idx(r) >= 0 || r == 0xC0F0713Cu || r == 0xC0F07150u || r == 0xC0F08184u || r == 0xC0F06804u); }   /* PL70: + 6804 */
/* PL70 (04.10.): za REC i „tvrde“ listy (6804) rychlou cestou — plny sken velkeho nekesovaneho listu 40453160 stal pri zatezi
 * sbernice (spanning) az 98 us v okne STOP→START; vadna okna prekracuji prah jen o 30–110 us. 6804 se za REC nemeni ⇒ hlidat
 * hodnotu na naucene pozici (zmena ⇒ plny sken + preuceni). E0C (arbitraz) jen kdyz RAW priorita VYP. */
static uint32_t rc_val[32][6];
static void rov_fast_b(uint32_t *regs);
static void rov_fast(uint32_t *regs)
{
    uint32_t *b = (uint32_t *)regs[0];
    int rec = (RECORDING && lvfix_on) ? 1 : 0;
    if (rec != (int)rc_rec) { rc_rec = (uint32_t)rec; rc_used = 0; }      /* novy REC / konec REC ⇒ zapomenout */
    if (!rec || !b || ((uint32_t)b & 3)) { rov_fast_b(regs); return; }
    int ri = -1;
    for (uint32_t i = 0; i < rc_used; i++) if (rc_a[i] == (uint32_t)b) { ri = (int)i; break; }
    if (ri >= 0 && !rc_crit[ri] && rc_scan[ri] >= RC_LEARN && !rc_sub[ri]) { rc_skip++; return; }
    if (ri >= 0 && (!rc_hard[ri] || !lvfix_arb) && rc_scan[ri] >= RC_LEARN && !rc_oth[ri] && rc_np[ri]) {   /* MOD67: rychla cesta (sub nebo citlivy); PL70: i tvrde */
        int ok = 1, ig = init_gate();
        for (uint32_t j = 0; j < rc_np[ri]; j++) {
            uint32_t m = rc_pos[ri][j], r = b[2 * m], v = b[2 * m + 1];
            int k = pset_idx(r);
            if (k >= 0) { pset_seen[k]++; if (ig && PSET_KEY(v)) { b[2 * m + 1] = PSET_MAP(v); pset_subn[k]++; } continue; }
            if (r == 0xC0F0713Cu) { h3_seen++; h3_last = v; if (pset_armed && ig && H3_KEY(v)) { b[2 * m + 1] = H3_NEW; h3_sub++; } continue; }
            if (r == 0xC0F07150u) { h4_seen++; h4_last = v; if (pset_armed && ig && v == H4_NAT) { b[2 * m + 1] = H4_NEW; h4_sub++; } continue; }
            if (r == 0xC0F06804u) { if (v != rc_val[ri][j]) { ok = 0; break; } continue; }   /* PL70: geometrie beze zmeny */
            if (r == 0xC0F08184u) { p84_seen++;
                if (PROD_ON && pset_armed && ig) { uint32_t t = stair_cur; if (t && v != t) { b[2 * m + 1] = t; p84_val = t; p84_sub++; p84_lsub++; } }
                continue; }
            ok = 0; break;                                   /* list se zmenil ⇒ plny sken + znovu ucit */
        }
        if (ok) { rc_fast++; return; }
        rc_relearn++; rc_scan[ri] = 0; rc_sub[ri] = 0; rc_np[ri] = 0;
    }
    if (ri < 0 && rc_used < RC_N) { ri = (int)rc_used; rc_a[ri] = (uint32_t)b; rc_scan[ri] = 0; rc_sub[ri] = 0; rc_crit[ri] = rc_is_crit(b); rc_hard[ri] = rc_is_hard(b); rc_oth[ri] = 0; rc_np[ri] = 0; rc_used++; }
    uint32_t s0 = rov_subsum(), p0 = pset_sum();
    rov_fast_b(regs);
    if (ri >= 0) {
        uint32_t ds = rov_subsum() - s0, dp = pset_sum() - p0;
        rc_scan[ri]++; if (ds) rc_sub[ri]++; if (ds != dp) rc_oth[ri] = 1;
        if (rc_scan[ri] == RC_LEARN && !rc_oth[ri] && (!rc_hard[ri] || !lvfix_arb) && (rc_sub[ri] || rc_crit[ri])) {   /* naucit pozice PSET/HEAD/08184/6804 (1× za REC) */
            uint32_t np = 0;
            for (uint32_t m = 0; m < ROV_MAXPAIR && b[2 * m] != 0xFFFFFFFFu; m++)
                if (rc_poskind(b[2 * m])) { if (np < RC_P) { rc_pos[ri][np] = m; rc_val[ri][np] = b[2 * m + 1]; } np++; }
            rc_np[ri] = (np <= RC_P) ? np : 0;
        }
    }
}
static void rov_fast_b(uint32_t *regs)
{
    rov_hits++;
    uint32_t *b = (uint32_t *)regs[0];
    if (!b || ((uint32_t)b & 3)) return;
    if (!pset_armed && !(E24_ON && E24_REDIR_ADDR)) return;          /* nativ: nic */
    uint32_t n = 0; int l13 = 0;
    while (n < ROV_MAXPAIR && b[2 * n] != 0xFFFFFFFFu) {
        if (b[2 * n] == 0xC0F06804u && IS13V(b[2 * n + 1])) l13 = 1;
        n++;
    }
    uint32_t now = (uint32_t)get_ms_clock();
    if (l13) { geo_lists++; l13_ms = now | 1u; if (pset_armed) x4_force(); }   /* B1508 */
    int ig = init_gate(), dg = (ig && lv_dispsize == 1);
    int w13 = pset_armed && l13_ms && (now - l13_ms < 1000u);
    for (uint32_t m = 0; m < n; m++) {
        uint32_t r = b[2 * m], v = b[2 * m + 1];
        switch (r) {
        case 0xC0F07150u:
            h4_seen++; h4_last = v;
            if (pset_armed && (l13 || ig) && v == H4_NAT) { b[2*m+1] = H4_NEW; h4_sub++; }
            break;
        case 0xC0F0713Cu:                                   /* B1515 */
            h3_seen++; h3_last = v;
            if (pset_armed && (l13 || ig) && H3_KEY(v)) { b[2*m+1] = H3_NEW; h3_sub++; }
            break;
        case 0xC0F30E0Cu:                                   /* MOD44 */
            arb_seen++;
            if (lvfix_arb && v == 0x1F2B1F2Au) { b[2*m+1] = 0x242B242Au; arb_sub++; }
            break;
        case 0xC0F08184u:
            p84_seen++;
            if (PROD_ON && ((dg) || (pset_armed && (l13 || ig)) || (w13 && v == 0x525u)) && (e24_s_sub || pset_armed)) {
                uint32_t t = pset_armed ? stair_cur : prod_v();
                if (t && v != t) { b[2*m+1] = t; p84_val = t; p84_sub++; p84_lsub++; if (!l13 && !ig) p84_late++; }
            }
            break;
        case 0xC0F26808u:
            if (E24_ON) { e24_a_seen++; if (E24_REDIR_ADDR && dg && HIVT_KEY(v)) { b[2*m+1] = HIVT_NEW(v); e24_a_sub++; } }
            break;
        case 0xC0F26810u:
            if (E24_ON && dg && e24_a_sub) {
                e24_s_seen++;
                uint32_t t = hiv_v();
                if (t && (v >> 16) != t) { b[2*m+1] = (t << 16) | (v & 0xFFFFu); e24_s_sub++; }
            }
            break;
        default: {
            if (!pset_armed) break;
            {   uint32_t bk = r & 0xFFFFF000u;                   /* B1515: predfiltr bloku */
                if (bk != 0xC0F08000u && bk != 0xC0F2E000u && bk != 0xC0F37000u && bk != 0xC0F38000u && bk != 0xC0F42000u) break; }
            if ((ig || l13) && x4_map(r, &b[2*m+1])) break;   /* B1507 */
            int k = pset_idx(r);
            if (k >= 0) { pset_seen[k]++; if (ig && PSET_KEY(v)) { b[2*m+1] = PSET_MAP(v); pset_subn[k]++; ps_rov++; } break; }
            int q = dset_idx(r);
            if (q >= 0) { dset_seen[q]++; if ((ig || l13) && DSET_KEY(v)) { b[2*m+1] = DSET_MAP(v); dset_subn[q]++; } dset_last[q] = b[2*m+1]; }
        } }
    }
}
static volatile uint32_t edo_fsub = 0;
static void edo_fast(uint32_t *regs)
{
    edo_hits++;
    if (!pset_armed) return;
    uint32_t base = regs[0], cnt = regs[2];
    uint32_t *b = (uint32_t *)regs[1];
    if (!b || ((uint32_t)b & 3) || cnt == 0 || cnt > 256u) return;
    if (!init_gate()) return;
    for (uint32_t i = 0; i < cnt; i++) {
        uint32_t r = base + 4u * i;
        if (x4_map(r, &b[i])) { edo_fsub++; continue; }
        int k = pset_idx(r);
        if (k >= 0) { pset_seen[k]++; if (PSET_KEY(b[i])) { b[i] = PSET_MAP(b[i]); pset_subn[k]++; edo_fsub++; } continue; }
        int q = dset_idx(r);
        if (q >= 0) { dset_seen[q]++; if (DSET_KEY(b[i])) { b[i] = DSET_MAP(b[i]); dset_subn[q]++; edo_fsub++; } }
    }
}
/* ═══ MOD39 — POCKAT NA DOBEHNUTI RAW PRED Canon STOP LISTEM PREPRO ═════════════════════════
 * Agent RE (27.09.): HEAD3 ⇒ EV_READOUTDONE ⇒ ff331750 StopAll ⇒ LVx1_StopPreproPath (ff491ee8) zapise STOP list
 * ff95c360 (C0F08020/08090/08130/08180/… = 0x80000000) ⇒ prepro vstup v resetu; RAW radky, ktere jeste neprosly,
 * uviznou do Startu dalsiho snimku (~43 ms). Canon predpoklada RAW hotovy pred HEAD3 (kontrola CRAW[W]).
 * FIRE (HEAD3 0x930) ⇒ Stop ~39,1 ms, RAW konci 39,37 ms. Tady: kdyz jde STOP list a ML RAW slurp (ch4) jeste
 * dobiha posledni radky (2200..2399), pockame (max 800 us) ⇒ RAW cely, nic v RAW/crop_rec nemenime. */
static volatile uint32_t sw_dst4 = 0, sw_n = 0, sw_w = 0, sw_max = 0, sw_to = 0, sw_low = 0, sw_ab = 0, sw_abf = 0;   /* MOD51: abort ch4 / abort selhal */
/* R0 (17.10., REC 1x1 pasivne, research_2026_10_16_1x1_rec §6): STOP list x5 0xFF95FD6C za REC — ch4 pri STOP (bezi / radku od cile slurpu vs vyska RAW)
 * a slurp ML po STOP (cas, ch4 jeste bezi = riziko FX59 v x5); jen cteni, zadna paka v okne STOP→START; souhrn 1 radek do BOOTFIX po klipu (r0_tick). */
static volatile uint32_t r0_n = 0, r0_run = 0, r0_inv = 0, r0_rmin = 0, r0_rmax = 0, r0_b[4], r0_tstop = 0;
static volatile uint32_t r0_sln = 0, r0_slmin = 0, r0_slmax = 0, r0_sllate = 0, r0_slb = 0;
/* R4b1 (FX226, research_2026_10_17_nahled_za_rec/R4B_PLAN.md): PASIVNI test zaznamu pro „RD prvni“ — za REC v 1x1 x5 „fiktivni RD“ ⇒ mlv_lite compress_task pred kompresi
 * ceka (lvfix_ttl_wait, max 8 ms = termin, nahravani ma prednost). Overi, ze zaznam snese posun komprese o RD (Half 5–7 ms). Paka r4b1_on (.data).
 * FX227 v2: FX226 [M] „cekala prum 9 us“ = mereni NEPLATNE — (1) pocitaci semafor nastradal give ze snimku pred 1. kompresi (arm 213 / komprese 195), (2) CBR_VSYNC
 * (mlv_lite posle kompresi) bezi PRED raw_lv_vsync (slurp; state-object.c r. 83/87) ⇒ casovac od slurpu startoval az po zacatku komprese. Ted: rezervace ve STOP x5
 * (r4b_pend, jako c1_res v R4b2), konec fiktivniho RD = STOP + 8,9 ms (RD a1 startuje ~2,9 ms po STOP [M] + 6 ms); give jen kdyz komprese opravdu ceka (r4b_wait pod cli). */
static volatile uint32_t __attribute__((used, section(".data"))) r4b1_on = 0;   /* FX228: 0 — R4b1 v2 podezrely z ASSERT mlv_lite 3803 [M FX227]; komprese za REC bez cekani jako FX225 */
static void *r4b_sem = 0;
static volatile uint32_t r4b_arm = 0, r4b_give = 0, r4b_hpbad = 0, r4b_n = 0, r4b_sum = 0, r4b_max = 0, r4b_to = 0, r4b_pend = 0, r4b_wait = 0, r4b_nw = 0;
/* BPP1 (16.10.2026): roztec ch4 z deskriptoru slurpu (SetEDmac(4) xb = raw_info.pitch) — driv pevne 0xE38 = 2080 · 14/8 ⇒ s nekomprimovanym
 * 12/10 b (PACK32 za REC: 3120 / 2600 B) by r vychazel 0,857× / 0,714× ⇒ r < ch4_early 2375 ⇒ PL69 abort ch4 KAZDY snimek. 14 b beze zmeny. */
static volatile uint32_t sw_pitch4 = 0xE38u, sw_p4n = 0, sw_p4clip = 0;
volatile int lvfix_ld_ok = 0;   /* BPP1: export pro mlv_lite — 1x3 FIRE s plnou sadou prepro (digitalni zisk 0x12 nese celou vysku) */
static volatile uint32_t __attribute__((used, section(".data"))) ld_fire_on = 1;   /* FX194: paka — 0 = mlv_lite heuristika jako driv (LD ve FIRE tise 14 b) */
extern void AbortEDmac(unsigned int channel);
static inline uint32_t sw_rows(void)
{
    uint32_t d = sw_dst4 & 0x3FFFFFFFu, p = MEM(0xC0F04408u) & 0x3FFFFFFFu;
    return (d && p >= d && p - d < 0x01000000u) ? (p - d) / sw_pitch4 : 0xFFFFu;   /* BPP1 */
}
/* ═══ MOD61 — KOLIK CASU ZABEROU NASE HOOKY V OKNE STOP→START ═══════════════════════════════
 * MOD60: Canon STOP→START (bez naseho cekani) < 2,7 ms ⇒ 0 timeoutu (201 sn.); ≥ 2,9 ms ⇒ 4/4 timeout ⇒ var. 5 = casovani.
 * Mereni: cas v kazdem nasem hooku mezi STOP a START listem (bez cekani na RAW), + osa engio listu pro 2 pomala a 1 rychle okno. */
#define HK_N 14
static volatile uint32_t win_on = 0, win_t0 = 0, hk_acc = 0, hk_cnt = 0, sw_lastw = 0;
static volatile uint32_t hk_us_all[HK_N], hk_us_slow[HK_N], hk_win_all = 0, hk_win_slow = 0;
static volatile uint32_t hk_cur[HK_N], hk_calls[HK_N];   /* MOD63: pocet volani kazdeho hooku */
#define WL_N 64
typedef struct { uint32_t n, canon, hk; uint32_t b[WL_N], t[WL_N], d[WL_N]; } wl_t;
static wl_t wl_buf[3]; static volatile uint32_t wl_used_slow = 0, wl_used_fast = 0; static wl_t wl_cur;
static uint32_t ml_t[16], ml_d[16], ml_c[16], ml_b[16], ms_t[16], ms_c[16], ml_can = 0, ml_n = 0;   /* MOD65: prumerna osa listu */
static inline uint32_t hk_t0(void) { return win_on ? (uint32_t)get_us_clock() : 0u; }
static inline void hk_t1(uint32_t t, int id, uint32_t *regs)
{
    if (!t || !win_on) return;
    uint32_t now = (uint32_t)get_us_clock(), d = now - t;
    if (id == 5) { d = (d > sw_lastw) ? d - sw_lastw : 0; sw_lastw = 0;
        if (wl_cur.n < WL_N) { wl_cur.b[wl_cur.n] = regs ? regs[0] : 0; wl_cur.t[wl_cur.n] = t - win_t0; wl_cur.d[wl_cur.n] = d; wl_cur.n++; } }
    hk_acc += d; hk_cnt++; hk_cur[id] += d;
}
static volatile uint32_t sw_prev_nr = 0;   /* BETA5: STOP listy mimo REC (bez cekani) */
static volatile uint32_t wd_dev = 0;   /* BETA6 watchdog: SetEDmac(0x0A)/s */
static volatile uint32_t wd_have, wd_n, wd_fps, wd_why, wd_why_reg, wd_mask;
static volatile uint32_t wd_late = 0, wd_late_max = 0;   /* BETA7 */
static volatile uint32_t dv_lastp = 0, dv_lastrows = 0, dv_full = 0, dv_part = 0, dv_drop = 0, dv_other = 0;   /* BETA8: develop po snimcich */
/* FX36 (07.10., user: v 16:9 orezu „mini zaseky“ = vynechane snimky) — PASIVNI mereni plynulosti po snimcich (STOP list): kumulativne
 * develop vynechal (ukazatel ch 0x0A beze zmeny) a LCD nove snimky (ch5 C0F04508 presel do jineho ze 4 display bufferu). Osa 1×/s v ht[]. */
static volatile uint32_t fx36_dvd = 0, fx36_lcd = 0, fx36_lcd_k = 9;
static volatile uint32_t is13_cache = 0;   /* B1508: zivy 6804 = rezim 1x3 (ctl uloha) — FX46 deklarace driv kvuli STOP hacku */
/* FX37 (07.10.): FX36 = 16:9 30 s plynule (lcd = sw, dvd 0), pak zamrz s ZDRAVYM ch4 a developem 25 celych/s (fz 7) ⇒ develop zpracovava STARA data.
 * Vstup developu = pyramida/Shrek zapisovaci kanaly 0x13/0x14 (C0F26308/C0F26408; 26.09. SHREK1[W]/SHREK2[W] nedobehl). Po snimcich: ukazatel beze zmeny = kanal stal. */
static volatile uint32_t fx37_s13 = 0, fx37_s14 = 0;
/* FX56 (08.10., FX55: 1. beh „laggy“ od startu — sady pyramidy A/B se opakuji po dvou, s13 6–12/s, pak zviseni Shreku ve 46 s;
 * 2. beh s13 0/s, 246 s bez zaseku; zdrave FIRE ~0–0,6/s) ⇒ opakovani pyramidy za posledni s je kriterium zdravi FIRE: > PYR_REP_MAX
 * ⇒ nezdravy ⇒ boot screen / PL80 udela reinit LV (jako u malo celych snimku). */
/* FX65 (08.10.) — PRICINA LAGU PO REC: FX63 kruh po REC = kazdy snimek „W0A R1A“ (AllocateWrite pyramidy se nevola) ⇒ evfReadOutDoneInterrupt
 * FF16C220 preskakuje prideleni sad, kdyz ctx+0x3C != 0. ctx+0x3C = 1 nastavuji jen NotifyHeadErrorCBR FF16AB64 a Blanking DeadLine
 * FF16AB00/FF16ABD0 (kdyz ctx+0x38 != 0 = zpracovani snimku nedobehlo) ⇒ po REC kazdy snimek HeadError nebo DeadLine (Ghidra 08.10.).
 * Hacky na vstup: pocet HeadError / DeadLine za s (ht, OSD, logy); po REC + hlidani PO ukladani (rr_busy) ⇒ 1 restart LV. */
static volatile uint32_t he_n = 0, dl_n = 0, hede_bad_s = 0; static int he_ret = -99, dla_ret = -99, dlb_ret = -99;
#if LVFIX_DIAG   /* CL1: mereni odlozeno (vychozi 0) */
static void he_hook(uint32_t *regs, uint32_t *stack, uint32_t pc) { he_n++; }
static void dl_hook(uint32_t *regs, uint32_t *stack, uint32_t pc) { if (regs[0] && MEM(regs[0] + 0x38u)) dl_n++; }
static void dl_hook2(uint32_t *regs, uint32_t *stack, uint32_t pc) { dl_n++; }   /* FX66: 0xFF16ABE4 = jen vetev „Blanking DeadLine“ (FF16ABD0 vstup koliduje v cache) */
#endif   /* LVFIX_DIAG */
static volatile uint32_t pyr_rep_s = 0, pyr_bad_s = 0;   /* FX64: pyr_bad_s = sekund v kuse s opakovanim > PYR_REP_MAX */
#define PYR_REP_MAX 3u
#define PYR_BAD_SEC 3u
/* FX38 (07.10.): FX37 zachytil zamrz — 0x13/0x14 stoji od te same sekundy jako ch4 (#8), p13 = PRESNY konec L0 (0x8DFF00 = 2272 r. × 4096) ⇒ kanal dopsal snimek
 * a uz nebyl znovu spusten. Po snimcich pri STOP: bezi-li 0x13/0x14 (C0F26300/C0F26400 bit 0) a posunul-li se vstup prepro ch 0x18 (C0F26808). */
static volatile uint32_t fx38_r13 = 0, fx38_r14 = 0, fx38_m18 = 0;
/* FX38b: + Canonovy priznaky dokonceni zapisu pyramidy MEM(0x2D328)/(0x2D32C) (CBR FF344BA8/FF344B80; START FF34554C je nuluje a pri 0 hlasi SHREK1/2[W]) — cteno v STOP pred STARTem */
static volatile uint32_t fx38_c13 = 0, fx38_c14 = 0;
/* FX39 (07.10., FX38b zachytil zamrz = H4): 0x13/0x14 visi „bezi“ (C0F26300/26400 bit0 = 1) s ukazatelem u konce L0 a Canon priznak dokonceni
 * MEM(0x2D328/0x2D32C) = 0 trvale; Canon za behu nikdy neobnovi (jen teardown LV AbortWrDmac FF345468) ⇒ develop/LCD stara pyramida + ch4 (#8) + dioda.
 * Zasah = PLAY6 e6_rewind (Canonovo AbortEDmac + SetCLC 0x13734 + ConnectWrite, 47× OK): JEN kdyz 2 STOPy po sobe visi bez dokonceni
 * (1-snimkove samo-zotaveni nechat). Zatim mimo REC / prehravac / serii. */
#define FX39_ON 0   /* FX43: rearm VYP — FX41: 262× bez efektu; FX41b: po 1. rearmu visi znovu kazdych ~8 snimku (142×) ⇒ rearm skodi; ted jen pozorovani */
static volatile uint32_t fx39_hang = 0, fx39_rw = 0, fx39_fail = 0, fx39_t = 0;
static void fx39_rearm(void);
/* FX41b (M1 agent 07.10.): pasivni snimek bloku registru ch 0x13/0x14 (C0F26300..7C, C0F26400..7C) + 0x2D328/2C + C0F26808 —
 * [0] zdravy STOP (~20 s), [1] prvni visici STOP (pred previnutim) ⇒ hledat citac zbytku (ocasy L1–L4) a konecne p13 zdrave. */
/* FX42 (07.10., FX41: po zviseni 262× rearm, p13 STEJNY ⇒ Shrek neprodukuje vubec): kruh 48 snimku pri STOP + rearm max 3× za epizodu. */
#define FX42_N 48
typedef struct { uint32_t t, ch4p, p13, p14, p0a, sl; uint8_t ch4st, r, c, h, sln, sb, w7, r7, wp, rp; } fx42_e;
/* FX57 (08.10., FX54–FX56: zviseni typu B — bez pozdniho STOPu; u PRVNIHO visiciho snimku 3/3 ch4 bezi a stoji na ZACATKU raw bufferu
 * d31a000..d31ae20, zdrave snimky s ch4 v behu ~db3xxxx = skoro cely snimek) — HLIDAC CASOVANI RAW SLURPU (ML raw.c raw_lv_vsync ⇒
 * edmac_raw_slurp ⇒ ch4): hacek na vstup edmac_raw_slurp (&symbol jadra) = cas startu ch4 + pocet; v kruhu FX42 u kazdeho STOPu
 * „sl“ = us od posledniho startu slurpu a „sln“ = kolik startu od minuleho STOPu (zdrave 1). */
extern void edmac_raw_slurp(void *dst, int w, int h);
static volatile uint32_t slr_t = 0, slr_n = 0, slr_prev_n = 0; static int slr_ret = -99, slr_inst = 0;
/* FX59 (08.10.) — PRICINA ZAMRZU #8 (typ B): ML jadro edmac_raw_slurp (src/edmac-memcpy.c) pri KAZDEM vsyncu udela ConnectWriteEDmac(4,0)
 * + SetEDmac + StartEDmac BEZ kontroly, zda ch4 jeste nebezi. V 1x3 FIRE posledni RAW radky prichazeji az PO vsyncu ⇒ ch4 se casto
 * preprogramuje uprostred proudu dat. Dukaz (kruh FX58): po snimku „ch4 bezi u konce“ (db3a618, chybi 0x10E28 B) nasleduje snimek
 * „ch4 stoji na zacatku“ PRESNE o tentyz zbytek (d32ae28 = d31a000 + 0x10E28; db397e0 → d32bc60 = 0x11C60) ⇒ kanal dopsal zbytek starych
 * dat na novou adresu a novy prenos se nespustil. Obcas prepojeni spojeni 0 uprostred proudu zadrhne cestu ze senzoru (FX58: snimek pred
 * zvisenim ch4 jen 608 r.) ⇒ prepro stoji ⇒ Shrek nedostane data ⇒ 0x13/0x14 visi navzdy (FX58: cekani 400 us u visiciho STOPu 4/4 timeout).
 * Tytez jev za REC uz resi MOD51/PL69 v sw_stop_wait: „po timeoutu ~45 r. RAW uz NETECE, ch4 by zustal bezet ⇒ mlv_lite ho prearmuje
 * zivy ⇒ roztrzeny buffer … Abort ⇒ cisty prearm“ ⇒ MIMO REC nikdo ch4 neabortoval ⇒ ML ho prearmuje zivy ⇒ obcas zvisnuti.
 * ⇒ v hacku na VSTUP edmac_raw_slurp (vsync, ne STOP ⇒ okno STOP→START beze zmeny): bezi-li ch4, kratce pockat (SLW_WAIT_US),
 * pak AbortEDmac(4) a pockat na zastaveni (<= 200 us, jako sw_stop_wait) ⇒ ML ho preprogramuje uz STOJICI. Za REC nic (resi STOP). */
#define SLW_WAIT_US 150u
static struct lvfix_play_state ps;   /* predbezna deklarace (definice nize u prehravace) */
static int slw_on = 1;
/* FX151 (14.10., research_2026_10_14_3k3_nahled/R13_RAW_BUFFER.md): FX59 i v x5 1x1 (3.3K / 2048) — lvfix_on je tam 0 ⇒ ML prearmuje ZIVY ch4 ⇒ snimek v RAW bufferu
 * posunuty o par B (FX150R [M]: „smeti“ = platny 14b RAW s posunem 4–6 B). Runtime paka testeru (ABAB), vychozi 0 = chovani beze zmeny; mimo REC a prehravac jako 1x3. */
static volatile int slw_x5 = 0;
static volatile uint32_t slr_b = 0, slw_busy = 0, slw_to = 0, slw_max = 0, slw_last = 0, slw_ab = 0;
static void cz10_slurp(void);   /* CZ10 (definice u e11_go) */
static void r4b_tick(int last_expiry, void *priv)   /* R4b1 v2: konec fiktivniho RD (STOP + 8,9 ms) — give jen cekajici kompresi */
{
    (void)last_expiry; (void)priv;
    if (fx_pwr_ev || !r4b_sem) return;
    r4b_pend = 0;
    if (r4b_wait) { r4b_wait = 0; give_semaphore(r4b_sem); r4b_give++; if (r5_keep) r5_dlgive++; }   /* FX232: termin (RD nestihl / nebezel) */
}
int lvfix_ttl_wait(uint32_t ms)   /* R4b1: mlv_lite compress_task pred kompresi snimku; 0 = bez cekani / RD hotov, 1 = termin (komprese jede tak jako tak) */
{
    if (!(r4b1_on || r5_keep) || !r4b_sem || !RECORDING || !r0_tstop || !(&crop_cm_norec && crop_cm_norec) || fx_pwr_ev) return 0;
    uint32_t t0 = (uint32_t)get_us_clock();
    int o = cli();
    if (!r4b_pend) { sei(o); r4b_nw++; return 0; }   /* fiktivni RD tohoto snimku uz dobehl (nebo rezervace chybi) */
    r4b_wait = 1; sei(o);
    int r = take_semaphore(r4b_sem, r5_keep ? 45 : (int)ms);   /* FX232: termin hlida HP casovac (r5_dl), semafor jen pojistka */
    if (r) { o = cli(); const uint32_t late = r4b_wait ? 0u : 1u; r4b_wait = 0; sei(o); if (late) take_semaphore(r4b_sem, 10); }   /* give mezi terminem a cli ⇒ vybrat, at se nic nestradi */
    uint32_t d = (uint32_t)get_us_clock() - t0; r4b_n++; r4b_sum += d; if (d > r4b_max) r4b_max = d; if (r) r4b_to++;
    return r ? 1 : 0;
}
static void slr_hook(uint32_t *regs, uint32_t *stack, uint32_t pc)
{
    if (fx_pwr_ev) return;   /* FX81: po vypinaci nic (viz fx_pwr_hook) */
    if (x5a1_on && !RECORDING && !r5_rm) { uint32_t tp = a1_tap ? a1_tap : (a1_g1 ? 0x12u : 0u); if (tp) { EngDrvOut(0xC0F37014u, tp); a1g1_n++; if (a1_tap) a1tap_n++; } }   /* FX158 G1 / FX164 a1_tap: RAW odbocka (jen a1, nikdy REC) */
    uint32_t t0 = (uint32_t)get_us_clock();
    slr_t = t0; slr_n++;
    { uint32_t cr = MEM(0x25F1Cu + 0x34u) & 0x1FFFFFFFu; slr_to[slr_ton & 15u] = (int32_t)((regs[0] & 0x1FFFFFFFu) - cr); cz8_dt[slr_ton & 15u] = cz8_tstop ? (int32_t)(t0 - cz8_tstop) : -1; slr_ton++; }   /* CZ5: kam ML prave prezbroji ch4; CZ8: slurp − posledni STOP x5 (us) */
    if (r5_rm) r5_slr = regs[0] & 0x1FFFFFFFu;   /* FX232: skutecny cil slurpu (po presmerovani mlv_lite za REC) */
    if (raw2_on && x5a1_on && x5_o4(x5_wm) && !RECORDING && !r5_rm && &mlvl_fs0) {   /* CZ3: + 1799 */   /* FX187 RAW2: cil slurpu = buffer, ktery RD necte (r2_done ^ 1) */
        uint32_t fs = mlvl_fs0 & 0x1FFFFFFFu, g = &mlvl_fs0_gen ? mlvl_fs0_gen : 0u, fsz = &mlvl_fs0_sz ? mlvl_fs0_sz : 0u, d = regs[0] & 0x1FFFFFFFu, r1 = v1_rb;
        if (fs && r1 && fs != r1 && v1_full4 && fsz >= v1_full4 && d == r1) {   /* jen z vychoziho RAW1 (redirect mlv_lite nikdy neprebit) */
            if (g != r2_gen || fs != r2_fs) { r2_gen = g; r2_fs = fs; r2_ok = 1u; r2_inv++; if (r2_done) r2_done = 0; }   /* novy fs0 ⇒ RAW2 neplatny do 1. zapisu */
            uint32_t nt = (r2_done & 1u) ^ 1u;
            regs[0] = nt ? fs : r1; r2_tgt = nt; r2_wr = 1u; r2_n[nt]++; r2_act = 1u;
        } else { r2_skip++; r2_tgt = 0; r2_wr = 1u; }
    }
    slr_b = MEM(0xC0F04400u) & 1u;   /* ch4 (raw_write_chan 4 na 5D3.123) jeste bezi? */
    if (x5a1_on && cz8_tstop) { uint32_t d = t0 - cz8_tstop; if (d < 20000u && d > r4a_slmax) r4a_slmax = d; }   /* R4a: slurp po STOP x5 v a1 (max za fazi) */
    /* R4b1 v2 (FX227): rezervace „fiktivniho RD“ presunuta do STOP x5 (sw_stop_wait) — slurp je az po postu komprese (CBR_VSYNC pred raw_lv_vsync) */
    if (RECORDING && r0_tstop) { uint32_t d = t0 - r0_tstop; r0_sln++; if (d < r0_slmin) r0_slmin = d; if (d > r0_slmax) r0_slmax = d; if (d > 3800u) r0_sllate++; if (slr_b) r0_slb++; }   /* R0 */
    a1o_ev(6u, slr_b);   /* FX153: osa — slurp vstup (a1o_ev sam hlida hradlo a1o_on; mimo tester jen load + skok) */
    CZ9_EV(sl);
    cz10_sl = 1u;
    if (cz10_pend && !fx_pwr_ev) cz10_slurp();   /* CZ10 B: start RD az ted (po slurpu ML) */
    if (x5a1_on && v1_ts) { v1_pin = t0 - v1_ts; v1_pfl = (1u << 28) | (slr_b << 26); }   /* FX155: slurp v a1 (cas od STOP x5) */
    if (!slr_b) { a1o_ev(7u, 0u); V1_OUT(0u); return; }
    slw_busy++;
    if (!slw_on || !(lvfix_on || (slw_x5 && x5_act())) || RECORDING || ps.on) { a1o_ev(7u, 4u); V1_OUT(0u); return; }   /* FX151: + x5 1x1 jen s pakou slw_x5 */
    uint32_t d = 0, ab = 0;
    while ((MEM(0xC0F04400u) & 1u) && (d = (uint32_t)get_us_clock() - t0) < SLW_WAIT_US) { }
    if (MEM(0xC0F04400u) & 1u) {   /* zbytek RAW uz neprijde ⇒ cisty abort */
        AbortEDmac(4u); slw_ab++; ab = 1u;
        uint32_t ta = (uint32_t)get_us_clock();
        while ((MEM(0xC0F04400u) & 1u) && ((uint32_t)get_us_clock() - ta) < 200u) { }
        if (MEM(0xC0F04400u) & 1u) { slw_to++; ab |= 2u; }   /* abort nezabral */
    }
    d = (uint32_t)get_us_clock() - t0; slw_last = d; if (d > slw_max) slw_max = d;
    a1o_ev(7u, ab);   /* FX153: osa — slurp vystup (abort?) */
    V1_OUT((ab & 1u) << 27);   /* FX155 */
}
/* FX58 (08.10., GHIDRA): STOP cesta LVx1_StopPreproPath FF491EE8 → SSLT DRV Stop FF344FE0 → FF509F14 + 12× 0x80000000 = reset bloku
 * Shreku BEZ kontroly, zda zapis pyramidy ch 0x13/0x14 dobehl (Canon kontroluje jen 0x12 pro debug hlasku; dokonceni hlasi az CBR
 * FF344BA8/FF344B80 ⇒ 0x2D328/0x2D32C). Reset mezi poslednimi daty a koncem kanalu ⇒ kanal „bezi“ s poctem 0 navzdy (FX41b BLOK VISI)
 * = zviseni typu B; START (FF34554C) bezici kanal nerestartuje. Nativ 1280 r. konci davno pred STOPem, FIRE 2272 r. ~0,7 ms.
 * ⇒ hacek na vstup FF344FE0: v 1x3 FIRE, kdyz 0x13 nebo 0x14 jeste bezi (C0F26300/C0F26400 bit 0), cekat <= SHW_MAX_US na doběhnuti.
 * Zdrave snimky: oba stoji (kruh FX42 r 0) ⇒ zadne cekani. Statistika: kolikrat, nejdele, kolikrat timeout. */
#define SHW_ADDR   0xFF344FE0u
#define SHW_ORIG   0xE92D4010u   /* stmdb sp!,{r4,lr} (Ghidra disasm rom1_deep) */
#define SHW_MAX_US 400u
static int shw_on = 0, shw_ret = -99;   /* FX59: VYP — FX58 test: u visiciho STOPu 4/4 timeout (kanal nedostal data, ne useknuty konec) */
static volatile uint32_t shw_n = 0, shw_to = 0, shw_max = 0, shw_last = 0;
static void shw_hook(uint32_t *regs, uint32_t *stack, uint32_t pc)
{
    if (!shw_on || !lvfix_on || RECORDING || fx_pwr_ev) return;   /* FX81 */
    if (!((MEM(0xC0F26300u) | MEM(0xC0F26400u)) & 1u)) return;
    uint32_t t0 = (uint32_t)get_us_clock(), d = 0;
    while (((MEM(0xC0F26300u) | MEM(0xC0F26400u)) & 1u) && (d = (uint32_t)get_us_clock() - t0) < SHW_MAX_US) { }
    shw_n++; shw_last = d; if (d > shw_max) shw_max = d;
    if ((MEM(0xC0F26300u) | MEM(0xC0F26400u)) & 1u) shw_to++;
}
static fx42_e fx42_r[FX42_N]; static volatile uint32_t fx42_n = 0, fx42_dump_at = 0, fx42_ep = 0, fx42_giveup = 0;
static volatile uint32_t py_w7 = 0, py_r7 = 0, py_wp = 0, py_rp = 0, py_w7_lr = 0, py_r7_lr = 0, py_w7_t = 0, py_r7_t = 0;
static char py_w7_task[11], py_r7_task[11];
static fx42_e fx63_d[2][FX42_N]; static volatile uint32_t fx63_have = 0, fx63_done = 0, fx63_t[2];   /* FX63: kruh 0 = zdravy, 1 = laggy (pyramida po dvou) */
#if LVFIX_DIAG   /* CL1 */
static fx42_e fx42_d[FX42_N];
#endif
static volatile uint32_t fx42_have = 0;
static volatile uint32_t lat_prev = 0, lat_avg = 0, lat_n = 0, lat_t = 0; static volatile int32_t lat_dv = 0, lat_smax = 0, lat_smax_s = 0; static char lat_task[11];   /* DBG LAT */
/* DBG TASKS (08.10., FX53: pred zvisenim Shreku STOP +1,2 ms pozde, pak −1,35 ms; 2/2 epizody) — ZAZNAMNIK PREPINANI ULOH:
 * ML hacek dispecera DryOS (task_dispatch_hook, retezime predchozi) zapise (us, jmeno nove ulohy) do kruhu 64; pri POZDNIM STOPu
 * (dv > +400 us) se zkopiruje poslednich 24 prepnuti ⇒ BOOTFIX „TASKS LAT“: kdo bezel v ~2 ms pred pozdnim STOPem (napraska zdrzovatele). */
extern void (*task_dispatch_hook)();
static void (*ts_prev)() = 0; static volatile int ts_inst = 0;
#define TS_N 64
#define TS_CAP 24
typedef struct { uint32_t t; const char *nm; } ts_e;
static ts_e ts_r[TS_N]; static volatile uint32_t ts_n = 0;
static ts_e ts_cap[TS_CAP]; static volatile uint32_t ts_cap_stop = 0, ts_cap_n = 0, ts_cap_have = 0; static volatile int32_t ts_cap_dv = 0;
static void ts_hook(void *a, void *b, void *c)
{
    if (ts_prev) ((void (*)(void *, void *, void *))ts_prev)(a, b, c);
    if (!DBG(DBG_TASKS)) return;
    struct task *t = current_task;   /* 5D3 (stary DryOS): HIJACK_TASK_ADDR = current_task = nova uloha */
    ts_e *e = &ts_r[ts_n % TS_N]; ts_n++;
    e->t = (uint32_t)get_us_clock(); e->nm = t ? t->name : 0;
}
static void ts_install(void)   /* z rl_task, az kdyz zapnuto (lvdbg) */
{
    if (ts_inst || !DBG(DBG_TASKS)) return;
    ts_inst = 1; ts_prev = task_dispatch_hook; task_dispatch_hook = (void (*)())ts_hook;
}
static void ts_capture(uint32_t stop_us, int32_t dv)   /* ze STOP hacku pri pozdnim STOPu */
{
    if (!ts_inst || ts_cap_have) return;   /* 1 zachyt ceka na zapis z rl_task */
    uint32_t n = ts_n, k0 = n > TS_CAP ? n - TS_CAP : 0;
    for (uint32_t i = k0; i < n; i++) ts_cap[i - k0] = ts_r[i % TS_N];
    ts_cap_n = n - k0; ts_cap_stop = stop_us; ts_cap_dv = dv; ts_cap_have = 1;
}
static volatile uint32_t fx44_ep = 0, fx44_t = 0, fx44_p13 = 0, fx44_p14 = 0, fx44_r = 0, fx44_ch4 = 0;   /* FX44: kazda epizoda zviseni (trvala diagnostika) */
static uint32_t fx41_blk[2][66]; static volatile uint32_t fx41_have = 0, fx41_t[2];
static void fx41_snap(int k) { for (int i = 0; i < 32; i++) { fx41_blk[k][i] = MEM(0xC0F26300u + 4u * i); fx41_blk[k][32 + i] = MEM(0xC0F26400u + 4u * i); }
    fx41_blk[k][64] = MEM(0x2D328u) | (MEM(0x2D32Cu) << 8); fx41_blk[k][65] = MEM(0xC0F26808u); fx41_t[k] = (uint32_t)get_ms_clock(); fx41_have |= 1u << k; }
/* PX7 (04.10.): prah zdraveho FIRE (celych snimku developu za s). Dosud 12 (boot: nezdravy 7–8 sn/s). Data: ~110 zaznamu
 * „PO REC“ v LVR = zdravy 24–34, nikdy min; PX6 navrat do 1x3 prosel s 13 ⇒ user: 1x3 laggy, pak zaseknute ⇒ 20. */
#define FIRE_FULL_MIN 20u
static volatile uint32_t dv_s_full = 0, dv_s_part = 0, dv_s_drop = 0, dv_s_other = 0;                            /* BETA8: posledni sekunda */
static int wd_menu = 0;   /* PLAY8: watchdog ON/OFF v menu, default OFF (user) */
static int wd_test_menu = 0; static volatile uint32_t wd_test_t = 0, wd_test_n = 0;                                 /* BETA8: test watchdogu */
static volatile uint32_t wd_pend = 0, wd_warn_n = 0;   /* BETA9: odchylka zjistena za REC ⇒ oprava hned po REC */
static volatile uint32_t ply_arm, ply_n;   /* PLAY1 predbezne */
static volatile uint32_t e2_state, e2_rows_i; static volatile uint32_t e2_rows_after[4];
static void e2_rollback(void);
static int e2_ret; static volatile uint32_t e2_arm, e2_kick, e2_rd_n;   /* PLAY2b predbezne */
static volatile uint32_t wd_frozen = 0, e3_left, e2_arm;   /* PLAY4e */
/* MD2: zdravy FIRE = nabity, zivy rezim, posledni sekunda >= FIRE_FULL_MIN celych snimku developu, posledni snimek cely, obraz bezi.
 * Jedine kriterium pro boot screen, obnovu po REC (pr_state) a api healthy (drive 3 kopie, R8). */
static inline int fire_healthy(void)
{
    return pset_armed && decl_gate() && dv_s_full >= FIRE_FULL_MIN && dv_lastrows >= LM->rows_full && dv_lastrows != 0xFFFFu && !wd_frozen
        && pyr_bad_s < PYR_BAD_SEC;   /* FX56; FX64: jen TRVALE opakovani (>= 3 s v kuse) — kratke vypadky pri zatezi (ukladani po REC, vypis na kartu) ne */
}
static volatile uint32_t fz_half = 0;   /* CL10: 1 = stoji horni cast (r. < 1318), 2 = stoji spodni (>= 1318) — jen hlidac */
/* MOD56: vadny (roztrzeny) snimek k zahodit v mlv_lite PRED kompresi — mlv_rec_skip_frames je exportovana (mlv_snd ji vola),
 * process_frame ji testuje drive nez vybere slot/posle kompresi. Dynamicky (lvfix se nacita pred mlv_lite). */
/* MOD57: module_get_symbol na 5D3 NEJDE (CONFIG_TCC_UNLOAD ⇒ module_state NULL, MOD56 skip_fn 0) ⇒ slaby import pri linkovani
 * (moduly se linkuji naraz; tak silent.c importuje mlv_fill_* z mlv_lite). Bez mlv_lite zustane ret_0 ⇒ nic. */
extern WEAK_FUNC(ret_0) void mlv_rec_skip_frames(uint32_t count);
extern WEAK_FUNC(ret_0) uint32_t * crop_rec_sio_stats(void);   /* PL72: mereni CM7 (ADTG/CMOS hooky v okne) */
static uint32_t sio0[12], sio1[12], sio_ok = 0;
extern WEAK_FUNC(ret_0) uint32_t mlv_rec_register_cbr(uint32_t event, void *cbr, void *ctx);   /* PL68 */
static void pr_stopped_cbr(uint32_t ev, void *ctx, void *hdr)   /* PL68: MLV_REC_EVENT_STOPPED (1<<3), konec cleanup mlv_lite (po ResumeLiveView) */
{
    if (ev & (1u << 3)) { pr_state = 1; pr_t = (uint32_t)get_ms_clock(); pr_n++; pr_bounce = 0; pr_full0 = pr_rows0 = pr_full1 = 0; pr_why = 0; }
}
static void (* volatile sk_fn)(uint32_t) = 0;
#define SKIP_ON 0   /* MOD69: zahazovani VYP (user: nezahazovat; MOD68 ustaleny stav 0 timeoutu) */
/* PL65 (04.10.): ASSERT mlv_lite.c:2828 pri REC = START zaznamu — 1. snimek dostane jen ~38 r. RAW (fl4), dalsi fl0/r4095,
 * pak „Compression error -3 at frame 1“ (FIRE_BETA i PL50/PL64, logy 03.–04.10.; kazdy klip nahodne, ne „3. klip“).
 * Zahodit vadny snimek JEN v prvnich RS_START_N snimcich klipu (= zaznam zacne o snimek pozdeji, uprostred klipu se dal NEzahazuje). */
#define RS_START_N 4u
#ifndef LVFIX_BUILD
#define LVFIX_BUILD "dev"   /* ID buildu dodava Makefile z `git describe` (TODO #11) */
#endif
static volatile uint32_t rs_n = 0, rs_was = 0, rs_sk = 0, sw_early = 0;   /* PL69: sw_early = predcasne aborty r<2375 */   /* snimku (STOP listu) od startu REC, zahozeno na startu */
#define SK_OK() (SKIP_ON || rs_n <= RS_START_N)
/* PL86 (04.10.): zahazovani vadnych snimku NA STARTU klipu i v NATIVNIM rezimu (Crop mood 3x3 = crop_rec OFF, x1). Brana PL84/85:
 * 3x3 klipy (lvfix vyp, fix=0) — snimky 1 a 3 jen 38 r. RAW (ch4 bezi pri STOPu, fl4), dalsi cele ⇒ CE -3 / ASSERT mlv_lite.c:2828
 * = TATAZ porucha startu klipu jako PL65 v 1x3, jen hradlo bylo lvfix_on. Ostatni crop rezimy (3K, 3.5K...) ne — prahy radku
 * jsou z 1x3, tam neovereno. */
#define SK_MODE() (lvfix_on || (&crop_preset_index && crop_preset_index == 0 && lv_dispsize == 1))
static volatile uint32_t sk_n = 0;
#define TBX_N   400u
#define TBX_CAP 2u
typedef struct { uint32_t t0, dst0, n, tstart, tsed, dsed, fi; uint32_t dt[TBX_N], p[TBX_N], d[TBX_N]; uint8_t a[TBX_N]; } tbx_t;
static tbx_t * volatile tbx = 0;               /* TBX_CAP zaznamu, malloc pri startu REC */
static volatile int tbx_act = -1; static volatile uint32_t tbx_used = 0;
static volatile uint32_t sw_dst4_t = 0;        /* cas posledniho SetEDmac(4) */
/* MOD55: KDO vola SetEDmac(4,…)? MOD54: za REC je tabulka Cartridge Rec_HD 0xFF93F490 (+4 = stub) a presto
 * SetEDmac(4, 0x16000064) chodi dal ⇒ jina cesta nez Flicker_StartPath. Unikatni (volajici) + pocty, za REC zvlast. */
#define S4_N 12
static volatile uint32_t s4_ca[S4_N], s4_d[S4_N], s4_n[S4_N], s4_nrec[S4_N], s4_used = 0, s4_over = 0;
static inline void s4_note(uint32_t ca, uint32_t dst, int rec)
{
    uint32_t i;
    for (i = 0; i < s4_used; i++) if (s4_ca[i] == ca) break;
    if (i == s4_used) { if (s4_used >= S4_N) { s4_over++; return; } s4_ca[i] = ca; s4_d[i] = dst; s4_n[i] = 0; s4_nrec[i] = 0; s4_used++; }
    s4_n[i]++; if (rec) s4_nrec[i]++;
    s4_d[i] = dst;
}
/* MOD41: casovani Canon ReadOutDone obsluhy (STOP list → START list) + zahozene snimky (mezera START > 60 ms) */
static volatile uint32_t hd_tstop = 0, hd_tstart = 0, hd_max = 0, hd_skip = 0, hd_n = 0, hd_gapmax = 0;
/* MOD50 — PO SNIMCICH pri REC: vystupni velikost kodéru JPCORE (TTL ctx 0x315dc+0x34 = 0x31610, pise ji jen
 * JpCoreCompleteCBR ff3dcbc8) + vysledek cekani. H1 stale give ⇒ stejna hodnota 2x po sobe; H2 preteceni ⇒ odlehla velikost. */
#define FR_N 420
static volatile uint32_t fr_on = 0, fr_n = 0;
static uint32_t fr_t[FR_N], fr_f[FR_N], fr_sz[FR_N];
static uint32_t fr_us[FR_N], fr_st[FR_N], fr_hk[FR_N], fr_cn[FR_N];   /* MOD61: nase hooky v okne, Canon cast (START - konec naseho cekani) */   /* MOD60: cas STOP listu (us) a nasledujiciho START listu */
static inline void fr_note(uint32_t fl, uint32_t r, uint32_t w)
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
static void win_open(void)
{
    in_win = 1;   /* MOD64 */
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
static void hd_start_note(uint32_t *b)
{
    if ((((uint32_t)b) & 0x0FFFFFFFu) != (0xFF95C2F8u & 0x0FFFFFFFu)) return;   /* START list prepro */
    uint32_t t = (uint32_t)get_us_clock();
    if (hd_tstop) { uint32_t d = t - hd_tstop; hd_lastwin = d; if (d < 100000u && d > hd_max) hd_max = d; }   /* PL71: hd_lastwin */
    if (hd_tstart) { uint32_t g = t - hd_tstart; if (g < 2000000u) { if (g > 60000u) hd_skip++; if (g > hd_gapmax) hd_gapmax = g; } }
    hd_tstart = t; hd_n++;
    if (!RECORDING && hd_tstop && t - hd_tstop > 2700u && t - hd_tstop < 100000u) wd_late++;   /* BETA7 info */
    { int k = tbx_act; if (k >= 0 && tbx && !tbx[k].tstart) tbx[k].tstart = t - tbx[k].t0; }   /* MOD52 */
    if (fr_on && fr_n > 0 && fr_n <= FR_N && !fr_st[fr_n - 1]) fr_st[fr_n - 1] = t;   /* MOD60 */
    if (fr_on && fr_n > 0) win_close(t, fr_n - 1);   /* MOD61 */
    in_win = 0;   /* MOD64 */
}
/* ═══ MOD52 — TB SONDA PO TIMEOUTU (diagnosticky build, 1 beh) ═══════════════════════════
 * MOD51: abort ch4 -3 nezrusil (20→14), k+1 dal rows 0. Agent: AbortEDmac je ASYNCHRONNI (+0x34, dokonceni az
 * v preruseni) ⇒ prearm mlv_lite hned po abortu = zavod. Otazka: posledni ~25–45 r. snimku k jsou ZTRACENE,
 * nebo UVIZLE a dotecou se Startem dalsiho snimku (jako nativne 3–6 r., TB 27.09.)? ⇒ HP timer 100 us × 400
 * (40 ms) od timeoutu: ukazatel ch4 (C0F04408), bezi (C0F04400 b0), aktualni cil ze SetEDmac(4) a cas prearmu.
 * Jen cteni. ABORT_ON 0 ⇒ chovani = MOD50. Alokace malloc v rl_task (task kontext), ne za behu LV. */
/* ═══ MOD59 — CASOVA OSA KANALU PRI REC (kruhovy buffer, zmrazeni pri timeoutu) ═══════════════════════
 * Otazka usera: je to opravdu zatez FIRE (develop/pyramida) na konci RAW snimku, a da se casove posunout (var. 5)?
 * HP timer 150 us PRUBEZNE za REC: ukazatel (+8) a bezi (+0 b0) kanalu 4 RAW, 0x0A develop-OUT, 0x0B, 0x12 CRAW,
 * 0x13/0x15 pyramida SSLT, 0x18 Hiv + cil ch4. Zmrazeni 6 ms po udalosti: #ref = normalni snimek (fr 60), dalsi = timeouty.
 * Jen cteni. 3 zaznamy × 450 vzorku (67 ms). */
#define RG_N   450u
#define RG_CH  7u
#define RG_CAP 3u
typedef struct { uint32_t kind, fi, trig, end, tot; uint32_t dt[RG_N]; uint32_t p[RG_N][RG_CH + 1]; uint8_t a[RG_N]; } rg_t;
static rg_t * volatile rg = 0;
static volatile int rg_run = 0, rg_cur = 0, rg_ref = 0;
static volatile uint32_t rg_idx = 0, rg_post = 0, rg_used = 0, rg_t0 = 0;
static void rg_trigger(uint32_t kind)   /* 0 = normalni reference, 1 = timeout */
{
    if (!rg_run || !rg || rg_post) return;
    if (kind == 0) { if (rg_ref || fr_n != 60u) return; rg_ref = 1; }
    if (rg_idx < RG_N) return;   /* ring jeste neni plny (malo historie) */
    rg_t *b = &rg[rg_cur]; b->kind = kind; b->fi = fr_n; b->trig = rg_idx;
    rg_post = 40;                /* 6 ms po udalosti */
}
static volatile uint32_t sk_n0 = 0, sk_n4 = 0, sk_prev = 0;   /* sk_prev: predchozi snimek byl vadny */
static void sk_bad(int ab)   /* MOD58: vadny snimek mimo timeout — (abort ch4 kdyz bezi) + zahodit v mlv_lite */
{
    if (!RECORDING || !sk_fn || !SK_MODE() || !SK_OK()) return;   /* PL65: mimo start klipu jen pri SKIP_ON; PL86 SK_MODE */
    sk_prev = 1; rs_sk++;
    if (ab && (MEM(0xC0F04400u) & 1u)) {
        AbortEDmac(4);
        uint32_t ta = (uint32_t)get_us_clock();
        while ((MEM(0xC0F04400u) & 1u) && ((uint32_t)get_us_clock() - ta) < 200u) { }
        sw_ab++; if (MEM(0xC0F04400u) & 1u) sw_abf++;
    }
    sk_fn(1); sk_n++; if (ab) sk_n4++; else sk_n0++;
}
/* SER1 (02.10.) — SERIE TESTU PREHRAVANI v jednom zapnuti (spec PLAN_SERIE_TESTU_PREHRAVANI_2026_10_02). Mimo serii ser_on = 0 ⇒ PLAY43. */
#define SV_PAD_OFF  1u   /* T5: IN-B bez pad rezimu */
#define SV_ALT_SRC  2u   /* T2: zdroj stridave src / src+280 B (doplnkova sachovnice) */
#define SV_ALT_SET  4u   /* T4: adresy sad pyramidy stridave A/B po snimcich (substituce v engio/listu) */
#define SV_NO_CH4AB 8u   /* T3: bez abortu ch4 (raw OFF) — jen pocitat, kdyz ch4 bezi */
#define SV_NO_870   16u  /* T1b: 38870/3887C nepsat (kopie A→B) — SER1: zkoseni 0 */
#define SV_P4096    64u
#define SV_SPLIT   128u
#define SV_TA      256u  /* SER15 T-A: zdroj = pamet → ctecka 085D0 (RD 0x2A na RCon8) → prepro → Shrek IN-A (nativni LV topologie) */
#define TA_ON() (ser_on && (ser_fl & SV_TA))
#define SV_TB     1024u  /* SER17 TA2-1: recept S0 (DSUNPACK 08060, port 2), jen Shrek IN-B → IN-A (3801C=0x22, pad do A) */
#define SV_TBN    2048u  /* SER17: s SV_TB nechat SSLT p1/p2 nativni (jinak p1=4 port 2, p2=0x10011 IN-A) */
#define TB_ON() (ser_on && (ser_fl & SV_TB))
#define SV_SEQ    4096u  /* SER24: zdroj = sekvence dekodovanych snimku (ser_seq[e3_done % ser_seq_n]) */
/* DC1 (06.10.) — SERIE D: svisla DECIMACE nahledu v ctecim deskriptoru RD 0x2A (jedina koherentni paka pred developem,
 * memory project_BUDOUCI_nahled_decimace_a_vysoke_rozliseni_2026_10_06). Geometrie Shreku/developu BEZE ZMENY (= TB1), meni se jen off1b/ya/yn/off3. */
#define SV_LIVE   8192u   /* zdroj = ML RAW buffer od r. 0 (posledni zivy snimek, skutecne barvy) — bez sachovnice */
#define SV_DEC3  16384u   /* off1b = 2·xb ⇒ kazdy 3. radek (lichy krok ⇒ Bayer zachovan); yb beze zmeny ⇒ cte za konec snimku */
#define SV_DEC2  32768u   /* off1b = xb ⇒ kazdy 2. radek (KONTROLA: sudy krok ⇒ Bayer rozbity, cekame spatne barvy) */
#define SV_DEC3S 65536u   /* DEC3 ve skupinach: ya+1 = 780 r., yn = 2, off3 skok na zacatek ⇒ 3× tentyz decimovany snimek, nic za koncem */
static volatile uint32_t dc_rb[3] = { 0, 0, 0 };
static volatile uint32_t hr_step = 1, hr_n = 0, hr_skip = 0; static volatile int32_t hr_row0 = 0;   /* DC2: decimace sezeni prehravace (api hw_rd) */   /* R7: zpetne cteni RD 0x2A po SetEDmac: +0x0C (xb/yb), +0x14 (ya/yn?), +0x28 (off3) */
static volatile uint32_t dc_off1b = 0, dc_ya = 0, dc_yn = 0, dc_yb = 0, dc_skip = 0; static volatile int32_t dc_off3 = 0; static volatile uint32_t dc_span = 0, dc_src = 0;
static uint8_t *ser_seq[32]; static volatile uint32_t ser_seq_n = 0, ser_seq_hold = 1;
/* SER29/PL1: stav sezeni prehravace (zdroj displeje ps.show = posledni dekodovany snimek, nekesovana adresa) — sdileny s lvplay */
static struct lvfix_play_state ps;
static const struct lvfix_client *cl = 0;   /* registrovany prehravac (lvplay) */
#define SV_TA2     512u  /* SER16 TA2: + crossbar C0F370xx foto hodnoty (37070=0x1C12, 37078=0x4181205, 3707C=0x12, 37074=0x180012) */
static uint32_t ta2_save[4];  /* SER13 T-C: RD ve 2 polovinach s mezerou 5 ms */  /* SER9 T2: zdroj s rozteci 4096 B (RD off1b 456) */
#define SV_EXT_SRC  32u  /* SER2 D4: zdroj = dekodovany MLV snimek (ser_ext), ne sachovnice */
static volatile uint32_t ser_on = 0, ser_fl = 0, ser_base_ok = 0, ser_alt_sub = 0, ser_ch4_seen = 0, ser_conn1_bad = 0, ser_conn1_last = 0;
static volatile uint32_t ser_cf = 0, ser_cs = 0;
static volatile uint32_t ser_rec = 0;
static const uint32_t *dlv_excl = 0;   /* SER13: registry navic vyrazene ze START/STOP kopie */   /* SER11: zaznam Canon zapisu (m15) za dekodu v LV */
static uint32_t *m15_buf; static volatile uint32_t m15_n, m15_t0;
static volatile int ser_idx = 0; static volatile uint32_t ser_vi = 0;
static volatile uint32_t ser_xreg = 0, ser_xval = 0; static const uint32_t *volatile ser_xl = 0;
static volatile uint32_t ser_r38870 = 0x08E70207u, ser_r3887C = (16u + 486u) << 16 | 16u;
static uint32_t ser_b14[6], ser_b37274 = 0, ser_bp1 = 0, ser_bp2 = 0;
static volatile uint32_t e3_done, e3_route;
#define SER_ALTREG(r) ((r) == 0xC0F3845Cu || (r) == 0xC0F3847Cu || (r) == 0xC0F3848Cu || (r) == 0xC0F384ACu || (r) == 0xC0F384BCu || \
                       (r) == 0xC0F384DCu || (r) == 0xC0F384ECu || (r) == 0xC0F3850Cu || (r) == 0xC0F3851Cu || (r) == 0xC0F3853Cu)
/* X5R (FX149 recon a1, 14.10.): PASIVNI citac STOP listu prepro (x1 0xFF95C360 / kandidat x5 = *(*(0x32958+8)+0x14), ROM LVx5_StopPreproPath 0xFF494994)
 * jen za okna testeru (x5r_on, 2 s) — overi, ktery seznam v x5 ukoncuje snimek (podminka pro e2_rollback HW cesty v x5). Nic nemeni. */
static void sw_stop_wait(uint32_t *b)
{
    if (RECORDING && (((uint32_t)b) & 0x0FFFFFFFu) == (0xFF95FD6Cu & 0x0FFFFFFFu)) {   /* R0: STOP x5 za REC (pasivne, 3 cteni) */
        uint32_t run = MEM(0xC0F04400u) & 1u, r = sw_rows(), h = (int)raw_info.height > 0 ? (uint32_t)raw_info.height : 0u;
        r0_n++; if (run) r0_run++;
        if (r == 0xFFFFu) r0_inv++;
        else { if (r < r0_rmin) r0_rmin = r; if (r > r0_rmax) r0_rmax = r; uint32_t d = h > r ? h - r : 0u; r0_b[d <= 2u ? 0 : d < 32u ? 1 : d < 256u ? 2 : 3]++; }
        r0_tstop = (uint32_t)get_us_clock();
        if (r5_keep && !r5_dl && &mlvl_rx && &mlvl_ry && mlvl_rx > 0 && mlvl_ry > 0) {   /* FX232: termin komprese = STOP + 44,6 ms − T_c − 0,7 ms (T_c ≈ 1,8 + 5,17 ms/Mpx [M FX214]) */
            const uint32_t kp = (uint32_t)mlvl_rx * (uint32_t)mlvl_ry / 1000u; r5_tc = 1800u + kp * 517u / 100u;
            { const uint32_t tcl = r5_tc + r5_tc / 16u; r5_dl = (tcl + 4000u < 44600u) ? 44600u - 1000u - tcl : 1u; } if (r5_dl > 30000u) r5_dl = 30000u; }   /* FX233: T_c ×1,06 + 1 ms (FX232 [M] 2.39 T_c 25,9 vs odhad 24,85) */
        const uint32_t r5res = (r5_keep && x5a1_on && e3_left > 1u && r5_dl >= 3000u) ? 1u : 0u;   /* FX232: RD tohoto snimku pobezi ⇒ komprese pocka na jeho konec */
        if ((r4b1_on || r5res) && r4b_sem && &crop_cm_norec && crop_cm_norec && !fx_pwr_ev) {   /* R4b1 v2: fiktivni RD snimku = STOP + 2,9 … 8,9 ms (komprese predchoziho snimku ceka) */
            r4b_arm++; r4b_pend = 1; if (r5res) r5_res++;
            if ((uint32_t)SetHPTimerAfterNow(r5res ? (int)r5_dl : 8900, r4b_tick, r4b_tick, 0) & 1u) { r4b_hpbad++; r4b_pend = 0; }
        }
    }
    if (x5r_on) { uint32_t a = ((uint32_t)b) & 0x0FFFFFFFu; x5r_nall++; if (x5r_l5 && a == (x5r_l5 & 0x0FFFFFFFu)) x5r_n5++; else if (a == (0xFF95C360u & 0x0FFFFFFFu)) x5r_n1++; }
    if (x5a1_stop && (((uint32_t)b) & 0x0FFFFFFFu) == (x5a1_stop & 0x0FFFFFFFu)) {   /* X5A (FX152): STOP list x5 (0xFF95FD6C, obsah = x1 0xFF95C360 [K]) */
        {   uint32_t k = cz8_n++ & 15u, cb = MEM(0x25F1Cu + 0x34u) & 0x1FFFFFFFu;   /* CZ8 pasivne (3 cteni): ch4 pri STOP i v nativu + cas STOP pro slurp */
            cz8_so[k] = (int32_t)((MEM(0xC0F04408u) & 0x1FFFFFFFu) - cb); if (MEM(0xC0F04400u) & 1u) cz8_run |= 1u << k; else cz8_run &= ~(1u << k);
            { cz9_t *e = &cz9_r[(k + 1u) & 15u]; e->ss = 0; e->la = 0; e->st = 0; e->eo = 0; e->rd = 0; e->sl = 0; e->c4 = cz8_so[k]; }   /* CZ9: zaznam okna po tomto STOP (index cz8_n) */
            cz10_sl = 0;
            cz8_tstop = (uint32_t)get_us_clock(); }
        if (cz7_on && x5a1_on && !fx_pwr_ev && !RECORDING && (x5a1_wt == 1795u || x5a1_wt == 1799u) && (MEM(0xC0F04400u) & 1u)) {
            /* CZ7 (= MOD39/MOD56 FIRE v x1, research RE 27.09.: StopPreproPath da prepro do resetu ⇒ RAW radky, ktere jeste neprosly, uviznou do STARTu dalsiho snimku
             * ⇒ posun RAW = sum / zarolovany obraz [M FX206/FX207 3.5K: ch4 pri STOP stridave hotovo / jeste tece 10–38 r.]): pred Canon STOP listem pockat, dokud ch4 TECE
             * (ukazatel se hybe); stoji-li 50 us (= proud skoncil, ch4 ceka jen na chybejici radky) nebo strop 1000 us ⇒ dal (V1 abort jako dosud). Jen 3.5K a1, ne REC, ne po vypinaci. */
            uint32_t t0 = (uint32_t)get_us_clock(), lp = MEM(0xC0F04408u), tl = t0, now = t0, pre = lp;
            while (MEM(0xC0F04400u) & 1u) {
                now = (uint32_t)get_us_clock(); uint32_t p = MEM(0xC0F04408u);
                if (p != lp) { lp = p; tl = now; }
                else if (now - tl > 50u) break;
                if (now - t0 > 1000u) { cz7_to++; break; }
            }
            uint32_t w = now - t0, mv = (lp & 0x1FFFFFFFu) - (pre & 0x1FFFFFFFu);
            cz7_n++; if (mv) { cz7_nmv++; if (mv > cz7_mvmax) cz7_mvmax = mv; }
            if (w > cz7_wmax) cz7_wmax = w;
            cz7_wsum += w;
        }
        if (a1s_end == 1u) { a1s_rb1 = (uint32_t)shamem_read(0xC0F383D4u); a1s_end = 2u; }   /* FX166: stin okna v 1. STOP po konci a1 (crop_rec uz zapsal) */
        if (x5a1_cnt) x5s_ev(3u);
        a1o_ev(0u, 0u);   /* FX153: osa — reference (Stop ff331178, uz po C3EC ctx+0x3C = 0) */
        a1p_stop(x5a1_on && (TB_ON() || a0_s3) && e2_state == 2u && e3_left > 1u);   /* FX164: plocha prepro v a1 / navrat; FX164b: hradlo = snimek a1 bezi a dalsi bude a1 (pred e2_rollback); FX223: i v sezeni B3 (ne-TB) — P+H jsou na strane RAW, ne vstupu Shreku */
        if (x5a1_on && !fx_pwr_ev) {   /* = PLAY2 v x1: konec snimku testu (pravidlo 1: po vypinaci nic) */
            x5a1_stops++;
            v1_stop();   /* FX155: ch4 per snimek + paka V1 (abort jen kdyz a1_v1 a ch4 bezi) — pred rollbackem HW cesty */
            if (e2_state == 2u) e2_rollback();
            else if (e2_state == 3u && e2_rows_i < 4u) e2_rows_after[e2_rows_i++] = dv_lastrows;
            if (r5_rm) { r5_done = r5_slr; if (!a1p_on && !a1h_on) r5_rmstops++; }   /* FX232: snimek N je v cili posledniho slurpu; REC rezim RAW potvrzen (P/H vraceny) */
            if (a1s_req) { if (&crop_x5_a1win) crop_x5_a1win = 1; a1s_req = 0; a1s_tarm = (uint32_t)get_us_clock(); e2_arm = 1; }   /* FX166 P1S: okno a1 + start v TEMZE haku (pravidlo 7) */
            if (o4l_ab && x5a1_wt == 1639u && &crop_x5_8024 && !a1_8024 && !x5_live8024) { const int v = (o4l_req && (!RECORDING || r5_keep) && e3_left > 1u) ? (int)O4L_W : 0; if (crop_x5_8024 != v) { crop_x5_8024 = v; o4l_sw++; } }   /* FX229 O4L: IN-A W od dalsiho snimku (crop_rec v okne STOP→START, jako okno P1S) */
        }
        return;
    }
    if ((((uint32_t)b) & 0x0FFFFFFFu) == (0xFF95C360u & 0x0FFFFFFFu)) hd_tstop = (uint32_t)get_us_clock();   /* MOD41 */
    if ((((uint32_t)b) & 0x0FFFFFFFu) != (0xFF95C360u & 0x0FFFFFFFu)) return;
    sw_n++;
    {   /* BETA8: kolik radku develop (ch 0x0A, C0F04A08) vyrobil v tomto snimku — A 0x4C580000 / B 0x51680000, 3808 B/r. (1 cteni) */
        uint32_t p = MEM(0xC0F04A08u) & 0x3FFFFFFFu, rows = 0xFFFFu;
        if (p >= 0x0C580000u && p < 0x0C580000u + 0x880000u) rows = (p - 0x0C580000u) / 3808u;
        else if (p >= 0x11680000u && p < 0x11680000u + 0x880000u) rows = (p - 0x11680000u) / 3808u;
        if (p == dv_lastp) { dv_drop++; fx36_dvd++; } else if (rows == 0xFFFFu) dv_other++; else if (rows >= LM->rows_full) { dv_full++; ser_cf++; } else dv_part++;
        dv_lastp = p; dv_lastrows = rows; ser_cs++;   /* SER1: kumulativni (celych snimku developu / STOPu) */
    }
#if LVFIX_DIAG   /* CL1: mereni odlozeno (vychozi 0) */
    {   static const uint32_t lb[4] = { 0x07000000u, 0x070AF000u, 0x0715E000u, 0x0B546800u };   /* FX36: display buffery (FX27 db[]) */
        uint32_t c5 = MEM(0xC0F04508u) & 0x0FFFFFFFu, k = 8u;
        for (uint32_t q = 0; q < 4u; q++) if (c5 >= lb[q] && c5 < lb[q] + 0xAF000u) { k = q; break; }
        if (k != fx36_lcd_k) { fx36_lcd_k = k; fx36_lcd++; } }
#endif   /* LVFIX_DIAG */
    {   static uint32_t l13 = 0, l14 = 0; uint32_t a = MEM(0xC0F26308u), c = MEM(0xC0F26408u);   /* FX37 */
        if (a == l13) fx37_s13++;
        if (c == l14) fx37_s14++;
        l13 = a; l14 = c; }
#if LVFIX_DIAG   /* CL1: mereni odlozeno (vychozi 0) */
    {   static uint32_t l18 = 0; uint32_t h = MEM(0xC0F26808u);   /* FX38 */
        if (MEM(0xC0F26300u) & 1u) fx38_r13++;
        if (MEM(0xC0F26400u) & 1u) fx38_r14++;
        if (h != l18) fx38_m18++;
        if (MEM(0x2D328u)) fx38_c13++;
        if (MEM(0x2D32Cu)) fx38_c14++;
        {   int hang = ((MEM(0xC0F26300u) & 1u) && !MEM(0x2D328u)) || ((MEM(0xC0F26400u) & 1u) && !MEM(0x2D32Cu));   /* FX39 */
            if (DBG(DBG_LAT)) {   /* DBG LAT (08.10., FX52: pred zvisenim snimek +0,9 ms pozde a dalsi −1,1 ms) — hlidac zpozdeni STOPu:
                                     * dt mezi STOPy vs prumer; odchylka > 400 us ⇒ zapamatovat (kdy, o kolik, kdo byl prerusen / bezel) */
                uint32_t tu = (uint32_t)get_us_clock(), dt = lat_prev ? tu - lat_prev : 0; lat_prev = tu;
                if (dt > 30000u && dt < 60000u) {
                    if (!lat_avg) lat_avg = dt; else lat_avg = (lat_avg * 15u + dt) / 16u;
                    int32_t dv = (int32_t)dt - (int32_t)lat_avg;
                    if (dv > 400 && DBG(DBG_TASKS)) ts_capture(tu, dv);   /* DBG TASKS: kdo bezel pred pozdnim STOPem */
                    if (dv > 400 || dv < -400) { lat_n++; lat_t = (uint32_t)get_ms_clock(); lat_dv = dv;
                        const char *tn = get_current_task_name(); int i = 0; if (tn) for (; i < 10 && tn[i]; i++) lat_task[i] = tn[i]; lat_task[i] = 0; }
                    if (dv > lat_smax) { lat_smax = dv; }
                    if (-dv > lat_smax) { lat_smax = -dv; }
                    if (dv > lat_smax_s) { lat_smax_s = dv; }
                    if (-dv > lat_smax_s) { lat_smax_s = -dv; } } }
            if (DBG(DBG_SHREK)) {   fx42_e *e = &fx42_r[fx42_n % FX42_N]; fx42_n++;   /* FX42: kruh po snimcich (DBG Shrek hang guard) */
                e->t = (uint32_t)get_us_clock(); e->ch4p = MEM(0xC0F04408u); e->ch4st = (uint8_t)(MEM(0xC0F04400u) & 1u); e->p13 = MEM(0xC0F26308u); e->p14 = MEM(0xC0F26408u);
                e->p0a = MEM(0xC0F04A08u); e->r = (uint8_t)((MEM(0xC0F26300u) & 1u) | ((MEM(0xC0F26400u) & 1u) << 1)); e->c = (uint8_t)((MEM(0x2D328u) ? 1u : 0u) | (MEM(0x2D32Cu) ? 2u : 0u)); e->h = (uint8_t)hang;
                {   uint32_t tn = e->t; e->sl = slr_t ? tn - slr_t : 0xFFFFFFFFu; e->sln = (uint8_t)(slr_n - slr_prev_n); slr_prev_n = slr_n; e->sb = (uint8_t)slr_b; }   /* FX57, FX59 b = ch4 bezel pri startu slurpu */
                e->w7 = (uint8_t)py_w7; e->r7 = (uint8_t)py_r7; e->wp = (uint8_t)py_wp; e->rp = (uint8_t)py_rp; py_w7 = 0; py_r7 = 0;   /* FX63 */
                {   static uint32_t warm = 0, prevh = 0;   /* FX44: vyzbrojit az po 10 s zdraveho FIRE (FX43: falesny zachyt prechodu nativ→FIRE pri bootu) */
                    if (!hang && is13_cache) warm++; else if (!hang) warm = 0;   /* FX46: ZADNY shamem_read v STOP hacku (FX44/45: per-snimek shamem_read
                                                                     * zdrzel okno STOP→START ⇒ sady pyramidy A/B se prestaly stridat, s13 436/30 s vs 4–19) */
                    if (hang && !prevh && warm >= 240u) { fx44_ep++; fx44_t = (uint32_t)get_ms_clock(); fx44_p13 = e->p13; fx44_p14 = e->p14; fx44_r = e->r; fx44_ch4 = e->ch4p; }
                    if (hang && warm >= 240u && !fx42_have && !fx42_dump_at) fx42_dump_at = fx42_n + 8u;
                    prevh = (uint32_t)hang; }   /* zachytit i 8 snimku PO zacatku (1. epizoda) */
                if (fx42_dump_at && fx42_n >= fx42_dump_at && !fx42_have) { for (uint32_t i = 0; i < FX42_N; i++) fx42_d[i] = fx42_r[(fx42_n + i) % FX42_N]; fx42_have = 1; } }
            if (!hang) { fx39_hang = 0; fx42_ep = 0; if (!(fx41_have & 1u) && sw_n > 480u) fx41_snap(0); }   /* FX41b: zdravy ~20 s */
            else if (++fx39_hang >= 2u && lvfix_on && !RECORDING && !ps.on && !ser_on) { if (!(fx41_have & 2u)) fx41_snap(1);
                if (FX39_ON && fx42_ep < 3u) { fx39_rearm(); fx42_ep++; } else if (FX39_ON && fx42_ep == 3u) { fx42_ep++; fx42_giveup++; }   /* FX42: max 3× za epizodu */
                fx39_hang = 0; } }
        l18 = h; }
#endif   /* LVFIX_DIAG */
    if (ser_on) { uint32_t c1 = (uint32_t)shamem_read(0xC0F05024u); ser_conn1_last = c1; if (c1 == 0x0Eu && !e3_route) ser_conn1_bad++; }   /* SER1: conn 1 mimo test */
    if (e2_state == 2u) e2_rollback();                                        /* PLAY2 */
    else if (e2_state == 3u && e2_rows_i < 4u) e2_rows_after[e2_rows_i++] = dv_lastrows;
    /* BETA5: cekani na RAW + abort JEN ZA REC. FIRE_ALPHA: po REC lag / po reinitu 1 s cisto pak lag — cekani/abort bezelo kazdy snimek
     * i mimo REC (MOD39+ bylo kvuli nahravani); nahled RAW nepotrebuje ⇒ mimo REC STOP list jako FIRE B1527. */
    if (!RECORDING) { sw_prev_nr++; rs_was = 0; return; }
    if (!rs_was) { rs_was = 1; rs_n = 0; rs_sk = 0; sk_prev = 0; pm_n = 0; sw_p4clip = sw_pitch4; }   /* PL65: novy klip; PL71 pm; BPP1: roztec ch4 klipu */
    rs_n++;
    /* MOD58: MOD57 zbyla 3× -3 = snimky, ktere nedobehly „cisty“ (fl 4 = ch4 bezi s ~30 r., fl 0 = ch4 skoncil PRED STOPem) —
     * v 5 bezich je normalni snimek VZDY fl=1 (bezi, dojede do 400 us); 0/4/8 jen v poruchovych sekvencich ⇒ i ty zahodit. */
    /* fl 0 = RAW hotovy uz pred STOPem: nativne / pri nizsich fps NORMALNI stav ⇒ zahodit JEN hned po vadnem snimku */
    if (!(MEM(0xC0F04400u) & 1u)) { fr_note(0, 0xFFFu, 0); if (sk_prev) sk_bad(0); sk_prev = 0; win_open(); return; }   /* jen 1 snimek po poruse, neretezit */
    sk_prev = 0;
    uint32_t r = sw_rows();
    if (r == 0xFFFFu || r >= LM->ch4_max) { fr_note(8, 0xFFFu, 0); sk_bad(1); win_open(); return; }
    if (r < LM->ch4_low) { sw_low++; fr_note(4, r, 0); sk_bad(1); win_open(); return; }   /* MOD42: RAW moc brzo — MOD58: abort + zahodit */
    /* PL69 (04.10.): r < 2375 pri STOPu ⇒ snimek NIKDY nedojede (logy 03.–04.10.: 290/290 fl3, cekani 470–640 us), protoze mu chybi
     * zacatek (pozdni START predchoziho snimku). Cekani do zastaveni ukazatele posouva START ⇒ dalsi snimek zase prijde o zacatek ⇒
     * RETEZ timeoutu (serie 8–26 snimku, CE -3). ⇒ necekat, hned abort (jako timeout) ⇒ START vcas ⇒ dalsi snimek cely. */
    if (r < LM->ch4_early) {
        uint32_t fl = 3u;
        sw_to++; sw_early++;
        AbortEDmac(4);
        uint32_t ta = (uint32_t)get_us_clock();
        while ((MEM(0xC0F04400u) & 1u) && ((uint32_t)get_us_clock() - ta) < 200u) { }
        sw_ab++;
        if (MEM(0xC0F04400u) & 1u) { sw_abf++; fl |= 16u; }
        if (sk_fn && RECORDING && SK_MODE() && SK_OK()) { sk_fn(1); sk_n++; sk_prev = 1; rs_sk++; }   /* jako timeout: zahodit jen na startu klipu */
        fr_note(fl, r, 0);
        win_open();
        return;
    }
    uint32_t t0 = (uint32_t)get_us_clock(), w = 0, lp = MEM(0xC0F04408u), tl = t0;
    /* MOD56: cekat jen dokud RAW TECE — stoji-li ukazatel 300 us, data jsou ztracena (MOD52/55: za 3 ms se nepohne);
     * delsi cekani jen posune Canon Start za DeadLine ⇒ Canon nezachyti ani dalsi snimek. Strop 1,5 ms. */
    while (MEM(0xC0F04400u) & 1u) {
        uint32_t now = (uint32_t)get_us_clock(), p = MEM(0xC0F04408u);
        w = now - t0;
        if (w >= 1500u) break;
        if (p != lp) { lp = p; tl = now; } else if (now - tl >= 300u) break;
    }
    sw_w++; if (w > sw_max) sw_max = w;
    int to = (MEM(0xC0F04400u) & 1u) ? 1 : 0;
    uint32_t fl = 1u;
    rg_trigger(to ? 1u : 0u);         /* MOD59 (TB MOD52 vypnuta) */
    if (to) {
        sw_to++; fl |= 2u;
        /* MOD51 (MOD50 zmereno): po timeoutu ~45 r. RAW uz NETECE, ch4 by zustal bezet ⇒ mlv_lite ho prearmuje zivy ⇒
         * roztrzeny buffer 11–13 MB preteče slot ⇒ -3 v paru. Abort ⇒ cisty prearm; cena = spodek tohoto snimku stary. */
        AbortEDmac(4);
        uint32_t ta = (uint32_t)get_us_clock();
        while ((MEM(0xC0F04400u) & 1u) && ((uint32_t)get_us_clock() - ta) < 200u) { }
        sw_ab++;
        if (MEM(0xC0F04400u) & 1u) { sw_abf++; fl |= 16u; }
        if (sk_fn && RECORDING && SK_MODE() && SK_OK()) { sk_fn(1); sk_n++; sk_prev = 1; rs_sk++; }   /* PL65: jen start klipu */   /* MOD56: roztrzeny snimek do komprese nepustit (cele REC, ne jen 15 s logu) */
    }
    fr_note(fl, r, w);
    win_open();   /* MOD61 */
}
/* PLAY12 — stin ukazal, ze Canon za testu pise IN-B enable (38804/08/60=1), ale smerovani ve stinu = LV (3801C=0x21, 3881C=0,
 * 38120=0, 38018=0) ⇒ podezreni: Canon po nasem W() prepise smerovani zpet. Bilalova metoda: SYNCHRONNI substituce ve vsech cestach
 * zapisu (engio _EngDrvOut i pair-list engio_write) + zaznam kazdeho Canon zapisu C0F38xxx za testu (adresa, puvodni, nova, cesta). */
static volatile uint32_t e3_route;   /* definice nize (PLAY3e) */
static volatile uint32_t e2_arm, e3_left, d4_n;
#define E12_N 1200
static uint32_t e12_a[E12_N], e12_v[E12_N], e12_nv[E12_N]; static uint8_t e12_src[E12_N], e12_fr[E12_N]; static volatile uint32_t e12_n = 0, e12_sub = 0;
#define E14_REG(r) ((r) == 0xC0F37000u || (r) == 0xC0F37004u || (r) == 0xC0F37008u || (r) == 0xC0F37010u || (r) == 0xC0F3702Cu || (r) == 0xC0F37074u)
static uint32_t e12_map(uint32_t r, uint32_t v)
{
    if (!e3_route) return v;
    if (TB_ON()) {   /* SER17 TA2-1: vstup A z portu 2 + pad A; IN-B smerovani ne; 37xxx port-2 selektor jako S0 */
        switch (r) {
            case 0xC0F3801Cu: return 0x22u;
            case 0xC0F38088u: return tb_88();
            case 0xC0F38080u: return tb_80();
            case 0xC0F38090u: return 0x00030000u;
            case 0xC0F38094u: return tb_94hi() | (v & 0xFFFFu);
            case 0xC0F37010u: return (v & ~0x1C0u) | 0x81u;
            case 0xC0F37000u: case 0xC0F37004u: case 0xC0F37008u: return 0u;
            case 0xC0F3702Cu: return (v & ~0x3Fu) | 1u;
            case 0xC0F37074u: return (v & ~0x3F00u) | 0xE00u;
        }
        return v;
    }
    if (TA_ON()) {   /* SER15 T-A: pad IN-A jako foto cesta, SHAD (vstup senzoru) vypnout; IN-B mapovani NE */
        switch (r) {
            case 0xC0F38088u: return 0x00020130u;
            case 0xC0F38080u: return 0x08E80002u;
            case 0xC0F38090u: return 0x00030000u;
            case 0xC0F38094u: return 0x08EB0000u;
            case 0xC0F08020u: return v == 1u ? 0x80000000u : v;
        }
        if (ser_fl & SV_TA2) switch (r) {
            case 0xC0F37070u: return 0x00001C12u;
            case 0xC0F37078u: return 0x04181205u;
            case 0xC0F3707Cu: return 0x00000012u;
            case 0xC0F37074u: return 0x00180012u;
        }
        return v;
    }
    if (ser_on && (ser_fl & SV_ALT_SET) && SER_ALTREG(r)) {   /* SER1 T4: lichy snimek testu = sada B, sudy = A */
        uint32_t u = v & ~0x40000000u;
        if ((e3_done & 1u) && u >= 0x0B600000u && u < 0x0C580000u) { ser_alt_sub++; return v + 0x5100000u; }
        if (!(e3_done & 1u) && u >= 0x10700000u && u < 0x11680000u) { ser_alt_sub++; return v - 0x5100000u; }
        return v;
    }
    switch (r) {
        case 0xC0F3881Cu: return 0x22u;
        case 0xC0F38120u: return 2u;
        case 0xC0F38018u: return 1u;
        case 0xC0F38124u: return 0u;
        case 0xC0F37010u: return (v & ~0x1C0u) | 0x81u;   /* PLAY13 + PLAY21 bit0 (Canon RAW proc 0x5040081) */
        case 0xC0F37000u: case 0xC0F37004u: case 0xC0F37008u: return 0u;   /* PLAY14: cela sada ff512f78 */
        case 0xC0F3702Cu: return (v & ~0x3Fu) | 1u;
        case 0xC0F37074u: return (v & ~0x3F00u) | 0xE00u;
    }
    return v;
}
static void e12_note(uint32_t r, uint32_t v, uint32_t nv, uint8_t src)
{
    if (nv != v) e12_sub++;
    uint32_t i = e12_n; if (i >= E12_N) return; e12_n = i + 1;
    e12_a[i] = r; e12_v[i] = v; e12_nv[i] = nv; e12_src[i] = src; e12_fr[i] = (uint8_t)d4_n;
}
static void e12_list(uint32_t *b)   /* pair-list: {reg,val}..., 0xFFFFFFFF */
{
    if (!b || ((uint32_t)b & 3)) return;
    for (uint32_t q = 0; q < 512u && b[2*q] != 0xFFFFFFFFu; q++) {
        uint32_t r = b[2*q];
        if ((r & 0xFFFFF000u) != 0xC0F38000u && (r & 0xFFFFF000u) != 0xC0F08000u && (r & 0xFFFFF000u) != 0xC0F05000u && !E14_REG(r)) continue;
        uint32_t v = b[2*q+1], nv = e12_map(r, v);
        if (nv != v) b[2*q+1] = nv;
        e12_note(r, v, nv, 2);
    }
}
static volatile uint32_t dec_sup = 0, dec_sup_n = 0, dec_sup_rom = 0;
static uint32_t dec_sup_stop[64], dec_sup_start[64];
static void rov_hook_b(uint32_t *regs, uint32_t *stack, uint32_t pc)
{
    sw_stop_wait((uint32_t *)regs[0]);   /* MOD39 */
    hd_start_note((uint32_t *)regs[0]);  /* MOD41 */
    if (a1w_act) a1w_ev(regs[0]);        /* FX154: OKNO — list (az po sw_stop_wait: STOP list x5 = pozice 0) */
    if (!RECORDING) {   /* PL64: prehravac/diag jen mimo REC */
    if (dec_sup == 3u) { static uint32_t empty3[2] = { 0xFFFFFFFFu, 0 }; regs[0] = (uint32_t)empty3; dec_sup_n++; }   /* SER12 L10a: VSECHNY listy prazdne */
    else if (dec_sup) {   /* SER7: za dekodu v LV podvrhnout STOP/START list kopii BEZ dvojice C0F08090 (PACK32), ROM list nejde prepsat */
        uint32_t a = regs[0] & 0x0FFFFFFFu;
        static uint32_t empty[2] = { 0xFFFFFFFFu, 0 };
        if (a == (0xFF95C360u & 0x0FFFFFFFu)) { if (regs[0] >= 0xF0000000u) dec_sup_rom++; regs[0] = (uint32_t)(dec_sup == 2u ? empty : dec_sup_stop); dec_sup_n++; }
        else if (a == (0xFF95C2F8u & 0x0FFFFFFFu)) { regs[0] = (uint32_t)(dec_sup == 2u ? empty : dec_sup_start); dec_sup_n++; }
    }
    if (e2_arm || e3_left || e3_route) { if (A1F() && e3_done >= 4u) a1f_e12skip++; else e12_list((uint32_t *)regs[0]); }   /* PLAY12; FX154 F4 */
    }
    if (!lvfix_on) return;   /* LVFIX3 prepinac */
    rov_fast(regs); return;
}

/* ===== R025 — VSECHNY ZAPISY VYPNUTY (Err70, 2026-08-28) ==================
 * User: „obraz je freeznuty ... slo do err70".
 * Pricina: pri praci na DebugMsg odposlechu jsem nechal ZAPNUTE vsechny paky
 * z R009/R012/R017 (`RAMP_OUT_V=1440`, `PROD_END=1477`, `G164_VAL=1478`) a
 * stavel na ne pasivni diagnostiku. Kamera tedy cely cas jela se sadou, o ktere
 * VIME, ze pada na x5 geometrii a hladovi — az to doslo do Err70.
 * ⇒ PRAVIDLO: kdyz se pridava diagnostika, paky se VYPINAJI. Nikdy nestavet
 *   merici nastroj nad ozbrojenou konfiguraci.
 * Tenhle build: RAMP_OUT_V=0 · PROD_END=0 · G164_VAL=0 · PAN_DOWN=0 ·
 *               GATE_OPEN=0 · DM_ARM=0 · trojice se nepise ⇒ ciste PASIVNI.
 * ========================================================================== */

/* ===== R020 — ODPOSLECH CANONOVÝCH DEBUG ZPRAV =============================
 * `DryosDebugMsg` je v RAM na 0x00005B90 (ML stub: 0xFF9F6350 - RAM_OFFSET
 * 0xFF9F07C0), prvni instrukce `0xE92D000F` = `stmfd sp!,{r0-r3}` (varargs).
 * Sedi na `func_0x02e05b90` z dekompilace `LVx1_SetPreproPath` i `SetEDmac`.
 *
 * PROC: Canon o cele prepro ceste mluvi sam. V ROM jsou pro KAZDY rezim tytez
 * zpravy, mimo jine:
 *     0xFF4915B4  LVx1_SetPreproPath[%d]
 *     0xFF491AD0  LVx1_StartPreproPath  Hiv_H1st Start
 *     0xFF491AFC  LVx1_StartPreproPath  Hiv_H1st InComplete   <- SELHANI
 *     0xFF491EBC  LVx1_StartPreproPath  Hiv[%#lx][%#lx]       <- parametry roviny
 * R017 spadl na x5 geometrii POTICHU; s timhle by Canon rekl proc.
 *
 * NAVRH: hook nic neformatuje a nezapisuje — jen ulozi cas, ukazatel na
 * formatovaci retezec a dva argumenty. Retezec je v ROM, takze se da vypsat
 * az pri dumpu (`%s` na ten ukazatel), mimo horkou cestu.
 * FILTR: jen rodina *PreproPath (0xFF491000..0xFF49C000), SSDEV a asserty —
 * bez nej by kruh zahltily tisice zprav za sekundu (proto stock `dm-spy`
 * tridu 21 rovnou zahazuje).
 *
 * ⚠️ `arg2` se cte ze `stack[0]` podle AAPCS (args 1-4 v r0-r3, dalsi na zasobniku).
 * U zprav s jednim argumentem je to smeti — proto se u kazde radky tiskne i `fmt`,
 * aby slo poznat, kolik argumentu ta zprava vlastne ma. */

static volatile int      dm_ret  = -1;
static volatile uint32_t dm_seen = 0, dm_n = 0;
static uint32_t dm_words[4];
static uint32_t dm_tgt = 0, dm_tw[6];

/* ===== R023 — PREVZIT LOGOVANI OD ML, AUTOMATICKY =========================
 * ML ma `dm-spy` uz v jadre a je NAINSTALOVANY (skok na 0x5B90 -> `my_DebugMsg`
 * na 0x85F90, ktera zacina `if (!buf) return;`). Rucne se ovlada polozkou
 * **Debug -> „DM Log"**:
 *     1. stisk  = `buf = fio_malloc(1 MB)` + patch DryosDebugMsg, hlaska
 *                 „Now logging... ALL DebugMsg's :)"
 *     2. stisk  = `dump_seg(buf, len, "dm.log")`, hlaska „Saved %d bytes"
 *
 * Tenhle blok to dela ZA UZIVATELE:
 *   - pri nacteni modulu jednou zavola `debug_intercept()` => zacne logovat
 *     (kdyby uz beh probihal, prvni volani ho ulozi a vynuluje — taky v poradu)
 *   - po poslednim dumpu zavola podruhe => ulozi `dm.log` na kartu
 * Zadne nase patchovani, zadna kolize — jen pouzivame, co ML uz umi.
 *
 * ⚠️ `my_DebugMsg` zahazuje tridu 21 (engio), takze `SetEDmac` v logu nebude.
 * Prepro rodina jede tridou 0xAD, ta se zachyti — a o tu nam jde. */
/* ⛔ `debug_intercept` NENI v tabulce symbolu jadra (`5D3_123.sym`: 0 vyskytu,
 * zatimco `dump_seg`, `patch_hook_function`, `NotifyBox`, `shamem_read` tam jsou).
 * Volani by zpusobilo, ze se modul VUBEC NENACTE (nerozpusteny symbol).
 * ⇒ Start logovani musi udelat uzivatel jednim stiskem Debug -> „DM Log".
 *
 * Ulozit uz ale zvladneme sami: `dump_seg` exportovany JE, a ukazatel na ML
 * buffer se da precist z literaloveho poolu trampoliny:
 *     0x85F94: `e59f3068` = ldr r3,[pc,#0x68]  ⇒  literal na 0x85F94+8+0x68 = 0x86004
 *     MEM(0x86004)        = &buf
 *     MEM(MEM(0x86004))   = samotny buffer
 * `len` je dalsi static ze stejneho souboru, takze bude nekde vedle `&buf`.
 * Tenhle beh to jen PRECTE, at nehadam. */
#define DM_LIT  0x00086004u
static uint32_t dm_lit = 0, dm_bufp = 0, dm_near[6];
static volatile int dm_armed = 0;

/* R027 — UZSI FILTR + OKNO KOLEM PRECHODU.
 * Prvni beh: `videno=367481`, filtrem proslo `15466`, kruh 192 ⇒ ulozeno jen
 * poslednich **84 ms** z 30 s behu. Prechod do 1x3 (~2800 ms) byl davno pryc.
 * Zahlcuji zpravy opakovane KAZDY SNIMEK:
 *     [WBITG] · [FST] · [AEITG] (0xFF499xxx) · Rec_HD_* (0xFF497xxx)
 * ⇒ filtr jen na `LVx1_*` rodinu (0xFF491000..0xFF492200) + SSDEV + asserty,
 *   kruh 1024, a hlavne: sber se ARMUJE az pri prepnuti do 1x3 a ZASTAVI se,
 *   kdyz je kruh plny ⇒ dostaneme presne to okno, ktere nas zajima. */
static volatile uint32_t dm_lv[1024], dm_cap[1024], dm_hiv[1024];
static volatile uint32_t dmc_stop = 0, dmc_herr = 0, dmc_dl = 0, dmc_shw = 0, dmc_shd = 0;   /* is13_cache presunut nahoru (FX46) */

static volatile uint32_t s15_n = 0;                      /* single-write na C0F115xx */

static volatile uint32_t ew_cnt[9];
static volatile uint32_t b4ra_try = 0, b4ra_land = 0, b4ra_rev = 0, b4ra_t = 0;

static volatile uint32_t b4oc_try = 0, b4oc_land = 0, b4oc_rev = 0;
static volatile uint32_t rat_n = 0, rat_pre = 0, rat_post = 0;
static volatile uint32_t b4oc_now[8];

#define EW_M 4
static volatile uint32_t ew_m68[9][EW_M], ew_mv[9][EW_M], ew_mn[9][EW_M], ew_mt[9][EW_M];
static volatile int      ew_mc[9];

/* ══ B1356 — SPUSTIT NATIVNI 2:1 SENZOROVY BIN (C0F08) ════════════════════
 * ICU strana je uzavrena: kazde nase nenativni V za senzorem zastavi LV
 * ([[project_B1355_oktet_take_mrtvy_PRAVIDLO_obecne_2026_09_02]]).
 * Zbyva stupen PRED nim — a ROM tam ma vlastni, hotovou 2:1 decimaci.
 *
 * GHIDRA-PROVEN (`FUN_00491720` = LVx1_StartPreproPath @0xFF491720,
 * re-overeno capstonem 2026-08-16, `/ml_5d/sensor_bin_decimate_set_2026_08_16.md`):
 *     ff491980  ldr   r5,[r4,#0x20]      ; pozadovane cteni V
 *     ff491994  cmp   r5,#0x2000         ; HRADLO: >= 8192 ?
 *     ff49199c  movhs r0,#0x400          ;   binovana base (jinak 0x800)
 *     ff4919a0  orrhs r7,r7,r0,asr#2     ;   |= 0x100  -> C0F08024 bin-enable
 *     ff4919b0  lsrhs r5,r5,#1           ;   C0F08030 = pozadavek >> 1
 *     ...  3x bl 0xFF290C80              ; commit = NAS chokepoint
 *
 * Namerene NATIVNI hodnoty (B1348, shodne ve 3x3 i x5 i 1x3):
 *     08030 = 0x1717 (5911)   08038 = 0x800 (2048)   08024 = 0x1008 (4104)
 * ⇒ 5911 < 8192, takze hradlo nativne NIKDY nesepne.
 *
 * Nepiseme vlastni cisla — dosazujeme presne to, co by spocitala TA SAMA
 * vetev ROM, kdyby hradlo sepnulo (pravidlo 4: derive, netipuj):
 *     08038 = 0x400          (base 0x400 misto 0x800; nativni 0x800 ⇒ r1 = 0)
 *     08030 = 5911 >> 1      = 0xB8B (2955)
 *     08024 = 0x1008 | 0x100 = 0x1108
 * Substituce na `engio_hook`u = Bilaluv `reg_override` (CLAUDE.md pravidlo 3),
 * a tyhle tri registry pres nas chokepoint prokazatelne tecou (B1348: 571-739
 * zapisu za beh, proti 0 u `1A00C`/`11394`/`1155C`).
 *
 * ⚠️ Co ROM NEDOKAZE: jestli bit 0x100 znamena FOV-zachovavajici BIN, nebo
 * jen CROP — to je vlastnost kremiku, needs-camera. Prave to tenhle beh meri.
 * Hradlovano na 1x3 A na podpis nativni hodnoty ⇒ jine rezimy se nesahaji. */
/* ══ B1439 — 2:1 SVISLA DECIMACE PRED DEVELOPEM ════════════════════════════
 * Dnesni zaver: strop 1274 NENI buffer (ten byl v B1426..B1438 prokazatelne
 * 2340 radku, 2061 substituci za beh) a neni ani v ingestu (ten je dokoran,
 * 08184=2401 dosedlo v B1437). Drzi ho rozpocet develop stupne — zadny z 8
 * ROM slotu nema V > 1274.
 * ⇒ Nema smysl chtit po developu 2340; ma smysl poslat mu celou scenu UZ
 *   ZMENSENOU. 2399 radku / 2 = ~1200 <= 1274 ⇒ vejde se do NATIVNIHO okna.
 * Decimace je nativni (LVx1_StartPreproPath, hradlo param_1[8] > 0x1fff):
 *   C0F08030  1717 -> b8b   (V pulena)
 *   C0F08038   800 -> 400
 *   C0F08024  1008 -> 1108  (bit 0x100 = skip)
 * ⇒ [[reference_nativni_2to1_decimace_C0F08030_a_axis_vyresen_2026_09_10]],
 *   [[project_STROP_1274_NENI_BUFFER_2026_09_19]]
 * ⚠️ B1356 tohle uz zkusil a hlasil „nulova vizualni zmena" — ALE NIKDY
 *   NEDUMPL DEVELOP BUFFER. Ted mame `009_DEV`, takze se pozna, jestli
 *   decimace vubec do developu dojde. Zbytek sady (te2, develop V, E24)
 *   je ZAMERNE VYPNUTY: pri decimaci se cela scena vejde do nativnich 1274. */
#define BIN_RUN_INIT 0   /* B1440: VYP — B1439 dokazal, ze je inertni */
static volatile uint32_t __attribute__((used, section(".data"))) bin_run = BIN_RUN_INIT;
static volatile uint32_t bin_seen[3], bin_sub[3], bin_pre[3], bin_post[3], bin_t = 0;

/* ══ B1357 — PASIVNI SONDA ALOKATORU LV BUFFERU (nic se nemeni) ═══════════
 * `FUN_00166080` @0xFF166080 = `mnavLvAllocateWriteMemory`.
 * Z ROM odecteno (2026-09-02, [[reference_alokator_lv_bufferu_FUN00166080_2026_09_02]]):
 *   prolog `ldr r5,[pc,#0x1b4]` -> `@0xFF166244 = 0x4A2000`
 *   case 0x6: `add r2,r12,#0x4000000` -> base 0x4EE00000, size r5 = 0x4A2000
 *   case 0x7: base 0x4F2A2000, TATAZ r5, lezi TESNE ZA 0x6
 *   spolecny store `@0xFF166170: str r2,[r0]` a `@0xFF166174: str r5,[r1]`
 * `0x4A2000 / 3808 = 1275 radku` ⇒ nativni V 1274 = headroom 1 radek
 * ⇒ [[project_STROP_1274_JE_FYZICKY_BUFFER_2026_09_02]]
 *
 * Cil teto sondy (PASIVNI — zadny zapis, zadna substituce):
 *   (a) potvrdit, ze se case 0x6 v LV opravdu alokuje a s jakou velikosti,
 *   (b) zjistit, jestli se alokuje i **case 0x7** (`0x4F2A2000`) — na tom
 *       stoji varianta „sloucit 0x6+0x7" (souvisle 0x944000 = 9 715 712 B,
 *       do ceho se V=2340 (8 910 720 B) VEJDE, bez relokace),
 *   (c) sledovat, jestli obsah `0x4F2A2000` v LV **zije** (kdyz ne, sloucenim
 *       se nic nezabije).
 * ⚠️ Stary plan `base->0x4F744000, size->0x880000` je MRTVY: za 0x4F744000
 * lezi case 0xa (0x4FE44000) ⇒ realna mezera je jen 0x700000 = 7,00 MB. */
/* B1374 — EDMAC#9 vertikalni pocet: nativ 0x437 (1080) -> plne FOV 0x923 (2340) */
/* B1380 — hodnoty ADTG senzorove decimace, plni je crop_rec (weak extern) */
extern volatile uint32_t __attribute__((weak)) b1380_skip;
extern volatile uint32_t __attribute__((weak)) b1380_lc1;
extern volatile uint32_t __attribute__((weak)) b1380_lc2;
extern volatile uint32_t __attribute__((weak)) b1380_hits;
extern volatile uint32_t __attribute__((weak)) b1380_seen;

static volatile uint32_t e9v_seen = 0, e9v_subs = 0, e9v_nat = 0, e9v_after = 0;

#define VBUF_N      12
static volatile uint32_t vb_n = 0, vb_hits = 0;
static volatile uint32_t vb_base[VBUF_N], vb_size[VBUF_N], vb_cnt[VBUF_N];
static volatile uint32_t vb_r12[VBUF_N], vb_lr[VBUF_N];   /* B1358 — pool + volajici */
/* (c) zije obsah case-0x7 oblasti? hash 32 vzorku pres 0x4A2000 */
static volatile uint32_t vb7_h1 = 0, vb7_h2 = 0, vb7_n = 0;
static volatile uint32_t vb3_h[3][4], vb3_n = 0;   /* B1372 — tri pasma vysky (PONECHANO pro kompatibilitu logu) */
/* ══ B1399 — PROBE PRODUKCE: 5 pasem × 8 vzorku ══════════════════════════
 * B1372 meril pasma 0/1200/2200, ale pasmo C (r2200) bylo MIMO buffer
 * (0x4F5FD500 > buffer 0x4F2A2000) a uvnitr `sel 0xe` (TA10)
 * ⇒ vysledek byl NEPODLOZENY (AUDIT_FAKTU_2026_09_09).
 * Ted buffer = 0x900000, vsech 5 pasem je uvnitr, a ZADNE aktivni zapisy
 * nebezi ⇒ cokoli se meni, meni to develop NATIVNE.
 *   A: r0..31     kontrola (MUSI se menit, je-li LV zive)
 *   B: r1240..71  tesne pod starym stropem 1275
 *   C: r1276..307 tesne NAD stropem — KRITICKE (develop pise dal?)
 *   D: r1800..31  stred rozsirene oblasti
 *   E: r2200..31  hloubka (= B1372 band C, ted uvnitr bufferu) */
#define VB5_BANDS  9   /* B1427: bylo 5 — hledame, KDE presne obraz konci */
#define VB5_SAMP   24          /* B1400: bylo 8 — vlastni task sbira hustě, at je jich dost */
/* ══ B1400 — TRI OPRAVY B1399 ═════════════════════════════════════════════
 * B1399 sesbiral 0 vzorku a nebyl vyhodnotitelny. Tri priciny, tri opravy:
 *  (1) CIL: probe cetl `vbr_to[0] = 0x4D320000` = mrtvy VBR staticky cil, kam
 *      NIKDO nepise (VBR_ON=0). Spravny cil = SKUTECNY develop buffer = sel 0xd
 *      @ 0x4EE00000 (nativni base, B1394/B1399 menily jen size na 0x900000).
 *      Ctu UNCACHED alias ⇒ vidim EDMAC zapisy developu rovnou; cached alias
 *      0x0EE00000 by mohl vracet stary CPU cache.
 *  (2) KADENCE: sampler byl v `cam_dump_poll` (CBR_SHOOT_TASK, ~1x za 4 s).
 *      Kamera spadla v ~6 s ⇒ poll nestihl k sampleru dojit. Ted vlastni task
 *      po 150 ms ⇒ desitky vzorku uz v prvnich 5 s, jeste PRED padem, a je
 *      oddeleny od Eeko develop callbacku (kandidat na `hAbortSem` timeout).
 *  (3) MODY: vzorkujeme v OBOU modech (3x3 i 1x3) a kazdy tagujeme ⇒ kontrolni
 *      pasmo A je v logu i kdyz se 1x3 neustali. */
static volatile uint32_t vb5_h[VB5_BANDS][VB5_SAMP];
static volatile uint32_t vb5_ms[VB5_SAMP];
static volatile uint8_t  vb5_mode[VB5_SAMP];   /* 0=3x3/jine, 1=1x3 */
static volatile uint32_t vb5_n = 0;
static volatile int      prod_task_stop = 0;
static volatile uint32_t capd_ch = 0xFF, capd_addr = 0, capd_size = 0, capd_done = 0; /* B1405 */
static volatile uint32_t devd_addr = 0, devd_size = 0, devd_done = 0, devd_t = 0;     /* B1427 */

/* ══ B1430 — ZIVY snimek konfigurace LESRSZ retezu ═══════════════════════════
 * B1427 cetl tuhle RAM az v `pl_write` na KONCI behu a dostal same nuly —
 * ale to uz je cesta zbourana, takze to nebylo mereni
 * ⇒ [[feedback_payload_padleho_behu_je_zastaraly_snimek]].
 * Ted se vzorkuje z `prod_probe_task` po 150 ms, tedy ZA BEHU LV.
 * Adresy jsou z dekompilace, ne tipnute (literaly @0xFF510220/0xFF510228):
 *   FUN_0050fc64 -> FUN_0068b91c(p5 = MEM[0x0005E410], p6 = MEM[0x0005E414],
 *                                p7 = 0x0005E494)
 *   builder FUN_0068b1f8:  p6<p5 -> C0F11548=0 (downscale)
 *                          p5<p6 -> C0F11548=1 (upscale)
 *                          p5==p6 -> 0x80000000 (bypass)
 *                          C0F1155C = ((p7[4]-1)<<16) | (p7[1]-1)
 *   p7[1] = sirka = MEM[0x0005E498],  p7[4] = vyska = MEM[0x0005E4A4]
 * ⇒ [[reference_C0F11548_JE_SMER_RESIZERU_2026_09_19]] */
#define LRM_N    40
static volatile uint32_t lrm_n = 0, lrm_win_done = 0;
static volatile uint32_t lrm_t[LRM_N], lrm_ds[LRM_N], lrm_68[LRM_N];
static volatile uint32_t lrm_p5[LRM_N], lrm_p6[LRM_N], lrm_w[LRM_N], lrm_h[LRM_N];
static volatile uint32_t lrm_48[LRM_N], lrm_4c[LRM_N], lrm_5c[LRM_N];
/* B1432 — ZIVY radek EEKO tabulky pomeru. Dekompilace EEKO (Ghidra projekt
 * `eeko2`, FUN_01e14bd6) dala uzavreny retez:
 *   idx = MEM(0x01E81A80)        (= g_config[0], literal @0x01E14C24)
 *   row = 0x01E4C284 + idx*0x38  (literal @0x01E14C2C)
 *   p5 = row[+0x08]   p6 = row[+0x0C]
 *   FUN_01e05c90 (builder): vystup = vstup * p6 / p5
 *        p6<p5  -> C0F11548 = 0 (downscale), 1154C = p5 | p6<<16
 *        p5<p6  -> C0F11548 = 1 (upscale),   1154C = p6 | p5<<16
 *        p5==p6 -> C0F11548 = 0x80000000 (bypass)
 *   FUN_01e05e0e -> blokovy zapis 8 slov na C0F11500+0x48 = C0F11548
 * Sedi bit-presne na 3 merene stavy. Radek `TBL:` se dosud tiskl az na KONCI
 * behu = stejna past jako LRAM v B1427, proto ted do zive sondy.
 * ⇒ [[reference_C0F11548_JE_SMER_RESIZERU_2026_09_19]] */
static volatile uint32_t lrm_ix[LRM_N], lrm_p5t[LRM_N], lrm_p6t[LRM_N], lrm_r0[LRM_N];

/* ══ B1433 — PRVNI ZAPIS DO te2 RADKU: jen POMER ════════════════════════════
 * Dekompilace EEKO `FUN_01e17758` (projekt eeko2) — LV cesta:
 *   row = 0x01E4C52C + MEM(0x01E8053C+0x10)*0x488 + MEM(0x01E8053C+0x14)*0xE8
 *   V instance: p6 = row[+0x18], p5 = row[+0x1C]
 *   builder FUN_01e05c90:  vystup = vstup * p6 / p5
 * Nativne row = { +00:1904  +08:1274  +10:120 +14:119  +18:640  +1C:637 }
 *   V: 1274*640/637 = 1280   H: 1904*120/119 = 1920   (obojí sedí na měření)
 * Adresa i obsah se shoduji s tim, co modul tiskne jako `te2 @1e4cd54`.
 * ⇒ [[reference_POMER_JE_V_te2_RADKU_0x01E4CD54_2026_09_19]]
 *
 * JEDNA PROMENNA: menim POUZE dvojici pomeru, vstup +0x08 nechavam 1274.
 *   1274 * 637/1170 = 693  => obraz se ma svisle smrsknout na ~54 % vysky.
 * To je zamerne VIDITELNY, ale maly krok: overi, ze zapis do te2 radku
 * vubec dojde k EEKO. Cilova sada (vstup 2340) az potom.
 * Zapis do te2 radku uz jednou probehl a prezil (B1262, sada …+TE2_ROWS). */
/* definice `te2r_run` je presunuta nahoru (pred blok E24), viz B1436 */
#define TE2R_BASE 0x01E4C52Cu
#define TE2R_VIN  DEV_V   /* B1498, bylo 2340 */          /* B1435: +0x08 vstup resizeru, bylo 1274 */
static volatile uint32_t te2r_n=0, te2r_row=0, te2r_pre6=0, te2r_pre5=0, te2r_post6=0, te2r_post5=0, te2r_t=0;
/* B1434 — B1433 zmenil pomer az v t≈54 s (po prujezdu x5), ale vsechny dumpy
 * byly z t=2..10 s ⇒ obrazek ukazoval stav PRED zmenou a nedal se vylozit.
 * Ted se dump prezbroji az v okamziku, kdy uz je `C0F1154C` NASE hodnota.
 * ⇒ [[project_B1433_PRVNI_ZMENA_RESIZERU_2026_09_19]] */
static volatile uint32_t aft_seen=0, aft_t=0, aft_done=0, aft_1154c=0, aft_11558=0;
static volatile uint32_t te2r_prei=0, te2r_posti=0, aft_d8=0, aft_dc=0, aft_1155c=0, aft_hdsz=0;
/* ══ B1437 — PRIMY ZAPIS `C0F08184` (posledni nativni cislo v retezu) ═══════
 * B1436: E24 dosedla (`ch 0x16 = 9610010` = 2401), cela sada 2340 drzi, ale
 * obsah developu konci porad na ~1274 a `C0F08184` zustalo `525` (1317).
 * E24 meni EDMAC deskriptor `C0F26810`, NE tenhle okenni registr.
 * Stara paka `PROD_ON` substituovala az pri Canonove zapisu — jenze
 * `PROD: seen=0`, Canon ho v nasem okne vubec nepise ⇒ nemela sanci
 * (a presne na tom padl B1254). Proto ted PRIMY `engio_write` s hodnotovym
 * klicem (jen kdyz je tam nativnich 0x525) a POVINNYM read-backem.
 * Hodnota je ODVOZENA: `prod_v()` = (C0F06804>>16) - 1 = 2401.
 * Je to paka B946 („08184=2401 + EDMAC par | LV zije"), ted poprve se
 * zbytkem retezu koherentnim.
 * ⇒ [[project_B1436_E24_dosedla_ale_08184_zustalo_1317_2026_09_19]] */
#define P84W_RUN_INIT 1   /* B1450: ZAP, hradlo = e24_s_sub (ne te2r_run). Bylo B1438: VYP. B1437 ho mel a po par sekundach zamrzl;
                           * `08184=2401` sice DOSEDLO (read-back 1317->2401), ale
                           * develop stejne vyrobil jen 1274 radku a pod nimi byl
                           * bily sum ⇒ zed neni v ingest okne a zapis jen skodi.
                           * ⇒ [[project_B1437_08184_DOSEDLO_ale_zed_1274_je_v_developu_2026_09_19]] */
static volatile uint32_t __attribute__((used, section(".data"))) p84w_run = P84W_RUN_INIT;
static volatile uint32_t p84w_n=0, p84w_pre=0, p84w_post=0, p84w_t=0, p84w_val=0;
/* ══ B1440 — BILALUV PAR: RAM PREDLOHA + `C0F08184`, OBOJI NAD RAW_V ═══════
 * Jeho `Preview_V_Recover` (crop_rec.c:2271-2304, uvnitr `reg_override_1X1`)
 * NENI jeden zapis, ale DVE POLOVINY JEDNOHO PARU:
 *     MEM(EDMAC_9_Vertical_1/2) = (RAW_V - 1) + recover;    // RAM PREDLOHA
 *     case 0xC0F08184:   return (RAW_V - 1) + recover;      // engio
 * a ta hodnota je ZAMERNE NAD skutecne RAW_V (jeho recover 171/284/22/820).
 * My jsme vzdy psali PRESNE `RAW_V - 1` a predlohu NIKDY.
 * ⇒ [[project_BILAL_Preview_V_Recover_je_v_X1_a_nikdy_nezkusen_2026_09_13]],
 *   [[project_CO_V_SADE_CHYBI_Bilaluv_PAR_2026_09_19]]
 *
 * 5D3 protejsek predlohy — ADRESY Z REVERZE, ne tipnute
 * ([[reference_PITCH_JE_PAKA_a_kanal9_byl_omyl_2026_09_02]]):
 *   LVx1 @FF491720 : deskriptor 0x325EC, **yb = desc+0x20 = 0x0003260C**
 *   layout overen z FUN_000124C4: +0x20 = yb -> MMIO +0x10 hi ("Size B"),
 *   yb = pocet radku - 1, velikost deskriptoru 0x2C.
 * Recover je TUNABLE: jednobajtovy selektor do tabulky, at jdou delat dvojcata.
 * ⚠️ Bilal ma poradi „EDMAC_24 redirect PRED zvednutim 08184" (jinak se kazi
 *    RAW). My redirect nedelame ⇒ PRI TOMTO BEHU NENATACET. */
#define P9R_SEL_INIT 0          /* 0 = VYP · 1 = +64 · 2 = +256 · 3 = +1066 */
static volatile uint32_t __attribute__((used, section(".data"))) p9r_sel = P9R_SEL_INIT;
static volatile uint32_t p9r_n=0, p9r_val=0, p9r_t=0,
                         p9r_yb_pre=0, p9r_yb_post=0, p9r_84_pre=0, p9r_84_post=0;
static volatile uint32_t lrm_win[24];      /* 0x0005E3F0..0x0005E44C, zivy */
static volatile uint32_t lrm_win_t = 0;

/* ═══ B1442 — F42: PASIVNI PER-MODE SKEN RODINY C0F42xxx ════════════════════
 * PROC: `MASTER_KOHERENTNI_SADA_2026_09_19` vede rodinu `C0F42xxx` jako
 * „36 z 39 nikdy — a rodina nebyla nikdy ani ZMERENA (`grep c0f42` = 0)".
 * To je ARTEFAKT prechodu na novy strom: kompletni sada 39 adres i sampler
 * v235 jsou v `magiclantern_asintes_old2/modules/cam_dump/cam_dump.c:5834`
 * a writer je rozebrany v [[project_42xxx_writer_full_2026_05_12]].
 *
 * ODKUD ADRESY (ne tipnute — Ghidra decompile 4 ICU writeru):
 *   FUN_00508dfc (12): 42010,14,18,40,44,48,4C,50,60,64,194,198
 *   FUN_00507c24  (7): 42070,F0,124,204,240,260,2A0
 *   FUN_00509088 (10): 42108,114,128,12C,144,148,14C,150,158,164
 *   FUN_005089cc (10): 42020,24,28,2C,30,34,730,734,738,73C
 *
 * PROC PRAVE TED — `C0F42014` NESE PREVIEW_V:
 *   42014 = (p[8]/4 - 1) | (p[9] - 1) << 16,  p[9] = padded_V
 *   x1: 0x050701e6 -> hi 0x507 = 1287 -> p[9] = 1288 = V + 0x0E -> V = 1274
 *   x5: 0x0317012a -> hi 0x317 =  791 -> p[9] =  792 = V + 0x18 -> V =  768
 *   Obe sedi bit-presne (768 odpovida `2ff047f` z PVTL) => formule PLATI.
 *   A writer je volan JEDNOU ZA LV ENTRY / mode change, ne per-vsync
 *   => hodnota DRZI mezi volanimi. To je profil zapisovatelne paky,
 *   presne na nasi zed 1274 — a nikdy nebyla zkousena.
 *
 * CO TENHLE BEH MERI (a co stare v235 nezmerilo): stare vzorky jsou z
 * NATIVNIHO x1/x5/x10. Nas rezim je **1x3 crop preset** (6804 = 0x0962011B),
 * ten v rodine 42xxx nikdy zmeren nebyl.
 *
 * PREDIKCE (zapsana PRED behem, procesni pravidlo #1):
 *   P1: v 1x3 X1 bude `42014 = 0x050701e6`  (tj. hi = 0x507 = 1274 + 14 - 1)
 *       — stejne jako nativni x1, protoze Preview_V je 1274 v obou.
 *   P2: `4204C` hi bude o 1 mensi nez `42014` hi (nativne 0x0506 vs 0x0507).
 *   P3: `42194` hi = 0  (p[4] == 0), lo = 0x1e6 = padded_H/4 - 1.
 *   P4: `sh` (stin) a `mm` (primy MMIO) se u zapsanych registru SHODUJI.
 *       Pokud `mm` vraci nuly jako u EDMAC deskriptoru (R060), je rodina
 *       z CPU write-only a paka musi jit pres hook writeru, ne pres zapis.
 *   Nesedi-li P1, je Preview_V na ICU strane JINE nez 1274 a zed je jinde.
 *
 * CISTE PASIVNI: jen `shamem_read` + `MEM`, zadny zapis. */
/* ═══ B1443 — F42W: ZVEDNOUT ICU RAMEC `C0F42014`/`4204C` NA V = 2340 ═══════
 * ODKUD CISLA (odvozeno, ne tipnuto — [[project_B1442_F42_zmereno_3_z_39_a_write_only_2026_09_20]]):
 *   42014 = (p[8]/4 - 1) | (p[9] - 1) << 16,  p[9] = padded_V = V + 0x0E (x1)
 *   B1442 zmeril v 1x3: 42014 = 050701e6 => hi 0x507 = 1287 => padded_V = 1288
 *                                        => Preview_V = 1274  (DRZI, 157 vzorku)
 *   Pro V = 2340: padded_V = 2354 => hi = 2353 = 0x931  => 42014 = 093101e6
 *   4204C nativne 050601e6 (hi 0x506 = padded_V - 2)    => 4204C = 093001e6
 *   42194 se NEMENI — na V nezavisi (B1442: jen H).
 *
 * PROC PRAVE TYHLE DVA A NIC VIC:
 *   B1442 zmeril, ze z 12 registru, ktere `FUN_00508dfc` pise, se mezi rezimy
 *   meni JEN `42014`, `4204C`, `42194`; zbylych 9 je KONSTANTNICH
 *   (42010=0 42018=0 42040=1 42044=30000 42048=0 42050=ffffffff 42060=12
 *    42064=5 42198=0). Trojice tedy NENI „3 z 12" — je to cela geometricka
 *   podmnozina. Puvodni namitka o nekoherenci uvnitr call site padla merenim.
 *
 * METODA: synchronni substituce na engio chokepointu (`0xFF290C80`, `str r1,[r0]`)
 * s HODNOTOVYM KLICEM — presne jako `BIN_ON` vedle. Dusledky:
 *   - nacasovani se resi samo, Canon nas nemuze prepsat (B1291 prohral zavod
 *     prave tim, ze psal samostatne z hooku)
 *   - REASSERT je automaticky: po prujezdu x5 zavola writer znovu a my zase
 *     substituujeme
 *   - pri x5 tvaru (`0317012a`) se NESAHA — klic sedi jen na 1x3 X1 hodnotu
 *
 * OVERENI: `MEM()` je u teto rodiny k nicemu (B1442: write-only, mm=0 u vsech
 * 39). Jediny platny dukaz je engio stin => `shamem_read`, ktery uz vzorkuje
 * F42 sken (`f42_shB`). Proto F42 zustava ZAPNUTY.
 *
 * PREDIKCE (pred behem):
 *   Q1: `# F42W` ukaze `seen >= 1`, `sub >= 1`, `pre=050701e6 post=093101e6`.
 *   Q2: v `F42.TXT` bude `X1_1x3: c0f42014 sh=093101e6/093101e6` (dosedlo A DRZI).
 *       Vrati-li se `shB` na `050701e6`, ICU/EEKO to prepocitalo pryc.
 *   Q3: nesmi se hnout `42194` (`000001e6`) ani zadny z 9 konstantnich.
 *   Q4: sledovat downstream `hdsz` / `11394` / `1A00C` / `1155C` — pohnou-li se
 *       samy k 2340, je `42014` ZDROJ derivace, ne dalsi vystup. */
#define F42W_RUN_INIT 0        /* dvojce: 1 bajt -> 0 = nic se nepise */
static volatile uint32_t __attribute__((used, section(".data"))) f42w_run = F42W_RUN_INIT;
#define F42W_N 2
static volatile uint32_t f42w_seen[F42W_N], f42w_sub[F42W_N];
static volatile uint32_t f42w_pre[F42W_N], f42w_post[F42W_N];
static volatile uint32_t f42w_t = 0, f42w_tlast = 0;

#define F42_N     39
#define F42_MODES 3        /* 0 = X1 nativ(3x3) · 1 = X1 1x3 · 2 = x5 */
#define F42_RUN_INIT 1     /* dvojce: 1 bajt -> 0 = sken vypnuty (kontrola) */
static volatile uint32_t __attribute__((used, section(".data"))) f42_run = F42_RUN_INIT;

/* prvni (A) a posledni (B) vzorek kazdeho rezimu — rozdil rekne, jestli
 * hodnota DRZI, nebo se za behu meni (to sam jeden vzorek nepozna) */
static volatile uint32_t f42_shA[F42_MODES][F42_N], f42_shB[F42_MODES][F42_N];
static volatile uint32_t f42_mmA[F42_MODES][F42_N], f42_mmB[F42_MODES][F42_N];
static volatile uint32_t f42_cnt[F42_MODES], f42_tA[F42_MODES], f42_tB[F42_MODES];
static volatile uint32_t f42_68[F42_MODES];
static volatile uint32_t f42_dump_t = 0;

/* Vlastni soubor — do PAYLOADu se 39 radku nevejde bez rizika truncace
 * ([[feedback_log_buffer_pretekl_a_blok_zmizel]]). Prepisuje se cely. */

/* B1400 — dedikovany pozorovaci task: vzorkuje po 150 ms, dokud je LV zive,
 * v obou modech. Cisty read z PROD_BASE, nic nezapisuje. */

/* B1358 — k base/size jeste POOL a VOLAJICI.
 * B1357 nasel tri buffery `4ee00000 / 4f2a2000 / 54000000`, vsechny `0x4A2000`.
 * `0x54000000 = 0x50000000 + 0x4000000` ⇒ **case 0x6 z DRUHEHO poolu**
 * (X2 = 0x50000000), zatimco prvni dva jsou 0x6 a 0x7 z poolu X1 = 0x4AE00000.
 * Kdyz to sedi, ma pool 2 stejne rozlozeni a jeho slot pro case 0x7
 * (`0x544A2000`) je **nevyuzity** ⇒ prostor navic bez hadani.
 * `r12` drzi X pro case 0x6; `r2` uz je po scitani, takze pool dopocitavame
 * z base (`base - 0x4000000` resp. `base - 0x44A2000`) a navic logujeme `lr`,
 * aby bylo videt, ze to opravdu jde ze dvou ruznych volani. */
/* ══ B1360 — PRESUN + ZVETSENI CELEHO RINGU (porad NATIVNI V) ═════════════
 * Mapa obsazenosti obou poolu z B1359 (`# VBT`, 13 zaznamu, oba hooky ret=0),
 * konzervativne (vse ROM-deklarovane bereme jako obsazene):
 *     POOL 1 (X=0x4AE00000): VOLNO 4b5ef400..4ce00000 = 24,07 MB
 *     POOL 2 (X=0x50000000): VOLNO 507ef400..52000000 = 24,07 MB
 * Kazda dira pojme DVA buffery po 0x880000 ⇒ dva do poolu 1, jeden do poolu 2.
 * Hook bezi pri kazde alokaci zvlast ⇒ base i size se meni PER VOLANI
 * ⇒ tri buffery nemusi byt souvisle mezi sebou
 * ⇒ [[project_B1358_dva_pooly_potvrzeno_2026_09_02]]
 *
 * V zustava NATIVNI (1274) — Bilaluv poradi „buffer PRED V". Tenhle beh
 * overuje jen to, ze LV bezi z noveho mista a s vetsim bufferem. */
/* ⛔ B1360 VYSLEDEK: presmerovani na „volne" adresy ze slabu = ROZSYPANY NOISE.
 * `# VBR sub=632/627/630` a `# VBUF` hlasil nove basey se `size=880000`
 * ⇒ substituce **dosedla**, `rot` zustal 16-17 (cesta se tocila dal), ale
 * `# DGS` mel ve VSECH vzorcich tentyz konstantni hash `27560000` = smeti,
 * a user videl rozsypany noise.
 * ⇒ **Predpoklad „x-ref na 0x4EE00000 je prazdny ⇒ redirect je transparentni"
 *   je VYVRACENY.** Diry, ktere z mapy jednoho alokatoru vypadaji volne,
 *   nikdo negarantuje — vlastnikem muze byt jiny subsystem.
 * ⇒ [[project_B1360_krast_adresu_nelze_2026_09_02]]
 *
 * ══ B1361 — VLASTNI BUFFER MISTO KRADENE ADRESY ═══════════════════════════
 * Nemusime hadat, co je volne: pamet si nechame **pridelit**.
 * ⚠️ VYHRADNE `srm_malloc_suite` (= „via=1"). `shoot_*` je zakazane:
 * B1246/B1247 s nim skoncil **tvrdym hangem** (cerna obrazovka, LED po pul
 * sekunde, nutna baterka), protoze to je Canonuv spravce FOTO pameti, ktery
 * ji muze asynchronne pouzit — a soucasne do ni sypal DMA.
 * `srm_malloc_suite(0)` uz v R049/R050 **dal 39 MB** ⇒ na nasich
 * 3 x 0x880000 = 0x1980000 (25,5 MB) to staci.
 * Adresa se zarovna na 4 kB a **odstrani se UNCACHEABLE alias** (jako `hd_fix`). */
/* ══ B1384 — DVOJNÁSOBNÝ KROK ČTENÍ (jediná proměnná) ══════════════════════
 * Změřeno B1383: čtenář `C0F26500` má `xb = 3808`, `yb = 1273` (1274 řádků)
 * a **`off1b = 0`** ⇒ čte souvisle odshora = ten ořez.
 * `krok = xb + off1b`; `off1b = 3808` ⇒ krok 7616 B = **2 řádky**.
 * ⇒ Žádný POČET se nemění (1274 × 1904 zůstává), mění se jen ODKUD se čte.
 * Deskriptor se nepřepisuje per snímek (26k MMIO log: `26518` 0×, `26508` 472×)
 * ⇒ jednorázový zápis má šanci držet.
 * ⚠️ Nativní buffer má 1275 řádků ⇒ 1274×2 přeleze do sousedního (case 0xe
 *   @0x4F2A2000) — obojí mapované, pád se nečeká.
 * 🔮 PREDIKCE: horní polovina scény svisle roztažená 2×, spodní smetí. */
/* ══ B1385 — DIAGNOSTIKA: co flappuje + škáluje efekt s hodnotou? ══════════
 * B1384: `off1b 0 -> 0xee0` dosedlo, DRŽELO (9,6 s → 34 s), LV žilo, a user
 * poprvé viděl změnu: overlay 10–15 % opacity **flappující ~1 ms** mezi
 * roztaženým a **smrsknutým** (= žádaný směr).
 * Dvě otázky, obě měřitelné:
 *   (1) CO flappuje — těsná smyčka nad `26508`/`26518`, kolik různých hodnot
 *       se střídá (1 ms je rychlejší než snímek 33 ms ⇒ ne střídání snímků).
 *   (2) ŠKÁLUJE efekt s hodnotou — schodiště 0 → 1904 → 3808 → 11424,
 *       každý stupeň ~1 poll (~5 s), s NotifyBoxem ať user pozná fázi.
 * Když roztažení roste úměrně, je páka potvrzená kvantitativně a spočítá se
 * přesná hodnota pro 2340 → 1274. */
/* B1387 — koherenční sonda (pasivní) */
static volatile uint32_t koh_done = 0, koh_nw = 0, koh_nr = 0, koh_t = 0;
static volatile uint32_t koh_wv[4], koh_rv[4], koh_w[24], koh_r[24];
/* ══ B1388 — DRUHÁ STRANA PÁRU: `C0F04A18` místo `C0F26518` ═══════════════
 * B1386/87 změřily `off1b` na `C0F26518` KVANTITATIVNĚ:
 *     off1b   0      1904     3808     11424
 *     krok    1,00   1,50     2,00     4,00   řádku
 *     s       1,00   0,67     0,51     0,49   (r = 1,00 / 0,97 / 0,96 / 0,88)
 *   ⇒ **`s = 1/krok` PŘESNĚ** — páka je prokázaná i číselně.
 * ⛔ Ale znaménko je OPAČNÉ: obraz se **roztahuje** (méně scény), a my chceme
 *   **smrsknout** (víc scény). User to viděl na LCD dřív, než jsem to změřil.
 * ⇒ `off1b` na `C0F26500` rozestupuje řádky na **cílové** straně
 *   ⇒ ten kanál **PÍŠE** do zobrazovacího bufferu, nečte z něj.
 *   ⚠️ Tím padá popisek v `reference_pipeline_mapa_senzor_lcd_2026_08_31`
 *      („ch 0x13 = ČTENÍ") — role jsou nejspíš prohozené.
 * ⇒ Pro SMRSKNUTÍ potřebujeme tentýž trik na druhém kanálu páru:
 *   **ch 0x0A `C0F04A00`, jeho off1b = `C0F04A18`** (v ROM 13× jako literál).
 * 🔮 PREDIKCE: `s = 1 + off1b/xb` ⇒ při 3808 vyjde **s ≈ 2,0** = dvojnásobek scény. */
/* B1392 — hodnoty v logu musi odpovidat tomu, co se opravdu zapsalo.
 * V B1391 tu stalo `{0,3808,3808,3808}`, zatimco stupne psaly -868 a -1736
 * ⇒ log hlasil jina cisla nez kremik. Ted: jediny zapis ve stupni 1. */
/* ══ B1391 — `off1b` JE 19BITOVÝ SE ZNAMÉNKEM ⇒ umí i SMRSKNOUT ═══════════
 * Moje tvrzení „off1b je bezznaménkový" bylo NEPRAVDIVÉ. Ověřeno 3 zdroji:
 *  1) `src/edmac.c:271` `edmac_fix_off1()`: `#ifdef CONFIG_DIGIC_V off1_bits = 19`
 *     + `off << 13 >> 13` = znaménkové rozšíření
 *  2) `src/edmac.h:87`: „off1/off2 are signed on some odd number of bits"
 *  3) **Canonův vlastní ROM engio list** `0xFFA1B0C8`: `c0f30818 = 0007fffc`
 *     = off1b **−4**, a `0xFFA1B0D8`: `c0f30820 = 0007fffc` = off1a −4
 * ⇒ maska `& 0x7FFFE` z `FUN_005067E0` NENÍ „unsigned", ale 19bit se znaménkem
 *   (bit 18 = znaménko, bit 0 zahozen).
 *
 * Změřený empirický zákon z B1386: **`s = 1/(1 + off1b/xb)`**, `xb = 3808`
 * (0,67 při 1904 a 0,51 při 3808, r ≈ 0,96). Extrapolace do záporných hodnot:
 *     off1b = −868   -> s = 1,30
 *     off1b = −1736  -> s = **1,838**  a  2340/1274 = **1,8367**  ⇒ PŘESNĚ CÍL
 * ⚠️ Extrapolace ze tří kladných bodů — neověřená, právě proto tenhle běh.
 *
 * ⚠️ NEPOUŽÍVAT −3808: krok by byl 0 ⇒ čtení pořád téhož řádku.
 *
 * Stupeň 1 je zároveň **kontrola reprodukovatelnosti** B1386 — v B1389 tentýž
 * zápis nezabral, ale tam byla i reference pořízena až PO zápisu (moje chyba). */
/* ══ B1389 — DVOUÚROVŇOVÉ SESKUPENÍ na ch 0x13 (`C0F26500`) ═══════════════
 * Stav po B1386–B1388:
 *   `C0F26518` (ch 0x13)  ✅ účinný, `s = 1/krok` PŘESNĚ — ale jen ROZTAHUJE
 *   `C0F04A18` (ch 0x0A)  ⛔ dosedne, ale je inertní (`r = 1.000`)
 * `off1b` je bezznaménkový ⇒ krok jde jen zvětšit. Jediná cesta ke SMRSKNUTÍ
 * v tomhle mechanismu je **dvouúrovňové seskupení**, které ROM analýza
 * spočítala pro 2340 → 1274 bez shearu (`1274 = 26×49`, `2340 = 26×90`,
 * `49×2 − 8 = 90`):
 *     off1b = 3808   krok 2 zdrojové řádky
 *     yb    = 48     49 řádků ve skupině        (C0F26510 hi16, xb zůstává 3808)
 *     ya    = 48                                (C0F26514 hi16, xa = 0)
 *     yn    = 25     26 skupin                  (C0F2650C hi16, xn = 0)
 *     off3  = −30464 korekce −8 řádků/skupinu   (C0F26528, JEDINÉ znaménkové pole)
 * ⚠️ Zapisují se tím i POČTY (`ya`,`yn`), což je jinde smrtelná třída.
 *   Zdůvodnění výjimky: **tenhle kanál změny prokazatelně snese** — tři běhy
 *   (B1384/86/87), LV pokaždé žilo, hodnota držela, žádný crash.
 * Proto po stupních, ať je vidět, které pole to případně rozbije. */
/* B1392 — JEDEN zapis, casova rada. Stupne 2 a 3 uz NEPISOU nic (`g0`),
 * jen odebiraji dumpy +2 s a +8 s po jedinem zapisu ve stupni 1.
 * Duvod: schodiste B1391 se nedalo vyhodnotit, protoze se stav mezi stupni
 * NERESETUJE — jakmile stupen 2 ctenare rozsynchronizoval, stupen 3 uz nemeril
 * svou hodnotu, ale trosky po predchozim (`S2 ≡ S3` bit-identicky).
 * ⇒ [[project_B1391_S2_a_S3_JSOU_TOTOZNE_2026_09_06]] */
/* ══ B1393 — KOHERENTNI PAR (`xb|yb` + `off1b`) ═══════════════════════════
 * Odvozeno z `src/edmac.c: edmac_get_total_size()`, ne tipnuto:
 *   data  = xb*(yb+1)                      <- off1b se v tom NEVYSKYTUJE
 *   span  = (xb+off1b)*yb + xb + off3      <- off1b meni JEN tohle
 * Nas ctenar `ch 0x13`: xa=ya=xn=yn=0, xb=3808, yb=1273, vsechny offsety 0.
 *   off1b = 0      -> span 4 851 392 = data       (souvisly, sedi na buffer)
 *   off1b = +3808  -> span 9 698 976 = 2,00x buffer  => PRESAH do souseda v ringu
 *   off1b = -1736  -> span 2 641 464 = 0,54x buffer  => radky se PREKRYVAJI
 *   off1b = -868   -> span 3 746 428 = 0,771x buffer
 * ⇒ `off1b` NENI meritko, je to MEZERA mezi radky. Sam o sobe umi jen prekryv
 *   nebo presah — pocet radku (`yb+1`) ani delku radku (`xb`) nemeni.
 * 🔗 A sedi to na mereni: v B1391 byla hranice garbage/cisto na radku **371/480
 *   = 0,773**, model pro tehdejsi `off1b=-868` dava **0,771**. Garbage = presne
 *   ta cast platna, kam rozsynchronizovane cteni sahlo.
 * ⇒ Koherentni zmena musi hybat `yb` A `off1b` SOUCASNE tak, aby span zustal
 *   roven bufferu. Pulka radku pri dvojnasobnem kroku:
 *     xb=3808 (0x0EE0), yb=636 (0x027C)  ->  0x510 = 0x027C0EE0
 *     off1b = 3808                        ->  0x518 = 0x0EE0
 *     data = 2 425 696 (637 radku), span = 4 847 584 = 0,998x buffer  ✅
 * ⇒ [[project_B1391_S2_a_S3_JSOU_TOTOZNE_2026_09_06]] */
static volatile uint32_t o1s_i = 0;
static volatile uint32_t o1s_wr_ms = 0;   /* B1392: cas jedineho zapisu */
static volatile uint32_t o1s_pre = 0, o1s_post = 0;   /* readback 26518 kolem zapisu */
static volatile uint32_t o1s_pre10 = 0, o1s_post10 = 0; /* B1393: totez pro 26510 (xb|yb) */
static volatile uint32_t o1s_n8[4], o1s_n18[4], o1s_f8[4], o1s_f18[4], o1s_ms[4];
static volatile uint32_t o1b_n = 0, o1b_pre = 0, o1b_post = 0, o1b_t = 0;

static uint32_t vbr_to[3] = { 0, 0, 0 };
static volatile uint32_t vbr_sub[3], vbr_last = 0;
static volatile uint32_t vbr_ok = 0, vbr_got = 0, vbr_raw = 0, vbr_try = 0, vbr_via = 0;

/* 🐛 KOREKCE (userova otazka „proc to Bilal delal pres photobuffer?"):
 * moje pamet tvrdila „srm = to, co pouziva mlv_lite" — **to je NEPRAVDA.**
 * `mlv_lite.c:1573`:  `shoot_mem_suite = shoot_malloc_suite(0);`  = PRIMARNI pool
 * `mlv_lite.c:1574`:  `srm_mem_suite = use_srm_memory ? srm_malloc_suite(0) : 0;`
 *                     = **volitelny** ("Use SRM memory", help: „normally used
 *                     for still capture"), a `:1665` rika, ze **drzeni SRM
 *                     blokuje half-shutter**, proto ho hned uvolnuje.
 * ⇒ Standardni velky pool pro LV je **shoot (foto) pamet** — prave proto, ze
 *   v LV je fotograficka cesta necinna. Bilal/ML do ni bezne nahravaji.
 * ⇒ Plosny zakaz z B1247 („shoot = zakazano") byl vyvozen z JEDNOHO hangu,
 *   kde `via=3` byl navic **fallback po selhani srm** s chunkem `0x2000000`.
 *   Spravne zneni neni „shoot je jed", ale „suite se musi DRZET po celou dobu,
 *   co do ni DMA pise, a pouzivat adresy, ktere suite vrati".
 * ⇒ Poradi tedy jako v `mlv_lite`: **shoot nejdriv, srm jako zaloha**,
 *   suite se **neuvolnuje** dokud bezi LV. `# VBR via=` rekne, ktery to byl.
 * ⚠️ Riziko B1246 (tvrdy hang, nutna baterka) tim neni nulove — proto se
 *   substituuje **jen kdyz alokace vysla**, a jinak se nedela nic. */

/* ⛔ B1363 ROZHODL: `# VBUF7 NAS buffer (4801000): h1=5555 h2=5555` ⇒ obsah se
 * ve 4 vzorcich NEZMENIL ⇒ **do `srm` oblasti (`0x04801000`) obrazovy DMA
 * vubec nepise**, ackoli nase adresa dosla az do `g_config` (`gcfg=4801000`).
 * ⇒ Neni to cache ani „nekdo drzi starou adresu" — ta pamet je pro ten engine
 *   proste nepouzitelna (jina pametova oblast nez Canonovych `0x4Exxxxxx`).
 * ⇒ [[project_B1363_DMA_do_srm_nepise_2026_09_02]]
 *
 * ══ B1364 — CIL V CANONOVE OBRAZOVEM ROZSAHU, A PROKAZATELNE NEPOUZITY ═════
 * Z mapy [[reference_mapa_poolu_LV_alokatoru_2026_09_02]]:
 *   `sel 0xc` = `X+0x251A000` = **0x4D31A000, size 0x1CAE000 (30 MB)** —
 *   ROM ho deklaruje, ale v LV rezimech **nebyl ani jednou alokovan**
 *   (0 zaznamu napric peti behy) a **prekryva `sel 0xd`** ⇒ je to vzajemne
 *   vylucny buffer foto/fullres cesty, v LV necinny.
 * ⇒ Je to jedina znama oblast, ktera splnuje OBOJI:
 *      (a) lezi ve stejnem rozsahu jako funkcni `0x4EE00000` (dosazitelna pro DMA)
 *      (b) v LV ji prokazatelne nikdo nealokuje
 * Rozvrzeni (vse 64kB zarovnane, konci pred `sel 0xd` na 0x4EE00000):
 *   0x4D320000 + 0x880000 = 0x4DBA0000 + 0x880000 = 0x4E420000 + 0x880000 = 0x4ECA0000
 * ⚠️ Kdyby user prepnul do foto rezimu, `sel 0xc` se alokuje a kolidovalo by to.
 *    Pro LV pokus prijatelne.
 * `srm` uz nealokujeme (a tim se ani neblokuje half-shutter). */
/* ══ B1373 — SYNTEZA S B946: VSTUPY 2340, VYSTUPY NATIVNI ═════════════════
 * **B946** byl stav, kdy displej ZIL (`LVBUF: LIVE chg=373`, **23,3 fp/s**,
 * zadny Err70) a obraz mel jen „duchy + pruh smeti dole". Jeho sada:
 *     `08184 = 2401` (ingest otevren) + EDMAC redirect
 *     a **VSECHNO DOWNSTREAM NATIVNI**: `11394 = 1a00c = 4f9076f`,
 *     `g144/g164/g188 = 4fa`, scaler netknuty (`11ac8=80000000`, `11acc=0`)
 * ⇒ [[project_b946_pair_applied_ratio_missing_2026_08_20]], jehoz vlastni zaver:
 *   *„par je ENABLER, ne fix. Druha polovina = POMER ve scaleru."*
 *
 * Tu druhou polovinu jsme od B1352 zkouseli **spatne**: forsovali jsme
 * `11394` a `1155C` na 2340, tedy **VYSTUPY**. Dnesni serie ukazala, ze kazdy
 * nenativni vystup displej zabije, zatimco B1354 (vse nativni) zil 27 s.
 *
 * 🔑 S pomerem `637/1170` vyjde `outV = 2340 * 637/1170 = **1274** = NATIV`.
 * Staci tedy rict 2340 jen na **VSTUPU** (`08184`, `+0x164`) a nechat EEKO,
 * aby si vystup spocital — a ten zustane nativni.
 * ⇒ zadny nenativni vystup ⇒ podle dnesniho pravidla ma displej **zit**,
 *   a pritom se konecne uplatni shrink, ktery B946 chybel (dnes ho umime
 *   zapnout patchem bypassu `EPX`, B1343 — to B946/B947 jeste nemely). */
static void vbr_alloc(void)
{
    if (vbr_ok || vbr_try) return;
    vbr_try = 1;
    vbr_to[0] = 0x4D320000u;
    vbr_to[1] = 0x4DBA0000u;
    vbr_to[2] = 0x4E420000u;
    vbr_via = 3;                 /* 3 = staticky cil v Canonove rozsahu */
    vbr_ok = 1;
    return;
}

/* ══ B1394 — ZVETSIT `size` V MISTE, BEZ STEHOVANI ════════════════════════
 * OPRAVA 2026-09-09: develop-OUT NENI druhy buffer. `mem_defs.h:16-17` (DryOS)
 * `CACHEABLE(x) = x & ~0x40000000`, takze namerene `0x0EE00000` = `0x4EE00000`
 * a `0x14000000` = `0x54000000`, a B1387 u obou zmeril rozsah presne `0x4A2000`.
 * ⇒ Je to TENTYZ MEMNAVI LV preview buffer pres cached alias.
 * ⇒ [[project_OPRAVA_develop_OUT_JE_TENTYZ_buffer_2026_09_09]]
 *
 * Z mapy poolu: `sel 0xd (0x4A2000)` + `sel 0xe (0x4A2000)` + volno `0x700000`
 * = souvisle `0x1044000` = 17,0 MB od `0x4EE00000` (a tataz sablona od
 * `0x54000000` v poolu 2). Potreba `0x87F780` = 8,50 MB ⇒ **vejde se, a base
 * zustava NATIVNI.** ⇒ [[reference_mapa_poolu_LV_alokatoru_2026_09_02]]
 *
 * CHYBEJICI BUNKA MATICE (jedina nezkousena):
 *                nativni size          zvetseny size
 *   nativni base   B1359 = 6/6         <- TENHLE BEH
 *   presunuty base B1365 = 3/12        B1364 = 0/6
 * B1364 sam priznal, ze menil misto A velikost naraz ⇒ „zvetseni je smrtelne"
 * je zaver z KONFUNDOVANEHO behu, ne z ciste promenne.
 *
 * `sel 0xe` (`0x4F2A2000`) se NESAHA, ale zvetseni pres nej preleze. Tri
 * nezavisle indicie, ze v LV nahledove rotaci neni:
 *   1. B1387 — 96 vzorku po 8 ms + 24 dvojic: neobjevil se ANI JEDNOU
 *   2. B1357 — `h1==h2` (obsah se mezi polly nemeni)
 *   3. ROM   — jedina prima alokace `0xe` je pod `GMT_RESOURCE_CONDITION_TA10_DECODE`
 *              (`FUN_ff333dfc @ff3342c4`) = JPEG dekod/resize, tedy PREHRAVANI
 * ⇒ [[reference_memtypy_MEMNAVI_kdo_je_alokuje_2026_09_09]]
 * ⚠️ Kolize by se proto projevila v prehravani/quick review, ne v LV. */
static volatile uint32_t vsz_sub[2], vsz_skip_e = 0, vsz_t0 = 0, vsz_tl = 0;
/* B1396 — citace SKUTECNYCH engio_write() sady (deklarace nahore, pouziti v logu) */
static volatile uint32_t w_edmac = 0, w_prod = 0, w_oct = 0;

#define DECIM_OFF1B  3920u               /* 280 + 3640 = 0xF50 */
/* ══ B1414 — ROZDELENI DECIM NA DVE NEZAVISLE CASTI ═════════════════════════
 * Korelace je 5:0 — `DECIM_ON=1` skoncilo ERR70 v B1408, B1409, B1411, B1412,
 * B1413; `DECIM_ON=0` (B1406, B1407, B1410 2x) ani jednou. A pritom
 * `# SEDC 0 volani` + `sed=279` hooku (session byla plnohodnotna, ne useknuta)
 * ⇒ blok v `sed_hook` se PROKAZATELNE neprovedl (ch 0x19 nikdy neprisel).
 * ⇒ Jedine druhe misto, ktere `DECIM_ON` zapina, je POLL (cteni C0F26910/18).
 * Ten je sice uvnitr `06804 == 0x0962011B`, ale ta signatura muze nakratko
 * nastat i behem prestavby cesty, aniz by se 1x3 ustalilo.
 * ⇒ `DECIM_POLL` to oddeluje: substituce zustava ZAP, cteni z pollu VYP.
 *   crash zmizi  ⇒ vinik je cteni `C0F26910`/`C0F26918` z pollu
 *   crash zustane ⇒ vinik je pritomnost bloku v `sed_hook` (ne jeho vykonani) */
#define DECIM_RUN_INIT 0   /* B1423: VYP — runtime hradlo decimace */

static volatile uint32_t decim_n = 0, decim_pre_ybxb = 0, decim_pre_o1 = 0, decim_post_ybxb = 0, decim_post_o1 = 0;
static volatile uint32_t decim_ybsub = 0, decim_o1sub = 0, decim_sed = 0;   /* B1408: sed_hook cesta */

/* ══ B1418 — RUNTIME HRADLO MISTO `#define` ════════════════════════════════
 * Duvod: 8 buildu se bisectovalo pres `#define DECIM_ON`, a MERENIM se ukazalo,
 * ze to zadny cisty pokus nikdy nebyl — prepnuti makra meni CODEGEN:
 *     B1415 -> B1416:  decim_try +216 B, sed_hook +8 B,
 *                      `cam_dump_poll` +124 B (prerozdeleni registru po CELE
 *                      funkci, ackoli jediny `DECIM_ON` blok v pollu je v obou
 *                      buildech MRTVY — `DECIM_POLL = 0`)
 *     B1416 -> „jen zrusit volani": `cam_dump_poll` skoci ZPET na 13264
 * ⇒ „zapnuto/vypnuto" se nikdy nedalo oddelit od „jinak prelozeno".
 *   B1417 uz vyloucil velikost `.text` jako pricinu
 *   ⇒ [[project_B1417_VELIKOST_TEXT_NENI_PRICINA_2026_09_12]].
 * ⇒ Hradlo je od ted RUNTIME promenna. Oba varianty se prekladaji ze STEJNEHO
 *   kodu, takze `.text` je bajt po bajtu identicky a lisi se JEDINY bajt
 *   v `.data`. Tim je codegen jako promenna nadobro odstranen.
 * `section(".data")` je nutne: s hodnotou 0 by promenna spadla do `.bss`
 * a obe varianty by pak nemely stejny tvar sekci. */
static volatile uint32_t __attribute__((used, section(".data"))) decim_run = DECIM_RUN_INIT;

/* ════ B1423 — ZDROJ DERIVACE: develop deskriptor 0x1F0 na `obj+8` ═════════
 * PROC TADY (odvozeno z ROM, nic se netipuje):
 *   `SSDEV_SetSsDevelopPathParam` @0xFF342DF4 dela pro rezim 1
 *       memcpy(param_1 + 2, 0xFF93F8B0 + 0x1F0, 0x1F0)     (= slot k1)
 *   a `param_1 + 2` je bajtove `handle + 8`. Slot k1 nese
 *       +0x144 = +0x164 = +0x188 = 0x4FA = 1274.
 *   Jediny volajici v celem ROM je `BL` @0xFF183EB8 (sken vsech BL):
 *       ff183eb4: e594000c   ldr r0,[r4,#0xC]     <- handle
 *       ff183eb8: eb06fbcd   BL 0xff342df4
 *       ff183ebc: e59d0000   ldr r0,[sp]          <- SEM sedi hook
 *   `SSDEV_StartSsDevelopPath` @0xFF34310C posila plnou konfiguraci do EEKO
 *   jen kdyz `param_1[0x85]` (= +0x214) == 0, a pak ho nastavi na 1
 *   ⇒ prenos je JEDNORAZOVY a tohle je jedine okno PRED nim.
 * PROC TO JESTE NIKDO NEZKUSIL: vsechny dosavadni pokusy (11394, 1155C, hdsz,
 *   PVIN, pomerova tabulka) sahaly AZ ZA ten prenos = downstream.
 *   B1274/B1276 trefily spravny buffer ve spatnem okamziku (drzely 449/468
 *   vzorku a `g_config+0x144` se nehnul).
 * PROC SE NEPISE te2 ANI NIC DOWNSTREAM: beh `pt030221753` (2026-08-30) zmeril,
 *   ze po POUZE upstream zmene si EEKO prepocitala `1155C`->`1A00C`->`11394`
 *   SAMA behem 13 s a LV u toho zilo 48+ s. Derivace funguje; nas ukol je
 *   zmenit jeji ZDROJ, ne ji pomahat.  ⇒ jedna promenna = cilove V.
 * ⇒ [[project_11394_2339_ODVOZENE_NENI_SMRTELNE_2026_09_13]]                */
#define SSD_HOOK_ADDR 0xFF183EC0u   /* B1472: o 1 instr. dal (idx 0x6C0) — 0xFF183EBC (idx 0x6A0) uvolnen pro zapisovou stranu pyramidy */   /* hned ZA `BL 0xFF342DF4` */
#define SSD_HOOK_ORIG 0xE5900014u   /* ldr r0,[r0,#20] — z ROM1.BIN; ssd_hook pouziva jen regs[4], ten se nemeni */   /* ldr r0,[sp] — cteno z ROM1.BIN, nehadano */
#define SSD_OBJP      0x00026408u   /* literal [0xFF183B44] — zaloha na handle */
#define SSD_NAT_V     1274u         /* slot k1 +0x144, cteno z ROM */
#define SSD_RUN_INIT  3 /* B1493 zpet */             /* 0 = PASIVNI · 1 = V 1080 · 2 = V 2154 · 3 = V 2340 */
/* ══ B1428 — SUBSTITUOVAT AZ PO NATIVNIM PRECHODU DO 1x3 ════════════════════
 * B1426 i B1427 dosahly deklarace 2340 (hdsz/11394/1A00C), ale dump develop
 * bufferu (B1427 `007_DEV.yuv`) ukazal obraz jen v hornich ~54 % — produkci
 * drzi `C0F1155C = 0x04F9076F` (vstup resizeru 1274).
 * Korpus 283 behu: `1155C` skoci na `0x0923076F` (2340) SAM, ale jen kdyz
 * `C0F08184` PREJDE 1317 -> 2401 pri stavbe 1x3 cesty. V obou nasich bezich
 * ten prechod nenastal: v B1426 uz tam nase 2340 bylo predem, v B1427
 * crop_rec 1x3 nenaskocil (`08184` = 525 cely beh).
 * ⇒ Hradlo: substituovat teprve, az je `1155C` NATIVNE na 2340. Pak sedi
 *   obe poloviny najednou a kazda z nich je samostatne zmerena.
 * ⚠️ Nesubstituuje-li se napoprve (SetParam vystrelil driv nez prepocet),
 *   staci vyskocit z 1x3 a zpet — SetParam vystreli znovu (B1423b). */
#define SSD_WAIT_INIT 0             /* 1 = cekat na 1155C==2340 · 0 = chovani B1427 */
static volatile uint32_t __attribute__((used, section(".data"))) ssd_wait = SSD_WAIT_INIT;
#define SSD_GO_1155C  0x0923076Fu
static volatile uint32_t __attribute__((used, section(".data"))) ssd_run = SSD_RUN_INIT;
#define BOUNCE_RUN_INIT 0
static volatile uint32_t __attribute__((used, section(".data"))) bnc_run = BOUNCE_RUN_INIT;

#define SSD_N 6
#define SSD_F 16
static const uint16_t ssd_off[SSD_F] = {
    0x000,0x004,0x028,0x13C,0x144,0x150,0x15C,0x164,
    0x168,0x16C,0x170,0x184,0x188,0x194,0x19C,0x1DC };
static volatile uint32_t ssd_hits=0, ssd_ns=0, ssd_sub=0, ssd_bad=0, ssd_last=0;
/* B1423c — `hits = 0` musi byt VYLOZITELNE: bez casu zapisu sondy je nulovy citac
 * jen snimek, ne mereni ⇒ [[feedback_payload_padleho_behu_je_zastaraly_snimek]] */
static volatile uint32_t ssd_wr_t=0, ssd_wr_n=0, ssd_pre=0, ssd_post=0, ssd_t_sub=0;
static volatile uint32_t ssd_skip=0, ssd_l55=0, ssd_l54=0;   /* B1428 */
static volatile int      ssd_ret=-99;
static uint32_t ssd_t[SSD_N], ssd_ds[SSD_N], ssd_r68[SSD_N], ssd_r4[SSD_N];
static uint32_t ssd_h1[SSD_N], ssd_h2[SSD_N], ssd_gate[SSD_N], ssd_mode[SSD_N];
static uint32_t ssd_f[SSD_N][SSD_F], ssd_pyr[SSD_N][10];

/* handle se NEHADA: zkusi se obe cesty a vrati se ta, ktera projde kontrolou.
 * Kontrola = ukazatel v RAM, deskriptor ma rezim 1..3 a vysku 16..4095. */
static uint32_t ssd_chk(uint32_t h)
{
    if (h < 0x1000u || h >= 0x20000000u || (h & 3u)) return 0;
    uint32_t m = (uint32_t)MEM(h + 8u);
    if (m < 1u || m > 3u) return 0;
    uint32_t v = (uint32_t)MEM(h + 8u + 0x144u);
    if (v < 16u || v > 4095u) return 0;
    return h;
}
static uint32_t ssd_handle(uint32_t r4, uint32_t *o1, uint32_t *o2)
{
    uint32_t h1 = 0, h2 = 0;
    if (r4 >= 0x1000u && r4 < 0x20000000u && !(r4 & 3u)) h1 = (uint32_t)MEM(r4 + 0xCu);
    uint32_t b = (uint32_t)MEM(SSD_OBJP);
    if (b >= 0x1000u && b < 0x20000000u && !(b & 3u))    h2 = (uint32_t)MEM(b + 0xCu);
    *o1 = h1; *o2 = h2;
    uint32_t h = ssd_chk(h1);
    if (!h) h = ssd_chk(h2);
    return h;
}

/* JEDNA PROMENNA = cilove V. Cela V-rodina se z nej dopocita tady, koherentne.
 * NESAHAT na +0x000 (rezim), +0x004 (=1, EEKO na nem asertuje 1:1:1:1),
 * +0x028, +0x168/+0x16C (=0, assert), zadne H pole, zadnou pyramidu. */
static void ssd_apply(uint32_t d)
{
    /* ══ B1425 — UPLNA KOHERENTNI SADA, ne jen outV ══════════════════════════
     * B1423c/B1424 menily jen +0x144/+0x164/+0x188 a NECHALY PYRAMIDU na 1280.
     * Dusledek zmeren na dvou nezavislych bodech (a vzorec je reprodukuje BIT-PRESNE):
     *     y_start = ((rec0_H - outV) >> 1) - 3 ;  y_end = outV + y_start - 1
     *   baseline pt013162913 (ZIVE):  rec0_H=1280 outV=1274 -> 0 / 1273
     *       mereno  c0f3b0d8=50      (0)     c0f3b0dc=4f907bf (1273)   ✔
     *   beh A pt013164046 (ZAMRZLO): rec0_H=1280 outV=1080 -> 97 / 1176
     *       mereno  c0f3b0d8=610050  (97)    c0f3b0dc=49807bf (1176)   ✔
     *   ⇒ okno kompozitoru zacinalo 97 radku ZA zacatkem obrazu a koncilo
     *     96 radku ZA poslednim vyrobenym radkem. Proto se cesta zastavila.
     *
     * Pyramida (hexdump ROM slotu k1 @0xFF93FAA0, overeno rucne): 5 urovni,
     * stride 0x34, H v hi16 na +0x40, V v hi16 na +0x44; lo16 MUSI zustat 0.
     *     +0x040 H=1904  +0x044 V=1280
     *     +0x074 H= 952  +0x078 V= 640
     *     +0x0A8 H= 476  +0x0AC V= 320
     *     +0x0DC H= 238  +0x0E0 V= 160
     *     +0x110 H= 119  +0x114 V=  80
     * H se NEMENI (sirku nesahame), meni se jen V rada.
     *
     * rec0_H = ceil16(outV + 6): plati na slotech k0,k1,k5,k6,k7 (5/8).
     *   ⚠️ NEplati na k2/k3/k4 — ale NAS slot je k1 a tam plati
     *   (1274 + 6 = 1280 = presne pyramida). Sirsi tvrzeni "8/8" je NEPRAVDA.
     * +0x188 = rec0_H - 6: na k1 plati (1280-6 = 1274).
     *   ⇒ pro outV=1080 ma byt +0x188 = 1082, NE 1080. Dosud jsme tam psali 1080. */
    /* ══ B1426 — CILOVE V = 2340, protoze to je cislo, ktere pipeline UZ ZNA ════
     * Korpus 283 behu (`tools/reader_join.py`): vstup do 1x3 preklopi LESRSZ retez
     * na 2340 SAM, v 69 bezich — `C0F1155C = 0x0923076F` (= vyska 2340) a poměr
     * `C0F1154C` = `0x027D0492` (637/1170 -> 1274) nebo `0x00400075` (64/117 -> 1280).
     * Deklarace tedy na 2340 UMI dojit bez nas; `hdsz` pritom drzi 1274 ve VSECH
     * 2180 vzorcich, kde jsme ho nepsali ⇒ chybi PRODUKCE, ne deklarace.
     * A `V=1080` (B1424/B1425) neni hodnota, kterou tahle pipeline zna: pomerova
     * faze na nas zapis reagovala, ale vydala x5 sablonu `0x02FF047F` (768x1152)
     * ⇒ [[project_1155C_2340_JE_NATIVNI_v_69_behech_2026_09_19]],
     *   [[project_minus48_je_NATIVNI_a_11394_x5_je_NASE_2026_09_19]] */
    uint32_t v = (ssd_run == 3u) ? DEV_V : (ssd_run == 2u) ? 2154u : 1080u;
    if ((uint32_t)MEM(d + 0x144u) != SSD_NAT_V) return;   /* klic: jen nativni 1x3 slot */
    /* B1428 — druhy klic: pustit se do toho AZ kdyz resizer uz nativne mluvi o 2340 */
    if (ssd_wait && (uint32_t)shamem_read(0xC0F1155Cu) != SSD_GO_1155C) { ssd_skip++; return; }
    ssd_l55 = (uint32_t)shamem_read(0xC0F1155Cu);
    ssd_l54 = (uint32_t)shamem_read(0xC0F1154Cu);
    uint32_t rec = (((v + 6u) + 15u) / 16u) * 16u;        /* ceil16(outV+6) */
    ssd_pre = (uint32_t)MEM(d + 0x144u);
    MEM(d + 0x144u) = v;
    MEM(d + 0x164u) = v;
    MEM(d + 0x188u) = rec - 6u;
    for (uint32_t i = 0, r = rec; i < 5u; i++, r >>= 1)
        MEM(d + 0x44u + i * 0x34u) = r << 16;             /* V rada, lo16 = 0 */
    /* ══ B1438 — `+0x178` hi = rec0_H/2 ════════════════════════════════════
     * Diff vsech 8 ROM slotu: `+0x178` hi se VZDY rovna `+0x78`, tj. pyramide
     * urovni 1 = rec0_H/2 (k1 640, k2 328, k3 640, k4 640, k5/k6 392).
     * Dosud jsme ho nechavali na nativnich 640, i kdyz rec0_H sel na 2352
     * ⇒ nekoherence. Lo16 (956) je sirkova vetev, tu nesahame.
     * ⚠️ `+0x17C` (96:96) se NEMENI — z diffu se ODVODIT NEDA (k2 ma 160:96
     *    pri MENSIM rec0_H) ⇒ pravidlo #4, netipovat.
     * ⇒ [[reference_blok_0x1F0_kompletni_diff_slotu_2026_09_19]] */
    MEM(d + 0x178u) = ((rec >> 1) << 16) | ((uint32_t)MEM(d + 0x178u) & 0xFFFFu);
    ssd_post = (uint32_t)MEM(d + 0x144u);                 /* READ-BACK = dukaz */
    ssd_t_sub = (uint32_t)get_ms_clock();
    ssd_sub++;
}

static void ssd_hook_b(uint32_t *regs, uint32_t *stack, uint32_t pc)
{
    if (!lvfix_on) return;   /* LVFIX3 prepinac */
    (void)stack; (void)pc;
    ssd_hits++;
    uint32_t h1 = 0, h2 = 0;
    uint32_t h = ssd_handle(regs[4], &h1, &h2);
    if (!h) { ssd_bad++; return; }
    uint32_t d = h + 8u;
    /* B1435 — MASTER HRADLO je `te2r_run`: ridi te2 zapis I develop V, aby
     * dvojce bylo 1 bajt a sada se zapinala/vypinala jako CELEK. Rozdelit je
     * nelze: kazda polovina zvlast vyrobi nesoulad (B1434 = vystup 693 vs
     * kompozitor 1274 => cerny displej)
     * ⇒ [[project_B1434_display_umre_kdyz_vystup_neni_1274_2026_09_19]] */
    if (ssd_run && te2r_run) ssd_apply(d);     /* volani je VZDY prelozene */
    ssd_last = h;
    if (ssd_ns < SSD_N) {
        uint32_t i = ssd_ns;
        ssd_t[i]   = (uint32_t)get_ms_clock();
        ssd_ds[i]  = (uint32_t)lv_dispsize;
        ssd_r68[i] = (uint32_t)shamem_read(0xC0F06804u);
        ssd_r4[i]  = regs[4];
        ssd_h1[i]  = h1;  ssd_h2[i] = h2;
        ssd_gate[i]= (uint32_t)MEM(h + 0x214u);
        ssd_mode[i]= (uint32_t)MEM(h + 0x20Cu);
        for (uint32_t k = 0; k < SSD_F; k++) ssd_f[i][k] = (uint32_t)MEM(d + ssd_off[k]);
        for (uint32_t k = 0; k < 10u;   k++) ssd_pyr[i][k] = (uint32_t)MEM(d + 0x40u + 4u*k);
        ssd_ns++;
    }
}

/* ══ B1420 — SW RENDER: CAPTURE BUFFER → LCD (obchazi celou zamrzlou cestu) ══
 * Proc tudy: develop output je pevnych 1274 radku (per-mode ROM tabulka
 * @0xFF93FAA0, immovable) => nahled je CROP hornich ~54 % sceny. Vsechny paky
 * na vystupni strane jsou 5 mesicu mrtve (POSTMORTEM_2026_09_02).
 * ALE B1405 dokazal, ze CELA scena (2399 radku) v capture bufferu JE a da se
 * precist — dumpli jsme ji jako obrazek. Tenhle build ji misto do souboru
 * kresli rovnou na LCD. Canonova pipeline se tim vubec neresi.
 * Recording-safe: ctem jen capture buffer, nic v nem nemenime.
 *
 * Mechanismus = `CBR_DISPLAY_FILTER` (ML, `CONFIG_DISPLAY_FILTERS` je na
 * 5D3.123 zapnuty — platform/5D3.123/internals.h:79). Tentyz hook pouziva
 * `silent.mo` (`silent_pic_preview`) i `mlv_lite`, takze to neni nase novota:
 *   ctx == 0  → vratit, jestli filtr ma bezet
 *   ctx != 0  → ctx je `struct display_filter_buffers *`, kreslime do `dst_buf`
 * Vyhoda proti `CBR_VSYNC`: o casovani a double-buffering se stara display kod,
 * nezavodime s pipeline o obsah bufferu.
 *
 * Format cile: YUV422 **UYVY** (`src/imgconv.h:20`
 * `UYVY_PACK(u,y1,v,y2) = u | y1<<8 | v<<16 | y2<<24`), tedy jedno 32b slovo =
 * dva pixely. Sedive => U = V = 0x80 ⇒ slovo `0x00800080 | y<<8 | y<<24`.
 * ⚠️ POZOR: `write_capture_dump` (B1405) sklada bajty OPACNE (Y,128) — to je
 * format toho .yuv souboru pro nasi analyzu, NE format LCD bufferu.
 *
 * Hradlo je RUNTIME (`swr_run` v `.data`), ne `#define` — dnesni lekce:
 * prepnuti makra meni codegen napric modulem a zadny bisect pak neni
 * jednoproměnny ⇒ [[feedback_hradlo_pres_define_meni_codegen]].
 * ⇒ dvojice binarek se lisi JEDINYM bajtem.
 *
 * VYKON: v tesne smycce nesmi byt deleni — ARM946 nema HW divider a
 * `__aeabi_uidiv` by na 172 800 pixelu zabil snimek. Proto se mapovani
 * x i y predpocita do LUT a prepocita jen pri zmene geometrie. */
#define SWR_RUN_INIT 0        /* B1422: SW render VYPNUT — tenhle beh je o decimaci */
#define SWR_WMAX     1024     /* strop LUT, realne LV je 720x480 */
#define SWR_HMAX     720
/* ══ B1421 — FAZOVE KONSTANTNI VZORKOVANI (oprava pruhovani) ════════════════
 * B1420 vzorkoval `sx = ox*xb/W & ~3` (krok ~5 B zarovnany na slovo) a bral
 * horni bajt slova. To beatuje se DVEMA periodami zdroje naraz:
 *   - 14bit packing: 4 px = 7 B  => bitova faze se pri 4B kroku opakuje az po 28 B
 *   - Bayer mozaika: sloupce R/G/G/B, perioda 2 px
 * DOKLAD (ne odhad): autokorelace radku z `pt012221808_004_CAP.yuv` ma peak na
 * k = 11 vystupnich px = ~56 zdrojovych bajtu = 2x28. Ten dump proto vypada
 * jako svisle pruhovany sum, ne jako scena.
 * ⇒ Vzorkovat KROKEM 28 B: nasobek 4 (zarovnani `ldr`), nasobek 7 (bitova faze
 *   14bit konstantni), = 16 px (sude => Bayer parita sloupcu konstantni).
 *   Pro 16bit data je 28 B taky platny krok, jen hrubsi ⇒ funguje bez ohledu
 *   na to, ktery packing to nakonec je. (Packing rozhodne `006_ROW.bin`.)
 * Vedlejsi zisk: 3640/28 = 130 vzorku na radek misto 360 ⇒ 2,8x mene UNCACHED
 * cteni, coz je prave ta draha cast.
 * Svisle totez: `swr_ylut[j] &= ~1` drzi konstantni Bayer paritu RADKU. */
#define DUMP_W 720
#define DUMP_H 480

static volatile uint32_t capd_off = 0, capd_var = 0, capd_df = 0, capd_probed = 0;

/* bajt na libovolne adrese (MEM je 32b, little-endian — stejne jako 006_ROW) */
static inline uint32_t capd_byte(uint32_t a)
{
    return ((uint32_t)MEM(a & ~3u) >> ((a & 3u) * 8u)) & 0xFFu;
}

/* Vybere fazi vzorkovani z jednoho radku. Skore = var/(diff+1)^2, tedy
 * (sd/(diff+1))^2 — maximum ma prubeh, ktery ma KONTRAST a je zaroven HLADKY.
 * Sum ma vysoke oboji, plocha sed nizke oboji; obraz ma vysoky prvni a nizky druhy. */

/* ═══ B1446 — JE CAPTURE BUFFER ŽIVÝ? PŘÍMÝ TEST ═══════════════════════════
 * B1445: oprava faze dosedla (`offset=1 var=4009 diff=4` = nejlepsi v historii),
 * ale `004_CAP.yuv` byl porad vodorovne pruhovany:
 *     CAP  sd=69,7  horiz.diff=16,7  VERT.diff=40,2   vert/sd = 0,58
 *     DEV  sd=63,1  horiz.diff= 6,7  VERT.diff= 2,7   vert/sd = 0,04
 * Stride vylouceny merenim: `ED ch=0x04 yb=2399 xb=3640 off1b=0` => krok 3640.
 * Nepriamy doklad zivosti: TYZ radek (`yb/2`) mel pri VYBERU faze nejlepsi
 * offset 1, a v `006_ROW.bin` (dumpnuto pozdeji) offset 17.
 *
 * Tenhle beh to ma prokazat PRIMO, dvema nezavislymi zpusoby:
 *
 * (1) `# LIVE` — tyz radek precteny 4x hned po sobe. Je-li buffer staticky,
 *     jsou vsechny ctyri kopie BIT-SHODNE (d12 = d23 = d34 = 0). Kazdy nenulovy
 *     rozdil = DMA pise pod rukama. Meri se i ms na jedno cteni, aby bylo videt,
 *     jak dlouho cely dump trva.
 *
 * (2) `010_CAPA.yuv` + `011_CAPB.yuv` — TYZ obsah dumpnuty DVAKRAT, podruhe
 *     v OPACNEM poradi radku (dole nahoru, ulozeno ale spravne). Staticky buffer
 *     => oba soubory BAJT PO BAJTU shodne. Zivy => lisi se a pruhy budou JINDE,
 *     protoze kazdy radek je z jineho okamziku.
 *     Vzorkuje se 180 bodu/radek misto 720 (4x kratsi dump) — kdyby pruhy
 *     zmizely uz tim, je prodleva cteni jedinou pricinou.
 *
 * PASIVNI: jen cteni, zadny zapis do pipeline. */
#define LIVE_N     4
static volatile uint32_t live_d[LIVE_N], live_ms[LIVE_N], live_done = 0, live_max = 0;

/* ═══ B1447 — KDE PŘESNĚ KONČÍ OBSAH V CAPTURE BUFFERU ═════════════════════
 * B1446 zmeril DVEMA dumpy v opacnem poradi, ze capture deklaruje yb=2399,
 * ale obsah ma jen ~1540 radku:
 *     A (shora dolu):   src  244 .. 1784   (64 % vysky)
 *     B (zdola nahoru): src  279 .. 1809   (64 % vysky)
 *     obsah   src  299-1699: min=31 max=255 rozsah=224
 *     spodek  src 1799-2394: min=31 max= 65 rozsah= 34   <- PRAZDNY, ne tmavy
 * ⇒ [[project_B1446_CAPTURE_MA_JEN_1540_RADKU_2026_09_20]]
 *
 * Tohle to zpresnuje na JEDEN RADEK a overuje STABILITU V CASE:
 *   - pro kazdy z yb zdrojovych radku spocita ROZSAH (max-min) z 65 vzorku
 *   - ulozi cely profil binarne (1 bajt na radek) => da se dolait offline
 *   - udela to DVAKRAT s odstupem (~1,6 s a ~8 s). Jsou-li hranice stejne,
 *     je orez STRUKTURALNI (geometrie), ne nahoda snimku nebo expozice.
 *
 * Proc rozsah a ne sd: je to jedno pruchodem, bez nasobeni, a na merenych
 * datech oddeluje obsah (224) od prazdna (34) s velkou rezervou.
 *
 * PASIVNI — jen cteni. */
/* Tri prahy, ne jeden. Simulace na 010_CAPA (180 vzorku/radek) ukazala, ze
 * vysledek je na prahu CITLIVY:  30 -> src 144..2389 (sum prosel)
 *                                40 -> src 164..1789
 *                                60 -> src 244..1784  (stabilni)
 *                                80 -> src 244..1784  (stabilni)
 * Modul ma jen 65 vzorku/radek, takze rozsahy vyjdou mensi nez v simulaci
 * => spravny prah se NEHADA, vypisou se hranice pro vsechny tri a rozhodne
 * se z nich. Cely profil je stejne v .bin, takze se da doladit offline. */
static volatile uint32_t prof_ya0[3], prof_ya1[3], prof_yb0[3], prof_yb1[3];
static volatile uint32_t prof_ta=0, prof_tb=0, prof_n=0, prof_done=0;
static volatile uint32_t capd_a2=0, capd_x2=0, capd_y2=0;
static volatile uint32_t prof_sa=0, prof_la=0, prof_ma=0;   /* A: start, delka, mean */
static volatile uint32_t prof_sb=0, prof_lb=0, prof_mb=0;   /* B */

/* B1449 — profil do VLASTNIHO textoveho souboru. V B1447 i B1448 se hranice
 * druheho pruchodu nedostaly do payloadu (`done=0`), protoze `# PROF` se tiskne
 * driv, nez druhy pruchod probehne. Tady uz na poradi zapisu payloadu nic
 * nezavisi. */

/* ═══ B1451 — PASIVNI DUMP Hiv-V TABULKY (`ch 0x18`, C0F26808/10) ═════════
 * Hypoteza 2026-09-26: `ch 0x18` je CTECI kanal (edmac.c IS_READ = ch & 8),
 * nativne 16 B x 1318 radku na 0x01BD2C78. E24 zveda rozmer na 2402 radku,
 * adresa zustava ⇒ radky 1318+ ctou pamet ZA tabulkou (bily sum B1437).
 * Tady jen CTEME: 2600 x 16 B od zive adresy (uncached alias), dvakrat v case.
 * Zadny zapis, zadna nova paka. ⇒ [[project_CHYBEJICI_CLEN_Hiv_V_tabulka_1318_2026_09_26]] */
static volatile uint32_t hiv_addr[2], hiv_size[2], hiv_t[2], hiv_n = 0;
static volatile uint32_t pyr_hits, pyr_subA, pyr_subB, pyr_szsub, pyr_last;
static int pya_gr_ret, pya_aw_ret;
static volatile uint32_t pya_gr_n, pya_aw_n, pya_skip, pya_pool_last;
static volatile uint32_t pyw_hits, pyw_subB, pyw_last;

#define SWR_SAMP_STEP 28
#define SWR_SAMPMAX   512
static volatile uint32_t __attribute__((used, section(".data"))) swr_run = SWR_RUN_INIT;

static volatile uint32_t swr_calls = 0, swr_draws = 0, swr_nogate = 0, swr_nocap = 0;
static volatile uint32_t swr_ms_last = 0, swr_ms_max = 0, swr_ms_sum = 0;
static volatile uint32_t swr_ch = 0xFF, swr_addr = 0, swr_yb = 0, swr_xb = 0;
static volatile uint32_t swr_w = 0, swr_h = 0, swr_pitch = 0;
static uint16_t swr_xlut[SWR_WMAX / 2];   /* index do swr_rowbuf pro vystupni slovo */
static uint32_t swr_ylut[SWR_HMAX];
static uint8_t  swr_rowbuf[SWR_SAMPMAX];  /* jeden zdrojovy radek, uz podvzorkovany */
static volatile uint32_t swr_nsamp = 0;
static uint32_t swr_lut_key = 0;          /* xb,yb,W,H — pri zmene prepocitat */

/* Najdi capture kanal STEJNOU metodou jako B1405 (`write_capture_dump`):
 * EDMAC ch N: adresa = C0F04008 + N*0x100, size = C0F04010 + N*0x100 = (yb<<16)|xb.
 * Full-height capture = yb ~2399. Overeno merenim: ch=4 addr=0d31a000 yb=2399 xb=3640. */
static int swr_find_capture(void)
{
    /* Rychla cesta: kanal uz zname => 2 MMIO cteni misto 64. Tohle bezi
     * pri KAZDEM dotazu display filtru, takze na tom zalezi. */
    if (swr_ch != 0xFFu) {
        uint32_t sz = (uint32_t)shamem_read(0xC0F04010u + swr_ch * 0x100u);
        uint32_t yb = sz >> 16, xb = sz & 0xFFFFu;
        if (yb >= 2200u && yb <= 2500u && xb >= 1000u) {
            uint32_t a = (uint32_t)shamem_read(0xC0F04008u + swr_ch * 0x100u);
            if (a) { swr_addr = a; swr_yb = yb; swr_xb = xb; return 1; }
        }
        swr_ch = 0xFFu;                   /* uz nesedi — projit znovu vsechny */
    }
    for (uint32_t c = 0; c < 0x20u; c++) {
        uint32_t sz = (uint32_t)shamem_read(0xC0F04010u + c * 0x100u);
        uint32_t yb = sz >> 16, xb = sz & 0xFFFFu;
        if (yb >= 2200u && yb <= 2500u && xb >= 1000u) {
            uint32_t a = (uint32_t)shamem_read(0xC0F04008u + c * 0x100u);
            if (!a) return 0;
            swr_ch = c; swr_addr = a; swr_yb = yb; swr_xb = xb;
            return 1;
        }
    }
    return 0;
}

static void swr_build_lut(uint32_t xb, uint32_t yb, uint32_t W, uint32_t H)
{
    uint32_t key = (xb << 20) ^ (yb << 8) ^ (W << 4) ^ H;
    if (key == swr_lut_key) return;
    if (W > SWR_WMAX) W = SWR_WMAX;
    if (H > SWR_HMAX) H = SWR_HMAX;
    uint32_t ns = xb / SWR_SAMP_STEP;
    if (ns > SWR_SAMPMAX) ns = SWR_SAMPMAX;
    if (ns < 1u) ns = 1u;
    swr_nsamp = ns;
    for (uint32_t i = 0; i < W / 2u; i++) {      /* xlut = INDEX do swr_rowbuf */
        uint32_t k = (i * 2u * ns) / W;
        if (k >= ns) k = ns - 1u;
        swr_xlut[i] = (uint16_t)k;
    }
    for (uint32_t j = 0; j < H; j++)
        swr_ylut[j] = ((j * yb) / H) & ~1u;      /* suda radka = konst. Bayer parita */
    swr_lut_key = key;
}

/* B1522 — DESQUEEZE NA DISPLEJI. LCD vetev da 464 r. (16/39) vystredene v 720x480 (r. 8..471);
 * spravny pomer 1x3 = 5712:2266 = 2,52:1 ⇒ na 714 px sirky 283 r. Filtr: dst r. [top,top+OUT) = src
 * r. 8 + (y-top)*464/OUT, zbytek cerny (U=Y=V=0, chroma int8). Za Canonem/EEKO ⇒ nemuze zamrznout cestu. */
static volatile uint32_t dsq_calls = 0, dsq_draws = 0;
/* B1523 — PROC B1522 NEKRESLIL (dotazu=122 kresleno=0, stejne B1420 545/0): ML kresli filtr jen
 * kdyz display_filter_enabled() = mdf && zebra_should_run() && !should_draw_zoom_overlay().
 * Vzorkujeme kazde hradlo v zivem 1x3 (ctl_task 50 ms) ⇒ vime, ktere drzi. */
extern int get_global_draw(void);
extern int liveview_display_idle(void);
extern int zebra_should_run(void);
extern int should_draw_zoom_overlay(void);
extern int display_filter_enabled(void);
extern int menu_active_and_not_hidden(void);
extern int job_state_ready_to_take_pic(void);
extern int gui_state, lv_paused, mirror_down;
static volatile uint32_t dg_n, dg_ret1, dg_gd, dg_idle, dg_zsr, dg_mz, dg_dfe, dg_menu, dg_gs0, dg_job, dg_mir, dg_pause, dg_gm3;
static volatile uint32_t dg_ds, dg_gs, dg_gm, dg_disp;
/* B1525 — EEKO YuvToVram: snimek konci az kdyz maska cekajicich bitu 0x01E80548 = 0 (agent Ghidra:
 * 1=vstup EDMAC, 8=vystup ch5, 0x10=platno, 0x80=histogram C0F16xxx s oknem z ICU zpravy [0x01E82008..20]).
 * Ctem necachovane (0x40000000|adr). */
#define EK_U(a) (*(volatile uint32_t *)(0x40000000u | (a)))
static volatile uint32_t ek_n, ek_mask_last, ek_mask_or, ek_nz, ek_done_last, ek_msg[7];
static volatile uint32_t ek_m80, ek_m01, ek_m08, ek_m10;
static volatile uint32_t ek_r[6], ek_s[6];
static void ek_sample(void)
{
    uint32_t m = EK_U(0x01E80548u);
    ek_n++; ek_mask_last = m; ek_mask_or |= m; if (m) ek_nz++;
    if (m & 0x80u) ek_m80++;
    if (m & 0x01u) ek_m01++;
    if (m & 0x08u) ek_m08++;
    if (m & 0x10u) ek_m10++;
    ek_done_last = EK_U(0x01E80560u);
    for (int i = 0; i < 7; i++) ek_msg[i] = EK_U(0x01E82008u + 4u * (uint32_t)i);
    static const uint32_t rr[6] = { 0xC0F16080u, 0xC0F16084u, 0xC0F16088u, 0xC0F1608Cu, 0xC0F1114Cu, 0xC0F15008u };
    for (int i = 0; i < 6; i++) { ek_r[i] = *(volatile uint32_t *)rr[i]; ek_s[i] = (uint32_t)shamem_read(rr[i]); }
}
/* B1526 — OPRAVA STALLU LCD VETVE: EEKO dokonci snimek az kdyz histogram C0F16xxx precte cele sve okno.
 * Okno NENI z te2, ale z ICU struktury histogramu: ctx = MEM(0x2D30C) (literal FF3422A8, FUN_003426f4 kopiruje
 * ctx+0x98 (7 slov) -> VRAM_StartVramPath param_1[0x9e..] -> zprava EEKO pri KAZDEM startu). ctx+0xA0 x0,
 * +0xA4 y0, +0xA8 w, +0xAC h. Canon: 0/0x25/0x2D0/0x195 (y1 = 441) > vystup 283 r. ⇒ bit 0x80 visi (B1525).
 * Oprava: okno uvnitr vystupu LCD (0,0,720,out-1); mimo 1x3 vratit puvodni. */
static volatile uint32_t bars_n = 0;   /* B1527 */
static volatile uint32_t lcd_out = 0;   /* FX7: vyska LCD obrazu pri orezu (16:9 = 399), 0 = desqueeze deskriptoru */
#define HW_OUT (lcd_out ? lcd_out : lm_hw_out(LM))
/* FX7c: sirka LCD vystupu pro okno histogramu. EEKO ceka na IRQ histogramu (bit 0x80 masky 0x01E80548); okno z ICU (ctx+0xA0) mimo
 * vystup ⇒ IRQ neprijde ⇒ LCD stoji (reference_EEKO_YuvToVram_maska_cekajicich_bitu). T2a: vystup 510 px, okno 720 ⇒ stall. */
static volatile uint32_t lcd_w = 0;
#define HW_W (lcd_w ? lcd_w : 720u)
static volatile uint32_t hw_ctx, hw_orig[4], hw_have, hw_set, hw_rest, hw_bad, hw_now[4];
static void hist_win_tick(int want)
{
    if (!lvfix_on) want = 0;   /* LVFIX3 */
    uint32_t c = MEM(0x2D30Cu);
    if (c < 0x1000u || c > 0x20000000u) { hw_bad++; return; }
    hw_ctx = c;
    volatile uint32_t *w = (volatile uint32_t *)(c + 0xA0u);
    uint32_t nw[4] = { 0u, 0u, HW_W, HW_OUT - 1u };
    int ours = (w[0] == nw[0] && w[1] == nw[1] && w[2] == nw[2] && w[3] == nw[3]);
    if (want) {
        if (!ours) {
            if (!hw_have && (w[2] != 0x2D0u || w[3] > 480u)) { hw_bad++; }
            else {
                if (!hw_have) for (int i = 0; i < 4; i++) hw_orig[i] = w[i];   /* FX7c: puvodni Canon okno jen 1× (ne nase predchozi) */
                hw_have = 1;
                for (int i = 0; i < 4; i++) w[i] = nw[i];
                hw_set++;
            }
        }
    } else if (ours && hw_have) {
        for (int i = 0; i < 4; i++) w[i] = hw_orig[i];
        hw_rest++;
    }
    for (int i = 0; i < 4; i++) hw_now[i] = w[i];
}
static void dsq_gate_sample(void)
{
    dg_n++;
    if (pset_armed && is13_cache) dg_ret1++;
    if (get_global_draw()) dg_gd++;
    if (liveview_display_idle()) dg_idle++;
    if (zebra_should_run()) dg_zsr++;
    if (should_draw_zoom_overlay()) dg_mz++;
    if (display_filter_enabled()) dg_dfe++;
    if (menu_active_and_not_hidden()) dg_menu++;
    if (gui_state == 0) dg_gs0++;
    if (job_state_ready_to_take_pic()) dg_job++;
    if (mirror_down) dg_mir++;
    if (lv_paused) dg_pause++;
    if (*(int *)0x26574 <= 3) dg_gm3++;
    dg_ds = lv_dispsize; dg_gs = gui_state; dg_gm = *(int *)0x26574;
    dg_disp = *(volatile uint32_t *)(*(volatile uint32_t *)0x24758u + 4u);   /* YUV422_LV_BUFFER_DISPLAY_ADDR (bez HDMI) */
}
static unsigned int swr_filter(unsigned int ctx)
{
    if (lvfix_blocked || fx_pwr_ev) return 0;   /* FX91 (REPORT2 TOP1): po vypinaci ML display filter VYP ⇒ displej zpet na nativni YUV buffer, nez Canon zhasina displej (OTHER_SUSPEND ceka na display driver bez timeoutu) */
    if (ctx == 0) {                       /* ma filtr vubec bezet? */
        swr_calls++;
        if (!swr_run) return 0;
        if (!decl_gate()) { swr_nogate++; return 0; }   /* jen zivy 1x3 v X1 */
        if (!swr_find_capture()) { swr_nocap++; return 0; }
        return 1;
    }

    struct display_filter_buffers *b = (struct display_filter_buffers *)(uintptr_t)ctx;
    if (!b || !b->dst_buf) return CBR_RET_CONTINUE;

    struct vram_info *v = get_yuv422_vram();
    if (!v || v->width <= 0 || v->height <= 0) return CBR_RET_CONTINUE;
    uint32_t W = (uint32_t)v->width, H = (uint32_t)v->height;
    if (W > SWR_WMAX) W = SWR_WMAX;
    if (H > SWR_HMAX) H = SWR_HMAX;
    uint32_t stride = (v->pitch > 0) ? (uint32_t)v->pitch / 4u : W / 2u;
    swr_w = W; swr_h = H; swr_pitch = (uint32_t)v->pitch;

    uint32_t xb = swr_xb, yb = swr_yb;
    if (!xb || !yb) return CBR_RET_CONTINUE;
    swr_build_lut(xb, yb, W, H);

    uint32_t src = swr_addr | 0x40000000u;    /* UNCACHED alias — vid DMA data */
    uint32_t *dst = (uint32_t *)b->dst_buf;
    uint32_t t0 = (uint32_t)get_ms_clock();

    uint32_t ns = swr_nsamp;
    for (uint32_t oy = 0; oy < H; oy++) {
        uint32_t rb = src + swr_ylut[oy] * xb;
        /* faze 1 — nacist radek s KONSTANTNI fazi (drahe uncached cteni, jen ns x) */
        for (uint32_t k = 0; k < ns; k++)
            /* B1445: tataz oprava faze jako v write_capture_dump.
             * swr_run je 0, takze na TOMHLE behu to nic nemeni — jen at
             * nezustane v modulu druha kopie te same chyby. */
            swr_rowbuf[k] = (uint8_t)capd_byte(rb + k * SWR_SAMP_STEP + capd_off);
        /* faze 2 — rozexpandovat do LCD radku (uz jen z SRAM) */
        uint32_t *o = dst + oy * stride;
        for (uint32_t i = 0; i < W / 2u; i++) {
            uint32_t y = swr_rowbuf[swr_xlut[i]];
            o[i] = 0x00800080u | (y << 8) | (y << 24);  /* UYVY, U=V=128 */
        }
    }

    uint32_t dt = (uint32_t)get_ms_clock() - t0;
    swr_ms_last = dt; swr_ms_sum += dt;
    if (dt > swr_ms_max) swr_ms_max = dt;
    swr_draws++;
    return CBR_RET_CONTINUE;
}

/* ══ B1416 — SUBSTITUCE VYSTRCENA Z `sed_hook` DO VLASTNI FUNKCE ═══════════
 * B1415 (delici test) rozhodl: `DECIM_ON` JE vinik ERR70, ackoli se jeho kod
 * PROKAZATELNE neprovadi (`# SEDC 0 volani` pri `sed=279` hitech, `poll=0(n=0)`).
 * Zmereno v objektu, proc — pouha PRITOMNOST bloku meni prolog `sed_hook`:
 *     DECIM_ON=0 (cisty):  push {r4,r5,r6,r7,r8,lr}        velikost 0x1b0
 *     DECIM_ON=1 (ERR70):  push {r4,r5,r6,r7,r8,r9,sl,lr}  velikost 0x260
 * ⇒ gcc si v hooku sahne navic po **r9 a r10 (sl)**. `sed_hook` bezi uvnitr
 *   Canonova `SetEDmac`, takze na tom, co se v nem dela s temito registry,
 *   zalezi — a je to jediny rozdil, ktery mezi cistym a padajicim buildem zbyl.
 * ⇒ Blok se presouva do vlastni `noinline` funkce. V hooku zustava jedina
 *   podminka a volani, takze se prolog ma vratit na 6 registru.
 * Kontrola pred nasazenim: `push` v `sed_hook` musi byt zase {r4..r8,lr}. */
static __attribute__((used, noinline)) void decim_try(uint32_t st)
{
    if (!decim_run) return;          /* B1418: runtime hradlo — viz decim_run */
    if (!decl_gate()) return;
    if (!(st >= 0x1000u && st < 0x50000000u && !(st & 3u))) return;
    decim_sed++;
    if ((uint32_t)MEM(st + 0x20u) == 2339u &&      /* p3[8]  = yb    */
        (uint32_t)MEM(st + 0x18u) == 3360u &&      /* p3[6]  = xb    */
        (uint32_t)MEM(st + 0x04u) ==  280u) {      /* p3[1]  = off1b */
        /* ══ B1422 — OPRAVA: yb ZUSTAVA 1274, meni se JEN krok ═════════════
         * Mereni (LOTUS `E 1 17 c0f26900`) dokazalo, ze decimace B1411/B1416/
         * B1419 DOSEDLA (`4910d20` = yb 1169) — a vsech 7 takovych behu umrelo.
         * Padly payload to zatajil: `pl_write` bezi v ~1-2 s, substituce az v
         * ~5-6 s, takze `# SEDC 0 volani` byl zastaraly snimek, ne mereni.
         * ⇒ [[project_ERR70_JE_Z_DECIMACE_payload_byl_zastaraly_2026_09_12]]
         *
         * PROC to zabijelo (aritmetika, ne dohad):
         *   nativni pitch CH19 = xb + off1b = 3360 + 280 = 3640
         *                      = PRESNE jeden capture radek  ⇒ cte souvisle
         *   consumer:  ch 0x0a = 1274 radku, ch 0x13 = 1273  (LOTUS, zmereno)
         *   B1411 dalo yb = 2339/2 = 1169  ⇒ consumer chtel 1274, dostal 1169
         *                                  ⇒ HLADOVENI o 105 radku = nekoherentni sada
         * To je presne ZAKON projektu: kazdy nenativni POCET zastavi cestu.
         *
         * ⇒ Nechat POCET, ktery derivace vyrobila (1274), a zmenit JEN KROK:
         *   off1b = 3920 ⇒ pitch 7280 = 2 capture radky
         *   1274 radku x 2 = 2548 zdrojovych radku ⇒ pokryje CELOU scenu (2399)
         *   span = 7280*1274 + 3360 = 9 278 080 B
         *   capture buffer = 2400*3640 = 8 736 000 B
         *   ⇒ presah 542 080 B = 149 radku = 5,8 % (jen CTENI, spodnich ~6 %
         *     obrazu bude smeti — prijatelna cena za zbylych 94 % cele sceny) */
        MEM(st + 0x20u) = 1274u;         decim_ybsub++;
        MEM(st + 0x04u) = DECIM_OFF1B;   decim_o1sub++;
    }
}
/* ══ B1410 — SEDC: obsah deskriptoru CH19 v OKAMZIKU volani SetEDmac ═══════
 * B1408/B1409 value-key nikdy nevystrelil a duvod je v DIAGNOSTICE, ne v pace:
 * `SEDD` tiskne obsah struktury az na KONCI behu (`sedh_r2[ch]` drzi jen ADRESU),
 * a ch 0x19 je volan ~62x za beh ⇒ dumpoval se obsah POSLEDNIHO volani, ne ten
 * z konfigurace 1x3. Namereny `@0x1b0514` mel `p3[6]=4d31a000` = ADRESA, ne sirka.
 * ROM `FUN_00a02c84` (overeno ctenim, ne tipnuto):
 *     MMIO+0x10 = p3[6] | p3[8]<<16   ⇒ xb = p3[6], yb = p3[8]
 *     MMIO+0x18 = p3[1] & 0x7FFFE     ⇒ off1b = p3[1]
 * Crosscheck merenim na ch 0x18: p3[6]=0x10, p3[8]=0x525 ⇒ C0F26810=0x0525_0010 ✔
 * Tady se zaznamena to, co Canon REALNE predava. CISTE PASIVNI, zadny zapis.
 * ⇒ [[KARTA_B1410]] */
#define SEDC_W    11u          /* p3[0..10] = presne rozsah, ktery worker cte */
#define SEDC_FIX  8            /* prvnich N volani */
#define SEDC_LAST 8            /* poslednich N (kruhove) */
#define SEDC_SL   (SEDC_FIX + SEDC_LAST)
static volatile uint32_t sedc_n = 0;      /* celkovy pocet volani SetEDmac(0x19) */
static uint32_t sedc_w[SEDC_SL][SEDC_W];
static uint32_t sedc_t[SEDC_SL], sedc_p3[SEDC_SL], sedc_a[SEDC_SL], sedc_fl[SEDC_SL];
static uint32_t sedc_g[SEDC_SL], sedc_m10[SEDC_SL], sedc_m18[SEDC_SL];
static volatile uint32_t hdsz_try = 0, hdsz_land = 0, hdsz_rev = 0;
static volatile uint32_t hdsz_pre = 0, hdsz_post = 0, hdsz_t = 0;
static volatile uint32_t hdsz_gate = 0, hdsz_set = 0;
/* B1398 — PASIVNI MERENI, ktere v B1397 chybelo.
 * `yn_xn` (C0F04A0C) a `ya_xa` (C0F04A14) v LV NIKDY nebyly zmereny. Kdyz jsou
 * nenulove, je nas jediny zapis do `A10` nekoherentni (trida off1b/B1391). */
#define ADSC_N 8
static volatile uint32_t adsc_b4[ADSC_N], adsc_pre[ADSC_N], adsc_post[ADSC_N];
static volatile uint32_t adsc_b4_n = 0, adsc_n = 0;
/* B1398 — i1/i2 KOLEM zapisu (B1397 je mel az po zamrzu ⇒ kauzalita neznama) */
#define TSEL_N 6
static volatile uint32_t tsel_i1[TSEL_N], tsel_i2[TSEL_N], tsel_ms[TSEL_N];
static volatile uint32_t tsel_n = 0;

/* ══ B1359 — DRUHY PASIVNI HOOK: spolecny tail `0xFF16610C` ═══════════════
 * Hook na `0xFF166170` vidi jen vetev case `0xd`/`0xe`. Vsechny ostatni case
 * konci v `0xFF16610C: str r0,[r1]` (r0 = size, base uz ulozil vlastni case).
 * Zaznamem odtud dostaneme **kompletni obsazenost obou poolu**
 * (`0x4AE00000` a `0x50000000`) = jediny podklad, na kterem se da vybrat
 * tri volne oblasti po `0x87F780` bez hadani.
 * ⚠️ Selektor = index tabulky + 7 (`sub r6,r3,#7`) — moje drivejsi cisla
 *   case byla o 7 nizsi. ⇒ [[project_B1358_dva_pooly_potvrzeno_2026_09_02]] */
#define VBT_N      16
static volatile uint32_t vbt_n = 0, vbt_hits = 0;
static volatile uint32_t vbt_base[VBT_N], vbt_size[VBT_N], vbt_cnt[VBT_N], vbt_sel[VBT_N];

static volatile uint32_t pyr_hits = 0, pyr_subA = 0, pyr_subB = 0, pyr_szsub = 0, pyr_last = 0;

static volatile uint32_t pyw_hits = 0, pyw_subB = 0, pyw_last = 0;

/* ═══ B1473 — CELA PYRAMIDA (L0..L4) OBOU SAD DO VOLNE PAMETI, cteni i zapis ═══
 * Hook na `cmp rX,#17` v obou MEMNAVI funkcich (GetRead FUN_00166080 @0xFF16609C,
 * AllocateWrite FUN_00165E30 @0xFF165E4C): tam uz je ip = index sady (ldrsb),
 * r0 = &base, r1 = &size, r3 = sel. Pro sel 7..0xb zapiseme vlastni base/size
 * a r0/r1 presmerujeme na odkladni promenne ⇒ Canonuv case zapise tam, tail
 * (prepnuti sady, citac) probehne normalne. Cile uvnitr poolu sady
 * (mnavGetMemoryNo: [pool, pool+0x5200000)), overene kanarkem B1469/B1472. */
#define PYA_GR    0xFF16609Cu      /* cmp r6,#17  (GetRead) */
#define PYA_GR_O  0xE3560011u
/* LVFIX_MOD2: hook posunut z 0xFF165E4C (cmp r7,#17; cache idx 0x640 = KOLIZE s mlv_lite dialog timer
 * 0xFF4B7648 ⇒ „Hack error“) na 0xFF165E3C (ldr r2,[r2]; idx 0x620). Tam r2 = &globalu (base = MEM(r2)),
 * r12 jeste neni nacten ⇒ pya_aw_hook si ho dopocita stejne jako ROM (ldrsb [base + sel*2 + 0x49]). */
#define PYA_AW    0xFF165E3Cu      /* ldr r2,[r2,#0]  (AllocateWrite) */
#define PYA_AW_O  0xE5922000u
static const uint32_t pya_sz[5]  = { 0x930000u, 0x498000u, 0x126000u, 0x49800u, 0x12600u };
static const uint32_t pya_A[5]   = { 0x4B600000u, 0x4BF40000u, 0x4C3E0000u, 0x4C510000u, 0x4C560000u };
static const uint32_t pya_B[5]   = { 0x50700000u, 0x51040000u, 0x514E0000u, 0x51610000u, 0x51660000u };
static volatile uint32_t pya_dummy[2];
#define DEVA_BASE 0x4C580000u      /* volna oblast poolu A (kanarek GAP 0x4C580000..0x4CE00000) */
#define DEVA_SIZE (LM->dev_buf)       /* >= (2266+1) x 3808 = 0x83B9A0 */
/* B1519 — B1518: develop B (0x54000000) ma ruzove radky 1280–1397 (za nativnim koncem 1274 lezi 0x544A2000,
 * kam nekdo zapisuje), A po presunu cisty ⇒ presun i B do volne mezery poolu B za pyramidou
 * (kanarek B1469: 0x506E7C00–0x52000000 bez zapisu; pyramida B do 0x51672600). */
#define DEVB_MV   1
#define DEVB_BASE 0x51680000u
static volatile uint32_t deva_n = 0;
/* B1513 — PYRAMIDA DO LEGALNE PRIDELENE PAMETI (srm_malloc_suite pri initu modulu).
 * B1512 CRASH: `hLvJob->hJpegMemSuite` (VramStage.c:891) + `IsSuiteSignature(hSuite)` (PackMem.c:599)
 * = tentyz assert jako ERR70 pri REC ⇒ pyramida v „volne" (nepridelene) pameti poolu A/B prepisuje
 * bloky, ktere si Canon pozdeji alokuje (JPEG/zaznam) ⇒ zamrzy 30–70 s, pad pri REC. */
static uint32_t pya_A_dyn[5], pya_B_dyn[5];
static volatile uint32_t pya_srm_ok = 0, pya_srm_got = 0, pya_srm_chunks = 0;
static int pya_gr_ret = -1, pya_aw_ret = -1;
static volatile uint32_t pya_gr_n = 0, pya_aw_n = 0, pya_skip = 0, pya_pool_last = 0;
/* FX63 (08.10.) HLIDAC SAD PYRAMIDY: laggy stav = Shrek pise tutez sadu 2 snimky po sobe (s13). Ghidra: mnavLvAllocateWriteMemory FF165E30
 * PREPNE index sady (struct+0x49+sel*2, (i+1)%2) pri KAZDEM volani ⇒ AABB = zapis sel 7 (L0) se nevola 1× za snimek. Za snimek (mezi STOPy):
 * pocet volani W7 (AllocateWrite) / R7 (GetRead) a sada posledniho (1 = pool A 0x4AE00000, 2 = pool B); + LR a uloha posledniho W7/R7. */
static void py_note(int w, uint32_t pool, uint32_t lr)
{
    uint32_t pp = pool == 0x4AE00000u ? 1u : pool == 0x50000000u ? 2u : 3u;
    const char *tn = get_current_task_name(); char *dst = w ? py_w7_task : py_r7_task; int i = 0;
    if (tn) for (; i < 10 && tn[i]; i++) dst[i] = tn[i];
    dst[i] = 0;
    if (w) { py_w7++; py_wp = pp; py_w7_lr = lr; py_w7_t = (uint32_t)get_us_clock(); }
    else   { py_r7++; py_rp = pp; py_r7_lr = lr; py_r7_t = (uint32_t)get_us_clock(); }
}
static void pya_apply(uint32_t *regs, volatile uint32_t *cnt)
{
    uint32_t sel = regs[3];
    if (sel == 7u && DBG(DBG_SHREK)) py_note(cnt == &pya_aw_n, *(volatile uint32_t *)(regs[2] + (regs[12] << 2) + 0xCu), regs[13]);   /* FX63 */
    if ((sel == 7u || sel == 8u) && x5t_w) { uint32_t pl = *(volatile uint32_t *)(regs[2] + (regs[12] << 2) + 0xCu); x5pr_put(cnt == &pya_aw_n ? 1u : 2u, sel, pl == 0x4AE00000u ? 1u : pl == 0x50000000u ? 2u : 3u); }   /* X5L1k pasivne */
    if (!lvfix_on && sel == 7u && cnt == &pya_aw_n) {   /* X5T9: AllocateWrite L0 pyramidy = nova sada pro SSLT ⇒ dlazdice + okno hned */
        uint32_t a = x5_act();
        if (a >= 3271u && a <= 3273u) {
            uint32_t pool = *(volatile uint32_t *)(regs[2] + (regs[12] << 2) + 0xCu), pi = (pool == 0x50000000u) ? 1u : 0u, ph = x5_ph();
            uint32_t t = (a != 3272u) ? (x5_c7 & 1u) : ((x5_c7 >> 1) & 1u);   /* 3271/3273 L R L R, 3272 L L R R */
            x5_c7++; x5_w7[pi]++;
            x5_tof[pi] = (((ph & 1u) ? x5_tprev : t) ^ ((ph >> 1) & 1u)) & 1u;
            x5_tprev = t; x5_wt = t; x5_win_write(t); x5_t7 = (uint32_t)get_us_clock();
            x5_ev[x5_evn & 31u] = (uint8_t)(0x80u | (pi << 1) | t); x5_evn++;
        } else if (a == 1636u || x5_o4(a)) {   /* CZ3: + 1799; FX185: + O4 (e2_hook_in pridava 0 = slozeny snimek) */   /* FX172 a1T: sada pyramidy tohoto snimku = „zive“ (2), dokud ji e2_hook_in (start SSLT tehoz snimku [K FF16C220]) neprideli pulku L/R */
            uint32_t pool = *(volatile uint32_t *)(regs[2] + (regs[12] << 2) + 0xCu), pi = (pool == 0x50000000u) ? 1u : 0u;
            x5_tof[pi] = 2u; a1t_pi = pi; a1t_n7++; a1t_t7 = (uint32_t)get_us_clock();
        }
    }
    const x5w_t *xe = (!lvfix_on && sel == 0xDu) ? x5w_find(x5_act()) : 0;
    if (cnt == &pya_gr_n && !lvfix_on && sel == 0xDu && a1t_blank && a1t_blk_ok && lv_dispsize == 5 && regs[0] && regs[1] && !RECORDING && !r0_hold   /* FX225: za PREPARING/REC nikdy cerno (zivy obraz) */
        && ((xe && x5_full(xe->w) && !a1t_full_ok && (int32_t)(a1t_blk_until - (uint32_t)get_ms_clock()) > 0) || a1t_zb)) {   /* FX179: + prechod do 5× (i nativni sada) */   /* FX175: zive faze 3.3K 16:9 ⇒ LCD cte cerny snimek (klik a nacist) */
        uint32_t pool = *(volatile uint32_t *)(regs[2] + (regs[12] << 2) + 0xCu);
        if (pool == 0x4AE00000u || pool == 0x50000000u) {
            *(volatile uint32_t *)regs[0] = a1t_blk_kind ? (DEVA_BASE_X5 + 0x2000u) : A1T_BLK; *(volatile uint32_t *)regs[1] = a1t_blk_kind ? 0x488000u : A1T_BLK_SZ;   /* FX191 */
            regs[0] = (uint32_t)&pya_dummy[0]; regs[1] = (uint32_t)&pya_dummy[1];
            (*cnt)++; a1t_nblk++; if (a1t_zb) a1t_nzbg++; return;
        }
    }
    if (xe && (xe->sw == 3264u || xe->tile || xe->at) && regs[0] && regs[1]) {   /* X5T2: 3.3K develop 3264 ⇒ buffer A/B jako FIRE (x5: L0 pyramidy A 0x4CE00000 = konec DEVA, B 0x52000000 > konec DEVB) */
        uint32_t pool = *(volatile uint32_t *)(regs[2] + (regs[12] << 2) + 0xCu);
        if (pool == 0x4AE00000u || pool == 0x50000000u) {   /* X5T7 dlazdice: JEDEN spolecny buffer X (obe sady, cteni i zapis) — dlazdice se skladaji */
            uint32_t woff = 0u;
            if (cnt == &pya_aw_n && (xe->tile == 5u || xe->tile == 11u || (xe->tile == 6u && x5_dev_tile()))) woff = 2560u;   /* X5T14: 11 = prava napevno */   /* X5T8/8b: zapis +1280 px (prava dlazdice) */
            if (cnt == &pya_aw_n && xe->tile == 6u) { if (woff) x5_aw_r++; else x5_aw_l++; }
            if (cnt == &pya_aw_n && xe->tile >= 7u && xe->tile <= 9u) {   /* X5T9: dlazdice podle sady pyramidy, kterou tento develop cte (job[0] zapsan pred touto alokaci) */
                uint32_t j0 = *(volatile uint32_t *)0x46690u | 0x40000000u, pj = (j0 >= 0x50000000u) ? 1u : 0u, po = (pool == 0x50000000u) ? 1u : 0u;
                if (j0 < 0x4AE00000u || j0 >= 0x55200000u) x5_j0bad++;
                uint32_t t = x5_tof[pj] & 1u, dt = (uint32_t)get_us_clock() - x5_t7;
                if (t) woff = 2560u;
                x5_dq[po][t]++; if (dt < x5_dtmin) x5_dtmin = dt; if (dt > x5_dtmax) x5_dtmax = dt;
                x5_cur_t = t; x5_cur_po = po;   /* X5T10: pro kopii pri startu jobu */
                x5_ev[x5_evn & 31u] = (uint8_t)(0x40u | (po << 2) | (pj << 1) | t); x5_evn++;
            }
            if (cnt == &pya_aw_n && xe->at) {   /* FX172 a1T: pulka podle sady pyramidy, kterou develop cte (job[0]); R ⇒ zapis od sloupce wp − wd (3264 B), zive (2) ⇒ levy okraj */
                uint32_t j0 = *(volatile uint32_t *)0x46690u | 0x40000000u, pj = (j0 >= 0x50000000u) ? 1u : 0u, po = (pool == 0x50000000u) ? 1u : 0u, t = x5_tof[pj];
                if (t > 2u) t = 2u;
                if (t == 1u) woff = (xe->wp - xe->wd) * 2u;
                a1t_dq[po][t]++; x5_cur_t = t; x5_cur_po = po; a1t_taw = (uint32_t)get_us_clock();
                if (xe->at == 2u) for (int k = 0; k < 5; k++) o4_job[k] = *(volatile uint32_t *)(0x46690u + 4u * (uint32_t)k);   /* FX186 readback: adresy L0..L4, ktere develop cte */
                if (xe->at == 2u && t == 0u && o4_ck && x5cp_alive && !fx_pwr_ev && (!RECORDING || r5_keep)) { o4_epo = po; o4_etaw = a1t_taw; o4_etry = 0; o4_erun = 0; SetHPTimerAfterNow(1000, o4_etick, o4_etick, 0); }   /* FX188 B */
            }
            if (cnt == &pya_gr_n && xe->at && x5_cur_t <= 1u) {   /* FX173 pasivne: LCD (GetRead sel 0xD) cte buffer — bezi prave kopie DO nej? (H_COPYLATE) */
                uint32_t b = ((pool == 0x50000000u) ? DEVB_BASE_X5 : DEVA_BASE_X5) + 0x2000u, d = (uint32_t)get_us_clock() - a1t_taw;
                a1t_gr++;
                if (x5cp_busy && x5cp_dst == b) a1t_race++;
                if (xe->at == 2u) {   /* FX188: LCD bere buffer b — je v nem cerstva kopie R? */
                    if (x5cp_busy && o4_cpbuf == b) o4_race++;
                    else if (o4_cpend_buf == b) { uint32_t m = (uint32_t)get_us_clock() - o4_cpend_t; if (m < o4_mgmin) o4_mgmin = m; if (m > o4_mgmax) o4_mgmax = m; }
                    else o4_nocp++;
                }
                if (d < a1t_grdmin) a1t_grdmin = d;
                if (d > a1t_grdmax) a1t_grdmax = d;
            }
            uint32_t xb = (((xe->tile >= 8u && xe->tile <= 9u) || xe->at) && pool == 0x50000000u) ? DEVB_BASE : DEVA_BASE;   /* FX172: a1T = A/B jako 3273 */   /* X5T9 2buf: sada B vystupu ⇒ DEVB (A/B jako X5T2 3264) */
            uint32_t xt = ((xe->tile && xe->tile < 12u) || xe->at) ? 1u : 0u;   /* X5T15: V0b (tile 12/13) = A/B DEVA/DEVB jako „3264“, ne spolecny X */
            *(volatile uint32_t *)regs[0] = xt ? (xb + 0x2000u + woff) : (pool == 0x4AE00000u) ? DEVA_BASE : DEVB_BASE;
            *(volatile uint32_t *)regs[1] = xt ? (0x880000u - 0x2000u) : 0x880000u;
            regs[0] = (uint32_t)&pya_dummy[0];
            regs[1] = (uint32_t)&pya_dummy[1];
            (*cnt)++; x5_dev_mv++;
        }
        return;
    }
    if (!lvfix_on && o4_pyr && sel >= 7u && sel <= 0xBu && regs[0] && regs[1] && (x5_o4(x5_act()) || x5_act() == 1641u)) {   /* FX191: + 2K (L1 3,57 MB); CZ3: + 1799 (L1 3,24 MB) */
        /* FX186 O4: pyramida h 1280 se do nativnich slotu x5 nevejde — L1 (ch 0x14) 3 176 960 B > sel 8 2 621 440 B ⇒ pretekala do L2 („cartoon“ [M FX185], trida B1467).
         * Vsech 5 urovni obou sad do slotu FIRE (pya_A/pya_B, velikosti pya_sz pro 2352 r.) — tataz cesta jako 1x3 FIRE (lvfix_on vetev nize) [M]; AW i GR, stejny predikat
         * jako x5_sslt (sada vysky jen pri x5_act) ⇒ zapis i cteni vzdy z tehoz mista. Oblasti v O4 jinak nikdo nepouziva [M PH0 FX185: 0 zmen]. */
        uint32_t pool = *(volatile uint32_t *)(regs[2] + (regs[12] << 2) + 0xCu);
        const uint32_t *t = (pool == 0x4AE00000u) ? pya_A : (pool == 0x50000000u) ? pya_B : 0;
        if (t) {
            *(volatile uint32_t *)regs[0] = t[sel - 7u]; *(volatile uint32_t *)regs[1] = pya_sz[sel - 7u];
            regs[0] = (uint32_t)&pya_dummy[0]; regs[1] = (uint32_t)&pya_dummy[1];
            (*cnt)++; o4_pyn[sel - 7u]++;
        } else o4_pyskip++;
        return;
    }
    if (!lvfix_on) return;   /* LVFIX3 prepinac */
    /* B1519: sel 0xD obou sad */
    /* B1517 — DEVELOP BUFFER A (sel 0xD, pool A 0x4EE00000) PRETEKAL do sel 0xE @0x4F2A2000 (TA10/JPEG):
     * nativne 1274 r. konci presne na 0x4F2A2000; s 2266 r. zapisujeme do JPEG pameti a JPEG do nas
     * ⇒ ruzovy pas LCD r. 256–303 (dev r. ~1274–1480) jen v bufferech z A (B1516: 2 ze 4 display bufferu)
     * + pady hJpegMemSuite/IsSuiteSignature, ERR70 pri REC. ⇒ A do volne oblasti poolu A (kanarek GAP). */
    if (sel == 0xDu && regs[0] && regs[1]) {
        uint32_t pool = *(volatile uint32_t *)(regs[2] + (regs[12] << 2) + 0xCu);
        if ((pool == 0x4AE00000u || (DEVB_MV && pool == 0x50000000u)) && pset_armed) {
            *(volatile uint32_t *)regs[0] = (pool == 0x4AE00000u) ? DEVA_BASE : DEVB_BASE;
            *(volatile uint32_t *)regs[1] = DEVA_SIZE;
            regs[0] = (uint32_t)&pya_dummy[0];
            regs[1] = (uint32_t)&pya_dummy[1];
            (*cnt)++; deva_n++;
        }
        return;
    }
    if (sel < 7u || sel > 0xBu) return;
    uint32_t pool = *(volatile uint32_t *)(regs[2] + (regs[12] << 2) + 0xCu);
    pya_pool_last = pool;
    const uint32_t *t = (pool == 0x4AE00000u) ? (pya_srm_ok ? pya_A_dyn : pya_A)
                      : (pool == 0x50000000u) ? (pya_srm_ok ? pya_B_dyn : pya_B) : 0;
    if (!t || !regs[0] || !regs[1]) { pya_skip++; return; }
    *(volatile uint32_t *)regs[0] = t[sel - 7u];
    *(volatile uint32_t *)regs[1] = pya_sz[sel - 7u];
    regs[0] = (uint32_t)&pya_dummy[0];
    regs[1] = (uint32_t)&pya_dummy[1];
    (*cnt)++;
}
static void pya_gr_hook_b(uint32_t *regs, uint32_t *stack, uint32_t pc) { (void)stack; (void)pc; pya_apply(regs, &pya_gr_n); }
static void pya_aw_hook_b(uint32_t *regs, uint32_t *stack, uint32_t pc)
{
    (void)stack; (void)pc;
    uint32_t sel = regs[3];
    if (sel > 0x20u) return;                       /* ROM stejne skoci na default (r7 = sel-7 >= 17) */
    uint32_t r[14];
    r[0] = regs[0]; r[1] = regs[1]; r[3] = sel;
    r[2] = *(volatile uint32_t *)regs[2];          /* = ldr r2,[r2] */
    r[12] = (uint32_t)(int32_t)*(volatile int8_t *)(r[2] + (sel << 1) + 0x49u);   /* = ldrsb r12,[r4,#0x49] */
    r[13] = regs[13];   /* FX63: LR volajiciho */
    pya_apply(r, &pya_aw_n);
    regs[0] = r[0]; regs[1] = r[1];
}

static volatile uint32_t engio_calls = 0;   /* B1486 — mereni zateze */
static void engio_fast(uint32_t *regs)
{
    engio_calls++;
    uint32_t r = regs[0];
    if (!pset_armed && !(E24_ON && E24_REDIR_ADDR)) return;          /* nativ: nic */
    switch (r) {
    case 0xC0F07150u:
        h4_eseen++; h4_last = regs[1];
        if (pset_armed && init_gate() && regs[1] == H4_NAT) { regs[1] = H4_NEW; h4_esub++; }
        return;
    case 0xC0F0713Cu:                                           /* B1515 */
        h3_seen++; h3_last = regs[1];
        if (pset_armed && init_gate() && H3_KEY(regs[1])) { regs[1] = H3_NEW; h3_sub++; }
        return;
    case 0xC0F08184u: {
        prod_seen++; p84_seen++;
        if (!PROD_ON) return;
        int ig = init_gate();
        int w13 = pset_armed && l13_ms && ((uint32_t)get_ms_clock() - l13_ms < 1000u) && regs[1] == 0x525u;
        if (((ig && lv_dispsize == 1) || (pset_armed && ig) || w13) && (e24_s_sub || pset_armed)) {
            uint32_t v = pset_armed ? stair_cur : prod_v();
            if (v && regs[1] != v) { regs[1] = v; p84_val = v; p84_sub++; if (w13 && !ig) p84_late++; }
        }
        return; }
    case 0xC0F26808u:
        e24_a_seen++;
        if (E24_ON && E24_REDIR_ADDR && decl_gate() && HIVT_KEY(regs[1])) { regs[1] = HIVT_NEW(regs[1]); e24_a_sub++; }
        return;
    case 0xC0F26810u:
        e24_s_seen++;
        if (E24_ON && decl_gate() && e24_a_sub) {
            uint32_t v = hiv_v();
            if (v && (regs[1] >> 16) != v) { regs[1] = (v << 16) | (regs[1] & 0xFFFFu); e24_s_sub++; }
        }
        return;
    default: {
        if (!pset_armed) return;
        {   uint32_t bk = r & 0xFFFFF000u;                       /* B1515: predfiltr bloku */
            if (bk != 0xC0F08000u && bk != 0xC0F2E000u && bk != 0xC0F37000u && bk != 0xC0F38000u && bk != 0xC0F42000u) return; }
        if (init_gate() && x4_map(r, &regs[1])) return;   /* B1507 */
        int k = pset_idx(r);
        if (k >= 0) { pset_seen[k]++; if (init_gate() && PSET_KEY(regs[1])) { regs[1] = PSET_MAP(regs[1]); pset_subn[k]++; ps_eng++; } return; }
        int q = dset_idx(r);
        if (q >= 0) { dset_seen[q]++; if (init_gate() && DSET_KEY(regs[1])) { regs[1] = DSET_MAP(regs[1]); dset_subn[q]++; } dset_last[q] = regs[1]; }
        return; }
    }
}
static void e2_hook(uint32_t *regs, uint32_t *stack, uint32_t pc);
static void e7_block(int w);   /* PLAY7 */
/* ═══ PLAY6 — CISTE PREVINUTI ch 0x13/0x14 (agent 9): Canon je programuje JEN v SSLT init ff344bd0 pres RAM helper SetCLC 0x13734
 * (SetEDmac(ch,0,info,0x60001000), velikost CLC z 0x2D324+0x10/+0x14) + ConnectWrite 0x1f/0x20; za behu jen StartEDmac ⇒ po preruseni
 * uprostred je nikdo nevrati. Na zastaveni SSLT (ff344fe0 → ff507b80: _EngDrvOut C0F42000=0x80000000): abort, pockat, SetCLC + Connect. */
static volatile uint32_t e6_first = 0, e6_rw = 0, e6_rw_fail = 0, e6_bounce_req = 0;
static void e6_rewind(void)
{
    AbortEDmac(0x13u); AbortEDmac(0x14u);
    uint32_t t0 = (uint32_t)get_us_clock();
    while (((MEM(0xC0F26300u) | MEM(0xC0F26400u)) & 1u) && ((uint32_t)get_us_clock() - t0) < 500u) { }
    if ((MEM(0xC0F26300u) | MEM(0xC0F26400u)) & 1u) { e6_rw_fail++; return; }
    ((void (*)(int, uint32_t))0x00013734u)(0x13, MEM(0x0002D334u)); ConnectWriteEDmac(0x13u, 0x1Fu);
    ((void (*)(int, uint32_t))0x00013734u)(0x14, MEM(0x0002D338u)); ConnectWriteEDmac(0x14u, 0x20u);
    e6_rw++;
}
static void fx39_rearm(void)   /* FX39: z STOP listu (sw_stop_wait) pri H4 */
{
    uint32_t f0 = e6_rw_fail;
    e6_rewind();
    if (e6_rw_fail != f0) fx39_fail++; else fx39_rw++;
    fx39_t = (uint32_t)get_ms_clock();
}
static void e6_sslt_stop(void)   /* engio: C0F42000=0x80000000 (SSLT stop, kazdy snimek) */
{
    if (e2_arm == 1u && !e6_first) { e7_block(1); e6_rewind(); e6_first = 1; return; }                  /* start testu: cisty zacatek */
    if (e6_first && (e3_left || e2_state) && ((MEM(0xC0F26300u) | MEM(0xC0F26400u)) & 1u)) { if (x5_o4(x5_wm)) o4_rwnote(); e6_rewind(); }   /* behem testu: nedobehly ⇒ previnout */   /* FX190 */
}
static volatile uint32_t e9_cw = 0, e9_last = 0;   /* PLAY9 */
static void e2_hookA(void);
static void e6_sslt_stop(void);
static volatile uint32_t e2_state;
static void engio_hook_b(uint32_t *regs, uint32_t *stack, uint32_t pc)
{
    if (a1w_act) a1w_eng++;   /* FX154: engio zapisy v OKNE (jen citac) */
    if (x5a1_cnt) {   /* X5A (FX152): pasivni citac per-snimkovych udalosti SSLT v x5 (jen za okna testeru, nic nemeni) */
        if (regs[0] == 0xC0F380F0u && regs[1] == 0u) x5s_ev(0u);
        else if (regs[0] == 0xC0F42000u) { if (regs[1] == 1u) x5s_ev(1u); else if (regs[1] == 0x80000000u) x5s_ev(2u); }
    }
    if (regs[0] == 0xC0F380F0u && regs[1] == 0u) CZ9_EV(la);   /* CZ9 */
    else if (regs[0] == 0xC0F42000u) { if (regs[1] == 1u) CZ9_EV(st); else if (regs[1] == 0x80000000u) CZ9_EV(ss); }
    if (a1o_on) {   /* FX153: osa (jen cteni) — 1 SSLT stop, 2 latch, 3 SSLT start */
        if (regs[0] == 0xC0F380F0u && regs[1] == 0u) a1o_ev(2u, 0u);
        else if (regs[0] == 0xC0F42000u) { if (regs[1] == 1u) a1o_ev(3u, 0u); else if (regs[1] == 0x80000000u) a1o_ev(1u, 0u); }
    }
    if (!PL_HW_ON) return;   /* LVFIX3 prepinac; PL87: prehravac v nativu jen radky prehravace nize */
    /* PLAY2d: E2 spoustec = SSLT_DRV_Start ff344f84 → ff507ad4: prvni _EngDrvOut C0F42000=1 (start SSLT, kazdy snimek, pred tail startem
     * EDMAC 0x13/0x14). ROM hook 0xFF344FD0 (PLAY2c) mel kick 0 pri ret 0 ⇒ ROM patch tam za behu nepusobi; engio hook prokazane bezi. */
    if ((e2_arm || e3_left || e3_route) && ((regs[0] & 0xFFFFF000u) == 0xC0F38000u || (regs[0] & 0xFFFFF000u) == 0xC0F08000u || (regs[0] & 0xFFFFF000u) == 0xC0F05000u || E14_REG(regs[0]))) {
        if (A1F() && e3_done >= 4u) a1f_e12skip++;   /* FX154 F4: a1_fast od 4. snimku bez e12 (e2_hookA pri latchi prepise celou mapovanou sadu TB) */
        else { uint32_t v = regs[1], nv = e12_map(regs[0], v); if (nv != v) regs[1] = nv; e12_note(regs[0], v, nv, 1); } }   /* PLAY12 */
    if ((regs[0] == 0xC0F08214u || regs[0] == 0xC0F08DB0u) && (e2_arm || e3_left || e2_state)) { e9_cw++; e9_last = regs[0] << 12 | (regs[1] & 0xFFFu); }   /* PLAY9: prepisuje Canon? */
    if (regs[0] == 0xC0F42000u && regs[1] == 0x80000000u && (e2_arm || e3_left || e2_state)) e6_sslt_stop();   /* PLAY6 */
    if (regs[0] == 0xC0F380F0u && regs[1] == 0u && e2_arm == 1u) e2_hookA();              /* PLAY3e: pred latchem */
    if (regs[0] == 0xC0F42000u && regs[1] == 1u && e2_arm == 1u && !e6_first) e7_block(0);   /* PLAY7: nativ start */
    if (regs[0] == 0xC0F42000u && regs[1] == 1u) { uint32_t fr[16]; fr[4] = 0x0002D324u; e2_hook(fr, stack, pc); }
    if (!lvfix_on) return;   /* PL87: v nativu (hw_nat) zadne substituce FIRE */
    /* MOD68: za REC engio NIC nesubstituuje (MOD63/64: h3/h4/p84/x4/pset/dset pres engio = 0), ale mezi listem 40452fa8 a START
     * je ~80 _EngDrvOut do C0F37/08/38/42 ⇒ predfiltr + 3× init_gate + pset/dset hledani ≈ +130 us okna STOP→START (agent 28.09.).
     * RECORDING mlv_lite nastavi PO startovni a smaze PRED koncovou reinit LV ⇒ tam hook pracuje normalne. */
    if (RECORDING) return;
    engio_fast(regs); return;
}

static volatile int      b4_ret  = -1;
static volatile uint32_t b4_hits = 0;

static volatile uint32_t b4_subs = 0, g164_subs = 0;

/* ===== B1277 — CELA V-TROJICE V PAYLOADU, U ZDROJE (2026-08-31) ============
 * ROM krok dnesniho rana dohledal `1274` az na konec: je to konstanta v
 * per-mode 0x1F0 SABLONE develop cesty v ROM:
 *     0xFF93F8B0 + slot*0x1F0,  slot 1 = 0xFF93FAA0  =  nas X1/1x3 (H 1904, V 1274)
 *     slot 5/6 = x5 (1152 x 768)
 * Retez: sablona -> SSDEV_SetSsDevelopPathParameter 0xFF342DF4 (memcpy 0x1F0 do
 * job structu + vynuluje priznak [0x85]) -> SSDEV_StartSsDevelopPath 0xFF34310C,
 * a tam:
 *     if (param_1[0x85] == 0)  FUN_ff510fb8(param_1+2)   <- POSILA CELY 0x1F0
 *     else                     FUN_ff511004(lokalni)     <- jen dilci update
 *     na konci vzdy: param_1[0x85] = 1
 * -> FUN_ff510fb8 (TENHLE hook) -> EEKO prikaz 2 = FUN_01e15178, jehoz PRVNI
 * instrukce je memcpy 0x1F0 do g_configu.  ⇒ [[project_1274_je_ROM_sablona_2026_08_31]]
 *
 * 🔑 PROC B1274/B1276 NEVYSLY: buffer (`r0+0x8` u SSDEV) byl SPRAVNY — je to
 * `param_1+2`, tedy tenhle payload. Spatne bylo NACASOVANI: plnou konfiguraci
 * posle jen UPLNE PRVNI volani. Nase zapisy dosedaly na volanich, ktera uz ten
 * buffer neposilaji ⇒ `drzi=449` a zaroven `trefeno=0`. Sedi to bod po bodu.
 *
 * ✅ SADA JE PROKAZATELNE UPLNA: ve slotu 1 je `1274` jako plne slovo na PRESNE
 * trech offsetech a nikde jinde (ani v pulslovech):
 *     V: +0x144, +0x164, +0x188        (+0x1e8 je v X1 NULOVE — nesahat!)
 *     H: +0x13c, +0x150, +0x15c, +0x170  (+ horni pulka +0x040)  — nechavame nativni
 * Dosud se psalo bud jen `+0x164` (G164_VAL) nebo do jineho bufferu ⇒ vzdy
 * neuplna sada. [[feedback_deadend_incomplete_set_lens]]
 *
 * KLIC: podpis sablony slot 1 (`p[0]==1 && p[0x13c]==1904 && p[0x144]==1274`) —
 * odlisi X1 payload od x5 spolehlive, bez `lv_dispsize`, ktery v tomhle okamziku
 * PROKAZATELNE LZE (recon: `B4[0] ds=1` a nesl x5 payload).
 * Plus zivy `6804 == 0x0962011B`, aby se nesahalo na normalni (ne-1x3) LV.
 * Kdyz podpis sedne a `6804` ne, zapis se NEUDELA a zaznamena se to jako `mimo=`
 * i s videnou hodnotou ⇒ i nulovy vysledek je rozhodnuti o poradi, ne slepy beh. */

static volatile uint32_t vsp_hits = 0;
static volatile int      vsp_n = 0;

static volatile uint32_t pv_hits = 0, pv_subs = 0, pv_miss = 0;
static volatile uint32_t pv_t = 0, pv_6804 = 0, pv_ds = 0;
static volatile uint32_t pv_armed = 0, pv_a08 = 0, pv_hdadr = 0, pv_a10 = 0;
static volatile uint32_t pv_b134n = 0, pv_b134w = 0, pv_bufsubs = 0;

static volatile uint32_t pv_g1n = 0, pv_g1s = 0;

static volatile uint32_t pvr_n0 = 0, pvr_d0 = 0, pvr_n1 = 0, pvr_d1 = 0, pvr_s = 0;

static volatile uint32_t ert_try = 0, ert_ok = 0, ert_pre = 0;

static volatile uint32_t pvin_s = 0, pvin_h0 = 0, pvin_v0 = 0;

static volatile uint32_t epx_try = 0, epx_pre = 0, epx_post = 0, epx_t = 0, epx_ok = 0;

static volatile uint32_t pvst_s = 0, pvst_n0 = 0, pvst_w = 0;   /* B1335: 0 = NIC se nesubstituuje. Sonda musi videt
                        * NATIVNI 1x3 a NATIVNI x5, jinak neni co porovnavat. */
static volatile uint32_t pvi_n0 = 0, pvi_n1 = 0, pvi_s = 0;

static volatile uint32_t pvh_n0 = 0, pvh_n1 = 0, pvh_s = 0;

static volatile uint32_t pvh2_s = 0;
static volatile uint32_t pvh2_n13c = 0, pvh2_n150 = 0, pvh2_n170 = 0;
static volatile uint32_t pvh2_w13c = 0, pvh2_w150 = 0;

/* B1327 — `0x01E81CA0/CA8` sledovaly TENTYZ stupen jako `C0F11394` (proto vzdy
 * 1152/768) a zakryly, ze `C0F1A00C` mel spravne spocitane `1785x1135`.
 * Ted se ctou primo tri registry; format `(V-1)<<16 | (H-1)`. */
static volatile uint32_t pve_r394 = 0, pve_ra0c = 0, pve_r55c = 0;
/* B1330 — `DGS`/`DGR` se v logu pretaci a prvnich ~25 s (prave to zajimave
 * okno) mizi. Tahle kompaktni osa se vejde na jeden radek a prezije to:
 * pro kazdy poll (max 24) cas + `1A00C` + `11394` + zda LV buffer rotuje. */
#define PVTL_N 24
static volatile uint16_t pvtl_t[PVTL_N];
static volatile uint32_t pvtl_a[PVTL_N], pvtl_q[PVTL_N];
static volatile uint32_t pvtl_c[PVTL_N];   /* B1352 — `C0F1155C` v case (dosud jen na konci behu) */
static volatile uint8_t  pvtl_r[PVTL_N], pvtl_m[PVTL_N];
static volatile int      pvtl_n = 0;
static volatile uint32_t pve_n = 0, pve_d = 0, pve_h = 0, pve_v = 0;
static volatile uint32_t pve_vmin = 0xFFFFFFFFu, pve_vmax = 0;
static volatile uint32_t pve_hmin = 0xFFFFFFFFu, pve_hmax = 0;  /* B1325: bez toho
                       * neslo dokazat outH=1785; V min/max chytlo 1135, H nic. */

static volatile uint32_t pvq_try = 0, pvq_land = 0, pvq_rev = 0;
static volatile uint32_t pvq_src = 0, pvq_pre = 0, pvq_post = 0, pvq_t = 0;

static volatile uint32_t pvp_subs = 0, pvp_pre = 0, pvp_post = 0;
static volatile uint32_t pv_pre[3]  = {0, 0, 0};
static volatile uint32_t pv_post[3] = {0, 0, 0};

static volatile uint32_t sf_n = 0, sf_rev = 0, sf_t = 0, sf_nat = 0, sf_1155c_pre = 0;

static volatile uint32_t te2_g = 0, te2_act = 0, te2_hit_act = 0;
static volatile uint32_t te2_n = 0, te2_rev = 0;
static volatile uint32_t sz_on = 0, sz_rev = 0;
static volatile uint32_t plb_n = 0, plb_rev = 0, plb_arm = 0, plb_a08 = 0;

static struct memSuite *hd_suite = 0;
static volatile uint32_t hd_rev_a = 0, hd_rev_s = 0;
static uint32_t hd_via = 0;
static void *hd_ptr = 0;

/* ══ R048: SetEDmac hook — adresu nelze drzet z pollu ═══════════════════════
 * R047 vypsal cely kanal: `C0F04A00` ma JEDINOU adresu na `+0x08` a Canon ji
 * PREPISUJE KAZDY SNIMEK (stridani `edff120` / `13fff120`). Reassert z pollu
 * by tedy nikdy nestihl — u EDMAC#24 to proto taky bezelo v hooku
 * ([[project_MILNIK3_edmac24_redirect_works_2026_08_25]], `subs=3054`).
 *
 * Chokepoint je pojmenovana Canonova funkce. Syrovy disasm `SetEDmac`
 * (ROM predloha 0xFFA02DB8, bezi z RAM 0xFFA02DB8 - RAM_OFFSET 0xFF9F07C0):
 *     push {...} ; mov r4,r0 ; mov r5,r1 ; mov r6,r2 ; mov r7,r3
 *     ldr r1,[pc,-0x228]      ; r1 = tabulka bazi (RAM 0x00022A54)
 *     mov r0,r4,asr #4        ; r0 = ch>>4
 *     ldr r0,[r1,r0,lsl #2]   ; r0 = tbl[ch>>4]
 *     and r1,r4,#0xF          ; r1 = ch&0xF
 *     add r0,r0,r1,lsl #8     ; baze = tbl[ch>>4] + (ch&0xF)<<8
 * ⇒ **r0 = kanal, r1 = adresa.**
 *
 * Cislo kanalu je ODVOZENE, ne hadane — formule sedi na tri nezavisle znama:
 *     ch  9 -> 0xC0F04900   (EDMAC#9,  reference_edmac_reg_map_rom)
 *     ch 24 -> 0xC0F26800   (EDMAC#24, MILNIK3)
 *     ch 10 -> 0xC0F04A00   (nas HD develop-OUT, zmereno dnes)
 * ⇒ **HD develop-OUT = EDMAC kanal 10.**
 *
 * ORIG instrukce se NEHADA — cte se za behu z RAM (RAM kopie se pri bootu
 * relokuje a muze byt uz patchnuta; lekce z DM hooku, R021/R026). */
#define SED_ADDR 0x000125F8u        /* 0xFFA02DB8 - RAM_OFFSET 0xFF9F07C0 */
#define SED_CH   10u
#define SED_RING 12
static int sed_ret = -1;
static uint32_t sed_orig = 0;
static volatile uint32_t sed_hits = 0, sed_ch10 = 0, sed_subs = 0, sed_seen = 0;
static volatile uint32_t sed_szsub = 0, sed_sseen = 0;
static uint32_t sed_c[SED_RING], sed_a[SED_RING], sed_ms[SED_RING];

static void sed_hook_b(uint32_t *regs, uint32_t *stack, uint32_t pc)
{
    if (regs[0] == 0x0Au) wd_dev++;   /* BETA6 watchdog: develop-OUT ch 0x0A armovan = 1 vyvolany snimek nahledu */
    if (regs[0] == 0x04u) {
        sw_dst4 = regs[1];   /* MOD39: cil ML RAW slurpu */
        {   uint32_t ip = regs[2];   /* BPP1: struct edmac_info (xb = rozteč RAW pri aktualni hloubce) */
            if (ip >= 0x1000u && ip < 0x60000000u && !(ip & 3u)) { uint32_t xb = ((volatile uint32_t *)ip)[6]; if (xb >= 1000u && xb <= 8000u) { sw_pitch4 = xb; sw_p4n++; } } }
        s4_note((uint32_t)PATCH_HOOK_CALLER(), regs[1], fr_on ? 1 : 0);   /* MOD55 */
        uint32_t t = (uint32_t)get_us_clock(); sw_dst4_t = t;
        int k = tbx_act; if (k >= 0 && tbx && !tbx[k].tsed) { tbx[k].tsed = t - tbx[k].t0; tbx[k].dsed = regs[1]; }   /* MOD52 */
    }
    if (!lvfix_on) return;   /* LVFIX3 prepinac */
    sed_hits++;
    uint32_t ch = regs[0];
    /* ═══ B1237 — HISTOGRAM KANALU: crosscheck mapovani 5D3 <-> EOSM ═══════
     * Otazka usera: „mame edmac24 i edmac9 i na 5D3? je to crosschecknute?"
     * Tvrde overeny je zatim JEN kanal `0x18` (shoda v argumentu `r4[0xd]`,
     * priznaku `0x40000000`, poli `struct+0x20` a v doloženém efektu na
     * `C0F26810`). NEOVERENE je, jestli 5D3 pouziva i kanaly **9** a **8**,
     * ktere na EOSM nesou tutez praci — a tim padem jestli `0x18` plni na 5D3
     * OBE role, nebo jen jednu.
     * ⇒ Tenhle histogram to rozhodne: zaznamena KAZDY kanal, ktery `SetEDmac`
     *   za behu dostane, kolikrat, s jakym priznakem a s jakym prvnim `r2`.
     *   Kdyz se 9 ani 8 neobjevi, 5D3 je opravdu nema a `0x18` nese obe role.
     * Ciste mereni, zadny zapis. */
    if (ch < 32u) {
        /* 🐛 B1381 — bylo `if (!sedh_n[ch])` = jen PRVNI volani, a to melo u ch 0x13
         * `r2 = 0` ⇒ deskriptor spotrebitele jsme nikdy nevideli.
         * Ted se drzi POSLEDNI NENULOVY ⇒ [[feedback_zachyt_per_rezim_ne_prvnich_N]] */
        if (regs[2] && !(regs[2] & 3u)) { sedh_r2[ch] = regs[2]; sedh_fl[ch] = regs[3]; }
        sedh_n[ch]++;
    }
    /* ══ B1374 — NAKRMIT EDMAC#9 (vertikalni pocet radku) ══════════════════
     * Portovano z ery B946/B960 (`/ml_5d/magiclantern_asintes_old2`, r. 11287),
     * kde byl presne ten stav, ktery hledame: **horejsek OK, spodek rozsypany
     * buffer** — a nahled u toho ZIL (`LVBUF LIVE chg=373`, 23,3 fp/s).
     * ⚠️ V dnesnim strome je `ed9_*` jen **pasivni pruzkum** (`capture_edmac`,
     * cteni predlohy); **zapisova vetev tu vubec neni** — proto na ni cely
     * dnesek nenarazil.
     *
     * Mechanismus (overeny tehdy): `SetEDmac(chan, ?, gp, flags)`, `gp = regs[2]`,
     * **`gp + 0x20` = vertikalni pocet radku**. Nativ `0x437` (1080),
     * plne FOV `0x923` (2340) — tytez dve hodnoty pouziva i sousedni CH19 blok
     * te ery. Edituje se **pred** zapisem MMIO a je to idempotentni
     * (Canon pri kazdem `SetEDmac` vraci nativ).
     * `C0F08184` (MMIO pulka) uz v sade je — **tohle je ta druha pulka**;
     * „MMIO sam nestaci" ([[MASTER_STRATEGY_2026_06_09]]). */
    /* B1229: kanal 24 (0x18) — ROM ho v `LVx1_StartPreproPath` programuje
     * VICKRAT (Hiv H1st/H2nd), takze adresu menime uvnitr Canonova `SetEDmac`,
     * at stop/start kolem toho udela on sam (tataz uvaha jako R052 u ch10). */
    /* ═══ B1232 — SPRAVNE KANALY: 0x18 / 0x12 / 0x0B, NE devitka ══════════
     * Porovnani obou ROM (2026-08-30):
     *   EOSM `LVx5_StartMem1Edmac`:  SetEDmac(**9**,…,struct=0x5974C,0x40000000)
     *                               SetEDmac(**8**,…,struct=0x596F4)
     *     ⇒ Bilaluv `EDMAC_9_Vertical_1 = 0x5976C = struct9 + **0x20**`
     *              `EDMAC_9_Vertical_2 = 0x5979C = struct9 + 0x50`
     *   5D3 `LVx1_StartMem1Edmac`:   SetEDmac(**0x18**,…), SetEDmac(**0x12**,…),
     *                               SetEDmac(**0x0B**,…)  — **zadna 9 ani 8**
     * ⇒ „EDMAC#9" je cislo specificke pro EOSM. Ekvivalent na 5D3 jsou tyhle tri
     *   kanaly. Rozlozeni struktury je ale STEJNE: nas zachyt ch 0x18 mel svisly
     *   rozmer na `+0x20` (slovo[8] = 0x525) — presne jako Bilaluv `_1`.
     * ⇒ [[project_B1232_edmac9_je_EOSM_specificke_2026_08_30]] */
    /* B1234: zuzeno zpet na **jen `0x18`**. V B1233 substituce zasahla i `ch0B`
     * (`ch0B=1`), jehoz struktura `@0x32594` ma na `+0x20` hodnotu `0xDF` (223),
     * ne 1317 — tedy jsme mu prepsali neco jineho, nez jsme chteli. Kanaly
     * `0x12`/`0x0B` se vrati, az bude jejich pole overene, ne driv. */
    /* ═══ B1240 — HD develop-OUT (ch 0x0A): TATAZ TECHNIKA, spravny kanal ═══
     * B1239: `C0F11394 = 2340` dosedl a LV zila — ale **obraz se nezmenil**,
     * spodek porad rozsypany buffer. Radky tedy nepribyly.
     *
     * Duvod je videt v logu: **`hdsz = C0F04A10 = 0x04FA0EE0` cely beh**
     * = **1274 radku** x 3808 B. Develop tedy porad zapisuje jen 1274 radku
     * do bufferu — a presne tolik sceny je videt (1274/2340 = hornich ~54 %).
     * Deklarace uz mluvi o 2340 vsude, ale **produkce je porad 1274**.
     *
     * `C0F04A10` jsme zkouseli zvednout OSMI cestami (R047–R057) a zadna
     * nevysla; B1223 ukazal, ze jeho RAM deskriptor je jen zrcadlo.
     * ⇒ Ale ted uz mame techniku, ktera na EDMAC funguje a je overena:
     *   **struktura predana do `SetEDmac`, pole `+0x20`, klicovane hodnotou**
     *   (Bilaluv `EDMAC_9_Vertical` = `struct+0x20`; u nas dosedlo na ch `0x18`,
     *   `C0F26810` 0x0525_0010 -> 0x0961_0010).
     * ⇒ [[project_B1232_edmac9_je_EOSM_specificke_2026_08_30]]
     *
     * HD develop-OUT je kanal **`0x0A`** ([[reference_setedmac_kanal_10_2026_08_29]],
     * histogram B1238: `cha` = 11 volani). Cil je **2340** = tolik, kolik uz
     * hlasi `11394`/`1155C`, tedy koherentne s develop stranou (ne 2401). */
    /* ═══ B1242 — ch0A: DODAT STRUKTURU, KTEROU CANON NEPOSILA ════════════
     * Z ROM (`FUN_ffa02c84`, worker `SetEDmac`) je mapovani jiste:
     *     base+0x0C = p3[9]  | p3[10]<<16      base+0x10 = p3[6] | **p3[8]**<<16
     *     base+0x14 = p3[5]  | p3[7] <<16      base+0x18 = p3[1]
     *     base+0x1C = p3[3]                    base+0x20 = p3[0]
     *     base+0x24 = p3[2]                    base+0x28 = p3[4]
     * ⇒ **pocet radku = `p3[8]` = struktura +0x20** — presne to, co jsme nasli
     *   empiricky u ch `0x18` (`+0x18=0x10`, `+0x20=0x525` -> `C0F26810 =
     *   0x0525_0010`, sedi na bit). Crosscheck ROM x mereni **souhlasi**.
     *
     * A hlavne, prvni radek workeru: **`if (param_3 != NULL)`**. Kdyz je
     * struktura NULL, cely blok velikosti se **PRESKOCI** — nastavi se jen
     * adresa a priznaky. Histogram B1238 ukazal pro `cha` prave `r2=0`.
     * ⇒ **Proto osm pokusu (R047–R057) i B1240 selhalo: velikost ch0A se pres
     *   `SetEDmac` vubec neposila.** Nebylo co substituovat.
     *
     * Reseni: strukturu **dodame my**. Slozime ji ze ZIVEHO deskriptoru
     * (rozlozime `base+0x0C..0x28` zpet na `p3[]` podle mapovani vyse),
     * zmenime jedine `p3[8]` na 2340 a predame Canonovi. Descriptor pak zapise
     * jeho vlastni worker — tedy uvnitr jeho stop/start, ne do bezicího kanalu
     * (to bylo poucení z R052). */
    if (E24_ON && ch == 0x0Au) {
        uint32_t st = regs[2];
        /* B1243: `r2 = [0, 0x24BD38, 0, 0]` ⇒ Canon strukturu NEKDY posila
         * a nekdy ne. Nase jednorazova nahrada na NULL volani se proto dala
         * prepsat pozdejsim volanim s jeho vlastni strukturou (porad 1274).
         * ⇒ Resime OBE cesty a **bez jednorazovosti**:
         *   a) `r2 != 0` — patchneme primo v jeho strukture pole `+0x20`
         *      (= `p3[8]`, index potvrzeny z ROM ve `FUN_ffa02c84`),
         *   b) `r2 == 0` — dodame vlastni, jako dosud.
         * Klicovano hodnotou (jen kdyz tam sedi soucasny pocet radku). */
        if (st != 0u && decl_gate() && st >= 0x1000u && st < 0x50000000u && !(st & 3u)) {
            uint32_t natyn = (uint32_t)shamem_read(0xC0F04A10u) >> 16;
            if (natyn && natyn != DEV_V && (uint32_t)MEM(st + 0x20u) == natyn) {
                MEM(st + 0x20u) = DEV_V;
                hd10_sub++;
            }
        }
        /* ═══ B1244 — PODSTRCENA STRUKTURA VYPNUTA ════════════════════════
         * Duvody dva, oba z mereni:
         *  1) `subs=2 hotovo=2` ⇒ obe substituce sly z NULL vetve a `hdsz`
         *     se PRESTO nezmenil ⇒ tudy registr neplnime.
         *  2) User hlasi novy **warning na obrazovce** presne v kole, kdy jsme
         *     zacali Canonovi predavat ukazatel do NASI pameti (`hd10_st`).
         *     Podstrkovat cizimu workeru vlastni buffer je riziko, ktere se
         *     nevyplati drzet zapnute, kdyz to navic nefunguje.
         * ⇒ Nejdriv PRECIST, co Canon ve sve strukture opravdu ma. */
        /* B1241: histogram v B1238 ukazal `cha: r2=0` ⇒ podezreni, ze `SetEDmac`
         * pro tenhle kanal dostava strukturu NULL (nebo ji ma jinde). Zaznamename
         * VSECHNA `r2` a jestli hradlo vubec proslo — bez toho hadame. */
        if (hd10_calls < 4u) hd10_r2[hd10_calls] = st;
        /* B1244: zachytit OBSAH Canonovy struktury (bez hradla, cteni).
         * Hleda se, kde v ni lezi soucasny pocet radku — `+0x20` to nebylo. */
        if (st >= 0x1000u && st < 0x50000000u && !(st & 3u) && hd10_ncap < 2u) {
            for (int k = 0; k < 16; k++)
                hd10_cw[hd10_ncap][k] = (uint32_t)MEM(st + 4u * (uint32_t)k);
            hd10_ca[hd10_ncap] = st; hd10_ncap++;
        }
        hd10_calls++;
        if (decl_gate()) hd10_gate++;
        uint32_t natyn = (uint32_t)shamem_read(0xC0F04A10u) >> 16;   /* 1274 */
        if (decl_gate() && natyn && natyn != DEV_V &&
            st >= 0x1000u && st < 0x50000000u && !(st & 3u)) {
            if (!hd10_cap) {
                for (int k = 0; k < 16; k++) hd10_w[k] = (uint32_t)MEM(st + 4u*(uint32_t)k);
                hd10_addr = st; hd10_cap = 1;
            }
            for (int k = 0; k < 32; k++) {
                uint32_t a = st + 4u * (uint32_t)k;
                uint32_t w = (uint32_t)MEM(a);
                if (w == natyn) { MEM(a) = DEV_V; hd10_sub++; }
                else if ((w >> 16) == natyn && (w & 0xFFFFu) < 0x2000u) {
                    MEM(a) = (DEV_V << 16) | (w & 0xFFFFu); hd10_sub++;
                }
            }
        }
    }

    if (E24_ON && ch == 0x18u) {
        e24_sed_seen++;
        /* redirect adresy patri JEN produkcnimu kanalu 24 */
        if (E24_REDIR_ADDR && ch == 0x18u && decl_gate() && HIVT_KEY(regs[1])) { regs[1] = HIVT_NEW(regs[1]); e24_sed_sub++; }

        /* ═══ B1230 — VELIKOST take uvnitr `SetEDmac`, ne pres engio ════════
         * B1229 zmeril: `C0F26810` **se pres engio ani pair-list NEPISE ANI
         * JEDNOU** (`size seen=0`), zatimco adresa sla pres `SetEDmac(0x18)`
         * (`sub=2281`, `26808 = 188F800` — redirect dosedl). Velikost tedy
         * plni Canon **z te struktury v `r2`**, ne zapisem do registru.
         * ⇒ Bilal ji na svych telech substituuje v engio listu
         *   (`data == 0xC0F2680C`, `*(uint32_t*)(regs[1]+4)`); na 5D3 ta cesta
         *   NEEXISTUJE a musi se to udelat tady.
         *
         * Rozlozeni struktury NEZNAME ⇒ **nehada se offset, klicuje se HODNOTOU**
         * (tataz technika jako te2 R044 a `hd_slot`): projede se prvnich 16 slov
         * a nahradi se to, jehoz horni pulka se rovna SOUCASNEMU poctu radku
         * (`shamem_read(C0F26810) >> 16`, nativne `0x525` = 1317). Spodni bity
         * zustavaji Canonovy. Prvni struktura se zaroven vypise, aby pristi kolo
         * vedelo, kde to pole je, i kdyby klicovani minulo. */
        if (decl_gate()) {
            uint32_t st = regs[2];
            uint32_t natyn = (uint32_t)shamem_read(0xC0F26810u) >> 16;
            uint32_t tgt   = hiv_v();   /* B1487 */
            /* ═══ B1231 — VIC UKAZATELU A SIRSI KLICOVANI ═════════════════
             * B1230: klicovani `hi16 == 1317` nenaslo nic (`size sub=0`).
             * Vypsana struktura `@0x325C0` byla `0 0 0 0 0 410 410 0 0 3 0 0`
             * — **zadne 1317 ani 16**, tedy to nebyla ta prava. Zachytavali
             * jsme totiz JEN PRVNI volani, a `LVx1_StartPreproPath` vola
             * `SetEDmac(0x18,…)` **vickrat** (Hiv H1st / H2nd, ruzne
             * `param_1[0xc]` / `[0xd]`) — kazde s jinym `r2`.
             * ⇒ Zachytavaji se **az 4 RUZNE ukazatele** po 16 slovech.
             *
             * A klicuje se **tremi tvary** naraz, at neuhadneme spatny:
             *   a) cele slovo == soucasne `C0F26810` (0x05250010)
             *   b) horni pulka == pocet radku (1317)
             *   c) holé slovo == 1317 (nezabalene pole `yb`)
             * Nahrazuje se vzdy jen svisly rozmer, spodni bity zustavaji. */
            if (st >= 0x1000u && st < 0x50000000u && !(st & 3u)) {
                int known = 0;
                for (uint32_t q = 0; q < e24_np; q++) if (e24_pp[q] == st) known = 1;
                if (!known && e24_np < 4u) {
                    e24_pp[e24_np] = st; e24_pc[e24_np] = ch;
                    for (int k = 0; k < 16; k++)
                        e24_pw[e24_np][k] = (uint32_t)MEM(st + 4u * (uint32_t)k);
                    e24_np++;
                    if (!e24_st_cap) { e24_st_addr = st; e24_st_cap = 1;
                        for (int k = 0; k < 12; k++) e24_st[k] = (uint32_t)MEM(st + 4u*(uint32_t)k); }
                }
                uint32_t nat26810 = (uint32_t)shamem_read(0xC0F26810u);
                if (tgt && natyn && natyn != tgt) {
                    for (int k = 0; k < 32; k++) {
                        uint32_t a = st + 4u * (uint32_t)k;
                        uint32_t w = (uint32_t)MEM(a);
                        if (w == nat26810) {                       /* a) cele slovo */
                            MEM(a) = (tgt << 16) | (w & 0xFFFFu); e24_s_sub++;
                        } else if ((w >> 16) == natyn && (w & 0xFFFFu) < 0x1000u) {
                            MEM(a) = (tgt << 16) | (w & 0xFFFFu); e24_s_sub++;   /* b) */
                        } else if (w == natyn) {                   /* c) holé pole */
                            MEM(a) = tgt; e24_s_sub++;
                            if (ch == 0x18u) e24_c18++; else if (ch == 0x12u) e24_c12++; else e24_c0b++;
                        }
                    }
                }
            }
        }
    }
    /* ══ B1408 — 2:1 DECIMACE CH19 v config-case (SetEDmac), ne engio (latch@Start) ══
     * B1407: engio re-assert C0F26910/26918 dosedl na registr, ale DISPLAY INERTNI
     * (EDMAC latchuje deskriptor pri StartEDmac). ⇒ modifikovat DESKRIPTOR (regs[2])
     * TADY, uvnitr SetEDmac, PRED tim nez ho Canon vysype do MMIO + StartEDmac.
     * Value-key jako E24 (ch 0x18): najdi nativni yb (2339) a off1b (280) a nahrad
     * decimaci (yb 1169, off1b 3920). CH19 pak cte kazdy 2. radek z full 2339. */
    /* B1410 — PASIVNI zaznam deskriptoru CH19 v okamziku volani. Bez hradla
     * `decl_gate()` zamerne: predikce C rika, ze CH19 se muze konfigurovat DRIV,
     * nez `C0F06804` ukaze 1x3 signaturu — a prave to potrebujeme zmerit. */
    if (ch == 0x19u) {
        uint32_t cst = regs[2];
        uint32_t sl  = (sedc_n < (uint32_t)SEDC_FIX)
                     ? sedc_n
                     : (uint32_t)SEDC_FIX + (sedc_n - (uint32_t)SEDC_FIX) % (uint32_t)SEDC_LAST;
        sedc_n++;
        sedc_t[sl]   = (uint32_t)get_ms_clock();
        sedc_p3[sl]  = cst;
        sedc_a[sl]   = regs[1];
        sedc_fl[sl]  = regs[3];
        sedc_g[sl]   = (uint32_t)decl_gate();
        sedc_m10[sl] = (uint32_t)shamem_read(0xC0F26910u);
        sedc_m18[sl] = (uint32_t)shamem_read(0xC0F26918u);
        for (uint32_t cw = 0; cw < SEDC_W; cw++)
            sedc_w[sl][cw] = (cst >= 0x1000u && cst < 0x50000000u && !(cst & 3u))
                           ? (uint32_t)MEM(cst + 4u * cw) : 0u;
    }
    /* ⛔ B1411 — VALUE-KEY ZAHOZEN, nahrazen POZICNI substituci.
     * B1410 (`# SEDC`) zmeril, co Canon do CH19 realne posila:
     *     p3[] = 0 118 0 0 0 0 d20 0 923 0 0   (gate=1, 3 nosna volani za beh)
     *     => yb = p3[8] = 2339, xb = p3[6] = 3360, off1b = p3[1] = 280
     * a soucasne, ze `C0F26910`/`C0F26918` jsou v tom okamziku **NULOVE**.
     * ⇒ Stary value-key cetl klic `0`. Nejen ze netrefil — vetev `w == nat_ybxb`
     *   by pri klici 0 prepsala KAZDY nulovy word v 32-wordovem okne (8 nul ve
     *   strukture + 21 wordu ZA jejim koncem). Latentni destrukce cizi pameti.
     * Ted: pozice z ROM (`FUN_00a02c84`), klic = TROJICE hodnot primo v poli,
     * zadne skenovani. Idempotentni — po zapisu uz klic nesedi.
     * Aritmetika overena pred behem:
     *     krok  3360+280 = 3640  ->  3360+3920 = 7280   (kazdy 2. radek)
     *     radku 2340             ->  1170                (yb+1)
     *     span  8 517 320        ->  8 513 680 = 0,9996x  ⇒ NEPRETECE zdroj
     * ⇒ [[KARTA_B1411]], [[reference_SetEDmac_p3_mapovani_a_vada_SEDD_2026_09_10]] */
    if (ch == 0x19u) decim_try(regs[2]);   /* B1418: vzdy prelozeno, hradli `decim_run` */
    if (ch != SED_CH) return;
    sed_ch10++;
    if (sed_seen < SED_RING) {
        sed_c[sed_seen]  = ch;
        sed_a[sed_seen]  = regs[1];
        sed_ms[sed_seen] = (uint32_t)get_ms_clock();
        sed_seen++;
    }
    /* R052: prepisujeme kanal JEN tady, uvnitr Canonova SetEDmac, aby stop/start
     * kolem toho udelal Canon sam. R047-R051 psaly `C0F04A08`/`C0F04A10` z pollu,
     * tedy ZA BEHU kanalu — a presne pres ten zapis sel `C0F04A00` ze 4 na 1
     * (obraz tekl -> stoji). Tady se do bezicího kanálu nesahá.
     * Armuje se uz od zivého 1x3 (ne az od `sz_on`) — v R048/R051 probehla vsechna
     * volani `SetEDmac(ch10)` DRIV, nez se sada nasadila, proto bylo `subs=0`.
     *
     * VELIKOST: `r2` je struktura, ze ktere Canon plni `+0x10`. Jeji rozlozeni
     * NEZNAME, takze se NEHADA — projede se prvnich 12 slov a nahradi se to,
     * ktere se rovna SOUCASNE hodnote `0x04FA0EE0` (1274 x 3808). Klicovani
     * HODNOTOU, ne offsetem. Prvni struktury se zaroven vypisou, at pristi kolo
     * uz vi, kde to pole je. */
    /* R054: substituce se presunula do `engio_hook` (R053: kanal se programuje
     * VYHRADNE jednoregistrovymi zapisy). Tady uz jen merime, aby byla jedna
     * cesta na jeden mechanismus a nemichaly se dva zdroje zmeny. */
}

static volatile uint32_t sc_done = 0, sc_n = 0, sc_c1 = 0, sc_c2 = 0, sc_c3 = 0, sc_c4 = 0;

static volatile int      ctx_done = 0;
static volatile uint32_t hd_sub = 0, hd_rev = 0, e8_sub = 0, e8_rev = 0, e8_rows = 0;

static volatile uint32_t sel_p1 = 0, sel_p2 = 0;
static volatile int sel_b = 0, sel_n = 0;

static volatile int mt_b = 0, mt_n = 0;

static volatile uint32_t nv_n = 0, nv_hits = 0, nv_ms = 0, nv_capped = 0;
static volatile int nv_done = 0;

static volatile uint32_t lot_n = 0, lot_cap = 0;

static volatile int pvw_done = 0;

/* ═══ B1252 — PL: ICU STRANA PAYLOADU PRO EEKO (pasivni hook) ═════════════
 * ⚠️ HOOKY JEN CTOU. Zadny zapis do bloku, zadna substituce. Riziko = jako
 * u `sed_hook` (SetEDmac), ktery bezi stabilne od B1233.
 *
 * PROC (B1251 + ROM 2026-08-30):
 *   `hdsz = (g_config+0x144 << 16) | 2*(g_config+0x150)` — overeno bit-presne
 *   v X1/1x3 (1274/1904) i v x5 (768/1152)
 *   ⇒ [[project_B1251_hdsz_vzorec_z_gconfig_2026_08_30]].
 *   g_config (`0x01E81A80`) je stavovy struct EEKO `EekoSsrawToYuvLvPathCore.c`.
 *   Na ICU strane mu odpovida modul **`./PathDrvWrap/EekoRawToSsrawToYuvPath.c`**
 *   (`0xFF3C3510..0xFF3C3B38`) = 12 tenkych obalek, ktere posilaji zpravy pres
 *   **postman**; vsechny vola `FUN_ff161db4` = **`sssRawToYuvPath`** a predava jim
 *   **UKAZATELE na parametrove bloky**:
 *       FUN_ff3c3510(iVar2,0)  FUN_ff3c35a0(iVar10,0)  FUN_ff3c3630(local_154,0)
 *       FUN_ff3c36c0(local_158,0)  FUN_ff3c3750(iVar2+0xd3c,0)
 *   ⇒ [[reference_icu_strana_payloadu_eeko_2026_08_30]].
 *
 * CO TENHLE BEH ROZHODNE:
 *   Ktery z peti bloku nese geometrii — tedy kde v ICU pameti lezi `1274`/`1904`
 *   driv, nez to EEKO dostane. Kdo se v x5 prepne na `768`/`1152`, je ZIVY zdroj;
 *   kdo zustane, je kopie (jako `0x1C4090`, B1251).
 * Teprve pak se v temze hooku substituuje `1274 -> 2340` — synchronne, v miste
 * Canonova predani (Bilaluv zpusob), bez reassertu z pollu. */
#define PL_N      5

/* B1252b — OPRAVA CILE. Prvni pokus hookoval `EekoRawToSsrawToYuvPath.c`
 * (`0xFF3C35xx`) = **fotografickou** SSRAW cestu ⇒ `hits = 0`, soubor se ani
 * nevyrobil. Spravny ICU protejsek EEKO `EekoSsrawToYuvLvPathCore.c` je
 * **`./PathDrvWrap/EekoSsrawToYuvLvPath.c`** (`0xFF5111B4`, funkce
 * `0xFF51174C..0xFF511B00`) — pozna se podle **`Lv`** v nazvu.
 * Jeho obalky vola **`FUN_ff34310c` = `SSDEV_StartSsDevelopPath`** (retezec
 * `[DVCN] SSDEV_StartSsDevelopPath S/E`):
 *     FUN_ff51190c(PTR_ff34397c + idx*0x7c4, 0)   idx = *(ushort*)(param_1+0x84)
 *     FUN_ff511994(PTR_ff34399c, 0)
 *     FUN_ff51190c(param_2[10], 0)   FUN_ff511994(param_2[0xd], 0)
 *     FUN_ff511a88(puVar3, 0)
 * (Tabulka `PTR_ff34397c = 0xFF940830`, krok `0x7C4`, je v ROM — prohledana
 * offline a **geometrii nenese**, takze jde o ladici parametry, ne o nas cil.) */
static volatile uint32_t pl_hits[PL_N], pl_bad[PL_N];
static volatile uint32_t pl_new = 0, pl_done = 0;

static volatile uint32_t gc_pre = 0, gc_post = 0, gc_now = 0,
                         gc_hit = 0, gc_min = 0xFFFFFFFFu, gc_max = 0;
static volatile uint32_t pl_try = 0, pl_sub = 0, pl_sub2 = 0, pl_rev = 0, pl_seen = 0,
                        pl_t0 = 0, pl_tsub = 0, pl_rb = 0, pl_wait = 0,
                        pl_sub3 = 0, pl_rb3 = 0;

static volatile uint32_t plb_bs = 0, plb_brev = 0;

/* B1423 — vlastni soubor, at se to nevejde do sdileneho `b[3000]`
 * ⇒ [[feedback_log_buffer_pretekl_a_blok_zmizel]] */

static volatile int      df_phase = 0;   /* 0 cekam, 1 mam A, 2 mam masku, 3 hotovo */
static volatile uint32_t df_tA=0, df_tB=0, df_tC=0;
static volatile uint32_t df_noise_n=0, df_hits=0, df_capped=0, df_ms=0;
static volatile uint32_t df_nsamp=0, df_snap_ms=0;   /* kolik vzorku sumu se stihlo */

static volatile uint32_t e7_n = 0, e7_rev = 0;

static volatile uint32_t fx_n = 0, fx_rev = 0;

static volatile uint32_t t4_rev = 0;

static volatile uint32_t gsel_n = 0, gsel_rev = 0;

/* R042/A: kdy vlastne bezi init? R031 nasel C0F11548 uz v t~876 ms; prvni poll
 * ctecky byva az t~990 ms. Tahle jedna hodnota rozhodne, jestli muze byt modul
 * vubec nekdy dost brzy, nebo jestli je ta cesta principialne zavrena. */
static uint32_t t_init = 0;

/* ══ R042/B: SELEKTOR KONFIGURACE — Bilaluv vlastni nalez na 5D3 ════════════
 * Bilal, unor 2023, o 5D3: „Now I found the function which SELECT/TOGGLE among
 * YUV configuration (or at least sets zoom ratio?), I could FORCE x5 preview into
 * x10 preview (vice versa) for the first time."
 * A precedens ze 700D: „By LOCKING THE REGISTERS BETWEEN x5 AND x10 you can bring
 * x10 real-time preview into x5 vice versa."
 * ⇒ On nemenil HODNOTY, on menil VYBER konfigurace. To vysvetluje, proc nam
 * 7 kol zapisu hodnot mrzlo.
 *
 * Nas kandidat na tutez funkci: `FUN_ff323660(param_1, dst, IDX, mode, flag)`
 * — podle `idx` v r2 poskládá deskriptor cesty do RAM `0x00045560` (`+0x08` = engio list).
 * `FF15ADC8` ji vola 7x s idx = 0,1,5,6,2,0xF,0x10.
 * ⇒ [[reference_kdo_aplikuje_engio_listy_5d3_2026_08_29]]
 *
 * TOHLE KOLO JE PASIVNI: jen zaznam, ktere idx a od koho v realu tecou, at pak
 * substituce miri na konkretni volani a ne naslepo. */
static volatile uint32_t sel_seen = 0;   /* sel_hits deklarovano vyse */

/* ══ R042/C: SADA ZAPSANA PRI PRESTAVBE CESTY, ne na ustalene LV ════════════
 * R033-R039 psaly celou sadu na USTALENOU LV a vzdy zamrzly. R040/R041 dokazaly,
 * ze pri bounce se cesta PRESTAVUJE (`b4_hook` strili 4x, stridave x5 a 1x3) —
 * a to je jedine casovani, ktere jsme nikdy nezkusili. B983 navic ukazal, ze
 * synchronni zapis primo v `b4_hooku` dosedne.
 * Poradi je dane [[project_user_edmac24_hypothesis_confirmed_2026_08_25]]:
 * redirect MUSI byt prvni, jinak se 2340 radku sype do bufferu na 1318.
 * Hodnoty jsou z MILNIK 4 / R035-R036, kde vsechny prokazatelne DOSEDLY (rev=0). */
/* ══ B1349 — OBE PULKY NARAZ: Bilaluv ingest + konfigurace EEKA ═══════════
 * Nejbliz jsme byli ve stavu s „rozsypanym spodkem" — B946. Tam **Bilaluv par
 * dosedl a pipeline ZUSTALA ZIVA** (`req=07/07`, `LVBUF: LIVE chg=373`,
 * 23,3 fp/s, zadny Err70, zadny crash), jen obraz mel duchy + pruh smeti =
 * **overrun**. Vlastni zaver B946: „Bilaluv par je ENABLER, ne fix.
 * Druha polovina = POMER ve scaleru."
 * ⇒ [[project_b946_pair_applied_ratio_missing_2026_08_20]]
 *
 * A dnesni B1345 byl presne ta DRUHA pulka bez prvni: pomer `1274/2340`
 * a `+0x164 = 2340`, ale ingest zustal urizly na 1274 ⇒ scaler mel brat radky,
 * ktere nikdo nedodal ⇒ zamrznuti. **Kazdou pulku jsme meli zvlast, nikdy obe.**
 *
 * `B4SET` bylo vypnute v R043 („zapis mrzne bez ohledu na casovani") — jenze
 * tehdy chybela prave druha pulka a `C0F1A00C` zustaval nativni.
 * Cisla srovnana tak, aby OBE pulky rikaly TOTEZ: **2340 dovnitr → 1274 ven**
 * (dnes overeno, ze vystup musi sednout na platno, jinak zamrzne).          */
static volatile uint32_t b4set_n = 0;
/* B1396 — pravidlo #4 doslovne: pocitame SKUTECNE volane engio_write(),
 * ne stav `#define`. B1395 mel B4SET=1 i B4RA_ON=1, ale B1373/B1378 ty
 * zapisy z KODU odstranily => `1155C` nikdo nenapsal a do pipeline sla jen
 * `11394=923076f`, tedy prave ta pulka, ktera sama zabiji (B1354).
 * ⇒ [[feedback_flag_zap_ale_zapis_vymazan_z_kodu]] */
/* B1355 — `C0F11394` VYNDANO. B1354 dolozil pravidlo: kazdy vzorek, kde je
 * `11394 = 0x0923076F` v platnosti, ma `rot = 0`; jakmile se vrati na nativ,
 * LV se rozjede (i uprostred behu). Koherence s nasi hodnotou to nezachrani
 * (B1352 = koherentni, vytrvale, mrtve).
 * ⇒ [[project_B1354_PRAVIDLO_11394_2340_zastavuje_LV_2026_09_02]]
 * Zustava jen producent + EDMAC velikost; develop-OUT se necha nativni. */
/* B1366 — `C0F11394` ZPET do sady. B1355 ho vyndal, protoze kazda jeho
 * nenativni platnost zastavila LV — jenze [[project_STROP_1274_JE_FYZICKY_BUFFER_2026_09_02]]
 * ukazal, ze to nebyla obrana, ale **hladoveni**: buffer mel 1275 radku.
 * Ted ma 2340 radku (`VBR_ONE = 0x880000`), takze deklarace 2340 uz ma krytí. */
/* B1373 — jen `08184` (ingest), presne jako B946. `38024` i `11394` ven:
 * oboji je VYSTUPNI strana a ta ma zustat nativni. */

/* ══ B1350 — RE-ASSERT `b4s_prod`. Nase hodnota DOSEDLA, ale nekdo ji prepsal. ══
 * B1349 osa:  39: 11394 = **923076f** (2340x1904 = PRESNE nase `b4s_prod`)  <- dosedlo!
 *             59: 11394 = 2ff047f  (x5)                                     <- prepsano
 * ⇒ poprve se `C0F11394` podarilo nastavit **a rezim to prezil** (`je1x3=1`),
 *   jen to nekdo po ~2 s pre-derivoval zpet. Ten „nekdo" je Thumb rutina
 *   `0xFF8D5AAE` (resp. jeji EEKO dvojce) pres primy zapis `0xFF8D1040`
 *   — proto ma `# EW pocty 11394 = 0`, tudy to nejde
 *   ⇒ [[project_writer_11394_nalezen_ale_bez_volajiciho_2026_09_01]].
 * Hooknout ho nejde (Thumb), ale **prepsat po nem ano**.
 * Omezeny pocet pokusu + pocitadla, at je videt, jestli to drzi nebo se pere. */

static void sslt_hook_b(uint32_t *regs, uint32_t *stack, uint32_t pc)
{
    x5_sslt(regs, stack);    /* X5T1: 3.3K sirka (lvfix_on je v 3.3K 0); X5L1v: stack kvuli P6 */
    if (!lvfix_on) return;   /* LVFIX3 prepinac */
    sslt_hits++;
    uint32_t a = regs[0];
    if (!a || (a & 3)) return;
    volatile uint32_t *p = (volatile uint32_t *)a;
    sslt_nat = p[0x1c / 4];                       /* vzdy zaznamenat, i bez zapisu */

    /* R007 — hradlo na ZIVY readout. Z dekompilace `LVx1_SetPreproPath`
     * (`FUN_00491470`) je videt poradi:
     *     FUN_00290F98(pair list)   <- commituje i C0F06804 a C0F08184
     *     FUN_00344BD0(...)         <- TENHLE hook
     * Takze v okamziku, kdy sem dojdeme, uz je readout prepnuty a `6804` drzi
     * spravnou hodnotu. Zadny catch-22 jako u pair-list hooku. */
    /* B1464 — pasivni zaznam deskriptoru pri KAZDEM volani (x1 i x5): +0x00..+0x5C */
    if (ssl_n < SSL_N) {
        uint32_t i = ssl_n;
        ssl_t[i] = (uint32_t)get_ms_clock(); ssl_68[i] = (uint32_t)shamem_read(0xC0F06804u);
        ssl_ds[i] = (uint32_t)lv_dispsize; ssl_src[i] = a;
        for (int k = 0; k < 24; k++) ssl_w[i][k] = p[k];
        ssl_n = i + 1;
    }
    /* B1464 — stin i pri 2. initu (hradlo 6804, ne lv_dispsize) */
    if (pset_armed && init_gate() && p[0x1c / 4] == 1280u) {
        for (int k = 0; k < (int)(0x11Cu / 4u); k++) sslt_sh[k] = p[k];
        sslt_sh[0x1c / 4] = SSLT_SH_V;
        /* B1468 — pyramida (5 urovni „shrink") ma buffery na 1280 ř. (VBT: L0 sel7 0x500000,
         * hned za nim sel f + capture RAW 0x4D31A000). V L0 = S'[0xc] - S[0xf] (FUN_ff50c0a8),
         * S'[0xc] = S+0x1C + 4 ⇒ S[0xf] = 2356 - 1280 = 1076 drzi pyramidu na nativu,
         * 38134/38070 (plna vyska) na S[0xf] nezavisi. Overeno: nativ 1284-4=1280 ✔,
         * B1465 zive 2356-4=2352 ✔ (3844C). */
        regs[0] = (uint32_t)sslt_sh;
        sslt_sh_n++;
        return;
    }
    if (!IS13V((uint32_t)shamem_read(0xC0F06804u))) return;
    if (lv_dispsize != 1) return;

    /* R008 — zapis `C0F08184` se ODSUD PRESUNUL do polling CBR (viz nize):
     * v okamziku SSLT hooku jeste readout 1x3 NENI. Ten pair list sice nese
     * `C0F08184`, ale hodnotu `6804 = 0x0962011B` v nem NENI — tu vyrabi
     * `crop_rec` vlastnim overridem, jinou cestou. */

    /* ═══ B1463 — STINOVY SSLT DESKRIPTOR ══════════════════════════════════
     * FUN_00344BD0 hned na zacatku dela memcpy(0x567c8, param_1, 0x11c) —
     * param_1 je deskriptor v ROM (0xFF95C6E4..), takze zapis do `p` (RAMP_OUT_V)
     * nikdy nemohl nic udelat. S+0x1C = kolik radku SSLT cte (X1 1280 = OREZ,
     * x5 cte cely snimek a decimuje) — [[project_sslt_readextent_0x28_lever_2026_07_03]].
     * Overeno 2026-09-26: ROM 0x95C75C = 1280, zive nat+0x1c = 1280, 38134/38144/
     * 3844C = S+3/+4/-1 (odvozene z S). Cil = pyramida developu rec0_H = 2352.
     * Mechanismus: kopie deskriptoru do RAM, +0x1C prepsat, regs[0] -> stin. */
    /* (B1463 stin presunut vyse, B1464) */
}

/* ===== DUMP OBRAZU =========================================================
 * Dva snimky LV VRAM v ruznych casech po prepnuti do 1x3. Format je zamerne
 * TOTOZNY se starym modulem, aby `analyze_run.sh` fungoval beze zmeny:
 *   pt<id>_001_B.yuv / .log   ~5 s v 1x3
 *   pt<id>_002_T.yuv / .log   ~15 s v 1x3
 * `.yuv` = surove UYVY 720x480 (691 200 B) z `vram_lv.vram`.
 *
 * PROC DVA: rozdil mezi nimi je MERITELNY dukaz, ktera cast obrazu se obnovuje.
 * Kdyz je spodni pas v obou bajtove shodny a horni cast se lisi, mame cerne
 * na bilem „spodek je zmrzly" — misto odhadu od oka.
 * ========================================================================== */
#ifndef DUMP_W
#define DUMP_W 720
#endif
#ifndef DUMP_H
#define DUMP_H 480
#endif

static volatile int dumps_done = 0;

static volatile int cnv_done = 0;
static volatile uint32_t cnv_addr = 0, cnv_size = 0, cnv_t = 0;

/* ══ B1406 — RECON EDMAC deskriptorů (CH19 capture-read vs CH18 0x41, kde crop) ═
 * ROM 3:1 (master mapa): CH19 čte full 2339 z capture (preview-side, recording-safe),
 * crop 2339->1317 je na Hiv okně do 0x41 intermediate — a ten kód v ROM image NENÍ
 * (relokovaný). ⇒ změřit živě: projít kanály, vypsat yb/off1b/adr, najít capture-read
 * (adr 0x_d3_, yb~2339) a 0x41 (yb~1317) + kdo ho plní. PASIVNI, jen shamem_read. */
static volatile int edrec_done = 0;

/* ══ R030: kdo v X1 vola generator, ktery pise C0F11548 ═══════════════════════
 * FUN_ff68b91c(p1, p2, p3, p4, p5=in, p6=out, p7):
 *     FUN_ff68b1f8(buf, p1,p3,p4,p5,p6,p7)   <- generator osmice
 *     _EngDrvOut(C0F11114, p2)
 *     FUN_ff290da4(C0F11548, buf, 8)         <- blokovy zapis cele instance
 * Pravidla generatoru (ROM, 3 nezavisle nohy): out<in => +0x00=0 · out==in => BYPASS
 *                                              out>in => +0x00=1 (ZVETSENI)
 * Zive v 1x3 X1: 11548=1, 1154c=27d0280 = 637/640 (zkraceno GCD z 1274/1280).
 * Ma 12 volajicich; tenhle hook zjisti, KTERY z nich v X1 strili a s jakymi in/out.
 * AAPCS: p1-p4 v r0-r3, p5=stack[0], p6=stack[1], p7=stack[2].
 * PASIVNI — jen cte, nic nemeni. */
static volatile uint32_t gen_seen = 0, gen_sub = 0;   /* gen_hits deklarovano vyse */

extern void gui_uilock(int what);

static volatile uint32_t fs_step = 0, gc_wr = 0, gc_rev = 0, g1_rev = 0;
static volatile uint32_t size_rev = 0;

static volatile uint32_t oct_done = 0, oct_rev = 0, oct_tries = 0;

static volatile int cfg_state = 0;

/* ═══ B1455 — RIDICI TASK: prevzit kameru HNED po prepnuti do 1x3 ════════════
 * Duvod: cela logika bezela v `cam_dump_poll` (CBR_SHOOT_TASK, ~1x za 4 s) ⇒
 * B1453/B1454 zapsaly `08184` az ve 23 s a user hlasil zamrz uz 10-15 s po
 * prepnuti — nevime, jestli zamrzlo PRED zapisem, nebo PO nem.
 * Ted: vlastni task 50 ms (a) pripravi tabulku a zapise sadu hned, jak to
 * podminky dovoli, (b) casova osa po 100 ms s pristupovymi citaci, ktere Canon
 * inkrementuje KAZDY SNIMEK (zapis 26808, SetEDmac(0x18), 37A70) + adresa
 * zobrazovaneho bufferu ⇒ presny okamzik zamrznuti. Zapis 020_TL.txt kazde 2 s.
 * User 2026-09-26: „musis se te kamery zmocnit kodem, cim driv, tim lip." */
#define ARM_ROWS (lm_p84(LM) + 1u)   /* B1498: = 2294 (08184 = SSLT+37) */   /* B1463: nativne 08184 = S+0x1C+37 (1280+37=1317) ⇒ 2352+37 = 2389 = rows-1 */
static volatile uint32_t stair_i = 0, stair_t = 0, hiv_pending = 0;
/* B1511 — RUZOVY SUM od ~56 % vysky: tovarni Hiv-V tabulka (1318 r.) je profil „misa" — licha/suda
 * radka se nejvic lisi na okrajich (r. 1316: 205 vs 116/112). Prodlouzeni opakovalo OKRAJOVE radky
 * 1316/1317 na vsech r. 1318+ ⇒ silny rozdil sousednich radku = barevny sum od „druhe pulky".
 * Ted: profil svisle ROZTAZEN 1318 -> HIVT_ROWS, parita radku zachovana (Bayer). */
static inline uint32_t hivt_src(uint32_t r)
{
    uint32_t s = (r * (LM->nat->hivt_rows - 1u)) / (HIVT_ROWS - 1u);
    s = (s & ~1u) | (r & 1u);
    if (s > LM->nat->hivt_rows - 1u) s -= 2u;
    return s;
}
/* LVFIX3 — ulozeni/navrat te2 radku (EEKO RAM) pro prepinac */
#define TE2S_N 16   /* FX6: + orez +0x20..+0x2C; FX7: + H decim/frakce +0x30/+0x38/+0x3C; FX17: + topologie platna +0xD0; FX19: + inst1 H +0x10/+0x14 */
static const uint32_t te2s_off[TE2S_N] = { 0x08u, 0x18u, 0x1Cu, 0x34u, 0x40u, 0x44u, 0x20u, 0x24u, 0x28u, 0x2Cu, 0x30u, 0x38u, 0x3Cu, 0xD0u, 0x10u, 0x14u };
static uint32_t te2s_rw[64], te2s_w[64][TE2S_N];
static volatile uint32_t te2s_n = 0, lvfix_rest = 0;
/* FX6 (06.10., #16 krok T1 — plan project_PLAN_169): LCD OREZ CANONU i v x1. EEKO FUN_01e17666 vola orez (blok C0F11928.., zdroj 0x15)
 * jen pro mi1 5/6 (x5/x10): 0x01E176B6 `cmp r5,#5; beq crop; cmp r5,#6; bne nocrop`. Patch slova 0x01E176B8 0x2D06D001 → 0x2D01D201
 * (`bcs crop; cmp r5,#1`) ⇒ orez pro mi1 ≥ 5 (beze zmeny) a mi1 == 1. Overeno v eeko_main.bin; precedens v228 (MEM + sync_caches).
 * T1 = orez PRES CELY obraz (0,0,+0x00,+0x08) ⇒ obraz se nema zmenit, jen LCD zdroj 110C0 6 → 0x15. VZDY vratit pred navratem te2
 * (nativ x1 s orezem 0×0 = rozbite LCD). */
#define FX6_T1 1   /* FX29b TEST (orez ZAP). FX28: PRACOVNI BUILD = orezova cesta VYP (s ni dioda pri vypnuti / baterka). Testy 16:9 jen v testovacich buildech. FX17: ZAP s topologii x10 (+0xD0 = 0) — FX9 bylo VYP (ch5 nedokoncen se zdrojem 0x10 i 6) */
/* FX17 (06.10., Ghidra range_yuv.c): start snimku FUN_01e188b8 nuluje +0x2C (spustene bloky) a vola vetev LCD (+0x18 ⇒ FUN_01e187f6, topologie +0xCC)
 * a platno (+0x1C ⇒ FUN_01e186ac, topologie +0xD0). Canon x10 (orezova cesta): +0xD0 = 0 ⇒ platno spusti OREZ (FUN_01e0617e) a inst2 (FUN_01e1866a).
 * x1 FIRE: +0xD0 = 3 ⇒ platno spusti jen blok 0x20 (FUN_01e060ec). Jedine pole srovnani x1/x10 (FX9 dump), ktere ridi orezovou cestu
 * (+0x04/+0x0C/+0xE4 jen HDMI vetve) ⇒ x1 radky +0xD0 = 0 jako Canon x10. Zdroj orezu = Canonuv 0x10 (bez FX8 patche zdroje). */
#define FX17_D0 0   /* FX29b: platno nativni (FX26). FX27: zpet FX24 konfigurace (topologie 0 — cesta dokoncuje snimky) */
#define FX19_I1 0   /* FX29b: inst1 aktivni (FX26). FX27: zpet bypass (FX24). FX26: inst1 AKTIVNI — v x1 z nej bere platno (topologie 3, blok 0x20); FX25 s bypassem: maska 0x10 = platno bez dat */
#define FX8_SRC 0   /* FX30: zdroj 0x10 (konfigurace FX26). FX29b: zdroj orezu 6 = vystup inst1 (FX26 se zdrojem 0x10: vstup cetli inst1 i orez ⇒ maska 0x80). FX19: zpet Canonuv zdroj 0x10 (= VSTUPNI EDMAC, ne inst2!). FX18: zdroj orezu 6 (inst1 H) + topologie x10 (FX17: vsechny bloky spusteny, ch5 nedokoncen ⇒ zdroj 0x10 = inst2 v x1 bez vstupu) */
#define EEKO_CROP_A (0x01E176B8u | 0x40000000u)   /* FX41: necachovany alias */
#define EEKO_CROP_ORG 0x2D06D001u
#define EEKO_CROP_NEW 0x2D01D201u
/* FX8: FX7d/FX7e — s patchem maska EEKO trvale 8 (ch5 nedokoncen) i pri PLNEM orezu (T1 geometrie v 2.46) ⇒ vadi ZDROJ orezove vetve:
 * 0x01E176BE `movs r0,#16` (zdroj 0x10 = vystup inst2, v x1 BYPASS / bez dat), bezna x1 cesta bere zdroj 6/7 (inst1 H, 0x01E176E6/EA; +0x14 119 < +0x10 120 ⇒ 6).
 * ⇒ slovo 0x01E176BC 0x2010D108 → 0x2006D108 (`movs r0,#6`). Plati i pro x5/x10 ⇒ mimo x1 patch HNED pryc (fx8_step). */
#define EEKO_SRC_A (0x01E176BCu | 0x40000000u)   /* FX41: necachovany alias */
#define EEKO_SRC_ORG  0x2010D108u
#define EEKO_SRC_NEW  0x2006D108u
static volatile int eeko_crop_on = 0, fx8_off = 0; static volatile uint32_t eeko_crop_was = 0, eeko_crop_n = 0, eeko_src_was = 0;
/* FX7 (#16 T2) — GEOMETRIE LCD PODLE POMERU (plan project_PLAN_169 §3, odvozeno: develop sloupec = RAW − 154, desqueeze 3:1):
 *   16:9 (crop_rec ratios 3): orez 278,0,1360,2266 · H ÷1 · 9/17 (1360 → 720) · V ÷2 · 6/17 (1133 → 399) ⇒ 720×399, pruhy 40/41.
 *   ostatni: T1 = orez cely vstup, H/V jako dosud (desqueeze deskriptoru, 714×283). H frakce NIKDY 1/1 (bypass celeho bloku i V). */
extern int __attribute__((weak)) crop_rec_ratio(void);
#define FX7_X0 278u   /* FX7b: 288 (zarovnani) stalo taky ⇒ zarovnani neni pricina; zpet presny zaznam RAW 432 − 154 */
/* FX62 (08.10., user: „proc to neroztahne/nepriblizi? zbavime se toho, co se realne nenahrava“): 16:9 PRESNE 1360 (= zaznam) pres celou sirku.
 * Dosud FX34: orez 1440, H ÷2·1/1, V ÷2·1/3 ⇒ 720×377 + ±20 px nezaznamenane. Pokusy: FX31/32 H ÷1·9/17 + V ÷2 ⇒ V decimator ma limit radku
 * 1024 px ⇒ pruh od x=542; FX33 H ÷2·18/17 (zvetseni) ⇒ diagonala 720,74 px/r. Canon pro siroke vyrezy (x5 1152, 720p 1280) V decimator
 * VYPINA (H ÷1 + V ÷1) a zmensuje jen frakci ⇒ limit 1024 neplati (reference_EEKO_LCD_retezec). ⇒ orez 278/1360, +0x30 0, +0x34 0,
 * H 9/17 (1360→720), V 3/17 (2266→399). RIZIKO: V frakce 0,176 < dosud zmerenych 0,25; pri zaseku LCD vrati pojistka FX8.
 * Predikce registru: C0F11588 1→0, 11590 → 0x08D9054F, 11308 → 0x00550311, 11314 → 0x08D902CF. Volba Movie „1x3 16:9 preview“ (po restartu LV). */
static CONFIG_INT("lvfix.fit169", fit169, 1);
static CONFIG_INT("lvfix.eekocrop", eekocrop_cfg, 1);   /* FX80: A/B diody po vypnuti — 0 = Canon LCD cestu (EEKO) nepatchovat (06.10. FX9/FX16 base) */
/* FX98 (11.10.): FX97 brana zablokovala zapis FIOGRD (FIOGRD po vypinaci nevznikl), a PRESTO Card guard ZAP + Auto cleaning Disable = 4/4 dioda
 * (VYP 1/7) ⇒ vadi NECO JINEHO, co Card guard po vypinaci dela. Puleni v menu (lvdbg): 0 vse, 1 jen hacky FIO (okno po vypinaci nic),
 * 2 okno bez volani jadra DryOS (is_taskid_valid ×104 v pp_census/pp_tasks, msg_queue_count na frontach Winsys), 3 okno bez textu na displeji a bez pokusu o flush. */
static CONFIG_INT("lvfix.cgmode", cg_mode, 0);   /* FX98 test (FX99: bez vlivu, menu odstraneno) */
static volatile uint32_t __attribute__((used, section(".data"))) fx_cg_window = 0;   /* FX99: okno Card guard po vypinaci VYP (viz fg_step) */
#define FX7_SCALE 1   /* FX32: V 6/17 ⇒ 720×399 (16:9) v konfiguraci FX26 (FX31 T2a 720×283 ZDRAVY). FX7a: 0 = jen orez (T2a); 1 = orez + skalovani 720×399 (FX7, LCD stalo) */
static volatile int te2_geo = -2;   /* pomer, pro ktery jsou radky te2 zapsane */
static volatile uint32_t fx7_regeo = 0;
static int fx7_ratio(void) { return &crop_rec_ratio ? crop_rec_ratio() : 0; }
static void te2_geom(uint32_t rw, int r)
{
    if (FX17_D0) MEM(rw + 0xD0u) = 0u;   /* FX17: topologie platna jako Canon x10 */
    /* FX19 (Ghidra FUN_01e17758 + M0 stin): inst1 konfiguruji te2 +0x10/+0x14 (H) a +0x18/+0x1C (V), vstup inst1 = zdroj 0x10 = VSTUPNI EDMAC.
     * Canon v orezovych rezimech x5/x10: +0x10..+0x1C = 0 ⇒ 11508 i 11548 = 0x80000000 (inst1 BYPASS), orez bere zdroj 0x10 primo.
     * x1 FIRE: 11508 = 0x2001 (inst1 H AKTIVNI) ⇒ s orezem kombinace, kterou Canon nepouziva ⇒ inst1 bypass jako x5/x10. */
    if (FX19_I1) { MEM(rw + 0x10u) = 0u; MEM(rw + 0x14u) = 0u; MEM(rw + 0x18u) = 0u; MEM(rw + 0x1Cu) = 0u; }
    if (r == 3 && FX7_SCALE && fit169) {   /* FX62: presne 1360 ⇒ 720×399, bez decimatoru (jako Canon x5/720p) */
        MEM(rw + 0x20u) = FX7_X0; MEM(rw + 0x24u) = 0u; MEM(rw + 0x28u) = 1360u; MEM(rw + 0x2Cu) = MEM(rw + 0x08u);
        MEM(rw + 0x30u) = 0u; MEM(rw + 0x38u) = 9u; MEM(rw + 0x3Cu) = 17u;
        MEM(rw + 0x34u) = 0u; MEM(rw + 0x40u) = 3u; MEM(rw + 0x44u) = 17u;
    } else if (r == 3 && FX7_SCALE) {
        /* FX34: OREZ 1440 (x0 238 = zaznam 278/1360 vycentrovany, +40 px raw na kazde strane) ⇒ jen NATIVNI /2 + ZMENSENI (presne jako 2.46):
         * H /2 * 1/1 = 720, V /2 * 1/3 = 1133/3 = 377 r. (4320:2266 = 720:377,7). FX33 (H /2 * 18/17 = ZVETSENI) ⇒ HW 720,74 px/radek = diagonala;
         * FX31/32 (H /1 * 9/17) ⇒ od 1024 px vstupu tmavy pruh. Canon v LCD vetvi zvetseni nepouziva (te2 x1/720p/x5 jen zmenseni). */
        MEM(rw + 0x20u) = 238u; MEM(rw + 0x24u) = 0u; MEM(rw + 0x28u) = 1440u; MEM(rw + 0x2Cu) = MEM(rw + 0x08u);
        MEM(rw + 0x30u) = 1u; MEM(rw + 0x38u) = 1u; MEM(rw + 0x3Cu) = 1u;
        MEM(rw + 0x34u) = 1u; MEM(rw + 0x40u) = 1u; MEM(rw + 0x44u) = 3u;
    } else if (r == 3) {   /* FX7a (T2a): JEN orez 278/1360, skalovani jako T1 (H ÷2·3/4, V desqueeze) ⇒ 510×283 — FX7 (orez + H ÷1 9/17 + V 6/17) = LCD stoji */
        /* FX7b: T2a (x0 278) = LCD stoji taky ⇒ zarovnani x0 jako Canon x10 (0x120 = 288, nasobek 32; w 578 Canon nezarovnava) */
        MEM(rw + 0x20u) = FX7_X0; MEM(rw + 0x24u) = 0u; MEM(rw + 0x28u) = 1360u; MEM(rw + 0x2Cu) = MEM(rw + 0x08u);
        /* FX7e: FX7d zmeril masku 8 = ch5 nedokoncen pri vystupu 510 px; ch5 pise radky pevne 1440 B (720 px, MASTER_DISPLEJOVA_VETEV §2).
         * 714 (T1) zije ⇒ vystup musi zustat ~720 siroky ⇒ H ÷1 · 21/40 (1360 → 714), V jako T1 ⇒ vystup 714×283 = TOTEZ co T1. */
        MEM(rw + 0x30u) = 0u; MEM(rw + 0x38u) = 9u; MEM(rw + 0x3Cu) = 17u;   /* FX23: 1360·9/17 = 720 PRESNE (vystup = rozteč LCD) */
        MEM(rw + 0x34u) = DSQ_DECIM; MEM(rw + 0x40u) = DSQ_NUM; MEM(rw + 0x44u) = DSQ_DEN;
    } else {
        MEM(rw + 0x20u) = 0u; MEM(rw + 0x24u) = 0u; MEM(rw + 0x28u) = MEM(rw + 0x00u); MEM(rw + 0x2Cu) = MEM(rw + 0x08u);
        for (uint32_t i = 0; i < te2s_n; i++) if (te2s_rw[i] == rw) { MEM(rw + 0x30u) = te2s_w[i][10]; MEM(rw + 0x38u) = te2s_w[i][11]; MEM(rw + 0x3Cu) = te2s_w[i][12]; }
        /* FX23 (video FX22: zkosene radky + strida radku = rozteč vystupu 714 ≠ LCD 720 / 1440 B; Canon x10 vystup 720): H frakce 90/119 ⇒ 952·90/119 = 720 PRESNE */
        if (FX6_T1) { MEM(rw + 0x38u) = 90u; MEM(rw + 0x3Cu) = 119u; }
        MEM(rw + 0x34u) = DSQ_DECIM; MEM(rw + 0x40u) = DSQ_NUM; MEM(rw + 0x44u) = DSQ_DEN;
    }
}
static void et_start(int ph, uint32_t now);   /* FX20 */
/* FX21 (06.10. noc, NALEZ tracerem FX20 + Ghidra): orez B se na KONCI snimku UVOLNUJE (C0F11920←0, 11924←1, FUN_01e06dc8) jen pro mi1 5/6:
 * platno FUN_01e179d2 (+0xD0 == 0): 0x01E17A28 `cmp r0,#5; beq rel; cmp r0,#6; bne ret`; LCD FUN_01e18aa8 jen kdyz +0x1C == 0 (v x1 platno aktivni).
 * Tracer: x10 11920/11924 = 0/1 zapsano 134× (kazdy snimek), x1 jen 5×. ⇒ v x1 orez spusten, NIKDY uvolnen ⇒ po 1. snimku stoji ⇒ ch5 (maska 8).
 * Patch stejny jako start: 0x01E17A28 0xD0012805 → 0xD2012805 (bcs) a 0x01E17A2C 0xD1252806 → 0xD1252801 (cmp #1) ⇒ uvolneni pro mi1 ≥ 5 a == 1. */
#define EEKO_REL_A1 (0x01E17A28u | 0x40000000u)   /* FX41: necachovany alias */
#define EEKO_REL_O1   0xD0012805u
#define EEKO_REL_N1   0xD2012805u
#define EEKO_REL_A2   (0x01E17A2Cu | 0x40000000u)   /* FX41 */
#define EEKO_REL_O2   0xD1252806u
#define EEKO_REL_N2   0xD1252801u
#define FX21_REL 0   /* FX29b (FX26). FX27: zpet (FX24). FX25: VYP — uvolneni v PLATNE vyzaduje +0xD0 0 a platno pak zapisuje svuj vystup (1920) pres LCD (FX24 vypis: buffer SPRAVNY, LCD ukazuje ruzove pruhy) */
/* FX25: uvolneni orezu v LCD vetvi FUN_01e18aa8 (+0xCC 0): @0x01E18B06 `cmp #5; beq; cmp #6; bne ret` a @0x01E18B0E `ldr +0x1C; cmp #0; bne ret` (jen kdyz platno neni aktivni).
 * v x1 platno aktivni ⇒ 0x01E18B08 0x2806D001 → 0x2801D201 (bcs; cmp #1) a 0x01E18B10 0xD1092800 → 0xBF002800 (nop) ⇒ uvolneni pro mi1 ≥5 / ==1 i s platnem.
 * Patch jen v x1 (lvfix vraci pri lv_dispsize != 1) ⇒ x5/x10 nedotceny. Platno zustava nativni (+0xD0 = 3). */
#define EEKO_L1_A (0x01E18B08u | 0x40000000u)   /* FX41: necachovany alias */
#define EEKO_L1_O 0x2806D001u
#define EEKO_L1_N 0x2801D201u
#define EEKO_L2_A (0x01E18B10u | 0x40000000u)   /* FX41 */
#define EEKO_L2_O 0xD1092800u
#define EEKO_L2_N 0xBF002800u
#define FX25_LREL 1   /* FX29b: uvolneni v LCD vetvi (FX26) */
/* FX40 (07.10., FX39 test: po 2. kosi „orez 0 geo 3“ = patch VYP, ale geometrie orezu v te2 zustala ⇒ prekryty obraz + prouzek, LCD 18 sn/s):
 * kazde vypnuti patche vrati i te2 (koherentni par), a zaloguje DUVOD (1 off_tick, 2 native_tick, 3 vypinac, 4 zoom/vypinani fx8_step, 5 pojistka). */
static volatile uint32_t fx40_why = 0, fx40_t = 0, fx40_n = 0, fx40_geo = 0;
static void fx40_te2_restore(void);
static void eeko_crop_patch(int on)
{
    uint32_t w = MEM(EEKO_CROP_A), w2 = MEM(EEKO_SRC_A);
    if (on && !eeko_crop_on && !fx8_off) { eeko_crop_was = w; eeko_src_was = w2; if (w != EEKO_CROP_ORG || w2 != EEKO_SRC_ORG) return;   /* zdroj kontrolovan vzdy (cisty stav) */
        if (FX21_REL && (MEM(EEKO_REL_A1) != EEKO_REL_O1 || MEM(EEKO_REL_A2) != EEKO_REL_O2)) return;
        if (FX21_REL) { MEM(EEKO_REL_A1) = EEKO_REL_N1; MEM(EEKO_REL_A2) = EEKO_REL_N2; }   /* FX21: uvolneni orezu i pro x1 */
        if (FX25_LREL && (MEM(EEKO_L1_A) != EEKO_L1_O || MEM(EEKO_L2_A) != EEKO_L2_O)) return;
        if (FX25_LREL) { MEM(EEKO_L1_A) = EEKO_L1_N; MEM(EEKO_L2_A) = EEKO_L2_N; }   /* FX25 */
        if (FX8_SRC) MEM(EEKO_SRC_A) = EEKO_SRC_NEW; MEM(EEKO_CROP_A) = EEKO_CROP_NEW; sync_caches(); eeko_crop_on = 1; eeko_crop_n++; et_start('B', (uint32_t)get_ms_clock()); }   /* FX20: faze B od patche (vc. initu LCD cesty) */
    else if (!on && eeko_crop_on) { if (w == EEKO_CROP_NEW) MEM(EEKO_CROP_A) = EEKO_CROP_ORG; if (w2 == EEKO_SRC_NEW) MEM(EEKO_SRC_A) = EEKO_SRC_ORG;
        if (MEM(EEKO_REL_A1) == EEKO_REL_N1) MEM(EEKO_REL_A1) = EEKO_REL_O1; if (MEM(EEKO_REL_A2) == EEKO_REL_N2) MEM(EEKO_REL_A2) = EEKO_REL_O2;   /* FX21 */
        if (MEM(EEKO_L1_A) == EEKO_L1_N) MEM(EEKO_L1_A) = EEKO_L1_O; if (MEM(EEKO_L2_A) == EEKO_L2_N) MEM(EEKO_L2_A) = EEKO_L2_O;   /* FX25 */
        sync_caches(); eeko_crop_on = 0;
        fx40_t = (uint32_t)get_ms_clock(); fx40_n++; fx40_geo = (uint32_t)te2_geo;
        fx40_te2_restore(); }   /* FX40 */
}
static void te2s_save(uint32_t rw)
{
    for (uint32_t i = 0; i < te2s_n; i++) if (te2s_rw[i] == rw) return;
    if (te2s_n >= 64u) return;
    te2s_rw[te2s_n] = rw;
    for (int k = 0; k < TE2S_N; k++) te2s_w[te2s_n][k] = (uint32_t)MEM(rw + te2s_off[k]);
    te2s_n++;
}
static void lvfix_off_tick(void)
{
    if (lvfix_on) return;
    fx40_why = 1; eeko_crop_patch(0);   /* FX6: patch pryc DRIV nez orez v te2 zpet na 0 */
    lcd_out = 0; lcd_w = 0; te2_geo = -2;
    if (te2s_n) {
        for (uint32_t i = 0; i < te2s_n; i++)
            for (int k = 0; k < TE2S_N; k++) MEM(te2s_rw[i] + te2s_off[k]) = te2s_w[i][k];
        te2s_n = 0; lvfix_rest++;
    }
    te2p_n = 0;          /* po zapnuti se radek pripravi znovu */
    pset_armed = 0;
    hist_win_tick(0);
}
/* PL52 — MIMO 1x3 NIC NEAPLIKOVAT: registrove substituce jsou hradlovane 1x3, ale TRVALE zmeny v RAM (te2 radek LCD
 * skalovace = desqueeze, okno histogramu) zustavaly i v nativnim LV (user: 3x3 1080p 3:2 rozbite, asintes_orig OK).
 * LV x1 s ne-1x3 readoutem >= 2,5 s (prechod 1x3 ma ne-1x3 6804 max ~1,7 s) ⇒ vratit jako pri lvfix OFF;
 * pri navratu do 1x3 se sada pripravi znovu (LV refresh crop_rec). x5/x10 se nedotyka. */
static volatile uint32_t nat_rest = 0;
static void lvfix_native_tick(uint32_t now)
{
    static uint32_t t_nat = 0;
    if (!lv || lv_dispsize != 1 || IS13V((uint32_t)shamem_read(0xC0F06804u))) { t_nat = 0; return; }
    if (&crop_preset_index && crop_preset_index == 1 && !(&crop_lv_target && crop_lv_target == 1)) { t_nat = 0; return; }   /* FX47: 1x3 VYBRANY, ale jeste
                                       * neaplikovany (menu) ⇒ priprava (te2 + patch, PL82) MUSI zustat — aplikace (zoom x1→x5→x1) probehne jeste v menu; FX45 smycka
                                       * ZAP/VYP = native_tick proti prvnimu pruchodu, FX46 hradlo na menu priprave branilo ⇒ patch az po initu ⇒ pojistka ⇒ nativ */
    if (!t_nat) { t_nat = now ? now : 1; return; }
    if (now - t_nat < 2500u) return;
    if (!te2s_n && !pset_armed && !hw_have && !eeko_crop_on) return;
    fx40_why = 2; eeko_crop_patch(0);   /* FX6 */
    lcd_out = 0; lcd_w = 0; te2_geo = -2;
    if (te2s_n) {
        for (uint32_t i = 0; i < te2s_n; i++)
            for (int k = 0; k < TE2S_N; k++) MEM(te2s_rw[i] + te2s_off[k]) = te2s_w[i][k];
        te2s_n = 0;
    }
    te2p_n = 0;
    pset_armed = 0;
    hist_win_tick(0);
    hw_have = 0;
    nat_rest++;
}
static void ctl_apply(uint32_t now, uint32_t since)
{
    if (!lvfix_on) return;   /* LVFIX3 prepinac */
        /* B1452 — priprava vlastni Hiv-V tabulky (jednou, staticka) */
        /* B1459: tabulka je tovarni property na pevne adrese ⇒ pripravit v
         * JAKEMKOLI rezimu (pojistka = heap hlavicka 0x5268), 1x za s. */
        if (!hivt_ready && hivt_try < 120u && lv && now - hivt_last_try >= 1000u) {
            hivt_last_try = now;
            hivt_try++;
            volatile uint32_t *src = (volatile uint32_t *)(HIVT_NAT | 0x40000000u);
            hivt_hdr = src[1318u * 4u + 1u];
            if (hivt_hdr != 0x5268u) { hivt_bad++; }           /* jina alokace => NIC */
            else {
                static void *hp = 0;
                if (!hp) hp = fio_malloc(HIVT_ROWS * 16u + 64u);
                if (!hp) { hivt_nomem++; }
                else {
                    uint32_t a = (((uint32_t)hp & ~0x40000000u) + 31u) & ~31u;
                    volatile uint32_t *d = (volatile uint32_t *)(a | 0x40000000u);
                    for (uint32_t r = 0; r < HIVT_ROWS; r++) {
                        uint32_t sr = hivt_src(r);   /* B1511: roztazeni profilu */
                        for (uint32_t k = 0; k < 4u; k++) d[r * 4u + k] = src[sr * 4u + k];
                    }
                    uint32_t bad = 0;                           /* read-back */
                    for (uint32_t r = 0; r < HIVT_ROWS; r++) {
                        uint32_t sr = hivt_src(r);
                        for (uint32_t k = 0; k < 4u; k++) if (d[r * 4u + k] != src[sr * 4u + k]) bad++;
                    }
                    hivt_chk = bad;
                    if (!bad) { hivt_addr = a; hivt_t = now ? now : 1; hivt_ready = 1; }
                }
            }
        }
        /* B1453 OPRAVA: B1452 hradloval na `e24_a_sub` (engio cesta), ale redirect
         * dosedl cestou `SetEDmac` (`sed_sub=508`, `a_sub=0`) ⇒ `08184` se NEZAPSAL
         * a beh nebyl test. Ted hradlo = MERENI: zivy read-back adresy. */
        /* B1458 — SCHODISTE 08184 + cele sady: 1 s po tabulce prvni krok, pak po
         * STAIR_MS. Na kazdem kroku JEDEN engio list (sada + 08184), read-back.
         * Casova osa (hash DEV) ukaze, pri jake vysce develop prestane vyrabet
         * a jestli se po navratu na 1318 obnovi. */
        /* B1459 — BILALOVA METODA: ZADNY zapis za behu. B1458 ukazal, ze zapis
         * do bezici cesty zabije develop NEVRATNE (navrat na 1318 nepomohl,
         * 4 nove snimky ze 108), zatimco faze „jen tabulka" zije (9/9).
         * Ted se jen NACHYSTAJI substituce (pset_armed, stair_cur, PROD hooky)
         * a user udela zoom-bounce x5 -> x1: Canon cestu inicializuje ZNOVU a
         * vsechny registry projdou substituci NARAZ, pri initu. */
        /* armovat JEN mimo zive 1x3 X1 (decl_gate()==0): v X1 Canon pise 37A70/37B8C
         * kazdy snimek a substituce by se stala zapisem ZA BEHU (B1458 = smrt developu). */
        if (hivt_ready && !pset_armed && lv && !decl_gate()) {
            stair_cur = ARM_ROWS - 1u;
            for (int k = 0; k < PSET_N; k++) pset_pre[k] = (uint32_t)shamem_read(pset_reg[k]);
            pset_armed = 1;
            arm_t = now ? now : 1;
            hiv_pending = 1;
        }
        /* B1460 — te2 radek (resizer 2340 -> 1274) PRED initem: projit vsech 8x8
         * radku tabulky a prepsat JEN ty s klicem X1 1x3 (640/637/1274).
         * B1434 zjistil, ze EEKO radek prebira az pri prujezdu x5 -> x1 = pri initu. */
        /* FX7: zmena pomeru v 1x3 (2.46 ⇄ 16:9, Crop mood) ⇒ prepsat ulozene radky te2 hned (EEKO je prevezme pri initu LCD cesty) */
        if (FX6_T1 && te2p_n && te2s_n && te2_geo != -2) {
            int r = fx7_ratio();
            if (r != te2_geo) { for (uint32_t i = 0; i < te2s_n; i++) te2_geom(te2s_rw[i], r); te2_geo = r; lcd_out = (r == 3 && FX7_SCALE) ? (fit169 ? DEV_V * 3u / 17u : DEV_V / 2u / 3u) : 0u; lcd_w = 0u; hist_win_tick(1); fx7_regeo++; }
        }
        if (te2r_run && pset_armed && !te2p_n && lv && !decl_gate()) {
            for (uint32_t ii = 0; ii < 8u; ii++)
                for (uint32_t jj = 0; jj < 8u; jj++) {
                    uint32_t rw = (TE2R_BASE + ii * 0x488u + jj * 0xE8u) | 0x40000000u;   /* FX41: NECACHOVANY alias — EEKO (jine jadro) cte RAM; cachovane zapisy
                                                                       * se propsaly po kouskach (radky cache 32 B) ⇒ prikaz 2 EEKO precetl roztrzeny radek (ořez novy, +0x2C.. stary)
                                                                       * ⇒ frakce 540×0 ⇒ ch5 0 radku ⇒ zasek pri startu (FX40, agent 07.10.) */
                    if ((uint32_t)MEM(rw + 0x18u) == 640u && (uint32_t)MEM(rw + 0x1Cu) == 637u
                        && (uint32_t)MEM(rw + 0x08u) == 1274u) {
                        te2s_save(rw);   /* LVFIX3: puvodni hodnoty pro navrat pri OFF */
                        MEM(rw + 0x08u) = TE2R_VIN;
                        /* B1467 — LCD vetev zmensi 2340 -> 480 sama:
                         * B1466 zmeril LCD = DEV x 0,377 (= 1/2 * 3/4) od radku 0, 3 body
                         * ⇒ LCD nejde pres svisle zmenseni inst1. Jeji vstupni vyska se ale
                         * odvozuje z vystupu inst1 (C0F11558+1) ⇒ inst1 1:1 (1/1 = BYPASS,
                         * vystup 2340) a LCD: +0x34 decim 1->2 (/3), +0x40/+0x44 3/4 -> 8/13.
                         * 2340/3 = 780 * 8/13 = 480. Pole overena: Ghidra agent + zivy dump
                         * radku (+0x30=1 +0x34=1 +0x38/3C=3/4 +0x40/44=3/4). */
                        /* B1475: inst1 NE bypass (1/1 => 11548=80000000). B1474: /4 overlay
                         * nespravilo; B1466→B1467 diff: bypass je hlavni zmena, nativne je inst1
                         * v X1 VZDY aktivni. 2339/2340 ⇒ vystup 2339, aktivni down. */
                        /* B1476: B1475 (2339/2340) = ERR70 (EekoSsrawToYuvLvPath.c:617 hAbortSem,
                         * develop nedokoncil snimek). Male cislo jako Canon: 1/2 (aktivni down,
                         * vystup 1170), LCD pak /2 (nativni rezim 1) a 32/39 ⇒ 480. */
                        MEM(rw + 0x18u) = 1u;   /* B1477: zpet 1/1 (bypass) — B1475/B1476 aktivni inst1 = ERR70 / LCD stoji */
                        MEM(rw + 0x1Cu) = 1u;
                        /* B1474: /4 (case 3, mocnina 2) misto /3 (case 2, Canon nikdy
                         * nepouziva) — od B1467 ma prava ~25 % sirky nulovou chromu
                         * (overlay) + ruzovy sum na hranici. EEKO FUN_01e05328:
                         * 0=1:1 1=/2 2=/3 3=/4 4=/8 5=/16 9=x2. 2340/4 = 585 * 32/39 = 480. */
                        MEM(rw + 0x34u) = DSQ_DECIM;   /* B1524 (bylo 1 = /2). B1478 DIAGNOSTIKA: /2 nativni (B1477 /4 + 3/4 = overlay zustal).
                                                    * Overlay zmizi => vina decimace; zustane => bypass inst1. */
                        /* B1477: frakcni V zpet na NATIVNI 3/4 — overlay je presne od x=512
                         * vystupu frakcniho scaleru se ziskem 1/4 (overeno), vzdy s nenativnim
                         * pomerem (8/13, 32/39). 2340/4*3/4 = 438 ř. (cerne pruhy 21+21). */
                        /* B1479: /2 nativni + frakce 16/39 ⇒ 1170*16/39 = 480 (B1478 /2 + 3/4 = 877 ř.
                         * > display buffer ⇒ Memory.c:568 ERR). B1477 ukazal, ze frakcni pomer overlay
                         * nezpusobuje ⇒ tohle oddeli decimaci (/3,/4) od bypassu inst1. */
                        /* B1520 — DESQUEEZE: 1x3 = kazdy px developu = 3 px senzoru vodorovne. LCD H: 1904 -> /2 -> 3/4
                         * = 714 (0,375) ⇒ pro spravny pomer V = 0,375/3 = 0,125 = /2 * 1/4 ⇒ frakce 16/64.
                         * 2266/2*16/64 = 283 r. (pomer 5712:2266 = 2,52:1); Canon vystup sam vystredi
                         * (B1477: 438 r. => cerne pruhy 21+21) ⇒ black bars ~98/99 r. */
                        MEM(rw + 0x40u) = DSQ_NUM;
                        MEM(rw + 0x44u) = DSQ_DEN;
                        if (FX6_T1) { int r = fx7_ratio(); te2_geom(rw, r); te2_geo = r; lcd_out = (r == 3 && FX7_SCALE) ? (fit169 ? DEV_V * 3u / 17u : DEV_V / 2u / 3u) : 0u; lcd_w = 0u; }   /* FX23: vystup 720 ⇒ okno 720. FX22: okno histogramu = sirka vystupu orezove cesty (FX21: maska 0x80 = histogram, okno 720 > vystup 714) */   /* FX6 T1 / FX7 T2 */
                        hist_win_tick(1);   /* B1526: okno histogramu uvnitr vystupu PRED initem */
                        if ((uint32_t)MEM(rw + 0x08u) == TE2R_VIN) te2p_rows++;   /* read-back */
                        if (!te2r_row) te2r_row = rw;
                    }
                }
            te2p_n++; te2p_t = now ? now : 1;
            if (FX6_T1 && te2r_row) {   /* FX6: patch az s orezem v te2 (pred initem cest) */
                if (eekocrop_cfg) eeko_crop_patch(1);   /* FX80: prepinac v menu (A/B dioda) */
                FILE *f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT");
                if (f) { char b[200]; int n = snprintf(b, sizeof(b), "t=%d FX8 EEKO orez: slova %x/%x ⇒ %x/%x (patch %d, n %d) | te2 %x +00 %d +08 %d orez %d,%d,%d,%d | 6804 %x pomer %d lcd_out %d\n",
                         (int)now, (unsigned)eeko_crop_was, (unsigned)eeko_src_was, (unsigned)MEM(EEKO_CROP_A), (unsigned)MEM(EEKO_SRC_A), (int)eeko_crop_on, (int)eeko_crop_n, (unsigned)te2r_row, (int)MEM(te2r_row), (int)MEM(te2r_row + 8u),
                         (int)MEM(te2r_row + 0x20u), (int)MEM(te2r_row + 0x24u), (int)MEM(te2r_row + 0x28u), (int)MEM(te2r_row + 0x2Cu), (unsigned)shamem_read(0xC0F06804u), te2_geo, (int)lcd_out);
                         FIO_WriteFile(f, b, n); FIO_CloseFile(f); }
            }
            hiv_pending = 1;
        }
}

#define TL_N 900u
static uint32_t tl_t[TL_N], tl_a[TL_N], tl_sed[TL_N], tl_p37[TL_N], tl_disp[TL_N];
static uint32_t tl_84[TL_N], tl_808[TL_N], tl_fl[TL_N];
/* B1456 — OTISK OBSAHU tri stupnu (hash 3x64 slov). B1455 ukazal, ze per-frame
 * citace i rotace display bufferu bezi dal, ale obsah LCD je zamrzly (0 % zmenenych
 * pixelu 7 s vs 15 s) ⇒ hledame stupen, ktery prestane vyrabet NOVY obsah. */
static uint32_t tl_hcap[TL_N], tl_hdev[TL_N], tl_hdsp[TL_N], tl_sub[TL_N], tl_r70[TL_N], tl_r94[TL_N], tl_r42[TL_N];
/* B1469 — KANAREK: je mezera 0x50352000..0x52000000 (kandidat pro vetsi buffery
 * pyramidy SSLT) opravdu volna? 8 useku po 0x395C00 B, hash 256 slov, maska zmen. */
#define GAP_BASE 0x4C580000u   /* B1473: zbytek volne oblasti poolu A za novou pyramidou */   /* B1472: kandidat pro L0 sady A (uvnitr poolu A) */
#define GAP_END  0x4CE00000u
#define GAP_N    8u
static uint32_t gap_prev[GAP_N], tl_gap[TL_N], tl_gapz[TL_N];
static uint32_t gap_hash(uint32_t a, uint32_t *zero)
{
    uint32_t h = 0x811C9DC5u, z = 1;
    for (uint32_t k = 0; k < 256u; k++) {
        uint32_t v = *(volatile uint32_t *)(a + k * 0x3800u);
        if (v) z = 0;
        h = (h ^ v) * 0x01000193u;
    }
    *zero = z; return h;
}
static uint32_t tl_hash(uint32_t addr, uint32_t span)
{
    if (!addr) return 0;
    uint32_t a = (addr & ~0x40000000u);
    if (a >= 0x20000000u) return 0xDEAD;
    a |= 0x40000000u;                                  /* uncached — vidi DMA */
    uint32_t h = 0x811C9DC5u;
    for (uint32_t r = 0; r < 3u; r++)
        for (uint32_t k = 0; k < 64u; k++) {
            uint32_t off = ((span / 4u) * (r + 1u) + k * 52u) & ~3u;
            h = (h ^ *(volatile uint32_t *)(a + off)) * 0x01000193u;
        }
    return h;
}
static volatile uint32_t tl_n = 0, tl_last = 0, ctl_since_first = 0, ctl_loops = 0;
static void tl_sample(uint32_t now)
{
    if (tl_n >= TL_N || now - tl_last < 100u) return;
    tl_last = now;
    uint32_t i = tl_n;
    uint32_t d = 0, pp = *(volatile uint32_t *)0x24758u;
    if (pp && !(pp & 3u) && (pp & 0x3FFFFFFFu) < 0x20000000u) d = *(volatile uint32_t *)(pp + 4u);
    tl_t[i] = now; tl_a[i] = e24_a_seen; tl_sed[i] = e24_sed_seen; tl_p37[i] = pset_seen[0];
    tl_disp[i] = d;
    tl_hcap[i] = tl_hash((uint32_t)shamem_read(0xC0F04408u), 2399u * 3640u);
    tl_hdev[i] = tl_hash((uint32_t)shamem_read(0xC0F04A08u), 1274u * 3808u);
    tl_hdsp[i] = tl_hash(d, 480u * 1440u);
    { uint32_t su = p84_sub + w24_sub; for (int k = 0; k < PSET_N; k++) su += pset_subn[k]; tl_sub[i] = su; }
    tl_r70[i] = (uint32_t)shamem_read(0xC0F38070u);   /* B1462: primy read-back vystupniho bloku */
    tl_r94[i] = (uint32_t)shamem_read(0xC0F38094u);
    tl_r42[i] = (uint32_t)shamem_read(0xC0F42014u);
    {   uint32_t m = 0, zm = 0, step = (GAP_END - GAP_BASE) / GAP_N;
        for (uint32_t g = 0; g < GAP_N; g++) {
            uint32_t z = 0, h = gap_hash(GAP_BASE + g * step, &z);
            if (i && h != gap_prev[g]) m |= 1u << g;
            if (z) zm |= 1u << g;
            gap_prev[g] = h;
        }
        tl_gap[i] = m; tl_gapz[i] = zm;
    }
    tl_84[i] = (uint32_t)shamem_read(0xC0F08184u);
    tl_808[i] = (uint32_t)shamem_read(0xC0F26808u);
    tl_fl[i] = (lv ? 1u : 0u) | ((uint32_t)lv_dispsize << 1) | (hivt_ready << 5) | (pset_armed << 6)
             | ((p84w_n ? 1u : 0u) << 7) | ((IS13V((uint32_t)shamem_read(0xC0F06804u))) << 8);
    tl_n = i + 1;
}
/* B1486 — MERIC CPU (ML tskmon, CONFIG_TSKMON na 5D3). User: „nedrti nam tam neco
 * CPU?" Profiler dal volny cas nativne ~61 %, v HORI2 ~23 %. Kazdych 500 ms:
 * celkova zatez (tskmon_update_loads, promile), 6 nejnarocnejsich tasku (us)
 * a pocty volani nasich hooku ⇒ 025_CPU.txt (zapisuje POLL). */
typedef struct { uint32_t absolute, relative, absolute_avg, relative_avg, microseconds; } cd_tl_t;
extern int tskmon_update_loads(void *task_loads);
static volatile uint32_t cpu_n = 0, cpu_last = 0, cpu_pe = 0, cpu_pr = 0, cpu_ps = 0;
static void cpu_sample(uint32_t now)
{
    return;
}
/* B1516 — LOVEC RUZOVEHO SUMU. Snimek LCD z B1514 byl cisty ⇒ sum jen problikava. Task (nizka prio)
 * nasnima 40 snimku LCD po ~70 ms; v kazdem po 16-radkovych pasech spocita „ruzove" body
 * (U i V > lokalni prumer pasu o 10+, chroma int8), a nejhorsi snimek si zkopiruje. Zapis v pollu. */
static volatile uint32_t pnk_n = 0, pnk_done = 0, pnk_best = 0, pnk_bestsum = 0, pnk_wr = 0;
/* B1518 — kde pas vznika: RAW (capture 0x4D31A000, 3640 B/r.) r. 1250..1549 = prumer+rozptyl bajtu (64 vzorku),
 * develop A (DEVA_BASE) a B (0x54000000), 3808 B/r., r. 1280..1459 = ruzove body (U,V int8 > 8). */

/* B1521 — BLACK BARS: vystup LCD vetve je ~287 r., Canon ho vystredi, ale horni/dolni pas display bufferu
 * nikdo neprepisuje ⇒ zustava stary obraz („VRAM artefakty", Bilal je taky cisti). Po vstupu do 1x3
 * (a znovu po 1 a 3 s) vyplnit radky mimo obraz ve vsech 4 display bufferech cernou (UYVY, chroma int8 0). */
static int bars_on_cfg = 1;   /* PL37: test T2 (menu) */
#define BARS_ON bars_on_cfg   /* B1527: HW desqueeze (B1526) zije ⇒ cerne pruhy = vynulovat radky mimo obraz ve 4 display bufferech */
static volatile uint32_t bars_since = 0, bars_step = 0;   /* bars_n deklarovan u HISTWIN (B1527) */
static volatile uint32_t bars_t0 = 0, bars_dur = 0;   /* FX51: kdy a jak dlouho CPU mazalo pruhy (hlidac zviseni Shreku) */
static void bars_fill(void)
{
    uint32_t t_in = (uint32_t)get_ms_clock();
    static const uint32_t db[4] = { 0x47000000u, 0x470AF000u, 0x4715E000u, 0x4B546800u };
    uint32_t out = HW_OUT;      /* radky obrazu (B1524 DSQ_DIV) */
    uint32_t top = (480u - out) / 2u, bot = top + out;
    for (int k = 0; k < 4; k++) {
        volatile uint32_t *p = (volatile uint32_t *)db[k];
        for (uint32_t y = 0; y < 480u; y++) {
            if (y >= top && y < bot) continue;
            for (uint32_t x = 0; x < 360u; x++) p[y * 360u + x] = 0x00000000u;   /* U Y V Y = 0 */
        }
    }
    bars_n++;
    bars_t0 = t_in | 1u; bars_dur = (uint32_t)get_ms_clock() - t_in;
}
/* PL40: pruhy mazat EDMAC kopii z cerne plochy (rychle) a po kazde zmene (start/reinit LV, zavreni menu, konec prehravace)
 * hned 1,5 s kazdych 50 ms — jinak po reinitu ~0,3–2 s problikl v pruzich obsah od Canonu. */
void *edmac_copy_rectangle_adv(void *dst, void *src, int src_width, int src_x, int src_y, int dst_width, int dst_x, int dst_y, int w, int h);
static uint8_t *bars_blk = 0; static volatile uint32_t bars_burst_until = 0, bars_dma_n = 0;
static volatile uint32_t bars_bi = 0;
static void bars_burst(uint32_t now) { bars_bi = 0; bars_burst_until = (now ? now : 1u) + 1500u; }
static void bars_fill_fast(void)
{
    bars_fill(); return;
}
static void bars_tick(uint32_t now)
{
    if (!lvfix_on) return;   /* LVFIX3 prepinac */
    if (!BARS_ON || !pset_armed) return;
    if (!is13_cache) { bars_since = 0; bars_step = 0; return; }
    {   static int pm = 0; int ms = gui_menu_shown(); if (pm && !ms) bars_burst(now); pm = ms;   /* zavreni menu */
        static const uint16_t bt[5] = { 0, 150, 400, 800, 1400 };   /* PL41: davka CPU mazani 5× (ne kazdych 50 ms) */
        if (bars_burst_until && (int32_t)(bars_burst_until - now) > 0) {
            uint32_t t0 = bars_burst_until - 1500u, el = now - t0;
            if (!ms && bars_bi < 5u && el >= bt[bars_bi]) { bars_bi++; bars_fill_fast(); }
            return; }
        bars_burst_until = 0; }
    if (!bars_since) { bars_since = now ? now : 1; bars_burst(now); return; }   /* start / reinit ⇒ hned davka */
    uint32_t dt = now - bars_since;
    if ((bars_step == 0 && dt > 300u) || (bars_step == 1 && dt > 1000u) || (bars_step == 2 && dt > 3000u)) { bars_fill_fast(); bars_step++; }
    else if (bars_step >= 3 && dt > 3000u + 2000u * (bars_step - 2u)) { bars_fill_fast(); bars_step++; }   /* B1527: pak kazde 2 s */
}
/* PL51 (R170) — RAMECEK ZAZNAMU pro 1x3 s pomerem 24p (6804 0x093A011B). FIRE ukazuje celou sirku readoutu (2080 px),
 * crop_rec zaznamenava jen RAW sloupce skip_left..2080-skip_right (16:9: 426..1798, 2.39/2.35: 206..2018). Bocni pas
 * v obraze Canon prepisuje kazdy snimek ⇒ maska do BMP vrstvy (ne YUV jako bars_fill), obnova po 500 ms.
 * Prevod RAW sloupec → LCD x: develop 1904 px (IN-B 1948 − 44) → LCD ÷2·3/4 = 714 px. Pocatek RAW_X0 = 154
 * (146 OB + 8) je NOMINALNI, NEOVERENY — overit hranou predmetu v obraze vs. zaznam. */
static volatile int bs_active;
#define MSK_RAW_X0  154
#define MSK_LCD_X0  3
#define MSK_TOP     ((int)(480u - HW_OUT) / 2)   /* 98 */
#define MSK_H       ((int)HW_OUT)                /* 283 */
static int msk_drawn = 0, msk_l = 0, msk_r = 720;
/* RL1 (08.10., user: cary hranice zaznamu v 16:9): pri orezu 16:9 (te2_geo 3: develop sloupce 238..1678 → LCD ÷2 = 720 px) se zaznamenava
 * jen RAW active_area (16:9 426..1798) ⇒ LCD x = (RAW − MSK_RAW_X0 − 238) / 2 ≈ 17 a 703 (FX34: „+40 px raw na kazde strane“ ⇒ ±20 px).
 * Svisle cary pres vysku obrazu (lcd_out), cerna + bila 1 px (viditelne na svetlem i tmavem), BMP, obnova 500 ms; menu Movie prepinac. */
static CONFIG_INT("lvfix.reclines", rl_on, 1);
#define RL_CROP_X0 238
static int rl_drawn = 0, rl_l = 0, rl_r = 0, rl_top = 0, rl_h = 0;
static void rl_erase(void)
{
    if (!rl_drawn) return;
    bmp_fill(COLOR_EMPTY, rl_l - 1, rl_top, 2, rl_h); bmp_fill(COLOR_EMPTY, rl_r - 1, rl_top, 2, rl_h);
    rl_drawn = 0;
}
static void rl_tick(uint32_t now)
{
    static uint32_t last = 0;
    int want = rl_on && !fit169 && lvfix_on && pset_armed && lv && lv_dispsize == 1 && !ps.on && !bs_active && eeko_crop_on && te2_geo == 3 && lcd_out;   /* FX62: pri Fit zaznam = cely obraz ⇒ bez car */
    if (gui_menu_shown()) { rl_drawn = 0; return; }   /* menu si BMP prekresli samo */
    if (!want) { rl_erase(); return; }
    if (rl_drawn && now - last < 500u) return;
    last = now;
    int sl = raw_info.active_area.x1, sx2 = raw_info.active_area.x2;
    if (sl < 100 || sl > 900 || sx2 < 1200 || sx2 > 2080 || sx2 <= sl) return;   /* raw_info jeste neplatne */
    int l = (sl - MSK_RAW_X0 - RL_CROP_X0) / 2, r = (sx2 - MSK_RAW_X0 - RL_CROP_X0) / 2;
    int h = (int)lcd_out, top = (480 - h) / 2;
    if (l < 1 || r > 719 || r <= l) return;
    if (rl_drawn && (l != rl_l || r != rl_r || top != rl_top)) rl_erase();
    rl_l = l; rl_r = r; rl_top = top; rl_h = h;
    bmp_fill(COLOR_BLACK, l - 1, top, 1, h); bmp_fill(COLOR_WHITE, l, top, 1, h);       /* vlevo: cerna venku, bila uvnitr */
    bmp_fill(COLOR_WHITE, r - 1, top, 1, h); bmp_fill(COLOR_BLACK, r, top, 1, h);       /* vpravo: bila uvnitr, cerna venku */
    rl_drawn = 1;
}
static void mask_tick(uint32_t now)
{
    static uint32_t last = 0;
    rl_tick(now);   /* RL1 */
    int want = lvfix_on && pset_armed && lv && lv_dispsize == 1 && !ps.on && !bs_active
            && (uint32_t)shamem_read(0xC0F06804u) == LM->r6804[1]   /* MD2: readout s pomerem (0x093A011B) */
            && te2_geo != 3;   /* FX7: pri orezu 16:9 obraz pres celou sirku ⇒ bez masky */
    if (gui_menu_shown()) { msk_drawn = 0; return; }   /* menu si BMP prekresli samo */
    if (!want) { if (msk_drawn) { bmp_fill(COLOR_EMPTY, 0, MSK_TOP, msk_l, MSK_H); bmp_fill(COLOR_EMPTY, msk_r, MSK_TOP, 720 - msk_r, MSK_H); msk_drawn = 0; } return; }
    if (msk_drawn && now - last < 500u) return;
    last = now;
    /* zaznamove sloupce = raw_info.active_area (raw.c je bere z crop_rec calc_skip_offsets) — 16:9 426..1798 */
    int sl = raw_info.active_area.x1, sx2 = raw_info.active_area.x2;
    if (sl < 100 || sl > 900 || sx2 < 1200 || sx2 > 2080 || sx2 <= sl) return;   /* raw_info jeste neplatne */
    int l = (sl - MSK_RAW_X0) * 714 / 1904 + MSK_LCD_X0, r = (sx2 - MSK_RAW_X0) * 714 / 1904 + MSK_LCD_X0;
    if (l < 0) l = 0;
    if (r > 720) r = 720;
    if (msk_drawn && (l != msk_l || r != msk_r)) { bmp_fill(COLOR_EMPTY, 0, MSK_TOP, 720, MSK_H); }
    msk_l = l; msk_r = r;
    if (l > 0) bmp_fill(COLOR_BLACK, 0, MSK_TOP, l, MSK_H);
    if (r < 720) bmp_fill(COLOR_BLACK, r, MSK_TOP, 720 - r, MSK_H);
    msk_drawn = 1;
}
static void hm_lv_step(uint32_t now);   /* CL3: hlidac zamrznuti nahledu (definice u hm_step) */
/* FX68 (09.10., dioda po vypnuti s FX67_PB3_T01): po vypinaci rl_task zapsala jen hlavicku FIOGRD — chybi FX40 (34/34 drivejsich
 * vypnuti ho melo +0,2–0,3 s) i stavove radky (2×/s) ⇒ rl_task uvizla do 0,3 s. KDE: rl_task si znaci krok smycky (rl_ph + cas, RLPH);
 * ctl_task (50 ms, vyssi priorita) po vypinaci: fotak zije >= 4 s (normalni vypnuti konci do ~2 s) a rl_task stoji v kroku >= 1,5 s
 * ⇒ ML/LOGS/VYPHANG.TXT (1× a za 5 s jeste 1×): krok, doba, shutreq, lv, fio_ok, beh ctl + vsechny ulohy (stav, cekani, priorita).
 * Pri normalnim vypnuti se nezapise nic. Chovani beze zmeny. */
static volatile uint32_t rl_ph = 0, rl_ph_t = 0, rl_ph_n = 0;
#define RLPH(n) do { rl_ph = (n); rl_ph_t = (uint32_t)get_ms_clock(); rl_ph_n++; } while (0)
static uint32_t fg_win_t_fx68(void); static void fg_self_fx68(uint32_t v);   /* FX68: hlidac karty je v souboru az za ctl_task */
static void vh_step(uint32_t now)
{
    static int nw = 0; static uint32_t lw = 0;
    if (!fx_cg_window) return;   /* FX99: po vypinaci zadne skenovani uloh (pri pomale ceste s cistenim muze fotak ve 4 s jeste vypinat) */
    uint32_t w = fg_win_t_fx68();
    if (!w || nw >= 2 || now - w < 4000u || !rl_ph_t || now - rl_ph_t < 1500u || (lw && now - lw < 5000u)) return;
    lw = now; nw++;
    static char b[3072]; int n = snprintf(b, sizeof(b), "=== %s FX68 VISICI VYPNUTI #%d t=%d | od vypinace %d ms | rl_task krok %d stoji %d ms (kroku celkem %d) | shutreq %d lv %d fio_ok %d | ctl smycek %d\n"
        "kroky: 0 msleep, 1 fg_step, 2 dbg_osd, 3 flicker, 4 bootdly, 5 heapwatch, 6 bootscr, 7 hm, 8 hd_log, 9 m0, 10 ser, 11 klient tick (lvplay/lvtest), 12 m15, 13 wd, 14 REC log\nulohy (jmeno:stav/cekani/pri):",
        LVFIX_BUILD, nw, (int)now, (int)(now - w), (int)rl_ph, (int)(now - rl_ph_t), (int)rl_ph_n, (int)ml_shutdown_requested, (int)(lv ? 1 : 0), fio_ok(), (int)ctl_loops);
    tattr_t a;
    for (int id = 1; id <= (int)task_max && n < (int)sizeof(b) - 48; id++) {
        if (is_taskid_valid(1, id, &a) != 0) continue;
        n += snprintf(b + n, sizeof(b) - n, " %s:%d/%d/%x", a.name ? a.name : "?", (int)a.state, (int)a.wait_id, (int)a.pri);
    }
    n += snprintf(b + n, sizeof(b) - n, "\n");
    fg_self_fx68(1);   /* vlastni zapis — hlidac karty ho nezapocita */
    char vfn[32]; snprintf(vfn, sizeof(vfn), "ML/LOGS/VYPHANG%d.TXT", nw);   /* FX78: cely soubor (CreateFile), pripojovani na SD dava nuly */
    FILE *f = DBG(DBG_CARDGRD) ? (FIO_CreateFile)(vfn) : 0; if (f) { FIO_WriteFile(f, b, n); FIO_CloseFile(f); }   /* FX77: jen s Card guard */
    fg_self_fx68(0);
}
/* FX79 (10.10., dioda trva i se zdravou SD): OSA VYPNUTI z rl_task (prezije deinit modulu — ctl_task konci na prod_task_stop, proto FX68
 * po deinitu nic nevidi). Kdyz fotak zije >= 6 s po vypinaci: casy vypinac → shutreq → lvfix deinit in/out, stav LV/GUI, ASIF/SoundDev/AudioIC
 * (prehravac AU1 pouziva DAC), SD ovladac, tabulka uloh (stav/cekani). Jen DBG Card guard, cely soubor ML/LOGS/SHUTSEQ.TXT. */
static volatile uint32_t sq_shutreq_t = 0, sq_deinit_in = 0, sq_deinit_out = 0, sq_done = 0;
static uint32_t fg_state(void);
static void sq_step(uint32_t now)
{
    if (ml_shutdown_requested && !sq_shutreq_t) sq_shutreq_t = now | 1u;
    if (!fx_cg_window) return;   /* FX99 */
    uint32_t w = fg_win_t_fx68(); if (!w || sq_done || now - w < 6000u) return;
    sq_done = 1;
    uint32_t rlph = rl_ph, rlst = now - rl_ph_t, rlpn = rl_ph_n;   /* FX80: kde stoji rl_task (FX68 kroky) */
    uint32_t d = MEM(0x39960u + 4u); if (!(d >= 0x1000u && d < 0x40000000u && !(d & 3u))) d = 0;
    static char b[2048];
    int n = snprintf(b, sizeof(b), "=== %s FX79 OSA VYPNUTI t=%d | vypinac t=%d (ev %d) | shutreq t=%d | lvfix deinit in %d out %d | rl_task krok %d stoji %d ms (kroku %d) | lv %d pau %d rec %d gui %x | stav %x (1 lv 2 pau 4 r13 8 r14 10 c13 20 c14 40 ch4 80 shutreq) | ch5 %x mask %x mi %x/%x orez %d | SD dev %x 50=%x 4c=%x | ASIF init %x cb %x st %x | SoundDev started %x | AudioIC init %x | prod_task_stop %d\nulohy (jmeno:stav/cekani/pri):",
        LVFIX_BUILD, (int)now, (int)w, (int)fx_pwr_ev, (int)sq_shutreq_t, (int)sq_deinit_in, (int)sq_deinit_out, (int)rlph, (int)rlst, (int)rlpn, lv ? 1 : 0, LV_PAUSED ? 1 : 0, RECORDING ? 1 : 0, (unsigned)MEM(0x26574u), (unsigned)fg_state(),
        (unsigned)MEM(0xC0F04508u), (unsigned)MEM(0x01E80548u | 0x40000000u), (unsigned)MEM((0x01E8053Cu + 0x10u) | 0x40000000u), (unsigned)MEM((0x01E8053Cu + 0x14u) | 0x40000000u), (int)eeko_crop_on,
        (unsigned)d, d ? (unsigned)MEM(d + 0x50u) : 0, d ? (unsigned)MEM(d + 0x4Cu) : 0, (unsigned)MEM(0x24404u + 4u), (unsigned)MEM(0x24404u + 8u), (unsigned)MEM(0x24404u + 0xCu),
        (unsigned)MEM(0x24460u + 0xCu), (unsigned)MEM(0x24988u + 0xCu), (int)prod_task_stop);
    tattr_t a;
    for (int id = 1; id <= (int)task_max && n < (int)sizeof(b) - 48; id++) {
        if (is_taskid_valid(1, id, &a) != 0) continue;
        n += snprintf(b + n, sizeof(b) - n, " %s:%d/%d/%x", a.name ? a.name : "?", (int)a.state, (int)a.wait_id, (int)a.pri);
    }
    n += snprintf(b + n, sizeof(b) - n, "\n");
    fg_self_fx68(1);
    FILE *f = DBG(DBG_CARDGRD) ? (FIO_CreateFile)("ML/LOGS/SHUTSEQ.TXT") : 0; if (f) { FIO_WriteFile(f, b, n); FIO_CloseFile(f); }
    fg_self_fx68(0);
}
static void pq_led_patch_fx86(void);   /* FX86 (definice nize) */
static void ctl_task(void *unused)
{
    (void)unused;
    uint32_t since = 0, last_flush = 0;
    while (!prod_task_stop || (fx_pwr_ev && !sq_done)) {   /* FX80: po deinitu (vypinani) jen osa vypnuti — rl_task se po shutreq zastavi (FIOGRD konci u 1,7 s) */
        uint32_t now = (uint32_t)get_ms_clock();
        /* FX87: FX86 patch LED jadra po SHUT_REQ vypnut (viz pp_tick) */
        if (prod_task_stop) { sq_step(now); msleep(50); continue; }
        /* FX100 (11.10.): od vypinace (89 LOCK_OFF / 91 OPEN_SLOT_COVER / 95 START_AS_CHECK) ctl_task JEN SPI — driv az do SHUT_REQ (~2,2 s)
         * psal do HW/Canon RAM (hist_win_tick, bars_tick, mask_tick, lvfix_off/native_tick, hm_lv_step) prave kdyz Canon zastavuje LV
         * a zhasina displej. Mereni dne: cim vic nase cinnost po vypinaci, tim jistejsi dioda (Card guard okno 18/18, jen hacky 0/3). */
        if (fx_pwr_ev) { msleep(50); continue; }
        sq_step(now);   /* FX81: i bez deinitu (shutreq nemusi nikdy prijit) */
        ctl_loops++;
        if (lv && IS13V((uint32_t)shamem_read(0xC0F06804u))) {
            if (!since) since = now ? now : 1;
            if (!ctl_since_first) ctl_since_first = since;
        } else since = 0;
        lvfix_off_tick();   /* LVFIX3 */
        lvfix_native_tick(now);   /* PL52 */
        if (lv && !fx_pwr_ev) ctl_apply(now, since);   /* B1459: i mimo 1x3 (tabulka + armovani); FX90: po vypinaci nic nearmovat */
        tl_sample(now);
        cpu_sample(now);   /* B1486 */
        is13_cache = lv && IS13V((uint32_t)shamem_read(0xC0F06804u));   /* B1508 */
        if (is13_cache) { dsq_gate_sample(); ek_sample(); }   /* B1523/B1525 */
        if (lv) hist_win_tick(pset_armed ? 1 : 0);   /* B1526 */
        bars_tick(now);   /* B1521 */
        mask_tick(now);   /* PL51 */
        hm_lv_step(now);  /* CL3 */
        vh_step(now);     /* FX68 */
        (void)last_flush;   /* B1458: FIO JEN z pollu — B1457 task ustal v 7,8 s (nejspis FIO) */
        msleep(50);
    }
}

/* B1480 — PROFILER EDMAC ukazatelu (ciste cteni, nic nepise).
 * Otazka: jede develop v 1x3 BEZ PRESTAVKY (strop vykonu), nebo STOJI a ceka
 * (planovani ⇒ opravitelne)? Kazdych ~100 us cte aktualni ukazatel (MEM base+8)
 * 8 kanalu + us cas. A = 3x3 (2 s po startu LV), B = 1x3 (5 s po 1. vstupu).
 * Soubory 024_PROFA.bin / 024_PROFB.bin (9 slov na vzorek) zapisuje POLL. */
static volatile uint32_t epf_state[2] = {0, 0};   /* 0 ceka, 1 hotovo (k zapisu), 2 zapsano */
static volatile uint32_t epf_n[2] = {0, 0}, epf_us[2] = {0, 0};

/* MOD47: user 27.09. vyslovne chce tlacitko ⇒ JEDNORAZOVY zapis citacu na klik (mimo REC).
 * Vyjimka z [[feedback_zadne_logy_na_kartu]]: zadny prubezny log, zadny zapis pri vypinani. */
static int zap_last = -1;
/* MOD48: snimek konzole ML (21x80 kruh) bez hooku — console_buffer/index z literalu console_puts (overeno MOD17/26) */
extern void console_puts(const char *str);
extern const char *get_assert_msg(void);
#define CS_W 80u
#define CS_H 21u
static uint32_t cs_buf = 0, cs_idx = 0;
static uint32_t cs_lit(uint32_t f, uint32_t i)
{
    uint32_t ins = MEM(f + 4u * i);
    if ((ins & 0x0F7F0000u) != 0x051F0000u) return 0;
    uint32_t off = ins & 0xFFFu, la = (ins & 0x00800000u) ? f + 4u * i + 8u + off : f + 4u * i + 8u - off;
    uint32_t a = MEM(la);
    return (a < 0x40000u || a > 0x200000u || (a & 3u)) ? 0 : a;
}
static void cs_find(void)
{
    if (cs_buf && cs_idx) return;
    uint32_t f = (uint32_t)&console_puts;
    for (uint32_t i = 0; i < 400u && !cs_buf; i++) {
        uint32_t a = cs_lit(f, i); if (!a) continue;
        uint32_t pr = 0;
        for (uint32_t k = 0; k < CS_W * CS_H; k++) { uint8_t c = *(volatile uint8_t *)(a + k); if (c >= 0x20u && c < 0x7Fu) pr++; }
        if (pr == CS_W * CS_H) cs_buf = a;
    }
    if (!cs_buf) return;
    for (uint32_t i = 0; i < 400u; i++) {
        uint32_t a = cs_lit(f, i); if (!a || a == cs_buf) continue;
        uint32_t v = MEM(a);
        if (v >= 2u && v < CS_W * CS_H) { cs_idx = a; return; }
    }
}
static void cs_write(FILE *f)
{
    cs_find();
    char h[96]; int hn;
    if (!cs_buf || !cs_idx) { hn = snprintf(h, sizeof(h), "\n=== KONZOLE: nenalezena (buf %x idx %x) ===\n", (unsigned)cs_buf, (unsigned)cs_idx); FIO_WriteFile(f, h, hn); return; }
    hn = snprintf(h, sizeof(h), "\n=== KONZOLE ML (posl. %d radku, nejstarsi nahore) ===\n", (int)CS_H);
    FIO_WriteFile(f, h, hn);
    const volatile char *cb = (const volatile char *)cs_buf;
    uint32_t row = (MEM(cs_idx) % (CS_W * CS_H)) / CS_W;
    for (uint32_t r = 1; r <= CS_H; r++) {
        uint32_t rr = (row + r) % CS_H, e = CS_W; char t[CS_W + 2];
        while (e > 0 && cb[rr * CS_W + e - 1u] == ' ') e--;
        if (!e) continue;
        for (uint32_t k = 0; k < e; k++) t[k] = cb[rr * CS_W + k];
        t[e] = '\n'; FIO_WriteFile(f, t, e + 1u);
    }
}
/* CON1 (17.10., user: „na displeji vyskocil log … uloz ho hned po zapnuti / moznost zapnout ukladani, pred vypnutim neukladat“):
 * snimek konzole ML (cs_write, MOD48) do ML/LOGS/CONSOLE.TXT — kdyz konzole vyskoci (console_visible 0→1) za 1,5 s (text dopsany)
 * a 1× 20 s po startu, pokud v ni neco je. Max 4 za zapnuti. Jen z rl_task (ten po vypinaci spi), pres fio_append (fio_ok: po vypinaci /
 * za REC / PREPARING nic, snimek se jen odlozi). Movie → „Console log to card“ OFF = nic. Jen cteni RAM jadra (adresy z literalu, MOD48). */
static CONFIG_INT("lvfix.conlog", con_on, 1);
extern int console_visible;
static uint32_t con_n = 0, con_tv = 0, con_vis0 = 0, con_boot = 0, con_fail = 0;
static int con_has_text(void)
{
    cs_find(); if (!cs_buf) return 0;
    const volatile char *cb = (const volatile char *)cs_buf;
    for (uint32_t k = 0; k < CS_W * CS_H; k++) if (cb[k] != ' ') return 1;
    return 0;
}
static int con_save(uint32_t now, const char *why)
{
    FILE *f = FIO_CreateFileOrAppend("ML/LOGS/CONSOLE.TXT"); if (!f) return 0;
    char h[160]; int hn = snprintf(h, sizeof(h), "\nt=%d CON1 konzole #%d (%s): %s | visible %d | buf %x idx %x\n",
                                   (int)now, (int)con_n + 1, LVFIX_BUILD, why, console_visible, (unsigned)cs_buf, (unsigned)cs_idx);
    if (hn > (int)sizeof(h) - 1) hn = (int)sizeof(h) - 1;
    FIO_WriteFile(f, h, hn); cs_write(f); FIO_CloseFile(f);
    con_n++; return 1;
}
static void con_step(uint32_t now)   /* rl_task, 10×/s */
{
    if (!con_on || con_n >= 4u || con_fail >= 5u || RECORDING) return;   /* za REC nic (cekajici snimek zustane) */
    int v = console_visible ? 1 : 0;
    if (v && !con_vis0) con_tv = now ? now : 1u;
    con_vis0 = v;
    int k = (con_tv && now - con_tv >= 1500u) ? 1 : (!con_boot && now >= 20000u) ? 2 : 0;
    if (k == 2 && !con_has_text()) { con_boot = 1; return; }
    if (!k || !fio_ok()) return;
    if (!con_save(now, k == 1 ? "konzole vyskocila" : "20 s po startu")) { con_fail++; return; }
    if (k == 1) con_tv = 0; else con_boot = 1;
}
static MENU_SELECT_FUNC(lvfix_zapis)
{
    char fn[32]; uint32_t sz; int i;
    if (!RECORDING) { ply_n = 0; ply_arm = 1; }   /* PLAY1: po stisku 6 zprav developu ⇒ LVPnn.TXT */
    for (i = 0; i < 100; i++) { snprintf(fn, sizeof(fn), "ML/LOGS/LVF%02d.TXT", i); if (FIO_GetFileSize(fn, &sz) != 0) break; }
    if (i >= 100) { NotifyBox(3000, "LVF00..99 plne - smaz ML/LOGS/LVF*"); return; }
    FILE *f = FIO_CreateFile(fn);
    if (!f) { NotifyBox(3000, "Zapis selhal"); return; }
    char b[512];
    int n = snprintf(b, sizeof(b),
        "PLAY6 %s t=%d ms E2[ret %d arm %d stav %d kick %d rd %d] wd %d (pozdni/s %d max %d, duvod %d reg %x, naucen %d maska %x) dev/s cele %d cast %d vypadek %d jine %d radku %d test %d varovani_REC %d\nfix=%d arb=%d E0C=%x arb_sub=%d arb_seen=%d\n"
        "stop_listu=%d cekano=%d max_us=%d to=%d br=%d\n"
        "start_listu=%d zh=%d stop_start_max_us=%d mezera_max_us=%d\n",
        fn, (int)get_ms_clock(), e2_ret, (int)e2_arm, (int)e2_state, (int)e2_kick, (int)e2_rd_n, (int)wd_n, (int)wd_fps, (int)wd_late_max, (int)wd_why, (unsigned)wd_why_reg, (int)wd_have, (unsigned)wd_mask, (int)dv_s_full, (int)dv_s_part, (int)dv_s_drop, (int)dv_s_other, (int)dv_lastrows, (int)wd_test_n, (int)wd_warn_n, (int)lvfix_on, (int)lvfix_arb, (unsigned)shamem_read(0xC0F30E0Cu), (int)arb_sub, (int)arb_seen,
        (int)sw_n, (int)sw_w, (int)sw_max, (int)sw_to, (int)sw_low,
        (int)hd_n, (int)hd_skip, (int)hd_max, (int)hd_gapmax);
    FIO_WriteFile(f, b, n);
    const char *am = get_assert_msg();
    if (am && am[0]) { FIO_WriteFile(f, "\n=== POSLEDNI ASSERT ===\n", 25); FIO_WriteFile(f, (void *)am, strlen(am)); }
    else FIO_WriteFile(f, "\n=== POSLEDNI ASSERT: zadny ===\n", 32);
    cs_write(f);
    FIO_CloseFile(f);
    zap_last = i;
    NotifyBox(3000, "Zapsano %s", fn);
}
/* MOD49: user 27.09. — pri startu REC automaticky 15 s zaznamu (historie konzole ML + citace kazdou 1 s),
 * pak jeden zapis ML/LOGS/LVRnn.TXT + hlaska „stahovani logu dokonceno“. Nic za behu nezapisuje. */
#define RL_HIST 32768u
#define RL_MS   15000u
#define RL_NS   20
static char rl_hist[RL_HIST]; static uint32_t rl_hn = 0, rl_lastrow = 0xFFFFFFFFu;
static uint32_t rl_s[RL_NS][9]; static int rl_ns = 0;
static volatile int rl_state = 0, rl_last = -1;   /* 0 ceka, 1 zaznamenava */
static void rl_add(const volatile char *row)
{
    uint32_t e = CS_W;
    while (e > 0 && row[e - 1u] == ' ') e--;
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
/* ═══ MOD53 — BEHEM REC VYRADIT CANON FLICKER (ch4) ═══════════════════════════════════════
 * MOD52: 71/71 timeoutu RAW = snimek pred Canon flicker snimkem; Flicker_StartPath (ff33bef0, tabulka Cartridge
 * +4) dela SetEDmac(4, flickerbuf)+StartEDmac(4) + C0F08B50=1 — ch4 je ale ML RAW slurp. Cartridge_Start ff181160
 * vola `(*(MEM(0x263b4+0x18)+4))()`; LVx1 tabulka ROM 0xFF93F198 (0x98 B). Canon sam v ostatnich modech ma na +4
 * stub 0xFF33BB88 (mov r0,#1; bx lr) ⇒ pri REC ukazatel na RAM kopii s timto stubem; StopPath (+8) zustava.
 * Po REC obnovit. Plati jen kdyz ukazatel = presne LVx1 tabulka. */
#define FLK_PTR   (0x000263B4u + 0x18u)
#define FLK_NOP   0xFF33BB88u
static uint32_t flk_tab[0x98 / 4];
static volatile uint32_t flk_n = 0, flk_rest = 0, flk_cur = 0, flk_cur4 = 0, flk_orig = 0;
static void flk_apply(void)
{
    volatile uint32_t *pp = (volatile uint32_t *)FLK_PTR;
    uint32_t cur = *pp;
    flk_cur = cur;                                  /* MOD54: co tam za REC skutecne je (MOD53: LVX1 presne nesedelo, 0/0) */
    if (cur == (uint32_t)flk_tab || !cur || (cur & 3u)) return;
    flk_cur4 = MEM(cur + 4u);
    if (flk_cur4 != 0xFF33BEF0u) return;            /* +4 musi byt Flicker_StartPath, jinak nic */
    for (int i = 0; i < 0x98 / 4; i++) flk_tab[i] = MEM(cur + 4u * i);
    flk_tab[1] = FLK_NOP;
    flk_orig = cur;
    *pp = (uint32_t)flk_tab; flk_n++;
}
static void flk_restore(void)
{
    volatile uint32_t *pp = (volatile uint32_t *)FLK_PTR;
    if (*pp == (uint32_t)flk_tab && flk_orig) { *pp = flk_orig; flk_rest++; }
}
/* MOD63: rozdily citacu za REC log (co se substituuje KAZDY snimek, kolik volani ma ktery hook) */
#define CS_NV 27
static uint32_t cs0[CS_NV + 14], ps0[PSET_N];
static uint32_t cs_sum(volatile uint32_t *a, int n) { uint32_t t = 0; for (int i = 0; i < n; i++) t += a[i]; return t; }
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
                 fn, (int)t0, (int)rs_sk, (int)sw_early, (int)rc_skip, (int)rc_used, (int)rc_fast, (int)rc_relearn, (int)sk_n, (int)sk_n0, (int)sk_n4, (unsigned)sk_fn, (int)flk_n, (int)flk_rest, (unsigned)flk_cur, (unsigned)flk_cur4, (unsigned)flk_orig, (int)sw_ab, (int)sw_abf, (int)lvfix_on, (int)lvfix_arb, (unsigned)cs_buf, (unsigned)cs_idx, cs_idx ? (int)MEM(cs_idx) : -1, (int)fio_blk, (int)fio_blk_rec, lvr_tall, (int)task_max, lvr_tml);
    rl_app(b, n);
    n = snprintf(b, sizeof(b), "FX76 PAMET pri REC: malloc %d, AllocateMemory %d\n", GetFreeMemForMalloc(), GetFreeMemForAllocateMemory());   /* 10.10.: SD „File create error / Write error“ po FX74/75 (+17 kB) — halda? */
    rl_app(b, n);
    n = snprintf(b, sizeof(b), "BPP1 RAW hloubka: roztec ch4 klipu %d (posledni %d, SetEDmac(4) %d) => %d b | ld_ok %d\n", (int)sw_p4clip, (int)sw_pitch4, (int)sw_p4n,
                 (int)(sw_p4clip * 8u / 2080u), (int)lvfix_ld_ok);
    rl_app(b, n);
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
    for (uint32_t c = 0; rg && c < RG_CAP && c < rg_used; c++) {   /* MOD59 */
        rg_t *x = &rg[c];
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
        char q[200]; uint32_t d[12], nf = fr_n ? fr_n : 1u; for (int k = 0; k < 12; k++) d[k] = sio1[k] - sio0[k];
        int m = snprintf(q, sizeof(q), "\n=== SIO (PL72/CM7) ok %d ver %d snimku %d | ADTG volani/sn %d slov/sn %d shodnych %d zmenenych %d us/sn %d | CMOS volani/sn %d slov/sn %d shodnych %d zmenenych %d us/sn %d | 1. zmena klic %x ===\n",
            (int)sio_ok, (int)sio1[11], (int)nf, (int)(d[0] / nf), (int)(d[1] / nf), (int)d[2], (int)d[3], (int)(d[4] / nf), (int)(d[5] / nf), (int)(d[6] / nf), (int)d[7], (int)d[8], (int)(d[9] / nf), (unsigned)sio1[10]);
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
    rl_last = i;
    beep();
    NotifyBox(5000, "Stahovani logu dokonceno\n%s", fn);
}
/* ═══ BETA6 — WATCHDOG NAHLEDU (Bilal CheckPreviewRegsValuesAndForce, 5D3 zpusobem) ═════════════════════════
 * Bilal (crop_rec.c:3825): idle 10 Hz porovna ~35 registru nahledu, pri odchylce je PRIMO prepise (EngDrvOutLV). Na 5D3 primy
 * zapis vystupu = EEKO prepocita / rot=0 ⇒ tady HLIDAT (stin nasi sady + fps developu) a OPRAVIT plnym reinitem LV (x5⇒x1,
 * jako crop_rec refresh) ⇒ nase synchronni substituce nastavi sadu koherentne. Bezi v rl_task (nizka priorita), 1×/s,
 * NIC v okne STOP→START. Jen mimo REC/menu, 1x3+FIRE; max 1 oprava / 10 s; hlida jen registry stabilni pri uceni. */
#define WD_ON 1
#define WD_NR 19
static const uint32_t wd_reg[WD_NR] = { 0xC0F37A70u, 0xC0F37B8Cu, 0xC0F37AD0u, 0xC0F2E02Cu, 0xC0F08548u, 0xC0F08B64u, 0xC0F080B0u,
    0xC0F38024u, 0xC0F383DCu, 0xC0F38070u, 0xC0F38080u, 0xC0F38094u, 0xC0F42014u, 0xC0F4204Cu, 0xC0F08B6Cu, 0xC0F2E03Cu,
    0xC0F0713Cu, 0xC0F07150u, 0xC0F08184u };
static uint32_t wd_good[WD_NR]; static volatile uint32_t wd_mask = 0;
static volatile uint32_t wd_have = 0, wd_okrun = 0, wd_badrun = 0, wd_n = 0, wd_last_t = 0, wd_fps = 0, wd_why = 0, wd_why_reg = 0;
void canon_gui_disable_front_buffer(int); void canon_gui_enable_front_buffer(int); void display_off(void); void display_on(void);
static volatile int fb_by_bounce = 0; static volatile uint32_t fb_bounce_until = 0;   /* PL42: pri reinitu skryt Canon ikonu zoomu */
static volatile uint32_t lb_ph = 0, lb_n = 0;   /* CL3: faze lv_bounce (0 = mimo), pocet dokoncenych */
static int lv_bounce(void)
{
    if (!PL_HW_ON || RECORDING || !lv || LV_PAUSED || lv_dispsize != 1 || gui_menu_shown()) return 0;   /* PL87: i reinit po prehravani v nativu */
    if (!fb_by_bounce) { canon_gui_disable_front_buffer(0); fb_by_bounce = 1; }
    fb_bounce_until = (uint32_t)get_ms_clock() + 1300u;
    lb_ph = 1; gui_uilock(UILOCK_EVERYTHING);
    lb_ph = 2; int z = 5; prop_request_change_wait(PROP_LV_DISPSIZE, &z, 4, 1000);
    lb_ph = 3; msleep(100);   /* BETA9: bylo 300 */
    lb_ph = 4; z = 1;     prop_request_change_wait(PROP_LV_DISPSIZE, &z, 4, 1000);
    lb_ph = 5; gui_uilock(UILOCK_NONE); lb_ph = 0; lb_n++;
    wd_have = 0; wd_okrun = 0; wd_badrun = 0;   /* po reinitu naucit znovu */
    return 1;
}
/* FX5 (06.10., TODO #8) — DRZET KOHERENCI SADY FIRE. Zamrzy FX4/MD3: ve stinu pri zamrzu NATIVNI 37AD0 (0x5250207, ref 0x9050207),
 * jinde 08184 0x525 (ref 0x905). 37AD0/08B64/08B6C/2E03C Canon pise cestou mimo hacky (B1507) ⇒ x4_force jen pri initu 1x3;
 * 08184 hak nahradi jen v okne initu (init_gate / 1 s po listu 1x3) ⇒ pozdejsi nativni zapis Canonu projde. Jediny nativni clen
 * = nekoherentni sada = zamrz („single-reg = freeze“). ⇒ 5×/s mimo REC: nativni hodnota ve stinu ⇒ vratit FIRE hodnotu (MMIO + stin,
 * stejne jako x4_force / Canon EngDrvOut). Log kazde opravy (max 20) do BOOTFIX. */
#define FX5_ON 1
static volatile uint32_t fx5_n = 0;
static void fx5_step(uint32_t now)
{
    if (!FX5_ON || !lvfix_on || !pset_armed || RECORDING || !lv || LV_PAUSED || ps.on || ser_on || lv_dispsize != 1) return;
    if (!IS13V((uint32_t)shamem_read(0xC0F06804u))) return;
    static const uint32_t rr[4] = { 0xC0F08B64u, 0xC0F37AD0u, 0xC0F08B6Cu, 0xC0F2E03Cu }, nat[4] = { 0x525u, 0x525u, 0x51Eu, 0x51Du };
    uint32_t bad = 0, v84 = (uint32_t)shamem_read(0xC0F08184u);
    for (int k = 0; k < 4; k++) if (((uint32_t)shamem_read(rr[k]) >> 16) == nat[k]) bad |= 1u << k;
    if (v84 == LM->nat->p84) bad |= 16u;
    if (!bad) return;
    uint32_t sb = *(volatile uint32_t *)(0x00029B7Cu + 8u);
    if (!sb) return;
    if (bad & 15u) x4_force();
    if (bad & 16u) { uint32_t t = stair_cur; *(volatile uint32_t *)0xC0F08184u = t; *(volatile uint32_t *)((0xC0F08184u & 0x3FFFFu) | sb) = t; }
    fx5_n++;
    if (fx5_n <= 20u && fio_ok()) {
        FILE *f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT");
        if (f) { char b[160]; int n = snprintf(b, sizeof(b), "t=%d FX5 oprava #%d maska %x (1=08B64 2=37AD0 4=08B6C 8=2E03C 16=08184) 8184 bylo %x | fz %d full/s %d\n",
                                               (int)now, (int)fx5_n, (unsigned)bad, (unsigned)v84, (int)wd_frozen, (int)dv_s_full);
                 FIO_WriteFile(f, b, n); FIO_CloseFile(f); }
    }
}
/* FX7d (06.10., #16) — PASIVNI ZAZNAM LCD vetve EEKO pri orezu (FX7c porad stoji, histogram okno nebylo jedinou pricinou).
 * 1×/s (max 40 r.) do ML/LOGS/FX7D.TXT: maska cekajicich bitu 0x01E80548 (1 vstup, 8 ch5 LCD, 0x80 histogram, 0x10/0x90 platno, 6/0x60),
 * vystupni rozmer retezce 0x1E81F74 (6 slov), stav 0x1E8053C (+0x10 mi1, +0x14 mi2, +0x28 hotove kroky, +0x90), ch5 C0F04500..14,
 * histogram C0F16080..8C. Necachovany alias 0x4xxxxxxx (EEKO RAM). Jen cteni. */
#define FX7D_ON 0   /* FX10: VYP — prubezny zapis na kartu = dioda po vypnuti + lag (feedback_zadne_logy_na_kartu); data x1/x10 uz mame (logs_archive/2026_10_06_FX9_test) */
static void fx7d_step(uint32_t now)
{
    static uint32_t n = 0, last = 0, row_done = 0;
    if (!FX7D_ON || !lv || n >= 40u || now - last < (n >= 10u ? 5000u : 1000u) || !fio_ok()) return;   /* FX9: po 10 r. jen 1×/5 s */
    last = now;
    FILE *f = FIO_CreateFileOrAppend("ML/LOGS/FX7D.TXT"); if (!f) return;
    static char b[1600]; int m = 0;
    #define U(a) (*(volatile uint32_t *)((a) | 0x40000000u))
    {   static int dumped = 0; int bit = lv_dispsize == 10 ? 2 : lv_dispsize == 1 ? 1 : 0;   /* FX9: aktivni radek te2 (mi1/mi2 ze stavu) + vstup 0x1E81F14 */
        if (bit && !(dumped & bit) && now > 3000u) { dumped |= bit;
            uint32_t mi1 = U(0x01E8053Cu + 0x10u), mi2 = U(0x01E8053Cu + 0x14u), ar = 0x01E4C52Cu + mi1 * 0x488u + mi2 * 0xE8u;
            m += snprintf(b + m, sizeof(b) - m, "FX9 ds %d mi %d/%d radek %x +00..+E4:", (int)lv_dispsize, (int)mi1, (int)mi2, (unsigned)ar);
            for (uint32_t o = 0; o <= 0xE4u; o += 4u) { m += snprintf(b + m, sizeof(b) - m, " %x", (unsigned)U(ar + o)); }
            m += snprintf(b + m, sizeof(b) - m, "\n  vstup 1E81F14:");
            for (uint32_t o = 0; o < 0x18u; o += 4u) { m += snprintf(b + m, sizeof(b) - m, " %x", (unsigned)U(0x01E81F14u + o)); }
            m += snprintf(b + m, sizeof(b) - m, " | 110D8 %x 11928 %x 1192C %x 11930 %x 11934 %x\n", (unsigned)MEM(0xC0F110D8u), (unsigned)MEM(0xC0F11928u),
                          (unsigned)MEM(0xC0F1192Cu), (unsigned)MEM(0xC0F11930u), (unsigned)MEM(0xC0F11934u)); } }
    if (!row_done && te2r_row) { row_done = 1; m += snprintf(b + m, sizeof(b) - m, "te2 radek %x +00..+64:", (unsigned)te2r_row);
        for (uint32_t o = 0; o <= 0x64u; o += 4u) { m += snprintf(b + m, sizeof(b) - m, " %x", (unsigned)U(te2r_row + o)); }
        m += snprintf(b + m, sizeof(b) - m, "\n"); }
    m += snprintf(b + m, sizeof(b) - m, "t=%d geo %d fz %d full %d 6804 %x ds %d | maska %x | out", (int)now, te2_geo, (int)wd_frozen, (int)dv_s_full,
                  (unsigned)shamem_read(0xC0F06804u), (int)lv_dispsize, (unsigned)U(0x01E80548u));
    for (uint32_t o = 0; o < 0x18u; o += 4u) m += snprintf(b + m, sizeof(b) - m, " %x", (unsigned)U(0x01E81F74u + o));
    m += snprintf(b + m, sizeof(b) - m, " | st mi %d/%d +28 %x +90 %x | ch5", (int)U(0x01E8053Cu + 0x10u), (int)U(0x01E8053Cu + 0x14u), (unsigned)U(0x01E8053Cu + 0x28u), (unsigned)U(0x01E8053Cu + 0x90u));
    for (uint32_t a = 0xC0F04500u; a <= 0xC0F04514u; a += 4u) m += snprintf(b + m, sizeof(b) - m, " %x", (unsigned)MEM(a));
    m += snprintf(b + m, sizeof(b) - m, " | hist");
    for (uint32_t a = 0xC0F16080u; a <= 0xC0F1608Cu; a += 4u) m += snprintf(b + m, sizeof(b) - m, " %x", (unsigned)MEM(a));
    m += snprintf(b + m, sizeof(b) - m, " | okno %x %x %x %x\n", (unsigned)hw_ctx ? (unsigned)MEM(hw_ctx + 0xA0u) : 0u, hw_ctx ? (unsigned)MEM(hw_ctx + 0xA4u) : 0u,
                  hw_ctx ? (unsigned)MEM(hw_ctx + 0xA8u) : 0u, hw_ctx ? (unsigned)MEM(hw_ctx + 0xACu) : 0u);
    #undef U
    FIO_WriteFile(f, b, m); FIO_CloseFile(f); n++;
}
/* ═══ FX20 (06.10. noc, #16) — EEKO ZAPISOVY TRACER (port v228, crop_rec_id947 05-2026; user pref v247/v228 tracer pro EEKO reverz) ═══
 * Hook = B.W z EEKO_EngDrvOut (0x01E02A00, puvodni slovo 0xF3C04B33) na sablonu v EEKO RAM mezere 0x01E50000 (v172 overeno), ktera
 * zaznamena {addr, val, LR, lv_dispsize, ts} a sama provede puvodni zapis (stin + MMIO). Kruh ET_N udalosti. v257 substituce VYP (mode 0).
 * Faze: B = x1 s orezovym patchem od zapisu patche; C = x1 po pojistce (bez patche, reference); A = vstup do x10 (Canon nativni orez).
 * Kazda faze ⇒ souhrn unikatnich C0Fxxxxx registru (prvni/posledni hodnota, pocet, LR) ⇒ 1× ML/LOGS/ETR_x.TXT (jen kdyz LV bezi, ne pri vypinani). */
#define FX20_ON 0   /* FX31: tracer VYP (FX30 s tracerem NEzamrzl ⇒ test: je zasek FX26 casovanim/.bss?). FX30: tracer ZAP s dynamickou pameti. FX21: tracer VYP (data mame; s nim dioda po vypnuti — hacek zustava v EEKO; nazvy souboru %c v ML snprintf nefunguje) */
/* FX30 (06.10. noc): tracer s DYNAMICKOU pameti (pravidlo feedback_zadna_velka_staticka_pole_v_modulu — FX20 static 327 kB ⇒ dioda).
 * Buffer fio_malloc az pri 1. fazi, hacek instalovan az tehdy; po posledni fazi / pri vypinani hacek pryc (puvodni slovo) a buffer uvolnen. */
#define ET_N 16384u
#define ET_HOOK 0x01E50000u
#define ET_TGT  0x01E02A00u
#define ET_ORG  0xF3C04B33u
typedef struct { uint32_t addr, val, caller, mode, ts; } et_evt_t;
static volatile uint8_t et_active = 0; static volatile uint32_t et_count = 0, et_over = 0, et_installed = 0, et_orig = 0;
static uint8_t *et_raw = 0; static volatile et_evt_t *et_evts = 0;   /* et_evts = necachovany alias pro cteni ARM */
static volatile uint32_t et_v257_mode = 0, et_v257_cnt = 0; static volatile uint32_t et_v257_table[24][2];
static const uint8_t et_tmpl[218] = {
0x1f,0xb5,0x4c,0xf6,0xef,0x52,0xca,0xf6,0xab,0x32,0x13,0x78,
    0x00,0x2b,0x2f,0xd0,0x4c,0xf6,0xef,0x52,0xca,0xf6,0xab,0x32,
    0x13,0x68,0x40,0xf2,0x00,0x04,0xc0,0xf2,0x01,0x04,0xa3,0x42,
    0x1c,0xda,0x4c,0xf6,0xef,0x54,0xca,0xf6,0xab,0x34,0x04,0xeb,
    0x03,0x14,0x04,0xeb,0x83,0x04,0x20,0x60,0x61,0x60,0x05,0x9b,
    0xa3,0x60,0x4c,0xf6,0xef,0x53,0xca,0xf6,0xab,0x33,0x1b,0x68,
    0xe3,0x60,0x42,0xf2,0x14,0x03,0xcc,0xf2,0x24,0x03,0x1b,0x68,
    0x23,0x61,0x13,0x68,0x03,0xf1,0x01,0x03,0x13,0x60,0x07,0xe0,
    0x4c,0xf6,0xef,0x52,0xca,0xf6,0xab,0x32,0x13,0x68,0x03,0xf1,
    0x01,0x03,0x13,0x60,0x4c,0xf6,0xef,0x52,0xca,0xf6,0xab,0x32,
    0x14,0x68,0x00,0x2c,0x20,0xd0,0x4c,0xf6,0xef,0x53,0xca,0xf6,
    0xab,0x33,0x1b,0x68,0x01,0x2b,0x19,0xd1,0x01,0x2c,0x01,0xd1,
    0x0a,0x23,0x00,0xe0,0x14,0x23,0x00,0x98,0x4c,0xf6,0xef,0x52,
    0xca,0xf6,0xab,0x32,0x14,0x68,0x84,0x42,0x09,0xd1,0x54,0x68,
    0x01,0x94,0x4c,0xf6,0xef,0x52,0xca,0xf6,0xab,0x32,0x14,0x68,
    0x01,0x34,0x14,0x60,0x02,0xe0,0x08,0x32,0x01,0x3b,0xef,0xd1,
    0xbd,0xe8,0x1f,0x40,0x42,0xf6,0xd0,0x23,0xc0,0xf2,0xe0,0x13,
    0x1b,0x68,0x1b,0x68,0xc0,0xf3,0x12,0x02,0xd1,0x50,0x01,0x60,
    0x70,0x47,
};
static void et_movw(uint8_t *p, uint8_t rd, uint16_t v, int top)
{
    uint32_t imm4 = (v >> 12) & 0xF, i = (v >> 11) & 1, imm3 = (v >> 8) & 7, imm8 = v & 0xFF;
    uint16_t hw1 = (top ? 0xF2C0 : 0xF240) | (i << 10) | imm4, hw2 = (imm3 << 12) | ((uint16_t)rd << 8) | imm8;
    p[0] = hw1 & 0xFF; p[1] = hw1 >> 8; p[2] = hw2 & 0xFF; p[3] = hw2 >> 8;
}
static void et_pair(uint8_t *b, uint32_t off, uint8_t rd, uint32_t a) { et_movw(b + off, rd, (uint16_t)(a & 0xFFFF), 0); et_movw(b + off + 4, rd, (uint16_t)(a >> 16), 1); }
static uint32_t et_bw(uint32_t src, uint32_t tgt)
{
    uint32_t u = (uint32_t)((int32_t)(tgt - (src + 4))), S = (u >> 24) & 1, I1 = (u >> 23) & 1, I2 = (u >> 22) & 1;
    uint32_t J1 = (~(I1 ^ S)) & 1, J2 = (~(I2 ^ S)) & 1;
    uint16_t hw1 = 0xF000 | (S << 10) | ((u >> 12) & 0x3FF), hw2 = 0x9000 | (J1 << 13) | (J2 << 11) | ((u >> 1) & 0x7FF);
    return ((uint32_t)hw2 << 16) | hw1;
}
#define ET_U 1024
static uint32_t *et_ua = 0, *et_uf, *et_ul, *et_un, *et_uc; static int et_nu = 0;
static int et_alloc(void)
{
    if (et_raw) return 1;
    et_raw = fio_malloc(ET_N * sizeof(et_evt_t) + 64u);
    et_ua = fio_malloc(ET_U * 5u * 4u);
    if (!et_raw || !et_ua) { if (et_raw) fio_free(et_raw); if (et_ua) fio_free(et_ua); et_raw = 0; et_ua = 0; return 0; }
    et_uf = et_ua + ET_U; et_ul = et_uf + ET_U; et_un = et_ul + ET_U; et_uc = et_un + ET_U;
    et_evts = (volatile et_evt_t *)((uint32_t)et_raw | 0x40000000u);
    return 1;
}
static void et_install(void)
{
    if (!FX20_ON || et_installed || !et_raw) return;
    if (MEM(ET_TGT) != ET_ORG) return;
    uint8_t *h = (uint8_t *)ET_HOOK;
    for (unsigned i = 0; i < sizeof(et_tmpl); i++) h[i] = et_tmpl[i];
    et_pair(h, 0x02, 2, (uint32_t)&et_active);
    et_pair(h, 0x10, 2, (uint32_t)&et_count);
    et_pair(h, 0x1a, 4, ET_N);
    et_pair(h, 0x26, 4, (uint32_t)et_raw & ~0x40000000u);   /* EEKO pise fyzicky (cachovatelna adresa) */
    et_pair(h, 0x3e, 3, (uint32_t)&lv_dispsize);
    et_pair(h, 0x60, 2, (uint32_t)&et_over);
    et_pair(h, 0x70, 2, (uint32_t)&et_v257_mode);
    et_pair(h, 0x7e, 3, (uint32_t)&lv_dispsize);
    et_pair(h, 0x98, 2, (uint32_t)&et_v257_table[0][0]);
    et_pair(h, 0xaa, 2, (uint32_t)&et_v257_cnt);
    et_orig = MEM(ET_TGT);
    MEM(ET_TGT) = et_bw(ET_TGT, ET_HOOK);
    sync_caches();
    et_installed = 1;
}
static volatile uint32_t et_free_t = 0;
static void et_uninstall(uint32_t now)
{
    et_active = 0;
    if (et_installed) { MEM(ET_TGT) = et_orig; sync_caches(); et_installed = 0; }
    if (et_raw && !et_free_t) et_free_t = now ? now : 1u;   /* uvolnit az za chvili (EEKO muze byt prave v hacku) */
}
static volatile int et_phase = 0;   /* 0 nic, 'B'/'C' bezi */
static volatile uint32_t et_t0 = 0, et_done_mask = 0, et_tB = 0;
static void et_start(int ph, uint32_t now)
{
    if (!FX20_ON || (et_done_mask & (1u << (ph - 'A'))) || et_phase || ml_shutdown_requested) return;
    if (!et_alloc()) return;
    et_active = 0; et_count = 0; et_over = 0;
    et_install(); if (!et_installed) return;
    et_phase = ph; et_t0 = now ? now : 1u; et_active = 1;
}
static void et_stop(uint32_t now)
{
    et_active = 0;
    int ph = et_phase; et_phase = 0; if (!ph) return;
    et_done_mask |= 1u << (ph - 'A');
    uint32_t n = et_count; if (n > ET_N) n = ET_N;
    et_nu = 0;
    for (uint32_t i = 0; i < n; i++) {
        uint32_t a = et_evts[i].addr, v = et_evts[i].val;
        if ((a & 0xFFF00000u) != 0xC0F00000u) continue;
        int k; for (k = 0; k < et_nu && et_ua[k] != a; k++) { }
        if (k == et_nu) { if (et_nu >= ET_U) continue; et_ua[k] = a; et_uf[k] = v; et_un[k] = 0; et_nu++; }
        et_ul[k] = v; et_un[k]++; et_uc[k] = et_evts[i].caller;
    }
    if (ml_shutdown_requested || !fio_ok()) return;
    char fn[24]; snprintf(fn, sizeof(fn), "ML/LOGS/ETR_%s.TXT", ph == 'B' ? "B" : ph == 'C' ? "C" : "A");
    FILE *f = FIO_CreateFile(fn); if (!f) return;
    static char b[1024]; int m = snprintf(b, sizeof(b), "ETR %s %s | udalosti %d preteceni %d unikatnich C0F %d | ds %d 6804 %x | patch %d | t=%d\nreg prvni posledni pocet LR\n",
        ph == 'B' ? "B orez" : "C nativ", LVFIX_BUILD, (int)n, (int)et_over, et_nu, (int)lv_dispsize, (unsigned)shamem_read(0xC0F06804u), eeko_crop_on, (int)now);
    for (int k = 0; k < et_nu; k++) {
        m += snprintf(b + m, sizeof(b) - m, "%08x %08x %08x %d %08x\n", (unsigned)et_ua[k], (unsigned)et_uf[k], (unsigned)et_ul[k], (int)et_un[k], (unsigned)et_uc[k]);
        if (m > (int)sizeof(b) - 64) { FIO_WriteFile(f, b, m); m = 0; }
    }
    if (m) FIO_WriteFile(f, b, m);
    FIO_CloseFile(f);
}
static void et_step(uint32_t now)   /* z fx8_step 5×/s */
{
    if (!FX20_ON) return;
    if (ml_shutdown_requested) { if (et_installed) et_uninstall(now); return; }
    if (et_phase && (et_count >= ET_N || now - et_t0 > 3000u)) { int ph = et_phase; et_stop(now); if (ph == 'B') et_tB = now ? now : 1u; if (ph == 'C') et_uninstall(now); }
    if (et_tB && !et_phase && !(et_done_mask & (1u << ('C' - 'A'))) && now - et_tB > 15000u) { et_uninstall(now); et_tB = 0; }   /* bez zaseku C neprijde ⇒ konec */
    if (et_free_t && now - et_free_t > 2000u) { fio_free(et_raw); fio_free(et_ua); et_raw = 0; et_ua = 0; et_evts = 0; et_free_t = 0; }
}
/* FX28 (#13 pri orezove ceste, user: „nechci fotak nicit“): pri POZADAVKU NA VYPNUTI (prop PROP_TERMINATE_SHUT_REQ = 0, jadro ML ho vola synchronne
 * pred zastavenim LV) HNED vratit patch EEKO i vsechna pole te2, ktera orezova cesta meni (inst1, orez, H decim/frakce, topologie) — driv az
 * fx8_step 5×/s ⇒ pozde ⇒ LV se zastavovalo v nestandardni konfiguraci EEKO ⇒ vypnuti se nedokoncilo (dioda). */
static void fx40_te2_restore(void)   /* FX40: geometrie orezu v te2 zpet na ulozeny FIRE stav (z FX28 fx_crop_undo) */
{
    if (te2_geo == -2) return;
    for (uint32_t i = 0; i < te2s_n; i++) {
        uint32_t rw = te2s_rw[i];
        MEM(rw + 0x10u) = te2s_w[i][14]; MEM(rw + 0x14u) = te2s_w[i][15]; MEM(rw + 0x18u) = 1u; MEM(rw + 0x1Cu) = 1u;
        MEM(rw + 0x20u) = te2s_w[i][6]; MEM(rw + 0x24u) = te2s_w[i][7]; MEM(rw + 0x28u) = te2s_w[i][8]; MEM(rw + 0x2Cu) = te2s_w[i][9];
        MEM(rw + 0x30u) = te2s_w[i][10]; MEM(rw + 0x38u) = te2s_w[i][11]; MEM(rw + 0x3Cu) = te2s_w[i][12]; MEM(rw + 0xD0u) = te2s_w[i][13];
        MEM(rw + 0x34u) = DSQ_DECIM; MEM(rw + 0x40u) = DSQ_NUM; MEM(rw + 0x44u) = DSQ_DEN;   /* FX40: V zpet na FIRE desqueeze (FX32/34 menily i V) */
    }
    te2_geo = -2; lcd_out = 0; lcd_w = 0;
}
static void fx_crop_undo(void)
{
    if (!eeko_crop_on && te2_geo == -2) return;
    fx40_why = 3; eeko_crop_patch(0);
    fx40_te2_restore();
}
/* FX82 SONDA VYPNUTI (10.10., vyzkum research_2026_10_10_shutdown/REPORT.md §5.2): v Canon kodu cesty vypnuti (IDLEHandler → GuiClearImage →
 * ActiveSweep → MPU → terminateChangeCBR; LV teardown StopAll/evfEnd/ClearPreproPath) NENI zadny busy-loop ⇒ „nase ulohy po 1,7 s nebezi“
 * (FIOGRD konci 4. STAV) neni dokazane hladoveni: muze to byt DryOS assert/panic, IRQ bourka, nebo zasek zapisu na kartu. Rozhodne sonda
 * NEZAVISLA NA PLANOVACI: HP timer ISR kazdych 100 ms od 1. udalosti vypinace, do RAM kruhu jmeno prerusene ulohy, a LED karty:
 *   rychle blika (5 Hz)  = ISR zije A rl_task tepe (pp_beat za posledni 1 s)        ⇒ ulohy ziji, Canon jen neposila SHUT_REQ
 *   pomalu blika (0,5 Hz) = ISR zije, rl_task NEtepe                                ⇒ nase ulohy hladovi / zablokovane (planovac bezi)
 *   LED stoji            = ISR nebezi (assert/panic, IRQ vypnute, CPU v zaseku)
 *   po SHUT_REQ sonda konci ⇒ LED prebira jadro ML (sviti do odpojeni napajeni) = normalni vypinani.
 * Jen s DBG Card guard (jako FIOGRD); strop 60 s. ISR jen cte RAM a pise 1 registr LED. */
#define PP_LED_ADDR 0xC022C06Cu   /* 5D3 CARD_LED_ADDRESS, LEDON/LEDOFF z platform/5D3.123/consts.h (modul je nevidi) */
#define PP_LEDON 0x138800u
#define PP_LEDOFF 0x838C00u
static volatile uint32_t pp_beat = 0, pp_on = 0, pp_n = 0, pp_last_beat = 0, pp_beat_n = 0, pp_led = 0, pp_alive = 0, pp_ring_n = 0;
static char pp_ring[16][8];
static struct task *volatile pp_ctrl = 0;   /* FX83 */
static volatile uint32_t pq_on, pq_ms; static void pq_tick(int last_expiry, void *priv);   /* FX85 (definice nize) */
static void pp_tick(int last_expiry, void *priv)
{
    pp_n++;
    uint32_t b = pp_beat; if (b != pp_last_beat) { pp_last_beat = b; pp_beat_n = pp_n; }
    pp_alive = (pp_n - pp_beat_n) < 10u;
    { struct task *t = current_task; const char *nm = t ? t->name : 0; char *d = pp_ring[pp_ring_n % 16u]; int i = 0; if (nm) for (; i < 7 && nm[i]; i++) d[i] = nm[i]; d[i] = 0; pp_ring_n++;
      if (nm && nm[0] == 'C' && nm[1] == 't' && nm[2] == 'r' && nm[3] == 'l') pp_ctrl = t; }   /* FX83: ukazatel na CtrlSrv (bezi-li prave ona) */
    /* FX87: po SHUT_REQ ZADNY timer (FX85/86 1ms pq_tick ⇒ fotak „vypnuty“, ale zamrzly, nejde zapnout bez baterky = PL30 03.10.; PL31 pravidlo:
     * po vypinaci nic naseho nesmi bezet behem Canon vypinani). Diagnostika po SHUT_REQ jen pasivne (hooky tc/rm vypnuty). */
    if (ml_shutdown_requested || pp_n > 600u) { pp_on = 0; return; }
    /* FX84: LED jen 10 % casu (1 tik z 10 ZAP kdyz ulohy ziji, 1 z 30 kdyz hladovi) ⇒ po zamrznuti je LED skoro jiste ZHASNUTA.
     * User: „dioda vzdy stoji, sviti plne“ ⇒ kdyz i s timhle sviti, rozsvitil ji nekdo jiny (DryOS assert/panic, nebo jadro ML po SHUT_REQ). */
    pp_led = (pp_n % (pp_alive ? 10u : 30u)) == 0u ? 1u : 0u; *(volatile uint32_t *)PP_LED_ADDR = pp_led ? PP_LEDON : PP_LEDOFF;
    SetHPTimerAfterNow(100000, pp_tick, pp_tick, 0);
}
static int pp_text(char *b, int n)   /* do STAV: tiky ISR, tep, poslednich 8 jmen z kruhu */
{
    int k = snprintf(b, n, " | FX82 isr %d tep %d %s ring", (int)pp_n, (int)pp_beat, pp_on ? (pp_alive ? "ZIJE" : "HLADOVI") : "off");
    uint32_t r = pp_ring_n, s0 = r > 8u ? r - 8u : 0u;
    for (uint32_t i = s0; i < r && k < n - 10; i++) k += snprintf(b + k, n - k, " %s", pp_ring[i % 16u]);
    return k;
}
/* FX85 (10.10., user: „LED blika a pak se rozsviti presne ve chvili, kdy se ma fotak vypnout“ = jadro ML leds_on po SHUT_REQ ⇒ SHUT_REQ PRISEL,
 * zasek je AZ PO NEM; karta po SHUT_REQ nejde pouzit (SHUTSEQ nikdy nevznikl), LED drzi jadro ML (delayed_call 20 ms). ⇒ KANAL = LED s vlastnim
 * 1ms HP timerem (prebije leds_on) a KOD = pocet bliknuti v serii (pauza 1 s mezi seriemi):
 *   1 = SHUT_REQ (ml_shutdown_requested)
 *   2 = + deinit lvfix hotov (sq_deinit_out) ⇒ ML module_shutdown dosel k lvfix
 *   3 = + FIO_RemoveFile (LOADING.LCK) zavolan ⇒ ml_shutdown() CELY DOBEHL, PropMgr volny
 *   4 = + Canon terminateChangeCBR(3) = SHUTDOWN_EXECUTE od MPU ⇒ ICU poslala „init comp“, MPU odpovedela; zasek je v EXECUTE (FM_Suspend / FROM)
 *   5 = + terminateChangeCBR(4) CANCEL (MPU vypnuti zrusila)
 * Hacky (jen Card guard): terminateChangeCBR FF0CDC48 (r0 = 0 req / 3 exec / 4 cancel), _FIO_RemoveFile FF30E51C. ISR jen cte RAM + 1 registr LED. */
static volatile uint32_t tc_n = 0, tc_req_t = 0, tc_exec_t = 0, tc_cancel_t = 0, tc_last = 0, rm_t = 0, rm_n = 0;
static void tc_hook(uint32_t *regs, uint32_t *stack, uint32_t pc)
{
    uint32_t v = regs[0], t = (uint32_t)get_ms_clock() | 1u; tc_n++; tc_last = v;
    if (v == 0u && !tc_req_t) tc_req_t = t;
    if (v == 3u && !tc_exec_t) tc_exec_t = t;
    if (v == 4u && !tc_cancel_t) tc_cancel_t = t;
}
static void rm_hook(uint32_t *regs, uint32_t *stack, uint32_t pc) { rm_n++; if (ml_shutdown_requested && !rm_t) rm_t = (uint32_t)get_ms_clock() | 1u; }   /* FX86: jen po SHUT_REQ (Canon maze soubor i 158 ms po vypinaci) */
static int tc_ret = -99, rm_ret = -99;
static uint32_t pq_code(void) { return 1u + (sq_deinit_out ? 1u : 0u) + (rm_t ? 1u : 0u) + (tc_exec_t ? 1u : 0u) + (tc_cancel_t ? 1u : 0u); }
static void pq_tick(int last_expiry, void *priv)
{
    uint32_t ms = pq_ms++; if (ms > 180000u) { pq_on = 0; return; }   /* strop 3 min */
    /* FX86: serie n bliknuti 300 ms ZAP / 300 ms VYP, pauza 1,5 s (citelne okem; video IMG_5614 ukazalo, ze 100/150 ms + leds_on jadra kazdych 20 ms = necitelne) */
    uint32_t n = pq_code(), cyc = n * 600u + 1500u, ph = ms % cyc, on = (ph < n * 600u) && (ph % 600u) < 300u;
    *(volatile uint32_t *)PP_LED_ADDR = on ? PP_LEDON : PP_LEDOFF;
    SetHPTimerNextTick(last_expiry, 1000, pq_tick, pq_tick, 0);
}
/* FX86: jadro ML po SHUT_REQ drzi LED (tasks.c leds_on: _card_led_on + info_led_on, delayed_call 20 ms) ⇒ nas kod neni videt (IMG_5614: perioda ~20 ms).
 * _card_led_on neni exportovana, ale lezi 0x30 pred info_led_on (debug.c poradi, overeno v autoexec.bin: 4 funkce ldr/ldr/str/bx + pool c022c000/138800).
 * Po SHUT_REQ (z ctl_task, ne z ISR — patch manager) obe prepsat na `bx lr`, jen kdyz bajty sedi. Jen Card guard. */
extern void info_led_on(void);
static volatile int pq_lp = 0;   /* 0 neproslo, 1 patch OK, -1 bajty nesedi, -2 patch selhal */
static void pq_led_patch(void)
{
    if (pq_lp) return;
    uint32_t a1 = (uint32_t)&info_led_on, a0 = a1 - 0x30u; int ok = 0;
    for (int i = 0; i < 2; i++) { uint32_t a = i ? a1 : a0; if (MEM(a) == 0xE59F3008u && MEM(a + 4u) == 0xE59F2008u && MEM(a + 8u) == 0xE583206Cu && MEM(a + 12u) == 0xE12FFF1Eu && MEM(a + 16u) == 0xC022C000u && MEM(a + 20u) == 0x00138800u) ok++; }
    if (ok != 2) { pq_lp = -1; return; }
    int r0 = patch_instruction(a0, 0xE59F3008u, 0xE12FFF1Eu, "lvfix FX86 _card_led_on off"), r1 = patch_instruction(a1, 0xE59F3008u, 0xE12FFF1Eu, "lvfix FX86 info_led_on off");
    pq_lp = (r0 == 0 && r1 == 0) ? 1 : -2;
}
static void pq_led_patch_fx86(void) { pq_led_patch(); }
/* FX83 (10.10.): KDE STOJI CtrlSrv (Winsys/CtrlMan server dialogu — FX82 dioda beh: ISR 8/8 vzorku CtrlSrv; cisty beh: PowerMgr = idle smycka).
 * Z rl_task (CtrlSrv tedy prave nebezi ⇒ kontext ulozeny): stav/wait/prio z tabulky uloh, PC/LR z ulozeneho kontextu (ukazatel z ISR) a
 * navratove adresy ROM (0xFF......) ze zasobniku od odhadu SP (stack + size - used) — bez cekani, jen cteni RAM. Stejne pro GuiMainTask, PropMgr, Evf. */
/* FX88 (10.10. vecer): SCITANI ULOH pri vypinani. VYPHANG1 (fx86): 101/104 uloh pri vypinaci = 3 volne sloty. Canon pri SHUT_REQ vola
 * CreateSequencer FF0F8F48 = task_create („Terminate“), pri EXECUTE dalsi sekvencer; kdyz task_create selze (tabulka plna) ⇒ „SEQ ERROR CreateTaskClass“,
 * terminateChangeCBR pokracuje BEZ sekvenceru ⇒ ICU nikdy neposle „init comp“ ⇒ MPU nevypne napajeni = dioda (ML leds_on), bez zapisu FROM.
 * Pasivne: pocet uloh / max, volne sloty, jmena nove vzniklych a zaniklych uloh mezi vzorky (po 250 ms). */
static char tc_prev[112][12]; static int tc_prev_n = -1;
static int pp_census(char *b, int n)
{
    static char cur[112][12]; int cn = 0; tattr_t a;
    for (int id = 1; id <= (int)task_max && cn < 112; id++) {
        if (is_taskid_valid(1, id, &a) != 0) continue;
        const char *nm = a.name ? a.name : "?"; int j = 0; for (; j < 11 && nm[j]; j++) cur[cn][j] = nm[j]; cur[cn][j] = 0; cn++;
    }
    int k = snprintf(b, n, " | ulohy %d/%d volno %d", cn, (int)task_max, (int)task_max - cn);
    if (tc_prev_n >= 0) {
        int first = 1;
        for (int i = 0; i < cn && k < n - 16; i++) { int f = 0; for (int j = 0; j < tc_prev_n; j++) if (!strcmp(cur[i], tc_prev[j])) { f = 1; break; } if (!f) { k += snprintf(b + k, n - k, "%s%s", first ? " nove:" : ",", cur[i]); first = 0; } }
        first = 1;
        for (int j = 0; j < tc_prev_n && k < n - 16; j++) { int f = 0; for (int i = 0; i < cn; i++) if (!strcmp(cur[i], tc_prev[j])) { f = 1; break; } if (!f) { k += snprintf(b + k, n - k, "%s%s", first ? " pryc:" : ",", tc_prev[j]); first = 0; } }
    }
    memcpy(tc_prev, cur, sizeof(cur)); tc_prev_n = cn;
    return k;
}
static int pp_tasks(char *b, int n)
{
    static const char *const want[4] = { "CtrlSrv", "GuiMain", "PropMgr", "Evf" };
    int k = snprintf(b, n, " TASKS");
    tattr_t a;
    for (int id = 1; id <= (int)task_max && k < n - 60; id++) {
        if (is_taskid_valid(1, id, &a) != 0 || !a.name) continue;
        int w = -1; for (int i = 0; i < 4 && w < 0; i++) { int j = 0; while (want[i][j] && a.name[j] == want[i][j]) j++; if (!want[i][j]) w = i; }
        if (w < 0) continue;
        k += snprintf(b + k, n - k, " | %s st %d w %x f %x p %x", want[w], (int)a.state, (int)a.wait_id, (unsigned)a.flags, (int)a.pri);
        if (w == 0 && pp_ctrl && pp_ctrl->context && (uint32_t)pp_ctrl->context > 0x1000u && (uint32_t)pp_ctrl->context < 0x40000000u)
            k += snprintf(b + k, n - k, " pc %x lr %x", (unsigned)pp_ctrl->context->pc, (unsigned)pp_ctrl->context->lr);
        if (a.stack > 0x1000u && a.size && a.used <= a.size) {
            uint32_t sp = a.stack + a.size - a.used, top = a.stack + a.size, m = 0; k += snprintf(b + k, n - k, " bt");
            for (uint32_t q = sp & ~3u; q < top && m < 8u && k < n - 12; q += 4) { uint32_t v = MEM(q); if (v >= 0xFF000000u && v < 0xFFFFFFF0u && (v & 3u) == 0) { k += snprintf(b + k, n - k, " %x", (unsigned)v); m++; } }
        }
    }
    return k;
}
/* FX35 (#13 s orezem: FX34 dioda po vypnuti): HACEK VYPINACE vlastni lvfix (driv lvplay PL28 — ML dovoli na adresu jen 1 hacek).
 * Udalost vypinace (95/91/89) prijde za ZIVEHO LV, driv nez Canon LV zastavi (PL27 log) ⇒ vratit orez EEKO + te2 synchronne (jen zapisy RAM,
 * zadne cekani/FIO — [[feedback-gui-hacek-neblokovat]]), pak prehravac (cl->power ⇒ pl_fast_stop). fx8_step to delal az 5×/s pres ml_shutdown_requested. */
extern int handle_common_events_startup(struct event * event);
/* FX49 HLIDAC KARTY (08.10., user: dioda po vypnuti ⇒ baterka; historie: pokazde zapis/otevreny soubor na karte pri vypinani — MOD33, FX7D,
 * bs_end, PLSHUT, FX40 radek „duvod 3“ zapsany z rl_task AZ PO stisku vypinace). PASIVNE: hacky na vstup FIO_CreateFile/OpenFile/WriteFile
 * (jadro ML, LR = skutecny volajici) a FIO_CloseFile (Canon stub, volany primo) ⇒ kruh v RAM (kdo, kdy, co, LR). Od 1. udalosti vypinace
 * (fx_pwr_hook) nebo ml_shutdown_requested ⇒ rl_task HNED zapise ML/LOGS/FIOGRD.TXT: 24 operaci pred oknem + kazdou operaci v okne
 * (task, LR, cesta/handle, ms od vypinace) + napis na displej. Vlastni zapisy hlidace (rl_task pri fg_self) se nezaznamenavaji.
 * ⚠️ Zapis hlidace je sam zapis v okne — pro overeni opravy pak vypnout (lvdbg „Card guard at power off“). Zapis jen s „Log to card“. */
static volatile int fg_inst = 0;   /* DBG: hacky hlidace karty nainstalovany (az kdyz zapnuty v lvdbg) */
static volatile int fg_hooks_done = 0;   /* lvfix init nainstaloval sve hacky ⇒ hlidac smi az po nich (poradi slotu jako FX49) */
static void rl_task(void *unused);
#define FG_N 64
typedef struct { uint32_t t, lr, a0, a2; uint8_t op; char task[11]; char s[28]; } fg_e;
static fg_e fg_d[FG_N];
static volatile uint32_t fg_n = 0, fg_win_t = 0, fg_self = 0, fg_skip = 0;
static volatile uint32_t fx_pwr_ev = 0;
/* FX93 (10.10. noc 3, derivace Ghidrou REPORT2 + maska EEKO): TurnOffDisplay (FF12F32C) ceka BEZ TIMEOUTU na display Vd
 * (FF12C60C → take_semaphore(+0xBC,0)); EEKO LCD vetev dokonci snimek jen pri masce 0x01E80548==0 (take bez timeoutu).
 * MERENI: dioda behy (fx86/89/91) zamrzla maska na 0x99 (bit 0x80 = histogram CEKA), cisty fx83 na 0x19 (bez 0x80).
 * PRICINA 0x80: `hist_win_tick(0)` pri vypinaci vraci NATIVNI histogramove okno, ale vystup je porad DESQUEEZED
 * ⇒ okno mimo vystup ⇒ IRQ histogramu neprijde ⇒ bit 0x80 visi ⇒ snimek se nedokonci ⇒ zadny Vd ⇒ TurnOffDisplay visi.
 * 5 buildu od 07.10 (FX35/FX40/FX90/FX91) vracelo EEKO/te2/histogram na nativni pri vypinaci — vzdy dioda.
 * JEDNA PROMENNA vs FX91: pri vypinaci NEVRACET nic (nechat zive-koherentni desqueezed stav), aby snimek dokoncil.
 * fx_pwr_restore=1 = stare chovani (diagnostika, nemazat — feedback_diagnostiku_nemazat_prepinac). Default 0 = nevracet. */
static volatile uint32_t __attribute__((used, section(".data"))) fx_pwr_restore = 0;
/* FX94 (10.10. noc 4, karta jako pasivni sonda — bez noveho kodu ve fotaku): jadro ML v PROP_TERMINATE_SHUT_REQ (bezi v PropMgr) dela
 * config_save_at_shutdown (magic.cfg + MENUS + .cfg kazdeho modulu = _FIO_RemoveFile + _FIO_CreateFile + zapis) a jako POSLEDNI krok
 * module_shutdown ⇒ FIO_RemoveFile(LOADING.LCK). Vypisy karty 14:07–21:45 (20×): po KAZDE diode od FX89 LCK na karte zustal, po kazdem
 * cistem vypnuti chybel; handler se zastavil v nahodnem miste (3× pred magic.cfg, 2× magic.cfg ZMIZEL = mezi remove a create, 1× lvdbg.cfg
 * zmizel, 1× mezi lvtest a mlv_lite, ~10× az po vsech .cfg u LCK) ⇒ operace se soubory pri SHUT_REQ se zasekne ⇒ PropMgr stoji ⇒ Canon
 * krok „prop 0x80010001:=2“ (REPORT2) nikdy ⇒ zadne init comp ⇒ dioda. Test 15:23 „Config autosave OFF“ NECHAL FIO_RemoveFile(LCK).
 * JEDNA PROMENNA vs FX93: od vypinace jadro ML pri SHUT_REQ na kartu NESAHA — jen RAM: config_autosave=0 PRVNI (config_save_at_shutdown
 * nic; ML uklada pri zavreni menu, menu.c), pak module_autoload_disabled=1 (module_shutdown preskoci FIO_RemoveFile(LCK); neulozi se,
 * protoze autosave=0; LCK pri dalsim bootu nevadi — module.ignore_crashes=1: PB12 3 diody za sebou = 3 booty s lvfix).
 * fx_pwr_nofs=0 = stare chovani (diagnostika). */
static volatile uint32_t __attribute__((used, section(".data"))) fx_pwr_nofs = 1;
static volatile int fx94_as0 = -1, fx94_ad0 = -1;   /* hodnoty pred zapisem ⇒ hlavicka FIOGRD (proces. pravidlo 4: efektivni konfigurace) */
extern int config_autosave, module_autoload_disabled;
static uint32_t fg_win_t_fx68(void) { return fg_win_t; }   /* FX68: ctl_task je v souboru drive */
static void fg_self_fx68(uint32_t v) { fg_self = v; }
/* FX55 (08.10., dioda pri vypnuti se ZAMRZLYM LV — Shrek 0x13/0x14 visi): stav pri vypinaci a pak 2×/s v okne ⇒ dobehne Canon teardown LV?
 * bity: 0 lv, 1 LV_PAUSED, 2 r13 (C0F26300 bezi), 3 r14, 4 c13 (0x2D328 hotovo), 5 c14, 6 ch4 bezi (C0F04400), 7 ml_shutdown_requested */
static uint32_t fg_state(void)
{
    return (lv ? 1u : 0u) | (LV_PAUSED ? 2u : 0u) | ((MEM(0xC0F26300u) & 1u) << 2) | ((MEM(0xC0F26400u) & 1u) << 3) | (MEM(0x2D328u) ? 16u : 0u)
         | (MEM(0x2D32Cu) ? 32u : 0u) | ((MEM(0xC0F04400u) & 1u) << 6) | (ml_shutdown_requested ? 128u : 0u);
}
static volatile uint32_t fg_st0 = 0;
static void *fg_owner = 0;
static int fg_ret[4] = { -99, -99, -99, -99 }; static uint32_t fg_ins[4];
static void fg_rec(uint32_t *regs, int op)
{
    if (fg_self && (void *)current_task == fg_owner) { fg_skip++; return; }
    uint32_t o = cli();
    fg_e *e = &fg_d[fg_n % FG_N]; fg_n++;
    sei(o);
    e->t = (uint32_t)get_ms_clock(); e->lr = regs[13]; e->a0 = regs[0]; e->a2 = regs[2]; e->op = (uint8_t)op;
    const char *tn = get_current_task_name(); int i = 0;
    if (tn) for (; i < 10 && tn[i]; i++) e->task[i] = tn[i];
    e->task[i] = 0; e->s[0] = 0;
    if (op <= 2) { const char *p = (const char *)regs[0];   /* cesta: poslednich 27 znaku */
        if ((uint32_t)p > 0x1000u && (uint32_t)p < 0x60000000u) { int n = 0; while (n < 200 && p[n]) n++; int s0 = n > 27 ? n - 27 : 0, k = 0;
            for (; s0 + k < n; k++) { e->s[k] = p[s0 + k]; }
            e->s[k] = 0; } }
}
static void fg_h_create(uint32_t *regs, uint32_t *stack, uint32_t pc) { fg_rec(regs, 1); }
static void fg_h_open(uint32_t *regs, uint32_t *stack, uint32_t pc)   { fg_rec(regs, 2); }
static void fg_h_write(uint32_t *regs, uint32_t *stack, uint32_t pc)  { fg_rec(regs, 3); }
static void fg_h_close(uint32_t *regs, uint32_t *stack, uint32_t pc)  { fg_rec(regs, 4); }
/* prvni instrukce musi byt premistitelna (push / str lr / tst imm) — jinak hacek NEinstalovat (ret -2) */
static int fg_safe(uint32_t ins) { return (ins & 0xFFFF0000u) == 0xE92D0000u || ins == 0xE52DE004u || (ins & 0xFFF00000u) == 0xE3100000u; }
static void fg_install(void)
{
    if (fg_inst || !DBG(DBG_CARDGRD) || !fg_hooks_done) return;
    fg_inst = 1;
    const uint32_t a[4] = { (uint32_t)&FIO_CreateFile, (uint32_t)&FIO_OpenFile, (uint32_t)&FIO_WriteFile, (uint32_t)&FIO_CloseFile };
    patch_hook_function_cbr h[4] = { fg_h_create, fg_h_open, fg_h_write, fg_h_close };
    for (int i = 0; i < 4; i++) { fg_ins[i] = MEM(a[i]); fg_ret[i] = fg_safe(fg_ins[i]) ? patch_hook_function(a[i], fg_ins[i], h[i], "lvfix: FX49 hlidac karty") : -2; }
    /* FX87: hooky FX85 (terminateChangeCBR FF0CDC48, FIO_RemoveFile FF30E51C) VYPNUTY — od FX85 „LV rozjebane“ + zamrznuti po vypnuti (user). */
    (void)tc_hook; (void)rm_hook;
}
/* FX78 (10.10.): FIOGRD se drzi v RAM a pise se VZDY CELY (CreateFile) — pripojovani na teto SD dava od FX74 same nuly (hlidac byl slepy
 * presne tam, kde ma merit: STAV radky po vypinaci). STAV navic: udalost abortu 0x2D330, ukazatele ch 0x13/0x14 (C0F26308/26408). */
#define FGB_SZ 8192   /* FX83: + radky TASKS */
static char fgb[FGB_SZ]; static int fgb_n = 0;
static void fgb_add(const char *b, int n) { if (n <= 0) return; if (fgb_n + n >= FGB_SZ) n = FGB_SZ - 1 - fgb_n; if (n > 0) { memcpy(fgb + fgb_n, b, n); fgb_n += n; } }
static void fg_flush(void) { fg_self = 1; FILE *f = (FIO_CreateFile)("ML/LOGS/FIOGRD.TXT"); if (f) { FIO_WriteFile(f, fgb, fgb_n); FIO_CloseFile(f); } fg_self = 0; }
static void fg_line(const fg_e *e, uint32_t w)
{
    /* FX50: jen %s/%d/%x — FX49 formát s %c/%+d/%-10s ML snprintf rozbil (radky = 128× pismeno) */
    static const char *on[5] = { "?", "CREATE", "OPEN", "WRITE", "CLOSE" };
    char b[128]; int n = snprintf(b, sizeof(b), " %s t=%d d=%d ms task %s lr %x a0 %x n %d %s\n", on[e->op < 5 ? e->op : 0], (int)e->t,
        w ? (int)(e->t - w) : 0, e->task, (unsigned)e->lr, (unsigned)e->a0, e->op == 3 ? (int)e->a2 : 0, e->s);
    fgb_add(b, n);
}
/* FX95 (11.10., PASIVNI diagnostika — jen cteni RAM, chovani beze zmeny): Canon Beep OFF = 5/5 ciste, ON = 6/9 dioda; REPORT3_beep.md:
 * v ICU cesta vypnuti na PROP_BEEP nezavisi (pipak = MPU), jedina vazba = GUI prepousti props do WinSys jako udalosti (H1: MPU dorucuje
 * PROP_BEEP pri vypinani ⇒ CtrlSrv preklesluje = „inflate“ v FX83/FX86). P1 Beep cache GUI 0x26878 (1 = Enable), P2 kruh props GUI
 * 0x4A11C (12 B: prop, hodnota/ukazatel, velikost; 0x401 zaznamu, index 0x26D48), P3 fronty Winsys (msg_queue 0x29F0C+0x1C / Timer +0x24),
 * fbneg = WINSYS_BMP_DIRTY_BIT_NEG (0x32334+0x2C, 1 = Canon GUI front buffer vypnut), ASIF slot 0x2440C / SoundDev 0x2446C. */
/* msg_queue_count: dryos.h */
extern int beep_enabled;
extern char *get_config_preset_name(void);
extern int GetBatteryLevel(void), GetBatteryPerformance(void);
static volatile uint32_t fx95_pidx0 = 0xFFFFFFFFu;   /* index kruhu props pri 1. udalosti vypinace */
#define FX95_PN 0x401u
static int fx95_qc(uint32_t h) { uint32_t c = 0; if (h < 0x1000u || h >= 0x20000000u) return -1; if (msg_queue_count((struct msg_queue *)h, &c)) return -2; return (int)c; }
static int fx95_props(char *b, int n, uint32_t from, uint32_t cnt)   /* zaznamy kruhu [from, from+cnt) mod 0x401 */
{
    int k = 0;
    for (uint32_t j = 0; j < cnt && k < n - 32; j++) {
        uint32_t a = 0x4A11Cu + 12u * ((from + j) % FX95_PN);
        k += snprintf(b + k, n - k, " %x:%x/%d", (unsigned)MEM(a), (unsigned)MEM(a + 4u), (int)MEM(a + 8u));
    }
    return k;
}
static int kg_text(char *b, int n);   /* FX97 brana karty (definice u fx_pwr_hook) */
static int fx95_konfig(char *b, int n)   /* efektivni konfigurace (procesni pravidlo 4) */
{
    /* FX96 (11.10.): + baterie % / vykon (PROP_BATTERY_REPORT), teplota EFIC raw (PROP_EFIC_TEMP), Auto cleaning (sweep mode 0x26700+0x244: 1 = Enable)
     * — dioda dnes rano ~65 %, odpoledne 1/25 pri stejnem kodu ⇒ podminky prostredi do logu, ne z pameti */
    int r = snprintf(b, n, "FX95 KONFIG | beep canon %d ml %d | raw %d | lvfix %d eeko %d | fbneg %d | preset %s | FX96 bat %d%% perf %d teplota %d C autoclean %d",
                    (int)MEM(0x26878u), beep_enabled, raw_lv_is_enabled(), (int)lvfix_cfg, (int)eekocrop_cfg, (int)MEM(0x32334u + 0x2Cu),
                    get_config_preset_name() ? get_config_preset_name() : "-", GetBatteryLevel(), GetBatteryPerformance(), (int)efic_temp * 60 / 100 - 65, (int)MEM(0x26700u + 0x244u));
    if (r > n - 1) r = n - 1;
    r += snprintf(b + r, n - r, " | FX99 cardguard %d okno %d", DBG(DBG_CARDGRD) ? 1 : 0, (int)fx_cg_window);
    if (r > n - 1) r = n - 1;
    r += snprintf(b + r, n - r, " | FX170 a1 automat %d settle %d ms tester autostart %d", (int)a1a_en, (int)a1a_settle, (int)x5at_autoen);
    if (r > n - 1) r = n - 1;
    r += snprintf(b + r, n - r, " | FX171 F10 crop_f10 %d (crop_rec %d)", &crop_f10 ? crop_f10 : -1, &crop_f10 ? 1 : 0);
    if (r > n - 1) r = n - 1;
    r += snprintf(b + r, n - r, " | FX172 a1T en %d B0 %d dump %d (sada 1636 %d)", (int)a1t_en, (int)a1t_b0, (int)a1t_dump, x5w_find(1636u) ? 1 : 0);
    if (r > n - 1) r = n - 1;
    r += snprintf(b + r, n - r, " | FX173 kopie casna %d ABAB %d", (int)a1t_ck, (int)a1t_ab);
    if (r > n - 1) r = n - 1;
    r += snprintf(b + r, n - r, " | FX175 cerny start %d", (int)a1t_blank);
    if (r > n - 1) r = n - 1;
    r += snprintf(b + r, n - r, " | FX177 x5 indikator ret %d (ROM %x)", &crop_zi_ret ? crop_zi_ret : -1, (unsigned)MEM(0xFF637D74u));
    if (r > n - 1) r = n - 1;
    r += snprintf(b + r, n - r, " | FX178 a1 pod menu %d, diag haky %d", &crop_menu_run ? crop_menu_run : -1, (int)LVFIX_DIAG);
    if (r > n - 1) r = n - 1;
    r += snprintf(b + r, n - r, " | FX181 Half sada 1637 %d", x5w_find(1637u) ? 1 : 0);
    if (r > n - 1) r = n - 1;
    r += snprintf(b + r, n - r, " | FX183 Half dump %d | FX184 Half LCD 720x372", (int)h1d_on);
    if (r > n - 1) r = n - 1;
    r += snprintf(b + r, n - r, " | FX185 O4 sada 1639 %d ABAB %d rd %d dump %d PH0 %d", x5w_find(1639u) ? 1 : 0, (int)o4_ab, (int)o4_rd, (int)o4_dump, (int)ph0_on);
    if (r > n - 1) r = n - 1;
    r += snprintf(b + r, n - r, " | FX186 pyramida 1639 FIRE %d (A %x B %x)", (int)o4_pyr, (unsigned)pya_A[0], (unsigned)pya_B[0]);
    if (r > n - 1) r = n - 1;
    r += snprintf(b + r, n - r, " | FX187 RAW2 %d (mlv_lite export %d, fs0 %x)", (int)raw2_on, &mlvl_fs0 ? 1 : 0, &mlvl_fs0 ? (unsigned)mlvl_fs0 : 0u);
    if (r > n - 1) r = n - 1;
    r += snprintf(b + r, n - r, " | FX188 kopie ABAB %d | FX190 zaznam vadnych snimku", (int)o4_ckab);
    if (r > n - 1) r = n - 1;
    r += snprintf(b + r, n - r, " | FX191 1x1 2K sada 1641 %d, REC blok 1x1 %d", x5w_find(1641u) ? 1 : 0, &crop_cm_norec ? crop_cm_norec : -1);
    if (r > n - 1) r = n - 1;   /* FX195: orez i pred DIS1 */
    r += snprintf(b + r, n - r, " | DIS1 dual ISO lv %d tb %d 3x3 %d seen %d c0 %x", DIS_RD(crop_diso_lv), DIS_RD(crop_diso_tb), DIS_RD(crop_diso_3x3), DIS_RD(crop_diso_seen), (unsigned)DIS_RD(crop_diso_c0));
    if (r > n - 1) r = n - 1;
    r += snprintf(b + r, n - r, " | FX193 presne nahledy: tab %d, crop_rec rec %d, mlv_lite ramovani %d", (int)X5RC_N, &crop_x5_rec_req ? 1 : 0, &mlvl_rx ? 1 : 0);
    if (r > n - 1) r = n - 1;
    r += snprintf(b + r, n - r, " | FX194 BPP1: roztec ch4 %d, LD ve FIRE %d (ld_ok %d)", (int)sw_pitch4, (int)ld_fire_on, (int)lvfix_ld_ok);
    if (r > n - 1) r = n - 1;
    r += snprintf(b + r, n - r, " | %s CON1 konzole log %d", LVFIX_BUILD, (int)con_on);   /* FX199 (+ ID buildu v KONFIG) */
    r += snprintf(b + r, n - r, " | CZ3 3.5K Fast sada 1795 %d Full sada 1799 %d (r0 -75, H %d r., cerny start Fast) lcd dump %d | CZ7 cekani RAW pred STOP %d | CZ10 ABAB RD po slurpu %d | CZ12 3.5K Centre/Fast/Full cteni -%d r.", x5w_find(1795u) ? 1 : 0, x5w_find(1799u) ? 1 : 0, (int)A1H_N35, (int)cz_dump, (int)cz7_on, (int)cz10_on, &crop_cz_cut ? (int)crop_cz_cut : -1);
    r += snprintf(b + r, n - r, " | CZ4 test 3.5K (Canon/Zero/Off/Row+1) volba %d", &crop_x5_hiv ? (int)crop_x5_hiv : -1);
    if (r > n - 1) r = n - 1;
    r += snprintf(b + r, n - r, " | R4a RD kazdy k-ty snimek on %d | A0 druhe dvere (conn0 UNPACK24 / IN-B) on %d", (int)r4a_on, (int)a0_on);
    r += snprintf(b + r, n - r, " | FX233 R5 O4 za REC (engio hak i za REC; Full 1639: a1 pres REC, RAW REC rezim, RD prvni, kopie 0x1D/0x21) on %d kopie %d crop_rec a1rec %d mlv_lite a38 %d", (int)r5_on, (int)r5_cp, &crop_x5_a1rec ? 1 : 0, &mlvl_a38[0] != 0 ? 1 : 0);
    r += snprintf(b + r, n - r, " | FX231 O4L Full 1639 lean (2 trvale, 1 recon O/L; 38024 %x, RD radek %d B) on %d", (unsigned)O4L_W, (int)O4L_RL, (int)o4l_ab);
    if (r > n - 1) r = n - 1;
    r += snprintf(b + r, n - r, " | R4b1 v2 fiktivni RD za REC 1x1 STOP+2,9..8,9 ms (rezervace ve STOP x5), komprese ceka max 8 ms: on %d", (int)r4b1_on);
    if (r > n - 1) r = n - 1;
    r += snprintf(b + r, n - r, " | C1 conn1 sonda (Half, mimo REC, 40x ABAB: A TTL behem RD / B po RD) on %d mlv_lite %d", (int)c1_on, &mlvl_c1_probe ? 1 : 0);
    if (r > n - 1) r = n - 1;
    r += snprintf(b + r, n - r, " | R0 REC 1x1 (Fast 1635 / Half 1637 / 3.5K Centre, CF nebo spanning) en %d cbr %d mlv_lite cf %d tc %d", (int)r0_en, (int)r0_cbr,
                  (void *)mlvl_rec_cf != (void *)ret_0 ? 1 : 0, &mlvl_tc[0] != 0 ? 1 : 0);
    if (r > n - 1) r = n - 1;
    return r + kg_text(b + r, n - r);
}
/* volat z rl_task (fg_owner = rl_task): v okne vypinani hned zapsat nove operace */
static void fg_step(void)
{
    static uint32_t done = 0, hdr = 0; static int shown = 0;
    /* FX99 (11.10.): okno Card guard po vypinaci ⇒ dioda (Auto cleaning Disable: all 4/4, bez skenu uloh 4/4, bez textu+flush 4/4, K0b 6/6),
     * jen hacky (okno nic) 3/3 ciste, Card guard VYP 1/7 ⇒ okno po vypinaci NIKDY (zapis FIOGRD po vypinaci beztak zablokuje brana FX97).
     * Hacky dal zaznamenavaji do RAM; fx_cg_window = 1 jen pro vedomou diagnostiku (vyvolava diodu). FX98 menu „Card guard parts“ odstraneno. */
    if (!fg_inst || !DBG(DBG_CARDGRD) || !fx_cg_window) return;
    uint32_t w = fg_win_t;
    if (!w && ml_shutdown_requested) w = fg_win_t = (uint32_t)get_ms_clock() | 1u;
    if (!w) return;
    uint32_t n = fg_n; int dirty = 0;
    if (!hdr) {
        char b[480]; int k = snprintf(b, sizeof(b), "=== %s FX49 HLIDAC KARTY | okno t=%d (vypinac ev %d, shutreq %d) | FX55 stav pri vypinaci %x (1 lv 2 pau 4 r13 8 r14 10 c13 20 c14 40 ch4 80 shutreq) | hacky C/O/W/X %d %d %d %d (ins %x %x %x %x) | lvfix ref &fg_rec %x &rl_task %x | FX93 restore %d | FX94 nofs %d autosave %d>%d autoload_dis %d>%d\n--- %d operaci PRED oknem:\n",
                LVFIX_BUILD, (int)w, (int)fx_pwr_ev, (int)ml_shutdown_requested, (unsigned)fg_st0, fg_ret[0], fg_ret[1], fg_ret[2], fg_ret[3], (unsigned)fg_ins[0], (unsigned)fg_ins[1], (unsigned)fg_ins[2], (unsigned)fg_ins[3],
                (unsigned)&fg_rec, (unsigned)&rl_task, (int)fx_pwr_restore, (int)fx_pwr_nofs, fx94_as0, config_autosave, fx94_ad0, module_autoload_disabled, 24);
            if (k > (int)sizeof(b) - 1) k = (int)sizeof(b) - 1;
            fgb_add(b, k);
            {   /* FX95: efektivni konfigurace + 8 poslednich props dorucenych GUI PRED vypinacem */
                static char kb[2400]; int kk = fx95_konfig(kb, sizeof(kb));   /* FX195: 1000 → 1600 (FX193/194/DIS1 na konci se orezavaly) */
                uint32_t i0 = fx95_pidx0;
                kk += snprintf(kb + kk, sizeof(kb) - kk, " | props idx0 %x pred:", (unsigned)i0);
                if (i0 != 0xFFFFFFFFu) kk += fx95_props(kb + kk, (int)sizeof(kb) - kk, (i0 + FX95_PN - 8u) % FX95_PN, 8u);
                if (kk > (int)sizeof(kb) - 2) kk = (int)sizeof(kb) - 2;
                kb[kk++] = '\n'; kb[kk] = 0; fgb_add(kb, kk);
            }
            uint32_t s0 = n > FG_N ? n - FG_N : 0, pre = s0;
            for (uint32_t i = s0; i < n; i++) { if ((int32_t)(fg_d[i % FG_N].t - w) < 0) pre = i + 1; }   /* konec „pred oknem“ */
            for (uint32_t i = (pre > s0 + 24u ? pre - 24u : s0); i < pre; i++) fg_line(&fg_d[i % FG_N], w);
            fgb_add("--- V OKNE (po vypinaci):\n", 26);
            done = pre; hdr = 1; dirty = 1;
    }
    {   static uint32_t lt = 0, ns = 0; uint32_t t = (uint32_t)get_ms_clock();   /* FX55/FX78: stav LV/Shrek v okne, FX88: 4×/s, max 16× */
        if (ns < 16u && t - lt >= 250u) { lt = t; ns++; static char b[900];   /* FX88: po 250 ms (16 vzorku = 4 s) */
            int k = snprintf(b, sizeof(b), " STAV d=%d ms %x | abort 2D330 %x | p13 %x p14 %x | lv %d shutreq %d | ch5 %x mask %x mi %x/%x orez %d", (int)(t - w), (unsigned)fg_state(), (unsigned)MEM(0x2D330u),
                             (unsigned)MEM(0xC0F26308u), (unsigned)MEM(0xC0F26408u), lv ? 1 : 0, (int)ml_shutdown_requested,
                             (unsigned)MEM(0xC0F04508u), (unsigned)MEM(0x01E80548u | 0x40000000u), (unsigned)MEM((0x01E8053Cu + 0x10u) | 0x40000000u), (unsigned)MEM((0x01E8053Cu + 0x14u) | 0x40000000u), (int)eeko_crop_on);   /* FX80: LCD vetev EEKO */
            /* FX82 (REPORT.md §4.2): stavy, na kterych Canon cesta vypnuti stoji — sweep mode/status (IDLEHandler 0xd6: 1/0 ⇒ cisteni senzoru, jinak rychla cesta),
             * dialog cisteni 0x33208, SSLT sada 0x2D324+0x18, prepro cesta 0x32570+4, ADST stavy ch 0,0x12,2,3,0x10,0xf (evfEnd chce 2) */
            { uint32_t ad = MEM(0x2D018u + 4u); static const uint8_t chs[6] = { 0, 0x12, 2, 3, 0x10, 0xf }; char as[8] = "------";
              if (ad >= 0x1000u && ad < 0x1000000u) for (int i = 0; i < 6; i++) { uint32_t v = *(volatile uint16_t *)(ad + chs[i] * 2u + 0x260u); as[i] = v < 10u ? (char)('0' + v) : '?'; }
              k += snprintf(b + k, sizeof(b) - k, " | sweep %d/%d dlg %x sslt %x prepro %x adst %s svset %d", (int)MEM(0x26700u + 0x244u), (int)MEM(0x26700u + 0x24Cu),
                            (unsigned)MEM(0x33208u), (unsigned)MEM(0x2D324u + 0x18u), (unsigned)MEM(0x32570u + 4u), as, (int)MEM(0x23F4Cu)); }   /* FX85: svset = terminateShutdown_save_settings (ML assert ho nuluje ⇒ Canon neulozi nastaveni do FROM) */
            k += pp_text(b + k, (int)sizeof(b) - k);
            if (cg_mode != 2) k += pp_census(b + k, (int)sizeof(b) - k);   /* FX88; FX98 2 = bez volani jadra */
            /* FX91 (REPORT2 §13): retezec zhasnuti displeje v OTHER_SUSPEND = 3 semafory bez timeoutu (GUILock 0x24154+0x28 → DisplayMgr 0x2488C+0x20 → display driver
             * 0x24684+0xBC, WaitBmpCBR FF12BF84); typ displeje 0x24684+0x34 (0 LCD, 0xD = zhasnuto), cb +0x74; stav DisplayMgr; RecordingState 0x26518+0x138 (≠0 ⇒ cb odlozen);
             * zaznam suspend 0x2E79C+0x1C; CancelCounter 0x24154+0x2C; Terminate 0x23F2C +0x10 pozadano / +0x28 stav EXECUTE; CancelQueue CtrlSrv byte 0x29F0C; ML display filter */
            { uint32_t dm = MEM(0x2488Cu + 0x28u), dms = 0xFFFFu;
              if (dm > 0x1000u && dm < 0x1000000u) { uint32_t so = MEM(dm + 8u); if (so > 0x1000u && so < 0x1000000u) dms = MEM(so + 0x1Cu); }
              k += snprintf(b + k, sizeof(b) - k, " | DISP typ %x cb %x dm %d rec %d susp %x cc %d term %d/%d cq %d dfe %d swr %d", (unsigned)MEM(0x24684u + 0x34u), (unsigned)MEM(0x24684u + 0x74u), (int)dms,
                            (int)MEM(0x26518u + 0x138u), (unsigned)MEM(0x2E79Cu + 0x1Cu), (int)MEM(0x24154u + 0x2Cu), (int)MEM(0x23F2Cu + 0x10u), (int)MEM(0x23F2Cu + 0x28u), (int)(*(volatile uint8_t *)0x29F0Cu), display_filter_enabled(), (int)swr_run); }
            k += snprintf(b + k, sizeof(b) - k, " | FX85 tc %d last %d req %d exec %d rm %d hooks %d/%d ledp %d", (int)tc_n, (int)tc_last, (int)tc_req_t, (int)tc_exec_t, (int)rm_t, tc_ret, rm_ret, pq_lp);
            {   /* FX95: P2 props dorucene GUI od vypinace (+ seznam max 6), P3 fronty Winsys, fbneg, ASIF slot / SoundDev */
                uint32_t i0 = fx95_pidx0, i1 = MEM(0x26D48u), d = (i0 == 0xFFFFFFFFu) ? 0u : (i1 + FX95_PN - (i0 % FX95_PN)) % FX95_PN;
                k += snprintf(b + k, sizeof(b) - k, " | FX95 beep %d pidx %x +%d q %d/%d fbneg %d asif %x sd %x po:", (int)MEM(0x26878u), (unsigned)i1, (int)d,
                              cg_mode == 2 ? -9 : fx95_qc(MEM(0x29F0Cu + 0x1Cu)), cg_mode == 2 ? -9 : fx95_qc(MEM(0x29F0Cu + 0x24u)), (int)MEM(0x32334u + 0x2Cu), (unsigned)MEM(0x2440Cu), (unsigned)MEM(0x2446Cu));
                if (i0 != 0xFFFFFFFFu) k += fx95_props(b + k, (int)sizeof(b) - k, i0 % FX95_PN, d < 6u ? d : 6u);
            }
            if (k < (int)sizeof(b) - 1) { b[k++] = '\n'; b[k] = 0; }
            fgb_add(b, k); dirty = 1;
            if (ns <= 6u && cg_mode != 2) { static char tb[560]; int tk = pp_tasks(tb, sizeof(tb) - 2); tb[tk++] = '\n'; tb[tk] = 0; fgb_add(tb, tk); } } }   /* FX83 */
    if (n != done) {
        if (n - done > FG_N) { char b[48]; int k = snprintf(b, sizeof(b), " ... ztraceno %d\n", (int)(n - done - FG_N)); fgb_add(b, k); done = n - FG_N; }
        for (uint32_t i = done; i < n; i++) fg_line(&fg_d[i % FG_N], w);
        dirty = 1;
    }
    /* FX89 (10.10. vecer): ZAPIS FIOGRD JEN JEDNOU, hned po vypinaci (< 200 ms, LV jeste bezi) — pak uz NIKDY. fx89 dioda beh: SHUT_REQ prisel (2,19 s),
     * cfg ulozeny, 6 volnych slotu uloh ⇒ hypoteza plne tabulky vyvracena. Spolecny jmenovatel vsech dioda behu = Card guard ZAP = nase flushe FIOGRD
     * kazdych 250–500 ms i PO SHUT_REQ, kdy Canon (ShutdownRequestAdapterControl, sekvencer Terminate, W7 bez timeoutu) zavira adaptery karet
     * ⇒ rozpracovany zapis muze zavreni karty zablokovat ⇒ „init comp“ neodejde ⇒ dioda. lvdbg VYP (= bez flushu) = cisto. Test: Card guard ZAP + tahle zmena. */
    if (cg_mode != 3 && dirty && (!w || (uint32_t)get_ms_clock() - w < 200u)) fg_flush();   /* FX98 3 = bez flush a bez textu */
    if (cg_mode != 3 && hdr && n > done && !shown) {   /* napraskat i na displej: prvni operace v okne */
        const fg_e *e = &fg_d[done % FG_N]; shown = 1;
        bmp_printf(FONT(FONT_LARGE, COLOR_RED, COLOR_BLACK), 10, 200, "KARTA PO VYPINACI: %d %s", (int)e->op, e->task);
        bmp_printf(FONT(FONT_MED, COLOR_WHITE, COLOR_BLACK), 10, 250, "lr %x %s", (unsigned)e->lr, e->s);
    }
    done = n;
}
/* FX97 BRANA KARTY (11.10.2026, user: „zajistit a overit, ze po vypinaci uz nic STOPROCENTNE nezapise“). MERENI dne: Auto cleaning Disable
 * (Canon zavira kartu hned po vypinaci) + Card guard (zapis FIOGRD do 200 ms + HP timer) = 6/6 problem (dioda / dalsi boot jen horni LCD),
 * bez Card guard 1/7; 10.10. vzdy zbyl JINY zdroj (zamek SD 160 MHz / jadro ML .cfg pri SHUT_REQ / Card guard) ⇒ mechanismus = JAKAKOLI
 * operace ML s kartou v okamziku, kdy ji Canon zavira.
 * VSECHNY moduly (i lua, mlv_lite, mlv_play, silent…) i jadro ML pristupuji ke karte JEN pres FIO_* jadra ML (nm -u vsech .mo na karte)
 * a jadro vola Canon FIO VYHRADNE pres veneery „ldr pc,[pc,#-4]; .word <stub>“ — kazdy stub ma v autoexec.bin PRAVE 1 literal
 * (sken 11.10., baze 0x693B0 = RESTARTSTART 0x69500 − hlavicka 0x150). ⇒ Prepis 10 literalu na nase brany = jedine misto, pres ktere
 * MUSI projit kazdy pristup ML ke karte. Pred vypinacem brana jen pocita a vola Canon (stejne registry r0–r3, max 4 argumenty);
 * od vypinace (mimo REC) vraci chybu BEZ volani Canonu (open/create PTR_INVALID ⇒ jadro vrati 0; ostatni −1; FindFirst IS_ERROR).
 * CloseFile a FindClose zamerne NEBLOKOVAT (uklid otevrenych souboru musi probehnout). Zadny hacek/timer/zapis — jen datovy patch pri bootu. */
#define KG_N 10
static const uint32_t kg_tgt[KG_N] = { 0xFF30E470u, 0xFF30E3B4u, 0xFF30E764u, 0xFF30E5C4u, 0xFF30E51Cu,
                                       0xFF30F070u, 0xFF30F638u, 0xFF30F72Cu, 0xFF30E990u, 0xFF30E674u };
static const char *const kg_nm[KG_N] = { "create", "open", "write", "read", "remove", "mkdir", "find1", "findn", "size", "seek" };
static uint32_t kg_lit[KG_N]; static int kg_ret[KG_N] = { -99, -99, -99, -99, -99, -99, -99, -99, -99, -99 };
static volatile uint32_t kg_on = 0;                 /* 1 = od vypinace, 2 = az po SHUT_REQ (fallback / konec REC) */
static volatile void *kg_test_task = 0; static int kg_test = -1, kg_inst = 0;
static volatile uint32_t kg_pass[KG_N], kg_blk[KG_N];
typedef uint32_t (*kg_fn)(uint32_t, uint32_t, uint32_t, uint32_t);
#define KG_GATE(i) static uint32_t kg_g##i(uint32_t a, uint32_t b, uint32_t c, uint32_t d) { \
    if (kg_on || (kg_test_task && (void *)current_task == kg_test_task)) { kg_blk[i]++; return 0xFFFFFFFFu; } \
    kg_pass[i]++; return ((kg_fn)kg_tgt[i])(a, b, c, d); }
KG_GATE(0) KG_GATE(1) KG_GATE(2) KG_GATE(3) KG_GATE(4) KG_GATE(5) KG_GATE(6) KG_GATE(7) KG_GATE(8) KG_GATE(9)
static const kg_fn kg_g[KG_N] = { kg_g0, kg_g1, kg_g2, kg_g3, kg_g4, kg_g5, kg_g6, kg_g7, kg_g8, kg_g9 };
static void kg_install(void)
{
    const uint32_t lo = 0x00069500u, hi = 0x00069500u + 0x74ED0u;   /* .text jadra ML (autoexec.bin bez hlavicky) */
    for (int i = 0; i < KG_N; i++) {
        uint32_t hit = 0, n = 0;
        for (uint32_t a = lo + 4u; a < hi; a += 4u) if (MEM(a) == kg_tgt[i] && MEM(a - 4u) == 0xE51FF004u) { hit = a; n++; }
        kg_lit[i] = hit;
        /* PRIMY zapis datoveho slova (ne patch_memory): sloty spravce patchu jsou plne (ui „patch ret 4“ = E_PATCH_TOO_MANY_PATCHES);
         * jedna 32bit zapis je atomicka ⇒ soubezne volani vidi starou nebo novou adresu, obe platne. Literal se cte datovym cyklem. */
        if (n == 1u) { MEM(hit) = (uint32_t)kg_g[i]; sync_caches(); kg_ret[i] = (MEM(hit) == (uint32_t)kg_g[i]) ? 0 : -1; }
        else kg_ret[i] = -(int)(n + 10u);   /* −10 = nenalezeno, −12+ = vic vyskytu ⇒ NEpatchovat */
        if (kg_ret[i] == 0) kg_inst++;
    }
    /* SAMOTEST: jen v teto uloze brana blokuje ⇒ FIO_GetFileSize musi vratit chybu a pripocist blokaci, Canon se nevola */
    if (kg_ret[8] == 0) { uint32_t sz = 0; kg_test_task = (void *)current_task; int r = FIO_GetFileSize("ML/LOGS/BOOTFIX.TXT", &sz);
                          kg_test = (r != 0 && kg_blk[8] == 1u) ? 1 : 0; kg_test_task = 0; kg_blk[8] = 0; }
}
static int kg_text(char *b, int n)   /* do KONFIG radku */
{
    uint32_t p = 0, k = 0; for (int i = 0; i < KG_N; i++) { p += kg_pass[i]; k += kg_blk[i]; }
    int r = snprintf(b, n, " | FX97 brana %d/%d test %s on %d pruchodu %d blok %d", kg_inst, KG_N, kg_test == 1 ? "OK" : kg_test == 0 ? "SELHAL" : "-", (int)kg_on, (int)p, (int)k);
    for (int i = 0; i < KG_N && r < n - 24; i++) if (kg_ret[i] != 0) r += snprintf(b + r, n - r, " %s:%d", kg_nm[i], kg_ret[i]);
    return r;
}
/* FX97: FX82 sonda (HP timer pp_tick od vypinace do SHUT_REQ) porusuje feedback-po-vypinaci-zadny-timer — default VYP, 1 = diagnostika */
static volatile uint32_t __attribute__((used, section(".data"))) fx_pwr_probe = 0;
static int fx_pwr_ret = -99; static volatile uint32_t fx_pwr_undo = 0;
static void api_hw_fast_stop(void);   /* FX152: predbezna deklarace (definice u API prehravace) */
static void fx_pwr_hook(uint32_t *regs, uint32_t *stack, uint32_t pc)
{
    struct event *e = (struct event *)regs[0];
    if (!e || e->type != 0) return;
    int p = e->param;
    if (p != 95 && p != 91 && p != 89) return;
    if (!kg_on && !RECORDING) kg_on = 1;   /* FX97: od teto chvile ML na kartu nesahne (brana v jadre ML) — PRVNI, pred cimkoli dalsim */
    if (!fx_pwr_ev) { fg_win_t = (uint32_t)get_ms_clock() | 1u; fg_st0 = fg_state(); fx95_pidx0 = MEM(0x26D48u); }   /* FX49: okno hlidace karty od 1. udalosti vypinace; FX55 stav LV/Shrek */
    /* FX81 (10.10., R3 plan z 08.10.): fx_pwr_ev != 0 = PWR BYPASS vsech hooku FIRE (sslt/engio/edo/rov/sed/ssd/pya/slr/shw) — Canon LV zastavi
     * do 60 ms po vypinaci (FIOGRD lv 0), ale shutreq nikdy neprijde a nase ulohy po ~2 s uz nebezi (Canon smycka s vyssi prioritou mezi koncem LV
     * a vypnutim); s „1x3 LV fix“ VYP vypnuti projde, EEKO patch vyvracen (FX80 A/B). Jako pl_fast_stop u prehravace: od vypinace Canon dostane
     * svuj vlastni LV (zadne substituce), zadne cekani, zadne FIO. Plati do restartu. */
    fx_pwr_ev = (uint32_t)p;
    a1o_on = 0;   /* FX153: osa a1 vypnout (jen priznak; a1o_ev navic hlida fx_pwr_ev) */
    a1_fast = 0; a1w_act = 0; a1w_on = 0;   /* FX154: jen priznaky */
    a1_v1 = 0;                              /* FX155: jen priznak */
    if (fx_pwr_nofs && fx94_as0 < 0) {   /* FX94: jadro ML pri SHUT_REQ bez operaci se soubory (jen RAM; autosave PRVNI ⇒ module.autoload=1 se nikdy neulozi) */
        fx94_as0 = config_autosave; fx94_ad0 = module_autoload_disabled;
        config_autosave = 0; module_autoload_disabled = 1;
    }
    if (fx_pwr_probe && !pp_on && DBG(DBG_CARDGRD)) { pp_on = 1; pp_n = 0; pp_last_beat = pp_beat; pp_beat_n = 0; SetHPTimerAfterNow(100000, pp_tick, pp_tick, 0); }   /* FX82 */
    /* HP timery / zbrojeni HW cesty prehravace zastavi cl->power ⇒ pl_fast_stop ⇒ api_hw_fast_stop (nize) */
    /* FX90 (10.10. vecer, user: „jiny pristup“): jediny tvrdy fakt dne = „1x3 LV fix OFF“ v menu ⇒ vypnuti ciste. Diff lvfix_off_tick vs tento hacek:
     * off-cesta vraci VSECHNA ulozena slova te2 (vcetne V desqueeze +34/+40/+44, ktere fx40_te2_restore nechava na FIRE hodnotach), nuluje pripravu
     * (te2p_n, pset_armed) a vraci okno histogramu Canonu (hist_win_tick(0)). Hacek delal jen podmnozinu ⇒ od vypinace udelat PRESNE to, co LV fix OFF. */
    /* FX93: default fx_pwr_restore=0 ⇒ NEVRACET nic (nechat zive-koherentni desqueezed stav dojet; viz komentar u fx_pwr_restore).
     * fx_pwr_restore=1 ⇒ stare chovani FX90 (vratit vse na nativni) = diagnostika / navrat. */
    if (fx_pwr_restore) {
        fx40_why = 4; eeko_crop_patch(0);
        lcd_out = 0; lcd_w = 0; te2_geo = -2;
        if (te2s_n) { for (uint32_t i = 0; i < te2s_n; i++) for (int k = 0; k < TE2S_N; k++) MEM(te2s_rw[i] + te2s_off[k]) = te2s_w[i][k]; te2s_n = 0; fx_pwr_undo++; }
        te2p_n = 0; pset_armed = 0; hist_win_tick(0);
    }
    if (x5a1_on) { x5a1_cnt = 0; api_hw_fast_stop(); x5a1_on = 0; hg = &hg_13; }   /* X5A (FX152): krok testeru s HW cestou v x5 ⇒ v hacku udalosti OKAMZITE vratit smerovani
                                                                                  * Canonu (= pl_fast_stop prehravace PL29–31: jen zapisy registru + p1/p2, zadne cekani/FIO/timer) */
    if (cl && cl->power) cl->power(p);
}
/* FX8 POJISTKA (06.10., user: zaseknuta LCD vetev ⇒ foťák nejde vypnout, baterka): patch zapnuty a adresa ch5 (C0F04508) 2 s beze zmeny
 * ⇒ patch pryc, te2 radky zpet, fx8_off (do vypnuti uz ne), lv_bounce. Mimo x1 (x5/x10) patch hned pryc (zdroj 6 by rozbil zoom). */
static volatile uint32_t fx8_trip = 0;
/* FX17 PASIVNE: stav EEKO LCD vetve (0x01E8053C) pri zaseku / po 15 s zdravi — 1× do BOOTFIX az kdyz LV bezi a nevypina se */
static uint32_t fx17_st[12]; static volatile uint32_t fx17_have = 0, fx17_wt = 0, fx17_done = 0, fx17_t0 = 0;
static void fx17_snap(uint32_t now, int stall)
{
    #define U(a) (*(volatile uint32_t *)((a) | 0x40000000u))
    uint32_t mi1 = U(0x01E8053Cu + 0x10u), mi2 = U(0x01E8053Cu + 0x14u), ar = 0x01E4C52Cu + mi1 * 0x488u + mi2 * 0xE8u;
    fx17_st[0] = (uint32_t)stall; fx17_st[1] = U(0x01E80548u); fx17_st[2] = U(0x01E8053Cu + 0x18u); fx17_st[3] = U(0x01E8053Cu + 0x1Cu);
    fx17_st[4] = U(0x01E8053Cu + 0x20u); fx17_st[5] = U(0x01E8053Cu + 0x28u); fx17_st[6] = U(0x01E8053Cu + 0x2Cu); fx17_st[7] = (mi1 << 16) | mi2;
    fx17_st[8] = U(ar + 0xCCu); fx17_st[9] = U(ar + 0xD0u); fx17_st[10] = U(0x01E81F74u + 4u); fx17_st[11] = U(0x01E81F74u + 0x10u);
    #undef U
    fx17_have = 1; fx17_wt = now + 3000u;
}
static void fx17_write(uint32_t now)
{
    if (!fx17_have || fx17_done || (int32_t)(now - fx17_wt) < 0 || !lv || ml_shutdown_requested || !fio_ok()) return;
    fx17_done = 1;
    FILE *f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT"); if (!f) return;
    char b[520]; int n = snprintf(b, sizeof(b), "t=%d FX17 %s | maska %x | vetve LCD %d platno %d hdmi %d | +28 konfig %x +2C spusteno %x | mi %x | radek +CC %d +D0 %d | out %dx%d | hacek vypinace %d"
        " | FX62 fit %d te2 %d lcd_out %d | 11588 %x 11590 %x 11308 %x 11314 %x 112C8 %x 110C0 %x | hacky FX65 he %d dla %d dlb %d FX59 slurp %d\n",
        (int)now, fx17_st[0] ? "ZASEK" : "ZDRAVY 15 s", (unsigned)fx17_st[1], (int)fx17_st[2], (int)fx17_st[3], (int)fx17_st[4], (unsigned)fx17_st[5], (unsigned)fx17_st[6],
        (unsigned)fx17_st[7], (int)fx17_st[8], (int)fx17_st[9], (int)fx17_st[10], (int)fx17_st[11], fx_pwr_ret,
        fit169, te2_geo, (int)lcd_out, (unsigned)MEM(0xC0F11588u), (unsigned)MEM(0xC0F11590u), (unsigned)MEM(0xC0F11308u), (unsigned)MEM(0xC0F11314u),
        (unsigned)MEM(0xC0F112C8u), (unsigned)MEM(0xC0F110C0u), he_ret, dla_ret, dlb_ret, slr_ret);
    if (n > (int)sizeof(b) - 1) n = (int)sizeof(b) - 1;
    n += snprintf(b + n, sizeof(b) - n, "FX76 pamet: malloc %d, AllocateMemory %d\n", GetFreeMemForMalloc(), GetFreeMemForAllocateMemory()); FIO_WriteFile(f, b, n); FIO_CloseFile(f);
}
static void fx8_step(uint32_t now)
{
    static uint32_t lp = 0, same = 0;
    fx17_write(now);
    et_step(now);   /* FX20 */
    /* FX24 (#16): 2× jednorazovy vypis ZOBRAZOVANEHO LCD bufferu pri bezici orezove ceste (12 s a 12,5 s od patche) ⇒ FXV1/2.422 + meta do BOOTFIX
     * (video FX22/FX23: ruzovy, stridave radky, zkoseni — rozteč 720 to nebyla) ⇒ pixel po pixelu: format / prokladani / rozteč. */
    {   static int nd = 0; static uint32_t lt = 0;
        if (DBG(DBG_LCDDUMP) && eeko_crop_on && nd < 2 && fx17_t0 && now - fx17_t0 > 12000u && (!lt || now - lt >= 500u) && lv && !LV_PAUSED && !gui_menu_shown() && fio_ok()) {
            struct vram_info *v = get_yuv422_vram();
            if (v && v->vram) {
                /* FX27: VSECHNY 4 display buffery (bars_fill db[]) — FX24 vypis get_yuv422_vram byl SPRAVNY, LCD ukazoval ruzove pruhy ⇒ ktery buffer displej skenuje / kam pise platno */
                static const uint32_t db[4] = { 0x47000000u, 0x470AF000u, 0x4715E000u, 0x4B546800u };
                if (nd == 0) for (int q = 0; q < 4; q++) { char fq[24]; snprintf(fq, sizeof(fq), "ML/LOGS/FXD%d.422", q); FILE *fz = FIO_CreateFile(fq); if (fz) { FIO_WriteFile(fz, (void *)db[q], 720u * 2u * 480u); FIO_CloseFile(fz); } }
                char fn[24]; snprintf(fn, sizeof(fn), "ML/LOGS/FXV%d.422", nd + 1);
                FILE *f = FIO_CreateFile(fn);
                if (f) { FIO_WriteFile(f, v->vram, v->pitch * v->height); FIO_CloseFile(f); }
                FILE *g = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT");
                if (g) { char b[160]; int n = snprintf(b, sizeof(b), "t=%d FX24 LCD vypis %d: vram %x w %d pitch %d h %d | ch5 %x | maska %x\n", (int)now, nd + 1, (unsigned)v->vram,
                         v->width, v->pitch, v->height, (unsigned)MEM(0xC0F04508u), (unsigned)(*(volatile uint32_t *)0x41E80548u)); FIO_WriteFile(g, b, n); FIO_CloseFile(g); }
                nd++; lt = now ? now : 1u;
            }
        }
    }
    if (!eeko_crop_on) { same = 0; return; }
    if (!fx17_t0) fx17_t0 = now ? now : 1u;
    if (!fx17_have && now - fx17_t0 > 15000u && lv && !LV_PAUSED) fx17_snap(now, 0);
    if (ml_shutdown_requested || (FX8_SRC && lv_dispsize != 1)) { if (eeko_crop_on) fx40_why = ml_shutdown_requested ? 6u : 40u + (uint32_t)lv_dispsize; eeko_crop_patch(0); same = 0; return; }
    /* FX45 (07.10., user: po navratu na 4.1K 16:9 vzdy opravena varianta): pri zoomu patch + te2 NECHAT — oba patche jen rozsiruji Canonovu
     * podminku mi1 == 5/6 (x5/x10) na >= 1 ⇒ v x5/x10 beze zmeny chovani (pravidlo „mimo x1 pryc“ platilo pro patch zdroje FX8_SRC).
     * crop_rec aplikuje preset zoomem x1→x5→x1 ⇒ x1 init (prikaz 2) si nacte orez + patch jako pri bootu. V zoomu jen bez pojistky. */
    if (lv_dispsize != 1) { same = 0; return; }   /* FX9: i pri vypinani */
    if (!lv || LV_PAUSED || gui_menu_shown()) { same = 0; return; }
    uint32_t p = MEM(0xC0F04508u);
    if (p == lp) same++; else same = 0;
    lp = p;
    if (same < 10u) return;
    same = 0; fx8_trip++; fx8_off = 1;
    if (!fx17_have) fx17_snap(now, 1);   /* FX17: stav PRED vracenim patche */
    if (et_phase == 'B') et_stop(now);   /* FX20: konec faze B (zasek) */
    fx40_why = 5; eeko_crop_patch(0);
    lcd_w = 0; hist_win_tick(1);   /* FX22: okno histogramu zpet na 720 (bezna cesta) */
    for (uint32_t i = 0; i < te2s_n; i++) { MEM(te2s_rw[i] + 0x10u) = te2s_w[i][14]; MEM(te2s_rw[i] + 0x14u) = te2s_w[i][15];
        MEM(te2s_rw[i] + 0x18u) = 1u; MEM(te2s_rw[i] + 0x1Cu) = 1u;   /* FX19: inst1 zpet na FIRE stav (H nativ, V 1/1 = B1477) */
        MEM(te2s_rw[i] + 0x30u) = te2s_w[i][10]; MEM(te2s_rw[i] + 0x38u) = te2s_w[i][11]; MEM(te2s_rw[i] + 0x3Cu) = te2s_w[i][12]; }   /* FX26: H decim/frakce zpet (FX25: po pojistce „mixer“ s 90/119) */
    for (uint32_t i = 0; i < te2s_n; i++) MEM(te2s_rw[i] + 0xD0u) = te2s_w[i][13];   /* FX17: topologie platna zpet (jinak platno bez orezu = nic nespusti) */   /* FX9: te2 NEvracet (bez patche se pole orezu nepouzivaji; navrat nativnich radku + hned bounce = rozsypany obraz FX8) */
    if (fio_ok()) { FILE *f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT"); if (f) { char b[120]; int n = snprintf(b, sizeof(b), "t=%d FX8 POJISTKA: ch5 %x stoji 2 s ⇒ patch pryc, te2 zpet, lv_bounce\n", (int)now, (unsigned)p); FIO_WriteFile(f, b, n); FIO_CloseFile(f); } }
    et_start('C', now);   /* FX20: reference x1 bez patche vc. reinitu */
    lv_bounce();
}
static void wd_step(uint32_t now, int sec)   /* BETA9: 5×/s registry, 1×/s statistika developu */
{
    fx7d_step(now);   /* FX7d */
    fx8_step(now);    /* FX8 */
    static uint32_t prev[WD_NR]; static int frames_bad = 0;
    fx5_step(now);   /* FX5 */
    if (sec) {
        uint32_t late = wd_late; wd_late = 0; wd_fps = late;       /* snimku/s s oknem STOP→START > 2700 us (info) */
        if (late > wd_late_max) wd_late_max = late;
        uint32_t df = dv_full, dp = dv_part, dd = dv_drop, dox = dv_other; dv_full = dv_part = dv_drop = dv_other = 0;
        dv_s_full = df; dv_s_part = dp; dv_s_drop = dd; dv_s_other = dox;
        uint32_t fr = df + dp + dd + dox; frames_bad = (fr >= 10u && df * 2u < fr);   /* < 1/2 snimku celych */
        /* PLAY4e: STOJICI OBRAZ — develop muze bezet nad zaseklou pyramidou (registry i radky OK, obraz stoji). Otisk 64 Y vzorku
         * posledne dopsaneho develop bufferu; zivy obraz ma vzdy sum ⇒ otisk se meni. 2 s beze zmeny ⇒ zamrzly (duvod 4). */
        {   static uint32_t prev_h = 0, same_s = 0;
            uint32_t p = dv_lastp, base = (p >= 0x0C580000u && p < 0x0C580000u + 0x880000u) ? 0x4C580000u : 0x51680000u, h = 0;
            uint32_t hh[2] = { 0, 0 };   /* CL10: zvlast nad / pod radkem 1318 (nativni vyska Canonu / rozsireni FIRE) */
            for (int k = 0; k < 64; k++) { uint8_t v = ((volatile uint8_t *)base)[(uint32_t)(k * 35 + 40) * 3808u + 1u + (uint32_t)(k & 15) * 234u];
                h = h * 31u + v; int q = (k * 35 + 40) >= 1318; hh[q] = hh[q] * 31u + v; }
            if (h == prev_h) same_s++; else same_s = 0;
            prev_h = h; wd_frozen = (same_s >= 2u);
            {   static uint32_t ph[2], ss[2];
                for (int q = 0; q < 2; q++) { if (hh[q] == ph[q]) ss[q]++; else ss[q] = 0; ph[q] = hh[q]; }
                fz_half = (ss[0] >= 2u ? 1u : 0u) | (ss[1] >= 2u ? 2u : 0u); }
        }
    }
    if (!WD_ON || !wd_menu || ser_on || !lvfix_on || !lv || LV_PAUSED || lv_dispsize != 1 || gui_menu_shown() || !pset_armed || !init_gate())
        { wd_okrun = 0; wd_badrun = 0; return; }
    uint32_t cur[WD_NR]; int same = 1;
    for (int i = 0; i < WD_NR; i++) { cur[i] = shamem_read(wd_reg[i]); if (cur[i] != prev[i]) same = 0; prev[i] = cur[i]; }
    if (!wd_have) {
        if (RECORDING) return;                                  /* ucit jen mimo REC */
        if (same && !frames_bad) { if (++wd_okrun >= 15u) { for (int i = 0; i < WD_NR; i++) wd_good[i] = cur[i]; wd_mask = (1u << WD_NR) - 1u; wd_have = 1; } }   /* 3 s */
        else wd_okrun = 0;
        return;
    }
    uint32_t why = frames_bad ? 3u : (wd_frozen && !e3_left && !e2_arm ? 4u : 0u), wr = 0;
    for (int i = 0; i < WD_NR && !why; i++) if ((wd_mask & (1u << i)) && cur[i] != wd_good[i]) { why = 2; wr = wd_reg[i]; }
    if (!why) { wd_badrun = 0; return; }
    if (++wd_badrun < 2u) return;                              /* odchylka 2 kontroly = 0,4 s */
    if (RECORDING) {                                           /* za REC NEopravovat (reinit by ukoncil zaznam) */
        if (!wd_pend) { wd_pend = 1; wd_warn_n++; wd_why = why; wd_why_reg = wr;
            NotifyBox(3000, "1x3 LV glitch - fix after REC"); }
        return;
    }
    if (wd_last_t && now - wd_last_t < 5000u && !wd_pend) return;   /* max 1 oprava / 5 s */
    wd_why = why; wd_why_reg = wr; wd_last_t = now;
    if (lv_bounce()) { wd_n++; wd_pend = 0; }
}
/* ═══ PL39 — NACITACI OBRAZOVKA PO ZAPNUTI + KONTROLA STARTU FIRE ═══════════════════════════════════════
 * Cerna obrazovka „Magic Lantern“ + „Loading“ od nacteni modulu, dokud FIRE nahled neni zdravy: develop cele snimky (>= 2200 r.)
 * >= 12/s 2 s po sobe, obraz nestoji. Mimo 1x3 / FIRE OFF: az LV bezi 1 s. Nezdravy 5 s ⇒ reinit LV (max 2×) + zapis BOOTFIX.TXT
 * s duvodem a registry, ktere se lisi od reference ML/DATA/FIREREF.TXT (ulozi se pri prvnim zdravem startu). Strop 15 s. */
static CONFIG_INT("lvfix.bootscr", bs_on, 1);
void PauseLiveView(void); int ResumeLiveView(void);
static volatile uint32_t bs_pr_n = 0;
static volatile int bs_active = 1, bs_closing = 0; static volatile uint32_t bs_close_t = 0; static volatile uint32_t bs_t0 = 0, bs_lv0 = 0, bs_ok_s = 0, bs_fix_n = 0, bs_last_sec = 0;
static void bs_regs_log(const char *why)
{
    if (!fio_ok()) return;   /* CL2: i cteni FIREREF ne za REC / startu REC */
    uint32_t ref[WD_NR]; int have = 0;
    {   char b[400]; memset(b, 0, sizeof(b));
        if (read_file("ML/DATA/FIREREF.TXT", b, sizeof(b) - 1) > 0) { char *q = b; have = 1;
            for (int i = 0; i < WD_NR; i++) { ref[i] = (uint32_t)strtoul(q, &q, 16); if (!q || !*q) { if (i < WD_NR - 1) have = 0; break; } } } }
    FILE *f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT"); if (!f) return;
    char b[700]; int n = snprintf(b, sizeof(b), "t=%d %s | rows %d full/s %d part %d drop %d other %d frozen %d armed %d 6804 %x | odlisne od reference:", (int)get_ms_clock(), why,
        (int)dv_lastrows, (int)dv_s_full, (int)dv_s_part, (int)dv_s_drop, (int)dv_s_other, (int)wd_frozen, (int)pset_armed, (unsigned)shamem_read(0xC0F06804u));
    if (!have) n += snprintf(b + n, sizeof(b) - n, " (reference zatim neni)");
    else for (int i = 0; i < WD_NR; i++) { uint32_t v = (uint32_t)shamem_read(wd_reg[i]); if (v != ref[i]) n += snprintf(b + n, sizeof(b) - n, " %x:%x(ref %x)", (unsigned)(wd_reg[i] & 0xFFFFFu), (unsigned)v, (unsigned)ref[i]); }
    n += snprintf(b + n, sizeof(b) - n, "\n"); FIO_WriteFile(f, b, n); FIO_CloseFile(f);
}
static void bs_ref_save(void)
{
    uint32_t sz; if (FIO_GetFileSize("ML/DATA/FIREREF.TXT", &sz) == 0) return;
    FIO_CreateDirectory("ML/DATA"); FILE *f = FIO_CreateFile("ML/DATA/FIREREF.TXT"); if (!f) return;
    char b[400]; int n = 0; for (int i = 0; i < WD_NR; i++) n += snprintf(b + n, sizeof(b) - n, "%x ", (unsigned)shamem_read(wd_reg[i]));
    n += snprintf(b + n, sizeof(b) - n, "\n"); FIO_WriteFile(f, b, n); FIO_CloseFile(f);
}
void canon_gui_disable_front_buffer(int); void canon_gui_enable_front_buffer(int);
static int bs_fb_off = 0;
void bmp_draw_to_idle(int); void bmp_idle_copy(int, int); static void bs_text(uint32_t now);
/* PX5: ld_dots / LD_X (tecky „Loading“) = lvfix_api.h (spolecne s lvplay) */
/* PL46: DIAGNOSTIKA PROBLIKNUTI — hacky (jen zaznam casu) na ML bmp_off/bmp_on/clrscr/redraw/canon_gui_enable/disable_front_buffer
 * po dobu boot screen + nase udalosti (reinit, prekresleni hlidacem, bmp_on hlidacem, lv zmena). Zapis do BOOTFIX.TXT pri konci. */
#define BE_N 96
static uint16_t be_t[BE_N]; static uint8_t be_k[BE_N]; static volatile uint32_t be_n = 0;
static const char *const be_name[] = { "bmp_off", "bmp_on", "clrscr", "redraw", "fb_ENABLE", "fb_disable", "REINIT", "nase_prekresleni", "nase_bmp_on", "lv=1", "lv=0", "paused", "resume" };
static void be_add(int k) { if (!bs_active) return; uint32_t i = be_n++; if (i < BE_N) { be_t[i] = (uint16_t)(((uint32_t)get_ms_clock()) / 10u); be_k[i] = (uint8_t)k; } }
static void be_h0(uint32_t *r, uint32_t *s, uint32_t pc) { be_add(0); }
static void be_h1(uint32_t *r, uint32_t *s, uint32_t pc) { be_add(1); }
static void be_h2(uint32_t *r, uint32_t *s, uint32_t pc) { be_add(2); }
static void be_h3(uint32_t *r, uint32_t *s, uint32_t pc) { be_add(3); }
static void be_h4(uint32_t *r, uint32_t *s, uint32_t pc) { be_add(4); }
static void be_h5(uint32_t *r, uint32_t *s, uint32_t pc) { be_add(5); }
/* PL53: adresy podle SYMBOLU jadra (driv natvrdo z jadra na karte 2024Mar27: 0x79FA0, 0x79F48, 0x790F0, 0xA1CFC, 0x89FEC, 0x89FB4).
 * S jinym autoexec (CORE_BARS2) pevne adresy trefily cizi kod => ERR70 hJpegMemSuite po startu. */
static uint32_t be_addr[6];
static void be_addr_init(void)
{
    be_addr[0] = (uint32_t)&bmp_off;
    be_addr[1] = (uint32_t)&bmp_on;
    be_addr[2] = (uint32_t)&clrscr;
    be_addr[3] = (uint32_t)&redraw;
    be_addr[4] = (uint32_t)&canon_gui_enable_front_buffer;
    be_addr[5] = (uint32_t)&canon_gui_disable_front_buffer;
}
static int be_ret[6] = { -99, -99, -99, -99, -99, -99 };
/* PL47: PL46 diagnostika ⇒ blik = ML redraw pri NotifyBoxHide (hlaska SD overclock, ~6 s): clrscr ×3 + canon_gui_enable_front_buffer.
 * Po dobu boot screen z obou funkci prazdne funkce (1. instrukce = bx lr), na konci vratit. Diag hacky jen na bmp_off/bmp_on/redraw. */
static int be_nop_ret[3] = { -99, -99, -99 };
#define BE_NOTIFYBOX ((uint32_t)&NotifyBox)   /* PL49: hlaska sd_uhs = nop po dobu boot screen; PL53: podle symbolu (driv 0x89C68) */
static void be_install(void)
{
    be_addr_init();
    void (*const h[6])(uint32_t *, uint32_t *, uint32_t) = { be_h0, be_h1, be_h2, be_h3, be_h4, be_h5 };
#if LVFIX_DIAG   /* FX178: 4 diagnosticke haky (jen zaznam udalosti boot screen) za LVFIX_DIAG — FX177 [M] „sloty volne 0“ v dobe initu ui; 3 funkcni nopy PL47 zustavaji */
    for (int i = 0; i < 6; i++) if (i != 2 && i != 4) be_ret[i] = patch_hook_function(be_addr[i], MEM(be_addr[i]), h[i], "lvfix: boot blik diag");
#else
    (void)h;
#endif
    be_nop_ret[0] = patch_instruction(be_addr[2], MEM(be_addr[2]), 0xE12FFF1Eu, "lvfix boot: clrscr = nop");
    be_nop_ret[1] = patch_instruction(be_addr[4], MEM(be_addr[4]), 0xE12FFF1Eu, "lvfix boot: canon fb enable = nop");
    be_nop_ret[2] = patch_instruction(BE_NOTIFYBOX, MEM(BE_NOTIFYBOX), 0xE12FFF1Eu, "lvfix boot: NotifyBox = nop");
}
static void be_remove(void)
{
    for (int i = 0; i < 6; i++) if (be_ret[i] == 0) { unpatch_memory(be_addr[i]); be_ret[i] = -98; }
    for (int k = 0; k < 2; k++) if (be_nop_ret[k] == 0) { unpatch_memory(be_addr[k ? 4 : 2]); be_nop_ret[k] = -98; }
    if (be_nop_ret[2] == 0) { unpatch_memory(BE_NOTIFYBOX); be_nop_ret[2] = -98; }
}
static void be_dump(void)
{
    FILE *f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT"); if (!f) return;
    static char b[3072]; int n = snprintf(b, sizeof(b), "=== BOOT SCREEN udalosti (cas x10 ms od zapnuti), hacky %d %d %d %d %d %d nop %d %d %d, celkem %d:", be_ret[0], be_ret[1], be_ret[2], be_ret[3], be_ret[4], be_ret[5], be_nop_ret[0], be_nop_ret[1], be_nop_ret[2], (int)be_n);
    for (uint32_t i = 0; i < be_n && i < BE_N && n < (int)sizeof(b) - 40; i++) n += snprintf(b + n, sizeof(b) - n, " %d:%s", (int)be_t[i], be_name[be_k[i]]);
    n += snprintf(b + n, sizeof(b) - n, "\n"); FIO_WriteFile(f, b, n); FIO_CloseFile(f);
}
static void bs_draw(uint32_t now)
{
    if (gui_menu_shown()) return;
    BMP_LOCK( bmp_draw_to_idle(1); bmp_fill(COLOR_BLACK, 0, 0, 720, 480); bs_text(now); bmp_idle_copy(1, 0); bmp_draw_to_idle(0); )   /* PL45: jako EOS M slim — skryty buffer, pak cely najednou */
}
static void bs_text(uint32_t now)
{
    bmp_printf(FONT(FONT_LARGE, COLOR_WHITE, COLOR_BLACK), 360 - bmp_string_width(FONT(FONT_LARGE, COLOR_WHITE, COLOR_BLACK), "Magic Lantern") / 2, 190, "Magic Lantern");
    ld_dots(FONT(FONT_MED, COLOR_GRAY(60), COLOR_BLACK), LD_X(FONT(FONT_MED, COLOR_GRAY(60), COLOR_BLACK), "Loading"), 250, "Loading", now);   /* PX5 */
}
int bmp_is_on(void); uint8_t bmp_getpixel(int x, int y);
static volatile uint32_t bs_redraw_n = 0, bs_bmpon_n = 0;
static void bs_task(void *unused)   /* PL43: hlidac kazdych 25 ms — BMP vrstva zapnuta? kontrolni body cerne? jinak hned prekreslit */
{
    static const short px[8][2] = { { 4, 4 }, { 715, 4 }, { 4, 475 }, { 715, 475 }, { 360, 40 }, { 360, 440 }, { 100, 240 }, { 620, 240 } };
    if (!bs_fb_off) { canon_gui_disable_front_buffer(0); bs_fb_off = 1; }   /* Canon nekresli (ramecek zoomu, ikony) */
    uint32_t lt = 0;
    while (bs_active && bs_on) {
        uint32_t now = (uint32_t)get_ms_clock();
        if (gui_menu_shown()) { msleep(50); continue; }
        if (!bmp_is_on()) { be_add(8); bmp_on(); bs_bmpon_n++; }
        int bad = 0; for (int k = 0; k < 8 && !bad; k++) if (bmp_getpixel(px[k][0], px[k][1]) != COLOR_BLACK) bad = 1;
        {   static int pl = -1, pp = -1; int l = lv ? 1 : 0, ps = LV_PAUSED ? 1 : 0; if (l != pl) { be_add(l ? 9 : 10); pl = l; } if (ps != pp) { if (pp >= 0) be_add(ps ? 11 : 12); pp = ps; } }
        if (bs_closing) { static int cl = 0; if (!cl) { cl = 1; BMP_LOCK( bmp_draw_to_idle(1); bmp_fill(COLOR_BLACK, 0, 0, 720, 480); bmp_idle_copy(1, 0); bmp_draw_to_idle(0); ) } msleep(25); continue; }   /* PL49: cista cerna bez textu */
        if (bad || !lt) { if (bad) be_add(7); bs_draw(now); lt = now; if (bad) bs_redraw_n++; }   /* PL48: jen kdyz je potreba (ne kazdych 500 ms) */
        else {   /* jen text (spinner) */
            ld_dots(FONT(FONT_MED, COLOR_GRAY(60), COLOR_BLACK), LD_X(FONT(FONT_MED, COLOR_GRAY(60), COLOR_BLACK), "Loading"), 250, "Loading", now);   /* PX5 */
        }
        msleep(25);
    }
}
static void bs_end(void) { { int a, m; tasks_count(&a, &m); FILE *f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT");
    if (f) { static char b[2400]; int n = snprintf(b, sizeof(b), "CL6 uloh po startu %d/%d (ML %d) | FX76 pamet: malloc %d, AllocateMemory %d\n", a, (int)task_max, m, GetFreeMemForMalloc(), GetFreeMemForAllocateMemory());
        n += fx95_konfig(b + n, (int)sizeof(b) - n - 2); if (n > (int)sizeof(b) - 2) n = (int)sizeof(b) - 2; b[n++] = '\n';   /* FX95: konfigurace kazdeho startu */
        FIO_WriteFile(f, b, n); FIO_CloseFile(f); } }
    be_dump(); be_remove(); bs_active = 0; if (!gui_menu_shown()) bmp_fill(COLOR_EMPTY, 0, 0, 720, 480); if (bs_fb_off) { if (!fb_by_bounce) canon_gui_enable_front_buffer(0); bs_fb_off = 0; } bars_burst((uint32_t)get_ms_clock()); }
static void bootscr_step(uint32_t now)
{
    if (!bs_active) return;
    if (!bs_on) { bs_active = 0; return; }
    if (bs_closing) { if (now - bs_close_t >= 150u) bs_end(); return; }
    if (!bs_t0) bs_t0 = now ? now : 1u;
    if (now - bs_t0 > 15000u) { bs_regs_log("STROP 15 s"); bs_end(); return; }   /* PL42: kresleni ve vlastni uloze bs_task (reinit blokuje rl_task ~1 s) */
    if (!lv && (is_play_mode() || now - bs_t0 > 2500u)) { bs_end(); return; }   /* foto bez LV / prehravani Canon: neblokovat */
    if (!lv || LV_PAUSED || RECORDING || gui_menu_shown()) { bs_lv0 = 0; bs_ok_s = 0; return; }
    if (!bs_lv0) { bs_lv0 = now ? now : 1u; return; }
    if (!lvfix_on || lv_dispsize != 1 || (!decl_gate() && now - bs_lv0 > 1500u)) { if (now - bs_lv0 >= 1000u) bs_end(); return; }   /* mimo FIRE / 1x3 */
    {   static uint32_t lastchk = 0; if (now - lastchk < 1000u) return; lastchk = now; }   /* dv_s_* se obnovuje 1×/s (wd_step) */
    int healthy = fire_healthy();
    if (healthy) { if (++bs_ok_s >= 2u) { bs_ref_save(); bs_closing = 1; bs_close_t = now; pyr_watch_until = now + 10000u; } return; }   /* FX64: po bootu 10 s hlidat trvale opakovani pyramidy */   /* PL49: nejdriv smazat text, konec az za 150 ms */
    bs_ok_s = 0;
    if (now - bs_lv0 >= 5000u && bs_fix_n < 2u) {
        bs_regs_log(bs_fix_n ? "NEZDRAVY - 2. reinit" : "NEZDRAVY - reinit");
        /* PL45: reinit bez zoomu — Pause/Resume LV (pri pauze je LV cerne pod nasi obrazovkou); PL44 display_off ⇒ horsi blikani.
         * 2. pokus az pres lv_bounce (zoom), kdyby Pause/Resume FIRE nezapnul. */
        int bb = 0; be_add(6);
        bb = lv_bounce();
        if (bb) { bs_fix_n++; bs_lv0 = 0; }
    }
}
/* ═══ PLAY1 — DIAGNOSTIKA PRO PREHRAVANI MLV PRES LV DEVELOP (pasivni) ════════════════════════════════
 * Agent Ghidra 28.09.: LV develop (EEKO) necte RAW, ale pyramidu SSLT L0..L4; per-snimek zprava 0x6C pro EEKO se predava
 * FUN_ff511004 (r0 = zprava, zasobnik, PRED memcpy/postem). Pole: L0 +0x1C/+0x20(+0x800), L1 +0x24/+0x28, L2 +0x2C/+0x30,
 * L3 +0x34/+0x38, L4 +0x3C/+0x40, YUV 0xD +0x44, OUT1 +0x48, HIST +0x14. Hook jen kopiruje 6 zprav po stisku tlacitka. */
#define PLY_ADDR 0xFF511004u
#define PLY_ORIG 0xE92D4070u   /* push {r4,r5,r6,lr} — overeno ROM1.BIN */
static int ply_ret = -1;
static volatile uint32_t ply_calls = 0, ply_arm = 0, ply_n = 0;
static uint32_t ply_msg[6][27], ply_us[6];
static volatile uint32_t e42_sub = 0, e42_msg = 0;   /* PLAY42 */
static volatile uint32_t e43_set = 0;   /* PLAY43: sada, kterou Shrek za testu pise (1 A, 2 B) */
static void ply_hook(uint32_t *regs, uint32_t *stack, uint32_t pc)
{
    if (x5g_arm && !fx_pwr_ev) {   /* X5Q (FX150R): RAW i L0 snimku n jsou hotove ⇒ adresy urovni Canonu (pred nasimi upravami) + cas, probudit ulohu testeru */
        uint32_t *mq = (uint32_t *)regs[0];
        if (mq && !((uint32_t)mq & 3u)) { x5g_mm[0] = mq[7]; x5g_mm[1] = mq[8]; x5g_mm[2] = mq[9]; x5g_mm[3] = mq[10]; }
        x5g_fc++; x5g_t = (uint32_t)get_us_clock();
        if (x5g_arm == 2u) { x5g_arm = 1u; x5g_got++; if (x5g_sem) give_semaphore(x5g_sem); }
    }
    {   /* X5T16: cteni proudu B L0/L1 tak, jak ho SSLT opravdu zapisuje (zivy S 0x567C8: B − A); Canon B = A + 0x800 (ROM tab 0xFF93F870) */
        uint32_t d0 = MEM(0x567C8u + 0xA4u) - MEM(0x567C8u + 0x90u), d1 = MEM(0x567C8u + 0xA8u) - MEM(0x567C8u + 0x94u);
        if (d0 == X5AB_OFF && d1 == X5AB_OFF) {
            uint32_t *mm = (uint32_t *)regs[0];
            if (mm && !((uint32_t)mm & 3u) && mm[8] == mm[7] + 0x800u && mm[10] == mm[9] + 0x800u) { mm[8] = mm[7] + X5AB_OFF; mm[10] = mm[9] + X5AB_OFF; x5ab_n++; }
            else x5ab_bad++;
        } else if (d0 == X5AB_OFF || d1 == X5AB_OFF) x5ab_skip++;
        if (x5t_w) {   /* X5L1d: jen zapamatovat adresy urovni (10 slov, zadny zapis) */
            uint32_t *mm = (uint32_t *)regs[0];
            if (mm && !((uint32_t)mm & 3u)) { for (int k = 0; k < 10; k++) x5py_adr[k] = mm[7 + k]; x5py_n++; x5pr_put(3u, 7u, x5pr_set(mm[7])); x5pr_put(4u, 8u, x5pr_set(mm[9])); }   /* X5L1k */
        }
        if (x5l1_live) {   /* X5L1: blok 0 = L1 ⇒ adresy urovni o 1 nahoru (mm[7..8] L0 A/B ← L1, …) — i za REC (zprava kazdy snimek) */
            uint32_t *mm = (uint32_t *)regs[0];
            if (mm && !((uint32_t)mm & 3u)) { for (int k = 7; k < 15; k++) mm[k] = mm[k + 2]; x5l1_n++; }
        }
    }
    if (RECORDING) return;   /* PL64: zprava developu kazdy snimek — za REC nic (prehravac/diag) */
    ply_calls++;
    /* PLAY42: DEVELOP SUBSTITUCE — Shrek pise za testu vzdy sadu B (0x507..), Canon ale posila developu sadu A ⇒ LCD zamrzle.
     * Zprava 0x6C: +0x1C..+0x40 = adresy urovni pyramidy L0..L4 (A 0x4B6..0x4C58, B = A + 0x5100000). Za testu A → B. */
    if (pn_learn && !e3_route) {   /* PL87: nativ — naucit adresy L0 obou sad (Canon je v zivem LV stridá) */
        uint32_t *mm = (uint32_t *)regs[0];
        if (mm && !((uint32_t)mm & 3u)) {
            uint32_t u = mm[7] & ~0x40000000u;
            if (u >= 0x1000u && u < 0x20000000u) {
                if (!pn_nL) { pn_L0[0] = u; pn_nL = 1; }
                else if (pn_nL == 1u && u != pn_L0[0]) { pn_L0[1] = u; pn_nL = 2; }
            }
        }
    }
    if (e3_route && hw_nat) {   /* PL87: substituce na naucene sady (1 = pn_L0[0], 2 = pn_L0[1]) */
        uint32_t *mm = (uint32_t *)regs[0];
        if (mm && !((uint32_t)mm & 3u)) {
            e42_msg++;
            uint32_t m7 = mm[7], ns = 0;
            pn_d(1u, m7, e43_set | ns << 8 | pn_same << 16);
        }
    }
    else if (e3_route && hg == &hg_x5) e42_msg++;   /* X5A (FX152): x5 — sady pyramidy alokuje/strida Canon sam (alloc ~192/s) ⇒ ZADNA substituce, jen pocet zprav */
    else if (e3_route) {
        uint32_t *mm = (uint32_t *)regs[0];
        if (mm && !((uint32_t)mm & 3u)) {
            e42_msg++;
            for (int k = 7; k <= 16; k++) {   /* PLAY43: na sadu, kterou Shrek skutecne pise (e43_set z ch13 pri STOPu: 1 = A, 2 = B) */
                uint32_t v = mm[k], u = v & ~0x40000000u;
                if (e43_set == 2u && u >= 0x0B600000u && u < 0x0C580000u) { mm[k] = v + 0x5100000u; e42_sub++; }
                if (e43_set == 1u && u >= 0x10700000u && u < 0x11680000u) { mm[k] = v - 0x5100000u; e42_sub++; }
            }
        }
    }
    if (!ply_arm || ply_n >= 6u) return;
    uint32_t *m = (uint32_t *)regs[0];
    if (!m || ((uint32_t)m & 3u)) return;
    uint32_t i = ply_n;
    for (int k = 0; k < 27; k++) ply_msg[i][k] = m[k];
    ply_us[i] = (uint32_t)get_us_clock();
    ply_n++;
}
static void ply_write(void)
{
    char fn[32]; uint32_t sz; int i;
    for (i = 0; i < 100; i++) { snprintf(fn, sizeof(fn), "ML/LOGS/LVP%02d.TXT", i); if (FIO_GetFileSize(fn, &sz) != 0) break; }
    if (i >= 100) return;
    FILE *f = FIO_CreateFile(fn); if (!f) return;
    static char b[4096]; int n = 0;
    n += snprintf(b + n, sizeof(b) - n, LVFIX_BUILD " %s | hook ret %d, volani %d | raw_buf MEM(0x25F50)=%x | pya_A %x %x %x %x %x | pya_B %x %x %x %x %x | DEV A %x B %x\n",
                  fn, ply_ret, (int)ply_calls, (unsigned)MEM(0x25F1Cu + 0x34u), (unsigned)pya_A[0], (unsigned)pya_A[1], (unsigned)pya_A[2], (unsigned)pya_A[3], (unsigned)pya_A[4],
                  (unsigned)pya_B[0], (unsigned)pya_B[1], (unsigned)pya_B[2], (unsigned)pya_B[3], (unsigned)pya_B[4], (unsigned)DEVA_BASE, (unsigned)DEVB_BASE);
    n += snprintf(b + n, sizeof(b) - n, "ch13 dst %x ch14 dst %x ch0A %x\n", (unsigned)MEM(0xC0F26308u), (unsigned)MEM(0xC0F26408u), (unsigned)MEM(0xC0F04A08u));
    /* PLAY1b — E0 (agent 4): stav cesty pamet→Shrek. Predikce: 38018=0, 08070=0x80000000 (ADUNPACK vyp), 37010[8:6]!=2, aspon 1 volny RD kanal */
    {   static const uint32_t e0[] = { 0xC0F38018u, 0xC0F37010u, 0xC0F37070u, 0xC0F3702Cu, 0xC0F08070u, 0xC0F08074u, 0xC0F08BB8u, 0xC0F08BC0u, 0xC0F08260u, 0xC0F05020u, 0xC0F38818u };
        n += snprintf(b + n, sizeof(b) - n, "E0 shamem:");
        for (int k = 0; k < (int)(sizeof(e0) / 4); k++) n += snprintf(b + n, sizeof(b) - n, " %x=%x", (unsigned)e0[k], (unsigned)shamem_read(e0[k]));
        static const uint8_t rch[] = { 0x08, 0x09, 0x0B, 0x0C, 0x0D, 0x18, 0x19, 0x1A, 0x1B, 0x1C, 0x1D, 0x28, 0x29, 0x2A, 0x2B };
        n += snprintf(b + n, sizeof(b) - n, "\nRD kanaly (ch bezi ptr):");
        for (int k = 0; k < (int)sizeof(rch); k++) {
            uint32_t ch = rch[k], base = (ch >> 4 == 0 ? 0xC0F04000u : ch >> 4 == 1 ? 0xC0F26000u : 0xC0F30000u) + ((ch & 0xFu) << 8);
            n += snprintf(b + n, sizeof(b) - n, " %x:%d:%x", (unsigned)ch, (int)(MEM(base) & 1u), (unsigned)MEM(base + 8u));
        }
        n += snprintf(b + n, sizeof(b) - n, "\n");
    }
    for (uint32_t j = 0; j < ply_n && j < 6u; j++) {
        n += snprintf(b + n, sizeof(b) - n, "zprava %d t=%d:", (int)j, (int)(ply_us[j] - ply_us[0]));
        for (int k = 0; k < 27; k++) n += snprintf(b + n, sizeof(b) - n, " %02x:%x", k * 4, (unsigned)ply_msg[j][k]);
        n += snprintf(b + n, sizeof(b) - n, "\n");
    }
    FIO_WriteFile(f, b, n); FIO_CloseFile(f);
    beep(); NotifyBox(3000, "PLAY1 log %s", fn);
}
/* ═══ PLAY2 / E2 — JEDEN SNIMEK SHREKU (SSLT) Z PAMETI PRES ADUNPACK ═════════════════════════════════════
 * Agent 5 (EEKO EekoRawToSsrawPathCore FUN_01e1377c + DarkOperationPath ff3d0ef4, 28.09.): Shrek A zdroj C0F38018 (0 prepro / 1 pamet),
 * port-2 = ADUNPACK (C0F08070) krmeny RD EDMAC na connection 0. Test: po stisku menu 1× v SSLT kicku (hook 0xFF344EE4 = mov r1,#31,
 * vetev Shrek A, PRED ConnectWrite(0x13)) prepnout Shrek na pamet a pustit ZIVY RAW buffer (MEM(0x25F50), 14 bit, 3640 B × 2399 r.)
 * pres RD ch 0x08 (volny, E0). Rollback na dalsim STOP listu. Canon pri dalsim kicku sam vrati 38018=0 / 3801C.
 * PREDIKCE: ch 0x08 dojede do ~10–25 ms; 1 snimek LCD z pameti (mozna strih/jina cerna/mix), dalsi zase zivy; zadne ERR70. */
static volatile uint32_t e4_ab13 = 0, e4_ab14 = 0;   /* PLAY4d */
#define E4_EXTRA 32u   /* PLAY4c: PLAY4b ch13/14 stoji na L0 r. ~2271 (0x0BEDFF00) kazdy snimek ⇒ Shrek ceka na dalsi radky (flush) */
#define E3_SHIFT 300u    /* E3: posun zdroje v radcich */
#define E3_FRAMES 48u    /* E3: pocet snimku po sobe (~2 s) */
static volatile uint32_t e3_left = 0, e3_done = 0, e3_rdmin = 0xFFFFFFFFu, e3_rdmax = 0;
static int e2_ret = -1, e2_menu = 0;
static volatile uint32_t e2_arm = 0, e2_state = 0, e2_t0 = 0, e2_rd_t = 0, e2_rd_n = 0, e2_src = 0, e2_ch13_stop = 0, e2_ch13_act = 0, e2_rb_t = 0, e2_kick = 0;
static volatile uint32_t e2_rows_after[4], e2_rows_i = 0;
static uint32_t d8_mid13[48], d8_mid14[48]; static volatile uint32_t d4_n;   /* PLAY8: ch13/14 v okamziku dojeti ch08 (uprostred snimku) */
static volatile uint32_t sp_half = 0, sp_src2 = 0, sp_n = 0;
static void sp_tick(int last_expiry, void *priv)   /* SER13 T-C: druha polovina zdroje */
{
    static struct edmac_info inf2; memset(&inf2, 0, sizeof(inf2)); inf2.xb = 3640u; inf2.yb = 2341u - 1171u;
    SetEDmac(0x2Au, (void *)sp_src2, &inf2, 0x1000); StartEDmac(0x2Au, 2); sp_n++;   /* E18_CH */
}
static struct edmac_info o4_ib;   /* FX185 R2: deskriptor bloku B (= plochy blok A, jiny zdroj) */
static uint32_t o4_hash(uint32_t b)   /* FX188: otisk RAW snimku v bufferu b (fyz.) — 24 slov r. 100..1100 × sl. L/R (ch4 je behem RD pise, pokud cte tentyz buffer) */
{
    static const uint16_t rr[6] = { 100u, 300u, 500u, 700u, 900u, 1100u }, cc[4] = { 600u, 1600u, 3400u, 5000u };
    uint32_t h = 0x811C9DC5u;
    for (int i = 0; i < 6; i++) for (int j = 0; j < 4; j++) h = (h ^ *(volatile uint32_t *)((0x40000000u | b) + rr[i] * 5992u + cc[j])) * 0x01000193u;
    return h;
}
static void o4_c4note(uint32_t k)   /* FX185 sonda trhliny (PLAN §6): radek RAW, kam ch4 (ML slurp snimku N+1) prave pise; k 0 = konec bloku A (R2), 1 = konec RD; EDMAC registry (ne zamcene bloky) */
{
    if (!(MEM(0xC0F04400u) & 1u)) { o4_c4n[k][1]++; return; }
    int32_t r = ((int32_t)(MEM(0xC0F04408u) & 0x1FFFFFFFu) - (int32_t)o4_rawb) / (int32_t)o4q->xb;   /* CZ3: rozteč RAW sady (5992 / 6552) */
    if (r < -80 || r > 2100) { o4_c4x[k]++; return; }   /* FX187: ch4 pise jiny buffer nez RD cte (RAW2) ⇒ zadna trhlina */
    o4_c4[k][0] = r;
    if (!o4_c4n[k][0] || r < o4_c4[k][1]) o4_c4[k][1] = r;
    if (!o4_c4n[k][0] || r > o4_c4[k][2]) o4_c4[k][2] = r;
    o4_c4n[k][0]++;
}
static void o4_btick(int last_expiry, void *priv)   /* FX185 R2: 2. start RD (blok B = R pulka) 50 us po CBR bloku A — vzor SER13 T-C sp_tick [M]; jen v temze snimku a stavu RD */
{
    (void)last_expiry; (void)priv;
    if (fx_pwr_ev || o4_barm != 2u || e2_state != 2u || o4_bfr != e3_done) { o4_bskip++; if (o4_barm == 2u) o4_barm = 0u; return; }   /* pravidlo 1: po vypinaci nic */
    SetEDmac(0x2Au, (void *)o4_bsrc, &o4_ib, 0x1000); StartEDmac(0x2Au, 2);   /* E18_CH (definovan nize) */
    uint32_t g = (uint32_t)get_us_clock() - o4_tA; if (g > o4_bgap) o4_bgap = g;
    o4_barm = 3u; o4_nB++;
}
static void o4_cbr(void)   /* z e2_rd_done: R2 konec bloku A ⇒ casovac bloku B; konec RD (R2 blok B / R1 cely) ⇒ sonda */
{
    if (o4_barm == 1u) { o4_tA = (uint32_t)get_us_clock(); o4_c4note(0u); o4_nA++; o4_barm = 2u; SetHPTimerAfterNow(50, o4_btick, o4_btick, 0); }
    else if (o4_barm == 3u || o4_barm == 4u) { o4_c4note(1u); if (o4_barm == 4u) o4_nA++; else o4_nBd++; o4_barm = 0u;
        if (o4_hash(o4_rawb) != o4_h0) o4_rch[o4_hsrc & 1u]++; else o4_rsm[o4_hsrc & 1u]++; }   /* FX188: zdroj RD se behem cteni zmenil? */
}
static void e2_rd_done(void *ctx) { e2_rd_t = (uint32_t)get_us_clock(); e2_rd_n++; r4a_rdd++; a1o_ev(5u, 0u);   /* FX153: osa — konec RD; R4a citac */
    if (r5_keep && r4b_pend) { r4b_pend = 0; if (r4b_wait) { r4b_wait = 0; give_semaphore(r4b_sem); r4b_give++; r5_rdgive++; } }   /* FX232 R4b2: RD prvni ⇒ ted komprese */
    if (c1_arm) c1_rdone(e2_rd_t);   /* C1 */
    { uint32_t d = e2_rd_t - e2_t0; if (d < a0_rdmin) a0_rdmin = d; if (d > a0_rdmax) a0_rdmax = d; }   /* A0: doba RD za fazi */
    if (o4l_ab && x5a1_wt == 1639u) { uint32_t d = e2_rd_t - e2_t0; o4l_rdn++; o4l_rdsum += d; if (d < o4l_rdmin) o4l_rdmin = d; if (d > o4l_rdmax) o4l_rdmax = d; }   /* FX229 O4L: doba RD za fazi */
    if (o4_barm) o4_cbr();   /* FX185 O4 */
    if (sp_half == 1u) { sp_half = 2; SetHPTimerAfterNow(5000, sp_tick, sp_tick, 0); }
    if (d4_n < 48u) { d8_mid13[d4_n] = (MEM(0xC0F26308u) & 0x3FFFFFFFu) | ((MEM(0xC0F26300u) & 1u) << 31); d8_mid14[d4_n] = (MEM(0xC0F26408u) & 0x3FFFFFFFu) | ((MEM(0xC0F26400u) & 1u) << 31); } }
/* PLAY3e — VARIANTA D (agent 6, Canon EEKO RshdShrek/RawToSsraw sada): pamet (port 2 = UNPACK24 08070) jde do VSTUPU B
 * (38804/38860, route 3881C=0x22, konfig blok B = blok A +0x800), vystup A (ch 0x13/0x14) cte vstup B pres 38120=2 (+38018=1).
 * Vstup A zustava na prepro (3801C=0x21, 38800) ⇒ prepro ma konzumenta. Smerovani PRED per-snimkovym latchem 380F0 0→1 (ff50a2f0,
 * _EngDrvOut ⇒ engio hook pri zapisu 380F0=0), start pameti na C0F42000=1 (po Canon enables). STOP: stop vstupu B/portu 2; po
 * poslednim snimku smerovani zpet PRED dalsim latchem. */
/* SER1: denik nasich zapisu (stin shamem nase W() neukaze) — hash 256, posledni hodnota + pocet; jen kdyz bezi serie */
#define JR_N 256u
static uint32_t jr_a[JR_N], jr_v[JR_N], jr_c[JR_N]; static volatile uint32_t jr_n = 0, jr_full = 0;
static inline void hw_w(uint32_t a, uint32_t v)
{
    *(volatile uint32_t *)a = v;
    if (!ser_on) return;
    uint32_t h = ((a >> 2) ^ (a >> 11)) & (JR_N - 1u);
    for (uint32_t k = 0; k < 16u; k++, h = (h + 1u) & (JR_N - 1u)) {
        if (jr_a[h] == a) { jr_v[h] = v; jr_c[h]++; return; }
        if (!jr_a[h]) { jr_a[h] = a; jr_v[h] = v; jr_c[h] = 1; jr_n++; return; }
    }
    jr_full++;
}
#define W(a, v) hw_w((uint32_t)(a), (uint32_t)(v))
static volatile uint32_t e3_route = 0;   /* smerovani do vstupu B aktivni */
static volatile uint32_t e3_p1 = 0, e3_p2 = 0, e3_p_saved = 0;   /* PLAY4b: puvodni SSLT p1/p2 */
/* PLAY4: diagnostika po snimcich testu — ch13/ch14 ukazatel+bezi pri STOPu, ch08 dojel+cas, pocet uloh developu (ply_calls) */
#define D4_N 48
static uint32_t d4_c13[D4_N], d4_c14[D4_N], d4_rd[D4_N], d4_ply[D4_N], d4_c08[D4_N], d4_fl[D4_N], d4_int[D4_N]; static volatile uint32_t d4_ply0 = 0;
/* PLAY7 — LEPSI LOGOVANI (jen diagnostika, funkce testu = PLAY6):
 *  (a) stopa ~24 MMIO registru Shrek/UNPACK/ch13/14/08 v KAZDEM snimku testu: pri startu (C0F42000=1) a pri STOPu
 *  (b) plne bloky Shrek A/B (C0F38000/38800, 0x200 B) ve 4 okamzicich: nativ start, nativ SSLT stop, test start sn.10, test STOP sn.10
 *  (c) snimky LCD (zobrazovany YUV buffer) do LVEnnVk.422 pred/behem/po testu + develop buffer celý do LVEnnDk.422 (pred, uprostred) */
#define E18_CH 0x2Au   /* PLAY19: 0x28 pouziva Canon v LV (C0F05040=0xC kazdy snimek) ⇒ volny idx 14 (edmac-memcpy.c 5D3: read 0 5 7 11 14 15) */
#define E18_BASE 0xC0F30A00u
#define C1_TTLRD 0xC0F26900u   /* C1: baze TTL RD1 = edmac_read_chan 0x19 (edmac.c: bases[1] + 9 << 8) */
static void o4l_samp(int last_expiry, void *priv)   /* FX230 O4L: ukazatel RD po ~1 ms od startu (jen cteni MMIO) ⇒ radky hotove v case + konec dat, i kdyz RD nehlasi dokonceni */
{
    (void)last_expiry; (void)priv;
    if (fx_pwr_ev || !o4l_hpon) { o4l_hpon = 0u; return; }
    const uint32_t p = MEM(E18_BASE + 8u) & 0x1FFFFFFFu, t = (uint32_t)get_us_clock() - e2_t0, nb = O4_NB, rs = 3u * x5a1_xb, k = o4l_si++;
    if (!o4l_inb && o4l_lastp && p < o4l_lastp) o4l_inb = 1u;   /* skok off2b zpet ⇒ blok B */
    o4l_lastp = p;
    uint32_t r = o4l_inb ? nb + ((p >= o4l_b0 && rs) ? (p - o4l_b0) / rs : 0u) : ((p >= o4l_a0 && rs) ? (p - o4l_a0) / rs : 0u);
    if (r > 2u * nb) r = 2u * nb;
    if (k == 3u) { o4l_r4 += r; o4l_t4 += t; }
    if (k == 7u) { o4l_r8 += r; o4l_t8 += t; o4l_rsn++; }
    if (!o4l_tgot && o4l_inb && p >= o4l_end) { o4l_tgot = 1u; o4l_tes += t; o4l_ten++; if (t < o4l_temin) o4l_temin = t; if (t > o4l_temax) o4l_temax = t; }
    if ((o4l_tgot && k >= 7u) || o4l_si >= 26u) { if (!o4l_tgot) o4l_temiss++; o4l_hpon = 0u; return; }
    SetHPTimerAfterNow(1000, o4l_samp, o4l_samp, 0);
}
static void c1_samp(int last_expiry, void *priv)   /* C1: vzorek 1..3 po 1,5 ms od startu sondy (HP casovac, jen cteni) */
{
    (void)last_expiry; (void)priv;
    if (fx_pwr_ev) return;
    const uint32_t k = c1_si; if (k >= 4u) return;
    c1_sp[k] = MEM(E18_BASE + 8u); c1_sr[k] = (MEM(E18_BASE) & 1u) | ((MEM(C1_TTLRD) & 1u) << 1); c1_sc[k] = MEM(0xC0F05024u); c1_st[k] = MEM(C1_TTLRD + 8u);
    c1_si = k + 1u;
    if (k + 1u < 4u) SetHPTimerAfterNow(1500, c1_samp, c1_samp, 0);
}
static void c1_fire(uint32_t t)   /* C1 (preruseni): komprese sondy ceka v lvfix_c1_sync ⇒ pustit; vzorek 0 */
{
    if (!c1_wait || c1_arm != 1u || !c1_sem || fx_pwr_ev) return;
    c1_arm = 2u; c1_wait = 0u; c1_tf = (uint32_t)get_us_clock(); c1_fr = e3_done; c1_rd0 = e2_t0; c1_rd1 = (c1_mode == 2u) ? t : 0u; c1_rdn = 0u;
    c1_sp[0] = MEM(E18_BASE + 8u); c1_sr[0] = (MEM(E18_BASE) & 1u) | ((MEM(C1_TTLRD) & 1u) << 1); c1_sc[0] = MEM(0xC0F05024u); c1_st[0] = MEM(C1_TTLRD + 8u); c1_si = 1u;
    give_semaphore(c1_sem);
    SetHPTimerAfterNow(1500, c1_samp, c1_samp, 0);
}
static void c1_rdgo(uint32_t t)   /* C1: start RD — A ⇒ sonda ted; po sonde start RD dalsiho snimku (konec TTL B vs dalsi RD) */
{
    if (c1_arm == 1u) { if (c1_mode == 1u) c1_fire(t); }
    else if (c1_arm == 2u && !c1_rdn && e3_done == c1_fr + 1u) c1_rdn = t;
}
static void c1_rdone(uint32_t t)   /* C1: konec RD — B ⇒ sonda ted; A ⇒ RD snimku sondy dojel */
{
    if (c1_arm == 1u) { if (c1_mode == 2u) c1_fire(t); return; }
    if (c1_arm == 2u && !c1_rd1 && e3_done == c1_fr) c1_rd1 = t;
}
int lvfix_c1_sync(uint32_t ms)   /* C1: mlv_lite compress_task pred TTL sondy — 0 = start podle faze, 1 = termin, 2 = sonda nezbrojena */
{
    if (!c1_sem || c1_arm != 1u || fx_pwr_ev) return 2;
    int o = cli(); c1_wait = 1u; sei(o);
    if (!take_semaphore(c1_sem, (int)ms)) return 0;
    o = cli(); const uint32_t late = c1_wait ? 0u : 1u; c1_wait = 0u; sei(o);
    if (late) take_semaphore(c1_sem, 10);
    c1_synto++; return 1;
}
static const uint32_t e7_r[] = { 0xC0F38004u, 0xC0F38008u, 0xC0F38018u, 0xC0F3801Cu, 0xC0F38060u, 0xC0F380E8u, 0xC0F380F0u, 0xC0F38120u,
    0xC0F38124u, 0xC0F38804u, 0xC0F38808u, 0xC0F3881Cu, 0xC0F38824u, 0xC0F38860u, 0xC0F388E8u, 0xC0F38888u,
    0xC0F08070u, 0xC0F08BB8u, 0xC0F26300u, 0xC0F26308u, 0xC0F26400u, 0xC0F26408u, 0xC0F30800u, 0xC0F30808u };
#define E7_NR (sizeof(e7_r) / 4)
static uint32_t e7_st[D4_N][E7_NR], e7_sp[D4_N][E7_NR];   /* start / STOP */
static uint32_t e7_blk[4][2][128]; static volatile uint32_t e7_bt[4];   /* 0 nativ start, 1 nativ stop, 2 test start sn.10, 3 test STOP sn.10 */
static volatile int e7_idx = -1; static volatile uint32_t e7_vn = 0, e7_dn = 0;
static uint32_t e7_vmeta[16][5];   /* t_ms, w, pitch, h, e3_done */
static uint32_t e7_dmeta[4][3];    /* base, t_ms, e3_done */
static void e7_regs(uint32_t *o) { for (unsigned k = 0; k < E7_NR; k++) o[k] = MEM(e7_r[k]); }
static void e7_block(int w)
{
    if (e7_bt[w]) return;
    for (int k = 0; k < 128; k++) { e7_blk[w][0][k] = (uint32_t)shamem_read(0xC0F38000u + 4u * k); e7_blk[w][1][k] = (uint32_t)shamem_read(0xC0F38800u + 4u * k); }   /* PLAY8: MMIO C0F38 cte 0 (jen zapis) ⇒ stin */
    e7_bt[w] = (uint32_t)get_us_clock() | 1u;
}
static void e7_vsave(uint32_t t0)   /* rl_task: zobrazovany LCD buffer ⇒ LVEnnVk.422 */
{
    if (e7_idx < 0 || e7_vn >= 16u) return;
    struct vram_info *v = get_yuv422_vram(); if (!v || !v->vram) return;
    char fn[32]; snprintf(fn, sizeof(fn), "ML/LOGS/LVE%02dV%X.422", e7_idx, (unsigned)e7_vn);
    FILE *f = FIO_CreateFile(fn); if (!f) return;
    uint32_t k = e7_vn++;
    e7_vmeta[k][0] = (uint32_t)get_ms_clock() - t0; e7_vmeta[k][1] = v->width; e7_vmeta[k][2] = v->pitch; e7_vmeta[k][3] = v->height; e7_vmeta[k][4] = e3_done;
    FIO_WriteFile(f, v->vram, v->pitch * v->height); FIO_CloseFile(f);
}
/* PLAY10: NEZAMENITELNY VZOR misto posunute sceny — 1 radek RAW (3640 B, 14 bit) se svislymi pruhy 0x00/0xFF po 140 B (80 px),
 * RD ch08 cte TENTYZ radek 2342× (off1b = -xb) ⇒ pokud Shrek bere pamet, pyramida i LCD = SVISLE CERNOBILE PRUHY. */
#define E10_PAT 4   /* PLAY39: 4 = sachovnice ve vlastnim srm bufferu; PLAY36: zivy RAW; PLAY35: 7 baleni v p7=2; PLAY29: zivy RAW +300 r. (PLAY28 L0 perioda 7 B = spravne rozbaleni); PLAY26: zpet 13 pasu (ML baleni); PLAY25: 3 = 4 baleni x 2 jasy; PLAY24: 2 = diagnosticky vzor (13 pasu jasu v 5D3 baleni); 1 = pruhy 0x00/0xFF; 0 = zivy RAW +300 r. */
static uint8_t e10_pat[3648] __attribute__((aligned(64)));
/* PLAY25: 4 baleni 14 bit vedle sebe (pasy po 448 B = 256 px), kazde ve 2 jasech: 0 ML (BE proud, bajty prohozene v 16b slovech),
 * 1 BE proud (MSB-first), 2 LSB-first proud, 3 BE proud s prohozenymi 32b slovy. Hladky pas = spravne baleni. */
/* PLAY39: VLASTNI ZDROJ — sachovnice 160 px × 160 r. (14 bit ML baleni, 2080 × 2280) v srm_malloc bufferu; ML RAW buffer za testu neplatny (PLAY38). */
static uint8_t *e39_buf = 0;
static void e39_block(uint8_t *o, uint32_t v)
{
    struct raw_pixblock *pb = (struct raw_pixblock *)o;
    pb->a = v; pb->b_hi = v >> 12; pb->b_lo = v & 0xFFFu; pb->c_hi = v >> 10; pb->c_lo = v & 0x3FFu; pb->d_hi = v >> 8; pb->d_lo = v & 0xFFu;
    pb->e_hi = v >> 6; pb->e_lo = v & 0x3Fu; pb->f_hi = v >> 4; pb->f_lo = v & 0xFu; pb->g_hi = v >> 2; pb->g_lo = v & 3u; pb->h = v;
}
static int e39_fill(void)
{
    e39_buf = (uint8_t *)(MEM(0x25F1Cu + 0x34u) + 50u * 3640u);   /* PLAY41: od r. 50 (2342 r. se vejde do 2400) */ //   /* PLAY40: ML RAW buffer (jiz alokovany, 3640 × 2400) od r. 100; srm_malloc v LV = NULL (PLAY39) */
    if (!MEM(0x25F1Cu + 0x34u)) { e39_buf = 0; return 0; }
    static uint8_t t[2][3640] __attribute__((aligned(8)));
    for (int k = 0; k < 260; k++) { int sq = k / 20; e39_block(t[0] + 14 * k, (sq & 1) ? 12000u : 1500u); e39_block(t[1] + 14 * k, (sq & 1) ? 1500u : 12000u); }
    uint8_t *c = (uint8_t *)((uint32_t)e39_buf & ~0x40000000u);   /* kesovany alias pro rychly zapis */
    for (int r = 0; r < 2342; r++) memcpy(c + 3640u * r, t[(r / 160) & 1], 3640);
    sync_caches();
    return 1;
}
static void e10_fill(void)
{
    for (int i = 0; i < 3648; i++) e10_pat[i] = ((i / 140) & 1) ? 0xFFu : 0x00u;
    sync_caches();
}
static void e10_psave(uint32_t base, uint32_t t0)   /* pyramida L0 (0x940000 B) ⇒ LVEnnPk.RAW */
{
    if (e7_idx < 0 || e7_dn >= 4u) return;
    char fn[32]; snprintf(fn, sizeof(fn), "ML/LOGS/LVE%02dP%X.RAW", e7_idx, (unsigned)(base == 0x4B600000u ? 0 : 1));
    FILE *f = FIO_CreateFile(fn); if (!f) return;
    FIO_WriteFile(f, (void *)base, 0x940000u); FIO_CloseFile(f);
}
static void e31_ssave(void)   /* PLAY31: zdrojovy RAW buffer (MEM(0x25F50)) ⇒ LVEnnS.RAW, 3640 × 2400 B */
{
    uint32_t b = (E10_PAT == 4 && e39_buf) ? ((uint32_t)e39_buf & ~0x40000000u) : MEM(0x25F1Cu + 0x34u);
    if (e7_idx < 0 || !b) return;
    char fn[32]; snprintf(fn, sizeof(fn), "ML/LOGS/LVE%02dS.RAW", e7_idx);
    FILE *f = FIO_CreateFile(fn); if (!f) return;
    FIO_WriteFile(f, (void *)(b | 0x40000000u), 3640u * ((E10_PAT == 4) ? 2342u : 2400u)); FIO_CloseFile(f);
}
static void e7_dsave(uint32_t base, uint32_t t0)   /* rl_task: develop buffer (3808 B × 2266 r. UYVY) ⇒ LVEnnDk.422 */
{
    if (e7_idx < 0 || e7_dn >= 4u) return;
    char fn[32]; snprintf(fn, sizeof(fn), "ML/LOGS/LVE%02dD%X.422", e7_idx, (unsigned)e7_dn);
    FILE *f = FIO_CreateFile(fn); if (!f) return;
    uint32_t k = e7_dn++; e7_dmeta[k][0] = base; e7_dmeta[k][1] = (uint32_t)get_ms_clock() - t0; e7_dmeta[k][2] = e3_done;
    FIO_WriteFile(f, (void *)base, 3808u * 2266u); FIO_CloseFile(f);
}
static volatile uint32_t e13_orig = 0, e13_saved = 0;   /* PLAY13 */
#define E34_W1952 1   /* PLAY34 */
#define E21_DS 1   /* PLAY21: 1 = rozbalovac 08060 (Canon RAW processing), 0 = UNPACK24 08070 */
#define E23_FMT 0x20u   /* PLAY27: raw_twk.c MODE_14BIT=0x20 (ML raw buffer); 0x30 = vystup dekoderu lossless (agent 10c) */
static volatile uint32_t e21_o37274 = 0, e21_saved = 0;
static const uint32_t e14_r[6] = { 0xC0F37000u, 0xC0F37004u, 0xC0F37008u, 0xC0F37010u, 0xC0F3702Cu, 0xC0F37074u }; static uint32_t e14_o[6];
static void e2_hookA(void)   /* engio: pred zapisem C0F380F0=0 (latch) */
{
    if (e2_arm != 1u || !e6_first) return;   /* PLAY6: az po prvnim previnuti */
    if (MEM(0x0002D324u + 0x18u) != 0u) return;                 /* jen LV rezim s vystupem A */
    if (x5a1_on) {   /* FX166: 1. snimek a1 = stin okna (P1S: y1 30, jinak cekat snimek); kazdy snimek latch od STOP x5 (v1_ts) */
        uint32_t tn = (uint32_t)get_us_clock();
        if (e3_done == 0u && !a1s_ok) {
            uint32_t y = (uint32_t)shamem_read(0xC0F383D4u); a1s_rb0 = y;
            if (a1_p1s && (y >> 16) != 0x801Eu) { a1s_wmiss++; return; }   /* okno jeste zive ⇒ e2_arm zustava 1, smerovani az dalsi snimek */
            a1s_ok = 1; a1s_tl = tn; a1s_dl = a1s_tarm ? tn - a1s_tarm : 0u;
        }
        if (v1_ts) { uint32_t d = tn - v1_ts; if (d > 3500u) a1_late++; if (d > a1_latemax) a1_latemax = d; if (d > r4a_latmax) r4a_latmax = d; }   /* R4a: max za fazi */
    }
    if (TA_ON()) {   /* SER15 T-A: jen pad IN-A; IN-B, 37xxx, p1/p2 beze zmeny (LV uz IN-A pouziva) */
        W(0xC0F38088u, 0x00020130u); W(0xC0F38080u, 0x08E80002u); W(0xC0F38090u, 0x00030000u); W(0xC0F38094u, 0x08EB0000u);
        e3_route = 1; e2_arm = 3;
        return;
    }
    static const uint16_t blk[] = { 0x20, 0x24, 0x28, 0x2C, 0x64, 0x68, 0x6C, 0x70, 0x74, 0x78, 0x7C, 0x80, 0x84, 0x88, 0x8C, 0x90, 0x94, 0x98, 0x9C, 0xA0, 0xA4,
                                    0x3D0, 0x3D4, 0x3D8, 0x3DC,
                                    /* PLAY26 (agent 10: EEKO FUN_01e0d8a8 = blok zpracovani IN-B 0x830..0x858 + 0xBC0..0xBCC): zisky 3C/40, klip 50/54, 5C */
                                    0x30, 0x34, 0x38, 0x3C, 0x40, 0x44, 0x48, 0x4C, 0x50, 0x54, 0x58, 0x5C, 0x3C0, 0x3C4, 0x3C8, 0x3CC };
    if (!(A1F() && TB_ON()))   /* FX154 F3: v TB se IN-B nestartuje (e11) a vystup A ← vstup A ⇒ kopie A→B v a1_fast vynechana */
    for (unsigned i = 0; i < sizeof(blk) / 2; i++) W(0xC0F38000u + 0x800u + blk[i], (uint32_t)shamem_read(0xC0F38000u + blk[i]));   /* blok A → B */
    /* PLAY5 (agent 8): LV blok A = NE-pad rezim (38888=0x20030, 38880 H−3) — posledni radky dotlaci dalsi snimek ze senzoru; z pameti nic
     * neprijde ⇒ ch13/14 stoji na L0 r. 2271. Pad rezim (Canon pametova cesta): IN si vyrobi 3 radky navic ⇒ snimek se dokonci. */
    if (ser_on && (ser_fl & SV_PAD_OFF)) {   /* SER1 T5: LV (ne-pad) hodnoty z rozboru agenta */
        W(0xC0F38888u, 0x00020030u); W(0xC0F38880u, 0x08E50002u); W(0xC0F38890u, 0u); W(0xC0F38894u, 0x08E80000u);
    } else {
    if (TB_ON()) { W(0xC0F38088u, tb_88()); W(0xC0F38080u, tb_80()); W(0xC0F38090u, 0x00030000u);
                   W(0xC0F38094u, tb_94hi() | ((uint32_t)shamem_read(0xC0F38094u) & 0xFFFFu)); }   /* SER17: pad do A; PL87: nativ z stinu */
    if (!(A1F() && TB_ON())) {   /* FX154 F3: pad B jen mimo a1_fast+TB */
    W(0xC0F38888u, tb_88()); W(0xC0F38880u, tb_80()); W(0xC0F38890u, 0x00030000u);
    W(0xC0F38894u, tb_94hi() | ((uint32_t)shamem_read(0xC0F38094u) & 0xFFFFu)); }
    }
    if (!e13_saved && ser_on && ser_base_ok) { for (int k = 0; k < 6; k++) e14_o[k] = ser_b14[k]; e13_orig = e14_o[3]; e13_saved = 1; }   /* SER1: baseline jen z T0 */
    if (!e13_saved) { for (int k = 0; k < 6; k++) e14_o[k] = (uint32_t)shamem_read(e14_r[k]); e13_orig = e14_o[3]; e13_saved = 1; }
    W(0xC0F37000u, 0); W(0xC0F37004u, 0); W(0xC0F37008u, 0);                              /* PLAY14: sada ARM ff512f78 v Canon poradi */
    W(0xC0F37010u, (e14_o[3] & ~0x1C0u) | 0x80u);
    W(0xC0F3702Cu, (e14_o[4] & ~0x3Fu) | 1u);
    W(0xC0F37074u, (e14_o[5] & ~0x3F00u) | 0xE00u);   /* PLAY13 (agent 10b, ARM ff512f78/ff3c2f34): selektor zdroje portu 2 [8:6]=2 */
    /* PLAY34 (agent 10e, EEKO 09e08 vzorce, q=W/4=488): vstup B pro W=1952 px (xb 3416 sude), H=2280 */
    /* PLAY36: q=520 (W=2080 = cely radek RAW, xb 3640, bez mezery off1b) — vzorce agent 10e */
    /* PLAY37: vstup 2080 px (38870 q_in-1 = 519), orez 3887C = zacatek 16 | konec 16+486 (vystup q=487 jako vystup A); 38878/38884/388A0/388A4 = LV (kopie A) */
    if (!(ser_on && (ser_fl & SV_NO_870))) { W(0xC0F38870u, ser_on ? ser_r38870 : 0x08E70207u); W(0xC0F3887Cu, ser_on ? ser_r3887C : ((16u + 486u) << 16 | 16u)); }   /* SER1 T1/T1b */
    if (ser_on && ser_xreg) W(ser_xreg, ser_xval);   /* SER6: 1 promenna IN-B (PA/PB/PC/BC) po kopii A→B a padu */
    if (ser_on && ser_xl) for (const uint32_t *xp = ser_xl; xp[0]; xp += 2) W(xp[0], xp[1]);   /* SER9: koherentni sada */
    W(0xC0F08214u, 0); W(0xC0F08DB0u, 0);   /* PLAY9 (agent 10, EEKO FUN_01e13a72): otevreni privodu portu 2; LV ma 1 */
    if (a0_fb == 9u && !TB_ON()) {   /* FX222 B3: Canon vstup IN-B (emulace EEKO core, Half) — po kopii bloku A→B a padu B, pred smerovanim */
        W(0xC0F38820u, 0u); W(0xC0F38824u, ((x5a1_rows - 1u) << 16) | 0x357u); W(0xC0F38828u, 0u);   /* FX224: 3882C (fazova tabulka CFA 16×2 b) NEprepisovat — 0xDDDFFFE8
                                                                                                    * byl artefakt emulace (p[8] = sirka misto kodu faze) ⇒ bila + cary [M FX222/223]; kopie A→B = 0xDDDD8888 = Canon jadro s p[8] 0 */
        W(0xC0F38864u, 0x21u); W(0xC0F38868u, 0x100020A0u); W(0xC0F3886Cu, 0u);
        W(0xC0F38870u, 0x01970206u); W(0xC0F38874u, 1u); W(0xC0F38878u, 0x02070001u); W(0xC0F3887Cu, 0x02060000u);
        W(0xC0F38880u, 0x01980000u); W(0xC0F38884u, 0x01730000u); W(0xC0F388A0u, 0x02070000u); W(0xC0F388A4u, 0x02080000u);
        a0_b3n++;
    }
    W(0xC0F38804u, 0x80000000u); W(0xC0F38860u, 0);                                   /* reset vstupu B */
    if (TB_ON()) W(0xC0F3801Cu, 0x22u);   /* SER17: A ← port 2 (DSUNPACK); vystup A ← vstup A (nativne) */
    else { W(0xC0F3881Cu, 0x22u); W(0xC0F38120u, 2); W(0xC0F38018u, 1); W(0xC0F38124u, 0); }    /* B ← port 2; vystup A ← vstup B */
    a0_fb = (a0_b && x5a1_on && !RECORDING) ? a0_b : 0u;   /* A0: volba vstupu pro tento snimek (1 = B1, 2 = B2, 4 = B4) */
    if (a0_70w && a0_fb < 2u) { W(0xC0F37070u, a0_37070); a0_70w = 0u; }   /* B2/B4 → A/B1: 37070 zpet na LV */
    if (a0_78w && a0_fb != 4u) { W(0xC0F08078u, a0_78); a0_78w = 0u; }      /* B4 → jinam: 08078 zpet (stin) */
    if (a0_b8w && a0_fb != 8u) { W(0xC0F08654u, a0_654); W(0xC0F08DB8u, a0_db8); W(0xC0F08580u, a0_580); a0_b8w = 0u; }   /* B8 → jinam: „open“ bity zpet (stin) */
    if (a0_fb == 8u) {   /* B8: uplne Canon open (FUN_01e13a72 case 0) */
        if (!a0_b8sv) { a0_580 = (uint32_t)shamem_read(0xC0F08580u); a0_654 = (uint32_t)shamem_read(0xC0F08654u); a0_db8 = (uint32_t)shamem_read(0xC0F08DB8u); a0_b8sv = 1u; }
        W(0xC0F08654u, 1u); W(0xC0F08DB8u, 1u); W(0xC0F08580u, a0_580 | 0x11u); a0_b8w = 1u; a0_b8n++;
    }
    if (a0_fb == 4u) { if (!a0_78sv) { a0_78 = (uint32_t)shamem_read(0xC0F08078u); a0_78sv = 1u; } W(0xC0F08078u, 0u); a0_78w = 1u; }   /* B4: + 08078 = 0 */
    if (a0_fb >= 2u) {   /* B2: + crossbar 37070[29:24] = 0x0E (cil UNPACK24 ← pametovy vstup) jako Canon RawToSsrawToYuv */
        if (!a0_70sv) { a0_37070 = (uint32_t)shamem_read(0xC0F37070u); a0_70sv = a0_37070 ? 1u : 2u; }   /* LV 0xE12 [M E0]; stin 0 ⇒ neznama hodnota ⇒ B2 nepise (= B1) */
        if (a0_70sv == 1u) { W(0xC0F37070u, (a0_37070 & ~0x3F000000u) | 0x0E000000u); a0_70w = 1u; }
    }
    if (a0_fb) {   /* A0 B: UNPACK24 08070 na read conn 0 (EEKO RawToSsraw core: 08BB8 1, 08074 fmt, 08260 0, 08BC0 1 [E]); DSUNPACK/37270 stoji */
        W(0xC0F37270u, 0x80000000u); W(0xC0F08060u, 0x80000000u); W(0xC0F08070u, 0x80000000u);
        W(0xC0F08BB8u, 1u); W(0xC0F08074u, E23_FMT); W(0xC0F08260u, 0u); W(0xC0F08BC0u, 1u); a0_used = 1u;
        if (a0_rbn == 0u) { a0_rb[0] = MEM(0xC0F08074u); a0_rb[1] = MEM(0xC0F08BC0u); a0_rb[2] = MEM(0xC0F08BB8u); a0_rbn = 1u; }   /* readback (MMIO) 1× za fazi */
    } else {
    if (a0_used) { W(0xC0F08BC0u, 0u); W(0xC0F08BB8u, 0u); W(0xC0F08074u, 0u); W(0xC0F05020u, 0u); }   /* A0: snimek A po B ⇒ LV hodnoty UNPACK24 + conn 0 (E0 [M] = 0) */
    {   /* PLAY21: cesta Canon „Zpracovani RAW“ (LVM01 3418 ms): rozbalovac 08060 na conn 1, 37270/37274, 37010 bit0 */
        if (!e21_saved) { e21_o37274 = (ser_on && ser_base_ok) ? ser_b37274 : (uint32_t)shamem_read(0xC0F37274u); e21_saved = 1; }
        W(0xC0F37010u, ((e14_o[3] & ~0x1C0u) | 0x80u) | 1u);
        W(0xC0F37270u, 0x80000000u); W(0xC0F37274u, 2u);
        W(0xC0F08060u, 0x80000000u); W(0xC0F08064u, E23_FMT); W(0xC0F08068u, 0); W(0xC0F08104u, 0); W(0xC0F08274u, 0); W(0xC0F08BA8u, 1);   /* PLAY33: rezim pristupu p7=2 (Canon RawToSsraw: DM_EN 0, mode2 1) — agent 10d */
    }
    }
    /* PLAY4b (agent 7): LV per snimek ff509c6c(p1=2 port1, p2=0x10011 IN-A) ⇒ port1/IN-A bez konzumenta ⇒ backpressure ⇒ stall.
     * Canon pametova cesta: p1=4 (port2), p2=0x40002 (IN-B + zdroj vystupu A = IN-B) ⇒ prepsat SSLT stav, Canon start/stop to udela sam. */
    if (!e3_p_saved) { e3_p1 = (ser_on && ser_base_ok) ? ser_bp1 : MEM(0x0002D324u + 0x24u); e3_p2 = (ser_on && ser_base_ok) ? ser_bp2 : MEM(0x0002D324u + 0x28u); e3_p_saved = 1; }
    if (TB_ON()) { if (!(ser_fl & SV_TBN)) { MEM(0x0002D324u + 0x24u) = 4u; MEM(0x0002D324u + 0x28u) = 0x10011u; } }   /* SER17: port 2 + IN-A */
    else { MEM(0x0002D324u + 0x24u) = 4u; MEM(0x0002D324u + 0x28u) = 0x40002u; }
    e3_route = 1; e2_arm = 3;                                                          /* ⇒ Canon ted udela latch 380F0 0→1 */
}
/* PLAY11 — PORADI STARTU jako Canon (agent 10: EEKO 1ad9a/c9fe case 6): StartEDmac wA/wB (ch13/14) → enable Shreku
 * (38804/38860/38808) → 08070=1 → StartEDmac RD POSLEDNI. My jsme vse delali v C0F42000=1, tj. PRED Canon startem ch13.
 * HP timer 50 us poll: jakmile ch13 bezi ⇒ enable + start ch08; strop 4 ms ⇒ spustit i tak (e11_to). */
static volatile uint32_t e11_t = 0, e11_n = 0, e11_to = 0, e11_ok = 0; static uint32_t e11_w[48];
/* PLAY32: casova osa spotreby RD (bajty precteny) v 1 snimku testu (sn. 10): HP timer 2 ms × 22 od startu RD */
static uint32_t e32_t[24], e32_p[24], e32_run[24]; static volatile uint32_t e32_n = 0, e32_on = 0, e32_t0 = 0, e32_src = 0;
static void e32_tick(int last_expiry, void *priv)
{
    uint32_t i = e32_n; if (i >= 24u || !e32_on || fx_pwr_ev) { e32_on = 0; return; }   /* FX152: + pravidlo 1 (po vypinaci zadny HP timer) */
    e32_t[i] = (uint32_t)get_us_clock() - e32_t0; e32_p[i] = MEM(E18_BASE + 8u) & 0x3FFFFFFFu; e32_run[i] = MEM(E18_BASE) & 1u; e32_n = i + 1;
    SetHPTimerAfterNow(2000, e32_tick, e32_tick, 0);
}
/* PLAY38: OCHRANA ZDROJE — za testu ML slurp (ch4) prepisuje RAW buffer rozbitymi daty (nase zmeny prepro 37xxx/08214) ⇒ test cetl
 * vlastni smeti (PLAY36 S.RAW: horni ~45 % sum). Kazdy snimek testu: HP timer 200 us × 30 od startu RD, bezi-li ch4 ⇒ AbortEDmac(4). */
static volatile uint32_t e38_n = 0, e38_ab = 0, e38_on = 0, e38_cont = 0, e38_loop = 0;
static void e38_tick(int last_expiry, void *priv)
{
    if ((!e38_on && !e38_cont) || fx_pwr_ev) { e38_loop = 0; return; }   /* FX152: + pravidlo 1 */
    e38_tk++;   /* FX154: tiky e38 (cena v okne Stop→Start) */
    if (MEM(0xC0F04400u) & 1u) { if (RECORDING || r5_rm) r5_ch4++; else if (ser_on && (ser_fl & SV_NO_CH4AB)) ser_ch4_seen++; else { AbortEDmac(4u); e38_ab++; } }   /* SER1 T3; FX232: za REC ch4 = zaznam ⇒ nikdy abort */
    if (e38_cont || ++e38_n < 30u) SetHPTimerAfterNow(200, e38_tick, e38_tick, 0); else { e38_on = 0; e38_loop = 0; }
}
static void e11_go(uint32_t now, int run13);
static void cz10_slurp(void)   /* ze slr_hook (uloha vsync ML): RD cekajici na slurp ⇒ start */
{
    int old = cli(); uint32_t go = cz10_pend; cz10_pend = 0; sei(old);
    if (go && e2_state == 2u) { cz10_gsl++; e11_go((uint32_t)get_us_clock(), (int)cz10_r13); }
}
static void cz10_tick(int last_expiry, void *priv)   /* CZ10 B zaloha: slurp do 3,8 ms po STOP neprisel ⇒ start RD ted */
{
    (void)last_expiry; (void)priv;
    if (fx_pwr_ev) return;
    int old = cli(); uint32_t go = cz10_pend; cz10_pend = 0; sei(old);
    if (go && e2_state == 2u) { cz10_gto++; e11_go((uint32_t)get_us_clock(), (int)cz10_r13); }
}
static void e11_tick(int last_expiry, void *priv)
{
    if (fx_pwr_ev) return;   /* FX152 (R10 §2.2 bod 5, pravidlo 1): po 1. udalosti vypinace zadny start RD ani prevzbrojeni casovace */
    uint32_t now = (uint32_t)get_us_clock();
    int run13 = (MEM(0xC0F26300u) & 1u) != 0;
    if (!run13 && now - e11_t < 4000u && e2_state == 2u) { e11_n++; SetHPTimerAfterNow(50, e11_tick, e11_tick, 0); return; }
    if (e2_state != 2u) return;
    if (cz10_b && !cz10_sl && cz8_tstop && now - cz8_tstop < 3800u) {   /* CZ10 B: RD az ve slr_hook (po slurpu ML) */
        cz10_r13 = run13 ? 1u : 0u; cz10_pend = 1u;
        SetHPTimerAfterNow((int)(3800u - (now - cz8_tstop)), cz10_tick, cz10_tick, 0);
        return;
    }
    e11_go(now, run13);
}
static void e11_go(uint32_t now, int run13)   /* start RD (drive telo e11_tick) */
{
    if (run13) e11_ok++; else e11_to++;
    r4a_rds++;   /* R4a */
    if (d4_n < 48u) e11_w[d4_n] = (now - e11_t) | (run13 ? 0 : 0x80000000u);
    if (TA_ON()) {   /* SER15 T-A: nejdriv RD, pak ctecka 085D0=1 (poradi foto cesty ff3a98bc) */
        e2_t0 = (uint32_t)get_us_clock();
        StartEDmac(E18_CH, 2);
        W(0xC0F085D0u, 1);
    } else {
    if (a0_fb == 9u) { W(0xC0F08BB8u, 0u); W(0xC0F08BB8u, 1u); }   /* FX222 B3: poradi EEKO — 08BB8 0→1 pred startem IN-B */
    if (!TB_ON()) { W(0xC0F38804u, 1); W(0xC0F38860u, 1); W(0xC0F38808u, 1); }   /* SER1: pres denik; SER17: IN-B nestartovat */
    if (a0_fb) { if (a0_fb != 9u) { W(0xC0F08BB8u, 0u); W(0xC0F08BB8u, 1u); } W(0xC0F08070u, 1u); }   /* A0 B: poradi EEKO start — 08BB8 0→1, UNPACK24 pred RD (B3: 08BB8 uz pred IN-B) */
    else { W(0xC0F37270u, 1); W(0xC0F08060u, 1); }
    e2_t0 = (uint32_t)get_us_clock();
    StartEDmac(E18_CH, 2);
    }
    if (c1_arm) c1_rdgo(e2_t0);   /* C1 */
    if (o4l_ab == 1u && o4l_ph && x5a1_wt == 1639u && o4_barm == 4u && !o4l_hpon && !fx_pwr_ev) { o4l_hpon = 1u; o4l_si = 0u; o4l_inb = 0u; o4l_lastp = 0u; o4l_tgot = 0u; SetHPTimerAfterNow(1000, o4l_samp, o4l_samp, 0); }   /* FX230 O4L */
    if (MEM(0xC0F04400u) & 1u) { if (RECORDING || r5_rm) r5_ch4++; else if (ser_on && (ser_fl & SV_NO_CH4AB)) ser_ch4_seen++; else { AbortEDmac(4u); e38_ab++; } }   /* SER1 T3; FX232: za REC ch4 = zaznam ⇒ nikdy abort */
    a1o_ev(4u, run13 ? 0u : 1u);   /* FX153: osa — start RD (spec 1 = ch13 timeout) */
    CZ9_EV(rd);
    if (!A1F()) { e38_n = 0; e38_on = 1; if (!e38_loop) { e38_loop = 1; SetHPTimerAfterNow(200, e38_tick, e38_tick, 0); } }   /* PLAY38 (PLAY40: jediny timer); FX154 F1: a1_fast bez e38 */
    if (d4_n == 10u && !e32_n && !A1F()) { e32_t0 = e2_t0; e32_src = e2_src; e32_on = 1; SetHPTimerAfterNow(500, e32_tick, e32_tick, 0); }   /* PLAY32; FX154 F2 */
}
static void e2_hook_in(uint32_t *regs, uint32_t *stack, uint32_t pc)   /* engio: C0F42000=1 (po Canon enables); FX156: telo, obal e2_hook nize */
{
    e2_kick++;
    if (e2_arm != 3u) return;
    e2_arm = 2;
    if (r4a_k > 1u && x5a1_on && hg == &hg_x5 && !RECORDING && (r4a_fc++ % r4a_k)) {   /* R4a: snimek a1 bez RD (SSLT bez dat ⇒ ve STOP e2_rollback + e6_rewind ch13/14 jako PLAY6/FX190) */
        r4a_sk++; e2_src = 0; e2_state = 2; return;
    }
    uint32_t src = MEM(0x25F1Cu + 0x34u);
    if (src) src += E3_SHIFT * 3640u;
    src = e39_buf ? (0x40000000u | (uint32_t)e39_buf) : 0;   /* PLAY39 */
    if (ser_on && (ser_fl & SV_SEQ) && ser_seq_n) src = 0x40000000u | (uint32_t)ser_seq[(e3_done / (ser_seq_hold ? ser_seq_hold : 1u)) % ser_seq_n];   /* SER24: dalsi snimek klipu */
    if (ser_on && (ser_fl & SV_SEQ) && ps.show) { src = 0x40000000u | ps.show; ps.shown_n++; if (ps.show != ps.show_last) { ps.show_last = ps.show; ps.show_new++; } }   /* SER29: proud — posledni dekodovany snimek */
    if (src && ser_on && (ser_fl & SV_ALT_SRC) && (e3_done & 1u)) src += 280u;   /* SER1 T2: +160 px = doplnkova sachovnice na lichych snimcich */                         /* E3: posun o 300 radku ⇒ viditelny rozdil */
    e2_src = src;
    if (!src) { e3_left = 1; e2_state = 2; return; }   /* PLAY40: bez zdroje ⇒ 1 prazdny snimek + NORMALNI uklid (stav 9 nechaval p1/p2 v pametovem rezimu ⇒ zamrznuti i po reinitu) */
    static struct edmac_info inf; memset(&inf, 0, sizeof(inf)); inf.xb = 3640u; inf.yb = 2309u + E4_EXTRA; 
    inf.xb = 3640u; inf.off1b = 0u; inf.yb = (E10_PAT == 4) ? 2341u : 2279u;
    inf.yb = hg->rd_yb(inf.yb);   /* GL5; PL87: nativ H + 62 radku (1x3: 2280 + 62 = 2342) */
    if (a0_fb == 6u && hg == &hg_x5 && x5a1_y2 > 16u) { inf.yb = x5a1_y2 + 2u; a0_b6n++; }   /* A0 B6: RD do konce okna + 3 r. (y2 + 3 − 1) */
    if (src && hg == &hg_x5) {   /* X5A (FX152): radek = cely radek RAW (38024 × 14 b = rozteč RAW), IN-A orezava okno sam; krok/posun jen ve ctecim deskriptoru (0 CPU, RAW beze zmeny) */
        uint32_t st = x5a1_step ? x5a1_step : 1u, xb = x5a1_xb, rows = inf.yb + 1u, ks = 0u;   /* FX167 I0: K mimo cestu (K ❌ FX157 Z7; drive a1k_take, s a1_k 0 vzdy 0) */
        if (x5_o4(x5_wm) && r5_rm) { if (r5_done) { src = 0x40000000u | r5_done; r5_srcn++; } else r5_srcno++; }   /* FX232: REC rezim — snimek N v cili posledniho slurpu (mlv_lite) */
        else if (x5_o4(x5_wm) && r2_act && r2_done == 1u && (r2_ok & 2u)) { src = 0x40000000u | r2_fs; r2_rd[1]++; }   /* FX187 RAW2: hotovy snimek N je v RAW2 */
        else if (x5_o4(x5_wm)) r2_rd[0]++;
        uint32_t s2 = (uint32_t)((int32_t)src + x5a1_r0 * (int32_t)xb) - ks, span = ((rows - 1u) * st + 1u) * xb, g8 = (a1_g8 && (xb == 5992u || xb == 6552u)) ? 1u : 0u;   /* CZ1: + 3.5K (RAW 3744 px) */
        if (g8) span += xb / 2u;   /* FX160 G8: posledni radek cte vypln = prvnich xb/2 B dalsiho radku (3.3K 2996) */
        if (x5_wm == 1636u && a1t_en && !g8) {   /* FX172 a1T: plochy RD (bez G8), zdroj +B0 (L, RAW 142..1773) / +B0 + 2856 B (R = +1632 px, 1774..3405); faze CFA beze zmeny */
            uint32_t t = a1t_c & 1u, dt = (uint32_t)get_us_clock() - a1t_t7;
            a1t_c++; s2 += a1t_b0 + (t ? 2856u : 0u);
            x5_tof[a1t_pi & 1u] = t; a1t_rd[t]++;   /* sada pyramidy tohoto snimku (AW sel 7 pred startem SSLT) ⇒ develop, ktery ji cte, pise pulku t */
            if (a1t_n7 == 1u && dt < 5000u) a1t_ord_ok++;
            else a1t_ord_bad++;
            if (dt < a1t_dtmin) a1t_dtmin = dt;
            if (dt > a1t_dtmax) a1t_dtmax = dt;
            a1t_n7 = 0;
            if (a1t_mode && x5_cur_t <= 1u && x5cp_alive) x5cp_kick_e();   /* FX173 casna kopie: x5_cur_t/po = develop k−1 (AW sel 0xD predchoziho snimku) */
        }
        uint32_t o4 = 0u;
        if (x5_o4(x5_wm) && !g8) {   /* CZ3: + 1799 (o4q); FX185 O4 (PLAN §1): blok A = L pulka (zdroj +B0, RAW 142..1773), blok B = R (+63 RAW r. + 2856 B), kazdy O4_NB r. kroku 3 pres celou vysku RAW */
            uint32_t dt = (uint32_t)get_us_clock() - a1t_t7;
            o4_rawb = src & 0x1FFFFFFFu;   /* zacatek RAW pred r0 (= cil ML slurp ch4) */
            s2 += a1t_b0;
            if (rows == 2u * O4_NB - 1u && st == 3u && xb == o4q->xb) { o4 = 1u; o4_sb = s2 + O4_DB; span = O4_DB + ((O4_NB - 1u) * st + 1u) * xb; x5_tof[a1t_pi & 1u] = 0u; o4_nfr++; }
            else o4_geo_bad++;   /* okno/krok jine nez plan ⇒ ploche cteni L, vystup „zive“ (2) bez kopie */
            if (a1t_n7 == 1u && dt < 5000u) a1t_ord_ok++;
            else a1t_ord_bad++;
            if (dt < a1t_dtmin) a1t_dtmin = dt;
            if (dt > a1t_dtmax) a1t_dtmax = dt;
            a1t_n7 = 0;
            if (!o4_ck && x5_cur_t == 0u && x5cp_alive) x5cp_kick_o4p(x5_cur_po, a1t_taw);   /* FX188 A (pozdni) */   /* develop k−1 = O4 snimek (AW sel 0xD) ⇒ kopie R bloku vpravo nahoru */
            if (o4) { o4_thk = (uint32_t)get_us_clock(); o4_sl0 = slr_n; o4_hsrc = (r2_fs && o4_rawb == r2_fs) ? 1u : 0u; o4_h0 = o4_hash(o4_rawb); }   /* FX190: + cas e2_hook_in, slurpy */   /* FX188: otisk RAW zdroje pri startu RD */
        }
        if (xb && rows > 1u && s2 >= 0x40001000u && s2 < 0x60000000u && span < 0x60000000u - s2) {
            src = s2; e2_src = s2; inf.xb = xb; inf.off1b = xb * (st - 1u); x5a1_rd_ok++; x5a1_src = s2; x5a1_span = span;
            if (g8) {   /* FX160 G8: xb/28 dlazdic po 14 B se skokem 14 B + vypln xb/2, skok zpet −xb/2 (+ krok DC2); 3.3K 214 / 2996, CZ1 3.5K 234 / 3276 */
                inf.xa = 14u; inf.xn = xb / 28u; inf.off2a = 14u; inf.off2b = 14u; inf.ya = 0u; inf.yb = 0u; inf.xb = xb / 2u;
                inf.off3 = (uint32_t)((int32_t)(xb * (st - 1u)) - (int32_t)(xb / 2u)); inf.yn = rows - 1u; inf.off1a = 0u; inf.off1b = 0u; a1g8_n++;
            }
            if (o4 && o4_cur == 1u) {   /* FX185 R1: 1 start, 2 dlazdice (xn 1, yn 0) — A O4_NB r. z sA, skok off2b, B O4_NB r. z sB [E o4_geom model R7]; ⚠️ DC1 D3 (xn 0 + yn, zaporny off3) dojel 2/48 */
                const uint32_t i24 = (o4l_ab && x5a1_wt == 1639u && xb == 5992u && st == 3u) ? ((uint32_t)shamem_read(0xC0F38024u) & 0xFFFFu) : 0u, rl = (i24 == (O4L_W & 0xFFFFu)) ? O4L_RL : xb;   /* FX229 O4L: delka cteni podle IN-A W tohoto snimku */
                if (o4l_ab && x5a1_wt == 1639u) { if (o4l_rbf == 0xFFFFFFFFu) o4l_rbf = (uint32_t)shamem_read(0xC0F38024u); if (rl != xb) o4l_nl++; if (o4l_req && rl == xb) o4l_mis++; if (!o4l_req && rl != xb) o4l_bad++; }
                o4l_cur = (rl != xb) ? 1u : 0u; o4l_a0 = s2 & 0x1FFFFFFFu; o4l_b0 = o4_sb & 0x1FFFFFFFu; o4l_end = (o4_sb + (O4_NB - 1u) * st * xb + rl) & 0x1FFFFFFFu;   /* FX230 */
                inf.xn = 1u; inf.xa = rl; inf.xb = rl; inf.ya = 0u; inf.yb = O4_NB - 1u; inf.off1b = xb * st - rl; inf.off1a = inf.off1b; inf.off2a = 0u; inf.yn = 0u; inf.off3 = 0u;   /* rl = xb ⇒ totez co driv (off1 xb·(st−1)) */
                inf.off2b = (uint32_t)((int32_t)o4_sb - (int32_t)(s2 + (O4_NB - 1u) * st * xb + rl));   /* −11 777 416 = 0xFF4C4A78 (rl = xb); O4L rl 3038 ⇒ 0xFF4C5602 [E o4_lean_geom] */
                o4_barm = 4u;
            } else if (o4) { o4l_cur = 0u; inf.yb = O4_NB - 1u; o4_bsrc = o4_sb; o4_bfr = e3_done; o4_barm = 1u; }   /* FX185 R2: blok A ted, blok B z CBR (o4_btick) */
        } else { x5a1_rd_bad++; e2_src = 0; e3_left = 1; e2_state = 2; return; }   /* mimo RAM ⇒ 1 prazdny snimek + normalni uklid (jako PLAY40) */
    }
    if (src && ps.on && hg == &hg_nat && hr_step > 1u) {   /* DC2: 1x3 klip v nativu — jen ctecka; geometrie Shreku/developu nativni */
        uint32_t s2 = src + (uint32_t)(hr_row0 * (int32_t)inf.xb), hi = s2 + (inf.yb * hr_step + 1u) * inf.xb;
        if ((s2 & 0xE0000000u) == 0x40000000u && hi < 0x5F000000u && hi > s2) { src = s2; inf.off1b = (hr_step - 1u) * inf.xb; hr_n++; }
        else hr_skip++;
    }
    if (src && ser_on && (ser_fl & (SV_DEC3 | SV_DEC2 | SV_DEC3S))) {   /* DC1: decimace jen v ctecim deskriptoru; pocet radku pro Shrek (yb+1) beze zmeny */
        struct edmac_info d = inf;
        if (ser_fl & SV_DEC2) d.off1b = d.xb;
        else d.off1b = 2u * d.xb;
        if (ser_fl & SV_DEC3S) {   /* R7 (06.10.): 3 skupiny po 780 r. + posledni 2 r. (yn=3, yb=1); po kazde skupine off3 zpet na zacatek ⇒ max. zdroj. radek 2337 */
            d.ya = 779u; d.yn = 3u; d.yb = inf.yb - 3u * 780u;
            d.off3 = (unsigned int)(-(int32_t)(779u * 3u * d.xb) - (int32_t)d.xb);
        }
        uint32_t k = (ser_fl & SV_DEC2) ? 2u : 3u, rows = (ser_fl & SV_DEC3S) ? 779u : inf.yb;   /* DEC3S: nejdelsi skupina 780 r. (posledni jen 2) */
        uint32_t span = (rows * k + 1u) * d.xb, ph = src & 0x1FFFFFFFu;   /* nejvzdalenejsi cteny bajt od src */
        dc_src = src; dc_span = span;
        if (ph + span > 0x1F000000u) dc_skip++;   /* cteni by vybehlo z RAM ⇒ nechat nedecimovane */
        else { inf = d; dc_off1b = d.off1b; dc_ya = d.ya; dc_yn = d.yn; dc_yb = d.yb; dc_off3 = (int32_t)d.off3; }
    }
    sp_half = 0;
    if (src && ser_on && (ser_fl & SV_SPLIT)) { sp_src2 = src + 1171u * 3640u; inf.yb = 1170u; sp_half = 1; }   /* SER13 T-C: 1. polovina, 2. z e2_rd_done + 5 ms */
    if (ser_on && (ser_fl & SV_P4096)) inf.off1b = 456u;   /* SER9 T2: zdroj s rozteci 4096 B */   /* PLAY41: PLAY40 L0 = sachovnice, ale ch13 ~107 kB pred koncem ⇒ vice radku (PLAY21 2342 ⇒ flagy 1) */   /* PLAY36: cele radky, bez off1b (PLAY35: vzor s celymi radky OK) */   /* PLAY34: EDMAC nuluje bit0 xb/off1b (maska 0x7FFFFFFE) ⇒ sude; vstup B cte presne H=2280 r. */   /* PLAY30: IN-B sirka 1948 px (38878 W/4=487) = 3409 B; zbytek radku preskocit, vystredit +56 px */   /* 2310 r. = vstup B (38824) + PLAY4c: radky navic na vyprazdneni Shreku */
    if (TA_ON()) {   /* SER15 T-A: ctecka 085D0 + retez DEFM jako foto, RD 0x2A na RCon8, 2312 r. od zacatku bufferu */
        static const uint32_t ch[8] = { 0x80010900u, 0x80030F00u, 0x80040F00u, 0x80050F00u, 0x80060F00u, 0, 0, 0 };
        for (int k = 0; k < 8; k++) W(0xC0F08D70u + 4u * (uint32_t)k, ch[k]);
        W(0xC0F085D4u, 2u); W(0xC0F085D8u, 0x09050207u); W(0xC0F085DCu, 0u); W(0xC0F08D3Cu, 1u);
        if (ser_fl & SV_TA2) { W(0xC0F37070u, 0x00001C12u); W(0xC0F37078u, 0x04181205u); W(0xC0F3707Cu, 0x12u); W(0xC0F37074u, 0x00180012u); }
        inf.xb = 3640u; inf.off1b = 0u; inf.yb = 2311u; sp_half = 0;
        ConnectReadEDmac(E18_CH, 8u);
        SetEDmac(E18_CH, (void *)src, &inf, 0x1000);
        e11_t = (uint32_t)get_us_clock(); e11_n = 0;
        SetHPTimerAfterNow(50, e11_tick, e11_tick, 0);
        e2_state = 2;
        if (d4_n < D4_N) e7_regs(e7_st[d4_n]);
        return;
    }
    ConnectReadEDmac(E18_CH, a0_fb ? 0u : (E21_DS ? 1u : 0u));   /* A0 B: read conn 0 (C0F05020 = idx 0xE [E]) */
    if (a0_fb && a0_rbn == 1u) { a0_rb[3] = MEM(0xC0F05020u); a0_rb[4] = MEM(0xC0F05024u); a0_rbn = 2u; }   /* PLAY21: Canon RAW processing C0F05024=0xD ⇒ conn 1 */   /* PLAY20: baze ConnectRead = C0F05020 (ROM lit. ffa03098) ⇒ Canon C0F05020=0xC = CONN 0 ← ch 0x28; conn 8 = zivy retezec (PLAY18) */ //   /* PLAY18: RD = ch 0x28 jako Canon (ff512f78 arg, LVM00 C0F05020=0xC) */ //   /* PLAY17: ffa02f28 = MEM(C0F05000+4*conn)=idx kanalu; Canon C0F05020=0xC = conn 8 ← ch 0x28 ⇒ UNPACK24 z pameti = CONN 8 */
    if (o4_barm == 1u) o4_ib = inf;   /* FX185 R2: blok B = tentyz plochy deskriptor */
    SetEDmac(E18_CH, (void *)src, &inf, 0x1000);
    if (o4_barm && o4_rbn < 3u) { static const uint8_t ro[7] = { 0x0C, 0x10, 0x14, 0x18, 0x1C, 0x20, 0x28 }; o4_rbn++;   /* FX185 readback (pravidlo 14), 3 snimky za sezeni */
        for (int k = 0; k < 7; k++) o4_rb[k] = (uint32_t)shamem_read(E18_BASE + ro[k]); }
    if (o4l_rbq && o4_barm && --o4l_rbq == 0u) { o4l_rb[0] = shamem_read(E18_BASE + 0x10u); o4l_rb[1] = shamem_read(E18_BASE + 0x14u); o4l_rb[2] = shamem_read(E18_BASE + 0x18u); o4l_rb[3] = shamem_read(E18_BASE + 0x1Cu); }   /* FX229 O4L readback (pravidlo 14) */
    if (a1_g8 && x5a1_on) { a1g8_rb[0] = shamem_read(E18_BASE + 0x0Cu); a1g8_rb[1] = shamem_read(E18_BASE + 0x10u); a1g8_rb[2] = shamem_read(E18_BASE + 0x14u);
                            a1g8_rb[3] = shamem_read(E18_BASE + 0x1Cu); a1g8_rb[4] = shamem_read(E18_BASE + 0x24u); a1g8_rb[5] = shamem_read(E18_BASE + 0x28u); }   /* FX160 readback */
    if (ser_on && (ser_fl & (SV_DEC3 | SV_DEC2 | SV_DEC3S))) { dc_rb[0] = shamem_read(E18_BASE + 0x0Cu); dc_rb[1] = shamem_read(E18_BASE + 0x14u); dc_rb[2] = shamem_read(E18_BASE + 0x28u); }   /* R7: pasivne */
    /* PLAY33: +4 bit12 (p7=2, EEKO FUN_01e02d34); 0x20000 = fakticky 0 (StartEDmac prepise b16..18) */
    e11_t = (uint32_t)get_us_clock(); e11_n = 0;
    o4_hpr = (uint32_t)SetHPTimerAfterNow(50, e11_tick, e11_tick, 0); if (o4_hpr & 1u) o4_hpbad++;   /* FX190: navrat (DryOS chyba = bit 0) */   /* PLAY11: start az po StartEDmac(0x13) Canonem (poradi EEKO 1ad9a) */
    e2_state = 2;
    if (d4_n < D4_N && !A1F()) e7_regs(e7_st[d4_n]);   /* FX154 F2 */
    if (d4_n == 10u && !A1F()) e7_block(2);
}
static void e2_hook(uint32_t *regs, uint32_t *stack, uint32_t pc)   /* FX156: obal — osa E2IN/E2OUT jen pri zbrojeni (a1o_ev sam hlida a1o_on; jinak 1 load + skok) */
{
    if (e2_arm != 3u) { e2_hook_in(regs, stack, pc); return; }
    a1o_ev(11u, 0u); e2_hook_in(regs, stack, pc); a1o_ev(12u, 0u); CZ9_EV(eo);
}
static uint32_t ser_mb[D4_N][3];   /* SER1 MB1 */
static void o4_evcap(void)   /* FX190: z e2_rollback (STOP) jen ve vadnem snimku O4 — par cteni MMIO */
{
    uint32_t i = o4_evn, now = (uint32_t)get_us_clock(), d0 = e2_t0 - o4_thk;
    o4_evn = i + 1u;
    if (i >= 12u) return;
    o4ev_t *e = &o4_ev[i];
    e->t = (uint32_t)get_ms_clock(); e->fr = e3_done; e->age = now - o4_thk; e->st = (d0 < 60000u) ? d0 : 0xFFFFFFFFu;
    e->rds = MEM(E18_BASE); e->rdp = MEM(E18_BASE + 8u); e->src = o4_rawb; e->c13 = MEM(0xC0F26300u); e->c14 = MEM(0xC0F26400u);
    e->to = e11_to; e->hpr = o4_hpr; e->sl = slr_n - o4_sl0; e->cpb = x5cp_busy; e->rw = o4_rwn;
}
static void e2_finish(void);
static void e2_rollback(void)   /* STOP list kazdeho snimku testu */
{
    const int f2 = A1F();   /* FX154 F2: a1_fast bez diagnostickych cteni MMIO (ch13/14/RD/Shrek int, e7, MEMNAVI); e43_set jen x1 (x5 bez substituce) */
    if (!f2) {
    e2_ch13_stop = MEM(0xC0F26308u); e2_ch13_act = MEM(0xC0F26300u) & 1u;
    { uint32_t c13 = MEM(0xC0F26308u) & 0x3FFFFFFFu;
      if (hw_nat) { uint32_t st = 0;   /* PL87/PL88 */
          if (pn_nL == 2u && pn_span) { if (c13 - pn_L0[0] < pn_span) st = 1; else if (c13 - pn_L0[1] < pn_span) st = 2; }
          if (st) { if (pn_prev == st) { pn_eq++; pn_same = 1; } else if (pn_prev) { pn_chg++; pn_same = 0; } pn_prev = st; e43_set = st; }
          pn_d(0u, c13, st | pn_same << 16); }
      else if (c13 >= 0x0B600000u && c13 < 0x0C580000u) e43_set = 1; else if (c13 >= 0x10700000u && c13 < 0x11680000u) e43_set = 2; }   /* PLAY43 */
    }
    if (d4_n < D4_N) { uint32_t i = d4_n++;
        if (!f2) { e7_regs(e7_sp[i]); if (i == 10u) e7_block(3);
        d4_c13[i] = (MEM(0xC0F26308u) & 0x3FFFFFFFu) | ((MEM(0xC0F26300u) & 1u) << 31);
        d4_c14[i] = (MEM(0xC0F26408u) & 0x3FFFFFFFu) | ((MEM(0xC0F26400u) & 1u) << 31);
        d4_c08[i] = (MEM(E18_BASE + 8u) & 0x3FFFFFFFu) | ((MEM(E18_BASE) & 1u) << 31); }
        else { d4_c13[i] = 0u; d4_c14[i] = 0u; d4_c08[i] = 0u; }   /* FX154 F2 */
        d4_rd[i] = e2_rd_n ? (e2_rd_t - e2_t0) : 0xFFFFFFFFu;
        d4_ply[i] = ply_calls - d4_ply0; d4_ply0 = ply_calls;
        d4_fl[i] = (MEM(0x0002D324u + 4u) & 0xFFFFu) | (MEM(0x0002D324u + 8u) << 16);
        if (!f2) { d4_int[i] = (MEM(0xC0F380E8u) & 0xFFFFu) | (MEM(0xC0F388E8u) << 16);
        {   uint32_t S = MEM(0x25E50u);   /* SER1 MB1: MEMNAVI pocitadla alloc/free + sady (stridaji se sady A/B?) */
            if (S >= 0x1000u && S < 0x40000000u && !(S & 3u)) { ser_mb[i][0] = MEM(S + 0xCCu); ser_mb[i][1] = MEM(S + 0xD0u); ser_mb[i][2] = MEM(S + 0x54u); }
            else ser_mb[i][0] = ser_mb[i][1] = ser_mb[i][2] = 0xDEADu; } }
        else d4_int[i] = 0u; }   /* FX154 F2 */
    if (o4_barm) { if (x5_o4(x5_wm)) o4_evcap(); if (o4l_cur) { o4l_unf++; if ((MEM(E18_BASE + 8u) & 0x1FFFFFFFu) == o4l_end) o4l_unfend++; } else o4_unf++; o4_barm = 0u; }   /* FX230: lean nedojel ⇒ vlastni citac (ne R1 vadne) */   /* FX190: zaznam */   /* FX185: RD O4 do STOP nedojel (R1 nebo blok B) */
    if (MEM(E18_BASE) & 1u) { AbortEDmac(E18_CH); e2_rdab++; }   /* ch 0x08 base C0F04800; FX166: citac */
    if (TB_ON() && e3_left <= 1u) { W(0xC0F3801Cu, 0x21u); W(0xC0F38088u, tbr_88()); W(0xC0F38080u, tbr_80()); W(0xC0F38090u, tbr_90()); W(0xC0F38094u, tbr_94()); }   /* SER17; PL87 nativ = ulozene */
    if (TA_ON()) {   /* SER15 T-A: ctecku stop; na poslednim snimku RCon8 zpet na RD 0x0B (jinak DEFM bez tabulky ⇒ zamrznuti jako PLAY19) */
        W(0xC0F085D0u, 0x80000000u); W(0xC0F08D3Cu, 0u);
        if (e3_left <= 1u && (ser_fl & SV_TA2)) { W(0xC0F37070u, ta2_save[0]); W(0xC0F37078u, ta2_save[1]); W(0xC0F3707Cu, ta2_save[2]); W(0xC0F37074u, ta2_save[3]); }
        if (e3_left <= 1u) { ConnectReadEDmac(0x0Bu, 8u);
            W(0xC0F38088u, 0x00020030u); W(0xC0F38080u, 0x08E50002u); W(0xC0F38090u, 0u); W(0xC0F38094u, 0x08E80000u); }
    }
    /* PLAY6: abort-only (PLAY4d) nahrazen previnutim ch13/14 na zastaveni SSLT (e6_rewind) */
    if (a0_fb == 5u || a0_fb == 7u) { W(0xC0F08BC0u, 0u); W(0xC0F08BB8u, 0u); if (a0_70sv == 1u) W(0xC0F37070u, a0_37070); a0_b5n++;
        if (a0_fb == 7u) { W(0xC0F08074u, 0u); W(0xC0F05020u, 0u); a0_b7n++; } }   /* B7: + UNPACK24 necinny a conn 0 odpojeny jako A (dalsi snimek e2_hookA + ConnectRead znovu) */   /* A0 B5: stop seznam UNPACK24 (ROM FFA203A4) pred 08070 stop; e2_hookA ho dalsi snimek znovu nastavi */
    W(0xC0F08060u, 0x80000000u); W(0xC0F37270u, 0x80000000u);
    W(0xC0F08070u, 0x80000000u); W(0xC0F38808u, 0); W(0xC0F38804u, 0x80000000u); W(0xC0F38860u, 0);
    e2_rb_t = (uint32_t)get_us_clock();
    e2_state = 3;
    {   uint32_t d = e2_rd_n ? e2_rd_t - e2_t0 : 0xFFFFFFFFu;
        if (e2_rd_n && d < e3_rdmin) e3_rdmin = d;
        if (e2_rd_n && d > e3_rdmax) e3_rdmax = d;
        e3_done++;
        if (e3_left > 1u) { e3_left--; e2_rd_n = 0; e2_arm = 1; e2_state = 0; e2_rows_i = 0; }   /* dalsi snimek (smerovani zustava) */
        else e2_finish();
    }
}
static void e2_finish(void)   /* konec testu (STOP list posledniho snimku; SER1: i nouzove z rl_task) */
{
        {
            if (x5a1_on) { a1s_te = (uint32_t)get_us_clock(); if (a1_p1s && &crop_x5_a1win) { crop_x5_a1win = 0; a1s_end = 1u; } }   /* FX166 P1S: zive okno od dalsiho snimku */
            if (o4l_ab && &crop_x5_8024 && crop_x5_8024 == (int)O4L_W) crop_x5_8024 = 0;   /* FX229 O4L: zive snimky zase W 3424 */
            e3_left = 0;
            W(0xC0F38120u, 0); W(0xC0F38018u, 0); W(0xC0F3881Cu, 0);   /* konec: smerovani zpet PRED dalsim latchem */
            if (e3_p_saved) { MEM(0x0002D324u + 0x24u) = e3_p1; MEM(0x0002D324u + 0x28u) = e3_p2; e3_p_saved = 0; }   /* PLAY4b: SSLT p1/p2 zpet */
            e6_first = 0; e6_bounce_req = 1;   /* PLAY6: po testu plny reinit LV (Canon vse nastavi cisto) */
            W(0xC0F08BA8u, 0); if (e21_saved) { W(0xC0F37274u, e21_o37274); e21_saved = 0; }
            W(0xC0F08214u, 1); W(0xC0F08DB0u, 1);
            if (a0_used) { W(0xC0F08BC0u, 0u); W(0xC0F08BB8u, 0u); W(0xC0F08074u, 0u); W(0xC0F05020u, 0u); a0_used = 0u; }   /* A0: UNPACK24 + conn 0 na LV hodnoty (E0 [M]) */
            if (a0_70w) { W(0xC0F37070u, a0_37070); a0_70w = 0u; }   /* A0 B2: 37070 na LV hodnotu */
            if (a0_78w) { W(0xC0F08078u, a0_78); a0_78w = 0u; }      /* A0 B4: 08078 na stin */
            if (a0_b8w) { W(0xC0F08654u, a0_654); W(0xC0F08DB8u, a0_db8); W(0xC0F08580u, a0_580); a0_b8w = 0u; }   /* A0 B8: open bity na stin */
            if (e13_saved) { for (int k = 5; k >= 0; k--) W(e14_r[k], e14_o[k]); e13_saved = 0; }   /* PLAY14 zpet (opacne) */   /* PLAY9: zpet na LV (EEKO FUN_01e13acc) */
            e3_route = 0;
        }
}
#undef W
/* PLAY3b: objektivni dukaz — svisly jasovy profil develop vystupu (Y z UYVY, 3808 B/r., 2266 r., pasy po 8 r., 60 vzorku/pas)
 * pred E3 a uprostred E3; offline korelace: posun ~300 r. ⇒ Shrek bere pamet. Cte hotovy (posledne dopsany) buffer A/B. */
#define PF_N 283
static uint16_t pf_pre[PF_N], pf_mid[PF_N]; static volatile uint32_t pf_have = 0, pf_base_pre = 0, pf_base_mid = 0;
static uint32_t pf_take(uint16_t *out)
{
    uint32_t p = dv_lastp;   /* posledni ukazatel ch 0x0A (cached alias) ⇒ buffer, ktery develop prave dopsal */
    uint32_t base = (p >= 0x0C580000u && p < 0x0C580000u + 0x880000u) ? 0x4C580000u : 0x51680000u;
    for (int band = 0; band < PF_N; band++) {
        uint32_t sum = 0;
        for (int r = 0; r < 8; r += 4) {
            volatile uint8_t *row = (volatile uint8_t *)(base + (uint32_t)(band * 8 + r) * 3808u);
            for (int x = 1; x < 3808; x += 128) sum += row[x];   /* Y bajty (UYVY: lichy) */
        }
        out[band] = (uint16_t)sum;
    }
    return base;
}
static void e2_write(void)
{
    char fn[32]; uint32_t sz; int i;
    if (ser_on) { i = 0; snprintf(fn, sizeof(fn), "ML/LOGS/S%02dV%X.TXT", (int)ser_idx, (unsigned)ser_vi); }   /* SER1 */
    else if (e7_idx >= 0) { i = e7_idx; snprintf(fn, sizeof(fn), "ML/LOGS/LVE%02d.TXT", i); }
    else { for (i = 0; i < 100; i++) { snprintf(fn, sizeof(fn), "ML/LOGS/LVE%02d.TXT", i); if (FIO_GetFileSize(fn, &sz) != 0) break; } }
    if (i >= 100) return;
    FILE *f = FIO_CreateFile(fn); if (!f) return;
    static char b[2048]; int n = 0;
    n += snprintf(b + n, sizeof(b) - n, "PLAY43/E3 %s | hook ret %d, kicku %d | stav %d | zdroj %x | ch08 dojel %d za %d us | rollback za %d us | ch13 pri STOPu ptr %x bezi %d\n",
                  fn, e2_ret, (int)e2_kick, (int)e2_state, (unsigned)e2_src, (int)e2_rd_n, e2_rd_n ? (int)(e2_rd_t - e2_t0) : -1, (int)(e2_rb_t - e2_t0),
                  (unsigned)e2_ch13_stop, (int)e2_ch13_act);
    n += snprintf(b + n, sizeof(b) - n, "radky developu dalsich snimku: %d %d %d %d | wd %d\n", (int)e2_rows_after[0], (int)e2_rows_after[1], (int)e2_rows_after[2], (int)e2_rows_after[3], (int)wd_n);
    n += snprintf(b + n, sizeof(b) - n, "E3: snimku %d (posun %d r.) ch08 min %d max %d us | abort13 %d abort14 %d\n", (int)e3_done, (int)E3_SHIFT, (int)e3_rdmin, (int)e3_rdmax, (int)e4_ab13, (int)e4_ab14);
    FIO_WriteFile(f, b, n); n = 0;
    {   static char zb[4096]; int m = 0;
        m += snprintf(zb + m, sizeof(zb) - m, "PLAY14 orig 37000 %x 37004 %x 37008 %x 37010 %x 3702C %x 37074 %x | Canon zapisy C0F38xxx+37010 za testu: %d (substituci %d) | sn cesta(1 engio,2 list) reg puvodni nova\n", (unsigned)e14_o[0], (unsigned)e14_o[1], (unsigned)e14_o[2], (unsigned)e14_o[3], (unsigned)e14_o[4], (unsigned)e14_o[5], (int)e12_n, (int)e12_sub);
        for (uint32_t i = 0; i < e12_n && i < E12_N; i++) {
            m += snprintf(zb + m, sizeof(zb) - m, "Z %d %d %x %x %x\n", (int)e12_fr[i], (int)e12_src[i], (unsigned)(e12_a[i] & 0xFFFFFu), (unsigned)e12_v[i], (unsigned)e12_nv[i]);
            if (m > (int)sizeof(zb) - 64) { FIO_WriteFile(f, zb, m); m = 0; }
        }
        if (m) FIO_WriteFile(f, zb, m);
        e12_n = 0; e12_sub = 0;
    }
    n += snprintf(b + n, sizeof(b) - n, "PLAY43 develop substituce: zprav %d, prepsano poli %d, sada Shreku %d\n", (int)e42_msg, (int)e42_sub, (int)e43_set); e43_set = 0; e42_msg = e42_sub = 0;
    n += snprintf(b + n, sizeof(b) - n, "PLAY38 abort ch4 (ochrana zdroje): %d\n", (int)e38_ab); e38_ab = 0;
    n += snprintf(b + n, sizeof(b) - n, "PLAY32 osa RD sn.10 (us bajty bezi):");
    for (uint32_t k = 0; k < e32_n; k++) n += snprintf(b + n, sizeof(b) - n, " %d:%d:%d", (int)e32_t[k], (int)(e32_p[k] - (e32_src & 0x3FFFFFFFu)), (int)e32_run[k]);
    n += snprintf(b + n, sizeof(b) - n, "\n"); e32_n = 0;
    n += snprintf(b + n, sizeof(b) - n, "PLAY11 start po ch13: ok %d timeout %d | cekani us:", (int)e11_ok, (int)e11_to); for (int k = 0; k < 12; k++) n += snprintf(b + n, sizeof(b) - n, " %x", (unsigned)e11_w[k]); n += snprintf(b + n, sizeof(b) - n, "\n"); e11_ok = e11_to = 0;
    n += snprintf(b + n, sizeof(b) - n, "PLAY9 Canon zapisy 08214/08DB0 behem testu %d (posledni %x)\n", (int)e9_cw, (unsigned)e9_last); e9_cw = 0;
    n += snprintf(b + n, sizeof(b) - n, "PLAY6 previnuti %d (selhalo %d) CLC13 %x CLC14 %x\n", (int)e6_rw, (int)e6_rw_fail, (unsigned)MEM(0x0002D334u), (unsigned)MEM(0x0002D338u));
    n += snprintf(b + n, sizeof(b) - n, "ch13 regs:");
    for (uint32_t a = 0xC0F26300u; a <= 0xC0F26328u; a += 4u) n += snprintf(b + n, sizeof(b) - n, " %02x:%x", (unsigned)(a & 0xFFu), (unsigned)MEM(a));
    n += snprintf(b + n, sizeof(b) - n, "\n");
    n += snprintf(b + n, sizeof(b) - n, "Shrek A shamem:");
    for (uint32_t a = 0xC0F38000u; a <= 0xC0F380A4u; a += 4u) n += snprintf(b + n, sizeof(b) - n, " %02x:%x", (unsigned)(a & 0xFFu), (unsigned)shamem_read(a));
    n += snprintf(b + n, sizeof(b) - n, " | 38824:%x 3881C:%x 38804:%x", (unsigned)MEM(0xC0F38824u), (unsigned)MEM(0xC0F3881Cu), (unsigned)MEM(0xC0F38804u));
    n += snprintf(b + n, sizeof(b) - n, " | 38120:%x 38124:%x 38800:%x 38808:%x\n", (unsigned)shamem_read(0xC0F38120u), (unsigned)shamem_read(0xC0F38124u), (unsigned)shamem_read(0xC0F38800u), (unsigned)shamem_read(0xC0F38808u));
    FIO_WriteFile(f, b, n);
    {   static char db[4096]; int m = 0;
        m += snprintf(db + m, sizeof(db) - m, "PO SNIMCICH (b31 = bezi): i ch13 ch14 ch08 ch08_us nove_ulohy_developu flagy(+8<<16|+4) int(388E8<<16|380E8) ch13_pri_dojeti_ch08 ch14_pri_dojeti\n");
        for (uint32_t i = 0; i < d4_n && i < D4_N; i++) {
            m += snprintf(db + m, sizeof(db) - m, "%d %x %x %x %d %d %x %x %x %x\n", (int)i, (unsigned)d4_c13[i], (unsigned)d4_c14[i], (unsigned)d4_c08[i], (int)d4_rd[i], (int)d4_ply[i], (unsigned)d4_fl[i], (unsigned)d4_int[i], (unsigned)d8_mid13[i], (unsigned)d8_mid14[i]);
            if (m > (int)sizeof(db) - 80) { FIO_WriteFile(f, db, m); m = 0; }
        }
        if (m) FIO_WriteFile(f, db, m);
    }
    {   static char tb[4096]; int m = 0;   /* PLAY7 */
        m += snprintf(tb + m, sizeof(tb) - m, "E7 REGS:");
        for (unsigned k = 0; k < E7_NR; k++) m += snprintf(tb + m, sizeof(tb) - m, " %x", (unsigned)(e7_r[k] & 0xFFFFFu));
        m += snprintf(tb + m, sizeof(tb) - m, "\n");
        for (uint32_t i = 0; i < d4_n && i < D4_N; i++) for (int w = 0; w < 2; w++) {
            m += snprintf(tb + m, sizeof(tb) - m, "E7 %s %d:", w ? "SP" : "ST", (int)i);
            for (unsigned k = 0; k < E7_NR; k++) m += snprintf(tb + m, sizeof(tb) - m, " %x", (unsigned)(w ? e7_sp[i][k] : e7_st[i][k]));
            m += snprintf(tb + m, sizeof(tb) - m, "\n");
            if (m > (int)sizeof(tb) - 400) { FIO_WriteFile(f, tb, m); m = 0; }
        }
        for (int w = 0; w < 4; w++) for (int h = 0; h < 2; h++) {
            m += snprintf(tb + m, sizeof(tb) - m, "E7 BLK%d %s t=%x:", w, h ? "B" : "A", (unsigned)e7_bt[w]);
            for (int k = 0; k < 128; k++) m += snprintf(tb + m, sizeof(tb) - m, " %x", (unsigned)e7_blk[w][h][k]);
            m += snprintf(tb + m, sizeof(tb) - m, "\n");
            FIO_WriteFile(f, tb, m); m = 0;
        }
        for (uint32_t k = 0; k < e7_vn; k++) m += snprintf(tb + m, sizeof(tb) - m, "E7 V%X t=%d w=%d pitch=%d h=%d sn=%d\n", (unsigned)k, (int)e7_vmeta[k][0], (int)e7_vmeta[k][1], (int)e7_vmeta[k][2], (int)e7_vmeta[k][3], (int)e7_vmeta[k][4]);
        for (uint32_t k = 0; k < e7_dn; k++) m += snprintf(tb + m, sizeof(tb) - m, "E7 D%X base=%x t=%d sn=%d\n", (unsigned)k, (unsigned)e7_dmeta[k][0], (int)e7_dmeta[k][1], (int)e7_dmeta[k][2]);
        if (m) FIO_WriteFile(f, tb, m);
    }
    {   static char pb[4096]; int m = 0;
        m += snprintf(pb + m, sizeof(pb) - m, "PROFIL pred (buf %x) / uprostred (buf %x), mame %d:\n", (unsigned)pf_base_pre, (unsigned)pf_base_mid, (int)pf_have);
        for (int i = 0; i < PF_N; i++) {
            m += snprintf(pb + m, sizeof(pb) - m, "%d %d\n", (int)pf_pre[i], (int)pf_mid[i]);
            if (m > (int)sizeof(pb) - 32) { FIO_WriteFile(f, pb, m); m = 0; }
        }
        if (m) FIO_WriteFile(f, pb, m);
        pf_have = 0;
    }
    FIO_CloseFile(f);
    if (!ser_on) { beep(); NotifyBox(3000, "E2 log %s", fn); }
}
/* ═══ SER1 — SERIE TESTU PREHRAVANI (02.10.) ═══════════════════════════════════════════════════════════════════
 * Spousteni BEZ MENU: na karte ML/SERIE.CFG (pismena serii, napr. "ABD"; D = DC1 decimace nahledu) ⇒ 5 s po startu 1x3 LV (FIRE, menu zavrene, ne REC)
 * vlastni task projede serie; po dokonceni CFG ⇒ SERIE.DON. Za behu varianty NIC na kartu (zachyceni do RAM, zapis az po variante).
 * A (raw ON): T0 R1 T1 T1b T2 T4 R2 T5 T6 · B (raw OFF): T0 R1 T3 · C (pasivne): MLV hlavicky + rychlost cteni A:/B:.
 * Vystup: ML/LOGS/SnnSUM.TXT (souhrn + VERDIKTY, prepisuje se po kazde variante), SnnVk.TXT (log E2), SnnVkM.TXT (MB1, denik, otisk),
 * SnnVkL.BIN (L0 A|B pruh 512 B × 2368 r.), SnnVkD.BIN (develop A|B kazdy 16. r.), SnnVkC.422 (LCD). Nastroj: tools/ser_analyze.py */
#define SER_MARK "ML/DC1.DON"   /* DC1: znacka auto serie D (smazat ⇒ serie znovu) */
typedef struct { const char *name; uint32_t fl, frames, r70, r7C, xreg, xval; const uint32_t *xl; } ser_var_t;   /* SER6: xreg/xval; SER9: xl = {reg,val}…,0 */
#define R7C_P43 ((16u + 486u) << 16 | 16u)
#define R70_T1  0x08E701E6u
static const ser_var_t ser_A[] = {   /* SER2: zaklad T1b (SER1: zkoseni 0) */
    { "T1b zaklad",             SV_NO_870,                            48u,  R70_T1,  R7C_P43 },
    { "T1b+zdroj stridave",     SV_NO_870 | SV_ALT_SRC,               48u,  R70_T1,  R7C_P43 },
    { "T1b+zdroj+sady strid.",  SV_NO_870 | SV_ALT_SRC | SV_ALT_SET,  48u,  R70_T1,  R7C_P43 },
};
static const ser_var_t ser_B[] = {
    { "T1b raw OFF (kontrola)", SV_NO_870,                            48u,  R70_T1,  R7C_P43 },
};
/* SER9 pruhy (REPORT_PRUHY_2.md): T3 delka radku vystupu A, T4 SSLT sada Canon (PLAY15), T1 koherentni q=417 (vzorce EEKO 09e08/0ae18 z hodnot bloku A q=487), T2 roztec 4096 */
/* DC1 SERIE D (decimace RD 0x2A, 1 promenna proti D0; geometrie Shreku/developu = TB1). Poradi od nejbezpecnejsi, skupiny (2-urovnovy deskriptor) posledni. */
#define SV_D0 (SV_NO_870 | SV_TB | SV_LIVE)
static const ser_var_t ser_D[] = {
    { "D0 TB1 zivy RAW (reference)",      SV_D0,                        48u, R70_T1, R7C_P43 },
    { "D1 3:1 off1b=2xb",                 SV_D0 | SV_DEC3,              48u, R70_T1, R7C_P43 },
    { "D2 2:1 off1b=xb (kontrola Bayer)", SV_D0 | SV_DEC2,              48u, R70_T1, R7C_P43 },
    { "D4 3:1 sachovnice (geometrie)",    SV_NO_870 | SV_TB | SV_DEC3,  48u, R70_T1, R7C_P43 },
    { "D3 3:1 skupiny 3x (ya/yn/off3)",   SV_D0 | SV_DEC3 | SV_DEC3S,   48u, R70_T1, R7C_P43 },
};
static const char *const ser_D_pred[] = {
    "D0: LCD = posledni ziva scena (staticka), barvy jako LV; fps10 ~230; RD dojel 48/48; LV CISTE",
    "D1: cela scena v hornich 780/2280 = 34 % vysky, svisle stlacena 3x; BARVY = D0 (lichy krok); spodnich 66 % = pamet za snimkem (smeti); RD cas = D0 +-10 %; LV CISTE",
    "D2: cela scena v hornich 1170/2280 = 51 % stlacena 2x; BARVY SPATNE (jen faze R-G, chybi modra/druha zelena); RD dojel; LV CISTE",
    "D4: sachovnice 160 px siroka, 53-54 r. vysoka na vstupu (3x nizsi nez v D0/PLAY43); RD dojel; LV CISTE",
    "D3: 3 pasy po 780 r. pod sebou (+2 r.), kazdy = cela scena stlacena 3x, ZADNE smeti; RD dojel; RB 28 = ff7edb90 (off3). Jinak = xn=0+yn>0 na HW jinak (Canon tuto kombinaci nepouziva)",
};
static const ser_var_t ser_TB1 = { "TB1 IN-A z portu 2", SV_NO_870 | SV_EXT_SRC | SV_TB, 48u, R70_T1, R7C_P43, 0, 0, 0 };
static int ser_menu = 0;
static volatile uint32_t ser_req = 0, ser_started = 0, ser_abort = 0, ser_done = 0, ser_raw_changed = 0;
static char ser_plan[8] = "";
static char ser_stat[48] = "neaktivni";
static char ser_ph[40] = ""; static volatile uint32_t ser_t_start = 0, ser_t_done = 0, ser_nv = 0;
#define SER_PH(...) snprintf(ser_ph, sizeof(ser_ph), __VA_ARGS__)
static void ser_draw(uint32_t now)   /* SER1b: indikace na LCD, ze serie zije (rl_task 10×/s, ne v menu) */
{
    if (ps.on || x5a1_on) return;   /* PL1: prehravac kresli vlastni OSD; X5A (FX152): tester x5 kresli vlastni (x5at_tick) */
    if (!(ser_on || (ser_t_done && now - ser_t_done < 30000u)) || gui_menu_shown() || !lv) return;
    uint32_t s = (now - ser_t_start) / 1000u;
    static const char sp[4] = { '|', '/', '-', '\\' };
    bmp_printf(FONT(FONT_MED, ser_on ? COLOR_YELLOW : COLOR_GREEN1, COLOR_BLACK), 10, 40, "SERIE %s %c %d:%02d   ", ser_on ? "BEZI" : "HOTOVO - vypni", sp[(now / 250u) & 3u], (int)(s / 60u), (int)(s % 60u));
    bmp_printf(FONT(FONT_MED, COLOR_WHITE, COLOR_BLACK), 10, 70, "%-40s", ser_stat);
    bmp_printf(FONT(FONT_MED, COLOR_WHITE, COLOR_BLACK), 10, 100, "%-40s", ser_ph);
}
/* souhrn v RAM, prepis celeho souboru po kazde variante (preziti zamrznuti). Za sezeni prehravace (sp_cl) jde vse do souhrnu
 * lvplay (PnnSUM.TXT), jinak do vlastniho SnnSUM.TXT serie testu (buffer az v ser_alloc, jen kdyz serie bezi). */
#define SER_SUM_SZ 49152
static char *ser_sum = 0; static int ser_sn = 0; static volatile int sp_cl = 0;
#define SP(...) do { char *b_ = sp_cl ? cl->log : ser_sum; int c_ = sp_cl ? cl->log_cap : SER_SUM_SZ, *n_ = sp_cl ? cl->log_len : &ser_sn; \
                     if (b_ && *n_ < c_ - 2) { *n_ += snprintf(b_ + *n_, c_ - *n_, __VA_ARGS__); if (*n_ > c_ - 2) *n_ = c_ - 2; } } while (0)
static void ser_flush(void)
{
    if (sp_cl) { cl->log_flush(); return; }
    if (!ser_sum) return;
    char fn[32]; snprintf(fn, sizeof(fn), "ML/LOGS/S%02dSUM.TXT", ser_idx);
    FILE *f = FIO_CreateFile(fn); if (!f) return;
    FIO_WriteFile(f, ser_sum, ser_sn); FIO_CloseFile(f);
}
/* ── otisk (stin shamem) ── */
static const uint32_t ot_rng[][2] = {
    { 0xC0F37000u, 0xC0F37014u }, { 0xC0F3702Cu, 0xC0F3702Cu }, { 0xC0F37074u, 0xC0F37074u }, { 0xC0F37270u, 0xC0F37274u },
    { 0xC0F08060u, 0xC0F08070u }, { 0xC0F08104u, 0xC0F08104u }, { 0xC0F08214u, 0xC0F08214u }, { 0xC0F08274u, 0xC0F08274u },
    { 0xC0F08BA8u, 0xC0F08BA8u }, { 0xC0F08DB0u, 0xC0F08DB0u }, { 0xC0F05000u, 0xC0F050FCu }, { 0xC0F38000u, 0xC0F380A4u },
    { 0xC0F38120u, 0xC0F38124u }, { 0xC0F38800u, 0xC0F388A4u }, { 0xC0F38BC0u, 0xC0F38BDCu },
};
#define OT_MAX 224
static uint32_t ot_r[OT_MAX], ot_base[OT_MAX], ot_cur[OT_MAX]; static uint8_t ot_vol[OT_MAX]; static int ot_n = 0;
static void ot_init(void)
{
    if (ot_n) return;
    for (unsigned g = 0; g < sizeof(ot_rng) / 8; g++) for (uint32_t a = ot_rng[g][0]; a <= ot_rng[g][1] && ot_n < OT_MAX; a += 4u) ot_r[ot_n++] = a;
    for (int i = 0; i < WD_NR && ot_n < OT_MAX; i++) ot_r[ot_n++] = wd_reg[i];
}
static void ot_take(uint32_t *o) { for (int i = 0; i < ot_n; i++) o[i] = (uint32_t)shamem_read(ot_r[i]); }
static int ot_find(uint32_t a) { for (int i = 0; i < ot_n; i++) if (ot_r[i] == a) return i; return -1; }
static int ot_diff(void) { int d = 0; ot_take(ot_cur); for (int i = 0; i < ot_n; i++) if (!ot_vol[i] && ot_cur[i] != ot_base[i]) d++; return d; }
/* ── zachyceni do RAM (alokace jen pri initu, kdyz je SERIE.CFG) ── */
#define CAP_L0  (2368u * 512u)
#define CAP_DEV (142u * 3808u)
#define CAP_V   (1440u * 486u)
static uint8_t *ser_ext = 0;   /* SER2: dekodovany snimek (kesovany alias, rozteč 3640 B) */
static uint8_t *cap_l0a = 0, *cap_l0b = 0, *cap_dev = 0, *cap_v = 0;
static uint32_t cap_have = 0, cap_vw = 0, cap_vp = 0, cap_vh = 0, cap_vsz = 0, cap_fr = 0, cap_set = 0;
static void ser_alloc(void)
{
    if (!cap_l0a) cap_l0a = malloc(CAP_L0);
    if (!cap_l0b) cap_l0b = malloc(CAP_L0);
    if (!cap_dev) cap_dev = malloc(2u * CAP_DEV);
    if (!cap_v)   cap_v   = malloc(CAP_V);
    if (!ser_sum) ser_sum = malloc(SER_SUM_SZ);
}
static void ser_capture(void)   /* uprostred testu, z ser_task: jen cteni pameti */
{
    cap_have = 0; cap_fr = e3_done; cap_set = e43_set;
    if (cap_l0a) for (uint32_t r = 0; r < 2368u; r++) memcpy(cap_l0a + r * 512u, (void *)(0x4B600000u + r * 4096u), 512);
    if (cap_l0b) for (uint32_t r = 0; r < 2368u; r++) memcpy(cap_l0b + r * 512u, (void *)(0x50700000u + r * 4096u), 512);
    if (cap_dev) for (uint32_t r = 0; r < 142u; r++) { memcpy(cap_dev + r * 3808u, (void *)(0x4C580000u + r * 16u * 3808u), 3808);
                                                    memcpy(cap_dev + CAP_DEV + r * 3808u, (void *)(0x51680000u + r * 16u * 3808u), 3808); }
    struct vram_info *v = get_yuv422_vram();
    if (cap_v && v && v->vram) { cap_vw = v->width; cap_vp = v->pitch; cap_vh = v->height; cap_vsz = v->pitch * v->height; if (cap_vsz > CAP_V) cap_vsz = CAP_V; memcpy(cap_v, v->vram, cap_vsz); }
    cap_have = 1;
}
static void ser_wfile(const char *suf, const void *a, uint32_t na, const void *b, uint32_t nb)
{
    char fn[32]; snprintf(fn, sizeof(fn), "ML/LOGS/S%02dV%X%s", ser_idx, (unsigned)ser_vi, suf);
    FILE *f = FIO_CreateFile(fn); if (!f) return;
    if (a && na) FIO_WriteFile(f, a, na);
    if (b && nb) FIO_WriteFile(f, b, nb);
    FIO_CloseFile(f);
}
static uint32_t ser_src_crc(void)   /* 37 radku zdroje (kazdy 64.) — prepsal nekdo zdroj za testu? */
{
    if (!e39_buf) return 0;
    volatile uint32_t *b = (volatile uint32_t *)((uint32_t)e39_buf | 0x40000000u); uint32_t h = 0x5EED;
    for (uint32_t k = 0; k < 37u; k++) for (uint32_t w = 0; w < 910u; w++) h = ((h << 5) | (h >> 27)) ^ b[k * 64u * 910u + w];
    return h;
}
static uint32_t ser_dev_hash(void)   /* jako wd_step: 64 Y vzorku posledne dopsaneho developu */
{
    uint32_t p = dv_lastp, base = (p >= 0x0C580000u && p < 0x0C580000u + 0x880000u) ? 0x4C580000u : 0x51680000u, h = 0;
    for (int k = 0; k < 64; k++) h = h * 31u + ((volatile uint8_t *)base)[(uint32_t)(k * 35 + 40) * 3808u + 1u + (uint32_t)(k & 15) * 234u];
    return h;
}
static int ser_ok_lv(void) { return lv && !LV_PAUSED && !RECORDING && (lv_dispsize == 1 || (x5a1_on && lv_dispsize == 5)) && !gui_menu_shown() && PL_HW_ON; }   /* PL87; X5A (FX152): x5 jen za kroku testeru */
static int ser_wait_lv(uint32_t ms) { uint32_t t = (uint32_t)get_ms_clock(); while (!ser_ok_lv()) { if ((uint32_t)get_ms_clock() - t > ms) return 0; msleep(100); } return 1; }
static int ser_bounce(void)
{
    for (int k = 0; k < 20; k++) { if (ser_ok_lv() && lv_bounce()) return 1; msleep(250); }
    return 0;
}
/* zdravi LV: fps celych snimku developu za 2 s, stoji obraz?, p1/p2 = baseline */
static uint32_t ck_fps10 = 0, ck_frozen = 0, ck_p = 0, ck_ot = 0, ck_rows = 0;
static int ser_check(void)
{
    msleep(1500);
    uint32_t c0 = ser_cf, t0 = (uint32_t)get_ms_clock(), h0 = ser_dev_hash();
    msleep(2000);
    uint32_t dt = (uint32_t)get_ms_clock() - t0; if (!dt) dt = 1;
    ck_fps10 = (ser_cf - c0) * 10000u / dt; ck_frozen = (ser_dev_hash() == h0); ck_rows = dv_lastrows;
    ck_p = (MEM(0x0002D324u + 0x24u) == ser_bp1 && MEM(0x0002D324u + 0x28u) == ser_bp2);
    ck_ot = (uint32_t)ot_diff();
    return ck_fps10 >= 180u && !ck_frozen && !e3_route;   /* p1/p2 jen hlasit (Canon je po reinitu muze mit jinak) */
}
static void ser_emergency(void)   /* test nedobehl ⇒ uklid z tasku (poradi: zastavit zbrojeni, RD, vstup B, pak e2_finish) */
{
    e2_arm = 0; e3_left = 0;
    if (MEM(E18_BASE) & 1u) AbortEDmac(E18_CH);
    if (TB_ON()) { hw_w(0xC0F3801Cu, 0x21u); hw_w(0xC0F38088u, tbr_88()); hw_w(0xC0F38080u, tbr_80()); hw_w(0xC0F38090u, tbr_90()); hw_w(0xC0F38094u, tbr_94()); }
    if (TA_ON() && (ser_fl & SV_TA2)) { hw_w(0xC0F37070u, ta2_save[0]); hw_w(0xC0F37078u, ta2_save[1]); hw_w(0xC0F3707Cu, ta2_save[2]); hw_w(0xC0F37074u, ta2_save[3]); }
    if (TA_ON()) { hw_w(0xC0F085D0u, 0x80000000u); hw_w(0xC0F08D3Cu, 0u); ConnectReadEDmac(0x0Bu, 8u);
        hw_w(0xC0F38088u, 0x00020030u); hw_w(0xC0F38080u, 0x08E50002u); hw_w(0xC0F38090u, 0u); hw_w(0xC0F38094u, 0x08E80000u); }
    hw_w(0xC0F08060u, 0x80000000u); hw_w(0xC0F37270u, 0x80000000u); hw_w(0xC0F08070u, 0x80000000u);
    hw_w(0xC0F38808u, 0); hw_w(0xC0F38804u, 0x80000000u); hw_w(0xC0F38860u, 0);
    e2_finish();
    e2_state = 0; e38_cont = 0; e38_on = 0; e6_first = 0; e6_bounce_req = 0;
}
static void ser_passive(const char *tag)   /* pasivni cteni (nic nemeni) */
{
    SP("P %s t=%d | MA1 31D9C=%x 31304..34:", tag, (int)get_ms_clock(), (unsigned)MEM(0x31D9Cu));
    for (uint32_t a = 0x31304u; a <= 0x31334u; a += 4u) SP(" %x", (unsigned)MEM(a));
    SP(" | 29C44:"); for (uint32_t a = 0x29C44u; a < 0x29C54u; a += 4u) SP(" %x", (unsigned)MEM(a));
    {   uint32_t t = MEM(0x29C48u);
        if (t >= 0x1000u && t < 0x40000000u && !(t & 3u)) {
            SP("\nP %s ZAMKY tab %x:", tag, (unsigned)t);
            for (int c = 0; c < 24; c++) {
                uint32_t h = t + (uint32_t)c * 8u, n = MEM(h + 4u);
                SP(" c%d[%x %x", c, (unsigned)MEM(h), (unsigned)n);
                if (n >= 0x1000u && n < 0x40000000u && !(n & 3u)) SP(" n:%x %x %x %x", (unsigned)MEM(n), (unsigned)MEM(n + 4u), (unsigned)MEM(n + 8u), (unsigned)MEM(n + 0xCu));
                SP("]");
            }
        }
    }
    SP("\nP %s SSLT 2D324:", tag); for (uint32_t a = 0x2D324u; a <= 0x2D33Cu; a += 4u) SP(" %x", (unsigned)MEM(a));
    SP(" | 4D600000:"); for (uint32_t a = 0x4D600000u; a <= 0x4D600058u; a += 4u) SP(" %x", (unsigned)MEM(a));
    SP("\nP %s stin 05024=%x 08214=%x 08DB0=%x 37010=%x 37274=%x 38870=%x 3887C=%x | conn1 STOP %x mimo-test-0E %d", tag,
       (unsigned)shamem_read(0xC0F05024u), (unsigned)shamem_read(0xC0F08214u), (unsigned)shamem_read(0xC0F08DB0u), (unsigned)shamem_read(0xC0F37010u),
       (unsigned)shamem_read(0xC0F37274u), (unsigned)shamem_read(0xC0F38870u), (unsigned)shamem_read(0xC0F3887Cu), (unsigned)ser_conn1_last, (int)ser_conn1_bad);
    {   uint32_t S = MEM(0x25E50u);
        SP(" | MEMNAVI S=%x", (unsigned)S);
        if (S >= 0x1000u && S < 0x40000000u && !(S & 3u)) { SP(" 48..58:"); for (uint32_t o = 0x48u; o <= 0x58u; o += 4u) SP(" %x", (unsigned)MEM(S + o)); SP(" CC=%x D0=%x", (unsigned)MEM(S + 0xCCu), (unsigned)MEM(S + 0xD0u)); }
    }
    SP(" | raw_buf %x ch4 %x\n", (unsigned)MEM(0x25F1Cu + 0x34u), (unsigned)MEM(0xC0F04400u));
}
static void ser_t0(const char *ser)
{
    snprintf(ser_stat, sizeof(ser_stat), "T0 %s", ser); SER_PH("baseline 3 s");
    ser_wait_lv(10000);
    ot_init();
    static uint32_t o1[OT_MAX], o2[OT_MAX];
    ot_take(ot_base); msleep(200); ot_take(o1); msleep(200); ot_take(o2);
    int nv = 0; for (int i = 0; i < ot_n; i++) { ot_vol[i] = (ot_base[i] != o1[i] || ot_base[i] != o2[i]); nv += ot_vol[i]; }
    for (int k = 0; k < 6; k++) ser_b14[k] = (uint32_t)shamem_read(e14_r[k]);
    ser_b37274 = (uint32_t)shamem_read(0xC0F37274u);
    ser_bp1 = MEM(0x0002D324u + 0x24u); ser_bp2 = MEM(0x0002D324u + 0x28u);
    ser_base_ok = 1;
    /* 2 s metrik */
    uint32_t S = MEM(0x25E50u), okS = (S >= 0x1000u && S < 0x40000000u && !(S & 3u));
    uint32_t cc0 = okS ? MEM(S + 0xCCu) : 0, d00 = okS ? MEM(S + 0xD0u) : 0, s0 = ser_cs, f0 = ser_cf, t0 = (uint32_t)get_ms_clock();
    hd_max = 0;
    uint32_t ch4 = 0, ns = 0;
    for (int k = 0; k < 200; k++) { if (MEM(0xC0F04400u) & 1u) ch4++; ns++; msleep(10); }
    uint32_t dt = (uint32_t)get_ms_clock() - t0; if (!dt) dt = 1;
    uint32_t ds = ser_cs - s0, df = ser_cf - f0;
    SP("\n=== SERIE %s — T0 (baseline) ===\nT0 %s: otisk %d reg (tekavych %d) | p1 %x p2 %x | 37274 %x | e14 %x %x %x %x %x %x\n", ser, ser, ot_n, nv,
       (unsigned)ser_bp1, (unsigned)ser_bp2, (unsigned)ser_b37274, (unsigned)ser_b14[0], (unsigned)ser_b14[1], (unsigned)ser_b14[2], (unsigned)ser_b14[3], (unsigned)ser_b14[4], (unsigned)ser_b14[5]);
    SP("T0 %s: dev celych %d / STOPu %d za %d ms = fps10 %d | rows %d | hd_max %d us | ch4 bezi %d/%d vzorku (raw %s) | MB1 alloc +%d free +%d\n", ser,
       (int)df, (int)ds, (int)dt, (int)(df * 10000u / dt), (int)dv_lastrows, (int)hd_max, (int)ch4, (int)ns, ch4 ? "ON" : "OFF?",
       (int)(okS ? MEM(S + 0xCCu) - cc0 : 0), (int)(okS ? MEM(S + 0xD0u) - d00 : 0));
    ser_passive(ser);
    ser_flush();
}
/* Varianta testu / proud prehravace (lvplay pres API): begin zbroji HW cestu, poll (~po 20 ms) hlida konec, end = verdikt + reinit LV.
 * 05.10. rozdeleno ze ser_variant, aby prehravac mohl ridit proud ze sve smycky dekoderu (o ulohu min). Chovani beze zmeny. */
static struct { const ser_var_t *v; int have_src; uint32_t crc0, cf0, cs0, t_arm, tmo, ok; } svx;
static int ser_var_begin(const ser_var_t *v)   /* 0 = LV neni pripraveno (nic nezbrojeno) */
{
    ser_vi++;
    snprintf(ser_stat, sizeof(ser_stat), "V%X/%d %s", (unsigned)ser_vi, (int)ser_nv, v->name); SER_PH("priprava");
    if (!ser_wait_lv(15000)) { SP("V%X %s: NEPROVEDENO (LV neni pripraveno 15 s)\n", (unsigned)ser_vi, v->name); ser_abort = 1; ser_flush(); return 0; }
    memset(jr_a, 0, sizeof(jr_a)); jr_n = 0; jr_full = 0;
    ser_fl = v->fl; ser_r38870 = v->r70; ser_r3887C = v->r7C; ser_xreg = v->xreg; ser_xval = v->xval; ser_xl = v->xl;
    ser_alt_sub = 0; ser_ch4_seen = 0; e38_ab = 0; e42_sub = 0; e42_msg = 0; e11_ok = 0; e11_to = 0; e12_sub = 0; e12_n = 0; e32_n = 0;
    cap_have = 0;
    /* zbrojeni jako PLAY43 (rl_task E2 blok), bez dumpu */
    e7_idx = -1;
    e10_fill();
    e38_cont = 1; if (!e38_loop) { e38_loop = 1; SetHPTimerAfterNow(200, e38_tick, e38_tick, 0); }
    msleep(100);
    int have_src;
    if (v->fl & SV_EXT_SRC) { e39_buf = ser_ext; have_src = (ser_ext != 0); }   /* SER2 D4 */
    else if (v->fl & SV_LIVE) { e39_buf = (uint8_t *)MEM(0x25F1Cu + 0x34u); have_src = (e39_buf != 0); }   /* DC1: posledni zivy RAW snimek */
    else have_src = e39_fill();
    dc_off1b = 0; dc_ya = 0; dc_yn = 0; dc_yb = 0; dc_off3 = 0; dc_skip = 0; dc_span = 0; dc_src = 0;
    uint32_t crc0 = ser_src_crc();
    pf_base_pre = pf_take(pf_pre); pf_have = 1;
    RegisterEDmacCompleteCBR(E18_CH, e2_rd_done, 0);
    e2_rows_i = 0; e3_done = 0; d4_n = 0; d4_ply0 = ply_calls; e3_rdmin = 0xFFFFFFFFu; e3_rdmax = 0;
    hd_max = 0;
    svx.v = v; svx.have_src = have_src; svx.crc0 = crc0; svx.cf0 = ser_cf; svx.cs0 = ser_cs; svx.t_arm = (uint32_t)get_ms_clock(); svx.tmo = v->frames * 50u + 3000u; svx.ok = 1;
    e3_left = v->frames; if (a1_p1s && x5a1_on) a1s_req = 1; else e2_arm = 1;   /* FX166 P1S: e2_arm az v haku STOP x5 spolu s oknem */
    return 1;
}
static int ser_var_poll(uint32_t now)   /* 1 = konec */
{
    const ser_var_t *v = svx.v;
    SER_PH("test snimek %d/%d", (int)e3_done, (int)v->frames);
    if (!ps.on && !cap_have && e3_done >= v->frames / 2u && e3_left) ser_capture();
    if (ps.on && ps.quit && e3_left > 2u) e3_left = 2u;   /* PL1: konec prehravani ⇒ dobehnout 2 snimky a normalni uklid */
    if (e2_state == 3u && !e3_left) {   /* posledni snimek hotov ⇒ 4 snimky developu po testu (jako PLAY43) */
        uint32_t tw = now; while (e2_rows_i < 4u && (uint32_t)get_ms_clock() - tw < 600u) msleep(20);
        return 1;
    }
    if (now - svx.t_arm > svx.tmo) { svx.ok = 0; ser_emergency(); return 1; }
    if ((hw_nat || hg == &hg_x5) && !e3_done && now - svx.t_arm > 4000u) {   /* PL87: v nativu se test nerozbehl ⇒ nouzovy uklid (jinak timeout ~hodiny); X5A (FX152) totez v x5 */
        SP("NATIV: test nenabehl za 4 s | e2_arm %d e2_state %d e6_first %d kick %d | 2D324+18 %x\n", (int)e2_arm, (int)e2_state, (int)e6_first, (int)e2_kick, (unsigned)MEM(0x0002D324u + 0x18u));
        svx.ok = 0; ser_emergency(); return 1; }
    if (ps.on && ps.shut) { svx.ok = 0; return 1; }   /* PL24: vypinani — smerovani uz zrusil deinit (ser_emergency) */
    return 0;
}
static void ser_var_end(void)
{
    const ser_var_t *v = svx.v; int have_src = svx.have_src; uint32_t crc0 = svx.crc0, cf0 = svx.cf0, cs0 = svx.cs0, ok = svx.ok;
    uint32_t t_end = (uint32_t)get_ms_clock(), dt = t_end - svx.t_arm; if (!dt) dt = 1;
    UnregisterEDmacCompleteCBR(E18_CH);
    e38_cont = 0;
    /* verdikt — PRED e2_write (ten nuluje citace) */
    uint32_t n = d4_n < D4_N ? d4_n : D4_N, fl_lo1 = 0, fl_hi1 = 0, rd_ok = 0;
    for (uint32_t i = 0; i < n; i++) { if ((d4_fl[i] & 0xFFFFu) == 1u) fl_lo1++; if ((d4_fl[i] >> 16) == 1u) fl_hi1++; if (d4_rd[i] != 0xFFFFFFFFu) rd_ok++; }
    uint32_t crc1 = ser_src_crc(), hdm = hd_max, set = e43_set, sub42 = e42_sub, ab = e38_ab, c4 = ser_ch4_seen, alt = ser_alt_sub, ok11 = e11_ok, to11 = e11_to, sub12 = e12_sub;
    uint32_t c1 = (uint32_t)shamem_read(0xC0F05024u), p_ok = (MEM(0x0002D324u + 0x24u) == ser_bp1 && MEM(0x0002D324u + 0x28u) == ser_bp2);
    SER_PH("zapis logu");
    if (ps.on) { e12_n = 0; e12_sub = 0; pf_have = 0; } else e2_write();   /* PL1: prehravac bez logu E2 */
    e2_state = 0; e2_arm = 0; e39_buf = 0; e6_bounce_req = 0; pf_have = 0;
    /* zachycene obrazy (az ted, mimo test) */
    if (cap_have && !ps.on) {
        ser_wfile("L.BIN", cap_l0a, cap_l0a ? CAP_L0 : 0, cap_l0b, cap_l0b ? CAP_L0 : 0);
        if (cap_dev) ser_wfile("D.BIN", cap_dev, 2u * CAP_DEV, 0, 0);
        if (cap_v && cap_vsz) ser_wfile("C.422", cap_v, cap_vsz, 0, 0);
    }
    /* meta: MB1 po snimcich + denik zapisu */
    if (!ps.on) {   static char mb[8192]; int m = 0;
        m += snprintf(mb + m, sizeof(mb) - m, "SER1 %s fl %x frames %d | cap fr %d set %d L0a %x L0b %x dev %x V %x w %d pitch %d h %d\nMB i S+CC S+D0 S+54\n",
                      v->name, (unsigned)v->fl, (int)v->frames, (int)cap_fr, (int)cap_set, (unsigned)cap_l0a, (unsigned)cap_l0b, (unsigned)cap_dev, (unsigned)cap_v, (int)cap_vw, (int)cap_vp, (int)cap_vh);
        for (uint32_t i = 0; i < n && m < (int)sizeof(mb) - 64; i++) m += snprintf(mb + m, sizeof(mb) - m, "MB %d %x %x %x\n", (int)i, (unsigned)ser_mb[i][0], (unsigned)ser_mb[i][1], (unsigned)ser_mb[i][2]);
        ser_wfile("M.TXT", mb, m, 0, 0); m = 0;
        m += snprintf(mb + m, sizeof(mb) - m, "JR (nase zapisy: reg posledni pocet T0stin) n=%d plne=%d\n", (int)jr_n, (int)jr_full);
        for (uint32_t h = 0; h < JR_N && m < (int)sizeof(mb) - 64; h++) if (jr_a[h]) {
            int i = ot_find(jr_a[h]);
            if (i >= 0) m += snprintf(mb + m, sizeof(mb) - m, "JR %x %x %d %x%s\n", (unsigned)jr_a[h], (unsigned)jr_v[h], (int)jr_c[h], (unsigned)ot_base[i], jr_v[h] != ot_base[i] ? " !=" : "");
            else m += snprintf(mb + m, sizeof(mb) - m, "JR %x %x %d -\n", (unsigned)jr_a[h], (unsigned)jr_v[h], (int)jr_c[h]);
        }
        char fn[32]; snprintf(fn, sizeof(fn), "ML/LOGS/S%02dV%XM.TXT", ser_idx, (unsigned)ser_vi);
        FILE *f = FIO_CreateFileOrAppend(fn); if (f) { FIO_WriteFile(f, mb, m); FIO_CloseFile(f); }
    }
    SP("V%X %s: %s | sn %d/%d za %d ms (fps10 dev %d, STOPu %d) | flagy lo1 %d hi1 %d /%d | RD dojel %d (%d..%d us) | sada %d | dev subst %d | T4 subst %d | e12 subst %d\n",
       (unsigned)ser_vi, v->name, ok ? "DOBEHL" : "NOUZOVY UKLID (timeout)", (int)e3_done, (int)v->frames, (int)dt, (int)((ser_cf - cf0) * 10000u / dt), (int)(ser_cs - cs0),
       (int)fl_lo1, (int)fl_hi1, (int)n, (int)rd_ok, (int)e3_rdmin, (int)e3_rdmax, (int)set, (int)sub42, (int)alt, (int)sub12);
    SP("   zdroj %s crc %x→%x %s | abort ch4 %d (bezel bez abortu %d) | start po ch13 ok %d to %d | hd_max %d us | conn1 po %x | p1/p2 po finish %s | cap %d\n",
       have_src ? "OK" : "0!", (unsigned)crc0, (unsigned)crc1, crc0 == crc1 ? "beze zmeny" : "ZMENEN", (int)ab, (int)c4, (int)ok11, (int)to11, (int)hdm, (unsigned)c1, p_ok ? "OK" : "JINE", (int)cap_have);
    if (v->fl & (SV_DEC3 | SV_DEC2 | SV_DEC3S | SV_LIVE))   /* DC1: skutecne pouzity deskriptor */
        SP("   DC src %x span %d B | off1b %d ya %d yn %d yb %d off3 %d | preskoceno (mimo RAM) %d | rd_us %d..%d | RB 0C %x 14 %x 28 %x\n", (unsigned)dc_src, (int)dc_span,
           (int)dc_off1b, (int)dc_ya, (int)dc_yn, (int)dc_yb, (int)dc_off3, (int)dc_skip, (int)e3_rdmin, (int)e3_rdmax, (unsigned)dc_rb[0], (unsigned)dc_rb[1], (unsigned)dc_rb[2]);
    ser_flush();
    /* uklid LV: reinit + kontrola, pri zamoreni 2. pokus, pak ABORT */
    ser_fl = 0; ser_xreg = 0; ser_xl = 0;
    if (ps.on && ps.shut) { ser_fl = 0; ser_xreg = 0; ser_xl = 0; return; }   /* PL24: pri vypinani zadny reinit LV */
    if (ps.on && cl && cl->release) cl->release();
    SER_PH("reinit LV + kontrola");
    int b1 = ser_bounce(), h = ps.on ? (ck_fps10 = 0, ck_frozen = 0, ck_rows = 0, ck_p = 1, ck_ot = 0, 1) : ser_check();   /* PL7: prehravac bez 3,5 s kontroly (7/7 behu LV CISTE na 1. pokus) */
    SP("   po reinitu (%s): fps10 %d %s rows %d | p1/p2 %s | otisk rozdilu %d | conn1 mimo test 0E %d", b1 ? "ok" : "SELHAL", (int)ck_fps10, ck_frozen ? "STOJI" : "zive",
       (int)ck_rows, ck_p ? "OK" : "JINE", (int)ck_ot, (int)ser_conn1_bad);
    if (!h) {
        int b2 = ser_bounce(); h = ser_check();
        SP(" | 2. reinit (%s): fps10 %d %s p %s otisk %d", b2 ? "ok" : "SELHAL", (int)ck_fps10, ck_frozen ? "STOJI" : "zive", ck_p ? "OK" : "JINE", (int)ck_ot);
        if (!h) { ser_abort = 1; SP(" ⇒ ZAMORENO, SERIE PRERUSENA"); }
    }
    SP(" ⇒ %s\n", h ? "LV CISTE" : "LV ZAMORENE");
    if (ck_ot) {   /* otisk: co se lisi od T0 (mimo tekave) */
        int c = 0; SP("   otisk:");
        for (int i = 0; i < ot_n && c < 24; i++) if (!ot_vol[i] && ot_cur[i] != ot_base[i]) { SP(" %x:%x>%x", (unsigned)(ot_r[i] & 0xFFFFFu), (unsigned)ot_base[i], (unsigned)ot_cur[i]); c++; }
        SP("\n");
    }
    ser_conn1_bad = 0;
    ser_flush();
}
/* ═══ X5A (FX152, 14.10.2026) — SERIE a1 „IDENTITA 2048“: HW cesta prehravace se zdrojem = RAW v RAM v x5, 1 promenna na krok ═══
 * memory research_2026_10_14_3k3_nahled/SYNTEZA.md (R9 → R14), R10_A1_PRIPRAVA.md, FX151_VYSLEDEK.md, feedback_nahled_decimace_z_ram.
 * Z1 nativ (+ctx 1 s) · Z2 2048 zive slw_x5 1 (brana: geometrie + citac udalosti) · Z3 a1 (RAM, krok 1, dy) · Z4 = Z2 · Z5 = Z3 · Z6 a1 DC2 krok 3 · Z7 nativ.
 * Po kazdem kroku a1 Pause/Resume. Pasivni sber BEZ ISR haku: 10×/s ctx+0x3C, priznaky SSLT, beh ch13/14/ch4, integrita RAW (OB 4 r.), duty kanalu ch0A/ch13/RD2A/ch4
 * (10 ms × ~200 vzorku) ⇒ cas jobu; DEV 2048×768 (A 0x0EE00000 / B 0x14000000, rozteč 4096 [M FX149 X5DEV2048]) + LCD: statistika, vypis, zivost (otisk 1 s). */
#define X5A_FR 400u          /* FX164: 400 (+ radky 1 s + jas A/B 1,2 s pred fazi mavani); FX161: 336 */
#define X5A_FR_OLD 312u          /* FX154: 312 (+1 s faze W); FX153 288: snimku na krok a1 (~12 s pri 24 sn/s): 1 s rozjezd + 3 s sber (osa) + okna RO/ISR/DL 3 s + vypisy + zivost + rezerva */
#define X5A_DA 0x0EE00000u
#define X5A_DB 0x14000000u
#define X5A_DP 4096u
#define X5A_DH 768u
static uint32_t x5a1_wp(void) { const x5w_t *e = x5w_find(x5a1_wt); return e ? e->wp : x5a1_wt; }                       /* FX161: roztec vystupu (1634/1635 = 1632) */
static uint32_t x5a1_dh(void) { const x5w_t *e = x5w_find(x5a1_wt); return (e && e->h) ? e->h - 16u : X5A_DH; }          /* FX161: radku DEV (sada vysky h − 16) */
static volatile uint32_t x5a1_stopf = 0, x5a1_okg = 0, x5a1_nok = 0;
/* FX155: x5a1_y1/y2/rawb/c4full deklarovany u promennych A0 (FX220: B6 je cte v e2_hook_in) */
static uint32_t x5a1_pre[10];   /* stiny pred krokem a1 (navratova kontrola po Pause/Resume) */
static const uint32_t x5a1_prr[10] = { 0xC0F3801Cu, 0xC0F38080u, 0xC0F38088u, 0xC0F38090u, 0xC0F38094u, 0xC0F38024u, 0xC0F383D4u, 0xC0F383DCu, 0xC0F37010u, 0xC0F37074u };
typedef struct { uint32_t n, ms, al, jobs, c3c, f[4], run13, run14, run4, smp, alg, mis, unk, chg, d_n, d_0a, d_13, d_2a, d_4, sl_n, sl_b, sl_a, sl_t; } x5a_st;
static uint32_t x5a1_cs = 0;
static void x5a1_smp(x5a_st *q)   /* 1 vzorek (~10 ms busy v uloze testeru; Canon ulohy s vyssi prioritou ji predbehnou) */
{
    uint32_t cx = x5q_ctx, f = (MEM(0x2D328u) ? 1u : 0u) | (MEM(0x2D32Cu) ? 2u : 0u);
    q->f[f]++;
    if (cx && MEM(cx + 0x3Cu)) q->c3c++;
    if (MEM(0xC0F26300u) & 1u) q->run13++;
    if (MEM(0xC0F26400u) & 1u) q->run14++;
    if (MEM(0xC0F04400u) & 1u) q->run4++;
    uint32_t rb = (uint32_t)raw_info.buffer & 0x1FFFFFFFu, rp = (int)raw_info.pitch > 0 ? (uint32_t)raw_info.pitch : 0u;
    if (rb >= 0x00100000u && rp && rp <= 16384u && rb + 1800u * rp < 0x1F000000u) {   /* FX151: posun baleni OB okraje na 4 radcich + kontrolni soucet */
        for (int i = 0; i < X5W_NR; i++) { int s = x5w_shift(rb, rp, x5w_rows[i]); q->smp++; if (s == 0) q->alg++; else if (s > 0) q->mis++; else q->unk++; }
        uint32_t cs = 0; const volatile uint8_t *c = (const volatile uint8_t *)((rb + 600u * rp + 1750u) | 0x40000000u);
        for (int i = 0; i < 64; i++) cs = cs * 31u + c[i];
        if (q->n && cs != x5a1_cs) q->chg++;
        x5a1_cs = cs;
    }
    uint32_t t0 = (uint32_t)get_us_clock();
    while ((uint32_t)get_us_clock() - t0 < 10000u) {
        q->d_n++;
        if (MEM(0xC0F04A00u) & 1u) q->d_0a++;
        if (MEM(0xC0F26300u) & 1u) q->d_13++;
        if (MEM(E18_BASE) & 1u) q->d_2a++;
        if (MEM(0xC0F04400u) & 1u) q->d_4++;
        uint32_t tw = (uint32_t)get_us_clock(); while ((uint32_t)get_us_clock() - tw < 50u) { }
    }
    q->n++;
}
static uint32_t x5a1_al(void) { uint32_t sm = MEM(0x25E50u); return (sm >= 0x1000u && sm < 0x20000000u && !(sm & 3u)) ? MEM(sm + 0xCCu) : 0u; }
static void x5a1_qbeg(x5a_st *q, uint32_t *t0)
{
    memset(q, 0, sizeof(*q)); *t0 = (uint32_t)get_ms_clock();
    q->al = x5a1_al(); q->jobs = x5j_all; q->sl_n = slr_n; q->sl_b = slw_busy; q->sl_a = slw_ab; q->sl_t = slw_to;
    x5s_n[0] = x5s_n[1] = x5s_n[2] = x5s_n[3] = 0; x5s_rn = 0; x5a1_cnt = 1;
}
static void x5a1_qend(x5a_st *q, uint32_t t0)
{
    x5a1_cnt = 0;
    q->ms = (uint32_t)get_ms_clock() - t0; q->al = x5a1_al() - q->al; q->jobs = x5j_all - q->jobs;
    q->sl_n = slr_n - q->sl_n; q->sl_b = slw_busy - q->sl_b; q->sl_a = slw_ab - q->sl_a; q->sl_t = slw_to - q->sl_t;
}
static void x5a1_qlog(const char *tag, const x5a_st *q)
{
    static char t[460]; uint32_t ms = q->ms ? q->ms : 1u, dn = q->d_n ? q->d_n : 1u, jps = q->jobs * 1000u / ms, d0a = q->d_0a * 1000u / dn;
    snprintf(t, sizeof(t), "  %s A poll %d vz / %d ms: alloc +%d (%d/s) | joby +%d (%d/s) | ctx+3C!=0 %d (ctx %x) | SHREK 2D328/32C 00 %d 10 %d 01 %d 11 %d | bezi ch13 %d ch14 %d ch4 %d\n",
             tag, (int)q->n, (int)q->ms, (int)q->al, (int)(q->al * 1000u / ms), (int)q->jobs, (int)jps, (int)q->c3c, (unsigned)x5q_ctx,
             (int)q->f[0], (int)q->f[1], (int)q->f[2], (int)q->f[3], (int)q->run13, (int)q->run14, (int)q->run4); x5at_put(t);
    snprintf(t, sizeof(t), "  %s A duty (vz %d, promile): ch0A %d ch13 %d RD2A %d ch4 %d | cas jobu ~%d us | udalosti za okno: latch0 %d start %d stop %d STOPx5 %d | RAW integrita %d: zarovnano %d POSUNUTO %d nezname %d | zivost RAW %d/%d | FX59 slurpu %d ch4 bezel %d abort %d timeout %d max %d us\n",
             tag, (int)q->d_n, (int)d0a, (int)(q->d_13 * 1000u / dn), (int)(q->d_2a * 1000u / dn), (int)(q->d_4 * 1000u / dn), jps ? (int)(d0a * 1000u / jps) : -1,
             (int)x5s_n[0], (int)x5s_n[1], (int)x5s_n[2], (int)x5s_n[3], (int)q->smp, (int)q->alg, (int)q->mis, (int)q->unk, (int)q->chg, (int)(q->n ? q->n - 1u : 0u),
             (int)q->sl_n, (int)q->sl_b, (int)q->sl_a, (int)q->sl_t, (int)slw_max); x5at_put(t);
}
static uint32_t x5a1_devbuf(void)   /* DEV 2048: buffer, do ktereho se PRAVE NEPISE (logika M0) */
{
    uint32_t a08 = MEM(0xC0F04A08u) & 0x0FFFFFFFu;
    return ((a08 >= X5A_DA && a08 < X5A_DA + X5A_DP * X5A_DH + 0x10000u) ? X5A_DB : X5A_DA) | 0x40000000u;
}
static uint32_t x5a1_lcd(uint32_t *w, uint32_t *pi, uint32_t *h)   /* zobrazovany LCD buffer (B1306: *(*(0x24758)+4)), necache */
{
    struct vram_info *v = get_yuv422_vram(); *w = v ? (uint32_t)v->width : 0u; *pi = v ? (uint32_t)v->pitch : 0u; *h = v ? (uint32_t)v->height : 0u;
    uint32_t p = MEM(0x24758u); if (p < 0x1000u || p >= 0x20000000u || (p & 3u)) return 0;
    uint32_t a = MEM(p + 4u) & 0x1FFFFFFFu; if (a < 0x00100000u || !*w || *pi < 2u * *w || !*h || *h > 1200u) return 0;
    return a | 0x40000000u;
}
static void x5a1_stat(const char *tag, const char *co, uint32_t b, uint32_t pi, uint32_t wb, uint32_t y0, uint32_t y1)   /* UYVY: Y p1/p50/p99, U/V prumer + prum. odchylka ×10 */
{
    static uint32_t hs[256]; static char t[220];
    if (!b) { snprintf(t, sizeof(t), "  %s %s: buffer neznamy\n", tag, co); x5at_put(t); return; }
    memset(hs, 0, sizeof(hs)); int su = 0, sv = 0; uint32_t n = 0, du = 0, dv = 0;
    for (uint32_t y = y0; y < y1; y += 4u) { const volatile uint8_t *q = (const volatile uint8_t *)(b + y * pi);
        for (uint32_t x = 0; x + 4u <= wb; x += 16u) { hs[q[x + 1u]]++; su += (int8_t)q[x]; sv += (int8_t)q[x + 2u]; n++; } }
    int um = n ? su / (int)n : 0, vm = n ? sv / (int)n : 0;
    for (uint32_t y = y0; y < y1; y += 4u) { const volatile uint8_t *q = (const volatile uint8_t *)(b + y * pi);
        for (uint32_t x = 0; x + 4u <= wb; x += 16u) { int u = (int8_t)q[x] - um, v = (int8_t)q[x + 2u] - vm; du += (uint32_t)(u < 0 ? -u : u); dv += (uint32_t)(v < 0 ? -v : v); } }
    uint32_t c = 0, p1 = 0, p50 = 0, p99 = 0, k1 = n / 100u, k50 = n / 2u, k99 = n - n / 100u; int g1 = 0, g50 = 0, g99 = 0;
    for (uint32_t i = 0; i < 256u; i++) { c += hs[i]; if (!g1 && c > k1) { p1 = i; g1 = 1; } if (!g50 && c > k50) { p50 = i; g50 = 1; } if (!g99 && c >= k99) { p99 = i; g99 = 1; } }
    snprintf(t, sizeof(t), "  %s %s %x: Y p1 %d p50 %d p99 %d | U prumer %d odch %d | V prumer %d odch %d (x10) | n %d\n", tag, co, (unsigned)b, (int)p1, (int)p50, (int)p99,
             um, (int)(n ? du * 10u / n : 0u), vm, (int)(n ? dv * 10u / n : 0u), (int)n); x5at_put(t);
}
static void x5a1_out(const char *tag, int dev)   /* statistika + vypis DEV (2048) a LCD; jen pres fio_ok cestu lvfix */
{
    char fn[48]; static char t[200];
    uint32_t w, pi, h, lb = x5a1_lcd(&w, &pi, &h), db = dev ? x5a1_devbuf() : 0u, a08 = MEM(0xC0F04A08u);
    if (dev) x5a1_stat(tag, "DEV", db, x5a1_wp() * 2u, x5a1_wp() * 2u, 8u, x5a1_dh() - 8u);   /* FX160: roztec = 2 × sirka; FX161: z tabulky (sada vysky h − 16 r.) */
    x5a1_stat(tag, "LCD", lb, pi, 2u * w, 4u, h > 4u ? h - 4u : 0u);
    if (!fio_ok() || RECORDING || fx_pwr_ev) return;
    if (dev) { snprintf(fn, sizeof(fn), "ML/LOGS/X5A_%s_DEV.YUV", tag); FILE *g = fio_create(fn); if (g) { FIO_WriteFile(g, (void *)db, X5A_DP * X5A_DH); FIO_CloseFile(g); } }
    if (lb) { snprintf(fn, sizeof(fn), "ML/LOGS/X5A_%s_LCD.422", tag); FILE *g = fio_create(fn); if (g) { FIO_WriteFile(g, (void *)lb, pi * h); FIO_CloseFile(g); } }
    snprintf(t, sizeof(t), "  dump %s: DEV %x (04A08 pred %x) %dx%d roztec %d | LCD %x %dx%d roztec %d\n", tag, (unsigned)db, (unsigned)a08, dev ? (int)x5a1_wp() : 0, dev ? (int)x5a1_dh() : 0, (int)(x5a1_wp() * 2u),
             (unsigned)lb, (int)w, (int)h, (int)pi); x5at_put(t);
}
static void x5a1_alive(const char *tag, int dev)   /* zivost = otisk TYCHZ adres v case (1 s) — DEV A/B a zobrazovany LCD */
{
    static char u[220];
    if (dev) x5at_live(u, sizeof(u), tag, X5A_DA | 0x40000000u, X5A_DB | 0x40000000u, X5A_DP, 2048u);
    else x5at_live(u, sizeof(u), tag, 0x4EE00000u, 0x54000000u, 2304u, 1152u);   /* nativ x5 (x5at_meas) */
    x5at_put(u);
    struct vram_info *v = get_yuv422_vram(); uint32_t lcd = v ? (uint32_t)v->vram : 0u;
    if (lcd >= 0x40000000u && lcd < 0x60000000u) { char tg[24]; snprintf(tg, sizeof(tg), "%s LCD", tag); x5at_live(u, sizeof(u), tg, lcd, 0u, 1440u, 720u); x5at_put(u); }
}
/* FX161 (vyska_a1 §5): ZIVOST DEV PO PASECH 64 r. (otisk tychz adres A i B, 1 s; rozteč a vyska z tabulky) — hranice zamrznuti (G1: RAW r. ≥ ~1509 stoji) / nedojety RD.
 * Jen sirka 1632 (1632/1634/1635). Znak pasu: Z = zive (A nebo B se zmenil), - = zamrzle. Jen cteni. */
static void x5a1_rowchg(const char *tag, uint32_t r0, uint32_t r1)   /* FX164: hranice zamrznuti po RADCICH (otisk A|B, 1 s), r1 − r0 ≤ 96 */
{
    static uint32_t h0[2][96]; static char u[200];
    uint32_t pi = x5a1_wp() * 2u, dh = x5a1_dh(), ad[2] = { X5A_DA | 0x40000000u, X5A_DB | 0x40000000u }, fz = 0xFFFFu, lz = 0xFFFFu, nz = 0;
    if (r1 > dh) r1 = dh;
    if (r1 <= r0 || r1 - r0 > 96u || fx_pwr_ev || !x5at_alive()) return;
    for (int r = 0; r < 2; r++) {
        if (r) { msleep(1000); if (fx_pwr_ev || !x5at_alive()) return; }
        for (uint32_t y = r0; y < r1; y++) for (int b = 0; b < 2; b++) {
            uint32_t h = 2166136261u; const volatile uint32_t *q = (const volatile uint32_t *)(ad[b] + y * pi);
            for (uint32_t x = 0; x < pi / 4u; x += 16u) h = (h ^ q[x]) * 16777619u;
            if (!r) h0[b][y - r0] = h; else h0[b][y - r0] = (h0[b][y - r0] != h) ? 1u : 0u;
        }
    }
    for (uint32_t y = r0; y < r1; y++) { if (h0[0][y - r0] || h0[1][y - r0]) lz = y; else { nz++; if (fz == 0xFFFFu) fz = y; } }
    snprintf(u, sizeof(u), "  %s RADKY DEV %d..%d (1 s, A|B): prvni zamrzly %d, zamrzlych %d, posledni zivy %d\n", tag, (int)r0, (int)r1 - 1,
             fz == 0xFFFFu ? -1 : (int)fz, (int)nz, lz == 0xFFFFu ? -1 : (int)lz); x5at_put(u);
}
static uint32_t a1_ymean(uint32_t b, uint32_t pi, uint32_t y0, uint32_t y1)   /* FX164: prumer Y × 100 (kazdy 4. radek, kazdy 8. px) */
{
    uint32_t sm = 0, n = 0;
    for (uint32_t y = y0; y < y1; y += 4u) { const volatile uint8_t *q = (const volatile uint8_t *)(b + y * pi); for (uint32_t x = 1u; x < pi; x += 16u) { sm += q[x]; n++; } }
    return n ? sm * 100u / n : 0u;
}
static void a1_jas(const char *tag)   /* FX164: jas UVNITR kroku A/B (0,6 s odbocka 0x10 / 0,6 s testovana) — pohyb foťáku mezi kroky se vyrusi; V624 DEV j 163..427 / 490..600 */
{
    static char u[260];
    uint32_t tx = a1_tap, pi = x5a1_wp() * 2u, dh = x5a1_dh();
    if (!tx || fx_pwr_ev || !x5at_alive() || !x5a1_on || dh < 608u) return;
    a1_tap = 0x10u; msleep(600);
    uint32_t b = x5a1_devbuf(), at = a1_ymean(b, pi, 163u, 427u), ab = a1_ymean(b, pi, 490u, 600u);
    a1_tap = tx; msleep(600);
    b = x5a1_devbuf(); uint32_t xt = a1_ymean(b, pi, 163u, 427u), xb = a1_ymean(b, pi, 490u, 600u);
    uint32_t gt = at ? xt * 1000u / at : 0u, gb = ab ? xb * 1000u / ab : 0u;
    snprintf(u, sizeof(u), "  %s JAS AB 0x10 -> tap %x: horni Yx100 %d -> %d g %d | dolni %d -> %d g %d (x1000) | dolni/horni %d | 08030 %x 37AE4 %x\n", tag, (unsigned)tx,
             (int)at, (int)xt, (int)gt, (int)ab, (int)xb, (int)gb, gt ? (int)(gb * 1000u / gt) : -1, (unsigned)shamem_read(0xC0F08030u), (unsigned)shamem_read(0xC0F37AE4u)); x5at_put(u);
}
static void a1p_log(const char *tag)   /* FX164: stav paky P + stiny plochy; FX165: readback pri 1. zapisu (pon) a navratu (prst) zvlast */
{
    static char u[360];
    snprintf(u, sizeof(u), "  %s P plocha a1_p %x: seen %d sub %d rst %d bad %d on %d | pre %x %x %x pon %x %x %x prst %x %x %x | stin 37A70 %x 37B8C %x 37AD0 %x 08184 %x | tap %x zapisu %d\n", tag,
             (unsigned)a1_p, (int)a1p_seen, (int)a1p_sub, (int)a1p_rst, (int)a1p_bad, (int)a1p_on, (unsigned)a1p_pre[0], (unsigned)a1p_pre[1], (unsigned)a1p_pre[2],
             (unsigned)a1p_pon[0], (unsigned)a1p_pon[1], (unsigned)a1p_pon[2], (unsigned)a1p_prst[0], (unsigned)a1p_prst[1], (unsigned)a1p_prst[2],
             (unsigned)shamem_read(0xC0F37A70u), (unsigned)shamem_read(0xC0F37B8Cu), (unsigned)shamem_read(0xC0F37AD0u), (unsigned)shamem_read(0xC0F08184u), (unsigned)a1_tap, (int)a1tap_n); x5at_put(u);
}
/* ═══ FX165 — funkce testeru (jen z ulohy testeru, nikdy z haku): H (HIV 1733 r.), L2K (zisk IN-A), L1C (grab L0/L1) ═══ */
static void a1h_reset(void)   /* citace H / L2 / readback P za krok */
{
    a1h_seen = 0; a1h_sub = 0; a1h_rst = 0; a1h_bad = 0; a1h_notab = 0; a1h_vseen = 0; a1h_vsub = 0; a1h_vbad = 0; a1h_amis = 0;
    a1h_e1733 = 0; a1h_e1380 = 0; a1h_eoth = 0; a1h_eothv = 0; a1h_end = 0; a1h_pre84 = 0; a1h_post84 = 0; a1h_rst84 = 0;
    a1l2_seen = 0; a1l2_sub = 0; a1l2_rst = 0;
    for (int k = 0; k < 3; k++) { a1p_pon[k] = 0; a1p_prst[k] = 0; }
}
static inline uint32_t a1h_srow(uint32_t r, uint32_t mode)   /* zdrojovy radek tabulky: r < 1380 kopie; I+R 1378/1379 dle parity; I+M zrcadlo 2·1379 − r (parita zachovana) */
{
    return r < A1H_N0 ? r : (mode == 2u ? (A1H_N0 - 2u) + (r & 1u) : 2u * (A1H_N0 - 1u) - r);
}
static int a1h_prep(uint32_t mode, uint32_t n)   /* vlastni V-tabulka n × 8 B (1733 3.3K / 1700 3.5K); 0 OK, −1 tabulka Canonu nevidena, −2 deskriptor neni nativ, −3 pamet, −4 kontrola kopie, −5 n */
{
    a1h_tab = 0; a1h_mode = 0; a1h_chk = 0; a1h_crc = 0;
    if (n < A1H_N0 || n > A1H_NMAX) return -5;
    a1h_n = n;   /* volajici: jen kdyz a1h_on 0 (sed hak tabulku prave nepouziva) */
    uint32_t sa = a1h_src & 0x1FFFFFFFu;
    if (!sa || (sa & 7u) || sa < 0x00100000u || sa + A1H_N0 * 8u + 8u > 0x1F000000u) return -1;
    for (uint32_t k = 0; k < 11u; k++) a1h_desc[k] = MEM(A1H_DESC + 4u * k);
    if (a1h_desc[6] != 8u || a1h_desc[8] != A1H_N0 - 1u) return -2;   /* nativ xb 8 / yb 0x563 [M M0 FX164B „p 329d8: 0 0 0 0 0 0 8 0 563 0 0“] */
    a1h_desc[8] = n - 1u;
    if (!a1h_mem) a1h_mem = fio_malloc(A1H_NMAX * 8u + 64u);   /* CZ1: max (3.5K) — alokace 1× za nacteni modulu */   /* → AllocateMemory (_alloc_dma_memory), ne shoot_malloc [K src/mem.c; R1 §5; precedens FIRE B1453] */
    if (!a1h_mem) return -3;
    uint32_t a = (((uint32_t)a1h_mem & 0x1FFFFFFFu) + 31u) & ~31u, bad = 0, crc = 0;
    const volatile uint32_t *q = (const volatile uint32_t *)(sa | 0x40000000u);
    volatile uint32_t *d = (volatile uint32_t *)(a | 0x40000000u);
    a1h_hdr = q[A1H_N0 * 2u + 1u];   /* ocekavano 0x2B28 [O z x1 0x5268] — jen log */
    { uint32_t nz = 0, cc = 0; for (uint32_t k = 0; k < 2u * A1H_N0; k++) { uint32_t v = q[k]; if (v) nz++; cc = cc * 31u + v; } a1h_cnz = nz; a1h_ccrc = cc; }   /* CZ4 */
    if (mode == 3u) {   /* CZ4 test „Zero“: vlastni tabulka n × 8 B NUL (3.3K: tabulka Canonu = nuly [M] ⇒ tataz vstupni hodnota) */
        for (uint32_t r = 0; r < 2u * n; r++) d[r] = 0u;
    } else
    for (uint32_t r = 0; r < n; r++) { uint32_t sr = a1h_srow(r, mode); d[2u * r] = q[2u * sr]; d[2u * r + 1u] = q[2u * sr + 1u]; }
    d[2u * n] = 0xA1A1CAFEu; d[2u * n + 1u] = 0xA1A1CAFEu;   /* kanarek */
    for (uint32_t r = 0; r < n; r++) { uint32_t sr = a1h_srow(r, mode); if (mode != 3u && (d[2u * r] != q[2u * sr] || d[2u * r + 1u] != q[2u * sr + 1u])) bad++; crc = crc * 31u + d[2u * r] + d[2u * r + 1u]; }
    a1h_chk = bad; a1h_crc = crc;
    if (bad) return -4;
    a1h_csrc = sa; a1h_tab = a; a1h_mode = mode; return 0;
}
static void a1h_dump(const char *tag)   /* nativni V-tabulka HIV x5 (1380 × 8 B + 8 B za ni) ⇒ ML/LOGS/X5HIV.BIN, 2 kusy ≤ 8 kB */
{
    static char u[200];
    uint32_t sa = a1h_src & 0x1FFFFFFFu;
    if (!fio_ok() || RECORDING || fx_pwr_ev || !sa || (sa & 7u) || sa < 0x00100000u || sa + A1H_N0 * 8u + 8u > 0x1F000000u) {
        snprintf(u, sizeof(u), "  %s H dump X5HIV.BIN VYNECHAN: src %x fio %d\n", tag, (unsigned)sa, fio_ok() ? 1 : 0); x5at_put(u); return; }
    const volatile uint32_t *q = (const volatile uint32_t *)(sa | 0x40000000u);
    FILE *g = fio_create("ML/LOGS/X5HIV.BIN"); int okf = g ? 1 : 0;
    if (g) { FIO_WriteFile(g, (void *)(sa | 0x40000000u), 5520u); FIO_WriteFile(g, (void *)((sa + 5520u) | 0x40000000u), A1H_N0 * 8u + 8u - 5520u); FIO_CloseFile(g); }
    snprintf(u, sizeof(u), "  %s H dump X5HIV.BIN %d: src %x 1380 x 8 B + 8 | r0 %x %x r1 %x %x r1379 %x %x | za %x %x\n", tag, okf, (unsigned)sa, (unsigned)q[0], (unsigned)q[1], (unsigned)q[2], (unsigned)q[3],
             (unsigned)q[2u * (A1H_N0 - 1u)], (unsigned)q[2u * (A1H_N0 - 1u) + 1u], (unsigned)q[2u * A1H_N0], (unsigned)q[2u * A1H_N0 + 1u]); x5at_put(u);
}
static void a1h_log(const char *tag)
{
    static char u[640];
    uint32_t k0 = 0, k1 = 0, cn = 0;
    if (a1h_tab) { const volatile uint32_t *d = (const volatile uint32_t *)(a1h_tab | 0x40000000u); k0 = d[2u * a1h_n]; k1 = d[2u * a1h_n + 1u]; for (uint32_t r = 0; r < a1h_n; r++) cn = cn * 31u + d[2u * r] + d[2u * r + 1u]; }
    snprintf(u, sizeof(u), "  %s H HIV a1_h %d on %d: seen %d sub %d rst %d bad %d notab %d | sed V seen %d sub %d vbad %d amis %d | src %x csrc %x tab %x mode %d hdr %x chk %d crc %x->%x kanarek %x %x | 08184 pre %x post %x rst %x stin %x | 26810 stin %x 26808 stin %x | konec V 1733 %d 1380 %d jine %d (posl. %x off %x)\n",
             tag, (int)a1_h, (int)a1h_on, (int)a1h_seen, (int)a1h_sub, (int)a1h_rst, (int)a1h_bad, (int)a1h_notab, (int)a1h_vseen, (int)a1h_vsub, (int)a1h_vbad, (int)a1h_amis,
             (unsigned)a1h_src, (unsigned)a1h_csrc, (unsigned)a1h_tab, (int)a1h_mode, (unsigned)a1h_hdr, (int)a1h_chk, (unsigned)a1h_crc, (unsigned)cn, (unsigned)k0, (unsigned)k1,
             (unsigned)a1h_pre84, (unsigned)a1h_post84, (unsigned)a1h_rst84, (unsigned)shamem_read(0xC0F08184u), (unsigned)shamem_read(0xC0F26810u), (unsigned)shamem_read(0xC0F26808u),
             (int)a1h_e1733, (int)a1h_e1380, (int)a1h_eoth, (unsigned)a1h_end, (unsigned)a1h_eothv);
    x5at_put(u);
}
static void a1l2_log(const char *tag)
{
    static char u[360];
    snprintf(u, sizeof(u), "  %s L2 a1_l2 %d on %d: seen %d sub %d rst %d | chteno G %x O %x | pre %x %x %x %x post %x %x %x %x | stin 3803C %x 38040 %x 38048 %x 3804C %x\n",
             tag, (int)a1_l2, (int)a1l2_on, (int)a1l2_seen, (int)a1l2_sub, (int)a1l2_rst, (unsigned)a1l2_g, (unsigned)a1l2_o,
             (unsigned)a1l2_pre[0], (unsigned)a1l2_pre[1], (unsigned)a1l2_pre[2], (unsigned)a1l2_pre[3], (unsigned)a1l2_post[0], (unsigned)a1l2_post[1], (unsigned)a1l2_post[2], (unsigned)a1l2_post[3],
             (unsigned)shamem_read(0xC0F3803Cu), (unsigned)shamem_read(0xC0F38040u), (unsigned)shamem_read(0xC0F38048u), (unsigned)shamem_read(0xC0F3804Cu));
    x5at_put(u);
}
/* L2K (R3 §3): g_m = Y 0x12 / Y 0x10 (0,6 s / 0,6 s, horni pas) ⇒ B: G = round(1024·g_m), O = round(2047·(1 − 1/g_m)); podstavy A (0x400, 0) / C+ (0x400, 128) /
 * C− (0x400, 0xFF80) / B ×2 po 0,6 s; v A reference Y_A (vzorek 1), pak histogram 16 binu Y_A → Σ Y_X, n (pas 163..427, kazdy 4. r., kazdy 8. px). Offline: slope, c ⇒ s, H_pre/H_post. */
#define L2K_Y0 163u
#define L2K_Y1 427u
static void a1_l2k_smp(uint32_t b, uint32_t pi, uint8_t *ya, int ref, uint32_t *hs, uint32_t *hn)
{
    uint32_t i = 0;
    for (uint32_t y = L2K_Y0; y < L2K_Y1; y += 4u) { const volatile uint8_t *q = (const volatile uint8_t *)(b + y * pi);
        for (uint32_t x = 1u; x < pi; x += 16u, i++) { uint32_t v = q[x]; if (ref) ya[i] = (uint8_t)v; else { uint32_t k = ya[i] >> 4; hs[k] += v; hn[k]++; } } }
}
static void a1_l2k(const char *tag)
{
    static char u[420]; static uint32_t hs[16], hn[16];
    static const char * const nm[4] = { "A", "C+", "C-", "B" };
    uint32_t pi = x5a1_wp() * 2u, dh = x5a1_dh();
    if (!a1_l2 || fx_pwr_ev || !x5at_alive() || !x5a1_on || dh < 608u) return;
    a1l2_g = 0x400u; a1l2_o = 0u;
    a1_tap = 0x12u; msleep(600);
    uint32_t b = x5a1_devbuf(), y12 = a1_ymean(b, pi, L2K_Y0, L2K_Y1);
    a1_tap = 0x10u; msleep(600);
    b = x5a1_devbuf(); uint32_t y10 = a1_ymean(b, pi, L2K_Y0, L2K_Y1);
    uint32_t gm = y10 ? y12 * 1000u / y10 : 0u, gb = (gm * 1024u + 500u) / 1000u;
    int32_t gi = (int32_t)gm, ob = gi ? (2047 * (gi - 1000) + (gi >= 1000 ? gi / 2 : -(gi / 2))) / gi : 0;
    int okb = (gm >= 500u && gm <= 3000u) ? 1 : 0;
    snprintf(u, sizeof(u), "  %s L2K g_m x1000 %d (Y x100 0x12 %d / 0x10 %d, pas %d..%d) | B: G %x O %d (%x) %s | 08030 %x 37AE4 %x\n", tag, (int)gm, (int)y12, (int)y10, (int)L2K_Y0, (int)L2K_Y1 - 1,
             (unsigned)(gb & 0xFFFFu), (int)ob, (unsigned)((uint32_t)ob & 0xFFFFu), okb ? "OK" : "MIMO 0,5..3 - B vynechan", (unsigned)shamem_read(0xC0F08030u), (unsigned)shamem_read(0xC0F37AE4u)); x5at_put(u);
    uint32_t nsm = ((L2K_Y1 - L2K_Y0 + 3u) / 4u) * ((pi + 14u) / 16u);
    uint8_t *ya = (uint8_t *)malloc(nsm + 16u);
    if (!ya) { x5at_put("  L2K: malloc NULL - vynechano\n"); return; }
    for (int c = 0; c < 2; c++) for (int st = 0; st < 4; st++) {
        if (fx_pwr_ev || !x5at_alive() || !x5a1_on) break;
        if (st == 3 && !okb) continue;
        a1l2_g = (st == 3) ? (gb & 0xFFFFu) : 0x400u; a1l2_o = (st == 1) ? 128u : (st == 2) ? 0xFF80u : (st == 3) ? ((uint32_t)ob & 0xFFFFu) : 0u;
        msleep(250);
        for (int k = 0; k < 16; k++) { hs[k] = 0; hn[k] = 0; }
        b = x5a1_devbuf(); a1_l2k_smp(b, pi, ya, st == 0, hs, hn);   /* A: vzorek 1 = reference Y_A */
        msleep(150);
        b = x5a1_devbuf(); a1_l2k_smp(b, pi, ya, 0, hs, hn);         /* A: vzorek 2 vs reference = kontrola (sum) */
        int m = snprintf(u, sizeof(u), "  %s L2K c%d %s G %x O %x stin 3803C %x 38048 %x (bin:n:Yx10):", tag, c + 1, nm[st], (unsigned)a1l2_g, (unsigned)a1l2_o, (unsigned)shamem_read(0xC0F3803Cu), (unsigned)shamem_read(0xC0F38048u));
        for (int k = 0; k < 16 && m < (int)sizeof(u) - 24; k++) if (hn[k]) m += snprintf(u + m, sizeof(u) - m, " %d:%d:%d", k, (int)hn[k], (int)(hs[k] * 10u / hn[k]));
        if (m < (int)sizeof(u) - 2) { u[m++] = '\n'; u[m] = 0; } x5at_put(u);
        msleep(200);
    }
    a1l2_g = 0x400u; a1l2_o = 0u; msleep(200);
    free(ya);
}
/* L1C (R5 §3): pas L0 (r. 400.., 48 r.) a L1 (r. 200.., 24 r.) CELE radky (oba proudy) ze STEJNEHO snimku (ply_hook = zprava developu snimku n, sada se prepise az za 2 snimky)
 * ⇒ ML/LOGS/X5L1C_<tag>_<i>.BIN = hlavicka 16 slov + L0 4 kusy × 12 r. + L1 2 kusy × 12 r. Roztec = radek na proud (stin 38464/38494) + skok zivy S +0xCC/+0xD0
 * [M FX150R: 2048 0x770 + 0xBA0 = 4880; 3288 0xB60 + 0xBA0 = 5888]. Otisky 2 grabu za 1 s ≠ ⇒ buffer zivy (sum senzoru), ne zamrzly (past FX137). */
#define L1C_R0 400u
#define L1C_N0 48u
#define L1C_R1 200u
#define L1C_N1 24u
#define L1C_KR 12u
static void l1c_log(const char *tag)
{
    static char u[320];
    snprintf(u, sizeof(u), "  %s L1C x5_l1c %d: subst %d (pre S+0x6C %d) | zivy S +0x68 %d +0x6C %d skok +0xCC %x +0xD0 %x | stin 38444 %x 38464 %x 38494 %x 3817C %x\n", tag, (int)x5_l1c, (int)x5_l1c_n, (int)x5_l1c_pre,
             (int)MEM(0x567C8u + 0x68u), (int)MEM(0x567C8u + 0x6Cu), (unsigned)MEM(0x567C8u + 0xCCu), (unsigned)MEM(0x567C8u + 0xD0u),
             (unsigned)shamem_read(0xC0F38444u), (unsigned)shamem_read(0xC0F38464u), (unsigned)shamem_read(0xC0F38494u), (unsigned)shamem_read(0xC0F3817Cu));
    x5at_put(u);
}
static void l1c_grab(const char *tag, int i)
{
    static char u[640]; char nm[40];
    if (!fio_ok() || RECORDING || fx_pwr_ev || !x5at_alive()) return;
    uint32_t r44 = (uint32_t)shamem_read(0xC0F38444u), r64 = (uint32_t)shamem_read(0xC0F38464u), r94 = (uint32_t)shamem_read(0xC0F38494u);
    uint32_t s68 = MEM(0x567C8u + 0x68u), s6c = MEM(0x567C8u + 0x6Cu), scc = MEM(0x567C8u + 0xCCu), sd0 = MEM(0x567C8u + 0xD0u);
    uint32_t lp0 = (r64 & 0xFFFFu) + scc, lp1 = (r94 & 0xFFFFu) + sd0, nh = 0;
    if (lp0 < 1024u || lp0 > 8192u || (lp0 & 7u)) { lp0 = 4544u; nh |= 1u; }
    if (lp1 < 1024u || lp1 > 8192u || (lp1 & 7u)) { lp1 = 4544u; nh |= 2u; }
    uint8_t *bk[6] = { 0 }; int okA = 1;
    for (int k = 0; k < 6; k++) { bk[k] = fio_malloc(L1C_KR * (k < 4 ? lp0 : lp1)); if (!bk[k]) okA = 0; }
    if (!x5g_sem) x5g_sem = create_named_semaphore("lvfix_x5q", 0);
    if (!okA || !x5g_sem) {
        snprintf(u, sizeof(u), "  %s L1C grab %d VYNECHAN: alokace %d sem %x roztec %d %d\n", tag, i, okA, (unsigned)(uint32_t)x5g_sem, (int)lp0, (int)lp1); x5at_put(u);
        for (int k = 0; k < 6; k++) if (bk[k]) fio_free(bk[k]);
        return;
    }
    while (take_semaphore(x5g_sem, 10) == 0) ;   /* vyprazdnit */
    uint32_t fc0 = x5g_fc, ta = (uint32_t)get_us_clock();
    x5g_arm = 2u;
    int ok = take_semaphore(x5g_sem, 1000) == 0;
    uint32_t t0 = (uint32_t)get_us_clock(), fcw = x5g_fc, tw = x5g_t;
    uint32_t a0 = x5g_mm[0] & 0x1FFFFFFFu, a0b = x5g_mm[1] & 0x1FFFFFFFu, a2 = x5g_mm[2] & 0x1FFFFFFFu, a2b = x5g_mm[3] & 0x1FFFFFFFu;
    int ok0 = ok && a0 >= 0x00100000u && a0 + (L1C_R0 + L1C_N0) * lp0 < 0x1F000000u;
    int ok1 = ok && a2 >= 0x00100000u && a2 + (L1C_R1 + L1C_N1) * lp1 < 0x1F000000u;
    if (ok1) for (uint32_t r = 0; r < L1C_N1; r++) memcpy(bk[4u + r / L1C_KR] + (r % L1C_KR) * lp1, (void *)((a2 + (L1C_R1 + r) * lp1) | 0x40000000u), lp1);   /* nejdriv L1 */
    uint32_t t1 = (uint32_t)get_us_clock(), fc1 = x5g_fc;
    if (ok0) for (uint32_t r = 0; r < L1C_N0; r++) memcpy(bk[r / L1C_KR] + (r % L1C_KR) * lp0, (void *)((a0 + (L1C_R0 + r) * lp0) | 0x40000000u), lp0);
    uint32_t t2 = (uint32_t)get_us_clock(), fc2 = x5g_fc;
    x5g_arm = 1u;
    uint32_t h0 = 2166136261u, h1 = 2166136261u;
    for (int k = 0; k < 4 && ok0; k++) { const uint32_t *w = (const uint32_t *)bk[k]; for (uint32_t j = 0; j < L1C_KR * lp0 / 4u; j += 7u) h0 = (h0 ^ w[j]) * 16777619u; }
    for (int k = 4; k < 6 && ok1; k++) { const uint32_t *w = (const uint32_t *)bk[k]; for (uint32_t j = 0; j < L1C_KR * lp1 / 4u; j += 7u) h1 = (h1 ^ w[j]) * 16777619u; }
    snprintf(u, sizeof(u), "  %s L1C grab %d: sem %d cekani %d us | zprava fc %d -> %d, od zpravy %d us | L0 A %x B-A %x roztec %d r. %d..%d: %d us otisk %x | L1 A %x B-A %x roztec %d r. %d..%d: %d us otisk %x | fc po L1 %d po L0 %d (%s) | nahradni roztec %d | 38444 %x 38464 %x 38494 %x S68 %d S6C %d\n",
             tag, i, ok, (int)(t0 - ta), (int)fc0, (int)fcw, (int)(t0 - tw), (unsigned)(ok0 ? a0 : 0u), (unsigned)(a0b - a0), (int)lp0, (int)L1C_R0, (int)(L1C_R0 + L1C_N0 - 1u), (int)(t2 - t1), (unsigned)h0,
             (unsigned)(ok1 ? a2 : 0u), (unsigned)(a2b - a2), (int)lp1, (int)L1C_R1, (int)(L1C_R1 + L1C_N1 - 1u), (int)(t1 - t0), (unsigned)h1, (int)fc1, (int)fc2,
             (fc2 == fcw) ? "BEZ DALSI ZPRAVY" : "BEHEM KOPIE DALSI ZPRAVA", (int)nh, (unsigned)r44, (unsigned)r64, (unsigned)r94, (int)s68, (int)s6c); x5at_put(u);
    if ((ok0 || ok1) && fio_ok() && !RECORDING && !fx_pwr_ev) {
        uint32_t hd[16] = { 0x3143314Cu, (uint32_t)i | ((uint32_t)ok0 << 8) | ((uint32_t)ok1 << 9) | (nh << 12), a0, a0b, a2, a2b, lp0, lp1, (L1C_R0 << 16) | L1C_N0, (L1C_R1 << 16) | L1C_N1,
                            r44, r64, r94, (s68 & 0xFFu) | ((s6c & 0xFFu) << 8), (scc << 16) | (sd0 & 0xFFFFu), ((fc2 - fcw) & 0xFFu) | (((t0 - tw) & 0xFFFFFFu) << 8) };
        snprintf(nm, sizeof(nm), "ML/LOGS/X5L1C_%s_%d.BIN", tag, i);
        FILE *g = fio_create(nm);
        if (g) { FIO_WriteFile(g, hd, sizeof(hd)); for (int k = 0; k < 6; k++) FIO_WriteFile(g, bk[k], L1C_KR * (k < 4 ? lp0 : lp1)); FIO_CloseFile(g); }
    }
    for (int k = 0; k < 6; k++) fio_free(bk[k]);
}
/* ═══ FX166 — start-sonda P1/P1S a sber po sekundach (jen uloha testeru) ═══ */
static void a1s_reset(void)
{
    a1s_req = 0; a1s_ok = 0; a1s_wmiss = 0; a1s_rb0 = 0; a1s_rb1 = 0; a1s_end = 0; a1s_tarm = 0; a1s_tl = 0; a1s_te = 0; a1s_dl = 0;
    e2_rdab = 0; a1_late = 0; a1_latemax = 0; v1_cnt[0] = 0; v1_cnt[1] = 0; v1_cnt[2] = 0;
}
static void a1s_log(const char *tag, int hk)   /* HEADERROR (ISR hak) vzhledem k 1. latchi a1 a ke konci (e2_finish); prvnich 32 udalosti */
{
    static char u[640]; uint32_t n = x5he_n < 32u ? x5he_n : 32u, nb = 0, nd = 0, na = 0;
    for (uint32_t i = 0; i < n; i++) { uint32_t t = x5he_rt[i]; if (!a1s_tl || (int32_t)(t - a1s_tl) < 0) nb++; else if (a1s_te && (int32_t)(t - a1s_te) > 0) na++; else nd++; }
    int m = snprintf(u, sizeof(u), "  %s START %s: arm->latch %d us | 1. latch: stin 383D4 %x wmiss %d | konec za %d ms, stin 383D4 v 1. STOP po a1 %x | HE hak %d: celkem %d SMOFIFO %d OR %x | z prvnich %d: pred 1. latchem %d, behem a1 %d, po konci %d | RD abort %d latch>3,5ms %d (max %d us) | V1 cely %d 6336 %d jiny %d | casy HE ms:",
                     tag, a1_p1s ? "P1S (hak STOP)" : "P1 tester 250 ms", (int)a1s_dl, (unsigned)a1s_rb0, (int)a1s_wmiss, (a1s_tl && a1s_te) ? (int)((a1s_te - a1s_tl) / 1000u) : -1, (unsigned)a1s_rb1,
                     hk, (int)x5he_n, (int)x5he_bits[4], (unsigned)x5he_or, (int)n, (int)nb, (int)nd, (int)na, (int)e2_rdab, (int)a1_late, (int)a1_latemax, (int)v1_cnt[0], (int)v1_cnt[1], (int)v1_cnt[2]);
    for (uint32_t i = 0; i < n && i < 16u && m < (int)sizeof(u) - 16; i++) m += snprintf(u + m, sizeof(u) - m, " %d", a1s_tl ? (int)((int32_t)(x5he_rt[i] - a1s_tl) / 1000) : -1);
    if (m < (int)sizeof(u) - 2) { u[m++] = '\n'; u[m] = 0; } x5at_put(u);
}
#define A1Q_N 72
static uint16_t a1q[A1Q_N][9];   /* po sekundach: 0 snimku, 1 RD abort, 2 rewind ch13/14, 3 alloc MEMNAVI, 4 V1 jiny, 5 latch > 3,5 ms, 6 SMOFIFO, 7 ML menu, 8 dt ms */
static uint32_t a1q_n = 0, a1q_t = 0, a1q_s[7];
static void a1q_snap(uint32_t *v)
{
    uint32_t S = MEM(0x25E50u);
    v[0] = e3_done; v[1] = e2_rdab; v[2] = e6_rw; v[3] = (S >= 0x1000u && S < 0x40000000u && !(S & 3u)) ? MEM(S + 0xCCu) : 0u; v[4] = v1_cnt[2]; v[5] = a1_late; v[6] = x5he_bits[4];
}
static void a1q_tick(uint32_t now)   /* ze smycky x5a1_run v rezimu a1_sec (uloha testeru) */
{
    uint32_t v[7];
    if (e3_done < 1u) return;
    if (!a1q_t) { a1q_snap(a1q_s); a1q_t = now; a1q_n = 0; return; }
    if (now - a1q_t < 1000u || a1q_n >= A1Q_N) return;
    a1q_snap(v);
    uint16_t *r = a1q[a1q_n];
    for (int k = 0; k < 7; k++) { uint32_t d = v[k] - a1q_s[k]; r[k] = (uint16_t)(d > 0xFFFFu ? 0xFFFFu : d); a1q_s[k] = v[k]; }
    r[7] = gui_menu_shown() ? 1u : 0u; r[8] = (uint16_t)((now - a1q_t) > 0xFFFFu ? 0xFFFFu : (now - a1q_t)); a1q_t = now; a1q_n++;
    if (a1_menu && !fx_pwr_ev) { if (a1q_n == 8u && !gui_menu_shown()) gui_open_menu(); else if (a1q_n == 16u && gui_menu_shown()) gui_stop_menu(); }   /* Z7: ML menu s 8..16 */
}
static void a1q_log(const char *tag)
{
    static char u[440]; uint32_t ok = 0, okm = 0, nm = 0;
    for (uint32_t i = 0; i < a1q_n; i++) { const uint16_t *r = a1q[i]; uint32_t dt = r[8] ? r[8] : 1u, fps = (uint32_t)r[0] * 10000u / dt, al = (uint32_t)r[3] * 1000u / dt;
        uint32_t good = (fps >= 235u && fps <= 245u && !r[1] && r[2] <= 1u && al >= 180u && r[4] <= 1u && !r[5] && !r[6] && dt < 1500u) ? 1u : 0u;
        ok += good; if (r[7]) { nm++; okm += good; } }
    snprintf(u, sizeof(u), "  %s SEK souhrn: %d s, zdravych %d (24 +- 0,5 sn/s, RD abort 0, rewind <= 1, alloc >= 180/s, V1 jiny <= 1, latch > 3,5 ms 0, SMOFIFO 0) | s ML menu %d s, z toho zdravych %d | latch max %d us | V1 cely %d 6336 %d jiny %d\n",
             tag, (int)a1q_n, (int)ok, (int)nm, (int)okm, (int)a1_latemax, (int)v1_cnt[0], (int)v1_cnt[1], (int)v1_cnt[2]); x5at_put(u);
    for (uint32_t i0 = 0; i0 < a1q_n; i0 += 10u) {
        int m = snprintf(u, sizeof(u), "  %s SEK %d-%d (fr/rdab/rew/al/v1j/late/smo menu dt):", tag, (int)i0 + 1, (int)(i0 + 10u < a1q_n ? i0 + 10u : a1q_n));
        for (uint32_t i = i0; i < a1q_n && i < i0 + 10u && m < (int)sizeof(u) - 40; i++) { const uint16_t *r = a1q[i];
            m += snprintf(u + m, sizeof(u) - m, " %d/%d/%d/%d/%d/%d/%d%s%d", (int)r[0], (int)r[1], (int)r[2], (int)r[3], (int)r[4], (int)r[5], (int)r[6], r[7] ? " M" : " ", (int)r[8]); }
        if (m < (int)sizeof(u) - 2) { u[m++] = '\n'; u[m] = 0; } x5at_put(u);
    }
}
static void x5a1_bands(const char *tag)
{
    static uint32_t h0[2][16]; static char u[200];
    uint32_t pi = x5a1_wp() * 2u, dh = x5a1_dh(), nb = (dh + 63u) / 64u, ad[2] = { X5A_DA | 0x40000000u, X5A_DB | 0x40000000u }, fz = 0xFFFFu, nz = 0;
    char z[17];
    if (x5a1_wp() != 1632u || fx_pwr_ev || !x5at_alive()) return;
    if (nb > 16u) nb = 16u;
    for (int r = 0; r < 2; r++) {
        if (r) { msleep(1000); if (fx_pwr_ev || !x5at_alive()) return; }
        for (uint32_t k = 0; k < nb; k++) for (int b = 0; b < 2; b++) {
            uint32_t h = 2166136261u, ye = (k + 1u) * 64u; if (ye > dh) ye = dh;
            for (uint32_t y = k * 64u + 2u; y < ye; y += 4u) for (uint32_t x = 0; x < pi; x += 64u) h = (h ^ *(const volatile uint32_t *)(ad[b] + y * pi + x)) * 16777619u;
            if (!r) h0[b][k] = h; else h0[b][k] = (h0[b][k] != h) ? 1u : 0u;
        }
    }
    for (uint32_t k = 0; k < nb; k++) { z[k] = (h0[0][k] || h0[1][k]) ? 'Z' : '-'; if (z[k] == '-') { nz++; if (fz == 0xFFFFu) fz = k; } }
    z[nb] = 0;
    snprintf(u, sizeof(u), "  %s PASY DEV %d r. po 64 (1 s, A|B): %s | zamrzlych %d, prvni zamrzly pas %d (r. %d)\n", tag, (int)dh, z, (int)nz, fz == 0xFFFFu ? -1 : (int)fz, fz == 0xFFFFu ? -1 : (int)(fz * 64u));
    x5at_put(u);
}
/* GEOMETRIE + STAV PRED krokem a1 (jen cteni): vstup IN-A 38024 = rozteč RAW, okno, pad, 3801C, SSLT p1/p2/vystup, STOP list x5 (adresa + obsah = x1), RAW buffer */
static int x5a1_prep(char *t, int sz, const char *tag)
{
    pn_80 = (uint32_t)shamem_read(0xC0F38080u); pn_88 = (uint32_t)shamem_read(0xC0F38088u); pn_90 = (uint32_t)shamem_read(0xC0F38090u); pn_94 = (uint32_t)shamem_read(0xC0F38094u);
    for (int i = 0; i < 10; i++) x5a1_pre[i] = (uint32_t)shamem_read(x5a1_prr[i]);
    uint32_t i24 = x5a1_pre[5], win = ((i24 & 0xFFFFu) + 1u) * 4u, hin = ((i24 >> 16) & 0x1FFFu) + 1u, xb = win * 14u / 8u;
    uint32_t d4 = x5a1_pre[6], dc = x5a1_pre[7], x1 = (d4 & 0x7FFFu) * 4u, y1 = (d4 >> 16) & 0x7FFFu, x2 = (dc & 0x7FFFu) * 4u, y2 = (dc >> 16) & 0x7FFFu;
    if (a1_p1s && x5_a1sw && y1 > 30u && y2 > y1) { y2 = 30u + (y2 - y1); y1 = 30u; }   /* FX166 P1S: okno a1 nastavi az hak STOP ⇒ radky RD z okna a1 (R1 §3) */
    uint32_t i70 = (uint32_t)shamem_read(0xC0F38070u), r1c = x5a1_pre[0];
    struct edmac_info i4 = edmac_get_info(4u);
    uint32_t rp = (int)raw_info.pitch > 0 ? (uint32_t)raw_info.pitch : 0u, rh = (int)raw_info.height > 0 ? (uint32_t)raw_info.height : 0u, rw = (int)raw_info.width > 0 ? (uint32_t)raw_info.width : 0u;
    uint32_t rb = MEM(0x25F1Cu + 0x34u), rbi = (uint32_t)raw_info.buffer;
    uint32_t q5 = x5r_ptr(0x32958u), same = 0;
    if (q5 >= 0xFF000000u && !(q5 & 3u)) { same = 1; for (uint32_t k = 0; k < 24u; k++) if (MEM(q5 + 4u * k) != MEM(0xFF95C360u + 4u * k)) { same = 0; break; } if (same && MEM(q5 + 96u) != 0xFFFFFFFFu) same = 0; }
    uint32_t o18 = MEM(0x0002D324u + 0x18u), p1 = MEM(0x0002D324u + 0x24u), p2 = MEM(0x0002D324u + 0x28u), rows = (x5a1_rdw && y2) ? y2 + 35u : hin + 32u;   /* FX161 rdw: konec okna + 3 + 32 */
    int g_raw = (win == rw && xb == rp && xb == (uint32_t)i4.xb && (uint32_t)i4.yb + 1u == rh && rb >= 0x40100000u && rb < 0x5F000000u && (rb & 0x1FFFFFFFu) == (rbi & 0x1FFFFFFFu)) ? 1 : 0;
    int g_win = (x2 > x1 && y2 > y1 && (i70 & 0xFFFFu) + 1u == (x2 - x1) / 4u && ((i70 >> 16) & 0x1FFFu) + 1u == y2 - y1 && PN_H() == y2 - y1 && y2 + 3u <= rows && x5a1_dy + rows <= rh) ? 1 : 0;
    int g_pad = ((pn_80 >> 16) + 3u == (pn_94 >> 16) && (pn_80 & 0xFFFFu) == 2u && pn_88 == 0x00020030u && pn_90 == 0u && (pn_94 & 0xFFFFu) == 0u && r1c == 0x21u) ? 1 : 0;
    int g_st = (o18 == 0u && p1 == 2u && p2 == 0x10011u && q5 == 0xFF95FD6Cu && same) ? 1 : 0;
    int ok = g_raw && g_win && g_pad && g_st && x5_act() == x5a1_wt;   /* FX160: cilova sirka */
    x5a1_c4full = g_raw ? (uint32_t)i4.xb * ((uint32_t)i4.yb + 1u) : 0u;   /* FX155 */
    x5a1_xb = xb; x5a1_rows = rows; x5a1_y1 = y1; x5a1_y2 = y2; x5a1_rawb = rb; x5a1_stop = (q5 == 0xFF95FD6Cu && same) ? q5 : 0u;
    snprintf(t, sz, "  %s a1 prep: 38024 %x (vstup %dx%d, radek %d B) | RAW %x %dx%d pitch %d ch4 xb %d yb %d | okno %d..%d x %d..%d 38070 %x | RD radku %d (rdw ? y2+35 : vstup+32) dy %d rtop %d | pad 80 %x 88 %x 90 %x 94 %x 801C %x | SSLT vystup %d p1 %x p2 %x | STOP x5 %x obsah=x1 %d | brana raw %d okno %d pad %d stav %d ⇒ %s\n",
             tag, (unsigned)i24, (int)win, (int)hin, (int)xb, (unsigned)rb, (int)rw, (int)rh, (int)rp, (int)i4.xb, (int)i4.yb, (int)x1, (int)x2, (int)y1, (int)y2, (unsigned)i70, (int)rows, (int)x5a1_dy, (int)x5a1_rtop,
             (unsigned)pn_80, (unsigned)pn_88, (unsigned)pn_90, (unsigned)pn_94, (unsigned)r1c, (int)o18, (unsigned)p1, (unsigned)p2, (unsigned)q5, (int)same, g_raw, g_win, g_pad, g_st, ok ? "OK" : "NELZE");
    return ok;
}
/* pasivni citac udalosti 2 s (bez zasahu): latch C0F380F0=0 / SSLT start / SSLT stop (engio FF290C80) / STOP list x5 — podminka choreografie HW cesty v x5 */
static int x5a1_seq(const char *tag)
{
    static char t[420];
    x5s_n[0] = x5s_n[1] = x5s_n[2] = x5s_n[3] = 0; x5s_rn = 0;
    x5a1_cnt = 1; msleep(2000); x5a1_cnt = 0;
    uint32_t mn = x5s_n[0], mx = x5s_n[0], pr = 0, rn = x5s_rn < 32u ? x5s_rn : 32u;
    for (int k = 1; k < 4; k++) { if (x5s_n[k] < mn) mn = x5s_n[k]; if (x5s_n[k] > mx) mx = x5s_n[k]; }
    for (uint32_t i = 0; i + 1u < rn; i++) if ((x5s_ring[i] >> 28) == 0u && (x5s_ring[i + 1u] >> 28) == 1u) pr++;
    int ok = (mn >= 40u && mx - mn <= 4u && pr >= 6u) ? 1 : 0;
    int m = snprintf(t, sizeof(t), "  %s a1 udalosti 2 s: latch0 %d start %d stop %d STOPx5 %d | par latch0→start %d / %d ud. | ⇒ %s | osa (typ:us od 1.):", tag,
                     (int)x5s_n[0], (int)x5s_n[1], (int)x5s_n[2], (int)x5s_n[3], (int)pr, (int)rn, ok ? "OK" : "NELZE");
    uint32_t t0 = rn ? (x5s_ring[0] & 0x0FFFFFFFu) : 0u;
    for (uint32_t i = 0; i < rn && i < 8u && m < (int)sizeof(t) - 16; i++) m += snprintf(t + m, sizeof(t) - m, " %d:%d", (int)(x5s_ring[i] >> 28), (int)(((x5s_ring[i] & 0x0FFFFFFFu) - t0) & 0x0FFFFFFFu));   /* FX154: 8 */
    if (m < (int)sizeof(t) - 2) { t[m++] = '\n'; t[m] = 0; } x5at_put(t);
    return ok;
}
static void x5a1_osd(int k, const char *nm) { static char t[96]; snprintf(t, sizeof(t), "X5 serie %d/11: %s", k, nm); x5at_osd(t, COLOR_YELLOW); }   /* FX169: 11 kroku */
/* ═══ X5T (FX153) — reference STOP list x5 i v nativu, vypis osy, okna haku 1 s (RO / HEADERROR ISR / DeadLine) — jeden volny slot postupne ═══ */
static void a1o_stopset(void)   /* jako x5a1_prep: STOP list x5 = 0xFF95FD6C s obsahem x1 0xFF95C360 (12 dvojic) [K FX152] — jinak bez reference */
{
    uint32_t q5 = x5r_ptr(0x32958u), same = 0;
    if (q5 == 0xFF95FD6Cu) { same = 1; for (uint32_t k = 0; k < 24u; k++) if (MEM(q5 + 4u * k) != MEM(0xFF95C360u + 4u * k)) { same = 0; break; } if (same && MEM(q5 + 96u) != 0xFFFFFFFFu) same = 0; }
    x5a1_stop = same ? q5 : 0u;
}
static const char *const a1o_nm[A1O_NK] = { "STOP", "SSTOP", "LATCH", "SSTART", "RD0", "RD1", "SLURP", "SLURP1", "ISR", "VD", "RO", "E2IN", "E2OUT" };
static void a1w_log(const char *tag)   /* FX154: OKNO STOP→START po pozicich — p:id:prum/max+engio (!n = id se lisil v n snimcich) */
{
    static char t[360];
    uint32_t np = 0; for (uint32_t p = 0; p < A1W_N; p++) if (a1w_n[p]) np = p + 1u;
    int m = snprintf(t, sizeof(t), "  %s OKNO snimku %d poz %d pretek %d (p:id:prum/max+engio):", tag, (int)a1w_fr, (int)np, (int)a1w_ov);
    for (uint32_t p = 0; p < np; p++) {
        uint32_t n = a1w_n[p];
        if (m > (int)sizeof(t) - 48) { t[m++] = '\n'; t[m] = 0; x5at_put(t); m = snprintf(t, sizeof(t), "  %s OKNO+", tag); }
        if (!n) { m += snprintf(t + m, sizeof(t) - m, " %d:-", (int)p); continue; }
        m += snprintf(t + m, sizeof(t) - m, " %d:%x:%d/%d+%d", (int)p, (unsigned)a1w_id[p], (int)(a1w_s[p] / n), (int)a1w_mx[p], (int)(a1w_ne[p] / n));
        if (a1w_mis[p]) m += snprintf(t + m, sizeof(t) - m, "!%d", (int)a1w_mis[p]);
    }
    if (m < (int)sizeof(t) - 2) { t[m++] = '\n'; t[m] = 0; } x5at_put(t);
}
static void a1o_log(const char *tag, const char *ph)   /* FX154 kompaktne: jen kategorie s n > 0 (H: jen LATCH/SSTART/ISR/VD/RO), dt posl/min/prum/max, poslednich 8 udalosti; P + OKNO */
{
    static char t[360];
    int h = (ph[0] == 'H');
    for (int k = 0; k < A1O_NK; k++) {
        uint32_t nd = a1o_nd[k];
        if (!a1o_n[k] || (h && k != 2 && k != 3 && k < 8) || (ph[0] == 'W' && (k < 1 || k > 3))) continue;
        snprintf(t, sizeof(t), "  %s OSA%s %s n %d 3c %d dt %d/%d/%d/%d c4 %x aux %x\n",
                 tag, ph, a1o_nm[k], (int)a1o_n[k], (int)a1o_c3c[k], (int)a1o_dl[k], nd ? (int)a1o_dmin[k] : -1, nd ? (int)(a1o_dsum[k] / nd) : -1, nd ? (int)a1o_dmax[k] : -1,
                 (unsigned)a1o_c4[k], (unsigned)a1o_al[k]);
        x5at_put(t);
    }
    if (ph[0] == 'W') { if (a1w_want) a1w_log(tag); return; }   /* FX154: faze W = OKNO */
    uint32_t rn = a1o_rn, j0 = rn > 8u ? rn - 8u : 0u;
    int m = snprintf(t, sizeof(t), "  %s OSA%s posl %d z %d (k:dt:aux):", tag, ph, (int)(rn - j0), (int)rn);
    for (uint32_t j = j0; j < rn && m < (int)sizeof(t) - 24; j++) { uint32_t i = j & 31u; m += snprintf(t + m, sizeof(t) - m, " %d:%d:%x", (int)a1o_rk[i], (int)a1o_rt[i], (unsigned)a1o_ra[i]); }
    if (m < (int)sizeof(t) - 2) { t[m++] = '\n'; t[m] = 0; } x5at_put(t);
}
static void a1w_phase(const char *tag)   /* FX154: faze W 1 s — osa SSTOP/LATCH/SSTART + OKNO (poradi udalosti Stop→Start); jen 2048/a1, po vypinaci nic */
{
    if (fx_pwr_ev || !x5at_alive() || !a1w_want) return;
    a1o_reset(); a1w_on = 1; a1o_on = 1;
    msleep(1000);
    a1o_on = 0; a1w_on = 0; a1w_act = 0;
    if (fx_pwr_ev) return;
    a1o_log(tag, "W");
}
static void a1o_hkwin(const char *tag)   /* = FX143–146 x5at_hkwin + okno RO + osa; po vypinaci nic */
{
    static char u[320];
    if (fx_pwr_ev || !x5at_alive()) return;
    if (!eek_ret) unpatch_memory(X5EV_ADDR);
    eek_ret = -98;
    a1o_reset(); a1o_on = 1;
    /* okno 1 — vstup evfReadOutDone FF16C1F4: ctx+0x3C PRI vyhodnoceni (skip), r7&1, alokace MEMNAVI za snimek (8 = pyramida + develop, 1 = jen develop) */
    uint32_t n0 = x5ev_n, c0 = x5ev_3c, r0 = x5ev_r7;
    { uint32_t sm = MEM(0x25E50u); x5evr_alast = (sm >= 0x1000u && sm < 0x20000000u && !(sm & 3u)) ? MEM(sm + 0xCCu) : 0u; } x5evr_n = 0;
    int ro = patch_hook_function(X5EV_ADDR, X5EV_ORIG, &x5ev_hook, "lvfix: X5T readout-done 1 s");
    msleep(1000);
    if (!ro && !fx_pwr_ev) unpatch_memory(X5EV_ADDR);
    if (fx_pwr_ev) { a1o_on = 0; return; }
    {   uint32_t a8 = 0, a1 = 0, ao = 0, rn = x5evr_n < X5EVR_N ? x5evr_n : X5EVR_N;
        for (uint32_t i = 0; i < rn; i++) { uint32_t da = (x5evr[i] >> 8) & 0xFFu; if (da >= 7u && da <= 9u) a8++; else if (da == 1u) a1++; else ao++; }
        snprintf(u, sizeof(u), "  %s RO hak %d: 1 s volani %d | ctx+3C!=0 pri vyhodnoceni %d | r7&1 %d | alokaci/snimek ~8 %d, 1 %d, jine %d | ctx %x\n",
                 tag, ro, (int)(x5ev_n - n0), (int)(x5ev_3c - c0), (int)(x5ev_r7 - r0), (int)a8, (int)a1, (int)ao, (unsigned)x5ev_ctx); x5at_put(u); }
    /* okno 2 — HEADERROR uvnitr ISR FF4FA45C (zaloha CBR FF16AB64) */
    x5he_n = 0; x5he_st = 0; x5he_or = 0; x5he_t0 = x5he_t1 = 0; for (int b = 0; b < 5; b++) x5he_bits[b] = 0;
    for (int b = 0; b < 6; b++) { x5he_a13[b] = 0; x5he_a14[b] = 0; }
    int hw = 0, hr = patch_hook_function(X5HE_ADDR, X5HE_ORIG, &x5he_hook, "lvfix: X5T HEADERROR v ISR");
    if (hr) { hw = hr; hr = patch_hook_function(X5HC_ADDR, X5HC_ORIG, &x5hc_hook, "lvfix: X5T HeadError CBR"); }
    msleep(1000);
    if (!hr && !fx_pwr_ev) unpatch_memory(hw ? X5HC_ADDR : X5HE_ADDR);
    if (fx_pwr_ev) { a1o_on = 0; return; }
    {   uint32_t hn = x5he_n, per = hn > 1u ? (x5he_t1 - x5he_t0) / (hn - 1u) : 0u;
        snprintf(u, sizeof(u), "  %s HEADERROR %s hak %d (ISR %d): 1 s volani %d | C0F070DC posl %x OR %x | CCD %d FIFO %d AF %d SMO %d SMOFIFO %d | perioda %d us\n",
                 tag, hw ? "CBR" : "ISR", hr, hw, (int)hn, (unsigned)x5he_st, (unsigned)x5he_or, (int)x5he_bits[0], (int)x5he_bits[1], (int)x5he_bits[2], (int)x5he_bits[3], (int)x5he_bits[4], (int)per); x5at_put(u);
        snprintf(u, sizeof(u), "  %s preteceni: EDMAC ch13 %x %x %x %x | ch14 %x %x %x %x\n", tag, (unsigned)x5he_a13[0], (unsigned)x5he_a13[1], (unsigned)x5he_a13[2], (unsigned)x5he_a13[3],
                 (unsigned)x5he_a14[0], (unsigned)x5he_a14[1], (unsigned)x5he_a14[2], (unsigned)x5he_a14[3]); x5at_put(u); }
    /* okno 3 — Blanking DeadLine = VD-HigherPri CBR FF16AB00 (ctx+0x38 != 0 pri VD) */
    x5dl_n = 0; x5dl_hit = 0; x5dl_38 = 0; x5dl_3c = 0; x5dl_ctx = 0;
    int dr = patch_hook_function(X5DL_ADDR, X5DL_ORIG, &x5dl_hook, "lvfix: X5T DeadLine");
    msleep(1000);
    if (!dr && !fx_pwr_ev) unpatch_memory(X5DL_ADDR);
    a1o_on = 0;
    if (fx_pwr_ev) return;
    snprintf(u, sizeof(u), "  %s DeadLine hak %d: 1 s VD %d | ctx+38!=0 (DeadLine) %d posl %x | ctx+3C!=0 pri VD %d | ctx %x | readout hak %d (ven)\n",
             tag, dr, (int)x5dl_n, (int)x5dl_hit, (unsigned)x5dl_38, (int)x5dl_3c, (unsigned)x5dl_ctx, eek_ret); x5at_put(u);
    a1o_log(tag, "H");
}
/* zivy krok: 3 s sber + DEV/LCD statistika a vypis + zivost (stejna metoda jako za kroku a1) */
static void x5a1_meas(const char *tag, int dev)
{
    x5a_st q; uint32_t t0;
    if (!x5a1_stop) a1o_stopset();   /* FX153: reference osy = STOP list x5 i v nativu */
    a1w_want = dev ? 1u : 0u;        /* FX154: OKNO vypsat jen u 2048 (nativ = misto v logu) */
    a1o_reset(); a1o_on = 1;         /* FX153: osa v okne pasivniho sberu (bez novych haku) */
    x5a1_qbeg(&q, &t0);
    while ((uint32_t)get_ms_clock() - t0 < 3000u && x5at_alive()) { x5a1_smp(&q); msleep(90); }
    x5a1_qend(&q, t0); a1o_on = 0; x5a1_qlog(tag, &q);
    a1o_log(tag, "P");
    if (!x5at_alive()) return;
    a1w_phase(tag);                  /* FX154: faze W (OKNO) 1 s — jen 2048 */
    if (!x5at_alive()) return;
    a1o_hkwin(tag);                  /* FX153: okna 1 s RO / ISR / DeadLine + osa */
    if (!x5at_alive()) return;
    x5a1_out(tag, dev); x5a1_alive(tag, dev);
    if (dev) x5a1_bands(tag);   /* FX161 */
}
static void x5a1_live2048(int k, const char *tag)   /* Z2 / Z4: 2048 zive ze senzoru, slw_x5 1 + brana pro a1 */
{
    static char t[640]; int r;
    { static char o[96]; const x5w_t *e = x5w_find(x5a1_wt);   /* FX161: kod sady + vyska */
      snprintf(o, sizeof(o), "%d zive (senzor) h %d, slw_x5 1", (int)x5a1_wt, e && e->h ? (int)e->h : 784); x5a1_osd(k, o);
      if (&crop_x5_8024) crop_x5_8024 = (int)x5_live8024;   /* FX162: paky PRED restartem LV (plati od 1. snimku) */
      if (&crop_x5_hy1) crop_x5_hy1 = (int)x5_hy1;
      slw_x5 = 0; r = x5at_go(x5a1_wt);
      if (r == 0 && x5at_alive()) r = 10 + x5at_spec(X5AT_PR, k);   /* FX162: sirka beze zmeny ⇒ vynuceny Pause/Resume (11 = OK) */
      snprintf(o, sizeof(o), "%d zive h %d - brana a1 (rdw %d 8024 %x y1 %d)", (int)x5a1_wt, e && e->h ? (int)e->h : 784, (int)x5a1_rdw, (unsigned)x5_live8024, (int)x5_hy1); x5u_hdr(k, o, r); }   /* FX160 */
    x5a1_okg = 0;
    if (!x5at_alive() || x5_act() != x5a1_wt) { x5at_put("  cilova sirka nebezi - krok a brana vynechany\n"); return; }
    msleep(1000); slw_x5 = 1; slw_max = 0; msleep(1000);
    int g1 = x5a1_prep(t, sizeof(t), tag); x5at_put(t);
    int g2 = x5a1_seq(tag);
    x5a1_okg = (g1 && g2) ? 1u : 0u;
    x5a1_meas(tag, 1);
}
/* FX155: souhrn mereni ch4 per snimek za krok a1 (+ ML/LOGS/X5V1_Zk.BIN: 16 B hlavicka 'V1F1' n plny xb, pak n × {f, tin, tout}) */
static void v1_log(int k, uint32_t v1)
{
    static char t[640]; uint32_t n = v1_n < V1_N ? v1_n : V1_N, xb = x5a1_xb ? x5a1_xb : 1u;
    uint32_t full = 0, sh = 0, oth = 0, h0 = 0, h1 = 0, h2 = 0, h3 = 0, odd = 0, rem0 = 0, m14 = 0, ab = 0, seen = 0, sb = 0, sa = 0;
    uint32_t ti_n = 0, ti_s = 0, ti_mn = 0xFFFFu, ti_mx = 0, to_n = 0, to_s = 0, to_mn = 0xFFFFu, to_mx = 0, tf_n = 0, tf_s = 0, ts_n = 0, ts_s = 0;
    for (uint32_t i = 1; i < n; i++) {   /* i = 0: prenos ozbrojeny jeste pred krokem (slurp neviden) */
        uint32_t f = v1_a[i].f, sf = f & 0xFFFFFFu, a = v1_a[i].tin, b = v1_a[i].tout;
        if (!sf) full++;
        else if (sf == 0xFFFFFFu) oth++;
        else { uint32_t kr = sf / xb, rm = sf % xb; sh++;
               if (kr < 5u) h0++; else if (kr < 20u) h1++; else if (kr < 100u) h2++; else h3++;
               if (kr & 1u) odd++;
               if (!rm) rem0++;
               if (rm % 14u) m14++; }
        if (f & (1u << 25)) ab++;
        if (!(f & (1u << 28))) continue;
        seen++; if (f & (1u << 26)) sb++; if (f & (1u << 27)) sa++;
        if (a != 0xFFFFu) { ti_n++; ti_s += a; if (a < ti_mn) ti_mn = a; if (a > ti_mx) ti_mx = a; }
        if (b != 0xFFFFu) { to_n++; to_s += b; if (b < to_mn) to_mn = b; if (b > to_mx) to_mx = b;
                            if (!sf) { tf_n++; tf_s += b; } else if (sf != 0xFFFFFFu) { ts_n++; ts_s += b; } }
    }
    snprintf(t, sizeof(t), "  Z%d V1 a1_v1 %d: STOP %d | ch4 cely %d kratky %d jiny %d | kratky radku 0-4 %d 5-19 %d 20-99 %d 100+ %d | k liche %d rem0 %d nezarov14 %d | abort V1 %d (max %d us) | slurp viden %d ch4 bezel %d abort FX59 %d | slurp vstup %d/%d/%d vystup %d/%d/%d us | vystup pred celym %d kratkym %d us\n",
             k, (int)v1, (int)n, (int)full, (int)sh, (int)oth, (int)h0, (int)h1, (int)h2, (int)h3, (int)odd, (int)rem0, (int)m14, (int)ab, (int)v1_abmax, (int)seen, (int)sb, (int)sa,
             ti_n ? (int)ti_mn : -1, ti_n ? (int)(ti_s / ti_n) : -1, ti_n ? (int)ti_mx : -1, to_n ? (int)to_mn : -1, to_n ? (int)(to_s / to_n) : -1, to_n ? (int)to_mx : -1,
             tf_n ? (int)(tf_s / tf_n) : -1, ts_n ? (int)(ts_s / ts_n) : -1); x5at_put(t);
    {   int m = snprintf(t, sizeof(t), "  Z%d V1 posl 16 (sf B:vstup:vystup:fl):", k);
        for (uint32_t i = n > 16u ? n - 16u : 0u; i < n && m < (int)sizeof(t) - 40; i++) m += snprintf(t + m, sizeof(t) - m, " %d:%d:%d:%x", (int)(v1_a[i].f & 0xFFFFFFu), (int)v1_a[i].tin, (int)v1_a[i].tout, (unsigned)(v1_a[i].f >> 24));
        if (m < (int)sizeof(t) - 2) { t[m++] = '\n'; t[m] = 0; } x5at_put(t); }
    if (!fio_ok() || RECORDING || fx_pwr_ev) return;
    {   char fn[40]; uint32_t hd[4] = { 0x31463156u, n, v1_full4, xb };
        snprintf(fn, sizeof(fn), "ML/LOGS/X5V1_Z%d.BIN", k);
        FILE *g = fio_create(fn); if (g) { FIO_WriteFile(g, hd, sizeof(hd)); FIO_WriteFile(g, v1_a, n * sizeof(v1_e)); FIO_CloseFile(g); } }
}
/* FX155: mezi dvema kroky a1 (po Pause/Resume) — ustaleni LV + citac udalosti (brana choreografie jako v zivem kroku) */
static int x5a1_settle(const char *tag)
{
    msleep(1500);
    if (!x5at_alive() || x5_act() != x5a1_wt || lv_dispsize != 5 || LV_PAUSED) return 0;   /* FX160 */
    return x5a1_seq(tag);
}
/* ═══ FX167 I0 — „a1 engine“ (memory research_2026_10_15_integrace_a1 R1 §3, R4 §4; FX166 [M]: P1S start/konec bez SMO FIFO 3/3, H_NOREINIT ✓) ═══
 * Produktova HW cesta 3.3K full (a1) BEZ testerove diagnostiky: a1e_begin = brana x5a1_prep + paky + zbrojeni ze ser_var_begin bez e10_fill / e38 HP timeru / msleep(100) /
 * ser_src_crc / pf_take / SER_PH; a1e_poll = konec snimku / casovac / „nenabehl za 4 s“ (ze ser_var_poll bez ser_capture a prehravace); a1e_stop_req = dobehnout (e3_left 1,
 * jako api_hw_finish_soon); a1e_end = uklid z ulohy BEZ Pause/Resume (H_NOREINIT [M FX166]); a1e_kill = nouzove (ser_emergency). Start i konec okna P1S v hacich (FX166).
 * Vola jen uloha (tester x5a1_run; v I2 automat v rl_task), nikdy hak. Po vypinaci nic (fx_pwr_hook dela api_hw_fast_stop). */
typedef struct { uint32_t frames, step, v1, g8, tap, p, h, p1s; int32_t r0; } a1e_cfg_t;
static volatile uint32_t a1e_on = 0, a1e_ok = 0, a1e_t0 = 0, a1e_tmo = 0, a1e_nbeg = 0, a1e_nend = 0, a1e_nkill = 0, a1e_fail = 0;
static void a1e_kill(void)   /* nouzove (casovac / nenabehl): smerovani pryc z ulohy — poradi ser_emergency */
{
    ser_emergency(); a1e_ok = 0; a1e_nkill++;
}
static int a1e_begin(const a1e_cfg_t *c, char *t, int sz, const char *tag)   /* 1 = zbrojeno (P1S: start v pristim STOP x5); −1 LV ne, −2 brana, −3 bez RAW */
{
    if (fx_pwr_ev || RECORDING || !lv || LV_PAUSED || lv_dispsize != 5 || x5_act() != x5a1_wt || a1e_on) {
        snprintf(t, sz, "  %s a1e: LV neni pripraveno (pwr %d rec %d lv %d pauza %d ds %d x5_act %d on %d)\n", tag, (int)fx_pwr_ev, (int)RECORDING, (int)lv, (int)LV_PAUSED, (int)lv_dispsize, (int)x5_act(), (int)a1e_on);
        a1e_fail++; return -1; }
    if (!x5a1_prep(t, sz, tag)) { a1e_fail++; return -2; }
    uint8_t *src = (uint8_t *)MEM(0x25F1Cu + 0x34u);   /* DC1: posledni zivy RAW snimek (SV_LIVE) */
    if (!src) { a1e_fail++; return -3; }
    x5a1_step = c->step; x5a1_r0 = c->r0; x5a1_stops = 0; x5a1_rd_ok = 0; x5a1_rd_bad = 0; x5a1_src = 0; x5a1_span = 0;
    ser_base_ok = 0; sp_cl = 0; ser_xreg = 0; ser_xl = 0; e13_saved = 0; e21_saved = 0; e3_p_saved = 0;
    e2_kick = 0; e12_sub = 0; e12_n = 0; e6_rw = 0; e6_rw_fail = 0; e42_msg = 0; e38_tk = 0; a1f_e12skip = 0;
    slw_x5 = 1; slw_max = 0;   /* FX59 v x5 (FX151) */
    a1_fast = 1;               /* jen do logu (A1F = x5a1_on) */
    v1_reset(x5a1_c4full, x5a1_rawb); a1_v1 = c->v1 ? 1u : 0u; a1_k = 0; a1_g1 = 0; a1g1_n = 0; a1_g8 = c->g8 ? 1u : 0u; a1g8_n = 0; for (int q = 0; q < 6; q++) a1g8_rb[q] = 0;
    a1_tap = c->tap; a1_p = c->p; a1_h = c->h; a1_p1s = c->p1s ? 1u : 0u;   /* jas = odbocka + P + H (FX165) */
    hg = &hg_x5; x5a1_on = 1; ser_on = 1;
    /* zbrojeni = ser_var_begin (SV_NO_870 | SV_TB | SV_LIVE | SV_NO_CH4AB) bez diagnostiky */
    memset(jr_a, 0, sizeof(jr_a)); jr_n = 0; jr_full = 0;
    ser_fl = SV_NO_870 | (a0_s3 ? 0u : SV_TB) | SV_LIVE | SV_NO_CH4AB; ser_r38870 = 0;   /* FX222 B3: ne-TB (IN-B) jen v sezeni B3 */ ser_r3887C = 0; ser_xreg = 0; ser_xval = 0; ser_xl = 0;
    ser_alt_sub = 0; ser_ch4_seen = 0; e38_ab = 0; e42_sub = 0; e42_msg = 0; e11_ok = 0; e11_to = 0; e12_sub = 0; e12_n = 0; e32_n = 0; cap_have = 0;
    e7_idx = -1; e38_cont = 0; e38_on = 0;   /* F1: e38 se nezbroji */
    e39_buf = src;
    dc_off1b = 0; dc_ya = 0; dc_yn = 0; dc_yb = 0; dc_off3 = 0; dc_skip = 0; dc_span = 0; dc_src = 0;
    RegisterEDmacCompleteCBR(E18_CH, e2_rd_done, 0);
    e2_rows_i = 0; e3_done = 0; d4_n = 0; d4_ply0 = ply_calls; e3_rdmin = 0xFFFFFFFFu; e3_rdmax = 0; hd_max = 0;
    a1e_t0 = (uint32_t)get_ms_clock(); a1e_tmo = (c->frames >= 0x10000000u) ? 0u : c->frames * 50u + 3000u; a1e_ok = 1; a1e_on = 1; a1e_nbeg++;
    e3_left = c->frames; if (a1_p1s) a1s_req = 1; else e2_arm = 1;   /* P1S: e2_arm + okno az v haku STOP x5 (FX166) */
    return 1;
}
static int a1e_poll(uint32_t now)   /* z ulohy; 1 = konec (dobehl / nouzove) */
{
    if (!a1e_on) return 1;
    if (e2_state == 3u && !e3_left) {   /* posledni snimek hotov ⇒ 4 snimky developu (jako PLAY43) */
        uint32_t tw = now; while (e2_rows_i < 4u && (uint32_t)get_ms_clock() - tw < 600u) msleep(20);
        return 1;
    }
    if (a1e_tmo && now - a1e_t0 > a1e_tmo) { a1e_kill(); return 1; }
    if (!e3_done && now - a1e_t0 > 4000u) { a1e_kill(); return 1; }   /* PL87 / X5A: nenabehl za 4 s */
    return 0;
}
static void a1e_stop_req(void) { if (e3_left > 1u) e3_left = 1u; }   /* dobehnout: hak STOP x5 udela e2_finish (+ okno P1S zpet) — opakovat do a1e_poll (zavod s e3_left-- v haku) */
static void a1e_end(void)   /* uklid z ulohy po a1e_poll == 1 (BEZ Pause/Resume, H_NOREINIT [M FX166]) */
{
    UnregisterEDmacCompleteCBR(E18_CH); e38_cont = 0; a1s_req = 0;
    e2_state = 0; e2_arm = 0; e39_buf = 0; e6_bounce_req = 0; pf_have = 0; ser_fl = 0; ser_xreg = 0; ser_xl = 0; e12_n = 0; e12_sub = 0; cap_have = 0;
    x5a1_on = 0; a1_fast = 0; a1_v1 = 0; a1_k = 0; a1_g1 = 0; a1_g8 = 0; hg = &hg_13; ser_on = 0;
    a1e_on = 0; a1e_nend++;
}
/* ═══ FX170 I2 — AUTOMAT a1 v presetu „3.3K full 16:9“ (memory research_2026_10_15_integrace_a1 R1 §2/§5/§7, R6 I2; FX166–169 [M]) ═══
 * rl_task 10×/s (x5at_tick). OFF → WAIT (x5_act 1635: raw_lv_request + slw_x5 [FX151]) → po a1a_settle ms klidu (LV x5 bez pauzy a REC, bez ML menu, crop_a1_hold 0, bez prehravace
 * a testeru, bez klavesy MENU/PLAY/zoom) a1e_begin: jas 0x12 + P + H (FX165; bez tabulky H 0x10), P1S = okno a1 i start v haku STOP x5 (FX166) → ON (nekonecny proud) → STOP
 * (a1e_stop_req opakovane; hak dobehne snimek, vrati smerovani, P/H i okno) → a1e_end BEZ Pause/Resume (H_NOREINIT [M FX166]) → WAIT. KILL jen kdyz LV zmizi (pauza / !lv /
 * zoom ≠ x5 / REC: api_hw_fast_stop, vzor vypinace PL31) nebo kdyz STOP nedobehne do 500 ms / a1 nenabehne do 4 s (a1e_kill = ser_emergency). 5 selhani brany za LV sezeni ⇒ FAULT
 * do dalsiho startu LV. Po vypinaci nic (fx_pwr_hook dela api_hw_fast_stop sam). BOOTFIX: radek ON (~1 s po startu a1), STOP (duvod, cas, citace), START NELZE; max 30 na zapnuti.
 * Duvod (bity a1a_why): 1 ML menu, 2 crop_rec hold (restart LV / zoom bounce), 4 klavesa MENU/PLAY/zoom, 8 rezim opusten, 16 tester, 32 prehravac,
 * 64 LV zmizelo (KILL), 128 REC (KILL), 256 STOP > 500 ms (KILL), 512 nenabehl za 4 s (KILL), 1024 hak dobehl bez znameho pozadavku (FX171), 2048 O4 R1 RD 24× nedojel (FX185),
 * 4096 jina varianta testu 3.5K (CZ4), 8192 PREPARING klipu mlv_lite (R0), 16384 konec 10 s sezeni A0 A/B3 (FX222). */
static uint32_t a1a_tc = 0, a1a_tlv = 0, a1a_lvok = 0, a1a_raw = 0, a1a_slw = 0, a1a_nfail = 0, a1a_nflog = 0, a1a_t0 = 0, a1a_tsr = 0, a1a_logon = 0, a1a_nlog = 0;
static uint32_t a1a_al0 = 0, a1a_tf = 0, a1a_jok = 0, a1a_hp = 0, a1a_lst = 0, a1a_lkill = 0, a1a_lv[16];
static char a1a_tb[640];
static void a1a_put(const char *b)   /* 1 radek do BOOTFIX (FIO_CreateFileOrAppend = fio_append: fio_ok + DBG_LOG); ne za REC, ne po vypinaci, max 30 na zapnuti */
{
    if (a1a_nlog >= 60u || RECORDING || fx_pwr_ev) return;   /* FX185: 45 → 60 (+ radky O4/PH0) */
    FILE *f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT"); if (!f) return;
    a1a_nlog++; FIO_WriteFile(f, (void *)b, strlen(b)); FIO_CloseFile(f);
}
static uint32_t a1a_alloc(void) { uint32_t S = MEM(0x25E50u); return (S >= 0x1000u && S < 0x40000000u && !(S & 3u)) ? MEM(S + 0xCCu) : 0u; }   /* MEMNAVI alloc (jako tester x5a1_al) */
static void a1a_off(void)   /* rezim opusten: RAW LV a FX59 x5 zpet (jen co automat sam zapnul) */
{
    if (a1a_raw) { raw_lv_release(); a1a_raw = 0; }
    if (a1a_slw) { slw_x5 = 0; a1a_slw = 0; }
    a1a_st = A1A_OFF; a1a_tc = 0; a1a_lvok = 0; a1a_nfail = 0;
}
static void a1a_begin(uint32_t now)
{
    x5a1_wt = x5_act(); x5a1_rdw = 1u; x5_a1sw = 1u; a1_p1s = 1u; a1_8024 = 0u; a1_nore = 1u;
    if (a0_on && x5a1_wt == 1637u) { a0_s3 = a0_next; a0_next ^= 1u; a0_b = a0_s3 ? 9u : 0u; } else { a0_s3 = 0u; a0_b = 0u; }   /* FX222: sezeni A / B3 stridave */
    a0_swreq = 0u;   /* = tester FX166–169 Z7 (P1S, bez PR); FX172: 1635 nebo 1636 (a1T) */
    a1t_c = 0; a1t_n7 = 0; a1t_ord_ok = 0; a1t_ord_bad = 0; a1t_dtmin = 0xFFFFFFFFu; a1t_dtmax = 0; a1t_rd[0] = 0; a1t_rd[1] = 0;   /* FX172: citace za ON sezeni */
    for (int q = 0; q < 6; q++) a1t_dq[q / 3][q % 3] = 0;
    a1t_gr = 0; a1t_race = 0; a1t_grdmin = 0xFFFFFFFFu; a1t_grdmax = 0; a1t_kne = 0;   /* FX173 */
    if (x5a1_wt == 1636u) { a1t_mode = a1t_ab ? ((a1t_nses & 1u) ? 0u : 1u) : (a1t_ck ? 1u : 0u); a1t_nses++; } else a1t_mode = 0;   /* FX173 ABAB: 1, 0, 1, 0 … */
    o4q = o4p_of(x5a1_wt);   /* CZ3 */
    cz10_b = (cz10_on && (x5a1_wt == 1795u || x5a1_wt == 1799u)) ? (cz10_nses++ & 1u) : 0u; cz10_pend = 0; cz10_gsl = 0; cz10_gto = 0;   /* CZ10: A, B, A, B … */
    if (x5_o4(x5a1_wt)) { o4_cur = o4_r1bad ? 2u : o4_ab ? ((o4_nses & 1u) ? 1u : 2u) : o4_rd; o4_nses++; } else o4_cur = 0;   /* FX185 ABAB: R2, R1, R2 …; po selhani R1 jen R2 */
    for (int q = 0; q < 5; q++) { o4_pyn[q] = 0; o4_job[q] = 0; } o4_pyskip = 0;   /* FX186 */
    if (x5_o4(x5a1_wt)) { o4_ck = o4_ckab ? (o4_cknses & 1u) : 1u; o4_cknses++; } else o4_ck = 0;   /* FX188 ABAB: A pozdni, B casna, A …; FX189: bez ABAB casna (B) */
    o4_cpbuf = 0; o4_cpend_buf = 0; o4_race = 0; o4_nocp = 0; o4_mgmin = 0xFFFFFFFFu; o4_mgmax = 0; o4_csmin = 0xFFFFFFFFu; o4_csmax = 0; o4_etmax = 0; o4_eto = 0; o4_ekick = 0; o4_midl = 0;
    o4_rch[0] = o4_rch[1] = 0; o4_rsm[0] = o4_rsm[1] = 0;
    r2_act = 0; r2_tgt = 0; r2_done = 0; r2_wr = 0; r2_ok = 1u; r2_n[0] = r2_n[1] = 0; r2_rd[0] = r2_rd[1] = 0; r2_skip = 0; r2_inv = 0; o4_c4x[0] = o4_c4x[1] = 0;   /* FX187 */
    o4_barm = 0; o4_rbn = 0; o4_nfr = 0; o4_nA = 0; o4_nB = 0; o4_nBd = 0; o4_bskip = 0; o4_unf = 0; o4_geo_bad = 0; o4_cpdv = 0; o4_bgap = 0;
    for (int q = 0; q < 6; q++) o4_c4[q / 3][q % 3] = 0;
    for (int q = 0; q < 4; q++) o4_c4n[q / 2][q % 2] = 0;
    for (int q = 0; q < 7; q++) o4_rb[q] = 0;
    x5_cur_t = 2u; x5cp_n = 0; x5cp_to = 0; x5cp_skip = 0; x5cp_fail = 0; x5cp_stale = 0; x5cp_min = 0xFFFFFFFFu; x5cp_max = 0; x5cp_last = 0; x5cp_lk_max = 0;
    a1a_hv = ((x5a1_wt == 1795u || x5a1_wt == 1799u) && &crop_x5_hiv && crop_x5_hiv >= 0 && crop_x5_hiv <= 3) ? (uint32_t)crop_x5_hiv : 0u;   /* CZ4 */
    a1a_s8180 = 0; a1a_s8180n = 0;
    int hp = (a1h_on || a1a_hv == 2u) ? -9 : a1h_prep(a1a_hv == 1u ? 3u : 1u, (x5a1_wt == 1795u || x5a1_wt == 1799u) ? A1H_N35 : A1H_N);   /* vlastni V-tabulka H (1733 r. / CZ1 3.5K 1789 r.) jen kdyz ji hak sed prave nepouziva */
    a1a_hp = (uint32_t)hp; a1a_jok = hp == 0 ? 1u : 0u;
    a1e_cfg_t c; c.frames = 0x7FFFFFFFu; c.step = (x5a1_wt == 1641u) ? 1u : 3u; c.r0 = (x5a1_wt == 1637u) ? 267 : (x5a1_wt == 1641u) ? 349 : (x5a1_wt == 1795u || x5a1_wt == 1799u) ? (a1a_hv == 3u ? -74 : -75) : -69;   /* FX191: 2K krok 1, r0 349 (DEV 0 ↔ RAW 394); CZ1 3.5K −75 (DEV 0 ↔ RAW 60 = r0 + 45·3 [O]) */ c.v1 = 1u; c.g8 = (x5a1_wt == 1636u || x5a1_wt == 1637u || x5_o4(x5a1_wt) || x5a1_wt == 1641u) ? 0u : 1u; c.tap = a1a_jok ? 0x12u : 0x10u; c.p = a1a_jok ? (((a1h_n - 1u) << 16) | 0x3A7u) : 0u;   /* plocha prepro 3744 × a1h_n: 3.3K 0x06C403A7, CZ1 3.5K 0x06FC03A7 */ c.h = a1a_jok ? (a1a_hv == 1u ? 3u : 1u) : 0u;   /* CZ4: 3 = nulova tabulka (a1p_ph chce a1h_mode == a1_h) */ c.p1s = 1u;
    a1s_reset(); a1h_reset(); a1p_bad = 0;
    a1a_al0 = a1a_alloc();
    if (&crop_a1_live) crop_a1_live = 1;   /* PRED zbrojenim: crop_rec pred restartem LV ceka na 0 */
    int r = a1e_begin(&c, a1a_tb, sizeof(a1a_tb), "FX170");
    if (r <= 0) {
        if (&crop_a1_live) crop_a1_live = 0;
        a1a_nfail++; a1a_tc = 0;
        if (a1a_nfail >= 5u) a1a_st = A1A_FAULT;
        if (a1a_nflog < 3u) { static char b[200]; a1a_nflog++;
            snprintf(b, sizeof(b), "t=%d FX170 A1 START NELZE #%d (a1e_begin %d, H %d) | selhani v LV sezeni %d%s\n", (int)now, (int)a1a_nflog, r, hp, (int)a1a_nfail, a1a_st == A1A_FAULT ? " => FAULT do dalsiho startu LV" : "");
            a1a_put(b); a1a_put(a1a_tb); }
        return;
    }
    a1a_st = A1A_ON; a1a_t0 = now; a1a_tf = 0; a1a_logon = 0; a1a_why = 0; a1a_non++;
}
/* ═══ R4a (17.10.2026) — faze RD kazdy k-ty snimek (viz promenne u a1_late) ═══ */
static uint32_t r4a_t0 = 0, r4a_ph = 0, r4a_ts = 0, r4a_s[8];
static void r4a_snap(uint32_t now)
{
    r4a_ts = now; r4a_s[0] = e3_done; r4a_s[1] = r4a_rds; r4a_s[2] = r4a_rdd; r4a_s[3] = r4a_sk; r4a_s[4] = e6_rw; r4a_s[5] = e6_rw_fail; r4a_s[6] = a1a_alloc();
    r4a_latmax = 0; r4a_slmax = 0;
}
static void r4a_log(uint32_t now, uint32_t end)
{
    static char b[320]; const uint32_t dt = now - r4a_ts, al = a1a_alloc() - r4a_s[6];
    snprintf(b, sizeof(b), "t=%d R4a sada %d k %d%s | %d ms snimku %d RD start %d dojel %d vynech %d | rewind %d fail %d | alloc/s %d | latch max %d us | slurp max %d us\n",
             (int)now, (int)x5a1_wt, (int)r4a_ph, end ? " (konec sezeni)" : "", (int)dt, (int)(e3_done - r4a_s[0]), (int)(r4a_rds - r4a_s[1]), (int)(r4a_rdd - r4a_s[2]), (int)(r4a_sk - r4a_s[3]),
             (int)(e6_rw - r4a_s[4]), (int)(e6_rw_fail - r4a_s[5]), dt ? (int)(al * 1000u / dt) : 0, (int)r4a_latmax, (int)r4a_slmax);
    a1a_put(b);
}
static uint32_t a0_t0 = 0, a0_ph = 0, a0_ts = 0, a0_s[8], a0_dat = 0, a0_dmask = 0;
static void cz_lcd_dump(uint32_t w, uint32_t hv);   /* CZ3 vypis LCD 720×480 + RAW pas (definice u ph0_tick) */
static void a0_snap(uint32_t now)
{
    a0_ts = now; a0_s[0] = e3_done; a0_s[1] = r4a_rds; a0_s[2] = r4a_rdd; a0_s[3] = e2_rdab; a0_s[4] = e6_rw; a0_s[5] = e6_rw_fail; a0_s[6] = a1a_alloc();
    r4a_latmax = 0; r4a_slmax = 0; a0_rdmin = 0xFFFFFFFFu; a0_rdmax = 0; a0_rbn = 0; for (int q = 0; q < 5; q++) a0_rb[q] = 0xFFFFFFFFu;
}
static void a0_log(uint32_t now, uint32_t end)
{
    static char b[560]; const uint32_t dt = now - a0_ts, al = a1a_alloc() - a0_s[6];   /* FX221: 400 → 560 (radek stinu ~380 znaku) */
    snprintf(b, sizeof(b), "t=%d A0 sada %d vstup %s%s | %d ms snimku %d RD start %d dojel %d abort %d | rewind %d fail %d | alloc/s %d | RD %d..%d us | latch max %d us | slurp max %d us | 37070 LV %x stin %x | rb 08074 %x 08BC0 %x 08BB8 %x 05020 %x 05024 %x\n",
             (int)now, (int)x5a1_wt, a0_b == 1u ? "B1 (conn0 UNPACK24)" : a0_b == 2u ? "B2 (conn0 UNPACK24 + 37070 0x0E)" : a0_b == 4u ? "B4 (B2 + 08078 0)" : a0_b == 5u ? "B5 (B2 + flush ve STOP)" : a0_b == 6u ? "B6 (B2 + RD do konce okna)" : a0_b == 7u ? "B7 (B5 + 08074 0 + conn0 odpojit ve STOP)" : a0_b == 8u ? "B8 (B2 + Canon open 08654/08DB8/08580)" : a0_b == 9u ? "B3 (UNPACK24 -> IN-B, Canon sada, sezeni)" : "A (conn1 DSUNPACK)", end ? " (konec sezeni)" : "", (int)dt, (int)(e3_done - a0_s[0]), (int)(r4a_rds - a0_s[1]),
             (int)(r4a_rdd - a0_s[2]), (int)(e2_rdab - a0_s[3]), (int)(e6_rw - a0_s[4]), (int)(e6_rw_fail - a0_s[5]), dt ? (int)(al * 1000u / dt) : 0,
             a0_rdmin == 0xFFFFFFFFu ? -1 : (int)a0_rdmin, (int)a0_rdmax, (int)r4a_latmax, (int)r4a_slmax, (unsigned)a0_37070, (unsigned)shamem_read(0xC0F37070u),
             (unsigned)a0_rb[0], (unsigned)a0_rb[1], (unsigned)a0_rb[2], (unsigned)a0_rb[3], (unsigned)a0_rb[4]);
    a1a_put(b);
    snprintf(b, sizeof(b), "  A0 stiny: 08074 %x 08078 %x 08260 %x 08BC0 %x 08BB8 %x 08064 %x 08068 %x | 37070 %x 37074 %x 37010 %x 3801C %x | 08078 ulozeno %x (sv %d) | 38024 %x 38080 %x 38094 %x | B5 flush %d B6 RD %d (y2 %d) | B7 %d B8 %d B3 %d (sezeni %d, vzorku %d) | 08580 %x 08654 %x 08DB8 %x 08214 %x 08DB0 %x (ulozeno %x %x %x) | CFA 3802C %x 3882C %x\n",
             (unsigned)shamem_read(0xC0F08074u), (unsigned)shamem_read(0xC0F08078u), (unsigned)shamem_read(0xC0F08260u), (unsigned)shamem_read(0xC0F08BC0u), (unsigned)shamem_read(0xC0F08BB8u),
             (unsigned)shamem_read(0xC0F08064u), (unsigned)shamem_read(0xC0F08068u), (unsigned)shamem_read(0xC0F37070u), (unsigned)shamem_read(0xC0F37074u), (unsigned)shamem_read(0xC0F37010u),
             (unsigned)shamem_read(0xC0F3801Cu), (unsigned)a0_78, (int)a0_78sv,
             (unsigned)shamem_read(0xC0F38024u), (unsigned)shamem_read(0xC0F38080u), (unsigned)shamem_read(0xC0F38094u), (int)a0_b5n, (int)a0_b6n, (int)x5a1_y2, (int)a0_b7n, (int)a0_b8n, (int)a0_b3n, (int)a0_nses, (int)a0_ln,
             (unsigned)shamem_read(0xC0F08580u), (unsigned)shamem_read(0xC0F08654u), (unsigned)shamem_read(0xC0F08DB8u), (unsigned)shamem_read(0xC0F08214u), (unsigned)shamem_read(0xC0F08DB0u),
             (unsigned)a0_580, (unsigned)a0_654, (unsigned)a0_db8, (unsigned)shamem_read(0xC0F3802Cu), (unsigned)shamem_read(0xC0F3882Cu));
    a1a_put(b);
}
static void a0_lcd(uint32_t hv)   /* FX220: jen LV buffer 720×480 UYVY (bez RAW) ⇒ ML/LOGS/CZLCD1637_<hv>.YUV; rl_task, fio_ok, mimo REC */
{
    if (!fio_ok() || RECORDING || fx_pwr_ev) return;
    struct vram_info *v = get_yuv422_vram(); uint32_t a = v ? (uint32_t)v->vram : 0u, sz = v ? (uint32_t)v->pitch * (uint32_t)v->height : 0u;
    if (a < 0x00100000u || a >= 0x60000000u || !sz || sz > 1440u * 480u) return;
    char fn[40]; snprintf(fn, sizeof(fn), "ML/LOGS/CZLCD1637_%d.YUV", (int)hv);
    FILE *f = fio_create(fn); if (f) { FIO_WriteFile(f, (void *)a, sz); FIO_CloseFile(f); }
}
static void a0_lsample(void)   /* FX222: 3 radky LCD (160/240/320, kazdy 2. Y = 360 B) do kruhu 64 vzorku; z rl_task 10×/s */
{
    if (!a0_lbuf) { a0_lbuf = (uint8_t *)fio_malloc(64u * 1080u); if (!a0_lbuf) return; }
    struct vram_info *v = get_yuv422_vram(); uint32_t a = v ? (uint32_t)v->vram : 0u, pt = v ? (uint32_t)v->pitch : 0u;
    if (a < 0x00100000u || a >= 0x60000000u || pt < 1440u) return;
    uint8_t *d = a0_lbuf + (a0_ln & 63u) * 1080u;
    for (uint32_t k = 0; k < 3u; k++) {
        const volatile uint8_t *r = (const volatile uint8_t *)((a | 0x40000000u) + (160u + 80u * k) * pt);
        for (uint32_t x = 0; x < 360u; x++) d[k * 360u + x] = r[4u * x + 1u];   /* UYVY: Y lichy bajt, kazdy 2. pixel */
    }
    a0_ln++;
}
static void a0_lwrite(void)   /* konec sezeni: ML/LOGS/A0L_<n>.BIN = hlavicka „A0L1“, varianta (0 A / 9 B3), pocet, pak vzorky chronologicky */
{
    if (!a0_lbuf || !a0_ln || a0_nses >= 8u) { a0_ln = 0; return; }
    char fn[32]; snprintf(fn, sizeof(fn), "ML/LOGS/A0L_%d.BIN", (int)a0_nses);
    FILE *f = fio_create(fn);
    if (f) {
        uint32_t h[4] = { 0x314C3041u, a0_b, a0_ln < 64u ? a0_ln : 64u, 1080u };
        FIO_WriteFile(f, h, sizeof(h));
        const uint32_t n = h[2], st = a0_ln - n;
        for (uint32_t q = 0; q < n; q++) FIO_WriteFile(f, a0_lbuf + ((st + q) & 63u) * 1080u, 1080u);
        FIO_CloseFile(f);
    }
    a0_ln = 0;
}
/* ═══ FX229 O4L — faze O/L po 10 s v sezeni 1639 (6 fazi, 1× za zapnuti) ═══ */
static uint32_t o4l_t0 = 0, o4l_ts = 0, o4l_done = 0, o4l_dat = 0, o4l_dmask = 0, o4l_s[12];
static void o4l_snap(uint32_t now)
{
    o4l_ts = now; o4l_s[0] = e3_done; o4l_s[1] = e6_rw; o4l_s[2] = e6_rw_fail; o4l_s[3] = a1a_alloc(); o4l_s[4] = a1t_ord_ok; o4l_s[5] = a1t_ord_bad; o4l_s[6] = o4_geo_bad;
    o4l_s[7] = o4l_nl; o4l_s[8] = o4l_mis; o4l_s[9] = o4l_bad; o4l_s[10] = o4l_unf; o4l_s[11] = o4l_unfend;
    o4l_r4 = 0; o4l_t4 = 0; o4l_r8 = 0; o4l_t8 = 0; o4l_rsn = 0; o4l_tes = 0; o4l_ten = 0; o4l_temin = 0xFFFFFFFFu; o4l_temax = 0; o4l_temiss = 0; o4l_stl = 0;
    o4l_rdn = 0; o4l_rdsum = 0; o4l_rdmin = 0xFFFFFFFFu; o4l_rdmax = 0; o4l_rbf = 0xFFFFFFFFu; o4l_rbq = 3u; for (int q = 0; q < 4; q++) o4l_rb[q] = 0;
    r4a_latmax = 0; r4a_slmax = 0;
}
static void o4l_log(uint32_t now, uint32_t end)
{
    static char b[520]; const uint32_t dt = now - o4l_ts, al = a1a_alloc() - o4l_s[3];
    snprintf(b, sizeof(b), "t=%d O4L faze %d %s%s | %d ms snimku %d | RD n %d min %d max %d prum %d us | lean RD %d mis %d bad %d prepnuti %d | rewind %d fail %d | alloc/s %d | ord ok %d bad %d geo_bad %d | 38024 prvni %x posl %x | RD rb 10 %x 14 %x 18 %x 1C %x | latch max %d us | slurp max %d us\n",
             (int)now, (int)o4l_ph, o4l_ph == 7u ? "trvale L (lean W 1760, radek 3080 B)" : (o4l_ph & 1u) ? "O (dnes, radek 5992 B)" : "L (lean W 1760, radek 3080 B)", end ? " (konec sezeni)" : "", (int)dt, (int)(e3_done - o4l_s[0]),
             (int)o4l_rdn, o4l_rdmin == 0xFFFFFFFFu ? -1 : (int)o4l_rdmin, (int)o4l_rdmax, o4l_rdn ? (int)(o4l_rdsum / o4l_rdn) : -1,
             (int)(o4l_nl - o4l_s[7]), (int)(o4l_mis - o4l_s[8]), (int)(o4l_bad - o4l_s[9]), (int)o4l_sw,
             (int)(e6_rw - o4l_s[1]), (int)(e6_rw_fail - o4l_s[2]), dt ? (int)(al * 1000u / dt) : 0,
             (int)(a1t_ord_ok - o4l_s[4]), (int)(a1t_ord_bad - o4l_s[5]), (int)(o4_geo_bad - o4l_s[6]),
             (unsigned)o4l_rbf, (unsigned)shamem_read(0xC0F38024u), (unsigned)o4l_rb[0], (unsigned)o4l_rb[1], (unsigned)o4l_rb[2], (unsigned)o4l_rb[3], (int)r4a_latmax, (int)r4a_slmax);
    a1a_put(b);
    const uint32_t dr = o4l_r8 - o4l_r4, dtt = o4l_t8 - o4l_t4;
    snprintf(b, sizeof(b), "  O4L faze %d ukazatel: RD nedojel %d (ukazatel na konci dat %d) stall %d | radku @%d us %d, @%d us %d (n %d) => %d radku/10 ms | konec dat prum %d min %d max %d us (n %d, nedosazeno %d)\n",
             (int)o4l_ph, (int)(o4l_unf - o4l_s[10]), (int)(o4l_unfend - o4l_s[11]), (int)o4l_stl,
             o4l_rsn ? (int)(o4l_t4 / o4l_rsn) : -1, o4l_rsn ? (int)(o4l_r4 / o4l_rsn) : -1, o4l_rsn ? (int)(o4l_t8 / o4l_rsn) : -1, o4l_rsn ? (int)(o4l_r8 / o4l_rsn) : -1, (int)o4l_rsn,
             (dtt >= 10u && o4l_r8 >= o4l_r4) ? (int)(dr * 1000u / (dtt / 10u)) : -1,
             o4l_ten ? (int)(o4l_tes / o4l_ten) : -1, o4l_temin == 0xFFFFFFFFu ? -1 : (int)o4l_temin, (int)o4l_temax, (int)o4l_ten, (int)o4l_temiss);
    a1a_put(b);
}
static void o4l_lcd(uint32_t hv)   /* FX229: LV buffer 720×480 UYVY ⇒ ML/LOGS/O4LLCD_<hv>.YUV (0 = faze O, 1 = faze L); rl_task, fio_ok, mimo REC (jako a0_lcd) */
{
    if (!fio_ok() || RECORDING || fx_pwr_ev) return;
    struct vram_info *v = get_yuv422_vram(); uint32_t a = v ? (uint32_t)v->vram : 0u, sz = v ? (uint32_t)v->pitch * (uint32_t)v->height : 0u;
    if (a < 0x00100000u || a >= 0x60000000u || !sz || sz > 1440u * 480u) return;
    char fn[40]; snprintf(fn, sizeof(fn), "ML/LOGS/O4LLCD_%d.YUV", (int)hv);
    FILE *f = fio_create(fn); if (f) { FIO_WriteFile(f, (void *)a, sz); FIO_CloseFile(f); }
}
static void o4l_tick(uint32_t now)   /* a1a_tick ve stavu ON: 6 fazi O/L po 10 s (jen Full 1639 R1, mimo REC a menu, po 1 s a1), 1× za zapnuti; 1× vypis LCD ve 2. O a 2. L (+5 s) */
{
    if (o4l_ab == 2u) {   /* FX231: lean trvale — 1 radek logu za sezeni (faze 7, a1a_end); po 12 nedojetych lean RD v sezeni zpet na dnesni cteni (o4l_stl) */
        if (x5a1_wt == 1639u && o4_cur == 1u && !o4l_ph) { o4l_ph = 7u; o4l_snap(now); }
        if (o4l_ph == 7u && !o4l_stl && o4l_unf - o4l_s[10] >= 12u) o4l_stl = 1u;
        o4l_req = (o4l_ph == 7u && x5a1_wt == 1639u && o4_cur == 1u && (!RECORDING || r5_keep) && !o4l_stl) ? 1u : 0u;
        return;
    }
    const uint32_t ok = (o4l_ab && !o4l_done && x5a1_wt == 1639u && o4_cur == 1u && e3_done >= 24u && !RECORDING && !gui_menu_shown()) ? 1u : 0u;
    if (!ok) { o4l_req = 0u; return; }
    if (!o4l_t0) { o4l_t0 = now | 1u; o4l_ph = 1u; o4l_req = 0u; o4l_snap(now); NotifyBox(3000, "O4L 1/6: lean OFF (today) - keep camera still"); return; }
    if (o4l_dat && now - o4l_dat >= 5000u) { const uint32_t hv = (o4l_ph & 1u) ? 0u : 1u; o4l_dat = 0; if (!(o4l_dmask & (1u << hv))) { o4l_dmask |= 1u << hv; o4l_lcd(hv); } }
    if (o4l_req && o4l_unf - o4l_s[10] >= 12u) { o4l_req = 0u; o4l_stl++; NotifyBox(2500, "O4L %d/6: lean RD stall - OFF", (int)o4l_ph); }   /* FX230: 12 nedojetych ⇒ zbytek faze O (mereni ukazatelem uz ma vzorky) */
    const uint32_t ph = 1u + (now - o4l_t0) / 10000u;
    if (ph == o4l_ph) return;
    o4l_log(now, 0u);
    if (ph > 6u) { o4l_done = 1u; o4l_req = 0u; o4l_ph = 0u; NotifyBox(15000, "O4L DONE (6/6)\npower off, card to PC"); return; }
    o4l_ph = ph; o4l_req = (ph & 1u) ? 0u : 1u; o4l_snap(now); if (ph >= 3u) o4l_dat = now | 1u;
    NotifyBox(3000, "O4L %d/6: lean %s", (int)ph, o4l_req ? "ON" : "OFF (today)");
}
static void a0_tick(uint32_t now)   /* a1a_tick ve stavu ON: FX222 Half 1637 sezeni A / B3 stridave po 10 s (automat restart), vzorky LCD 10×/s, 1× vypis LCD A (hv 0) a B3 (hv 2) */
{
    if (!(a0_on && x5a1_wt == 1637u && !RECORDING)) return;
    if (!a0_t0) { a0_t0 = now | 1u; a0_ph = 1u; a0_snap(now); a0_dat = now | 1u; a0_ln = 0;
                  NotifyBox(2500, a0_s3 ? "A0: B3 session (UNPACK24 -> IN-B)" : "A0: A session (conn 1)"); return; }
    if (e3_done >= 24u) a0_lsample();
    if (a0_dat && now - a0_dat >= 5000u) { const uint32_t hv = a0_s3 ? 2u : 0u; a0_dat = 0; if (!(a0_dmask & (1u << hv))) { a0_dmask |= 1u << hv; a0_lcd(hv); } }
    if (!a0_swreq && now - a0_t0 >= 10000u) a0_swreq = 1u;   /* konec sezeni ⇒ STOP (duvod 16384) ⇒ dalsi sezeni druhy rezim */
}
static void r4a_tick(uint32_t now)   /* a1a_tick ve stavu ON: k 1 → 2 → 3 → 1 … po 10 s (jen Half 1637 / Full 1639, mimo REC, po 1 s behu a1) */
{
    const uint32_t ok = r4a_on && ((x5a1_wt == 1637u && !a0_on) || x5a1_wt == 1639u) && e3_done >= 24u && !RECORDING;   /* A0 ⇒ Half patri A0 */
    if (!ok) { r4a_k = 1u; return; }
    if (!r4a_t0) { r4a_t0 = now | 1u; r4a_ph = 1u; r4a_k = 1u; r4a_snap(now); NotifyBox(2500, "R4a: preview reads RAW every 1. frame"); return; }
    const uint32_t ph = 1u + ((now - r4a_t0) / 10000u) % 3u;
    if (ph == r4a_ph) return;
    r4a_log(now, 0u); r4a_ph = ph; r4a_k = ph; r4a_snap(now);
    NotifyBox(2500, "R4a: preview reads RAW every %d. frame", (int)ph);
}
static uint32_t c1_k = 0, c1_tp = 0, c1_end = 0, c1_t0 = 0, c1_pe = 0, c1_b[5];
static uint32_t c1_ph[4][22];   /* za fazi: 0 sond, 1 sync ok, 2 termin, 3 chyb TTL, 4/5/6 T_c min/max/soucet, 7/8 vel kB min/max, 9 RD sondy dojel, 10/11 doba RD min/max,
                                 * 12 RD stoji (bezi, ukazatel beze zmeny), 13 abort RD, 14 rewind, 15/16/17 C0F05024 pred / +1,5 ms / po, 18 start TTL max, 19 TTL do dalsiho RD max, 20 nedokonceno, 21 TTL stoji */
static void c1_eval(void)   /* vysledek posledni sondy (az dalsi tik: STOP snimku sondy i start dalsiho RD uz probehly) */
{
    uint32_t *s = c1_ph[(c1_pe - 1u) & 3u];
    c1_pe = 0; s[0]++;
    if ((int32_t)c1_b[4] < 0 || mlvl_c1[1] == c1_b[3]) { s[20]++; return; }
    const uint32_t sy = mlvl_c1[7], tc = mlvl_c1[2], kb = mlvl_c1[3] >> 10, lat = mlvl_c1[8] - c1_tf;
    if (sy == 0u) s[1]++; else if (sy == 1u) s[2]++;
    s[3] += mlvl_c1[4] - c1_b[2];
    if (tc < s[4]) s[4] = tc;
    if (tc > s[5]) s[5] = tc;
    s[6] += tc;
    if (kb < s[7]) s[7] = kb;
    if (kb > s[8]) s[8] = kb;
    if (c1_rd1) { const uint32_t d = c1_rd1 - c1_rd0; s[9]++; if (d < s[10]) s[10] = d; if (d > s[11]) s[11] = d; }
    {   uint32_t st = 0, tt = 0;
        for (uint32_t k = 1; k < c1_si && k < 4u; k++) { if ((c1_sr[k] & 1u) && c1_sp[k] == c1_sp[k - 1u]) st = 1; if ((c1_sr[k] & 2u) && c1_st[k] == c1_st[k - 1u]) tt = 1; }
        s[12] += st; s[21] += tt; }
    s[13] += e2_rdab - c1_b[0]; s[14] += e6_rw - c1_b[1];
    s[15] = mlvl_c1[5]; s[16] = c1_sc[1]; s[17] = mlvl_c1[6];
    if (sy == 0u && lat < 100000u && lat > s[18]) s[18] = lat;
    if (c1_rdn) { const int32_t ov = (int32_t)(mlvl_c1[9] - c1_rdn); if (ov > (int32_t)s[19]) s[19] = (uint32_t)ov; }
}
static void c1_log(uint32_t now)
{
    static char b[420];
    for (uint32_t f = 0; f < 4u; f++) {
        const uint32_t *s = c1_ph[f], m = s[0] - s[20];
        snprintf(b, sizeof(b), "t=%d C1 conn1 %s faze %d %s | sond %d sync ok %d termin %d nedokonceno %d | TTL chyb %d T_c %d..%d prum %d us vel %d..%d kB start +%d us stoji %d | RD sondy dojel %d doba %d..%d us stoji %d | abort RD %d rewind %d | C0F05024 pred %x +1,5ms %x po %x | TTL do dalsiho RD %d us\n",
                 (int)now, LVFIX_BUILD, (int)(f + 1u), (f & 1u) ? "B po RD" : "A behem RD", (int)s[0], (int)s[1], (int)s[2], (int)s[20],
                 (int)s[3], s[4] == 0xFFFFFFFFu ? -1 : (int)s[4], (int)s[5], m ? (int)(s[6] / m) : 0, s[7] == 0xFFFFFFFFu ? -1 : (int)s[7], (int)s[8], (int)s[18], (int)s[21],
                 (int)s[9], s[10] == 0xFFFFFFFFu ? -1 : (int)s[10], (int)s[11], (int)s[12], (int)s[13], (int)s[14],
                 (unsigned)s[15], (unsigned)s[16], (unsigned)s[17], (int)s[19]);
        a1a_put(b);
    }
}
static void c1_tick(uint32_t now)   /* a1a_tick ve stavu ON (rl_task): sondy C1 — Half 1637, mimo REC a menu, 1× za zapnuti; sonda blokuje rl_task ~50–90 ms */
{
    if (!c1_on || c1_end || !c1_sem || !&mlvl_c1_probe || !&mlvl_c1[0] || fx_pwr_ev) return;
    if (c1_pe) c1_eval();
    if (c1_k >= 40u) {
        c1_log(now); c1_end = now | 1u;
        if (display_is_on() && !gui_menu_shown()) bmp_printf(FONT(FONT_MED, COLOR_GREEN1, COLOR_BLACK), 10, 40, "C1 conn test DONE      ");
        NotifyBox(4000, "C1 conn test DONE");
        return;
    }
    const uint32_t ok = (x5a1_wt == 1637u && e3_done >= 48u && !RECORDING && !r0_hold && !gui_menu_shown() && lv && !LV_PAUSED) ? 1u : 0u;
    if (!ok) return;
    if (!c1_t0) {
        c1_t0 = now | 1u; c1_tp = now;
        for (uint32_t f = 0; f < 4u; f++) { for (uint32_t q = 0; q < 22u; q++) c1_ph[f][q] = 0; c1_ph[f][4] = c1_ph[f][7] = c1_ph[f][10] = 0xFFFFFFFFu; }
        NotifyBox(3000, "C1 conn test 20 s - do not touch");
        return;
    }
    if (now - c1_tp < 500u) return;
    c1_tp = now;
    const uint32_t ph = c1_k / 10u;
    if (display_is_on()) bmp_printf(FONT(FONT_MED, COLOR_YELLOW, COLOR_BLACK), 10, 40, "C1 conn test %s %d/40  ", (ph & 1u) ? "B" : "A", (int)c1_k + 1);
    c1_b[0] = e2_rdab; c1_b[1] = e6_rw; c1_b[2] = mlvl_c1[4]; c1_b[3] = mlvl_c1[1];
    c1_rd0 = 0; c1_rd1 = 0; c1_rdn = 0; c1_si = 0; c1_tf = 0;
    c1_mode = (ph & 1u) ? 2u : 1u; c1_arm = 1u;
    c1_b[4] = (uint32_t)mlvl_c1_probe();
    if (c1_arm == 1u) c1_arm = 0u;   /* sonda se nespustila / termin — stav 2 (zaznam dalsiho RD) zustava do dalsi sondy */
    c1_pe = ph + 1u; c1_k++;
}
static void a1a_end(uint32_t now, uint32_t kill)   /* z ulohy: po dobehnuti haku (kill 0) / po nouzovem uklidu (kill 1) */
{
    o4l_req = 0u; if (o4l_ph) o4l_log(now, 1u); o4l_ph = 0; o4l_t0 = 0; o4l_dat = 0;   /* FX229 O4L: rozpracovana faze do logu; serie znovu od 1 v dalsim sezeni (dokud ne HOTOVO) */
    r4a_k = 1u; if (r4a_ph) r4a_log(now, 1u); r4a_ph = 0; r4a_t0 = 0;   /* R4a: rozpracovana faze do logu (az po STOP radku a1, a1a_put) */
    if (a0_ph) { a0_log(now, 1u); a0_lwrite(); a0_nses++; } a0_b = 0u; a0_s3 = 0u; a0_ph = 0; a0_t0 = 0; a0_swreq = 0u;   /* A0: totez (LV hodnoty vratil e2_finish); FX222 + kruh LCD */
    uint32_t dt = now - a1a_t0;
    a1a_lv[0] = e3_done; a1a_lv[1] = dt; a1a_lv[2] = a1a_tsr ? now - a1a_tsr : 0u; a1a_lv[3] = e2_rdab; a1a_lv[4] = e6_rw; a1a_lv[5] = a1_late; a1a_lv[6] = a1_latemax;
    a1a_lv[7] = v1_cnt[0]; a1a_lv[8] = v1_cnt[1]; a1a_lv[9] = v1_cnt[2]; a1a_lv[10] = a1h_e1733; a1a_lv[11] = a1h_e1380 + a1h_eoth; a1a_lv[12] = dt >= 100000u ? (a1a_alloc() - a1a_al0) / (dt / 1000u) : dt ? (a1a_alloc() - a1a_al0) * 1000u / dt : 0u;   /* bez preteceni i pro hodiny */
    a1a_lv[13] = a1a_why; a1a_lv[14] = a1s_wmiss; a1a_lv[15] = a1p_on;
    a1e_end();
    if (&crop_a1_live) crop_a1_live = 0;
    if (kill) a1a_nkill++; else a1a_nstop++;
    a1a_lkill = kill; a1a_lst = now | 1u;   /* radek STOP az za 200 ms (stin okna po konci = 1. STOP x5 po a1, a1s_rb1) */
    a1a_st = A1A_WAIT; a1a_tc = 0; a1a_tsr = 0;
}
static void a1a_log_on(uint32_t now)
{
    static char b[560];
    snprintf(b, sizeof(b), "t=%d FX170 A1 ON #%d: od LV x5 %d %d ms, od klidu %d ms (settle %d) | 1. snimek do %d ms po zbrojeni | jas %s (H prep %d) | rb0 %x wmiss %d arm->latch %d us | okno 383D4 %x a1win %d | P on %d bad %d H notab %d Vsub %d | snimku %d | a1e beg %d end %d kill %d fail %d\n",
             (int)now, (int)a1a_non, (int)x5a1_wt, (int)(a1a_t0 - a1a_tlv), (int)(a1a_t0 - a1a_tc), (int)a1a_settle, a1a_tf ? (int)(a1a_tf - a1a_t0) : -1, a1a_jok ? "0x12+P+H" : "0x10 bez P/H", (int)a1a_hp,
             (unsigned)a1s_rb0, (int)a1s_wmiss, (int)a1s_dl, (unsigned)shamem_read(0xC0F383D4u), &crop_x5_a1win ? crop_x5_a1win : -1, (int)a1p_on, (int)a1p_bad, (int)a1h_notab, (int)a1h_vsub,
             (int)e3_done, (int)a1e_nbeg, (int)a1e_nend, (int)a1e_nkill, (int)a1e_fail);
    a1a_put(b);
    if ((x5a1_wt == 1795u || x5a1_wt == 1799u) && a1a_non <= 6u) a1a_put(a1a_tb);   /* CZ4: + Full */
    if (x5a1_wt == 1795u || x5a1_wt == 1799u) NotifyBox(2500, cz10_b ? "3.5K test B: RD after slurp" : "3.5K test A: RD as before");   /* CZ10 */   /* CZ1: geometrie brany (RAW/ch4/okno/pady/STOP) i pri uspechu — 3.5K dosud nemerena [O] */
    if (x5a1_wt == 1636u && a1t_ab) NotifyBox(3000, a1t_mode ? "a1T: copy EARLY (B)" : "a1T: copy LATE (A)");   /* FX173: rezim pro usera (ABAB) */
    if (x5a1_wt == 1639u && o4_ckab) NotifyBox(3000, o4_ck ? "Full24 test: copy EARLY (B)" : "Full24 test: copy LATE (A)");   /* FX189: jen v testu */   /* FX188 ABAB (RAW2 stav v logu) */
}
static void o4_log(void);   /* FX188 */
static void o4_evlog(uint32_t i)   /* FX190: 1 radek na vadny snimek (z rl_task, a1a_put = fio_ok, ne REC, ne po vypinaci) */
{
    static char b[420]; const o4ev_t *e = &o4_ev[i];
    snprintf(b, sizeof(b), "t=%d FX190 vadny snimek #%d (sn %d): od e2_hook %d us | RD start %d us po e2_hook (-1 = nezacal) | RD stav %x ukazatel %x zdroj %x | ch13 %x ch14 %x | e11 timeout celkem %d | HP navrat %x | slurpu %d | kopie bezi %d | rewindu %d\n",
             (int)e->t, (int)i + 1, (int)e->fr, (int)e->age, e->st == 0xFFFFFFFFu ? -1 : (int)e->st, (unsigned)e->rds, (unsigned)e->rdp, (unsigned)e->src, (unsigned)e->c13, (unsigned)e->c14,
             (int)e->to, (unsigned)e->hpr, (int)e->sl, (int)e->cpb, (int)e->rw);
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
    if (x5a1_wt == 1795u || x5a1_wt == 1799u) {   /* CZ3: kde ch4 skoncil (FX203: V1 „jiny“ ve vsech snimcich 3.5K) — je RAW cely? */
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
        a1a_put(c3); }
    if (ph0_on) {   static char c4[400];   /* FX185 PH0: zmenene bloky (256 KB) oblasti FIRE poolu A 0x4B600000 / B 0x50700000 podle kategorie (maska b0..31, b32..61; pocet porovnani) */
        snprintf(c4, sizeof(c4), "t=%d FX185 PH0 A: O4 %x %x a1 %x %x zive %x %x jinak %x %x | B: O4 %x %x a1 %x %x zive %x %x jinak %x %x | porovnani O4 %d a1 %d zive %d jinak %d\n",
                 (int)get_ms_clock(), (unsigned)ph0_m[0][0][0], (unsigned)ph0_m[0][0][1], (unsigned)ph0_m[0][1][0], (unsigned)ph0_m[0][1][1], (unsigned)ph0_m[0][2][0], (unsigned)ph0_m[0][2][1],
                 (unsigned)ph0_m[0][3][0], (unsigned)ph0_m[0][3][1], (unsigned)ph0_m[1][0][0], (unsigned)ph0_m[1][0][1], (unsigned)ph0_m[1][1][0], (unsigned)ph0_m[1][1][1], (unsigned)ph0_m[1][2][0],
                 (unsigned)ph0_m[1][2][1], (unsigned)ph0_m[1][3][0], (unsigned)ph0_m[1][3][1], (int)ph0_nc[0], (int)ph0_nc[1], (int)ph0_nc[2], (int)ph0_nc[3]);
        a1a_put(c4); }
}
/* FX172: 1× za zapnuti (paka a1t_dump) po 10 s a1T vypis bufferu vystupu, do ktereho se prave nepise (DEVA/DEVB + 0x2000, 3264×608 UYVY = 3,97 MB) ⇒ sev/zarovnani pulek
 * (uyvy2png 3264 608). Z rl_task pres fio_create (fio_ok + DBG_LOG): ne za REC, ne po vypinaci. Zapis trva ~0,1–0,3 s (behem nej nekolik snimku ⇒ statickou scenu). */
static void a1t_dump_file(void)
{
    uint32_t po = x5_cur_po & 1u, src = (po ? DEVA_BASE_X5 : DEVB_BASE_X5) + 0x2000u;
    FILE *f = fio_create("ML/LOGS/A1T3264.YUV"); if (!f) return;
    FIO_WriteFile(f, (void *)src, 6528u * 608u); FIO_CloseFile(f); a1t_dumpn++;
}
/* FX174 (FX172 [M user] „pred prepnutim leva cast ziva, prava noise“): zive faze 1636 (start LV sezeni, nez naskoci a1) pise jen levou pulku ⇒ prava pulka obou vystupnich
 * bufferu (DEVA/DEVB + 0x2000 + 3264 B, 608 r. po 3264 B, rozteč 6528) CERNA (UYVY Y 16, U/V 128). CPU zapis do necachovane pameti (~4 MB), z rl_task, jen v 1636 mimo a1. */
/* FX183 recon (FX182 [M user] „sediva cast stale“, LCD registry dle predikce): kde je seda cast — LCD okraje mimo 660×372, nebo uz vystup developu v a1?
 * Z rl_task (automat a1, A1A_ON), 1× za zapnuti; fio_create = fio_ok + DBG_LOG; ne za REC, ne po vypinaci. ~5,6 MB, zapis ~0,5 s (staticka scena). */
static void h1d_wr(const char *nm, uint32_t a, uint32_t n)
{
    FILE *g = fio_create(nm); if (!g) return;
    FIO_WriteFile(g, (void *)((a & 0x1FFFFFFFu) | 0x40000000u), n); FIO_CloseFile(g);
}
static void h1d_dump(void)
{
    static char t[300];
    if (!fio_ok() || RECORDING || fx_pwr_ev) return;
    struct vram_info *v = get_yuv422_vram(); uint32_t w = v ? (uint32_t)v->width : 0u, pi = v ? (uint32_t)v->pitch : 0u, h = v ? (uint32_t)v->height : 0u;
    uint32_t p = MEM(0x24758u), a = (p >= 0x1000u && p < 0x20000000u && !(p & 3u)) ? (MEM(p + 4u) & 0x1FFFFFFFu) : 0u, vr = v ? (uint32_t)v->vram : 0u;
    const uint32_t a08 = MEM(0xC0F04A08u), a10 = MEM(0xC0F04A10u), e0 = e3_done;
    if (a >= 0x00100000u && w && pi >= 2u * w && h && h <= 1200u) h1d_wr("ML/LOGS/H1D_LCD.422", a, pi * h);
    h1d_wr("ML/LOGS/H1D_DEVA.YUV", 0x4EE00000u, 4064u * 400u);
    h1d_wr("ML/LOGS/H1D_DEVB.YUV", 0x54000000u, 4064u * 400u);
    h1d_wr("ML/LOGS/H1D_BLK.YUV", A1T_BLK, 4064u * 400u);
    snprintf(t, sizeof(t), "FX183 Half dump: LCD %x (vram %x %dx%d pitch %d, 24758 %x) | 04A08 %x 04A10 %x po zapisu %x | snimku %d..%d | cerny %d naplneni %d zahozeni %d\n",
             (unsigned)a, (unsigned)vr, (int)w, (int)h, (int)pi, (unsigned)p, (unsigned)a08, (unsigned)a10, (unsigned)MEM(0xC0F04A08u), (int)e0, (int)e3_done,
             (int)a1t_nblk, (int)a1t_nfill, (int)a1t_ninv);
    a1a_put(t);
}
static void a1t_fill_blk(void)   /* FX175: cerny snimek pro LCD v zive fazi (UYVY Y 16, U/V 128), ~4 MB necachovane, z rl_task; v 3.3K oblast nikdo jiny nepouziva */
{
    volatile uint32_t *p = (volatile uint32_t *)(a1t_blk_kind ? (DEVA_BASE_X5 + 0x2000u) : A1T_BLK);   /* FX191: 2K vlastni misto */
    for (uint32_t k = 0; k < (a1t_blk_kind ? 0x488000u : A1T_BLK_SZ) / 4u; k++) p[k] = 0x00000000u;
    a1t_nfill++;
}
static void a1t_clear_r(void)   /* prava pulka vystupu (zive faze pise jen levou): 1636/1639 3264 B × 608 r. rozteč 6528 (drive napevno), CZ3 1799 3584 B × 576 r. rozteč 7168 */
{
    const x5w_t *e = x5w_find(x5_wm); if (!e || e->wp < 2u * e->wd) return;
    const uint32_t hw = e->wd * 2u, pb = e->wp * 2u, nr = (e->at == 2u) ? (uint32_t)o4p_of(e->w)->h : e->h - 16u;
    if (nr * pb + 0x2000u > 0x880000u) return;
    for (uint32_t b = 0; b < 2u; b++) {
        volatile uint32_t *p = (volatile uint32_t *)((b ? DEVB_BASE_X5 : DEVA_BASE_X5) + 0x2000u + hw);
        for (uint32_t r = 0; r < nr; r++, p += pb / 4u)
            for (uint32_t k = 0; k < hw / 4u; k++) p[k] = 0x00000000u;
    }
    a1t_nclr++;
}
/* FX171 F10 (memory research_2026_10_15_x10_pink/SYNTEZA.md): kontrola okna IN-A v x10 presetu „3.3K full“ — 1 radek BOOTFIX za x10 sezeni po 2 s klidu:
 * stin 383D4/DC (readback zapisu crop_rec) + citace haku za okno (wn10 = haky s potlacenou sadou, edo = vsechny haky 33K; predikce wn10 == edo > 0). Jen cteni. */
static uint32_t f10_t = 0, f10_done = 0, f10_n = 0, f10_w0 = 0, f10_e0 = 0;
static void f10_tick(uint32_t now)
{
    if (!(lv && !LV_PAUSED && lv_dispsize == 10 && !RECORDING && !gui_menu_shown() && is_movie_mode() && x5_full(x5_act()))) { f10_t = 0; f10_done = 0; return; }
    const uint32_t w = &crop_x5_wn10 ? (uint32_t)crop_x5_wn10 : 0u, e = &crop_edo_n1 ? (uint32_t)crop_edo_n1 : 0u;
    if (f10_done) return;
    if (!f10_t) { f10_t = now | 1u; f10_w0 = w; f10_e0 = e; return; }
    if (now - f10_t < 2000u) return;
    f10_done = 1; f10_n++;
    static char b[280];
    snprintf(b, sizeof(b), "t=%d FX171 F10 x10 #%d: 383D4 %x 383DC %x (X5C1 822a8129/85428254, sada 1635 822a800e/84a281b1) | crop_f10 %d | haky za %d ms: wn10 %d edo %d\n",
             (int)now, (int)f10_n, (unsigned)shamem_read(0xC0F383D4u), (unsigned)shamem_read(0xC0F383DCu), &crop_f10 ? crop_f10 : -1, (int)(now - f10_t), (int)(w - f10_w0), (int)(e - f10_e0));
    a1a_put(b);
}
/* FX185: 1× za zapnuti (paka o4_dump) po 10 s a1 v 1639 — buffer, do ktereho develop prave nepise: 6528 × 1264 B UYVY (radky 0..607 = L + kopie R, 608..655 okraje, 656..1263 = R blok;
 * uyvy2png 3264 1264) ⇒ sev, spoj bloku, kopie. Z rl_task pres fio_create (fio_ok + DBG_LOG); ne za REC, ne po vypinaci; ~8,3 MB (staticka scena). */
static void o4_dump_file(void)
{
    if (!fio_ok() || RECORDING || fx_pwr_ev) return;
    uint32_t po = x5_cur_po & 1u, src = (po ? DEVA_BASE_X5 : DEVB_BASE_X5) + 0x2000u;
    FILE *f = fio_create("ML/LOGS/O4BUF.YUV"); if (!f) return;
    FIO_WriteFile(f, (void *)src, 6528u * 1264u); FIO_CloseFile(f); o4_dumpn++;
}
/* CZ3 (17.10., user FX203: „mozaika noise v 3.5K“): 1× za zapnuti na sadu 3.5K (1795 Fast / 1799 Full) po 10 s a1 vypis zobrazovaneho LV bufferu 720 × 480 UYVY
 * (get_yuv422_vram, jako M0 X5LCD) ⇒ ML/LOGS/CZLCD1795.YUV / CZLCD1799.YUV (691 kB) — offline: mozaika = G8 (jen Fast) nebo zdroj RAW (i Full). Z rl_task, fio_ok, ne REC, ne po vypinaci. */
static inline uint32_t cz_bit(uint32_t w, uint32_t hv) { return (w == 1635u) ? 0x200u : (w == 1639u) ? 0x400u : 1u << ((w == 1799u ? 4u : 0u) + (hv & 3u)); }   /* CZ5: 0x100 = HIV */
static void cz_lcd_dump(uint32_t w, uint32_t hv)   /* CZ4: FX204 nic nezapsal — vram je kesovana adresa (< 0x40000000) ⇒ jako e7_vsave: zapis v->vram primo (DMA cte RAM) */
{
    if (!fio_ok() || RECORDING || fx_pwr_ev) return;
    struct vram_info *v = get_yuv422_vram(); uint32_t a = v ? (uint32_t)v->vram : 0u, sz = v ? (uint32_t)v->pitch * (uint32_t)v->height : 0u;
    char fn[40];
    if (a >= 0x00100000u && a < 0x60000000u && sz && sz <= 1440u * 480u) {
        snprintf(fn, sizeof(fn), "ML/LOGS/CZLCD%d_%d.YUV", (int)w, (int)hv);
        FILE *f = fio_create(fn); if (f) { FIO_WriteFile(f, (void *)a, sz); FIO_CloseFile(f); cz_dumpn++; }
    }
    uint32_t rb = x5a1_rawb & 0x1FFFFFFFu, rp = (int)raw_info.pitch > 0 ? (uint32_t)raw_info.pitch : 6552u;   /* RAW1 (Canon) — pas 64 r. od r. 800 (14b; CZ5: rozteč dle rezimu, 3.3K 5992) */
    if (rb >= 0x00100000u && rp <= 8000u && rb + 864u * rp < 0x1F000000u) {
        snprintf(fn, sizeof(fn), "ML/LOGS/CZRAW%d_%d.BIN", (int)w, (int)hv);
        FILE *f = fio_create(fn); if (f) { FIO_WriteFile(f, (void *)((rb + 800u * rp) | 0x40000000u), 64u * rp); FIO_CloseFile(f); cz_dumpn++; }
    }
    uint32_t sa = a1h_src & 0x1FFFFFFFu;   /* V-tabulka HIV Canonu (1380 × 8 B + 8) 1× */
    if (!(cz_dumped & 0x100u) && sa >= 0x00100000u && sa + A1H_N0 * 8u + 8u < 0x1F000000u) {
        cz_dumped |= 0x100u;
        FILE *f = fio_create("ML/LOGS/CZHIV.BIN"); if (f) { FIO_WriteFile(f, (void *)(sa | 0x40000000u), A1H_N0 * 8u + 8u); FIO_CloseFile(f); cz_dumpn++; }
    }
}
/* FX185 PH0 (O4 PLAN §3/§6, pasivne, jen cteni RAM): je oblast FIRE poolu A 0x4B600000..0x4C580000 / B 0x50700000..0x51680000 (2 × 15,5 MB) v 3.3K LV nepouzivana? (RAW2 11,4 MB,
 * cerny snimek K5). Po 2 s z rl_task (v 3.3K, LV bezi, ne REC): 62 bloku × 256 KB, hash 256 slov po 1 KB (necachovane, ~32k cteni); zmena bloku se pripise kategorii jen kdyz
 * oba vzorky ve stejne: 0 a1 O4 (1639), 1 a1 jine sady, 2 x5 zive, 3 jinak (ML/Canon menu, x10, prechody). */
static void ph0_tick(uint32_t now)
{
    if (!ph0_on || RECORDING || !lv || LV_PAUSED || !(&crop_preset_index && crop_preset_index == 3)) { ph0_have = 0; return; }
    if (ph0_t && now - ph0_t < 2000u) return;
    ph0_t = now | 1u;
    const uint32_t c = (a1a_st == A1A_ON && x5a1_wt == 1639u) ? 0u : (a1a_st == A1A_ON) ? 1u : (lv_dispsize == 5 && !gui_menu_shown()) ? 2u : 3u, same = (ph0_have && c == ph0_cat) ? 1u : 0u;
    for (uint32_t r = 0; r < 2u; r++)
        for (uint32_t b = 0; b < PH0_NB; b++) {
            volatile uint32_t *p = (volatile uint32_t *)((r ? 0x50700000u : 0x4B600000u) + b * 0x40000u); uint32_t h = 0x811C9DC5u;
            for (uint32_t k = 0; k < 256u; k++) h = (h ^ p[k * 256u]) * 0x01000193u;
            if (same && h != ph0_h[r][b]) ph0_m[r][c][b >> 5] |= 1u << (b & 31u);
            ph0_h[r][b] = h;
        }
    if (same) ph0_nc[c]++;
    ph0_cat = c; ph0_have = 1;
}
/* ═══ R0 (17.10.2026) — REC 1x1 POVOLEN s pasivnim merenim (research_2026_10_16_1x1_rec §1/§6, release PLAN R0A + R0) ═══
 * Povoleno jen: sady s bezpecnym zivym oknem 1635 (Fast) / 1637 (Half) v presetech se ctenim 3.3K a 3.5K Centre (nativ CENTER_Z, bez a1);
 * Full 1639 (zive okno y1 44 = SMO FIFO), 3.5K Fast/Full, 2K a zoom dal blokovane. Jen CF nebo spanning CF+SD (user 17.10.), nikdy jen SD — pravidlo 3.
 * PREPARING (raw_rec_task, smi cekat): a1 dolu PRED raw_update_params mlv_lite (cerna z OB s odbockou 0x10, P/H zpet; cekani ≤ 1,5 s), drzet dole do STOPPED;
 * lvfix po celou dobu nic nezapisuje (fio_ok). Za REC pasivne STOP x5 (ch4) + slurp (sw_stop_wait / slr_hook), T_c z mlv_lite; 1 radek do BOOTFIX ~3 s po klipu. */
static volatile uint32_t r0_tprep = 0, r0_wait = 0, r0_was = 0, r0_npre = 0, r0_nto = 0, r0_tstopped = 0, r0_logp = 0, r0_trec = 0, r0_nhto = 0, r0_mode = 0;
static volatile uint32_t r0_nok = 0, r0_nno = 0, r0_nlog = 0, r0_tcm = 0;
int lvfix_a1_active(void) { return x5a1_on ? 1 : 0; }   /* mlv_lite: mereni pomeru v menu ne soubezne s RD a1 (read conn 1 = lossless TTL) */
static const char *r0_rec_no(void)   /* NULL = REC v 1x1 povolen; jinak hlaska (UI anglicky) */
{
    if (!r0_en) return "1x1: REC not available yet";
    const uint32_t a = x5_act();
    const int c35 = (a == 0u && &crop_preset_index && crop_preset_index == 5 && lv_dispsize == 5) ? 1 : 0;   /* 3.5K Centre */
    if (a != 1635u && a != 1637u && !c35 && !(r5_on && a == 1639u)) return "1x1 REC test: Preview Fast, Half or Full (3.5K: Centre)";   /* FX232: + Full 1639 (R5) */
    if (!mlvl_rec_cf()) return "1x1 REC test: needs CF card (RAW video: Preferred card OFF/CF)";
    return 0;
}
static void r0_rec_cbr(uint32_t ev, void *ctx, void *hdr)   /* MLV_REC_EVENT_PREPARING (1<<7) / STOPPED (1<<3) */
{
    (void)ctx; (void)hdr;
    if (fx_pwr_ev) return;   /* pravidlo 1 */
    if ((ev & (1u << 7)) && &crop_cm_norec && crop_cm_norec) {   /* jen 1x1 (1x3 / 3x3 beze zmeny) */
        uint32_t t0 = (uint32_t)get_ms_clock();
        r0_n = 0; r0_run = 0; r0_inv = 0; r0_rmin = 0xFFFFFFFFu; r0_rmax = 0; r0_b[0] = r0_b[1] = r0_b[2] = r0_b[3] = 0; r0_tstop = 0;
        r0_sln = 0; r0_slmin = 0xFFFFFFFFu; r0_slmax = 0; r0_sllate = 0; r0_slb = 0;
        r4b_arm = 0; r4b_give = 0; r4b_hpbad = 0; r4b_n = 0; r4b_sum = 0; r4b_max = 0; r4b_to = 0; r4b_nw = 0; r4b_pend = 0; r4b_wait = 0;   /* R4b1 */
        r0_mode = x5_act() | ((&crop_preset_index ? (uint32_t)crop_preset_index : 99u) << 16);
        r0_was = (a1a_st == A1A_ON || a1a_st == A1A_STOP) ? 1u : 0u;
        const uint32_t keep = (r5_on && a1a_st == A1A_ON && x5a1_wt == 1639u && x5_act() == 1639u && o4_cur == 1u && x5a1_on) ? 1u : 0u;   /* FX232 R5: O4 bezi dal */
        r5_dl = 0; r5_tc = 0; r5_rmstops = 0; r5_res = 0; r5_eng = 0; r5_rdgive = 0; r5_dlgive = 0; r5_srcn = 0; r5_srcno = 0; r5_ch4 = 0; r5_v1 = 0; r5_twait = 0; r5cp_n = 0; r5cp_busy = 0;
        if (keep) { r2_act = 0; r2_ok = 0; r5_done = 0; r5_slr = 0; r5_rm = 1u; if (&crop_x5_a1rec) crop_x5_a1rec = 1; r5_keep = 1u; }   /* RAW strana do REC rezimu od dalsiho STOP (synchronne) */
        r0_hold = 1u; r0_tprep = t0 | 1u; r0_trec = 0; r0_npre++;
        /* min. 150 ms (> 1 tik rl_task): a1a_begin rozpracovany v rl_task by jinak nastavil ON az po nasem testu; pak cekat na STOP (duvod 8192 → hak → a1a_end) */
        if (keep) {   /* FX232: cekat (raw_rec_task smi), az 3 STOPy a1 probehnou v REC rezimu (P/H vracene, odbocka nativ) ⇒ raw detect mlv_lite vidi nativni RAW */
            while (r5_rmstops < 3u && (uint32_t)get_ms_clock() - t0 < 700u && !fx_pwr_ev && x5a1_on) msleep(20);
            r0_wait = (uint32_t)get_ms_clock() - t0;
            if (r5_rmstops < 3u) r5_twait++;
        } else {
        while (((a1a_st == A1A_ON || a1a_st == A1A_STOP) || (uint32_t)get_ms_clock() - t0 < 150u) && (uint32_t)get_ms_clock() - t0 < 1500u && !fx_pwr_ev) msleep(20);
        r0_wait = (uint32_t)get_ms_clock() - t0;
        if (a1a_st == A1A_ON || a1a_st == A1A_STOP) r0_nto++;   /* nedobehl ⇒ klip jede dal, automat a1 zabije duvodem 128 jako FX213 */
        }
    }
    if ((ev & (1u << 3)) && r0_hold) { r0_hold = 0; r0_tstopped = (uint32_t)get_ms_clock() | 1u; r0_logp = 1u; r5_rm = 0; }   /* FX232: RAW strana zpet (r5_keep az po !RECORDING v r0_tick) */
}
static int rr_busy(uint32_t now);
static void r0_tc_copy(uint32_t *t) { for (int q = 0; q < 16; q++) t[q] = (&mlvl_tc[0] != 0) ? mlvl_tc[q] : 0u; }
static void r0_log(uint32_t now)   /* 1 radek po klipu 1x1 (rl_task, mimo REC a po STOPPED, fio_ok) */
{
    static char b[720]; uint32_t t[16]; r0_tc_copy(t);
    const uint32_t tn = t[4];
    int n = snprintf(b, sizeof(b), "t=%d R0 REC 1x1 %s: klip %d | x5_act %d preset %d | zaznam %dx%d | a1 pred REC %d cekani %d ms nedobehl %d | STOP x5 %d ch4 bezi %d inv %d radky %d..%d (RAW %d) plny %d / -3..31 %d / -32..255 %d / horsi %d",
                     (int)now, LVFIX_BUILD, (int)r0_npre, (int)(r0_mode & 0xFFFFu), (int)(r0_mode >> 16), &mlvl_rx ? mlvl_rx : -1, &mlvl_ry ? mlvl_ry : -1,
                     (int)r0_was, (int)r0_wait, (int)r0_nto, (int)r0_n, (int)r0_run, (int)r0_inv, r0_rmin == 0xFFFFFFFFu ? -1 : (int)r0_rmin, (int)r0_rmax, (int)raw_info.height,
                     (int)r0_b[0], (int)r0_b[1], (int)r0_b[2], (int)r0_b[3]);
    if (n > (int)sizeof(b) - 1) n = (int)sizeof(b) - 1;
    n += snprintf(b + n, sizeof(b) - n, " | slurp po STOP n %d %d..%d us pozde %d ch4 bezi %d | T_c klip n %d prum %d min %d max %d nad 41,7 ms %d | prum %d kB | snimku %d buffer_full %d chyb %d | T_c menu n %d posl %d min %d max %d vynech a1 %d | hold to %d | R4b1 v2 fiktivni RD: arm %d give %d hpbad %d | komprese cekala n %d prum %d max %d us bez cekani %d termin %d\n",
                  (int)r0_sln, r0_slmin == 0xFFFFFFFFu ? -1 : (int)r0_slmin, (int)r0_slmax, (int)r0_sllate, (int)r0_slb,
                  (int)tn, tn ? (int)(t[5] / tn) : 0, (int)t[6], (int)t[7], (int)t[8], tn ? (int)(t[9] / tn) : 0, (int)t[11], (int)t[12], (int)t[14],
                  (int)t[0], (int)t[1], (int)t[2], (int)t[3], (int)t[10], (int)r0_nhto,
                  (int)r4b_arm, (int)r4b_give, (int)r4b_hpbad, (int)r4b_n, r4b_n ? (int)(r4b_sum / r4b_n) : 0, (int)r4b_max, (int)r4b_nw, (int)r4b_to);
    if (n > (int)sizeof(b) - 1) n = (int)sizeof(b) - 1;
    FILE *f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT"); if (!f) return;
    r0_nlog++; FIO_WriteFile(f, b, (size_t)n); FIO_CloseFile(f);
    {   static char c[640]; uint32_t a[16]; for (int q = 0; q < 16; q++) a[q] = (&mlvl_a38[0] != 0) ? mlvl_a38[q] : 0u;   /* FX232: R5 + R5-0 (1. neshoda VIDF) */
        int m = snprintf(c, sizeof(c), "  R5 O4 za REC: on %d keep pri PREPARING %d | engio za REC %d | REC rezim STOPu %d cekani %d ms (to %d) | T_c odhad %d us termin STOP+%d us | rezervace %d, komprese pustena RD %d / terminem %d | zdroj RD cil slurpu %d bez %d | ch4 bezel pri RD (bez abortu) %d V1 %d | kopie 0x1D/0x21 %d busy %d zamek %d | A3803 neshod %d: slot %d ptr %x size %d st %d fn %d hdr fn %d bs %d fc %d t %d | sous %x %d / %x %d | fs %x %x\n",
                     (int)r5_on, (int)(r5_res ? 1 : 0), (int)r5_eng, (int)r5_rmstops, (int)r0_wait, (int)r5_twait, (int)r5_tc, (int)r5_dl, (int)r5_res, (int)r5_rdgive, (int)r5_dlgive, (int)r5_srcn, (int)r5_srcno,
                     (int)r5_ch4, (int)r5_v1, (int)r5cp_n, (int)r5cp_busy, (int)r5cp_lkfail,
                     (int)a[0], (int)a[1], (unsigned)a[2], (int)a[3], (int)a[4], (int)a[5], (int)a[6], (int)a[7], (int)a[8], (int)a[9], (unsigned)a[10], (int)a[11], (unsigned)a[12], (int)a[13], (unsigned)a[14], (unsigned)a[15]);
        if (m > (int)sizeof(c) - 1) m = (int)sizeof(c) - 1;
        f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT"); if (f) { FIO_WriteFile(f, c, (size_t)m); FIO_CloseFile(f); } }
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
static void r0_tick(uint32_t now)   /* rl_task 10×/s (a1a_tick) */
{
    if (RECORDING) r0_trec = now | 1u;
    if (r5_keep && !r0_hold && !RECORDING) { r5_keep = 0; r5_rm = 0; if (&crop_x5_a1rec) crop_x5_a1rec = 0; }   /* FX232: konec klipu */
    if (r0_hold && !RECORDING) {   /* pojistka: STOPPED neprisel ⇒ 20 s bez REC uvolnit */
        uint32_t tl = (r0_trec && (int32_t)(r0_trec - r0_tprep) > 0) ? r0_trec : r0_tprep;
        if (now - tl > 20000u) { r0_hold = 0; r0_nhto++; r0_tstopped = now | 1u; r0_logp = 1u; r5_rm = 0; }
    }
    if (r0_nlog >= 30u || r0_hold || RECORDING) return;
    if (r0_logp && now - r0_tstopped >= 3000u && !rr_busy(now)) { r0_logp = 0; r0_log(now); return; }
    if (&mlvl_tc[0] != 0 && mlvl_tc[0] != r0_tcm && !gui_menu_shown() && lv && !LV_PAUSED && &crop_cm_norec && crop_cm_norec) { r0_tcm = mlvl_tc[0]; r0_log_menu(now); }
}
static void a1a_tick(uint32_t now)
{
    if (fx_pwr_ev) return;   /* pravidlo 1 (rl_task od vypinace stejne spi; fx_pwr_hook uz vratil smerovani) */
    r0_tick(now);   /* R0 */
    f10_tick(now);   /* FX171 */
    ph0_tick(now);   /* FX185 */
    {   static uint32_t clr_on = 0;   /* FX174: 1× za LV sezeni v 1636 (nabezna hrana), jen kdyz a1 nebezi */
        const uint32_t on = (lv && !LV_PAUSED && lv_dispsize == 5 && !RECORDING && (x5_wm == 1636u || x5_o4(x5_wm))) ? 1u : 0u;   /* FX185: + O4 (zive faze pise jen levou pulku); CZ3: + 1799 */
        if (on && !clr_on && a1a_st != A1A_ON && a1a_st != A1A_STOP) a1t_clear_r();
        clr_on = on; }
    {   const uint32_t full = x5_full(x5_wm), lvrun = (lv && !LV_PAUSED) ? 1u : 0u;   /* FX175 klik a nacist */
        /* FX176: oblast DEVA patri nam jen za behu LV — mimo LV ji Canon pouziva (FX175 [M user]: po Canon MENU zelena = prepsany cerny snimek) ⇒ pri lv 0 / pauze
         * cerny snimek zahodit a NEPSAT; jiny rezim (1x3 FIRE) ji taky prepisuje ⇒ znovu naplnit az za behu LV v 3.3K. */
        const uint32_t in33 = (&crop_preset_index && (crop_preset_index == 3 || (crop_preset_index == 5 && x5_wm == 1795u && x5_iw == 1795u))) ? 1u : 0u; (void)full;   /* FX179: platny v celem 3.3K (i nativ / zoom — DEVA nepouzivaji); CZ3: 3.5K jen pri sade Fast 1795 A po initu LV s ni (x5_iw; revize: mezistav crop_x5_w = 1795 pred pauzou = jeste nativ Centre) (CZ0 [M FX203]: DEVA/BLK v Fast nezive, RAW 0x0D31A000..0x0DE494D0 bez prekryvu; Centre nezmereno ⇒ tam ne) */
        if (!in33 || !lvrun) { if (a1t_blk_ok) a1t_ninv++; a1t_blk_ok = 0; }
        else if (x5_o4(x5_wm)) { if (a1t_blk_ok) a1t_ninv++; a1t_blk_ok = 0; }   /* FX185: vystup O4 (DEV r. 744+) prepisuje cerny snimek DEVA + 0x4A4000 ⇒ v 1639 bez cerneho startu */
        else if (a1t_blk_ok && a1t_blk_kind != (x5_wm == 1641u ? 1u : 0u)) { a1t_ninv++; a1t_blk_ok = 0; }   /* FX191: jiny druh cerneho ⇒ znovu naplnit */
        else if (!a1t_blk_ok && a1t_blank) { a1t_blk_kind = (x5_wm == 1641u) ? 1u : 0u; a1t_fill_blk(); a1t_blk_ok = 1; }
        {   static uint32_t on5p = 2u;   /* FX181: 2 = neznamy (1. tik) — pri startu fotaku prvni tik prijde az v zive fazi x5 [M FX180 „cerny start 0“] */
            const uint32_t on5 = (lv && !LV_PAUSED && lv_dispsize == 5) ? 1u : 0u;   /* FX225: bez !RECORDING — za REC se okno cerneho startu NEobnovuje (FX214 [M] cerno po cely klip) */
            if (!on5 || on5p != 1u) a1t_blk_until = now + 8000u;   /* okno 8 s od zacatku x5 zive faze (i 1. tik uvnitr ni) */
            on5p = on5; }
        a1t_full_ok = (a1a_st == A1A_ON && e3_done >= 2u) ? 1u : 0u;
        if (a1t_zb) {   /* FX179: konec cerna 200 ms po dokonceni prechodu v crop_rec (nebo pojistka 2,5 s) */
            const int dn = &crop_zm_done ? crop_zm_done : 0;
            if ((dn && (int32_t)((uint32_t)dn - a1t_zb_t0) >= 0 && (int32_t)(now - (uint32_t)dn) >= 200) || now - a1t_zb_t0 > 2500u) { a1t_zb = 0; a1t_nzb++; }
        } }
    if (a1a_lst && now - a1a_lst >= 200u && !r0_hold) { a1a_lst = 0; a1a_log_stop(); }   /* R0: za klipu 1x1 az po STOPPED */
    const uint32_t lvok = (lv && !LV_PAUSED && lv_dispsize == 5 && (!RECORDING || r5_keep)) ? 1u : 0u;   /* FX232: s R5 a1 i za REC */
    const uint32_t mode = (a1a_en && is_movie_mode() && x5_full(x5_act())) ? 1u : 0u;
    const uint32_t hold = (&crop_a1_hold && crop_a1_hold) ? 1u : 0u;
    if (a1a_st == A1A_ON || a1a_st == A1A_STOP) {
        if (e2_state == 3u && !e3_left) {   /* hak dobehl (e2_finish: smerovani + okno zpet) ⇒ uklid z ulohy */
            if (!a1a_why) {   /* FX171: stop z klavesy (lvfix_keypress → a1e_stop_req) hak dokoncil driv, nez tick videl kreq (FX170 „duvod 0“) ⇒ duvod + cas pozadavku dopocitat */
                a1a_why = (gui_menu_shown() ? 1u : 0u) | (hold ? 2u : 0u) | (a1a_kreq ? 4u : 0u) | (!mode ? 8u : 0u) | (x5at_busy ? 16u : 0u) | (ps.on ? 32u : 0u);
                if (!a1a_why) a1a_why = 1024u;
                if (a1a_kreq && a1a_tk) a1a_tsr = a1a_tk;
                a1a_kreq = 0; a1a_tk = 0;
            }
            a1a_end(now, 0u); return;
        }
        uint32_t k = !lvok ? (RECORDING ? 128u : 64u) : (a1a_st == A1A_STOP && now - a1a_tsr > 500u) ? 256u : (a1a_st == A1A_ON && !e3_done && now - a1a_t0 > 4000u) ? 512u : 0u;
        if (k) {
            a1a_why |= k;
            if (!lvok) { api_hw_fast_stop(); a1e_nkill++; } else a1e_kill();   /* LV mizi ⇒ jen zapisy registru (PL31); LV bezi ⇒ ser_emergency (+ abort RD) */
            a1a_end(now, 1u); return;
        }
        if (a1a_st == A1A_ON) {
            r4a_tick(now);   /* R4a */
            c1_tick(now);    /* C1 */
            a0_tick(now);    /* A0 */
            o4l_tick(now);   /* FX229 O4L */
            if (!a1a_tf && e3_done) a1a_tf = now;
            uint32_t w = ((gui_menu_shown() && !(&crop_menu_run && crop_menu_run)) ? 1u : 0u) | (hold ? 2u : 0u) | (a1a_kreq ? 4u : 0u) | (!mode ? 8u : 0u) | (x5at_busy ? 16u : 0u) | (ps.on ? 32u : 0u)
                       | ((x5_o4(x5a1_wt) && o4_cur == 1u && o4_unf >= 24u) ? 2048u : 0u)   /* FX185: R1 RD 24× nedojel (DC1 D3 varovani) ⇒ STOP, dalsi sezeni jen R2 */
                       | (((x5a1_wt == 1795u || x5a1_wt == 1799u) && &crop_x5_hiv && (uint32_t)crop_x5_hiv != a1a_hv) ? 4096u : 0u)   /* CZ4: jina varianta testu ⇒ nove sezeni */
                       | ((r0_hold && !r5_keep) ? 8192u : 0u)   /* R0: PREPARING klipu ⇒ a1 dolu pred raw_update_params mlv_lite (FX232: s R5 ne) */
                       | (a0_swreq ? 16384u : 0u);   /* FX222 A0: konec 10 s sezeni A/B3 ⇒ restart v druhem rezimu */
            if (w & 2048u) o4_r1bad = 1u;
            if (w) { a1a_why = w; a1a_st = A1A_STOP; a1a_tsr = (a1a_kreq && a1a_tk) ? a1a_tk : now; a1a_kreq = 0; a1a_tk = 0; }
            else if (!a1a_logon && e3_done >= 24u) { a1a_logon = 1; a1a_log_on(now); }
            else if (!a1a_s8180n && e3_done >= 48u) { a1a_s8180 = (uint32_t)shamem_read(0xC0F08180u); a1a_s8180n = 1; }   /* CZ4: stav HIV v a1 (nativ 3.5K 0x80000000, 3.3K 1) */
            else if (a1t_dump && !a1t_dumped && x5a1_wt == 1636u && e3_done >= 240u && x5_cur_t <= 1u) { a1t_dumped = 1; a1t_dump_file(); }   /* FX172: 1× za zapnuti */
            else if (h1d_on && !h1d_done && x5a1_wt == 1637u && e3_done >= 240u) { h1d_done = 1; h1d_dump(); }   /* FX183 recon: 1× za zapnuti */
            else if (o4_dump && !o4_dumped && x5a1_wt == 1639u && e3_done >= 240u && x5_cur_t == 0u) { o4_dumped = 1; o4_dump_file(); }   /* FX185: 1× za zapnuti */
            else if (cz_dump && (x5a1_wt == 1795u || x5a1_wt == 1799u || x5a1_wt == 1635u || x5a1_wt == 1639u) && e3_done >= 240u && !(cz_dumped & cz_bit(x5a1_wt, a1a_hv))) { cz_dumped |= cz_bit(x5a1_wt, a1a_hv); cz_lcd_dump(x5a1_wt, a1a_hv); }   /* CZ3/CZ4: 1× na sadu a variantu; CZ5: + 3.3K reference */
            else if ((x5_o4(x5a1_wt) || x5a1_wt == 1641u) && !o4_midl && e3_done >= 720u) { o4_midl = 1; o4_log(); }   /* FX188: radky O4 po 30 s (i kdyz se vypne bez STOPu) */
            else if (o4_evp < o4_evn && o4_evp < 12u) { o4_evlog(o4_evp); o4_evp++; }   /* FX190: vadny snimek hned do logu */
        }
        if (a1a_st == A1A_STOP) a1e_stop_req();   /* opakovat (zavod s e3_left-- v haku) */
        return;
    }
    if (x5at_busy) { if (a1a_raw) { raw_lv_release(); a1a_raw = 0; } a1a_slw = 0; a1a_st = A1A_OFF; a1a_tc = 0; return; }   /* tester ma vlastni paky (slw_x5, RAW LV) */
    if (!mode) { if (a1a_st != A1A_OFF) a1a_off(); return; }
    if (a1a_st == A1A_OFF) {
        if (!a1a_raw) { raw_lv_request(); a1a_raw = 1; }   /* RAW v LV (ch4) = zdroj a1; uvolni a1a_off */
        slw_x5 = 1; slw_max = 0; a1a_slw = 1;   /* FX59 i v x5 (FX151; tester Z4–Z10; a1e_begin ho stejne nastavi) — v rezimu ho vlastni automat, a1a_off vrati 0 */
        a1a_st = A1A_WAIT; a1a_tc = 0; a1a_lvok = 0;
    }
    if (!lvok) { a1a_tc = 0; a1a_lvok = 0; a1a_nfail = 0; if (a1a_st == A1A_FAULT) a1a_st = A1A_WAIT; return; }
    if (!a1a_lvok) { a1a_lvok = 1; a1a_tlv = now; }
    if (a1a_st == A1A_FAULT) return;
    if ((gui_menu_shown() && !(&crop_menu_run && crop_menu_run)) || hold || a1a_kreq || ps.on || r0_hold) { a1a_kreq = 0; a1a_tk = 0; a1a_tc = 0; return; }   /* FX178: start i pod menu; R0: ne od PREPARING do STOPPED */
    if (!a1a_tc) { a1a_tc = now ? now : 1u; return; }
    if (now - a1a_tc < a1a_settle) return;
    a1a_begin(now);
}
/* 1 krok a1: zdroj = RAW v RAM pres HW cestu prehravace (TB), krok cteni step, r0 = posun zdroje v radcich RAW */
static void x5g_regs(const char *tag)   /* FX158: zisky prepro + IN-A (jen cteni stinu shamem_read; C0F37xxx MMIO cte 0) */
{
    static char t[480];
    static const uint32_t r[] = { 0xC0F37014u, 0xC0F08030u, 0xC0F08024u, 0xC0F08038u, 0xC0F37AE4u, 0xC0F37AF0u, 0xC0F37AFCu, 0xC0F37B08u, 0xC0F37AB8u,
                                  0xC0F08100u, 0xC0F08104u, 0xC0F08108u, 0xC0F0810Cu, 0xC0F08110u, 0xC0F08114u, 0xC0F3801Cu, 0xC0F3803Cu, 0xC0F38040u, 0xC0F38050u, 0xC0F38054u, 0xC0F3805Cu };
    uint32_t v[sizeof(r) / sizeof(r[0])];
    for (uint32_t i = 0; i < sizeof(r) / sizeof(r[0]); i++) v[i] = (uint32_t)shamem_read(r[i]);
    uint32_t g = (v[1] & 0xFFFFu) * 1000u / 4096u; if (v[2] & 0x100u) g *= 2u; g = g * (v[4] & 0xFFFFu) / 512u;
    int m = snprintf(t, sizeof(t), "  %s ZISK g_reg x1000 %d (08030 %x 08024 %x 37AE4 %x) | G1 %d zapisu %d | odbocka 37014 %x |", tag, (int)g, (unsigned)v[1], (unsigned)v[2], (unsigned)v[4],
                     (int)a1_g1, (int)a1g1_n, (unsigned)v[0]);
    for (uint32_t i = 0; i < sizeof(r) / sizeof(r[0]) && m < (int)sizeof(t) - 24; i++) m += snprintf(t + m, sizeof(t) - m, " %x:%x", (unsigned)(r[i] & 0xFFFFFu), (unsigned)v[i]);
    if (m < (int)sizeof(t) - 2) { t[m++] = '\n'; t[m] = 0; }
    x5at_put(t);
}
static int x5a1_run(int k, const char *tag, const char *nm, uint32_t step, int32_t r0, uint32_t fast, uint32_t v1, uint32_t kk, uint32_t l1, uint32_t g1, uint32_t g8)   /* FX154: fast; FX155: v1; FX156: kk = K; FX157: l1 = L1; FX158: g1 = odbocka 0x12; FX160: g8 = RD gather */
{
    static char t[640];
    { static char o[96]; snprintf(o, sizeof(o), "a1 z RAM %d (%d r.): G8 %d, G1 %d, krok %d", (int)x5a1_wt, (int)x5a1_dh(), (int)g8, (int)g1, (int)step); x5a1_osd(k, o); }   /* FX161 */
    x5_l1((int)l1);   /* FX157: paka L1 pred vsim ostatnim (plati do dalsiho kroku) */
    snprintf(t, sizeof(t), "KROK Z%d %s | a1_fast %d | a1_v1 %d | a1_k %d | L1 %d | G1 %d | G8 %d | sirka %d (wp %d dh %d) rdw %d 8024 %x tap %x P %x H %d L2 %d | x5_act %d | t %d ms | krok %d r0 %d (dy %d rtop %d) snimku %d\n", k, nm, (int)fast, (int)v1, (int)kk, x5_l1_get(), (int)g1, (int)g8, (int)x5a1_wt, (int)x5a1_wp(), (int)x5a1_dh(), (int)x5a1_rdw, (unsigned)a1_8024, (unsigned)a1_tap, (unsigned)a1_p, (int)a1_h, (int)a1_l2, (int)x5_act(), (int)get_ms_clock(), (int)step, (int)r0, (int)x5a1_dy, (int)x5a1_rtop, (int)x5a1_fr); x5at_put(t);   /* FX165: + H, L2, delka kroku */
    if (!x5a1_okg) { x5at_put("  a1: brana posledniho ziveho kroku NELZE - krok vynechan\n"); return -3; }
    if (!x5at_alive() || x5_act() != x5a1_wt || lv_dispsize != 5 || gui_menu_shown() || LV_PAUSED) { x5at_put("  a1: LV neni pripraveno (cilova sirka, x5, bez menu) - vynechano\n"); return -1; }   /* FX160 */
    a1s_reset(); a1q_n = 0; a1q_t = 0;   /* FX166 */
    int a1hk = -99;
    if (a1_lite || a1_sec) {   /* FX166: HEADERROR (ISR) hak PRED prepnutim okna P1 ⇒ zachyti zive snimky s oknem a1 i start a konec */
        x5he_n = 0; x5he_st = 0; x5he_or = 0; x5he_t0 = 0; x5he_t1 = 0; for (int bb = 0; bb < 5; bb++) x5he_bits[bb] = 0;
        a1hk = patch_hook_function(X5HE_ADDR, X5HE_ORIG, &x5he_hook, "lvfix: FX166 HEADERROR start");
    }
    if (x5_a1sw && a1_p1s) { static char f[120]; snprintf(f, sizeof(f), "  %s P1S: okno a1 y1 30 prepne hak STOP x5 spolu s e2_arm (zive y1 %d do te doby)\n", tag, (int)x5_hy1); x5at_put(f); }
    if (x5_a1sw && &crop_x5_a1win && !a1_p1s) {   /* FX168: crop_x5_a1win; FX163 P1: okno a1 nahore za behu (zivy LV ma do startu a1 ~6 snimku SMO FIFO jako FX161 — nevadi) */
        crop_x5_a1win = 1; msleep(250); x5_a1sw_n++;   /* FX168: drive crop_x5_hy1 = 0 */
        { static char f[160]; snprintf(f, sizeof(f), "  %s P1 okno: a1 y1 30 prepnuto za behu (zive y1 %d) | stin 383D4 %x 383DC %x\n", tag, (int)x5_hy1,
                                       (unsigned)shamem_read(0xC0F383D4u), (unsigned)shamem_read(0xC0F383DCu)); x5at_put(f); }
    }
    a1w_want = 1; a1p_seen = 0; a1p_sub = 0; a1p_rst = 0; a1p_bad = 0; a1tap_n = 0; a1h_reset();   /* FX164/FX165: citace za krok (PRED x5a1_on); FX154 OKNO vypsat */
    uint32_t tb0 = (uint32_t)get_ms_clock(), t0 = 0, ph = (a1_lite || a1_sec) ? 5u : 0u, wv = 0, a8set = 0, a8rb = 0, qa = 0; x5a_st q; memset(&q, 0, sizeof(q));   /* FX161: + paka 38024; FX166: lite/sec bez merici faze (ph 5) */
    int b = 0;
    {   a1e_cfg_t c; c.frames = x5a1_fr; c.step = step; c.r0 = r0; c.v1 = v1; c.g8 = g8; c.tap = a1_tap; c.p = a1_p; c.h = a1_h; c.p1s = a1_p1s;   /* FX167 I0: engine */
        int eb = a1e_begin(&c, t, sizeof(t), tag); x5at_put(t);
        if (eb == -2) { if (x5_a1sw && &crop_x5_a1win) crop_x5_a1win = 0; if (!a1hk && !fx_pwr_ev) unpatch_memory(X5HE_ADDR); return -2; }
        b = eb > 0 ? 1 : 0; }
    { static char f[200]; snprintf(f, sizeof(f), "  %s FX59 v a1: slw_x5 %d slw_on %d ps.on %d RECORDING %d x5_act %d | a1e beg %d end %d kill %d fail %d\n", tag, (int)slw_x5, slw_on, (int)ps.on, (int)RECORDING, (int)x5_act(),
                                   (int)a1e_nbeg, (int)a1e_nend, (int)a1e_nkill, (int)a1e_fail); x5at_put(f); }
    svx.crc0 = b ? ser_src_crc() : 0u;   /* tester: zdroj crc (drive v ser_var_begin) */
    if (b) {
        for (;;) {
            if (fx_pwr_ev) break;   /* hak vypinace uz udelal api_hw_fast_stop */
            uint32_t now = (uint32_t)get_ms_clock();
            if (a1e_poll(now)) break;   /* FX167 I0 */
            if (a1_8024 && !a8set && e3_done >= 1u && &crop_x5_8024) { crop_x5_8024 = (int)a1_8024; a8set = 1; }   /* FX161 B: az kdyz a1 bezi */
            if (a1_sec) { a1q_tick(now); if (a1q_n == 30u && !qa) { char tg[12]; qa = 1; snprintf(tg, sizeof(tg), "%sS", tag); x5a1_alive(tg, 1); } }   /* FX166: po sekundach (+ zivost DEV 1× v 30. s) */
            if (ph == 0u && e3_done >= 24u) { a1o_reset(); a1o_on = 1; x5a1_qbeg(&q, &t0); ph = 1; }   /* FX153: osa v okne sberu */
            if (ph == 1u) { x5a1_smp(&q); if ((uint32_t)get_ms_clock() - t0 >= 3000u) { x5a1_qend(&q, t0); a1o_on = 0; ph = 2; } }
            if (ph == 2u) { a8rb = (uint32_t)shamem_read(0xC0F38024u); x5g_regs(tag); a1o_log(tag, "P");   /* FX161: stin 38024 za a1 */ a1w_phase(tag); a1o_hkwin(tag); ph = 3; }   /* FX153: okna 1 s RO / ISR / DeadLine (+ osa); FX154: + faze W (OKNO) */
            if (ph == 3u) { x5a1_out(tag, 1); x5a1_alive(tag, 1); x5a1_bands(tag); x5a1_rowchg(tag, 448u, 544u); if (a1_l2) a1_l2k(tag); else a1_jas(tag); ph = 4;   /* FX165: v kroku L2K kalibrace misto jasu A/B */   /* FX161: + pasy; FX164: + radky, jas A/B */
                            x5a1_osd(k, kk ? (v1 ? "a1 V1+K - TED MAVNI RUKOU (do zhasnuti)" : "a1 K bez V1 - TED MAVNI RUKOU (do zhasnuti)") : (v1 ? "a1 V1 - TED MAVNI RUKOU (do zhasnuti)" : "a1 bez V1 - TED MAVNI RUKOU (do zhasnuti)"));   /* FX155: pohyb az po vypisech (DEV staticky) */
                            { static char f[120]; snprintf(f, sizeof(f), "  %s a1 po vypisech a zivosti: snimek %d z %d (zivost plati jen pri bezicim a1)\n", tag, (int)e3_done, (int)x5a1_fr); x5at_put(f); } }
            if (ph == 4u && !wv && e3_done >= 250u) { char tg[12]; wv = 1; snprintf(tg, sizeof(tg), "%sW", tag); x5a1_alive(tg, 1); }   /* FX157: zivost i ve fazi mavani (bez haku oken) */
            msleep(ph == 1u ? 80 : 20);
        }
    }
    if (ph == 1u) { x5a1_qend(&q, t0); a1o_on = 0; }
    if (&crop_x5_8024) crop_x5_8024 = (int)x5_live8024;   /* FX161: paka B zpet PRED uklidem a Pause/Resume; FX162: na zivou hodnotu (0 = nativ) */
    if (x5_a1sw && &crop_x5_a1win) crop_x5_a1win = 0;   /* FX163 P1: okno zpet dolu PRED Pause/Resume */
    uint32_t dt = (uint32_t)get_ms_clock() - tb0; if (!dt) dt = 1;
    if (fx_pwr_ev) return -9;
    a1s_req = 0;   /* FX166: nevyuzity pozadavek P1S (krok nenabehl) */
    if (a1_menu && gui_menu_shown()) gui_stop_menu();   /* FX166 Z7: menu vzdy zavrit */
    if (!a1hk) { if (a1_lite) msleep(300); unpatch_memory(X5HE_ADDR); }   /* FX166: start-sonda pres konec (A: zive snimky s oknem a1 az do prepnuti ulohou) */
    a1s_log(tag, a1hk); if (a1_sec) a1q_log(tag);   /* FX166 */
    uint32_t n = d4_n < D4_N ? d4_n : D4_N, fl1 = 0, fh1 = 0, rdn = 0;
    for (uint32_t i = 0; i < n; i++) { if ((d4_fl[i] & 0xFFFFu) == 1u) fl1++; if ((d4_fl[i] >> 16) == 1u) fh1++; if (d4_rd[i] != 0xFFFFFFFFu) rdn++; }
    uint32_t done = e3_done, rmin = e3_rdmin, rmax = e3_rdmax, ok11 = e11_ok, to11 = e11_to, ab = e38_ab, c4 = ser_ch4_seen, nst = x5a1_stops, rdo = x5a1_rd_ok, rdb = x5a1_rd_bad, ok = a1e_ok;   /* FX167 */
    uint32_t crc1 = ser_src_crc(), kick = e2_kick, rw = e6_rw, rwf = e6_rw_fail, msg = e42_msg, l13 = n ? d4_c13[n - 1u] : 0u, l14 = n ? d4_c14[n - 1u] : 0u, l08 = n ? d4_c08[n - 1u] : 0u;
    uint32_t tk38 = e38_tk, s12 = e12_sub, n12 = e12_n, sk12 = a1f_e12skip;   /* FX154 */
    a1e_end();   /* FX167 I0: uklid enginu (Unregister CBR, stavy, paky) — BEZ Pause/Resume; tester o PR rozhoduje nize */
    snprintf(t, sizeof(t), "  Z%d a1: %s | snimku %d/%d za %d ms | STOP x5 %d | RD %d/%d (dojel %d..%d us, snimku s RD %d/%d) | SSLT priznaky lo1 %d hi1 %d /%d | start po ch13 ok %d to %d | kicku %d | previnuti %d (selhalo %d) | zprav developu %d | ch4 abort %d bez abortu %d | zdroj crc %x→%x\n",
             k, b ? (ok ? "DOBEHL" : "NOUZOVY UKLID") : "NEPROVEDENO", (int)done, (int)x5a1_fr, (int)dt, (int)nst, (int)rdo, (int)rdb, (int)rmin, (int)rmax, (int)rdn, (int)n,
             (int)fl1, (int)fh1, (int)n, (int)ok11, (int)to11, (int)kick, (int)rw, (int)rwf, (int)msg, (int)ab, (int)c4, (unsigned)svx.crc0, (unsigned)crc1); x5at_put(t);
    snprintf(t, sizeof(t), "  Z%d a1_fast %d: e38 ticku %d (%d/s) | e12 subst %d zaznamu %d preskoceno %d\n", k, (int)fast, (int)tk38, (int)(tk38 * 1000u / dt), (int)s12, (int)n12, (int)sk12); x5at_put(t);   /* FX154 */
    v1_log(k, v1);   /* FX155 */
    x5_l1_log(tag);   /* FX157 */
    a1p_log(tag);     /* FX164 */
    a1h_log(tag); a1l2_log(tag);   /* FX165 */
    snprintf(t, sizeof(t), "  Z%d G8 a1_g8 %d: snimku %d | readback 0C %x 10 %x 14 %x 1C %x 24 %x 28 %x | sirka %d | rdw %d radku RD %d | 8024 paka %x nastavena %d stin za a1 %x\n", k, (int)g8, (int)a1g8_n,
             (unsigned)a1g8_rb[0], (unsigned)a1g8_rb[1], (unsigned)a1g8_rb[2], (unsigned)a1g8_rb[3], (unsigned)a1g8_rb[4], (unsigned)a1g8_rb[5], (int)x5a1_wt,
             (int)x5a1_rdw, (int)x5a1_rows, (unsigned)a1_8024, (int)a8set, (unsigned)a8rb); x5at_put(t);   /* FX160; FX161: + rdw, 38024 */
    {   uint32_t kn = a1k_n, xq = x5a1_xb ? x5a1_xb : 1u;   /* FX156 */
        snprintf(t, sizeof(t), "  Z%d K a1_k %d: kompenzovano %d snimku (prum %d B, max %d B = %d r.) | sf neplatne %d nezarov8 %d nad mez %d | r0 %d\n",
                 k, (int)kk, (int)kn, kn ? (int)(a1k_sum / kn) : 0, (int)a1k_max, (int)(a1k_max / xq), (int)a1k_inv, (int)a1k_mis, (int)a1k_big, (int)r0); x5at_put(t); }
    snprintf(t, sizeof(t), "  Z%d a1 RD: src %x span %d B | xb %d off1b %d radku %d | krok %d r0 %d (okno y1 %d y2 %d; radek okna 0 = RAW r. %d + dHW) | posl. STOP ch13 %x ch14 %x RD %x\n",
             k, (unsigned)x5a1_src, (int)x5a1_span, (int)x5a1_xb, (int)(x5a1_xb * (step - 1u)), (int)x5a1_rows, (int)step, (int)r0, (int)x5a1_y1, (int)x5a1_y2,
             (int)((int32_t)x5a1_y1 * (int32_t)step + r0), (unsigned)l13, (unsigned)l14, (unsigned)l08); x5at_put(t);
    if (ph >= 2u && ph <= 4u) x5a1_qlog(tag, &q); else if (ph < 2u) x5at_put("  a1: sber neprobehl (krok nenabehl do 24 snimku)\n");   /* FX166: ph 5 = lite/sec bez sberu */
    {   int m = snprintf(t, sizeof(t), "  Z%d a1 osa RD (us od startu RD, prvnich 16 sn.):", k);
        for (uint32_t i = 0; i < n && i < 16u && m < (int)sizeof(t) - 16; i++) m += snprintf(t + m, sizeof(t) - m, " %d", d4_rd[i] == 0xFFFFFFFFu ? -1 : (int)d4_rd[i]);
        if (m < (int)sizeof(t) - 2) { t[m++] = '\n'; t[m] = 0; } x5at_put(t); }
    /* uklid LV: Pause/Resume (Canon vse nastavi cisto; HLAVNI_POZNATEK_prazdne_nahravky: po sezeni HW cesty vzdy) */
    int r = a1_nore ? -2 : (x5at_alive() ? x5at_spec(X5AT_PR, k) : -1);   /* FX166: a1_nore ⇒ bez Pause/Resume (-2), navrat stinu nize = H_NOREINIT */
    if (x5at_alive() && x5_act() != x5a1_wt) { msleep(1500); }   /* FX160 */
    {   int m = snprintf(t, sizeof(t), "  Z%d po kroku Pause/Resume %d | LV %d pauza %d dispsize %d x5_act %d | navrat stinu (pred → po):", k, r, (int)lv, (int)LV_PAUSED, (int)lv_dispsize, (int)x5_act());
        uint32_t bad = 0;
        for (int i = 0; i < 10 && m < (int)sizeof(t) - 32; i++) { uint32_t now = (uint32_t)shamem_read(x5a1_prr[i]); if (now != x5a1_pre[i]) { bad++; m += snprintf(t + m, sizeof(t) - m, " %x:%x>%x", (unsigned)(x5a1_prr[i] & 0xFFFFFu), (unsigned)x5a1_pre[i], (unsigned)now); } }
        m += snprintf(t + m, sizeof(t) - m, " | p1 %x p2 %x vystup %d | %s\n", (unsigned)MEM(0x0002D324u + 0x24u), (unsigned)MEM(0x0002D324u + 0x28u), (int)MEM(0x0002D324u + 0x18u), bad ? "LISI" : "vse zpet");
        x5at_put(t); }
    if (!x5at_alive() || LV_PAUSED) { x5a1_stopf = 1; x5at_put("  STOP: LV se po kroku a1 nevratilo\n"); }
    if (b && done) x5a1_nok++;
    return b && ok ? 1 : 0;
}
static void x5hh_log(const char *tag)   /* FX161: efektivni sada vysky — citace subst., readback slotu, stiny (predikce vyska_a1 §3) */
{
    static char t[420]; const x5w_t *e = x5w_find(x5_act()); uint32_t c = MEM(0x2D30Cu), hy = (c >= 0x1000u && c < 0x20000000u && !(c & 3u)) ? MEM(c + 0xACu) : 0xFFFFu;
    snprintf(t, sizeof(t), "  %s VYSKA kod %d h %d out %d V %d/%d | subst SSLT %d slot %d te2 %d | slot L0 %x L4 %x 144 %d 178 %x | 38070 %x 38094 %x 383D4 %x 383DC %x 38024 %x | 1A00C %x 04A10 %x 11590 %x 11310 %x 11308 %x | hist y1 %d\n",
             tag, (int)x5_act(), e ? (int)e->h : -1, e ? (int)e->out : -1, e ? (int)e->vn : -1, e ? (int)e->vdn : -1, (int)x5hh_sl, (int)x5hh_sd, (int)x5hh_te2,
             (unsigned)x5hh_rb[0], (unsigned)x5hh_rb[1], (int)x5hh_rb[2], (unsigned)x5hh_rb[3],
             (unsigned)shamem_read(0xC0F38070u), (unsigned)shamem_read(0xC0F38094u), (unsigned)shamem_read(0xC0F383D4u), (unsigned)shamem_read(0xC0F383DCu), (unsigned)shamem_read(0xC0F38024u),
             (unsigned)shamem_read(0xC0F1A00Cu), (unsigned)shamem_read(0xC0F04A10u), (unsigned)shamem_read(0xC0F11590u), (unsigned)shamem_read(0xC0F11310u), (unsigned)shamem_read(0xC0F11308u), (int)hy);
    x5at_put(t);
}
static int x5at_ser_a1(void)   /* vraci 1 = fatalni STOP (LV se nevratilo) */
{
    static char t[200]; int r;
    x5a1_stopf = 0; x5a1_nok = 0; x5a1_okg = 0;
    raw_lv_request();   /* RAW v LV (ch4) — zdroj kroku a1; po serii raw_lv_release */
    msleep(500);
    x5_l1(1);   /* FX158: L1 (crop_rec, zapis okna jednou za hak) v cele serii — FX157 [M] −340 us; na konci zpet 0 */
    /* Z1 nativ (+ctx: readout-done hak 1 s, pak pryc — jako FX147) */
    x5a1_osd(1, "nativ (+ctx 1 s)"); slw_x5 = 0; r = x5at_go(0u); x5u_hdr(1, "nativ (+ctx 1 s hak, pak pryc)", r);
    if (x5at_alive()) {
        uint32_t n0 = x5ev_n; int hr = patch_hook_function(X5EV_ADDR, X5EV_ORIG, &x5ev_hook, "lvfix: X5A readout-done (ctx 1 s)");
        msleep(1000);
        if (!hr && !fx_pwr_ev) unpatch_memory(X5EV_ADDR);
        uint32_t c = x5ev_ctx; x5q_ctx = (c >= 0x1000u && c < 0x20000000u && !(c & 3u)) ? c : 0u;
        snprintf(t, sizeof(t), "  Z1 ctx: hak %d volani +%d ctx %x (hak PRYC)\n", hr, (int)(x5ev_n - n0), (unsigned)x5q_ctx); x5at_put(t);
        x5a1_meas("Z1", 0);
    }
    if (x5at_alive()) { x5_l1_log("Z1"); l2_log("Z1"); }
    /* FX169 L2 ABA (HLAVNI_POZNATEK_okno_STOP_START_crop_rec_per_par „kandidat L2“; FX168 [M] +150–230 us): crop_rec crop_l2 1/0/1 ve STEJNEM behu (jina binarka = jine rozlozeni).
     * Z1 nativ L2 1 (vyse) · Z2 nativ L2 0 · Z3 nativ L2 1 · Z4 zive V624 L2 1 · Z5 zive L2 0 · Z6 zive L2 1 · Z7 a1 L2 1 · Z8 a1 L2 0 · Z9 a1 L2 1 (a1 = 0x12 + P + H, P1S, konec bez PR)
     * · Z10 zive V624 L2 1 · Z11 nativ. Prepnuti L2 bez restartu LV (paka za behu, plati od dalsiho listu). */
    {   static const char * const nn[2] = { "Z2", "Z3" };
        for (int i = 0; i < 2 && x5at_alive() && !x5a1_stopf; i++) {
            l2_set(i ? 1 : 0); x5a1_osd(2 + i, i ? "nativ L2 1 (zpet)" : "nativ L2 0 (per par)"); msleep(1000);
            snprintf(t, sizeof(t), "KROK %s nativ L2 %d (bez restartu LV) | t %d ms\n", nn[i], l2_get(), (int)get_ms_clock()); x5at_put(t);
            x5a1_meas(nn[i], 0); l2_log(nn[i]);
        } }
    l2_set(1);
    x5a1_rdw = 1; a1_8024 = 0; x5_live8024 = 0; x5_hy1 = 554u; x5_a1sw = 1; a1_tap = 0; a1_p = 0; a1_h = 0; a1_l2 = 0; x5_l1c = 0; x5a1_fr = X5A_FR; x5a1_wt = 1635u;
    a1_p1s = 0; a1_nore = 0; a1_lite = 0; a1_sec = 0; a1_menu = 0;
    if (x5at_alive() && !x5a1_stopf) { a1h_reset(); x5a1_live2048(4, "Z4"); x5hh_log("Z4"); l2_log("Z4"); }
    {   static const char * const nn[2] = { "Z5", "Z6" };
        for (int i = 0; i < 2 && x5at_alive() && !x5a1_stopf; i++) {
            l2_set(i ? 1 : 0); x5a1_osd(5 + i, i ? "zive V624 L2 1 (zpet)" : "zive V624 L2 0 (per par)"); msleep(1000);
            snprintf(t, sizeof(t), "KROK %s zive V624 L2 %d (bez restartu LV) | t %d ms\n", nn[i], l2_get(), (int)get_ms_clock()); x5at_put(t);
            x5a1_meas(nn[i], 1); l2_log(nn[i]);
        } }
    l2_set(1);
    uint32_t jok = 0;
    {   int pr = x5at_alive() ? a1h_prep(1u, A1H_N) : -9; jok = pr ? 0u : 1u;
        snprintf(t, sizeof(t), "  H priprava tabulky mode 1: %d | src %x tab %x chk %d hdr %x desc yb %x => jas a1: %s\n", pr, (unsigned)a1h_src, (unsigned)a1h_tab, (int)a1h_chk, (unsigned)a1h_hdr,
                 (unsigned)a1h_desc[8], jok ? "odbocka 12 + P + H" : "NELZE - odbocka 10 bez P/H (cela vyska, tmavsi)"); x5at_put(t); }
    {   static const char * const tg[3] = { "Z7", "Z8", "Z9" };
        static const char * const nm[3] = { "a1 P1S L2 1", "a1 P1S L2 0 (per par)", "a1 P1S L2 1 (zpet)" };
        for (int i = 0; i < 3; i++) {
            if (!x5at_alive() || x5a1_stopf) break;
            if (!x5a1_settle(tg[i])) { x5at_put("  LV po predchozim kroku neustalene - krok vynechan\n"); continue; }
            l2_set(i == 1 ? 0 : 1);
            a1_tap = jok ? 0x12u : 0x10u; a1_h = jok; a1_p = jok ? 0x06C403A7u : 0u; a1_p1s = 1; a1_nore = 1; x5a1_fr = X5A_FR;
            x5a1_run(7 + i, tg[i], nm[i], 3u, -69, 1u, 1u, 0u, 1u, 0u, 1u); l2_log(tg[i]);
            a1_tap = 0; a1_h = 0; a1_p = 0; a1_p1s = 0; a1_nore = 0;
        } }
    l2_set(1);
    x5_a1sw = 0;
    if (x5at_alive() && !x5a1_stopf) { a1h_reset(); x5a1_live2048(10, "Z10"); x5hh_log("Z10"); l2_log("Z10"); }
    x5a1_wt = 2048u; x5a1_rdw = 0; a1_8024 = 0; x5_live8024 = 0; x5_hy1 = 0; x5_a1sw = 0; a1_tap = 0; a1_p = 0; if (&crop_x5_8024) crop_x5_8024 = 0; if (&crop_x5_hy1) crop_x5_hy1 = 0;
    slw_x5 = 0;
    if (x5at_alive() && !x5a1_stopf) { x5a1_osd(11, "nativ"); r = x5at_go(0u); x5u_hdr(11, "nativ", r); if (x5at_alive()) { x5a1_meas("Z11", 0); x5_l1_log("Z11"); l2_log("Z11"); } }
    a1o_on = 0;
    if (!fx_pwr_ev) raw_lv_release();   /* pravidlo 1: po vypinaci ani uvolneni RAW LV (jadro ML) */
    x5_l1(0);   /* FX157: L1 vzdy zpet */
    a1_h = 0; a1_l2 = 0; x5_l1c = 0; a1l2_g = 0x400u; a1l2_o = 0u; x5a1_fr = X5A_FR; x5g_arm = 0u;   /* FX165: paky vzdy zpet */
    a1_p1s = 0; a1_nore = 0; a1_lite = 0; a1_sec = 0; a1_menu = 0; a1s_req = 0;   /* FX166: paky vzdy zpet */
    l2_set(1);   /* FX169: L2 vzdy zpet na produkt */
    {   uint32_t fr = (!a1h_on && !a1p_on) ? 1u : 0u; void *mm = a1h_mem;   /* tabulku H uvolnit jen kdyz hak uz nesubstituuje */
        if (fr) { a1h_tab = 0; a1h_mode = 0; msleep(200); if (a1h_mem) { fio_free(a1h_mem); a1h_mem = 0; } }
        snprintf(t, sizeof(t), "  FX165 souhrn: a1h_on %d a1p_on %d a1l2_on %d | tabulka H %x uvolnena %d | L1C paka %d (0 = zpet)\n", (int)a1h_on, (int)a1p_on, (int)a1l2_on, (unsigned)(uint32_t)mm, (int)fr, (int)x5_l1c); x5at_put(t); }
    snprintf(t, sizeof(t), "  a1 souhrn: kroku a1 s daty %d | a1_v1 %d a1_k %d L1 %d G1 %d G8 %d rdw %d 8024 %x zive8024 %x y1 %d a1sw %d prepnuti %d tap %x P %x Pon %d | a1_fast %d x5a1_on %d hg x5 %d ser_on %d e3_route %d e2_state %d | fatal %d\n", (int)x5a1_nok, (int)a1_v1, (int)a1_k, x5_l1_get(), (int)a1_g1, (int)a1_g8, (int)x5a1_rdw, (unsigned)a1_8024, (unsigned)x5_live8024, (int)x5_hy1, (int)x5_a1sw, (int)x5_a1sw_n, (unsigned)a1_tap, (unsigned)a1_p, (int)a1p_on, (int)a1_fast, (int)x5a1_on, hg == &hg_x5 ? 1 : 0, (int)ser_on, (int)e3_route, (int)e2_state, (int)x5a1_stopf); x5at_put(t);
    x5a1_stop = 0;
    return (int)x5a1_stopf;
}
static void ser_variant(const ser_var_t *v)
{
    if (!ser_var_begin(v)) return;
    for (;;) { msleep(20); if (ser_var_poll((uint32_t)get_ms_clock())) break; }
    ser_var_end();
}
static void ser_series(const char *nm, const ser_var_t *vv, int nn)
{
    ser_t0(nm);
    for (int k = 0; k < nn && !ser_abort; k++) ser_variant(&vv[k]);
}
static int ser_raw(int on)
{
    SER_PH("RAW video := %d", on);
    int r = menu_set_value_from_script("Movie", "RAW video", on);
    msleep(4000);
    uint32_t c = 0; for (int k = 0; k < 100; k++) { if (MEM(0xC0F04400u) & 1u) c++; msleep(10); }
    SP("RAW video := %d (navrat %d) | ch4 bezi %d/100 | raw_buf %x\n", on, r, (int)c, (unsigned)MEM(0x25F1Cu + 0x34u)); ser_flush();
    return r;
}

/* ── D (SER2): HW lossless dekoder Canonu za LV (agent 02.10. REPORT play_dec; ML silent/lossless.c volani 5D3.123) ──
 * Dekoder v LV = vecny zamek (RD0A/WR02/WCon0/9:0 drzi LV) ⇒ vlastni ResLock {WR21, RD2B, RCon53|5, 23:0, 5:1b, 5:11, 5:1e},
 * TryLock (neblokujici 0xFF2958CC), MEM(0x31314/24/28) prepsat, Setup (Lock vrati 1), SetEDmac(0x21) s rozteci 3640 B
 * (= geometrie zdroje PLAY), Start, semafor s timeoutem 500 ms, VZDY Cleanup, vratit MEM. Jen raw OFF (pamet + WCon0 sdileny s RAW). */
void PauseLiveView(void); int ResumeLiveView(void);
typedef struct { void *address; int depth_type, is_not_16bpp, x_2, x_1, x_mul, y_2, ysize_raw, y_mul; } dec_args_t;
#define DEC_SETUP   ((void (*)(dec_args_t *, void (*)(int *), void (*)(int *), int *, int *))0xFF3D3F04u)
#define DEC_START   ((int (*)(struct memSuite *))0xFF3D3FCCu)
#define DEC_CLEANUP ((int (*)(void))0xFF3D4130u)
#define RES_TRYLOCK ((int (*)(void *))0xFF2958CCu)
#define D_PITCH 3640u
#define D_ROWS  2342u
static struct semaphore *dec_sem = 0; static void *dec_lock = 0; static volatile uint32_t dec_done_t = 0, dec_rd_n = 0, dec_done_n = 0;
/* SER27: vzorkovani MMIO za dekodu (pauza vs zive LV) — co se v LV meni / lisi */
static int dec_samp = 0;
#define SMP_N 112
static uint32_t smp_reg(int i) { return i < 64 ? 0xC0F37000u + 4u * (uint32_t)i : i < 96 ? 0xC0F08080u + 4u * (uint32_t)(i - 64) : 0xC0F05000u + 4u * (uint32_t)(i - 96); }
static uint32_t smp_f[SMP_N], smp_mn[SMP_N], smp_mx[SMP_N], smp_ch[SMP_N], smp_pass = 0;
static void dec_done_cbr(int *c) { dec_done_t = (uint32_t)get_us_clock(); dec_done_n++; give_semaphore(dec_sem); }
static void dec_read_cbr(int *c) { dec_rd_n++; }
static volatile uint32_t dec_mask, dec_wrp, dec_wrr, dec_rdp, dec_rdr;
/* FX67 (09.10., PB2: RAW zobrazovaneho slotu 0/0/0 a LCD cerne, prestoze dekoder hlasi OK za plnych 48 ms) — kam dekoder skutecne zapsal:
 * cil, WR kanal, ukazatel WR po SetEDmac (pred START) a po dokonceni, stav WR; + pokusy/cas TryLock (PB1: rezie uvnitr dec_live). Chovani beze zmeny. */
static volatile uint32_t dec_dst, dec_wrch_used, dec_wrp0, dec_tl_n, dec_tl_us;
/* FX73 (10.10., uklid, feedback_ne_fix_na_fix): FX70 (vraceni cteciho pripojeni C0F050F4 po dekodu) a FX71b (vraceni RABBIT
 * C0F13050/54/100/104/108/10C pred Cleanupem) byly VYVRACENE hypotezy prazdnych nahravek po prehravani — bez efektu (T1 09.10.);
 * opravou je PB6 (lvplay: Pause/Resume LV na konci sezeni). Zasahy odstraneny, zustava jen DIAGNOSTIKA: stin RABBIT pred Setupem /
 * po dekodu (rb71_*) a citace 0x4F320.. (FX72), souhrn sezeni v BOOTFIX (jen DBG). Ghidra pozn. (reference_RABBIT_C0F13_dekoder_vs_TTL_kodek):
 * Setup dekoderu (FUN_ff3d4248) zapise 13050=0x10, 13054=0, 13100=0x10, 13104=1, 13108=0, 1310C=0; Cleanup (ff420508) vraci jen
 * 13048/130FC/13060. FX71 pouceni: bloky RABBIT/JP57 mimo zamek se NESMI cist primo (freeze) — jen stin shamem_read. */
static const uint32_t rb71_r[6] = { 0xC0F13050u, 0xC0F13054u, 0xC0F13100u, 0xC0F13104u, 0xC0F13108u, 0xC0F1310Cu };
static uint32_t rb71_first[6], rb71_pre[6], rb71_post[6]; static int rb71_have = 0;
/* FX72 (09.10. noc): citace napajeni/zamku bloku RAM 0x4F320.. (v prazdnych REC jine nez v dobrem: rc4f328 2(1), rc4f330 20(17)) pred Setupem
 * a po Cleanupu kazdeho dekodu — nechava dekod citac jinak? Souhrn sezeni do BOOTFIX (SP v session(0) se do Pnn uz nezapsal: az po ser_flush). */
static uint32_t rc72_pre[16], rc72_post[16]; static volatile uint32_t rc72_dec = 0, rc72_leak = 0;
#if LVFIX_DIAG   /* CL1 */
static char s72[720];
#endif
static volatile int s72_req = 0; static volatile uint32_t rb71_chg = 0, rb71_dec = 0;   /* FX73: chg = dekodu se zmenenym stinem RABBIT */
void enter_play_mode(void); void exit_play_qr_mode(void); void force_liveview(void); int is_play_mode(void);
/* SER4: own = vlastni zamek + RD2B/WR21 (jinak presne ML mlv_play: Canon zamek + RD0A/WR2, ale zamceny TryLockem ⇒ nemuze uviznout);
 * pitch = 0 ⇒ rozteč z Setupu (W·14/8), jinak SetEDmac(WR) s off1b = pitch − xb */
static uint32_t dec_rdch = 0x2Bu, dec_wrch = 0x21u;   /* SER5: kanaly pro own = 1 */
static int dec_full = 0; static uint32_t dec_w37074 = 0;
/* SER8: stiny po Setupu (C0F37000-373FC, C0F08000-085FC, C0F13000-130FC) + aplikace seznamu {reg,val} hned po Setupu */
#define SN_N 704
static uint32_t sn_reg(int i) { return i < 256 ? 0xC0F37000u + 4u * (uint32_t)i : i < 640 ? 0xC0F08000u + 4u * (uint32_t)(i - 256) : 0xC0F13000u + 4u * (uint32_t)(i - 640); }
static uint32_t *dec_snap = 0; 
static uint32_t dec_ap_r[SN_N], dec_ap_v[SN_N]; static int dec_ap_n = 0;   /* SER6: vlastni zamek = Canon seznam vcetne WCon0 (0x20000) a 9:0 (0x90000, blok 2) */
static uint32_t p0v[3][4];   /* SER6 P0: stin 5008/5010/521C + MEM(0x4F328) pred / po Setupu / po Cleanupu */
static void p0_take(int k) { p0v[k][0] = (uint32_t)shamem_read(0xC0F05008u); p0v[k][1] = (uint32_t)shamem_read(0xC0F05010u); p0v[k][2] = (uint32_t)shamem_read(0xC0F0521Cu); p0v[k][3] = MEM(0x4F328u); }
static void *dec_lk[4]; static uint32_t dec_lk_key[4];
static void *ser_lock_for(uint32_t rd, uint32_t wr)   /* vlastni ResLock pro dvojici kanalu (cache) */
{
    uint32_t key = rd << 8 | wr | (dec_full ? 0x10000u : 0u);
    for (int i = 0; i < 4; i++) if (dec_lk[i] && dec_lk_key[i] == key) return dec_lk[i];
    for (int i = 0; i < 4; i++) if (!dec_lk[i]) {
        uint32_t ids[9] = { edmac_channel_to_index(wr), 0x10000u | edmac_channel_to_index(rd), MEM(0x31D9Cu) ? 0x30035u : 0x30005u, 0x230000u, 0x5001Bu, 0x50011u, 0x5001Eu, 0x20000u, 0x90000u };
        dec_lk[i] = CreateResLockEntry(ids, dec_full ? 9 : 7); dec_lk_key[i] = key; return dec_lk[i];
    }
    return 0;
}
static int ser_decode(uint8_t *src_unc, uint32_t src_sz, uint8_t *dst_unc, uint32_t W, uint32_t H, int own, uint32_t pitch, uint32_t *t_us, int *err_out, int *tl_out, uint32_t *lk_out)
{
    if (!dec_sem) dec_sem = create_named_semaphore("ser_dec", 0);
    if (own == 1) dec_lock = ser_lock_for(dec_rdch, dec_wrch);
    p0_take(0);
    *t_us = 0; *err_out = 0; *tl_out = -99; *lk_out = 0;
    if (!dec_sem || (own == 1 && !dec_lock)) return -10;
    if (MEM(0x31318u) != 0u) return -11;                       /* dekoder neni v klidu (stav +0x14) */
    struct memSuite *su = CreateMemorySuite(src_unc, (src_sz + 0xFFFu) & ~0xFFFu, 0);
    if (!su) return -12;
    void *lock = own == 1 ? dec_lock : (void *)MEM(0x31314u);
    uint32_t tlt0 = (uint32_t)get_us_clock(); int tl = -1, tk = 0;
    for (; tk < 50; tk++) { tl = RES_TRYLOCK(lock); if (tl == 0 || tl == 1) break; msleep(1); }
    dec_tl_n = (uint32_t)tk; dec_tl_us = (uint32_t)get_us_clock() - tlt0;   /* FX67 */
    *tl_out = tl;
    if (tl != 0 && tl != 1) { DeleteMemorySuite(su); return -13; }
    uint32_t m14 = MEM(0x31314u), m24 = MEM(0x31324u), m28 = MEM(0x31328u);
    if (own == 1) { MEM(0x31314u) = (uint32_t)dec_lock; MEM(0x31324u) = dec_rdch; MEM(0x31328u) = dec_wrch; }
    if (own == 2) MEM(0x31328u) = dec_wrch;   /* SER6 T1: Canon zamek + RD 0x0A, jen WR kanal */
    uint32_t wr = MEM(0x31328u), rd = MEM(0x31324u);
    uint32_t wb = (wr >> 4 == 0 ? 0xC0F04000u : wr >> 4 == 1 ? 0xC0F26000u : 0xC0F30000u) + ((wr & 0xFu) << 8);
    uint32_t rb = (rd >> 4 == 0 ? 0xC0F04000u : rd >> 4 == 1 ? 0xC0F26000u : 0xC0F30000u) + ((rd & 0xFu) << 8);
    dec_dst = (uint32_t)dst_unc; dec_wrch_used = wr;   /* FX67 */
    uint32_t rb_pre[6]; for (int q = 0; q < 6; q++) rb_pre[q] = (uint32_t)shamem_read(rb71_r[q]);   /* FX71/FX73: jen stin (RAM), diagnostika */
    uint32_t rc_pre[16]; for (int k = 0; k < 16; k++) rc_pre[k] = MEM(0x4F320u + 4u * (uint32_t)k);   /* FX72: RAM */
    dec_args_t a = { dst_unc, 4, 1, 0, (int)W, 0, 0, (int)H, 0 };
    int ctx = 0, err = 0;
    dec_rd_n = 0;
    DEC_SETUP(&a, dec_read_cbr, dec_done_cbr, &ctx, &err);
    if (dec_w37074) EngDrvOut(0xC0F37074u, dec_w37074);   /* SER7 L2: LV hodnota hned po Setupu */
    if (dec_snap) for (int i = 0; i < SN_N; i++) dec_snap[i] = (uint32_t)shamem_read(sn_reg(i));   /* SER8 */
    for (int i = 0; i < dec_ap_n; i++) EngDrvOut(dec_ap_r[i], dec_ap_v[i]);                      /* SER8 L4-L6 */
    if (pitch) {
        static struct edmac_info inf; memset(&inf, 0, sizeof(inf));
        inf.xb = W * 14u / 8u; inf.off1b = pitch - inf.xb; inf.yb = H - 1u;
        SetEDmac(wr, dst_unc, &inf, 0);
    }
    p0_take(1);
    dec_wrp0 = MEM(wb + 8u);   /* FX67: ukazatel WR tesne pred START */
    uint32_t t0 = (uint32_t)get_us_clock();
    DEC_START(su);
    int r;
    if (dec_samp) {
        uint32_t n0 = dec_done_n; smp_pass = 0;
        for (int i = 0; i < SMP_N; i++) { uint32_t v = MEM(smp_reg(i)); smp_f[i] = smp_mn[i] = smp_mx[i] = v; smp_ch[i] = 0; }
        uint32_t last[SMP_N]; for (int i = 0; i < SMP_N; i++) last[i] = smp_f[i];
        while (dec_done_n == n0 && (uint32_t)get_us_clock() - t0 < 400000u) {
            for (int i = 0; i < SMP_N; i++) { uint32_t v = MEM(smp_reg(i)); if (v < smp_mn[i]) smp_mn[i] = v; if (v > smp_mx[i]) smp_mx[i] = v; if (v != last[i]) { smp_ch[i]++; last[i] = v; } }
            smp_pass++;
        }
        r = take_semaphore(dec_sem, 200);
    } else r = take_semaphore(dec_sem, 500);
    uint32_t t1 = (uint32_t)get_us_clock();
    dec_mask = MEM(0x3131Cu); dec_wrp = MEM(wb + 8u); dec_wrr = MEM(wb); dec_rdp = MEM(rb + 8u); dec_rdr = MEM(rb);
    {   int ch = 0;   /* FX73: stin RABBIT po dekodu vs pred Setupem — jen diagnostika (FX71b vraceni sady nic nespravilo) */
        for (int q = 0; q < 6; q++) { rb71_post[q] = (uint32_t)shamem_read(rb71_r[q]); rb71_pre[q] = rb_pre[q]; if (rb71_post[q] != rb_pre[q]) ch = 1; }
        rb71_chg += (uint32_t)ch;
        if (!rb71_have) { for (int q = 0; q < 6; q++) rb71_first[q] = rb_pre[q]; rb71_have = 1; }
        rb71_dec++; }
    DEC_CLEANUP();
    {   int lk = 0;   /* FX72 */
        for (int k = 0; k < 16; k++) { uint32_t v = MEM(0x4F320u + 4u * (uint32_t)k); if (v != rc_pre[k]) lk = 1; if (!rc72_dec) { rc72_pre[k] = rc_pre[k]; rc72_post[k] = v; } }
        rc72_leak += (uint32_t)lk; rc72_dec++; }
    MEM(0x31314u) = m14; MEM(0x31324u) = m24; MEM(0x31328u) = m28;
    p0_take(2);
    *lk_out = ((uint32_t *)lock)[1];                              /* 2 = zamceno, 3 = volno */
    DeleteMemorySuite(su);
    *t_us = r == 0 ? dec_done_t - t0 : t1 - t0; *err_out = err;
    return r;
}

/* ── SER7: dekod v ZIVEM LV (REPORT_LV_DEKOD.md) ── */
static const uint32_t dlv_r[9] = { 0xC0F08094u, 0xC0F08264u, 0xC0F08268u, 0xC0F082BCu, 0xC0F085B0u, 0xC0F37014u, 0xC0F37074u, 0xC0F370A4u, 0xC0F0521Cu };
static void dec_sup_build(uint32_t *d, uint32_t rom)
{
    uint32_t *b = (uint32_t *)rom; int n = 0;
    for (int q = 0; q < 30 && b[2*q] != 0xFFFFFFFFu && n < 60; q++) {
        int ex = (b[2*q] == 0xC0F08090u);
        if (dlv_excl) for (const uint32_t *xp = dlv_excl; *xp; xp++) if (b[2*q] == *xp) ex = 1;
        if (!ex) { d[n++] = b[2*q]; d[n++] = b[2*q+1]; }
    }
    d[n] = 0xFFFFFFFFu; d[n + 1] = 0;
}
static int ser_dec_live(uint8_t *src_unc, uint32_t sz, uint8_t *dst_unc, uint32_t W, uint32_t H, uint32_t pitch, uint32_t *tus)   /* dekod v zivem LV, 1 = OK */
{
    static int built = 0; if (!built) { dec_sup_build(dec_sup_stop, 0xFF95C360u); dec_sup_build(dec_sup_start, 0xFF95C2F8u); built = 1; }
    uint32_t sv[9]; for (int q = 0; q < 9; q++) sv[q] = (uint32_t)shamem_read(dlv_r[q]);
    uint32_t bf0 = (uint32_t)shamem_read(0xC0F08BF0u);
    dec_ap_r[0] = 0xC0F08BF0u; dec_ap_v[0] = 0u; dec_ap_n = 1;
    dec_sup = 1u; dec_w37074 = 0; dec_rdch = 0x2Bu; dec_wrch = 0x21u; dec_full = 0;
    int err, tl; uint32_t lk;
    int dr = ser_decode(src_unc, sz, dst_unc, W, H, 1, pitch, tus, &err, &tl, &lk);
    EngDrvOut(0xC0F08BF0u, bf0); dec_ap_n = 0;
    for (int q = 0; q < 8; q++) EngDrvOut(dlv_r[q], sv[q]);
    dec_sup = 0;
    if (dr == 0 && dec_mask == 0u) return 1;
    return dr ? dr : -100;
}
static void ser_task(void *unused)
{
    ser_t_start = (uint32_t)get_ms_clock(); ser_t_done = 0;
    ser_nv = (strchr(ser_plan, 'A') ? COUNT(ser_A) : 0) + (strchr(ser_plan, 'B') ? COUNT(ser_B) : 0) + (strchr(ser_plan, 'D') ? COUNT(ser_D) : 0);
    snprintf(ser_stat, sizeof(ser_stat), "start"); SER_PH("");
    ser_on = 1;
    {   uint32_t sz; int i; char fn[32];
        for (i = 0; i < 99; i++) { snprintf(fn, sizeof(fn), "ML/LOGS/S%02dSUM.TXT", i); if (FIO_GetFileSize(fn, &sz) != 0) break; }
        ser_idx = i; }
    ser_sn = 0; ser_vi = 0;
    {   uint32_t sz; if (FIO_GetFileSize("ML/SERIE.CFG", &sz) == 0) { FIO_RemoveFile("ML/SERIE.DON"); FIO_RenameFile("ML/SERIE.CFG", "ML/SERIE.DON"); }   /* hned: pad uprostred ⇒ zadna smycka pri dalsim bootu */
        FILE *f = FIO_CreateFile(SER_MARK); if (f) { FIO_WriteFile(f, "DC1\n", 4); FIO_CloseFile(f); } }
    SP("SER1 serie testu prehravani | soubor S%02d | plan \"%s\" | start t=%d ms\n", ser_idx, ser_plan, (int)get_ms_clock());
    SP("KONFIG: E10_PAT %d E21_DS %d E23_FMT %x E34_W1952 %d FAST_HOOKS %d lvfix_on %d wd_menu %d (za serie VYP) | cap L0a %x L0b %x dev %x V %x\n",
       E10_PAT, E21_DS, (unsigned)E23_FMT, E34_W1952, (int)FAST_HOOKS, (int)lvfix_on, (int)wd_menu, (unsigned)cap_l0a, (unsigned)cap_l0b, (unsigned)cap_dev, (unsigned)cap_v);
    SP("VARIANTY A:"); for (unsigned k = 0; k < COUNT(ser_A); k++) SP(" [%s fl %x n %d 870 %x 87C %x]", ser_A[k].name, (unsigned)ser_A[k].fl, (int)ser_A[k].frames, (unsigned)ser_A[k].r70, (unsigned)ser_A[k].r7C);
    SP("\nVARIANTY B:"); for (unsigned k = 0; k < COUNT(ser_B); k++) SP(" [%s fl %x n %d]", ser_B[k].name, (unsigned)ser_B[k].fl, (int)ser_B[k].frames);
    if (strchr(ser_plan, 'D')) {   /* DC1: predikce PRED behem (pravidlo 1) */
        SP("\nVARIANTY D (DC1 decimace RD 0x2A, xb 3640, yb+1 2342 beze zmeny):");
        for (unsigned k = 0; k < COUNT(ser_D); k++) SP(" [%s fl %x n %d]", ser_D[k].name, (unsigned)ser_D[k].fl, (int)ser_D[k].frames);
        SP("\nPREDIKCE D:\n"); for (unsigned k = 0; k < COUNT(ser_D_pred); k++) SP("  %s\n", ser_D_pred[k]);
    }
    SP("\n");
    ser_flush();
    ser_passive("start");
    if (strchr(ser_plan, 'D') && !ser_abort) ser_series("D (decimace nahledu)", ser_D, COUNT(ser_D));   /* DC1: D prvni (A/B jsou stare IN-B serie) */
    if (strchr(ser_plan, 'A') && !ser_abort) ser_series("A (raw ON)", ser_A, COUNT(ser_A));
    if (strchr(ser_plan, 'B') && !ser_abort) {
        ser_raw(0); ser_raw_changed = 1;
        ser_series("B (raw OFF)", ser_B, COUNT(ser_B));
    }
    ser_passive("konec");
    SP("\nKONEC TESTU t=%d ms | %s\n", (int)get_ms_clock(), ser_abort ? "PRERUSENO (zamoreni / LV nepripraveno)" : "VSE PROVEDENO");
    ser_flush();
    if (ser_raw_changed) { ser_raw(1); ser_raw_changed = 0; }
    SP("HOTOVO t=%d ms\n", (int)get_ms_clock()); ser_flush();
    ser_t_done = (uint32_t)get_ms_clock(); SER_PH("%s", ser_abort ? "PRERUSENO - viz SUM" : "vse provedeno");
    ser_on = 0; ser_done = 1; ser_menu = 0;
    snprintf(ser_stat, sizeof(ser_stat), "S%02d HOTOVO%s", ser_idx, ser_abort ? " (prerus.)" : "");
    beep_times(3);
    NotifyBox(15000, "SERIE HOTOVO - vypni fotak\nML/LOGS/S%02dSUM.TXT", ser_idx);
}
static void ser_step(uint32_t now)   /* rl_task: spoustec */
{
    static uint32_t ok_since = 0;
    if (ser_menu && !ser_req && !ser_started) { ser_alloc(); if (!ser_plan[0]) snprintf(ser_plan, sizeof(ser_plan), "A"); ser_req = 1; }
    if (!ser_req || ser_started) return;
    int good = ser_ok_lv() && pset_armed && init_gate();
    if (!good) { ok_since = 0; snprintf(ser_stat, sizeof(ser_stat), "ceka na 1x3 LV (plan %s)", ser_plan); return; }
    if (!ok_since) { ok_since = now ? now : 1; return; }
    if (now - ok_since < 5000u) { snprintf(ser_stat, sizeof(ser_stat), "start za %d s", (int)((5000u - (now - ok_since)) / 1000u) + 1); return; }
    ser_started = 1;
    task_create("lvfix_ser", 0x1f, 0x4000, ser_task, 0);
}
static void ser_init(void)   /* cam_dump_init: SERIE.CFG / SER_AUTO ⇒ plan + pamet (pri bootu, ne za LV) */
{
    uint32_t sz; char b[16];
    if (FIO_GetFileSize("ML/SERIE.CFG", &sz) != 0) {
        if (FIO_GetFileSize(SER_MARK, &sz) == 0) return;   /* DC1: auto serie D uz probehla (znacka se zaklada pri startu serie) */
        snprintf(ser_plan, sizeof(ser_plan), "D"); ser_alloc(); ser_req = 1;   /* DC1: 1× automaticky, bez menu a bez CFG */
        return;
    }
    memset(b, 0, sizeof(b)); read_file("ML/SERIE.CFG", b, sizeof(b) - 1);
    int n = 0; for (int i = 0; b[i] && n < 6; i++) { char c = b[i]; if (c >= 'a' && c <= 'z') c -= 32; if ((c == 'A' || c == 'B' || c == 'D') && !strchr(ser_plan, c)) { ser_plan[n++] = c; ser_plan[n] = 0; } }
    if (!n) snprintf(ser_plan, sizeof(ser_plan), "A");
    ser_alloc();
    ser_req = 1;
}
/* PL83 (04.10.) — ZAMEK „Please wait“ PO NAHRAVANI (user, STABLE brana CM41: REC hned po predchozim klipu obcas rozbity,
 * ASSERT mlv_lite.c:3907 slots[].size < max_frame_size = snimek s vadnymi RAW daty se pri kompresi nafoukne).
 * Po konci klipu: mlv_lite restartuje LV (cleanup), lvfix 2,2 s meri zdravi FIRE a pripadne reinit zoomem (PL68, pr_state),
 * ~3 s po konci zapisuje LVR log (rl_state 2). Novy klip v tomto okne startuje do rozpracovaneho stavu. Kamera „neni
 * pripravena“, dokud: < 3 s po konci REC, LV nebezi / pauza, bezi obnova FIRE (PL68/PL80), nebo ceka zapis LVR.
 * Strop 15 s po REC (nikdy natrvalo). Klavesa zaznamu (LV/REC) se po tu dobu spolkne (lvfix je pred mlv_lite — moduly
 * abecedne, module.c), hlaska NotifyBox (bez NotifyBoxHide — PL46: hide = blik). */
#define RR_MIN_MS 6000u   /* PL84: user — 3 s slo zabugovat ⇒ minimum 5 s po konci REC; PL90: user 6 s */
#define RR_TEXT "Saving..."   /* PL84: user (TODO: nahradit ikonou) */
static int rr_busy(uint32_t now)
{
    if (RECORDING || !is_movie_mode()) return 0;
    int after = rr_recend && now - rr_recend < 15000u;
    if (!after && !pr_state) return 0;
    if (after && now - rr_recend < RR_MIN_MS) return 1;
    if (!lv || LV_PAUSED) return after;
    if (pr_state) return 1;
    return after && rl_state == 2;
}
/* CL2 (05.10.) — HLIDAC ZASEKNUTI REC na displeji (jen cte, nic nezapisuje). CL1 brana: v 1x3 2/3 starty REC — cas nebezi,
 * „busy“, REC nejde zastavit ⇒ baterka; log nevznikne. Kresli JEN ve stavu zaseknuti (periodicke kresleni za REC = ASSERT, PL61):
 *   A start: klavesa zaznamu mimo REC a po 4 s RECORDING stale 0      B snimky: RECORDING, ale 2 s zadny STOP list (sw_n stoji)
 *   C stop:  klavesa za REC a po 6 s RECORDING stale 1
 * User displej vyfoti. Radky: stav GUI/zamku, citace snimku a zasahu lvfix do startu klipu, ch4/develop, zamek SD + pojistka FIO. */
static volatile uint32_t hm_ks = 0, hm_sw0 = 0, hm_sw_t = 0, hm_sw_last = 0, hm_n = 0;
static void hm_key(unsigned int key)   /* z lvfix_keypress, az za zamkem „Saving“ (spolknuty stisk se nepocita) */
{
    if (key != MODULE_KEY_LV && key != MODULE_KEY_REC) return;
    uint32_t now = (uint32_t)get_ms_clock();
    if (RECORDING) hm_ks = now ? now : 1u;          /* stop */
    else { hm_kt = now ? now : 1u; hm_ks = 0; }     /* start (otevre i 6s okno pojistky FIO) */
    hm_sw0 = sw_n;
}
static void hm_step(uint32_t now)
{
    static uint32_t drawn = 0;
    if (sw_n != hm_sw_last) { hm_sw_last = sw_n; hm_sw_t = now; }
    const char *why = 0; uint32_t since = 0;
    if (hm_kt && !RECORDING && !hm_ks && now - hm_kt >= 4000u && now - hm_kt < 120000u && lv && !gui_menu_shown()) { why = "A start"; since = hm_kt; }
    else if (RECORDING && SK_MODE() && hm_sw_t && now - hm_sw_t >= 2000u) { why = "B frames"; since = hm_sw_t; }
    else if (hm_ks && RECORDING && now - hm_ks >= 6000u) { why = "C stop"; since = hm_ks; }
    if (RECORDING && hm_kt) hm_kt = 0;               /* start probehl */
    if (!RECORDING && hm_ks) hm_ks = 0;              /* stop probehl */
    if (!why || now - drawn < 500u) return;
    drawn = now; hm_n++;
    uint32_t dev = MEM(0x39960u + 4u), s50 = 0xFFu, s4c = 0xFFu;   /* SD: reference_SD_cteni_zamceny_priznak_sdReadBlk */
    if (dev >= 0x1000u && dev < 0x20000000u) { s50 = MEM(dev + 0x50u); s4c = MEM(dev + 0x4Cu); }
    int fnt = FONT(FONT_MED, COLOR_WHITE, COLOR_BLACK);
    bmp_printf(fnt, 0,  60, "%s HANG %s %ds #%d                    ", LVFIX_BUILD, why, (int)((now - since) / 1000u), (int)hm_n);
    bmp_printf(fnt, 0,  84, "REC %d lv %d pau %d menu %d rr %d bs %d pr %d pl %d    ", (int)RECORDING, (int)lv, (int)LV_PAUSED, (int)gui_menu_shown(),
               rr_busy(now), (int)bs_active, (int)pr_state, (int)ps.on);
    bmp_printf(fnt, 0, 108, "sw %d (+%d) rs %d hd %d hsk %d          ", (int)sw_n, (int)(sw_n - hm_sw0), (int)rs_n, (int)hd_n, (int)hd_skip);
    bmp_printf(fnt, 0, 132, "early %d ab %d/%d to %d sk %d rsk %d       ", (int)sw_early, (int)sw_ab, (int)sw_abf, (int)sw_to, (int)sk_n, (int)rs_sk);
    bmp_printf(fnt, 0, 156, "ch4 %x p %x dev %d fz %d 6804 %x   ", (unsigned)MEM(0xC0F04400u), (unsigned)MEM(0xC0F04408u), (int)dv_lastrows,
               (int)wd_frozen, (unsigned)shamem_read(0xC0F06804u));
    bmp_printf(fnt, 0, 180, "SD 50=%x 4C=%x | fio blk %d rec %d       ", (unsigned)s50, (unsigned)s4c, (int)fio_blk, (int)fio_blk_rec);
}
/* CL3 (05.10.) — HLIDAC ZAMRZNUTI NAHLEDU (D). CL2 test: po 3 OK klipech 1x3 se LV SAMO zaseklo (mozaika + rozsypane pulky),
 * hlidac REC nic (mimo REC), foták nesel vypnout ⇒ baterka; watchdog wd_menu je default VYP. Bezi v ctl_task (50 ms, nezavisle na
 * rl_task — ten muze viset v lv_bounce pod gui_uilock(EVERYTHING)). Citace z kumulativnich (sw_n, ser_cf, hd_n), ne z wd_step.
 * D = 1x3 LV mimo REC/menu/prehravac/uvodni obrazovku a 3 s po sobe: STOP listy stoji, nebo < 1/2 snimku develop celych,
 * nebo otisk obrazu stoji (wd_frozen), nebo rl_task 3 s bez tepu. Kresli 1×/500 ms; rl_task (zije-li) po 5 s 1× pripise
 * do BOOTFIX.TXT stav + registry odlisne od reference (bs_regs_log) — jen mimo REC (fio_ok). */
static volatile uint32_t rl_beat = 0, hd_since = 0, hd_log = 0, hd_shown = 0;
static char hd_line[5][96];
/* CL8 (05.10.) — CASOVA OSA 1×/s (kruh 30 s) pro zamrznuti po ML menu: CL7 user jen otevrel+zavrel ML menu (bez zmeny ⇒ crop_rec
 * NErestartuje LV) a obraz se rozpadl; fz 1 pri 25 plnych/s, registry FIRE = reference, ch4 pak „bezi dal“ (nelze zastavit RAW).
 * Pri zamrznuti se kruh zapise do BOOTFIX: menu/GUI rezim, lv/pauza, sw/full za s, fz, ch4 stav/ukazatel/velikost (C0F04410 yb<<16|xb), 6804. */
#define HT_N 30
typedef struct { uint32_t t, ch4st, ch4p, ch4sz, r6804; uint16_t sw, full; uint8_t menu, gm, lvp, fz, lcd, dvd, s13, s14, r13, r14, m18, c13, c14, rw; uint32_t p13, p14, h18; uint16_t lmax; uint8_t he, dl; } ht_t;   /* FX36: + lcd, dvd za s; FX37: + 0x13/0x14 stoji za s, ukazatel 0x13 */
static ht_t ht[HT_N]; static volatile uint32_t ht_n = 0;
static void hm_lv_step(uint32_t now)
{
    static uint32_t t1 = 0, sw1 = 0, cf1 = 0, hd1 = 0, sws = 0, cfs = 0, hds = 0, drawn = 0, bad_since = 0, lc1 = 0, dd1 = 0, a1 = 0, c1 = 0, r1 = 0, q1 = 0, m1 = 0, k1 = 0, k2 = 0, w1 = 0;
    if (now - t1 >= 1000u) { sws = sw_n - sw1; cfs = ser_cf - cf1; hds = hd_n - hd1; sw1 = sw_n; cf1 = ser_cf; hd1 = hd_n; t1 = now;
        ht_t *e = &ht[ht_n % HT_N]; ht_n++;   /* CL8 */
        e->t = now; e->ch4st = MEM(0xC0F04400u); e->ch4p = MEM(0xC0F04408u); e->ch4sz = MEM(0xC0F04410u); e->r6804 = (uint32_t)shamem_read(0xC0F06804u);
        e->sw = (uint16_t)sws; e->full = (uint16_t)cfs; e->menu = (uint8_t)gui_menu_shown(); e->gm = (uint8_t)MEM(0x26574u);   /* CURRENT_GUI_MODE (platform/5D3.123/consts.h, RAM Canonu) */
        e->lvp = (uint8_t)((lv ? 1 : 0) | (LV_PAUSED ? 2 : 0) | (RECORDING ? 4 : 0)); e->fz = (uint8_t)(wd_frozen | (fz_half << 1));
        e->lcd = (uint8_t)(fx36_lcd - lc1); e->dvd = (uint8_t)(fx36_dvd - dd1); lc1 = fx36_lcd; dd1 = fx36_dvd;   /* FX36 */
        e->s13 = (uint8_t)(fx37_s13 - a1); e->s14 = (uint8_t)(fx37_s14 - c1); a1 = fx37_s13; c1 = fx37_s14; e->p13 = MEM(0xC0F26308u);   /* FX37 */
        pyr_rep_s = e->s13;   /* FX56: kriterium zdravi */
        if (pyr_rep_s > PYR_REP_MAX && !RECORDING && !(rr_recend && now - rr_recend < 15000u && rr_busy(now))) pyr_bad_s++; else pyr_bad_s = 0;   /* FX64: ne za REC / ukladani po REC */
        if (DBG(DBG_SHREK) && is13_cache && fx42_n > FX42_N) {   /* FX63: snimek kruhu zdravy (pyramida 0/s po >= 25 s) a prvni laggy */
            int k = (pyr_rep_s > PYR_REP_MAX) ? 1 : (pyr_rep_s == 0 && ht_n > 25u) ? 0 : -1;
            if (k >= 0 && !(fx63_have & (1u << k))) { uint32_t n0 = fx42_n; for (uint32_t i = 0; i < FX42_N; i++) fx63_d[k][i] = fx42_r[(n0 + i) % FX42_N]; fx63_t[k] = now; fx63_have |= 1u << k; } }
        e->r13 = (uint8_t)(fx38_r13 - r1); e->r14 = (uint8_t)(fx38_r14 - q1); e->m18 = (uint8_t)(fx38_m18 - m1); r1 = fx38_r13; q1 = fx38_r14; m1 = fx38_m18;
        e->c13 = (uint8_t)(fx38_c13 - k1); e->c14 = (uint8_t)(fx38_c14 - k2); k1 = fx38_c13; k2 = fx38_c14;   /* FX38b */
        e->lmax = (uint16_t)(lat_smax_s > 65535 ? 65535 : lat_smax_s); lat_smax_s = 0;   /* FX55: max |odchylka STOPu| za s */
        {   static uint32_t h1 = 0, d1 = 0; uint32_t h = he_n - h1, d = dl_n - d1; h1 = he_n; d1 = dl_n; e->he = (uint8_t)(h > 255 ? 255 : h); e->dl = (uint8_t)(d > 255 ? 255 : d);   /* FX65 */
            if (h + d >= 10u && !RECORDING && !(rr_recend && now - rr_recend < 15000u && rr_busy(now))) hede_bad_s++; else hede_bad_s = 0; }
        e->rw = (uint8_t)((fx39_rw + fx39_fail) - w1); w1 = fx39_rw + fx39_fail;   /* FX39 */
        e->p14 = MEM(0xC0F26408u); e->h18 = MEM(0xC0F26808u); }   /* FX38 */   /* CL10: bit0 cely, bit1 horni, bit2 spodni */
    uint32_t rl_age = rl_beat ? now - rl_beat : 0;
    int scope = lvfix_on && lv && !RECORDING && !LV_PAUSED && !gui_menu_shown() && !ps.on && !ser_on && !bs_active && lv_dispsize == 1;
    int bad = scope && (sws == 0u || cfs * 2u < sws || wd_frozen || fz_half || rl_age >= 3000u);   /* CL10: i pul obrazu */
    if (!bad) { bad_since = 0; if (hd_since) { hd_since = 0; hd_log = 0; if (hd_shown && !gui_menu_shown()) bmp_fill(COLOR_EMPTY, 0, 60, 720, 150); hd_shown = 0; } return; }
    if (!bad_since) bad_since = now ? now : 1u;
    if (now - bad_since < 3000u) return;
    if (!hd_since) hd_since = bad_since;
    if (now - drawn < 500u) return;
    drawn = now; hd_shown = 1;
    uint32_t dev = MEM(0x39960u + 4u), s50 = 0xFFu, s4c = 0xFFu;
    if (dev >= 0x1000u && dev < 0x20000000u) { s50 = MEM(dev + 0x50u); s4c = MEM(dev + 0x4Cu); }
    char d[64]; int n = 0; d[0] = 0;
    if (wd_have) for (int i = 0; i < WD_NR && n < 48; i++) { uint32_t v = (uint32_t)shamem_read(wd_reg[i]);
        if (v != wd_good[i]) n += snprintf(d + n, sizeof(d) - n, " %x:%x", (unsigned)(wd_reg[i] & 0xFFFFFu), (unsigned)v); }
    snprintf(hd_line[0], sizeof(hd_line[0]), "%s LV FREEZE %ds rl %dms lb %d/%d", LVFIX_BUILD, (int)((now - hd_since) / 1000u), (int)rl_age, (int)lb_ph, (int)lb_n);
    snprintf(hd_line[1], sizeof(hd_line[1]), "sw/s %d full/s %d hd/s %d rows %d fz %d half %d", (int)sws, (int)cfs, (int)hds, (int)dv_lastrows, (int)wd_frozen, (int)fz_half);
    snprintf(hd_line[2], sizeof(hd_line[2]), "wd on %d have %d n %d why %d bad %d | pr %d", wd_menu, (int)wd_have, (int)wd_n, (int)wd_why, (int)wd_badrun, (int)pr_state);
    snprintf(hd_line[3], sizeof(hd_line[3]), "ch4 %x p %x sz %x 0A %x 6804 %x SD %x/%x", (unsigned)MEM(0xC0F04400u), (unsigned)MEM(0xC0F04408u), (unsigned)MEM(0xC0F04410u),
             (unsigned)MEM(0xC0F04A08u), (unsigned)shamem_read(0xC0F06804u), (unsigned)s50, (unsigned)s4c);
    snprintf(hd_line[4], sizeof(hd_line[4]), "diff%s", wd_have ? (n ? d : " none") : " (wd not learned)");
    int fnt = FONT(FONT_MED, COLOR_WHITE, COLOR_BLACK);
    for (int k = 0; k < 5; k++) bmp_printf(fnt, 0, 60 + 24 * k, "%s            ", hd_line[k]);
}
static void hd_log_step(uint32_t now)   /* z rl_task: 1× za epizodu, 5 s od zacatku */
{
#if LVFIX_DIAG   /* CL1: mereni odlozeno (vychozi 0) */
    {   static int nw = 0;   /* DBG TASKS: zachyt pozdniho STOPu ⇒ 1 radek (max 20 za beh) */
        if (ts_cap_have && fio_ok()) { if (nw < 20) { FILE *f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT");
            if (f) { char b[700]; int n = snprintf(b, sizeof(b), "t=%d TASKS LAT dv +%d us | prepnuti pred STOP (us pred STOP:uloha):", (int)now, (int)ts_cap_dv);
                for (uint32_t i = 0; i < ts_cap_n && n < (int)sizeof(b) - 40; i++) { int32_t d = (int32_t)(ts_cap_stop - ts_cap[i].t); if (d > 6000) continue;
                    n += snprintf(b + n, sizeof(b) - n, " %d:%s", (int)d, ts_cap[i].nm ? ts_cap[i].nm : "?"); }
                n += snprintf(b + n, sizeof(b) - n, "\n"); FIO_WriteFile(f, b, n); FIO_CloseFile(f); nw++; } }
            ts_cap_have = 0; } }
    {   static uint32_t le = 0;   /* FX44: radek na kazdou epizodu zviseni 0x13/0x14 */
        if (fx44_ep != le && fio_ok()) { FILE *f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT");
            if (f) { char b[400]; int n = snprintf(b, sizeof(b), "t=%d FX44 SSLT VISI #%d t=%d | r %d p13 %x p14 %x ch4 %x | fz %d", (int)now, (int)fx44_ep, (int)fx44_t, (int)fx44_r,
                     (unsigned)fx44_p13, (unsigned)fx44_p14, (unsigned)fx44_ch4, (int)wd_frozen);
                /* FX51 HLIDAC ZVISENI: kdo zatezoval pamet tesne pred zvisenim — CPU mazani pruhu (bars_fill, kazde 2 s) a operace karty
                 * (kruh FX49: task, op, velikost) do 1 s pred STOPem se zvisenim; d = ms PRED zvisenim */
                n += snprintf(b + n, sizeof(b) - n, " | bars d %d dur %d", bars_t0 ? (int)(fx44_t - bars_t0) : -1, (int)bars_dur);
                n += snprintf(b + n, sizeof(b) - n, " | shw hook %d on %d n %d to %d max %d last %d", shw_ret, shw_on, (int)shw_n, (int)shw_to, (int)shw_max, (int)shw_last);   /* FX58 */
                n += snprintf(b + n, sizeof(b) - n, " | ch4 fix on %d busy %d/%d abort %d fail %d max %d us", slw_on, (int)slw_busy, (int)slr_n, (int)slw_ab, (int)slw_to, (int)slw_max);   /* FX59 */
                n += snprintf(b + n, sizeof(b) - n, " | slurp hook %d sl %d", slr_ret, slr_t ? (int)((uint32_t)(fx44_t * 1000u) - slr_t) : -1);   /* FX57 (sl jen orientacne: ms×1000 vs us) */
                if (DBG(DBG_LAT)) n += snprintf(b + n, sizeof(b) - n, " | lat d %d dv %d task %s n %d", lat_t ? (int)(fx44_t - lat_t) : -1, (int)lat_dv, lat_task, (int)lat_n);
                if (DBG(DBG_LAT) && ht_n >= 3u) n += snprintf(b + n, sizeof(b) - n, " | lmax3s %d %d %d", ht[(ht_n - 3u) % HT_N].lmax, ht[(ht_n - 2u) % HT_N].lmax, ht[(ht_n - 1u) % HT_N].lmax);   /* FX55 */
                {   static const char *on[5] = { "?", "CREATE", "OPEN", "WRITE", "CLOSE" }; uint32_t fn = fg_n, k = 0;
                    for (uint32_t i = fn; i > 0 && i + FG_N > fn && k < 4u && n < (int)sizeof(b) - 60; i--) { const fg_e *e = &fg_d[(i - 1u) % FG_N];
                        int32_t d = (int32_t)(fx44_t - e->t); if (d < 0) continue; if (d > 1000) break;
                        n += snprintf(b + n, sizeof(b) - n, " | fio d %d %s %s n %d", (int)d, on[e->op < 5 ? e->op : 0], e->task, e->op == 3 ? (int)e->a2 : 0); k++; } }
                n += snprintf(b + n, sizeof(b) - n, "\n");
                FIO_WriteFile(f, b, n); FIO_CloseFile(f); le = fx44_ep; } } }
    {   static int done = 0; static uint32_t lg = 0;   /* FX42: kruh pri 1. zviseni + vzdani rearm */
        if (fx42_giveup != lg && fio_ok()) { FILE *f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT");
            if (f) { char b[100]; int n = snprintf(b, sizeof(b), "t=%d FX42 REARM NEPOMOHL (3×) epizoda %d | rearm ok %d\n", (int)now, (int)fx42_giveup, (int)fx39_rw); FIO_WriteFile(f, b, n); FIO_CloseFile(f); lg = fx42_giveup; } }
        if (fx42_have && !done && fio_ok()) { done = 1; FILE *f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT");
            if (f) { static char b[4400]; int n = snprintf(b, sizeof(b), "t=%d FX42 KRUH 48 snimku (dt_us ch4st ch4p p13 p14 0A r c hang | sl = us od startu RAW slurpu, n = startu za snimek):\n", (int)now);
                for (int i = 0; i < FX42_N && n < (int)sizeof(b) - 80; i++) { fx42_e *e = &fx42_d[i];
                    n += snprintf(b + n, sizeof(b) - n, " %d %d %x %x %x %x %d %d %d sl %d n%d b%d W%d%s R%d%s\n", i ? (int)(e->t - fx42_d[i - 1].t) : 0, e->ch4st, (unsigned)e->ch4p, (unsigned)e->p13, (unsigned)e->p14, (unsigned)e->p0a, e->r, e->c, e->h, (int)e->sl, e->sln, e->sb, e->w7, e->wp == 1 ? "A" : e->wp == 2 ? "B" : "-", e->r7, e->rp == 1 ? "A" : e->rp == 2 ? "B" : "-"); }
                FIO_WriteFile(f, b, n); FIO_CloseFile(f); } } }
    {   /* FX63: kruh snimku se sadami pyramidy (W = AllocateWrite sel 7, R = GetRead sel 7; pocet za snimek + sada A/B) */
        for (int k = 0; k < 2; k++) if ((fx63_have & ~fx63_done & (1u << k)) && fio_ok()) { FILE *f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT");
            if (f) { static char b[5200]; int n = snprintf(b, sizeof(b), "t=%d FX63 KRUH %s t=%d | posl. W7 lr %x %s | R7 lr %x %s (dt_us ch4st ch4p p13 p14 0A r c hang sl n b W R):\n",
                         (int)now, k ? "LAGGY (pyramida po dvou)" : "ZDRAVY", (int)fx63_t[k], (unsigned)py_w7_lr, py_w7_task, (unsigned)py_r7_lr, py_r7_task);
                for (int i = 0; i < FX42_N && n < (int)sizeof(b) - 110; i++) { fx42_e *e = &fx63_d[k][i];
                    n += snprintf(b + n, sizeof(b) - n, " %d %d %x %x %x %x %d %d %d sl %d n%d b%d W%d%s R%d%s\n", i ? (int)(e->t - fx63_d[k][i - 1].t) : 0, e->ch4st, (unsigned)e->ch4p,
                                  (unsigned)e->p13, (unsigned)e->p14, (unsigned)e->p0a, e->r, e->c, e->h, (int)e->sl, e->sln, e->sb,
                                  e->w7, e->wp == 1 ? "A" : e->wp == 2 ? "B" : "-", e->r7, e->rp == 1 ? "A" : e->rp == 2 ? "B" : "-"); }
                FIO_WriteFile(f, b, n); FIO_CloseFile(f); }
            fx63_done |= 1u << k; } }
    {   static uint32_t lh = 0;   /* FX41b: snimky bloku 0x13/0x14 */
        if ((fx41_have & ~lh) && fio_ok()) { FILE *f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT");
            if (f) { static char b[1400]; for (int k = 0; k < 2; k++) if ((fx41_have & ~lh) & (1u << k)) { int n = snprintf(b, sizeof(b), "t=%d FX41b BLOK %s t=%d | c %x h18 %x\n  13:", (int)now,
                         k ? "VISI" : "ZDRAVY", (int)fx41_t[k], (unsigned)fx41_blk[k][64], (unsigned)fx41_blk[k][65]);
                     for (int i = 0; i < 32; i++) n += snprintf(b + n, sizeof(b) - n, " %x", (unsigned)fx41_blk[k][i]);
                     n += snprintf(b + n, sizeof(b) - n, "\n  14:"); for (int i = 0; i < 32; i++) n += snprintf(b + n, sizeof(b) - n, " %x", (unsigned)fx41_blk[k][32 + i]);
                     n += snprintf(b + n, sizeof(b) - n, "\n"); FIO_WriteFile(f, b, n); }
                FIO_CloseFile(f); lh = fx41_have; } } }
#endif   /* LVFIX_DIAG */
    {   static uint32_t ln = 0;   /* FX40: kazde vypnuti patche ⇒ radek s duvodem */
        if (fx40_n != ln && fio_ok()) { FILE *f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT");
            if (f) { char b[140]; int n = snprintf(b, sizeof(b), "t=%d FX40 PATCH VYP #%d duvod %d (1 off 2 nativ 3 vypinac 4x zoom 6 vypinani 5 pojistka) t=%d geo pred %d | dispsize %d menu %d\n",
                     (int)now, (int)fx40_n, (int)fx40_why, (int)fx40_t, (int)(int32_t)fx40_geo, (int)lv_dispsize, (int)gui_menu_shown()); FIO_WriteFile(f, b, n); FIO_CloseFile(f); ln = fx40_n; } } }
#if LVFIX_DIAG   /* CL1: mereni odlozeno (vychozi 0) */
    {   static uint32_t lw = 0;   /* FX39: kazde nove previnuti 0x13/0x14 ⇒ 1 radek (FIO jen z rl_task, ne z hacku) */
        uint32_t w = fx39_rw + fx39_fail;
        if (w != lw && fio_ok()) { FILE *f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT");
            if (f) { char b[120]; int n = snprintf(b, sizeof(b), "t=%d FX39 SSLT REARM ok %d fail %d (posledni t=%d) | ch4 %x fz %d\n", (int)now, (int)fx39_rw, (int)fx39_fail,
                     (int)fx39_t, (unsigned)MEM(0xC0F04408u), (int)wd_frozen); FIO_WriteFile(f, b, n); FIO_CloseFile(f); lw = w; } } }
    {   /* FX48 (07.10., user: po jednom prepnuti 3x3 → 1x3 4.1K horsi fps) — PASIVNE, bez zasahu: pri kazde zmene 6804 do FIRE rezimu
         * (crop_rec prepina pres zoom x1→x5→x1 ⇒ lv zustava 1 ⇒ kontrola zdravi PL80 na hrane lv 0→1 NEbezi) zapsat 20 s osy + slozky
         * fire_healthy v +3 s a +12 s a stav kontroly pr. Rozlisi: FIRE nezdravy (full < 20 pri sw 24) vs displej (lcd < sw pri full 24). */
        static uint32_t l6804 = 0, st = 0, i0 = 0, ep = 0; static char hb[2][170];
        if (ht_n) { ht_t *e = &ht[(ht_n - 1u) % HT_N];
            if (e->r6804 != l6804) { if (!st && DBG(DBG_FIRE) && lvfix_on && e->r6804 != LVFIX_R6804_NAT && l6804) { st = 1; i0 = ht_n - 1u; ep++; } l6804 = e->r6804; } }
        if (st && st <= 2u && ht_n - i0 >= (st == 1u ? 3u : 12u)) {
            snprintf(hb[st - 1u], sizeof(hb[0]), "+%ds armed %d decl %d full/s %d rows %d frozen %d half %d pyr %d he %d dl %d | pr st %d n %d why %x full0 %x b %d",
                     st == 1u ? 3 : 12, (int)pset_armed, decl_gate(), (int)dv_s_full, (int)dv_lastrows, (int)wd_frozen, (int)fz_half, (int)pyr_rep_s, ht_n ? (int)ht[(ht_n - 1u) % HT_N].he : -1, ht_n ? (int)ht[(ht_n - 1u) % HT_N].dl : -1, (int)pr_state, (int)pr_n, (unsigned)pr_why, (unsigned)pr_full0, (int)pr_bounce);
            st++; }
        if (st == 3u && ht_n - i0 > HT_N - 1u) st = 0;   /* kruh mezitim prepsan (menu otevrene dlouho) ⇒ epizodu zahodit */
        if (st == 3u && ht_n - i0 >= 21u && !gui_menu_shown() && fio_ok()) { st = 0;
            FILE *f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT");
            if (f) { static char b[1600]; int n = snprintf(b, sizeof(b), "t=%d FX48 VSTUP FIRE #%d %s | 6804 %x orez %d | t sw full lcd dvd fz:", (int)now, (int)ep, LVFIX_BUILD,
                         (unsigned)ht[i0 % HT_N].r6804, (int)eeko_crop_on);
                for (uint32_t i = i0; i < i0 + 21u && n < (int)sizeof(b) - 40; i++) { ht_t *e = &ht[i % HT_N];
                    n += snprintf(b + n, sizeof(b) - n, " %d:%d/%d/%d/%d/%d", (int)(e->t / 1000u), e->sw, e->full, e->lcd, e->dvd, e->fz); }
                n += snprintf(b + n, sizeof(b) - n, "\n  %s\n  %s\n", hb[0], hb[1]);
                FIO_WriteFile(f, b, n); FIO_CloseFile(f); } } }
    {   static int done = 0;   /* FX36: osa plynulosti 1× po 32 s (jakykoli rezim) — 16:9 orez vs 2.46 vs nativ stejnym buildem */
        if (!done && DBG(DBG_SMOOTH) && ht_n >= 32u && lv && !gui_menu_shown() && fio_ok()) { done = 1;
            FILE *f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT");
            if (f) { static char b[4000]; uint32_t ssw = 0, sfu = 0, slc = 0, sdd = 0, mlc = 255; int n = 0;
                n += snprintf(b + n, sizeof(b) - n, "t=%d FX36 PLYNULOST %s | 6804 %x orez %d geo %d | t sw full lcd dvd fz s13 s14 r13 r14 m18 c13 c14 rw:\n", (int)now, LVFIX_BUILD,
                              (unsigned)shamem_read(0xC0F06804u), (int)eeko_crop_on, te2_geo);
                for (uint32_t i = ht_n - HT_N; i < ht_n; i++) { ht_t *e = &ht[i % HT_N];
                    ssw += e->sw; sfu += e->full; slc += e->lcd; sdd += e->dvd; if (e->lcd < mlc) mlc = e->lcd;
                    n += snprintf(b + n, sizeof(b) - n, " %d:%d/%d/%d/%d/%d/%d/%d/%d/%d/%d/%d/%d/%d", (int)(e->t / 1000u), e->sw, e->full, e->lcd, e->dvd, e->fz, e->s13, e->s14, e->r13, e->r14, e->m18, e->c13, e->c14, e->rw); }
                n += snprintf(b + n, sizeof(b) - n, "\n  SOUCET 30 s: sw %d full %d lcd %d (min %d/s) dvd %d\n", (int)ssw, (int)sfu, (int)slc, (int)mlc, (int)sdd);
                FIO_WriteFile(f, b, n); FIO_CloseFile(f); } } }
#endif   /* LVFIX_DIAG */
    if (!DBG(DBG_FREEZE) || !hd_since || hd_log || now - hd_since < 5000u) return;
    hd_log = 1;
    bs_regs_log("LV FREEZE (CL3)");
    FILE *f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT"); if (!f) return;
    static char b[5400]; int n = 0;
    for (int k = 0; k < 5; k++) n += snprintf(b + n, sizeof(b) - n, "  %s\n", hd_line[k]);
    /* FX4 (#8, pasivne): datova cesta senzor→prepro stoji? STOP list dava prepro vstup do resetu (08020/08090/08130/08180 = 0x80000000),
     * START ho uvolni. Stin (co se naposled zapsalo) v okamziku zamrzu. */
    n += snprintf(b + n, sizeof(b) - n, "  FX4 prepro stin:");
    {   static const uint32_t pr[] = { 0xC0F08000u, 0xC0F0800Cu, 0xC0F08020u, 0xC0F08090u, 0xC0F08130u, 0xC0F08180u, 0xC0F08184u, 0xC0F08BF0u, 0xC0F05020u, 0xC0F05024u };
        for (unsigned q = 0; q < sizeof(pr) / sizeof(pr[0]); q++) n += snprintf(b + n, sizeof(b) - n, " %x=%x", (unsigned)(pr[q] & 0xFFFFFu), (unsigned)shamem_read(pr[q])); }
    n += snprintf(b + n, sizeof(b) - n, "\n  CL8 osa (t_ms menu gm lv|pau<<1|rec<<2 sw full fz ch4st ch4p ch4sz 6804 | FX36 lcd dvd | FX37 s13 s14 p13 | FX38 r13 r14 m18 p14 h18 c13 c14 | FX39 rw):\n");
    uint32_t i0 = ht_n > HT_N ? ht_n - HT_N : 0;
    for (uint32_t i = i0; i < ht_n && n < (int)sizeof(b) - 90; i++) { ht_t *e = &ht[i % HT_N];
        n += snprintf(b + n, sizeof(b) - n, "  %d %d %d %d %d %d %d %x %x %x %x | %d %d | %d %d %x | %d %d %d %x %x %d %d | %d\n", (int)e->t, e->menu, e->gm, e->lvp, e->sw, e->full, e->fz,
                      (unsigned)e->ch4st, (unsigned)e->ch4p, (unsigned)e->ch4sz, (unsigned)e->r6804, e->lcd, e->dvd, e->s13, e->s14, (unsigned)e->p13,
                      e->r13, e->r14, e->m18, (unsigned)e->p14, (unsigned)e->h18, e->c13, e->c14, e->rw); }
    if (n >= (int)sizeof(b)) n = (int)sizeof(b) - 1;
    FIO_WriteFile(f, b, n); FIO_CloseFile(f);
}
/* ═══ API PRO lvplay (prehravac MLV, samostatny modul od 05.10.) — lvfix_api.h ═══════════════════════════════════════════
 * Prehravac ridi sezeni pres tyto funkce; lvfix o nem vi jen pres ps (stav) a cl (tick, release, log). */
static unsigned int lvfix_keypress(unsigned int key)   /* PL83 zamek „Saving“ + CL2 hlidac REC; klavesy prehravace resi lvplay (je za lvfix) */
{
    if (ps.on || (ps.ui_lock && key)) return 1;   /* sezeni / obrazovka Loading prehravace: klavesy patri lvplay */
    if ((key == MODULE_KEY_LV || key == MODULE_KEY_REC) && !gui_menu_shown() && rr_busy((uint32_t)get_ms_clock())) { NotifyBox(1200, RR_TEXT); return 0; }   /* PL83/PL84 */
    if ((key == MODULE_KEY_LV || key == MODULE_KEY_REC) && RECORDING) { hm_key(key); return 1; }   /* R0: zastaveni klipu nikdy neblokovat (1x1 i jinde) */
    if (lv && !gui_menu_shown() && is_movie_mode() && &crop_zm && crop_zm && &crop_zm_xreq && lv_dispsize == 10 && key == MODULE_KEY_PRESS_ZOOMIN) {   /* FX180: 10× + lupa ⇒ rovnou cely zaber */
        a1t_zb = 1; a1t_zb_t0 = (uint32_t)get_ms_clock(); crop_zm_xreq = 1; return 0;   /* jen priznaky (pravidlo 4); crop_rec 10× → 5× v pollingu */
    }
    if (lv && !gui_menu_shown() && is_movie_mode() && &crop_zm && crop_zm && (key == MODULE_KEY_LV || key == MODULE_KEY_REC)) { a1a_nrec++; NotifyBox(2000, "3.3K: REC not available yet"); return 0; }   /* FX178: 5×/10× */
    if (lv && !gui_menu_shown() && is_movie_mode() && &crop_cm_norec && crop_cm_norec && (key == MODULE_KEY_LV || key == MODULE_KEY_REC)) {   /* FX191: 1x1; R0: test REC jen Fast/Half + 3.5K Centre, jen CF */
        const char *no = r0_rec_no();
        if (no) { a1a_nrec++; r0_nno++; NotifyBox(3000, "%s", no); return 0; }
        r0_nok++; hm_key(key); return 1;   /* mlv_lite spusti klip; a1 dolu v PREPARING (r0_rec_cbr) */
    }
    if (lv && !gui_menu_shown() && is_movie_mode() && x5_full(x5_act())) {   /* FX170 I2: „3.3K full“ — jen priznaky (pravidlo 4), cekani a uklid dela automat v rl_task */
        if (key == MODULE_KEY_PRESS_ZOOMIN && lv_dispsize == 5 && &crop_zm_req && &crop_zm && !crop_zm) {   /* FX178: celý záběr ⇒ nativni 5× (crop_rec); klavesa Canonu NEjde */
            a1t_zb = 1; a1t_zb_t0 = (uint32_t)get_ms_clock();   /* FX179: cerno hned od stisku */
            crop_zm_req = 1; a1a_kkey = key; a1a_tk = (uint32_t)get_ms_clock() | 1u; a1a_kreq = 1;
            if (a1e_on) a1e_stop_req();
            return 0;
        }
        if (a1a_en && (key == MODULE_KEY_MENU || key == MODULE_KEY_PLAY || key == MODULE_KEY_PRESS_ZOOMIN)) {
            a1a_kkey = key; a1a_tk = (uint32_t)get_ms_clock() | 1u; a1a_kreq = 1;
            if (a1e_on) a1e_stop_req();   /* hak STOP x5 dobehne snimek (e2_finish) driv, nez Canon LV zastavi / prepne zoom */
        }
    }
    hm_key(key);   /* CL2 */
    return 1;
}
static void api_set_client(const struct lvfix_client *c) { cl = c; }
static int api_fire_on(void) { return lvfix_on; }
static int api_fire_cfg(void) { return lvfix_cfg; }
static int api_tgt13(void) { return lvfix_tgt13(); }
static int api_armed(void) { return pset_armed; }
static int api_healthy(void) { return fire_healthy(); }
static int api_fire_mode(uint32_t r6804) { return IS13V(r6804); }   /* MD2 */
static int api_hivt_ready(void) { return hivt_ready; }
static void api_fire_stats(uint32_t *full, uint32_t *rows, uint32_t *armed) { *full = dv_s_full; *rows = dv_lastrows; *armed = pset_armed; }
static int api_fb_bounce(void) { return fb_by_bounce; }
static int api_fio_ok(void) { return fio_ok(); }
static void api_hw_mode(int kind) { hg = kind == LVM_NAT ? &hg_nat : &hg_13; hr_step = 1; }
static void api_hw_rd(uint32_t step, int32_t row0)   /* DC2 */
{
    if (step < 1u || step > 5u) step = 1u;
    if (step != hr_step || row0 != hr_row0) SP("DC2 hw_rd: krok %d -> %d, row0 %d -> %d (snimku decimovano %d, mimo RAM %d)\n", (int)hr_step, (int)step, (int)hr_row0, (int)row0, (int)hr_n, (int)hr_skip);
    hr_row0 = row0; hr_step = step;
}
static int api_nat_enter(char *msg, int n)   /* PL87: nativni geometrie ze stinu (PRED jakymkoli nasim zapisem) + nauceni sad pyramidy ze zprav developu */
{
    pn_80 = (uint32_t)shamem_read(0xC0F38080u); pn_88 = (uint32_t)shamem_read(0xC0F38088u); pn_90 = (uint32_t)shamem_read(0xC0F38090u); pn_94 = (uint32_t)shamem_read(0xC0F38094u);
    uint32_t H = PN_H();
    SP("NATIV 1080p (PL87): 6804 %x | stin IN-A 38080 %x 38088 %x 38090 %x 38094 %x ⇒ H %d | pad 38080 %x 38088 %x 38094 hi %x | RD %d r. | 2D324+18 %x p1 %x p2 %x\n",
       (unsigned)shamem_read(0xC0F06804u), (unsigned)pn_80, (unsigned)pn_88, (unsigned)pn_90, (unsigned)pn_94, (int)H, (unsigned)tb_80(), (unsigned)tb_88(), (unsigned)tb_94hi(), (int)(H + 62u),
       (unsigned)MEM(0x0002D324u + 0x18u), (unsigned)MEM(0x0002D324u + 0x24u), (unsigned)MEM(0x0002D324u + 0x28u));
    if (H < 1000u || H > 1400u || (pn_80 >> 16) + 3u != H || (pn_80 & 0xFFFFu) != 2u || pn_90 != 0u) {   /* jiny vztah nez v 1x3 ⇒ nesahat na LV */
        snprintf(msg, n, "1080p LiveView: unexpected IN-A %x/%x", (unsigned)pn_80, (unsigned)pn_94); return 0; }
    pn_nL = 0; pn_span = 0; pn_prev = pn_same = pn_chg = pn_eq = 0; pn_dn = 0; pn_learn = 1;
    { uint32_t t = (uint32_t)get_ms_clock(); while (pn_nL < 2u && (uint32_t)get_ms_clock() - t < 1500u) msleep(20); }
    pn_learn = 0;
    if (pn_nL == 2u) { uint32_t d = pn_L0[1] > pn_L0[0] ? pn_L0[1] - pn_L0[0] : pn_L0[0] - pn_L0[1]; pn_span = d <= 0x6000000u ? d : 0u; }
    SP("NATIV sady pyramidy: nauceno %d | L0 A %x B %x | rozpeti %x%s\n", (int)pn_nL, (unsigned)pn_L0[0], (unsigned)(pn_nL > 1u ? pn_L0[1] : 0u), (unsigned)pn_span,
       pn_nL < 2u ? " ⇒ BEZ substituce developu" : "");
    return 1;
}
static uint32_t api_nat_H(void) { return PN_H(); }
static void api_nat_report(void)   /* PL88: denik sad (STOP = c13 ⇒ sada Shreku; DEV = zprava developu L0 ⇒ ktera sada, substituce) */
{
    SP("NATIV SADY: STOP stejna sada %d x, zmena %d x ⇒ Shrek %s | substituce poli %d\nNATIV DENIK (t_us typ hodnota sada/nsub/same):", (int)pn_eq, (int)pn_chg,
       pn_chg > pn_eq ? "STRIDA (develop cte minulou, bez substituce)" : "STOJI (substituce)", (int)e42_sub);
    for (uint32_t i = 0; i < pn_dn; i++) SP("%s%d %s %x %d/%d/%d", (i % 4u) ? " | " : "\n", (int)(pn_dt[i] & 0x7FFFFFFFu), (pn_dt[i] >> 31) ? "DEV" : "STOP", (unsigned)pn_dv[i],
                                            (int)(pn_dx[i] & 0xFFu), (int)((pn_dx[i] >> 8) & 0xFFu), (int)(pn_dx[i] >> 16));
    SP("\n");
}
#if LVFIX_DIAG   /* CL1: mereni odlozeno (vychozi 0) */
/* FX69 (09.10. noc, T1: po JAKEMKOLI prehrani jsou vsechny dalsi nahravky prazdne az do restartu — snimky stejne velke = 5 b/px;
 * REC pred prehranim OK). Kandidat: Setup dekoderu v zivem LV meni pripojeni EDMAC / PACK32 (connection 0 = LV RAW, z nej ch4 → mlv_lite)
 * a po dekodu se vraci jen 8 registru (dlv_r) ⇒ CO ZUSTANE JINAK? OTISK 768 stinu (C0F05000.., C0F05200.., C0F37000.., C0F08000..)
 * + citace napajeni bloku zamku (RAM 0x4F320..0x4F35C). Reference: LV pred 1. prehranim (start sezeni) a 1. REC (+1 s), kdyz jeste
 * nic nehralo. Srovnani: 8 s po kazdem prehrani (vs LV ref) a 1 s po startu kazdeho REC (vs REC ref). Zapis do BOOTFIX az mimo REC.
 * Chovani beze zmeny. */
#define OT69_N 896   /* FX71: + stin RABBIT C0F13000..C0F131FC (FX69 ho nesledoval) */
static uint32_t ot69_reg(int i) { return i < 64 ? 0xC0F05000u + 4u * (uint32_t)i : i < 128 ? 0xC0F05200u + 4u * (uint32_t)(i - 64)
                                       : i < 384 ? 0xC0F37000u + 4u * (uint32_t)(i - 128) : i < 768 ? 0xC0F08000u + 4u * (uint32_t)(i - 384)
                                       : 0xC0F13000u + 4u * (uint32_t)(i - 768); }
/* FX71b: ZADNE prime cteni MMIO RABBIT/JP57 (FX71 = zamrznuti) — jen stin */
typedef struct { uint32_t v[OT69_N], rc[16], r6804, t; int have; } ot69_t;
static ot69_t ot69_lv, ot69_rec;   /* reference: LV pred 1. prehranim, 1. REC pred prehranim */
static int ot69_played = 0; static uint32_t ot69_rec_t = 0, ot69_after_t = 0;
static char ot69_pend[2400]; static int ot69_pend_n = 0;
static void ot69_take(ot69_t *r)
{
    for (int i = 0; i < OT69_N; i++) r->v[i] = (uint32_t)shamem_read(ot69_reg(i));
    for (int k = 0; k < 16; k++) r->rc[k] = MEM(0x4F320u + 4u * (uint32_t)k);
    r->r6804 = (uint32_t)shamem_read(0xC0F06804u); r->t = (uint32_t)get_ms_clock(); r->have = 1;
}
static void ot69_diff(const char *kde, const ot69_t *r, const char *rn)
{
    if (!r->have || ot69_pend_n > (int)sizeof(ot69_pend) - 200) return;
    char *b = ot69_pend + ot69_pend_n; int cap = (int)sizeof(ot69_pend) - ot69_pend_n - 2, cnt = 0;
    uint32_t m = (uint32_t)shamem_read(0xC0F06804u);
    int n = snprintf(b, cap, "t=%d FX69 OTISK %s | 6804 %x vs ref %s (t=%d, 6804 %x)%s | lisi se (reg:ted(ref)):", (int)get_ms_clock(), kde, (unsigned)m, rn, (int)r->t,
                     (unsigned)r->r6804, m != r->r6804 ? " JINY REZIM" : "");
    for (int i = 0; i < OT69_N; i++) { uint32_t v = (uint32_t)shamem_read(ot69_reg(i)); if (v == r->v[i]) continue;
        if (++cnt <= 60 && n < cap - 40) n += snprintf(b + n, cap - n, " %x:%x(%x)", (unsigned)(ot69_reg(i) & 0xFFFFFu), (unsigned)v, (unsigned)r->v[i]); }
    for (int k = 0; k < 16; k++) { uint32_t v = MEM(0x4F320u + 4u * (uint32_t)k); if (v != r->rc[k] && n < cap - 40) n += snprintf(b + n, cap - n, " rc%x:%d(%d)", (unsigned)(0x4F320u + 4u * (uint32_t)k), (int)v, (int)r->rc[k]); }
    n += snprintf(b + n, cap - n, " | celkem stinu %d\n", cnt);
    ot69_pend_n += n;
}
static void ot69_step(uint32_t now, int rec_start)   /* z rl_task */
{
    {   static int on_prev = 0;
        if (ps.on && !on_prev) { ot69_played = 1; }
        if (!ps.on && on_prev) ot69_after_t = now ? now : 1u;
        on_prev = ps.on; }
    if (rec_start) ot69_rec_t = now ? now : 1u;
    if (ot69_rec_t && now - ot69_rec_t >= 1000u) {
        ot69_rec_t = 0;
        if (!ot69_played && !ot69_rec.have) ot69_take(&ot69_rec);
        else if (ot69_rec.have) ot69_diff("REC +1 s", &ot69_rec, "1. REC");
        else ot69_diff("REC +1 s (REC ref neni)", &ot69_lv, "LV pred prehranim");
    }
    if (ot69_after_t && now - ot69_after_t >= 8000u && lv && !LV_PAUSED && lv_dispsize == 1 && !RECORDING && !ps.on) { ot69_after_t = 0; ot69_diff("po prehrani +8 s", &ot69_lv, "LV pred prehranim"); }
    if (s72_req && ot69_pend_n + (int)strlen(s72) < (int)sizeof(ot69_pend) - 2) { memcpy(ot69_pend + ot69_pend_n, s72, strlen(s72)); ot69_pend_n += (int)strlen(s72); s72_req = 0; }   /* FX72 */
    if (ot69_pend_n && fio_ok() && DBG(DBG_LOG)) { FILE *f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT"); if (f) { FIO_WriteFile(f, ot69_pend, ot69_pend_n); FIO_CloseFile(f); } ot69_pend_n = 0; }
}
#endif   /* LVFIX_DIAG */
static void api_session(int on)   /* sezeni prehravace: HW cesta „serie“ (ser_on), logy do souhrnu lvplay */
{
#if LVFIX_DIAG   /* CL1: mereni odlozeno (vychozi 0) */
    if (on && !ot69_lv.have) ot69_take(&ot69_lv);   /* FX69: reference LV pred 1. prehranim (LV jeste beze zmen) */
#endif   /* LVFIX_DIAG */
    if (on) { ser_vi = 0; ser_abort = 0; ser_nv = 1; ser_t_start = (uint32_t)get_ms_clock(); e43_set = 0; hr_step = 1; hr_n = 0; hr_skip = 0; hr_row0 = 0; sp_cl = cl != 0; ser_on = 1; }   /* PL87: e43 nezdedit z minuleho sezeni */
    else { if (hr_n || hr_skip) SP("DC2 sezeni: snimku decimovano %d, mimo RAM (bez decimace) %d\n", (int)hr_n, (int)hr_skip);
#if LVFIX_DIAG   /* CL1: mereni odlozeno (vychozi 0) */
           if (!s72_req) {   /* FX72: souhrn sezeni ⇒ BOOTFIX (ot69_step v rl_task) */
               int n = snprintf(s72, sizeof(s72), "t=%d FX72 SEZENI dekodu %d, citac 0x4F320.. jiny po Cleanupu %d x | 1. dekod pred/po:", (int)get_ms_clock(), (int)rc72_dec, (int)rc72_leak);
               for (int k = 0; k < 16 && n < (int)sizeof(s72) - 300; k++) if (rc72_pre[k] != rc72_post[k]) n += snprintf(s72 + n, sizeof(s72) - n, " rc%x:%d>%d", (unsigned)(0x4F320u + 4u * (uint32_t)k), (int)rc72_pre[k], (int)rc72_post[k]);
               n += snprintf(s72 + n, sizeof(s72) - n, " | 50F4 %x | RABBIT stin 1. pred %x %x %x %x %x %x, posl. po dekodu %x %x %x %x %x %x, jiny po dekodu %d z %d (FX73: jen diagnostika)\n",
                             (unsigned)shamem_read(0xC0F050F4u), (unsigned)rb71_first[0], (unsigned)rb71_first[1], (unsigned)rb71_first[2], (unsigned)rb71_first[3],
                             (unsigned)rb71_first[4], (unsigned)rb71_first[5], (unsigned)rb71_post[0], (unsigned)rb71_post[1], (unsigned)rb71_post[2], (unsigned)rb71_post[3],
                             (unsigned)rb71_post[4], (unsigned)rb71_post[5], (int)rb71_chg, (int)rb71_dec);
               s72_req = 1; }
#endif   /* LVFIX_DIAG */
           rc72_dec = 0; rc72_leak = 0;
           rb71_chg = 0; rb71_dec = 0; hr_step = 1; ser_on = 0; sp_cl = 0; }
}
static ser_var_t api_v;
static int api_stream_begin(const char *name, uint32_t frames) { api_v = ser_TB1; api_v.fl |= SV_SEQ; api_v.frames = frames; api_v.name = name; return ser_var_begin(&api_v); }
static void api_hw_status(uint32_t *arm, uint32_t *st, uint32_t *left, uint32_t *bounce_req) { *arm = e2_arm; *st = e2_state; *left = e3_left; *bounce_req = e6_bounce_req; }
static void api_hw_finish_soon(void) { if (e3_left > 1u) e3_left = 1u; }
static void api_hw_fast_stop(void)   /* PL31: OKAMZITE vypnout vsechna nase presmerovani (zadne cekani, zadny EDMAC abort, zadne FIO).
                                      * PL29/30 (jen e3_left=1) ⇒ substituce engio + HP timer 200 us (AbortEDmac ch4) bezely dal, kdyz Canon
                                      * zastavoval LV ⇒ fotak „vypnuty“, ale zaseknuty (nesel znovu zapnout bez baterky). */
{
    e38_cont = 0; e38_on = 0; e32_on = 0;   /* HP timer ochrany zdroje (AbortEDmac(4) kazdych 200 us) se sam zastavi */
    e2_arm = 0;
    if (TB_ON()) { hw_w(0xC0F3801Cu, 0x21u); hw_w(0xC0F38088u, tbr_88()); hw_w(0xC0F38080u, tbr_80()); hw_w(0xC0F38090u, tbr_90()); hw_w(0xC0F38094u, tbr_94()); }   /* PL87 */
    if (e3_route || e3_left || e2_state) {
        hw_w(0xC0F08060u, 0x80000000u); hw_w(0xC0F37270u, 0x80000000u); hw_w(0xC0F08070u, 0x80000000u);
        hw_w(0xC0F38808u, 0); hw_w(0xC0F38804u, 0x80000000u); hw_w(0xC0F38860u, 0);
        e2_finish();   /* jen zapisy registru + SSLT p1/p2 v RAM */
    }
    e2_state = 0; e3_left = 0; e3_route = 0; ser_fl = 0; ps.show = 0; ser_on = 0;
}
static int api_dec_paused(uint8_t *src_unc, uint32_t sz, uint8_t *dst_unc, uint32_t W, uint32_t H, uint32_t *tus, uint32_t *mask)   /* SER30 kalibrace: plny zamek, rozteč ze Setupu */
{
    uint32_t lk; int err, tl;
    dec_rdch = 0x2Bu; dec_wrch = 0x21u; dec_full = 1;
    int r = ser_decode(src_unc, sz, dst_unc, W, H, 1, 0, tus, &err, &tl, &lk);
    dec_full = 0; *mask = dec_mask;
    return r;
}
static uint32_t api_lv_sec(uint32_t k, uint32_t *o, int n)   /* FX74 / T2: sekundovy zaznam LV (kruh ht z hm_lv_step) — viz lvfix_api.h */
{
    uint32_t hn = ht_n;
    if (o && n > 0 && k + 1u < hn && hn - k <= HT_N) {   /* posledni zaznam (hn − 1) se prave muze plnit ⇒ jen starsi */
        const ht_t *e = &ht[k % HT_N];
        const uint32_t v[12] = { e->t, e->sw, e->full, e->lcd, e->s13, e->he, e->dl, e->fz, e->lvp, e->r6804, fx44_ep, e->s14 };
        for (int i = 0; i < n && i < 12; i++) o[i] = v[i];
    }
    return hn;
}
static void api_dec_diag(uint32_t *o, int n)   /* FX67: posledni dekod — viz lvfix_api.h */
{
    const uint32_t v[10] = { dec_dst, dec_wrch_used, dec_wrp0, dec_wrp, dec_wrr, dec_rdp, dec_rdr, dec_mask, dec_tl_n, dec_tl_us };
    for (int i = 0; i < n && i < 10; i++) o[i] = v[i];
}
static const struct lvfix_api lvfix_api_v1 = {
    .ver = LVFIX_API_VER, .ps = &ps, .set_client = api_set_client,
    .fire_on = api_fire_on, .fire_cfg = api_fire_cfg, .tgt13 = api_tgt13, .armed = api_armed, .healthy = api_healthy, .hivt_ready = api_hivt_ready,
    .fire_stats = api_fire_stats, .fb_bounce = api_fb_bounce, .lv_bounce = lv_bounce, .bars_burst = bars_burst, .fio_ok = api_fio_ok,
    .hw_mode = api_hw_mode, .nat_enter = api_nat_enter, .nat_H = api_nat_H, .nat_report = api_nat_report, .session = api_session,
    .stream_begin = api_stream_begin, .stream_poll = ser_var_poll, .stream_end = ser_var_end,
    .hw_status = api_hw_status, .hw_finish_soon = api_hw_finish_soon, .hw_emergency = ser_emergency, .hw_fast_stop = api_hw_fast_stop,
    .lv_check = ser_check, .lv_reinit = ser_bounce, .dec_live = ser_dec_live, .dec_paused = api_dec_paused,
    .hw_rd = api_hw_rd, .fire_mode = api_fire_mode, .dec_diag = api_dec_diag, .lv_sec = api_lv_sec,
};
const struct lvfix_api *lvfix_get_api(int ver) { return ver == LVFIX_API_VER && !lvfix_blocked ? &lvfix_api_v1 : 0; }
static void ser_info(char *b, int n) { snprintf(b, n, "%s", ser_stat); }   /* DBG: RINFO v lvdbg */
/* PLAY15 — ZAZNAMNIK CANON PAMETOVE CESTY: vicenasobna expozice (foto) pouziva EekoRshdShrekPathForMulExp (ARM otevreni ff512f78).
 * Mereni > disasm: zaznamenat KAZDY ARM zapis do C0F05/08/37/38/42 (engio, EngDrvOuts, pair-listy) behem snimku mimo LV
 * + stin bloku C0F08/37/38 v LV (pred) a po zaznamu ⇒ presna pracovni sada Canonu k porovnani s nasim testem. */
static int m15_menu = 0; static volatile uint32_t m15_st = 0, m15_n = 0, m15_last = 0, m15_t0 = 0, m15_lvsnap = 0;
#define M15_CAP 20000u
static uint32_t *m15_buf = 0;
static uint32_t m15_s0[3][1024], m15_s1[3][1024];
static const uint32_t m15_blk[3] = { 0xC0F08000u, 0xC0F37000u, 0xC0F38000u };
static inline int m15_want(uint32_t r)
{
    uint32_t b = r & 0xFFFFF000u;
    if (ser_rec && (b == 0xC0F13000u || (r & 0xFFFF0000u) == 0xC0E20000u)) return 1;   /* SER11: + RABBIT + JPCORE */
    return b == 0xC0F05000u || b == 0xC0F08000u || b == 0xC0F37000u || b == 0xC0F38000u || b == 0xC0F42000u;
}
static void m15_note(uint32_t src, uint32_t r, uint32_t v)
{
    if (!m15_want(r)) return;
    uint32_t i = m15_n; if (i >= M15_CAP) return; m15_n = i + 1;
    uint32_t ms = (uint32_t)get_ms_clock(); m15_last = ms;
    m15_buf[3*i] = (ms - m15_t0) | (src << 28); m15_buf[3*i+1] = r; m15_buf[3*i+2] = v;
}
static void m15_snap(uint32_t (*d)[1024]) { for (int b = 0; b < 3; b++) for (int k = 0; k < 1024; k++) d[b][k] = (uint32_t)shamem_read(m15_blk[b] + 4u * k); }
static void m15_write(void)
{
    char fn[32]; uint32_t sz; int i;
    for (i = 0; i < 100; i++) { snprintf(fn, sizeof(fn), "ML/LOGS/LVM%02d.TXT", i); if (FIO_GetFileSize(fn, &sz) != 0) break; }
    if (i >= 100) return;
    FILE *f = FIO_CreateFile(fn); if (!f) return;
    static char b[4096]; int m = 0;
    m += snprintf(b + m, sizeof(b) - m, "PLAY15 zaznam Canon cesty: zapisu %d (strop %d), LV snimek stinu %d | M src(1 engio,2 list,3 edo) ms reg val\n", (int)m15_n, (int)M15_CAP, (int)m15_lvsnap);
    for (uint32_t k = 0; k < m15_n; k++) {
        m += snprintf(b + m, sizeof(b) - m, "M %d %d %x %x\n", (int)(m15_buf[3*k] >> 28), (int)(m15_buf[3*k] & 0x0FFFFFFFu), (unsigned)m15_buf[3*k+1], (unsigned)m15_buf[3*k+2]);
        if (m > (int)sizeof(b) - 64) { FIO_WriteFile(f, b, m); m = 0; }
    }
    for (int bl = 0; bl < 3; bl++) for (int k = 0; k < 1024; k++) {
        if (m15_s0[bl][k] == 0 && m15_s1[bl][k] == 0) continue;
        m += snprintf(b + m, sizeof(b) - m, "S %x %x %x\n", (unsigned)(m15_blk[bl] + 4u * k), (unsigned)m15_s0[bl][k], (unsigned)m15_s1[bl][k]);
        if (m > (int)sizeof(b) - 64) { FIO_WriteFile(f, b, m); m = 0; }
    }
    if (m) FIO_WriteFile(f, b, m);
    FIO_CloseFile(f);
    beep(); NotifyBox(4000, "Canon path log %s (%d)", fn, (int)m15_n);
}
static void m15_step(uint32_t now)   /* rl_task */
{
    if (!m15_menu) { if (m15_st == 2u) m15_st = 3; else if (m15_st != 3u) m15_st = 0; }
    if (m15_menu && m15_st == 0u) {
        if (!m15_buf) m15_buf = malloc(M15_CAP * 12u);
        if (!m15_buf) { NotifyBox(3000, "PLAY15: malloc fail"); m15_menu = 0; return; }
        m15_lvsnap = lv ? 1 : 0; if (lv) m15_snap(m15_s0);
        m15_n = 0; m15_st = 1;
    }
    if (m15_st == 1u && !lv && !gui_menu_shown()) { m15_t0 = now; m15_last = now; m15_st = 2; }
    if (m15_st == 2u && (m15_n >= M15_CAP || (m15_n > 0 && now - m15_last > 15000u) || now - m15_t0 > 180000u)) m15_st = 3;
    if (m15_st == 3u) { m15_snap(m15_s1); m15_write(); m15_st = 4; m15_menu = 0; }
    if (m15_st == 4u && !m15_menu) m15_st = 0;
}
static void edo_hook(uint32_t *regs, uint32_t *stack, uint32_t pc);
static uint32_t e7_t0 = 0, e7_tv = 0, e7_post = 0;   /* PLAY7 */
/* PL35: ODKLAD FIRE PO STARTU — pri bootu bezi LV nejdriv nativne (Canon si rozdeli pamet), FIRE az po lvfix_bootdly s,
 * pak 1× reinit LV (lv_bounce) ⇒ substituce se aplikuji. Jen pri prvnim LV po zapnuti. */
static CONFIG_INT("lvfix.bootdly2", lvfix_bootdly, 0);   /* 0 vyp, 1–3 s; PL36: default VYP (PL35 2 s ⇒ casteji pad RscMgr) */
static volatile uint32_t bd_lv0 = 0, bd_done = 0, bd_bounce = 0, bd_release_t = 0;
/* PL37: PAD RscMgr Memory.c:568 = prepsana hlavicka haldy ExMem1 po konci LV (Add) — report /ml_5d/REPORT_FIRE_PAMET.md.
 * (a) HLIDAC HALD (jen cte): podpis +0x28 == MEM(MEM(0x24D3C)+4); ExMem1 U0–U3 jen pri lv==0, mlv_lite haldy vzdy; neshoda po shode
 *     ⇒ pipnuti + ML/LOGS/HEAPBAD.TXT (16 slov hlavicky + ukazatele kanalu 04/0A/13/14/15/18) — obsah prozradi pachatele.
 * (b) T3 DMA STRAZ: hacek AddExMem1UnitToShootMemoryObject 0xFF1FA244 (RscMgr, pred vznikem haldy) ⇒ AbortEDmac kanalu s ukazatelem
 *     v 0x4AE00000–0x55000000, kratke cekani bez msleep (≤5 ms). */
static int dg_on = 0, dg_ret = -99;
static volatile uint32_t dg_calls = 0, dg_aborts = 0, dg_mask_lo = 0, dg_mask_hi = 0, dg_wait_max = 0;
static uint32_t edm_base(uint32_t ch) { return (ch >> 4 == 0 ? 0xC0F04000u : ch >> 4 == 1 ? 0xC0F26000u : 0xC0F30000u) + ((ch & 0xFu) << 8); }
static inline int dg_inrange(uint32_t p) { p &= 0x3FFFFFFFu; return p >= 0x0AE00000u && p < 0x15000000u; }
static void dg_hook(uint32_t *regs, uint32_t *stack, uint32_t pc)
{
    dg_calls++;
    if (!dg_on) return;
    for (uint32_t ch = 0; ch < 0x30u; ch++) { uint32_t b = edm_base(ch); if ((MEM(b) & 1u) && dg_inrange(MEM(b + 8u))) { AbortEDmac(ch); dg_aborts++; if (ch < 32u) dg_mask_lo |= 1u << ch; else dg_mask_hi |= 1u << (ch - 32u); } }
    uint32_t t0 = (uint32_t)get_us_clock(), busy = 1;
    while (busy && (uint32_t)get_us_clock() - t0 < 5000u) { busy = 0; for (uint32_t ch = 0; ch < 0x30u; ch++) { uint32_t b = edm_base(ch); if ((MEM(b) & 1u) && dg_inrange(MEM(b + 8u))) { busy = 1; break; } } }
    uint32_t w = (uint32_t)get_us_clock() - t0; if (w > dg_wait_max) dg_wait_max = w;
}
static const uint32_t hw_heads[8] = { 0x4AE00000u, 0x4D600000u, 0x50000000u, 0x52800000u, 0x56000000u, 0x58800000u, 0x5B000000u, 0x5D800000u };
static uint8_t hw_ok[8]; static volatile uint32_t hw_checks = 0, hw_bad = 0, hw_bad_h = 0, hw_bad_t = 0, hw_bad_lv = 0;
static void heapwatch_step(uint32_t now)
{
    uint32_t sp = MEM(0x24D3Cu); if (sp < 0x1000u || sp >= 0x40000000u || (sp & 3u)) return;
    uint32_t sig = MEM(sp + 4u); hw_checks++;
    for (int i = 0; i < 8; i++) {
        if (i < 4 && lv) { hw_ok[i] = 0; continue; }   /* za LV patri ExMem1 LV (Sub) — zadna halda */
        int ok = MEM(hw_heads[i] + 0x28u) == sig;
        if (ok) { hw_ok[i] = 1; continue; }
        if (hw_ok[i] && !hw_bad) {   /* byla v poradku a ted neni ⇒ nekdo prepsal */
            hw_bad = 1; hw_bad_h = hw_heads[i]; hw_bad_t = now; hw_bad_lv = lv ? 1u : 0u;
            FILE *f = FIO_CreateFile("ML/LOGS/HEAPBAD.TXT");
            if (f) { char b[640]; int n = snprintf(b, sizeof(b), "HALDA %x PREPSANA t=%d lv=%d podpis %x | dg_on %d bars %d | hlavicka:", (unsigned)hw_heads[i], (int)now, (int)hw_bad_lv, (unsigned)sig, dg_on, bars_on_cfg);
                     for (int k = 0; k < 16; k++) n += snprintf(b + n, sizeof(b) - n, " %x", (unsigned)MEM(hw_heads[i] + 4u * (uint32_t)k));
                     static const uint32_t chs[6] = { 0x04u, 0x0Au, 0x13u, 0x14u, 0x15u, 0x18u };
                     n += snprintf(b + n, sizeof(b) - n, "\nkanaly (ch bezi ptr):");
                     for (int k = 0; k < 6; k++) { uint32_t bb = edm_base(chs[k]); n += snprintf(b + n, sizeof(b) - n, " %x:%d:%x", (unsigned)chs[k], (int)(MEM(bb) & 1u), (unsigned)MEM(bb + 8u)); }
                     n += snprintf(b + n, sizeof(b) - n, "\n"); FIO_WriteFile(f, b, n); FIO_CloseFile(f); }
            beep_times(3);
        }
        hw_ok[i] = 0;
    }
}
static void bootdly_step(uint32_t now)
{
    if (bd_done) return;
    if (!lvfix_cfg || !lvfix_bootdly) { lvfix_hold = 0; bd_done = 1; return; }
    if (!lv || LV_PAUSED) { bd_lv0 = 0; return; }
    if (!bd_lv0) { bd_lv0 = now ? now : 1u; return; }
    if (lvfix_hold && now - bd_lv0 >= (uint32_t)lvfix_bootdly * 1000u) { lvfix_hold = 0; bd_release_t = now; }
    if (!lvfix_hold && !bd_done && now - bd_release_t >= 200u) {
        if (RECORDING || gui_menu_shown()) return;   /* pockat */
        if (decl_gate()) { bd_bounce = lv_bounce(); if (!bd_bounce) return; }   /* uz bezi 1x3 x1 nativne ⇒ reinit s FIRE */
        bd_done = 1;
    }
}
/* PL54: DIAG Canon listy (Global Draw OFF: Canon kresli horni/dolni listu s audio metrem do BMP vrstvy).
 * Jen CTE: ktere indexy palety lezi v radcich list (dominantni index po radcich = kde je pozadi a kde lem)
 * + 4 nejcastejsi indexy v oblasti s hodnotou palety. Snimek se bere v LV mimo menu, zobrazi se v menu. */
extern uint32_t LCD_Palette[];
/* PL55: AUTOMATICKY zapis ML/LOGS/CBARnn.TXT (user: nic neopisovat) — 3 s a 12 s souvisleho LV mimo menu.
 * Jednorazovy zapis za behu (ne pri vypinani). Jen cte BMP vrstvu a paletu. */
int get_global_draw(void);
  

/* PL56: CANON 16:9 PRUHY (video, displej 3:2): CBAR00 = radky 0-33 idx 02 (03000000 krycí cerna) + 34-37 idx 2D
 * (03370000 seda linka), dole zrcadlove 442-445 / 446-479. User: odebrat linku, pozadi ~30 % kryti.
 * Paleta 02/2D sdileji jine UI ⇒ NEMENIT paletu, ale prebarvit pixely v pruzich (Canon je pri prekresleni vrati,
 * my je znovu prebarvime). Spoustec = seda linka 2D v sloupci x=2 (podpis Canon pruhu), jen prvnich/poslednich 120 r. */
static CONFIG_INT("lvfix.cbars", cbars_mode, 1);
 
/* PL57: geometrie pruhu po prvnim nalezu (konec horniho / zacatek dolniho) ⇒ hlidat i castecne prekresleni */
static volatile int cb_top_end = 0, cb_bot_beg = 480;
/* PL63 — CANON 16:9 LISTY PRES PALETU (bez ulohy, bez prebarvovani pixelu). PL57–61: uloha lvfix_cbars (10 ms) rozbijela REC
 * (ASSERT mlv_lite.c:2828), PL62 bez ni REC OK. CBAR00/01: v LV s Global Draw OFF pouzivaji indexy 02 (03000000) a 2D (03370000)
 * VYHRADNE lisy (24480 = 68 r. x 360, 2880 = 8 r. x 360) ⇒ jen v teto situaci prepnout 02/2D v palete na 00000000 (pruhledna),
 * jinak (menu ML/Canon, Global Draw ON, prehravac, boot screen) vratit. Kontrola v rl_task (100 ms), ZA REC NIC (paleta zustava). */
static CONFIG_INT("lvfix.cpal", cpal_mode, 1);   /* 0 = Canon, 1 = skryt pri Global Draw OFF */
  static uint32_t cpal_n = 0;
static MENU_UPDATE_FUNC(cpal_upd) { MENU_SET_RINFO("set %d", (int)cpal_n); }   /* kolikrat paleta prepsana (Canon ji vraci?) */

#include "lvfix_m0.inc"   /* M0 pasivni zaznamnik rezimu (06.10.) */
/* DBG OSD (08.10., user: vypisy debug na obrazovku) — z rl_task 2×/s v 1x3/nativ LV mimo menu/prehravac/uvodni obrazovku.
 * Zdroj = posledni sekunda osy ht (CL8/FX36/FX37) + hlidace Shrek/latence. Jen BMP text vlevo nahore, zadny zapis na kartu. */
static void dbg_osd_step(uint32_t now)
{
    static uint32_t lt = 0; static int shown = 0;
    int on = DBG(DBG_OSD) && lv && !LV_PAUSED && !gui_menu_shown() && !ps.on && !bs_active && ht_n;
    if (!on) { if (shown) { bmp_fill(COLOR_EMPTY, 0, 34, 720, 3 * 14); shown = 0; } return; }
    if (lt && now - lt < 500u) return;
    lt = now ? now : 1u; shown = 1;
    const ht_t *e = &ht[(ht_n - 1u) % HT_N]; int f = FONT(FONT_SMALL, COLOR_WHITE, COLOR_BLACK);
    bmp_printf(f, 8, 34, "%s%s a%d | sw %d full %d lcd %d | fz %d   ", lvfix_on ? "1x3" : "nat", eeko_crop_on ? " crop" : "", (int)pset_armed,
               e->sw, e->full, e->lcd, e->fz);
    bmp_printf(f, 8, 48, "SSLT hang %d s13 %d s14 %d | he %d dl %d | lat n %d max %d us %s   ", (int)fx44_ep, e->s13, e->s14, e->he, e->dl, (int)lat_n, (int)lat_smax, lat_task);
    if (DBG(DBG_OSD) >= 2) bmp_printf(f, 8, 62, "6804 %x rows %d | pr %d n %d | ch4 busy %d/%d ab %d fail %d   ", (unsigned)e->r6804, (int)dv_lastrows, (int)pr_state, (int)pr_n, (int)slw_busy, (int)slr_n, (int)slw_ab, (int)slw_to);
    lat_smax = 0;
}
static void rl_task(void *unused)
{
    int was = 0; uint32_t t0 = 0, ts = 0, t_recend = 0;
    fg_owner = (void *)current_task;   /* FX49 */
    for (;;) {
        RLPH(0); msleep(100); RLPH(1); pp_beat++;   /* FX68; FX82 tep pro sondu vypnuti */
        /* FX100: od vypinace rl_task JEN SPI (zadna kontrola zdravi FIRE / lv_bounce / hlidace / klient lvplay / logy / instalace hacku);
         * jedine: branu karty FX97 zavrit, az skonci REC (vypinac za REC). */
        if (fx_pwr_ev) { if (!kg_on && !RECORDING) kg_on = 1; continue; }
        ts_install(); fg_install(); fg_step();   /* FX49: hlidac karty (instalace az po zapnuti v lvdbg) — v okne vypinani HNED, pred vsemi ostatnimi kroky */
        RLPH(2); dbg_osd_step((uint32_t)get_ms_clock());   /* DBG OSD */
        con_step((uint32_t)get_ms_clock());   /* CON1: snimek konzole ML (az za kontrolou vypinace vyse) */
        int rec = RECORDING ? 1 : 0;
        uint32_t now = (uint32_t)get_ms_clock();
        sq_step(now);   /* FX79: osa vypnuti (prezije deinit) */
        RLPH(3); if (rec && lvfix_on) flk_apply(); else flk_restore();
        if (ply_arm && ply_n >= 6u) { ply_arm = 0; ply_write(); }   /* PLAY1 */
        /* PLAY2: menu ⇒ po zavreni menu +1 s ⇒ jednorazove E2 */
        { static uint32_t e2_mt = 0;
          if (e2_menu && !ser_on && !e2_arm && !e2_state && lv && !gui_menu_shown() && !RECORDING && lv_dispsize == 1) {
              if (!e2_mt) e2_mt = now;
              else if (now - e2_mt >= 1000u) {
                  { char fn[32]; uint32_t sz; int i; for (i = 0; i < 100; i++) { snprintf(fn, sizeof(fn), "ML/LOGS/LVE%02d.TXT", i); if (FIO_GetFileSize(fn, &sz) != 0) break; }
                    e7_idx = i < 100 ? i : -1; e7_vn = e7_dn = 0; e7_t0 = now; e7_tv = now; for (int w = 0; w < 4; w++) e7_bt[w] = 0; e7_post = 0; }
                  e10_fill();
                  e38_cont = 1; if (!e38_loop) { e38_loop = 1; SetHPTimerAfterNow(200, e38_tick, e38_tick, 0); } msleep(100); if (!e39_fill()) NotifyBox(3000, "PLAY40: bez RAW bufferu");
                  e7_vsave(e7_t0);                                                    /* PLAY7: V0 = LCD pred testem */
                  pf_base_pre = pf_take(pf_pre); e7_dsave(pf_base_pre, e7_t0); pf_have = 1; RegisterEDmacCompleteCBR(E18_CH, e2_rd_done, 0); e2_rows_i = 0; e3_left = E3_FRAMES; e3_done = 0; d4_n = 0; d4_ply0 = ply_calls; e3_rdmin = 0xFFFFFFFFu; e3_rdmax = 0; e2_arm = 1; e2_menu = 0; e2_mt = 0; }
          }
          if (!ser_on && pf_have == 1u && e3_done >= 24u && e3_left) { pf_base_mid = pf_take(pf_mid); pf_have = 2; e7_dsave(pf_base_mid, e7_t0); e10_psave(0x4B600000u, e7_t0); e10_psave(0x50700000u, e7_t0); e31_ssave(); }
          if ((e2_arm || e3_left) && now - e7_tv >= 250u) { e7_tv = now; e7_vsave(e7_t0); }   /* PLAY7: LCD behem testu */
          if (e7_post && now - e7_post >= 1500u) { e7_post = 0; e7_vsave(e7_t0); e7_idx = -1; }   /* PLAY7: LCD 1,5 s po reinitu */   /* PLAY3b uprostred E3 */
          if (!ser_on && e2_state == 3u && e2_rows_i >= 4u) { UnregisterEDmacCompleteCBR(E18_CH); e7_vsave(e7_t0); e2_write(); e2_state = 0; e2_arm = 0; e39_buf = 0; e38_cont = 0;
              if (e6_bounce_req) { e6_bounce_req = 0; msleep(200); lv_bounce(); } e7_post = (uint32_t)get_ms_clock(); }   /* PLAY6 */
          if (!ser_on && e2_state == 9u) { e2_write(); e2_state = 0; e2_arm = 0; }
        }
        RLPH(4); bootdly_step(now);   /* PL35 */
        RLPH(5); heapwatch_step(now);   /* PL37 */
        RLPH(6); bootscr_step(now);   /* PL39 */
        RLPH(7); hm_step(now);        /* CL2: hlidac zaseknuti REC */
        RLPH(8); rl_beat = now ? now : 1u; hd_log_step(now);   /* CL3 */
        RLPH(9); m0_tick(now);        /* M0: 1× zapis kazdeho noveho rezimu LV */
        /* PL68: obnova FIRE po REC — 1: cekat na bezici LV; 2 s mereni (dv_s_* 1×/s); nezdravy ⇒ lv_bounce (MENU ⇒ zkouset do 10 s) */
        if (!pr_cbr && was && !RECORDING) { pr_state = 1; pr_t = now; pr_n++; pr_bounce = 0; pr_full0 = pr_rows0 = pr_full1 = 0; pr_why = 0; }   /* bez callbacku: konec RECORDING */
        /* PL80: tataz kontrola zdravi FIRE i po KAZDEM jinem startu LV (Crop mood restart 3x3 -> 1x3, Canon MENU) — dosud jen
         * po bootu (bs) a po REC. User 04.10. (PL79): po prepnuti do 1x3 se nahled seka = FIRE nabehl nezdrave (boot: 7–8 sn/s
         * ⇒ 1 reinit). Pri bootu resi bs (bs_active), po REC callback; tady hrana lv 0 -> 1 mimo ne. */
        {   static int lv_prev = 1;
            if (lv && !lv_prev && !bs_active && !RECORDING && !ps.on && lvfix_on && !pr_state) { pr_state = 1; pr_t = now; pr_n++; pr_bounce = 0; pr_full0 = pr_rows0 = pr_full1 = 0; pr_why = 0; }
            lv_prev = lv; }
        if (pr_state && RECORDING) pr_state = 0;                       /* novy klip driv nez obnova ⇒ nechat byt */
        if (pr_state && !lvfix_on) pr_state = 0;                       /* PL85: mimo 1x3 (3x3, OFF) neni FIRE co kontrolovat — driv
                                                                        * pr_state viselo do 10 s ⇒ „Saving“ (PL83 zamek) i LVR zapis ~10 s */
        if (pr_state == 1 && now - pr_t >= 2200u && lv && !LV_PAUSED && lvfix_on && lv_dispsize == 1) {
            int healthy = fire_healthy();
            if (!pr_full0) { pr_full0 = dv_s_full | 0x10000u; pr_rows0 = dv_lastrows; pr_why = (uint32_t)(!pset_armed) | ((uint32_t)!decl_gate() << 1) | ((uint32_t)(dv_s_full < FIRE_FULL_MIN) << 2) | ((uint32_t)(dv_lastrows < 2200u || dv_lastrows == 0xFFFFu) << 3) | ((uint32_t)wd_frozen << 4) | ((uint32_t)(pyr_bad_s >= PYR_BAD_SEC) << 5); pr_pyr0 = pyr_rep_s; }
            if (healthy) { pr_state = 0; pyr_watch_until = now + 8000u; }   /* FX64: trvale opakovani pyramidy (>= 3 s) potrebuje cas ⇒ hlidat dalsich 8 s (bez zamku REC) */
            else if (lv_bounce()) { pr_bounce = 1; pr_state = 2; pr_t = now; }
            else if (now - pr_t >= 10000u) pr_state = 0;              /* menu otevrene apod. ⇒ vzdat */
        }
        /* FX61 (08.10., FX60b: po KAZDEM REC 3/3 „duvod 20“ = pyramida po dvou ⇒ 1 reinit; kontrola po nem jen fps ⇒ user: po REC nahled
         * „delsi cas, mene fps“ = lag zustal). Po reinitu znovu cele zdravi (vc. pyramidy); nezdravy ⇒ dalsi reinit, max 3. */
        if (pr_state == 2 && now - pr_t >= 3000u) {
            pr_full1 = dv_s_full | 0x10000u; pr_pyr1 = pyr_rep_s;
            if (!fire_healthy() && pr_bounce < 3u && lv && !LV_PAUSED && !RECORDING && lvfix_on && lv_bounce()) { pr_bounce++; pr_t = now; }
            else pr_state = 0;
        }
        if (pr_state == 1 && now - pr_t >= 10000u) pr_state = 0;
        {   static int rb_prev = 0; int rb = rr_recend && rr_busy(now);   /* FX65: po REC hlidat az PO skonceni ukladani (FX64 okno vyprselo behem rr_busy) */
            if (rb_prev && !rb && lvfix_on) pyr_watch_until = now + 10000u;
            rb_prev = rb; }
#if LVFIX_DIAG   /* CL1: mereni odlozeno (vychozi 0) */
        if (pyr_watch_until && (int32_t)(pyr_watch_until - now) > 0 && !pr_state && (pyr_bad_s >= PYR_BAD_SEC || hede_bad_s >= 2u) && lv && !LV_PAUSED && !RECORDING && lvfix_on
            && lv_dispsize == 1 && !gui_menu_shown() && !ps.on) {
            pyr_watch_until = 0;
            {   char w[80]; snprintf(w, sizeof(w), "FX66 LAGGY jen zaznam (pyr %d/%ds, he+dl %ds)", (int)pyr_rep_s, (int)pyr_bad_s, (int)hede_bad_s); bs_regs_log(w); }
            /* FX66: BEZ restartu LV — FX65: 2 restarty po REC lag nespravily (zdravo az za ~30 s), jen pridaly vypadky; ted jen merit */ }
        {   static uint32_t lre = 0, due = 0; static int nax = 0;   /* FX66: OSA PO REC — 30 s po sekundach od konce klipu (bez zasahu) */
            if (rr_recend && rr_recend != lre) { lre = rr_recend; due = rr_recend + 28000u; }   /* kruh ht = 30 s ⇒ pokryje −2..+28 s */
            if (due && (int32_t)(now - due) >= 0 && nax < 6 && fio_ok() && DBG(DBG_LOG)) { due = 0; nax++;
                FILE *f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT");
                if (f) { static char b[2400]; int n = snprintf(b, sizeof(b), "t=%d FX66 OSA PO REC (konec REC t=%d) | s od konce: sw/full/lcd/pyr(s13)/he/dl/fz/lv:", (int)now, (int)lre);
                    for (uint32_t i = ht_n > HT_N ? ht_n - HT_N : 0; i < ht_n && n < (int)sizeof(b) - 48; i++) { const ht_t *e = &ht[i % HT_N];
                        if ((int32_t)(e->t - lre) < -2000) continue;
                        n += snprintf(b + n, sizeof(b) - n, " %d:%d/%d/%d/%d/%d/%d/%d/%d", (int)((int32_t)(e->t - lre) / 1000), e->sw, e->full, e->lcd, e->s13, e->he, e->dl, e->fz, e->lvp); }
                    n += snprintf(b + n, sizeof(b) - n, "\n"); FIO_WriteFile(f, b, n); FIO_CloseFile(f); } } }
        {   static int ok_done = 0;   /* FX65: reference registru ve zdravem stavu (1× za beh) pro srovnani s „LAGGY“ */
            if (!ok_done && is13_cache && ht_n > 30u && !RECORDING && !pr_state && pyr_bad_s == 0 && hede_bad_s == 0 && ht[(ht_n - 1u) % HT_N].he + ht[(ht_n - 1u) % HT_N].dl == 0)
            { ok_done = 1; bs_regs_log("FX65 ZDRAVY (stav pro srovnani)"); } }
#endif   /* LVFIX_DIAG */
        if (pyr_watch_until && (int32_t)(pyr_watch_until - now) <= 0) pyr_watch_until = 0;
        {   static uint32_t nb = 0;   /* PL83: hlaska po dobu pripravy po REC */
            static int shown = 0;   /* PL90: user — hlaska vpravo nahore v miste indikatoru nahravani mlv_lite (500,40), ne NotifyBox uprostred */
            static uint32_t lb = 0;   /* FX65: user „Saving skace 2x“ — kratke vypadky rr_busy (restart LV mlv_lite) neschovavat: drzet 1 s */
            int busy = rr_recend && now - rr_recend < 15000u && rr_busy(now);
            if (busy) lb = now ? now : 1u;
            if ((busy || (shown && lb && now - lb < 1000u)) && !gui_menu_shown() && !ps.on) {
                if (now - nb >= 200u) { nb = now; bmp_printf(FONT(FONT_MED, COLOR_YELLOW, COLOR_BLACK), 500, 40, RR_TEXT); shown = 1; } }
            else if (shown) { shown = 0; if (!gui_menu_shown()) bmp_fill(COLOR_EMPTY, 500, 40, 720 - 500, 32); } }
        if (fb_by_bounce && (int32_t)(now - fb_bounce_until) > 0) { fb_by_bounce = 0; if (!bs_active && !ps.gui_grab) canon_gui_enable_front_buffer(0); }   /* PL42 */
        RLPH(10); ser_step(now);   /* SER1 */
        ser_draw(now);   /* SER1b */
        if (!kg_on && ml_shutdown_requested && !RECORDING) kg_on = 2;   /* FX97 fallback: SHUT_REQ bez udalosti vypinace / konec REC */
        RLPH(11); if (cl && cl->tick) cl->tick(now);   /* PL1: prehravac (lvplay) — pl_step + pl_draw */
        RLPH(12); m15_step(now);   /* PLAY15 */
        /* PL58: cb_step (diag + auto log CBARnn) vypnut — diagnostika hotova, zbytecna zatez LV */
        RLPH(13); { static uint32_t wt = 0, ws = 0; if (now - wt >= 200u) { wt = now; int sec = (now - ws >= 1000u); if (sec) ws = now; wd_step(now, sec); } }   /* BETA9: 5×/s */
        /* BETA8 TEST: 8 s po zapnuti prepinace uminne rozbit nahled — C0F08184 (okno prepro) = nativ 0x525 do MMIO i stinu
         * (B1495: bez 08184 jen horni pulka) ⇒ watchdog ma do ~2–3 s sam opravit reinitem LV. Prepinac se pak sam vypne. */
        if (wd_test_menu && !wd_test_t) wd_test_t = now;
        if (!wd_test_menu) wd_test_t = 0;
        if (wd_test_menu && wd_test_t && now - wd_test_t >= 8000u && lv && !LV_PAUSED && !RECORDING && lv_dispsize == 1 && !gui_menu_shown()) {
            uint32_t sb = *(volatile uint32_t *)(0x00029B7Cu + 8u);
            if (sb) { *(volatile uint32_t *)0xC0F08184u = 0x525u; *(volatile uint32_t *)((0xC0F08184u & 0x3FFFFu) | sb) = 0x525u; wd_test_n++; }
            wd_test_menu = 0; wd_test_t = 0;
        }
        RLPH(14);
#if LVFIX_DIAG   /* CL1: mereni odlozeno (vychozi 0) */
        ot69_step(now, rec && !was);   /* FX69 */
#endif   /* LVFIX_DIAG */
        if (rec && !was && !rl_state) {
            rl_hn = 0; rl_lastrow = 0xFFFFFFFFu; rl_ns = 0;
            fr_n = 0; fr_on = 1;   /* MOD50 */
            cs_snap(cs0); for (int q = 0; q < PSET_N; q++) ps0[q] = pset_subn[q];   /* MOD63/64 */
            /* PL65: sk_fn nastaven uz pri startu modulu (lvfix_init), gating SK_OK() */
            /* MOD60: HP sonda MOD59 vypnuta (rusi casovani) */
            t0 = now; ts = now; rl_state = 1;
            { uint32_t *q = crop_rec_sio_stats(); sio_ok = q ? 1u : 0u; if (q) for (int k = 0; k < 12; k++) sio0[k] = q[k]; }   /* PL72 */
            rl_capture(); rl_sample(now);
        }
        if (was && !rec) { t_recend = now; rr_recend = now ? now : 1u; }   /* PL83 */
        was = rec;
        if (!rl_state) continue;
        /* PL67: zapis LVR NIKDY behem REC — 04.10. kamera umirala uprostred zapisu logu (LVR useknute, „busy“, nejde stop REC
         * ani vypnout ⇒ baterka) = soubeh nasich FIO zapisu s mlv_lite (CF+SD). Data se sesbiraji jako drive (prvnich 15 s),
         * zapis az 3 s po konci REC; novy klip mezitim se neloguje (rl_state 2). */
        if (rl_state == 2) {
            if (!rec && !pr_state && !r0_hold && t_recend && now - t_recend >= 3000u && !gui_menu_shown()) { if (DBG(DBG_RECLOG)) rl_write(t0); rl_state = 0; }   /* PL68: az po obnove FIRE; R0: klip 1x1 az po STOPPED */
            continue;
        }
        rl_capture();
        if (now - ts >= 1000u) { ts = now; rl_sample(now); }
        if (now - t0 >= RL_MS || !rec) {
            fr_on = 0; rg_run = 0; msleep(20);   /* MOD59: sonda stop */
            rl_capture(); rl_sample(now); rl_state = 2;   /* PL67: jen sber, zapis po REC */
            { uint32_t *q = crop_rec_sio_stats(); if (q) for (int k = 0; k < 12; k++) sio1[k] = q[k]; }   /* PL72 */
            if (!rec && !t_recend) t_recend = now;
            { rg_t *m = rg; rg = 0; if (m) free(m); }
        }
    }
}
static void zapis_info(char *b, int n)
{
    if (rl_state) snprintf(b, n, "REC log bezi...");
    else if (rl_last >= 0) snprintf(b, n, "REC log LVR%02d", rl_last);
    else if (zap_last >= 0) snprintf(b, n, "posledni LVF%02d", zap_last);
    else snprintf(b, n, "to%d br%d zh%d", (int)sw_to, (int)sw_low, (int)hd_skip);
}
static void zapis_act(void) { lvfix_zapis(0, 1); }
static MENU_UPDATE_FUNC(lvfix_menu_upd)
{
    if (lvfix_blocked) { MENU_SET_WARNING(MENU_WARN_NOT_WORKING, "Neaktivni: nacten cam_dump (ma tutez opravu). Vypni cam_dump v Modules."); return; }
    /* LVFIX_MOD2: modul nema logy ⇒ selhani instalace hooku ukazat v menu (0 = OK) */
    if (sslt_ret || engio_ret || edo_ret || rov_ret || sed_ret || ssd_ret || pya_gr_ret || pya_aw_ret)
        MENU_SET_WARNING(MENU_WARN_NOT_WORKING, "Hook chyba: sslt=%d engio=%d edo=%d rov=%d sed=%d ssd=%d gr=%d aw=%d",
            (int)sslt_ret, (int)engio_ret, (int)edo_ret, (int)rov_ret, (int)sed_ret, (int)ssd_ret, pya_gr_ret, pya_aw_ret);
    else
        MENU_SET_RINFO("E0C %x s%d/%d to%d br%d zh%d", (unsigned)shamem_read(0xC0F30E0Cu), (int)arb_sub, (int)arb_seen,
                       (int)sw_to, (int)sw_low, (int)hd_skip);   /* MOD46: E0C prvni (displej orizne konec) */   /* MOD45: stin (MEM cte 0) */
}
static void e2_info(char *b, int n)   /* PLAY2b: stav testu primo v menu (lvdbg) */
{
    snprintf(b, n, "hook %d kick %d arm %d st %d rd %d", e2_ret, (int)e2_kick, (int)e2_arm, (int)e2_state, (int)e2_rd_n);
}
static void hw_info(char *b, int n)
{
    if (hw_bad) snprintf(b, n, "BAD %x lv%d", (unsigned)hw_bad_h, (int)hw_bad_lv);
    else snprintf(b, n, "ok %d | g%d a%d h%d", (int)hw_checks, (int)dg_calls, (int)dg_aborts, dg_ret);
}
/* DBG (08.10.): testy a diagnostika presunuty do modulu lvdbg (menu Debug → „1x3 debug“); tady jen uzivatelske polozky. */
static struct menu_entry lvfix_menu[] = {
    {
        .name    = "1x3 boot screen",
        .priv    = &bs_on,
        .max     = 1,
        .choices = CHOICES("OFF", "ON"),
        .help    = "Black loading screen after power on until the 1x3 preview is ready (auto LV restart if it starts broken).",
        .help2   = "Problems are logged to ML/LOGS/BOOTFIX.TXT.",
    },
    {
        .name    = "1x3 EEKO crop patch",
        .priv    = &eekocrop_cfg,
        .max     = 1,
        .choices = CHOICES("OFF", "ON"),
        .help    = "ON: clean 16:9/2.46 preview (Canon LCD path patched). OFF: Canon LCD path untouched (bars). Applies after a power cycle.",
        .help2   = "A/B for the red LED after power off (06.10.: stuck LCD branch blocked shutdown).",
    },
    {
        .name    = "1x3 16:9 preview",
        .priv    = &fit169,
        .max     = 1,
        .choices = CHOICES("Wide + lines", "Fit record"),
        .help    = "Fit record: the 4.1K 16:9 preview shows exactly the recorded width (1360) over the full screen width.",
        .help2   = "Wide + lines: ~20 px more per side + record lines. Applies after an LV restart (mode switch / power cycle).",
    },
    {
        .name    = "1x3 16:9 record lines",
        .priv    = &rl_on,
        .max     = 1,
        .help    = "In the 1x3 16:9 preview: two vertical lines where the recorded frame ends (the preview shows ~20 px more per side).",
    },
    {
        .name    = "Canon 16:9 bars",
        .priv    = &cpal_mode,
        .max     = 1,
        .update  = cpal_upd,
        .choices = CHOICES("Canon", "Hide (Global Draw OFF)"),
        .help    = "Hide Canon 16:9 bars in LiveView when Global Draw is OFF (palette only, no task).",
        .help2   = "Bars come back with Global Draw ON, in menus and in playback.",
    },
    {
        .name    = "Console log to card",   /* CON1 (FX199) */
        .priv    = &con_on,
        .max     = 1,
        .choices = CHOICES("OFF", "ON"),
        .help    = "Saves the ML console text to ML/LOGS/CONSOLE.TXT when it pops up, and once 20 s after power on (max 4x).",
        .help2   = "Never writes after the power switch or during REC (waits until REC ends). OFF = nothing written.",
    },
    {
        .name    = "1x3 LV fix",
        .priv    = &lvfix_cfg,
        .max     = 1,
        .update  = lvfix_menu_upd,
        .choices = CHOICES("OFF (asintes_orig)", "ON (FIRE)"),
        .help    = "Oprava nahledu 1x3 (cela scena, desqueeze). OFF = puvodni asintes_orig.",
        .help2   = "Po zmene restartuj LiveView (prehravani a zpet), aby se projevila cela.",
    },
};
/* ═══ DBG TABULKA pro lvdbg (lvfix_dbg.h). persist 1 = prepinace DBG (uklada lvdbg, bez lvdbg 0 = release),
 * persist 0 = vlastni promenne / konfigurace lvfix (testy, jako drive v menu Movie). */
static const char *const dch_osd[] = { "OFF", "Basic", "Detail" };
static const char *const dch_ser[] = { "OFF", "ON (A)" };
static const char *const dch_e2[]  = { "OFF", "ON (2 s z pameti, posun)" };
static const char *const dch_m15[] = { "OFF", "ON (vicenas. expozice)" };
static const char *const dch_wdt[] = { "OFF", "ON (za 8 s rozbije)" };
static const char *const dch_dly[] = { "OFF", "1 s", "2 s", "3 s" };
static void dbg_changed(void) { }   /* hlidac karty se doinstaluje z rl_task (po hacich lvfix) */
static const struct lvfix_dbg_item dbg_items[] = {
    { "Log to card",              "All lvfix logs on the card (BOOTFIX.TXT, LVR, FIOGRD...). OFF = nothing written by lvfix.", "Master switch: the checks below write only when this is ON.",
      &dbg_v[DBG_LOG], 1, 1, 0, DBG_GRP_CHECK, 1, 0, 0 },
    { "LCD dumps (FX24)",         "2x dump of the 4 LCD buffers 12 s after the crop starts (6 files, ~4 MB).", "Heavy card write - turn OFF when not needed.",
      &dbg_v[DBG_LCDDUMP], 1, 0, 0, DBG_GRP_CHECK, 1, 0, 0 },   /* FX64: def 0 — 4 MB vypis pri bootu sam zpusobuje vypadky snimku pyramidy */
    { "Shrek hang guard",         "Ring of 48 frames (FX42) + line per hang of pyramid ch 0x13/0x14 (FX44 SSLT VISI).", "Each hang line also shows bars_fill / card ops / frame latency before it.",
      &dbg_v[DBG_SHREK], 1, 1, 0, DBG_GRP_CHECK, 1, 0, 0 },
    { "Frame latency guard",      "Frame-to-frame time (STOP) vs average; > 0.4 ms off = spike (when, how much, which task ran).", "Shown in the hang line and on screen.",
      &dbg_v[DBG_LAT], 1, 1, 0, DBG_GRP_CHECK, 1, 0, 0 },
    { "Task switch recorder",     "Records every DryOS task switch; on a late frame (> 0.4 ms) logs which tasks ran in the last ~6 ms (TASKS LAT).", "Needs Frame latency guard. Hook stays until power off.",
      &dbg_v[DBG_TASKS], 1, 1, 0, DBG_GRP_CHECK, 1, 0, 0 },
    { "FIRE entry log (FX48)",    "20 s axis after each switch into a 1x3 mode (sw/full/lcd fps, health check).", 0,
      &dbg_v[DBG_FIRE], 1, 1, 0, DBG_GRP_CHECK, 1, 0, 0 },
    { "Smoothness axis (FX36)",   "Once 32 s after start: 30 s per-second axis (fps, Shrek channels).", 0,
      &dbg_v[DBG_SMOOTH], 1, 1, 0, DBG_GRP_CHECK, 1, 0, 0 },
    { "Freeze snapshot (CL3)",    "On LV freeze: state + registers + 30 s axis into BOOTFIX.", 0,
      &dbg_v[DBG_FREEZE], 1, 1, 0, DBG_GRP_CHECK, 1, 0, 0 },
    { "Mode recorder (M0)",       "Once per new LV mode: register set into M0_<6804>.TXT.", 0,
      &dbg_v[DBG_M0], 1, 1, 0, DBG_GRP_CHECK, 1, 0, 0 },
    { "REC log after clip",       "15 s record during REC, written after the clip as LVRnn.TXT.", 0,
      &dbg_v[DBG_RECLOG], 1, 1, 0, DBG_GRP_CHECK, 1, 0, 0 },
    { "Card guard at power off",  "Hooks card access (RAM only). FX99: does NOTHING after the power key - its post-switch work caused the red LED.", "ML cannot touch the card after the power key anyway (FX97 card gate).",
      &dbg_v[DBG_CARDGRD], 1, 1, 0, DBG_GRP_CHECK, 1, 0, 0 },
    { "On-screen stats",          "Live text in 1x3 LV: fps sw/full/lcd, freeze, Shrek hangs, frame latency.", "Detail = + 6804, rows, armed, health check.",
      &dbg_v[DBG_OSD], 2, 0, dch_osd, DBG_GRP_SCREEN, 1, 0, 0 },
    { "Clean RAW ch4 re-arm",     "FX59: if the RAW channel 4 still runs when ML re-arms it at vsync (last rows never come), abort it first - like lvfix does in REC (1x3, not in REC).", "OFF = ML behaviour (re-arms a running channel) - A/B test of the preview hang fix.",
      &slw_on, 1, 0, 0, DBG_GRP_TEST, 0, 0, 0 },
    { "Shrek wait at STOP",       "FX58: before Canon resets Shrek at frame end, wait up to 0.4 ms until pyramid channels 0x13/0x14 finish (1x3, not in REC).", "OFF = Canon behaviour (A/B test of the preview hang fix).",
      &shw_on, 1, 0, 0, DBG_GRP_TEST, 0, 0, 0 },
    { "1x3 serie testu",          "SER1: serie testu prehravani. Normalne se spusti sama, kdyz je na karte ML/SERIE.CFG.", "ON = spustit rucne (5 s po zavreni menu v 1x3 LV). Vysledek ML/LOGS/SnnSUM.TXT.",
      &ser_menu, 1, 0, dch_ser, DBG_GRP_TEST, 0, 0, ser_info },
    { "1x3 test prehravani E2",   "TEST: po zavreni menu 1x prepne Shrek (pyramidu) na RAW z pameti pres ADUNPACK na 1 snimek.", "Log ML/LOGS/LVEnn.TXT. Pri zamrznuti vypni fotak.",
      &e2_menu, 1, 0, dch_e2, DBG_GRP_TEST, 0, 0, e2_info },
    { "1x3 zaznam Canon cesty",   "ON v LV, pak LV vypnout (foto+hledacek), vicenasobna expozice, vyfotit 2 snimky. Log LVMnn.TXT.", "Zaznam konci 15 s po poslednim zapisu. Jen cte, nic nemeni.",
      &m15_menu, 1, 0, dch_m15, DBG_GRP_TEST, 0, 0, 0 },
    { "1x3 watchdog",             "Hlida nahled 1x3 a pri odchylce udela reinit LV. V dev zamerne OFF.", "Pri REC jen varuje a opravi po REC.",
      &wd_menu, 1, 0, 0, DBG_GRP_TEST, 0, 0, 0 },
    { "1x3 test watchdogu",       "TEST: 8 s po zapnuti (mimo menu) umyslne rozbije nahled (08184 = nativ).", "Watchdog ma do ~3 s sam opravit. Pak se prepinac sam vypne.",
      &wd_test_menu, 1, 0, dch_wdt, DBG_GRP_TEST, 0, 0, 0 },
    { "1x3 zapsat hodnoty",       "SET = hned zapise LVFnn.TXT (potrebuje Log to card).", "Citace se scitaji od zapnuti fotaku.",
      0, 0, 0, 0, DBG_GRP_TEST, 0, zapis_act, zapis_info },
    { "1x3 RAW priorita",         "MOD44 test: EDMAC arbitraz — RAW kanal ch4 dostane 2 sloty navic (C0F30E0C). Po zmene restart LV.", 0,
      &lvfix_arb, 1, 0, 0, DBG_GRP_TEST, 0, 0, 0 },
    { "Black bars fill",          "CPU writes black rows into display buffers every 2 s (heap test T2 = OFF).", 0,
      &bars_on_cfg, 1, 0, 0, DBG_GRP_TEST, 0, 0, 0 },
    { "DMA guard",                "When LV ends, abort DMA channels still writing into LV memory (heap test T3).", 0,
      &dg_on, 1, 0, 0, DBG_GRP_TEST, 0, 0, hw_info },
    { "1x3 start delay",          "After power on, LiveView first runs natively; the 1x3 fix starts after this delay.", "Test against rare crashes right after power on.",
      &lvfix_bootdly, 3, 0, dch_dly, DBG_GRP_TEST, 0, 0, 0 },
};
static const struct lvfix_dbg lvfix_dbg_v1 = { LVFIX_DBG_VER, (int)COUNT(dbg_items), dbg_items, dbg_changed };
const struct lvfix_dbg *lvfix_get_dbg(int ver) { return ver == LVFIX_DBG_VER && !lvfix_blocked ? &lvfix_dbg_v1 : 0; }
/* MOD61: obalky hooku (mereni casu v okne STOP→START) */
static void sslt_hook(uint32_t *regs, uint32_t *stack, uint32_t pc) { if (fx_pwr_ev) return; hk_calls[0]++; sslt_hook_b(regs, stack, pc); }
static void engio_hook(uint32_t *regs, uint32_t *stack, uint32_t pc) { if (fx_pwr_ev) return;
    if (x5d_trk) x5d_poll();   /* X5T16 */
    uint32_t xa;
    if ((regs[0] == 0xC0F383D4u || regs[0] == 0xC0F383DCu) && (xa = x5_wm) >= 3270u && xa <= 3273u
        && crop_preset_index == 3 && (uint32_t)crop_x5_w == xa) {   /* X5T12 R2: predpocitany rezim (m0_tick) + levna ziva kontrola (prepnuti presetu), ne x5_act() ~470×/snimek */   /* X5T8b: okno leve/prave dlazdice (crop_rec pise levou); X5T9: x5_wt */
        uint32_t x1 = ((xa == 3270u) ? x5_win_tile() : x5_wt) ? 349u : 29u, x2 = x1 + 507u;
        regs[1] = (regs[0] == 0xC0F383D4u) ? (0x822A8000u | x1) : (0x85428000u | x2); x5_wsub++; }
    if (RECORDING) { if (r5_keep) { r5_eng++; hk_calls[1]++; engio_hook_b(regs, stack, pc); } return; }   /* PL64: za REC hned (jako FIRE_BETA: engio za REC nic) — Canon okno +130 us od 28.09.; FX233: s R5 a1 hak i za REC (bez m15; v x5 lvfix_on 0 ⇒ engio_fast ne) */
    if (m15_st == 2u || ser_rec) m15_note(1, regs[0], regs[1]);
    hk_calls[1]++; if (in_win) eng_win++; engio_hook_b(regs, stack, pc); }
static void edo_hook(uint32_t *regs, uint32_t *stack, uint32_t pc) { if (fx_pwr_ev) return; if (RECORDING) return;   /* PL64 */
    if ((m15_st == 2u || ser_rec) && regs[1] && !(regs[1] & 3u)) { uint32_t *bb = (uint32_t *)regs[1]; uint32_t c = regs[2] > 64u ? 64u : regs[2]; for (uint32_t k = 0; k < c; k++) m15_note(3, regs[0] + 4u * k, bb[k]); } hk_calls[3]++; edo_hook_b(regs, stack, pc); }
static void rov_hook(uint32_t *regs, uint32_t *stack, uint32_t pc) { if (fx_pwr_ev) return; if (!RECORDING && (m15_st == 2u || ser_rec) && regs[0] && !(regs[0] & 3u)) { uint32_t *bb = (uint32_t *)regs[0]; for (uint32_t q = 0; q < 512u && bb[2*q] != 0xFFFFFFFFu; q++) m15_note(2, bb[2*q], bb[2*q+1]); } hk_calls[5]++; if (in_win) rov_win++; uint32_t t = hk_t0(); rov_hook_b(regs, stack, pc); hk_t1(t, 5, regs); }
static void sed_hook(uint32_t *regs, uint32_t *stack, uint32_t pc) { if (fx_pwr_ev) return; if (a1w_act) a1w_ev(0xED000000u | (regs[0] & 0xFFu)); hk_calls[6]++; if (in_win) sed_win++; a1h_sed(regs); x5t0_sed(regs); sed_hook_b(regs, stack, pc); }   /* X5T0; FX165: a1h_sed (V-tabulka HIV) pred zaznamem M0 */
static void ssd_hook(uint32_t *regs, uint32_t *stack, uint32_t pc) { if (fx_pwr_ev) return; hk_calls[7]++; x5_ssd_hook(regs); ssd_hook_b(regs, stack, pc); }   /* X5T0/X5T1 */
static void pya_gr_hook(uint32_t *regs, uint32_t *stack, uint32_t pc) { if (fx_pwr_ev) return; hk_calls[9]++; pya_gr_hook_b(regs, stack, pc); }
static void pya_aw_hook(uint32_t *regs, uint32_t *stack, uint32_t pc) { if (fx_pwr_ev) return; hk_calls[10]++; pya_aw_hook_b(regs, stack, pc); }
static unsigned int cam_dump_init(void)
{
    sk_fn = ((void *)mlv_rec_skip_frames != (void *)ret_0) ? mlv_rec_skip_frames : 0;   /* PL65: zahazovani jen na startu klipu (SK_OK) */
    rl_buf = (char *)fio_malloc(RL_BUF_SZ);   /* PL71 */
    if ((void *)mlv_rec_register_cbr != (void *)ret_0) pr_cbr = mlv_rec_register_cbr(1u << 3, (void *)pr_stopped_cbr, 0) ? 1u : 0u;   /* PL68 */
    if ((void *)mlv_rec_register_cbr != (void *)ret_0) r0_cbr = mlv_rec_register_cbr((1u << 7) | (1u << 3), (void *)r0_rec_cbr, 0) ? 1u : 0u;
    r4b_sem = create_named_semaphore("lvfix_r4b", 0);   /* R4b1 */
    c1_sem = create_named_semaphore("lvfix_c1", 0);     /* C1 */   /* R0: PREPARING / STOPPED */
    lvfix_hold = (lvfix_cfg && lvfix_bootdly) ? 1 : 0;   /* PL35 */
    if (bs_on) { bs_active = 1; be_install(); bmp_fill(COLOR_BLACK, 0, 0, 720, 480); task_create("lvfix_boot", 0x1e, 0x1000, bs_task, 0); }   /* PL42: hned pri nacteni modulu; PL46 diag hacky */
    {   void *bb = fio_malloc(1440u * 100u + 64u);   /* PL40: cerna plocha pro DMA mazani pruhu (UYVY 0) */
        if (bb) { bars_blk = (uint8_t *)((((uint32_t)bb + 31u) & ~31u) | 0x40000000u); memset(bars_blk, 0, 1440u * 100u); } }
    menu_add("Movie", lvfix_menu, COUNT(lvfix_menu));   /* lvfix: prepinac (Movie, vedle crop_rec) */
    task_create("lvfix_rlog", 0x1f, 0x2000, rl_task, 0);   /* MOD49: 15 s REC log. FX75 (10.10.): 4 kB ⇒ 12 kB, FX76: 8 kB (retezy max ~3,5 kB; setrit haldu) — v rl_task bezi i tick prehravace (pl_tick)
                                                            * a tick autotestu (lvtest t0_tick 588 B + cteni hlavicek klipu + FIO); FX74 T2 ⇒ ML „stack overflow“ (tskmon, free < 256) */
    for (int m = module_get_next_loaded(-1); m >= 0; m = module_get_next_loaded(m)) {
        const char *mn = module_get_name(m);
        if (mn && !strcmp(mn, "cam_dump")) { lvfix_blocked = 1; break; }
    }
    if (lvfix_blocked) { printf("lvfix: cam_dump nacten => lvfix NEAKTIVNI\n"); return 0; }
    vbr_alloc();      /* B1362 — pamet pri nacteni modulu, NE za behu LV */
    ser_init();       /* SER1: ML/SERIE.CFG ⇒ plan serie + pamet pro zachyceni (pri bootu) */
    t_init = (uint32_t)get_ms_clock();
    /* B1400 — dedikovany probe task (oddeleny od pomaleho CBR_SHOOT pollu i od
     * Eeko develop callbacku). Prio 0x1e, stack 8 kB. Cisty read, nic nezapisuje. */
    /* B1430: BEZ hradla — sonda LRM musi bezet i kdyz je VBUF vypnuty.
     * Gatovany task, ktery tise nebezi, uz jednou stal cely den
     * ⇒ [[feedback_VSZ_banner_lze_hook_gatovan_VBUF_ON]]. Task je jen cteni. */
    task_create("b1455_ctl", 0x1d, 0x2000, ctl_task, 0);   /* B1455 — ridici task 50 ms */
    /* R062: pamet pro diferencni mapu — z INIT tasku, jinak `srm` vraci NULL
     * ⇒ [[project_R049_alokace_vysla_adresa_je_spatna_2026_08_29]] */
    /* 🐛 B1269: PORADI ALOKACI. `df_alloc()` bere `srm_malloc_suite(0)`, coz je
     * CELA SRM job pamet, a **nikdy ji nevraci** (`df_suite = su`). Kdyz bezel
     * prvni, `hd_probe()` uz dostal NULL ⇒ v B1268 `via=0 adr=0` a cely test
     * se neprovedl. Diff mapa (R062) uz nema pouziti, takze ma prednost buffer. */
    /* ══ B1308 — CISTY POZOROVATEL ═══════════════════════════════════════════
     * B1307 (baseline, `PVS on=0`) ukazal, ze nahled v 1x3 **zamrza i bez
     * jedineho naseho zapisu**: `DGS` hlasi ZAMRZLO 4/4, `hdadr` se zastavi
     * ve 4159 ms, displej pritom rotuje dal (`DGR` 16–18 zmen/512 ms).
     * ⇒ zamrznuti nezpusobuji nase ZAPISY. Ale jeste to nevylucuje nase HOOKY:
     * engio hook prosel v tomtez behu **31 623x** a sedi v horke ceste pipeline.
     * Tenhle build proto neinstaluje ANI JEDEN hook a jen mericky poll bezi.
     *   zamrza i tak  ⇒ je to nativni chovani crop_rec 1x3 = HLEDANA CHYBA
     *   nezamrza      ⇒ zamrznuti delame my a vsechna dosavadni mereni jsou
     *                   podezrela ⇒ merit se musi bez hooku. */

    fx_pwr_ret = patch_hook_function((uint32_t)&handle_common_events_startup, MEM((uint32_t)&handle_common_events_startup), &fx_pwr_hook, "lvfix: vypinac (orez + prehravac)");   /* FX35 */
    sslt_ret = patch_hook_function(SSLT_HOOK_ADDR, SSLT_HOOK_ORIG, &sslt_hook,
                                   "cam_dump RAMP: SSLT out-window +0x1c");
    /* B1252 — pasivni hooky na ICU obalky EekoRawToSsrawToYuvPath.c.
     * Jen ctou ukazatel v r0 a okoli bloku; nic nemeni. */
    engio_ret = patch_hook_function(ENGIO_HOOK_ADDR, ENGIO_HOOK_ORIG, &engio_hook,
                                    "cam_dump PAN: preview window corners");
    /* ===== R007 — HOOK ODSTRANEN, KOLIDOVAL S crop_rec ======================
     * `crop_rec` (i ten cisty) si na TUTEZ adresu instaluje vlastni hook
     * („crop_rec: video timers hook") a PRAVE PRES NEJ aplikuje 1x3 preset.
     * My jsme se tam nainstalovali driv (pri nacteni modulu), crop_rec az pri
     * zapnuti presetu ⇒ jeho hook nesedl ⇒ preset se nikdy neaplikoval.
     * Doklad: vsech 5 behu BEZ tohohle hooku doslo do 1x3 (`6804=962011b`),
     * oba behy S nim zustaly ve 3x3 (60/60 vzorku `528011b`), i kdyz R006 uz
     * nic nezapisoval (`subs=0`).
     * ⇒ Na `0xFF290F98` se sahat NESMI, dokud tam ma crop_rec svuj hook. */
    lst_ret = -99;
    edo_ret = patch_hook_function(EDO_HOOK_ADDR, EDO_HOOK_ORIG, &edo_hook,
                                  "cam_dump EDO: EngDrvOuts EDMAC#9 descriptor");

    /* R030 — generator instance C0F11548. Kolize vylouceny: crop_rec drzi 0xFF290F98
     * (viz R006/R007), tohle je jina funkce v jinem bloku. */

    ply_ret = patch_hook_function(PLY_ADDR, PLY_ORIG, &ply_hook, "lvfix: PLAY1 ssdev zprava");   /* PLAY1 pasivni */
    if (dg_on) dg_ret = patch_hook_function(0xFF1FA244u, MEM(0xFF1FA244u), &dg_hook, "lvfix: AddExMem1Unit DMA straz");   /* PL37 (aktivni jen dg_on) */
    e2_ret = 0;   /* PLAY2d: ROM hook E2 VYP (za behu nepusobil), spoustec pres engio hook C0F42000=1 */
    /* R028 — F9C, ne F98: crop_rec drzi F98, kolize by shodila 1x3 preset (R006). */
    rov_ret = patch_hook_function(ROV_HOOK_ADDR, ROV_HOOK_ORIG, &rov_hook,
                                  "cam_dump ROV: kdo commituje rovinu (pair-list)");
    /* R048 — SetEDmac (RAM kopie); ORIG se CTE, nehada */
    sed_orig = (uint32_t)MEM(SED_ADDR);
    sed_ret  = patch_hook_function(SED_ADDR, sed_orig, &sed_hook,
                                   "cam_dump SED: SetEDmac ch10 = HD develop-OUT");

    /* R042 — selektor konfigurace (Bilaluv "select/toggle among YUV configuration") */
    /* B1357 — pasivni sonda alokatoru LV bufferu (nic nemeni) */
    /* B1423 — SSD: develop deskriptor na obj+8, hned ZA SetSsDevelopPathParam.
     * Instaluje se VZDY (i pri ssd_run == 0) — hradlo je runtime, ne codegen
     * ⇒ [[feedback_hradlo_pres_define_meni_codegen]] */
    x5j_ret = patch_hook_function(0xFF34310Cu, 0xE92D4070u, &x5_job_hook_w, "lvfix: X5T7 develop job tiles");   /* X5T7: pasivni mimo dlazdice */
    ssd_ret = patch_hook_function(SSD_HOOK_ADDR, SSD_HOOK_ORIG, &ssd_hook,
                                  "cam_dump SSD: develop deskriptor 0x1F0 @obj+8");

    /* B1473: dilci hooky B1470/B1472 NAHRAZENY celou pyramidou (pya_*) */
    /* B1530: odstraneno omylem zdedene `if (VBUF_ON)` — hlidalo pya_gr (ve FIRE VBUF_ON=1 ⇒ instalovano) */
    pya_gr_ret = patch_hook_function(PYA_GR, PYA_GR_O, &pya_gr_hook, "cam_dump: B1473 pyramida cteni");
    pya_aw_ret = patch_hook_function(PYA_AW, PYA_AW_O, &pya_aw_hook, "cam_dump: B1473 pyramida zapis");
    if (shw_on) shw_ret = patch_hook_function(SHW_ADDR, SHW_ORIG, &shw_hook, "lvfix: FX58 Shrek wait at STOP");   /* FX58 — VYP ⇒ ROM hacek ani neinstalovat (cache slot 0x7E0 volny) */
    {   uint32_t a = (uint32_t)&edmac_raw_slurp, ins = MEM(a); slr_inst = 1;   /* FX59: oprava (ne diagnostika) ⇒ vzdy, v initu s ostatnimi hacky */
        slr_ret = fg_safe(ins) ? patch_hook_function(a, ins, slr_hook, "lvfix: FX59 wait for RAW ch4") : -2; }
#if LVFIX_DIAG   /* CL1: mereni odlozeno (vychozi 0) */
    he_ret  = patch_hook_function(0xFF16AB64u, 0xE92D4010u, &he_hook, "lvfix: FX65 HeadError count");   /* stmdb sp!,{r4,lr} */
    dla_ret = patch_hook_function(0xFF16AB00u, 0xE92D4038u, &dl_hook, "lvfix: FX65 DeadLine A count");  /* stmdb sp!,{r3,r4,r5,lr} */
    dlb_ret = patch_hook_function(0xFF16ABE4u, 0xE5940010u, &dl_hook2, "lvfix: FX66 DeadLine B count");   /* ldr r0,[r4,#0x10] po beq (cache idx 0x3E0) */
#endif   /* LVFIX_DIAG */
    kg_install();   /* FX97 brana karty — datovy patch 10 literalu veneeru jadra ML + samotest */
    fg_hooks_done = 1; fg_install();   /* FX49 hlidac karty — az posledni (sloty hacku: pri nedostatku selze jen hlidac); DBG: jinak dodatecne z rl_task */

    /* R021 — PRVNI BEH VRATIL ins=8 = E_PATCH_OLD_VALUE_MISMATCH ⇒ na 0x5B90
     * neni `0xE92D000F`. Adresa je nejspis spravna (ML ji pouziva pro stub
     * DryosDebugMsg: 0xFF9F6350 - RAM_OFFSET 0xFF9F07C0), ale RAM kopie se od
     * ROM predlohy lisi — pri bootu se relokuje.
     * ⇒ NEHADAT. Precist skutecnou instrukci a az podle ni nastavit ORIG.
     * Patch se v tomhle behu NEPOKOUSI. */
    dm_lit  = MEM(DM_LIT);
    dm_bufp = dm_lit ? MEM(dm_lit) : 0;
    for (int i = 0; i < 6; i++) dm_near[i] = dm_lit ? MEM(dm_lit + (uint32_t)i * 4) : 0;
    for (int i = 0; i < 4; i++) dm_words[i] = MEM(0x00005B90u + (uint32_t)i * 4);
    if ((dm_words[0] >> 24) == 0xEAu) {              /* b <target> */
        uint32_t imm = dm_words[0] & 0x00FFFFFFu;
        if (imm & 0x00800000u) imm |= 0xFF000000u;   /* znamenko */
        dm_tgt = 0x00005B90u + 8u + (imm << 2);
        for (int i = 0; i < 6; i++) dm_tw[i] = MEM(dm_tgt + (uint32_t)i * 4);
    }
    return 0;
}
static unsigned int cam_dump_deinit(void)
{
    /* FX11 (#13, bisekce 06.10.: PS2 vypina OK, LP1 = dioda/smycka vypinani): v PS2 (STABLE_7) ukoncoval prehravac TADY, na zacatku deinit lvfix;
     * od LP1 az deinit modulu lvplay ⇒ vratit puvodni poradi (lvplay vlastni deinit nema). */
    /* FX15 (#13 DIODA PO VYPNUTI — bisekce 06.10.: STABLE_7/PS2 OK, LP1+ sviti; FX13 lvplay pasivni OK, FX12 aktivni bez tick sviti,
     * FX14 bez tohoto volani OK) ⇒ ukonceni prehravace pri vypnuti JEN kdyz sezeni bezi (jinak funkce nic nedela a vypnuti zablokuje;
     * presny mechanismus neznamy). Za prehravani zastavi uz hacek vypinace PL28 (pl_fast_stop). */
    /* FX16: FX15 (jen pri ps.on) = vypnuti ZA PREHRAVANI dioda sviti dal ⇒ z deinit NEVOLAT VUBEC (FX14 = zhasne).
     * Prehravani pri vypnuti zastavi hacek vypinace PL28 (pl_evt_hook ⇒ pl_fast_stop) jeste pred deinit. */
    (void)0;
    sq_deinit_in = (uint32_t)get_ms_clock() | 1u;   /* FX79 */
    prod_task_stop = 1;   /* B1400 — zastav probe task pred uvolnenim modulu */
    if (hd_suite) {
        if (hd_via == 1) srm_free_suite(hd_suite); else shoot_free_suite(hd_suite);
        hd_suite = 0;
    }
    if (hd_ptr) { free(hd_ptr); hd_ptr = 0; }
    sq_deinit_out = (uint32_t)get_ms_clock() | 1u;   /* FX79 */
    return 0;
}

MODULE_CONFIGS_START()
    MODULE_CONFIG(lvfix_cfg)
    MODULE_CONFIG(lvfix_bootdly)
    MODULE_CONFIG(bs_on)
    MODULE_CONFIG(lvfix_arb)
    MODULE_CONFIG(rl_on)   /* RL1 */
    MODULE_CONFIG(fit169)  /* FX62 */
    MODULE_CONFIG(eekocrop_cfg)   /* FX80 */
    MODULE_CONFIG(cg_mode)        /* FX98 */
MODULE_CONFIGS_END()

/* FX28b: obsluha PROP_TERMINATE_SHUT_REQ v modulu ODSTRANENA — FX28 s ni dioda pri vypnuti i bez orezu */
MODULE_CBRS_START()
    MODULE_CBR(CBR_DISPLAY_FILTER, swr_filter, 0)
    MODULE_CBR(CBR_KEYPRESS, lvfix_keypress, 0)   /* PL83 zamek Saving, CL2 */   /* B1420 — SW render capture -> LCD */
MODULE_CBRS_END()

MODULE_INFO_START()
    MODULE_INIT(cam_dump_init)
    MODULE_DEINIT(cam_dump_deinit)
MODULE_INFO_END()
