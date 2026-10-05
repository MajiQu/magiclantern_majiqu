/*
 * lvfix — SAMOSTATNY MODUL OPRAVY 1x3 NAHLEDU (2026-09-27), vyrobeny z cam_dump LVFIX3
 * (= FIRE B1527 lean: cela scena, ~23 fps, HW desqueeze, cerne pruhy) BEZ diagnostiky:
 *   - zadne soubory na kartu (FIO_CreateFile -> NULL), zadny zaznam konzole, zadny RAW dump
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
 * pl_nat = sezeni bezi v nativu; vsechny hodnoty 1x3 cesty zustavaji beze zmeny, kdyz pl_nat == 0. */
static volatile int pn_learn = 0;
static volatile uint32_t pn_80 = 0, pn_88 = 0, pn_90 = 0, pn_94 = 0;   /* nativni stin IN-A pred testem */
static volatile uint32_t pn_L0[2], pn_nL = 0, pn_span = 0;             /* adresy L0 sad A/B (zprava developu +0x1C) */
/* PL88: PL87 substituoval kazdy snimek (~4 pole) ⇒ strobo. V nativu Canon sady STRIDA (Shrek pise jednu, develop cte hotovou
 * z minuleho snimku) ⇒ substituce jen kdyz Shrek pise 2× po sobe tutez sadu (jako 1x3 FIRE). Denik po snimcich pro overeni. */
static volatile uint32_t pn_prev = 0, pn_same = 0, pn_chg = 0, pn_eq = 0;
#define PN_SUBST 0   /* PL90: PL89 log — STOP zmena 4746 x, stejna 9 x; tech 9 (konec klipu/pauza) ⇒ substituce ⇒ probliknuti (user). Nativ nikdy. */
#define PN_DN 96
static uint32_t pn_dt[PN_DN], pn_dv[PN_DN], pn_dx[PN_DN]; static volatile uint32_t pn_dn = 0;   /* t_us | typ<<31 (1 = zprava developu), hodnota, set|nsub<<8|same<<16 */
static inline void pn_d(uint32_t typ, uint32_t v, uint32_t x) { uint32_t i = pn_dn; if (i < PN_DN) { pn_dt[i] = ((uint32_t)get_us_clock() & 0x7FFFFFFFu) | (typ << 31); pn_dv[i] = v; pn_dx[i] = x; pn_dn = i + 1; } }
/* GL5 (05.10.) — DESKRIPTOR REZIMU LV (lv_geo). Vse, cim se sezeni prehravace/galerie lisi podle bezici LV, je na JEDNOM
 * miste: HW cesta (pad IN-A + navrat, radku RD), umisteni dekodu, geometrie galerie ve slotu, uklid slotu, prizvaky.
 * UI (galerie, popisky, OSD) pracuje v souradnicich LCD/BMP a ve slotu jen pres lg->… ⇒ novy rezim = novy deskriptor
 * (plnic), ne nove vetve v UI. Rezim se resi jen pri prehrani klipu jineho typu (pl_kind_of ⇒ prepnuti, PX1).
 * lg_13 = 1x3 FIRE (konstanty), lg_nat = nativ 1080p (stin IN-A + mapovani ML). Mimo sezeni lg = &lg_13 (= driv pl_nat 0).
 * Instance + UI funkce v lvfix_play.inc. Chovani beze zmeny proti GL4 (refaktor). */
enum { LVM_NONE = 0, LVM_13 = 1, LVM_NAT = 2 };   /* = typ klipu (pl_kind_of) */
enum { LGP_80, LGP_88, LGP_94HI, LGR_80, LGR_88, LGR_90, LGR_94 };   /* pad IN-A (LGP_*) a navrat (LGR_*) */
struct ser_mlv_s;
struct lv_geo {
    int kind; const char *name;
    uint32_t r6804;                                    /* 6804 bezici LV daneho rezimu (0 = urcuje lvfix_tgt13) */
    uint32_t (*pad)(int k);                            /* HW: hodnoty IN-A (LGP_* / LGR_*) */
    uint32_t (*rd_yb)(uint32_t yb);                    /* HW: radku RD e2_hook (yb = 1x3 hodnota podle buildu) */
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
static const struct lv_geo lg_13, lg_nat;              /* definice v lvfix_play.inc */
static const struct lv_geo * volatile lg = &lg_13;
#define pl_nat (lg->kind == LVM_NAT)
#define PL_HW_ON (lvfix_on || pl_nat)
#define PN_H() ((pn_94 >> 16) & 0x1FFFu)
static inline uint32_t tb_80(void)   { return lg->pad(LGP_80); }      /* pad IN-A (H) */
static inline uint32_t tb_88(void)   { return lg->pad(LGP_88); }
static inline uint32_t tb_94hi(void) { return lg->pad(LGP_94HI); }    /* H + 3 */
static inline uint32_t tbr_80(void)  { return lg->pad(LGR_80); }      /* navrat */
static inline uint32_t tbr_88(void)  { return lg->pad(LGR_88); }
static inline uint32_t tbr_90(void)  { return lg->pad(LGR_90); }
static inline uint32_t tbr_94(void)  { return lg->pad(LGR_94); }
/* R169 (03.10.) — FIRE i pro 1x3 s pomerem (2.39/2.35/16:9) 24p: crop_rec pise 6804 = 0x093A011B (readout 2362 r.,
 * sirka stejna 0x11B = 2080 px, Timer B stejny 0xA27) a HEAD3 713C = 0x93A. Sada FIRE (08184 2309, SSLT 2272, DEV 2266,
 * HEAD3 0x930) lezi cela pod 2362 ⇒ beze zmeny. 25p (0x08D6/0x08F8, 2262/2296 r.) NE — 08184 2309 je nad readoutem. */
#define IS13V(v)  (((uint32_t)(v)) == 0x0962011Bu || ((uint32_t)(v)) == 0x093A011Bu)
static volatile int cbars_alive = 0; static void cbars_task(void *unused);   /* PL61 */
#define CPAL_ON 0    /* PL64: palety listy (PL63) vypnuto — test = jen stihla cesta REC */
#define CBARS_ON 0   /* PL62: Canon 16:9 lisy (PL56–61) KOMPLETNE VYPNUTO — zadna uloha, zadne prebarvovani (user: test REC) */
#include <patch.h>
#include <notify_box.h>
#include <beep.h>
#include <lens.h>
#include <edmac.h>                     /* B1406: edmac_get_info() parsuje deskriptor */
extern uint32_t edmac_get_base(uint32_t channel);
/* lvfix: modul NIC nezapisuje na kartu (REC potrebuje kartu cistou) — vsechny logy tise vypnuty */
#define FIO_CreateFile(p) ((void)(p), (FILE *)0)
static volatile int lvfix_blocked = 0;   /* 1 = nacten cam_dump ⇒ lvfix neaktivni */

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
static uint32_t lv_buf_live(void)
{
    struct vram_info *v = get_yuv422_vram();
    return v ? (uint32_t)v->vram : 0;
}

#define ST_BASE   0x01E8053Cu          /* state struct (fn_188b8 base) */
#define G_CONFIG  0x01E81A80u

#define ROWS_MAX  60
#define PERIOD_MS 500

static char     buf[9000];
static int      len  = 0;
static int      rows = 0;
static uint32_t last_ms = 0;
static uint32_t run_no  = 0;

/* Zivost LV bufferu (prevzato z B932 stareho modulu): levny kontrolni soucet
 * 256 vzorku po 1 kB nad `vram_lv.vram`, kazdy pruchod. Bez tohohle se obraz
 * z dumpu NESMI vykladat — zmrzly buffer vypada jako platny snimek.
 * `chg` = pocet zmen od startu, `age` = ms od posledni zmeny (age >= 1000 => FROZEN). */
static uint32_t lv_sum = 0, lv_chg = 0, lv_last_ms = 0;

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
#define SSLT_SH_ON     1              /* B1493: plna sada zpet. B1463 */
#define SSLT_PYR_FIX   0              /* B1468: S+0x3C 4 -> 1076, pyramida zustane 1280 ř. */
/* B1498 — VYSKA DEVELOPU JEDNIM CISLEM. B1497 DM: pyramida SSLT (SHREK) dopise
 * 0,2–0,5 ms PO startu dalsiho snimku ⇒ NotifyHeadErrorCBR ⇒ kazdy 2. snimek pryc.
 * 2352 -> 2256 radku SSLT = konec pyramidy ~1,5 ms driv (62 r/ms), FOV -4 %.
 * Odvozeno jako nativ: SSLT = ceil16(DEV_V+6), 08184 = SSLT+37, Preview_V = DEV_V+4. */
/* B1510: hypoteza PARITA PYRAMIDY — SSLT 2256 ⇒ L4 = 2256/16 = 141 (LICHE), nativ 1280 ⇒ 80,
 * drive 2352 ⇒ 147 (liche) ⇒ posledni radek L4 ceka na par z dalsiho snimku (Shrek done vzdy
 * r. ~15 dalsiho snimku, nezavisle na vysce). SSLT dělitelne 32 ⇒ 2272 (L4 = 142). */
#define DEV_V          2266u   /* B1514: STROP — 2336 DeadLine 96 pct (B1511), 2304 DeadLine 51 pct (B1513), 2272 ~4 pct */
#define FAST_HOOKS     1              /* B1504: rychle hooky (rov/engio/edo) */
#define DSQ_NUM        16u            /* B1520: desqueeze LCD (bylo 16/39 = 464 r.) */
#define DSQ_DEN        64u            /* B1524: 16/32 (0,5 — bezpecne pasmo; 16/39 OK, 16/64+16/63 = stall) */
#define DSQ_DECIM      1u             /* B1524: te2 +0x34 V decimace: 1 = /2 (nativ), 3 = /4 (B1474 /4·32/39 = 480 r. zil) */
#define DSQ_DIV        2u             /* delitel odpovidajici DSQ_DECIM (1->2, 3->4) */
#define DSQ_DISP       0              /* B1524: SW filtr vypnut (jedna promenna: HW desqueeze) */
#define SSLT_SH_V      2272u          /* = ceil16(DEV_V+6) = 71*32 (L4 142) */
static uint32_t __attribute__((aligned(32))) sslt_sh[0x120 / 4];
static volatile uint32_t sslt_sh_n = 0;
#define SSL_N 8
static uint32_t ssl_t[SSL_N], ssl_68[SSL_N], ssl_ds[SSL_N], ssl_src[SSL_N], ssl_w[SSL_N][24];
static volatile uint32_t ssl_n = 0;
#define RAMP_OUT_V     0              /* vetev B: SSLT +0x1c (nativ 1280) */

extern int __attribute__((weak)) crop_preset_index;   /* orig crop_rec: 1 = 1x3 */
extern int __attribute__((weak)) crop_lv_target;   /* PL81: rezim, ktery crop_rec v LV skutecne aplikuje (CM19) */
static inline int lvfix_tgt13(void)   /* PL79/PL81: aktivni jen pri 1x3; cil = aplikovany rezim (prepne se za zhasnutym displejem) */
{
    /* PL82: aktivni, kdyz 1x3 BEZI (crop_lv_target) NEBO je VYBRANE (crop_preset_index). Zapnout hned pri vyberu: priprava
     * (Hiv-V tabulka 1x/s, armovani, te2) v zivem nativu je bezpecna a potrebuje cas — PL81 (jen crop_lv_target) zapinal
     * 300 ms pred restartem ⇒ po bootu ve 3x3 FIRE nabehl polovicaty ⇒ rozsypany obraz, MENU ⇒ ERR70 Memory.c:568.
     * Vypnout az pri aplikaci (crop_lv_target) ⇒ 1x3 -> 3x3 bez sumu pod menu (PL81). */
    if (!&crop_preset_index) return 1;
    if (crop_preset_index == 1) return 1;
    return &crop_lv_target && crop_lv_target == 1;
}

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
#define PAN_DOWN        0                /* B-vetev: pan VYPNUT, izolujeme hradlo */

/* ===== R004 — DOROVNAT PRODUCENTA =========================================
 * R003 zmeril PRESNE, proc je spodek zmrzly:
 *     okno nativne   29..1317 (vyska 1288)
 *     okno po posunu 829..2117
 *     producent konci na 1317, protoze `C0F08184` = 0x525 zustal nativni
 *     prekryv 829..1317 = 489 radku;  489/1288 x 480 = 182,2 radku LCD
 *     ZMERENO: 182 zivych radku  ⇒ shoda na desetinu radku
 * Spotrebitel (okno) se posunul, PRODUCENT ne.
 *
 * `C0F08184` je presne ten registr, ktery Bilal nastavuje VZDY SPOLU s oknem
 * (`(RAW_V-1) + Preview_V_Recover`). Zvednuti je znamo jako bezpecne — B1111
 * ho dalo na 2339 a LV prezilo.
 *
 * PREDIKCE (zapsana PRED testem):
 *   08184 = 2117 (0x845) ⇒ producent dosahne az na spodni hranu okna
 *   ⇒ zivy pas se rozsiri z 182 radku na (temer) celych 480
 *   ⇒ pokud zustane zmrzly pas, hranice se posune a rekne, KDO dalsi nestaci
 * ========================================================================== */
#define PROD_END        0             /* vetev A: C0F08184 (nativ 1317) */
#define PLANE_VAL       0x05C50207u      /* vetev A: 37A70/37AD0/37B8C (nativ 0x05250207) */

/* ===== R005 — SPRAVNA CESTA K `C0F08184` ===================================
 * R004 melo `PROD seen=0`: registr NEPROCHAZI single-write cestou `0xFF290C80`.
 * Duvod nalezen v ROM (sken 2026-08-27): `C0F08184` je v 5D3 ROM **vyhradne
 * v pair-listech**, 10 vyskytu, per-mode hodnoty:
 *     1317 (X1 film i foto) · 1379 (x5) · 691 (60p)
 * ⇒ commituje ho **pair-list writer `FUN_00290F98`** (= ENGIO_WRITE), tedy
 * presne Bilaluv chokepoint. Handler dostava v `regs[0]` pole dvojic
 * (adresa, hodnota) ukoncene `0xFFFFFFFF`.
 *
 * ⚠️ Cisty `crop_rec` si na tutez adresu instaluje vlastni hook. Muze dojit ke
 * kolizi — proto se navratovy kod instalace TISKNE (`lst ins=`), aby se to
 * poznalo z logu a ne az z chybejiciho efektu.
 * ========================================================================== */
#define LIST_HOOK_ADDR  0xFF290F98
#define LIST_HOOK_ORIG  0xE51FC15C

static volatile int      lst_ret  = -1;
static volatile uint32_t lst_hits = 0, lst_seen = 0, lst_subs = 0, lst_skip = 0, lst_nat = 0;

static void list_hook(uint32_t *regs, uint32_t *stack, uint32_t pc)
{
    lst_hits++;
    uint32_t *b = (uint32_t *)regs[0];
    if (!b) return;

    /* R006 — KLIC Z TEHOZ OBJEKTU, KTERY PATCHUJEME.
     * R005 substituoval podle `crop_preset_index` (= polozka MENU) a trefil se
     * do 3x3 konfigurace: cely beh mel `6804 = 528011b`, presto `08184` dosedlo
     * na 2117 a okno se posunulo. To je presne korenova pricina zapsana
     * 2026-08-26 (`project_ROOT_CAUSE_armed_into_3x3`) — a zopakoval jsem ji.
     * Ziveho `C0F06804` se ptat nejde: v okamziku commitu jeste drzi STAROU
     * hodnotu (setup listu prepina rezim teprve tim commitem).
     * ⇒ Klic se bere Z LISTU SAMOTNEHO: substituuj jen tehdy, kdyz TENTYZ list
     *   nese `C0F06804 = 0x0962011B`. Je to sebeidentifikujici a na casovani
     *   nezavisle. */
    uint32_t *p;
    int is_1x3 = 0, off = -1;
    for (p = b; *p != 0xFFFFFFFFu; p += 2)
    {
        if (*p == 0xC0F06804u && IS13V(p[1])) is_1x3 = 1;
        if (*p == 0xC0F08184u) { off = (int)(p - b); lst_nat = p[1]; }
    }
    if (off < 0) return;
    lst_seen++;
    if (!is_1x3) { lst_skip++; return; }
    if (!PROD_END) return;
    b[off + 1] = PROD_END;
    lst_subs++;
}

static volatile int      engio_ret  = -1;
static volatile uint32_t pan_seen   = 0;
static volatile uint32_t pan_subs   = 0;
static volatile uint32_t pan_nat_d4 = 0;
static volatile uint32_t pan_nat_dc = 0;
static volatile uint32_t prod_seen = 0, prod_subs = 0, prod_rev = 0, prod_nat = 0;
static volatile uint32_t plane_subs = 0, plane_rev = 0;
static volatile uint32_t p37_seen = 0, p37_last = 0, p37_ca = 0;
static volatile uint32_t f37_n = 0;              /* R028: cela rodina C0F37xxx */
static uint32_t f37_reg = 0, f37_val = 0, f37_ca = 0;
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
static uint32_t ed9d[8], ed9m[8];
static int ed9_cap = 0;

/* ===== B1300 — DIAGNOSTICKA VRSTVA: CTYRI NEZAVISLE ZDROJE ================
 * Duvod: `chg`/`age` se v 7 ze 7 behu menilo PRESNE v case naseho YUV dumpu
 * ⇒ neni to nezavisly ukazatel zivosti a vsechny zavery „LV zije / obraz zamrzl"
 * na nem postavene jsou neprukazne. ⇒ [[feedback_chg_age_neni_ukazatel_zivosti]]
 *
 * Misto jednoho signalu se ted sbiraji ctyri, ktere se navzajem kontroluji:
 *
 * (1) HASH RING — hodnota LV hashe pri KAZDEM pollu i s casem. Kdyz se meni
 *     jen v casech dumpu, je to videt na prvni pohled; kdyz mezi nimi, zije.
 * (2) HDADR — `C0F04A08` prepina mezi dvema buffery kazdy snimek (double
 *     buffering). Pocet zmen = **snimkovy citac nezavisly na nasem dumpu**,
 *     protoze do develop bufferu nic nepisem.
 * (3) KADENCE POLLU — kolikrat poll probehl a v jakem rozestupu. Dosud jsem
 *     ~1,4 s jen ODHADOVAL a stavel na tom uvahy o zavodech.
 * (4) UDALOSTNI RING — (cas, kod) pro klicove udalosti, aby slo poradi
 *     REKONSTRUOVAT, ne dovozovat: 1=RA, 2=pozdni zapis, 3=override, 4=dump.
 */
#define DG_RING 16
/* tentativni deklarace — gen_hits/sel_hits jsou definovane az niz v souboru,
 * ale `# HOOKHITS` se tiskne driv (v C je tohle legalni tentative definition) */
static volatile uint32_t gen_hits, sel_hits;
static volatile uint32_t dg_poll_n = 0, dg_poll_first = 0, dg_poll_last = 0;
static uint32_t dg_h_ms[DG_RING], dg_h_val[DG_RING];
static uint32_t dg_h_ad[DG_RING];   /* B1306 — adresa bufferu, ze ktereho hash je */
static volatile uint32_t dg_h_n = 0;
static volatile uint32_t dg_hda_chg = 0, dg_hda_last = 0, dg_hda_ms = 0;
static volatile uint32_t dg_hda_burst = 0, dg_hda_b_ms = 0;
/* B1307 — ZIVOST NEZAVISLA NA OBSAHU.
 * User (2026-08-31): „u me je obraz freeze teda" — a data to rikaji taky, jen
 * jsem se spatne zeptal: kdykoli padl vzorek 2x na TYZ buffer, hash byl
 * IDENTICKY (2 ze 2: BUF_4 po 1,85 s, BUF_2 po 6,05 s). Pri zivem LV (~30 fps,
 * 4 buffery) se kazdy prepisuje po ~133 ms ⇒ po 6 s by se lisil i jen sumem.
 * Ruzne md5 mezi dumpy byly RUZNE ZAMRZLE BUFFERY, ne nove snimky.
 * ⇒ liveness se nesmi merit porovnavanim RUZNYCH bufferu.
 * Dve sondy, obe nezavisle na scene:
 *   (a) ROTACE: tesna smycka 64 cteni zobrazovane adresy — pri zivem LV se
 *       ukazatel prepina, pri zamrznuti stoji. Nezavisi na obsahu VUBEC.
 *   (b) TYZ BUFFER 2x: hash jedne adresy s odstupem ~300 ms (= ~9 snimku). */
static uint32_t dg_rot_ms[DG_RING]; static uint16_t dg_rot_chg[DG_RING];
static uint32_t dg_rot_a0[DG_RING];
static volatile uint32_t dg_rot_n = 0;
static uint32_t dg_sb_ms[DG_RING], dg_sb_ad[DG_RING], dg_sb_h1[DG_RING], dg_sb_h2[DG_RING];
static volatile uint32_t dg_sb_n = 0;

static uint32_t dg_ev_ms[DG_RING]; static uint8_t dg_ev_code[DG_RING];
static volatile uint32_t dg_ev_n = 0;

static void dg_event(int code)
{
    uint32_t i = dg_ev_n % DG_RING;
    dg_ev_ms[i] = (uint32_t)get_ms_clock();
    dg_ev_code[i] = (uint8_t)code;
    dg_ev_n++;
}

/* B1315 — vytazeno z `dg_tick`, aby sla sonda spustit i mimo poll:
 * po zapisu sady potrebujeme vzorky po 500 ms, ne az za dalsich 5 s. */
static void dgs_probe(uint32_t now)
{
    uint32_t a = lv_buf_live();
    if (!a) return;
    uint32_t h1 = 0, h2 = 0;
    for (int i = 0; i < 64; i++) h1 = (h1 << 1) ^ MEM(a + (uint32_t)i * 4096u);
    msleep(300);
    for (int i = 0; i < 64; i++) h2 = (h2 << 1) ^ MEM(a + (uint32_t)i * 4096u);
    uint32_t i4 = dg_sb_n % DG_RING;
    dg_sb_ms[i4] = now; dg_sb_ad[i4] = a; dg_sb_h1[i4] = h1; dg_sb_h2[i4] = h2;
    dg_sb_n++;
}

static void dg_tick(uint32_t now)
{
    if (!dg_poll_first) dg_poll_first = now;
    dg_poll_last = now;
    dg_poll_n++;

    /* (1) hash LV bufferu — stejny vzorec jako lv_liveness_tick, ale ZAZNAMENAVA
     *     se KAZDY pruchod, ne jen zmena ⇒ pozna se i „meni se jen pri dumpu" */
    uint32_t a = lv_buf_live();          /* B1306 — zivy buffer, ne stale global */
    if (a) {
        uint32_t sum = 0;
        for (int i = 0; i < 64; i++) sum = (sum << 1) ^ MEM(a + (uint32_t)i * 4096u);
        uint32_t i2 = dg_h_n % DG_RING;
        dg_h_ms[i2] = now; dg_h_val[i2] = sum; dg_h_ad[i2] = a; dg_h_n++;
    }

    /* (1b) B1307 (a) — ROTACE zobrazovaneho bufferu.
     * ⚠️ NE tesna smycka: 64 cteni probehne za mikrosekundy, kdezto snimek trva
     * ~33 ms ⇒ vysledek by byl 0 i pri zivem LV. Vzorkuje se proto po 8 ms,
     * 64 vzorku = ~512 ms = ~15 snimku. Zive LV ⇒ radove desitky zmen. */
    {
        uint32_t a0 = lv_buf_live(), prev = a0, chg = 0;
        for (int i = 0; i < 64; i++) {
            uint32_t v = lv_buf_live();
            if (v != prev) { chg++; prev = v; }
            msleep(8);
        }
        uint32_t i3 = dg_rot_n % DG_RING;
        dg_rot_ms[i3] = now; dg_rot_chg[i3] = (uint16_t)chg; dg_rot_a0[i3] = a0;
        dg_rot_n++;
    }

    /* (1c) B1307 (b) — TYZ buffer 2x s odstupem ~300 ms (~9 snimku). */
    dgs_probe(now);

    /* (2b) B1302 — BURST: poll bezi jen 1x za ~4 s, coz je na snimkovou frekvenci
     *      uplne slepe. Tesna smycka 64 cteni zmeri, jestli se adresa prepina
     *      doopravdy (a jak casto) — nezavisle na kadenci pollu. */
    {
        uint32_t prev = (uint32_t)shamem_read(0xC0F04A08u);
        uint32_t chg = 0;
        for (int q = 0; q < 64; q++) {
            uint32_t v = (uint32_t)shamem_read(0xC0F04A08u);
            if (v != prev) { chg++; prev = v; }
        }
        dg_hda_burst = chg;
        dg_hda_b_ms  = now;
    }

    /* (2) hdadr = nezavisly snimkovy citac (double buffering develop vystupu) */
    uint32_t hd = (uint32_t)shamem_read(0xC0F04A08u);
    if (hd != dg_hda_last) { dg_hda_last = hd; dg_hda_chg++; dg_hda_ms = now; }
}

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
#define PVS_ON   0   /* B1322: VYP — test skalovaci vetve musi byt jednoprovmenny.
                      * (Override `C0F38xxx` pri +7 sice nezabiji (B1321: zil 35 s),
                      * ale michal by do vysledku druhou zmenu.)
                      * Drive 1 (B1314: zapisy ZPET ZAP, mereni na ZIVEM obraze). */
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
#define PVS_H    1904u          /* nechavame nativni */
#define PVS_NAT_V 1273u         /* nativni Preview_V = podpis, na ktery hradlujeme */
#define PVS_N    20   /* B1320: +C0F3ABE0 +C0F3AC14 (sonda B1319) */

/* {registr, dV, dH, druh}  druh: 0 = lo je H+dH, 1 = lo je H/4+dH, 2 = lo konstantni */
/* 5. sloupec = NATIVNI X1 hodnota (zmerena sondou B1290) — pouziva se jako
 * nejtesnejsi mozny klic pri blokovem zapisu: substituujeme jen slovo, ktere
 * se PRESNE rovna ocekavanemu nativu, takze nelze trefit cizi slovo. */
static const uint32_t pvs_tab[PVS_N][5] = {
    { 0xC0F38070u, 14, 10, 1, 0x050701E6u }, { 0xC0F38134u, 10, 10, 1, 0x050301E6u },
    { 0xC0F38144u, 11, 10, 1, 0x050401E6u }, { 0xC0F3844Cu,  6,  9, 1, 0x04FF01E5u },
    { 0xC0F3AE50u,  6, 11, 1, 0x04FF01E7u }, { 0xC0F3AE70u,  6, 11, 1, 0x04FF01E7u },
    { 0xC0F3A04Cu,  6, 43, 0, 0x04FF079Bu }, { 0xC0F3A0A0u, 10, 16, 0, 0x05030780u },
    { 0xC0F3A0B0u, 10, 12, 0, 0x0503077Cu }, { 0xC0F3A76Cu, 14, 85, 0, 0x050707C5u },
    { 0xC0F3A77Cu, 13, 85, 0, 0x050607C5u }, { 0xC0F3AD9Cu,  6, 43, 0, 0x04FF079Bu },
    { 0xC0F3ADB0u,  6, 29, 0, 0x04FF078Du }, { 0xC0F3AE84u,  8, 45, 0, 0x0501079Du },
    { 0xC0F3B054u,  6,  7, 0, 0x04FF0777u }, { 0xC0F3B070u,  6, 87, 0, 0x04FF07C7u },
    { 0xC0F3B074u,  0, 87, 0, 0x04F907C7u }, { 0xC0F3B0BCu,  0,  9, 0, 0x04F90779u },
    /* B1320 — dva registry, ktere sonda B1319 nasla NEZAVISLE (ROM tabulka
     * jednotek -> `blok+8`) a v sade 18 chybely. `lo = 1792` je KONSTANTA
     * (druh 2), ne odvozena z H. => project_B1319_sonda_jednotek_2026_08_31 */
    { 0xC0F3ABE0u,  6, 1792, 2, 0x04FF0700u }, { 0xC0F3AC14u,  6, 1792, 2, 0x04FF0700u },
};
/* B1317 — V uz neni konstanta: schodiste hleda MEZ, pri ktere obraz jeste zije. */
static volatile uint32_t pvs_v_cur = PVS_V;
static uint32_t pvs_val(int i)
{
    /* B1320: druh 2 = `lo` je KONSTANTA (nedopocitavat z H!). Dosud nebyl
     * implementovan a spadal do vetve `H+dH` — s prichodem C0F3ABE0/AC14 by
     * to zapsalo nesmysl. */
    uint32_t lo = (pvs_tab[i][3] == 2) ? (uint32_t)pvs_tab[i][2]
                : (pvs_tab[i][3] == 1) ? (PVS_H / 4 + pvs_tab[i][2])
                                       : (PVS_H     + pvs_tab[i][2]);
    return ((pvs_v_cur + pvs_tab[i][1]) << 16) | lo;
}
/* B1293 — blokovy zapis (EngDrvOuts): rodiny C0F3A/C0F3B pres engio chokepoint
 * NECHODI (`videl=0` u vsech 14), zatimco C0F38xxx ano (a substituce tam DRZI).
 * Tady se proto pokryva druha cesta. Okno je omezene a klic je PRESNA nativni
 * hodnota, takze zapis mimo skutecny blok je prakticky vyloucen. */
#define PVS_BLK_WORDS 128
static volatile uint32_t pvs_blk_seen = 0, pvs_blk_sub = 0;
/* B1321 — KDY substituce strelila. B1294 ukazal, ze Canon pise sadu JEN pri
 * initu LV, tedy drive, nez se hook nainstaluje ⇒ nase substituce ho vzdy minula.
 * Bounce (x5 a zpet) init zopakuje, uz s hookem. Tenhle ring rekne, jestli
 * se to povedlo: cas, registr, `lv_dispsize` a kterou cestou. */
#define PVS_SUB_RING 24
static uint32_t pvs_sub_ms[PVS_SUB_RING], pvs_sub_reg[PVS_SUB_RING];
static uint8_t  pvs_sub_ds[PVS_SUB_RING], pvs_sub_path[PVS_SUB_RING];
static volatile uint32_t pvs_sub_n = 0;
static void pvs_sub_note(uint32_t reg, int path)
{
    uint32_t j = pvs_sub_n % PVS_SUB_RING;
    pvs_sub_ms[j]   = (uint32_t)get_ms_clock();
    pvs_sub_reg[j]  = reg;
    pvs_sub_ds[j]   = (uint8_t)lv_dispsize;
    pvs_sub_path[j] = (uint8_t)path;
    pvs_sub_n++;
}
/* B1294 — v `edo_hook`u je semantika `regs[1]` NEVYJASNENA: blokovy kod ji bere
 * jako UKAZATEL (`b[k]`), zatimco citac `F37` jako HODNOTU. Obojí naraz platit
 * nemuze. Misto hadani se zkusi OBE interpretace a k tomu catch-all, ktery
 * prozradi, jake adresy rodin C0F3A/C0F3B tudy vubec chodi. */
static volatile uint32_t pvs_sgl_seen = 0, pvs_sgl_sub = 0;
/* ===== B1295 — POZDNI ZAPIS TECH, KTERE CANON NEPREPISUJE ==================
 * B1294 zmeril: rodina `C0F3xxxx` chodi pres engio **21 722x**, ale na nasich
 * 14 adres (`C0F3A`/`C0F3B`) **ani jednou** — a pritom v shadow hodnoty MAJI.
 * ⇒ programuji se **jednou pri inicializaci LV**, jeste nez se nas hook
 * nainstaluje, a pak uz na ne Canon nesaha.
 *
 * 🔑 A prave proto na ne NEMUZE platit duvod, proc selhal B1291 (Canon prepsal
 * nase hodnoty): kdyz je nikdo neprepisuje, pozdni zapis vydrzi.
 * Zapis se proto udela **az v ustalenem stavu** (`PVS_LATE_MS`), ne pri stavbe
 * cesty jako v B1291 — tam jsme trefili x5 tvar a Canon to smazal.
 *
 * Klic: zapisuji se **jen registry, ktere prave ted maji NATIVNI hodnotu**
 * (tedy nase substituce je jeste netrefila). Sam se tim seznam omezi na tech 14
 * a nemuze prepsat to, co uz drzi. */
#define PVS_LATE_ON  0   /* B1321: VYP! Pozdni zapis za behu prokazatelne zabiji
                          * obraz uz pri +7 (B1320: `STAIR 1280 ZAMRZLO` proti
                          * `STAIR 0 zije` v temze behu). Ted se testuje JEDINA
                          * zbyla cesta: substituce v INIT okne pri bounce. */
#define PVS_LATE_MS  11000u
static volatile uint32_t pvs_late_done = 0, pvs_late_n = 0;
static uint32_t pvs_late_list[PVS_N * 2 + 1];

/* ===== B1296 — RE-ASSERT KOMPOZITORU: MERENI, NE SOUBOJ ===================
 * B1295: 14 z 18 registru sady drzi, ale **4x `C0F3B0xx` se vraci na nativ** —
 * kompozitor, ktery prepocitava EEKO.
 * CLAUDE.md varuje pred **async re-assertem** (deadlock vs EEKO @62–160 Hz).
 * Proto se tady NEBOJUJE, jen MERI, a to dvema zpusoby s tvrdym stropem:
 *
 *  (A) BURST: jednou zapsat vsechny 4 a hned v tesne smycce 8x precist zpet.
 *      Ukaze, jestli zapis vubec dosedne a **jak rychle** ho EEKO vrati.
 *      Zadny sustained fight ⇒ zadne riziko deadlocku.
 *  (B) OMEZENY RE-ASSERT: nejvyse `PVS_RA_MAX` pokusu z pollu. Pri kazdem se
 *      NEJDRIV precte stav (vratil ho nekdo?) a az pak zapise.
 *
 * Citace rozlisi tri situace:
 *   `land=0`            zapis vubec nedosedne (engio ty adresy nebere)
 *   `land>0, rev>0`     dosedne, ale EEKO ho vraci ⇒ mame rychlost clobberu
 *   `land>0, rev=0`     drzi ⇒ vyhrali jsme a muze se zvysit pocet pokusu */
#define PVS_RA_ON    0   /* B1315: VYP — jednoprovmenny test, jestli obraz zabiji kompozitor */
#define PVS_RA_MAX   60u        /* B1299: vic pokusu — pri +327 se hodnota v radu
                                 * sekund vraci a nas re-assert ji zase nasazuje;
                                 * chceme, aby byla NASE po celou dobu obou dumpu */
#define PVS_SET_AFTER_1X3 2500u   /* B1318: bylo 10000. Poll bezi ~5 s, takze prvni
                                   * prilezitost padla az na ~20,7 s (B1317) — beh do te doby
                                   * skoncil A nahled uz byl zamrzly sam (DGS zil do 11768,
                                   * ZAMRZLO ve 20694). Schodiste musi dobehnout v ZIVEM okne. */
#define PVS_RA_FIRST 5000u      /* B1299: DRIV. Dumpy padaji v ~8,4 s a ~22,6 s;
                                 * pri startu ve 12. s byl prvni dump jeste nativni
                                 * a druhy trefil prepinani ⇒ obrazek nesel vylozit. */
#define PVS_RA_N     4
static const int pvs_ra_idx[PVS_RA_N] = { 14, 15, 16, 17 };   /* C0F3B054/070/074/0BC */
static volatile uint32_t pvs_ra_try = 0, pvs_ra_land = 0, pvs_ra_rev = 0;
static uint32_t pvs_ra_burst[8];
static volatile int pvs_ra_burst_done = 0;
static uint32_t pvs_ra_list[PVS_RA_N * 2 + 1];

static void pvs_ra_step(void)
{
    /* nejdriv zjistit, jestli nam to nekdo vratil od minula */
    for (int k = 0; k < PVS_RA_N; k++) {
        int i = pvs_ra_idx[k];
        if ((uint32_t)shamem_read(pvs_tab[i][0]) == pvs_tab[i][4]) pvs_ra_rev++;
    }
    int j = 0;
    for (int k = 0; k < PVS_RA_N; k++) {
        int i = pvs_ra_idx[k];
        pvs_ra_list[j++] = pvs_tab[i][0];
        pvs_ra_list[j++] = pvs_val(i);
    }
    pvs_ra_list[j] = 0xFFFFFFFFu;
    engio_write(pvs_ra_list);
    pvs_ra_try++;

    /* (A) BURST — jen pri prvnim pokusu: jak rychle to EEKO vrati? */
    if (!pvs_ra_burst_done) {
        pvs_ra_burst_done = 1;
        for (int q = 0; q < 8; q++)
            pvs_ra_burst[q] = (uint32_t)shamem_read(pvs_tab[pvs_ra_idx[0]][0]);
    }
    /* dosedlo to vubec? */
    for (int k = 0; k < PVS_RA_N; k++) {
        int i = pvs_ra_idx[k];
        if ((uint32_t)shamem_read(pvs_tab[i][0]) == pvs_val(i)) pvs_ra_land++;
    }
}

/* ══ B1316 — KTERA CAST SADY OBRAZ ZABIJI ════════════════════════════════════
 * B1315: pozdni zapis 14 registru zabil obraz **do 1 s** (posledni zivy vzorek
 * 19796, prvni zamrzly 20850 se STEJNYM hashem = zadny dalsi snimek uz nevznikl),
 * a to bez re-assertu (`RA pokusu=0`) ⇒ nestaci vynechat RA, protoze tech 14
 * uz **kompozitor `C0F3B0xx` obsahuje** — RA ho jen prepisoval opakovane.
 * ⇒ delit podle rodiny registru:
 *   PVS_LATE_FAM 0 = vse (14)   1 = jen `C0F3Axxx` (10)   2 = jen `C0F3B0xx` (4)
 * B1316 jede `1` — kdyz obraz prezije, zabijel ho kompozitor. */
#define PVS_LATE_FAM 0   /* B1317: zpet cela sada 14 */

/* B1318 BUG z B1317: guard `!= pvs_tab[i][4]` (piš jen registr, který má ještě
 * NATIVNÍ hodnotu) je správný pro JEDNORÁZOVÝ zápis, ale zabíjí schodiště —
 * po kroku 1 už žádný registr nativní není ⇒ kroky 2..8 postaví k=0, `pvs_late_n=0`
 * a `engio_write` se vůbec nezavolá. B1317 tedy fakticky změřilo jen krok 1.
 * ⇒ `only_native=0` guard vypne (schodiště přepisuje vlastní předchozí hodnotu). */
static void pvs_late_write_ex(int only_native)
{
    int k = 0;
    for (int i = 0; i < PVS_N; i++) {
        uint32_t reg = pvs_tab[i][0];
        if (PVS_LATE_FAM == 1 && (reg & 0xFFFFF000u) == 0xC0F3B000u) continue;
        if (PVS_LATE_FAM == 2 && (reg & 0xFFFFF000u) != 0xC0F3B000u) continue;
        if (only_native &&
            (uint32_t)shamem_read(pvs_tab[i][0]) != pvs_tab[i][4]) continue;  /* uz nase */
        pvs_late_list[k++] = pvs_tab[i][0];
        pvs_late_list[k++] = pvs_val(i);
    }
    pvs_late_list[k] = 0xFFFFFFFFu;
    pvs_late_n = (uint32_t)(k / 2);
    if (pvs_late_n) engio_write(pvs_late_list);
    pvs_late_done = 1;
}
static void pvs_late_write(void) { pvs_late_write_ex(1); }

/* ══ B1317 — SCHODISTE: PRI JAKEM `V` OBRAZ JESTE ZIJE ═══════════════════════
 * B1315 i B1316 zabily obraz **do 1 s a natrvalo** — a to jak celou sadou 14,
 * tak jen rodinou `C0F3Axxx` (10, kompozitor preskocen, `n=10`). ⇒ neni to
 * „ktery registr", protoze zabijeji obe pulky nezavisle. Zbyva druha promenna:
 * **jak velky skok** — `PVS_V=1600` je **+327** nad nativ 1273, a B1298 uz
 * jednou videl, ze pri `+27` hodnota drzela, kdezto pri velkem posunu se
 * v radu sekund vracela.
 * ⇒ Misto dalsich behu po jednom najde JEDEN beh mez: zapisuje sadu s rostoucim
 *   `V` a po kazdem kroku overi zivost. Jakmile obraz umre, konci (uz se
 *   nevzpamatuje, viz B1315: 35 s zamrzly).
 * Log: `STAIR <v> <ms> zije|ZAMRZLO`. Posledni `zije` = hledana mez. */
static const uint16_t pvs_stair[] = { 1280, 1290, 1300, 1320, 1350, 1400, 1500, 1600 };
#define PVS_STAIR_N ((int)(sizeof(pvs_stair)/sizeof(pvs_stair[0])))
static uint32_t pvs_st_ms[PVS_STAIR_N + 1]; static uint16_t pvs_st_v[PVS_STAIR_N + 1];
static uint8_t  pvs_st_live[PVS_STAIR_N + 1];  /* B1318: +1 = baseline (v=0) */ static volatile uint32_t pvs_st_n = 0;

/* B1318 — zivost tehoz bufferu ve dvou okamzicich (jedine platne mereni,
 * [[feedback_liveness_jen_ze_stejneho_bufferu]]). Vraci 1 = zije. */
static int pvs_stair_live(void)
{
    uint32_t a = lv_buf_live(), h1 = 0, h2 = 0;
    if (!a) return 0;
    for (int i = 0; i < 64; i++) h1 = (h1 << 1) ^ MEM(a + (uint32_t)i * 4096u);
    msleep(250);
    for (int i = 0; i < 64; i++) h2 = (h2 << 1) ^ MEM(a + (uint32_t)i * 4096u);
    return h1 != h2;
}

/* B1320 — POMALA SMRT. B1319 ukazal, ze zapis nemusi zabit hned: override
 * `C0F38xxx` v B1317 nechal obraz zit jeste v 11,8 s a mrtvy byl az ve 20,7 s.
 * Krok schodiste (250 ms) takovou smrt NEZACHYTI. */
#define PVS_SLOW_N 8
static uint32_t pvs_slow_ms[PVS_SLOW_N]; static uint8_t pvs_slow_live[PVS_SLOW_N];
static volatile uint32_t pvs_slow_n = 0;

static void pvs_stair_run(void)
{
    /* B1318 krok 0 = BASELINE bez jedineho zapisu. B1317 ukazalo, ze nahled
     * v 1x3 zamrza i SAM (DGS zil do 11768, ZAMRZLO ve 20694, a mezi tim jsme
     * nic nezapsali) ⇒ bez teto kotvy nelze „umrelo po zapisu" odlisit od
     * „umrelo by tak jako tak". `v=0` v logu = baseline. */
    pvs_st_v[0]    = 0;
    pvs_st_live[0] = (uint8_t)pvs_stair_live();
    pvs_st_ms[0]   = (uint32_t)get_ms_clock();
    pvs_st_n       = 1;
    if (!pvs_st_live[0]) return;           /* obraz uz byl mrtvy — nemerit */

    for (int q = 0; q < PVS_STAIR_N; q++) {
        pvs_v_cur     = pvs_stair[q];
        pvs_late_done = 0;                 /* seznam se postavi znovu */
        pvs_late_write_ex(0);              /* B1318: BEZ guardu na nativ */
        /* B1318: stopa vznika HNED po zapisu, jeste pred merenim — kdyby beh
         * skoncil uprostred (B1317 skoncil), z logu je aspon videt, kam doslo. */
        pvs_st_v[pvs_st_n]    = pvs_stair[q];
        pvs_st_ms[pvs_st_n]   = (uint32_t)get_ms_clock();
        pvs_st_live[pvs_st_n] = 2;         /* 2 = zapsano, jeste nezmereno */
        pvs_st_n++;
        dg_event(2);
        msleep(250);
        pvs_st_live[pvs_st_n - 1] = (uint8_t)pvs_stair_live();
        pvs_st_ms[pvs_st_n - 1]   = (uint32_t)get_ms_clock();
        if (!pvs_st_live[pvs_st_n - 1]) break;   /* umrelo — dal nema smysl */
    }
}

/* B1320 — sledovani POMALE smrti po schodisti: 8 vzorku po ~3 s (~24 s).
 * Log `SLOW <cas> zije|ZAMRZLO`; prvni `ZAMRZLO` rika, ZA JAK DLOUHO po zapisu
 * obraz umrel. Bez toho by se pomala smrt (B1317: az ve 20,7 s) jevila jako
 * „schodiste proslo, vse zije". */
static void pvs_slow_watch(void)
{
    for (int q = 0; q < PVS_SLOW_N; q++) {
        msleep(2750);
        pvs_slow_live[q] = (uint8_t)pvs_stair_live();   /* +250 ms uvnitr */
        pvs_slow_ms[q]   = (uint32_t)get_ms_clock();
        pvs_slow_n++;
        if (!pvs_slow_live[q]) break;                   /* uz je mrtvy */
    }
}

static volatile uint32_t pvs_fam_edo = 0, pvs_fam_eng = 0;
static uint32_t pvs_fam_last_edo = 0, pvs_fam_last_eng = 0;
static uint32_t pvs_list[PVS_N * 2 + 1];
static volatile uint32_t pvs_subs = 0;
static uint32_t pvs_before[PVS_N], pvs_after[PVS_N];
static volatile uint32_t pvs_seen[PVS_N], pvs_hit[PVS_N];

static void pvs_apply(void)
{
    for (int i = 0; i < PVS_N; i++) {
        uint32_t hi = PVS_V + pvs_tab[i][1];
        uint32_t lo = (pvs_tab[i][3] == 2) ? (uint32_t)pvs_tab[i][2]   /* B1320 */
                    : (pvs_tab[i][3] == 1) ? (PVS_H / 4 + pvs_tab[i][2])
                                           : (PVS_H     + pvs_tab[i][2]);
        pvs_before[i]     = (uint32_t)shamem_read(pvs_tab[i][0]);
        pvs_list[i * 2]   = pvs_tab[i][0];
        pvs_list[i*2 + 1] = (hi << 16) | lo;
    }
    pvs_list[PVS_N * 2] = 0xFFFFFFFFu;
    engio_write(pvs_list);                       /* CELA SADA NARAZ */
    for (int i = 0; i < PVS_N; i++)
        pvs_after[i] = (uint32_t)shamem_read(pvs_tab[i][0]);
    pvs_subs++;
}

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
#define ED9_RING 4
static volatile uint32_t ed9r_n = 0;
static uint32_t ed9r_buf[ED9_RING], ed9r_ms[ED9_RING];
static uint32_t ed9r_ds[ED9_RING],  ed9r_ca[ED9_RING];
static uint32_t ed9r_w[ED9_RING][8];
/* okoli prvni predlohy: -0x10 .. +0x30 (aby byla videt i pripadna dvojice) */
static uint32_t ed9_env[16];
static volatile uint32_t ed9_env_rev = 0;   /* kolikrat se predloha za behu zmenila */
static uint32_t ed9_env0[16];
static volatile int ed9_env_cap = 0;

/* R015 — OPRAVA MERENI. `shamem_read()` cte STINOVOU kopii hodnot, ktere prosly
 * engio cestou. EDMAC deskriptory se nastavuji pres `SetEDmac` primym zapisem do
 * MMIO, takze ve stinu NEJSOU — R014 proto vratilo same nuly (krome `+0x10`,
 * ktery jsme tam sami zapsali my v R012).
 * Ctou se proto OBE varianty vedle sebe: `sh` = stin, `mm` = primy MMIO. */
/* ===== R016 — ZACHYTIT CANONUV VLASTNI ZAPIS DESKRIPTORU ===================
 * Dekompilace `SetEDmac` (0xFFA02DB8) -> worker `FUN_00802C84` dala definitivni
 * mapu (a sedi na ML `struct edmac_info` do jednoho):
 *     base+0x0C = (yn<<16)|xn   maska 0x0FFF1FFF
 *     base+0x10 = (yb<<16)|xb   maska 0x7FFFFFFE   <- „Size B"
 *     base+0x14 = (ya<<16)|xa   maska 0x7FFFFFFE
 *     base+0x18 = off1b   +0x1C = off2b   +0x20 = off1a   +0x24 = off2a   +0x28 = off3
 * a cely deskriptor se zapisuje JEDNIM BLOKOVYM ZAPISEM 8 registru od `base+0x0C`
 * pres `EngDrvOuts`. ⇒ Tady je videt VSECH OSM hodnot naraz, presne jak je Canon
 * posila — misto abychom hadali jedno pole.
 *
 * `yb` ma 15 bitu, takze 1477 se tam VEJDE; R012 tedy nespadlo na rozsah, ale na to,
 * ze jsme menili 1 pole z 8. Ctení MMIO tu nepomuze (vraci nuly) a stin ma jen
 * to, co samo proslo engio cestou.
 *
 * Kanal 9 = 0xC0F04900 ⇒ blok zacina na 0xC0F0490C. PASIVNE, zadny zapis. */
/* ===== B1288 — DRUHA POLOVINA BILALOVA PARU: EDMAC#9 VERTICAL ==============
 * Uzivatel (2026-08-31): „nemame tedy obdobnou edmac9? byli jsme blizko, LCD
 * pocitalo s vice pixely, obraz se sam desqueezl a jen chybelo dodat misto
 * rozsypaneho bufferu spravny pocet radku."
 * Sedi to na [[reference_bilal_edmac24_is_protection_not_lever_2026_08_26]],
 * ktera ma vlastni sekci „NASE MEZERA": `#24` redirect mame, `C0F08184` mame,
 * ale **druha polovina Bilalova paru nikdy nebezela v zadnem behu**.
 *
 * Bilal doslova:
 *   // 0xC0F08184 = RAW V - 1 ... also related to EDMAC#9 vertical size
 *   // EDMAC_24_Redirect required BEFORE increasing 0xC0F08184, else RAW CORRUPTED
 *   static uint32_t EDMAC_9_Vertical_1 = 0;   // 0x453, set in 0xC0F04910 = Size B
 *   MEM(EDMAC_9_Vertical_1) = (RAW_V - 1) + Preview_V_Recover;
 * a nastavuje je VZDY SPOLU (`EDMAC_24_Redirect` ruku v ruce s
 * `EDMAC_9_Vertical_Change`), nikdy jedno bez druheho.
 *
 * ⚠️ Pise do RAM PREDLOHY, ne do registru — deskriptor EDMAC je z CPU write-only
 * (R061). Nase predloha chodi sem: `edo_hook` dostava v `regs[1]` ukazatel na
 * osmislovni blok, ktery `EngDrvOuts` teprve vysype do `C0F0490C`.
 * ⇒ substituce presne na chokepointu, synchronne, jako u payloadu.
 *
 * Zmerene nativni hodnoty (posledni beh): `10 = 0x0437012C` = `(yb<<16)|xb`
 *   ⇒ yb = 0x437 = **1079** radku, xb = 0x12C = 300.
 * Bilaluv protejsek je 0x453 = 1107 — tentyz rad, takze mapovani sedi.
 * Cil: dodat tolik radku, kolik uz zada zvednuty producent ⇒ **yb = 0x961 = 2401**,
 * tedy `(0x961 << 16) | 0x12C = 0x0961012C`. `xb` se NESAHA.
 * Ochrana proti poskozeni RAW = `#24` redirect, ktery uz mame (`E24_ON = 1`). */
#define E9V_ON    0   /* B1290: VYP — sonda je ciste pasivni, zadna substituce */
#define E9V_YB    0x961u              /* 2401 = tataz hodnota jako C0F08184 */
#define E9V_XB    0x12Cu              /* 300 — nativni, nesahat */
#define E9V_GATE  0x0962011Bu         /* jen zivy 1x3 X1 readout */
static volatile uint32_t e9v_s = 0, e9v_pre = 0, e9v_post = 0, e9v_skip = 0;

#define EDO_HOOK_ADDR 0xFF290DA4
#define EDO_HOOK_ORIG 0xE92D47FC

static volatile int      edo_ret  = -1;
static volatile uint32_t edo_hits = 0, edo_ch9 = 0;
static uint32_t edo_w[8];

/* ===== R019 — ZACHYTIT BLOKY ROVINY ========================================
 * Sken ROM (2026-08-28) nasel kompaktni per-mode listy roviny na `0xFFE637E0`+:
 *   `C0F37A6C..37AAC` (17 dvojic) a `C0F37B88..37BDC` (18 dvojic), oboje 4x
 *   (rovina 3950 foto / 1380 x5 / 1318 X1 / 692 60p) ⇒ rovina = 35 registru,
 *   z toho se mezi rezimy meni DEVET. My psali TRI.
 *   ⇒ [[reference_rovina_je_9_registru_ne_3_2026_08_28]]
 *
 * Hodnoty pro nas cil ale z ROM dopocitat NEJDE: pomer `37A84hi/V` je
 * 0,917 (X1) / 0,941 (x5) / 0,918 (foto) — zadna cista formule, a odvozovat ji
 * ze tri bodu je numerologie.
 * ⇒ Misto hadani se zachyti, co Canon v kazdem rezimu SKUTECNE zapisuje.
 * Bloky se pisou pres `EngDrvOuts` stejne jako EDMAC deskriptory, takze staci
 * rozsirit filtr uz existujiciho hooku. Ciste pasivni.
 *
 * ⚠️ x5 sadu NELZE prehrat verbatim (user 2026-08-28): x5 cte vodorovne jinak
 * (readout H_kod 491 vs 283; rovina H 936 vs 520), takze by se nastavil H, ktery
 * readout nedodava. Menit lze jen svisla pole. */
#define PLA_BASE  0xC0F37A6Cu
#define PLB_BASE  0xC0F37B88u
static volatile uint32_t edo_pla = 0, edo_plb = 0;
static volatile uint32_t blk_n = 0;
static uint32_t blk_base = 0, blk_w0 = 0, blk_ca = 0;
static uint32_t pla_w[17], plb_w[18];

/* ══ R031: LOV NA C0F115xx — kdo v X1 zapisuje instanci C0F11548 ═════════════
 * R030 dokazal, ze FUN_ff68b91c se v X1 NEVOLA (hits=0), ale hodnota
 * 1154c=0x027D0280 v shadow JE ⇒ musela projit jednou ze dvou cest:
 *   ROV = engio_write pair-list (0xFF290F9C)  ... 12270 volani/beh
 *   EDO = EngDrvOuts blokovy zapis (0xFF290DA4) ... 7887 volani/beh
 * Filtrujeme obe na C0F115xx. Pasivni. */
#define I15_RING 6
static volatile uint32_t i15_n = 0;                      /* blokovy zapis */
static uint32_t i15_base[I15_RING], i15_ca[I15_RING], i15_ds[I15_RING], i15_ms[I15_RING];
static uint32_t i15_w[I15_RING][8];
#define L15_RING 8
static volatile uint32_t l15_n = 0;                      /* pair-list */
static uint32_t l15_reg[L15_RING], l15_val[L15_RING], l15_ca[L15_RING];
static uint32_t l15_ds[L15_RING], l15_ms[L15_RING];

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
static uint32_t hd_addr;
static volatile uint32_t hdb2_pre = 0, hdb2_a10 = 0, a10_seen = 0;   /* B1368/B1369 */
static volatile uint32_t te2_n;
/* R059: TimerB substituce — nativ se ZACHYTI v pollu (2599, ne 2600 — nehadat),
 * a substituuje se v okamziku, kdy hodnotu pise Canon/crop_rec. */
static uint32_t fx_nat, fx_tgt;
static volatile uint32_t fx_sub = 0, fx_lsub = 0;

#define A0X_RING 24
static volatile uint32_t a0x_n = 0, a08_sub = 0, a10_sub = 0;
static uint32_t a0x_reg[A0X_RING], a0x_val[A0X_RING], a0x_ca[A0X_RING];
static uint32_t a0x_ms[A0X_RING], a0x_src[A0X_RING];   /* src: 1=single 2=blok 3=list */

/* R054: drzime PRVNICH N, ne poslednich — v R053 se `C0F04A10` v poslednich 12
 * z 50 neobjevil, takze se pise brzy. */
static void a0x_note(uint32_t reg, uint32_t val, uint32_t ca, uint32_t src)
{
    uint32_t i = a0x_n;
    if (i >= A0X_RING) { a0x_n++; return; }
    a0x_reg[i] = reg; a0x_val[i] = val; a0x_ca[i] = ca;
    a0x_ms[i]  = (uint32_t)get_ms_clock(); a0x_src[i] = src;
    a0x_n++;
}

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
#define LSZ_NAT_1155C 0x04F9076Fu    /* 1274 x 1904 — nativni vstup resizeru */
#define LSZ_NEW_1155C 0x0923076Fu    /* 2340 x 1904 */
#define LSZ_NAT_1154C 0x027D0280u    /* 637/640  -> 1274 -> 1280 */
#define LSZ_NEW_1154C 0x027D0492u    /* 637/1170 -> 2340 -> 1274 (Canonova hodnota) */
static volatile uint32_t lsz_seen=0, lsz_sub=0, lsz_pre5=0, lsz_post5=0,
                         lsz_pre1=0, lsz_post1=0, lsz_t=0;

static void edo_fast(uint32_t *regs);   /* B1507: definice az za rov_fast */
static void edo_hook_b(uint32_t *regs, uint32_t *stack, uint32_t pc)
{
    if (!lvfix_on) return;   /* LVFIX3 prepinac */
    if (RECORDING) return;   /* MOD69: za REC 0 substituci (MOD63/64 edo_fsub 0) — jako engio MOD68 */
    if (FAST_HOOKS) { edo_fast(regs); return; }
    edo_hits++;
    uint32_t base = regs[0];
    uint32_t *b = (uint32_t *)regs[1];
    if (!b || ((uint32_t)b & 3)) return;

    /* R028: celá rodina C0F37xxx, ne jen dvě přesné báze — blok muze zacinat
     * jinde nez na hlave listu a pak by stary filtr mlcel. */
    /* R031: instance C0F115xx blokove (tudy jde FUN_ff68b91c -> EngDrvOuts) */
    if ((base & 0xFFFFFF00u) == 0xC0F04A00u)
        a0x_note(base, b ? b[0] : 0, (uint32_t)PATCH_HOOK_CALLER(), 2);

    if ((base & 0xFFFFFF00u) == 0xC0F11500u) {
        uint32_t j = i15_n % I15_RING;
        i15_base[j] = base;
        i15_ca[j]   = (uint32_t)PATCH_HOOK_CALLER();
        i15_ds[j]   = (uint32_t)lv_dispsize;
        i15_ms[j]   = (uint32_t)get_ms_clock();
        for (int k = 0; k < 8; k++) i15_w[j][k] = b[k];
        i15_n++;
        /* B1427 — volani je VZDY prelozene, hradlo je runtime */
        if (base == 0xC0F11548u) {
            lsz_seen++;
            if (lsz_run && b[5] == LSZ_NAT_1155C) {
                lsz_pre5 = b[5];  b[5] = LSZ_NEW_1155C;  lsz_post5 = b[5];
                if (b[1] == LSZ_NAT_1154C) {
                    lsz_pre1 = b[1];  b[1] = LSZ_NEW_1154C;  lsz_post1 = b[1];
                }
                lsz_t = (uint32_t)get_ms_clock();
                lsz_sub++;
            }
        }
    }

    if ((base & 0xFFFFF000u) == 0xC0F37000u) {
        blk_n++;
        blk_base = base;
        blk_w0   = b[0];
        blk_ca   = (uint32_t)PATCH_HOOK_CALLER();
    }

    /* B1294 — catch-all: chodi rodiny C0F3A/C0F3B vubec tudy? */
    if ((base & 0xFFFF0000u) == 0xC0F30000u) { pvs_fam_edo++; pvs_fam_last_edo = base; }
    /* B1294 — druha interpretace: `regs[0]` = registr, `regs[1]` = HODNOTA */
    if (PVS_ON) {
        for (int i = 0; i < PVS_N; i++) {
            if (base != pvs_tab[i][0]) continue;
            pvs_sgl_seen++;
            if (regs[1] == pvs_tab[i][4]) {
                pvs_before[i] = regs[1];
                regs[1] = pvs_val(i);
                pvs_after[i] = regs[1];
                pvs_hit[i]++;
                pvs_sgl_sub++;
                pvs_sub_note(base, 1);         /* B1321 */
            }
            break;
        }
    }

    /* B1293 — preview sada i v blokove ceste */
    if (PVS_ON && (base & 0xFFF00000u) == 0xC0F00000u) {
        for (int i = 0; i < PVS_N; i++) {
            uint32_t reg = pvs_tab[i][0];
            if (reg < base) continue;
            uint32_t off = (reg - base) >> 2;
            if (off >= PVS_BLK_WORDS) continue;
            pvs_blk_seen++;
            if (b[off] == pvs_tab[i][4]) {           /* PRESNA nativni hodnota */
                pvs_before[i] = b[off];
                b[off] = pvs_val(i);
                pvs_after[i] = b[off];
                pvs_hit[i]++;
                pvs_blk_sub++;
                pvs_sub_note(reg, 0);          /* B1321 */
            }
        }
    }

    if (base == 0xC0F0490Cu) {                       /* EDMAC#9 deskriptor */
        for (int i = 0; i < 8; i++) edo_w[i] = b[i];
        /* R061: zaznamenat ADRESU predlohy (= Bilaluv EDMAC_9_Vertical_1),
         * cas a dispsize — at se pozna, ktery zapis patri 1x3 X1. */
        {
            uint32_t j = ed9r_n % ED9_RING;
            ed9r_buf[j] = (uint32_t)b;
            ed9r_ms[j]  = (uint32_t)get_ms_clock();
            ed9r_ds[j]  = (uint32_t)lv_dispsize;
            ed9r_ca[j]  = (uint32_t)PATCH_HOOK_CALLER();
            for (int i = 0; i < 8; i++) ed9r_w[j][i] = b[i];
            ed9r_n++;
        }
        /* B1288 — substituce predlohy, synchronne, jen v zivem 1x3 */
        if (E9V_ON && IS13V((uint32_t)shamem_read(0xC0F06804u))) {
            if (!e9v_s) e9v_pre = b[1];          /* b[1] = +0x10 = Size B */
            b[1] = (E9V_YB << 16) | E9V_XB;
            e9v_post = b[1];
            e9v_s++;
        } else {
            e9v_skip++;
        }
        edo_ch9++;
        return;
    }
    if (base == PLA_BASE) {                          /* rovina, blok A */
        for (int i = 0; i < 17; i++) pla_w[i] = b[i];
        edo_pla++;
        return;
    }
    if (base == PLB_BASE) {                          /* rovina, blok B */
        for (int i = 0; i < 18; i++) plb_w[i] = b[i];
        edo_plb++;
        return;
    }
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
#define TE2_PREINIT   1
#define LCD_SQ_ON     1   /* B1493 zpet. B1467 */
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
#define HIVT_ROWS        2402u
#define HIVT_NAT         0x01BD2C78u
#define HIVT_KEY(v)      ((((uint32_t)(v)) & ~0x40000000u) == HIVT_NAT)
static volatile uint32_t hivt_ready = 0, hivt_addr = 0, hivt_try = 0, hivt_bad = 0;
static volatile uint32_t hivt_hdr = 0, hivt_t = 0, hivt_chk = 0, hivt_nomem = 0;
static volatile uint32_t arm_t = 0, hivt_last_try = 0;   /* B1459/B1460 */
#define E24_REDIR_ADDR   (HIVT_ON && hivt_ready)
#define E24_ADDR         (hivt_addr)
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
#define PSET_ON   1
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
static uint32_t pset_list[2 * PSET_N + 3];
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
#define DSET_ON 1   /* B1493 zpet */
#define DSET_N 5
static const uint32_t dset_reg[DSET_N] = { 0xC0F38070u, 0xC0F38080u, 0xC0F38094u, 0xC0F42014u, 0xC0F4204Cu };
static volatile uint32_t dset_seen[DSET_N], dset_subn[DSET_N], dset_last[DSET_N];
#define DSET_DELTA (DEV_V + 4u - 1278u)   /* B1498: bylo 0x42A (2344-1278) */
#define DSET_KEY(v)  (((((uint32_t)(v)) >> 16) >= 0x500u) && ((((uint32_t)(v)) >> 16) <= 0x510u))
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
#define H4_ON   1
/* B1491 — HEAD3 C0F0713C (asintes 0x94A = RAW_V-0x18 = PRED koncem snimku). Bilal:
 * HEAD3 = RAW_V+1 („image freeze when going above ... because of HeadTimer 3").
 * B1490: SSLT stin 2352 SAM zpusobi capture 2355 r. + kazdy 2. snimek pryc
 * (B1489 bez stinu 24/s). ⚠️ tez PODEZRELY PRI NAHRAVANI (jako HEAD4). Vyp: H3_ON 0. */
#define H3_ON   1   /* B1515: ZAP 0x930 — prepro konci 2309 (08184), Stop o 26 r. driv = ~0,4 ms vic na pripravu (B1514 DeadLine 35 pct) */
#define H3_NAT  0x94Au
#define H3_KEY(v) ((v) == H3_NAT || (v) == 0x93Au)   /* R169: 1x3 s pomerem 24p ma HEAD3 0x93A (= RAW_V 2362) */
/* B1492: B1491 (0x963, +25 r.) = HORSI: capture kazdy 3. snimek (125 ms) + disco
 * mozaika ⇒ zavislost monotonni, jsme na hrane casovani ⇒ opacny smer: DRIV. */
#define H3_NEW  0x930u
static volatile uint32_t h3_seen = 0, h3_sub = 0, h3_last = 0;
#define H4_NAT  0x527u
/* B1485: B1484 (0x957) = UPLNY FREEZE pri initu 1x3 — HEAD4 lezel ZA HEAD3 (0x94A,
 * Bilal: HEAD3 = strop, nad nim zamrzne) ⇒ udalost HEAD4 nikdy neprisla.
 * Ted presne Bilaluv vzorec HEAD4 = RAW_V - 0x3A = 0x962 - 0x3A = 0x928 (< HEAD3). */
/* B1502: NATIVNI VZTAH HEAD4 = 08184 + 2 (nativ 0x525 -> 0x527). B1484 (0x957 = 2389+2) lezel
 * ZA HEAD3 0x94A ⇒ freeze; ted je 08184 = ARM_ROWS-1 = 2293 ⇒ HEAD4 = 2295 < HEAD3 2378.
 * Hypoteza: HEAD4 = „konec LV okna" ⇒ dokonceni pyramidy (SHREK) jeste pred Stopem. */
#define H4_NEW  (SSLT_SH_V + 39u)   /* = ARM_ROWS+1 = 08184+2 = 2295 */
static volatile uint32_t l13_ms = 0, p84_late = 0;   /* B1499: cas posledniho 1x3 listu (rov) */
static volatile uint32_t h4_seen = 0, h4_sub = 0, h4_eseen = 0, h4_esub = 0, h4_last = 0;
#define PSET_KEY(v)  (((((uint32_t)(v)) >> 16) >= 0x524u) && ((((uint32_t)(v)) >> 16) <= 0x961u))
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
static uint32_t hd10_st[12];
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

/* ═══ B1235 — PREVIEW GEOMETRIE: JEHO VZOR, NASE REGISTRY ═════════════════
 * User 2026-08-30: „my musime najit co presne to je v EOSM ROM a pak ekvivalent
 * hledat v 5D3. On nam to nasel, jen v jine ROM, my musime hledat podle jeho vzoru."
 *
 * Zjisteno (pocty vyskytu v obou ROM):
 *                     EOSM   5D3
 *   C0F11B9C           65x    **0x**      <- jeho hlavni preview registr
 *   C0F11B8C/BCC/ACC/A8C 65x  **0x**      <- NEEXISTUJI na 5D3
 *   C0F11BC8           66x     1x
 *   C0F1A00C           59x     3x
 *   C0F11394           47x    **27x**     <- na 5D3 dominantni, on ho NESAHA
 * ⇒ Rodina registru je model-specificka. **Bilaluv preview set (11Bxx) na 5D3
 *   proste NENI**; tutez ROLI tu hraje `C0F11394` (+ `C0F1A00C`).
 * ⇒ Neportujeme adresy, portujeme **roli a metodu**: substituce pri commitu.
 *
 * A protoze uplnou mnozinu registru te role neznáme, **klicuje se HODNOTOU**:
 * cokoli, co Canon zapisuje jako nativni preview geometrii
 *     0x04F9076F = (1274-1)<<16 | (1904-1)
 * se prepise na
 *     0x0923076F = (2340-1)<<16 | (1904-1)
 * Tim se trefi `11394`, `1A00C`, `1155C` **i sourozenci, o kterych nevime** —
 * a soucasne se do logu zapise, KTERE registry to byly (uplna mnozina, presne
 * to, co user chtel od zacatku: [[feedback_hledat_nativni_hodnotu_ne_cilovou]]).
 *
 * 2340 (ne 2401) zamerne: musi sedet na `te2 V_in`, odkud uz `C0F1155C` je
 * `0x0923076F`. Producent zustava vys (2401) = rezerva, jak to dela i Bilal
 * („more than actual RAW_V"). */
#define GEO_ON   0  /* B1399: VYP — PASIVNI PROBE. Bylo: B1257: ZAP — te2 i develop musi rikat TOTEZ co payload */
/* ═══ B1257 — JEDNO CISLO PRO CELY RETEZ ══════════════════════════════════
 * B1256 ukazal, ze retez ma DVA nezavisle zdroje a payload neridi oba:
 *     payload +0x144  ->  hdsz (04A10) a preview (1A00C)   ... poslouchaji
 *     te2 radek       ->  resizer (1155C) a develop (11394) ... neposlouchaji
 * V B1256 tedy hdsz+preview rekly 1000, ale te2 zustalo 1274 a develop spadl
 * do x5 tvaru ⇒ freeze. ⇒ [[project_B1255_PAKA_PROKAZANA_2026_08_30]]
 * Ted se OBA zdroje nastavuji na TUTEZ hodnotu, odvozenou z jedine konstanty.
 * `V_TGT = 1000` schvalne MENSI nez nativnich 1274 — nic nepretece a testuje
 * se jen to, jestli jde celym retezem hybat koherentne. Az to pobezi, zvedne
 * se `V_TGT` na 2340 a resi se uz jen velikost HD bufferu. */
#define V_TGT      1274u        /* B1284 — NATIV. Tenhle beh nemeni vysku VUBEC.
                                 * B1283 (1279, +5) spadl stejne jako 1400 ⇒ hranice
                                 * neni v partnerech ani na 1280, je STRUKTURALNI:
                                 * `fn15178` ma dve vetve a v X1 (`g_config[1] != 0`)
                                 * asserty 0x10a-0x110 vyzaduji pomery 1/1/1/1
                                 * ⇒ VYSTUP = VSTUP, a vystup je ~1280.
                                 * Proto se tady meri JEDINA vec: prezije cesta
                                 * otevreni skalovaci vetve (`p[1] = 0`)?
                                 * `V_TGT = 1274` = nativ ⇒ `V_TGT_REG` vyjde
                                 * `0x04F9076F` = `GEO_NAT`, tedy zadna zmena.
                                 * ⇒ [[project_B1283_bypass_vetev_je_duvod_2026_08_31]] */
#define V_TGT_NUM   640u        /* pomer V_out/g, g = GCD(1280, 1274) = 2 */
#define V_TGT_DEN   637u        /* V_TGT/g = 1274/2   (nepouzito: TE2_ROWS=0) */
#define V_TGT_REG  (((V_TGT - 1u) << 16) | 0x076Fu)   /* tvar (V-1)<<16|(H-1) */

#define GEO_NAT  0x04F9076Fu
#define GEO_NAT2 0x02FF047Fu    /* x5 tvar — po zmene payloadu tam develop spadne,
                                 * takze klicovat jen na 1274 nestaci (B1255/B1256) */
#define GEO_TGT  V_TGT_REG
#define GEO_RING 8
static volatile uint32_t geo_n = 0, geo_seen = 0, geo_lists = 0;
/* B1238: GEO subs=0 pri 4 listech s 1x3 podpisem ⇒ preview geometrie
 * v engio listech NENI. Otazka je, jestli se `11394`/`1A00C` za behu
 * pisou VUBEC — nebo (jako `C0F11548`, R031) uz jen jednou v ~876 ms,
 * tedy DRIV, nez se nacte modul a nasadi hooky. Tyhle dva citace to
 * rozhodnou: bez jakehokoli hradla, obe cesty. */
static volatile uint32_t g94_seen = 0, ga0_seen = 0;
static uint32_t geo_reg[GEO_RING];

static inline void geo_note(uint32_t reg)
{
    for (uint32_t i = 0; i < geo_n && i < GEO_RING; i++) if (geo_reg[i] == reg) return;
    if (geo_n < GEO_RING) geo_reg[geo_n] = reg;
    geo_n++;
}

#define ROV_HOOK_ADDR 0xFF290F9Cu
#define ROV_HOOK_ORIG 0xE8900006u        /* ldm r0,{r1,r2} */
#define ROV_RING      6
#define ROV_MAXPAIR   512                /* B1509: bylo 128 — ROM list 0xFF95BCD0 ma 196 paru, C0F37AD0 je na pozici 146 ⇒ nikdy nesubstituovan */

static volatile int      rov_ret  = -1;
static volatile uint32_t rov_hits = 0;   /* vsechny commity pair-listu */
static volatile uint32_t rov_seen = 0;   /* jen listy nesouci C0F37xxx */
static uint32_t rov_ca[ROV_RING], rov_lp[ROV_RING], rov_np[ROV_RING];
static uint32_t rov_ms[ROV_RING], rov_r68[ROV_RING];
static uint32_t rov_v[ROV_RING][9];

/* devitka, ktera se mezi rezimy skutecne meni
 * ⇒ [[reference_rovina_je_9_registru_ne_3_2026_08_28]] */
static const uint32_t ROV_REG[9] = {
    0xC0F37A70u, 0xC0F37A74u, 0xC0F37A78u, 0xC0F37A80u, 0xC0F37A84u,
    0xC0F37B88u, 0xC0F37B8Cu, 0xC0F37B90u, 0xC0F37B98u };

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
            if (r == 0xC0F0713Cu) { h3_seen++; h3_last = v; if (H3_ON && pset_armed && ig && H3_KEY(v)) { b[2 * m + 1] = H3_NEW; h3_sub++; } continue; }
            if (r == 0xC0F07150u) { h4_seen++; h4_last = v; if (H4_ON && pset_armed && ig && v == H4_NAT) { b[2 * m + 1] = H4_NEW; h4_sub++; } continue; }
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
            if (H4_ON && pset_armed && (l13 || ig) && v == H4_NAT) { b[2*m+1] = H4_NEW; h4_sub++; }
            break;
        case 0xC0F0713Cu:                                   /* B1515 */
            h3_seen++; h3_last = v;
            if (H3_ON && pset_armed && (l13 || ig) && H3_KEY(v)) { b[2*m+1] = H3_NEW; h3_sub++; }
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
            if (q >= 0) { dset_seen[q]++; if (DSET_ON && (ig || l13) && DSET_KEY(v)) { b[2*m+1] = DSET_MAP(v); dset_subn[q]++; } dset_last[q] = b[2*m+1]; }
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
        if (q >= 0) { dset_seen[q]++; if (DSET_ON && DSET_KEY(b[i])) { b[i] = DSET_MAP(b[i]); dset_subn[q]++; edo_fsub++; } }
    }
}
/* ═══ MOD39 — POCKAT NA DOBEHNUTI RAW PRED Canon STOP LISTEM PREPRO ═════════════════════════
 * Agent RE (27.09.): HEAD3 ⇒ EV_READOUTDONE ⇒ ff331750 StopAll ⇒ LVx1_StopPreproPath (ff491ee8) zapise STOP list
 * ff95c360 (C0F08020/08090/08130/08180/… = 0x80000000) ⇒ prepro vstup v resetu; RAW radky, ktere jeste neprosly,
 * uviznou do Startu dalsiho snimku (~43 ms). Canon predpoklada RAW hotovy pred HEAD3 (kontrola CRAW[W]).
 * FIRE (HEAD3 0x930) ⇒ Stop ~39,1 ms, RAW konci 39,37 ms. Tady: kdyz jde STOP list a ML RAW slurp (ch4) jeste
 * dobiha posledni radky (2200..2399), pockame (max 800 us) ⇒ RAW cely, nic v RAW/crop_rec nemenime. */
static volatile uint32_t sw_dst4 = 0, sw_n = 0, sw_w = 0, sw_max = 0, sw_to = 0, sw_low = 0, sw_ab = 0, sw_abf = 0;   /* MOD51: abort ch4 / abort selhal */
extern void AbortEDmac(unsigned int channel);
static inline uint32_t sw_rows(void)
{
    uint32_t d = sw_dst4 & 0x3FFFFFFFu, p = MEM(0xC0F04408u) & 0x3FFFFFFFu;
    return (d && p >= d && p - d < 0x01000000u) ? (p - d) / 0xE38u : 0xFFFFu;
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
#define ABORT_ON 1   /* MOD56: zpet ZAP — MOD52/55: k+1 neztraci abort, ale nase 3 ms cekani (START +4,5 ms = DeadLine) */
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
#define LVFIX_BUILD "GL4"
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
static void tbx_tick(int last_expiry, void *priv)
{
    int k = tbx_act; if (k < 0 || !tbx) return;
    tbx_t *b = &tbx[k];
    if (b->n >= TBX_N) { tbx_act = -1; return; }
    uint32_t i = b->n++;
    b->dt[i] = (uint32_t)get_us_clock() - b->t0;
    b->p[i] = MEM(0xC0F04408u); b->a[i] = (uint8_t)(MEM(0xC0F04400u) & 1u); b->d[i] = sw_dst4;
    SetHPTimerAfterNow(100, tbx_tick, tbx_tick, 0);
}
static void tbx_arm(void)
{
    if (!tbx || tbx_act >= 0 || tbx_used >= TBX_CAP || !fr_on || fr_n < 30u) return;   /* ne prvni ~1 s REC */
    tbx_t *b = &tbx[tbx_used];
    b->t0 = (uint32_t)get_us_clock(); b->fi = fr_n; b->dst0 = sw_dst4; b->n = 0; b->tstart = 0; b->tsed = 0; b->dsed = 0;
    tbx_act = (int)tbx_used++;
    SetHPTimerAfterNow(100, tbx_tick, tbx_tick, 0);
}
/* ═══ MOD59 — CASOVA OSA KANALU PRI REC (kruhovy buffer, zmrazeni pri timeoutu) ═══════════════════════
 * Otazka usera: je to opravdu zatez FIRE (develop/pyramida) na konci RAW snimku, a da se casove posunout (var. 5)?
 * HP timer 150 us PRUBEZNE za REC: ukazatel (+8) a bezi (+0 b0) kanalu 4 RAW, 0x0A develop-OUT, 0x0B, 0x12 CRAW,
 * 0x13/0x15 pyramida SSLT, 0x18 Hiv + cil ch4. Zmrazeni 6 ms po udalosti: #ref = normalni snimek (fr 60), dalsi = timeouty.
 * Jen cteni. 3 zaznamy × 450 vzorku (67 ms). */
#define RG_N   450u
#define RG_CH  7u
#define RG_CAP 3u
static const uint32_t rg_base[RG_CH] = { 0xC0F04400u, 0xC0F04A00u, 0xC0F04B00u, 0xC0F26200u, 0xC0F26300u, 0xC0F26500u, 0xC0F26800u };
typedef struct { uint32_t kind, fi, trig, end, tot; uint32_t dt[RG_N]; uint32_t p[RG_N][RG_CH + 1]; uint8_t a[RG_N]; } rg_t;
static rg_t * volatile rg = 0;
static volatile int rg_run = 0, rg_cur = 0, rg_ref = 0;
static volatile uint32_t rg_idx = 0, rg_post = 0, rg_used = 0, rg_t0 = 0;
static void rg_tick(int last_expiry, void *priv)
{
    if (!rg_run || !rg) return;
    rg_t *b = &rg[rg_cur];
    uint32_t i = rg_idx % RG_N; uint8_t a = 0;
    b->dt[i] = (uint32_t)get_us_clock() - rg_t0;
    for (uint32_t c = 0; c < RG_CH; c++) { b->p[i][c] = MEM(rg_base[c] + 8u); a |= (uint8_t)((MEM(rg_base[c]) & 1u) << c); }
    b->p[i][RG_CH] = sw_dst4; b->a[i] = a;
    rg_idx++;
    if (rg_post && --rg_post == 0) {
        b->end = rg_idx; b->tot = rg_idx; rg_used++;
        if (rg_used >= RG_CAP) { rg_run = 0; return; }
        rg_cur = (int)rg_used; rg_idx = 0;
    }
    SetHPTimerAfterNow(150, rg_tick, rg_tick, 0);
}
static void rg_start(void)
{
    if (!rg || rg_run) return;
    rg_used = 0; rg_cur = 0; rg_idx = 0; rg_post = 0; rg_ref = 0; rg_t0 = (uint32_t)get_us_clock();
    rg_run = 1; SetHPTimerAfterNow(150, rg_tick, rg_tick, 0);
}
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
    sk_prev = 1; if (!SKIP_ON) rs_sk++;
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
static uint8_t *ser_seq[32]; static volatile uint32_t ser_seq_n = 0, ser_seq_hold = 1;
static volatile uint32_t ser_show = 0, ser_show_last = 0, ser_show_new = 0, ser_shown_n = 0;   /* SER29: proud dekodovanych snimku (nekesovana adresa) */
#define SV_TA2     512u  /* SER16 TA2: + crossbar C0F370xx foto hodnoty (37070=0x1C12, 37078=0x4181205, 3707C=0x12, 37074=0x180012) */
static uint32_t ta2_save[4];  /* SER13 T-C: RD ve 2 polovinach s mezerou 5 ms */  /* SER9 T2: zdroj s rozteci 4096 B (RD off1b 456) */
#define SV_EXT_SRC  32u  /* SER2 D4: zdroj = dekodovany MLV snimek (ser_ext), ne sachovnice */
static volatile int pl_on = 0, pl_quit = 0;
static void (*pl_release_hook)(void) = 0;
static volatile int pl_shut = 0;   /* PL24: vypinani fotaku behem prehravani */   /* PL22: prehravac vrati GUI rezim pred reinitem LV */   /* PL1: prehravac MLV (sezeni bezi / ukoncit) */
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
static void sw_stop_wait(uint32_t *b)
{
    if ((((uint32_t)b) & 0x0FFFFFFFu) == (0xFF95C360u & 0x0FFFFFFFu)) hd_tstop = (uint32_t)get_us_clock();   /* MOD41 */
    if ((((uint32_t)b) & 0x0FFFFFFFu) != (0xFF95C360u & 0x0FFFFFFFu)) return;
    sw_n++;
    {   /* BETA8: kolik radku develop (ch 0x0A, C0F04A08) vyrobil v tomto snimku — A 0x4C580000 / B 0x51680000, 3808 B/r. (1 cteni) */
        uint32_t p = MEM(0xC0F04A08u) & 0x3FFFFFFFu, rows = 0xFFFFu;
        if (p >= 0x0C580000u && p < 0x0C580000u + 0x880000u) rows = (p - 0x0C580000u) / 3808u;
        else if (p >= 0x11680000u && p < 0x11680000u + 0x880000u) rows = (p - 0x11680000u) / 3808u;
        if (p == dv_lastp) dv_drop++; else if (rows == 0xFFFFu) dv_other++; else if (rows >= 2200u) { dv_full++; ser_cf++; } else dv_part++;
        dv_lastp = p; dv_lastrows = rows; ser_cs++;   /* SER1: kumulativni (celych snimku developu / STOPu) */
    }
    if (ser_on) { uint32_t c1 = (uint32_t)shamem_read(0xC0F05024u); ser_conn1_last = c1; if (c1 == 0x0Eu && !e3_route) ser_conn1_bad++; }   /* SER1: conn 1 mimo test */
    if (e2_state == 2u) e2_rollback();                                        /* PLAY2 */
    else if (e2_state == 3u && e2_rows_i < 4u) e2_rows_after[e2_rows_i++] = dv_lastrows;
    /* BETA5: cekani na RAW + abort JEN ZA REC. FIRE_ALPHA: po REC lag / po reinitu 1 s cisto pak lag — cekani/abort bezelo kazdy snimek
     * i mimo REC (MOD39+ bylo kvuli nahravani); nahled RAW nepotrebuje ⇒ mimo REC STOP list jako FIRE B1527. */
    if (!RECORDING) { sw_prev_nr++; rs_was = 0; return; }
    if (!rs_was) { rs_was = 1; rs_n = 0; rs_sk = 0; sk_prev = 0; pm_n = 0; }   /* PL65: novy klip; PL71 pm */
    rs_n++;
    /* MOD58: MOD57 zbyla 3× -3 = snimky, ktere nedobehly „cisty“ (fl 4 = ch4 bezi s ~30 r., fl 0 = ch4 skoncil PRED STOPem) —
     * v 5 bezich je normalni snimek VZDY fl=1 (bezi, dojede do 400 us); 0/4/8 jen v poruchovych sekvencich ⇒ i ty zahodit. */
    /* fl 0 = RAW hotovy uz pred STOPem: nativne / pri nizsich fps NORMALNI stav ⇒ zahodit JEN hned po vadnem snimku */
    if (!(MEM(0xC0F04400u) & 1u)) { fr_note(0, 0xFFFu, 0); if (sk_prev) sk_bad(0); sk_prev = 0; win_open(); return; }   /* jen 1 snimek po poruse, neretezit */
    sk_prev = 0;
    uint32_t r = sw_rows();
    if (r == 0xFFFFu || r >= 2400u) { fr_note(8, 0xFFFu, 0); sk_bad(1); win_open(); return; }
    if (r < 1500u) { sw_low++; fr_note(4, r, 0); sk_bad(1); win_open(); return; }   /* MOD42: RAW moc brzo — MOD58: abort + zahodit */
    /* PL69 (04.10.): r < 2375 pri STOPu ⇒ snimek NIKDY nedojede (logy 03.–04.10.: 290/290 fl3, cekani 470–640 us), protoze mu chybi
     * zacatek (pozdni START predchoziho snimku). Cekani do zastaveni ukazatele posouva START ⇒ dalsi snimek zase prijde o zacatek ⇒
     * RETEZ timeoutu (serie 8–26 snimku, CE -3). ⇒ necekat, hned abort (jako timeout) ⇒ START vcas ⇒ dalsi snimek cely. */
    if (r < 2375u && ABORT_ON) {
        uint32_t fl = 3u;
        sw_to++; sw_early++;
        AbortEDmac(4);
        uint32_t ta = (uint32_t)get_us_clock();
        while ((MEM(0xC0F04400u) & 1u) && ((uint32_t)get_us_clock() - ta) < 200u) { }
        sw_ab++;
        if (MEM(0xC0F04400u) & 1u) { sw_abf++; fl |= 16u; }
        if (sk_fn && RECORDING && SK_MODE() && SK_OK()) { sk_fn(1); sk_n++; sk_prev = 1; if (!SKIP_ON) rs_sk++; }   /* jako timeout: zahodit jen na startu klipu */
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
    if (to && !ABORT_ON) { sw_to++; fl |= 2u; }
    if (to && ABORT_ON) {
        sw_to++; fl |= 2u;
        /* MOD51 (MOD50 zmereno): po timeoutu ~45 r. RAW uz NETECE, ch4 by zustal bezet ⇒ mlv_lite ho prearmuje zivy ⇒
         * roztrzeny buffer 11–13 MB preteče slot ⇒ -3 v paru. Abort ⇒ cisty prearm; cena = spodek tohoto snimku stary. */
        AbortEDmac(4);
        uint32_t ta = (uint32_t)get_us_clock();
        while ((MEM(0xC0F04400u) & 1u) && ((uint32_t)get_us_clock() - ta) < 200u) { }
        sw_ab++;
        if (MEM(0xC0F04400u) & 1u) { sw_abf++; fl |= 16u; }
        if (sk_fn && RECORDING && SK_MODE() && SK_OK()) { sk_fn(1); sk_n++; sk_prev = 1; if (!SKIP_ON) rs_sk++; }   /* PL65: jen start klipu */   /* MOD56: roztrzeny snimek do komprese nepustit (cele REC, ne jen 15 s logu) */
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
    if (!RECORDING) {   /* PL64: prehravac/diag jen mimo REC */
    if (dec_sup == 3u) { static uint32_t empty3[2] = { 0xFFFFFFFFu, 0 }; regs[0] = (uint32_t)empty3; dec_sup_n++; }   /* SER12 L10a: VSECHNY listy prazdne */
    else if (dec_sup) {   /* SER7: za dekodu v LV podvrhnout STOP/START list kopii BEZ dvojice C0F08090 (PACK32), ROM list nejde prepsat */
        uint32_t a = regs[0] & 0x0FFFFFFFu;
        static uint32_t empty[2] = { 0xFFFFFFFFu, 0 };
        if (a == (0xFF95C360u & 0x0FFFFFFFu)) { if (regs[0] >= 0xF0000000u) dec_sup_rom++; regs[0] = (uint32_t)(dec_sup == 2u ? empty : dec_sup_stop); dec_sup_n++; }
        else if (a == (0xFF95C2F8u & 0x0FFFFFFFu)) { regs[0] = (uint32_t)(dec_sup == 2u ? empty : dec_sup_start); dec_sup_n++; }
    }
    if (e2_arm || e3_left || e3_route) e12_list((uint32_t *)regs[0]);   /* PLAY12 */
    }
    if (!lvfix_on) return;   /* LVFIX3 prepinac */
    if (FAST_HOOKS) { rov_fast(regs); return; }
    rov_hits++;
    uint32_t *b = (uint32_t *)regs[0];
    if (!b || ((uint32_t)b & 3)) return;

    /* R031: hledej C0F115xx i v pair-listu (dela se PRED filtrem C0F37xxx,
     * ktery jinak zaznam zahodi pres `if (!found) return;`) */
    {
        /* B1236: predskok — nese tenhle list 1x3 readout? (sebeidentifikace) */
        int list_is_1x3 = 0;
        for (uint32_t q = 0; q < ROV_MAXPAIR && b[2*q] != 0xFFFFFFFFu; q++)
            if (b[2*q] == 0xC0F06804u && IS13V(b[2*q+1])) { list_is_1x3 = 1; break; }
        if (list_is_1x3) { geo_lists++; l13_ms = (uint32_t)get_ms_clock() | 1u; }   /* B1499 */

        uint32_t m = 0;
        while (m < ROV_MAXPAIR && b[2 * m] != 0xFFFFFFFFu) {
            uint32_t r15 = b[2 * m];
            if (fx_nat && r15 == 0xC0F06014u && b[2 * m + 1] == fx_nat) {
                b[2 * m + 1] = fx_tgt; fx_lsub++;   /* Bilalovo *(buf+1) */
            }
            /* B1229: tytez tri registry i v pair-listu — Bilal substituuje
             * prave tady (`*(uint32_t*)(regs[1]+4)`). Vlastni citace, at je
             * videt, kterou cestou to Canon na 5D3 opravdu pise. */
            if (PSET_ON) {
                int k = pset_idx(r15);
                if (k >= 0) {
                    pset_seen[k]++;
                    if (pset_armed && init_gate() && PSET_KEY(b[2*m+1])) {
                        b[2*m+1] = PSET_MAP(b[2*m+1]); pset_subn[k]++;
                    }
                }
                int q = dset_idx(r15);                      /* B1461 */
                if (q >= 0) {
                    dset_seen[q]++;
                    if (DSET_ON && pset_armed && (init_gate() || list_is_1x3) && DSET_KEY(b[2*m+1])) {
                        b[2*m+1] = DSET_MAP(b[2*m+1]); dset_subn[q]++;
                    }
                    dset_last[q] = b[2*m+1];
                }
            }
            if (E24_ON && r15 == 0xC0F26808u) {
                e24_a_seen++;
                if (E24_REDIR_ADDR && decl_gate() && HIVT_KEY(b[2*m+1])) { b[2*m+1] = HIVT_NEW(b[2*m+1]); e24_a_sub++; }
            }
            if (E24_ON && r15 == 0xC0F26810u && decl_gate() && e24_a_sub) {
                e24_s_seen++;
                uint32_t v = hiv_v();   /* B1487 */
                if (v && (b[2*m+1] >> 16) != v) {
                    b[2*m+1] = (v << 16) | (b[2*m+1] & 0xFFFFu); e24_s_sub++;
                }
            }
            /* B1236: substituce se NEHRADLUJE zivym `6804` — v B1235 proto
             * nedosedla ani jednou. `C0F11394`/`C0F1A00C` se totiz nastavuji
             * **jednou pri stavbe cesty** (tataz trida jako `C0F11548`, R031),
             * a to je JESTE PRED tim, nez `6804` ohlasi 1x3.
             * ⇒ list se identifikuje SAM: kdyz nese `C0F06804 = 0x0962011B`,
             *   je to 1x3 preset — presne technika, kterou uz mame v `lst_hook`
             *   a kterou pouziva i Bilal (substituce pri commitu listu). */
            if (r15 == 0xC0F11394u) g94_seen++;
            if (r15 == 0xC0F1A00Cu) ga0_seen++;
            if (GEO_ON && list_is_1x3 && (b[2*m+1] == GEO_NAT || b[2*m+1] == GEO_NAT2)) {
                geo_seen++;
                b[2*m+1] = GEO_TGT; geo_note(r15);
            }
            if (H3_ON && r15 == 0xC0F0713Cu) {                 /* B1491 */
                h3_seen++; h3_last = b[2*m+1];
                if (pset_armed && (list_is_1x3 || init_gate()) && H3_KEY(b[2*m+1])) { b[2*m+1] = H3_NEW; h3_sub++; }
            }
            if (H4_ON && r15 == 0xC0F07150u) {                 /* B1484 */
                h4_seen++; h4_last = b[2*m+1];
                if (pset_armed && (list_is_1x3 || init_gate()) && b[2*m+1] == H4_NAT) { b[2*m+1] = H4_NEW; h4_sub++; }
            }
            if (PROD_ON && r15 == 0xC0F08184u) {
                p84_seen++;
                /* B1232 OPRAVA: adresa na 5D3 jde pres `SetEDmac`, ne engio,
             * takze hradlo muselo cist `e24_sed_sub`. B1229-B1231 proto
             * `08184` nikdy nepustily (`sub=0`), ackoli redirect DRZEL. */
            /* B1460: klic i na SAMOTNY list (obsahuje 6804=1x3) — pri initu se
             * 08184 pise driv, nez 6804 v registru plati (B1459 2. init: 525). */
            int w13l = pset_armed && l13_ms && ((uint32_t)get_ms_clock() - l13_ms < 1000u) && b[2*m+1] == 0x525u;   /* B1499 */
            if ((decl_gate() || (pset_armed && (list_is_1x3 || init_gate())) || w13l) && (e24_s_sub || pset_armed)) {
                    uint32_t v = pset_armed ? stair_cur : prod_v();   /* B1458: schodiste */
                    if (v && b[2*m+1] != v) { b[2*m+1] = v; p84_val = v; p84_sub++; p84_lsub++; if (w13l && !list_is_1x3 && !init_gate()) p84_late++; }
                }
            }
            if ((r15 & 0xFFFFFF00u) == 0xC0F04A00u)
                a0x_note(r15, b[2 * m + 1], (uint32_t)PATCH_HOOK_CALLER(), 3);
            if ((r15 & 0xFFFFFF00u) == 0xC0F11500u) {
                uint32_t j = l15_n % L15_RING;
                l15_reg[j] = r15;
                l15_val[j] = b[2 * m + 1];
                l15_ca[j]  = (uint32_t)PATCH_HOOK_CALLER();
                l15_ds[j]  = (uint32_t)lv_dispsize;
                l15_ms[j]  = (uint32_t)get_ms_clock();
                l15_n++;
            }
            m++;
        }
    }

    uint32_t vals[9];
    for (int k = 0; k < 9; k++) vals[k] = 0;

    int found = 0;
    uint32_t n = 0;
    while (n < ROV_MAXPAIR && b[2 * n] != 0xFFFFFFFFu) {
        uint32_t r = b[2 * n];
        if ((r & 0xFFFFF000u) == 0xC0F37000u) {
            found = 1;
            for (int k = 0; k < 9; k++)
                if (r == ROV_REG[k]) vals[k] = b[2 * n + 1];
        }
        n++;
    }
    if (!found) return;

    uint32_t i = rov_seen % ROV_RING;
    rov_ca[i]  = (uint32_t)PATCH_HOOK_CALLER();
    rov_lp[i]  = (uint32_t)b;
    rov_np[i]  = n;
    rov_ms[i]  = (uint32_t)get_ms_clock();
    rov_r68[i] = shamem_read(0xC0F06804u);
    for (int k = 0; k < 9; k++) rov_v[i][k] = vals[k];
    rov_seen++;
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
static const char *log_path(const char *name);   /* definice niz */

/* R026 — HOOK NA CIL SKOKU, ne na prepsane misto.
 * Na `0x5B90` (DryosDebugMsg) uz je `b 0x85F90` — patchnul to ML patch manager
 * (u 0xE5708 lezi ulozena puvodni instrukce `e92d000f`, jeho podpis). Proto tam
 * `patch_hook_function` vraci E_PATCH_OLD_VALUE_MISMATCH.
 * ⇒ Hookujeme CIL. Na 0x85F90 je `e92d000c` = `stmfd sp!,{r2,r3}`, tedy prvni
 * instrukce te funkce; v tu chvili jsou r0-r3 jeste PUVODNI argumenty DebugMsg:
 *     r0 = class, r1 = level, r2 = fmt, r3 = arg1
 * Overeno ctenim za behu (dva nezavisle behy daly totez). */
#define DM_HOOK_ADDR  0x00085F90u
#define DM_HOOK_ORIG  0xE92D000Cu
#define DM_RING       1024

static volatile int      dm_ret  = -1;
static volatile uint32_t dm_seen = 0, dm_n = 0;
static uint32_t dm_ms[DM_RING], dm_fmt[DM_RING], dm_a1[DM_RING], dm_a2[DM_RING];
/* R028 — VOLAJICI. Ghidra xref na retezec `LVx1_StartPreproPath` vraci 0 (projekt
 * `rom1_full` je light analyza, `Subroutine References` je vypnuty), takze funkci
 * staticky nenajdeme. Ale na `0x5B90` je SKOK, ne volani ⇒ `LR` porad drzi
 * navratovou adresu do volajiciho. Zaznamename ji a mame adresu z bezici kamery. */
static uint32_t dm_ca[DM_RING];
static uint32_t dm_words[4];
/* R022 — na 0x5B90 je `ea0200fe` = nepodmineny skok. Cil se spocita z instrukce:
 *     target = adresa + 8 + (imm24 << 2),  imm24 = instr & 0xFFFFFF
 * Zbyla tri slova (`e92d41f0 e59f612c e1a05001`) presne odpovidaji ROM od
 * 0xFF9F6354, takze RAM kopie JE ta funkce — jen ma prvni instrukci prepsanou.
 * ⇒ hookovat se musi CIL skoku. Tenhle beh ho jen precte. */
static uint32_t dm_tgt = 0, dm_tw[6];
#define DM_ARM 0        /* B1496: ZAP s filtrem SSLT/RSHD + varovani lvl>=5. R026: hookujeme cil skoku (0x85F90) */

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
#define DM_AUTO 0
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
static volatile uint32_t dmc_stop = 0, dmc_herr = 0, dmc_dl = 0, dmc_shw = 0, dmc_shd = 0, is13_cache = 0;
static int dm_keep(uint32_t f, uint32_t lvl)
{
    if (lvl >= 5u && lvl < 16u) return 1;                  /* B1496: varovani/chyby odkudkoli */
    if (f >= 0xFF344D00u && f < 0xFF346800u) return 1;   /* B1496: [SSLT] / [RSHD] */
    if (f >= 0xFF491000u && f < 0xFF492200u) return 1;   /* LVx1_* prepro path */
    if (f >= 0xFF342F00u && f < 0xFF343100u) return 1;   /* SSDEV_SetSsDevelopPathParam */
    if (f == 0xFF9F2115u || f == 0xFF8CE975u || f == 0xFF9FCA9Bu) return 1;  /* asserty */
    return 0;
}

static void dm_hook(uint32_t *regs, uint32_t *stack, uint32_t pc)
{
    dm_seen++;
    uint32_t f = regs[2];
    if (is13_cache) {                               /* B1508: souhrnne citace (1x3) */
        if (f == 0xFF4920F4u) dmc_stop++;
        else if (f == 0xFF16AD20u) dmc_herr++;
        else if (f == 0xFF16AD04u) dmc_dl++;
        else if (f == 0xFF345654u) dmc_shw++;
        else if (f == 0xFF344DE8u && regs[3] == 0xFF946A30u) dmc_shd++;
    }
    if (!dm_armed || dm_n >= DM_RING) return;   /* okno: od prepnuti do 1x3, do naplneni */
    if (!dm_keep(f, regs[1])) return;
    uint32_t i = dm_n;
    dm_ms[i]  = (uint32_t)get_us_clock();   /* B1496: us */
    dm_lv[i]  = regs[1] | (regs[0] << 8);
    dm_cap[i] = *(volatile uint32_t *)0xC0F04408u;   /* B1497: ukazatel capture v okamziku zpravy */
    dm_hiv[i] = *(volatile uint32_t *)0xC0F26808u;   /*        ukazatel Hiv V */
    dm_fmt[i] = f;
    dm_a1[i]  = regs[3];
    dm_a2[i]  = stack ? stack[0] : 0;
    dm_ca[i]  = (uint32_t)PATCH_HOOK_CALLER();
    dm_n++;
}

static void write_dm(void)
{
    FILE *f = FIO_CreateFile(log_path("DM.TXT"));
    if (!f) return;
    static char h[620];
    int n = snprintf(h, sizeof(h),
        "cam_dump DM — ins=%d videno=%d ulozeno=%d (kruh %d, plny=%d) arm=%d \n"
        "skutecne na 0x5b90: %08x %08x %08x %08x   (cekal jsem %08x)\n"
        "skok -> 0x%x: %08x %08x %08x %08x %08x %08x\n"
        "ML buf: &buf=0x%x buf=0x%x | okoli: %08x %08x %08x %08x %08x %08x\n"
        "t fmt a1 a2 volajici | zprava\n", (int)dm_ret, (int)dm_seen, (int)dm_n, (int)DM_RING,
        (int)(dm_n >= DM_RING), (int)DM_ARM,
        (unsigned)dm_words[0], (unsigned)dm_words[1],
        (unsigned)dm_words[2], (unsigned)dm_words[3], (unsigned)DM_HOOK_ORIG,
        (unsigned)dm_tgt, (unsigned)dm_tw[0], (unsigned)dm_tw[1], (unsigned)dm_tw[2],
        (unsigned)dm_tw[3], (unsigned)dm_tw[4], (unsigned)dm_tw[5],
        (unsigned)dm_lit, (unsigned)dm_bufp,
        (unsigned)dm_near[0],(unsigned)dm_near[1],(unsigned)dm_near[2],
        (unsigned)dm_near[3],(unsigned)dm_near[4],(unsigned)dm_near[5]);
    FIO_WriteFile(f, h, n);
    {   /* B1497: vsechny HEAD casovace C0F07000..C0F07160 (shamem) */
        int m = snprintf(h, sizeof(h), "# HEAD blok C0F07000..C0F0715C (shamem):");
        for (uint32_t a = 0xC0F07000u; a < 0xC0F07160u && m < 560; a += 4u) {
            uint32_t v = (uint32_t)shamem_read(a);
            if (v) m += snprintf(h + m, sizeof(h) - m, " %03x=%x", (unsigned)(a & 0xFFFu), (unsigned)v);
        }
        h[m++] = '\n';
        FIO_WriteFile(f, h, m);
    }
    uint32_t cnt = (dm_n < DM_RING) ? dm_n : DM_RING;
    for (uint32_t k = 0; k < cnt; k++) {
        uint32_t i = k;
        char l[220];
        uint32_t fp = dm_fmt[i], a1 = dm_a1[i];
        const char *fs = (fp >= 0xFF000000u || (fp > 0x1000u && fp < 0x20000000u)) ? (const char *)fp : "?";
        const char *as = (a1 >= 0xFF000000u) ? (const char *)a1 : "";
        int ln = snprintf(l, sizeof(l), "%d L%x %x %x %x %x cap=%x hiv=%x | %s | %s\n",
                          (int)dm_ms[i], (unsigned)dm_lv[i], (unsigned)fp,
                          (unsigned)a1, (unsigned)dm_a2[i], (unsigned)dm_ca[i],
                          (unsigned)dm_cap[i], (unsigned)dm_hiv[i], fs, as);
        FIO_WriteFile(f, l, ln);
    }
    FIO_CloseFile(f);
}

static void capture_edmac(void)
{
    if (!ed9_cap) {
        for (int i = 0; i < 8; i++) {
            uint32_t a = 0xC0F04900u + 0x0Cu + (uint32_t)i * 4u;
            ed9d[i] = shamem_read(a);
            ed9m[i] = MEM(a);      /* R060: vraci NULY — deskriptor je write-only */
        }
        ed9_cap = 1;
    }

    /* R061: skutecne cteni je z RAM PREDLOHY, ne z registru. Adresu dal
     * `edo_hook` (`regs[1]`). Cte se okoli -0x10..+0x30, aby byla videt
     * i pripadna druha kopie po 0x30 (Bilaluv `_2`), a hlida se, jestli
     * predlohu nekdo za behu prepisuje (`ed9_env_rev`). PASIVNE. */
    if (ed9r_n) {
        uint32_t base = ed9r_buf[0];
        if (base && !(base & 3)) {
            uint32_t st = base - 0x10u;
            for (int i = 0; i < 16; i++) ed9_env[i] = MEM(st + 4u * (uint32_t)i);
            if (!ed9_env_cap) {
                for (int i = 0; i < 16; i++) ed9_env0[i] = ed9_env[i];
                ed9_env_cap = 1;
            } else {
                for (int i = 0; i < 16; i++)
                    if (ed9_env[i] != ed9_env0[i]) { ed9_env_rev++; break; }
            }
        }
    }
}

#define S15_RING 8
static volatile uint32_t s15_n = 0;                      /* single-write na C0F115xx */
static uint32_t s15_reg[S15_RING], s15_val[S15_RING], s15_ca[S15_RING], s15_ms[S15_RING];

/* ═══ B1223 — REASSERT Z HOOKU, NE Z POLLU ════════════════════════════════
 * B1222: `HD subs=12 rev=11` za ~20 s a registr se nehnul. Pricina je ted
 * zmerena, ne odhadnuta: poll je `CBR_SHOOT_TASK` a probehl **6x za 20 s**
 * (~0,3 Hz), kdezto deskriptor `0x1C2F5x` prepisuje Canon **kazdy snimek**
 * (~30 Hz). Reassertovali jsme stokrat pomaleji, nez to nekdo vracel.
 * ⇒ Poll prohral POCTVRTE (R047/R052/R058/B1222) a je to definitivne
 *   vlastnost NASTROJE, ne predlohy.
 *
 * Zapisovatele deskriptoru neznáme (R054: `C0F04A10` se pres engio NIKDY
 * nepise, plni ho EEKO) ⇒ nelze hookovat jeho. Ale nemusime: staci
 * reassertovat z hooku, ktery uz mame a ktery stri­li casto —
 * `engio_hook` mel v B1222 **10 234 zasahu za 27 s = ~380 Hz**.
 * To je 1000x rychlejsi nez poll a o rad rychlejsi nez zapisovatel.
 *
 * Adresy se NEHARDKODUJI: `sub_apply()` je najde vzorem a ulozi do `hd_slot[]`;
 * hook uz jen porovnava 8 slov (levne, bezpecne v ISR kontextu). */
#define HD_SLOTS 8
static uint32_t hd_slot[HD_SLOTS], hd_want[HD_SLOTS];
static volatile uint32_t hd_nslot = 0, hd_hsub = 0;

static inline void hd_hook_reassert(void)
{
    for (uint32_t i = 0; i < hd_nslot; i++) {
        uint32_t a = hd_slot[i];
        if ((uint32_t)MEM(a) != hd_want[i]) { MEM(a) = hd_want[i]; hd_hsub++; }
    }
}


/* ══ B1338 — ODPOSLECH GEOMETRICKYCH REGISTRU NA ENGIO CHOKEPOINTU ═════════
 * Writer trace (2026-09-01) dohledal, kdo `C0F1A00C` a `C0F11394` pise, a
 * odpoved je pro nas ta nejlepsi mozna: **vsichni pres `0xFF290C80`**, tedy
 * pres chokepoint, na kterem uz sedime a ktery podle B1313 bezi soucasne se
 * **zivym** nahledem (35 591 pruchodu).
 *   0xFF57AE64:  sub r1,r1,#1 ; sub r0,r0,#1 ; orr r1,r1,r0 lsl#16
 *                ldr r0,=C0F1A00C ; b 0xFF290C80      ⇒ f(V,H) -> (V-1)<<16|(H-1)
 *   0xFF76F1D0:  tataz kodovaci sekvence, jiny modul
 *   0xFF57F2FC / 0xFF57F3CC / 0xFF68AEF8 / 0xFF68DC38: `C0F11394` ze zasobniku
 *                resp. ze `[r4,#0x18]`, vzdy `bl 0xFF290C80`
 * ⇒ dosud jsme zkouseli bud VSTUP (`g_config`, mrtvy) nebo **vlastni**
 *   `engio_write()` z pollu (async — B1330 tim zabil develop). **Substituce
 *   Canonova vlastniho zapisu za letu se na tyhle registry nikdy nepustila** —
 *   a pritom je to presne Bilaluv `reg_override` z CLAUDE.md.
 *
 * ⚠️ Nez se cokoli zapise, musi se overit, ze je tudy VIDET. Precedens B1321:
 * cekali jsme rodinu `C0F3A/3B` a `videl=0` ⇒ tudy netekla.
 * ⇒ [[project_B1321_nalezena_chybejici_cesta_2026_08_31]]
 * Tenhle build proto **jen posloucha**: prvnich 24 zapisu do sledovanych
 * registru, s casem, hodnotou a `6804`.                                     */
#define EW_N 40
/* B1347 — pridana rodina `C0F08xxx` (develop ingest = „rozsypany spodek").
 * Writer trace: `0xFF4919C4` pise `C0F08030` **pres `0xFF290C80`**, tedy pres
 * NAS chokepoint — na rozdil od `C0F11394`, ktery tudy netece:
 *     ff491980  ldr r5,[r4,#0x20]        ; pocet radku z deskriptoru
 *     ff491988  cmp r5,#0x4000 ; ldrcs r5,=konst      (clamp)
 *     ff491994  cmp r5,#0x2000 ; lsrcs r5,r5,#1       (pulka, kdyz velke)
 *     ff4919ac  ldr r0,=C0F08038 ; bl 0xFF290C80
 *     ff4919bc  ldr r0,=C0F08030 ; mov r1,r5 ; bl 0xFF290C80   <<< ZAPIS
 *     ff4919c8  ldr r0,=C0F08024 ; mov r1,r7 ; bl 0xFF290C80
 * Stara pamet: nativne `C0F08030 = 4665` radku vs senzor 1x3 = **2340**
 * ⇒ ~50 % bufferu je garbage ⇒ spodek chybi. Plan byl „substituovat r5=0x924".
 * Dnesek ale ukazal, ze stara mereni je nutne premerit ⇒ **nejdriv pasivne**. */
static const uint32_t ew_reg[9] = {
    0xC0F1A00Cu, 0xC0F11394u, 0xC0F1155Cu,
    0xC0F1A008u, 0xC0F1A01Cu, 0xC0F11398u,
    0xC0F08030u, 0xC0F08038u, 0xC0F08024u
};
static volatile uint32_t ew_cnt[9];
/* 🐛 B1348 — B1347 zaznamenal 1321 zapisu do `C0F08030`, ale vsech 40 slotu
 * se zaplnilo v 2177..2427 ms, tedy **jen 3x3**. Tutez chybu jsem uz jednou
 * opravoval u sondy `VSP` (B1335→B1336) a **nepřenesl ji sem**.
 * ⇒ stejne reseni: **slot na (registr, rezim)**, v nem posledni hodnota
 *   a pocet. 4 rezimy staci (3x3 / 1x3 / x5 / x10).                        */
/* B1350 — deklarace musi byt PRED vypisem (ten je driv nez `b4_hook`) */
#define B4RA_ON   0   /* B1399: VYP — PASIVNI PROBE. Bylo: B1395: ZAP (jako B1367) — sadu je nutne udrzet (B1354: bez toho se vrati do ~2 s) */
#define B4RA_MAX  30
static volatile uint32_t b4ra_try = 0, b4ra_land = 0, b4ra_rev = 0, b4ra_t = 0;

/* ══ B1352 — RE-ASSERT I OKTETU (`b4s_oct`), ne jen `b4s_prod` ═════════════
 * DUKAZ z B1350 (`READER.TXT`, radek `oct:` hned po `B4SET`):
 *     oct: 0 27d0492 90000 0 4f9 923076f 0 0
 * ⇒ cela osmice VCETNE `C0F1155C = 0x0923076F` v 3345 ms **DOSEDLA**.
 * Na konci behu ale `# PVREG` hlasil `1155C = 4f9076f` (nativ 1904x1274)
 * ⇒ nebylo to „nedosedlo", ale **`vraceno`** — presne stejny jev jako
 * u `C0F11394` (B1349), ktery re-assert (B1350) prepral.
 * ⇒ tentyz lek na tentyz jev; hodnoty se NEMENI, meni se jen vytrvalost,
 *   aby zustala jedina promenna. */
static volatile uint32_t b4oc_try = 0, b4oc_land = 0, b4oc_rev = 0;
/* B1378 — shrink jen pres pomerove pole `C0F1154C` (deklarace musi byt PRED vypisem) */
#define RAT_ON 0   /* B1384: VYP — jedina promenna je off1b ctenare */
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
#define BIN_ON bin_run
static const uint32_t bin_reg[3] = { 0xC0F08030u, 0xC0F08038u, 0xC0F08024u };
static const uint32_t bin_nat[3] = { 0x00001717u, 0x00000800u, 0x00001008u };
static const uint32_t bin_new[3] = { 0x00000B8Bu, 0x00000400u, 0x00001108u };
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

/* 🐛 B1382: E9V VYPNUTO. Kanal 9 na 5D3 NENI Bilaluv kanal 9 — jeho tri jedini
 * volajici jsou `shsMakeBaseLumaImage` a `LV_StartTripleRamClearPassLR/Rectangle`
 * (RamClear = vyplnovani LV bufferu barvou). Nas zapis 0x437->0x923 jen PRODLOUZIL
 * mazaci pruchod — proto „dosedl a LV zilo", a proto nikdy nemohl mit vizualni efekt.
 * Skutecny protejsek Bilalova EDMAC#9 je na 5D3 kanal **0x18** (MMIO C0F26800,
 * addr C0F26808, SizeB C0F26810) — shoda argument po argumentu v LVx5_StartPreproPath. */
#define E9V_ON  0
#define E9V_YA  0x923u
static volatile uint32_t e9v_seen = 0, e9v_subs = 0, e9v_nat = 0, e9v_after = 0;

#define VBUF_ON     0   /* B1426: ZAP — pri outV=2340 kanal 0x0A prenese 2341 radku
                         * = 8 914 528 B; nativni buffer 0x4A2000 (4 858 880 B) by pretekl
                         * o 4 055 648 B do cizi pameti. Resize je tedy PODMINKA, ne volba.
                         * B1409 ho vypnul kvuli ERR70 — jenze B1409 sam (VBUF_ON=0) padl
                         * take a vinik se nasel jinde (DECIM CH19, B1418/B1422)
                         * ⇒ [[project_ERR70_JE_Z_DECIMACE_payload_byl_zastaraly_2026_09_12]].
                         * B1394 bezel s resize na 0x880000, dosahl 1x3 a LV zilo 43,5 s.
                         * Bylo: 0 (od B1409), predtim 1 (od B1394). */
#define VBUF_ADDR   0xFF166170u
#define VBUF_ORIG   0xE5802000u        /* str r2,[r0] — cteno z ROM, nehadano */
#define VBUF_N      12
static int vbuf_ret = -1;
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
#define PROD_BASE      0x4EE00000u  /* UNCACHED alias sel 0xd (resized develop buffer) */
#define PROD_PERIOD_MS 150u
static volatile uint32_t vb5_h[VB5_BANDS][VB5_SAMP];
static volatile uint32_t vb5_ms[VB5_SAMP];
static volatile uint8_t  vb5_mode[VB5_SAMP];   /* 0=3x3/jine, 1=1x3 */
static volatile uint32_t vb5_n = 0;
static volatile int      prod_task_stop = 0;
static volatile uint32_t capd_ch = 0xFF, capd_addr = 0, capd_size = 0, capd_done = 0; /* B1405 */
static volatile uint32_t devd_addr = 0, devd_size = 0, devd_done = 0, devd_t = 0;     /* B1427 */
static const uint32_t vb5_row0[VB5_BANDS] = { 0, 1240, 1276, 1400, 1600, 1800, 2000, 2200, 2330 };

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
#define LRM_P5   0x0005E410u
#define LRM_P6   0x0005E414u
#define LRM_W    0x0005E498u
#define LRM_H    0x0005E4A4u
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
#define TE2R_SEL  0x01E8053Cu
#define TE2R_P6   637u           /* bylo 640 */
#define TE2R_P5   1170u          /* bylo 637 */
#define TE2R_VIN  DEV_V   /* B1498, bylo 2340 */          /* B1435: +0x08 vstup resizeru, bylo 1274 */
static volatile uint32_t te2r_n=0, te2r_row=0, te2r_pre6=0, te2r_pre5=0, te2r_post6=0, te2r_post5=0, te2r_t=0;
/* B1434 — B1433 zmenil pomer az v t≈54 s (po prujezdu x5), ale vsechny dumpy
 * byly z t=2..10 s ⇒ obrazek ukazoval stav PRED zmenou a nedal se vylozit.
 * Ted se dump prezbroji az v okamziku, kdy uz je `C0F1154C` NASE hodnota.
 * ⇒ [[project_B1433_PRVNI_ZMENA_RESIZERU_2026_09_19]] */
#define AFT_TARGET 0x027D0492u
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
static const uint32_t p9r_tab[4] = { 0u, 64u, 256u, 1066u };
#define P9R_YB  0x0003260Cu     /* LVx1 HIV deskriptor +0x20 = yb */
static volatile uint32_t p9r_n=0, p9r_val=0, p9r_t=0,
                         p9r_yb_pre=0, p9r_yb_post=0, p9r_84_pre=0, p9r_84_post=0;
static uint32_t p9r_list[3] = { 0xC0F08184u, 0u, 0xFFFFFFFFu };
static uint32_t p84w_list[3] = { 0xC0F08184u, 0u, 0xFFFFFFFFu };
static volatile uint32_t lrm_win[24];      /* 0x0005E3F0..0x0005E44C, zivy */
static volatile uint32_t lrm_win_t = 0;

/* B1400 — jeden vzorek 5 pasem do vb5 ringu, tagovany modem + casem. */
static void prod_probe_sample(uint32_t now)
{
    if (vb5_n >= VB5_SAMP) return;
    uint32_t si = vb5_n;
    for (int band = 0; band < VB5_BANDS; band++) {
        uint32_t row0 = vb5_row0[band];
        uint32_t h = 0;
        for (int i = 0; i < 32; i++)
            h = (h << 1) ^ MEM(PROD_BASE + (row0 + (uint32_t)i * 3u) * 3808u);
        vb5_h[band][si] = h;
    }
    vb5_ms[si]   = now ? now : 1;
    vb5_mode[si] = (uint8_t)(IS13V((uint32_t)shamem_read(0xC0F06804u)));
    vb5_n++;
}

/* B1430 — jeden zivy vzorek LESRSZ konfigurace (jen cteni) */
static void lrm_sample(uint32_t now)
{
    if (!lrm_win_done) {                     /* jednorazove sirsi okno, ZA BEHU */
        for (uint32_t k = 0; k < 24u; k++)
            lrm_win[k] = (uint32_t)MEM(0x0005E3F0u + k * 4u);
        lrm_win_t = now; lrm_win_done = 1;
    }
    if (lrm_n >= LRM_N) return;
    uint32_t i = lrm_n;
    lrm_t[i]  = now ? now : 1;
    lrm_ds[i] = (uint32_t)lv_dispsize;
    lrm_68[i] = (uint32_t)shamem_read(0xC0F06804u);
    lrm_p5[i] = (uint32_t)MEM(LRM_P5);
    lrm_p6[i] = (uint32_t)MEM(LRM_P6);
    lrm_w[i]  = (uint32_t)MEM(LRM_W);
    lrm_h[i]  = (uint32_t)MEM(LRM_H);
    lrm_48[i] = (uint32_t)shamem_read(0xC0F11548u);
    lrm_4c[i] = (uint32_t)shamem_read(0xC0F1154Cu);
    lrm_5c[i] = (uint32_t)shamem_read(0xC0F1155Cu);
    {   /* B1432 — zivy radek tabulky pomeru */
        uint32_t ix = (uint32_t)MEM(0x01E81A80u);
        uint32_t rw = 0x01E4C284u + (ix & 0xFFu) * 0x38u;
        lrm_ix[i]  = ix;
        lrm_r0[i]  = (uint32_t)MEM(rw);
        lrm_p5t[i] = (uint32_t)MEM(rw + 8u);
        lrm_p6t[i] = (uint32_t)MEM(rw + 0xCu);
    }
    lrm_n++;
    /* B1433 — volani je VZDY prelozene, hradlo je runtime */
    if (te2r_run && !TE2_PREINIT && (uint32_t)lv_dispsize == 1u   /* B1460: za behu NIKDY */
        && IS13V((uint32_t)shamem_read(0xC0F06804u))) {
        uint32_t ii = (uint32_t)MEM(TE2R_SEL + 0x10u);
        uint32_t jj = (uint32_t)MEM(TE2R_SEL + 0x14u);
        if (ii < 8u && jj < 8u) {
            uint32_t rw = TE2R_BASE + ii * 0x488u + jj * 0xE8u;
            if ((uint32_t)MEM(rw + 0x18u) == 640u && (uint32_t)MEM(rw + 0x1Cu) == 637u
                && (uint32_t)MEM(rw + 0x08u) == 1274u) {
                te2r_row  = rw;
                te2r_pre6 = (uint32_t)MEM(rw + 0x18u);
                te2r_pre5 = (uint32_t)MEM(rw + 0x1Cu);
                te2r_prei = (uint32_t)MEM(rw + 0x08u);
                MEM(rw + 0x08u) = TE2R_VIN;      /* B1435 — vstup 1274 -> 2340 */
                MEM(rw + 0x18u) = TE2R_P6;
                MEM(rw + 0x1Cu) = TE2R_P5;
                te2r_posti = (uint32_t)MEM(rw + 0x08u);
                te2r_post6 = (uint32_t)MEM(rw + 0x18u);   /* READ-BACK = dukaz */
                te2r_post5 = (uint32_t)MEM(rw + 0x1Cu);
                te2r_t = now ? now : 1;
                te2r_n++;
            }
        }
    }
}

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
static const uint32_t f42w_reg[F42W_N] = { 0xC0F42014u, 0xC0F4204Cu };
static const uint32_t f42w_nat[F42W_N] = { 0x050701E6u, 0x050601E6u };
static const uint32_t f42w_new[F42W_N] = { 0x093101E6u, 0x093001E6u };
static volatile uint32_t f42w_seen[F42W_N], f42w_sub[F42W_N];
static volatile uint32_t f42w_pre[F42W_N], f42w_post[F42W_N];
static volatile uint32_t f42w_t = 0, f42w_tlast = 0;

#define F42_N     39
#define F42_MODES 3        /* 0 = X1 nativ(3x3) · 1 = X1 1x3 · 2 = x5 */
static const uint32_t f42_addrs[F42_N] = {
    0xC0F42010, 0xC0F42014, 0xC0F42018, 0xC0F42020,
    0xC0F42024, 0xC0F42028, 0xC0F4202C, 0xC0F42030,
    0xC0F42034, 0xC0F42040, 0xC0F42044, 0xC0F42048,
    0xC0F4204C, 0xC0F42050, 0xC0F42060, 0xC0F42064,
    0xC0F42070, 0xC0F420F0, 0xC0F42108, 0xC0F42114,
    0xC0F42124, 0xC0F42128, 0xC0F4212C, 0xC0F42144,
    0xC0F42148, 0xC0F4214C, 0xC0F42150, 0xC0F42158,
    0xC0F42164, 0xC0F42194, 0xC0F42198, 0xC0F42204,
    0xC0F42240, 0xC0F42260, 0xC0F422A0, 0xC0F42730,
    0xC0F42734, 0xC0F42738, 0xC0F4273C,
};
#define F42_RUN_INIT 1     /* dvojce: 1 bajt -> 0 = sken vypnuty (kontrola) */
static volatile uint32_t __attribute__((used, section(".data"))) f42_run = F42_RUN_INIT;

/* prvni (A) a posledni (B) vzorek kazdeho rezimu — rozdil rekne, jestli
 * hodnota DRZI, nebo se za behu meni (to sam jeden vzorek nepozna) */
static volatile uint32_t f42_shA[F42_MODES][F42_N], f42_shB[F42_MODES][F42_N];
static volatile uint32_t f42_mmA[F42_MODES][F42_N], f42_mmB[F42_MODES][F42_N];
static volatile uint32_t f42_cnt[F42_MODES], f42_tA[F42_MODES], f42_tB[F42_MODES];
static volatile uint32_t f42_68[F42_MODES];
static volatile uint32_t f42_dump_t = 0;

static void f42_sample(uint32_t now)
{
    if (!f42_run) return;
    uint32_t r68 = (uint32_t)shamem_read(0xC0F06804u);
    uint32_t m = ((uint32_t)lv_dispsize != 1u) ? 2u
               : (IS13V(r68))          ? 1u : 0u;
    int first = (f42_cnt[m] == 0u);
    for (int i = 0; i < F42_N; i++) {
        uint32_t sh = (uint32_t)shamem_read(f42_addrs[i]);
        uint32_t mm = (uint32_t)MEM(f42_addrs[i]);
        if (first) { f42_shA[m][i] = sh; f42_mmA[m][i] = mm; }
        f42_shB[m][i] = sh; f42_mmB[m][i] = mm;
    }
    if (first) f42_tA[m] = now ? now : 1;
    f42_tB[m] = now ? now : 1;
    f42_68[m] = r68;
    f42_cnt[m]++;
}

static const char *f42_mode_name(int m)
{
    return (m == 0) ? "X1nat" : (m == 1) ? "X1_1x3" : "x5";
}

/* Vlastni soubor — do PAYLOADu se 39 radku nevejde bez rizika truncace
 * ([[feedback_log_buffer_pretekl_a_blok_zmizel]]). Prepisuje se cely. */
static void f42_dump(void)
{
    FILE *f = FIO_CreateFile(log_path("F42.TXT"));
    if (!f) return;
    static char b[4096]; int bl = 0;
    bl = snprintf(b, sizeof(b),
        "# B1442 PASIVNI SKEN C0F42xxx (39 reg, 4 ICU writery), run=%d\n"
        "# rezimy: cnt/t_prvni/t_posledni/6804\n"
        "#   X1nat  cnt=%d tA=%d tB=%d 6804=%x\n"
        "#   X1_1x3 cnt=%d tA=%d tB=%d 6804=%x\n"
        "#   x5     cnt=%d tA=%d tB=%d 6804=%x\n"
        "# PREDIKCE: 42014 v X1_1x3 = 050701e6 (hi 0x507 = Preview_V 1274 +14 -1)\n"
        "# F42W run=%d | 42014 seen=%d sub=%d pre=%08x post=%08x"
        " | 4204C seen=%d sub=%d pre=%08x post=%08x | t_prvni=%d t_posl=%d\n"
        "#   (cil V=2340: 42014=093101e6  4204C=093001e6; 42194 se NEMENI)\n"
        "# sloupce: reg | shA shB (engio stin) | mmA mmB (primy MMIO)\n"
        "# 'A' = prvni vzorek rezimu, 'B' = posledni. A!=B => hodnota se meni.\n",
        (int)f42_run,
        (int)f42_cnt[0], (int)f42_tA[0], (int)f42_tB[0], (unsigned)f42_68[0],
        (int)f42_cnt[1], (int)f42_tA[1], (int)f42_tB[1], (unsigned)f42_68[1],
        (int)f42_cnt[2], (int)f42_tA[2], (int)f42_tB[2], (unsigned)f42_68[2],
        /* B1444: F42W argumenty patri SEM — jeho radek je ve formatu az ZA
         * rezimy. V B1443 byly vlozene pred ne a cela hlavicka se posunula
         * o 11 pozic. ⇒ [[feedback_poradi_argumentu_snprintf_posune_blok]] */
        (int)f42w_run,
        (int)f42w_seen[0], (int)f42w_sub[0], (unsigned)f42w_pre[0], (unsigned)f42w_post[0],
        (int)f42w_seen[1], (int)f42w_sub[1], (unsigned)f42w_pre[1], (unsigned)f42w_post[1],
        (int)f42w_t, (int)f42w_tlast);
    for (int m = 0; m < F42_MODES; m++) {
        int n = snprintf(b + bl, sizeof(b) - (unsigned)bl,
            "== %s (cnt=%d) ==\n", f42_mode_name(m), (int)f42_cnt[m]);
        bl += n;
        if (bl > (int)sizeof(b) - 160) { FIO_WriteFile(f, b, bl); bl = 0; }
        for (int i = 0; i < F42_N; i++) {
            n = snprintf(b + bl, sizeof(b) - (unsigned)bl,
                "%x sh=%08x/%08x mm=%08x/%08x\n",
                (unsigned)f42_addrs[i],
                (unsigned)f42_shA[m][i], (unsigned)f42_shB[m][i],
                (unsigned)f42_mmA[m][i], (unsigned)f42_mmB[m][i]);
            bl += n;
            if (bl > (int)sizeof(b) - 160) { FIO_WriteFile(f, b, bl); bl = 0; }
        }
    }
    /* odvozeni Preview_V primo v logu, at se nemusi pocitat rucne */
    {
        uint32_t v14 = f42_shB[1][1];        /* index 1 = 0xC0F42014 */
        uint32_t v4c = f42_shB[1][12];       /* index 12 = 0xC0F4204C */
        int n = snprintf(b + bl, sizeof(b) - (unsigned)bl,
            "== ODVOZENI (X1_1x3) ==\n"
            "42014=%08x -> padded_V=%d -> Preview_V=%d (V+0x0E)\n"
            "4204C=%08x -> padded_V=%d\n"
            "padded_H/4=%d -> padded_H=%d -> Preview_H=%d (H+0x2C)\n",
            (unsigned)v14, (int)((v14 >> 16) + 1u), (int)((v14 >> 16) + 1u - 0x0Eu),
            (unsigned)v4c, (int)((v4c >> 16) + 1u),
            (int)((v14 & 0xFFFFu) + 1u), (int)(((v14 & 0xFFFFu) + 1u) * 4u),
            (int)(((v14 & 0xFFFFu) + 1u) * 4u - 0x2Cu));
        bl += n;
    }
    if (bl) FIO_WriteFile(f, b, bl);
    FIO_CloseFile(f);
}

/* B1400 — dedikovany pozorovaci task: vzorkuje po 150 ms, dokud je LV zive,
 * v obou modech. Cisty read z PROD_BASE, nic nezapisuje. */
static void prod_probe_task(void *unused)
{
    (void)unused;
    while (!prod_task_stop) {
        if (lv) lrm_sample((uint32_t)get_ms_clock());       /* B1430 — vzdy, i bez VBUF */
        if (lv) f42_sample((uint32_t)get_ms_clock());      /* B1442 — pasivni sken C0F42xxx */
        if (VBUF_ON && lv) prod_probe_sample((uint32_t)get_ms_clock());
        msleep(PROD_PERIOD_MS);
    }
}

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
#define OFF1B_ON   0            /* B1385: jednorázový zápis nahrazen schodištěm */
#define OFF1B_VAL  3808u
#define O1S_ON     0   /* B1394: VYP — ch 0x13 pise DO bufferu, jehoz velikost menime;
                        * jeho koherentni par (yb=636/off1b=3808) byl spocitany pro 0x4A2000
                        * ⇒ nechat ho zapnuty by beh ucinilo dvouprovmennym. */
#define O1S_REG    0xC0F26518u   /* B1392 OPRAVA: sonda cetla `C0F04A18` (ch 0x0A),
                                  * tedy JINY registr, nez do ktereho zapisujeme
                                  * (`C0F26518`) — a `C0F04A18` je navic INERTNI
                                  * (B1388). Cely sloupec `n18`/`f18` byl proto
                                  * za B1391 bezcenny: neremeril nase pole. */
/* B1387 — koherenční sonda (pasivní) */
#define KOH_ON 0   /* B1399: VYP — nepotrebujeme koherenci buferu pro pasivni probe */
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
static const int32_t o1s_val[4] = { 0, -1736, -1736, -1736 };   /* stupne 2,3 uz nepisou */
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
static uint32_t g0[] = { 0xFFFFFFFFu };                       /* S0 = NIC (čistá reference) */
static uint32_t g1[] = { 0xC0F26518u, 3808u,    0xFFFFFFFFu }; /* +3808  -> ocek. s = 0,50 (repro B1386) */
static uint32_t g2[] = { 0xC0F26518u, 0x7FC9Cu, 0xFFFFFFFFu }; /*  -868  -> ocek. s = 1,30 */
static uint32_t g3[] = { 0xC0F26518u, 0x7F938u, 0xFFFFFFFFu }; /* -1736  -> ocek. s = 1,84 = CIL */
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
static uint32_t gk[] = { 0xC0F26510u, 0x027C0EE0u,      /* xb=3808 | yb=636 */
                         0xC0F26518u, 0x00000EE0u,      /* off1b = +3808 */
                         0xFFFFFFFFu };
static uint32_t *grp[4] = { g0, gk, g0, g0 };
static volatile uint32_t o1s_i = 0;
static volatile uint32_t o1s_wr_ms = 0;   /* B1392: cas jedineho zapisu */
static volatile uint32_t o1s_pre = 0, o1s_post = 0;   /* readback 26518 kolem zapisu */
static volatile uint32_t o1s_pre10 = 0, o1s_post10 = 0; /* B1393: totez pro 26510 (xb|yb) */
static volatile uint32_t o1s_n8[4], o1s_n18[4], o1s_f8[4], o1s_f18[4], o1s_ms[4];
static volatile uint32_t o1b_n = 0, o1b_pre = 0, o1b_post = 0, o1b_t = 0;
static uint32_t o1b_list[] = { 0xC0F26518u, OFF1B_VAL, 0xFFFFFFFFu };

#define VBR_ON    0   /* B1373: VYP — nativni buffery jako v B946 (presun jen degradoval) */
/* B1365 — ROZDELIT „PRESUN" A „ZVETSENI".
 * B1364: cil v Canonove rozsahu (`0x4D320000`) **data uz dostava**
 * (`# VBUF7 h1=60aaaa00 h2=201d2420`, poprve `h1!=h2`) a **cely retez souhlasi**
 * — `# PLBUF gcfg=4d320000` i `VSP p2 = 4d320000 ... 4dba0000` ⇒ i zprava
 * VRAM cesty nese nase adresy. Presto LCD buffery drzi konstantni hash
 * `1d4ac300` ve vsech vzorcich ⇒ posledni stupen (YUV → LCD) nic neprodukuje.
 * ⇒ Menili jsme dve veci naraz (misto A velikost). Tenhle build meni **jen misto**:
 *   velikost zustava NATIVNICH `0x4A2000`.
 *     obraz OK  ⇒ presun je v poradku a vadi ZVETSENI (konzument neco pocita z size)
 *     obraz KO  ⇒ vadi uz samotny PRESUN (i v spravnem rozsahu a s tekoucimi daty)
 * ⇒ [[project_B1364_data_uz_chodi_ale_LCD_ne_2026_09_02]] */
#define VBR_ONE   0x880000u            /* B1366: VELKY buffer — ted uz spolu s V=2340 */
#define VBR_BIG   0x880000u            /* 2340*3808 = 0x87F780, az pozdeji */
#define VBR_NEED  (3u * VBR_ONE)        /* 0x1980000 = 25,5 MB na cely ring */
static const uint32_t vbr_from[3] = { 0x4EE00000u, 0x4F2A2000u, 0x54000000u };
static uint32_t vbr_to[3] = { 0, 0, 0 };
static struct memSuite *vbr_suite = 0;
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
static uint32_t vbr_take(struct memSuite *su)
{
    if (!su) return 0;
    struct memChunk *c = GetFirstChunkFromSuite(su);
    uint32_t best = 0, ba = 0;
    while (c) {
        uint32_t sz = (uint32_t)GetSizeOfMemoryChunk(c);
        if (sz > best) { best = sz; ba = (uint32_t)GetMemoryAddressOfMemoryChunk(c); }
        c = GetNextMemoryChunk(su, c);
    }
    vbr_got = best; vbr_raw = ba;
    if (!ba) return 0;
    uint32_t phys = ba & ~0x40000000u;          /* adresa do registru = HOLA */
    uint32_t al   = (phys + 0xFFFu) & ~0xFFFu;  /* zarovnani na 4 kB */
    if (best < (al - phys) + VBR_NEED) return 0;
    return al;
}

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
#define VBR_SRM 0
static void vbr_alloc(void)
{
    if (vbr_ok || vbr_try) return;
    vbr_try = 1;
    if (!VBR_SRM) {
        vbr_to[0] = 0x4D320000u;
        vbr_to[1] = 0x4DBA0000u;
        vbr_to[2] = 0x4E420000u;
        vbr_via = 3;                 /* 3 = staticky cil v Canonove rozsahu */
        vbr_ok = 1;
        return;
    }

    /* ⛔ B1361 VYSLEDEK: `shoot_malloc_suite` z LV pollu = **CRASH**.
     *   `ASSERT: IsSuiteSignature( hSuite )` @ `PackMemory/PackMem.c:983`,
     *   task **RscMgr**, `lv:0 mode:3`; user: noise, pak Canonova hlaska
     *   „natacejte pomoci tlacitka start/stop" a **zavrena zaverka** (ne ERR70).
     *   Nase citace pritom hlasi `try=0 ok=0` a beh skoncil hned (72 alokaci
     *   misto ~1900) ⇒ log je uz z kratke session po padu.
     * ⇒ Muj vcerejsi zaver „zakaz shoot byl prehnany" byl **predcasny**:
     *   oduvodneni toho zakazu bylo sice nepresne, ale jeho ZAVER se ted
     *   potvrdil **podruhe nezavisle** (B1246 tvrdy hang, B1361 RscMgr assert).
     *   Rozdil proti `mlv_lite` nejspis neni shoot-vs-srm, ale **kdy a z jake
     *   tasky** se alokuje: `mlv_lite` bere pamet **pred** nahravanim ze sve
     *   vlastni tasky, ne za behu LV z pollu vedle hooku.
     * ⇒ [[feedback_shoot_pamet_je_standardni_pool_ne_zakazana]] (opraveno)
     *
     * ══ B1362 — `srm` A UZ NE Z POLLU ═══════════════════════════════════════
     * Jedina konfigurace, ktera v teto historii pamet skutecne dala, byla
     * **`via=1` = `srm_malloc_suite(0)`** (R049/R050, 39 MB).
     * A alokuje se **pri nacteni modulu**, kdyz LV jeste nebezi, a uz se
     * **nikdy neuvolnuje** ⇒ RscMgr nema co reklamovat za behu.
     * Cena: drzeni SRM blokuje half-shutter (`mlv_lite.c:1665`) — pro pokus OK. */
    struct memSuite *su = srm_malloc_suite(0);
    uint32_t al = vbr_take(su);
    if (al) { vbr_suite = su; vbr_via = 2; }
    else { if (su) srm_free_suite(su); return; }
    for (int k = 0; k < 3; k++) vbr_to[k] = al + (uint32_t)k * VBR_ONE;
    vbr_ok = 1;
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
#define VSZ_ON   0
#define VSZ_NAT  0x4A2000u             /* `DAT_00166244`, cteno z ROM */
#define VSZ_NEW  0x881000u             /* B1426: 0x880000 + 4 kB. ODVOZENO, netipnuto:
                                        * pri outV=2340 je hdsz hi = 2340 a kanal 0x0A
                                        * prenasi `yb+1` radku (edmac_get_total_size)
                                        * ⇒ 2341 * 3808 = 8 914 528 = 0x880660,
                                        * coz je o 1 632 B VIC nez 0x880000. Zaokrouhleno
                                        * na 4 kB nahoru = 0x881000 (8 916 992 B).
                                        * NEJDE na 0x900000: B1401: 0x900000 ROZBIJELO PRECHOD 3x3->1x3.
                                        * B1399/B1400 (0x900000, hdsz native) padly na
                                        * hAbortSem (ERR70) JESTE PRED ustalenim 1x3,
                                        * zatimco B1394 (0x880000) dosahl 1x3 a LV zilo
                                        * 43,5 s (rot~16). 0x900000 konci 0x4F700000 =
                                        * o 512 kB hloubeji v sel 0xe nez 0x880000
                                        * (0x4F680000) ⇒ prechod do 1x3, ktery sel 0xe
                                        * potrebuje, se rozbiji.
                                        * A 0x900000 nema smysl: bez zapisu hdsz kanal
                                        * prenasi jen 1275 radku. 0x880000 = 8 912 896 B
                                        * pritom pojme i celych 2340 radku
                                        * (0x87F780 = 8 910 720 < 0x880000).
                                        * B1398 potrebovalo vic JEN proto, ze psalo
                                        * hdsz=2340 (kanal pak 2341 radku = 0x880660).
                                        * ⇒ [[reference_deskriptor_ch0x0A_kompletni_2026_09_09]] */
static const uint32_t vsz_from[2] = { 0x4EE00000u, 0x54000000u };   /* sel 0xd, oba pooly */
static volatile uint32_t vsz_sub[2], vsz_skip_e = 0, vsz_t0 = 0, vsz_tl = 0;
/* B1396 — citace SKUTECNYCH engio_write() sady (deklarace nahore, pouziti v logu) */
static volatile uint32_t w_edmac = 0, w_prod = 0, w_oct = 0;

/* ══ B1397 — `C0F04A10` (hdsz, EDMAC ch 0x0A) NA 2340 ═══════════════════════
 * B1396 zmeril posledni nekoherenci: `11394 = 2340`, ale `hdsz = 0x04FA0EE0`
 * = **1274** radku ⇒ develop mel sypat 2340 radku do kanalu na 1274.
 * ⇒ sada NEBYLA koherentni cela ⇒ [[project_B1396_HLADOVENI_NEBYLO_PRICINA_2026_09_09]]
 *
 * Proc to jde AZ TED (a proc to B1246 zakazal):
 *   B1246: „zapsat velikost samotnou = 2340x3808 do bufferu na 1274
 *          => pretecení o ~4 MB do cizi pameti => VYHRADNE pres HDBUF"
 *   a `HDBUF` skoncil TVRDYM HANGEM (nutne vytahnout baterku).
 *   Dnes: buffer je `0x880000` = 8 912 896 B >= `0x87F780` = 8 910 720 B,
 *   zvetseny V MISTE a overene bezpecne (B1394) ⇒ **pretecení nehrozi,
 *   `HDBUF` neni potreba.** ⇒ [[reference_C0F04A10_kdo_ho_pise_2026_09_09]]
 *
 * ROM podklad (dnes, byte-grep + listy):
 *   - `C0F04A10` se pise engio pair-listy (12 v ROM) ⇒ nasi chokepoint cestou
 *   - kanal UMI `0x0EFF0B40` = 3840 x 2880 = 10,55 MB > nasich 8,50 MB
 *   - LV hodnota `0x04FA0EE0` v ROM NENI ⇒ pocita ji `SetEDmac` pri stavbe cesty
 *   - `R054`: o `C0F04A10` za behu NIKDO nesoupeři ⇒ zapis nema protihrace
 *
 * ⚠️ HRADLO: piseme AZ kdyz uz `VSZ` zvetsilo OBA cleny ringu. Jinak bychom
 * naprogramovali 2340 radku do bufferu na 1275 = presne to pretecení z B1246.
 * ⚠️ `R052`: zapis do BEZICIHO kanalu ho muze zastavit — proto v `B4SET`,
 * tj. pri PRESTAVBE cesty, a v poradi PRED `b4s_prod` (velikost kanalu driv,
 * nez se developu rekne 2340). Tataz zasada jako „redirect musi byt PRVNI". */
#define HDSZ_ON   0   /* B1405: VYP (pasivni recon). Bylo B1404: ZAP — na B1403 (ingest otevren na 2401) pridat JEN hdsz->2340
                       * (C0F04A10 = 0x09240EE0), 11394 NECHAT nativni. hdsz = g_config+0x144 =
                       * pocet radku co develop ZAPISE (B1402 zmeril 1274); 11394 je oddelena
                       * display geometrie (input x pomer, dead). Ghidra 2026-09-10 potvrdila
                       * ze jsou to DVE cesty. hdsz NENI v downstream dead-listu, B1398 ho udrzel
                       * 52 s. Buffer 0x880000 (vsz_sub 3932/3934 => hdsz_buffer_ready projde).
                       * Bylo: B1399 VYP (pasivni). */
#define HDSZ_REG  0xC0F04A10u
#define HDSZ_NAT  0x04FA0EE0u          /* 1274 x 3808 — nativni podpis */
#define HDSZ_VAL  0x09240EE0u          /* 2340 x 3808 = 0x87F780 <= 0x880000 */
#define HDSZ_MAX  8
static uint32_t hdsz_list[] = { HDSZ_REG, HDSZ_VAL, 0xFFFFFFFFu };
/* ══ B1407 — 2:1 DECIMACE CH19 (preview-side, recording-safe) ════════════════
 * B1406 změřil: CH19 (base C0F26900) čte full 2339 z capture (`off1b=280`=zarovnání
 * řádku, `xb=3360`, source řádek=3640). Decimace: `off1b = 280 + 3640 = 3920`
 * (přeskočí navíc celý source řádek => čte 0,2,4,…), `yb = 2339 -> 1169` (půlka,
 * pokryje plnou výšku). Měníme jen READ deskriptor => capture buffer i recording
 * netknuté. base+0x10=(yb<<16)|xb, base+0x18=off1b (mapa R016). Re-assert z pollu. */
/* ══ B1412 — BUILD ID V PRVNIM RADKU LOGU ═══════════════════════════════════
 * Beh `pt010200942` spadl na ERR70 driv, nez se vytiskl `# CFG` blok
 * (ten je az na konci payloadu) ⇒ z logu NEBYLO POZNAT, ktery build bezel,
 * a casy souboru jsou z RTC kamery, takze se proti nasazeni porovnat nedaji.
 * To je presne to, co ma pravidlo #4 v CLAUDE.md hlidat.
 * ⇒ ID se ted tiskne jako PRVNI radek payloadu I do hlavicky kazdeho dumpu. */
#define BUILD_ID     "B1522"

#define DECIM_ON     0   /* B1423: VYP — vetev CH19 se uzavrela merenim (B1422: koherentni
                       * pocet 1274 take padl, korpus 8/8 ERR70). Historie nize:
                       * B1414 ukazal, ze ANI JEDNA cast DECIM se neprovedla
                       * (`poll=0(n=0) sed=0`, `# SEDC 0 volani` pri `sed=279`
                       * hitech = plnohodnotna session) — a ERR70 presto.
                       * ⇒ Moje cteni „korelace s DECIM_ON 5:0" bylo prilis uzke:
                       *   mezi B1410 a B1414 pribyl taky BUILD_ID tisk (B1412),
                       *   PLBUF=0 (B1413) a DECIM_POLL (B1414). Fakticka korelace
                       *   je „jakykoli build novejsi nez B1410".
                       * ⇒ B1415 = B1414 s DECIM_ON=0. JEDINA promenna proti B1414.
                       *   cisty  ⇒ vinik JE `DECIM_ON` (byt se kod neprovadi)
                       *   crash  ⇒ vinik NENI `DECIM_ON` ⇒ bisect B1410 -> B1414
                       *            po jedne zmene (BUILD_ID / PLBUF / DECIM_POLL).
                       * Bylo B1411: ZAP — POZICNE. B1410 zmeril, ze p3 CH19 nese presne
                          * yb=p3[8]=2339, xb=p3[6]=3360, off1b=p3[1]=280, gate=1,
                          * 3 nosna volani za beh. ⇒ [[KARTA_B1411]] */
#define DECIM_YBXB   ((1169u << 16) | 3360u)   /* yb=1169 xb=3360 = 0x04910D20 */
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
#define DECIM_POLL   0
#define DECIM_RUN_INIT 0   /* B1423: VYP — runtime hradlo decimace */
static uint32_t decim_list[] = { 0xC0F26910u, DECIM_YBXB, 0xC0F26918u, DECIM_OFF1B, 0xFFFFFFFFu };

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

/* ═══ B1445 — OPRAVA VZORKOVANI CAPTURE DUMPU (byla to ŠUMOVA PILA) ════════
 * MERENI (24 `006_ROW.bin` v korpusu, prepocitano na 6 nezavislych bezich):
 *   autokorelace bajtu skutecneho radku ma peak na k = 14 (r = 0,452),
 *   pak 28 / 42 / 56 / 70 => perioda 14 B. Dosavadni vzorkovani `&~3` +
 *   `>>24` (= krok 4, offset 3) davalo na VSECH 6 bezich `sd ~= diff`
 *   (71 vs 77) — tedy CISTY SUM. Krok 28 dava `sd 40..59, diff 7..22`.
 *
 * | vzorkovani        | sd    | sousedni diff | vyklad        |
 * |-------------------|-------|---------------|---------------|
 * | krok 4, offset 3  | 65-71 | 67-77         | SUM           |
 * | krok 28, offset 5 | 36-61 | 6-37          | obraz         |
 * | krok 28, offset 10| 40-59 | 7-22          | obraz         |
 *
 * ⇒ **Vsech 35 `*_004_CAP.yuv` v korpusu je sum z konstrukce.**
 *   Nic se z nich nikdy nesmelo vykladat — vcetne toho, ze „v capture je
 *   cela scena". Audit 2026-09-09 zadal „nejdriv overit produkci" a dodnes
 *   to nikdo nevidel, protoze nastroj byl rozbity.
 *
 * ⚠️ NEJLEPSI OFFSET SE MEZI BEHY LISI (10 vs 5) — faze zavisi na adrese
 * radku, kterou neridime. Proto se offset NEHADA: modul si ho vybere ZA BEHU
 * z jednoho radku (28 kandidatu, metrika var/(diff+1)^2) a zapise do logu.
 * Tim tahle trida chyby zmizi uplne. */
#define CAP_STEP 28u
static volatile uint32_t capd_off = 0, capd_var = 0, capd_df = 0, capd_probed = 0;
static uint8_t capd_probe[128];

/* bajt na libovolne adrese (MEM je 32b, little-endian — stejne jako 006_ROW) */
static inline uint32_t capd_byte(uint32_t a)
{
    return ((uint32_t)MEM(a & ~3u) >> ((a & 3u) * 8u)) & 0xFFu;
}

/* Vybere fazi vzorkovani z jednoho radku. Skore = var/(diff+1)^2, tedy
 * (sd/(diff+1))^2 — maximum ma prubeh, ktery ma KONTRAST a je zaroven HLADKY.
 * Sum ma vysoke oboji, plocha sed nizke oboji; obraz ma vysoky prvni a nizky druhy. */
static uint32_t capd_pick_offset(uint32_t rb, uint32_t xb)
{
    uint32_t n = xb / CAP_STEP;
    if (n > sizeof(capd_probe)) n = sizeof(capd_probe);
    if (n < 16u) return 0u;
    uint32_t best_off = 0u, best_sc = 0u;
    for (uint32_t off = 0u; off < CAP_STEP; off++) {
        uint32_t sum = 0u, df = 0u, prev = 0u;
        for (uint32_t k = 0u; k < n; k++) {
            uint32_t b = capd_byte(rb + off + k * CAP_STEP);
            capd_probe[k] = (uint8_t)b;
            sum += b;
            if (k) df += (b > prev) ? (b - prev) : (prev - b);
            prev = b;
        }
        uint32_t mean = sum / n, var = 0u;
        for (uint32_t k = 0u; k < n; k++) {
            int32_t d = (int32_t)(uint32_t)capd_probe[k] - (int32_t)mean;
            var += (uint32_t)(d * d);
        }
        var /= n;
        uint32_t adf = df / (n - 1u);
        uint32_t sc = var / ((adf + 1u) * (adf + 1u));
        if (sc > best_sc) { best_sc = sc; best_off = off; capd_var = var; capd_df = adf; }
    }
    capd_probed = 1u;
    return best_off;
}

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
#define LIVE_SAMP  120
#define CAPQ_W     180              /* rychly dump: 180 vzorku na radek */
static volatile uint32_t live_d[LIVE_N], live_ms[LIVE_N], live_done = 0, live_max = 0;
static uint8_t live_buf[2][LIVE_SAMP];

/* precte LIVE_SAMP vzorku radku do live_buf[which] */
static void live_read(uint32_t rb, uint32_t xb, int which)
{
    uint32_t st = xb / LIVE_SAMP; if (!st) st = 1u;
    for (uint32_t k = 0; k < LIVE_SAMP; k++)
        live_buf[which][k] = (uint8_t)capd_byte(rb + capd_off + k * st);
}

static void live_test(uint32_t rb, uint32_t xb)
{
    live_read(rb, xb, 0);
    for (int i = 0; i < LIVE_N; i++) {
        uint32_t t0 = (uint32_t)get_ms_clock();
        live_read(rb, xb, (i & 1) ^ 1);
        live_ms[i] = (uint32_t)get_ms_clock() - t0;
        uint32_t d = 0;
        for (uint32_t k = 0; k < LIVE_SAMP; k++) {
            int32_t a = (int32_t)(uint32_t)live_buf[0][k];
            int32_t b = (int32_t)(uint32_t)live_buf[1][k];
            d += (uint32_t)((a > b) ? (a - b) : (b - a));
        }
        live_d[i] = d / LIVE_SAMP;
        if (live_d[i] > live_max) live_max = live_d[i];
    }
    live_done = 1;
}

/* rychly dump; dir=+1 shora dolu, dir=-1 zdola nahoru (ulozi se vzdy spravne) */
static void capq_dump(const char *name, uint32_t addr, uint32_t xb, uint32_t yb, int dir)
{
    static uint8_t img[CAPQ_W * DUMP_H];
    for (int i = 0; i < DUMP_H; i++) {
        int oy = (dir > 0) ? i : (DUMP_H - 1 - i);
        uint32_t rb = addr + ((uint32_t)oy * yb / (uint32_t)DUMP_H) * xb;
        for (int ox = 0; ox < CAPQ_W; ox++) {
            uint32_t sx = (uint32_t)ox * xb / (uint32_t)CAPQ_W;
            sx = (sx / CAP_STEP) * CAP_STEP + capd_off;
            img[oy * CAPQ_W + ox] = (uint8_t)capd_byte(rb + sx);
        }
    }
    FILE *f = FIO_CreateFile(log_path(name));
    if (!f) return;
    FIO_WriteFile(f, img, CAPQ_W * DUMP_H);
    FIO_CloseFile(f);
}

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
#define PROF_SAMP  65
#define PROF_MAXY  2500
/* Tri prahy, ne jeden. Simulace na 010_CAPA (180 vzorku/radek) ukazala, ze
 * vysledek je na prahu CITLIVY:  30 -> src 144..2389 (sum prosel)
 *                                40 -> src 164..1789
 *                                60 -> src 244..1784  (stabilni)
 *                                80 -> src 244..1784  (stabilni)
 * Modul ma jen 65 vzorku/radek, takze rozsahy vyjdou mensi nez v simulaci
 * => spravny prah se NEHADA, vypisou se hranice pro vsechny tri a rozhodne
 * se z nich. Cely profil je stejne v .bin, takze se da doladit offline. */
#define PROF_TH1   30u
#define PROF_TH2   50u
#define PROF_TH3   80u
static uint8_t prof_a[PROF_MAXY], prof_b[PROF_MAXY];
static volatile uint32_t prof_ya0[3], prof_ya1[3], prof_yb0[3], prof_yb1[3];
static volatile uint32_t prof_ta=0, prof_tb=0, prof_n=0, prof_done=0;
static volatile uint32_t capd_a2=0, capd_x2=0, capd_y2=0;
static volatile uint32_t prof_sa=0, prof_la=0, prof_ma=0;   /* A: start, delka, mean */
static volatile uint32_t prof_sb=0, prof_lb=0, prof_mb=0;   /* B */

static void prof_scan(uint8_t *dst, uint32_t addr, uint32_t xb, uint32_t yb,
                      volatile uint32_t *r0, volatile uint32_t *r1,
                      volatile uint32_t *seg0, volatile uint32_t *seglen,
                      volatile uint32_t *meanv)
{
    const uint32_t th[3] = { PROF_TH1, PROF_TH2, PROF_TH3 };
    uint32_t st = xb / PROF_SAMP; if (!st) st = 1u;
    uint32_t lo[3] = { 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu }, hi[3] = { 0, 0, 0 };
    if (yb > PROF_MAXY) yb = PROF_MAXY;
    for (uint32_t y = 0; y < yb; y++) {
        uint32_t rb = addr + y * xb, mn = 255u, mx = 0u;
        for (uint32_t k = 0; k < PROF_SAMP; k++) {
            uint32_t v = capd_byte(rb + capd_off + k * st);
            if (v < mn) mn = v;
            if (v > mx) mx = v;
        }
        uint32_t rng = mx - mn;
        dst[y] = (uint8_t)rng;
        for (int i = 0; i < 3; i++)
            if (rng > th[i]) { if (lo[i] == 0xFFFFFFFFu) lo[i] = y; hi[i] = y; }
    }
    for (int i = 0; i < 3; i++) {
        r0[i] = (lo[i] == 0xFFFFFFFFu) ? 0u : lo[i];
        r1[i] = hi[i];
    }
    /* B1449 — NEJVETSI SOUVISLY USEK (th50, mezera do 8 radku se toleruje).
     * B1448 hlasil `224..2398` a vypadalo to, ze zed povolila; ve skutecnosti
     * to byl usek 306..1610 plus DVA drobne artefakty na konci (1750..1774
     * a 2371..2398), ktere min/max roztahly pres cely buffer.
     * ⇒ Rozhoduje souvisly usek, ne prvni a posledni radek nad prahem. */
    {
        uint32_t bs = 0, bl = 0, cs = 0, cl = 0, gap = 0, sum = 0;
        for (uint32_t y = 0; y < yb; y++) {
            sum += dst[y];
            if (dst[y] > PROF_TH2) {
                if (!cl) cs = y;
                cl += gap + 1u; gap = 0u;
            } else if (cl) {
                if (++gap > 8u) {                 /* konec useku */
                    if (cl > bl) { bl = cl; bs = cs; }
                    cl = 0u; gap = 0u;
                }
            }
        }
        if (cl > bl) { bl = cl; bs = cs; }
        *seg0 = bs; *seglen = bl;
        *meanv = yb ? (sum / yb) : 0u;
    }
    prof_n = yb;
}

/* B1449 — profil do VLASTNIHO textoveho souboru. V B1447 i B1448 se hranice
 * druheho pruchodu nedostaly do payloadu (`done=0`), protoze `# PROF` se tiskne
 * driv, nez druhy pruchod probehne. Tady uz na poradi zapisu payloadu nic
 * nezavisi. */
static void prof_report(const char *name, uint32_t seg0, uint32_t seglen,
                        uint32_t meanv, uint32_t t_ms,
                        volatile uint32_t *r0, volatile uint32_t *r1)
{
    FILE *f = FIO_CreateFile(log_path(name));
    if (!f) return;
    static char b[640];
    int n = snprintf(b, sizeof(b),
        "# B1449 profil capture\n"
        "souvisly_usek_th50 = src %d .. %d   (%d radku)   <== ROZHODUJE\n"
        "mean = %d   (platny ~125-135; > 150 PODEZRELE, > 200 SATURACE - nevykladat)\n"
        "sken_ms = %d\n"
        "min_max th30 = %d .. %d\n"
        "min_max th50 = %d .. %d   (min/max KLAME, viz B1448)\n"
        "min_max th80 = %d .. %d\n"
        "referencni mereni B1447: souvisly usek 1313 a 1341 radku\n"
        "  => delsi nez ~1400 radku = ZED SE POHNULA\n",
        (int)seg0, (int)(seg0 + seglen - 1), (int)seglen,
        (int)meanv, (int)t_ms,
        (int)r0[0], (int)r1[0], (int)r0[1], (int)r1[1], (int)r0[2], (int)r1[2]);
    FIO_WriteFile(f, b, n);
    FIO_CloseFile(f);
}

static void prof_save(const char *name, const uint8_t *d, uint32_t n)
{
    FILE *f = FIO_CreateFile(log_path(name));
    if (!f) return;
    FIO_WriteFile(f, (void *)d, (int)n);
    FIO_CloseFile(f);
}

/* ═══ B1451 — PASIVNI DUMP Hiv-V TABULKY (`ch 0x18`, C0F26808/10) ═════════
 * Hypoteza 2026-09-26: `ch 0x18` je CTECI kanal (edmac.c IS_READ = ch & 8),
 * nativne 16 B x 1318 radku na 0x01BD2C78. E24 zveda rozmer na 2402 radku,
 * adresa zustava ⇒ radky 1318+ ctou pamet ZA tabulkou (bily sum B1437).
 * Tady jen CTEME: 2600 x 16 B od zive adresy (uncached alias), dvakrat v case.
 * Zadny zapis, zadna nova paka. ⇒ [[project_CHYBEJICI_CLEN_Hiv_V_tabulka_1318_2026_09_26]] */
#define HIV_ROWS   2600u
#define HIV_XB     16u
static uint8_t hiv_buf[HIV_ROWS * HIV_XB];
static volatile uint32_t hiv_addr[2], hiv_size[2], hiv_t[2], hiv_n = 0;
static void hiv_dump(const char *name, int k)
{
    uint32_t a  = (uint32_t)shamem_read(0xC0F26808u);
    uint32_t sz = (uint32_t)shamem_read(0xC0F26810u);
    hiv_addr[k] = a; hiv_size[k] = sz; hiv_t[k] = (uint32_t)get_ms_clock();
    if (!a) a = 0x01BD2C78u;
    const volatile uint8_t *src = (const volatile uint8_t *)(a | 0x40000000u);
    for (uint32_t i = 0; i < HIV_ROWS * HIV_XB; i++) hiv_buf[i] = src[i];
    prof_save(name, hiv_buf, HIV_ROWS * HIV_XB);
    hiv_n++;
}
static int pyr_ret;   /* B1470: dopredne (definice u pyr_hook) */
static volatile uint32_t pyr_hits, pyr_subA, pyr_subB, pyr_szsub, pyr_last;
static int pyw_ret;
static int pya_gr_ret, pya_aw_ret;
static volatile uint32_t pya_gr_n, pya_aw_n, pya_skip, pya_pool_last;
static volatile uint32_t pyw_hits, pyw_subB, pyw_last;
static void hiv_report(void)
{
    FILE *f = FIO_CreateFile(log_path("018_HIV.txt"));
    if (!f) return;
    static char b[1024];
    int n = snprintf(b, sizeof(b),
        "# B1455 Hiv-V tabulka ch 0x18 (16 B/radek, dump 2600 radku od zive adresy)\n"
        "A: t=%d  26808=%08x  26810=%08x  (yb=%d xb=%d)\n"
        "B: t=%d  26808=%08x  26810=%08x  (yb=%d xb=%d)\n"
        "nativne ocekavano: 01bd2c78 / 05250010 (1318 radku)\n"
        "soubory: 016_HIVA.bin, 017_HIVB.bin\n"
        "B1452 HIVT: on=%d ready=%d try=%d bad=%d hdr=%x chk=%d nomem=%d addr=%08x t=%d\n"
        "B1452 redirect: a_seen=%d a_sub=%d sed_seen=%d sed_sub=%d | s_sub=%d | 08184 n=%d post=%x t=%d\n",
        (int)hiv_t[0], (unsigned)hiv_addr[0], (unsigned)hiv_size[0],
        (int)(hiv_size[0] >> 16), (int)(hiv_size[0] & 0xFFFFu),
        (int)hiv_t[1], (unsigned)hiv_addr[1], (unsigned)hiv_size[1],
        (int)(hiv_size[1] >> 16), (int)(hiv_size[1] & 0xFFFFu),
        (int)HIVT_ON, (int)hivt_ready, (int)hivt_try, (int)hivt_bad, (unsigned)hivt_hdr,
        (int)hivt_chk, (int)hivt_nomem, (unsigned)hivt_addr, (int)hivt_t,
        (int)e24_a_seen, (int)e24_a_sub, (int)e24_sed_seen, (int)e24_sed_sub, (int)e24_s_sub,
        (int)p84w_n, (unsigned)p84w_post, (int)p84w_t);
    FIO_WriteFile(f, b, n);
    n = snprintf(b, sizeof(b), "B1463 SSLT stin n=%d V=%d | B1460 INIT: arm_t=%d te2 pre-init radku=%d (pruchodu %d, t=%d, 1. radek %08x) | ssd_run=%d ssd_sub=%d | 08184 sub=%d (z listu %d)\n",
        (int)sslt_sh_n, (int)SSLT_SH_V, (int)arm_t, (int)te2p_rows, (int)te2p_n, (int)te2p_t, (unsigned)te2r_row, (int)ssd_run, (int)ssd_sub, (int)p84_sub, (int)p84_lsub);
    FIO_WriteFile(f, b, n);
    n = snprintf(b, sizeof(b), "B1473 PYA cela pyramida: gr_ret=%d aw_ret=%d gr_n=%d aw_n=%d skip=%d pool_last=%08x\n",
        pya_gr_ret, pya_aw_ret, (int)pya_gr_n, (int)pya_aw_n, (int)pya_skip, (unsigned)pya_pool_last);
    FIO_WriteFile(f, b, n);
    n = snprintf(b, sizeof(b), "B1470 PYR L0 cteni: ret=%d hits=%d subA=%d subB=%d size_sub=%d posledni_base=%08x | B1472 zapis: ret=%d hits=%d subB=%d posledni=%08x | ssd_ret=%d\n",
        pyr_ret, (int)pyr_hits, (int)pyr_subA, (int)pyr_subB, (int)pyr_szsub, (unsigned)pyr_last,
        pyw_ret, (int)pyw_hits, (int)pyw_subB, (unsigned)pyw_last, (int)ssd_ret);
    FIO_WriteFile(f, b, n);
    n = snprintf(b, sizeof(b), "B1454 PSET on=%d armed=%d v_listu=%d (reg: pre -> post | seen sub)\n",
        (int)PSET_ON, (int)pset_armed, (int)pset_n_in_list);
    FIO_WriteFile(f, b, n);
    for (int k = 0; k < DSET_N; k++) {
        n = snprintf(b, sizeof(b), "B1461 DSET %08x: posledni=%08x | seen=%d sub=%d\n",
            (unsigned)dset_reg[k], (unsigned)dset_last[k], (int)dset_seen[k], (int)dset_subn[k]);
        FIO_WriteFile(f, b, n);
    }
    for (int k = 0; k < PSET_N; k++) {
        n = snprintf(b, sizeof(b), "  %08x: %08x -> %08x | seen=%d sub=%d\n",
            (unsigned)pset_reg[k], (unsigned)pset_pre[k], (unsigned)pset_post[k],
            (int)pset_seen[k], (int)pset_subn[k]);
        FIO_WriteFile(f, b, n);
    }
    FIO_CloseFile(f);
}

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
#define DSQ_SRC_TOP  8u
#define DSQ_SRC_H    ((DEV_V / 2u) * 16u / 39u)      /* 464 */
#define DSQ_OUT_H    ((DEV_V * 714u) / 5712u)         /* 283 */
static volatile uint32_t dsq_calls = 0, dsq_draws = 0;
static unsigned int dsq_filter(unsigned int ctx)
{
    if (ctx == 0) { dsq_calls++; return (pset_armed && is13_cache) ? 1 : 0; }
    struct display_filter_buffers *b = (struct display_filter_buffers *)(uintptr_t)ctx;
    if (!b || !b->src_buf || !b->dst_buf) return CBR_RET_CONTINUE;
    uint32_t *src = (uint32_t *)b->src_buf, *dst = (uint32_t *)b->dst_buf;
    uint32_t oh = DSQ_OUT_H, top = (480u - oh) / 2u;
    for (uint32_t y = 0; y < 480u; y++) {
        uint32_t *o = dst + y * 360u;
        if (y < top || y >= top + oh) { for (uint32_t x = 0; x < 360u; x++) o[x] = 0; continue; }
        uint32_t sy = DSQ_SRC_TOP + (y - top) * DSQ_SRC_H / oh;
        uint32_t *i = src + sy * 360u;
        for (uint32_t x = 0; x < 360u; x++) o[x] = i[x];
    }
    dsq_draws++;
    return CBR_RET_CONTINUE;
}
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
    if (m & 0x80u) ek_m80++; if (m & 0x01u) ek_m01++; if (m & 0x08u) ek_m08++; if (m & 0x10u) ek_m10++;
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
#define HW_ON 1
static volatile uint32_t bars_n = 0;   /* B1527 */
#define HW_OUT ((DEV_V / DSQ_DIV) * DSQ_NUM / DSQ_DEN)
static volatile uint32_t hw_ctx, hw_orig[4], hw_have, hw_set, hw_rest, hw_bad, hw_now[4];
static void hist_win_tick(int want)
{
    if (!lvfix_on) want = 0;   /* LVFIX3 */
    if (!HW_ON) return;
    uint32_t c = MEM(0x2D30Cu);
    if (c < 0x1000u || c > 0x20000000u) { hw_bad++; return; }
    hw_ctx = c;
    volatile uint32_t *w = (volatile uint32_t *)(c + 0xA0u);
    uint32_t nw[4] = { 0u, 0u, 720u, HW_OUT - 1u };
    int ours = (w[0] == nw[0] && w[1] == nw[1] && w[2] == nw[2] && w[3] == nw[3]);
    if (want) {
        if (!ours) {
            if (w[2] != 0x2D0u || w[3] > 480u) { hw_bad++; }
            else {
                for (int i = 0; i < 4; i++) hw_orig[i] = w[i];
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
    if (lvfix_blocked) return 0;
    if (DSQ_DISP) return dsq_filter(ctx);   /* B1522 */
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
static const uint32_t adsc_reg[ADSC_N] = {
    0xC0F04A00u, 0xC0F04A04u, 0xC0F04A08u, 0xC0F04A0Cu,
    0xC0F04A10u, 0xC0F04A14u, 0xC0F04A18u, 0xC0F04A28u };
static volatile uint32_t adsc_b4[ADSC_N], adsc_pre[ADSC_N], adsc_post[ADSC_N];
static volatile uint32_t adsc_b4_n = 0, adsc_n = 0;
/* B1398 — i1/i2 KOLEM zapisu (B1397 je mel az po zamrzu ⇒ kauzalita neznama) */
#define TSEL_N 6
static volatile uint32_t tsel_i1[TSEL_N], tsel_i2[TSEL_N], tsel_ms[TSEL_N];
static volatile uint32_t tsel_n = 0;

/* vrati 1, kdyz je buffer prokazatelne velky (obe cleny ringu substituovane) */
static inline int hdsz_buffer_ready(void)
{
    return (VSZ_ON && vsz_sub[0] && vsz_sub[1]);
}


static void vbuf_hook_b(uint32_t *regs, uint32_t *stack, uint32_t pc)
{
    uint32_t base = regs[2], size = regs[5];
    vb_hits++;
    if (VBR_ON && vbr_ok && size == 0x4A2000u) {
        for (int k = 0; k < 3; k++) {
            if (base != vbr_from[k]) continue;
            regs[2] = vbr_to[k];
            regs[5] = VBR_ONE;
            vbr_sub[k]++;
            vbr_last = (uint32_t)get_ms_clock();
            base = regs[2]; size = regs[5];      /* at to sedi i v zaznamu nize */
            break;
        }
    }
    /* B1394 — JEDINA PROMENNA: `size`. `regs[2]` (base) se NESAHA.
     * Hook sedi na `0xFF166170: str r2,[r0]`; `str r5,[r1]` je AZ DALSI
     * instrukce, takze zmena `regs[5]` se do vystupni velikosti promitne. */
    if (VSZ_ON && size == VSZ_NAT) {
        for (int k = 0; k < 2; k++) {
            if (base != vsz_from[k]) continue;
            regs[5] = VSZ_NEW;
            size    = VSZ_NEW;                 /* at to sedi i v zaznamu nize */
            vsz_sub[k]++;
            if (!vsz_t0) vsz_t0 = (uint32_t)get_ms_clock();
            vsz_tl = (uint32_t)get_ms_clock();
            break;
        }
        if (base == 0x4F2A2000u) vsz_skip_e++;   /* sel 0xe — zamerne PONECHANO */
    }
    for (uint32_t i = 0; i < vb_n; i++)
        if (vb_base[i] == base && vb_size[i] == size) { vb_cnt[i]++; return; }
    if (vb_n < VBUF_N) {
        vb_base[vb_n] = base; vb_size[vb_n] = size; vb_cnt[vb_n] = 1;
        vb_r12[vb_n]  = regs[12];
        vb_lr[vb_n]   = regs[14];
        vb_n++;
    }
}

/* ══ B1359 — DRUHY PASIVNI HOOK: spolecny tail `0xFF16610C` ═══════════════
 * Hook na `0xFF166170` vidi jen vetev case `0xd`/`0xe`. Vsechny ostatni case
 * konci v `0xFF16610C: str r0,[r1]` (r0 = size, base uz ulozil vlastni case).
 * Zaznamem odtud dostaneme **kompletni obsazenost obou poolu**
 * (`0x4AE00000` a `0x50000000`) = jediny podklad, na kterem se da vybrat
 * tri volne oblasti po `0x87F780` bez hadani.
 * ⚠️ Selektor = index tabulky + 7 (`sub r6,r3,#7`) — moje drivejsi cisla
 *   case byla o 7 nizsi. ⇒ [[project_B1358_dva_pooly_potvrzeno_2026_09_02]] */
#define VBT_ADDR   0xFF16610Cu
#define VBT_ORIG   0xE5810000u        /* str r0,[r1] — cteno z ROM */
#define VBT_N      16
static int vbt_ret = -1;
static volatile uint32_t vbt_n = 0, vbt_hits = 0;
static volatile uint32_t vbt_base[VBT_N], vbt_size[VBT_N], vbt_cnt[VBT_N], vbt_sel[VBT_N];

/* ═══ B1470 — PRESTEHOVANI L0 SSLT PYRAMIDY (sel 7) ══════════════════════════
 * B1468: pyramida musi mit plnou vysku (38134 = L0 + 3 ⇒ develop = L0), ale buffer
 * L0 je 0x500000 (1280 ř. × 0x1000) a pri 2352 ř. potrebuje 0x930000 ⇒ sada A
 * pretika do sel f + capture RAW 0x4D31A000 = kreslena textura.
 * MEMNAVI getter FUN_00166080, case 7: 0xFF1660F4 add r2,ip,#0x2000000 ;
 * 0xFF1660F8 str r2,[r0] (HOOK: regs[2] = nova base) ; mov r0,#0x500000 ;
 * spolecny tail 0xFF16610C str r0,[r1] (VBT hook: r6==0 ⇒ sel 7 ⇒ size).
 * Cil: mezera, do ktere v 1x3 za 35 s nic nepsalo (B1469 kanarek, useky 1-7). */
#define PYR_MV_ON   0   /* B1473: vypnuto, nahrazeno pya_* */
#define PYR_ADDR    0xFF1660F8u
#define PYR_ORIG    0xE5802000u      /* str r2,[r0] — z ROM1.BIN */
#define PYR_A_OLD   0x4CE00000u
#define PYR_A_NEW   0x50700000u
#define PYR_B_OLD   0x52000000u
#define PYR_B_NEW   0x51040000u
#define PYR_NEWSZ   0x930000u        /* 2352 ř. × 0x1000 */
static int pyr_ret = -1;
static volatile uint32_t pyr_hits = 0, pyr_subA = 0, pyr_subB = 0, pyr_szsub = 0, pyr_last = 0;
static inline int pyr_gate(void)
{
    /* B1471: BEZ hradla na 6804/armovani. B1470: getter vratil i STARE base
     * (A 30x, B 33x) — dotazy pri initu prisly driv, nez 6804 = 1x3 ⇒ zapis a cteni
     * L0 sly do ruznych mist. Nova oblast je vetsi a volna (kanarek B1469) ⇒
     * presun je bezpecny v kazdem rezimu a vsichni dostanou TUTEZ adresu. */
    return PYR_MV_ON;
}
static void pyr_hook(uint32_t *regs, uint32_t *stack, uint32_t pc)
{
    (void)stack; (void)pc;
    pyr_hits++; pyr_last = regs[2];
    if (!pyr_gate()) return;
    /* B1472: jen sada B (cil uvnitr poolu B 0x50000000..0x55200000; A ceka na kanarka) */
    if (regs[2] == PYR_B_OLD) { regs[2] = PYR_B_NEW; pyr_subB++; }
}

/* B1472 — ZAPISOVA STRANA (Ghidra agent + overeno disasm): AllocateWrite FUN_00165E30,
 * case 7: 0xFF165EA8 add r3,ip,#0x2000000 ; 0xFF165EAC str r3,[r0] (HOOK: regs[3]) ;
 * B1470/B1471 menily jen GetRead ⇒ SSLT psalo na staru, Susan (NR v developu) cetla
 * novou nezapsanou oblast ⇒ jasove pruhy. */
#define PYW_ADDR  0xFF165EACu
#define PYW_ORIG  0xE5803000u       /* str r3,[r0] */
static int pyw_ret = -1;
static volatile uint32_t pyw_hits = 0, pyw_subB = 0, pyw_last = 0;
static void pyw_hook(uint32_t *regs, uint32_t *stack, uint32_t pc)
{
    (void)stack; (void)pc;
    pyw_hits++; pyw_last = regs[3];
    if (!pyr_gate()) return;
    if (regs[3] == PYR_B_OLD) { regs[3] = PYR_B_NEW; pyw_subB++; }
}

/* ═══ B1473 — CELA PYRAMIDA (L0..L4) OBOU SAD DO VOLNE PAMETI, cteni i zapis ═══
 * Hook na `cmp rX,#17` v obou MEMNAVI funkcich (GetRead FUN_00166080 @0xFF16609C,
 * AllocateWrite FUN_00165E30 @0xFF165E4C): tam uz je ip = index sady (ldrsb),
 * r0 = &base, r1 = &size, r3 = sel. Pro sel 7..0xb zapiseme vlastni base/size
 * a r0/r1 presmerujeme na odkladni promenne ⇒ Canonuv case zapise tam, tail
 * (prepnuti sady, citac) probehne normalne. Cile uvnitr poolu sady
 * (mnavGetMemoryNo: [pool, pool+0x5200000)), overene kanarkem B1469/B1472. */
#define PYA_ON    1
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
#define DEVA_MV   1
#define DEVA_BASE 0x4C580000u      /* volna oblast poolu A (kanarek GAP 0x4C580000..0x4CE00000) */
#define DEVA_SIZE 0x880000u        /* >= (2266+1) x 3808 = 0x83B9A0 */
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
#define PYA_SRM 0
static uint32_t pya_A_dyn[5], pya_B_dyn[5];
static volatile uint32_t pya_srm_ok = 0, pya_srm_got = 0, pya_srm_chunks = 0;
static struct memSuite *pya_suite = 0;
static void pya_alloc(void)
{
    struct memSuite *su = srm_malloc_suite(0);
    if (!su) return;
    uint32_t *tabs[2] = { pya_A_dyn, pya_B_dyn };
    int set = 0, lvl = 0;
    struct memChunk *c = GetFirstChunkFromSuite(su);
    while (c && set < 2) {
        uint32_t ca = (uint32_t)GetMemoryAddressOfMemoryChunk(c) & ~0x40000000u;
        uint32_t cs = (uint32_t)GetSizeOfMemoryChunk(c);
        uint32_t cur = (ca + 0xFFFFu) & ~0xFFFFu, end = ca + cs;
        pya_srm_chunks++; pya_srm_got += cs;
        while (set < 2) {
            uint32_t need = (pya_sz[lvl] + 0xFFFFu) & ~0xFFFFu;
            if (cur + need > end) break;
            tabs[set][lvl] = cur | 0x40000000u;
            cur += need;
            if (++lvl == 5) { lvl = 0; set++; }
        }
        c = GetNextMemoryChunk(su, c);
    }
    if (set == 2) { pya_suite = su; pya_srm_ok = 1; }
    else srm_free_suite(su);
}
static int pya_gr_ret = -1, pya_aw_ret = -1;
static volatile uint32_t pya_gr_n = 0, pya_aw_n = 0, pya_skip = 0, pya_pool_last = 0;
static void pya_apply(uint32_t *regs, volatile uint32_t *cnt)
{
    if (!lvfix_on) return;   /* LVFIX3 prepinac */
    uint32_t sel = regs[3];
    if (!PYA_ON) return;
    /* B1519: sel 0xD obou sad */
    /* B1517 — DEVELOP BUFFER A (sel 0xD, pool A 0x4EE00000) PRETEKAL do sel 0xE @0x4F2A2000 (TA10/JPEG):
     * nativne 1274 r. konci presne na 0x4F2A2000; s 2266 r. zapisujeme do JPEG pameti a JPEG do nas
     * ⇒ ruzovy pas LCD r. 256–303 (dev r. ~1274–1480) jen v bufferech z A (B1516: 2 ze 4 display bufferu)
     * + pady hJpegMemSuite/IsSuiteSignature, ERR70 pri REC. ⇒ A do volne oblasti poolu A (kanarek GAP). */
    if (DEVA_MV && sel == 0xDu && regs[0] && regs[1]) {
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
    uint32_t r[13];
    r[0] = regs[0]; r[1] = regs[1]; r[3] = sel;
    r[2] = *(volatile uint32_t *)regs[2];          /* = ldr r2,[r2] */
    r[12] = (uint32_t)(int32_t)*(volatile int8_t *)(r[2] + (sel << 1) + 0x49u);   /* = ldrsb r12,[r4,#0x49] */
    pya_apply(r, &pya_aw_n);
    regs[0] = r[0]; regs[1] = r[1];
}

static void vbuf_tail_hook_b(uint32_t *regs, uint32_t *stack, uint32_t pc)
{
    /* B1470: sel 7 (r6 == 0) a prave presunuta base ⇒ velikost 0x500000 -> 0x930000 */
    if (regs[6] == 0u && regs[0] == 0x500000u && pyr_gate()
        && regs[2] == PYR_B_NEW) { regs[0] = PYR_NEWSZ; pyr_szsub++; }
    uint32_t base = regs[2], size = regs[0];
    vbt_hits++;
    for (uint32_t i = 0; i < vbt_n; i++)
        if (vbt_base[i] == base && vbt_size[i] == size) { vbt_cnt[i]++; return; }
    if (vbt_n < VBT_N) {
        vbt_base[vbt_n] = base; vbt_size[vbt_n] = size;
        vbt_sel[vbt_n]  = regs[14];
        vbt_cnt[vbt_n]  = 1; vbt_n++;
    }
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
        if (H4_ON && pset_armed && init_gate() && regs[1] == H4_NAT) { regs[1] = H4_NEW; h4_esub++; }
        return;
    case 0xC0F0713Cu:                                           /* B1515 */
        h3_seen++; h3_last = regs[1];
        if (H3_ON && pset_armed && init_gate() && H3_KEY(regs[1])) { regs[1] = H3_NEW; h3_sub++; }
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
        if (q >= 0) { dset_seen[q]++; if (DSET_ON && init_gate() && DSET_KEY(regs[1])) { regs[1] = DSET_MAP(regs[1]); dset_subn[q]++; } dset_last[q] = regs[1]; }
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
static void e6_sslt_stop(void)   /* engio: C0F42000=0x80000000 (SSLT stop, kazdy snimek) */
{
    if (e2_arm == 1u && !e6_first) { e7_block(1); e6_rewind(); e6_first = 1; return; }                  /* start testu: cisty zacatek */
    if (e6_first && (e3_left || e2_state) && ((MEM(0xC0F26300u) | MEM(0xC0F26400u)) & 1u)) e6_rewind();   /* behem testu: nedobehly ⇒ previnout */
}
static volatile uint32_t e9_cw = 0, e9_last = 0;   /* PLAY9 */
static void e2_hookA(void);
static void e6_sslt_stop(void);
static volatile uint32_t e2_state;
static void engio_hook_b(uint32_t *regs, uint32_t *stack, uint32_t pc)
{
    if (!PL_HW_ON) return;   /* LVFIX3 prepinac; PL87: prehravac v nativu jen radky prehravace nize */
    /* PLAY2d: E2 spoustec = SSLT_DRV_Start ff344f84 → ff507ad4: prvni _EngDrvOut C0F42000=1 (start SSLT, kazdy snimek, pred tail startem
     * EDMAC 0x13/0x14). ROM hook 0xFF344FD0 (PLAY2c) mel kick 0 pri ret 0 ⇒ ROM patch tam za behu nepusobi; engio hook prokazane bezi. */
    if ((e2_arm || e3_left || e3_route) && ((regs[0] & 0xFFFFF000u) == 0xC0F38000u || (regs[0] & 0xFFFFF000u) == 0xC0F08000u || (regs[0] & 0xFFFFF000u) == 0xC0F05000u || E14_REG(regs[0]))) { uint32_t v = regs[1], nv = e12_map(regs[0], v); if (nv != v) regs[1] = nv; e12_note(regs[0], v, nv, 1); }   /* PLAY12 */
    if ((regs[0] == 0xC0F08214u || regs[0] == 0xC0F08DB0u) && (e2_arm || e3_left || e2_state)) { e9_cw++; e9_last = regs[0] << 12 | (regs[1] & 0xFFFu); }   /* PLAY9: prepisuje Canon? */
    if (regs[0] == 0xC0F42000u && regs[1] == 0x80000000u && (e2_arm || e3_left || e2_state)) e6_sslt_stop();   /* PLAY6 */
    if (regs[0] == 0xC0F380F0u && regs[1] == 0u && e2_arm == 1u) e2_hookA();              /* PLAY3e: pred latchem */
    if (regs[0] == 0xC0F42000u && regs[1] == 1u && e2_arm == 1u && !e6_first) e7_block(0);   /* PLAY7: nativ start */
    if (regs[0] == 0xC0F42000u && regs[1] == 1u) { uint32_t fr[16]; fr[4] = 0x0002D324u; e2_hook(fr, stack, pc); }
    if (!lvfix_on) return;   /* PL87: v nativu (pl_nat) zadne substituce FIRE */
    /* MOD68: za REC engio NIC nesubstituuje (MOD63/64: h3/h4/p84/x4/pset/dset pres engio = 0), ale mezi listem 40452fa8 a START
     * je ~80 _EngDrvOut do C0F37/08/38/42 ⇒ predfiltr + 3× init_gate + pset/dset hledani ≈ +130 us okna STOP→START (agent 28.09.).
     * RECORDING mlv_lite nastavi PO startovni a smaze PRED koncovou reinit LV ⇒ tam hook pracuje normalne. */
    if (RECORDING) return;
    if (FAST_HOOKS) { engio_fast(regs); return; }
    engio_calls++;
    if (H3_ON && regs[0] == 0xC0F0713Cu) {                          /* B1491 */
        h3_seen++; h3_last = regs[1];
        if (pset_armed && init_gate() && H3_KEY(regs[1])) { regs[1] = H3_NEW; h3_sub++; }
    }
    if (H4_ON && regs[0] == 0xC0F07150u) {                          /* B1484 */
        h4_eseen++; h4_last = regs[1];
        if (pset_armed && init_gate() && regs[1] == H4_NAT) { regs[1] = H4_NEW; h4_esub++; }
    }
    /* B1356 — substituce driv nez cokoli jineho; hradlo = 1x3 + podpis nativu */
    if (BIN_ON) {
        for (int i = 0; i < 3; i++) {
            if (regs[0] != bin_reg[i]) continue;
            bin_seen[i]++;
            if (regs[1] == bin_nat[i]
                && IS13V((uint32_t)shamem_read(0xC0F06804u))) {
                bin_pre[i]  = regs[1];
                regs[1]     = bin_new[i];
                bin_post[i] = regs[1];
                bin_sub[i]++;
                bin_t = (uint32_t)get_ms_clock();
            }
            break;
        }
    }
    /* B1443 — ICU ramec na V=2340, synchronne, s hodnotovym klicem.
     * Klic = NATIVNI 1x3 X1 tvar => pri x5 se nesaha a reassert je zdarma. */
    if (f42w_run) {
        for (int i = 0; i < F42W_N; i++) {
            if (regs[0] != f42w_reg[i]) continue;
            f42w_seen[i]++;
            if (regs[1] == f42w_nat[i]
                && IS13V((uint32_t)shamem_read(0xC0F06804u))) {
                f42w_pre[i]  = regs[1];
                regs[1]      = f42w_new[i];
                f42w_post[i] = regs[1];
                f42w_sub[i]++;
                if (!f42w_t) f42w_t = (uint32_t)get_ms_clock();
                f42w_tlast = (uint32_t)get_ms_clock();
            }
            break;
        }
    }

    uint32_t r = regs[0];

    /* B1223: nejcastejsi misto, ktere mame — sem patri reassert deskriptoru */
    if (hd_nslot) hd_hook_reassert();

    if ((r & 0xFFFF0000u) == 0xC0F30000u) { pvs_fam_eng++; pvs_fam_last_eng = r; }

    /* B1338 — pasivni odposlech geometrickych registru (nic se nemeni) */
    for (int i = 0; i < 9; i++) {
        if (r != ew_reg[i]) continue;
        ew_cnt[i]++;
        {   uint32_t r68 = (uint32_t)shamem_read(0xC0F06804u);
            int k = -1;
            for (int m = 0; m < ew_mc[i]; m++) if (ew_m68[i][m] == r68) { k = m; break; }
            if (k < 0 && ew_mc[i] < EW_M) { k = ew_mc[i]++; ew_m68[i][k] = r68; ew_mn[i][k] = 0; }
            if (k >= 0) {
                ew_mv[i][k] = regs[1];
                ew_mt[i][k] = (uint32_t)get_ms_clock();
                ew_mn[i][k]++;
            }
        }
        break;
    }

    /* ===== B1292 — PREVIEW SADA JAKO OVERRIDE ZA LETU ======================
     * B1291 psal sadu samostatne z `b4_hooku` a **prohral zavod**: v tu chvili
     * byla vetsina registru jeste v x5 tvaru (`pred = 30f048f` = 783x1167)
     * a Canon je pak preprogramoval na nativni X1, cimz nase hodnoty smazal.
     * `po` proto ukazovalo nativ, ne nasich 1300. Obraz navic zamrzl.
     *
     * Bilal to dela jinak a spravne: `engio_write_hook` + `reg_override_func`,
     * tedy **substituce hodnoty v miste, kde ji Canon zapisuje**. Tim se
     * nacasovani resi samo a hodnota nemuze byt prepsana.
     *
     * Hradlo je **podpis nativni X1 hodnoty** (`hi == 1273 + dV`), ne cas ani
     * `lv_dispsize` — oboje dnes opakovane lhalo. Kdyz Canon pise x5 tvar,
     * nesaham na to. */
    if (PVS_ON) {
        for (int i = 0; i < PVS_N; i++) {
            if (r != pvs_tab[i][0]) continue;
            uint32_t exp_hi = PVS_NAT_V + pvs_tab[i][1];
            pvs_seen[i]++;
            if ((regs[1] >> 16) == exp_hi) {          /* nativni X1 podpis */
                pvs_before[i] = regs[1];
                regs[1] = pvs_val(i);
                pvs_after[i] = regs[1];
                pvs_hit[i]++;
                pvs_subs++;
                dg_event(3);
            }
            break;
        }
    }

    /* B1229: redirect EDMAC#24 — SUBSTITUCE v miste zapisu, ne zapis z pollu */
    if (PSET_ON) {
        int k = pset_idx(r);
        if (k >= 0) {
            pset_seen[k]++;
            if (pset_armed && init_gate() && PSET_KEY(regs[1])) {
                regs[1] = PSET_MAP(regs[1]); pset_subn[k]++;
            }
        }
        int q = dset_idx(r);                                /* B1461 */
        if (q >= 0) {
            dset_seen[q]++;
            if (DSET_ON && pset_armed && init_gate() && DSET_KEY(regs[1])) {
                regs[1] = DSET_MAP(regs[1]); dset_subn[q]++;
            }
            dset_last[q] = regs[1];
        }
    }
    if (r == 0xC0F26808u) {
        e24_a_seen++;
        /* B1234 OPRAVA: `E24_REDIR_ADDR` v B1233 zahradil jen `SetEDmac` cestu,
         * tuhle NE — proto `26808` porad koncilo na `188F800` (`sub=1851`)
         * a **pink tint zustal**. Redirect adresy je vypnuty na OBOU cestach. */
        if (E24_ON && E24_REDIR_ADDR && decl_gate() && HIVT_KEY(regs[1])) {
            regs[1] = HIVT_NEW(regs[1]); e24_a_sub++;
        }
    }
    if (r == 0xC0F26810u) {
        e24_s_seen++;
        /* jen horni pulka (pocet radku); spodni bity Canonovy necháváme */
        if (E24_ON && decl_gate() && e24_a_sub) {
            uint32_t v = hiv_v();   /* B1487 */
            if (v && (regs[1] >> 16) != v) {
                regs[1] = (v << 16) | (regs[1] & 0xFFFFu);
                e24_s_sub++;
            }
        }
    }

    /* ===== R011 — KDO OBNOVUJE TROJICI? =====================================
     * `C0F37A70` a `C0F37B8C` se v ROM vyskytuji VYHRADNE v pair-listech; do kodu
     * se nedostanou. Odkaz na list `0xFF95BCD0` je v ROM jen JEDEN (tabulka
     * 0xFFA22E9C) a na tu tabulku neukazuje nic — ani bajtovy sken, ani Ghidra
     * xref. ⇒ adresuje se pocitane (baze+index), staticka analyza sem nedosahne.
     *
     * Otazka se tim obraci na behovou: chodi obnova pres SINGLE-write cestu
     * (`_EngDrvOut`, tenhle hook), nebo pres pair-list (`0xFF290F98`, kam sahat
     * nesmime kvuli kolizi s crop_rec)?
     * Kdyz `p37_seen > 0`, mame ji v ruce a muzeme substituovat primo tady —
     * bez souboje, protoze bychom psali PRESNE v okamziku, kdy pise Canon.
     * `p37_ca` zachyti volajiciho => rovnou vime, ktera funkce to je. */
    /* R028: nejdriv catch-all na celou rodinu — at „nula" znamena „nikdo",
     * a ne „nikdo z te trojice, kterou jsme si vybrali". */
    if ((r & 0xFFFFF000u) == 0xC0F37000u) {
        f37_n++;
        f37_reg = r;
        f37_val = regs[1];
        f37_ca  = (uint32_t)PATCH_HOOK_CALLER();
    }

    /* ══ R041: POSLEDNI NEPOKRYTA CESTA — jednoregistrovy zapis do C0F115xx ══
     * R040 dokazal, ze pres pair-list (`L15`) ani blokovy zapis (`I15`) nikdo
     * na C0F115xx nesahne — pri 12138 + 7721 volanich, vcetne bounce.
     * Zbyva tahle treti cesta, kterou jsme nikdy nefiltrovali. Az bude i tady
     * nula, je dokazano, ze C0F11548 se nastavuje PRED nactenim modulu. */
    if ((r & 0xFFFFFF00u) == 0xC0F04A00u)
        a0x_note(r, regs[1], (uint32_t)PATCH_HOOK_CALLER(), 1);

    /* R059: TimerB — perioda snimku. R058 psal z pollu a `crop_rec` to pokazde
     * vratil (`rev=4`), takze se test propustnosti vubec neprovedl. Tohle je
     * potreti tentyz vzorec ⇒ substituujeme V OKAMZIKU ZAPISU, klicovano hodnotou.
     * Na `0xFF290F98` se NESAHA (kolize s crop_rec shodi 1x3 preset, R006/R007). */
    if (fx_nat && r == 0xC0F06014u && regs[1] == fx_nat) {
        regs[1] = fx_tgt; fx_sub++;
    }

    /* ══ R054: SUBSTITUCE PRESNE TAM, KDE PISE CANON ════════════════════════
     * R053 zmeril, ze VSECH 50 zapisu do `C0F04A0x` jde touhle jedinou cestou
     * (jednoregistrovy `_EngDrvOut`, `src=1`) — zadny blok, zadny pair-list.
     * ⇒ Nemusime nic prepisovat za behu ani hledat strukturu; staci podstrcit
     *   hodnotu v okamziku, kdy ji pise Canon, a stop/start kolem toho udela on.
     *   Je to tentyz princip, ktery zabral u te2 cache v R044.
     * Klicuje se REGISTREM a HODNOTOU, ne offsetem ani casem. */
/* ══ B1368 — DRUHY BUFFER: develop-OUT (HD) ════════════════════════════════
 * B1367 ma **celou geometrii koherentni, vytrvalou a numericky spravnou**
 * (`11394=923076f`, `1155C=923076f`, `+0x164=2340`, `1A00C=4f9076f`,
 * `vraceno=0` u obou) a LCD presto nic ⇒ zvetsili jsme jen **YUV preview**
 * buffer (`FUN_00166080` case 0xd/0xe), ale `C0F11394` je **develop-OUT SIZE**
 * a develop pise do JINEHO bufferu (`C0F04A08`/`hdadr`).
 * ⇒ [[project_B1367_GEOMETRIE_SEDI_vada_je_v_poslednim_stupni_2026_09_02]]
 *
 * Cil: **`0x4EE00000`** — presne to misto, ktere nam **uvolnil vlastni presun**
 * nahledoveho ringu do `sel 0xc`. Puvodni `0xd`+`0xe` = `0x4EE00000..0x4F744000`
 * = 0x944000, a `HD_NEED = 2340*3808 = 0x87F780` se tam vejde
 * (konec `0x4F67F780`). Je to **Canonuv obrazovy rozsah**, o kterem B1364
 * dolozil, ze do nej DMA pise — na rozdil od `srm` (B1363, mrtve).
 *
 * ⚠️ B1246 timhle smerem skoncil **tvrdym hangem** — ale sel do **`shoot`**
 * pameti (`via=3`). Tady se nic nealokuje, jde se na uvolnenou adresu.
 * Riziko zustava; proto je substituce **hradlovana na 1x3**, aby se
 * 3x3 a x5 vubec nedotkla. */
#define HDB2_ON   0   /* B1371: VYP — `C0F04A08` neni per-snimkova cesta (B1369) a dela sedy noise */
#define HDB2_ADDR 0x4EE00000u
    /* 🐛 B1368: pouzil jsem `hd_addr`, jenze tu promennou plni i `hd_probe()`
     * z `srm` — v logu vyslo `hd_addr=4801000`, tedy presne ta oblast, o ktere
     * B1363 dolozil, ze do ni obrazovy DMA **nepise**. Hypoteza se tim vubec
     * netestovala. ⇒ B1369 pouziva **`HDB2_ADDR` primo**, zadnou sdilenou promennou.
     * A `C0F04A10` mel hradlo `== 0x04FA0EE0`, ktere nesedlo (`sub=0`)
     * ⇒ nejdriv se nativni hodnota jen ZAZNAMENA, nesubstituuje.
     * Nativni `C0F04A08` v 1x3 bylo `0x006A3000` (`pred=6a3000`). */
    if (HDB2_ON && IS13V((uint32_t)shamem_read(0xC0F06804u))) {
        if (r == 0xC0F04A08u && regs[1] != HDB2_ADDR) {
            hdb2_pre = regs[1];
            regs[1] = HDB2_ADDR; a08_sub++;
        } else if (r == 0xC0F04A10u) {
            hdb2_a10 = regs[1];        /* B1369: zatim JEN zaznam */
            a10_seen++;
        }
    } else if (hd_addr && te2_n) {
        if (r == 0xC0F04A08u && regs[1] != hd_addr) {
            regs[1] = hd_addr; a08_sub++;
        } else if (r == 0xC0F04A10u && regs[1] == 0x04FA0EE0u) {
            regs[1] = 0x09240EE0u; a10_sub++;
        }
    }

    if ((r & 0xFFFFFF00u) == 0xC0F11500u) {
        uint32_t j = s15_n % S15_RING;
        s15_reg[j] = r;
        s15_val[j] = regs[1];
        s15_ca[j]  = (uint32_t)PATCH_HOOK_CALLER();
        s15_ms[j]  = (uint32_t)get_ms_clock();
        s15_n++;
    }

    if (r == 0xC0F37A70u || r == 0xC0F37AD0u || r == 0xC0F37B8Cu) {
        p37_seen++;
        p37_last = regs[1];
        p37_ca   = (uint32_t)PATCH_HOOK_CALLER();
    }

    /* ═══ B1234 — OKNO NAHLEDU `C0F38024` MUSI RUST S PRODUCENTEM ══════════
     * B1233: `08184` poprve dosedlo (`961` = 2401) a `26810` = `0x0961_0010`,
     * **ale `38024` zustalo `0x0525_0207`** (hi = 1317). Producent tedy hlasi
     * 2401 radku do okna deklarovaneho na 1317 ⇒ **tearing v zive casti**,
     * presne jak to user popsal.
     *
     * Bilal ma na 700D formuli `C0F38024 = ((RAW_V-1)<<16) + RAW_H - 0x11`.
     * Na 5D3 **NESEDI** (nativne `hi = 1317 = RAW_V-3`, `lo = 519`, kdezto
     * `RAW_H - 0x11 = 266`) ⇒ formuli NEKOPIRUJEME.
     * Misto toho se drzi **vztah, ktery na 5D3 plati nativne**: `38024.hi`
     * == `08184` (obe nativne 1317). Zvedame proto jen horni pulku na tutez
     * hodnotu jako `08184`; **spodni pulku nechavame Canonovu**. */
    if (r == 0xC0F11394u) g94_seen++;
    if (r == 0xC0F1A00Cu) ga0_seen++;

    /* B1235: preview geometrie — klicovana HODNOTOU, ne adresou */
    if (GEO_ON && (regs[1] == GEO_NAT || regs[1] == GEO_NAT2)) {
        geo_seen++;
        if (decl_gate() && te2_n) { regs[1] = GEO_TGT; geo_note(r); }
    }

    if (r == 0xC0F38024u) {
        w24_seen++;
        if (PROD_ON && decl_gate() && e24_s_sub) {
            uint32_t v = pset_armed ? stair_cur : prod_v();   /* B1458: schodiste */
            if (v && (regs[1] >> 16) != v) {
                regs[1] = (v << 16) | (regs[1] & 0xFFFFu); w24_sub++;
            }
        }
    }

    if (r == 0xC0F08184u) {
        prod_seen++;
        prod_nat = regs[1];
        /* B1229: Bilalova navratova substituce. ⚠️ AZ KDYZ UZ PLATI REDIRECT
         * („required BEFORE increasing 0xC0F08184, otherwise RAW would be
         * corrupted") — proto hradlo na `e24_a_sub && e24_s_sub`. */
        if (PROD_ON) {
            p84_seen++;
            /* B1232 OPRAVA: adresa na 5D3 jde pres `SetEDmac`, ne engio,
             * takze hradlo muselo cist `e24_sed_sub`. B1229-B1231 proto
             * `08184` nikdy nepustily (`sub=0`), ackoli redirect DRZEL. */
            /* B1499: B1498/B1494 — 08184 pri 1. initu zustalo 525: list sub=1, ale Canon ho zapise
             * znovu PRES ENGIO driv, nez 6804 hlasi 1x3 (init_gate=0). Okno 1 s po 1x3 listu. */
            int w13 = pset_armed && l13_ms && ((uint32_t)get_ms_clock() - l13_ms < 1000u) && regs[1] == 0x525u;
            if ((decl_gate() || (pset_armed && init_gate()) || w13) && (e24_s_sub || pset_armed)) {   /* B1233 / B1459 / B1464 */
                uint32_t v = pset_armed ? stair_cur : prod_v();   /* B1458: schodiste */
                if (v && regs[1] != v) { regs[1] = v; p84_val = v; p84_sub++; if (w13 && !init_gate()) p84_late++; }
            }
            return;
        }
        if (!PROD_END) return;
        if (!IS13V((uint32_t)shamem_read(0xC0F06804u))) return;   /* R006: zivy readout */
        if (lv_dispsize != 1) return;
        regs[1] = PROD_END;
        prod_subs++;
        return;
    }

    if (r != 0xC0F383D4u && r != 0xC0F383DCu) return;
    pan_seen++;
    if (r == 0xC0F383D4u) pan_nat_d4 = regs[1]; else pan_nat_dc = regs[1];

    if (!PAN_DOWN) return;
    /* R006 — hradlo na ZIVY readout, ne na polozku menu. R005 s menu-hradlem
     * posunul okno ve 3x3 (cely beh 6804=528011b) = zmereny nesmysl. */
    if (!IS13V((uint32_t)shamem_read(0xC0F06804u))) return;
    if (lv_dispsize != 1) return;

    uint32_t y = (regs[1] >> 16) + PAN_DOWN;
    regs[1] = (y << 16) | (regs[1] & 0xFFFFu);
    pan_subs++;
}

/* ===== B-VETEV, KROK 1 — PASIVNI RECON IPC PAYLOADU ========================
 * Cil vetve B (user 2026-08-27): otevrit zmensovaci stupen = EEKO quad, ktery je
 * v X1 zavreny hradlem `g_config[1]`. Hradlo je overene SYROVYM disasmem:
 *     1e151da  ldr r0,[r4,#4]     <- r4 = g_config (0x01E81A80)
 * a `g_config` je prosta kopie IPC payloadu (0x1F0 B), kterou `fn15178` memcpy-uje
 * jako PRVNI instrukci. ⇒ patchovat lze jen payload U ZDROJE.
 *
 * Zdroj je `FUN_00510FB8` — dekompilace potvrzuje: alokuje 0x1F0 pod jmenem
 * `__PathDrvWrap_EekoSsrawToYuvLvPath` a dela `memcpy(alloc, param_1, 0x1F0)`.
 *
 * ⚠️ PROC RECON A NE ROVNOU PATCH:
 * Pamet tvrdi „`b4_hook` v X1 NEVYSTRELI NIKDY" (4 pruchody, vsechny ds=5/10,
 * vsechny s x5 geometrii 1152x768). To si ale ODPORUJE s dnesnim cistym baseline:
 * v X1 je `C0F11394 = 4f9076f` = 1274x1904, tedy X1 geometrie — a tu EEKO pocita
 * z `g_config`. Kdyby zadny X1 payload neprisel, muselo by tam byt 768.
 * ⇒ Stare mereni je nejspis neuplne (modul nacteny az po setupu?). Tohle kolo to
 * rozhodne: hook od nacteni modulu, ZADNE hradlo, ZADNY zapis, jen zaznam.
 * ========================================================================== */
#define B4_HOOK_ADDR  0xFF510FB8
#define B4_HOOK_ORIG  0xE92D4070        /* stmdb sp!,{r4,r5,r6,lr} */
#define B4_RING       6

static volatile int      b4_ret  = -1;
static volatile uint32_t b4_hits = 0;
static uint32_t b4_ds[B4_RING], b4_g0[B4_RING], b4_g1[B4_RING];
static uint32_t b4_h[B4_RING], b4_v[B4_RING], b4_r6804[B4_RING];

/* ===== B-VETEV, KROK 2 — OTEVRIT HRADLO QUADU ==============================
 * Recon (beh `pt027180626`) rozhodl spor a vyvratil stary verdikt:
 *     B4[0] ds=1 6804=56601eb g0=5 g1=0 H=1152 V=768    <- x5 payload
 *     B4[1] ds=1 6804=962011b g0=1 g1=1 H=1904 V=1274   <- X1 1x3 payload PRICHAZI
 * ⇒ „b4_hook v X1 nevystreli nikdy" NEPLATI. Payload s X1 geometrii chodi
 * a nese hradlo `p[1] = 1` primo v sobe.
 * Taky je videt, PROC se stare mereni zmylilo: `B4[0]` ma `ds=1`, ale nese x5
 * payload — `lv_dispsize` v tu chvili LZE. Spolehlivy klic je `g0` + zivy `6804`.
 *
 * Paka: `p[1] = 0` = otevrit EEKO quad, tedy jediny stupen, ktery na 5D3
 * prokazatelne svisle zmensuje (v x5 dela 1380 -> 768).
 * Klic: `p[0] == 1` (X1 entry) A zivy `6804 == 0x0962011B` (1x3) — obe z TEHOZ
 * okamziku, jedno z patchovaneho objektu, druhe z HW.
 * JEDNA PAKA: pan i producent jsou vypnute, at je videt jen tenhle ucinek.
 * ========================================================================== */
#define GATE_OPEN 0                      /* VYPNUTO: g1=0 samotne je mrtve (11548 -> bypass) */

/* ===== R017 — ZDROJ CISLA 1274 =============================================
 * Otazka „kdo omezuje develop-OUT na 1274" ma odpoved: NIKDO ho neomezuje,
 * ICU to cislo posle. Dve nezavisle nohy:
 *   ROM  (26.8.): `C0F11394` se v celem firmwaru pise na JEDINEM miste — EEKO
 *                 setter 0x01E07488, hodnota z `r4[0x18]`, bez hradla.
 *   MERENI (dnes): zachyceny X1 payload nese `V = 1274` PRIMO:
 *                 `B4[1] g0=1 g1=1 H=1904 V=1274`
 * `g_config` je prosta kopie payloadu, `fn15178` pocita `outV = pomer x g[+0x164]`,
 * a pomer je v X1 `1/1` ⇒ 1274 projde beze zmeny az do registru.
 * Uplne stejny mechanismus jako v x5, kde payload nese `V = 768`.
 *
 * ⚠️ Samotne `g164` se NIKDY netestovalo: 26.8. se menilo vzdy SPOLU s `g1=0`,
 * a dnes vime, ze `g1=0` samo odstavi ICU resizer do bypassu ⇒ ty dva pokusy se
 * navzajem znehodnotily.
 *
 * Tenhle build doplnuje `g164` k jiz drzici rovine 1478 ⇒ POPRVE koherentne:
 *     rovina (SSLT +0x1c = 1440, C0F08184 = 1477)  a  develop-OUT = 1478
 * PREDIKCE: `C0F11394` = 0x05C5076F (1478x1904); `hdsz` ukaze, jestli HD buffer
 * poroste s nim; `chg` ma byt lepsi nez 28 z R011 (tam byl vystup MENSI nez rovina). */
#define G164_VAL 0                    /* payload +0x164, nativne 1274; 0 = vypnuto */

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

/* ══ B1335 — PASIVNI SONDA `VRAM_StartVramPath` ════════════════════════════
 * Linie `g_config` je uzavrena (B1334): pouzitelne hodnoty geometrii nemeni
 * a hodnoty co ji meni nejsou pouzitelne ⇒ [[project_B1334_gconfig_linie_UZAVRENA_2026_09_01]].
 * ERR70 z B1333 vsak ukazal, kde se geometrie displeje opravdu commituje:
 * assert vedl na `FUN_00344968` = `[DVCN] VRAM_ClearVramPath`, a jeji sourozenec
 *   FUN_003444cc @ 0xFF3444CC = VRAM_StartVramPath
 * loguje PRIMO `OUT1 (TFT)` / `OUT2 (NV12)` / `OUT3 (HIST)` a commituje je pres
 * `FUN_00512c14` (14 argumentu). Je to **ARM** (`e92d4ff0 push {r4..lr}`),
 * ma **jedineho** volajiciho (`FUN_00185548 @0xFF185548`) a bezi **pri startu
 * cesty** ⇒ [[project_VRAM_StartVramPath_novy_chokepoint_2026_09_01]].
 *
 * TENHLE BUILD **NIC NEPISE.** Jen zaznamena argumenty, aby se dala porovnat
 * 1x3 a x5 verze a z toho odvodit, ktere pole je ktera velicina. Hadat mapu
 * poli by bylo presne to, co projekt zakazuje — a hook, ktery rovnou zapisuje,
 * uz nas dvakrat stal beh ([[project_B1313_PL_je_jediny_vinik_2026_08_31]]).
 * Z decompile plyne, co ma smysl cist:
 *   r0 = param_1 : [7] [8] [0x9e] [0x9f] [0xa0..0xa4] [0xa7] [0xa8] [0xa9] [0xaa]
 *   r1 = param_2 : [0..11]      (OUT1/OUT2 nesou prave [1][2][3][4][7][8][9])
 *   r2 = param_3 : +0x14 (guard 0xa0000) a +0x39c/39e/3a0/3a2 (dvojice 16b)   */
#define HOOK_VSP     0   /* B1482 LEAN */
#define VSP_ADDR     0xFF3444CCu
#define VSP_ORIG     0xE92D4FF0u       /* push {r4,r5,r6,r7,r8,r9,sl,fp,lr} */
/* 🐛 B1336 — B1335 nabral **jen 3x3**. Hook se totiz nevola pri startu cesty
 * jednou, ale **595x za beh** (per-frame submit bufferu: `param_2[0]` strida
 * `0x4EE00000` / `0x54000000` = tytez ukazatele jako `g_config +0x134/+0x154`)
 * ⇒ prvnich 8 zaznamu bylo hotovo uz v 1161..1453 ms, vsechny s `6804=528011b`.
 * Oprava: **slot na kazdou ODLISNOU hodnotu `6804`** (3x3 / 1x3 / x5 / x10),
 * v nem se drzi POSLEDNI vzorek + pocitadlo. Tim vznikne mode-delta, ktera
 * jedina umoznuje pole pojmenovat.
 * Co uz z B1335 vime (vse 3x3, `param_1 @0x6ae0d8` konstantni):
 *   p1[0xa2] = 0x2d0 = **720**   p1[0xa3] = 0x195 = **405**  <- kandidati na
 *     rozmer vystupniho okna (LCD je 720x480) ⇒ prave tady by se desqueeze
 *     projevil, a `param_2` nese jen ADRESY bufferu, ne rozmery.
 *   guard: p1[0xa8]=0 ⇒ bezi vetev `FUN_00512c14` (14 argumentu).            */
#define VSP_N        6                 /* slotu = ruznych rezimu `6804` */
static int vsp_ret = -1;
static volatile uint32_t vsp_hits = 0;
static volatile int      vsp_n = 0;
static uint32_t vsp_t[VSP_N], vsp_68[VSP_N], vsp_r0[VSP_N], vsp_r1[VSP_N], vsp_r2[VSP_N];
static uint32_t vsp_cnt[VSP_N];
static uint32_t vsp_p1[VSP_N][14], vsp_p2[VSP_N][12], vsp_p3[VSP_N][5];
/* B1337 — uzke okno nestacilo. `FUN_00512c14` je podle stringu
 * `[PathDrvWrap] EekoYuvToVramPath` a je to **IPC zprava do EEKO**: naalokuje
 * 0x54 B, nabalí do ni vsech 14 argumentu (`msg[0..0x14]`) a posle ji.
 *   msg[0..4]  = param_1..5  (adresy, maskovane & 0xbfffffff = uncached)
 *   msg[7..13] = param_8[0..6] = **param_1[0x9e..0xa4]** ⇒ tam sedi `720`/`405`
 *   msg[0xe]   = param_9   msg[0xf] = param_10   msg[0x10] = param_11
 *   msg[0x13]  = param_1[0xa6]   msg[0x14] = param_1[0xa5]
 * ⇒ tohle je stupen, kde EEKO kresli develop-vystup do **LCD okna 720x405**,
 *   tedy presne misto, kde by anamorficky desqueeze mohl vzniknout, aniz by se
 *   sahalo na capture cestu. Chybi zjistit, ktere pole nese ZDROJOVOU geometrii
 *   ⇒ siroky sken `param_1[0x90..0xaf]` a `param_2[0..15]`.                  */
static uint32_t vsp_w1[VSP_N][32], vsp_w2[VSP_N][16];

/* cteni ukazatele, ktery nemusi byt platny — DRAM/ROM rozsah, zarovnani */
static inline int vsp_ok(uint32_t a)
{
    return (a & 3u) == 0u &&
           ((a >= 0x00001000u && a < 0x20000000u) || (a >= 0xFF000000u));
}
static uint32_t vsp_rd(uint32_t base, uint32_t off)
{
    uint32_t a = base + off;
    return vsp_ok(a) ? (uint32_t)MEM(a) : 0xDEADBEEFu;
}

static void vsp_hook_b(uint32_t *regs, uint32_t *stack, uint32_t pc)
{
    (void)stack; (void)pc;
    vsp_hits++;
    uint32_t r68 = (uint32_t)shamem_read(0xC0F06804u);
    int k = -1;
    for (int i = 0; i < vsp_n; i++) if (vsp_68[i] == r68) { k = i; break; }
    if (k < 0) {                       /* novy rezim = novy slot */
        if (vsp_n >= VSP_N) return;
        k = vsp_n; vsp_n = k + 1; vsp_68[k] = r68; vsp_cnt[k] = 0;
    }
    vsp_cnt[k]++;
    uint32_t p1 = regs[0], p2 = regs[1], p3 = regs[2];
    vsp_t[k]  = (uint32_t)get_ms_clock();
    vsp_r0[k] = p1; vsp_r1[k] = p2; vsp_r2[k] = p3;
    {   /* param_1 — indexy presne z decompile */
        static const uint16_t ix[14] = {7,8,0x9e,0x9f,0xa0,0xa1,0xa2,0xa3,0xa4,0xa7,0xa8,0xa9,0xaa,0xa5};
        for (int i = 0; i < 14; i++) vsp_p1[k][i] = vsp_rd(p1, (uint32_t)ix[i] * 4u);
    }
    for (int i = 0; i < 12; i++) vsp_p2[k][i] = vsp_rd(p2, (uint32_t)i * 4u);
    {   static const uint16_t ox[5] = {0x14,0x39c,0x39e,0x3a0,0x3a2};
        for (int i = 0; i < 5; i++) vsp_p3[k][i] = vsp_rd(p3, ox[i]); }
    for (int i = 0; i < 32; i++) vsp_w1[k][i] = vsp_rd(p1, (0x90u + (uint32_t)i) * 4u);
    for (int i = 0; i < 16; i++) vsp_w2[k][i] = vsp_rd(p2, (uint32_t)i * 4u);
    vsp_n = k + 1;
}

#define HOOKS_ON 1   /* B1308: 0 = NEINSTALOVAT ZADNY hook (cisty pozorovatel) */
/* ══ B1309 — BISECT HOOKU ═════════════════════════════════════════════════════
 * B1308 (bez jedineho hooku) dal v 1x3 `DGS zije` **15/15**, vsechny CTYRI buffery
 * rotovaly a `hdadr` se menil 10x az do 22 s — user: „obraz jako asintes_orig".
 * B1307 (tyz kod, jen s hooky, zapisy VYP) dal `ZAMRZLO` 4/4, dva buffery a
 * `hdadr` stojici od 4159 ms. ⇒ **zamrznuti zpusobuji nase HOOKY, ne zapisy.**
 * Bonus: poll bezel 1504 ms misto 4546 ms ⇒ i „poll je 1x za 4–5 s" byl nas vliv.
 * Hlavni podezrely = engio hook: v temze behu **31 623 pruchodu** v horke ceste.
 * B1309 = vsechny hooky KROME nej. */
/* B1309 vysledek: ENGIO vypnuty a nahled ZAMRZL STEJNE (`DGS ZAMRZLO` 5/5,
 * `hdadr` stoji od 4065 ms) ⇒ **engio hook to neni**.
 * B1310 sestupuje ze znameho zamrzleho stavu o jednu promennou: **SED**.
 * Mechanismus, ne tip: `hdadr` = adresa develop vystupu se programuje pres
 * `SetEDmac` (nas SED hook sedi presne tam, „SED: SetEDmac ch10 = HD develop-OUT").
 * „hdadr prestane menit hodnotu" = „develop-OUT EDMAC se prestane pre-armovat"
 * ⇒ hook na SetEDmac je jediny, ktery na tu presnou vec sedi. */
#define HOOK_ENGIO 1   /* B1313 */
#define HOOK_PL    0   /* B1312 */
#define HOOK_SSLT  1
#define HOOK_B4    0   /* B1482 LEAN: pasivni */
#define HOOK_EDO   1   /* B1507: ZAP s rychlou cestou (4 registry s nativnimi radky jdou EngDrvOuts) */
#define HOOK_GEN   0   /* B1357: VYP — `# HOOKHITS gen=0` ve vsech bezech; uvolnuje slot cache-locku pro VBUF */
#define HOOK_ROV   1   /* B1313 */
#define HOOK_SED   1   /* B1313 */
#define HOOK_SEL   0   /* B1357: VYP — `# HOOKHITS sel=0` (ins=0 hits=0); uvolnuje slot pro VBUF */
/* 🐛 B1366: `PV_ON=0` UMLCELO I `PVIN`. Blok `if (PV_ON && ...)` na r. 5358
 * OBALUJE i substituci `+0x15c/+0x164` (r. 5419), takze `# PVIN on=1` tisklo
 * jedna, ale `subs=0` — hodnota 2340 se do payloadu nikdy nedostala.
 * Dukaz z aritmetiky tehoz behu: `outV = +0x164 * 637/1170`, a `1A00C = 2b4076f`
 * = 1904 x **693**; `693 * 1170/637 = 1273` ⇒ na vstupu bylo **nativnich 1274**,
 * ne nasich 2340. ⇒ sada byla neuplna kvuli **memu vlastnimu hradlu**.
 * ⇒ [[feedback_priznak_on_1_neznamena_ze_blok_bezi]] */
#define PV_ON   0   /* B1402: VYP — B1399-1401 se tvarily jako pasivni, ale PV/PVIN zustaly ZAP (zdedeno z B1395/B1367). PVIN pise +0x164=2340 = aktivni nenativni zapis, ktery srazi 11394 na x5 (dump 003 v B1400/B1401: 11394=02ff047f) ⇒ rozbija prechod 3x3->1x3 = ERR70. B1394 (zivy do 1x3) mel PV_ON=0. Bylo: B1395 ZAP. */
/* ══ B1329 — DRUHA PULKA: VSTUPNI V, aby vystup sedl na 1904x1274 ══════════
 * B1328 (`g1=0` samo) ukazal, ze `g1` prepina vstup na **x5 geometrii**
 * (`1A00C`/`1155C` = 1152x768), a user videl na LCD **pruhy** — ne zamrzly
 * snimek. Pruhy = produkovany radek ma jinou delku, nez displej ceka.
 * A pres vsechny behy: `outH = 1904` (B1323) ⇒ nahled ZIL 25 s;
 *                      `outH = 1785` (B1325/B1327) ⇒ mrtvo.
 * ⇒ vystup MUSI sednout na platno displeje **1904 x 1274**. Dopocet:
 *     vstupni H = 1904 * 80/119  = 1280  ⇒ outH = 1280*119/80  = 1904  ✓
 *     vstupni V = 1274 * 120/107 = 1429  ⇒ outV = 1429*107/120 = 1274  ✓
 * a obsah je pritom roztazeny 119/80 : 107/120 = **1,668x** = desqueeze.
 * ⚠️ `+0x188` (KAPACITA) zustava nativni — jeho zvednuti nad 1274 delalo ERR70
 * (B1277..B1281), jediny bezici beh B1278 ho nezvedal. Pise se tedy jen
 * `+0x144` a `+0x164` (to dela `PV_DOV`), `PV_DO188` zustava 0.               */
#define PV_TGT  1429u              /* B1329: vstupni V (bylo V_TGT=1274) */
#define PV_NAT  1274u              /* ROM slot 1 @0xFF93FAA0+0x144 */
#define PV_H    1904u              /* ROM slot 1 @0xFF93FAA0+0x13c */
static volatile uint32_t pv_hits = 0, pv_subs = 0, pv_miss = 0;
static volatile uint32_t pv_t = 0, pv_6804 = 0, pv_ds = 0;
/* B1279 — stav PRESMEROVANI BUFFERU v okamziku substituce.
 * `+0x188` je podle ROM sablony KAPACITA (max radku), ne rozmer: napric osmi
 * sloty je 1274 v peti z nich bez ohledu na jejich V (slot 3: V=852 -> 1274,
 * slot 7: V=1144 -> 1274). ⇒ zvednuti V nad nativ vyzaduje, aby v tu chvili
 * uz existoval VETSI fyzicky buffer. Tohle to zmeri. */
static volatile uint32_t pv_armed = 0, pv_a08 = 0, pv_hdadr = 0, pv_a10 = 0;
/* ===== B1280 (varianta B) — ADRESA BUFFERU V TEZE JEDNORAZOVE ZPRAVE =======
 * B1279 zmeril, ze v okamziku substituce (`t=2150`) bylo `armed=0` a `a08` porad
 * Canonuv `0x0EDFF700` ⇒ konfigurace s 1400 radky dorazila do bufferu na 1274.
 * „Posunout arming" nejde: arming bezi na Canonovych develop-job volanich,
 * kdezto plna konfigurace je JEDNORAZOVA a brzka. Zavod o poradi se vyhrat neda.
 * ⇒ Posilame adresu v TEZE zprave, tak jak to dela Bilal — cely koherentni balik
 * naraz, synchronne, na chokepointu.
 *
 * Pole: `payload+0x134`. Prikaz 2 memcpy-uje cely 0x1F0 blok do `g_configu`,
 * takze `g_config+0x134 = payload+0x134`, a to je prokazane adresa vystupniho
 * bufferu ([[reference_kdo_pise_gconfig_0x134_2026_08_30]]; B1271 overil vzorec
 * `C0F04A08 = adresa − 2×sirka`).
 * ⚠️ V ROM sablone slot 1 je `+0x134 = 0` ⇒ Canon ho plni az za behu. Proto se
 * NATIVNI hodnota v okamziku substituce zaznamenava (`pv_b134n`) — at je videt,
 * jestli pisemem pres neco, nebo doplnujeme nulu. */
#define PVB_ON  0   /* B1281: VYP. B1280 dokazal, ze `+0x134` uz nativne NESE nasi
                     * adresu (`nativ == zapsano == 0x04801000`) ⇒ tenhle zapis
                     * nikdy nic nemenil. Diagnostika zustava, zapis ne. */
static volatile uint32_t pv_b134n = 0, pv_b134w = 0, pv_bufsubs = 0;

/* ===== B1281 — PRODUCENT SYNCHRONNE V TEMZE HOOKU =========================
 * B1280 vyvratil bufferovou hypotezu a odhalil skutecny strop:
 *   `08184` je v logu HEXADECIMALNE — nativnich `0x525` = **1317 radku**.
 *   Develop bere 1274, rozdil 43 = OB/rezie.
 * Z EEKO `fn15178`: `outV = pomer × g_config[0x59]`, `0x59*4 = 0x164`
 *   ⇒ `+0x164` je VSTUP = kolik radku develop OCEKAVA.
 * Zadost o 1400 > 1317 ⇒ develop ceka na radky, ktere nepřijdou, a
 * `TakeSemaphore(hAbortSem, WAIT_ABORT_TIME)` vyprsi. To sedi na tvar assertu
 * (cekani, ne pad do cizi pameti) i na [[project_B1260_nahoru_padne_uz_pri_plus26]].
 *
 * Hodnoty NEJSOU hadane — jsou zmerene v B1278, kde LV zilo:
 *     t=7848  08184=961 (2401)  38024=9610207  1155c=4ef076f
 * Tam ale producent vyjel az v 7,8 s, davno po jednorazove konfiguraci (~2-3 s).
 * Tady jde nahoru SYNCHRONNE, ve stejnem okamziku jako substituce payloadu —
 * tedy drive, nez si EEKO tu zpravu prevezme. Bilaluv chokepoint, cely balik naraz.
 *
 * ⚠️ Producent se NEODVOZUJE z `V_TGT` — je to RAW-strana (2401 radku, ktere
 * podle B1267 v kanalu `C0F04400` opravdu jsou). `V_TGT` musi zustat pod
 * `2401 − 43 = 2358`. */
/* ===== B1282 — PODEZRELY NENI V, JE TO KAPACITA `+0x188` ===================
 * Prehled behu:
 *   B1278  V=1264  `+0x188`=1264  (POD nativnich 1274 ⇒ fakticky nezvysuje) → BEZI
 *   B1277  V=1400  `+0x188`=1400  (NAD 1274)                               → ERR70
 *   B1279  V=1400  `+0x188`=1400  + merení                                 → ERR70
 *   B1280  V=1400  `+0x188`=1400  + adresa bufferu                         → ERR70
 *   B1281  V=1400  `+0x188`=1400  + producent 2401 (dosedl, drzel)         → ERR70
 * ⇒ Jedina vec, ktera odlisuje jediny uspesny beh, je ze tam `+0x188` fakticky
 * NEROSTLO. A B1274 to uz jednou zmeril samostatne: „zapis do `+0x188` dosedl,
 * `hdsz` zustal 1274, a navic to shodilo obraz".
 * ROM to podporuje: `+0x188` je KAPACITA, ne rozmer — napric osmi sloty sablony
 * je 1274 i tam, kde je V uplne jina (slot 3: V=852, slot 7: V=1144).
 * ⇒ Je-li to deklarace proti skutecne alokaci provedene pri stavbe cesty, pak
 * ji zvednutim LZEME a EEKO to odmitne.
 * TEST: V jde na 1400 jen v `+0x144`/`+0x164`; `+0x188` zustava NATIVNI. */
#define PV_DOV    1   /* B1329: ZAP — vstupni V = 1429 do +0x144 a +0x164,
                       * aby outV = 1429*107/120 = 1274 = platno displeje. */
/* ===== B1284 — OTEVRIT SKALOVACI VETEV ====================================
 * `fn15178`:  g_config[1] == 0  -> pomery z tabulky 0x01E4C284 + mode*0x38
 *             g_config[1] != 0  -> asserty vyzaduji 1/1/1/1  (BYPASS)
 * Tabulka (citatel/jmenovatel, index = `g_config[0]`, X1 = 1):
 *     idx 1   : 1 1 1 1        <- zadne skalovani
 *     idx 5/6 : 1 1 1 1
 *     idx 2   : 119 80 107 120 <- V = 107/120 = 0,89 = svisla REDUKCE
 * Cil projektu (2340 -> ≤1280, pomer ≈ 0,547) je dosazitelny JEN v teto vetvi.
 * ⚠️ Projekt uz `g1=0` zkousel (`GATE_OPEN`), ale vzdy SAMOTNE do nativni
 * geometrie a nikdy z payloadu u zdroje. Tady se meri jedine: PREZIJE to? */
#define PV_G1     1   /* B1322: ZAP — PRVNI pulka balíku.
                       * B1284: `g1=0` SAMO => zadny crash, skalovaci vetev je
                       *   pruchozi, ale `idx=1` ma v tabulce pomery 1/1 =>
                       *   „skaluj identitou" => obraz zamrzl. Memory sama pise
                       *   *„chybi druha pulka: skutecny pomer"*.
                       * B1287: `idx=2` SAMO => `outV=1274` beze zmeny (= bezel
                       *   v BYPASS vetvi, kde asserty 0x10a-0x110 vyzaduji
                       *   pomery 1/1/1/1) => assert, IPC crash.
                       * ⇒ Kazda pulka zvlast selhala, OBE NARAZ nikdy nebezely.
                       * Klasicky [[feedback_deadend_incomplete_set_lens]]. */
static volatile uint32_t pv_g1n = 0, pv_g1s = 0;

/* ===== B1285 — DRUHA PULKA: SKUTECNY POMER =================================
 * B1284 otevrel skalovaci vetev a **nespadlo to** (poprve po sesti behech zadny
 * ERR70). Ale `11548` slo do bypassu (`0x80000000`) a obraz zamrzl — spravne:
 * pro index rezimu 1 jsou v tabulce pomery **1/1**, takze EEKO dostalo „skaluj
 * identitou" a scaler korektne obeslo. Otevrit vetev bez zmeny pomeru nema co delat.
 *
 * `fn15178`:  outV = tab[+0x08] * g_config[+0x164] / tab[+0x0c]
 * Tabulka `0x01E4C284`, krok `0x38`, index = `g_config[0]`; nas rezim = 1
 *   ⇒ polozka `0x01E4C2BC`:  H = +0x00/+0x04 = 1/1 ,  V = +0x08/+0x0c = 1/1
 * ICU do pameti EEKO zapisovat UMI — delame to u te2 cache (R044) i pri cteni
 * `g_configu` — takze pomer jde nastavit primo.
 *
 * TEST: `V = 1/2` pri NATIVNIM vstupu 1274 ⇒ outV = 637 = **obraz na pulku vysky**.
 * Vizualne jednoznacne a nepotrebuje to zvedat V. Az to bude fungovat, jde se na
 * pomer 1280/2340 a teprve pak nahoru s V.
 * H se NESAHA (zustava 1/1) — meni se jedina vec. */
#define PVR_ON   0   /* B1287: VYP — B1286 dokazal, ze poke do tabulky EEKO je
                      * NEUCINNY: nase 1/2 v RAM drzela cely beh (`tabulka z pollu=1/2`),
                      * a EEKO presto pocitalo s 1/1 (`outV=1274`). Vlastni jadro,
                      * vlastni cache; zpetne cteni bylo jen ICU ctouci sam sebe. */
#define PVR_ADDR 0x01E4C2BCu        /* polozka rezimu 1 */
#define PVR_NUM  1u                 /* V citatel  (+0x08) */
#define PVR_DEN  2u                 /* V jmenovatel (+0x0c) ⇒ outV = vstup/2 */
static volatile uint32_t pvr_n0 = 0, pvr_d0 = 0, pvr_n1 = 0, pvr_d1 = 0, pvr_s = 0;

/* ===== B1286 — VIDELO EEKO NAS POMER? =====================================
 * B1285: zapis pomeru dosedl (`nativ=1/1 -> zapsano=1/2`), a stav zustal
 * BIT PO BITU stejny jako B1284 (`11548=80000000`, `1154c=0`, zamrzle).
 * Kdyby EEKO tu 1/2 precetlo, `outV` by bylo 637 a scaler by musel byt aktivni.
 * ⇒ **EEKO nasi hodnotu nevidelo.** Dve priciny, kazda s jinym resenim:
 *   (a) zapis do pameti EEKO k nemu nedorazi (vlastni jadro, vlastni cache)
 *       ⇒ poke je mrtvy a pomer musi prijit ZPRAVOU (indexem rezimu `p[0]`)
 *   (b) zapis dorazi, ale EEKO uz ho v tu chvili necte ⇒ je to o poradi
 * Rozlisi to `outV`, ktere si EEKO SAMO spocitalo:
 *     `fn15178`:  puVar3[0xe] = tab[+8] * g_config[+0x164] / tab[+0xc]
 *     puVar3 = DAT_01e15590 = 0x01E81C70  ⇒  outH @0x01E81CA0, outV @0x01E81CA8
 *   outV = 1274 ⇒ EEKO pouzilo pomer 1/1 (nas zapis nevidelo)
 *   outV =  637 ⇒ EEKO pouzilo nas pomer, ale ignoroval ho az display stupen
 * Plus zpetne cteni tabulky Z POLLU (drzi tam nase 1/2, nebo to nekdo vratil?). */
/* ===== B1287 — POMER MUSI PRIJIT ZPRAVOU: INDEX REZIMU `p[0]` ==============
 * B1286 vyloucil poke do tabulky. Jedina cesta, kterou EEKO nabizi, je **index
 * rezimu** — ten se do `g_configu` dostane memcpy z payloadu, takze je zarucene
 * cerstvy (kopiruje ho EEKO samo, ne my).
 * `fn15178`:  tab = 0x01E4C284 + g_config[0]*0x38
 *     idx 1 (nativ) : H 1/1        V 1/1        <- zadne skalovani
 *     idx 2         : H 119/80     V 107/120    <- svisla REDUKCE 0,892
 * Pri nativnich vstupech 1904 x 1274 by idx 2 dalo outH=2832, outV=1135.
 * H by se roztahlo — to je zname a zamerne se v tomhle behu NEKOMPENZUJE:
 * merí se jedina otazka, jestli **index rezimu vubec meni pomer**. Odpoved je
 * v `# PVE` (outH/outV cteno primo z EEKO vypoctu) a plati i pri zamrzlem obraze.
 * Az bude potvrzeno, H se srovna snizenim vstupu (1904*80/119 = 1280 presne). */
#define PVI_ON   1   /* B1322: ZAP — DRUHA pulka balíku. Sam shodil PostPostman
                      * (B1287), ale jen proto, ze bezel v bypass vetvi. Ted jde
                      * spolu s `PV_G1=1`, takze asserty bypassu neplati a
                      * tabulka pomeru se opravdu pouzije.
                      * idx 2 = H 119/80 (1,4875) · V 107/120 (0,89)
                      * ⇒ ceka se outH = 1904*119/80 = 2832
                      *          outV = 1274*107/120 = 1136
                      * Pomer stran se zmeni 1,67x smerem k desqueeze. */
/* ══ B1334 — `g0 = 5` misto 2 ══════════════════════════════════════════════
 * B1333 (`PVM_MODE=2`, tj. `g0=2` SAM) skoncil **ERR70**:
 *     ASSERT: fInitialize == TRUE  @ System/PostPostman/PostPostman.c:243
 * ⇒ potvrzuje B1287 i **cistym** nastrojem. A ta hlaska je konkretni:
 * `g0=2` ukazuje na cestu, ktera **neni inicializovana** ⇒ `g_config[0]` neni
 * prosty index do tabulky pomeru, ale **selektor cesty/rezimu**, ktery se
 * validuje proti tomu, co bylo pri initu zalozeno.
 * Nativne pozorovane hodnoty: **`g0=1`** (X1/1x3) a **`g0=5`** (x5) — dvojka
 * mezi nimi neni. ⇒ jediny zpusob, jak to rozhodnout: napsat hodnotu, ktera
 * inicializovana **je**.
 *   ERR70 zmizi ⇒ `g0` je selektor cesty a pouzitelne jsou jen 1 a 5
 *                 ⇒ radek 2 (119/80) je touhle cestou NEDOSAZITELNY
 *   ERR70 zustane ⇒ neni to o platnosti hodnoty, ale o zapisu do `g0` vubec */
#define PVI_IDX  5u

/* ══ B1328 — BISECT: co presne mrazi? ══════════════════════════════════════
 * B1327 dorovnal `C0F11394` (dosedlo=2) a vsechny tri registry stoji na
 * `1785x1135 / 1200x1135` stabilne 344 s — a nahled je PRESTO zamrzly
 * (`DGR=0`, `DGS ZAMRZLO` od ~4 s, dva nezavisle behy).
 * ⇒ koherence tech tri registru NESTACI.
 * Napric VSEMI behy projektu plati: `g1=0` v X1 ⇒ zamrzly nahled (6/6),
 * `g1=1` ⇒ zivy. Jenze stare bisecty B1284 (`g1` samo) a B1287 (`idx` samo)
 * jsou z doby PRED B1313, kdy nahled mrazily nase `PL` hooky
 * ⇒ [[project_B1313_PL_je_jediny_vinik_2026_08_31]] — jejich verdikty
 * jsou NEPLATNE a musi se premerit dnesnim, cistym nastrojem.
 * Navic `g0=2` je hodnota, kterou Canon nativne NIKDY nepouziva
 * (pozorovane: `g0=1` v X1/1x3, `g0=5` v x5) — vybrali jsme ji jen proto,
 * ze radek 2 tabulky ma 119/80.
 *   1 = jen `g1=0`      (skalovaci vetev, index nativni)
 *   2 = jen `g0=IDX`    (index, vetev nativni)
 *   3 = obe             (= B1322..B1327)
 * H (`+0x15c`) se pise jen v rezimu 3 — bez pomeru nema smysl.            */
/* ══ B1332 — BASELINE NA TEZE OSE. Nic se nesubstituuje. ═══════════════════
 * B1331 (`PVQ` vyp) ukazal na ose neco, co jsme jeste nevideli:
 *     9:4f9076f:4f9076f:rot=16:je1x3=0    0,9 s   3x3, ZIVE
 *    40:4f9076f:2ff047f:rot= 0:je1x3=1    4,0 s   1x3, mrtve
 *    59+:2ff047f:2ff047f:rot=0:**je1x3=0**        kamera 1x3 OPUSTILA
 * ⇒ (a) jediny vzorek s `je1x3=1` ma `rot=0`, takze **zivy 1x3 jsme na teto ose
 *        nikdy nevideli** — ani nevime, jak vypada nativne;
 *    (b) develop pritom produkuje (`hdadr zmen=12` do 29 s, poll 1487 ms = nativ)
 *        ⇒ lame se to AZ ZA developem.
 * Nez se bude stavet cokoli dalsiho, musi byt jasne, co ukaze osa **bez naseho
 * zasahu**: je `rot > 0` pri `je1x3=1` vubec dosazitelne? A drzi `6804` v 1x3?
 * Bez teto kontroly nelze odlisit „nas zasah zabil nahled" od „`rot` neni
 * v 1x3 platna metrika". Presne ta trida chyby, co uz projekt dvakrat stala beh
 * ⇒ [[feedback_liveness_jen_ze_stejneho_bufferu]], [[feedback_merici_okno_1x3_je_11s]].
 *   0 = NIC (baseline)  1 = jen g1  2 = jen index  3 = obe                  */
/* B1333: **2 = jen index rezimu**, bez `g1`. Baseline B1332 potvrdila, ze osa
 * `# PVTL` je platna (nativne `rot=12..16` pri `je1x3=1` po cely beh) ⇒ nas
 * zasah nahled opravdu zabiji. Zbyva jedina kombinace, ktera se **dnesnim
 * cistym nastrojem** jeste nemerila: index SAM. (B1287 ji merilo pred B1313,
 * kdy nahled mrazily nase `PL` hooky ⇒ jeho verdikt „crash" neplati.)
 * V rezimu 2 se `H` ani `V` nepise — obe visi na `PVM_MODE == 3`.            */
#define PVM_MODE  0u   /* B1342: nic se v payloadu nemeni */

/* B1340 — stride `g_config+0x150` (nativne 1904). Pri `g1=0` je zdroj x5 = 1152. */
/* ⛔ B1341: VYP — CHYBEJICI KONTROLA. B1340 zapsal stride (`subs=1`, bez crashe)
 * a `rot` bylo **0 uz od prvniho 1x3 vzorku**. Jenze `g1=0` SAMO jsme s osou
 * `# PVTL` nikdy nemerili — B1328 je starsi nez osa a jeho „develop bezi" stalo
 * na `hdadr`/pollu, coz jsou metriky, ktere se pozdeji ukazaly **obracene**
 * ⇒ [[feedback_hdadr_a_poll_nemeri_zivost]].
 * ⇒ bez teto kontroly nelze rict, jestli `rot=0` zpusobil stride, nebo je to
 *   proste to, co `g1=0` dela vzdycky. Jedina zmena proti B1340.            */
/* ══ B1342 — PATCH EEKO KODU: vyradit BYPASS vetev ═════════════════════════
 * EEKO disasm 2026-09-01 rozebral `fn_01e15178` (ten, co dela `memcpy` payloadu
 * do `g_config`) a mechanismus je **cely videt**:
 *
 *   0x01E15184  ldr  r0,=0x01E81A80          ; g_config
 *   0x01E15186  blx  0x01E46D2C              ; memcpy(g_config, payload, 0x1F0)
 *   0x01E151AC  ldr  r0,[r4,#0]              ; g_config[0] = index rezimu
 *   0x01E151AE  ldr  r6,=0x01E4C284          ; tabulka pomeru
 *   0x01E151B0  rsb  r0,r0,r0,lsl #3         ; *7
 *   0x01E151B4  ldr  r0,[r6,r0,lsl #3]       ; tab[g0 * 0x38]      <- krok 0x38
 *   0x01E151DA  ldr  r0,[r4,#4]              ; g_config[1]
 *   0x01E151DC  cbnz r0,0x01E151F4           ; g1 != 0  ->  BYPASS   <<< TENHLE SKOK
 *      bypass:  r4=r5=r6=r7=1  + asserty 0x10a/0x10c/0x10e/0x110, ze radek je 1/1/1/1
 *      scale :  r4..r7 = tab[g0*0x38 + 0/4/8/0xc]
 *   0x01E1528A  ldr  r1,[r8,#0x15c] ; muls r1,r4 ; udiv r1,r1,r5   ⇒ outH
 *   0x01E1529A  ldr  r1,[r8,#0x164] ; muls r1,r6 ; udiv r1,r1,r7   ⇒ outV
 *
 * ⇒ `outH = g_config[+0x15c] * Hnum/Hden`, `outV = g_config[+0x164] * Vnum/Vden`
 *   a **v obou vetvich jsou to TATAZ vstupni pole** — zadny „x5 deskriptor".
 * Tabulka (overeno v `eeko_main.bin`): radek = [Hnum,Hden,Vnum,Vden,...]
 *   idx 1 @0x01E4C2BC = 1/1, 1/1   (X1/1x3)      idx 5 @0x01E4C39C = 1/1, 1/1 (x5)
 *   idx 2 @0x01E4C2F4 = 119/80, 107/120          idx 3 = 119/80, 637/426
 *
 * ⇒ Cely dnesek jsme se snazili **prepnout na radek 2** (`g0=2` ⇒ ERR70
 *   PostPostman) nebo **otevrit skalovaci vetev** (`g1=0` ⇒ mode abort + pruhy).
 *   Obojí je zbytecne: staci **vyradit ten jeden skok** a naplnit **radek 1**,
 *   ktery X1/1x3 uz pouziva. `g0` i `g1` zustanou NATIVNI.
 *
 * B1342 dela **jen prvni pulku a numericky je to no-op**: skok se znuluje, ale
 * radek 1 zustava 1/1/1/1, takze `out = in` presne jako v bypassu. Testuje se
 * tedy jedina vec — jestli je patch kodu EEKO za behu bezpecny.
 * (Pomery a vstupni rozmery prijdou az v dalsim behu. Dnesek ukazal, ze kazda
 *  vynechana kontrola stejne stala jeden beh.)
 *
 * `cbnz r0,+0x14` = halfword `0xB950` na `0x01E151DC`; `0x01E151DE` nese
 * `0xF8D8` (prvni pulka `ldr.w r0,[r8]`), takze cele slovo je `0xF8D8B950`
 * a NOP verze je `0xF8D8BF00`. Adresa je zarovnana na 4.
 * EEKO firmware lezi v RAM sdilene s ICU ⇒ patchovatelne + `sync_caches()`.  */
/* ══ B1344 — POMER DO RADKU 1 + VSTUPNI ROZMERY ═══════════════════════════
 * B1343: `# EPX ok=1`, `pred=f8d8b950 po=f8d8bf00`, nahled **zivy 161 s**
 * (`rot=16..17`, 24 vzorku) ⇒ **patch kodu EEKO za behu je bezpecny**.
 * Ted druha pulka. Z disasm `fn_01e15178`:
 *     outH = g_config[+0x15c] * tab[radek+0] / tab[radek+4]
 *     outV = g_config[+0x164] * tab[radek+8] / tab[radek+0xc]
 * radek = `g_config[0] * 0x38` od `0x01E4C284`; X1/1x3 ma `g0=1` ⇒ **radek 1
 * @0x01E4C2BC**, ktery je nativne `1/1, 1/1`.
 * Bypass je vyrazeny (B1343), takze se pomery **opravdu pouziji** — a `g0` i
 * `g1` zustavaji NATIVNI ⇒ zadny PostPostman assert, zadny mode abort.
 * Volba hodnot (vse dopocitane, nic tipnute):
 *     H: 119/80   vstup 1280  ⇒ outH = 1280*119/80  = 1904  = platno ✓
 *     V: 107/120  vstup 1429  ⇒ outV = 1429*107/120 = 1274  = platno ✓
 *     obsah roztazen 119/80 : 107/120 = **1,668x** = desqueeze
 * `+0x144` a `+0x188` zustavaji NATIVNI — `outV` je nepouziva a `+0x188`
 * (kapacita) delalo ERR70 (B1277..B1281).                                   */
#define ERT_ON    0   /* B1399: VYP — PASIVNI PROBE. Bylo: B1395: ZAP (jako B1367) */
#define ERT_ROW   0x01E4C2BCu      /* radek 1 = X1/1x3 */
/* ══ B1345 — CELY SNIMEK MISTO HORNICH 65 % ═══════════════════════════════
 * User: „2340 se nezkousi proc?" — a odpoved se dneskem zmenila.
 * `CROP_PRESET_1x3` da capture **1920x2340**, ale preview cesta dostane
 * `g_config[+0x164] = 1274` ⇒ na LCD je jen horni cast. Cerven to uzavrel jako
 * „blocker = input cropped 1274", protoze tehdy nebylo cim to zmenit.
 * Ted je: B1329 dokazal, ze `+0x164` **je zapisovatelne a EEKO z nej pocita**
 * (napsali jsme 1429 a `outV` vyslo presne podle vzorce), a B1343 dokazal, ze
 * bypass jde vyradit, takze **pomer se opravdu pouzije**.
 * A `MARV` v tom bufferu cte `0x924 = 2340` ⇒ radky tam podle vseho **jsou**.
 *
 * ⇒ vstup `+0x164 = 2340` a pomer `V = 637/1170` (= 1274/2340 zkraceno):
 *       outV = 2340 * 637/1170 = **1274**  = presne platno
 *   tj. **stejny vystup, ale z CELEHO snimku**, ne z horni casti.
 * `H` zustava **identita 1/1** a `+0x15c` se **nepise** ⇒ `outH = 1904`.
 * ⇒ proti B1343 (numericky no-op) se meni **jedina vec: svisly vyrez**.
 * Desqueeze 1,668x (`119/80` + `107/120`) je pripraveny v B1344 a prijde potom —
 * tohle je hodnotnejsi, protoze vraci **zorne pole**, ne jen pomer stran.     */
#define ERT_HN    1u
#define ERT_HD    1u
/* B1346 — BISECT. B1345 dosedl UPLNE (`ERT ok=1`, `+0x164 1274->2340`,
 * `1A00C = 4f9076f` = presne spocitanych 1274), ale `11394` spadlo na x5
 * a obraz zamrzl — pritom **rezim vydrzel** (`je1x3=1` po cely beh).
 * Menily se ale DVE veci naraz: vstup `+0x164` **a** pomer.
 * ⇒ ted jen **pomer**, vstup zustava nativnich 1274:
 *       outV = 1274 * 107/120 = 1136   (mensi nez platno, tedy bez preteceni)
 *   Testuje jedinou otazku: **prezije retez `outV != 1274` vubec?**
 *   Zivy beh s nenativnim `outV` jsme jeste nikdy nemeli.                    */
#define ERT_VN    637u    /* B1349: 637/1170 = 1274/2340 */
#define ERT_VD    1170u
static volatile uint32_t ert_try = 0, ert_ok = 0, ert_pre = 0;

#define PVIN_ON   0   /* B1402: VYP — `+0x164=2340` srazi `11394` na x5 = nenativni vystup = smrt developu. Beh se ma chovat PASIVNE (jako B1394), PVIN do toho nepatri. Bylo: B1395 ZAP. */                /* vstupni rozmery do payloadu */
#define PVIN_H    0u               /* 0 = `+0x15c` NEPSAT (zustava nativnich 1904) */
#define PVIN_V    2340u            /* B1349: +0x164 = 2340 (ingest ho ted dodava) */            /* +0x164 ⇒ outV = 2340*637/1170 = 1274 */
static volatile uint32_t pvin_s = 0, pvin_h0 = 0, pvin_v0 = 0;

#define EPX_ON    0   /* B1399: VYP — PASIVNI PROBE. Bylo: B1395: ZAP (jako B1367) */
#define EPX_ADDR  0x01E151DCu
#define EPX_ORIG  0xF8D8B950u
#define EPX_NOP   0xF8D8BF00u
static volatile uint32_t epx_try = 0, epx_pre = 0, epx_post = 0, epx_t = 0, epx_ok = 0;

static void epx_apply(void)
{
    if (!EPX_ON || epx_try) return;
    epx_try++;
    epx_pre = (uint32_t)MEM(EPX_ADDR);
    if (epx_pre != EPX_ORIG) return;      /* nesedi ⇒ NESAHAT */
    MEM(EPX_ADDR) = EPX_NOP;
    sync_caches();
    epx_post = (uint32_t)MEM(EPX_ADDR);
    epx_ok = (epx_post == EPX_NOP);
    epx_t = (uint32_t)get_ms_clock();
}

static void ert_apply(void)
{
    if (!ERT_ON || ert_try) return;
    ert_try++;
    ert_pre = (uint32_t)MEM(ERT_ROW);          /* nativne 1 */
    MEM(ERT_ROW + 0x0u) = ERT_HN;
    MEM(ERT_ROW + 0x4u) = ERT_HD;
    MEM(ERT_ROW + 0x8u) = ERT_VN;
    MEM(ERT_ROW + 0xCu) = ERT_VD;
    sync_caches();
    ert_ok = ((uint32_t)MEM(ERT_ROW + 0x0u) == ERT_HN &&
              (uint32_t)MEM(ERT_ROW + 0x4u) == ERT_HD &&
              (uint32_t)MEM(ERT_ROW + 0x8u) == ERT_VN &&
              (uint32_t)MEM(ERT_ROW + 0xCu) == ERT_VD);
}

#define PVST_ON   0
#define PVST_VAL  1152u
static volatile uint32_t pvst_s = 0, pvst_n0 = 0, pvst_w = 0;   /* B1335: 0 = NIC se nesubstituuje. Sonda musi videt
                        * NATIVNI 1x3 a NATIVNI x5, jinak neni co porovnavat. */
static volatile uint32_t pvi_n0 = 0, pvi_n1 = 0, pvi_s = 0;

/* ══ B1323 — SNIZIT VSTUPNI H, aby vystup sedl do bufferu ═══════════════════
 * B1322: obe pulky balíku dosedly a **EEKO poprve prepocitalo** —
 * `outH=2832 outV=1135` = presne tabulkove pomery idx 2. Zeď uz neni v tom,
 * ze by se pomer nepouzil, ale v tom, ze **`outH=2832` je nad nativnich 1904**
 * ⇒ nevejde se, EEKO se zasekne (`SsDevelopStage.c:540` +
 * `EekoSsrawToYuvLvPath.c:617`). ⇒ [[project_B1322_EEKO_POPRVE_PREPOCITALO_2026_08_31]]
 * Vlastni pomer napsat nejde (poke do tabulky = cache, B1286), jde jen vybrat
 * index — a vsechny neidenticke H **zvetsuji**. ⇒ snizit VSTUP:
 *     vstupni H = 1904 * 80/119 = 1280  ⇒  outH = 1280*119/80 = 1904 (nativ)
 *                                          outV = 1274*107/120 = 1136
 * ⇒ obraz 1904x1136 s **pomerem stran zmenenym 1,67x** = prvni skutecny desqueeze.
 * ⚠️ `+0x15c` vede convergence memory jako „KEEP NATIVE" — to platilo pro
 * ZVEDANI V, ne pro tenhle vypocet. Zmena je zamerna a jednoprovmenna. */
#define PVH_ON   1
#define PVH_VAL  1280u   /* B1329: 1280*119/80 = 1904 PRESNE = plátno displeje */
#define PVH_VAL_OLD 1200u        /* B1324: bylo 1280. Tehdy vyslo `outH = 1904` =
                               * PRESNE NATIV ⇒ neslo poznat, jestli EEKO pocitalo,
                               * nebo se jen vratilo k nativu. Chyba navrhu: cil
                               * „vejit se do bufferu" a cil „byt merilelny" jsou
                               * v konfliktu a druhy jsem obetoval.
                               * 1200 * 119/80 = **1785** ⇒ pod 1904 (vejde se)
                               * a zaroven ≠ nativ ⇒ **jednoznacny dukaz vypoctu**.
                               * outV se ceka 1274 * 107/120 = 1136.
                               * ⇒ [[project_B1323_vysledek_nerozlisitelny_2026_08_31]] */
static volatile uint32_t pvh_n0 = 0, pvh_n1 = 0, pvh_s = 0;

/* B1326 — H zije ve ctyrech polich, menili jsme jedno. Nativy zmerene
 * v B1325 (`LOTUS` `G 1`, 1x3): +0x13c=1904 +0x150=1904 +0x15c=1904 +0x170=1152. */
#define PVH2_ON  0   /* B1327: VYP. B1326 stavelo na kontaminovanem snimku
                       * (+0x170 nativ je 1904, ne 1152) A hlavne: B1325 uz s pouhym
                       * `+0x15c` dosahl outH=1785 v C0F1A00C. Sirsi zapis = jen dalsi
                       * promenna navic. */
static volatile uint32_t pvh2_s = 0;
static volatile uint32_t pvh2_n13c = 0, pvh2_n150 = 0, pvh2_n170 = 0;
static volatile uint32_t pvh2_w13c = 0, pvh2_w150 = 0;

#define PVE_TAB_N  (PVR_ADDR + 0x08u)
#define PVE_TAB_D  (PVR_ADDR + 0x0Cu)
/* B1327 — `0x01E81CA0/CA8` sledovaly TENTYZ stupen jako `C0F11394` (proto vzdy
 * 1152/768) a zakryly, ze `C0F1A00C` mel spravne spocitane `1785x1135`.
 * Ted se ctou primo tri registry; format `(V-1)<<16 | (H-1)`. */
#define PVE_OUTH   0x01E81CA0u
#define PVE_OUTV   0x01E81CA8u
#define R_11394    0xC0F11394u
#define R_1A00C    0xC0F1A00Cu
#define R_1155C    0xC0F1155Cu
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
#define PV_DO188  0   /* 0 = `+0x188` nechat nativni (1274) */

#define PVP_ON  0   /* B1290: VYP — sonda musí číst NATIVNI hodnoty, a `PVP` pise
                     * `C0F38024`, coz je PRIMO v dumpovane rodine. Bylo 1 (B1288): ZPET ZAP — ale ted uz ne samostatne. Je to prvni
                     * polovina Bilalova PARU (viz E9V nize); B1281 overil, ze
                     * zapis dosedne a drzi cely beh (`08184 525 -> 961`). */
/* ══ B1327 — DOROVNAT NENASLEDUJICI STUPEN `C0F11394` ═══════════════════════
 * B1325 zmerila, ze retez bezi ve TRECH geometriich naraz:
 *   C0F11394 = 1152x768   (x5!)   · C0F1A00C = 1785x1135 (spravne!) · C0F1155C = 1200x1135
 * `1785x1136` se tedy SPOCITALO a DRZELO cely beh; jediny `C0F11394` nenasleduje
 * a spadne na x5. ⇒ [[project_1785_EXISTUJE_v_kremiku_2026_09_01]]
 * `C0F11394` je na starem DEAD-listu, ale ten verdikt vznikl proti NATIVNIMU
 * retezu — ted uz zbytek na 1785x1135 JE, takze jde o chybejici pulku sady.
 * Format registru: `(V-1)<<16 | (H-1)`.
 * PVQ_VAL=0 ⇒ zrcadlit presne to, co ma `C0F1A00C` (nehadat).           */
/* ⛔ B1331: VYP. Ciste A/B mezi B1329 a B1330 — jedina odlisnost byl PVQ zapis
 * do `C0F11394`, a rozdil je drasticky:
 *   B1329 (PVQ try=0): `hdadr zmen=18` do 44 286 ms, poll **1441 ms** = nativ
 *   B1330 (PVQ try=2): `hdadr zmen=2`  do  5 876 ms, poll **4658 ms**
 * a `# PVTL` ukazala presny okamzik: v 3,9 s `rot` padne z 17 na **0** a uz
 * se nevrati, i kdyz PVQ v 9,6 s registry **srovnalo** (`dosedlo=2`).
 * ⇒ **zapis do `C0F11394` zabiji develop** — stary DEAD-list mel pravdu,
 * B1327 to jen nemohl ukazat, protoze tam bylo mrtvo uz z jineho duvodu.
 * ⇒ `11394` se musi rozhybat svym ZDROJEM, ne prepisem.                    */
#define PVQ_ON    0
#define PVQ_VAL   0u          /* 0 = zrcadlit C0F1A00C; jinak konkretni hodnota */
#define PVQ_MAX   40          /* strop pokusu, at se to netoci donekonecna */
static uint32_t pvq_list[] = { R_11394, 0u, 0xFFFFFFFFu };
static volatile uint32_t pvq_try = 0, pvq_land = 0, pvq_rev = 0;
static volatile uint32_t pvq_src = 0, pvq_pre = 0, pvq_post = 0, pvq_t = 0;

static uint32_t pvp_list[] = { 0xC0F08184u, 0x00000961u,     /* producent = 2401 radku */
                               0xC0F38024u, 0x09610207u,     /* rovina k nemu */
                               0xFFFFFFFFu };
static volatile uint32_t pvp_subs = 0, pvp_pre = 0, pvp_post = 0;
static volatile uint32_t pv_pre[3]  = {0, 0, 0};
static volatile uint32_t pv_post[3] = {0, 0, 0};

/* ══ R044: PREPSAT CACHE EEKO (te2 radky) A NECHAT HO VYSLAT ZNOVU ══════════
 * Retez dukazu, ktery sem vede:
 *   R042: pri prestavbe cesty se instance vratila na nativni BEZ jedineho ICU zapisu
 *         (L15/I15/S15/GEN = 0) pri aktualizovanem shadow ⇒ vysila to EEKO.
 *   R043: a NEPREPOCITAVA to z `g_config[0]` — index dosedl, zivy radek byl zmensovaci
 *         (637->540), osmice se presto nezmenila ⇒ konfigurace se pocita jednou pri
 *         bootu (t~876 ms) a pri prestavbe se jen ZNOVU VYSLE z ulozene kopie.
 *   ⇒ Paka je ta ulozena kopie = te2 radek v pameti EEKO. A do te pameti ICU
 *      zapisovat UMI: [[project_MILNIK_entry9_lever_works_2026_08_25]] — zapis do
 *      entry 9 dorazil do C0F1154C presne dle predikce.
 *
 * PROC PET RADKU, NE JEDEN (nejdrazsi poznatek dneska):
 * te2 (EEKO base 0x01E4C52C, krok 0xE8) nese TUTEZ zivou konfiguraci PETKRAT:
 *   idx 5..8: 1904 1920 1274 1280 | 120 119 | 640 637
 *   idx 9   : 1904    0 1274    0 | 120 119 | 640 637   <- sem psal MILNIK
 * MILNIK zmenil JEN entry 9 ⇒ ucebnicova neuplna sada
 * ⇒ [[feedback_deadend_incomplete_set_lens]]. Piseme vsech pet.
 *
 * Semantika slov (odvozena, ne hadana — obe dvojice se kratí GCD):
 *   [0]=H in 1904  [1]=H out 1920  [4]=H out_zkr 120  [5]=H in_zkr 119
 *   [2]=V in 1274  [3]=V out 1280  [6]=V out_zkr 640  [7]=V in_zkr 637
 * Nase zmena (JEN svisle, vodorovne se NESAHA):
 *   [2] 1274 -> 2340      [3] zustava 1280 = OKNO
 *   [6]  640 -> 64        [7]  637 -> 117      GCD(2340,1280)=20
 * Vystup zustava 1280 ⇒ splnuje [[project_lever_rule_corrected_2026_08_25]].
 * Smer se NEZADAVA — generator si ho odvodi (117 > 64 ⇒ ZMENSOVANI).
 *
 * A k tomu deklaracni strana, aby 2340 radku opravdu TEKLO (poradi vynucene
 * [[project_user_edmac24_hypothesis_confirmed_2026_08_25]]: redirect NEJDRIV).
 * C0F11548 SAMI NEPISEME — to je cely smysl tohohle kola. */
/* ═══ B1228 — BISEKCE: co ve skutecnosti mrzne ════════════════════════════
 * B1227 ukazal, ze **zed neni `C0F11394`**: ve VSECH bezich s `TE2SET=1`
 * zustal `11394` nativni (`4F9076F`) **a obraz se presto zastavil** ~12 s po
 * nasazeni; s `TE2SET=0` LV zije. Tim padá R046 („obraz bezi prave kdyz je
 * 11394 nativni") i moje pripsani freezu selektoru v B1226.
 * ⇒ [[project_B1227_zed_NENI_11394_2026_08_30]]
 *
 * `TE2SET` ale delal DVE veci naraz a nikdy nebyly oddelene:
 *   1) te2 radky (V_in=2340, pomer 64/117)
 *   2) deklaraci — EDMAC#24 redirect + `08184=2510` + `38024=0x9230207`
 * Proto se rozpadá na dva priznaky a jedou se dve varianty:
 *   A: TE2_ROWS=1 DEKL_ON=0  -> mrzne? => vinne je te2      <<< TENHLE BUILD
 *   B: TE2_ROWS=0 DEKL_ON=1  -> mrzne? => vinna je deklarace
 * Kontrola (obe 0) uz probehla v B1225 — LV zila.
 * Zadna nova hypoteza; nejdriv se zmeri, CO to je. */
#define TE2_ROWS 0  /* B1395: VYP — B1367 ho mel 0; drzime se JEHO sady. Bylo: B1376 ZPET ZAP — soucast PRACOVNI sady B1262 (obraz = horni ~54 % + roztrhany spodek, LV zije). B1284 to vypnul pro jednoproměnný test a uz se to nevratilo. */
#define DEKL_ON  0   /* B1229: zustava VYPNUTE — prave tenhle zapis z pollu
                      * mrazil (B1228-A). Deklaraci ted dela SUBSTITUCE. */
#define TE2SET   (TE2_ROWS || DEKL_ON)
/* ═══ B1226 — SONDA: JE SELEKTOR ZAPISOVATELNY? ═══════════════════════════
 * B1225 dokazal, ze `[0x01E8053C+0x10]` (= i1) je ZIVY a mode-dependentni:
 * X1 -> 1, x5/x10 -> 5. Co NEVIME: jestli je to jen odraz stavu, nebo skutecna
 * paka. Presne tohle Bilal popsal jako „I could force x5 preview into x10".
 *
 * Test je jasny a falsifikovatelny: v LV X1 (kde i1=1, radek 1904x1274)
 * prepsat i1 na **5** (skupina 1152x768) a sledovat `C0F1155C`.
 * B1225 dolozil `1155C = (V_in-1)<<16|(H_in-1)` z vybraneho radku, takze:
 *    1155C  0x04F9076F -> 0x02FF047F   ⇒ selektor JE paka
 *    1155C  se nezmeni                 ⇒ je to jen odraz, cte se jinde
 *
 * ⚠️ Bezi az v **15 s**, tedy dlouho PO te2 substituci (~3 s), aby sly obe
 * veci v logu rozlisit casem. te2 sada je prokazatelne bezpecna (R044).
 * ⚠️ Muze zmrazit LV — pak **bounce (x5 a zpet) obraz ozivi**, baterku netahat
 * ([[project_R042_bounce_je_zachrana_a_pise_EEKO_2026_08_29]]). */
#define TE2_FILLOUT 1   /* B1227: doplnit H_out/V_out tam, kde jsou 0 */
#define SEL_FORCE  0   /* B1226: VYPNUTO — zapis i1 za behu LV cestu SHODIL
                        * (chg zamrzlo, 1155C si nechal H skupiny 1) ⇒ selektor
                        * se cte pri konfiguraci cesty, ne zaziva. */
#define SEL_TGT    5
#define SEL_AT_MS  15000u
static volatile uint32_t sf_n = 0, sf_rev = 0, sf_t = 0, sf_nat = 0, sf_1155c_pre = 0;

/* ═══ B1225 — SELEKTOR KONFIGURACE te2 ════════════════════════════════════
 * `fn_01e1744c` v EEKO cte te2 takto (z instrukci, ne z odhadu):
 *     radek = TE2_BASE + [0x01E8053C+0x10]*0x488 + [0x01E8053C+0x14]*0xE8
 * `0x488 = 5 x 0xE8` ⇒ skupina = PET radku (proto „te2 nese konfiguraci petkrat").
 * Nase ziva data lezela na `0x01E4C9B4` = TE2 + 1*0x488 ⇒ ocekavame **i1 = 1**.
 * ⇒ [[reference_kdo_cte_te2_2026_08_30]]
 * Struct je v ROM cely NULOVY — plni se za behu, proto se MERI, neodvozuje. */
#define SEL_TE2  0x01E8053Cu
#define TE2_BASE 0x01E4C52Cu
#define TE2_STEP 0xE8u
#define TE2_LO   5
#define TE2_HI   9
static volatile uint32_t te2_g = 0, te2_act = 0, te2_hit_act = 0;
static volatile uint32_t te2_n = 0, te2_rev = 0;
static uint32_t te2_t = 0, te2_nat[5][4], te2_now[5][4];
static uint32_t te2_oct0[8], te2_oct1[8];
static uint32_t t4_edmac[] = { 0xC0F26808u, 0x0188F800u,
                               0xC0F26810u, 0x09230010u, 0xFFFFFFFFu };
/* R046: SIZE je VYCLENENA z tehle sady — nasazuje se az po SIZE_DELAY, aby byl
 * cisty zivy usek pred zmenou a jednoznacny okamzik zlomu. */
/* ══ R060: BILALUV HEIGHT-RECOVER ══════════════════════════════════════════
 * Bilal narazil na TUTEZ zed a v jeho zdrojaku je i nas symptom doslova:
 *   r.2030 „...I could only get 1073 height (from 1226) in preview ...
 *           EDMAC_24_Redirect and EDMAC_9_Vertical_Change doesn't help ...
 *           something else is causing a limit?"
 *   r.2037 „huh, never mind! figuerd it out, we can just increase
 *           EDMAC_9_Vertical and C0F08184 *more than actual RAW_V*"
 * Prah je ~1280 a NENI to specialita 5D3 — presety s Preview_V<=1280 maji
 * recover 0, vsechny nad 1280 ho maji nenulovy (171/284/22/820, trial-and-error).
 * ⇒ [[project_bilal_eosm_height_wall_answer_2026_08_20]]
 *
 * My jsme drzeli `08184 = 0x923 = 2339 = RAW_V-1`, tedy PRESNE na hranici, nikdy NAD ni.
 * Tenhle build jde nad ni o `RECOVER`.
 *
 * ⚠️ Druhou pulku (EDMAC#9 vertical) ZAMERNE NEPISEME. Kodovani `C0F04910` na 5D3
 * NEZNAME — na EOSM je to prosty pocet (0x453), u nas je pole zabalene (0x009F0200)
 * a zapis 1477 do horni pulky uz jednou shodil stavovy struct na nuly (R012/R013).
 * Proto se deskriptor tohle kolo jen PRECTE (`capture_edmac`) a teprve podle nej
 * se pristi kolo urci, ktere pole nese vysku. Hodnoty se nekopiruji, portuje se metoda. */
#define RECOVER 171
static uint32_t t4_prod[]  = { 0xC0F08184u, 0x00000923u + RECOVER,
                               0xC0F38024u, 0x09230207u, 0xFFFFFFFFu };
/* R051: + `C0F1A00C` — jediny nezvednuty clanek geometrie. Napric R044-R050
 * drzel `0x04F9076F` (1904x1274), zatimco 11394 / 1155C / 08184 / 38024 / 26810
 * i te2 radky uz mluvily o 2340.
 * Dve nohy:
 *  1. Bilaluv `C0F1A00C = (Preview_V<<16)+Preview_H-1`, pise ho VZDY spolu s
 *     C0F11B9C ⇒ [[reference_bilal_exact_preview_solution_2026_08_27]]. Je to
 *     jediny registr z jeho koherentni sady, ktery jsme na 5D3 nikdy nezapsali.
 *  2. ROM: v jedinem pair-listu, kde je (0xFFA1CC30), nese `0x0EFF167F`
 *     = 5760x3840 = plna geometrie snimace ⇒ opravdu `(V-1)<<16|(H-1)`.
 * A ROM taky rekla, ze v te skupine (`A000..A01C`) nese ROZMER JEN `A00C`;
 * zbytek jsou priznaky (1,0,1,1,0,0x101,0xF) ⇒ zadny skryty rozmerovy partner,
 * takze zvednout ho samotny je koherentni.
 * ⚠️ Co ROM NEpotvrdila: ze by se musel rovnat `11394` (v tom listu jsou obe
 * a hodnoty se lisi) — proto „zvednout" ano, „musi byt shodny" ne. */
/* ═══ B1245 — `C0F04A10` PRIMYM ZAPISEM, jako `11394` ══════════════════════
 * B1244 precetl Canonovu strukturu pro `SetEDmac(0x0A)` @0x24BD38:
 *     p3[6]=0x12C, p3[8]=0x437  ⇒  base+0x10 = 0x0437012C  (1079 x 300)
 * Tedy programuje **jiny rezim** (tuhle hodnotu ukazuje `hdsz` pri bounce),
 * ne nasich 1274 x 3808. Klicovani proto spravne nevystrelilo (`subs=0`).
 * ⇒ `C0F04A10 = 0x04FA0EE0` nastavuje volani, ktere NEVIDIME — stejna trida
 *   jako `C0F11394`: jednou pri stavbe cesty, pred nasimi hooky.
 *
 * A `11394` jsme presne timhle vyresili: **primym zapisem**, jakmile deklaraci
 * prevzala substituce a prostredi drzi ([[project_B1239_PRULOM_11394_dosedl_a_LV_zije_2026_08_30]]).
 * Zkousime totez na `04A10`. Nikdo o nej za behu nesoupeři (R054: „C0F04A10
 * NIKDY"), takze zapis nema protihrace.
 * Cil `0x09240EE0` = 2340 radku x 3808 B — koherentne s `11394`/`1155C`.
 * ⚠️ R052 varoval, ze zapis do BEZICIHO kanalu ho muze zastavit; proto az
 * spolu se `SIZE` (12 s), ne driv, a s vlastnim citacem. */
/* ⛔ B1246: `C0F04A10` z teto sady ZASE VEN. Pamet (user 2026-08-30: „koukni,
 * jestli se nam tahle hodnota uz nepovedla prestavit") ukazala, ze
 * **R049/R050 ji uz nastavily** — `hdsz = 0x9240EE0` — ale VZDY spolu
 * s presmerovanou adresou na vlastni 39MB buffer:
 *     R049: `hd pred: adr=13fff120 sz=4fa0ee0  po: adr=44800064 sz=9240ee0`
 *     R050: `HDBUF: adr=4801000 sz=9240ee0`, `kanal po: 1 20030000 4801000 0 9240ee0`
 * Zapsat velikost SAMOTNOU by znamenalo 2340 radku x 3808 B do Canonova
 * bufferu dimenzovaneho na 1274 ⇒ **pretecení o ~4 MB do cizi pameti**.
 * Tataz zasada jako u EDMAC#24 („redirect musi byt PRVNI",
 * [[project_user_edmac24_hypothesis_confirmed_2026_08_25]]).
 * ⇒ Velikost se nasazuje VYHRADNE pres `HDBUF` (alokace + adresa + velikost). */
/* B1258: hodnoty se odvozuji z `V_TGT`. V B1257 tu zustalo natvrdo 0x0923076F
 * (2340) a poll to kazde kolo znovu nasazoval PROTI payloadu i te2, ktere uz
 * mluvily o 1000 ⇒ retez byl zase rozpolceny (te2/resizer 1000, develop 2340).
 * Byla to moje neuklizena konstanta, ne chovani kamery. */
static uint32_t t4_size[]  = { 0xC0F11394u, V_TGT_REG,
                               0xC0F1A00Cu, V_TGT_REG, 0xFFFFFFFFu };
/* ══ R046: IZOLACE develop-OUT SIZE ═════════════════════════════════════════
 * R045: deklarace poprvé drzela (DEKL rev=12), Canonem vyrobena zmensovaci
 * osmice bezela a na ZIVEM dumpu bylo zmensovani POPRVE videt — scena zabirala
 * hornich ~54 %, presne 1274/2340. Ale LV nakonec zamrzla a snimky tekly jen
 * dokud bylo `C0F11394` NATIVNI; posledni snimek prisel v okamziku, kdy SIZE
 * drzelo na 2340. ⇒ Zed se posunula z resizeru na develop-OUT SIZE.
 * Tenhle beh meni JEDINOU promennou: kdy se SIZE nasadi.
 *
 * ROM/mereni k dalsimu kroku (uz NEhadat): `hdsz` = `C0F04A10` = velikost
 * HD develop-OUT EDMAC kanalu, zive `0x04FA0EE0` = 1274 radku x 3808 B
 * (1904 px x 2 B). Pri SIZE=2340 sype develop 2340 radku do kanalu
 * naprogramovaneho na 1274 ⇒ tataz trida problemu jako EDMAC#24
 * ([[project_user_edmac24_hypothesis_confirmed_2026_08_25]]).
 * Cil pro R047: `C0F04A10 = (2340<<16)|3808 = 0x09240EE0` (+ vetsi buffer na
 * `C0F04A08`, jako se delal redirect #24). */
/* ══ R047: HD develop-OUT BUFFER — posledni chybejici clanek ════════════════
 * R046 izoloval zed uplne cise: obraz bezel VZDY, kdyz bylo `C0F11394` nativni,
 * a zastavil se pokazde, kdyz jsme nasadili 2340 (Canon ji 3x vratil, 3x to ozilo).
 * A `C0F04A10` pritom zustala na `0x04FA0EE0` = 1274 radku x 3808 B
 * ⇒ develop dostal prikaz vysypat 2340 radku do kanalu na 1274 = PRESAH.
 *
 * ROM k tomu rekla dve veci:
 *  1. Kanal to UMI — Canon na nem jinde programuje `0EFF0B40` = 3839 x 2880 B
 *     = 10,54 MB, nas cil 2340 x 3808 = 8,50 MB je pod tim.
 *  2. Adresa `C0F04A08` NENI v ROM ani jednou ⇒ pridleuje ji za behu alokator,
 *     takze zadnou "Canonem posvecenou" statickou adresu zkopirovat nejde.
 * ⇒ Buffer si musime nechat pridelit. `shoot_malloc_suite_contig` je overeny
 *    modulovy vzor (pouziva ho `silent.c`) a da SOUVISLOU pamet, coz EDMAC chce.
 *
 * Poradi je stejne jako u EDMAC#24: BUFFER NEJDRIV, teprve pak velikost a SIZE
 * ⇒ [[project_user_edmac24_hypothesis_confirmed_2026_08_25]].
 * Adresa se pise HOLA (bez UNCACHEABLE) — Canonovy vlastni hodnoty (`edff120`,
 * `13fff120`) taky zadny cache bit nemaji. */
static volatile uint32_t sz_on = 0, sz_rev = 0;
/* ═══ B1246 — HDBUF ZNOVU, ted uz v prostredi, ktere DRZI ═════════════════
 * R049/R050 tuhle cestu postavily a **dosedla presne**: `srm_malloc_suite(0)`
 * dal 39 MB, adresa zarovnana na 4 kB s odstranenym UNCACHEABLE aliasem,
 * `hdsz = 0x9240EE0` (2340 x 3808), `SIZE rev=0`.
 * Tehdy to **zamrzlo** — jenze tehdy jela i **deklarace psana `engio_write`
 * z pollu**, o ktere az B1228-A dokazal, ze **freeze zpusobovala ona**, ne
 * geometrie ([[project_B1227_zed_NENI_11394_2026_08_30]]).
 * Dnes deklaraci dela substituce, `11394 = 0x0923076F` drzi a LV zije.
 * ⇒ Stejny experiment, opravene prostredi. A navic uz bez preteceného
 *   zasobniku ([[feedback_poll_bezi_na_8kB_zasobniku_shoot_tasku]]),
 *   ktery mohl minule vysledky zkreslit. */
#define HDBUF    0   /* ⛔ B1247: VYPNUTO PO TVRDEM ZAMRZNUTI (2026-08-30).
                      * B1246 zaplo HDBUF (alokace 39 MB + presmerovani adresy
                      * i velikosti HD develop-OUT). Vysledek: **cerna obrazovka,
                      * zadny error, LED blika po pul sekunde, nutne vytahnout
                      * baterku**. To je horsi trida nez freeze LV — tvrdy hang,
                      * ne zastaveni obrazu.
                      * ⇒ HDBUF je NEBEZPECNY a bez pochopeni PROC uz se nezapina.
                      * Detail: [[project_B1246_HDBUF_tvrdy_hang_2026_08_30]] */
/* ═══ B1268 — ALOKACE JINAK: adresu dat EEKU, ne registru ════════════════
 * B1246 zaplo `HDBUF`, ktery psal `C0F04A08`/`C0F04A10` **primo z pollu** —
 * a skoncilo to tvrdym hangem, protoze alokator tise spadl na `shoot_*`
 * ([[project_B1246_HDBUF_tvrdy_hang_2026_08_30]]).
 * Ted uz vime, ze ten kanal programuje EEKO z g_configu:
 *     `FUN_01e02c58(C+0x3C, S+0x134 - 2 * S+0x150)`,  C+0x3C = index 0x12 = C0F04A00
 * ⇒ misto souboje o registr **dame EEKU nasi adresu do `g_config+0x134`**
 *   (`0x01E81BB4`) a on si kanal naprogramuje sam, vcetne maskovani `& 0xBFFFFFFF`.
 * ⚠️ `r0+0x13C` v ICU payloadu je **nula** (overeno v dumpu B1253) ⇒ adresa se
 *   do payloadu nedava a musi se psat primo do g_configu.
 * 🔒 TVRDE HRADLO PORADI: vyska 2340 se v payloadu substituuje **az kdyz
 *   `C0F04A08` uz ukazuje na NAS buffer**. Dokud ne, zustava 1274 a build se
 *   chova jako pracovni ⇒ nikdy nesypeme 8,9 MB do Canonova bufferu na 4,85 MB. */
#define PLBUF     0   /* ══ B1413 — ALOKACE 41 MB SHOOT PAMETI ZRUSENA ══════════
                       * ERR70 se opakuje uz tri behy (`hLvJob->hJpegMemSuite`,
                       * `IsSuiteSignature`, `fInitialize==TRUE`, vzdy `mode:3`)
                       * a DECIM je prokazatelne NEVINNY: `# SEDC 0 volani` +
                       * poll blok je uvnitr `06804==0x0962011B`, ktere nenastalo
                       * ⇒ ani jeden z obou DECIM_ON bloku se neprovedl.
                       * Zbyva pametovy tlak. `PLBUF` bral pri nacteni modulu
                       * `chunk=0x2728000` (~41 MB) ze **shoot** poolu (`via=1`)
                       * a NIKDY ji nevratil (`navratu=0`) ani nepouzil
                       * (`armed=0 subs=0`). Presne ten pool, jehoz suite crash
                       * hlasi, a presne trida chyby z B1361 (RscMgr assert).
                       * Vypnuti je bezpecne: `pl_substitute()` i `pl_bufsub()`
                       * nemaji ZADNEHO VOLAJICIHO (`HOOK_PL=0`) = mrtvy kod,
                       * a cela develop-OUT vetev je v DEAD ENDS (B1246/B1404,
                       * CLAUDE.md: `HDBUF`/`hd_alloc` je pro tenhle cil zbytecna).
                       * ⇒ jediny realny ucinek = 41 MB se nealokuje. */
#define PLBUF_G   0x01E81BB4u
static volatile uint32_t plb_n = 0, plb_rev = 0, plb_arm = 0, plb_a08 = 0;

#define HD_ROWS  2340u
#define HD_BYTES 3808u
static struct memSuite *hd_suite = 0;
static uint32_t hd_addr = 0, hd_size = 0;
static volatile uint32_t hd_rev_a = 0, hd_rev_s = 0;
static uint32_t hd_via = 0, hd_chunk = 0, hd_small = 0;
static void *hd_ptr = 0;
/* R049: SONDA ALOKATORU. Dve kola po sobe (R047, R048) padla na tom, ze alokace
 * vratila NULL, a hypoteza o presahu bufferu se tim vubec netestovala.
 * Prestavame hadat, KTERY alokator na 5D3 ve filmovem rezimu funguje, a zmerime to:
 * kazdy kandidat se zkusi, zalogje se KOLIK dal, a pouzije se prvni dost velky.
 * Zaroven se to presouva do `cam_dump_init()` = INIT TASK — R047/R048 alokovaly
 * z `CBR_SHOOT_TASK` uvnitr pollu, a `mlv_lite` i `silent` alokuji z vlastniho
 * tasku (SRM navic ceka na callback + semafor, coz se v CBR nemusi dokoncit). */
#define HD_NEED (HD_ROWS * HD_BYTES)
#define PROBE_N 6
static uint32_t pr_got[PROBE_N];      /* kolik bajtu dal (0 = nic) */
static uint32_t pr_adr[PROBE_N];

/* R050: OPRAVA ADRESY — dve vady zjistene srovnanim s Canonovymi vlastnimi
 * hodnotami na temze kanalu (ne odhad):
 *   1) ZAROVNANI: Canon 0x0EDFF120 / 0x13FFF120 = 32 B, 0x006A3080 = 128 B;
 *      nase 0x44800064 se delila jen 4 B.
 *   2) ALIAS: 0x44800064 ma bit 0x40000000 = UNCACHEABLE na teto platforme
 *      (`src/mem.h`), ktery ML k MEM_DMA alokaci pridava — ale Canon do registru
 *      pise HOLOU fyzickou adresu, zadna z jeho hodnot ten bit nema.
 * Zarovnavame na 0x1000 (s rezervou nad 128 B, ktere Canon nejvic pouziva). */
static uint32_t hd_raw = 0, hd_lost = 0;

static uint32_t hd_fix(uint32_t raw, uint32_t size)
{
    uint32_t phys = raw & ~0x40000000u;
    uint32_t al   = (phys + 0xFFFu) & ~0xFFFu;
    hd_raw  = raw;
    hd_lost = al - phys;
    if (size < hd_lost || (size - hd_lost) < HD_NEED) return 0;
    return al;
}

static void hd_probe(void)
{
    struct memSuite *su;
    void *pt;

    /* 0 — srm_malloc_suite(0)  (vzor mlv_lite pro film) */
    su = srm_malloc_suite(0);
    if (su) {
        struct memChunk *c = GetFirstChunkFromSuite(su);
        pr_got[0] = (uint32_t)GetSizeOfMemoryChunk(c);
        pr_adr[0] = (uint32_t)GetMemoryAddressOfMemoryChunk(c);
        if (pr_got[0] >= HD_NEED) {
            uint32_t a = hd_fix(pr_adr[0], pr_got[0]);
            if (a) { hd_suite = su; hd_via = 1; hd_addr = a; hd_chunk = pr_got[0]; return; }
        }
        srm_free_suite(su);
    }
    /* ⛔ B1247 — FALLBACKY NA `shoot_*` NATVRDO ZAKAZANE ═══════════════════
     * B1246 skoncil **tvrdym hangem** (cerna obrazovka, LED blika po pul
     * sekunde, nutna baterka). Log prezil a rekl proc:
     *     `HDBUF: adr=16001000 sz=9240ee0 **via=3** chunk=2000000`
     * `via=3` = `shoot_malloc_suite(0)`. Overeno ve zdrojaku + stubech:
     *     `shoot_malloc_suite` -> `AllocateMemoryResource(...)` = stub
     *        **0xFF13C1F8** = Canonuv spravce **fotografické** pameti
     *     `srm_malloc_suite`   -> `SRM_AllocateMemoryResourceFor1stJob`
     *        **0xFF0EE3E8** = SRM job alokator (to, co pouziva `mlv_lite`)
     * ⇒ Dostali jsme buffer z pameti, kterou si Canon sam spravuje a muze ji
     *   asynchronne pouzit/uvolnit — a soucasne do ni DMA kanal sypal 8,9 MB.
     *   Odtud hang bez erroru.
     * R049/R050, ktere `hdsz = 0x9240EE0` uspesne nastavily, mely **via=1**
     * (`srm`, `adr=4801000`). Rozdil je prave v alokatoru.
     * ⇒ Pokud se HDBUF nekdy zapne, smi to byt **VYHRADNE via=1**. */
    if (1) return;   /* zadny fallback: bud srm, nebo nic */

    /* 1 — shoot_malloc_suite_contig (vzor silent.c, fotorezim) */
    su = shoot_malloc_suite_contig(HD_NEED);
    if (su) {
        struct memChunk *c = GetFirstChunkFromSuite(su);
        pr_got[1] = (uint32_t)GetSizeOfMemoryChunk(c);
        pr_adr[1] = (uint32_t)GetMemoryAddressOfMemoryChunk(c);
        if (pr_got[1] >= HD_NEED) {
            uint32_t a = hd_fix(pr_adr[1], pr_got[1]);
            if (a) { hd_suite = su; hd_via = 2; hd_addr = a; hd_chunk = pr_got[1]; return; }
        }
        shoot_free_suite(su);
    }
    /* 2 — shoot_malloc_suite(0), vzit NEJVETSI souvisly chunk */
    su = shoot_malloc_suite(0);
    if (su) {
        struct memChunk *c = GetFirstChunkFromSuite(su);
        uint32_t best = 0, ba = 0;
        while (c) {
            uint32_t sz = (uint32_t)GetSizeOfMemoryChunk(c);
            if (sz > best) { best = sz; ba = (uint32_t)GetMemoryAddressOfMemoryChunk(c); }
            c = GetNextMemoryChunk(su, c);
        }
        pr_got[2] = best; pr_adr[2] = ba;
        if (best >= HD_NEED) {
            uint32_t a = hd_fix(ba, best);
            if (a) { hd_suite = su; hd_via = 3; hd_addr = a; hd_chunk = best; return; }
        }
        shoot_free_suite(su);
    }
    /* 3 — fio_malloc */
    pt = fio_malloc(HD_NEED);
    if (pt) {
        pr_got[3] = HD_NEED; pr_adr[3] = (uint32_t)pt;
        hd_ptr = pt; hd_via = 4; hd_addr = hd_fix((uint32_t)pt, HD_NEED); hd_chunk = HD_NEED; return;
    }
    /* 4 — tmp_malloc */
    pt = tmp_malloc(HD_NEED);
    if (pt) {
        pr_got[4] = HD_NEED; pr_adr[4] = (uint32_t)pt;
        hd_ptr = pt; hd_via = 5; hd_addr = hd_fix((uint32_t)pt, HD_NEED); hd_chunk = HD_NEED; return;
    }
    /* 5 — srm_malloc */
    pt = srm_malloc(HD_NEED);
    if (pt) {
        pr_got[5] = HD_NEED; pr_adr[5] = (uint32_t)pt;
        hd_ptr = pt; hd_via = 6; hd_addr = hd_fix((uint32_t)pt, HD_NEED); hd_chunk = HD_NEED; return;
    }
}
static uint32_t hd_ch0[12], hd_ch1[12];
static uint32_t hd_list[] = { 0xC0F04A08u, 0u, 0xC0F04A10u, 0u, 0xFFFFFFFFu };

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
static uint32_t sed_sp = 0;
static uint32_t sed_st[SED_RING][8];
static uint32_t sed_c[SED_RING], sed_a[SED_RING], sed_ms[SED_RING];

static void sed_hook_b(uint32_t *regs, uint32_t *stack, uint32_t pc)
{
    if (regs[0] == 0x0Au) wd_dev++;   /* BETA6 watchdog: develop-OUT ch 0x0A armovan = 1 vyvolany snimek nahledu */
    if (regs[0] == 0x04u) {
        sw_dst4 = regs[1];   /* MOD39: cil ML RAW slurpu */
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
    if (E9V_ON && ch == 9u && IS13V((uint32_t)shamem_read(0xC0F06804u))) {
        uint32_t gp = regs[2];
        if (gp && !(gp & 3u)) {
            e9v_seen++;
            e9v_nat = MEM(gp + 0x20u);
            if (MEM(gp + 0x20u) != E9V_YA) { MEM(gp + 0x20u) = E9V_YA; e9v_subs++; }
            e9v_after = MEM(gp + 0x20u);
        }
    }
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
        if (0 && st == 0u && decl_gate()) {
            uint32_t r0C = (uint32_t)shamem_read(0xC0F04A0Cu);
            uint32_t r10 = (uint32_t)shamem_read(0xC0F04A10u);
            uint32_t r14 = (uint32_t)shamem_read(0xC0F04A14u);
            if ((r10 >> 16) && (r10 >> 16) != DEV_V) {
                hd10_st[9]  = r0C & 0xFFFFu;   hd10_st[10] = r0C >> 16;
                hd10_st[6]  = r10 & 0xFFFFu;   hd10_st[8]  = DEV_V;   /* <<< radky */
                hd10_st[5]  = r14 & 0xFFFFu;   hd10_st[7]  = r14 >> 16;
                hd10_st[1]  = (uint32_t)shamem_read(0xC0F04A18u);
                hd10_st[3]  = (uint32_t)shamem_read(0xC0F04A1Cu);
                hd10_st[0]  = (uint32_t)shamem_read(0xC0F04A20u);
                hd10_st[2]  = (uint32_t)shamem_read(0xC0F04A24u);
                hd10_st[4]  = (uint32_t)shamem_read(0xC0F04A28u);
                regs[2] = (uint32_t)&hd10_st[0];
                hd10_sub++; hd10_done++;
            }
        }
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
    if (0 && hd_addr && te2_n) {
        regs[1] = hd_addr;
        sed_subs++;
        uint32_t sp = regs[2];
        /* R053: puvodni horni mez 0x20000000 byla MOJE domnenka a struktura pod ni
         * nespadla (`sed_sseen=0`, zadny SEDst radek) ⇒ test velikosti vubec
         * neprobehl. Rozsirujeme na 0x50000000, aby se vesel i uncacheable alias
         * `0x4xxxxxxx` — tentyz, jaky nam vraci alokator. Zarovnani na 4 B se
         * kontroluje, at se necte z nezarovnane adresy. */
        sed_sp = sp;
        if (sp >= 0x1000u && sp < 0x50000000u && !(sp & 3u)) {
            if (sed_sseen < SED_RING)
                for (int j = 0; j < 8; j++) sed_st[sed_sseen][j] = (uint32_t)MEM(sp + 4u*(uint32_t)j);
            for (int j = 0; j < 12; j++) {
                if ((uint32_t)MEM(sp + 4u*(uint32_t)j) == 0x04FA0EE0u) {
                    MEM(sp + 4u*(uint32_t)j) = 0x09240EE0u;
                    sed_szsub++;
                }
            }
            if (sed_sseen < SED_RING) sed_sseen++;
        }
    }
}

/* ══ R055: ŽIVÝ SKEN PAMĚTI EEKO — najit, kde lezi geometrie HD bufferu ══════
 * R054 zmeril, ze `C0F04A08` se za cely beh zapise JEDNOU a `C0F04A10` NIKDY,
 * a pritom se `hdadr` i `hdsz` porad meni ⇒ kanal programuje **EEKO**, ne ICU
 * (tentyz podpis jako `C0F11548` v R042).
 * A ROM ty hodnoty neobsahuje vubec (`0x04FA0EE0`, `(1274,3808)`, ani hole `3808`
 * = 0 vyskytu) ⇒ pocitaji se za behu a lezi nekde v EEKO pameti.
 *
 * Jediny mechanismus, ktery kdy na EEKO stavu zabral, je ZAPIS DO JEHO PAMETI
 * (te2 cache, R044). Takze se to hleda uplne stejne, jako se nasly te2 radky:
 * projet `0x01E00000..0x01E90000` a najit
 *   1 = zive `C0F04A10` (velikost)   2 = zive `C0F04A08` (adresa)
 *   3 = dvojice 1274 nasledovana 3808
 * Skenuje se JEDNOU, pri prvnim zivem 1x3 X1, a v NATIVNIM stavu (vsechny paky
 * jsou v tomhle kole vypnute), aby se nasly Canonovy vlastni hodnoty. */
/* ══ R056: SKEN ROZSIREN DO ICU RAM ═════════════════════════════════════════
 * R055 projel celou pamet EEKO (`0x01E00000..0x01E90000`) a nenasel NIC — ani
 * velikost, ani adresu, ani dvojici 1274/3808. Tim padla jedina noha pod zaverem
 * R054, ze kanal programuje EEKO ⇒ [[project_R055_sken_EEKO_nic_a_korekce_2026_08_29]].
 *
 * Vsechny deskriptory, ktere jsme kdy nasli, lezi v ICU RAM:
 *   0x45620 param struktura · 0x45560 cesta · 0x38B58 controller · 0x56970 geom blok
 * ⇒ hledame tam, obema rozsahy najednou.
 *
 * Klice (3. je novy, obecnejsi — ulozeny tvar muze byt „minus jedna"):
 *   1 = zive C0F04A10        2 = zive C0F04A08
 *   3 = slovo, jehoz horni pulka je 1274 nebo 1273  (pocet radku)
 *   4 = dvojice 1274 nasledovana 3808 */
#define SCAN_RING 16
static volatile uint32_t sc_done = 0, sc_n = 0, sc_c1 = 0, sc_c2 = 0, sc_c3 = 0, sc_c4 = 0;
static uint32_t sc_a[SCAN_RING], sc_k[SCAN_RING], sc_w[SCAN_RING][4];
static uint32_t sc_sz = 0, sc_ad = 0, sc_t = 0, sc_ms = 0;
static const uint32_t sc_rng[2][2] = {
    { 0x00001000u, 0x00100000u },   /* ICU RAM — tam bydli vsechny nase deskriptory */
    { 0x01E00000u, 0x01E90000u },   /* EEKO — v R055 prazdne, drzime pro uplnost */
};

static void hd_scan(void)
{
    uint32_t t0 = (uint32_t)get_ms_clock();
    sc_sz = (uint32_t)shamem_read(0xC0F04A10u);
    sc_ad = (uint32_t)shamem_read(0xC0F04A08u);
    sc_t  = t0;
    for (int r = 0; r < 2; r++) {
        for (uint32_t a = sc_rng[r][0]; a < sc_rng[r][1]; a += 4) {
            uint32_t v = (uint32_t)MEM(a);
            uint32_t kind = 0;
            if (sc_sz && v == sc_sz)                    { kind = 1; sc_c1++; }
            else if (sc_ad && v == sc_ad)               { kind = 2; sc_c2++; }
            else if ((v >> 16) == 1274u || (v >> 16) == 1273u) { kind = 3; sc_c3++; }
            else if (v == 1274u && (uint32_t)MEM(a + 4u) == 3808u) { kind = 4; sc_c4++; }
            if (kind && sc_n < SCAN_RING) {
                sc_a[sc_n] = a; sc_k[sc_n] = kind;
                for (int j = 0; j < 4; j++) sc_w[sc_n][j] = (uint32_t)MEM(a - 4u + 4u*(uint32_t)j);
                sc_n++;
            }
        }
    }
    sc_ms  = (uint32_t)get_ms_clock() - t0;
    sc_done = 1;
}

/* ═══ B1222 — VYPIS OKOLI KANDIDATU + DOSAZENI DO PREDLOH ═════════════════
 * User 2026-08-30: „My tam pak právě musíme dosazovat 2340 a nechat to dopočítat,
 * stejně jako to dělal Bilal."
 *
 * B1221 nasel v Canonove RAM 238 vyskytu nativnich hodnot a tri tridy kandidatu
 * ⇒ [[project_B1221_mapa_nativnich_hodnot_2026_08_30]]. Tenhle beh dela dvoje:
 *
 * 1) `ctx_dump()` — vypise OKOLI kazdeho kandidata (hranice struktury).
 *    Te2 v R044 potreboval radky 5–9, ne jeden ⇒ bez znalosti hranic je
 *    dosazeni neuplna sada ([[feedback_deadend_incomplete_set_lens]]).
 *    **Zapisuje se na kartu PRVNI**, jeste pred jakoukoli substituci — kdyby
 *    LV zamrzla, data mame.
 * 2) `sub_apply()` — teprve pak dosadi cilove hodnoty do predloh.
 *
 * ⚠️ Substituce je KLICOVANA HODNOTOU: prepise se jen slovo, ktere se rovna
 * ocekavane NATIVNI hodnote. Slepy zapis na pevnou adresu uz jednou shodil
 * stavovy struct na nuly (R012/R013) — tohle to vylucuje.
 * ⚠️ Adresy se NEHARDKODUJI: hleda se VZOR v okne, takze to prezije i posun. */
#define CTX_ON     1
#define SUB_HD     0     /* B1223: VYPNUTO — deskriptor 0x1C2F5x je ZRCADLO, ne zdroj.
                          * Reassert z hooku (~380 Hz) hodnotu UDRZEL (jen 12 oprav
                          * za 20 s), a `C0F04A10` se presto nehnul ⇒ registr se
                          * odtud neplni. Tataz trida jako `0xE716C` v R057.
                          * Me tvrzeni „Canon to prepisuje kazdy snimek" NEPLATILO. */
#define SUB_E8     0     /* B1225: VYPNUTO. Ta „tabulka" BYLA te2 (TE2_BASE+5*0xE8
                          * = 0x01E4C9B4) a menili jsme jen `V_in`, poměr nechali
                          * na 640/637 ⇒ NEUPLNA SADA, presne ta past
                          * ([[feedback_deadend_incomplete_set_lens]]).
                          * R044 menil V_in 2340 **i** pomer 64/117. Ted merime. */

#define NAT_V      1274u
#define TGT_V      2340u
#define NAT_HDSZ   0x04FA0EE0u   /* 1274 radku x 3808 B */
#define TGT_HDSZ   0x09240EE0u   /* 2340 radku x 3808 B */
#define NAT_HDSZ1  0x04F90EE0u   /* tataz s V-1 */
#define TGT_HDSZ1  0x09230EE0u

static const uint32_t ctx_a[][2] = {
    { 0x001C2F00u, 0x001C3000u },   /* 1) V_total + hdsz predloha  <- NOVE UZEMI */
    { 0x01E4C900u, 0x01E4CD00u },   /* 2) EEKO tabulka krok 0xE8 */
    { 0x01E4C280u, 0x01E4C400u },   /* te2 pro srovnani (znama, funkcni) */
    { 0x00032580u, 0x00032880u },   /* 3) RAM kopie engio listu */
    { 0x0005E500u, 0x0005E580u },
    { 0x0038C980u, 0x0038CA80u },
    { 0x00033C00u, 0x00033E00u },   /* predloha C0F06804 z B1220 */
};
#define CTX_N (sizeof(ctx_a)/sizeof(ctx_a[0]))

static volatile int      ctx_done = 0;
static volatile uint32_t hd_sub = 0, hd_rev = 0, e8_sub = 0, e8_rev = 0, e8_rows = 0;

/* ═══ B1224 — ZIVA PER-MODE KONFIGURACE: JIT ZA UKAZATELEM ════════════════
 * B1223: pri 3x3 -> 1x3 se v RAM zmeni **~200 ukazatelu** z rodiny `0xA5xxxx`
 * na `0xB7Axxx` — v master tabulce presne `0x032574` a `0x03258C`. Ukazatele
 * na ROM listy se pritom nemeni vubec.
 * ⇒ Canon geometrii NEPREPISUJE. **Prepne se na jiny, uz hotovy konfiguracni
 *   blok.** To je Bilalova trida paky (select/toggle among configuration)
 *   ⇒ [[project_B1223_selektor_je_cely_blok_2026_08_30]].
 * A vysvetluje 33 kol neuspechu: menili jsme KOPII, ne VYBER.
 *
 * Cil ukazatele `0xB7A700` lezi na **11,5 MB** — vsechny nase skeny sly nejvys
 * do 4 MB, takze tam nikdy nikdo nekoukal. Uz potreti je hlavni nalez za
 * hranici skenu (B1220 nad 1 MB, B1221 `0x1C2F5x`, ted 11,5 MB).
 *
 * ⚠️ Ukazatel se CTE ZA BEHU — blok se pri kazdem bootu muze alokovat jinam,
 * hardkodovat `0xB7A700` by bylo tipovani. Cil se navic overi (zarovnani
 * a rozumny rozsah), aby se necetla nesmyslna adresa. */
#define SEL_P1 0x00032574u
#define SEL_P2 0x0003258Cu
static volatile uint32_t sel_p1 = 0, sel_p2 = 0;
static volatile int sel_b = 0, sel_n = 0;

static int sel_ok(uint32_t p) { return p && !(p & 3) && p > 0x00100000u && p < 0x20000000u; }

static void sel_dump(const char *tag)
{
    uint32_t p1 = (uint32_t)MEM(SEL_P1), p2 = (uint32_t)MEM(SEL_P2);
    sel_p1 = p1; sel_p2 = p2;
    if (!sel_ok(p1)) return;
    FILE *f = FIO_CreateFile(log_path(tag));
    if (!f) return;
    static char b[4096]; int bl = 0;
    bl = snprintf(b, sizeof(b),
        "# B1224 ziva per-mode konfigurace za ukazatelem, rezim=%s\n"
        "# p1(%x)=%x  p2(%x)=%x\n", tag,
        (unsigned)SEL_P1,(unsigned)p1,(unsigned)SEL_P2,(unsigned)p2);
    uint32_t lo = p1 - 0x100u, hi = p1 + 0x700u;
    for (uint32_t a = lo; a < hi; a += 32) {
        int n = snprintf(b + bl, sizeof(b) - (unsigned)bl,
            "%x: %x %x %x %x %x %x %x %x\n", (unsigned)a,
            (unsigned)MEM(a),    (unsigned)MEM(a+4),  (unsigned)MEM(a+8),  (unsigned)MEM(a+12),
            (unsigned)MEM(a+16), (unsigned)MEM(a+20), (unsigned)MEM(a+24), (unsigned)MEM(a+28));
        bl += n;
        if (bl > (int)sizeof(b) - 160) { FIO_WriteFile(f, b, bl); bl = 0; }
    }
    if (bl) FIO_WriteFile(f, b, bl);
    FIO_CloseFile(f);
}

/* ═══ B1223 — RAM KOPIE MASTER TABULKY, V OBOU REZIMECH ═══════════════════
 * B1222 nasla, ze ROM master tabulka engio listu (`0xFFA22E94`, jejiz baze
 * NENI v ROM ani jednou jako literal a `x-ref` vraci 0 i na `rom1_deep`)
 * ma **RAM KOPII na `0x000326D4`, shoda 9/9** — a RAM je zapisovatelna.
 * ⇒ [[project_B1222_ram_kopie_master_tabulky_2026_08_30]]
 *
 * Tenhle blok ji vypise **DVAKRAT: jednou ve 3x3 a jednou v 1x3**. Rozdil
 * rekne, **ktery index tabulky odpovida kteremu rezimu** — a to je presne
 * ta trida paky, kterou Bilal popsal jako „function which select/toggle
 * among YUV configuration" ([[reference_bilal_selektor_konfigurace_5d3_2026_08_29]]):
 * neprepisovat hodnoty, ale prepnout VYBER.
 *
 * 3x3 vypis se dela HNED pri prvnim zivem 3x3 vzorku (okno je jen ~1,7 s
 * a fixni delay uz nam dvakrat minul — R010, B1220). */
#define MT_LO 0x00032400u
#define MT_HI 0x00032800u
static volatile int mt_b = 0, mt_n = 0;

static void mt_dump(const char *tag)
{
    FILE *f = FIO_CreateFile(log_path(tag));
    if (!f) return;
    static char b[4096]; int bl = 0;
    bl = snprintf(b, sizeof(b), "# B1223 RAM kopie master tabulky, rezim=%s\n", tag);
    for (uint32_t a = MT_LO; a < MT_HI; a += 32) {
        int n = snprintf(b + bl, sizeof(b) - (unsigned)bl,
            "%x: %x %x %x %x %x %x %x %x\n", (unsigned)a,
            (unsigned)MEM(a),    (unsigned)MEM(a+4),  (unsigned)MEM(a+8),  (unsigned)MEM(a+12),
            (unsigned)MEM(a+16), (unsigned)MEM(a+20), (unsigned)MEM(a+24), (unsigned)MEM(a+28));
        bl += n;
        if (bl > (int)sizeof(b) - 160) { FIO_WriteFile(f, b, bl); bl = 0; }
    }
    if (bl) FIO_WriteFile(f, b, bl);
    FIO_CloseFile(f);
}

static void ctx_dump(void)
{
    if (!CTX_ON || ctx_done) return;
    FILE *f = FIO_CreateFile(log_path("CTX.TXT"));
    if (!f) { ctx_done = 1; return; }
    static char b[4096]; int bl = 0;
    bl = snprintf(b, sizeof(b),
        "# B1222 okoli kandidatu z B1221 (nativni stav, PRED substituci)\n"
        "# addr: w0 w1 w2 w3 w4 w5 w6 w7\n");
    FIO_WriteFile(f, b, bl); bl = 0;
    for (unsigned r = 0; r < CTX_N; r++) {
        int n = snprintf(b + bl, sizeof(b) - (unsigned)bl,
                         "\n## %x..%x\n", (unsigned)ctx_a[r][0], (unsigned)ctx_a[r][1]);
        bl += n;
        for (uint32_t a = ctx_a[r][0]; a < ctx_a[r][1]; a += 32) {
            n = snprintf(b + bl, sizeof(b) - (unsigned)bl,
                "%x: %x %x %x %x %x %x %x %x\n", (unsigned)a,
                (unsigned)MEM(a),     (unsigned)MEM(a+4),  (unsigned)MEM(a+8),  (unsigned)MEM(a+12),
                (unsigned)MEM(a+16),  (unsigned)MEM(a+20), (unsigned)MEM(a+24), (unsigned)MEM(a+28));
            bl += n;
            if (bl > (int)sizeof(b) - 160) { FIO_WriteFile(f, b, bl); bl = 0; }
        }
    }
    if (bl) FIO_WriteFile(f, b, bl);
    FIO_CloseFile(f);
    ctx_done = 1;
}

/* Substituce — vzorem, ne adresou; a jen kdyz tam sedi NATIVNI hodnota. */
static void sub_apply(void)
{
    if (!ctx_done) return;                    /* NIKDY pred zapisem vypisu */

    if (SUB_HD && !hd_nslot) {                /* JEDNOU: najit vzorem a zapsat do slotu */
        for (uint32_t a = 0x001C2000u; a < 0x001C4000u && hd_nslot < HD_SLOTS; a += 4) {
            uint32_t w = (uint32_t)MEM(a);
            if (w == NAT_HDSZ)       { hd_slot[hd_nslot] = a; hd_want[hd_nslot] = TGT_HDSZ;  hd_nslot++; }
            else if (w == NAT_HDSZ1) { hd_slot[hd_nslot] = a; hd_want[hd_nslot] = TGT_HDSZ1; hd_nslot++; }
        }
        hd_sub = hd_nslot;                    /* od ted uz drzi hook, ne poll */
    }
    if (SUB_E8) {                             /* EEKO tabulka: vzor 1904 / 1274 / 1280 */
        uint32_t rows = 0;
        for (uint32_t a = 0x01E4C000u; a < 0x01E4D800u; a += 4) {
            if ((uint32_t)MEM(a) != 1904u) continue;
            if ((uint32_t)MEM(a + 0x0Cu) != 1280u) continue;
            uint32_t vi = (uint32_t)MEM(a + 0x08u);
            if (vi == NAT_V) { MEM(a + 0x08u) = TGT_V; if (e8_sub) e8_rev++; e8_sub++; rows++; }
            else if (vi == TGT_V) rows++;     /* uz nase, jen spocitat */
        }
        e8_rows = rows;
    }
}

/* ═══ B1221 — MAPA NATIVNICH HODNOT ═══════════════════════════════════════
 * User 2026-08-30: „Canon nikdy nestaví 2340 a obdobně, není to nativní
 * rozlišení. Musíme znát nativní rozlišení a hledat ty hodnoty právě. Jakmile
 * dohledáme všechna místa, tak by nám to mohlo něco napovědět. My tam pak právě
 * musíme dosazovat 2340 a nechat to dopočítat, stejně jako to dělal Bilal."
 *
 * ⇒ OTOCENI HLEDANI. Dosud jsme hledali CILOVE cislo (2340) — a nasli ho jen tam,
 * kde si ho ML samo spocitalo (`raw_info` @0xDA518, uvnitr ML core). Logicke:
 * Canon 2340 nikde nema, protoze to neni jeho rozliseni.
 * Hleda se proto **NATIVNI** hodnota — a hleda se **UPLNE**, vsechna mista.
 * Teprve pak se do nich dosadi nase cislo a necha se pipeline dopocitat.
 *
 * Nativni hodnoty se **CTOU ZA BEHU z registru**, nehadaji se (CLAUDE.md prav.4):
 *   C0F08184           -> V produkce            (nativ 1317)
 *   C0F38024  hi/lo    -> V/H okna              (1317 / 519)
 *   C0F11394  hi/lo    -> (V-1)/(H-1) develop   (1273 / 1903)
 *   C0F04A10  hi/lo    -> radky/bajty HD        (1274 / 3808)
 *   C0F06014           -> TimerB V_total        (2599)
 *   te2 radek          -> Vin/Vout              (1274 / 1280)
 * a k nim odvozene sousedy (+-1), protoze pipeline stridave uziva V a V-1.
 *
 * ⚠️ ROZSAH — opraveno proti B1220:
 *  - **`0x69500..0xDEB40` = ML core se VYRADI** (RESTARTSTART + velikost
 *    autoexec.bin). V B1220 tvorilo 21 % nalezu = samokontaminace.
 *  - **rozsiruje se nad `0x100000`**, kam sken nikdy nedosahl: `edo_hook` chytil
 *    Canonovy buffery na `0x17CBAC` a `0x24BCA4` ⇒ Canonova RAM tam pokracuje.
 *  - modulovy heap lezi hned nad ML core ⇒ hlasi se `&nv_n` a cely jeho region
 *    se da pri vyhodnoceni odecist (`MOJE:` radek). */
#define NV_ON      1
#define NV_MAXHIT  20000u
#define NV_NVAL    24u
#define ML_LO      0x00069500u
#define ML_HI      0x000DEB40u

static const uint32_t nv_rng[3][2] = {
    { 0x00001000u, 0x00069500u },   /* pod ML core */
    { 0x000DEB40u, 0x00400000u },   /* nad ML core az 4 MB — vc. 0x17CBAC/0x24BCA4 */
    { 0x01E00000u, 0x01E90000u },   /* EEKO */
};

static uint32_t nv_val[NV_NVAL];        /* hledane nativni hodnoty */
static const char *nv_src[NV_NVAL];     /* odkud kazda pochazi */
static volatile uint32_t nv_n = 0, nv_hits = 0, nv_ms = 0, nv_capped = 0;
static volatile int nv_done = 0;

static void nv_add(uint32_t v, const char *src)
{
    if (!v || v > 0x10000u) return;              /* jen rozumne rozmery */
    for (uint32_t i = 0; i < nv_n; i++) if (nv_val[i] == v) return;
    if (nv_n >= NV_NVAL) return;
    nv_val[nv_n] = v; nv_src[nv_n] = src; nv_n++;
}

static void nv_scan(void)
{
    if (!NV_ON || nv_done) return;
    uint32_t t0 = (uint32_t)get_ms_clock();

    /* 1) posbirat nativni hodnoty ZE ZIVYCH REGISTRU */
    uint32_t r;
    r = (uint32_t)shamem_read(0xC0F08184u);  nv_add(r, "08184 V");      nv_add(r+1u, "08184 V+1");
    r = (uint32_t)shamem_read(0xC0F38024u);  nv_add(r >> 16, "38024 V"); nv_add(r & 0xFFFFu, "38024 H");
    r = (uint32_t)shamem_read(0xC0F11394u);  nv_add(r >> 16, "11394 V-1"); nv_add((r >> 16) + 1u, "11394 V");
                                             nv_add(r & 0xFFFFu, "11394 H-1"); nv_add((r & 0xFFFFu) + 1u, "11394 H");
    r = (uint32_t)shamem_read(0xC0F04A10u);  nv_add(r >> 16, "04A10 radky"); nv_add(r & 0xFFFFu, "04A10 bajty");
    r = (uint32_t)shamem_read(0xC0F06014u);  nv_add(r, "06014 V_total");
    {   /* te2 radek 5: Vin / Vout */
        uint32_t b = TE2_BASE + (uint32_t)TE2_LO * TE2_STEP;
        nv_add((uint32_t)MEM(b + 0x08u), "te2 Vin");
        nv_add((uint32_t)MEM(b + 0x0Cu), "te2 Vout");
    }

    /* 2) projit vsechny rozsahy a zapsat KAZDY vyskyt — slovo i obe pulky */
    FILE *f = FIO_CreateFile(log_path("NATIVE.TXT"));
    if (!f) { nv_done = 1; return; }
    static char h[512]; int hn = 0;
    hn = snprintf(h, sizeof(h),
        "# B1221 mapa NATIVNICH hodnot (1x3, nativni beh)\n"
        "# ML core 0x%x..0x%x VYRAZEN ze skenu; moje bss ~0x%x\n"
        "# hledanych hodnot: %d\n", (unsigned)ML_LO,(unsigned)ML_HI,
        (unsigned)(uint32_t)&nv_n, (int)nv_n);
    FIO_WriteFile(f, h, hn);
    for (uint32_t i = 0; i < nv_n; i++) {
        hn = snprintf(h, sizeof(h), "# val %u = %s\n", (unsigned)nv_val[i], nv_src[i]);
        FIO_WriteFile(f, h, hn);
    }
    hn = snprintf(h, sizeof(h), "# addr kind val slovo\n");  /* kind: W=cele slovo H=horni16 L=dolni16 */
    FIO_WriteFile(f, h, hn);

    static char buf[4096]; int bl = 0; uint32_t hit = 0;
    for (int rg = 0; rg < 3 && !nv_capped; rg++) {
        for (uint32_t a = nv_rng[rg][0]; a < nv_rng[rg][1]; a += 4) {
            if (a >= ML_LO && a < ML_HI) continue;         /* nikdy nase ML */
            uint32_t w = (uint32_t)MEM(a);
            if (!w) continue;
            uint32_t hi16 = w >> 16, lo16 = w & 0xFFFFu;
            for (uint32_t i = 0; i < nv_n; i++) {
                uint32_t v = nv_val[i];
                char k = 0;
                if (w == v) k = 'W'; else if (hi16 == v) k = 'H'; else if (lo16 == v) k = 'L';
                if (!k) continue;
                if (hit >= NV_MAXHIT) { nv_capped = 1; break; }
                hit++;
                int ln = snprintf(buf + bl, sizeof(buf) - (unsigned)bl,
                                  "%x %d %d %x\n", (unsigned)a, (int)k, (int)v, (unsigned)w);   /* ML snprintf neumi %c ani %u */
                bl += ln;
                if (bl > (int)sizeof(buf) - 64) { FIO_WriteFile(f, buf, bl); bl = 0; }
                break;                                     /* jedno slovo = jeden zaznam */
            }
            if (nv_capped) break;
        }
    }
    if (bl) FIO_WriteFile(f, buf, bl);
    FIO_CloseFile(f);
    nv_hits = hit; nv_ms = (uint32_t)get_ms_clock() - t0; nv_done = 1;
}

/* ═══ B1251 — LOTUS 2: PASIVNI PER-MODE SNIMEK ZDROJE `hdsz` ══════════════
 * ⚠️ CTE SE POUZE. Zadny zapis, zadny hook, zadna alokace. Riziko = 0.
 *
 * B1250 (prvni verze) dal jeden negativ a jeden zasah
 * ([[project_B1250_LOTUS_kanal_je_C_plus_3C_2026_08_30]]):
 *  ❌ stage deskriptor `D = 0x01E81EE4` (`EekoLotusPathForMovie`) je CELY NULOVY
 *     ⇒ ta cesta v nasem rezimu nebezi, `hdsz` odtud nechodi. Okno zruseno.
 *  ✅ struktura `C = 0x01E80390` (`EekoSsrawToYuvLvPathCore`) je plna a nese
 *     dvojice `{index, priznak}`: `C+0x24=0x18  +0x2c=0x19  +0x34=0x11
 *     **+0x3c=0x12**  +0x44=0x0c`. **`0x12` = EEKO index pro `C0F04A00` = nas
 *     `hdsz` kanal** ⇒ kanalova tabulka z ROM potvrzena z bezici kamery.
 *
 * V `fn_153e6` se kanalu `0x12` nastavuje JEN ADRESA:
 *     FUN_01e02c58(C+0x3C, S+0x134 - 2 * S+0x150),  S = g_config 0x01E81A80
 * Velikost (`base+0x10`) tam nikdo nenastavuje ⇒ bud se `FUN_01e0329e` vola
 * neprimo, nebo se `hdsz` sahne jen jednou pri stavbe cesty. **Merime, nehadame.**
 *
 * CO TENHLE BEH ROZHODNE (proto MUSI projit 3x3 -> 1x3 -> x5):
 *  1) Meni se `hdsz` mezi rezimy? (v x5 ma byt `0x0437012C`) Kdyz ano, nekdo ho
 *     prepisuje per rezim a da se to casovat; kdyz ne, sahá se na nej jen jednou.
 *  2) Ktere pole g_config `S` se hybe SPOLU s nim — proto se ted dumpuje cely
 *     payload `S..S+0x1F0` (mimo jine `S+0x134/0x150/0x154/0x170/0x18C`, ktera
 *     zivi adresu kanalu `0x12`).
 *  3) Jsou ICU kopie `0x04FA0EE0` na `0x1C3DD4/D8/EC` a `0x1C4020` per-rezim?
 *     (nalezeno v `NATIVE.TXT` z B1250; `0xE716C` je uz overene ZRCADLO — R057) */
#define LOTUS_ON   1
#define LOT_WN     420u          /* strop; skutecny pocet = lot_words() */
#define LOT_SLOTS  5             /* 0 = X1 mimo 1x3 (3x3 ref), 1 = X1 1x3 (brzy),
                                  * 2 = x5, 3 = x10, 4 = X1 1x3 POZDE (>12 s).
                                  * 🐛 B1265: tahle konstanta mela byt 5 uz tam, ale moje
                                  * textova nahrada se TISE NEPROVEDLA (nesedel komentar).
                                  * `lot_snap` pritom uz slot 4 pocital ⇒ zapisovalo se
                                  * ZA KONEC vsech poli a rozhazelo to sousedni pole
                                  * (poskozene radky `S`). Odtud i „slot 4 se nenaplnil":
                                  * naplnil, jen mimo pole. **Poucení: kazdou nahradu
                                  * v kodu overit assertem, ne doufat, ze sedla.** */
#define LOT_S      0x01E81A80u   /* g_config = stavovy struct EekoSsrawToYuvLvPathCore */

static const uint32_t lot_rng[][2] = {
    { 0x01E81A80u, 0x01E81C80u },   /* g_config S, cely payload 0x1F0 + rezerva */
    { 0x01E80390u, 0x01E80410u },   /* C  = kanaly SsrawToYuv (tady je 0x12) */
    { 0x01E804C0u, 0x01E80520u },   /* C2 = kanaly Lotus (kontrola, ze je porad nulovy) */
    { 0x001C3DC0u, 0x001C4030u },   /* ICU RAM: kopie 0x04FA0EE0 (B1250) */
    { 0x001C4090u, 0x001C40B0u },   /* ICU RAM: 1274 jako cele slovo */
    { 0x001C44D0u, 0x001C44F0u },
};
#define LOT_RN (sizeof(lot_rng)/sizeof(lot_rng[0]))

static uint32_t lot_w[LOT_SLOTS][LOT_WN];
static uint32_t lot_t[LOT_SLOTS], lot_ds[LOT_SLOTS], lot_r68[LOT_SLOTS];
static uint32_t lot_hdsz[LOT_SLOTS], lot_g94[LOT_SLOTS], lot_ga0[LOT_SLOTS];
static uint32_t lot_prod[LOT_SLOTS], lot_e24[LOT_SLOTS], lot_1155c[LOT_SLOTS];
static uint32_t lot_hdadr[LOT_SLOTS], lot_6014[LOT_SLOTS];
static uint8_t  lot_ok[LOT_SLOTS];
static volatile uint32_t lot_n = 0, lot_cap = 0;

static uint32_t lot_words(void)
{
    uint32_t n = 0;
    for (uint32_t r = 0; r < LOT_RN; r++) n += (lot_rng[r][1] - lot_rng[r][0]) / 4u;
    return n;
}
static uint32_t lot_addr(uint32_t idx)      /* index -> adresa (stejne poradi jako plneni) */
{
    for (uint32_t r = 0; r < LOT_RN; r++) {
        uint32_t n = (lot_rng[r][1] - lot_rng[r][0]) / 4u;
        if (idx < n) return lot_rng[r][0] + 4u * idx;
        idx -= n;
    }
    return 0;
}
static uint32_t lot_get(int slot, uint32_t addr)   /* hodnota na adrese ze snimku */
{
    uint32_t base = 0;
    for (uint32_t r = 0; r < LOT_RN; r++) {
        uint32_t n = (lot_rng[r][1] - lot_rng[r][0]) / 4u;
        if (addr >= lot_rng[r][0] && addr < lot_rng[r][1])
            return lot_w[slot][base + (addr - lot_rng[r][0]) / 4u];
        base += n;
    }
    return 0;
}

/* ═══ B1264 — OCTETY RESIZERU: LESRSZ4 (znamy) vs DISPLAY (v bypassu) ══════
 * Bilal ma na EOSM „YUV (LV) vertical stretch" na **`0xC0F11ACC`** a „YUV (LV)
 * buffer size" na `0xC0F04210`; obojí mu ICU programuje z ~65 per-mode listu.
 * Na 5D3 tytez registry v listech temer nejsou (`11ACC` 0x, `11AC8` 1x) a
 * stupen je v bypassu (`11AC8 = 0x80000000`, `11ACC = 0`).
 * ⇒ [[reference_bilal_vs_eosm_vs_5d3_srovnani_2026_08_30]]
 *
 * 🔑 Semantika se NEHADA — plyne z registroveho vektoru v ROM na `0xFF68C588`,
 * kde jsou instance vypsany po ctverici `base+0x00, +0x04, 0x110xx, +0x08`:
 *     display:  c0f11ac0 c0f11ac4 c0f110e4 **c0f11ac8**
 *     LESRSZ4:  c0f11540 c0f11544 c0f11114 **c0f11548**
 * `11AC8` je tedy TOTEZ pole jako `11548` (stav) a `11ACC` jako `1154C` (pomer).
 * Cely octet by tedy mel byt `11AC8..11AE4` zrcadlem `11548..11564`:
 *     11548 stav | 1154C pomer | 11550 faze | 11558 out-1 | 1155C (V-1)<<16|(H-1)
 *
 * Tenhle beh **jen cte** — nez se do display resizeru zapise, musi byt videt
 * jeho cely octet v obou rezimech. Teprve pak se hodnoty spocitaji, ne odhadnou. */
static const uint32_t lot_reg[] = {
    /* LESRSZ4 — znama, funkcni instance (referencni vzor) */
    0xC0F11540u, 0xC0F11544u, 0xC0F11548u, 0xC0F1154Cu, 0xC0F11550u,
    0xC0F11554u, 0xC0F11558u, 0xC0F1155Cu, 0xC0F11560u, 0xC0F11564u, 0xC0F11114u,
    /* display (LV) — Bilaluv YUV_LV_S_V, na 5D3 v bypassu */
    0xC0F11AC0u, 0xC0F11AC4u, 0xC0F11AC8u, 0xC0F11ACCu, 0xC0F11AD0u,
    0xC0F11AD4u, 0xC0F11AD8u, 0xC0F11ADCu, 0xC0F11AE0u, 0xC0F11AE4u, 0xC0F110E4u,
    /* HD — Bilaluv YUV_HD_S_V + jeho enable */
    0xC0F11BC0u, 0xC0F11BC4u, 0xC0F11BC8u, 0xC0F11BCCu, 0xC0F11BD0u,
    0xC0F11BD4u, 0xC0F11BD8u, 0xC0F11BDCu, 0xC0F110F4u, 0xC0F110ECu,
    /* Bilaluv YUV_LV_Buf a nas hdsz — vedle sebe pro srovnani */
    0xC0F04210u, 0xC0F04214u, 0xC0F04A10u, 0xC0F04A14u,
    /* B1423 — CH19 deskriptor. `C0F26918` (off1b) mel za CELY korpus 209 behu
     * NULA vzorku, prestoze je to aktivni paka B1422 ⇒ „substituce dosedla"
     * u nej stalo na zdrojaku, ne na mereni (poruseni pravidla #3). */
    0xC0F26910u, 0xC0F26918u,
    /* B1265 — ostatni instance resizeru z registroveho vektoru 0xFF68C580.
     * Hledame tu, ktera nese **720x480** (= LCD). B1264 ukazal, ze 11ACx je
     * na ceste 1080x1920, tedy nejspis HDMI, ne displej.
     * ⇒ [[reference_display_resizer_octet_2026_08_30]] */
    0xC0F11240u, 0xC0F11248u, 0xC0F1124Cu, 0xC0F1125Cu,
    0xC0F118D0u, 0xC0F118D8u, 0xC0F118DCu, 0xC0F118ECu,
    0xC0F11920u, 0xC0F11928u, 0xC0F1192Cu, 0xC0F1193Cu,
    0xC0F11970u, 0xC0F11978u, 0xC0F1197Cu, 0xC0F1198Cu,
    0xC0F11C00u, 0xC0F11C08u, 0xC0F11C38u, 0xC0F11C44u,
    /* B1266 — RETEZ ZA RAW: kompozitor a jeho okna. User 2026-08-30:
     * „pokud zjistime co je raw, tak pak uz je potreba jen zjistit kam se
     * predava nez se dostane na display, jeden z registru musi zustavat stary."
     * Zadny resizer nenese 720x480 (B1265) ⇒ posledni stupen pred displejem
     * je nejspis kompozitor `C0F3B0xx`. Tady se vypise cely jeho blok. */
    0xC0F3B000u, 0xC0F3B004u, 0xC0F3B008u, 0xC0F3B00Cu,
    0xC0F3B02Cu, 0xC0F3B030u, 0xC0F3B034u, 0xC0F3B038u,
    0xC0F3B03Cu, 0xC0F3B050u, 0xC0F3B054u, 0xC0F3B058u,
    0xC0F3B05Cu, 0xC0F3B080u, 0xC0F3B084u, 0xC0F3B088u, 0xC0F3B08Cu,
    /* B1267 — RAW strana: okna nad senzorovym proudem. Zadny EDMAC kanal nenese
     * 1x3 RAW geometrii (~1318 x 3332) ⇒ LV RAW se do RAM nejspis vubec nebufferuje
     * a tece senzor -> HIV -> develop. Pak je `C0F08184` OKNO, ne kanal, a limit
     * je uvnitr develop stupne. Tenhle blok to ma ukazat. */
    0xC0F08000u, 0xC0F08004u, 0xC0F08008u, 0xC0F0800Cu,
    0xC0F08180u, 0xC0F08184u, 0xC0F08188u, 0xC0F0818Cu,
    0xC0F38000u, 0xC0F38004u, 0xC0F38020u, 0xC0F38024u,
    0xC0F383D4u, 0xC0F383DCu, 0xC0F06804u, 0xC0F06014u,
};

/* ═══ B1265 — KTERY EDMAC KANAL JE RAW PRODUCENT? ═════════════════════════
 * User 2026-08-30: „co edmac9? tu mame, edmac 24 taky? prijde mi ze zvednout
 * nejde prave kvuli tomuto."
 * Oprávnené — mapovani kanalu je od B1233 **NEROZHODNUTE**
 * ([[project_B1233_mapovani_kanalu_OTEVRENE_2026_08_30]]):
 *   - pozicni indicie: 5D3 `0x18` sedi ve slotu, kde ma EOSM `9` (= darkframe/HIV)
 *   - a nas redirect adresy kanalu `0x18` opravdu udelal **pink tint** — coz je
 *     presne darkframe symptom
 *   - Bilal pritom `EDMAC_24_Redirect` (kanal 0x18 = 24) pouziva na **RAW
 *     producenta** a rika, ze bez nej se RAW pri zvyseni `08184` korumpuje
 * ⇒ Kdyz jsme celou dobu zvedali velikost **darkframe** kanalu misto RAW
 *   producenta, tvrda zed na 1274 radcich tim davá smysl.
 * Rozhodne to primy vypis: u KAZDEHO kanalu adresa (+0x08) a velikost (+0x10).
 * RAW producent musi mit ~1318 radku (a v 1x3 po nasem zvednuti 2401). */
#define LOT_ED0   0xC0F04000u      /* blok A: kanaly 0x00..0x0D (krok 0x100) */
#define LOT_ED0N  14u
#define LOT_ED1   0xC0F26000u      /* blok B: kanaly 0x10..0x1B */
#define LOT_ED1N  12u
static uint32_t lot_eda[LOT_SLOTS][LOT_ED0N + LOT_ED1N];   /* +0x08 adresa */
static uint32_t lot_eds[LOT_SLOTS][LOT_ED0N + LOT_ED1N];   /* +0x10 velikost */
#define LOT_RN2 (sizeof(lot_reg)/sizeof(lot_reg[0]))
static uint32_t lot_rv[LOT_SLOTS][LOT_RN2];      /* shamem_read (ICU shadow) */
static uint32_t lot_rm[LOT_SLOTS][LOT_RN2];      /* MEM = prime cteni */


/* ===== B1290 — PASIVNI SONDA RODIN NAHLEDU C0F38 / C0F3A / C0F3B ==========
 * Z Bilalovych komentaru (crop_rec.c r. 3554, 3703-3731) vyplynulo, ze jeho
 * oprava nahledu je **koherentni sada ~25 registru**, vsechny funkci DVOU
 * promennych `Preview_H` / `Preview_V` s malymi offsety:
 *     0xC0F3B054 = ((Preview_V + 0x6) << 16) + Preview_H + 0x7
 *     0xC0F383DC = ((Preview_V + 0x1c) << 16) + Preview_H/4 + 0x48
 *     0xC0F38070 = ((Preview_V + 0x9) << 16) + Preview_H/4 + 5   ... atd.
 * Overeno na nasich zivych datech: `3B054 = 0x04FF0777` sedi na jeho vzorec
 * PRESNE pri `Preview_V = 1273`, `Preview_H = 1904`. Offsety ostatnich registru
 * se ale lisi (psal pro 700D/EOSM) ⇒ **musi se odvodit z NASICH dat**.
 * ⇒ [[project_bilal_preview_je_25_registrova_sada_2026_08_31]]
 *
 * Tahle sonda proto jen CTE cele tri rodiny a u kazde nenulove hodnoty rovnou
 * dekoduje `hi`/`lo` a odchylky od V a H. Z toho se sestavi nase vlastni
 * tabulka offsetu. **ZADNY ZAPIS** — po dnesku (8 pokusu, 6x ERR70) je tohle
 * zamerne cisté merení.
 *
 * ⚠️ `shamem_read` vraci STINOVOU kopii toho, co proslo engio cestou — presne
 * ta podmnozina, o kterou jde (Bilal je pise taky pres engio). Registr, ktery
 * se nikdy engiem nepsal, vyjde 0 a v souboru nebude. */
#define PVW_ON      1
#define PVW_DELAY   17000u        /* B1297: driv — beh trval 22,8 s a 26 s se nestihlo */        /* B1295: az PO pozdnim zapisu (11 s) */                 /* ms — az se cesta ustali */
#define PVW_GATE    0x0962011Bu           /* jen zivy 1x3 */
#define PVW_PV      1273u                 /* predpokladane Preview_V */
#define PVW_PH      1904u                 /* predpokladane Preview_H */
static volatile int pvw_done = 0;

static void pvw_dump(void)
{
    FILE *f = FIO_CreateFile(log_path("PREVIEW.TXT"));
    if (!f) return;
    static char b[3600]; int n = 0;
    n = snprintf(b, sizeof(b),
        "# B1290 PASIVNI SONDA rodin nahledu (jen cteni, shadow)\n"
        "# hledame Bilalovu sadu: kazdy registr = (Preview_V + a)<<16 | (H nebo H/4) + b\n"
        "# predpoklad Preview_V=%d  Preview_H=%d  (H/4=%d)\n"
        "# kontrola: C0F3B054 ma vyjit hi=V+6 lo=H+7\n"
        "# R adresa hodnota hi lo dV dH dH4\n",
        (int)PVW_PV, (int)PVW_PH, (int)(PVW_PH/4));
    FIO_WriteFile(f, b, n); n = 0;

    static const uint32_t fam[3][2] = {
        { 0xC0F38000u, 0xC0F39000u },
        { 0xC0F3A000u, 0xC0F3B000u },
        { 0xC0F3B000u, 0xC0F3C000u },
    };
    for (int fi = 0; fi < 3; fi++) {
        for (uint32_t a = fam[fi][0]; a < fam[fi][1]; a += 4) {
            uint32_t v = (uint32_t)shamem_read(a);
            if (!v || v == 0xFFFFFFFFu) continue;
            int hi = (int)(v >> 16), lo = (int)(v & 0xFFFFu);
            n += snprintf(b + n, sizeof(b) - (unsigned)n,
                          "R %x %x %d %d %d %d %d\n",
                          (unsigned)a, (unsigned)v, hi, lo,
                          hi - (int)PVW_PV, lo - (int)PVW_PH, lo - (int)(PVW_PH/4));
            if (n > (int)sizeof(b) - 80) { FIO_WriteFile(f, b, n); n = 0; }
        }
    }
    /* jednotlivci mimo rodiny, ktere Bilal take pise */
    static const uint32_t solo[] = { 0xC0F1A00Cu, 0xC0F11B9Cu, 0xC0F11394u,
                                     0xC0F1155Cu, 0xC0F08184u, 0xC0F06804u, 0 };
    for (int i = 0; solo[i]; i++) {
        uint32_t v = (uint32_t)shamem_read(solo[i]);
        int hi = (int)(v >> 16), lo = (int)(v & 0xFFFFu);
        n += snprintf(b + n, sizeof(b) - (unsigned)n,
                      "S %x %x %d %d %d %d %d\n",
                      (unsigned)solo[i], (unsigned)v, hi, lo,
                      hi - (int)PVW_PV, lo - (int)PVW_PH, lo - (int)(PVW_PH/4));
        if (n > (int)sizeof(b) - 80) { FIO_WriteFile(f, b, n); n = 0; }
    }
    /* B1291 — co sada zapsala a jestli to drzi */
    n += snprintf(b + n, sizeof(b) - (unsigned)n,
                  "# PVS on=%d subs=%d V=%d H=%d  (nativ V=1273; V = pvs_v_cur, B1318)\n"
        "# cesty: blok videl=%d sub=%d | single videl=%d sub=%d\n"
        "# rodina C0F3xxxx: pres edo=%d (posl %x) | pres engio=%d (posl %x)\n"
        "# pozdni zapis: hotovo=%d registru=%d\n"
        "# RA kompozitor: pokusu=%d dosedlo=%d vraceno=%d (max %d)\n"
        "# RA burst c0f3b054: %x %x %x %x %x %x %x %x\n"
                  "# W registr videl nahrazeno pred po ted\n", (int)PVS_ON, (int)pvs_subs,
                  (int)pvs_v_cur, (int)PVS_H,   /* B1318: bylo PVS_V (konstanta 1600)
                                                 * ⇒ log tvrdil V=1600 i kdyz schodiste
                                                 * fakticky zapsalo 1280. Klamny vypis. */
        (int)pvs_blk_seen, (int)pvs_blk_sub, (int)pvs_sgl_seen, (int)pvs_sgl_sub,
        (int)pvs_fam_edo, (unsigned)pvs_fam_last_edo,
        (int)pvs_fam_eng, (unsigned)pvs_fam_last_eng,
        (int)pvs_late_done, (int)pvs_late_n,
        (int)pvs_ra_try, (int)pvs_ra_land, (int)pvs_ra_rev, (int)PVS_RA_MAX,
        (unsigned)pvs_ra_burst[0],(unsigned)pvs_ra_burst[1],(unsigned)pvs_ra_burst[2],
        (unsigned)pvs_ra_burst[3],(unsigned)pvs_ra_burst[4],(unsigned)pvs_ra_burst[5],
        (unsigned)pvs_ra_burst[6],(unsigned)pvs_ra_burst[7]);
    for (int i = 0; i < PVS_N; i++) {
        n += snprintf(b + n, sizeof(b) - (unsigned)n, "W %x videl=%d nahrazeno=%d pred=%x po=%x ted=%x\n",
                      (unsigned)pvs_tab[i][0], (int)pvs_seen[i], (int)pvs_hit[i],
                      (unsigned)pvs_before[i], (unsigned)pvs_after[i],
                      (unsigned)shamem_read(pvs_tab[i][0]));
        if (n > (int)sizeof(b) - 80) { FIO_WriteFile(f, b, n); n = 0; }
    }
    if (n) FIO_WriteFile(f, b, n);
    FIO_CloseFile(f);
}

static void lot_write(void)
{
    FILE *f = FIO_CreateFile(log_path("LOTUS.TXT"));
    if (!f) return;
    static char b[1500]; int n = 0;
    n = snprintf(b, sizeof(b),
        "# B1251 LOTUS 2 — pasivni snimek (jen cteni). S=1e81a80 C=1e80390 C2=1e804c0\n"
        "# hdsz = C0F04A10; kanal = C+0x3c = index 0x12 (overeno B1250)\n"
        "# slot: 0=X1_mimo_1x3 1=X1_1x3 2=x5 3=x10   (slov v snimku: %d, strop %d%s)\n"
        "# S slot ok ds t_ms 6804 04A10 hdadr 11394 1A00C 08184 26810 1155C 6014\n",
        (int)lot_words(), (int)LOT_WN, lot_cap ? " PRETECENO!" : "");
    for (int i = 0; i < LOT_SLOTS; i++)
        n += snprintf(b + n, sizeof(b) - (unsigned)n,
            "S %d %d %d %d %x %x %x %x %x %x %x %x %x\n",
            i, (int)lot_ok[i], (int)lot_ds[i], (int)lot_t[i], (unsigned)lot_r68[i],
            (unsigned)lot_hdsz[i], (unsigned)lot_hdadr[i], (unsigned)lot_g94[i],
            (unsigned)lot_ga0[i], (unsigned)lot_prod[i], (unsigned)lot_e24[i],
            (unsigned)lot_1155c[i], (unsigned)lot_6014[i]);
    /* pole g_config, ktera zivi kanal 0x12 — rovnou desitkove, at se necte hex */
    n += snprintf(b + n, sizeof(b) - (unsigned)n,
        "# G slot S+134 S+150 S+154 S+170 S+18c  (desitkove; adresa kanalu = S+134 - 2*S+150)\n");
    for (int i = 0; i < LOT_SLOTS; i++) {
        if (!lot_ok[i]) continue;
        n += snprintf(b + n, sizeof(b) - (unsigned)n, "G %d %d %d %d %d %d\n", i,
            (int)lot_get(i, LOT_S + 0x134u), (int)lot_get(i, LOT_S + 0x150u),
            (int)lot_get(i, LOT_S + 0x154u), (int)lot_get(i, LOT_S + 0x170u),
            (int)lot_get(i, LOT_S + 0x18Cu));
    }
    /* kanalove indexy — musi zustat 18 19 11 12 0c */
    n += snprintf(b + n, sizeof(b) - (unsigned)n, "# C slot C+24 C+2c C+34 C+3c C+44 (hex)\n");
    for (int i = 0; i < LOT_SLOTS; i++) {
        if (!lot_ok[i]) continue;
        n += snprintf(b + n, sizeof(b) - (unsigned)n, "C %d %x %x %x %x %x\n", i,
            (unsigned)lot_get(i, 0x01E803B4u), (unsigned)lot_get(i, 0x01E803BCu),
            (unsigned)lot_get(i, 0x01E803C4u), (unsigned)lot_get(i, 0x01E803CCu),
            (unsigned)lot_get(i, 0x01E803D4u));
    }
    FIO_WriteFile(f, b, n);
    /* B1264: octety resizeru — R = registr, sh = ICU shadow, mm = prime cteni */
    {
        static char rb[1800];
        int rn = snprintf(rb, sizeof(rb), "# R slot registr shadow prime\n");
        for (int sl = 0; sl < LOT_SLOTS; sl++) {
            if (!lot_ok[sl]) continue;
            for (uint32_t k = 0; k < LOT_RN2; k++) {
                if (rn > (int)sizeof(rb) - 48) { FIO_WriteFile(f, rb, rn); rn = 0; }
                rn += snprintf(rb + rn, sizeof(rb) - (unsigned)rn, "R %d %x %x %x\n",
                               sl, (unsigned)lot_reg[k],
                               (unsigned)lot_rv[sl][k], (unsigned)lot_rm[sl][k]);
            }
        }
        if (rn) FIO_WriteFile(f, rb, rn);
    }
    /* B1265: E = kanal, adresa, velikost, radky, bajty — kdo je RAW producent */
    {
        static char eb[1700];
        int en = snprintf(eb, sizeof(eb), "# E slot kanal baze adresa velikost radky bajty\n");
        for (int sl = 0; sl < LOT_SLOTS; sl++) {
            if (!lot_ok[sl]) continue;
            for (uint32_t k = 0; k < LOT_ED0N + LOT_ED1N; k++) {
                uint32_t base = (k < LOT_ED0N) ? LOT_ED0 + 0x100u * k
                                               : LOT_ED1 + 0x100u * (k - LOT_ED0N);
                uint32_t sz = lot_eds[sl][k], ad = lot_eda[sl][k];
                if (!sz && !ad) continue;
                if (en > (int)sizeof(eb) - 64) { FIO_WriteFile(f, eb, en); en = 0; }
                en += snprintf(eb + en, sizeof(eb) - (unsigned)en, "E %d %x %x %x %x %d %d\n",
                               sl, (unsigned)k, (unsigned)base, (unsigned)ad,
                               (unsigned)sz, (int)(sz >> 16), (int)(sz & 0xFFFFu));
            }
        }
        if (en) FIO_WriteFile(f, eb, en);
    }
    /* plny vypis oken — jen nenulova slova */
    static char w[3000];
    uint32_t wn_tot = lot_words();
    for (int i = 0; i < LOT_SLOTS; i++) {
        if (!lot_ok[i]) continue;
        int wn = snprintf(w, sizeof(w), "# --- slot %d (ds=%d) adr hodnota desitkove\n",
                          i, (int)lot_ds[i]);
        for (uint32_t k = 0; k < wn_tot && k < LOT_WN; k++) {
            if (!lot_w[i][k]) continue;
            if (wn > (int)sizeof(w) - 48) { FIO_WriteFile(f, w, wn); wn = 0; }
            wn += snprintf(w + wn, sizeof(w) - (unsigned)wn, "W %x %x %d\n",
                           (unsigned)lot_addr(k), (unsigned)lot_w[i][k], (int)lot_w[i][k]);
        }
        if (wn) FIO_WriteFile(f, w, wn);
    }
    FIO_CloseFile(f);
}

static uint32_t now_ms(void) { return (uint32_t)get_ms_clock(); }

static void lot_snap(uint32_t now, uint32_t since)
{
    if (!LOTUS_ON || !lv) return;
    uint32_t r68 = (uint32_t)shamem_read(0xC0F06804u);
    int slot = -1;
    if (lv_dispsize == 1 && IS13V(r68)) {
        /* B1265: prvni snimek hned (slot 1), druhy az po 12 s (slot 4) */
        slot = (since && (now_ms() - since) > 12000u && !lot_ok[4]) ? 4 : 1;
    }
    else if (lv_dispsize == 1) slot = 0;   /* B1251: slot 0 uz
                                     * nevyzaduje presne 3x3 podpis — v B1250 se proto
                                     * nikdy nenaplnil (LV nastartovala rovnou v 1x3). */
    else if (lv_dispsize == 5)  slot = 2;
    else if (lv_dispsize == 10) slot = 3;
    if (slot < 0 || lot_ok[slot]) return;
    /* B1267: slot 0 (3x3) ma **kratsi** cekani. Okno 3x3 trva jen ~1-2 s, nez
     * crop_rec nasadi 1x3, takze 1200 ms ustaleni ho pokazde minulo — proto se
     * slot 0 nenaplnil ani v B1266. Ostatni sloty ustaleni potrebuji. */
    uint32_t wait = (slot == 0) ? 250u : 1200u;
    if (!since || (now - since) < wait) return;

    uint32_t k = 0;
    for (uint32_t r = 0; r < LOT_RN; r++)
        for (uint32_t a = lot_rng[r][0]; a < lot_rng[r][1]; a += 4u) {
            if (k >= LOT_WN) { lot_cap = 1; break; }
            lot_w[slot][k++] = (uint32_t)MEM(a);
        }
    for (uint32_t k = 0; k < LOT_RN2; k++) {
        lot_rv[slot][k] = (uint32_t)shamem_read(lot_reg[k]);
        lot_rm[slot][k] = (uint32_t)MEM(lot_reg[k]);
    }
    for (uint32_t k = 0; k < LOT_ED0N; k++) {
        lot_eda[slot][k] = (uint32_t)shamem_read(LOT_ED0 + 0x100u * k + 0x08u);
        lot_eds[slot][k] = (uint32_t)shamem_read(LOT_ED0 + 0x100u * k + 0x10u);
    }
    for (uint32_t k = 0; k < LOT_ED1N; k++) {
        lot_eda[slot][LOT_ED0N + k] = (uint32_t)shamem_read(LOT_ED1 + 0x100u * k + 0x08u);
        lot_eds[slot][LOT_ED0N + k] = (uint32_t)shamem_read(LOT_ED1 + 0x100u * k + 0x10u);
    }
    lot_ds[slot]    = (uint32_t)lv_dispsize;
    lot_r68[slot]   = r68;
    lot_t[slot]     = now;
    lot_hdsz[slot]  = (uint32_t)shamem_read(0xC0F04A10u);
    lot_hdadr[slot] = (uint32_t)shamem_read(0xC0F04A08u);
    lot_g94[slot]   = (uint32_t)shamem_read(0xC0F11394u);
    lot_ga0[slot]   = (uint32_t)shamem_read(0xC0F1A00Cu);
    lot_prod[slot]  = (uint32_t)shamem_read(0xC0F08184u);
    lot_e24[slot]   = (uint32_t)shamem_read(0xC0F26810u);
    lot_1155c[slot] = (uint32_t)shamem_read(0xC0F1155Cu);
    lot_6014[slot]  = (uint32_t)shamem_read(0xC0F06014u);
    lot_ok[slot]    = 1;
    lot_n++;
    lot_write();                 /* prepsat po kazdem novem slotu — max 4 zapisy */
}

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
#define PL_ON     1
#define PL_N      5
#define PL_WN     160u       /* B1253: okno ptr-0x20 .. ptr+0x260 — musi obsahnout
                              * payload +0x144 (= ptr+0x14C). V B1252b sahalo jen
                              * do +0xD8, takze hledane pole nebylo videt. */
#define PL_SLOTS  2          /* 0 = X1/1x3, 1 = x5 */
#define PL_BACK   0x20u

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
static const uint32_t pl_a[PL_N]  = { 0xFF34310Cu,   /* SSDEV_StartSsDevelopPath */
                                      0xFF51190Cu, 0xFF511994u,
                                      0xFF511A88u, 0xFF511A1Cu };
static const uint32_t pl_o[PL_N]  = { 0xE92D4070u, 0xE92D40F8u, 0xE92D40F8u,
                                      0xE92D40F8u, 0xE92D4038u };   /* prologs overeny z ROM */
static uint32_t pl_w[PL_N][PL_SLOTS][PL_WN];
static uint32_t pl_w2[PL_SLOTS][PL_WN];          /* idx 0: okno kolem r1 (param_2) */
static uint32_t pl_ptr2[PL_SLOTS];
static uint32_t pl_r[PL_N][PL_SLOTS][4];         /* r0..r3 tak, jak prisly */
static uint32_t pl_ptr[PL_N][PL_SLOTS], pl_t[PL_N][PL_SLOTS];
static volatile uint32_t pl_hits[PL_N], pl_bad[PL_N];
static uint8_t  pl_ok[PL_N][PL_SLOTS];
static int      pl_ret[PL_N];
static volatile uint32_t pl_new = 0, pl_done = 0;

/* ═══ B1253 — SUBSTITUCE V PAYLOADU (prvni ZAPIS v teto ceste) ════════════
 * B1252b dokazal, ze `r0 + 0x8` u `SSDEV_StartSsDevelopPath` JE ten blok,
 * ktery se posila do EEKO jako g_config (shoda 23 poli v X1 i x5)
 * ⇒ [[project_B1252b_ICU_payload_nalezen_2026_08_30]].
 * A B1251 dokazal vzorec `hdsz = (g_config+0x144 << 16) | 2*(g_config+0x150)`
 * ⇒ [[project_B1251_hdsz_vzorec_z_gconfig_2026_08_30]].
 * Takze: prepsat **pocet radku** v payloadu driv, nez ho ICU odesle. To je
 * Bilaluv zpusob — substituce v miste Canonova predani, synchronne, zadny
 * reassert z pollu ([[project_B1228A_mrzne_DEKLARACE_ne_te2_2026_08_30]]).
 *
 * Klicuje se HODNOTOU (`== PL_NAT`), ne offsetem naslepo, a jen v 1x3 X1.
 * Sirka `+0x150` se NEMENI (1904 = H_in je spravne).
 *
 * ⚠️ RIZIKO PRETECENI BUFFERU: Canon alokoval HD buffer na 1274 radku
 * (4,85 MB). Pri 2340 do nej EEKO nasype 8,9 MB. Sousedni buffer je az
 * o 0x5200000 dal (`hdadr` strida 0x0EDFF120 / 0x13FFF120), takze presah
 * ~4 MB by mel skoncit v nevyuzitem miste — **ale neni to zaruceno**.
 * Kdyby to tvrde zamrzlo (cerna, LED, baterka) jako
 * [[project_B1246_HDBUF_tvrdy_hang_2026_08_30]], dalsi kolo ma misto
 * `PL_TGT 2340` dat **mensi** hodnotu nez 1274 (napr. 1000) — tim se paka
 * dokaze uplne bezpecne (buffer se zmensi, nic nepretece). */
#define PL_SUB    1          /* B1268: ZAP pod tvrdym hradlem na adresu (PLBUF) */
#define PL_NEED_PROD 0x00000961u  /* substituovat AZ kdyz `C0F08184` uz drzi 2401 */
#define PL_NAT    1274u      /* nativni pocet radku v X1/1x3 (overeno) */
#define PL_TGT    V_TGT      /* ⚠️ B1255 — ZAMERNE MENSI NEZ 1274 (bylo 2340).
                              * B1253b i B1254 skoncily ERR70 se STEJNYMI tremi
                              * asserty (prvni `EekoSsrawToYuvLvPath.c:617` =
                              * abort semafor), **i s plnou koherentni sadou**.
                              * ⇒ Musime oddelit dve moznosti:
                              *   (a) vadi PRESAH (2340 radku do bufferu na 1274),
                              *   (b) vadi JAKAKOLI zmena toho pole.
                              * Zmenseni na 1000 nemuze pretect ⇒ kdyz projde,
                              * plati (a) a resi se alokace; kdyz zase spadne,
                              * plati (b) a paka je jinde/jinak nacasovana.
                              * Cil zpet na 2340 az podle vysledku. */
#define PL_OFF1   0x14Cu     /* r0 + 0x8 + 0x144 = pocet radku */
#define PL_OFF2   0x16Cu     /* r0 + 0x8 + 0x164 = tataz hodnota podruhe */
#define PL_DO2    1          /* i druhou kopii (v X1 i x5 drzi tutez hodnotu) */
/* ═══ B1274 — TRETI POLE: STROP ══════════════════════════════════════════
 * B1273 zmeril, ze `hdsz` jde **snizit, ale ne zvysit**:
 *     1000 -> vzal      1264 -> vzal      1400 -> NEVZAL      2340 -> NEVZAL
 * Strop tedy sedi presne na nativnich **1274**. To vypada na `min(chtena, strop)`.
 * A v payloadu je 1274 **potreti** na `r0+0x190` (= `g_config+0x188`), pricemz
 * v x5 tam je **1146** pri 768 radcich — tedy hodnota VETSI nez pocet radku,
 * co presne sedi na roli „kapacita / maximum".
 * ⇒ Zvedneme i ji. Jedina zmena proti B1273, aby byl vysledek pripsatelny. */
#define PL_OFF3   0x190u
/* ═══ B1276 — DOJDE NASE CISLO VUBEC DO g_configu? ═══════════════════════
 * B1274 ukazal, ze v pozdnim snimku ma g_config na `+0x144`/`+0x164`/`+0x188`
 * porad **1274**, ackoli nas zapis do payloadu drzel (`drzi=450`).
 * ⇒ Blok, ktery substituujeme, **nemusi byt tyz buffer** jako g_config —
 *   shoda 23 poli mohla byt jen spolecny zdroj.
 *   A tim padá i vyklad B1255 („payload ridi hdsz").
 * ⇒ [[project_B1274_payload_nedojde_do_gconfigu_2026_08_30]]
 * Merime tedy PRIMO: v hooku hned pred zapisem a hned po nem, plus prubezne
 * z pollu — objevi se nase cislo v `g_config+0x144` nekdy vubec? */
#define GC_V      0x01E81BC4u    /* g_config + 0x144 (pocet radku) */
static volatile uint32_t gc_pre = 0, gc_post = 0, gc_now = 0,
                         gc_hit = 0, gc_min = 0xFFFFFFFFu, gc_max = 0;
#define PL_DO3    0          /* B1275: VYP. `+0x188` strop NENI — zapis dosedl
                              * (`subs3=2, zpetne3=1400`), `hdsz` zustal 1274,
                              * a navic to **shodilo obraz** (chg=3, age=14 s),
                              * zatimco B1273 bez nej mel LV zivou. */
static volatile uint32_t pl_try = 0, pl_sub = 0, pl_sub2 = 0, pl_rev = 0, pl_seen = 0,
                        pl_t0 = 0, pl_tsub = 0, pl_rb = 0, pl_wait = 0,
                        pl_sub3 = 0, pl_rb3 = 0;

static int pl_okptr(uint32_t a)
{
    if (!a || (a & 3u)) return 0;
    if (a >= 0x1000u && a < 0x20000000u) return 1;              /* bezna RAM */
    if (a >= 0x40001000u && a < 0x60000000u) return 1;          /* uncacheable alias */
    return 0;
}

/* Substituce sama — vola se z hooku, tedy synchronne pred odeslanim bloku. */
static void pl_substitute(uint32_t a)
{
    if (lv_dispsize != 1) return;
    if (!IS13V((uint32_t)shamem_read(0xC0F06804u))) return;        /* jen 1x3 */
    /* ═══ B1263 — PORADI: PRODUCENT NEJDRIV, TEPRVE POTOM VYSKA ═════════════
     * Merení v B1262 (pracovni build, bez zapisu do payloadu) ukazalo casovani:
     *     stavba cesty ~2-3 s   |   te2 3 895 ms   |   producent/SIZE 16 304 ms
     * Substituce payloadu ale bezi **pri stavbe cesty**, tedy v dobe, kdy
     * `C0F08184` je jeste nativnich 1317 (0x525). Develop pak dostane pokyn
     * cist vic radku, nez producent posila, ceka na ne a
     * `TakeSemaphore(hAbortSem)` vyprsi ⇒ ERR70. Presne to se stalo v B1260
     * (V=1300, producent nativni) i v B1261 (producent se nestihl nasadit,
     * `08184` zustalo 525) ⇒ [[project_B1260_nahoru_padne_uz_pri_plus26_2026_08_30]].
     *
     * ⇒ Substituce se **odemkne az ve chvili, kdy producent uz drzi 2401**.
     * Prakticky: prvni stavba cesty probehne nativne (obraz = pracovni stav),
     * producent se zvedne, a **zoom-bounce (x5 -> 1x3) cestu prestavi znovu** —
     * teprve ten druhy pruchod dostane 2340.
     * Bezpecnostni dusledek: kdyz uzivatel nebouncne, build se chova presne
     * jako pracovni B1262 ([[feedback_drzet_pracovni_build_na_karte]]). */
    /* B1268: hradlo na `08184` ZRUSENO — `0x18` je shading a skutecny RAW kanal
     * (`C0F04400`) uz sam nese 2400 radku ⇒ na producenta neni na co cekat.
     * ⇒ [[project_B1267_RAW_KANAL_NALEZEN_2026_08_30]]
     * Misto nej plati tvrdsi hradlo: vyska az kdyz kanal ukazuje na NAS buffer. */
    if (PLBUF) {
        if (!hd_addr || hd_via != 1u) { pl_wait++; return; }
        uint32_t a08 = (uint32_t)shamem_read(0xC0F04A08u);
        plb_a08 = a08;
        /* 🐛 B1272: hradlo porovnavalo `a08` s `hd_addr` NA ROVNOST — jenze EEKO
         * pocita `adr = pole - 2*sirka`, takze registr drzi `hd_addr - 3808`
         * (`0x04801000 -> 0x04800120`, overeno v B1271 na bit). Rovnost tedy
         * nemohla nastat NIKDY a vyska se nezvedla, ackoli presmerovani DRZELO.
         * ⇒ Ted se testuje, jestli adresa lezi v NASEM chunku. */
        uint32_t lo = (hd_addr > 0x2000u) ? (hd_addr - 0x2000u) : 0u;
        uint32_t hi = hd_addr + hd_chunk;
        if (!((a08 & 0x3FFFFFFFu) >= lo && (a08 & 0x3FFFFFFFu) < hi)) { pl_wait++; return; }
        plb_arm = 1;
    }
    /* B1253b — ODLOZENE NASAZENI ZRUSENO. V B1253 melo 8s zpozdeni oddelit
     * „zdrave LV pred" od „efekt po", ale stalo na domnence, ze se hook vola
     * kazdy snimek. NEVOLA: `SSDEV_StartSsDevelopPath` bezi **jen pri stavbe
     * cesty** (`hits=38`, vsechny do t=2257 ms) ⇒ `try=0`, zapis nikdy neprisel.
     * Ted se substituuje hned pri prvnim volani; oddeleni v case zajisti
     * zoom-bounce (x5 -> 1x3), ktery cestu prestavi a hook zavola znovu. */
    uint32_t now = (uint32_t)get_ms_clock();
    if (!pl_t0) pl_t0 = now ? now : 1;
    pl_try++;
    volatile uint32_t *p1 = (volatile uint32_t *)(a + PL_OFF1);
    uint32_t v1 = *p1;
    gc_pre = (uint32_t)MEM(GC_V);            /* B1276: stav PRED nasim zapisem */
    if (v1 == PL_NAT)      { *p1 = PL_TGT; pl_sub++; pl_seen++;
                             if (!pl_tsub) pl_tsub = now ? now : 1;
                             pl_rb = *p1; }                       /* zpetne cteni */
    else if (v1 == PL_TGT) { pl_seen++; }                        /* drzi z minula */
    else                   { pl_rev++; }                         /* neco jineho */
    if (PL_DO2) {
        volatile uint32_t *p2 = (volatile uint32_t *)(a + PL_OFF2);
        if (*p2 == PL_NAT) { *p2 = PL_TGT; pl_sub2++; }
    }
    gc_post = (uint32_t)MEM(GC_V);           /* B1276: a hned PO nem */
    if (PL_DO3) {                       /* B1274: strop (g_config+0x188) */
        volatile uint32_t *p3 = (volatile uint32_t *)(a + PL_OFF3);
        if (*p3 == PL_NAT) { *p3 = PL_TGT; pl_sub3++; }
        pl_rb3 = *p3;
    }
}

/* ═══ B1271 — ADRESA BUFFERU SE PODSTRCI V `param_2` ══════════════════════
 * Dohledano merenim: `g_config+0x134` ma v celem EEKO obrazu **jediny
 * zapisovac** — `FUN_01e153e6` (`0x01E1544E`), ktery tam kopiruje pole
 * z IPC payloadu. A ta hodnota (`0x4EE00000` / `0x54000000`) je v ICU
 * v **`param_2` u `SSDEV_StartSsDevelopPath`**:
 *     param_2 = 0x46690 (develop-job struct)
 *       +0x18 = 0x4EE00000   <- buffer A
 *       +0x1C = 0x54000000   <- buffer B  (obe hodnoty jsme videli v g_configu)
 *       +0x28/+0x34 = ukazatele 0x4069xxxx = presne bloky, ktere pak dostavaji
 *                     obalky EekoSsrawToYuvLvPath.c (nase hooky idx 2 a 3)
 * ⇒ Podstrcime svoje adresy PRAVE TADY — synchronne, v okamziku, kdy ICU job
 *   predava dal. Zadny reassert z pollu, zadny zavod.
 * Dvojity buffer zustava zachovan: dostane dve RUZNE adresy z naseho 41 MB
 * chunku, aby se nemenilo chovani pipeline. */
#define PLBUF_A  0x18u
#define PLBUF_B  0x1Cu
static volatile uint32_t plb_bs = 0, plb_brev = 0;
static uint32_t plb_bufA = 0, plb_bufB = 0;

static void pl_bufsub(uint32_t p2)
{
    if (!PLBUF || !hd_addr || hd_via != 1u) return;
    if (!p2 || (p2 & 3u)) return;
    if (lv_dispsize != 1 || !IS13V((uint32_t)shamem_read(0xC0F06804u))) return;
    if (!plb_bufA) {
        plb_bufA = hd_addr;
        plb_bufB = (hd_addr + HD_NEED + 0xFFFu) & ~0xFFFu;   /* druhy buffer za prvnim */
        if ((plb_bufB + HD_NEED) > (hd_addr + hd_chunk)) plb_bufB = plb_bufA;
    }
    volatile uint32_t *a = (volatile uint32_t *)(p2 + PLBUF_A);
    volatile uint32_t *b = (volatile uint32_t *)(p2 + PLBUF_B);
    if (*a != plb_bufA) { if (plb_bs) plb_brev++; *a = plb_bufA; plb_bs++; }
    if (*b != plb_bufB) { *b = plb_bufB; }
}

static void pl_capture(int i, uint32_t *regs)
{
    pl_hits[i]++;
    uint32_t a = regs[0];
    /* B1253: puvodni filtr zahazoval **uncacheable alias `0x4xxxxxxx`**, ktery
     * Canon bezne pouziva — proto melo idx 2/3/4 v B1252b `bad = hits`. */
    if (!pl_okptr(a)) { pl_bad[i]++; return; }

    if (i == 0) pl_bufsub(regs[1]);          /* B1271: adresa bufferu do param_2 */
    if (PL_SUB && i == 0) pl_substitute(a);  /* teprve pak vyska (pod hradlem) */
    int slot;
    if (lv_dispsize == 1 && IS13V((uint32_t)shamem_read(0xC0F06804u))) slot = 0;
    else if (lv_dispsize == 5) slot = 1;
    else return;
    if (pl_ok[i][slot]) return;
    uint32_t b = a - PL_BACK;
    for (uint32_t k = 0; k < PL_WN; k++) pl_w[i][slot][k] = (uint32_t)MEM(b + 4u * k);
    for (int q = 0; q < 4; q++) pl_r[i][slot][q] = regs[q];
    if (i == 0) {                       /* stavitel: jeste okno kolem param_2 */
        uint32_t a2 = regs[1];
        if (pl_okptr(a2)) {
            uint32_t b2 = a2 - PL_BACK;
            for (uint32_t k = 0; k < PL_WN; k++) pl_w2[slot][k] = (uint32_t)MEM(b2 + 4u * k);
            pl_ptr2[slot] = a2;
        }
    }
    pl_ptr[i][slot] = a;
    pl_t[i][slot]   = (uint32_t)get_ms_clock();
    pl_ok[i][slot]  = 1;
    pl_new = 1;
}
static void pl_h0(uint32_t *regs, uint32_t *stack, uint32_t pc) { (void)stack;(void)pc; pl_capture(0, regs); }
static void pl_h1(uint32_t *regs, uint32_t *stack, uint32_t pc) { (void)stack;(void)pc; pl_capture(1, regs); }
static void pl_h2(uint32_t *regs, uint32_t *stack, uint32_t pc) { (void)stack;(void)pc; pl_capture(2, regs); }
static void pl_h3(uint32_t *regs, uint32_t *stack, uint32_t pc) { (void)stack;(void)pc; pl_capture(3, regs); }
static void pl_h4(uint32_t *regs, uint32_t *stack, uint32_t pc) { (void)stack;(void)pc; pl_capture(4, regs); }


/* ══ B1319 — SONDA JEDNOTEK Z ROM TABULKY `0xFF91A6B0` (pasivni) ═════════════
 * ROM tabulka 109 MMIO adres se sablonou jednotky; nase registry preview sady
 * padnou na `blok+4/+8/+0x18` ⇒ jsou to geometricke registry jednotek retezu.
 * ⇒ [[project_rom_tabulka_jednotek_91A6B0_2026_08_31]]
 * 🔑 Sonda B1290 cetla jen rodiny `C0F38/3A/3B`. Tabulka ukazuje, ze do TEHOZ
 * retezu patri i **`C0F39xxx` (35 bloku)** a **`C0F43xxx` (30 bloku)**, ktere
 * jsme NIKDY nemerili ⇒ nase sada muze byt neuplna presne o ne, a to by
 * vysvetlovalo, proc zapis 10 registru `C0F3Axxx` zabije produkci do 1 s
 * (B1316): zmenime cast retezu, zbytek jednotek zustane na starych rozmerech.
 * ⇒ [[feedback_deadend_incomplete_set_lens]]
 * CISTE PASIVNI: jen `shamem_read` (shadow) — nic nezapisuje. */
#define UTAB_ON 0        /* B1318 = 0 (nemenit pripraveny build); B1319 = 1 */
static const uint32_t utab[] = {
    0xC0F3AD80u, 0xC0F3AD90u, 0xC0F3AD98u, 0xC0F3ADA4u, 0xC0F3ADB8u, 0xC0F3AE48u, 0xC0F3AE4Cu, 0xC0F3AE5Cu,
    0xC0F3AE68u, 0xC0F3AE6Cu, 0xC0F3AEC0u, 0xC0F3AED0u, 0xC0F3AED8u, 0xC0F3AEE4u, 0xC0F3AEF8u, 0xC0F3AF88u,
    0xC0F3AF8Cu, 0xC0F3AF9Cu, 0xC0F3AFA8u, 0xC0F3AFACu, 0xC0F43000u, 0xC0F43010u, 0xC0F43018u, 0xC0F43024u,
    0xC0F43038u, 0xC0F430C8u, 0xC0F430CCu, 0xC0F430DCu, 0xC0F430E8u, 0xC0F430ECu, 0xC0F43140u, 0xC0F43150u,
    0xC0F43158u, 0xC0F43164u, 0xC0F43178u, 0xC0F43208u, 0xC0F4320Cu, 0xC0F4321Cu, 0xC0F43228u, 0xC0F4322Cu,
    0xC0F43280u, 0xC0F43290u, 0xC0F43298u, 0xC0F432A4u, 0xC0F432B8u, 0xC0F43348u, 0xC0F4334Cu, 0xC0F4335Cu,
    0xC0F43368u, 0xC0F4336Cu, 0xC0F3A000u, 0xC0F3A040u, 0xC0F3A048u, 0xC0F3A05Cu, 0xC0F3A098u, 0xC0F3A0B4u,
    0xC0F3A0BCu, 0xC0F3A138u, 0xC0F3A400u, 0xC0F3A700u, 0xC0F3A710u, 0xC0F3A718u, 0xC0F3A72Cu, 0xC0F3A764u,
    0xC0F3A780u, 0xC0F3A788u, 0xC0F3A824u, 0xC0F3AA1Cu, 0xC0F39000u, 0xC0F39038u, 0xC0F39040u, 0xC0F39054u,
    0xC0F3908Cu, 0xC0F390A8u, 0xC0F390B0u, 0xC0F39124u, 0xC0F3931Cu, 0xC0F39480u, 0xC0F39490u, 0xC0F39498u,
    0xC0F394ACu, 0xC0F394E4u, 0xC0F39500u, 0xC0F39508u, 0xC0F395A4u, 0xC0F3979Cu, 0xC0F39900u, 0xC0F39910u,
    0xC0F39918u, 0xC0F3992Cu, 0xC0F39964u, 0xC0F39980u, 0xC0F39988u, 0xC0F39A00u, 0xC0F39C00u, 0xC0F39DD8u,
    0xC0F39E0Cu, 0xC0F39E40u, 0xC0F39E74u, 0xC0F39EA8u, 0xC0F39EDCu, 0xC0F39F10u, 0xC0F39F44u, 0xC0F3ABD8u,
    0xC0F3AC0Cu, 0xC0F3AC40u, 0xC0F3AC74u, 0xC0F3ACA8u, 0xC0F3ACDCu,
};
#define UTAB_N ((int)(sizeof(utab)/sizeof(utab[0])))

static void utab_write(void)
{
    FILE *f = FIO_CreateFile(log_path("UNITS.TXT"));
    if (!f) return;
    static char b[3000]; int n = 0;
    n = snprintf(b, sizeof(b),
        "# B1319 SONDA JEDNOTEK z ROM tabulky 0xFF91A6B0 (109 bloku, ciste cteni)\n"
        "# rodiny: C0F39xxx=35  C0F3Axxx=44  C0F43xxx=30\n"
        "# U <blok> <off> <hodnota> <hi> <lo> <dV> <dH> <dH4>   (dV vs 1273, dH vs 1904)\n"
        "# vypisuji se jen NENULOVA slova (shadow = jen to, co proslo engiem)\n");
    FIO_WriteFile(f, b, n); n = 0;
    static const int offs[] = { 0, 4, 8, 0xC, 0x10, 0x18 };
    int nonzero = 0;
    for (int i = 0; i < UTAB_N; i++) {
        for (int q = 0; q < (int)(sizeof(offs)/sizeof(offs[0])); q++) {
            uint32_t reg = utab[i] + (uint32_t)offs[q];
            uint32_t v   = (uint32_t)shamem_read(reg);
            if (!v || v == 0xFFFFFFFFu) continue;
            nonzero++;
            int hi = (int)(v >> 16), lo = (int)(v & 0xFFFFu);
            n += snprintf(b + n, sizeof(b) - (unsigned)n,
                "U %08x +%02x %08x %d %d %d %d %d\n",
                (unsigned)utab[i], offs[q], (unsigned)v, hi, lo,
                hi - 1273, lo - 1904, lo - 476);
            if (n > (int)sizeof(b) - 90) { FIO_WriteFile(f, b, n); n = 0; }
        }
    }
    n += snprintf(b + n, sizeof(b) - (unsigned)n,
        "# celkem nenulovych slov: %d z %d ctenych\n",
        nonzero, UTAB_N * (int)(sizeof(offs)/sizeof(offs[0])));
    if (n) FIO_WriteFile(f, b, n);
    FIO_CloseFile(f);
}

/* B1423 — vlastni soubor, at se to nevejde do sdileneho `b[3000]`
 * ⇒ [[feedback_log_buffer_pretekl_a_blok_zmizel]] */
static void ssd_write(void)
{
    ssd_wr_t = (uint32_t)get_ms_clock(); ssd_wr_n++;
    FILE *f = FIO_CreateFile(log_path("SSD.TXT"));
    if (!f) return;
    static char b[2600]; int n = 0;
    n = snprintf(b, sizeof(b),
        "# BUILD " BUILD_ID " SSD=%d ssdret=%d\n"
        "# develop deskriptor 0x1F0 na obj+8, cteny ZA SetSsDevelopPathParam @0xFF183EBC\n"
        "# hits=%d vzorku=%d substituci=%d bad_handle=%d last_handle=%x\n"
        "# SONDA psala v t=%d ms (zapis c. %d) · ds=%d 6804=%x\n"
        "#   >>> hits=0 pri malem t = SNIMEK, NE MERENI. Vyhodnocovat jen kdyz t > 10000 ms.\n"
        "# substituce: pre=%x post=%x v t=%d ms  (pre!=post ⇒ zapis DOSEDL)\n"
        "# B1428 wait=%d skip=%d | 1155C v okamziku substituce=%x  1154C=%x\n"
        "#   (skip>0 & sub=0 => SetParam strilel jen PRED prepoctem: vyskoc z 1x3 a zpet)\n"
        "# ROM slot k1 @0xFF93FAA0: +0x144=+0x164=+0x188=0x4FA(1274), +0x13C=+0x150=0x770(1904)\n"
        "# OFF: 000 004 028 13C 144 150 15C 164 168 16C 170 184 188 194 19C 1DC\n",
        (int)ssd_run, (int)ssd_ret, (int)ssd_hits, (int)ssd_ns,
        (int)ssd_sub, (int)ssd_bad, (unsigned)ssd_last,
        (int)ssd_wr_t, (int)ssd_wr_n, (int)lv_dispsize, (unsigned)shamem_read(0xC0F06804u),
        (unsigned)ssd_pre, (unsigned)ssd_post, (int)ssd_t_sub,
        (int)ssd_wait, (int)ssd_skip, (unsigned)ssd_l55, (unsigned)ssd_l54);
    for (uint32_t i = 0; i < ssd_ns; i++) {
        if (n > (int)sizeof(b) - 400) break;
        n += snprintf(b + n, sizeof(b) - (unsigned)n,
            "S %d t=%d ds=%d 6804=%x r4=%x h1=%x h2=%x gate=%x mode=%x\n",
            (int)i, (int)ssd_t[i], (int)ssd_ds[i], (unsigned)ssd_r68[i],
            (unsigned)ssd_r4[i], (unsigned)ssd_h1[i], (unsigned)ssd_h2[i],
            (unsigned)ssd_gate[i], (unsigned)ssd_mode[i]);
        n += snprintf(b + n, sizeof(b) - (unsigned)n, "F %d", (int)i);
        for (uint32_t k = 0; k < SSD_F; k++)
            n += snprintf(b + n, sizeof(b) - (unsigned)n, " %x", (unsigned)ssd_f[i][k]);
        n += snprintf(b + n, sizeof(b) - (unsigned)n, "\nP %d", (int)i);
        for (uint32_t k = 0; k < 10u; k++)
            n += snprintf(b + n, sizeof(b) - (unsigned)n, " %x", (unsigned)ssd_pyr[i][k]);
        n += snprintf(b + n, sizeof(b) - (unsigned)n, "\n");
    }
    /* Znovu-cteni TEZE struktury na konci behu: zmenil ji nekdo po memcpy? */
    if (ssd_last && n < (int)sizeof(b) - 300) {
        uint32_t d = ssd_last + 8u;
        n += snprintf(b + n, sizeof(b) - (unsigned)n, "L gate=%x mode=%x",
                      (unsigned)MEM(ssd_last + 0x214u), (unsigned)MEM(ssd_last + 0x20Cu));
        for (uint32_t k = 0; k < SSD_F; k++)
            n += snprintf(b + n, sizeof(b) - (unsigned)n, " %x", (unsigned)MEM(d + ssd_off[k]));
        n += snprintf(b + n, sizeof(b) - (unsigned)n, "\n");
    }
    FIO_WriteFile(f, b, n);
    FIO_CloseFile(f);
}

static void pl_write(void)
{
    FILE *f = FIO_CreateFile(log_path("PAYLOAD.TXT"));
    if (!f) return;
    static char b[3000]; int n = 0;   /* B1301: bylo 1600 — radky `# DG` se usekavaly */
    n = snprintf(b, sizeof(b),
        "# BUILD " BUILD_ID "  SSD=%d ssdret=%d BNC=%d LSZ=%d  SWR=%d RUN=%d DECIM=%d VBUF=%d VSZ=%d E24=%d PROD=%d PV=%d PVIN=%d HDSZ=%d O1S=%d BIN=%d\n"
        "# BUILD F42=%d F42W=%d p9r_sel=%d  (F42=1 sken; F42W=1 => 42014/4204C na V=2340; p9r_sel=0 => par VYP)\n"
        "# INST vbufret=%d vbtret=%d  (!= 0 => hook NENI nainstalovan a VBUF/VSZ je LEZ)\n"
        "# B1252 PAYLOAD — ICU strana (jen cteni). Modul EekoRawToSsrawToYuvPath.c\n"
        "# hdsz = (g_config+0x144 << 16) | 2*(g_config+0x150)\n"
        "# X1/1x3: 1274 a 1904   |   x5: 768 a 1152\n"
        "# H idx addr hits bad ret ptr_X1 ptr_x5 t_X1 t_x5\n",
        (int)ssd_run, (int)ssd_ret, (int)bnc_run, (int)lsz_run,
        (int)swr_run, (int)decim_run, (int)DECIM_ON, (int)VBUF_ON, (int)VSZ_ON, (int)E24_ON, (int)PROD_ON,
        (int)PV_ON, (int)PVIN_ON, (int)HDSZ_ON, (int)O1S_ON, (int)BIN_ON,
        (int)f42_run, (int)f42w_run, (int)p9r_sel,
        (int)vbuf_ret, (int)vbt_ret);
    if (n) { FIO_WriteFile(f, b, n); n = 0; }
    /* ══ B1430 — ZIVY snimek LESRSZ konfigurace, HNED NA ZACATKU logu ═══════ */
    n += snprintf(b + n, sizeof(b) - (unsigned)n,
        "# LRM B1430 zivy snimek (task 150 ms, ZA BEHU LV — ne pri bourani cesty)\n"
        "# LRM adresy z dekompilace: p5=%x p6=%x sirka=%x vyska=%x\n"
        "# LRM ocekavano nativne: p5=27d(637) p6=280(640) sirka=770(1904) vyska=4fa(1274)\n"
        "# LRM   a z toho 11548=1 (p5<p6 = UPSCALE), 1154c=27d0280, 1155c=4f9076f\n"
        "# LRM   vzorku=%d | okno 0x0005E3F0 snimek v t=%d ms:\n",
        (unsigned)LRM_P5, (unsigned)LRM_P6, (unsigned)LRM_W, (unsigned)LRM_H,
        (int)lrm_n, (int)lrm_win_t);
    if (n) { FIO_WriteFile(f, b, n); n = 0; }
    for (uint32_t q = 0; q < 24u; q += 8u) {
        n += snprintf(b + n, sizeof(b) - (unsigned)n, "LRMW %x:", (unsigned)(0x0005E3F0u + q * 4u));
        for (uint32_t k = 0; k < 8u && q + k < 24u; k++)
            n += snprintf(b + n, sizeof(b) - (unsigned)n, " %x", (unsigned)lrm_win[q + k]);
        n += snprintf(b + n, sizeof(b) - (unsigned)n, "\n");
        if (n) { FIO_WriteFile(f, b, n); n = 0; }
    }
    /* ══ B1431 — I15 ring NAHORE. Sbira se uz od B1229, ale tiskl se az na konci
     * READERu (zdroj ř. 7997) — a ten se v B1429 utnul uvnitř A0X (ř. 7914),
     * takze by se prave tenhle blok ztratil.
     * Klicove je `ca` = VOLAJICI blokoveho zapisu na C0F11548. Ghidra nasla
     * 12 volajicich `FUN_0068b91c`; `ca` rekne, KTERY z nich je ten od LV,
     * a tim i kde lezi jeho struktura (0x0005E4xx z FUN_0050fc64 je za behu
     * NULOVA — zmereno B1430, 40 vzorku ⇒ to neni nase instance).
     * Zapis se VYNUTI prujezdem x5: tam je 11548 = 0x80000000 (bypass),
     * v X1 = 1, takze se blok MUSI prepsat. */
    n += snprintf(b + n, sizeof(b) - (unsigned)n,
        "# I15 blokove zapisy na C0F115xx: n=%d  (ca = VOLAJICI; 0 => x5 prujezd nebyl)\n"
        "# I15 poradi slov: 11548 1154c 11550 11554 11558 1155c 11560 11564\n", (int)i15_n);
    for (uint32_t q = 0; q < I15_RING && q < i15_n; q++) {
        n += snprintf(b + n, sizeof(b) - (unsigned)n,
            "I15 %d t=%d ds=%d base=%x ca=%x | %x %x %x %x %x %x %x %x\n",
            (int)q, (int)i15_ms[q], (int)i15_ds[q], (unsigned)i15_base[q], (unsigned)i15_ca[q],
            (unsigned)i15_w[q][0],(unsigned)i15_w[q][1],(unsigned)i15_w[q][2],(unsigned)i15_w[q][3],
            (unsigned)i15_w[q][4],(unsigned)i15_w[q][5],(unsigned)i15_w[q][6],(unsigned)i15_w[q][7]);
        if (n) { FIO_WriteFile(f, b, n); n = 0; }
    }
    n += snprintf(b + n, sizeof(b) - (unsigned)n,
        "# LRM t ds 6804 p5 p6 sirka vyska 11548 1154c 1155c | idx row0 tp5 tp6\n"
        "# LRM   tp5/tp6 = ZIVY radek 0x01E4C284 + g_config[0]*0x38, pole +0x08 / +0x0C\n"
        "# LRM   vystup = vstup * tp6/tp5 ; tp6<tp5 => 11548=0 (down), tp5<tp6 => 1 (up)\n"
        "# LRM   ocekavano nativne: idx=1 tp5=27d(637) tp6=280(640) => 11548=1 1154c=27d0280\n");
    if (n) { FIO_WriteFile(f, b, n); n = 0; }
    n += snprintf(b + n, sizeof(b) - (unsigned)n,
        "# TE2R B1433 zapis POMERU do te2 radku: run=%d n=%d row=%x t=%d\n"
        "# TE2R   +0x18 %d -> %d   +0x1C %d -> %d   (pre!=post ⇒ zapis DOSEDL)\n"
        "# TE2R   ocekavano: 1154c=27d0492, 11548=0, 11558=1273 (= vystup 1274)\n"        "# TE2R   POZOR: v techto formatech NEPOUZIVAT procenta — ML snprintf na nej spotrebuje\n"        "# TE2R   argument a posune cely zbytek bloku (stalo se v B1435)\n"
        "# TE2R   n=0 => klic nesedel (radek uz nebyl 640/637) nebo hradlo nepustilo\n"
        "# P9R B1440 BILALUV PAR: sel=%d n=%d t=%d val=%d (RAW_V-1=2401 + recover)\n"
        "#   predloha 0003260C: %x -> %x   |   C0F08184: %x -> %x\n"
        "#   (obe pre!=post => PAR DOSEDL; n=0 => hradlo nepustilo)\n"
        "# P84 B1437 primy zapis C0F08184: n=%d t=%d val=%d | pre=%x -> post=%x\n"
        "#   (pre=525 post=961 => DOSEDLO; post=525 => zapis se nechytil, jako B1254)\n"
        "# AFT B1435 dump PO prevzeti pomeru: seen=%d t=%d done=%d | 1154c=%x 11558=%d\n"
        "# AFT   1155c=%x hdsz=%x | kompozitor 3B0D8=%x 3B0DC=%x\n"
        "# AFT   te2 vstup +0x08: %d -> %d\n"
        "# AFT   008_A.yuv = LCD nahled, 009_DEV.yuv = develop buffer, OBA az po zmene\n"
        "# AFT   done=0 => EEKO pomer neprevzalo (chybel prujezd x5?) nebo LV skoncilo driv\n",
        (int)te2r_run, (int)te2r_n, (unsigned)te2r_row, (int)te2r_t,
        (int)te2r_pre6, (int)te2r_post6, (int)te2r_pre5, (int)te2r_post5,
        (int)p9r_sel, (int)p9r_n, (int)p9r_t, (int)p9r_val,
        (unsigned)p9r_yb_pre, (unsigned)p9r_yb_post, (unsigned)p9r_84_pre, (unsigned)p9r_84_post,
        (int)p84w_n, (int)p84w_t, (int)p84w_val, (unsigned)p84w_pre, (unsigned)p84w_post,
        (int)aft_seen, (int)aft_t, (int)aft_done, (unsigned)aft_1154c, (int)aft_11558,
        (unsigned)aft_1155c, (unsigned)aft_hdsz, (unsigned)aft_d8, (unsigned)aft_dc,
        (int)te2r_prei, (int)te2r_posti);
    for (uint32_t q = 0; q < lrm_n && q < LRM_N; q++) {
        n += snprintf(b + n, sizeof(b) - (unsigned)n, "LRM %d %d %x %x %x %x %x %x %x %x | %x %x %x %x\n",
            (int)lrm_t[q], (int)lrm_ds[q], (unsigned)lrm_68[q],
            (unsigned)lrm_p5[q], (unsigned)lrm_p6[q], (unsigned)lrm_w[q], (unsigned)lrm_h[q],
            (unsigned)lrm_48[q], (unsigned)lrm_4c[q], (unsigned)lrm_5c[q],
            (unsigned)lrm_ix[q], (unsigned)lrm_r0[q], (unsigned)lrm_p5t[q], (unsigned)lrm_p6t[q]);
        if (n > (int)sizeof(b) - 200) { FIO_WriteFile(f, b, n); n = 0; }
    }
    if (n) { FIO_WriteFile(f, b, n); n = 0; }
    for (int i = 0; i < PL_N; i++)
        n += snprintf(b + n, sizeof(b) - (unsigned)n, "H %d %x %d %d %d %x %x %d %d\n",
            i, (unsigned)pl_a[i], (int)pl_hits[i], (int)pl_bad[i], (int)pl_ret[i],
            (unsigned)pl_ptr[i][0], (unsigned)pl_ptr[i][1],
            (int)pl_t[i][0], (int)pl_t[i][1]);
    /* B1338 — co proslo engio chokepointem (jen cteni).
     * 🐛 B1339: v B1338 se tenhle blok NEVYTISKL — kotva pro vlozeni byla
     * komentar, ktery v souboru neexistoval, a muj `assert s != o` to nechytil,
     * protoze pred tim uz prosla jina zmena. Data se sbirala, jen nebyla videt.
     * ⇒ [[feedback_assert_musi_krylt_KAZDOU_zmenu]] */
    if (n) { FIO_WriteFile(f, b, n); n = 0; }
    n += snprintf(b + n, sizeof(b) - (unsigned)n,
        "# EW pocty: 1A00C=%d 11394=%d 1155C=%d 1A008=%d 1A01C=%d 11398=%d"
        " | 08030=%d 08038=%d 08024=%d\n"
        "# EW slot na (registr, rezim): registr 6804 hodnota zapisu t_posl  (B1348)\n",
        (int)ew_cnt[0], (int)ew_cnt[1], (int)ew_cnt[2],
        (int)ew_cnt[3], (int)ew_cnt[4], (int)ew_cnt[5],
        (int)ew_cnt[6], (int)ew_cnt[7], (int)ew_cnt[8]);
    for (int i = 0; i < 9; i++) {
        for (int m = 0; m < ew_mc[i]; m++) {
            n += snprintf(b + n, sizeof(b) - (unsigned)n,
                "EW %x  6804=%x  hodnota=%x (%d dec)  zapisu=%d  t_posl=%d\n",
                (unsigned)ew_reg[i], (unsigned)ew_m68[i][m], (unsigned)ew_mv[i][m],
                (int)ew_mv[i][m], (int)ew_mn[i][m], (int)ew_mt[i][m]);
            if (n > (int)sizeof(b) - 200) { FIO_WriteFile(f, b, n); n = 0; }
        }
    }

    /* B1335 — sonda VRAM_StartVramPath: syrove argumenty, zadna interpretace */
    if (n) { FIO_WriteFile(f, b, n); n = 0; }
    n += snprintf(b + n, sizeof(b) - (unsigned)n,
        "# VSP ret=%d hitu=%d rezimu=%d @%x  (B1336: slot na kazdy odlisny 6804, drzi POSLEDNI vzorek)\n"
        "# VSP legenda: p1 = [7][8][9e][9f][a0][a1][a2][a3][a4][a7][a8][a9][aa][a5]\n"
        "# VSP          p2 = [0..11]   p3 = +14,+39c,+39e,+3a0,+3a2   (deadbeef = neplatny ptr)\n",
        (int)vsp_ret, (int)vsp_hits, (int)vsp_n, (unsigned)VSP_ADDR);
    for (int q = 0; q < vsp_n; q++) {
        n += snprintf(b + n, sizeof(b) - (unsigned)n,
            "VSP %d 6804=%x volani=%d t_posl=%d r0=%x r1=%x r2=%x\nVSP%d p1", q,
            (unsigned)vsp_68[q], (int)vsp_cnt[q], (int)vsp_t[q],
            (unsigned)vsp_r0[q], (unsigned)vsp_r1[q], (unsigned)vsp_r2[q], q);
        for (int i = 0; i < 14; i++)
            n += snprintf(b + n, sizeof(b) - (unsigned)n, " %x", (unsigned)vsp_p1[q][i]);
        n += snprintf(b + n, sizeof(b) - (unsigned)n, "\nVSP%d p2", q);
        for (int i = 0; i < 12; i++)
            n += snprintf(b + n, sizeof(b) - (unsigned)n, " %x", (unsigned)vsp_p2[q][i]);
        n += snprintf(b + n, sizeof(b) - (unsigned)n, "\nVSP%d p3", q);
        for (int i = 0; i < 5; i++)
            n += snprintf(b + n, sizeof(b) - (unsigned)n, " %x", (unsigned)vsp_p3[q][i]);
        /* B1337 — siroky sken; index je absolutni, at jde delta cist primo */
        n += snprintf(b + n, sizeof(b) - (unsigned)n, "\nVSP%d w1[90..af]", q);
        for (int i = 0; i < 32; i++)
            n += snprintf(b + n, sizeof(b) - (unsigned)n, " %x", (unsigned)vsp_w1[q][i]);
        n += snprintf(b + n, sizeof(b) - (unsigned)n, "\nVSP%d w2[0..f]", q);
        for (int i = 0; i < 16; i++)
            n += snprintf(b + n, sizeof(b) - (unsigned)n, " %x", (unsigned)vsp_w2[q][i]);
        n += snprintf(b + n, sizeof(b) - (unsigned)n, "\n");
        if (n > (int)sizeof(b) - 400) { FIO_WriteFile(f, b, n); n = 0; }
    }

    /* B1330 — casova osa na jeden radek; prezije pretoceni logu */
    n += snprintf(b + n, sizeof(b) - (unsigned)n,
        "# PVTL cas_ds:1A00C:11394:1155C:rot:je1x3  (rot 0 = LV nerotuje)\n# PVTL");
    for (int q = 0; q < pvtl_n; q++)
        n += snprintf(b + n, sizeof(b) - (unsigned)n, " %d:%x:%x:%x:%d:%d",
            (int)pvtl_t[q], (unsigned)pvtl_a[q], (unsigned)pvtl_q[q],
            (unsigned)pvtl_c[q],                       /* B1352 */
            (int)pvtl_r[q], (int)pvtl_m[q]);
    n += snprintf(b + n, sizeof(b) - (unsigned)n, "\n");
    /* B1370 — histogram kanalu `SetEDmac`. Sbira se uz od B1237 (`sedh_*`),
     * ale NIKDY se netiskl — a pritom `SED hits=12342` za beh ⇒ tady je videt,
     * ktery kanal nese develop-OUT a na jakou adresu, misto hadani u `C0F04A08`
     * (ten se v 1x3 pise **jednou** a `C0F04A10` **vubec**, B1369). */
    /* B1371 — `r2` NENI adresa bufferu, ale **ukazatel na deskriptor**
     * (`SetEDmac(ch, ?, struct, flags)`; hodnoty `0x325c0`, `0x17cf28`, ... jsou
     * male = RAM struktury). Adresa bufferu lezi UVNITR te struktury
     * (stara pamet: `EDMAC_9_Vertical_1 = struct + 0x20`).
     * ⇒ vypsat prvnich 16 slov deskriptoru u kanalu, ktere se pisou per-snimek.
     * Nejaktivnejsi je **ch24 (0x18)** — 2113 volani a jediny tvrde overeny
     * kanal na 5D3 (B1237). ⇒ [[project_B1370_SEDH_ch24_je_kandidat_2026_09_02]] */
    /* B1382 — deskriptory ch0x18 (skutecny HIV) vsech peti LV cest. Adresy z ROM
     * (literaly v LVx*_StartPreproPath, roztec 0x2C, poradi [0B, 18-H1st, 18-final, 12, list]).
     * Lezi v neinicializovane RAM ⇒ staticky se necetly, odsud ano. PASIVNE.
     * Layout deskriptoru (overen z 5D3 kodu FUN_000124C4):
     *   +00 off1a +04 off1b +08 off2a +0C off2b +10 off3
     *   +14 xa +18 xb +1C ya +20 yb(=radku-1) +24 xn +28 yn                      */
    /* ══ B1383 — ČTECÍ KANÁL DEVELOP BUFFERU: C0F26500 (PASIVNĚ) ═══════════════
     * ROM analýza našla spotřebitele: EDMAC kanál `C0F26500`, programovaný
     * `FUN_005067E0 @0xFF5067E0` blokovým `EngDrvOuts FUN_00290DA4`.
     * Živý důkaz (`old-20260819-113047/pt0002_009_P.log`):
     *   `c0f26508 = 0ee00000 / 0a000000  lr=01e15571` (double buffer, EEKO fn_01e15178)
     * a zapisovatel `C0F04A00` má adresu `0x0EDFF120 = 0x0EE00000 − 3808`
     * ⇒ čtenář startuje na řádku 0 a bere 1274 řádků SOUVISLE = ořez odshora.
     * 🔑 `C0F26518` = off1b = **pitch mínus šířka**, samostatný registr;
     *    krok řádku = `xb + off1b`, `xb = C0F26510 lo16 = 3808`.
     *    `off1b = 0` je rozhodnutí kódu (`FUN_0069375C` posílá totéž pole jako
     *    pitch i xb), NE HW omezení — Canonovy pair-listy mají `off1b != 0`
     *    (ROM 0x935CE4: 574+8778 = 616+8736 = 9352 ✓).
     * 🔑 Deskriptor se **nepřepisuje per snímek**: v 26k MMIO logu je
     *    `2650c/10/14/18` zapsáno **0×**, `26508` 472× ⇒ jednorázový zápis má šanci držet.
     * Tenhle blok jen ČTE. */
    {
        n += snprintf(b + n, sizeof(b) - (unsigned)n,
            "# KOH t=%d | zapisovatel C0F04A08: %d ruznych (%x %x %x %x)"
            " | ctenar C0F26508: %d ruznych (%x %x %x %x)\n"
            "# O1S casova rada off1b (stupen: hodnota, cas, ruznych 26508, ruznych 26518, prvni 08, prvni 18)\n"
            "# O1S 0 (ref)  :%d t=%d n08=%d n18=%d f08=%x f18=%x\n"
            "# O1S 1 (+0,4s):%d t=%d n08=%d n18=%d f08=%x f18=%x\n"
            "# O1S 2 (pozd B):%d t=%d n08=%d n18=%d f08=%x f18=%x\n"
            "# O1S 3 (pozd C):%d t=%d n08=%d n18=%d f08=%x f18=%x   (n08>1 = strida se buffer; n18>1 = nekdo nam off1b prepisuje)\n"
            "# O1SW zapis t=%d | C0F26518 %x -> %x (ceka se 0 -> ee0) "
            "| C0F26510 %x -> %x (ceka se 4f90ee0 -> 27c0ee0)\n"
            "# KOHP dvojice (zapis|cteni) po 8 ms, 24 vzorku:\n# KOHP",
            (int)koh_t,
            (int)koh_nw, (unsigned)koh_wv[0], (unsigned)koh_wv[1], (unsigned)koh_wv[2], (unsigned)koh_wv[3],
            (int)koh_nr, (unsigned)koh_rv[0], (unsigned)koh_rv[1], (unsigned)koh_rv[2], (unsigned)koh_rv[3],
            (int)o1s_val[0], (int)o1s_ms[0], (int)o1s_n8[0], (int)o1s_n18[0], (unsigned)o1s_f8[0], (unsigned)o1s_f18[0],
            (int)o1s_val[1], (int)o1s_ms[1], (int)o1s_n8[1], (int)o1s_n18[1], (unsigned)o1s_f8[1], (unsigned)o1s_f18[1],
            (int)o1s_val[2], (int)o1s_ms[2], (int)o1s_n8[2], (int)o1s_n18[2], (unsigned)o1s_f8[2], (unsigned)o1s_f18[2],
            (int)o1s_val[3], (int)o1s_ms[3], (int)o1s_n8[3], (int)o1s_n18[3], (unsigned)o1s_f8[3], (unsigned)o1s_f18[3],
            (int)o1s_wr_ms, (unsigned)o1s_pre, (unsigned)o1s_post,
            (unsigned)o1s_pre10, (unsigned)o1s_post10);
    for (int q = 0; q < 24; q++)
        n += snprintf(b + n, sizeof(b) - (unsigned)n, " %x|%x", (unsigned)koh_w[q], (unsigned)koh_r[q]);
    n += snprintf(b + n, sizeof(b) - (unsigned)n, "\n");
    if (n) { FIO_WriteFile(f, b, n); n = 0; }
    n += snprintf(b + n, sizeof(b) - (unsigned)n,
            /* B1392 OPRAVA: tady predtim visel CELY seznam argumentu pro predchozi
             * snprintf, jehoz format ho nemel — takze `# O1S` tiskl zasobnik
             * (`t=125331962`, `n18=1323302912`) a `# KOHP` se uriznulo uprostred
             * radku. Format teto vety zadny `%` nema, takze zadne argumenty nebere. */
            "# RDCH ctenar C0F26500 (00=start 04=flags 08=adr 0C=xn|yn 10=xb|yb"
            " 14=xa|ya 18=off1b 1C=off2b 20=off1a 24=off2a 28=off3)\n# RDCH");
        for (uint32_t w = 0; w <= 0x28u; w += 4u)
            n += snprintf(b + n, sizeof(b) - (unsigned)n, " %x:%x",
                (unsigned)(0x500u + w), (unsigned)shamem_read(0xC0F26500u + w));
        n += snprintf(b + n, sizeof(b) - (unsigned)n,
            "\n# RDCHA ch0x0A C0F04A00:");
        for (uint32_t w = 0; w <= 0x28u; w += 4u)
            n += snprintf(b + n, sizeof(b) - (unsigned)n, " %x:%x",
                (unsigned)(0xA00u + w), (unsigned)shamem_read(0xC0F04A00u + w));
        n += snprintf(b + n, sizeof(b) - (unsigned)n, "\n");
        if (n) { FIO_WriteFile(f, b, n); n = 0; }
    }
    {
        static const uint32_t hivd[5] = { 0x325ECu, 0x327E0u, 0x329D8u, 0x32BD0u, 0x32F5Cu };
        static const char *hivn[5] = { "LVx1", "Ta10", "LVx5", "LVx10", "60fps" };
        n += snprintf(b + n, sizeof(b) - (unsigned)n,
            "# HIVD deskriptory ch0x18 (off1a off1b off2a off2b off3 xa xb ya yb xn yn)\n");
        for (int q = 0; q < 5; q++) {
            n += snprintf(b + n, sizeof(b) - (unsigned)n, "HIVD %-5s @%x:", hivn[q], (unsigned)hivd[q]);
            for (int w = 0; w < 11; w++)
                n += snprintf(b + n, sizeof(b) - (unsigned)n, " %x", (unsigned)MEM(hivd[q] + 4u * (uint32_t)w));
            n += snprintf(b + n, sizeof(b) - (unsigned)n, "\n");
            if (n) { FIO_WriteFile(f, b, n); n = 0; }
        }
    }
    n += snprintf(b + n, sizeof(b) - (unsigned)n,
        "# ADTG 1x3 (pasivni, z crop_rec adtg_hooku): 0x2800C skip=%d hits=%d | 0x28178=%d 0x282F8=%d | prosel regs=%d\n"
        "   (3x3 nativ: skip=2 = 1080p. adtg_gui to zmerit NEUMI - patchuje tutez fn 0x11640 a shodi 1x3)\n"
        "# ED9V on=%d | videl=%d subs=%d | nativ=%x po=%x  (ceka se nativ 437 -> %x)"
        "   <- druha pulka Bilalova paru, MMIO `08184` sam nestaci\n",
        (int)(&b1380_skip ? b1380_skip : 0), (int)(&b1380_hits ? b1380_hits : 0),
        (int)(&b1380_lc1 ? b1380_lc1 : 0), (int)(&b1380_lc2 ? b1380_lc2 : 0), (int)(&b1380_seen ? b1380_seen : 0),
        (int)E9V_ON, (int)e9v_seen, (int)e9v_subs,
        (unsigned)e9v_nat, (unsigned)e9v_after, (unsigned)E9V_YA);
    if (n) { FIO_WriteFile(f, b, n); n = 0; }
    n += snprintf(b + n, sizeof(b) - (unsigned)n,
        "# SEDH kanaly SetEDmac (ch: pocet, r2 = UKAZATEL NA DESKRIPTOR, priznak r3)\n");
    for (uint32_t ch = 0; ch < 32u; ch++) {
        if (!sedh_n[ch]) continue;
        n += snprintf(b + n, sizeof(b) - (unsigned)n,
            "SEDH ch=%d n=%d r2=%x fl=%x\n",
            (int)ch, (int)sedh_n[ch], (unsigned)sedh_r2[ch], (unsigned)sedh_fl[ch]);
        if (n > (int)sizeof(b) - 300) { FIO_WriteFile(f, b, n); n = 0; }
    }
    if (n) { FIO_WriteFile(f, b, n); n = 0; }
    /* B1371 — obsah deskriptoru u per-snimkovych kanalu (hledame adresu bufferu) */
    for (uint32_t ch = 0; ch < 32u; ch++) {
        if (!sedh_r2[ch]) continue;   /* B1381: staci platny deskriptor, i par hitu */
        n += snprintf(b + n, sizeof(b) - (unsigned)n, "SEDD ch=%d(%#x) n=%d @%x:",
            (int)ch, (unsigned)ch, (int)sedh_n[ch], (unsigned)sedh_r2[ch]);
        for (int w = 0; w < 16; w++)
            n += snprintf(b + n, sizeof(b) - (unsigned)n, " %x", (unsigned)MEM(sedh_r2[ch] + 4u * (uint32_t)w));
        n += snprintf(b + n, sizeof(b) - (unsigned)n, "\n");
        if (n) { FIO_WriteFile(f, b, n); n = 0; }
    }
    n += snprintf(b + n, sizeof(b) - (unsigned)n,
        "# HDB2 on=%d cil=%x | C0F04A08 sub=%d (nativ pred=%x) | C0F04A10 videl=%d nativ=%x"
        "   (potreba %x = 2340x3808; A10 se zatim JEN cte)\n",
        (int)HDB2_ON, (unsigned)HDB2_ADDR, (int)a08_sub, (unsigned)hdb2_pre,
        (int)a10_seen, (unsigned)hdb2_a10, (unsigned)HD_NEED);
    if (n) { FIO_WriteFile(f, b, n); n = 0; }

    /* B1352 — vlastni blok, vlastni bezpodminecny flush pred i po
     * ([[feedback_log_buffer_pretekl_a_blok_zmizel]]); zamerne NENI soucasti
     * velkeho `snprintf`, aby nemohl posunout poradi argumentu
     * ([[feedback_argumenty_v_poradi_formatu]]). */
    if (n) { FIO_WriteFile(f, b, n); n = 0; }
    /* B1357 — alokator LV bufferu, vlastni blok + vlastni flush */
    n += snprintf(b + n, sizeof(b) - (unsigned)n,
        "# VBUF ret=%d hitu=%d ruznych=%d | case0x6 = base 4ee00000 size 4a2000 = 1275 radku"
        "  (V=2340 potrebuje 87f780; 0x6+0x7 souvisle = 944000 ⇒ VEJDE SE)\n",
        (int)vbuf_ret, (int)vb_hits, (int)vb_n);
    for (uint32_t q = 0; q < vb_n; q++)
        n += snprintf(b + n, sizeof(b) - (unsigned)n,
            "VBUF base=%x size=%x konec=%x n=%d pool=%x sel=%x%s\n",
            (unsigned)vb_base[q], (unsigned)vb_size[q],
            (unsigned)(vb_base[q] + vb_size[q]), (int)vb_cnt[q],
            (unsigned)vb_r12[q], (unsigned)vb_lr[q],
            vb_base[q] == 0x4EE00000u ? "   <- case 0x6 = LV PREVIEW" :
            vb_base[q] == 0x4F2A2000u ? "   <- case 0x7 = soused" : "");
    n += snprintf(b + n, sizeof(b) - (unsigned)n,
        "# VBR on=%d ok=%d try=%d via=%d (1=shoot 2=srm) | chunk=%x raw=%x  (potreba %x)\n"
        "# VBR cile: %x %x %x  size=%x | sub=%d/%d/%d t_posl=%d\n",
        (int)VBR_ON, (int)vbr_ok, (int)vbr_try, (int)vbr_via,
        (unsigned)vbr_got, (unsigned)vbr_raw, (unsigned)VBR_NEED,
        (unsigned)vbr_to[0], (unsigned)vbr_to[1], (unsigned)vbr_to[2], (unsigned)VBR_ONE,
        (int)vbr_sub[0], (int)vbr_sub[1], (int)vbr_sub[2], (int)vbr_last);
    n += snprintf(b + n, sizeof(b) - (unsigned)n,
        "# VBT ret=%d hitu=%d ruznych=%d  (spolecny tail = VSECHNY ostatni case; selektor = idx+7)\n",
        (int)vbt_ret, (int)vbt_hits, (int)vbt_n);
    for (uint32_t q = 0; q < vbt_n; q++)
        n += snprintf(b + n, sizeof(b) - (unsigned)n,
            "VBT base=%x size=%x konec=%x n=%d sel=%x\n",
            (unsigned)vbt_base[q], (unsigned)vbt_size[q],
            (unsigned)(vbt_base[q] + vbt_size[q]), (int)vbt_cnt[q], (unsigned)vbt_sel[q]);
    if (n) { FIO_WriteFile(f, b, n); n = 0; }
    /* B1394 — vlastni blok, vlastni argumenty, vlastni flush
     * ⇒ [[feedback_argumenty_v_poradi_formatu]], [[feedback_log_buffer_pretekl_a_blok_zmizel]] */
    n += snprintf(b + n, sizeof(b) - (unsigned)n,
        "# VSZ on=%d  size %x -> %x  V MISTE (base NETKNUT)\n"
        "# VSZ sub 4ee00000=%d  54000000=%d  | 4f2a2000 (sel 0xe, TA10) videno a PONECHANO=%d\n"
        "# VSZ t_prvni=%d t_posl=%d  (sub=0 u obou => hook nechytil alokaci = beh je NEVYHODNOTITELNY)\n",
        (int)VSZ_ON, (unsigned)VSZ_NAT, (unsigned)VSZ_NEW,
        (int)vsz_sub[0], (int)vsz_sub[1], (int)vsz_skip_e,
        (int)vsz_t0, (int)vsz_tl);
    if (n) { FIO_WriteFile(f, b, n); n = 0; }
    /* B1396 — SKUTECNE volane zapisy sady, ne stav `#define`.
     * Kterykoli z techto tri = 0 => sada NEBYLA koherentni => beh NEVYHODNOTITELNY. */
    n += snprintf(b + n, sizeof(b) - (unsigned)n,
        "# WSET engio_write volano: edmac=%d prod=%d oct=%d  (kterykoli 0 => sada NEKOHERENTNI)\n",
        (int)w_edmac, (int)w_prod, (int)w_oct);
    if (n) { FIO_WriteFile(f, b, n); n = 0; }
    /* B1397 — vlastni blok, vlastni argumenty, vlastni flush */
    n += snprintf(b + n, sizeof(b) - (unsigned)n,
        "# HDSZ on=%d  C0F04A10 %x -> %x  (2340 x 3808 = 87f780 <= buffer 880000)\n"
        "# HDSZ set=%d try=%d dosedlo=%d vraceno=%d | pred=%x po=%x t=%d | hradlo_odmitlo=%d\n"
        "# HDSZ  TED=%x   (set=0 => hradlo nikdy nepustilo; spoust = podpis nativu 4fa0ee0)\n",
        (int)HDSZ_ON, (unsigned)HDSZ_NAT, (unsigned)HDSZ_VAL,
        (int)hdsz_set, (int)hdsz_try, (int)hdsz_land, (int)hdsz_rev,
        (unsigned)hdsz_pre, (unsigned)hdsz_post, (int)hdsz_t, (int)hdsz_gate,
        (unsigned)shamem_read(HDSZ_REG));
    if (n) { FIO_WriteFile(f, b, n); n = 0; }
    /* B1398 — PASIVNI mereni celeho deskriptoru ch 0x0A. Vlastni blok, vlastni flush.
     * Poradi: state flags ram_addr yn_xn yb_xb ya_xa off1b off3
     * ⚠️ `yn_xn`/`ya_xa` NENULOVE => nas zapis do `A10` je NEKOHERENTNI. */
    n += snprintf(b + n, sizeof(b) - (unsigned)n,
        "# ADSC ch0x0A  poradi: A00state A04flags A08ram A0Cyn_xn A10yb_xb A14ya_xa A18off1b A28off3\n"
        "# ADSC pri B4SET (n=%d): %x %x %x %x %x %x %x %x\n"
        "# ADSC pred zapisem (n=%d): %x %x %x %x %x %x %x %x\n"
        "# ADSC po zapisu:          %x %x %x %x %x %x %x %x\n"
        "# ADSC na konci behu:      %x %x %x %x %x %x %x %x\n",
        (int)adsc_b4_n,
        (unsigned)adsc_b4[0],(unsigned)adsc_b4[1],(unsigned)adsc_b4[2],(unsigned)adsc_b4[3],
        (unsigned)adsc_b4[4],(unsigned)adsc_b4[5],(unsigned)adsc_b4[6],(unsigned)adsc_b4[7],
        (int)adsc_n,
        (unsigned)adsc_pre[0],(unsigned)adsc_pre[1],(unsigned)adsc_pre[2],(unsigned)adsc_pre[3],
        (unsigned)adsc_pre[4],(unsigned)adsc_pre[5],(unsigned)adsc_pre[6],(unsigned)adsc_pre[7],
        (unsigned)adsc_post[0],(unsigned)adsc_post[1],(unsigned)adsc_post[2],(unsigned)adsc_post[3],
        (unsigned)adsc_post[4],(unsigned)adsc_post[5],(unsigned)adsc_post[6],(unsigned)adsc_post[7],
        (unsigned)shamem_read(adsc_reg[0]),(unsigned)shamem_read(adsc_reg[1]),
        (unsigned)shamem_read(adsc_reg[2]),(unsigned)shamem_read(adsc_reg[3]),
        (unsigned)shamem_read(adsc_reg[4]),(unsigned)shamem_read(adsc_reg[5]),
        (unsigned)shamem_read(adsc_reg[6]),(unsigned)shamem_read(adsc_reg[7]));
    if (n) { FIO_WriteFile(f, b, n); n = 0; }
    /* B1398 — te2 selektor KOLEM zapisu (B1397 mel i1=5 az po zamrzu) */
    n += snprintf(b + n, sizeof(b) - (unsigned)n,
        "# TSEL vzorku=%d  (0=tesne PRED zapisem, 1=tesne PO, dal po ~300 ms)\n",
        (int)tsel_n);
    if (n) { FIO_WriteFile(f, b, n); n = 0; }
    for (uint32_t q = 0; q < tsel_n && q < TSEL_N; q++) {
        n += snprintf(b + n, sizeof(b) - (unsigned)n,
            "TSEL %d  t=%d  i1=%d i2=%d  te2row=%x\n",
            (int)q, (int)tsel_ms[q], (int)tsel_i1[q], (int)tsel_i2[q],
            (unsigned)(TE2_BASE + tsel_i1[q] * 0x488u + tsel_i2[q] * 0xE8u));
    }
    if (n) { FIO_WriteFile(f, b, n); n = 0; }
    /* B1400 — 5 pasem × max 24 vzorku z VLASTNIHO tasku (150 ms), kazdy tagovan modem a casem */
    n += snprintf(b + n, sizeof(b) - (unsigned)n,
        "# PROD PROBE — 9 pasem (r0/1240/1276/1400/1600/1800/2000/2200/2330), stride 3808, %d vzorku, base=%x:\n"
        "# PROD ms:  ",
        (int)vb5_n, (unsigned)PROD_BASE);
    for (uint32_t q = 0; q < vb5_n && q < VB5_SAMP; q++)
        n += snprintf(b + n, sizeof(b) - (unsigned)n, " %d", (int)vb5_ms[q]);
    n += snprintf(b + n, sizeof(b) - (unsigned)n, "\n# PROD mode:");
    for (uint32_t q = 0; q < vb5_n && q < VB5_SAMP; q++)
        n += snprintf(b + n, sizeof(b) - (unsigned)n, " %d", (int)vb5_mode[q]);
    if (n) { FIO_WriteFile(f, b, n); n = 0; }
    { static const char *bl[VB5_BANDS] = {
        "# PROD A (r0):   ", "# PROD B (r1240):", "# PROD C (r1276):",
        "# PROD D (r1400):", "# PROD E (r1600):", "# PROD F (r1800):",
        "# PROD G (r2000):", "# PROD H (r2200):", "# PROD I (r2330):"
      };
      /* B1427 — flush po KAZDEM pasmu: 9 x 24 x ~9 znaku by preteklo b[3000]
       * ⇒ [[feedback_log_buffer_pretekl_a_blok_zmizel]] */
      for (int band = 0; band < VB5_BANDS; band++) {
        n += snprintf(b + n, sizeof(b) - (unsigned)n, "%s", bl[band]);
        for (uint32_t q = 0; q < vb5_n && q < VB5_SAMP; q++)
            n += snprintf(b + n, sizeof(b) - (unsigned)n, " %x", (unsigned)vb5_h[band][q]);
        n += snprintf(b + n, sizeof(b) - (unsigned)n, "\n");
        if (n) { FIO_WriteFile(f, b, n); n = 0; }
      }
    }
    n += snprintf(b + n, sizeof(b) - (unsigned)n,
        "# PROD CTENI: posledni pasmo, ktere se MENI, = kde konci produkce."
        "  ⚠️ tmava scena da konstantni hash i tam, kde data JSOU ⇒ rozhoduje 007_DEV.yuv.\n"
        "# VBUF7 NAS buffer (%x): vzorku=%d h1=%x h2=%x\n",
        (unsigned)PROD_BASE, (int)vb7_n, (unsigned)vb7_h1, (unsigned)vb7_h2);
    n += snprintf(b + n, sizeof(b) - (unsigned)n,
        "# DEV B1427 develop buffer (ch 0x0A): addr=%x size=%x (yb=%d xb=%d) t=%d done=%d"
        "  -> 007_DEV.yuv (720x480 grayscale, krok ze size). TADY se pozna, jestli je dole obraz.\n"
        "# LSZ B1427 oktet C0F11548: run=%d seen=%d sub=%d | 1155C %x -> %x | 1154C %x -> %x | t=%d\n"
        "# LSZ   (sub=0 & seen>0 => blok sel, ale slovo 5 nemelo nativni %x; seen=0 => blok tudy nejde)\n",
        (unsigned)devd_addr, (unsigned)devd_size,
        (int)(devd_size >> 16), (int)(devd_size & 0xFFFF), (int)devd_t, (int)devd_done,
        (int)lsz_run, (int)lsz_seen, (int)lsz_sub,
        (unsigned)lsz_pre5, (unsigned)lsz_post5, (unsigned)lsz_pre1, (unsigned)lsz_post1,
        (int)lsz_t, (unsigned)LSZ_NAT_1155C);
    if (n) { FIO_WriteFile(f, b, n); n = 0; }
    /* B1427 — PASIVNI snimek RAM konfigurace LESRSZ retezu. Model z
     * [[reference_c0f1155c_writer_chain_2026_08_25]]: 0x5E44C je deskriptor,
     * sirka z [-0x1c] = 0x5E3DC, vyska z [-0x1b] = 0x5E3E0, pomer p5/p6
     * kolem 0x5E410/0x5E414. Hledame v dumpu 770 (1904), 4fa (1274),
     * 27d (637), 280 (640) — tim se model POTVRDI nebo VYVRATI, nez do RAM
     * cokoli zapiseme. Jen cteni. */
    n += snprintf(b + n, sizeof(b) - (unsigned)n, "# LRAM 0x0005E3C4..0x0005E4B0 (hledej 770/4fa/27d/280):\n");
    for (uint32_t a = 0x0005E3C4u; a < 0x0005E4B4u; a += 0x20u) {
        n += snprintf(b + n, sizeof(b) - (unsigned)n, "LRAM %x:", (unsigned)a);
        for (uint32_t k = 0; k < 8u; k++)
            n += snprintf(b + n, sizeof(b) - (unsigned)n, " %x", (unsigned)MEM(a + k * 4u));
        n += snprintf(b + n, sizeof(b) - (unsigned)n, "\n");
        if (n) { FIO_WriteFile(f, b, n); n = 0; }
    }
    n += snprintf(b + n, sizeof(b) - (unsigned)n,
        "# CAP B1405 full-height capture: ch=%x addr=%x size=%x (yb=%d xb=%d) done=%d"
        "  -> dump 004_CAP.yuv (720x480 grayscale zmensenina). Je tam CELA scena (spodek)?\n"
        "# CAP2 B1445 faze: krok=%d zvoleny_offset=%d var=%d diff=%d probed=%d\n"
        "# LIVE B1446 tyz radek 4x po sobe: d=%d,%d,%d,%d (prum |rozdil| na vzorek)"
        " | ms=%d,%d,%d,%d | max=%d done=%d\n"
        "#   d=0 u VSECH ctyr => buffer je STATICKY (pruhy delá neco jineho).\n"
        "#   d>0 => DMA pise pod rukama a dump neni konzistentni snimek.\n"
        "# E24P B1449 PAR producent+okno (bez techto cisel je beh NEVYHODNOTITELNY):\n"
        "#   C0F26808 adresa: seen=%d sub=%d   (redirect zamerne VYP, pink tint B1233)\n"
        "#   C0F26810 velikost: seen=%d sub=%d   <== producent; hradlo pro 08184\n"
        "#   SetEDmac(0x18): seen=%d sub=%d\n"
        "#   C0F08184 substituce: seen=%d sub=%d val=%x   (B1449: seen=0 => Canon to nepise)\n"
        "#   C0F08184 PRIMY zapis: run=%d n=%d pre=%x -> post=%x val=%d t=%d\n"
        "#     post=961 => DOSEDLO (2401). post=525 => zapis se nechytil.\n"
        "#   seen=0 => blok tudy nejde | seen>0 sub=0 => klic/hradlo nesedl | sub>0 => PROBEHLO\n"
        "# PROFS B1449 souvisly usek th50: A src %d..%d (%d radku) mean=%d | B src %d..%d (%d radku) mean=%d\n"
        "#   (B1447 referencne 1313 a 1341 radku; delsi nez ~1400 = ZED SE POHNULA)\n"
        "# PROF B1447 svisly profil (rozsah max-min z %d vzorku), TRI prahy:\n"
        "#   A(t~1,6s) th30: %d..%d | th50: %d..%d | th80: %d..%d  z %d radku, %d ms\n"
        "#   B(t~8s)   th30: %d..%d | th50: %d..%d | th80: %d..%d  z %d radku, %d ms done=%d\n"
        "#   Stejne hranice v A i B => orez je STRUKTURALNI, ne nahoda snimku.\n"
        "#   Cely profil: 012_PROFA.bin / 013_PROFB.bin = 1 bajt (rozsah) na radek.\n"
        "# CAPQ B1446: 010_CAPA.gray (shora dolu) a 011_CAPB.gray (zdola nahoru),\n"
        "#   %dx%d 8bit grayscale, 4x mene vzorku. Staticky buffer => BAJT PO BAJTU\n"
        "#   shodne. Lisi-li se, kazdy radek je z jineho okamziku.\n"
        "#   (do B1444 se bralo krok 4 / offset 3 = SUM; 6 behu: sd~=diff 71 vs 77.\n"
        "#    Ocekavano: diff < 25 a var > 600. Je-li diff > 50, faze se nenasla\n"
        "#    a 004_CAP.yuv se NESMI vykladat.)\n",
        (unsigned)capd_ch, (unsigned)capd_addr, (unsigned)capd_size,
        (int)(capd_size >> 16), (int)(capd_size & 0xFFFF), (int)capd_done,
        (int)CAP_STEP, (int)capd_off, (int)capd_var, (int)capd_df, (int)capd_probed,
        (int)live_d[0], (int)live_d[1], (int)live_d[2], (int)live_d[3],
        (int)live_ms[0], (int)live_ms[1], (int)live_ms[2], (int)live_ms[3],
        (int)live_max, (int)live_done,
        (int)e24_a_seen, (int)e24_a_sub,
        (int)e24_s_seen, (int)e24_s_sub,
        (int)e24_sed_seen, (int)e24_sed_sub,
        (int)p84_seen, (int)p84_sub, (unsigned)p84_val,
        (int)p84w_run, (int)p84w_n, (unsigned)p84w_pre, (unsigned)p84w_post,
        (int)p84w_val, (int)p84w_t,
        (int)prof_sa, (int)(prof_sa + prof_la - 1), (int)prof_la, (int)prof_ma,
        (int)prof_sb, (int)(prof_sb + prof_lb - 1), (int)prof_lb, (int)prof_mb,
        (int)PROF_SAMP,
        (int)prof_ya0[0], (int)prof_ya1[0], (int)prof_ya0[1], (int)prof_ya1[1],
        (int)prof_ya0[2], (int)prof_ya1[2], (int)prof_n, (int)prof_ta,
        (int)prof_yb0[0], (int)prof_yb1[0], (int)prof_yb0[1], (int)prof_yb1[1],
        (int)prof_yb0[2], (int)prof_yb1[2], (int)prof_n, (int)prof_tb, (int)prof_done,
        (int)CAPQ_W, (int)DUMP_H);
    n += snprintf(b + n, sizeof(b) - (unsigned)n,
        "# DECIM B1414 CH19 2:1: poll=%d(n=%d) sed=%d ybsub=%d o1sub=%d | C0F26910 %x (yb=%d) | off1b %x"
        "  (ybsub>0 & yb=1169 => decimace dosedla)\n",
        (int)DECIM_POLL, (int)decim_n, (int)decim_sed, (int)decim_ybsub, (int)decim_o1sub,
        (unsigned)decim_post_ybxb, (int)(decim_post_ybxb >> 16), (unsigned)decim_post_o1);
    if (n) { FIO_WriteFile(f, b, n); n = 0; }
    /* B1420 — SW render capture -> LCD: kolikrat se hook zeptal, kolikrat kreslil,
     * a hlavne KOLIK MS jeden snimek stoji (to je cislo, na kterem stoji pouzitelnost). */
    n += snprintf(b + n, sizeof(b) - (unsigned)n,
        "# SWR B1420 render capture->LCD: run=%d dotazu=%d kresleno=%d (nogate=%d nocap=%d)"
        " | ms posl=%d max=%d prum=%d | ch=%x adr=%x yb=%d xb=%d | LCD %dx%d pitch=%d\n",
        (int)swr_run, (int)swr_calls, (int)swr_draws, (int)swr_nogate, (int)swr_nocap,
        (int)swr_ms_last, (int)swr_ms_max,
        (int)(swr_draws ? swr_ms_sum / swr_draws : 0),
        (unsigned)swr_ch, (unsigned)swr_addr, (int)swr_yb, (int)swr_xb,
        (int)swr_w, (int)swr_h, (int)swr_pitch);
    n += snprintf(b + n, sizeof(b) - (unsigned)n,
        "# SWR2 vzorkovani: krok=%d B nsamp=%d/radek (fazove konstantni: 4|28 zarovnani,"
        " 7|28 bitova faze 14bit, 16 px => Bayer parita) | sude zdrojove radky\n",
        (int)SWR_SAMP_STEP, (int)swr_nsamp);
    if (n) { FIO_WriteFile(f, b, n); n = 0; }
    /* B1410 — SEDC: vlastni blok + bezpodminecny flush po kazdem radku */
    n += snprintf(b + n, sizeof(b) - (unsigned)n,
        "# SEDC B1410 CH19 deskriptor V OKAMZIKU volani SetEDmac — celkem %d volani.\n"
        "#   ROM FUN_00a02c84: yb=p3[8] xb=p3[6] off1b=p3[1]."
        "  Hledame yb=923 (2339), xb=d20 (3360), off1b=118 (280).\n",
        (int)sedc_n);
    if (n) { FIO_WriteFile(f, b, n); n = 0; }
    {
        uint32_t lim = (sedc_n < (uint32_t)SEDC_SL) ? sedc_n : (uint32_t)SEDC_SL;
        for (uint32_t sl = 0; sl < lim; sl++) {
            n += snprintf(b + n, sizeof(b) - (unsigned)n,
                "# SEDC[%d] t=%d gate=%d p3=%x adr=%x fl=%x | m10=%x m18=%x"
                " || yb=%x xb=%x o1=%x || p3[]:",
                (int)sl, (int)sedc_t[sl], (int)sedc_g[sl], (unsigned)sedc_p3[sl],
                (unsigned)sedc_a[sl], (unsigned)sedc_fl[sl],
                (unsigned)sedc_m10[sl], (unsigned)sedc_m18[sl],
                (unsigned)sedc_w[sl][8], (unsigned)sedc_w[sl][6], (unsigned)sedc_w[sl][1]);
            for (uint32_t cw = 0; cw < SEDC_W; cw++)
                n += snprintf(b + n, sizeof(b) - (unsigned)n, " %x", (unsigned)sedc_w[sl][cw]);
            n += snprintf(b + n, sizeof(b) - (unsigned)n, "\n");
            if (n) { FIO_WriteFile(f, b, n); n = 0; }
        }
    }

    /* B1356 — senzorovy bin, vlastni blok + vlastni flush */
    n += snprintf(b + n, sizeof(b) - (unsigned)n,
        "# BIN on=%d t=%d | 08030 videl=%d sub=%d %x->%x | 08038 videl=%d sub=%d %x->%x"
        " | 08024 videl=%d sub=%d %x->%x   (ceka se 1717->b8b, 800->400, 1008->1108)\n"
        "# BIN ted: 08030=%x 08038=%x 08024=%x\n",
        (int)BIN_ON, (int)bin_t,
        (int)bin_seen[0], (int)bin_sub[0], (unsigned)bin_pre[0], (unsigned)bin_post[0],
        (int)bin_seen[1], (int)bin_sub[1], (unsigned)bin_pre[1], (unsigned)bin_post[1],
        (int)bin_seen[2], (int)bin_sub[2], (unsigned)bin_pre[2], (unsigned)bin_post[2],
        (unsigned)shamem_read(0xC0F08030u), (unsigned)shamem_read(0xC0F08038u),
        (unsigned)shamem_read(0xC0F08024u));
    if (n) { FIO_WriteFile(f, b, n); n = 0; }
    for (int k = 0; k < 8; k++)
        b4oc_now[k] = (uint32_t)shamem_read(0xC0F11548u + 4u * (uint32_t)k);
    n += snprintf(b + n, sizeof(b) - (unsigned)n,
        "# RAT on=%d n=%d | C0F1154C  %x -> %x   (nativ 27d0280 = 637/640; nase 27d0492 = 637/1170)\n"
        "# B4OC re-assert oktetu: pokusu=%d dosedlo=%d vraceno=%d"
        " | oct TED: %x %x %x %x %x %x %x %x"
        "  (ceka se 1155C = 923076f; B1350 mel po zapisu 0 27d0492 90000 0 4f9 923076f 0 0)\n",
        (int)RAT_ON, (int)rat_n, (unsigned)rat_pre, (unsigned)rat_post,
        (int)b4oc_try, (int)b4oc_land, (int)b4oc_rev,
        (unsigned)b4oc_now[0], (unsigned)b4oc_now[1], (unsigned)b4oc_now[2],
        (unsigned)b4oc_now[3], (unsigned)b4oc_now[4], (unsigned)b4oc_now[5],
        (unsigned)b4oc_now[6], (unsigned)b4oc_now[7]);
    if (n) { FIO_WriteFile(f, b, n); n = 0; }
    /* 🐛 B1343 — v B1342 se cely tenhle blok NEVYTISKL. Buffer `b` ma 4096 B
     * a dnesni pribytky (`# EW`, siroky `# VSP`, `# PVTL`) ho pred timhle
     * velkym `snprintf` uz temer naplnily ⇒ truncace, `n` prelezlo `sizeof(b)`
     * a vsechno dalsi se ztratilo. Log skoncil na `# D idx off X1 x5`.
     * ⇒ bezpodminecny flush pred kazdym velkym blokem, ne jen podmineny.
     * [[feedback_log_buffer_pretekl_a_blok_zmizel]] */
    if (n) { FIO_WriteFile(f, b, n); n = 0; }
    n += snprintf(b + n, sizeof(b) - (unsigned)n,
        "# SUB on=%d nat=%d tgt=%d off1=%x off2=%x t0=%d tsub=%d zpetne=%d | try=%d sub=%d sub2=%d drzi=%d jine=%d ceka=%d\n"
        "# PLBUF on=%d via=%d adr=%x chunk=%x | armed=%d a08=%x gcfg=%x\n"
        "# PLBUF2 bufA=%x bufB=%x | subs=%d navratu=%d\n"
        "# STROP off3=%x subs3=%d zpetne3=%d\n"
        "# GCFG144 pred=%d po=%d ted=%d | min=%d max=%d trefeno=%d\n"
        "# PV on=%d tgt=%d | hits=%d subs=%d mimo=%d 6804=%x ds=%d t=%d"
        " | pred=%d/%d/%d po=%d/%d/%d\n"
        "# PVBUF v okamziku substituce: armed=%d a08=%x a10=%x hdadr=%x\n"
        "# PVB on=%d subs=%d | +0x134 nativ=%x zapsano=%x\n"
        "# PVP on=%d subs=%d | 08184 pred=%x po=%x  (hex! 525=1317 961=2401)\n"
        "# PV188 do188=%d dov=%d  (0 = kapacita/vyska se NEPISE)\n"
        "# RA kompozitor: pokusu=%d dosedlo=%d vraceno=%d (max %d)"
        " | burst %x %x %x %x\n"
        "# RA ted: 3b054=%x 3b070=%x 3b074=%x 3b0bc=%x | pozdni hotovo=%d n=%d\n"
        "# ERT on=%d pokus=%d ok=%d | radek1 @%x pred=%d -> H %d/%d V %d/%d\n"
        "# PVIN on=%d subs=%d | +0x15c %d->%d  +0x164 %d->%d   ⚠️ bezi jen kdyz PV_ON=1 a jeho hradlo sedne (viz # PV hits)\n"
        "# B4RA on=%d pokusu=%d dosedlo=%d vraceno=%d t_posl=%d | 11394 ted=%x (ceka se 923076f)\n"
        "# EPX on=%d pokus=%d ok=%d t=%d | @%x pred=%x po=%x  (ceka se pred=f8d8b950 po=f8d8bf00)\n"
        "# PVST on=%d subs=%d | +0x150 nativ=%d -> zapsano=%d  (B1340 stride)\n"
        "# PVM mode=%d  (1=jen g1  2=jen index  3=obe; B1328 bisect)\n"
        "# PVG1 on=%d subs=%d | g_config[1] nativ=%d -> 0  (0 = skalovaci vetev)\n"
        "# PVR on=%d subs=%d @%x | V pomer nativ=%d/%d -> zapsano=%d/%d\n"
        "# PVI on=%d subs=%d | index rezimu nativ=%d -> %d"
        "  (idx2: H 119/80, V 107/120 ⇒ ceka se outH=2832 outV=1135)\n"
        "# PVH on=%d subs=%d | vstupni H nativ=%d -> %d"
        "  (B1326: 1200 do VSECH H poli; outH ma vyjit 1785, outV 1136)\n"
        "# PVQ on=%d try=%d dosedlo=%d vraceno=%d t=%d | 11394 pred=%x po=%x <- z 1A00C=%x\n"
        "# PVREG 11394=%x  1A00C=%x  1155C=%x   [(V-1)<<16|(H-1); 4f9076f=1904x1274, 2ff047f=1152x768, 46e06f8=1785x1135]\n"
        "# PVH2 on=%d subs=%d | nativ 13c=%d 150=%d 170=%d -> zapsano 13c=%d 150=%d\n"
        "# PVE tabulka z pollu=%d/%d | EEKO spocitalo outH=%d outV=%d"
        " | V min=%d max=%d | H min=%d max=%d"
        "  [B1325: H=1785 nebo V=1135 kdekoli = EEKO POCITALO]\n",
        (int)PL_SUB, (int)PL_NAT, (int)PL_TGT, (unsigned)PL_OFF1, (unsigned)PL_OFF2,
        (int)pl_t0, (int)pl_tsub, (int)pl_rb, (int)pl_try, (int)pl_sub, (int)pl_sub2, (int)pl_seen, (int)pl_rev, (int)pl_wait,
        (int)PLBUF, (int)hd_via, (unsigned)hd_addr, (unsigned)hd_chunk,
        (int)plb_arm, (unsigned)plb_a08, (unsigned)MEM(PLBUF_G),
        (unsigned)plb_bufA, (unsigned)plb_bufB, (int)plb_bs, (int)plb_brev,
        (unsigned)PL_OFF3, (int)pl_sub3, (int)pl_rb3,
        (int)gc_pre, (int)gc_post, (int)gc_now,
        (int)(gc_min == 0xFFFFFFFFu ? 0 : gc_min), (int)gc_max, (int)gc_hit,
        (int)PV_ON, (int)PV_TGT, (int)pv_hits, (int)pv_subs, (int)pv_miss,
        (unsigned)pv_6804, (int)pv_ds, (int)pv_t,
        (int)pv_pre[0], (int)pv_pre[1], (int)pv_pre[2],
        (int)pv_post[0], (int)pv_post[1], (int)pv_post[2],
        (int)pv_armed, (unsigned)pv_a08, (unsigned)pv_a10, (unsigned)pv_hdadr,
        (int)PVB_ON, (int)pv_bufsubs, (unsigned)pv_b134n, (unsigned)pv_b134w,
        (int)PVP_ON, (int)pvp_subs, (unsigned)pvp_pre, (unsigned)pvp_post,
        (int)PV_DO188, (int)PV_DOV,
        (int)pvs_ra_try, (int)pvs_ra_land, (int)pvs_ra_rev, (int)PVS_RA_MAX,
        (unsigned)pvs_ra_burst[0], (unsigned)pvs_ra_burst[1],
        (unsigned)pvs_ra_burst[2], (unsigned)pvs_ra_burst[3],
        (unsigned)shamem_read(0xC0F3B054u), (unsigned)shamem_read(0xC0F3B070u),
        (unsigned)shamem_read(0xC0F3B074u), (unsigned)shamem_read(0xC0F3B0BCu),
        (int)pvs_late_done, (int)pvs_late_n,
        (int)ERT_ON, (int)ert_try, (int)ert_ok, (unsigned)ERT_ROW, (int)ert_pre,
        (int)ERT_HN, (int)ERT_HD, (int)ERT_VN, (int)ERT_VD,
        (int)PVIN_ON, (int)pvin_s, (int)pvin_h0, (int)PVIN_H, (int)pvin_v0, (int)PVIN_V,
        /* 🐛 B1351: v B1350 byly tyhle argumenty vlozene PRED `ERT`, ale jejich
         * radek ve formatu je az ZA `PVIN` ⇒ cely blok se posunul a `# ERT`,
         * `# PVIN` i `# B4RA` tiskly cizi hodnoty. Poradi argumentu MUSI kopirovat
         * poradi radku ve formatovacim retezci. [[feedback_argumenty_v_poradi_formatu]] */
        (int)B4RA_ON, (int)b4ra_try, (int)b4ra_land, (int)b4ra_rev, (int)b4ra_t,
        (unsigned)shamem_read(0xC0F11394u),
        (int)EPX_ON, (int)epx_try, (int)epx_ok, (int)epx_t,
        (unsigned)EPX_ADDR, (unsigned)epx_pre, (unsigned)epx_post,
        (int)PVST_ON, (int)pvst_s, (int)pvst_n0, (int)pvst_w,
        (int)PVM_MODE,
        (int)PV_G1, (int)pv_g1s, (int)pv_g1n,
        (int)PVR_ON, (int)pvr_s, (unsigned)PVR_ADDR,
        (int)pvr_n0, (int)pvr_d0, (int)pvr_n1, (int)pvr_d1,
        (int)PVI_ON, (int)pvi_s, (int)pvi_n0, (int)pvi_n1,
        (int)PVH_ON, (int)pvh_s, (int)pvh_n0, (int)pvh_n1,
        (int)PVQ_ON, (int)pvq_try, (int)pvq_land, (int)pvq_rev, (int)pvq_t,
        (unsigned)pvq_pre, (unsigned)pvq_post, (unsigned)pvq_src,
        (unsigned)pve_r394, (unsigned)pve_ra0c, (unsigned)pve_r55c,
        (int)PVH2_ON, (int)pvh2_s,
        (int)pvh2_n13c, (int)pvh2_n150, (int)pvh2_n170, (int)pvh2_w13c, (int)pvh2_w150,
        (int)pve_n, (int)pve_d, (int)pve_h, (int)pve_v,
        (int)(pve_vmin == 0xFFFFFFFFu ? 0 : pve_vmin), (int)pve_vmax,
        (int)(pve_hmin == 0xFFFFFFFFu ? 0 : pve_hmin), (int)pve_hmax);
    /* B1300 — ctyri nezavisle zdroje (viz blok u dg_tick) */
    if (n) { FIO_WriteFile(f, b, n); n = 0; }      /* B1301: jistota mista */
    n += snprintf(b + n, sizeof(b) - (unsigned)n,
        "# DG poll: n=%d prvni=%d posledni=%d prumer=%dms\n"
        "# DG hdadr: zmen=%d posl=%x v=%dms | burst64=%d v=%dms  <- snimkovy citac\n"
        "# DGH cas hash buf  (kazdy poll; buf = ZIVA adresa LV bufferu, B1306)\n",
        (int)dg_poll_n, (int)dg_poll_first, (int)dg_poll_last,
        (int)(dg_poll_n > 1 ? (dg_poll_last - dg_poll_first) / (dg_poll_n - 1) : 0),
        (int)dg_hda_chg, (unsigned)dg_hda_last, (int)dg_hda_ms,
        (int)dg_hda_burst, (int)dg_hda_b_ms);
    {
        uint32_t cnt = dg_h_n < DG_RING ? dg_h_n : DG_RING;
        uint32_t st  = dg_h_n < DG_RING ? 0 : dg_h_n % DG_RING;
        for (uint32_t q = 0; q < cnt; q++) {
            uint32_t i = (st + q) % DG_RING;
            n += snprintf(b + n, sizeof(b) - (unsigned)n, "DGH %d %x buf=%x\n",
                          (int)dg_h_ms[i], (unsigned)dg_h_val[i], (unsigned)dg_h_ad[i]);
            if (n > (int)sizeof(b) - 80) { FIO_WriteFile(f, b, n); n = 0; }
        }
        n += snprintf(b + n, sizeof(b) - (unsigned)n,
            "# DGR cas zmen_adresy_za_512ms prvni_adr  (B1307a: 0 = LV NEROTUJE = ZAMRZLO; zive ~15)\n");
        cnt = dg_rot_n < DG_RING ? dg_rot_n : DG_RING;
        st  = dg_rot_n < DG_RING ? 0 : dg_rot_n % DG_RING;
        for (uint32_t q = 0; q < cnt; q++) {
            uint32_t i = (st + q) % DG_RING;
            n += snprintf(b + n, sizeof(b) - (unsigned)n, "DGR %d %d %x\n",
                          (int)dg_rot_ms[i], (int)dg_rot_chg[i], (unsigned)dg_rot_a0[i]);
            if (n > (int)sizeof(b) - 80) { FIO_WriteFile(f, b, n); n = 0; }
        }
        n += snprintf(b + n, sizeof(b) - (unsigned)n,
            "# DGS cas adr h1 h2  (B1307b: tyz buffer po 300 ms; h1==h2 = ZAMRZLO)\n");
        cnt = dg_sb_n < DG_RING ? dg_sb_n : DG_RING;
        st  = dg_sb_n < DG_RING ? 0 : dg_sb_n % DG_RING;
        for (uint32_t q = 0; q < cnt; q++) {
            uint32_t i = (st + q) % DG_RING;
            n += snprintf(b + n, sizeof(b) - (unsigned)n, "DGS %d %x %x %x %s\n",
                          (int)dg_sb_ms[i], (unsigned)dg_sb_ad[i],
                          (unsigned)dg_sb_h1[i], (unsigned)dg_sb_h2[i],
                          dg_sb_h1[i] == dg_sb_h2[i] ? "ZAMRZLO" : "zije");
            if (n > (int)sizeof(b) - 80) { FIO_WriteFile(f, b, n); n = 0; }
        }
        /* B1310 — kolikrat kazdy hook za beh strelil. Pri bisectu rika,
         * ktery zbyvajici je horky a ma se delit dal. `-` = neinstalovan. */
        n += snprintf(b + n, sizeof(b) - (unsigned)n,
            "# HOOKHITS sslt=%s%d pl=%s%d engio=%s%d b4=%s%d edo=%s%d "
            "gen=%s%d rov=%s%d sed=%s%d sel=%s%d\n",
            HOOK_SSLT?"":"-", (int)sslt_hits,
            /* B1310 BUG: `pl_hits` je POLE — tisklo se (int)pl_hits = ADRESA
             * (125095348) a vypadalo to jako 1,4 M volani/s. Ted soucet. */
            HOOK_PL?"":"-",   (int)(pl_hits[0]+pl_hits[1]+pl_hits[2]+pl_hits[3]+pl_hits[4]),
            HOOK_ENGIO?"":"-",(int)pvs_fam_eng, HOOK_B4?"":"-", (int)b4_hits,
            HOOK_EDO?"":"-",  (int)edo_hits,   HOOK_GEN?"":"-", (int)gen_hits,
            HOOK_ROV?"":"-",  (int)rov_hits,   HOOK_SED?"":"-", (int)sed_hits,
            HOOK_SEL?"":"-",  (int)sel_hits);
        n += snprintf(b + n, sizeof(b) - (unsigned)n,
            "# STAIR v cas stav  (B1317: posledni `zije` = mez, pri ktere obraz prezije)\n");
        for (uint32_t q = 0; q < pvs_st_n && q < (uint32_t)PVS_STAIR_N + 1; q++)
            n += snprintf(b + n, sizeof(b) - (unsigned)n, "STAIR %d %d %s\n",
                (int)pvs_st_v[q], (int)pvs_st_ms[q],
                pvs_st_live[q] == 2 ? "zapsano-NEZMERENO"      /* B1318: beh skoncil zde */
                                    : (pvs_st_live[q] ? "zije" : "ZAMRZLO"));
        n += snprintf(b + n, sizeof(b) - (unsigned)n,
            "# PVSB cesty: blok videl=%d sub=%d | single videl=%d sub=%d  (B1321)\n"
            "# SUB cas registr ds cesta  (ds=1 je X1; cesta 0=blok 1=single)\n",
            (int)pvs_blk_seen, (int)pvs_blk_sub, (int)pvs_sgl_seen, (int)pvs_sgl_sub);
        {
            uint32_t cnt = pvs_sub_n < PVS_SUB_RING ? pvs_sub_n : PVS_SUB_RING;
            uint32_t st  = pvs_sub_n < PVS_SUB_RING ? 0 : pvs_sub_n % PVS_SUB_RING;
            for (uint32_t q = 0; q < cnt; q++) {
                uint32_t i = (st + q) % PVS_SUB_RING;
                n += snprintf(b + n, sizeof(b) - (unsigned)n, "SUB %d %08x %d %d\n",
                    (int)pvs_sub_ms[i], (unsigned)pvs_sub_reg[i],
                    (int)pvs_sub_ds[i], (int)pvs_sub_path[i]);
                if (n > (int)sizeof(b) - 90) { FIO_WriteFile(f, b, n); n = 0; }
            }
        }
        n += snprintf(b + n, sizeof(b) - (unsigned)n,
            "# SLOW cas stav  (B1320: pomala smrt po schodisti, vzorek ~3 s)\n");
        for (uint32_t q = 0; q < pvs_slow_n && q < (uint32_t)PVS_SLOW_N; q++)
            n += snprintf(b + n, sizeof(b) - (unsigned)n, "SLOW %d %s\n",
                (int)pvs_slow_ms[q], pvs_slow_live[q] ? "zije" : "ZAMRZLO");
        n += snprintf(b + n, sizeof(b) - (unsigned)n,
                      "# DG udalosti (1=RA 2=pozdni 3=override):\n");
        cnt = dg_ev_n < DG_RING ? dg_ev_n : DG_RING;
        st  = dg_ev_n < DG_RING ? 0 : dg_ev_n % DG_RING;
        for (uint32_t q = 0; q < cnt; q++) {
            uint32_t i = (st + q) % DG_RING;
            n += snprintf(b + n, sizeof(b) - (unsigned)n, "E %d %d\n",
                          (int)dg_ev_ms[i], (int)dg_ev_code[i]);
            if (n > (int)sizeof(b) - 80) { FIO_WriteFile(f, b, n); n = 0; }
        }
    }

    n += snprintf(b + n, sizeof(b) - (unsigned)n, "# R idx slot r0 r1 r2 r3\n");
    for (int i = 0; i < PL_N; i++)
        for (int sl = 0; sl < PL_SLOTS; sl++) {
            if (!pl_ok[i][sl]) continue;
            n += snprintf(b + n, sizeof(b) - (unsigned)n, "R %d %d %x %x %x %x\n", i, sl,
                (unsigned)pl_r[i][sl][0], (unsigned)pl_r[i][sl][1],
                (unsigned)pl_r[i][sl][2], (unsigned)pl_r[i][sl][3]);
        }
    n += snprintf(b + n, sizeof(b) - (unsigned)n, "# P slot ptr_param2\n");
    for (int sl = 0; sl < PL_SLOTS; sl++)
        n += snprintf(b + n, sizeof(b) - (unsigned)n, "P %d %x\n", sl, (unsigned)pl_ptr2[sl]);
    /* M = kde v bloku lezi hledane hodnoty (offset vuci ptr, muze byt zaporny) */
    n += snprintf(b + n, sizeof(b) - (unsigned)n,
                  "# M idx slot off hodnota   (off vuci ukazateli)\n");
    for (int i = 0; i < PL_N; i++)
        for (int sl = 0; sl < PL_SLOTS; sl++) {
            if (!pl_ok[i][sl]) continue;
            for (uint32_t k = 0; k < PL_WN; k++) {
                uint32_t v = pl_w[i][sl][k];
                int want = sl == 0 ? (v == 1274u || v == 1275u || v == 1273u ||
                                      v == 1904u || v == 1903u || v == 3808u)
                                   : (v ==  768u || v ==  769u || v ==  767u ||
                                      v == 1152u || v == 1151u || v == 2304u);
                if (!want) continue;
                if (n > (int)sizeof(b) - 60) break;
                n += snprintf(b + n, sizeof(b) - (unsigned)n, "M %d %d %d %d\n",
                              i, sl, (int)(4 * (int)k - (int)PL_BACK), (int)v);
            }
        }
    /* D = pole, ktere se mezi X1 a x5 ZMENILO = kandidat na zivy zdroj */
    n += snprintf(b + n, sizeof(b) - (unsigned)n, "# D idx off X1 x5\n");
    for (int i = 0; i < PL_N; i++) {
        if (!pl_ok[i][0] || !pl_ok[i][1]) continue;
        for (uint32_t k = 0; k < PL_WN; k++) {
            uint32_t v0 = pl_w[i][0][k], v1 = pl_w[i][1][k];
            if (v0 == v1) continue;
            if (n > (int)sizeof(b) - 60) break;
            n += snprintf(b + n, sizeof(b) - (unsigned)n, "D %d %d %d %d\n",
                          i, (int)(4 * (int)k - (int)PL_BACK), (int)v0, (int)v1);
        }
    }
    FIO_WriteFile(f, b, n);
    /* cele bloky, jen nenulova slova */
    static char w[3000];
    for (int i = 0; i < PL_N; i++)
        for (int sl = 0; sl < PL_SLOTS; sl++) {
            if (!pl_ok[i][sl]) continue;
            int wn = snprintf(w, sizeof(w), "# --- blok %d slot %d ptr=%x\n",
                              i, sl, (unsigned)pl_ptr[i][sl]);
            for (uint32_t k = 0; k < PL_WN; k++) {
                if (!pl_w[i][sl][k]) continue;
                if (wn > (int)sizeof(w) - 48) { FIO_WriteFile(f, w, wn); wn = 0; }
                wn += snprintf(w + wn, sizeof(w) - (unsigned)wn, "W %d %x %d\n",
                               (int)(4 * (int)k - (int)PL_BACK),
                               (unsigned)pl_w[i][sl][k], (int)pl_w[i][sl][k]);
            }
            if (wn) FIO_WriteFile(f, w, wn);
        }
    /* druhe okno stavitele (param_2) */
    for (int sl = 0; sl < PL_SLOTS; sl++) {
        if (!pl_ptr2[sl]) continue;
        int wn = snprintf(w, sizeof(w), "# --- param_2 slot %d ptr=%x\n",
                          sl, (unsigned)pl_ptr2[sl]);
        for (uint32_t k = 0; k < PL_WN; k++) {
            if (!pl_w2[sl][k]) continue;
            if (wn > (int)sizeof(w) - 48) { FIO_WriteFile(f, w, wn); wn = 0; }
            wn += snprintf(w + wn, sizeof(w) - (unsigned)wn, "V %d %x %d\n",
                           (int)(4 * (int)k - (int)PL_BACK),
                           (unsigned)pl_w2[sl][k], (int)pl_w2[sl][k]);
        }
        if (wn) FIO_WriteFile(f, w, wn);
    }
    FIO_CloseFile(f);
}

/* ═══ R062 — DIFERENCNI MAPA GEOMETRIE PRI ZMENE ROZLISENI ══════════════════
 * User 2026-08-30: „rozliseni je nase, ta pipeline neni delana na toto rozliseni.
 * Spise jsme meli najit vsechna mista, kde se originalni hodnoty ukazuji a ktere
 * teoreticky musime ovlivnit. Idealne je rozlisit prepinanim rozliseni a hledat je."
 *
 * ⇒ Konec hledani po jednom registru. Tohle vyrobi MAPU: vsechna slova v RAM,
 * ktera se zmeni PRAVE prepnutim 3x3 -> 1x3. To je presne mnozina mist, kde
 * pipeline drzi svou predstavu o geometrii — vcetne predloh, ktere do registru
 * teprve potecou (Bilaluv `EDMAC_9_Vertical_1` je presne takove misto).
 *
 * Metoda (klasicky tri-snimkovy diff, aby sum neprebil signal):
 *   A  = snimek v 3x3
 *   B  = snimek v 3x3 o ~1,5 s pozdeji   -> sum1 = (A != B)
 *   A' = snimek v 3x3 o ~3 s pozdeji     -> sum |= (A' != B)   (druhy vzorek sumu)
 *   C  = zive cteni v 1x3 po ustaleni    -> zapis (B != C) && !sum
 * Bez sumove masky by vysledek byl utopeny v citacich a bufferech.
 *
 * ⚠️ Tenhle beh je ZAMERNE UPLNE NATIVNI (`TE2SET=0`, zadna deklarace, zadny
 * recover) — jinak by v diffu byly nase vlastni zapisy misto Canonovych hodnot.
 *
 * Rozsahy = `sc_rng`, tedy uz OVERENE (R055/R056 je cetly bez padu):
 *   0x00001000..0x00100000 ICU RAM  (Bilalovy predlohy 0x3E120/0x5976C/0x77170
 *                                    i nase 0xE716C lezi vsechny tady)
 *   0x01E00000..0x01E90000 EEKO     (te2 cache)
 * ⇒ 0x18F000 B = 408 576 slov na snimek; dva snimky + maska ≈ 3,3 MB.
 * Pamet: `srm_malloc_suite(0)` z INIT tasku — jedina cesta, ktera na 5D3 ve
 * filmovem rezimu neco vrati (39 MB) ⇒ [[project_R049_alokace_vysla_adresa_je_spatna_2026_08_29]]. */
#define DIFF_ON     0   /* B1269: VYP. Diff mapa (R062) uz splnila ucel a jeji
                         * `df_alloc()` brala CELOU srm pamet, takze na buffer
                         * pro develop nezbylo nic (`via=0` v B1268). Volani je
                         * z initu odstranene; tenhle prepinac to jen potvrzuje,
                         * aby se `df_*` kod nespoustel s nulovym poolem. */
#define DIFF_MAXHIT 12000u
#define DF_GAP      300u     /* rozestup vzorku sumu v 3x3 — okno je jen ~2 s */
#define DF_SETTLE   2500u    /* po prepnuti do 1x3 nechat pipeline ustalit.
                              * 2,5 s = OVERENA hodnota z B1092 („snimek se poridi sam
                              * 2,5 s po ustaleni kazdeho noveho rezimu"), ne odhad. */

static struct memSuite *df_suite = 0;
static uint32_t *df_b = 0;          /* referencni snimek 3x3 */
static uint32_t *df_t = 0;          /* pracovni snimek (A, pak A') */
static uint8_t  *df_noise = 0;      /* bitmapa: 1 = mesto se meni samo od sebe */
static uint32_t  df_words = 0;
static uint32_t  df_pool = 0, df_poolsz = 0;

static volatile int      df_phase = 0;   /* 0 cekam, 1 mam A, 2 mam masku, 3 hotovo */
static volatile uint32_t df_tA=0, df_tB=0, df_tC=0;
static volatile uint32_t df_noise_n=0, df_hits=0, df_capped=0, df_ms=0;
static volatile uint32_t df_nsamp=0, df_snap_ms=0;   /* kolik vzorku sumu se stihlo */

/* index snimku -> adresa v RAM */
static uint32_t df_addr(uint32_t i)
{
    uint32_t n0 = (sc_rng[0][1] - sc_rng[0][0]) / 4u;
    if (i < n0) return sc_rng[0][0] + i * 4u;
    return sc_rng[1][0] + (i - n0) * 4u;
}

static void df_snap(uint32_t *dst)
{
    uint32_t i = 0;
    for (int r = 0; r < 2; r++)
        for (uint32_t a = sc_rng[r][0]; a < sc_rng[r][1]; a += 4)
            dst[i++] = (uint32_t)MEM(a);
}

/* zapis vysledku — bufferovane, po radcich by to trvalo desitky sekund */
static void df_write(void)
{
    FILE *f = FIO_CreateFile(log_path("DIFF.TXT"));
    if (!f) return;
    static char buf[4096]; int bl = 0;
    static char h[256];
    int n = snprintf(h, sizeof(h),
        "# R062 diferencni mapa 3x3 -> 1x3 (nativni beh, zadne nase zapisy)\n"
        "# tA=%d tB=%d tC=%d ms  slov=%d  snimek=%dms  vzorku_sumu=%d%s\n"
        "# sum=%d  nalezu=%d%s\n"
        "# addr old new\n",
        (int)df_tA,(int)df_tB,(int)df_tC,(int)df_words,
        (int)df_snap_ms,(int)df_nsamp,
        df_nsamp ? "" : "  <<< BEZ SUMOVE MASKY, 3x3 okno bylo prilis kratke",
        (int)df_noise_n,(int)df_hits, df_capped ? " (STROP!)" : "");
    FIO_WriteFile(f, h, n);

    uint32_t hit = 0;
    for (uint32_t i = 0; i < df_words; i++) {
        if (df_noise[i >> 3] & (1u << (i & 7))) continue;
        uint32_t a = df_addr(i);
        uint32_t nv = (uint32_t)MEM(a);
        if (nv == df_b[i]) continue;
        if (hit >= DIFF_MAXHIT) { df_capped = 1; break; }
        hit++;
        int ln = snprintf(buf + bl, sizeof(buf) - (unsigned)bl,
                          "%x %x %x\n", (unsigned)a, (unsigned)df_b[i], (unsigned)nv);
        bl += ln;
        if (bl > (int)sizeof(buf) - 64) { FIO_WriteFile(f, buf, bl); bl = 0; }
    }
    if (bl) FIO_WriteFile(f, buf, bl);
    FIO_CloseFile(f);
    df_hits = hit;
}

static void df_step(uint32_t now, int is3x3, int is1x3)
{
    if (!DIFF_ON || !df_b || df_phase == 3) return;

    /* ═══ FAZE 3x3 — ZADNE FIXNI CEKANI ════════════════════════════════════
     * User 2026-08-30: „v 3x3 si udelej delay… nemuzu to ovlivnit, prepne se
     * samo celkem rychle." Okno JE kratke: v R060 je 3x3 v t=948 a 1x3 uz
     * v t=3138 ⇒ ~2 s, a rozhoduje o nem crop_rec, ne uzivatel.
     * ⚠️ Fixni delay uz nam DVAKRAT minul (R010: 1200 ms i 3000 ms) ⇒ misto
     * cekani se bere PRVNI vzorek, jakmile je LV zive a readout jeste 3x3,
     * a dalsi se pridavaji po `DF_GAP`, dokud 3x3 trva. Kolik se jich stihne,
     * tolik zpresni sumovou masku — a beh nikdy neprijde o referenci.
     *
     * 🔑 Kdyz je potreba 3x3 DLOUHE: **vypnout Crop mood**. Pak se nic samo
     * neprepne a 3x3 trva libovolne dlouho ⇒ vzorku sumu desitky misto ctyr.
     * Je to protokol z **B1092** („Crop mood OFF -> film LV X1 ~8 s = nativni
     * 3x3 reference") ⇒ [[project_recon_round_b1092_predregistered_2026_08_25]]. */
    if (is3x3) {
        if (df_phase == 0) {                       /* B = referencni snimek */
            uint32_t t0 = (uint32_t)get_ms_clock();
            df_snap(df_b);
            df_snap_ms = (uint32_t)get_ms_clock() - t0;
            df_tA = df_tB = now; df_phase = 1;
            return;
        }
        if (df_phase == 1 && (now - df_tB) >= DF_GAP) {   /* dalsi vzorek sumu */
            df_snap(df_t);
            for (uint32_t i = 0; i < df_words; i++)
                if (df_t[i] != df_b[i] && !(df_noise[i >> 3] & (1u << (i & 7)))) {
                    df_noise[i >> 3] |= (uint8_t)(1u << (i & 7)); df_noise_n++;
                }
            df_nsamp++; df_tB = now;
        }
        return;
    }

    /* ═══ FAZE 1x3 — az po ustaleni ════════════════════════════════════════
     * Referenci mame i kdyby se stihl jediny snimek (`nsamp=0`); pak je ale
     * vysledek bez sumove masky a je to v hlavicce souboru videt. */
    if (df_phase == 1 && is1x3) {
        if (!df_tC) { df_tC = now; return; }
        if ((now - df_tC) < DF_SETTLE) return;
        uint32_t t0 = (uint32_t)get_ms_clock();
        df_write();
        df_ms = (uint32_t)get_ms_clock() - t0;
        df_phase = 3;
    }
}

static void df_alloc(void)
{
    if (!DIFF_ON) return;
    df_words = ((sc_rng[0][1] - sc_rng[0][0]) + (sc_rng[1][1] - sc_rng[1][0])) / 4u;
    uint32_t need = df_words * 4u * 2u + ((df_words + 7u) / 8u) + 0x1000u;
    struct memSuite *su = srm_malloc_suite(0);
    if (!su) return;
    struct memChunk *c = GetFirstChunkFromSuite(su);
    if (!c) { srm_free_suite(su); return; }
    uint32_t a  = (uint32_t)GetMemoryAddressOfMemoryChunk(c);
    uint32_t sz = (uint32_t)GetSizeOfMemoryChunk(c);
    if (!a || sz < need) { srm_free_suite(su); return; }
    a = (a + 63u) & ~63u;                     /* R049: zarovnat, ne 4 B */
    df_suite = su; df_pool = a; df_poolsz = sz;
    df_b     = (uint32_t *)a;
    df_t     = (uint32_t *)(a + df_words * 4u);
    df_noise = (uint8_t  *)(a + df_words * 8u);
    for (uint32_t i = 0; i < (df_words + 7u) / 8u; i++) df_noise[i] = 0;
}

/* ══ R057: PREDLOHA VELIKOSTI HD BUFFERU V ICU RAM ══════════════════════════
 * R056 nasel `0x04FA0EE0` (= 1274 x 3808) DVAKRAT vedle sebe na `0x000E716C`
 * a `0x000E7170`, obklopene nulami ⇒ [[reference_hd_velikost_v_RAM_0xE716C_2026_08_29]].
 * Dve kopie sedi na dve stridajici se adresy bufferu ⇒ deskriptor dvojiteho bufferu.
 * `C0F04A10` se pritom NIKDY nezapisuje pres engio (R054) ⇒ registr se plni odsud.
 *
 * Princip je tentyz, ktery jediny v teto serii kdy zabral (te2 cache, R044):
 * NEPSAT do registru, prepsat PREDLOHU a nechat Canona registr naplnit.
 *
 * ⚠️ SMER JE ZAMERNE DOLU. Cil je 2340 radku, ale kdyby registr rekl 2340 a
 * skutecna alokace mela 1274, DMA by pretekla do cizi pameti. Proto se nejdriv
 * BEZPECNE dokazuje mechanismus: 1274 -> **1273**, tedy o radek MIN. Kdyz
 * `C0F04A10` nasleduje na `4f90ee0`, je predloha pakou a teprve pak se pujde nahoru
 * (spolu s vlastnim, dost velkym bufferem).
 * Klicuje se HODNOTOU (`0x04FA0EE0`), takze se nikdy nepise pres neco jineho. */
#define E7_SET  0   /* R058: mrtve — ta dve slova jsou zrcadlo, ne predloha */
#define E7_A    0x000E716Cu
#define E7_B    0x000E7170u
#define E7_NAT  0x04FA0EE0u
#define E7_TGT  0x04F90EE0u      /* 1273 x 3808 — o jeden radek MIN, bezpecny smer */
#define E7_WIN  0x000E7100u
#define E7_WN   32
static volatile uint32_t e7_n = 0, e7_rev = 0;
static uint32_t e7_t = 0, e7_a0 = 0, e7_b0 = 0, e7_win[E7_WN];

/* ══ R058: TEST PROPUSTNOSTI — prodlouzit snimkovou periodu ═════════════════
 * Od R046 stoji vsechno na jednom pevnem faktu: `C0F11394 = 2340` obraz zastavi,
 * vsechno ostatni drzi. Vyklad „je to presah HD bufferu" byl ale DOMNENKA — stal
 * jen na tom, ze `hdsz` zustava 1274 — a **nikdy se neotestoval**, protoze `hdsz`
 * se nepodarilo zmenit ani jednou z OSMI cest (poll, `SetEDmac`, `_EngDrvOut`,
 * RAM predloha) ⇒ [[project_R057_predloha_je_jen_zrcadlo_2026_08_29]].
 *
 * Zbyva druha vetev, ohlasena uz v R051: **develop nestihne 2340 radku ve snimkove
 * periode**. Testuje se primo a JEDNOU promennou — periodu prodlouzime 2x.
 *
 * ⚠️ POZOR NA VYKLAD: `CLAUDE.md` ma `C0F06xxx` na dead-listu jako PAKU pro tear
 * (senzor ma V-headroom, V_total 2600 vs RAW_V 2402). Tady se nepouziva jako paka,
 * ale jako RIZENA PROMENNA testu — a i kdyby test vysel, reseni to samo o sobe
 * neni (nizsi fps je cena, ne cil). Tuhle distinkci nesmichat.
 *
 * TimerB `C0F06014` = V_total; vetsi hodnota = delsi perioda = nizsi fps.
 * Nativ se CTE za behu, nehada se, a nasobi dvema. */
#define FPSX     0   /* R060: vypnuto — R059 propustnost vyloucil */
#define TMR_B    0xC0F06014u
#define FPS_MUL  2
static volatile uint32_t fx_n = 0, fx_rev = 0;
static uint32_t fx_t = 0;

/* R060: SIZE se NENASAZUJE. `C0F11394` nas zastavilo 13 kol po sobe a Bilal ho
 * v souvislosti s vyskou nahledu vubec nezminuje — jeho cesta je 08184 + EDMAC#9.
 * Tenhle beh testuje JEHO cestu, ne nasi. */
/* ═══ B1239 — `C0F11394` ZKUSIT PRIMO, ted uz s funkcni sadou ═════════════
 * Retez uzavren (2026-08-30):
 *  - `C0F11394` se za behu **nepise ani jednou** (`g94_seen=0`, `ga0_seen=0`)
 *    a to i pres bounce ⇒ neni to zavod, nikdo o nej nesoupeři.
 *  - V EEKO je jeho zapisovatel `fn_01E074D8` (formule `(V-1)<<16|(H-1)`,
 *    `V = [src+0x10]`, v modu 2 delene TREMI = 1x3 binning), ale **nema v celem
 *    EEKO image zadneho volajiciho** (ani BL, ani B.W, ani ukazatel) ⇒ mrtvy kod.
 *  - V ICU patri `C0F11394` do tabulky dvojic registru `@0xFF68B7DC`, tedy do
 *    rodiny generatoru `FUN_ff68b1f8` / `FUN_ff68b91c` — a ta se v X1 **NEVOLA**
 *    (R030: `GEN hits=0`).
 * ⇒ V X1 se `C0F11394` nastavi **jednou pri stavbe cesty** (jako `C0F11548`,
 *   R031) a **uz nikdy**. Nikdo ho nedrzi, nikdo ho nevraci.
 *
 * A hlavne: B1227 dokazal, ze **zed neni `11394`** — mrzela DEKLARACE psana
 * `engio_write` z pollu, kterou uz nahradila substituce a LV zije.
 * ⇒ Tedy poprve muzeme `11394` zapsat primo, v sestave, ktera drzi.
 * Zapisuje se az v 12 s, dlouho po te2 (~3 s) a po deklaraci, aby sel pripadny
 * efekt v case jednoznacne pripsat. */
#define SIZE_DELAY 12000
static uint32_t sz_t = 0, sz_chg0 = 0, sz_hd0[2], sz_hd1[2];
/* R045: v R044 se deklaracni strana VRATILA na nativni behem ~2 s (t=3126 zapsano,
 * t=5169 uz SIZE zpet, t=13221 vsechno zpet) — psalo se totiz JEN JEDNOU.
 * Resizer pak cekal 2340 radku, ale producent dodaval 1274. Tohle to drzi. */
static volatile uint32_t t4_rev = 0;
static uint32_t t4_after[5];

/* ══ R043: SELEKTOROVA PAKA — zmenit VSTUP EEKO, ne registr ═════════════════
 * R042 zmeril dve veci, ktere dohromady davaji tenhle test:
 *  1. Zapis hodnot do C0F11548 mrzne BEZ OHLEDU na casovani (i pri prestavbe cesty).
 *  2. Obnovu instance po bounci NEVIDELA ani jedna ze CTYR ICU cest
 *     (L15/I15/S15/GEN = 0) pri aktualizovanem shadow ⇒ programuje ji EEKO.
 * ⇒ Paka nemuze byt na registru. Musi byt na VSTUPU EEKO.
 *
 * EEKO vybira radek podle `g_config[0]` z tabulky 0x01E4C284 (krok 0x38)
 * ⇒ [[reference_EEKO_CESTA_ROZKLICOVANA_2026_08_29]]. Tabulka prectena z ROM
 * (ROM 0xFF91A8C4, EEKO base overen shodou celeho blobu):
 *     idx 1 : 1 -> 1        1:1        <- ZIVY v 1x3 X1
 *     idx 2 : 107 -> 120    1.12       zvetsuje
 *     idx 3 : 637 -> 426    0.669      ZMENSUJE
 *     idx 4 : 637 -> 540    0.848      ZMENSUJE  <- Canon ho pouziva ve FOTO LV (1274->1080)
 * Berem idx 4: jedina zmensovaci konfigurace, o ktere vime, ze na tomhle
 * kremiku prokazatelne bezi. Vstup 637 sedi na soucasny tok (637/640).
 * NIC SE NEHADA — je to Canonuv vlastni radek, jen jinak vybrany.
 *
 * A ZALEZI NA POradi: g_config[0] se prepise DRIV, nez prijde bounce, protoze
 * instanci EEKO preprogramuje prave pri navratu z x5 (R042, t=10269).
 * Bounce je zaroven ZACHRANNA BRZDA — R042 ukazal, ze zmrzlou LV ozivi. */
#define GSEL     0   /* R044: vypnuto — R043 dokazal, ze g_config[0] vyber neridi */
static volatile uint32_t gsel_n = 0, gsel_rev = 0;
static uint32_t gsel_t = 0, gsel_nat = 0xFFFFFFFFu, gsel_after = 0xFFFFFFFFu;
static uint32_t gsel_oct0[8], gsel_oct1[8];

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
#define SEL_HOOK_ADDR 0xFF323660u
#define SEL_HOOK_ORIG 0xE92D41F0u        /* push {r4,r5,r6,r7,r8,lr} */
#define SEL_RING 24
static int sel_ret = -1;
static volatile uint32_t sel_seen = 0;   /* sel_hits deklarovano vyse */
static uint32_t sel_r0[SEL_RING], sel_dst[SEL_RING], sel_idx[SEL_RING], sel_r3[SEL_RING];
static uint32_t sel_ca[SEL_RING], sel_ms[SEL_RING], sel_ds[SEL_RING], sel_r68[SEL_RING];

static void sel_hook_b(uint32_t *regs, uint32_t *stack, uint32_t pc)
{
    sel_hits++;
    uint32_t i = sel_seen % SEL_RING;
    sel_r0[i]  = regs[0];
    sel_dst[i] = regs[1];
    sel_idx[i] = regs[2];
    sel_r3[i]  = regs[3];
    sel_ca[i]  = (uint32_t)PATCH_HOOK_CALLER();
    sel_ds[i]  = (uint32_t)lv_dispsize;
    sel_r68[i] = (uint32_t)shamem_read(0xC0F06804u);
    sel_ms[i]  = (uint32_t)get_ms_clock();
    sel_seen++;
}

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
#define B4SET 0   /* B1399: VYP — PASIVNI PROBE. Bylo: B1395: ZAP (jako B1367) */
static volatile uint32_t b4set_n = 0;
static uint32_t b4set_t = 0, b4set_oct[8], b4set_prod[3];
/* B1396 — pravidlo #4 doslovne: pocitame SKUTECNE volane engio_write(),
 * ne stav `#define`. B1395 mel B4SET=1 i B4RA_ON=1, ale B1373/B1378 ty
 * zapisy z KODU odstranily => `1155C` nikdo nenapsal a do pipeline sla jen
 * `11394=923076f`, tedy prave ta pulka, ktera sama zabiji (B1354).
 * ⇒ [[feedback_flag_zap_ale_zapis_vymazan_z_kodu]] */
static uint32_t b4s_edmac[] = { 0xC0F26808u, 0x0188F800u,
                                0xC0F26810u, 0x09230010u, 0xFFFFFFFFu };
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
static uint32_t b4s_prod[]  = { 0xC0F08184u, 0x00000923u,
                                0xC0F38024u, 0x09230207u,
                                0xC0F11394u, 0x0923076Fu, 0xFFFFFFFFu };  /* B1395: zpet jako B1367 */
/* ══ B1378 — SHRINK JEN PRES POMEROVE POLE `C0F1154C` ══════════════════════
 * B1377 (pracovni sada + EEKO pomer + `+0x164=2340`) skoncil stejne jako B1373:
 * `# PVREG 11394 = 2ff047f` ⇒ **`+0x164 = 2340` srazi `11394` na x5** i s plnou
 * pracovni sadou a `GEO_ON` ⇒ EEKO cesta pro shrink je uzavrena.
 *
 * Zbyva shrink v **resizeru**, ale **bez** dotceni vstupniho pole `1155C`
 * (to bylo 5x smrtelne). Nikdy jsme nezkusili napsat **JEN pomer**:
 *   nativ `C0F1154C = 0x027D0280` = 637/640  (skoro 1:1)
 *   nase  `C0F1154C = 0x027D0492` = 637/1170 (= 1274/2340)
 * Logika: `E9V` ted producenta **skutecne krmi na 2340**, takze resizer dostava
 * 2340 radku; kdyz mu zmenime jen POMER, vystup vyjde 1274 = nativni `11558`
 * (`0x4FF`) ⇒ zadny nenativni VYSTUP, jen jina redukce.
 * Jedina zmena proti B1376 (= pracovni sada + ED9). */
static uint32_t b4s_ratio[] = { 0xC0F1154Cu, 0x027D0492u, 0xFFFFFFFFu };

static uint32_t b4s_oct[]   = { 0xC0F11548u, 0x00000000u,   /* ZMENSOVANI (out<in) */
                                0xC0F1154Cu, 0x027D0492u,   /* B1349: 637/1170 = 2340->1274 (bylo 64/117 = 1280) */
                                0xC0F11550u, 0x00090000u,   /* faze (R034: neskodna) */
                                0xC0F11554u, 0x00000000u,
                                0xC0F11558u, 0x000004F9u,   /* B1349: out-1 = 1273 = platno (bylo 1279) */
                                0xC0F1155Cu, 0x0923076Fu,   /* in = 2340 x 1904 */
                                0xC0F11560u, 0x00000000u,
                                0xC0F11564u, 0x00000000u, 0xFFFFFFFFu };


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
static void b4ra_step(void)
{
    if (!B4RA_ON || !b4set_n || b4ra_try >= B4RA_MAX) return;
    if (!IS13V((uint32_t)shamem_read(0xC0F06804u))) return;
    /* B1355 — hlida se uz JEN `C0F1155C`. `C0F11394` do sady nepatri
     * (kazda jeho nenativni platnost = `rot 0`, B1354), takze se ani
     * nepouziva jako spoust. */
    uint32_t oct = (uint32_t)shamem_read(0xC0F1155Cu);
    uint32_t cur = (uint32_t)shamem_read(0xC0F11394u);   /* B1366: zpet i develop-OUT */
    if (oct == 0x0923076Fu && cur == 0x0923076Fu) return;   /* obe drzi, nesahat */
    if (b4ra_try) b4oc_rev++;                       /* vratilo se po nasem zapisu */
    b4ra_try++;
    b4oc_try++;
    engio_write(b4s_prod); w_prod++;                /* B1396: poradi jako pri B4SET */
    engio_write(b4s_oct);  w_oct++;                 /* B1396: ZPET (B1367) — bez nej neni sada koherentni */
    if ((uint32_t)shamem_read(0xC0F1155Cu) == 0x0923076Fu) { b4ra_land++; b4oc_land++; }
    b4ra_t = (uint32_t)get_ms_clock();
}

static void b4_hook_b(uint32_t *regs, uint32_t *stack, uint32_t pc)
{
    uint32_t a = regs[0];                 /* param_1 = payload, jeste PRED memcpy */
    if (!a || (a & 3)) return;
    volatile uint32_t *p = (volatile uint32_t *)a;
    uint32_t i = b4_hits % B4_RING;
    b4_ds[i]    = (uint32_t)lv_dispsize;
    b4_g0[i]    = p[0];                   /* index rezimu */
    b4_g1[i]    = p[1];                   /* HRADLO quadu */
    b4_h[i]     = p[0x15c / 4];
    b4_v[i]     = p[0x164 / 4];
    b4_r6804[i] = shamem_read(0xC0F06804);
    b4_hits++;

    if (G164_VAL && p[0] == 1u && IS13V((uint32_t)shamem_read(0xC0F06804u))
        && p[0x164 / 4] != (uint32_t)G164_VAL) {
        p[0x164 / 4] = (uint32_t)G164_VAL;
        g164_subs++;
    }

    /* R042/C — cela koherentni sada PRI PRESTAVBE, jednou, jen na 1x3 pruchodu */
    if (B4SET && !b4set_n && p[0] == 1u
        && IS13V((uint32_t)shamem_read(0xC0F06804u)))
    {
        b4set_n++;
        b4set_t = (uint32_t)get_ms_clock();
        if (RAT_ON) {                    /* B1378 — jen pomerove pole */
            rat_pre = (uint32_t)shamem_read(0xC0F1154Cu);
            engio_write(b4s_ratio);
            rat_post = (uint32_t)shamem_read(0xC0F1154Cu);
            rat_n++;
        }
        /* B1396 — ZPET jako B1367: cela sada, v poradi edmac -> prod -> oct.
         * B1373/B1378 tyhle tri radky odstranily; B1395 pak mel flagy zapnute
         * a presto psal jen `b4s_prod` z `b4ra_step` => nekoherentni a smrtelne. */
        engio_write(b4s_edmac); w_edmac++;        /* 1 — redirect NEJDRIV */
        /* 🐛 B1398 — ZAPIS ODSUD PRYC. B1397 tady psal a `# HDSZ pred = 0x03000900`
         * ukazalo, ze kanal byl v tu chvili jeste ve **tvaru x5** (768 x 1152 px)
         * ⇒ cesta se teprve prestavovala a Canon nas zapis 2x prepsal.
         * Ted se pise az v pollu, po podpisu **nativniho 1x3** tvaru.
         * ⇒ [[reference_ROM_batch_2026_09_09_40_per_mode_listu]] (R7)
         * Tady uz jen PASIVNI snimek deskriptoru, at je videt vychozi stav. */
        if (!adsc_b4_n) {
            for (int k = 0; k < ADSC_N; k++)
                adsc_b4[k] = (uint32_t)shamem_read(adsc_reg[k]);
            adsc_b4_n = 1;
        }
        engio_write(b4s_prod);  w_prod++;         /* 2 — producent + develop-OUT SIZE */
        engio_write(b4s_oct);   w_oct++;          /* 3 — osmice resizeru */
        b4set_prod[0] = (uint32_t)shamem_read(0xC0F08184u);
        b4set_prod[1] = (uint32_t)shamem_read(0xC0F38024u);
        b4set_prod[2] = (uint32_t)shamem_read(0xC0F11394u);
        for (int k = 0; k < 8; k++)
            b4set_oct[k] = (uint32_t)shamem_read(0xC0F11548u + 4u * (uint32_t)k);
    }

    /* B1292: zapis z `b4_hooku` ZRUSEN — v tu chvili byla vetsina registru
     * jeste v x5 tvaru (`pred=30f048f`) a Canon je pak prepsal na nativni X1.
     * Sada se ted substituuje ZA LETU v `engio_hook`u (Bilaluv `reg_override`). */

    /* B1277 — cela V-trojice u zdroje (viz blokovy komentar u PV_ON) */
    if (PV_ON && p[0] == 1u && p[0x13c / 4] == PV_H && p[0x144 / 4] == PV_NAT) {
        uint32_t r6804 = shamem_read(0xC0F06804);
        pv_hits++;
        if (IS13V(r6804)) {
            if (!pv_subs) {
                pv_pre[0] = p[0x144 / 4];
                pv_pre[1] = p[0x164 / 4];
                pv_pre[2] = p[0x188 / 4];
                pv_t      = (uint32_t)get_ms_clock();
                pv_ds     = (uint32_t)lv_dispsize;
                pv_6804   = r6804;
                /* B1279 — je presmerovani bufferu uz ucinne PRAVE TED? */
                pv_armed  = plb_arm;
                pv_a08    = (uint32_t)shamem_read(0xC0F04A08u);
                pv_a10    = (uint32_t)shamem_read(0xC0F04A10u);
                pv_hdadr  = hd_addr;
            }
            if (PV_DOV && PVM_MODE == 3u) {
                p[0x144 / 4] = (uint32_t)PV_TGT;
                p[0x164 / 4] = (uint32_t)PV_TGT;
            }
            /* ══ B1325 — SUBSTITUOVAT KAZDOU ZPRAVU, ne jen prvni ═══════════
             * B1324 zmeril, ze `pv_hits=2` (v B1322 jen 1) a `pve_vmin=1135`
             * = EEKO nasi geometrii SPOCITALO, ale DRUHA, nativni zprava ji
             * prepocitala zpet na 1904/1274. Jednorazove guardy (`!pv_g1s`
             * atd.) byly ta chyba — nativ se vratil sam.
             * ⇒ substituovat pri KAZDEM pruchodu hradlem; nativni hodnoty si
             *   ulozit jen poprve (aby log porad ukazal, z ceho se vychazi). */
            if (PV_G1 && (PVM_MODE & 1u)) {   /* otevrit skalovaci vetev */
                if (!pv_g1s) pv_g1n = p[1];
                p[1] = 0u;
                pv_g1s++;
            }
            if (PVI_ON && (PVM_MODE & 2u)) {  /* index rezimu = jina polozka tabulky */
                if (!pvi_s) pvi_n0 = p[0];
                p[0] = PVI_IDX;
                pvi_n1 = p[0];
                pvi_s++;
            }
            /* ══ B1340 — STRIDE. Jedina vec, ktera po dnesku zbyva. ═══════
             * B1339: tyhle registry pise **EEKO**, ne ICU (na engio chokepointu
             * `1A00C/11394/1155C` **0 zapisu**, pritom `C0F3xxxx` tam ma 55 455)
             * ⇒ [[project_B1339_registry_NEJDOU_pres_ICU_engio_2026_09_01]].
             * Vsechny ICU cesty jsou tim uzavrene. Ziva zustava jedina stopa:
             * `g1=0` SAMO nedalo mrtvy obraz, ale **PRUHY** (B1328) — develop
             * bezel a user je videl. Pruhy = **delka radku nesedi**.
             * A `hdsz = (g_config+0x144 << 16) | 2*(g_config+0x150)`, pricemz
             * `+0x150` jsme ve VSECH behech nechali nativnich **1904**, zatimco
             * `g1=0` prehodilo zdroj na x5 geometrii **1152**
             * (`# PVREG 1A00C=2ff047f` v B1328).
             * ⇒ dorovnat `+0x150` na tutez sirku = jednoprovmenny test te hypotezy.
             * Hodnota NENI odhad: je to `1152` z `C0F1A00C` tehoz behu.        */
            if (PVST_ON && (PVM_MODE & 1u)) {
                if (!pvst_s) pvst_n0 = p[0x150 / 4];
                p[0x150 / 4] = (uint32_t)PVST_VAL;
                pvst_w = p[0x150 / 4];
                pvst_s++;
            }
            /* B1344 — vstupni rozmery; `g0`/`g1` se NEMENI */
            if (PVIN_ON) {
                if (!pvin_s) { pvin_h0 = p[0x15c / 4]; pvin_v0 = p[0x164 / 4]; }
                if (PVIN_H) p[0x15c / 4] = (uint32_t)PVIN_H;
                if (PVIN_V) p[0x164 / 4] = (uint32_t)PVIN_V;
                pvin_s++;
            }
            if (PVH_ON && PVM_MODE == 3u) {   /* B1323 — vstupni H dolu, at outH sedne */
                if (!pvh_s) pvh_n0 = p[0x15c / 4];
                p[0x15c / 4] = (uint32_t)PVH_VAL;
                pvh_n1 = p[0x15c / 4];       /* zpetne cteni = dosedlo? */
                pvh_s++;
            }
            /* ══ B1326 — KOHERENTNI H SADA, ne jen `+0x15c` ═════════════════
             * B1325 zmerila v `LOTUS` `G` radcich, ze H zije ve VIC polich:
             *   S+0x13c = 1904 · S+0x150 = 1904 · S+0x15c = 1904 · S+0x170 = 1152
             * a my hybali **jednim ze ctyr**. Nekoherentni payload ⇒ EEKO se
             * zasekne (nahled zamrzl v 3946 ms, `DGR=0` po zbytek behu) a cely
             * retez spadl na 3x3 (`S+150` 1904→1152, `PVE` 1152/768 pri 6804=1x3).
             * ⇒ presne [[feedback_deadend_incomplete_set_lens]] / „pravidlo balíku".
             * `+0x170` zustava nativni: meri **1152 i v 1x3 i v 3x3**, takze to
             * neni sirka teto cesty a nemame merenim podlozeno, cim ho nahradit. */
            if (PVH2_ON) {
                if (!pvh2_s) {               /* nativy jen poprve */
                    pvh2_n13c = p[0x13c / 4];
                    pvh2_n150 = p[0x150 / 4];
                    pvh2_n170 = p[0x170 / 4];
                }
                p[0x13c / 4] = (uint32_t)PVH_VAL;
                p[0x150 / 4] = (uint32_t)PVH_VAL;
                pvh2_w13c = p[0x13c / 4];
                pvh2_w150 = p[0x150 / 4];
                pvh2_s++;
            }
            /* B1285 — a hned k tomu skutecny pomer, drive nez si EEKO zpravu vezme */
            if (PVR_ON && !pvr_s) {
                pvr_n0 = (uint32_t)MEM(PVR_ADDR + 0x08u);   /* nativ pred */
                pvr_d0 = (uint32_t)MEM(PVR_ADDR + 0x0Cu);
                MEM(PVR_ADDR + 0x08u) = PVR_NUM;
                MEM(PVR_ADDR + 0x0Cu) = PVR_DEN;
                pvr_n1 = (uint32_t)MEM(PVR_ADDR + 0x08u);   /* zpetne cteni */
                pvr_d1 = (uint32_t)MEM(PVR_ADDR + 0x0Cu);
                pvr_s++;
            }
            if (PV_DO188) p[0x188 / 4] = (uint32_t)PV_TGT;
            /* B1281 — producent nahoru SYNCHRONNE, drive nez si EEKO zpravu prevezme */
            if (PVP_ON && !pvp_subs) {
                pvp_pre  = (uint32_t)shamem_read(0xC0F08184u);
                engio_write(pvp_list);
                pvp_post = (uint32_t)shamem_read(0xC0F08184u);
                pvp_subs++;
            }
            /* B1280 — adresa naseho bufferu do TEHOZ balíku */
            if (PVB_ON && hd_addr) {
                if (!pv_bufsubs) pv_b134n = p[0x134 / 4];   /* nativ pred zapisem */
                p[0x134 / 4] = hd_addr;
                pv_b134w = p[0x134 / 4];                    /* zpetne cteni */
                pv_bufsubs++;
            }
            pv_post[0] = p[0x144 / 4];       /* zpetne cteni = dosedlo? */
            pv_post[1] = p[0x164 / 4];
            pv_post[2] = p[0x188 / 4];
            pv_subs++;
        } else {
            if (!pv_miss) pv_6804 = r6804;   /* podpis sedl, readout jeste ne */
            pv_miss++;
        }
    }

    if (!GATE_OPEN) return;
    if (p[0] != 1u) return;                                  /* jen X1 entry */
    if (!IS13V((uint32_t)shamem_read(0xC0F06804u))) return;      /* jen zivy 1x3 */
    if (p[1] == 0u) return;                                  /* uz otevrene */
    p[1] = 0u;
    b4_subs++;
}

static void sslt_hook_b(uint32_t *regs, uint32_t *stack, uint32_t pc)
{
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
    if (SSLT_SH_ON && pset_armed && init_gate() && p[0x1c / 4] == 1280u) {
        for (int k = 0; k < (int)(0x11Cu / 4u); k++) sslt_sh[k] = p[k];
        sslt_sh[0x1c / 4] = SSLT_SH_V;
        /* B1468 — pyramida (5 urovni „shrink") ma buffery na 1280 ř. (VBT: L0 sel7 0x500000,
         * hned za nim sel f + capture RAW 0x4D31A000). V L0 = S'[0xc] - S[0xf] (FUN_ff50c0a8),
         * S'[0xc] = S+0x1C + 4 ⇒ S[0xf] = 2356 - 1280 = 1076 drzi pyramidu na nativu,
         * 38134/38070 (plna vyska) na S[0xf] nezavisi. Overeno: nativ 1284-4=1280 ✔,
         * B1465 zive 2356-4=2352 ✔ (3844C). */
        if (SSLT_PYR_FIX) sslt_sh[0x3c / 4] = SSLT_SH_V + 4u - 1280u;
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

    if (RAMP_OUT_V) { p[0x1c / 4] = RAMP_OUT_V; sslt_applied++; }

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

static void lv_liveness_tick(void)
{
    uint32_t a = lv_buf_live();          /* B1306 — zivy buffer, ne stale global */
    if (!a) return;
    uint32_t sum = 0;
    for (int i = 0; i < 256; i++) sum = (sum << 1) ^ MEM(a + (uint32_t)i * 1024u);
    if (sum != lv_sum)
    {
        lv_sum = sum;
        lv_chg++;
        lv_last_ms = (uint32_t)get_ms_clock();
    }
}

/* Unikatni prefix z RTC (DDHHMMSS), jednou za sezeni — prevzato z puvodniho
 * cam_dump (B989). Pri vypadku RTC se spadne na uptime, at se aspoň v ramci
 * jednoho sezeni nic neprepisuje. */
static void init_run_no(void)
{
    if (run_no) return;
    struct tm now;
    now.tm_mday = 0; now.tm_hour = 0; now.tm_min = 0; now.tm_sec = 0;
    LoadCalendarFromRTC(&now);
    uint32_t st = (uint32_t)((now.tm_mday % 100) * 1000000
                           + (now.tm_hour % 100) * 10000
                           + (now.tm_min  % 100) * 100
                           +  now.tm_sec  % 100);
    if (!st) st = (uint32_t)(get_seconds_clock() & 0xFFFFFF);
    run_no = st;
}

static const char *log_path(const char *name)
{
    static char lp[64];
    snprintf(lp, sizeof(lp), "ML/LOGS/pt0%08d_%s", (int)run_no, name);
    return lp;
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

static uint32_t dump0_r = 0;
static uint32_t dump0_ms = 0, dump1_ms = 0, dump2_ms = 0;
static uint32_t lv_since = 0;
static uint32_t lv1x3_since = 0;
static volatile int dumps_done = 0;

static int write_dump(const char *num, const char *tag)
{
    uint32_t a = lv_buf_live();          /* B1306 — zivy buffer, ne stale global */
    if (!a) return 0;

    char nm[24];
    snprintf(nm, sizeof(nm), "%s_%s.yuv", num, tag);
    FILE *f = FIO_CreateFile(log_path(nm));
    if (f)
    {
        FIO_WriteFile(f, (void *)a, DUMP_W * DUMP_H * 2);
        FIO_CloseFile(f);
    }

    snprintf(nm, sizeof(nm), "%s_%s.log", num, tag);
    f = FIO_CreateFile(log_path(nm));
    if (f)
    {
        static char h[400];
        int n = snprintf(h, sizeof(h),
            "=== DUMP %s R=%s t=%dms ds=%d === BUILD " BUILD_ID " DECIM=%d\n"
            "SENSOR:  06804=%08x 08184=%08x\n"
            "CH0:     38024=%08x 383D4=%08x 383DC=%08x\n"
            "DEV:     11394=%08x 1A00C=%08x 1155C=%08x 3B054=%08x\n"
            "LVBUF:   chg=%d age=%dms  vram=%08x w=%d h=%d pitch=%d\n",
            num, tag, (int)get_ms_clock(), (int)lv_dispsize, (int)DECIM_ON,
            (unsigned)shamem_read(0xC0F06804), (unsigned)shamem_read(0xC0F08184),
            (unsigned)shamem_read(0xC0F38024), (unsigned)shamem_read(0xC0F383D4),
            (unsigned)shamem_read(0xC0F383DC),
            (unsigned)shamem_read(0xC0F11394), (unsigned)shamem_read(0xC0F1A00C),
            (unsigned)shamem_read(0xC0F1155C), (unsigned)shamem_read(0xC0F3B054),
            (int)lv_chg, (int)((uint32_t)get_ms_clock() - lv_last_ms),
            (unsigned)a, (int)vram_lv.width, (int)vram_lv.height, (int)vram_lv.pitch);
        FIO_WriteFile(f, h, n);
        FIO_CloseFile(f);
    }
    dumps_done++;
    return 1;
}

/* ══ B1405 — DUMP FULL-HEIGHT CAPTURE BUFFERU (Idea 2 feasibility) ═══════════
 * 2026-06-09 zjistilo (register trace), ze capture EDMAC pise ~2399 radku full
 * FOV, ale nikdy nevstoupi do develop (crop 2399->1288 na capture->develop
 * rozhrani). NIKDY se to ale NEDUMPLO jako obraz. Tady SAMI najdeme ten kanal
 * a zmensime jeho obsah do 720x480 grayscale, at VIDIME, jestli je tam cely FOV
 * (spodek sceny). Kdyz ano => Idea 2 (DIY 2:1 decimace do preview) je feasible.
 * PASIVNI: jen cteni. EDMAC layout: ch N adresa = C0F04008 + N*0x100, size
 * = C0F04010 + N*0x100 = (yb<<16)|xb (overeno na ch0x0A = C0F04A08/A10). */
/* ══ B1427 — DUMP DEVELOP BUFFERU (`007_DEV.yuv`) ════════════════════════════
 * B1426 nechal nezodpovezenou jedinou otazku: vyrobil develop 2340 RADKU OBRAZU,
 * nebo jen zvedl deklaraci? `*_lvsrc.yuv` na to NEodpovida — lezi na 0x15617800
 * a jeho skutecny krok je 3840 B (1920 px), ne 1776 (zmereno skenem kroku).
 * Spravny cil je kanal 0x0A: adresa `C0F04A08`, velikost `C0F04A10` (yb x xb).
 * Krok se NEHADA, bere se z `xb`. UNCACHED alias, at vidime DMA data.
 * Horni bajt 32b slova = Y (bajty jsou U Y V Y, tedy offset 3 = Y). */
/* ═══ B1465 — PASIVNI: platno ch 0x00 + mux registry LCD vetve ═════════════
 * Ghidra agent 26.09.: LCD (ch 0x05) i platno 1920x1080 (ch 0x00) jdou z develop
 * ringu (ch 0x1C) pres inst1; vyska LCD vetve je odvozena z C0F11558+1 (ch 0x05
 * yb 476 = floor(floor(1274/2)*3/4)-1 ✔ overeno vypoctem). LCD presto ukazuje
 * horni 1274 ř. 1:1 ⇒ bud (a) LCD odbocuje PRED inst1 V, nebo (b) inst1 V
 * neskaluje. Rozhodne platno: stlacene = (a), nestlacene = (b). NIC SE NEPISE. */
static volatile int cnv_done = 0;
static volatile uint32_t cnv_addr = 0, cnv_size = 0, cnv_t = 0;
static const uint32_t mux_reg[] = {
    0xC0F110C0u, 0xC0F11100u, 0xC0F11104u, 0xC0F11108u, 0xC0F11110u, 0xC0F11114u, 0xC0F116FCu,
    0xC0F11508u, 0xC0F1150Cu, 0xC0F11510u, 0xC0F11514u, 0xC0F11518u, 0xC0F1151Cu, 0xC0F11520u, 0xC0F11524u,
    0xC0F11548u, 0xC0F1154Cu, 0xC0F11550u, 0xC0F11554u, 0xC0F11558u, 0xC0F1155Cu,
    0xC0F11588u, 0xC0F1158Cu, 0xC0F11590u, 0xC0F11594u,
    0xC0F112C4u, 0xC0F112C8u, 0xC0F112CCu, 0xC0F112D0u, 0xC0F112D4u, 0xC0F112D8u, 0xC0F112DCu,
    0xC0F118A8u, 0xC0F118ACu, 0xC0F118B0u, 0xC0F118B4u,
    0xC0F11248u, 0xC0F1124Cu, 0xC0F11A88u, 0xC0F11AC8u, 0xC0F11ACCu, 0xC0F11ADCu,
    0xC0F0502Cu, 0xC0F05014u, 0xC0F05000u, 0xC0F04008u, 0xC0F04010u, 0xC0F04508u, 0xC0F04510u,
    0xC0F3847Cu, 0xC0F3845Cu, 0xC0F384ACu, 0xC0F3848Cu, 0xC0F3ABD8u, 0xC0F3AC0Cu,
    0xC0F384BCu, 0xC0F384DCu, 0xC0F384ECu, 0xC0F3850Cu, 0xC0F3851Cu, 0xC0F3853Cu,
    0xC0F39F10u, 0xC0F3ACA8u, 0xC0F39E40u, 0xC0F39EA8u,
    0xC0F11308u, 0xC0F11310u, 0xC0F1133Cu };
#define MUX_N ((int)(sizeof(mux_reg) / sizeof(mux_reg[0])))
static void write_canvas_dump(void)
{
    cnv_done = 1; cnv_t = (uint32_t)get_ms_clock();
    uint32_t a  = (uint32_t)shamem_read(0xC0F04008u);
    uint32_t sz = (uint32_t)shamem_read(0xC0F04010u);
    cnv_addr = a; cnv_size = sz;
    /* 1) mux / blokove registry */
    FILE *f = FIO_CreateFile(log_path("023_MUX.txt"));
    if (f) {
        static char b[160];
        int n = snprintf(b, sizeof(b), "# B1465 LCD vetev: reg = shamem (t=%d ms, 6804=%08x)\n",
                         (int)cnv_t, (unsigned)shamem_read(0xC0F06804u));
        FIO_WriteFile(f, b, n);
        for (int k = 0; k < MUX_N; k++) {
            n = snprintf(b, sizeof(b), "%08x %08x\n", (unsigned)mux_reg[k], (unsigned)shamem_read(mux_reg[k]));
            FIO_WriteFile(f, b, n);
        }
        /* zivy te2 radek (i1,i2 z TE2R_SEL) + jeho prvnich 20 slov */
        uint32_t ii = (uint32_t)MEM(TE2R_SEL + 0x10u), jj = (uint32_t)MEM(TE2R_SEL + 0x14u);
        n = snprintf(b, sizeof(b), "# te2 i1=%d i2=%d radek=%08x :", (int)ii, (int)jj,
                     (unsigned)(TE2R_BASE + ii * 0x488u + jj * 0xE8u));
        FIO_WriteFile(f, b, n);
        if (ii < 8u && jj < 8u) {
            uint32_t rw = TE2R_BASE + ii * 0x488u + jj * 0xE8u;
            for (int k = 0; k < 20; k++) { n = snprintf(b, sizeof(b), " %x", (unsigned)MEM(rw + 4u * (uint32_t)k)); FIO_WriteFile(f, b, n); }
        }
        FIO_WriteFile(f, "\n", 1);
        n = snprintf(b, sizeof(b), "# platno ch0x00 addr=%08x size=%08x (yb=%d xb=%d) -> 022_CANVAS.gray 960x540 luma\n",
                     (unsigned)a, (unsigned)sz, (int)(sz >> 16), (int)(sz & 0xFFFFu));
        FIO_WriteFile(f, b, n);
        FIO_CloseFile(f);
    }
    /* 2) platno: 960x540 luma (kazdy 2. radek, kazdy 2. pixel; UYVY => luma na +1) */
    uint32_t xb = sz & 0xFFFFu, yb = sz >> 16;
    if (!a || xb < 3840u || yb < 1000u) return;
    uint32_t base = (a & ~0x40000000u) | 0x40000000u;
    if ((base & ~0x40000000u) >= 0x20000000u) return;
    /* B1466: 4 bloky po 135 radcich (B1465: 540 malych zapisu, prerusilo se po 142) */
    static uint8_t blk[960 * 135];
    FILE *g = FIO_CreateFile(log_path("022_CANVAS.gray"));
    if (!g) return;
    for (uint32_t q = 0; q < 4u; q++) {
        for (uint32_t y = 0; y < 135u; y++) {
            const volatile uint8_t *row = (const volatile uint8_t *)(base + ((q * 135u + y) * 2u) * xb);
            for (uint32_t x = 0; x < 960u; x++) blk[y * 960u + x] = row[x * 4u + 1u];
        }
        FIO_WriteFile(g, blk, sizeof(blk));
    }
    FIO_CloseFile(g);
}

static void write_dev_dump(const char *nm)
{
    uint32_t addr = (uint32_t)shamem_read(0xC0F04A08u);
    uint32_t size = (uint32_t)shamem_read(0xC0F04A10u);
    devd_addr = addr; devd_size = size;
    uint32_t yb = size >> 16, xb = size & 0xFFFFu;
    if (!addr || yb < 16u || xb < 16u) { devd_done = 1; return; }
    addr |= 0x40000000u;
    static uint8_t dline[DUMP_W * 2];
    FILE *f = FIO_CreateFile(log_path(nm));
    if (f) {
        for (int oy = 0; oy < DUMP_H; oy++) {
            uint32_t sy = (uint32_t)oy * yb / (uint32_t)DUMP_H;
            uint32_t rb = addr + sy * xb;
            for (int ox = 0; ox < DUMP_W; ox++) {
                uint32_t sx = ((uint32_t)ox * xb / (uint32_t)DUMP_W) & ~3u;
                uint32_t w  = (uint32_t)MEM(rb + sx);
                dline[ox * 2]     = (uint8_t)(w >> 24);
                dline[ox * 2 + 1] = 128;
            }
            FIO_WriteFile(f, dline, DUMP_W * 2);
        }
        FIO_CloseFile(f);
    }
    devd_t = (uint32_t)get_ms_clock();
    devd_done = 1;
}

static void write_capture_dump(void)
{
    /* auto-najdi kanal s vyskou ~2399 (full-height capture) */
    uint32_t addr = 0, size = 0, ch = 0xFF;
    for (uint32_t c = 0; c < 0x20u; c++) {
        uint32_t sz = (uint32_t)shamem_read(0xC0F04010u + c * 0x100u);
        uint32_t yb = sz >> 16, xb = sz & 0xFFFFu;
        if (yb >= 2200u && yb <= 2500u && xb >= 1000u) {
            addr = (uint32_t)shamem_read(0xC0F04008u + c * 0x100u);
            size = sz; ch = c; break;
        }
    }
    capd_ch = ch; capd_addr = addr; capd_size = size;
    if (!addr) { capd_done = 1; return; }
    addr |= 0x40000000u;                  /* UNCACHED alias — vid DMA data */
    uint32_t xb = size & 0xFFFFu, yb = size >> 16;

    static uint8_t line[DUMP_W * 2];
    /* B1445: fazi si vybere modul sam, z RADKU UPROSTRED (suda = Bayer parita) */
    capd_off = capd_pick_offset(addr + ((yb / 2u) & ~1u) * xb, xb);
    /* B1446: (1) je buffer zivy? (2) tyz dump dvakrat, podruhe pozpatku */
    live_test(addr + ((yb / 2u) & ~1u) * xb, xb);
    /* B1447: jemny svisly profil, prvni pruchod */
    prof_ta = (uint32_t)get_ms_clock();
    prof_scan(prof_a, addr, xb, yb, prof_ya0, prof_ya1, &prof_sa, &prof_la, &prof_ma);
    prof_ta = (uint32_t)get_ms_clock() - prof_ta;
    prof_save("012_PROFA.bin", prof_a, prof_n);
    prof_report("014_PROFA.txt", prof_sa, prof_la, prof_ma, prof_ta, prof_ya0, prof_ya1);
    hiv_dump("016_HIVA.bin", 0);   /* B1451 */
    capd_a2 = addr; capd_x2 = xb; capd_y2 = yb;      /* pro druhy pruchod */
    capq_dump("010_CAPA.gray", addr, xb, yb, +1);
    capq_dump("011_CAPB.gray", addr, xb, yb, -1);
    FILE *f = FIO_CreateFile(log_path("004_CAP.yuv"));
    if (f) {
        for (int oy = 0; oy < DUMP_H; oy++) {
            uint32_t sy = (uint32_t)oy * yb / (uint32_t)DUMP_H;
            uint32_t rb = addr + sy * xb;
            for (int ox = 0; ox < DUMP_W; ox++) {
                uint32_t sx = (uint32_t)ox * xb / (uint32_t)DUMP_W;
                sx = (sx / CAP_STEP) * CAP_STEP + capd_off;   /* B1445: krok 28 + zvolena faze */
                line[ox * 2]     = (uint8_t)capd_byte(rb + sx);
                line[ox * 2 + 1] = 128;                       /* U/V = sedá */
            }
            FIO_WriteFile(f, line, DUMP_W * 2);
        }
        FIO_CloseFile(f);
    }
    /* ══ B1421 — RAW DUMP JEDNOHO ZDROJOVEHO RADKU (`006_ROW.bin`) ═══════════
     * Zmensenina vyse bere z kazdeho 32b slova horni bajt, coz je hruba a
     * fazove nestabilni intenzita — proto ten dump vypada pruhovane. Abychom
     * packing nemuseli HADAT (14bit zabalene? 16bit? Bayer?), vezmeme JEDEN
     * cely radek bajt po bajtu ze stredu snimku. Offline se pak da zkusit
     * kazda interpretace a videt, ktera da hladky prubeh.
     * Je to xb bajtu (~3,6 kB) a jen cteni. */
    {
        FILE *g = FIO_CreateFile(log_path("006_ROW.bin"));
        if (g) {
            uint32_t rmid = (yb / 2u) & ~1u;          /* suda radka = Bayer parita */
            uint32_t rb = addr + rmid * xb;
            static uint8_t rowb[256];
            for (uint32_t off = 0; off < xb; off += sizeof(rowb)) {
                uint32_t k = xb - off; if (k > sizeof(rowb)) k = sizeof(rowb);
                for (uint32_t i = 0; i < k; i += 4u) {
                    uint32_t w = (uint32_t)MEM(rb + off + i);
                    rowb[i]     = (uint8_t)(w);
                    rowb[i + 1] = (uint8_t)(w >> 8);
                    rowb[i + 2] = (uint8_t)(w >> 16);
                    rowb[i + 3] = (uint8_t)(w >> 24);
                }
                FIO_WriteFile(g, rowb, (int)k);
            }
            FIO_CloseFile(g);
        }
    }
    capd_done = 1;
}

/* ══ B1406 — RECON EDMAC deskriptorů (CH19 capture-read vs CH18 0x41, kde crop) ═
 * ROM 3:1 (master mapa): CH19 čte full 2339 z capture (preview-side, recording-safe),
 * crop 2339->1317 je na Hiv okně do 0x41 intermediate — a ten kód v ROM image NENÍ
 * (relokovaný). ⇒ změřit živě: projít kanály, vypsat yb/off1b/adr, najít capture-read
 * (adr 0x_d3_, yb~2339) a 0x41 (yb~1317) + kdo ho plní. PASIVNI, jen shamem_read. */
static volatile int edrec_done = 0;
static void write_edmac_recon(void)
{
    FILE *f = FIO_CreateFile(log_path("005_EDMAC.txt"));
    if (!f) { edrec_done = 1; return; }
    static char b[7000]; int n = 0;
    n += snprintf(b + n, sizeof(b) - (unsigned)n,
        "# B1406 EDMAC recon (ch base addr yb xb off1b off1a ya) — CAPTURE=0x_d3_ (yb~2339), 0x41 intermediate (yb~1317)\n");
    for (uint32_t ch = 0; ch < 0x30u; ch++) {
        uint32_t base = edmac_get_base(ch);
        if ((base & 0xFFF00000u) != 0xC0F00000u) continue;      /* neplatna baze */
        uint32_t addr = (uint32_t)shamem_read(base + 0x08u);
        struct edmac_info in = edmac_get_info(ch);
        uint32_t live = *(volatile uint32_t *)(base + 0x08u);   /* B1500: zivy ukazatel */
        uint32_t st   = *(volatile uint32_t *)(base + 0x00u);
        if (!addr && !in.yb && !live) continue;                 /* nepouzity kanal */
        uint32_t ca = addr & ~0x40000000u;                      /* uncached -> cached porovnani */
        const char *tag = "";
        if ((ca & 0xFFF00000u) == 0x0D300000u) tag = "  <== CAPTURE (full FOV)";
        else if ((addr & 0xFF000000u) == 0x41000000u) tag = "  <== 0x41 INTERMEDIATE";
        n += snprintf(b + n, sizeof(b) - (unsigned)n,
            "ED ch=0x%02x addr=%x live=%x st=%x yn=%d yb=%d ya=%d xn=%d xb=%d xa=%d off1b=%d off1a=%d off2b=%d off3=%d tot=%x%s\n",
            (unsigned)ch, (unsigned)addr, (unsigned)live, (unsigned)st,
            (int)in.yn, (int)in.yb, (int)in.ya, (int)in.xn, (int)in.xb, (int)in.xa,
            (int)in.off1b, (int)in.off1a, (int)in.off2b, (int)in.off3,
            (unsigned)edmac_get_total_size(&in, 0), tag);
    }
    FIO_WriteFile(f, b, n);
    FIO_CloseFile(f);
    edrec_done = 1;
}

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
#define GEN_HOOK_ADDR 0xFF68B91Cu
#define GEN_HOOK_ORIG 0xE92D4030u     /* stmfd sp!,{r4,r5,lr} = 1. instrukce */
#define GEN_RING 10
static int gen_ret = -1;
static volatile uint32_t gen_seen = 0, gen_sub = 0;   /* gen_hits deklarovano vyse */
static uint32_t gen_ca[GEN_RING], gen_in[GEN_RING], gen_out[GEN_RING];
static uint32_t gen_p2[GEN_RING], gen_p4[GEN_RING], gen_ds[GEN_RING], gen_ms[GEN_RING];
/* R040: param_7 = ukazatel na ROZMEROVOU strukturu (generator z ni bere +0x14 osmice).
 * Syrovy disasm FUN_ff68b1f8: `ldr r4,[sp,#40]` = param_7, pak `ldr r0,[r4,#8]` ...
 * Jeji rozlozeni NEZNAME — tohle kolo je prvni, co ji uvidi. */
static uint32_t gen_dp[GEN_RING], gen_dw[GEN_RING][8];

/* R040: substituce pomeru primo v argumentech Canonova generatoru.
 * DEFAULT 0 (jen cteni) — zapnout az AZ BUDE ZNAME rozlozeni gen_dw, protoze
 * zmena samotneho pomeru pri nezmenenych rozmerech da vystup 1274*64/117 = 697
 * do okna 1280, coz podle [[project_lever_rule_corrected_2026_08_25]] zabiji
 * obraz stejne jako vystup vetsi nez okno. */
#define GEN_SUB     0
#define GEN_SUB_IN  117      /* 2340/1280, GCD=20 => 117/64 */
#define GEN_SUB_OUT 64

static void gen_hook_b(uint32_t *regs, uint32_t *stack, uint32_t pc)
{
    gen_hits++;
    uint32_t i = gen_seen % GEN_RING;
    uint32_t in  = stack ? stack[0] : 0;
    uint32_t out = stack ? stack[1] : 0;
    uint32_t dp  = stack ? stack[2] : 0;
    gen_ca[i]  = (uint32_t)PATCH_HOOK_CALLER();
    gen_p2[i]  = regs[1];
    gen_p4[i]  = regs[3];
    gen_in[i]  = in;
    gen_out[i] = out;
    gen_dp[i]  = dp;
    if (dp >= 0x1000u && dp < 0x20000000u)
        for (int j = 0; j < 8; j++) gen_dw[i][j] = (uint32_t)MEM(dp + 4u * (uint32_t)j);
    else
        for (int j = 0; j < 8; j++) gen_dw[i][j] = 0;
    gen_ds[i]  = (uint32_t)lv_dispsize;
    gen_ms[i]  = (uint32_t)get_ms_clock();
    gen_seen++;
    /* klicovano HODNOTOU, ne lv_dispsize — zive X1 ma presne 637/640 */
    if (GEN_SUB && stack && in == 637u && out == 640u) {
        stack[0] = (uint32_t)GEN_SUB_IN;
        stack[1] = (uint32_t)GEN_SUB_OUT;
        gen_sub++;
    }
}

/* ══ R040: BOUNCE — donutit Canona CESTU PRESTAVET ═══════════════════════════
 * R030 mel tenhle hook armovany uz od nacteni modulu a presto `hits=0`, a R031
 * ukazal, ze `C0F11548` je SET-ONCE (nastaveno v t~876 ms, 26 s se ho nikdo
 * nedotkne). ⇒ V bezici X1 LV se konfigurator resizeru NEVOLA — chybi SPOUSTEC.
 * Bilal na EOSM ma tentyz problem a resi ho nativnim zoom-bounce; tohle je jeho
 * ekvivalent na 5D3. Bounce jde pres PROP_LV_DISPSIZE pod uilockem, jako to dela
 * jeho `crop_rec.c` (ff. 3125-3129), s odstupem od startu LV, at se cesta ustali.
 * JEDINA otazka tohohle kola: prestavi bounce cestu tak, ze generator vystreli? */
#define BOUNCE       1
#define BOUNCE_DELAY 3000
/* ══ B1424 — BOUNCE JE TED RUNTIME HRADLO ═════════════════════════════════
 * Duvod: B1423c RUN=1 zamrzlo a vypadalo to na "uzivatel zoomoval". NEZOOMOVAL —
 * zoom delal TENHLE blok (`dispsize 1->5->1` 3 s po startu LV). Prujezd x5
 * nechal `C0F11394` na x5 tvaru `2ff047f`, zatimco `hdsz`/`1A00C` uz nesly nasi
 * hodnotu 1080 ⇒ nekoherence ⇒ stop. Aby se dal ten prujezd vypnout jako JEDNA
 * promenna bez zmeny codegenu ⇒ [[feedback_hradlo_pres_define_meni_codegen]] */
/* deklarace bnc_run je nahore u ssd_run (pouziva se uz v pl_write) */
extern void gui_uilock(int what);
static int bnc_req = 0, bnc_done = 0, bnc_ds0 = 0, bnc_ds1 = 0;
static uint32_t bnc_gen0 = 0, bnc_gen1 = 0;
static uint32_t bnc_before[8], bnc_after[8];

/* ══ R033: PRVNI AKTIVNI ZAPIS — cela osmice instance C0F11548 ═══════════════
 * Vsechny hodnoty jsou SPOCITANE z Canonova generatoru (FUN_ff68b1f8), ne hadane:
 *   p5/p6 = ZKRACENY pomer; pro 2340->1280 je GCD=20 => 117/64
 *   +0x00 = 0            out<in => zmensovani
 *   +0x04 = 0x00400075   = p6<<16|p5 = 64/117
 *   +0x08 = 0x00090000   = ((0x2800<<9)/64+5)/10 & 0x3ff | 9<<16   (jedine nejiste pole)
 *   +0x10 = 0x000004FF   = out-1 = 1279  ⇒ VYSTUP ZUSTAVA 1280 = okno
 *   +0x14 = 0x0923076F   = (2340-1)<<16 | (1904-1)
 * Proc vystup 1280: [[project_lever_rule_corrected_2026_08_25]] — vystup musi ODPOVIDAT
 * oknu, mensi zabiji stejne jako vetsi. Tenhle zapis okno nemeni.
 * Proc jen osmice a zatim BEZ develop-OUT 2340 (user 2026-08-29): nejdriv overit,
 * ze zapis vubec drzi; teprve pak pridat zbytek.
 * Zapisuje se PAIR-LISTEM pres engio_write => atomicky, jak to dela Canon. */
/* ══ R038: IZOLACNI TEST — vadi REZIM, nebo VELIKOST SKOKU? ═════════════════
 * R037 vyvratil mez 0,56 (0,5614 zamrzlo stejne jako 0,547). Jediny prezivsi beh
 * R034 se od freezu lisi VE DVOU vecech naraz: rezim (+0x00=1 vs 0) A vstup
 * (1274 nativni vs 2280/2340). Nelze rozhodnout — proto tenhle test meni JEN JEDNO:
 *   rezim = 0 (ZMENSOVANI), ale vstup jen 1300 (o 26 radku nad nativem),
 *   pomer 64/65 = 0,985 => vysoko nad cimkoli spornym, vystup 1280 = okno beze zmeny.
 * PREZIJE  => rezim 0 je v poradku, vadi VELIKOST SKOKU vstupu (1274 -> 2280 = +1006)
 * ZAMRZNE  => vadi SAMOTNY rezim +0x00=0 v X1
 * ══ (puvodne R037: TEST DOLNI MEZE POMERU ═══════════════════════════════════════════
 * R033/R035/R036 vzdy zamrzly s pomerem 64/117 = 0,547. R034 s 637/640 = 0,995 zila.
 * Tri nezavisle indicie ukazuji na dolni mez ~0,56 (ROM minimum 0,5634;
 * MILNIK2 0,501 = skoro mrtve; nase 0,547 = freeze).
 * Tenhle beh je TATAZ sada, jen CELA posunuta na V=2280 misto 2340
 *   => pomer 32/57 = 0,5614 — TESNE NAD domnelou mezi, vystup zustava 1280 = okno.
 * PREZIJE  => mez potvrzena, reseni je KASKADA (jako EOSM: 1728->960->640->720->480)
 * ZAMRZNE  => mez neplati, vinen je rezim +0x00=0 (zmensovani) sam o sobe
 * ══ (puvodne R035: PLNA KOHERENTNI SADA) — 2340 az do okna ════════════════════════════
 * R034 dokazal: zapis osmice je bezpecny, kdyz hodnoty ODPOVIDAJI toku.
 * R033 zamrzl, protoze +0x14 rikalo 2340, ale teklo 1274.
 * Tahle karta tedy zvedne i SKUTECNY tok — sada z MILNIK 4 (id=1113), ve
 * stejnem poradi, jak si vynutil [[project_user_edmac24_hypothesis_confirmed]]:
 * redirect MUSI byt prvni, jinak se 2340 radku sype do bufferu na 1318.
 *   krok 1  EDMAC#24 redirect + velikost   C0F26808=188f800, C0F26810=9230010
 *   krok 2  producent                      C0F08184=923,     C0F38024=9230207
 *   krok 3  g_config vyskova ctverice      +0x144/+0x164/+0x214/+0x228 = 2340
 *   krok 4  osmice resizeru                C0F11548.. (2340 -> 1280)
 * Kazdy krok ma vlastni citac, aby pri freeze bylo videt, ktery clanek nedrzel.
 * g_config se podle MILNIK 4 VRACI (wr=1274) => krok 3 se reassertuje a pocita `gcrev`. */
/* R040: VYPNUTO. Tohle kolo netestuje nas zapis do MMIO, ale to,
 * jestli osmici postavi CANON SAM po prestavbe cesty. */
#define FULL_SET 0
#define GC_BASE  0x01E81A80u
static const uint32_t gc_off[4] = { 0x144u, 0x164u, 0x214u, 0x228u };
static uint32_t fs_edmac[] = { 0xC0F26808u, 0x0188F800u,
                               0xC0F26810u, 0x05130010u, 0xFFFFFFFFu };
/* R036: + C0F11394 (develop-OUT SIZE). R035 ukazal, ze g_config=2340 sam nestaci —
 * SIZE zustal 0x04F9076F (1274), protoze prepocet v X1 nechodi. Zapisujeme primo;
 * dnesek 3x dolozil, ze primy engio_write do teto rodiny DRZI (rev=0). */
static uint32_t fs_prod[]  = { 0xC0F08184u, 0x00000513u,
                               0xC0F38024u, 0x05130207u,
                               0xC0F11394u, 0x0513076Fu,
                               0xFFFFFFFFu };
static volatile uint32_t fs_step = 0, gc_wr = 0, gc_rev = 0, g1_rev = 0;
static uint32_t g1_after = 0xFFFFFFFFu;
static uint32_t fs_t[5];
static uint32_t fs_after_e[2], fs_after_p[3], fs_after_g[4];
static volatile uint32_t size_rev = 0;

#define OCT_WRITE 0
static volatile uint32_t oct_done = 0, oct_rev = 0, oct_tries = 0;
static uint32_t oct_after[8];
/* R034 — IZOLACNI TEST. R033 zapsal celou cilovou osmici a LV zamrzla presne
 * v okamziku zapisu. Dva kandidati: (a) nepravdivy vstup +0x14=2340 (tece 1274),
 * (b) faze +0x08=0x00090000, jejiz spodnich 10 bitu vyslo 0 (8192 & 0x3ff) —
 * jedine pole, ktere jsem odvodil s NEJISTOTOU.
 * Tenhle list je BAJTOVE SHODNY s nativni osmici az na +0x08. Jedina zmena.
 *   nativ: 1 27d0280 90333 0 4ff 4f9076f 0 0
 *   test:  1 27d0280 90000 0 4ff 4f9076f 0 0
 *                       ^^^^^ jen tohle
 * ZAMRZNE  => vinna je faze, musim ji dopocitat spravne.
 * NEZAMRZNE => faze je v poradku, vinny byl vstup ⇒ dalsi karta = osmice
 *             SPOLU s develop-OUT 2340. */
static uint32_t oct_list[] = {
    0xC0F11548u, 0x00000000u,     /* zmensovani (out<in) */
    0xC0F1154Cu, 0x00400041u,     /* R038: pomer 64/65 = 0.985 — vysoko nad vsim */
    0xC0F11550u, 0x00090000u,     /* faze — R034 overil, ze je neskodna */
    0xC0F11554u, 0x00000000u,
    0xC0F11558u, 0x000004FFu,     /* out-1 = 1279 => vystup 1280 = okno */
    0xC0F1155Cu, 0x0513076Fu,     /* in = 1300 x 1904 — jen +26 radku nad nativem */
    0xC0F11560u, 0x00000000u,
    0xC0F11564u, 0x00000000u,
    0xFFFFFFFFu
};

/* ══ R041: ZAVOLAT CANONUV KONFIGURATOR SAM ═════════════════════════════════
 * R040 uzavrel vsechny pasivni cesty: bounce cestu prokazatelne prestavel
 * (x5 a zpet, b4_hook 4x, engio listy z LVx1_StartPreproPath), a presto
 * `FUN_ff68b91c` nevystrelil a osmice se nezmenila. ⇒ C0F11548 se nastavuje
 * jednou pri inicializaci a zadny hook behem LV ji nechyti.
 *
 * Zbyva Bilaluv princip dotazeny do konce: NEPSAT do MMIO, ale nechat celou
 * koherentni praci (enable reg, faze, poradi jednotek, resource lock) udelat
 * CANONA — jen mu podstrcit jine cislo. Vstup do jeho konfiguratoru zname:
 *     FUN_ff5132dc(struct*)  "__PathDrvWrap_EekoLesserResizePathController"
 * a jeho ZIVOU, uplne vyplnenou strukturu taky: RAM 0x00045620
 * (literal @0xFF15F334, predava se v FUN_ff15f49c).
 *
 * NIC SE NEHADA: bereme Canonovu vlastni strukturu, zkopirujeme ji a menime
 * v kopii JEDINE dve pole — svisly pomer:
 *     +0x30 = V OUT   640 -> 64      (2340 -> 1280, GCD 20 => 117/64)
 *     +0x34 = V IN    637 -> 117
 * Smer osmice se NEZADAVA — generator si ho odvodi porovnanim
 * (`IN < OUT` = zvetseni), takze 117 > 64 znamena ZMENSOVANI.
 * ⇒ [[reference_kde_se_bere_637_640_v_X1_2026_08_29]]
 *
 * SAMO-HRADLO: volame JEN kdyz `+0x30/+0x34` opravdu ctou 640/637, tedy kdyz
 * ta struktura POPISUJE ZIVY NAHLED. Kdyz ne, jen se zaloguje a NEVOLA se
 * (klicujeme HODNOTOU, ne lv_dispsize ⇒ [[STAV_AKTUALNI]]).
 *
 * ⚠️ RIZIKO: tohle je nejinvazivnejsi krok, jaky jsme udelali — konfigurator
 * bere resource lock a prepisuje registry. Muze to skoncit tvrdym zatuhnutim
 * (vyndat baterii). Proto se PRED volanim vynuti zapis logu, aby i po hangu
 * bylo v READER.TXT videt, ze jsme se k volani dostali a s jakymi hodnotami. */
#define CFG_CALL   0   /* R042: vypnuto — struktura 0x45620 je nulova (R041) a jedna paka na jeden test */
#define CFG_STRUCT 0x00045620u
#define CFG_CTRL   0x00038B58u
#define CFG_FUN    0xFF5132DCu
#define CFG_V_OUT  64
#define CFG_V_IN   117
/* 0 = jeste nic · 1 = klic nesedi, NEVOLANO · 2 = tesne pred volanim · 3 = po navratu */
static volatile int cfg_state = 0;
static int cfg_t = 0;
static uint32_t cfg_before[20], cfg_copy[20], cfg_ctrl[8], cfg_oct[8];

static void write_row(void)
{
    if (!rows)
    {
        len = snprintf(buf, sizeof(buf),
            "cam_dump v2 (2026-08-27) — pasivni ctecka, zadny zapis do pipeline\n"
            /* B1392 — pravidlo #4: efektivni konfigurace HNED na zacatku logu.
             * Tri behy 2026-09-02 padly na tom, ze `#define` byl „on", ale blok
             * nebezel (vnorene hradlo) ⇒ [[feedback_priznak_on_1_neznamena_ze_blok_bezi]]. */
            "# CFG B1431 = B1430 (porad CISTE PASIVNI) + I15 ring NAHORU v logu.\n"
            "# CFG   B1430 VYSLEDEK: RAM 0x0005E3F0..0x0005E44C je NULOVA i ZA BEHU\n"
            "# CFG   (40 vzorku, t=1215..10536 ms, 3x3 i 1x3), zatimco registry ve stejnou\n"
            "# CFG   chvili hlasi 11548=1 1154c=27d0280 1155c=4f9076f. Vzorec tedy plati,\n"
            "# CFG   ale FUN_0050fc64 NENI nase instance — Ghidra nasla 12 volajicich\n"
            "# CFG   FUN_0068b91c a kazdy ma svou strukturu.\n"
            "# CFG   Ted se necha promluvit mereni: `ca` v I15 ringu = VOLAJICI zapisu.\n"
            "# CFG   NUTNY PRUJEZD x5: v x5 je 11548=0x80000000 (bypass), v X1 =1,\n"
            "# CFG   takze se oktet MUSI prepsat a ring ho chytne.\n"
            "# CFG PROC: korpus 288 behu (tools/separator.py) — `1155C` NIKDY nedoslo\n"
            "# CFG   na 2340, dokud `C0F11548` zustalo 1 (0 ze 186 behu), a ve vsech\n"
            "# CFG   69 kladnych pripadech bylo `11548=0` driv nebo soucasne.\n"
            "# CFG   Ghidra rekla proc: 11548 NENI enable, je to SMER prevzorkovani.\n"
            "# CFG   FUN_0068b1f8:  p6<p5 -> 0 (downscale) · p5<p6 -> 1 (upscale)\n"
            "# CFG                  p5==p6 -> 0x80000000 (bypass)\n"
            "# CFG                  C0F1155C = ((vyska-1)<<16) | (sirka-1)\n"
            "# CFG   Sedi bit-presne na 4 merene stavy (nativ 637/640 = UPSCALE 1274->1280,\n"
            "# CFG   stav 2340 = 1170/637 = downscale, x5 = bypass).\n"
            "# CFG   => nase LV nema resizer bypassnuty, ma ho nastaveny na UPSCALE.\n"
            "# CFG PROC PASIVNE: B1427 cetl tuhle RAM az v pl_write na konci behu a dostal\n"
            "# CFG   same nuly — to nebylo mereni, cesta uz byla zbourana.\n"
            "# CFG Buffer %x -> %x (VBUF nechan ZAP: 4x po sobe bez crashe).\n"
            "# CFG PREDIKCE (napsana PRED behem):\n"
            "# CFG   LRM p5=27d(637) p6=280(640) sirka=770(1904) vyska=4fa(1274)\n"
            "# CFG   a soucasne 11548=1, 1154c=27d0280, 1155c=4f9076f\n"
            "# CFG   A) sedi vse => model POTVRZEN, RAM je zapisovatelna paka\n"
            "# CFG   B) same nuly i za behu => adresy jsou spatne, zpatky do Ghidry\n"
            "# CFG   C) jine hodnoty => vypsat je, vzorec 11548 z nich musi vyjit\n"
            "# CFG   NEVYHODNOTITELNE: lrm_n=0 (task nebezel)\n"
            "# CFG TEST: LV 3x3 ~10s -> 1x3 (nechat USADIT ~10 s) -> ven z 1x3 -> zpet do 1x3\n"
            "# CFG   -> ~30 s. Scenu HYBAT (jinak hash nereaguje).\n"
            "t ds req app mi1 6804 08184 38024 11394 1a00c "
            "11548 1154c 1155c 11ac8 11acc 3b054 383d4 383dc g0 g1 chg age "
            "hdadr hdsz ed9 a00 i1 i2 te2row\n",
            (unsigned)VSZ_NAT, (unsigned)VSZ_NEW);
    }

    if (len >= (int)sizeof(buf) - 200) return;

    len += snprintf(buf + len, sizeof(buf) - len,
        "%d %d %x %x %d %x %x %x %x %x %x %x %x %x %x %x %x %x %d %d %d %d %x %x %x %x %d %d %x\n",
        (int)get_ms_clock(), (int)lv_dispsize,
        (unsigned)MEM(ST_BASE + 0x28u),
        (unsigned)MEM(ST_BASE + 0x2Cu),
        (int)MEM(ST_BASE + 0x10u),
        (unsigned)shamem_read(0xC0F06804),
        (unsigned)shamem_read(0xC0F08184),
        (unsigned)shamem_read(0xC0F38024),
        (unsigned)shamem_read(0xC0F11394),
        (unsigned)shamem_read(0xC0F1A00C),
        (unsigned)shamem_read(0xC0F11548),
        (unsigned)shamem_read(0xC0F1154C),
        (unsigned)shamem_read(0xC0F1155C),
        (unsigned)shamem_read(0xC0F11AC8),
        (unsigned)shamem_read(0xC0F11ACC),
        (unsigned)shamem_read(0xC0F3B054),
        (unsigned)shamem_read(0xC0F383D4),
        (unsigned)shamem_read(0xC0F383DC),
        (int)MEM(G_CONFIG),
        (int)MEM(G_CONFIG + 4u),
        (int)lv_chg,
        (int)((uint32_t)get_ms_clock() - lv_last_ms),
        /* HD (YUV) buffer — kanal EDMAC base C0F04A00.
         * `+0x08` adresa, `+0x10` velikost `(yn<<16)|xn`, kde yn = radky-1
         * a xn = bajty na radek -1. Nativne cekame yn=1273, xn=3807
         * (1904 px x 2 B) => 0x04F90EDF.
         * Proc to tady je: sken ROM ukazal, ze Canon na TOMTEZ kanalu jinde
         * programuje az 3840x2881 B = 11,1 MB, coz je 3x vic nez nas cil
         * 1904x2402x2 = 8,72 MB ⇒ velikost bufferu neni zed. Ale kolik DRAM
         * je pro LV SKUTECNE vyhrazeno, z ROM vycist nejde — jen odsud. */
        (unsigned)shamem_read(0xC0F04A08u),
        (unsigned)shamem_read(0xC0F04A10u),
        (unsigned)shamem_read(0xC0F04910u),
        (unsigned)shamem_read(0xC0F04A00u),
        /* B1225: selektor konfigurace te2 — indexy ze structu 0x01E8053C
         * (`fn_01e1744c`: radek = TE2_BASE + i1*0x488 + i2*0xE8)
         * ⇒ [[reference_kdo_cte_te2_2026_08_30]] */
        (int)MEM(SEL_TE2 + 0x10u),
        (int)MEM(SEL_TE2 + 0x14u),
        (unsigned)(TE2_BASE + (uint32_t)MEM(SEL_TE2 + 0x10u) * 0x488u
                            + (uint32_t)MEM(SEL_TE2 + 0x14u) * 0xE8u));

    rows++;

    FILE *f = FIO_CreateFile(log_path("READER.TXT"));
    if (f)
    {
        FIO_WriteFile(f, buf, len);
        static char ft[2400];   /* R028: +3 radky, at se nic tise neusekne */
        int fn = snprintf(ft, sizeof(ft),
            "RAMPA: cil=%d ins=%d hits=%d appl=%d nat+0x1c=%d\n"
            "PAN:   o=%d ins=%d seen=%d subs=%d nat383d4=%x nat383dc=%x\n"
            "PROD:  cil=%d seen=%d subs=%d rev=%d nat08184=%x\n"
            "ROVINA: cil=%x subs=%d rev=%d  (37A70/37AD0/37B8C)\n"
            "P37:   seen=%d last=%x caller=%x\n"
            "ROV:   ins=%d hits=%d seen=%d          <- pair-list 0xFF290F9C\n"
            "F37:   n=%d reg=%x val=%x caller=%x    <- single write\n"
            "BLK:   n=%d base=%x w0=%x caller=%x    <- blokovy zapis\n"
            "ED9:   nat=%x subs=%d rev=%d cap=%d\n"
            "  ch9 sh 0C=%x 10=%x 14=%x 18=%x 1C=%x 20=%x 24=%x 28=%x\n"
            "  ch9 mm 0C=%x 10=%x 14=%x 18=%x 1C=%x 20=%x 24=%x 28=%x\n"
            "EDO:   ins=%d hits=%d ch9=%d | 0C=%x 10=%x 14=%x 18=%x 1C=%x 20=%x 24=%x 28=%x\n"
            "CTX:   hotovo=%d | HD sloty=%d hook_subs=%d | E8 subs=%d rev=%d radku=%d | MT 3x3=%d 1x3=%d\n"
            /* B1288 — OBNOVENY radek: techto 20 argumentu bylo v seznamu OSIRELYCH
             * (nekdo smazal format, argumenty nechal) ⇒ vse od NATIV dal se
             * tisklo POSUNUTE, vcetne ED9R a DIFF, ktere se cetly jako merení. */
            "SEL:   b=%d n=%d p1=%x p2=%x | te2sel %x %x %x %x | i=%d j=%d 805CC=%d\n"
            "  te2 @%x: %d %d %d %d %d %d %d %d\n"
            "NATIV: n=%d nalezu=%d cap=%d %dms  moje_bss=%x  (ML 69500..deb40 vyrazen)\n"
            "DIFF:  faze=%d slov=%d pool=%x sz=%x snimek=%dms | tA=%d tB=%d tC=%d vzorku=%d | sum=%d nalezu=%d cap=%d zapis=%dms\n"
            "ED9R:  n=%d envrev=%d   <- adresa RAM predlohy (= Bilaluv EDMAC_9_Vertical_1)\n"
            "E9V:   on=%d subs=%d mimo=%d | SizeB pred=%x po=%x  (yb = horni pulka)\n"
            "  #0 buf=%x ms=%d ds=%d ca=%x | %x %x %x %x %x %x %x %x\n"
            "  #1 buf=%x ms=%d ds=%d ca=%x | %x %x %x %x %x %x %x %x\n"
            "  #2 buf=%x ms=%d ds=%d ca=%x | %x %x %x %x %x %x %x %x\n"
            "  #3 buf=%x ms=%d ds=%d ca=%x | %x %x %x %x %x %x %x %x\n"
            "  env0 (buf-0x10..+0x30): %x %x %x %x %x %x %x %x %x %x %x %x %x %x %x %x\n"
            "  envN (ted):             %x %x %x %x %x %x %x %x %x %x %x %x %x %x %x %x\n"
            "PLA:   n=%d 70=%x 74=%x 78=%x 80=%x 84=%x\n"
            "PLB:   n=%d 88=%x 8C=%x 90=%x 98=%x\n"
            "LST:   ins=%d hits=%d seen=%d subs=%d skip3x3=%d nat=%x\n"
            "DUMPY: %d  (ref v %dms pri 6804=%x, 1x3 v %dms a %dms)\n"
            "B4:    ins=%d hits=%d subs=%d gate=%d | g164 cil=%d subs=%d\n",
            (int)RAMP_OUT_V, (int)sslt_ret, (int)sslt_hits,
            (int)sslt_applied, (int)sslt_nat,
            (int)PAN_DOWN, (int)engio_ret, (int)pan_seen, (int)pan_subs,
            (unsigned)pan_nat_d4, (unsigned)pan_nat_dc,
            (int)PROD_END, (int)prod_seen, (int)prod_subs, (int)prod_rev,
            (unsigned)prod_nat,
            (unsigned)PLANE_VAL, (int)plane_subs, (int)plane_rev,
            (int)p37_seen, (unsigned)p37_last, (unsigned)p37_ca,
            (int)rov_ret, (int)rov_hits, (int)rov_seen,
            (int)f37_n, (unsigned)f37_reg, (unsigned)f37_val, (unsigned)f37_ca,
            (int)blk_n, (unsigned)blk_base, (unsigned)blk_w0, (unsigned)blk_ca,
            (unsigned)ed9_nat, (int)ed9_subs, (int)ed9_rev, (int)ed9_cap,
            (unsigned)ed9d[0],(unsigned)ed9d[1],(unsigned)ed9d[2],(unsigned)ed9d[3],
            (unsigned)ed9d[4],(unsigned)ed9d[5],(unsigned)ed9d[6],(unsigned)ed9d[7],
            (unsigned)ed9m[0],(unsigned)ed9m[1],(unsigned)ed9m[2],(unsigned)ed9m[3],
            (unsigned)ed9m[4],(unsigned)ed9m[5],(unsigned)ed9m[6],(unsigned)ed9m[7],
            (int)edo_ret, (int)edo_hits, (int)edo_ch9,
            (unsigned)edo_w[0],(unsigned)edo_w[1],(unsigned)edo_w[2],(unsigned)edo_w[3],
            (unsigned)edo_w[4],(unsigned)edo_w[5],(unsigned)edo_w[6],(unsigned)edo_w[7],
            (int)ctx_done,(int)hd_nslot,(int)hd_hsub,(int)e8_sub,(int)e8_rev,(int)e8_rows,(int)mt_b,(int)mt_n,
            (int)sel_b,(int)sel_n,(unsigned)sel_p1,(unsigned)sel_p2,
            (unsigned)MEM(SEL_TE2),(unsigned)MEM(SEL_TE2+4u),
            (unsigned)MEM(SEL_TE2+8u),(unsigned)MEM(SEL_TE2+0xCu),
            (int)MEM(SEL_TE2+0x10u),(int)MEM(SEL_TE2+0x14u),(int)MEM(0x01E805CCu),
            (unsigned)(TE2_BASE+(uint32_t)MEM(SEL_TE2+0x10u)*0x488u+(uint32_t)MEM(SEL_TE2+0x14u)*0xE8u),
            (int)MEM(TE2_BASE+(uint32_t)MEM(SEL_TE2+0x10u)*0x488u+(uint32_t)MEM(SEL_TE2+0x14u)*0xE8u+0x00u),
            (int)MEM(TE2_BASE+(uint32_t)MEM(SEL_TE2+0x10u)*0x488u+(uint32_t)MEM(SEL_TE2+0x14u)*0xE8u+0x04u),
            (int)MEM(TE2_BASE+(uint32_t)MEM(SEL_TE2+0x10u)*0x488u+(uint32_t)MEM(SEL_TE2+0x14u)*0xE8u+0x08u),
            (int)MEM(TE2_BASE+(uint32_t)MEM(SEL_TE2+0x10u)*0x488u+(uint32_t)MEM(SEL_TE2+0x14u)*0xE8u+0x0Cu),
            (int)MEM(TE2_BASE+(uint32_t)MEM(SEL_TE2+0x10u)*0x488u+(uint32_t)MEM(SEL_TE2+0x14u)*0xE8u+0x10u),
            (int)MEM(TE2_BASE+(uint32_t)MEM(SEL_TE2+0x10u)*0x488u+(uint32_t)MEM(SEL_TE2+0x14u)*0xE8u+0x14u),
            (int)MEM(TE2_BASE+(uint32_t)MEM(SEL_TE2+0x10u)*0x488u+(uint32_t)MEM(SEL_TE2+0x14u)*0xE8u+0x18u),
            (int)MEM(TE2_BASE+(uint32_t)MEM(SEL_TE2+0x10u)*0x488u+(uint32_t)MEM(SEL_TE2+0x14u)*0xE8u+0x1Cu),
            (int)nv_n,(int)nv_hits,(int)nv_capped,(int)nv_ms,(unsigned)(uint32_t)&nv_n,
            (int)df_phase,(int)df_words,(unsigned)df_pool,(unsigned)df_poolsz,(int)df_snap_ms,
            (int)df_tA,(int)df_tB,(int)df_tC,(int)df_nsamp,
            (int)df_noise_n,(int)df_hits,(int)df_capped,(int)df_ms,
            (int)ed9r_n, (int)ed9_env_rev,
            (int)E9V_ON, (int)e9v_s, (int)e9v_skip, (unsigned)e9v_pre, (unsigned)e9v_post,
            (unsigned)ed9r_buf[0],(int)ed9r_ms[0],(int)ed9r_ds[0],(unsigned)ed9r_ca[0],
            (unsigned)ed9r_w[0][0],(unsigned)ed9r_w[0][1],(unsigned)ed9r_w[0][2],(unsigned)ed9r_w[0][3],
            (unsigned)ed9r_w[0][4],(unsigned)ed9r_w[0][5],(unsigned)ed9r_w[0][6],(unsigned)ed9r_w[0][7],
            (unsigned)ed9r_buf[1],(int)ed9r_ms[1],(int)ed9r_ds[1],(unsigned)ed9r_ca[1],
            (unsigned)ed9r_w[1][0],(unsigned)ed9r_w[1][1],(unsigned)ed9r_w[1][2],(unsigned)ed9r_w[1][3],
            (unsigned)ed9r_w[1][4],(unsigned)ed9r_w[1][5],(unsigned)ed9r_w[1][6],(unsigned)ed9r_w[1][7],
            (unsigned)ed9r_buf[2],(int)ed9r_ms[2],(int)ed9r_ds[2],(unsigned)ed9r_ca[2],
            (unsigned)ed9r_w[2][0],(unsigned)ed9r_w[2][1],(unsigned)ed9r_w[2][2],(unsigned)ed9r_w[2][3],
            (unsigned)ed9r_w[2][4],(unsigned)ed9r_w[2][5],(unsigned)ed9r_w[2][6],(unsigned)ed9r_w[2][7],
            (unsigned)ed9r_buf[3],(int)ed9r_ms[3],(int)ed9r_ds[3],(unsigned)ed9r_ca[3],
            (unsigned)ed9r_w[3][0],(unsigned)ed9r_w[3][1],(unsigned)ed9r_w[3][2],(unsigned)ed9r_w[3][3],
            (unsigned)ed9r_w[3][4],(unsigned)ed9r_w[3][5],(unsigned)ed9r_w[3][6],(unsigned)ed9r_w[3][7],
            (unsigned)ed9_env0[0],(unsigned)ed9_env0[1],(unsigned)ed9_env0[2],(unsigned)ed9_env0[3],
            (unsigned)ed9_env0[4],(unsigned)ed9_env0[5],(unsigned)ed9_env0[6],(unsigned)ed9_env0[7],
            (unsigned)ed9_env0[8],(unsigned)ed9_env0[9],(unsigned)ed9_env0[10],(unsigned)ed9_env0[11],
            (unsigned)ed9_env0[12],(unsigned)ed9_env0[13],(unsigned)ed9_env0[14],(unsigned)ed9_env0[15],
            (unsigned)ed9_env[0],(unsigned)ed9_env[1],(unsigned)ed9_env[2],(unsigned)ed9_env[3],
            (unsigned)ed9_env[4],(unsigned)ed9_env[5],(unsigned)ed9_env[6],(unsigned)ed9_env[7],
            (unsigned)ed9_env[8],(unsigned)ed9_env[9],(unsigned)ed9_env[10],(unsigned)ed9_env[11],
            (unsigned)ed9_env[12],(unsigned)ed9_env[13],(unsigned)ed9_env[14],(unsigned)ed9_env[15],
            (int)edo_pla, (unsigned)pla_w[1],(unsigned)pla_w[2],(unsigned)pla_w[3],
            (unsigned)pla_w[5],(unsigned)pla_w[6],
            (int)edo_plb, (unsigned)plb_w[0],(unsigned)plb_w[1],(unsigned)plb_w[2],
            (unsigned)plb_w[4],
            (int)lst_ret, (int)lst_hits, (int)lst_seen, (int)lst_subs,
            (int)lst_skip, (unsigned)lst_nat,
            (int)dumps_done, (int)dump0_ms, (unsigned)dump0_r, (int)dump1_ms, (int)dump2_ms,
            (int)b4_ret, (int)b4_hits, (int)b4_subs, (int)GATE_OPEN,
            (int)G164_VAL, (int)g164_subs);
        FIO_WriteFile(f, ft, fn);
        /* ── R029: ZIVY RADEK EEKO TABULKY POMERU (vstup generatoru pro C0F11548) ──
         * Cesta (ROM 2026-08-29): g_config[0] @0x01E81A80 = idx
         *   -> radek 0x01E4C284 + idx*0x38  ([+8]=in, [+0xC]=out)
         *   -> FUN_01e14bd6 -> FUN_01e05c90 vyrobi 8 slov
         *   -> blokovy zapis na C0F11548.
         * Adresu POCITAME za behu z g_config[0], aby se overil i sam index
         * (nespolehat na predpoklad idx==1). Cteni je pasivni.
         * Pravidla generatoru: out<in => +0x00=0, ratio=out<<16|in
         *                      out==in => +0x00=0x80000000 (BYPASS)
         *                      out>in  => +0x00=1, ratio=in<<16|out   */
        {
            uint32_t tix  = MEM(0x01E81A80u);
            uint32_t trow = 0x01E4C284u + tix * 0x38u;
            static char tb[460];
            int tn = snprintf(tb, sizeof(tb),
                "TBL:   idx=%d row=%x  in[+08]=%d out[+0C]=%d\n"
                "  w0-6:  %x %x %x %x %x %x %x\n"
                "  w7-13: %x %x %x %x %x %x %x\n"
                "  I1[11548]: %x %x %x %x %x %x %x %x\n"
                "  I2[11AC8]: %x %x %x %x %x %x %x %x\n",
                (int)tix, (unsigned)trow,
                (int)MEM(trow + 8u), (int)MEM(trow + 0xCu),
                (unsigned)MEM(trow+0x00u),(unsigned)MEM(trow+0x04u),(unsigned)MEM(trow+0x08u),
                (unsigned)MEM(trow+0x0Cu),(unsigned)MEM(trow+0x10u),(unsigned)MEM(trow+0x14u),
                (unsigned)MEM(trow+0x18u),
                (unsigned)MEM(trow+0x1Cu),(unsigned)MEM(trow+0x20u),(unsigned)MEM(trow+0x24u),
                (unsigned)MEM(trow+0x28u),(unsigned)MEM(trow+0x2Cu),(unsigned)MEM(trow+0x30u),
                (unsigned)MEM(trow+0x34u),
                /* R032: CELE osmice obou instanci — bez poli +0x08/+0x0C/+0x18/+0x1C
                 * nelze koherentni sadu spocitat (generator je pocita z p3/p7,
                 * ktere staticky neznam). Ctou se ze shadow, pasivne. */
                (unsigned)shamem_read(0xC0F11548u),(unsigned)shamem_read(0xC0F1154Cu),
                (unsigned)shamem_read(0xC0F11550u),(unsigned)shamem_read(0xC0F11554u),
                (unsigned)shamem_read(0xC0F11558u),(unsigned)shamem_read(0xC0F1155Cu),
                (unsigned)shamem_read(0xC0F11560u),(unsigned)shamem_read(0xC0F11564u),
                (unsigned)shamem_read(0xC0F11AC8u),(unsigned)shamem_read(0xC0F11ACCu),
                (unsigned)shamem_read(0xC0F11AD0u),(unsigned)shamem_read(0xC0F11AD4u),
                (unsigned)shamem_read(0xC0F11AD8u),(unsigned)shamem_read(0xC0F11ADCu),
                (unsigned)shamem_read(0xC0F11AE0u),(unsigned)shamem_read(0xC0F11AE4u));
            FIO_WriteFile(f, tb, tn);
        }

        /* R030: kdo vola generator C0F11548 a s jakym in/out */
        {
            char gb[160];
            int gn = snprintf(gb, sizeof(gb),
                "GEN:   ins=%d hits=%d seen=%d      <- FUN_ff68b91c -> C0F11548\n",
                (int)gen_ret, (int)gen_hits, (int)gen_seen);
            FIO_WriteFile(f, gb, gn);
            for (uint32_t k = 0; k < GEN_RING && k < gen_seen; k++) {
                static char gl[400];
                int ln = snprintf(gl, sizeof(gl),
                    "  GEN[%d] t=%d ds=%d caller=%x in=%d out=%d p2=%x p4=%d dp=%x\n"
                    "    dims: %x %x %x %x %x %x %x %x\n",
                    (int)k, (int)gen_ms[k], (int)gen_ds[k], (unsigned)gen_ca[k],
                    (int)gen_in[k], (int)gen_out[k], (unsigned)gen_p2[k], (int)gen_p4[k],
                    (unsigned)gen_dp[k],
                    (unsigned)gen_dw[k][0],(unsigned)gen_dw[k][1],(unsigned)gen_dw[k][2],
                    (unsigned)gen_dw[k][3],(unsigned)gen_dw[k][4],(unsigned)gen_dw[k][5],
                    (unsigned)gen_dw[k][6],(unsigned)gen_dw[k][7]);
                FIO_WriteFile(f, gl, ln);
            }

        /* R044: te2 cache + co z ni EEKO vyslal */
        {
            /* B1227: vlastni maly zapis — hlavni blok je obri snprintf a
             * pridavani do nej uz jednou rozhodilo argumenty (B1226 vypsal
             * `cil=1` misto 5 a `trefen=1274`). Radsi separatni volani. */
            {
                static char sb[900];   /* B1236: bylo 420 a blok se OREZAL — v B1235 se nevypsal vubec */
                int sn = snprintf(sb, sizeof(sb),
                    "B1229: E24 adr seen=%d sub=%d | size seen=%d sub=%d | SetEDmac(0x18) seen=%d sub=%d\n"
                    "       08184 seen=%d sub=%d val=%d (recover=%d) | 38024 seen=%d sub=%d | redirADR=%d\n"
                    "       GEO (4f9076f->923076f): 1x3_listu=%d subs=%d ruznych_reg=%d: %x %x %x %x %x %x %x %x\n"
                    "       SELF: on=%d cil=%d n=%d rev=%d t=%dms i1_nat=%d 1155C pred=%x ted=%x\n",
                    (int)e24_a_seen,(int)e24_a_sub,(int)e24_s_seen,(int)e24_s_sub,
                    (int)e24_sed_seen,(int)e24_sed_sub,
                    (int)p84_seen,(int)p84_sub,(int)p84_val,(int)PREVIEW_RECOVER,
                    (int)w24_seen,(int)w24_sub,(int)E24_REDIR_ADDR,
                    (int)geo_lists,(int)geo_seen,(int)geo_n,

                    (unsigned)geo_reg[0],(unsigned)geo_reg[1],(unsigned)geo_reg[2],(unsigned)geo_reg[3],
                    (unsigned)geo_reg[4],(unsigned)geo_reg[5],(unsigned)geo_reg[6],(unsigned)geo_reg[7],
                    (int)e24_c18,(int)e24_c12,(int)e24_c0b,(int)e24_np,
                    (unsigned)e24_pc[0],(unsigned)e24_pp[0],(unsigned)e24_pw[0][0],(unsigned)e24_pw[0][1],(unsigned)e24_pw[0][2],(unsigned)e24_pw[0][3],(unsigned)e24_pw[0][4],(unsigned)e24_pw[0][5],(unsigned)e24_pw[0][6],(unsigned)e24_pw[0][7],(unsigned)e24_pw[0][8],(unsigned)e24_pw[0][9],(unsigned)e24_pw[0][10],(unsigned)e24_pw[0][11],(unsigned)e24_pw[0][12],(unsigned)e24_pw[0][13],(unsigned)e24_pw[0][14],(unsigned)e24_pw[0][15],
                    (unsigned)e24_pc[1],(unsigned)e24_pp[1],(unsigned)e24_pw[1][0],(unsigned)e24_pw[1][1],(unsigned)e24_pw[1][2],(unsigned)e24_pw[1][3],(unsigned)e24_pw[1][4],(unsigned)e24_pw[1][5],(unsigned)e24_pw[1][6],(unsigned)e24_pw[1][7],(unsigned)e24_pw[1][8],(unsigned)e24_pw[1][9],(unsigned)e24_pw[1][10],(unsigned)e24_pw[1][11],(unsigned)e24_pw[1][12],(unsigned)e24_pw[1][13],(unsigned)e24_pw[1][14],(unsigned)e24_pw[1][15],
                    (unsigned)e24_pc[2],(unsigned)e24_pp[2],(unsigned)e24_pw[2][0],(unsigned)e24_pw[2][1],(unsigned)e24_pw[2][2],(unsigned)e24_pw[2][3],(unsigned)e24_pw[2][4],(unsigned)e24_pw[2][5],(unsigned)e24_pw[2][6],(unsigned)e24_pw[2][7],(unsigned)e24_pw[2][8],(unsigned)e24_pw[2][9],(unsigned)e24_pw[2][10],(unsigned)e24_pw[2][11],(unsigned)e24_pw[2][12],(unsigned)e24_pw[2][13],(unsigned)e24_pw[2][14],(unsigned)e24_pw[2][15],
                    (unsigned)e24_pc[3],(unsigned)e24_pp[3],(unsigned)e24_pw[3][0],(unsigned)e24_pw[3][1],(unsigned)e24_pw[3][2],(unsigned)e24_pw[3][3],(unsigned)e24_pw[3][4],(unsigned)e24_pw[3][5],(unsigned)e24_pw[3][6],(unsigned)e24_pw[3][7],(unsigned)e24_pw[3][8],(unsigned)e24_pw[3][9],(unsigned)e24_pw[3][10],(unsigned)e24_pw[3][11],(unsigned)e24_pw[3][12],(unsigned)e24_pw[3][13],(unsigned)e24_pw[3][14],(unsigned)e24_pw[3][15],

                    (int)TE2_ROWS,(int)DEKL_ON,
                    (int)te2_g,(int)te2_act,(int)te2_hit_act,(int)TE2_FILLOUT,
                    (int)MEM(SEL_TE2+0x10u),(int)MEM(SEL_TE2+0x14u),
                    (int)SEL_FORCE,(int)SEL_TGT,(int)sf_n,(int)sf_rev,(int)sf_t,(int)sf_nat,
                    (unsigned)sf_1155c_pre,(unsigned)shamem_read(0xC0F1155Cu));
                FIO_WriteFile(f, sb, sn);
                /* B1238: histogram vlastnim zapisem — v B1237 ho velky snprintf
                 * ORIZL (uz podruhe tataz past). Male bloky, ne jeden obri. */
                {
                    static char hb[900]; int hn = 0;
                    hn = snprintf(hb, sizeof(hb),
                        "B1238: SetEDmac histogram (ch:pocet r2 priznak) — crosscheck 5D3<->EOSM\n");
                    for (uint32_t c = 0; c < 32u; c++) {
                        if (!sedh_n[c]) continue;
                        if (hn > (int)sizeof(hb) - 60) break;
                        hn += snprintf(hb + hn, sizeof(hb) - (unsigned)hn,
                                       "   ch%x: %d  r2=%x fl=%x\n",
                                       (unsigned)c,(int)sedh_n[c],
                                       (unsigned)sedh_r2[c],(unsigned)sedh_fl[c]);
                    }
                    hn += snprintf(hb + hn, sizeof(hb) - (unsigned)hn,
                        "B1238: zapisu do 11394=%d 1A00C=%d (single/list, BEZ hradla)\n",
                        (int)g94_seen,(int)ga0_seen);
                    FIO_WriteFile(f, hb, hn);
                }
                /* B1241: VLASTNI maly zapis. Sdileny buffer mi uz POCTVRTE
                 * orizl diagnostiku (B1226 TE2/SELF, B1235 GEO, B1237 a B1240
                 * histogram) ⇒ od ted kazdy novy blok vlastnim `snprintf`. */
                {
                    static char db[700]; int dn = 0;
                    dn = snprintf(db, sizeof(db),
                        "B1241: HD ch0A — volani=%d subs=%d hradlo_ok=%d hotovo=%d | r2: %x %x %x %x\n"
                        "       natyn=%d (z C0F04A10)\n"
                        "       Canon struct[0] @%x: %x %x %x %x %x %x %x %x %x %x %x %x\n"
                        "       Canon struct[1] @%x: %x %x %x %x %x %x %x %x %x %x %x %x\n",
                        (int)hd10_calls,(int)hd10_sub,(int)hd10_gate,(int)hd10_done,
                        (unsigned)hd10_r2[0],(unsigned)hd10_r2[1],
                        (unsigned)hd10_r2[2],(unsigned)hd10_r2[3],
                        (int)((uint32_t)shamem_read(0xC0F04A10u) >> 16),
                        (unsigned)hd10_ca[0],
                        (unsigned)hd10_cw[0][0],(unsigned)hd10_cw[0][1],(unsigned)hd10_cw[0][2],(unsigned)hd10_cw[0][3],
                        (unsigned)hd10_cw[0][4],(unsigned)hd10_cw[0][5],(unsigned)hd10_cw[0][6],(unsigned)hd10_cw[0][7],
                        (unsigned)hd10_cw[0][8],(unsigned)hd10_cw[0][9],(unsigned)hd10_cw[0][10],(unsigned)hd10_cw[0][11],
                        (unsigned)hd10_ca[1],
                        (unsigned)hd10_cw[1][0],(unsigned)hd10_cw[1][1],(unsigned)hd10_cw[1][2],(unsigned)hd10_cw[1][3],
                        (unsigned)hd10_cw[1][4],(unsigned)hd10_cw[1][5],(unsigned)hd10_cw[1][6],(unsigned)hd10_cw[1][7],
                        (unsigned)hd10_cw[1][8],(unsigned)hd10_cw[1][9],(unsigned)hd10_cw[1][10],(unsigned)hd10_cw[1][11]);
                    FIO_WriteFile(f, db, dn);
                }
            }
            static char tb[1800];
            int tn = snprintf(tb, sizeof(tb),
                "TE2:   on=%d n=%d rev=%d t=%dms   radky %d..%d  (Vin/Vout/outzkr/inzkr)\n"
                "  nat: %d/%d/%d/%d  %d/%d/%d/%d  %d/%d/%d/%d  %d/%d/%d/%d  %d/%d/%d/%d\n"
                "  ted: %d/%d/%d/%d  %d/%d/%d/%d  %d/%d/%d/%d  %d/%d/%d/%d  %d/%d/%d/%d\n"
                "  DEKL rev=%d | 26808=%x 26810=%x 08184=%x 38024=%x 11394=%x\n"
                "  SIZE: on=%d t=%dms rev=%d | chg pri nasazeni=%d ted=%d | 1a00c=%x\n"
                "        hd pred: adr=%x sz=%x   po: adr=%x sz=%x\n"
                "  HDBUF: on=%d suite=%x adr=%x sz=%x via=%d chunk=%x small=%d\n"
                "         raw=%x -> zarovnano=%x (zahozeno %d B)\n"
                "  SED:   ins=%d orig=%x hits=%d ch10=%d subs=%d szsub=%d sp=%x\n"
                "  FPS:   on=%d n=%d rev=%d t=%dms | TimerB nat=%d -> cil=%d ted=%d | subs=%d list=%d\n"
                "  E7:    on=%d n=%d rev=%d t=%dms | nat A=%x B=%x -> ted A=%x B=%x | cil=%x\n"
                "  SCAN:  done=%d t=%dms trvani=%dms | hledano sz=%x adr=%x\n"
                "         nalezeno: velikost=%d adresa=%d hornipulka1274=%d dvojice=%d\n"
                "  A0X:   zapisu do C0F04A0x = %d   (src 1=single 2=blok 3=list)\n"
                "         substituce: a08=%d a10=%d\n"
                "  PROBE: potreba=%d | srmSuite=%d shootContig=%d shootSuite=%d fio=%d tmp=%d srm=%d\n"
                "    kanal pred: %x %x %x %x %x %x %x %x %x %x %x %x\n"
                "    kanal po  : %x %x %x %x %x %x %x %x %x %x %x %x\n"
                "  oct pred: %x %x %x %x %x %x %x %x\n"
                "  oct po  : %x %x %x %x %x %x %x %x\n",
                (int)TE2SET, (int)te2_n, (int)te2_rev, (int)te2_t, (int)TE2_LO, (int)TE2_HI,
                (int)te2_nat[0][0],(int)te2_nat[0][1],(int)te2_nat[0][2],(int)te2_nat[0][3],
                (int)te2_nat[1][0],(int)te2_nat[1][1],(int)te2_nat[1][2],(int)te2_nat[1][3],
                (int)te2_nat[2][0],(int)te2_nat[2][1],(int)te2_nat[2][2],(int)te2_nat[2][3],
                (int)te2_nat[3][0],(int)te2_nat[3][1],(int)te2_nat[3][2],(int)te2_nat[3][3],
                (int)te2_nat[4][0],(int)te2_nat[4][1],(int)te2_nat[4][2],(int)te2_nat[4][3],
                (int)te2_now[0][0],(int)te2_now[0][1],(int)te2_now[0][2],(int)te2_now[0][3],
                (int)te2_now[1][0],(int)te2_now[1][1],(int)te2_now[1][2],(int)te2_now[1][3],
                (int)te2_now[2][0],(int)te2_now[2][1],(int)te2_now[2][2],(int)te2_now[2][3],
                (int)te2_now[3][0],(int)te2_now[3][1],(int)te2_now[3][2],(int)te2_now[3][3],
                (int)te2_now[4][0],(int)te2_now[4][1],(int)te2_now[4][2],(int)te2_now[4][3],
                (int)t4_rev,
                (unsigned)t4_after[0],(unsigned)t4_after[1],(unsigned)t4_after[2],
                (unsigned)t4_after[3],(unsigned)t4_after[4],
                (int)sz_on,(int)sz_t,(int)sz_rev,(int)sz_chg0,(int)lv_chg,
                (unsigned)shamem_read(0xC0F1A00Cu),
                (unsigned)sz_hd0[0],(unsigned)sz_hd0[1],
                (unsigned)sz_hd1[0],(unsigned)sz_hd1[1],
                (int)HDBUF,(unsigned)(uint32_t)hd_suite,(unsigned)hd_addr,(unsigned)hd_size,
                (int)hd_via,(unsigned)hd_chunk,(int)hd_small,
                (unsigned)hd_raw,(unsigned)hd_addr,(int)hd_lost,
                (int)sed_ret,(unsigned)sed_orig,(int)sed_hits,(int)sed_ch10,(int)sed_subs,(int)sed_szsub,
                (unsigned)sed_sp,
                (int)FPSX,(int)fx_n,(int)fx_rev,(int)fx_t,
                (int)fx_nat,(int)fx_tgt,(int)shamem_read(TMR_B),(int)fx_sub,(int)fx_lsub,
                (int)E7_SET,(int)e7_n,(int)e7_rev,(int)e7_t,
                (unsigned)e7_a0,(unsigned)e7_b0,
                (unsigned)MEM(E7_A),(unsigned)MEM(E7_B),(unsigned)E7_TGT,
                (int)sc_done,(int)sc_t,(int)sc_ms,(unsigned)sc_sz,(unsigned)sc_ad,
                (int)sc_c1,(int)sc_c2,(int)sc_c3,(int)sc_c4,
                (int)a0x_n,(int)a08_sub,(int)a10_sub,
                (int)HD_NEED,(int)pr_got[0],(int)pr_got[1],(int)pr_got[2],
                (int)pr_got[3],(int)pr_got[4],(int)pr_got[5],
                (unsigned)hd_ch0[0],(unsigned)hd_ch0[1],(unsigned)hd_ch0[2],(unsigned)hd_ch0[3],
                (unsigned)hd_ch0[4],(unsigned)hd_ch0[5],(unsigned)hd_ch0[6],(unsigned)hd_ch0[7],
                (unsigned)hd_ch0[8],(unsigned)hd_ch0[9],(unsigned)hd_ch0[10],(unsigned)hd_ch0[11],
                (unsigned)hd_ch1[0],(unsigned)hd_ch1[1],(unsigned)hd_ch1[2],(unsigned)hd_ch1[3],
                (unsigned)hd_ch1[4],(unsigned)hd_ch1[5],(unsigned)hd_ch1[6],(unsigned)hd_ch1[7],
                (unsigned)hd_ch1[8],(unsigned)hd_ch1[9],(unsigned)hd_ch1[10],(unsigned)hd_ch1[11],
                (unsigned)te2_oct0[0],(unsigned)te2_oct0[1],(unsigned)te2_oct0[2],
                (unsigned)te2_oct0[3],(unsigned)te2_oct0[4],(unsigned)te2_oct0[5],
                (unsigned)te2_oct0[6],(unsigned)te2_oct0[7],
                (unsigned)te2_oct1[0],(unsigned)te2_oct1[1],(unsigned)te2_oct1[2],
                (unsigned)te2_oct1[3],(unsigned)te2_oct1[4],(unsigned)te2_oct1[5],
                (unsigned)te2_oct1[6],(unsigned)te2_oct1[7]);
            FIO_WriteFile(f, tb, tn);
        }

        /* R043: selektorova paka na g_config[0] */
        {
            static char qb[330];
            int qn = snprintf(qb, sizeof(qb),
                "GSEL:  cil=%d nat=%d ted=%d rev=%d t=%dms\n"
                "  oct pred: %x %x %x %x %x %x %x %x\n"
                "  oct po  : %x %x %x %x %x %x %x %x\n",
                (int)GSEL, (int)gsel_nat, (int)gsel_after, (int)gsel_rev, (int)gsel_t,
                (unsigned)gsel_oct0[0],(unsigned)gsel_oct0[1],(unsigned)gsel_oct0[2],
                (unsigned)gsel_oct0[3],(unsigned)gsel_oct0[4],(unsigned)gsel_oct0[5],
                (unsigned)gsel_oct0[6],(unsigned)gsel_oct0[7],
                (unsigned)gsel_oct1[0],(unsigned)gsel_oct1[1],(unsigned)gsel_oct1[2],
                (unsigned)gsel_oct1[3],(unsigned)gsel_oct1[4],(unsigned)gsel_oct1[5],
                (unsigned)gsel_oct1[6],(unsigned)gsel_oct1[7]);
            FIO_WriteFile(f, qb, qn);
        }

        /* R042: init cas, selektor konfigurace, sada zapsana pri prestavbe */
        {
            static char rb[300];
            int rn = snprintf(rb, sizeof(rb),
                "T:     init=%dms   (C0F11548 nastavena uz v ~876ms — R031)\n"
                "B4SET: on=%d n=%d t=%dms | prod 08184=%x 38024=%x 11394=%x\n"
                "  oct: %x %x %x %x %x %x %x %x\n"
                "SEL:   ins=%d hits=%d seen=%d      <- FUN_ff323660 (vyber konfigurace)\n",
                (int)t_init, (int)B4SET, (int)b4set_n, (int)b4set_t,
                (unsigned)b4set_prod[0],(unsigned)b4set_prod[1],(unsigned)b4set_prod[2],
                (unsigned)b4set_oct[0],(unsigned)b4set_oct[1],(unsigned)b4set_oct[2],
                (unsigned)b4set_oct[3],(unsigned)b4set_oct[4],(unsigned)b4set_oct[5],
                (unsigned)b4set_oct[6],(unsigned)b4set_oct[7],
                (int)sel_ret, (int)sel_hits, (int)sel_seen);
            FIO_WriteFile(f, rb, rn);
            for (uint32_t k = 0; k < E7_WN; k += 8) {
                char wb[150];
                int wn = snprintf(wb, sizeof(wb),
                    "  E7win %x: %x %x %x %x %x %x %x %x\n",
                    (unsigned)(E7_WIN + 4u * k),
                    (unsigned)e7_win[k],(unsigned)e7_win[k+1],(unsigned)e7_win[k+2],
                    (unsigned)e7_win[k+3],(unsigned)e7_win[k+4],(unsigned)e7_win[k+5],
                    (unsigned)e7_win[k+6],(unsigned)e7_win[k+7]);
                FIO_WriteFile(f, wb, wn);
            }
            for (uint32_t k = 0; k < SCAN_RING && k < sc_n; k++) {
                char cb2[150];
                int cn2 = snprintf(cb2, sizeof(cb2),
                    "  SCAN[%d] typ=%d adr=%x | %x [%x] %x %x\n",
                    (int)k, (int)sc_k[k], (unsigned)sc_a[k],
                    (unsigned)sc_w[k][0],(unsigned)sc_w[k][1],
                    (unsigned)sc_w[k][2],(unsigned)sc_w[k][3]);
                FIO_WriteFile(f, cb2, cn2);
            }
            for (uint32_t k = 0; k < A0X_RING && k < a0x_n; k++) {
                char ab[140];
                int an = snprintf(ab, sizeof(ab),
                    "  A0X[%d] t=%d src=%d reg=%x val=%x ca=%x\n",
                    (int)k, (int)a0x_ms[k], (int)a0x_src[k], (unsigned)a0x_reg[k],
                    (unsigned)a0x_val[k], (unsigned)a0x_ca[k]);
                FIO_WriteFile(f, ab, an);
            }
            for (uint32_t k = 0; k < SED_RING && k < sed_sseen; k++) {
                char eb[150];
                int en = snprintf(eb, sizeof(eb),
                    "  SEDst[%d]: %x %x %x %x %x %x %x %x\n", (int)k,
                    (unsigned)sed_st[k][0],(unsigned)sed_st[k][1],(unsigned)sed_st[k][2],
                    (unsigned)sed_st[k][3],(unsigned)sed_st[k][4],(unsigned)sed_st[k][5],
                    (unsigned)sed_st[k][6],(unsigned)sed_st[k][7]);
                FIO_WriteFile(f, eb, en);
            }
            for (uint32_t k = 0; k < SEL_RING && k < sel_seen; k++) {
                char sb[150];
                int sn = snprintf(sb, sizeof(sb),
                    "  SEL[%d] t=%d ds=%d 6804=%x idx=%d dst=%x r0=%x r3=%x ca=%x\n",
                    (int)k, (int)sel_ms[k], (int)sel_ds[k], (unsigned)sel_r68[k],
                    (int)sel_idx[k], (unsigned)sel_dst[k], (unsigned)sel_r0[k],
                    (unsigned)sel_r3[k], (unsigned)sel_ca[k]);
                FIO_WriteFile(f, sb, sn);
            }
        }

        /* R041: single-write lov + volani konfiguratoru */
        {
            static char cb[600];
            int cn = snprintf(cb, sizeof(cb),
                "S15:   single-write na C0F115xx n=%d\n"
                "CFG:   on=%d state=%d t=%dms  (0 nic / 1 klic nesedi / 2 PRED volanim / 3 po navratu)\n"
                "  struct@45620: %x %x %x %x %x %x %x %x %x %x\n"
                "                %x %x %x %x %x %x %x %x %x %x\n"
                "  ctrl@38B58  : %x %x %x %x %x %x %x %x\n"
                "  oct po      : %x %x %x %x %x %x %x %x\n",
                (int)s15_n, (int)CFG_CALL, (int)cfg_state, (int)cfg_t,
                (unsigned)cfg_before[0],(unsigned)cfg_before[1],(unsigned)cfg_before[2],
                (unsigned)cfg_before[3],(unsigned)cfg_before[4],(unsigned)cfg_before[5],
                (unsigned)cfg_before[6],(unsigned)cfg_before[7],(unsigned)cfg_before[8],
                (unsigned)cfg_before[9],
                (unsigned)cfg_before[10],(unsigned)cfg_before[11],(unsigned)cfg_before[12],
                (unsigned)cfg_before[13],(unsigned)cfg_before[14],(unsigned)cfg_before[15],
                (unsigned)cfg_before[16],(unsigned)cfg_before[17],(unsigned)cfg_before[18],
                (unsigned)cfg_before[19],
                (unsigned)cfg_ctrl[0],(unsigned)cfg_ctrl[1],(unsigned)cfg_ctrl[2],
                (unsigned)cfg_ctrl[3],(unsigned)cfg_ctrl[4],(unsigned)cfg_ctrl[5],
                (unsigned)cfg_ctrl[6],(unsigned)cfg_ctrl[7],
                (unsigned)cfg_oct[0],(unsigned)cfg_oct[1],(unsigned)cfg_oct[2],
                (unsigned)cfg_oct[3],(unsigned)cfg_oct[4],(unsigned)cfg_oct[5],
                (unsigned)cfg_oct[6],(unsigned)cfg_oct[7]);
            FIO_WriteFile(f, cb, cn);
            for (uint32_t k = 0; k < S15_RING && k < s15_n; k++) {
                char sl[120];
                int sn = snprintf(sl, sizeof(sl),
                    "  S15[%d] t=%d reg=%x val=%x ca=%x\n",
                    (int)k, (int)s15_ms[k], (unsigned)s15_reg[k],
                    (unsigned)s15_val[k], (unsigned)s15_ca[k]);
                FIO_WriteFile(f, sl, sn);
            }
        }

        /* R040: vysledek bounce — vystrelil generator? */
        {
            static char bb[300];
            int bn = snprintf(bb, sizeof(bb),
                "BNC:   on=%d req=%d done=%dms ds %d->%d | GEN hits %d->%d  sub=%d\n"
                "  before: %x %x %x %x %x %x %x %x\n"
                "  after : %x %x %x %x %x %x %x %x\n",
                (int)bnc_run, (int)bnc_req, (int)bnc_done, (int)bnc_ds0, (int)bnc_ds1,
                (int)bnc_gen0, (int)bnc_gen1, (int)gen_sub,
                (unsigned)bnc_before[0],(unsigned)bnc_before[1],(unsigned)bnc_before[2],
                (unsigned)bnc_before[3],(unsigned)bnc_before[4],(unsigned)bnc_before[5],
                (unsigned)bnc_before[6],(unsigned)bnc_before[7],
                (unsigned)bnc_after[0],(unsigned)bnc_after[1],(unsigned)bnc_after[2],
                (unsigned)bnc_after[3],(unsigned)bnc_after[4],(unsigned)bnc_after[5],
                (unsigned)bnc_after[6],(unsigned)bnc_after[7]);
            FIO_WriteFile(f, bb, bn);
        }

        /* R031: vysledek lovu na C0F115xx */
        {
            char hb[130];
            int hn = snprintf(hb, sizeof(hb),
                "I15:   blok n=%d   L15: pairlist n=%d      <- lov na C0F115xx\n",
                (int)i15_n, (int)l15_n);
            FIO_WriteFile(f, hb, hn);
            char fb[230];
            int fn2 = snprintf(fb, sizeof(fb),
                "FSET:  step=%d t=%d/%d/%d gcwr=%d gcrev=%d\n"
                "  edmac: 26808=%x 26810=%x | prod: 08184=%x 38024=%x 11394=%x srev=%d\n"
                "  gcfg:  %d %d %d %d | g1=%d g1rev=%d\n",
                (int)fs_step, (int)fs_t[0], (int)fs_t[1], (int)fs_t[2],
                (int)gc_wr, (int)gc_rev,
                (unsigned)fs_after_e[0],(unsigned)fs_after_e[1],
                (unsigned)fs_after_p[0],(unsigned)fs_after_p[1],
                (unsigned)fs_after_p[2],(int)size_rev,
                (int)fs_after_g[0],(int)fs_after_g[1],(int)fs_after_g[2],(int)fs_after_g[3],
                (int)g1_after,(int)g1_rev);
            FIO_WriteFile(f, fb, fn2);
            char ob[210];
            int on = snprintf(ob, sizeof(ob),
                "OCT:   on=%d done=%dms tries=%d rev=%d\n"
                "  after: %x %x %x %x %x %x %x %x\n",
                (int)OCT_WRITE, (int)oct_done, (int)oct_tries, (int)oct_rev,
                (unsigned)oct_after[0],(unsigned)oct_after[1],(unsigned)oct_after[2],
                (unsigned)oct_after[3],(unsigned)oct_after[4],(unsigned)oct_after[5],
                (unsigned)oct_after[6],(unsigned)oct_after[7]);
            FIO_WriteFile(f, ob, on);
            for (uint32_t k = 0; k < I15_RING && k < i15_n; k++) {
                char rl[210];
                int rn = snprintf(rl, sizeof(rl),
                    "  I15[%d] t=%d ds=%d base=%x ca=%x | %x %x %x %x %x %x %x %x\n",
                    (int)k, (int)i15_ms[k], (int)i15_ds[k], (unsigned)i15_base[k],
                    (unsigned)i15_ca[k],
                    (unsigned)i15_w[k][0],(unsigned)i15_w[k][1],(unsigned)i15_w[k][2],
                    (unsigned)i15_w[k][3],(unsigned)i15_w[k][4],(unsigned)i15_w[k][5],
                    (unsigned)i15_w[k][6],(unsigned)i15_w[k][7]);
                FIO_WriteFile(f, rl, rn);
            }
            for (uint32_t k = 0; k < L15_RING && k < l15_n; k++) {
                char rl[130];
                int rn = snprintf(rl, sizeof(rl),
                    "  L15[%d] t=%d ds=%d reg=%x val=%x ca=%x\n",
                    (int)k, (int)l15_ms[k], (int)l15_ds[k],
                    (unsigned)l15_reg[k], (unsigned)l15_val[k], (unsigned)l15_ca[k]);
                FIO_WriteFile(f, rl, rn);
            }
        }
        }
        for (uint32_t k = 0; k < B4_RING && k < b4_hits; k++) {
            char rl[120];
            int rn = snprintf(rl, sizeof(rl),
                "  B4[%d] ds=%d 6804=%x g0=%d g1=%d H=%d V=%d\n",
                (int)k, (int)b4_ds[k], (unsigned)b4_r6804[k],
                (int)b4_g0[k], (int)b4_g1[k], (int)b4_h[k], (int)b4_v[k]);
            FIO_WriteFile(f, rl, rn);
        }
        for (uint32_t k = 0; k < ROV_RING && k < rov_seen; k++) {
            char rl[220];
            int rn = snprintf(rl, sizeof(rl),
                "  ROV[%d] t=%d 6804=%x caller=%x list=%x dvojic=%d | "
                "A70=%x A74=%x A78=%x A80=%x A84=%x B88=%x B8C=%x B90=%x B98=%x\n",
                (int)k, (int)rov_ms[k], (unsigned)rov_r68[k], (unsigned)rov_ca[k],
                (unsigned)rov_lp[k], (int)rov_np[k],
                (unsigned)rov_v[k][0], (unsigned)rov_v[k][1], (unsigned)rov_v[k][2],
                (unsigned)rov_v[k][3], (unsigned)rov_v[k][4], (unsigned)rov_v[k][5],
                (unsigned)rov_v[k][6], (unsigned)rov_v[k][7], (unsigned)rov_v[k][8]);
            FIO_WriteFile(f, rl, rn);
        }
        FIO_CloseFile(f);
    }
    write_dm();
}

/* ═══ B1455 — RIDICI TASK: prevzit kameru HNED po prepnuti do 1x3 ════════════
 * Duvod: cela logika bezela v `cam_dump_poll` (CBR_SHOOT_TASK, ~1x za 4 s) ⇒
 * B1453/B1454 zapsaly `08184` az ve 23 s a user hlasil zamrz uz 10-15 s po
 * prepnuti — nevime, jestli zamrzlo PRED zapisem, nebo PO nem.
 * Ted: vlastni task 50 ms (a) pripravi tabulku a zapise sadu hned, jak to
 * podminky dovoli, (b) casova osa po 100 ms s pristupovymi citaci, ktere Canon
 * inkrementuje KAZDY SNIMEK (zapis 26808, SetEDmac(0x18), 37A70) + adresa
 * zobrazovaneho bufferu ⇒ presny okamzik zamrznuti. Zapis 020_TL.txt kazde 2 s.
 * User 2026-09-26: „musis se te kamery zmocnit kodem, cim driv, tim lip." */
#define CTL_ON 1
#define ARM_ONLY 1
#define ARM_ROWS (SSLT_SH_V + 38u)   /* B1498: = 2294 (08184 = SSLT+37) */   /* B1463: nativne 08184 = S+0x1C+37 (1280+37=1317) ⇒ 2352+37 = 2389 = rows-1 */
#define STAIR_N  8u
#define STAIR_MS 4000u
static const uint32_t stair_rows[STAIR_N] = { 1500u, 1700u, 1900u, 2100u, 2300u, 2340u, 2402u, 1318u };
static volatile uint32_t stair_i = 0, stair_t = 0, hiv_pending = 0;
static uint32_t stair_log_t[STAIR_N], stair_log_84[STAIR_N], stair_log_24[STAIR_N], stair_log_n[STAIR_N];
/* B1511 — RUZOVY SUM od ~56 % vysky: tovarni Hiv-V tabulka (1318 r.) je profil „misa" — licha/suda
 * radka se nejvic lisi na okrajich (r. 1316: 205 vs 116/112). Prodlouzeni opakovalo OKRAJOVE radky
 * 1316/1317 na vsech r. 1318+ ⇒ silny rozdil sousednich radku = barevny sum od „druhe pulky".
 * Ted: profil svisle ROZTAZEN 1318 -> HIVT_ROWS, parita radku zachovana (Bayer). */
static inline uint32_t hivt_src(uint32_t r)
{
    uint32_t s = (r * 1317u) / (HIVT_ROWS - 1u);
    s = (s & ~1u) | (r & 1u);
    if (s > 1317u) s -= 2u;
    return s;
}
/* LVFIX3 — ulozeni/navrat te2 radku (EEKO RAM) pro prepinac */
static const uint32_t te2s_off[6] = { 0x08u, 0x18u, 0x1Cu, 0x34u, 0x40u, 0x44u };
static uint32_t te2s_rw[64], te2s_w[64][6];
static volatile uint32_t te2s_n = 0, lvfix_rest = 0;
static void te2s_save(uint32_t rw)
{
    for (uint32_t i = 0; i < te2s_n; i++) if (te2s_rw[i] == rw) return;
    if (te2s_n >= 64u) return;
    te2s_rw[te2s_n] = rw;
    for (int k = 0; k < 6; k++) te2s_w[te2s_n][k] = (uint32_t)MEM(rw + te2s_off[k]);
    te2s_n++;
}
static void lvfix_off_tick(void)
{
    if (lvfix_on) return;
    if (te2s_n) {
        for (uint32_t i = 0; i < te2s_n; i++)
            for (int k = 0; k < 6; k++) MEM(te2s_rw[i] + te2s_off[k]) = te2s_w[i][k];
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
    if (!t_nat) { t_nat = now ? now : 1; return; }
    if (now - t_nat < 2500u) return;
    if (!te2s_n && !pset_armed && !hw_have) return;
    if (te2s_n) {
        for (uint32_t i = 0; i < te2s_n; i++)
            for (int k = 0; k < 6; k++) MEM(te2s_rw[i] + te2s_off[k]) = te2s_w[i][k];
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
        if (HIVT_ON && !hivt_ready && hivt_try < 120u && lv && now - hivt_last_try >= 1000u) {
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
        if (ARM_ONLY && hivt_ready && !pset_armed && lv && !decl_gate()) {
            stair_cur = ARM_ROWS - 1u;
            for (int k = 0; k < PSET_N; k++) pset_pre[k] = (uint32_t)shamem_read(pset_reg[k]);
            pset_armed = 1;
            arm_t = now ? now : 1;
            hiv_pending = 1;
        }
        /* B1460 — te2 radek (resizer 2340 -> 1274) PRED initem: projit vsech 8x8
         * radku tabulky a prepsat JEN ty s klicem X1 1x3 (640/637/1274).
         * B1434 zjistil, ze EEKO radek prebira az pri prujezdu x5 -> x1 = pri initu. */
        if (TE2_PREINIT && te2r_run && pset_armed && !te2p_n && lv && !decl_gate()) {
            for (uint32_t ii = 0; ii < 8u; ii++)
                for (uint32_t jj = 0; jj < 8u; jj++) {
                    uint32_t rw = TE2R_BASE + ii * 0x488u + jj * 0xE8u;
                    if ((uint32_t)MEM(rw + 0x18u) == 640u && (uint32_t)MEM(rw + 0x1Cu) == 637u
                        && (uint32_t)MEM(rw + 0x08u) == 1274u) {
                        te2s_save(rw);   /* LVFIX3: puvodni hodnoty pro navrat pri OFF */
                        MEM(rw + 0x08u) = TE2R_VIN;
                        if (LCD_SQ_ON) {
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
                            hist_win_tick(1);   /* B1526: okno histogramu uvnitr vystupu PRED initem */
                        } else {
                            MEM(rw + 0x18u) = TE2R_P6;
                            MEM(rw + 0x1Cu) = TE2R_P5;
                        }
                        if ((uint32_t)MEM(rw + 0x08u) == TE2R_VIN) te2p_rows++;   /* read-back */
                        if (!te2r_row) te2r_row = rw;
                    }
                }
            te2p_n++; te2p_t = now ? now : 1;
            hiv_pending = 1;
        }
        if (!ARM_ONLY && p84w_run && e24_s_sub && hivt_ready && stair_i < STAIR_N
            && ((uint32_t)shamem_read(0xC0F26808u) & ~0x40000000u) == hivt_addr
            && lv && (uint32_t)lv_dispsize == 1u
            && IS13V((uint32_t)shamem_read(0xC0F06804u))
            && now - (stair_i ? stair_t : hivt_t) >= (stair_i ? STAIR_MS : 1000u)) {
            uint32_t v = stair_rows[stair_i] - 1u;
            stair_cur = v;
            uint32_t q = 0;
            for (int k = 0; k < PSET_N; k++) {
                uint32_t pv = (uint32_t)shamem_read(pset_reg[k]);
                if (!stair_i) pset_pre[k] = pv;
                if (PSET_KEY(pv)) { pset_list[2*q] = pset_reg[k]; pset_list[2*q+1] = PSET_MAP(pv); q++; }
            }
            pset_list[2*q] = 0xC0F08184u; pset_list[2*q+1] = v; q++;
            pset_list[2*q] = 0xFFFFFFFFu;
            if (!stair_i) { pset_n_in_list = q - 1; p84w_pre = (uint32_t)shamem_read(0xC0F08184u); }
            engio_write(pset_list);
            pset_armed = 1;
            stair_log_t[stair_i] = now ? now : 1;
            stair_log_84[stair_i] = (uint32_t)shamem_read(0xC0F08184u);
            stair_log_24[stair_i] = (uint32_t)shamem_read(0xC0F38024u);
            stair_log_n[stair_i] = q - 1;
            if (!stair_i) {
                for (int k = 0; k < PSET_N; k++) pset_post[k] = (uint32_t)shamem_read(pset_reg[k]);
                p84w_post = stair_log_84[0]; p84w_val = v; p84w_t = stair_log_t[0]; p84w_n++;
            }
            stair_t = now; stair_i++;
            hiv_pending = 1;                 /* soubor zapise POLL, ne tento task */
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
static void ssl_report(void)
{
    FILE *f = FIO_CreateFile(log_path("021_SSLT.txt"));
    if (!f) return;
    static char b[400];
    int n = snprintf(b, sizeof(b), "# B1464 SSLT deskriptor (param_1 FUN_00344BD0) pri kazdem volani, slova +0x00..+0x5C (hex)\n");
    FIO_WriteFile(f, b, n);
    for (uint32_t i = 0; i < ssl_n; i++) {
        n = snprintf(b, sizeof(b), "t=%d 6804=%08x ds=%d src=%08x |", (int)ssl_t[i], (unsigned)ssl_68[i], (int)ssl_ds[i], (unsigned)ssl_src[i]);
        FIO_WriteFile(f, b, n);
        for (int k = 0; k < 24; k++) { n = snprintf(b, sizeof(b), " %x", (unsigned)ssl_w[i][k]); FIO_WriteFile(f, b, n); }
        FIO_WriteFile(f, "\n", 1);
    }
    FIO_CloseFile(f);
}
static void tl_flush(void)
{
    FILE *f = FIO_CreateFile(log_path("020_TL.txt"));
    if (!f) return;
    static char b[3400];   /* B1525 B1523 (bylo 1800) B1507: hlavicka + H4/H3/08184/X4/CASOVANI */
    int n = snprintf(b, sizeof(b),
        "# LVFIX3 (FIRE-lean + konzole + RAW dump + prepinac) lvfix=%d te2_vraceno=%d (VBUF/VSZ/DM/EPF/PNK/CPU vyp) casova osa 100 ms | 1x3_od=%d hivt_t=%d arm_t=%d n=%d loops=%d  (ARM_ONLY: zadny zapis za behu, substituce pri zoom-bounce)\n"
        "# H4 (C0F07150 HEAD4 0x527->08184+2) list seen=%d sub=%d | engio seen=%d sub=%d | posledni=%x | zive shamem=%x\n"
        "# H3 (C0F0713C HEAD3 0x94A->0x930) seen=%d sub=%d posledni=%x zive shamem=%x\n"
        "# BARS (B1527) vyplneni=%d\n# HISTWIN (B1526) ctx=%x puvodni=%x/%x/%x/%x ted=%x/%x/%x/%x nastaveno=%d vraceno=%d spatne=%d\n# EEKO (B1525) vzorku=%d maska posl=%x OR=%x nenul=%d | bity 80=%d 01=%d 08=%d 10=%d | done=%x | zprava[9e..a4]=%x %x %x %x %x %x %x | MMIO 16080=%x 16084=%x 16088=%x 1608C=%x 1114C=%x 15008=%x | sham %x %x %x %x %x %x\n# LCDV (B1525) decim=%d frakce=%d/%d ocek. radku=%d | zive 11308=%x 11310=%x 11314=%x 04510=%x 04508=%x\n# DSQ (B1523) display filtr: dotazu=%d kresleno=%d | HRADLA z %d vzorku 1x3: filtr_chce=%d globdraw=%d idle=%d zebra_run=%d MZ=%d df_enabled=%d | menu=%d gui_idle=%d job_ok=%d mirror=%d pauza=%d guimode<=3=%d | dispsize=%d gui_state=%d guimode=%d disp_addr=%x\n"
        "# 08184: zive=%x sub=%d (z listu %d, pozdni engio %d)\n"
        "# PYA (B1513) srm ok=%d got=%x chunku=%d | A0=%x A4=%x B0=%x B4=%x | gr=%d aw=%d skip=%d | DEVA presun=%d (ch15 addr=%x ch1C=%x ch0A=%x)\n"
        "# VERDIKT 1x3 (B1530): cyklu=%d HeadError=%d DeadLine=%d SHREK[W]=%d Shrek1Done=%d => vypadek ~%d pct snimku, odhad ~%d fps | x4_force init=%d zapisu=%d\n"
        "# KONTROLA SADY (zive/ocekavano): 08184 %x/%x  ch18 %x/%x  08B64 %x/%x  37AD0 %x/%x  08B6C %x/%x  2E03C %x/%x  37A70 %x/%x  38024 %x/%x  7150 %x/%x\n"
        "# X4 (B1507) seen/sub: 08B64 %d/%d 37AD0 %d/%d 08B6C %d/%d 2E03C %d/%d | edo_sub=%d | zive 08B64=%x 37AD0=%x 08B6C=%x 2E03C=%x\n"
        "# CASOVANI zive: 6014(TimerB)=%x 6008(TimerA)=%x 6010=%x 6804=%x 713C=%x 7150=%x  (nativ 1x3: a27 / 1800180)\n"
        "# t_ms d26808 dSED18 d37A70 disp_addr 08184 26808 fl(1=lv,2..=dispsz<<1,32=hivt,64=pset,128=zapis,256=1x3) hCAP hDEV hDISP SUBS 38070 38094 42014 GAPzmena GAPnula\n",
        (int)lvfix_on, (int)lvfix_rest, (int)ctl_since_first, (int)hivt_t, (int)arm_t, (int)tl_n, (int)ctl_loops,
        (int)h4_seen, (int)h4_sub, (int)h4_eseen, (int)h4_esub, (unsigned)h4_last, (unsigned)shamem_read(0xC0F07150u),
        (int)h3_seen, (int)h3_sub, (unsigned)h3_last, (unsigned)shamem_read(0xC0F0713Cu),
        (int)bars_n,
        (unsigned)hw_ctx, (unsigned)hw_orig[0], (unsigned)hw_orig[1], (unsigned)hw_orig[2], (unsigned)hw_orig[3],
        (unsigned)hw_now[0], (unsigned)hw_now[1], (unsigned)hw_now[2], (unsigned)hw_now[3], (int)hw_set, (int)hw_rest, (int)hw_bad,
        (int)ek_n, (unsigned)ek_mask_last, (unsigned)ek_mask_or, (int)ek_nz, (int)ek_m80, (int)ek_m01, (int)ek_m08, (int)ek_m10,
        (unsigned)ek_done_last, (unsigned)ek_msg[0], (unsigned)ek_msg[1], (unsigned)ek_msg[2], (unsigned)ek_msg[3], (unsigned)ek_msg[4], (unsigned)ek_msg[5], (unsigned)ek_msg[6],
        (unsigned)ek_r[0], (unsigned)ek_r[1], (unsigned)ek_r[2], (unsigned)ek_r[3], (unsigned)ek_r[4], (unsigned)ek_r[5],
        (unsigned)ek_s[0], (unsigned)ek_s[1], (unsigned)ek_s[2], (unsigned)ek_s[3], (unsigned)ek_s[4], (unsigned)ek_s[5],
        (int)DSQ_DECIM, (int)DSQ_NUM, (int)DSQ_DEN, (int)((DEV_V / DSQ_DIV) * DSQ_NUM / DSQ_DEN),
        (unsigned)shamem_read(0xC0F11308u), (unsigned)shamem_read(0xC0F11310u), (unsigned)shamem_read(0xC0F11314u),
        (unsigned)shamem_read(0xC0F04510u), (unsigned)shamem_read(0xC0F04508u),
        (int)dsq_calls, (int)dsq_draws,
        (int)dg_n, (int)dg_ret1, (int)dg_gd, (int)dg_idle, (int)dg_zsr, (int)dg_mz, (int)dg_dfe,
        (int)dg_menu, (int)dg_gs0, (int)dg_job, (int)dg_mir, (int)dg_pause, (int)dg_gm3,
        (int)dg_ds, (int)dg_gs, (int)dg_gm, (unsigned)dg_disp,
        (unsigned)shamem_read(0xC0F08184u), (int)p84_sub, (int)p84_lsub, (int)p84_late,
        (int)pya_srm_ok, (unsigned)pya_srm_got, (int)pya_srm_chunks, (unsigned)pya_A_dyn[0], (unsigned)pya_A_dyn[4],
        (unsigned)pya_B_dyn[0], (unsigned)pya_B_dyn[4], (int)pya_gr_n, (int)pya_aw_n, (int)pya_skip,
        (int)deva_n, (unsigned)shamem_read(0xC0F26508u), (unsigned)shamem_read(0xC0F26C08u), (unsigned)shamem_read(0xC0F04A08u),
        (int)dmc_stop, (int)dmc_herr, (int)dmc_dl, (int)dmc_shw, (int)dmc_shd,
        (int)(dmc_stop ? dmc_herr * 100u / dmc_stop : 0), (int)(dmc_stop ? 24u * (dmc_stop - dmc_herr) / dmc_stop : 0),
        (int)x4_force_n, (int)x4_force_w,
        (unsigned)(shamem_read(0xC0F08184u) & 0xFFFFu), (unsigned)stair_cur,
        (unsigned)(shamem_read(0xC0F26810u) >> 16), (unsigned)stair_cur,
        (unsigned)(shamem_read(0xC0F08B64u) >> 16), (unsigned)stair_cur,
        (unsigned)(shamem_read(0xC0F37AD0u) >> 16), (unsigned)stair_cur,
        (unsigned)(shamem_read(0xC0F08B6Cu) >> 16), (unsigned)(stair_cur - 7u),
        (unsigned)(shamem_read(0xC0F2E03Cu) >> 16), (unsigned)(stair_cur - 8u),
        (unsigned)(shamem_read(0xC0F37A70u) >> 16), (unsigned)stair_cur,
        (unsigned)(shamem_read(0xC0F38024u) >> 16), (unsigned)stair_cur,
        (unsigned)(shamem_read(0xC0F07150u) & 0xFFFFu), (unsigned)(stair_cur + 2u),
        (int)x4_seen[0], (int)x4_sub[0], (int)x4_seen[1], (int)x4_sub[1], (int)x4_seen[2], (int)x4_sub[2], (int)x4_seen[3], (int)x4_sub[3],
        (int)edo_fsub, (unsigned)shamem_read(0xC0F08B64u), (unsigned)shamem_read(0xC0F37AD0u), (unsigned)shamem_read(0xC0F08B6Cu), (unsigned)shamem_read(0xC0F2E03Cu),
        (unsigned)shamem_read(0xC0F06014u), (unsigned)shamem_read(0xC0F06008u), (unsigned)shamem_read(0xC0F06010u),
        (unsigned)shamem_read(0xC0F06804u), (unsigned)shamem_read(0xC0F0713Cu), (unsigned)shamem_read(0xC0F07150u));
    FIO_WriteFile(f, b, n);
    for (uint32_t k = 0; k < STAIR_N; k++) {
        n = snprintf(b, sizeof(b), "# STEP %d rows=%d t=%d 08184=%x 38024=%08x v_listu=%d\n",
            (int)k, (int)stair_rows[k], (int)stair_log_t[k], (unsigned)stair_log_84[k],
            (unsigned)stair_log_24[k], (int)stair_log_n[k]);
        FIO_WriteFile(f, b, n);
    }
    for (uint32_t i = 0; i < tl_n; i++) {
        uint32_t pa = i ? tl_a[i-1] : tl_a[i], ps = i ? tl_sed[i-1] : tl_sed[i], p3 = i ? tl_p37[i-1] : tl_p37[i];
        n = snprintf(b, sizeof(b), "%d %d %d %d %08x %x %08x %x %08x %08x %08x %d %08x %08x %08x %02x %02x\n",
            (int)tl_t[i], (int)(tl_a[i] - pa), (int)(tl_sed[i] - ps), (int)(tl_p37[i] - p3),
            (unsigned)tl_disp[i], (unsigned)tl_84[i], (unsigned)tl_808[i], (unsigned)tl_fl[i],
            (unsigned)tl_hcap[i], (unsigned)tl_hdev[i], (unsigned)tl_hdsp[i], (int)tl_sub[i],
            (unsigned)tl_r70[i], (unsigned)tl_r94[i], (unsigned)tl_r42[i], (unsigned)tl_gap[i], (unsigned)tl_gapz[i]);
        FIO_WriteFile(f, b, n);
    }
    FIO_CloseFile(f);
}
/* B1486 — MERIC CPU (ML tskmon, CONFIG_TSKMON na 5D3). User: „nedrti nam tam neco
 * CPU?" Profiler dal volny cas nativne ~61 %, v HORI2 ~23 %. Kazdych 500 ms:
 * celkova zatez (tskmon_update_loads, promile), 6 nejnarocnejsich tasku (us)
 * a pocty volani nasich hooku ⇒ 025_CPU.txt (zapisuje POLL). */
#define CPU_ON 0
#define CPU_N  240u
typedef struct { uint32_t absolute, relative, absolute_avg, relative_avg, microseconds; } cd_tl_t;
extern int tskmon_update_loads(void *task_loads);
static cd_tl_t cpu_tl[0x80];
static uint32_t cpu_t[CPU_N], cpu_tot[CPU_N], cpu_fl[CPU_N], cpu_eng[CPU_N], cpu_rov[CPU_N], cpu_sed[CPU_N];
static uint8_t  cpu_id[CPU_N][6];
static uint32_t cpu_us[CPU_N][6];
static volatile uint32_t cpu_n = 0, cpu_last = 0, cpu_pe = 0, cpu_pr = 0, cpu_ps = 0;
static void cpu_sample(uint32_t now)
{
    if (!CPU_ON || cpu_n >= CPU_N || now - cpu_last < 500u) return;
    uint32_t first = (cpu_last == 0);
    cpu_last = now;
    int tot = tskmon_update_loads(cpu_tl);
    uint32_t e = engio_calls, r = rov_hits, sd = sed_hits;
    if (first) { cpu_pe = e; cpu_pr = r; cpu_ps = sd; return; }   /* 1. volani jen nuluje citace */
    uint32_t i = cpu_n;
    cpu_t[i] = now; cpu_tot[i] = (uint32_t)tot;
    cpu_fl[i] = (lv ? 1u : 0u) | ((uint32_t)lv_dispsize << 1) | ((IS13V((uint32_t)shamem_read(0xC0F06804u))) << 8);
    cpu_eng[i] = e - cpu_pe; cpu_rov[i] = r - cpu_pr; cpu_sed[i] = sd - cpu_ps;
    cpu_pe = e; cpu_pr = r; cpu_ps = sd;
    for (int k = 0; k < 6; k++) { cpu_id[i][k] = 0; cpu_us[i][k] = 0; }
    for (uint32_t id = 0; id < 0x80u; id++) {
        uint32_t us = cpu_tl[id].microseconds;
        for (int k = 0; k < 6; k++) {
            if (us > cpu_us[i][k]) {
                for (int j = 5; j > k; j--) { cpu_us[i][j] = cpu_us[i][j-1]; cpu_id[i][j] = cpu_id[i][j-1]; }
                cpu_us[i][k] = us; cpu_id[i][k] = (uint8_t)id; break;
            }
        }
    }
    cpu_n = i + 1;
}
static void cpu_flush(void)
{
    FILE *f = FIO_CreateFile(log_path("025_CPU.txt"));
    if (!f) return;
    static char b[600];
    int n = snprintf(b, sizeof(b), "# B1486 CPU po 500 ms | tot = zatez v promile (tskmon, bez idle/powermgr) | fl 256=1x3 | engio/rov/sed = volani nasich hooku za interval | top6 task:us\n");
    FIO_WriteFile(f, b, n);
    for (uint32_t i = 0; i < cpu_n; i++) {
        n = snprintf(b, sizeof(b), "%d tot=%d fl=%x eng=%d rov=%d sed=%d |", (int)cpu_t[i], (int)cpu_tot[i], (unsigned)cpu_fl[i],
                     (int)cpu_eng[i], (int)cpu_rov[i], (int)cpu_sed[i]);
        for (int k = 0; k < 6; k++) {
            char *nm = get_task_name_from_id(cpu_id[i][k]);
            n += snprintf(b + n, sizeof(b) - n, " %s:%d", nm ? nm : "?", (int)cpu_us[i][k]);
        }
        b[n++] = '\n';
        FIO_WriteFile(f, b, n);
    }
    FIO_CloseFile(f);
}
/* B1516 — LOVEC RUZOVEHO SUMU. Snimek LCD z B1514 byl cisty ⇒ sum jen problikava. Task (nizka prio)
 * nasnima 40 snimku LCD po ~70 ms; v kazdem po 16-radkovych pasech spocita „ruzove" body
 * (U i V > lokalni prumer pasu o 10+, chroma int8), a nejhorsi snimek si zkopiruje. Zapis v pollu. */
#define PNK_ON 0
#define PNK_N  40u
#define PNK_B  30u                /* 480/16 pasu */
static uint16_t pnk_cnt[PNK_N][PNK_B];
static uint32_t pnk_t[PNK_N], pnk_addr[PNK_N];
static volatile uint32_t pnk_n = 0, pnk_done = 0, pnk_best = 0, pnk_bestsum = 0, pnk_wr = 0;
static uint8_t *pnk_img = 0;
/* B1518 — kde pas vznika: RAW (capture 0x4D31A000, 3640 B/r.) r. 1250..1549 = prumer+rozptyl bajtu (64 vzorku),
 * develop A (DEVA_BASE) a B (0x54000000), 3808 B/r., r. 1280..1459 = ruzove body (U,V int8 > 8). */
#define RW0 1250u
#define RWN 300u
#define DV0 1280u
#define DVN 180u
static uint8_t  raw_m[PNK_N][RWN], raw_s[PNK_N][RWN];
static uint8_t  dva_p[PNK_N][DVN], dvb_p[PNK_N][DVN];
static void pnk_task(void *unused)
{
    (void)unused;
    pnk_img = fio_malloc(720u * 480u * 2u);
    while (!prod_task_stop) {
        uint32_t now = (uint32_t)get_ms_clock();
        if (!pnk_done && is13_cache && ctl_since_first && now - ctl_since_first > 6000u) break;
        msleep(100);
    }
    for (uint32_t k = 0; k < PNK_N && !prod_task_stop; k++) {
        struct vram_info *v = get_yuv422_vram();
        if (!v || !v->vram) { msleep(70); continue; }
        volatile int8_t *im = (volatile int8_t *)v->vram;
        uint32_t sum = 0;
        for (uint32_t b = 0; b < PNK_B; b++) {
            int su = 0, sv = 0, n = 0;
            for (uint32_t y = b * 16u; y < b * 16u + 16u; y += 4u)
                for (uint32_t x = 0; x < 720u * 2u; x += 16u) { su += im[y * 1440u + x]; sv += im[y * 1440u + x + 2u]; n++; }
            int mu = su / n, mv = sv / n; uint32_t c = 0;
            for (uint32_t y = b * 16u; y < b * 16u + 16u; y++)
                for (uint32_t x = 0; x < 720u * 2u; x += 4u) {
                    int u = im[y * 1440u + x], vv = im[y * 1440u + x + 2u];
                    if (u - mu > 10 && vv - mv > 10) c++;
                }
            pnk_cnt[k][b] = (uint16_t)(c > 65535u ? 65535u : c); sum += c;
        }
        pnk_t[k] = (uint32_t)get_ms_clock(); pnk_addr[k] = (uint32_t)v->vram;
        for (uint32_t r = 0; r < RWN; r++) {                     /* B1518 RAW */
            volatile uint8_t *rp = (volatile uint8_t *)(0x4D31A000u + (RW0 + r) * 3640u);
            uint32_t sm = 0, sq = 0;
            for (uint32_t x = 0; x < 64u; x++) { uint32_t q = rp[40u + x * 56u]; sm += q; sq += q * q; }
            uint32_t mean = sm / 64u, var = sq / 64u - mean * mean;
            raw_m[k][r] = (uint8_t)mean; raw_s[k][r] = (uint8_t)(var > 255u * 4u ? 255u : var / 4u);
        }
        for (uint32_t r = 0; r < DVN; r++) {                     /* B1518 develop A/B */
            for (int q = 0; q < 2; q++) {
                volatile int8_t *dp = (volatile int8_t *)((q ? (DEVB_MV ? DEVB_BASE : 0x54000000u) : DEVA_BASE) + (DV0 + r) * 3808u);
                uint32_t c = 0;
                for (uint32_t x = 16; x < 3800u; x += 16u) if (dp[x] > 8 && dp[x + 2] > 8) c++;
                if (q) dvb_p[k][r] = (uint8_t)(c > 255u ? 255u : c); else dva_p[k][r] = (uint8_t)(c > 255u ? 255u : c);
            }
        }
        if (sum > pnk_bestsum && pnk_img) { pnk_bestsum = sum; pnk_best = k; memcpy(pnk_img, (void *)v->vram, 720u * 480u * 2u); }
        pnk_n = k + 1;
        msleep(70);
    }
    pnk_done = 1;
}
static void pnk_flush(void)
{
    if (!pnk_done || pnk_wr) return;
    FILE *f = FIO_CreateFile(log_path("030_PINK.txt"));
    if (f) {
        static char b[512]; int n;
        n = snprintf(b, sizeof(b), "# B1516 ruzove body po pasech 16 r. (LCD 720x480), nejhorsi snimek #%d (soucet %d) -> 031_PINKMAX.yuv\n", (int)pnk_best, (int)pnk_bestsum);
        FIO_WriteFile(f, b, n);
        for (uint32_t k = 0; k < pnk_n; k++) {
            n = snprintf(b, sizeof(b), "%d %x |", (int)pnk_t[k], (unsigned)pnk_addr[k]);
            for (uint32_t j = 0; j < PNK_B; j++) n += snprintf(b + n, sizeof(b) - n, " %d", (int)pnk_cnt[k][j]);
            b[n++] = '\n'; FIO_WriteFile(f, b, n);
        }
        FIO_CloseFile(f);
    }
    {   FILE *h = FIO_CreateFile(log_path("032_PINKSRC.bin"));   /* B1518: raw_m, raw_s, dva_p, dvb_p */
        if (h) { FIO_WriteFile(h, raw_m, sizeof(raw_m)); FIO_WriteFile(h, raw_s, sizeof(raw_s));
                 FIO_WriteFile(h, dva_p, sizeof(dva_p)); FIO_WriteFile(h, dvb_p, sizeof(dvb_p)); FIO_CloseFile(h); } }
    if (pnk_img) { FILE *g = FIO_CreateFile(log_path("031_PINKMAX.yuv")); if (g) { FIO_WriteFile(g, pnk_img, 720u * 480u * 2u); FIO_CloseFile(g); } }
    pnk_wr = 1;
}

/* B1521 — BLACK BARS: vystup LCD vetve je ~287 r., Canon ho vystredi, ale horni/dolni pas display bufferu
 * nikdo neprepisuje ⇒ zustava stary obraz („VRAM artefakty", Bilal je taky cisti). Po vstupu do 1x3
 * (a znovu po 1 a 3 s) vyplnit radky mimo obraz ve vsech 4 display bufferech cernou (UYVY, chroma int8 0). */
static int bars_on_cfg = 1;   /* PL37: test T2 (menu) */
#define BARS_ON bars_on_cfg   /* B1527: HW desqueeze (B1526) zije ⇒ cerne pruhy = vynulovat radky mimo obraz ve 4 display bufferech */
static volatile uint32_t bars_since = 0, bars_step = 0;   /* bars_n deklarovan u HISTWIN (B1527) */
static void bars_fill(void)
{
    static const uint32_t db[4] = { 0x47000000u, 0x470AF000u, 0x4715E000u, 0x4B546800u };
    uint32_t out = (DEV_V / DSQ_DIV) * DSQ_NUM / DSQ_DEN;      /* radky obrazu (B1524 DSQ_DIV) */
    uint32_t top = (480u - out) / 2u, bot = top + out;
    for (int k = 0; k < 4; k++) {
        volatile uint32_t *p = (volatile uint32_t *)db[k];
        for (uint32_t y = 0; y < 480u; y++) {
            if (y >= top && y < bot) continue;
            for (uint32_t x = 0; x < 360u; x++) p[y * 360u + x] = 0x00000000u;   /* U Y V Y = 0 */
        }
    }
    bars_n++;
}
/* PL40: pruhy mazat EDMAC kopii z cerne plochy (rychle) a po kazde zmene (start/reinit LV, zavreni menu, konec prehravace)
 * hned 1,5 s kazdych 50 ms — jinak po reinitu ~0,3–2 s problikl v pruzich obsah od Canonu. */
void *edmac_copy_rectangle_adv(void *dst, void *src, int src_width, int src_x, int src_y, int dst_width, int dst_x, int dst_y, int w, int h);
static uint8_t *bars_blk = 0; static volatile uint32_t bars_burst_until = 0, bars_dma_n = 0;
static volatile uint32_t bars_bi = 0;
static void bars_burst(uint32_t now) { bars_bi = 0; bars_burst_until = (now ? now : 1u) + 1500u; }
static void bars_fill_fast(void)
{
    if (1) { bars_fill(); return; }   /* PL41: EDMAC kanaly 0x19/0x11 sdili ML RAW slurp (raw video ON) ⇒ „EDMAC timeout“ + zamrznuti (PL40) ⇒ jen CPU */
    if (!bars_blk) { bars_fill(); return; }
    static const uint32_t db[4] = { 0x47000000u, 0x470AF000u, 0x4715E000u, 0x4B546800u };
    uint32_t out = (DEV_V / DSQ_DIV) * DSQ_NUM / DSQ_DEN, top = (480u - out) / 2u, bot = top + out, hb = 480u - bot;
    if (top > 100u || hb > 100u) { bars_fill(); return; }
    for (int k = 0; k < 4; k++) {
        if (top) edmac_copy_rectangle_adv((void *)db[k], (void *)bars_blk, 1440, 0, 0, 1440, 0, 0, 1440, (int)top);
        if (hb) edmac_copy_rectangle_adv((void *)db[k], (void *)bars_blk, 1440, 0, 0, 1440, 0, (int)bot, 1440, (int)hb);
    }
    bars_n++; bars_dma_n++;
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
#define MSK_TOP     98
#define MSK_H       283
static int msk_drawn = 0, msk_l = 0, msk_r = 720;
static void mask_tick(uint32_t now)
{
    static uint32_t last = 0;
    int want = lvfix_on && pset_armed && lv && lv_dispsize == 1 && !pl_on && !bs_active
            && (uint32_t)shamem_read(0xC0F06804u) == 0x093A011Bu;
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
static void ctl_task(void *unused)
{
    (void)unused;
    uint32_t since = 0, last_flush = 0;
    while (!prod_task_stop) {
        uint32_t now = (uint32_t)get_ms_clock();
        ctl_loops++;
        if (lv && IS13V((uint32_t)shamem_read(0xC0F06804u))) {
            if (!since) since = now ? now : 1;
            if (!ctl_since_first) ctl_since_first = since;
        } else since = 0;
        lvfix_off_tick();   /* LVFIX3 */
        lvfix_native_tick(now);   /* PL52 */
        if (CTL_ON && lv) ctl_apply(now, since);   /* B1459: i mimo 1x3 (tabulka + armovani) */
        tl_sample(now);
        cpu_sample(now);   /* B1486 */
        if (DM_ARM && !dm_armed && ctl_since_first && now - ctl_since_first > 3000u) dm_armed = 1;   /* B1496 */
        is13_cache = lv && IS13V((uint32_t)shamem_read(0xC0F06804u));   /* B1508 */
        if (is13_cache) { dsq_gate_sample(); ek_sample(); }   /* B1523/B1525 */
        if (lv) hist_win_tick(pset_armed ? 1 : 0);   /* B1526 */
        bars_tick(now);   /* B1521 */
        mask_tick(now);   /* PL51 */
        (void)last_flush;   /* B1458: FIO JEN z pollu — B1457 task ustal v 7,8 s (nejspis FIO) */
        msleep(50);
    }
}

/* B1480 — PROFILER EDMAC ukazatelu (ciste cteni, nic nepise).
 * Otazka: jede develop v 1x3 BEZ PRESTAVKY (strop vykonu), nebo STOJI a ceka
 * (planovani ⇒ opravitelne)? Kazdych ~100 us cte aktualni ukazatel (MEM base+8)
 * 8 kanalu + us cas. A = 3x3 (2 s po startu LV), B = 1x3 (5 s po 1. vstupu).
 * Soubory 024_PROFA.bin / 024_PROFB.bin (9 slov na vzorek) zapisuje POLL. */
#define EPF_ON   0
#define EPF_N    2500u
#define EPF_W    12u   /* B1483: format E2 (t_us, 6804, 10 kanalu) — tools/epf2_analyze.py */
static const uint32_t epf_ch[10] = {
    0xC0F04408u /*04 capW*/, 0xC0F26308u /*13 SHREK1 (B1501, bylo 03)*/, 0xC0F26408u /*14 SHREK2 (bylo 19)*/, 0xC0F26808u /*18 hivR*/,
    0xC0F26508u /*15 devW*/, 0xC0F04A08u /*0A R*/,  0xC0F26C08u /*1C lcdR*/, 0xC0F04508u /*05 lcdW*/,
    0xC0F04008u /*00 W*/,    0xC0F26300u /*13 STAV (bylo 0B)*/ };
static uint32_t *epf_buf = 0;
static volatile uint32_t epf_state[2] = {0, 0};   /* 0 ceka, 1 hotovo (k zapisu), 2 zapsano */
static volatile uint32_t epf_n[2] = {0, 0}, epf_us[2] = {0, 0};
static void epf_capture(int k)
{
    uint32_t *b = epf_buf + (uint32_t)k * EPF_N * EPF_W;
    uint32_t t0 = (uint32_t)get_us_clock(), last = t0 - 100u, i = 0;
    while (i < EPF_N) {
        uint32_t t = (uint32_t)get_us_clock();
        if (t - last < 100u) continue;
        last = t;
        uint32_t *r = b + i * EPF_W;
        r[0] = t - t0;
        r[1] = (uint32_t)shamem_read(0xC0F06804u);
        for (int c = 0; c < 10; c++) r[2 + c] = *(volatile uint32_t *)epf_ch[c];
        i++;
    }
    epf_us[k] = (uint32_t)get_us_clock() - t0;
    epf_n[k] = i; epf_state[k] = 1;
}
static void epf_task(void *unused)
{
    (void)unused;
    uint32_t lv_since = 0;
    epf_buf = malloc(2u * EPF_N * EPF_W * 4u);
    if (!epf_buf) return;
    while (!prod_task_stop && (epf_state[0] == 0 || epf_state[1] == 0)) {
        uint32_t now = (uint32_t)get_ms_clock();
        int is13 = IS13V((uint32_t)shamem_read(0xC0F06804u));
        if (lv && lv_dispsize == 1 && !is13) { if (!lv_since) lv_since = now; } else lv_since = 0;
        if (epf_state[0] == 0 && lv_since && now - lv_since > 1000u) epf_capture(0);
        if (epf_state[1] == 0 && is13 && ctl_since_first && now - ctl_since_first > 4000u) epf_capture(1);   /* B1501: 4 s */
        msleep(100);
    }
}
static void epf_flush(void)
{
    for (int k = 0; k < 2; k++) {
        if (epf_state[k] != 1) continue;
        FILE *f = FIO_CreateFile(log_path(k ? "024_PROFB.bin" : "024_PROFA.bin"));
        if (!f) continue;
        uint32_t hdr[4] = { 0x31465045u /*EPF1*/, epf_n[k], epf_us[k], EPF_W };
        FIO_WriteFile(f, hdr, sizeof(hdr));
        FIO_WriteFile(f, epf_buf + (uint32_t)k * EPF_N * EPF_W, epf_n[k] * EPF_W * 4u);
        FIO_CloseFile(f);
        epf_state[k] = 2;
    }
}

/* B1488 — LEHKY POLL. B1486/B1487: shoot_task (prio 0x1a, v nem bezi tenhle poll)
 * zral 100–170 ms z 500 ms (20–34 % CPU) — dumpy, reporty a prepis cele casove
 * osy pri KAZDEM pruchodu. User: i asintes_orig s nactenym cam_dump mel min fps.
 * Hypoteza: poll zdrzi Canon task, ktery mezi snimky restartuje prepro cestu, a pri
 * prepro pres celou periodu (2390 r.) je rezerva ~3 ms ⇒ snimek vypadne.
 * LEAN_POLL: jen flush souboru jednou za 3 s, zadne dumpy/reporty. */
#define LEAN_POLL 1
/* B1505 — SKEN STINOVYCH REGISTRU (shamem) po blocich; nenulove hodnoty do souboru.
 * Ucel: najit registr, ktery v 1x3 drzi NATIVNI pocet radku (1317/1318/1280/1284…)
 * a nebyl prepocitan ⇒ SSLT/pyramida (SHREK) dostane mene dat a dokonci se az
 * s dalsim snimkem (B1504: +3,77 ms po Stopu, vzdy ř. 40 dalsiho snimku). */
static const uint32_t sham_blk[] = { 0xC0F04000u, 0xC0F05000u, 0xC0F06000u, 0xC0F07000u, 0xC0F08000u,
    0xC0F11000u, 0xC0F1A000u, 0xC0F26000u, 0xC0F2E000u, 0xC0F30000u, 0xC0F37000u, 0xC0F38000u,
    0xC0F39000u, 0xC0F3A000u, 0xC0F3B000u, 0xC0F42000u };
static void sham_scan(const char *name)
{
    FILE *f = FIO_CreateFile(log_path(name));
    if (!f) return;
    static char b[4096]; int n = 0;
    n += snprintf(b + n, sizeof(b) - n, "# B1505 shamem sken, 6804=%x lv_dispsize=%d armed=%d\n",
                  (unsigned)shamem_read(0xC0F06804u), (int)lv_dispsize, (int)pset_armed);
    for (uint32_t k = 0; k < sizeof(sham_blk) / sizeof(sham_blk[0]); k++) {
        for (uint32_t a = sham_blk[k]; a < sham_blk[k] + 0x1000u; a += 4u) {
            uint32_t v = (uint32_t)shamem_read(a);
            if (!v) continue;
            n += snprintf(b + n, sizeof(b) - n, "%08x %08x\n", (unsigned)a, (unsigned)v);
            if (n > (int)sizeof(b) - 64) { FIO_WriteFile(f, b, n); n = 0; }
        }
    }
    if (n) FIO_WriteFile(f, b, n);
    FIO_CloseFile(f);
}

/* B1512 — PROFIL BAREVNEHO SUMU PO RADCICH v obou bufferech developu (UYVY, 3808 B/r.).
 * Pro kazdy radek: prumer |dU|+|dV| mezi sousednimi pixely (vysokofrekvencni chroma) na 240 vzorcich.
 * Ucel: najit radky ruzovych pruhu a porovnat s radkem, kde develop predbiha capture (~800–920). */
/* B1514 — jednorazovy snimek LCD (display buffer, na ktery prave ukazuje ch 0x05 = posledni hotovy?) */
static void lcd_dump(const char *name)
{
    struct vram_info *v = get_yuv422_vram();
    if (!v || !v->vram) return;
    FILE *f = FIO_CreateFile(log_path(name));
    if (!f) return;
    FIO_WriteFile(f, (void *)v->vram, v->pitch * v->height);
    FIO_CloseFile(f);
}
static void chroma_prof(const char *name)
{
    FILE *f = FIO_CreateFile(log_path(name));
    if (!f) return;
    static char b[4096]; int n = 0;
    n += snprintf(b, sizeof(b), "# B1512 chroma profil: radek A_hf A_u A_v B_hf B_u B_v (DEV_V=%d)\n", (int)DEV_V);
    const uint32_t base[2] = { 0x4EE00000u, 0x54000000u };
    for (uint32_t r = 0; r < DEV_V; r++) {
        uint32_t hf[2], mu[2], mv[2];
        for (int k = 0; k < 2; k++) {
            volatile uint8_t *p = (volatile uint8_t *)(base[k] + r * 3808u);
            uint32_t acc = 0, su = 0, sv = 0;
            for (uint32_t x = 16; x < 16 + 240u * 4u * 3u; x += 12u) {   /* 240 vzorku pres sirku */
                int u0 = p[x], v0 = p[x + 2], u1 = p[x + 4], v1 = p[x + 6];
                acc += (uint32_t)((u0 > u1 ? u0 - u1 : u1 - u0) + (v0 > v1 ? v0 - v1 : v1 - v0));
                su += (uint32_t)u0; sv += (uint32_t)v0;
            }
            hf[k] = acc * 10u / 240u; mu[k] = su / 240u; mv[k] = sv / 240u;
        }
        n += snprintf(b + n, sizeof(b) - n, "%d %d %d %d %d %d %d\n", (int)r,
                      (int)hf[0], (int)mu[0], (int)mv[0], (int)hf[1], (int)mu[1], (int)mv[1]);
        if (n > (int)sizeof(b) - 80) { FIO_WriteFile(f, b, n); n = 0; }
    }
    if (n) FIO_WriteFile(f, b, n);
    FIO_CloseFile(f);
}

/* lvfix: zaznam konzole (040_CON) a RAW dump (041_*) z LVFIX3 odstraneny — jen v cam_dump */
static unsigned int cam_dump_poll(unsigned int ctx)
{
    if (lvfix_blocked) return 0;
    init_run_no();
    if (LEAN_POLL) {
        static uint32_t lp_last = 0;
        uint32_t lnow = (uint32_t)get_ms_clock();
        if (lnow - lp_last < 3000u) return 0;
        lp_last = lnow;
        if (tl_n) tl_flush();
        if (EPF_ON && epf_buf) epf_flush();
        if (CPU_ON && cpu_n) cpu_flush();
        if (ssl_n) ssl_report();
        hiv_report();
        if (DM_ARM && dm_n) write_dm();   /* B1496 */
        if (PNK_ON) pnk_flush();          /* B1516 */
        {   static int sh3 = 0, sh13 = 0;   /* B1505 */
            int is13 = IS13V((uint32_t)shamem_read(0xC0F06804u));
            if (!sh3 && lv && lv_dispsize == 1 && !is13 && lnow > 4000u) { sham_scan("026_SHAM3.txt"); sh3 = 1; }
            if (!sh13 && is13 && ctl_since_first && lnow - ctl_since_first > 7000u) { sham_scan("027_SHAM13.txt"); sh13 = 1; }
        }
        {   static int chp = 0;   /* B1512 */
            if (!chp && ctl_since_first && lnow - ctl_since_first > 8000u
                && IS13V((uint32_t)shamem_read(0xC0F06804u))) { lcd_dump("029_LCD.yuv"); chp = 1; }   /* B1514 */
        }
        {   static int edw = 0;   /* B1500: plny EDMAC vypis 1x v 1x3 (6 s po prepnuti) */
            if (!edw && ctl_since_first && lnow - ctl_since_first > 6000u
                && IS13V((uint32_t)shamem_read(0xC0F06804u))) { write_edmac_recon(); edw = 1; }
        }
        return 0;
    }
    lv_liveness_tick();          /* kazdy pruchod, ne jen pri zapisu radku */

    uint32_t now = (uint32_t)get_ms_clock();
    dg_tick(now);                /* B1300 — ctyri nezavisle zdroje */
    if (tl_n) tl_flush();        /* B1458: casovou osu zapisuje POLL */
    if (EPF_ON && epf_buf) epf_flush();   /* B1480 */
    if (CPU_ON && cpu_n) cpu_flush();     /* B1486 */
    if (ssl_n) ssl_report();     /* B1464 */
    hiv_pending = 0; hiv_report();   /* B1462: report KAZDY pruchod pollu — B1461 zustal z 1. s */

    /* R005 — 3x3 REFERENCE ve stejnem behu.
     * Doted se porovnavalo napric behy, coz je slaby dukaz. `001_B` se proto bere
     * jeste ve 3x3, s odstupem 3 s od startu LV, at se stihne ustalit (user:
     * „driv jsme delali delay, aby se stihla provest"). Test puvodu obrazu tim
     * dostane referenci z TEHOZ sezeni. */
    if (lv)
    {
        if (!lv_since) lv_since = now;
        /* R010 — ZADNE CEKANI. User: „je to celkem rychlovka, co to tam problikne."
         * Dve kola po sobe (1200 ms i 3000 ms) referenci minula. Bereme prvni
         * vzorek, kdy je LV zive a readout jeste 3x3. */
        /* B1304 — reference BEZPODMINECNE pri prvnim pollu v LV.
         * Puvodne to bylo hradlovane na `6804 == 0528011b` (3x3 readout), jenze
         * crop_rec prepne do 1x3 SAM behem prvni vteriny a poll bezi jen
         * 1x za ~4–5 s (zmereno B1301) ⇒ okno se temer vzdy MINE a `_B.yuv`
         * v behu chybi (overeno: 6 z 6 poslednich behu ho nema).
         * User to nemuze ovlivnit — prepnuti dela crop_rec, ne obsluha.
         *
         * A hlavne: metrika `y_base` z `analyze_run.sh` koreluje OBSAH SCENY,
         * takze reference z JINEHO behu je nepouzitelna (kamera se mezitim
         * natoci). Kotva musi byt ze **stejneho behu a stejne sceny**.
         * Proto se bere prvni vzorek bez ohledu na readout a `6804` se k nemu
         * zaznamena, at je pri vykladu videt, co to vlastne je. */
        /* B1305 — hradlo na `vram_lv.vram`: `write_dump()` se TISE vrati, kdyz
         * jeste neni inicializovane (v ~986 ms nebyva), a ja jsem `dump0_ms`
         * nastavoval PRED zapisem ⇒ neuspech se uz nikdy nezopakoval a soubor
         * chybel, prestoze log hlasil „ref v 986ms". Ted se priznak nastavi
         * az kdyz je kam zapsat, takze se to pri dalsim pollu zkusi znovu. */
        /* B1306 — priznak az po SKUTECNEM zapisu. B1305 hradloval na
         * `vram_lv.vram`, jenze ten byl stale ⇒ log hlasil „ref v 986ms",
         * `write_dump` se stejne tise vratil a `001_B.yuv` v behu chybel
         * (overeno v pt031121032: dumpy jsou 002 a 003, 001 zadny). */
        if (!dump0_ms) {
            uint32_t r = (uint32_t)shamem_read(0xC0F06804u);
            if (write_dump("001", "B")) { dump0_ms = now ? now : 1; dump0_r = r; }
        }
    }

    /* R057: predloha velikosti — okno se vypise PRED prvnim zapisem */
    if (E7_SET && lv && lv_dispsize == 1 &&
        IS13V((uint32_t)shamem_read(0xC0F06804u)))
    {
        if (e7_n == 0) {
            for (int k = 0; k < E7_WN; k++)
                e7_win[k] = (uint32_t)MEM(E7_WIN + 4u * (uint32_t)k);
            e7_a0 = (uint32_t)MEM(E7_A);
            e7_b0 = (uint32_t)MEM(E7_B);
            e7_t  = now ? now : 1;
        }
        if ((uint32_t)MEM(E7_A) == E7_NAT) { MEM(E7_A) = E7_TGT; if (e7_n) e7_rev++; }
        if ((uint32_t)MEM(E7_B) == E7_NAT) { MEM(E7_B) = E7_TGT; if (e7_n) e7_rev++; }
        e7_n++;
    }

    /* R055: sken JEDNOU, v nativnim stavu */
    if (!sc_done && lv && lv_dispsize == 1 &&
        IS13V((uint32_t)shamem_read(0xC0F06804u)))
        hd_scan();

    /* R060: precist cely deskriptor EDMAC#9 (stin i primy MMIO) — nikdy nebezel */
    if (lv && lv_dispsize == 1 && IS13V((uint32_t)shamem_read(0xC0F06804u)))
        capture_edmac();

    /* B1223: master tabulka ve 3x3 — HNED, okno je jen ~1,7 s */
    if (!mt_b && lv && shamem_read(0xC0F06804u) == 0x0528011Bu) {
        mt_dump("MT3x3.TXT");
        sel_dump("SEL3x3.TXT");           /* B1224: a rovnou i za ukazatelem */
        mt_b = 1; sel_b = 1;
    }
    /* B1442: sken C0F42xxx — prepisuje se cely, prvni po 12 s, pak co 3 s */
    if (f42_run && now > 12000u && (now - f42_dump_t) > 3000u) {
        f42_dump_t = now;
        f42_dump();
    }

    /* B1223: a v 1x3 po ustaleni */
    if (mt_b && !mt_n && lv && lv_dispsize == 1 &&
        IS13V((uint32_t)shamem_read(0xC0F06804u)) && lv_since && (now - lv_since) > 5000u) {
        mt_dump("MT1x3.TXT");
        sel_dump("SEL1x3.TXT");
        mt_n = 1; sel_n = 1;
    }

    /* B1222: nejdriv VYPIS okoli (na kartu), teprve pak substituce */
    if (lv && lv_dispsize == 1 && IS13V((uint32_t)shamem_read(0xC0F06804u)) &&
        lv_since && (now - lv_since) > 7000u) {
        ctx_dump();
        sub_apply();
    }

    /* B1226: sonda selektoru — az v 15 s, aby byla v logu oddelena od te2 */
    if (SEL_FORCE && lv && lv_dispsize == 1 &&
        IS13V((uint32_t)shamem_read(0xC0F06804u)) &&
        lv_since && (now - lv_since) > SEL_AT_MS) {
        uint32_t cur = (uint32_t)MEM(SEL_TE2 + 0x10u);
        if (!sf_n) {
            sf_nat = cur;
            sf_1155c_pre = (uint32_t)shamem_read(0xC0F1155Cu);
            sf_t = now ? now : 1;
        }
        if (cur != (uint32_t)SEL_TGT) {
            if (sf_n) sf_rev++;               /* vratilo se = nekdo prepisuje */
            MEM(SEL_TE2 + 0x10u) = (uint32_t)SEL_TGT;
            sf_n++;
        }
    }

    /* B1252: zapsat payload mapu, kdyz hook chytil neco noveho.
     * FIO se VOLA Z POLLU, nikdy z hooku. */
    /* B1252b: soubor se zapise VZDY — i kdyz hook nechytil nic. Bez toho
     * se v B1252 nedalo rozlisit „hook nesedl" od „funkce se nevolala". */
    /* B1270: soubor se prepisuje PRUBEZNE (kazdych 5 s), ne jen jednou v 6. s.
     * V B1269 se zapsal v 6 s a uz nikdy — takze citace `PLBUF` v nem byly
     * stare a nedalo se poznat, jestli se adresa vubec zapisuje. */
    {
        static uint32_t pl_last = 0;
        if (PL_ON && lv && (pl_new || !pl_done ||
                            (pl_last && (now - pl_last) > 5000u))) {
            pl_new = 0; pl_done++; pl_last = now ? now : 1; pl_write(); ssd_write();
        }
        if (!pl_last) pl_last = now ? now : 1;
    }

    /* B1271: zapis do `g_config+0x134` **z pollu ZRUSEN** — prohraval zavod
     * (9 zapisu / 8 navratu, [[project_B1270_gconfig_zapis_z_pollu_prohrava_2026_08_30]]).
     * Adresa se ted substituuje synchronne v `param_2` u
     * `SSDEV_StartSsDevelopPath` (viz `pl_bufsub`). */

    /* B1295 — pozdni zapis registru, ktere Canon neprepisuje */
    if (PVS_LATE_ON && !pvs_late_done && lv
        && lv1x3_since && now - lv1x3_since >= PVS_SET_AFTER_1X3
        && IS13V((uint32_t)shamem_read(0xC0F06804u))) {
        pvs_stair_run();
        /* B1318: PAYLOAD.TXT se prepisuje az pri dalsim pollu (~5 s). V B1317 beh
         * do te doby skoncil a `STAIR` zustalo prazdne, i kdyz zapis probehl.
         * ⇒ zapsat hned. */
        pl_write(); ssd_write();
        pvs_slow_watch();      /* B1320: jeste ~24 s sledovat pomalou smrt */
        /* B1315 — zmerit, ZA JAK DLOUHO po zapisu obraz umre. V B1314 byl
         * jediny vzorek az za 7 s (poll bezi ~5 s), takze „zamrzlo po zapisu"
         * neslo casove ohranicit. Ted 6 vzorku po ~800 ms. */
        for (int q = 0; q < 6; q++) dgs_probe((uint32_t)get_ms_clock());
    }

    /* B1296 — omezeny re-assert kompozitoru (MERENI, tvrdy strop) */
    /* ══ B1314 — A/B UVNITR JEDNOHO BEHU ═════════════════════════════════════
     * Ted, kdyz je obraz zivy (PL hooky pryc, B1312/B1313), ma poprve smysl merit
     * ucinek sady na obraze. Jenze mereni koreluje SCENU, takze porovnavat dva
     * behy nejde ([[feedback_metrika_ktera_koreluje_scenu]]). ⇒ oba vzorky se
     * poridi v JEDNOM behu, v 1x3, na teze scene:
     *     +4 s   dump 002 „T" — PRED pozdnim zapisem a RA
     *     +10 s  pozdni zapis (14 registru) + RA (kompozitor)
     *     +18 s  dump 003 „N" — PO nich
     * ⚠️ Override 4 registru `C0F38xxx` strili uz pri prechodu do 1x3 (~2 s),
     * tedy je aktivni v OBOU dumpech ⇒ tohle A/B izoluje **14 z 18** registru
     * (rodiny `C0F3A`/`C0F3B` vcetne kompozitoru), ne celou sadu. */
    if (PVS_RA_ON && pvs_ra_try < PVS_RA_MAX && lv
        && lv1x3_since && now - lv1x3_since >= PVS_SET_AFTER_1X3
        && IS13V((uint32_t)shamem_read(0xC0F06804u))) {
        pvs_ra_step(); dg_event(1);
    }

    /* B1290 — pasivni sonda rodin nahledu, jednou, v ustalenem 1x3 */
    if (PVW_ON && !pvw_done && lv && now > PVW_DELAY
        && IS13V((uint32_t)shamem_read(0xC0F06804u))) {
        pvw_done = 1;
        pvw_dump();
    }

    /* B1276: sledovat `g_config+0x144` prubezne — kdyz se tam nase cislo
     * nikdy neobjevi, payload tu vetev neridi a hleda se zdroj jinde. */
    if (lv) {
        /* B1286 — videlo EEKO nas pomer? (tabulka + jeho vlastni vypocet) */
        pve_n = (uint32_t)MEM(PVE_TAB_N);
        pve_d = (uint32_t)MEM(PVE_TAB_D);
        pve_h = (uint32_t)MEM(PVE_OUTH);
        pve_v = (uint32_t)MEM(PVE_OUTV);
        if (pve_v < pve_vmin) pve_vmin = pve_v;
        if (pve_v > pve_vmax) pve_vmax = pve_v;
        if (pve_h < pve_hmin) pve_hmin = pve_h;
        if (pve_h > pve_hmax) pve_hmax = pve_h;
        /* B1357 (c) — zije oblast case 0x7 (0x4F2A2000)? jen CTENI, 2x s odstupem */
        /* ══ B1399 — PROBE PRODUKCE: 5 pasem × 8 vzorku ═════════════════════
         * Nahrazuje B1372 (3 pasma × 4). Opravuje dve chyby B1372:
         *   1. pasmo C bylo MIMO buffer (AUDIT_FAKTU_2026_09_09)
         *   2. chybela 3x3 reference
         * Ted je buffer 0x900000, vsech 5 pasem uvnitr, a ZADNE aktivni
         * zapisy nebezi ⇒ cokoli se meni, meni to develop NATIVNE.
         * Kazdy vzorek tagovan modem (3x3 vs 1x3) a timestampem. */
        /* B1400 — PROBE PRESUNUT NA VLASTNI TASK (prod_probe_task).
         * B1399 mel tenhle sampler tady v ~4 s CBR_SHOOT pollu a nasbiral 0
         * vzorku (pad v 6 s, nez poll dosel k sampleru). Task vzorkuje po 150 ms
         * z PROD_BASE = 0x4EE00000 (skutecny develop buffer, ne mrtvy VBR cil). */
        if (VBUF_ON && vb7_n < 4) {
            uint32_t h = 0;
            /* B1363 — hashovat NAS VLASTNI buffer: pise do nej vubec nekdo?
             * B1362: alokace vysla (`srm`, 39 MB, cile 4801000/5081000/5901000),
             * substituce dosedla (642/637/640), **a `# PLBUF gcfg=5901000`
             * dokazuje, ze se nase adresa PROPAGOVALA az do `g_config`**
             * ⇒ neni pravda, ze si nekdo drzi starou adresu. Presto je LCD
             * buffer konstantni smeti (`# DGS ZAMRZLO`, hash `1d4ac300`/`d7560000`).
             * Zbyvaji dve moznosti a tenhle hash je rozlisi:
             *   obsah se MENI  ⇒ data tam chodi, ale konzument je necte spravne
             *                    (cache/alias — SRM vraci `raw=44800064`, my
             *                     strhavame bit 0x40000000 a davame `04801000`)
             *   obsah je MRTVY ⇒ do te oblasti DMA vubec nepise (jina pametova
             *                    oblast nez Canonovych 0x4Exxxxxx = nedosazitelna) */
            uint32_t vbase = PROD_BASE;   /* B1400: skutecny develop buffer, ne VBR cil */
            for (int i = 0; i < 32; i++) h = (h << 1) ^ MEM(vbase + (uint32_t)i * 0x20000u);
            if (!vb7_n) vb7_h1 = h; else vb7_h2 = h;
            vb7_n++;
        }
        /* ══ B1387 — KOHERENCE BUFFERŮ: kdo PÍŠE a kdo ČTE ═══════════════════
         * B1386: `off1b` drží (`n18=1`), efekt je geometricky správný, ale jen
         * jako poloprůhledný overlay flappující ~1 ms, a `n08 = 2` i nativně
         * ⇒ čtenář střídá DVA buffery. Otázka: střídá je **v souladu se
         * zapisovatelem**, nebo čte i buffer, který develop neplní?
         * Zapisovatel = `C0F04A08` (ch 0x0A), čtenář = `C0F26508` (ch 0x13).
         * Známo: develop píše na `0x0EDFF120 = 0x0EE00000 − 3808`, čtenář byl
         * viděn na `0x0EE00000` i `0x14000000`.
         * ⚠️ `26508` píše EEKO přímo (`lr = 0x01E15571`), NE přes engio
         *    ⇒ nejde ho substituovat našimi hooky; proto se nejdřív MĚŘÍ.
         * Čistě pasivní: 96 vzorků po 8 ms (~768 ms) obou registrů naráz. */
        if (KOH_ON && !koh_done && IS13V((uint32_t)shamem_read(0xC0F06804u))
            && lv1x3_since && (now - lv1x3_since) >= 6000u) {
            uint32_t wv[4] = {0,0,0,0}, rv[4] = {0,0,0,0};
            uint32_t wc = 0, rc = 0;
            for (int q = 0; q < 96; q++) {
                uint32_t w = (uint32_t)shamem_read(0xC0F04A08u);
                uint32_t r = (uint32_t)shamem_read(0xC0F26508u);
                int f = 0; for (uint32_t z = 0; z < wc; z++) if (wv[z] == w) f = 1;
                if (!f && wc < 4u) wv[wc++] = w;
                f = 0; for (uint32_t z = 0; z < rc; z++) if (rv[z] == r) f = 1;
                if (!f && rc < 4u) rv[rc++] = r;
                if (q < 24) { koh_w[q] = w; koh_r[q] = r; }
                msleep(8);
            }
            koh_nw = wc; koh_nr = rc;
            for (int z = 0; z < 4; z++) { koh_wv[z] = wv[z]; koh_rv[z] = rv[z]; }
            koh_done = 1; koh_t = now;
        }
        /* B1385 — schodiště off1b + těsná smyčka po každém stupni */
        if (O1S_ON && o1s_i < 4u && IS13V((uint32_t)shamem_read(0xC0F06804u))
            && lv1x3_since && (now - lv1x3_since) >= 3000u) {
            uint32_t k = o1s_i;
            /* B1392 — stupne 2 a 3 cekaji na svuj CAS po zapisu (+2 s, +8 s).
             * Bez toho by se odebraly hned za sebou a casova rada by nevznikla. */
            if (k >= 2u) {
                /* Minimalni odstup; poll sam bezi ~8,9 s (z casu dumpu B1391),
                 * takze skutecny odstup bude vetsi — presny cas je v `o1s_ms[]`.
                 * Kadence pollu se ZAMERNE nemeni: prave v ni LV v B1384/86/91 zilo. */
                if (!o1s_wr_ms) goto o1s_hotovo;
                uint32_t need = (k == 2u) ? 2000u : 8000u;
                if (now - o1s_wr_ms < need) goto o1s_hotovo;
            }
            /* B1390 — stupeň 0 se NEZAPISUJE VŮBEC: v B1389 jsem do něj dal
             * „reset" seznam (`g0`), takže i referenční dump byl pořízen PO zápisu
             * do `C0F26510` — a všechny čtyři dumpy pak vyšly stejné (`r≈0,97`),
             * včetně `off1b`, který v B1386 účinek MĚL. Reference musí být
             * skutečně nedotčená, jinak se rozdíl nemá proti čemu měřit. */
            if (k == 1u) {
                o1s_pre    = (uint32_t)shamem_read(0xC0F26518u);
                o1s_pre10  = (uint32_t)shamem_read(0xC0F26510u);
                engio_write(grp[k]);
                o1s_post   = (uint32_t)shamem_read(0xC0F26518u);
                o1s_post10 = (uint32_t)shamem_read(0xC0F26510u);
                o1s_wr_ms = now;
            }
            { char nb[48]; snprintf(nb, sizeof(nb), "S%d: %s", (int)k,
                  k==0 ? "reference (nic)" : k==1 ? "KOHER. PAR yb+off1b" : k==2 ? "pozdeji B" : "pozdeji C");
              NotifyBox(4000, nb); }
            /* B1392 — DUMP JDE PRVNI (u stupne 1 presne +0,4 s po zapisu),
             * tesna smycka az za nim; v B1391 bezela pred dumpem a posouvala
             * okamzik snimku o dalsich ~512 ms. */
            {
                static const char *dn[4] = { "010", "011", "012", "013" };
                static const char *dt[4] = { "S0",  "A04", "B",   "C"   };
                if (k == 1u) msleep(400);    /* at se projevi novy krok */
                write_dump(dn[k], dt[k]);
            }
            /* tesna smycka: 64 vzorku po 8 ms = ~512 ms */
            uint32_t s8[4] = {0,0,0,0}, s18[4] = {0,0,0,0};
            uint32_t c8 = 0, c18 = 0;
            for (int q = 0; q < 64; q++) {
                uint32_t v8 = (uint32_t)shamem_read(0xC0F26508u);
                uint32_t v18 = (uint32_t)shamem_read(O1S_REG);
                int f = 0; for (uint32_t z = 0; z < c8; z++) if (s8[z] == v8) f = 1;
                if (!f && c8 < 4u) s8[c8++] = v8;
                f = 0; for (uint32_t z = 0; z < c18; z++) if (s18[z] == v18) f = 1;
                if (!f && c18 < 4u) s18[c18++] = v18;
                msleep(8);
            }
            o1s_n8[k] = c8; o1s_n18[k] = c18;
            o1s_f8[k] = s8[0]; o1s_f18[k] = s18[0];
            o1s_ms[k] = now;
            o1s_i++;
        }
        o1s_hotovo: ;
        /* B1384 — jednorázový zápis off1b, až se cesta ustálí */
        if (OFF1B_ON && !o1b_n && IS13V((uint32_t)shamem_read(0xC0F06804u))
            && lv1x3_since && (now - lv1x3_since) >= 3000u) {
            o1b_pre = (uint32_t)shamem_read(0xC0F26518u);
            engio_write(o1b_list);
            o1b_post = (uint32_t)shamem_read(0xC0F26518u);
            o1b_t = now; o1b_n++;
        }
        epx_apply();          /* B1342 — jednou, jakmile bezi poll */
        b4ra_step();          /* B1350 — udrzet 11394 proti prepisovaci */
        /* ══ B1398 — `hdsz` AZ PO PRESTAVBE CESTY ═══════════════════════════
         * Spoust = **podpis nativniho 1x3 tvaru** `0x04FA0EE0`. Dokud tam je
         * x5 tvar (`0x03000900`) nebo cokoli jineho, NEPISEME. Tentyz vzor
         * jako `BIN_ON` v B1356 (hradlo na podpisu nativni hodnoty).
         * Kdyz nam Canon hodnotu vrati na nativ, hradlo sepne znovu = re-assert. */
        if (HDSZ_ON && hdsz_try < HDSZ_MAX
            && IS13V((uint32_t)shamem_read(0xC0F06804u))) {
            uint32_t cur = (uint32_t)shamem_read(HDSZ_REG);
            if (cur == HDSZ_NAT) {
                if (!hdsz_buffer_ready()) {
                    hdsz_gate++;            /* buffer jeste neni velky => NEPSAT */
                } else {
                    if (hdsz_set) hdsz_rev++;      /* vratilo se po nasem zapisu */
                    /* snimek deskriptoru + te2 selektoru TESNE PRED zapisem */
                    if (!adsc_n) {
                        for (int k = 0; k < ADSC_N; k++)
                            adsc_pre[k] = (uint32_t)shamem_read(adsc_reg[k]);
                    }
                    if (tsel_n < TSEL_N) {
                        tsel_i1[tsel_n] = (uint32_t)MEM(SEL_TE2 + 0x10u);
                        tsel_i2[tsel_n] = (uint32_t)MEM(SEL_TE2 + 0x14u);
                        tsel_ms[tsel_n] = (uint32_t)now; tsel_n++;
                    }
                    hdsz_pre = cur;
                    engio_write(hdsz_list);
                    hdsz_post = (uint32_t)shamem_read(HDSZ_REG);
                    if (hdsz_post == HDSZ_VAL) hdsz_land++;
                    hdsz_try++; hdsz_set++;
                    hdsz_t = (uint32_t)now;
                    /* a TESNE PO zapisu */
                    if (!adsc_n) {
                        for (int k = 0; k < ADSC_N; k++)
                            adsc_post[k] = (uint32_t)shamem_read(adsc_reg[k]);
                        adsc_n = 1;
                    }
                    if (tsel_n < TSEL_N) {
                        tsel_i1[tsel_n] = (uint32_t)MEM(SEL_TE2 + 0x10u);
                        tsel_i2[tsel_n] = (uint32_t)MEM(SEL_TE2 + 0x14u);
                        tsel_ms[tsel_n] = (uint32_t)now; tsel_n++;
                    }
                }
            }
        }
        /* B1398 — te2 selektor dal v case, at je videt vyvoj po zapisu */
        if (hdsz_set && tsel_n >= 2u && tsel_n < TSEL_N
            && (uint32_t)now - hdsz_t >= 300u * (tsel_n - 1u)) {
            tsel_i1[tsel_n] = (uint32_t)MEM(SEL_TE2 + 0x10u);
            tsel_i2[tsel_n] = (uint32_t)MEM(SEL_TE2 + 0x14u);
            tsel_ms[tsel_n] = (uint32_t)now; tsel_n++;
        }
        ert_apply();          /* B1344 — pomer do radku 1 */
        pve_r394 = (uint32_t)shamem_read(R_11394);
        pve_ra0c = (uint32_t)shamem_read(R_1A00C);
        pve_r55c = (uint32_t)shamem_read(R_1155C);
        if (pvtl_n < PVTL_N) {
            pvtl_t[pvtl_n] = (uint16_t)(now / 100);      /* desetiny sekundy */
            pvtl_a[pvtl_n] = pve_ra0c;
            pvtl_q[pvtl_n] = pve_r394;
            pvtl_c[pvtl_n] = pve_r55c;          /* B1352 */
            {   uint32_t rc = dg_rot_n ? dg_rot_chg[(dg_rot_n - 1u) % DG_RING] : 0u;
                pvtl_r[pvtl_n] = (uint8_t)(rc > 255u ? 255u : rc);
                /* B1331 — bez tohohle nejde poznat, jestli `rot` patri 3x3 nebo 1x3 */
                pvtl_m[pvtl_n] = (uint8_t)(IS13V((uint32_t)shamem_read(0xC0F06804u)));   }
            pvtl_n++;
        }
        /* B1327 — SELF-GATED: piseme az kdyz EEKO uz spocital (1A00C != nativ
         * a != x5) a 11394 za nim zaostava. Zadne slepe strileni. */
        /* 🐛 B1330 — OPRAVA HRADLA. V B1327 melo hradlo smysl („1A00C je jeste
         * nativni ⇒ EEKO nepocital"), jenze v B1329 je **nativ 1904x1274 PRAVE
         * ten spravny vysledek** (`H_in=1280` ⇒ `outH=1904`) ⇒ podminka
         * `pve_ra0c != 0x04F9076F` PVQ umlcela (`try=0`) a `C0F11394` zustal
         * na x5 `1152x768` = jedina vec, ktera v B1329 nesedela.
         * Nove: srovnavej kdykoli se `11394` lisi od `1A00C`, v 1x3, a `1A00C`
         * neni x5 (na x5 se rovnat nechceme) ani nula. */
        if (PVQ_ON && pvq_try < PVQ_MAX
            && IS13V((uint32_t)shamem_read(0xC0F06804u))
            && pve_ra0c != 0x02FF047Fu
            && pve_ra0c != 0u) {
            uint32_t want = PVQ_VAL ? (uint32_t)PVQ_VAL : pve_ra0c;
            if (pve_r394 != want) {
                if (!pvq_try) { pvq_src = pve_ra0c; pvq_pre = pve_r394; pvq_t = (uint32_t)now; }
                else          { pvq_rev++; }          /* uz jsme psali a vratilo se */
                pvq_list[1] = want;
                engio_write(pvq_list);
                pvq_post = (uint32_t)shamem_read(R_11394);
                if (pvq_post == want) pvq_land++;
                pvq_try++;
            }
        }
    }
    if (lv) {
        uint32_t g = (uint32_t)MEM(GC_V);
        gc_now = g;
        if (g < gc_min) gc_min = g;
        if (g > gc_max) gc_max = g;
        if (g == (uint32_t)PL_TGT) gc_hit++;
    }

    /* B1250: LOTUS — pasivni per-mode snimek stage deskriptoru `hdsz`.
     * Jen cteni, bez hradla na rezim: sam si vybere slot (3x3 / 1x3 / x5 / x10). */
    lot_snap(now, lv_since);

    /* B1221: mapa nativnich hodnot — jednou, v ustalenem 1x3 */
    if (NV_ON && lv && lv_dispsize == 1 &&
        IS13V((uint32_t)shamem_read(0xC0F06804u)) && lv_since && (now - lv_since) > 6000u)
        nv_scan();

    /* R062: diferencni mapa 3x3 -> 1x3. Bezi cely beh, sam se posouva fazemi. */
    if (lv) {
        uint32_t r68 = (uint32_t)shamem_read(0xC0F06804u);
        df_step(now, r68 == 0x0528011Bu, (IS13V(r68) && lv_dispsize == 1));
    }

    /* R058: nejdriv prodlouzit periodu, at se pipeline ustali na nove rychlosti,
     * a teprve pak geometrie */
    if (FPSX && lv && lv_dispsize == 1 &&
        IS13V((uint32_t)shamem_read(0xC0F06804u)))
    {
        if (fx_n == 0) {
            fx_nat = (uint32_t)shamem_read(TMR_B);
            fx_tgt = fx_nat * (uint32_t)FPS_MUL;
            fx_t   = now ? now : 1;
        }
        /* R059: z pollu se UZ NEPISE — prohravalo to. Jen merime. */
        if (fx_tgt && (uint32_t)shamem_read(TMR_B) != fx_tgt) fx_rev++;
        fx_n++;
    }

    /* R044: prepsat vsech pet te2 radku + deklaracni strana; PRED bouncem */
    if (TE2SET && lv && lv_dispsize == 1 &&
        IS13V((uint32_t)shamem_read(0xC0F06804u)))
    {
        if (te2_n == 0) {
            for (int k = 0; k < 8; k++)
                te2_oct0[k] = (uint32_t)shamem_read(0xC0F11548u + 4u * (uint32_t)k);
            for (int r = 0; r < 5; r++) {
                uint32_t b = TE2_BASE + (uint32_t)(TE2_LO + r) * TE2_STEP;
                te2_nat[r][0] = (uint32_t)MEM(b + 0x08u);
                te2_nat[r][1] = (uint32_t)MEM(b + 0x0Cu);
                te2_nat[r][2] = (uint32_t)MEM(b + 0x18u);
                te2_nat[r][3] = (uint32_t)MEM(b + 0x1Cu);
            }
            te2_t = now ? now : 1;
            /* R049: alokace se presunula do cam_dump_init() — viz hd_probe() */
        }
        /* ═══ B1226 — te2 substituce ridena ZIVYM selektorem ═══════════════
         * B1225 zmeril, ze radek si EEKO pocita jako
         *     TE2_BASE + i1*0x488 + i2*0xE8,  i1/i2 ze structu 0x01E8053C
         * a v LV X1 je **i1=1, i2=4** ⇒ aktivni radek je `0x01E4CD54`.
         * ⇒ [[project_B1225_selektor_je_zivy_2026_08_30]]
         *
         * Skupina se proto uz NEBERE z konstanty (`TE2_LO = 5`), ale ze zivého
         * `i1`. V X1 vyjde tataz adresa (`TE2 + 1*0x488 = 0x01E4C9B4`), takze
         * proti R044 se nic nemeni — ale kdyby se `i1` zmenil (zoom, bounce),
         * psali bychom do skupiny, ktera se opravdu cte, misto do slepe.
         *
         * ⚠️ Pise se VSECH PET radku skupiny, protoze aktivni je i2=4 a ten ma
         * `+0x04`/`+0x0C` VYNULOVANE — vzor podle `+0x0C` by ho minul (presne
         * tim padlo `SUB_E8` v B1221–B1224). Sada je R044: `V_in=2340` **a**
         * pomer `64/117` (2340*64/117 = 1280 presne); `+0x0C` se NESAHA.
         * ⇒ [[feedback_deadend_incomplete_set_lens]] */
        uint32_t g   = (uint32_t)MEM(SEL_TE2 + 0x10u);
        uint32_t act = (uint32_t)MEM(SEL_TE2 + 0x14u);
        if (g > 7u) g = 1u;                       /* pojistka proti nesmyslu */
        te2_g = g; te2_act = act;
        uint32_t bad = 0;
        for (int r = 0; r < 5; r++) {
            uint32_t b = TE2_BASE + g * 0x488u + (uint32_t)r * TE2_STEP;
            if ((uint32_t)r == act) te2_hit_act = 1;   /* trefili jsme cteny radek? */
            /* ═══ B1227 — VYPLNIT VYNULOVANA VYSTUPNI POLE ═════════════════
             * User 2026-08-30 po B1226: „stale chybi vice vstupnich radku,
             * stale je ve spodni casti rozsypany buffer."
             * Log mu dal za pravdu: `1155C -> 2339` a osmice se prepla do
             * zmensovani, ale **`C0F11394` zustal `4F9076F` (1274) cely beh**
             * ⇒ develop porad vypousti jen 1274 skutecnych radku, spodnich
             * ~46 % je nedotceny buffer.
             *
             * Hypoteza: aktivni radek `i2=4` ma `+0x04` (H_out) a `+0x0C`
             * (V_out) **VYNULOVANE** (`1904 0 1274 0 ...`), takze vystupni
             * velikost nema pipeline z ceho dopocitat — a rucne nasazeny
             * `11394` je pak nekoherentni a obraz stoji (R045/R046).
             * ⇒ Vyplnit radek CELY a `11394` NESAHAT; at si ho dopocita sama.
             *   Presne uzivateluv postup: „dosazovat a nechat dopocitat".
             * ⚠️ Nula tam muze byt zamerny sentinel (konec seznamu / „jako
             * predchozi") — proto vlastni priznak, at je nalez pripsatelny. */
            if (!TE2_ROWS) continue;              /* varianta B: radky se nepisou */
            if (TE2_FILLOUT) {
                if ((uint32_t)MEM(b + 0x04u) == 0u) { MEM(b + 0x04u) = 1920u; bad++; }
                if ((uint32_t)MEM(b + 0x0Cu) == 0u) { MEM(b + 0x0Cu) = 1280u; bad++; }
            }
            if ((uint32_t)MEM(b + 0x08u) != V_TGT)     { MEM(b + 0x08u) = V_TGT;     bad++; }
            if ((uint32_t)MEM(b + 0x18u) != V_TGT_NUM) { MEM(b + 0x18u) = V_TGT_NUM; bad++; }
            if ((uint32_t)MEM(b + 0x1Cu) != V_TGT_DEN) { MEM(b + 0x1Cu) = V_TGT_DEN; bad++; }
            te2_now[r][0] = (uint32_t)MEM(b + 0x08u);
            te2_now[r][1] = (uint32_t)MEM(b + 0x0Cu);
            te2_now[r][2] = (uint32_t)MEM(b + 0x18u);
            te2_now[r][3] = (uint32_t)MEM(b + 0x1Cu);
        }
        if (te2_n == 0) {
            if (DEKL_ON) {
                engio_write(t4_edmac);        /* redirect NEJDRIV */
                engio_write(t4_prod);         /* producent + develop-OUT SIZE */
            }
        } else {
            if (bad) te2_rev += bad;
            /* R045: DRZET deklaracni stranu, aby producent a resizer mluvily
             * o teze vysce. Prepisuje se jen kdyz se opravdu lisi. */
            uint32_t d = 0;
            if ((uint32_t)shamem_read(0xC0F26810u) != 0x09230010u) d++;
            if ((uint32_t)shamem_read(0xC0F08184u) != 0x00000923u + RECOVER) d++;
            if ((uint32_t)shamem_read(0xC0F38024u) != 0x09230207u) d++;
            if (DEKL_ON && d) { engio_write(t4_edmac); engio_write(t4_prod); t4_rev += d; }

            /* R046: SIZE az po prodleve — a od te chvile se drzi */
            if (te2_t && (now - te2_t) > SIZE_DELAY) {
                if (!sz_on) {
                    sz_chg0  = lv_chg;
                    sz_hd0[0] = (uint32_t)shamem_read(0xC0F04A08u);
                    sz_hd0[1] = (uint32_t)shamem_read(0xC0F04A10u);
                    for (int k = 0; k < 12; k++)
                        hd_ch0[k] = (uint32_t)shamem_read(0xC0F04A00u + 4u * (uint32_t)k);
                    sz_t = now ? now : 1;
                    /* R052: `hd_list` se z pollu UZ NEPISE — dela to SetEDmac hook */
                    engio_write(t4_size);
                    sz_on = 1;
                } else {
                    /* R052: adresu ani velikost z pollu nedrzime — jen merime */
                    if (hd_addr && (uint32_t)shamem_read(0xC0F04A08u) != hd_addr) hd_rev_a++;
                    if (hd_addr && (uint32_t)shamem_read(0xC0F04A10u) != hd_size) hd_rev_s++;
                    if ((uint32_t)shamem_read(0xC0F11394u) != V_TGT_REG ||
                        (uint32_t)shamem_read(0xC0F1A00Cu) != V_TGT_REG) {
                        engio_write(t4_size); sz_rev++;
                    }
                }
                for (int k = 0; k < 12; k++)
                    hd_ch1[k] = (uint32_t)shamem_read(0xC0F04A00u + 4u * (uint32_t)k);
                sz_hd1[0] = (uint32_t)shamem_read(0xC0F04A08u);
                sz_hd1[1] = (uint32_t)shamem_read(0xC0F04A10u);
            }
        }
        t4_after[0] = (uint32_t)shamem_read(0xC0F26808u);
        t4_after[1] = (uint32_t)shamem_read(0xC0F26810u);
        t4_after[2] = (uint32_t)shamem_read(0xC0F08184u);
        t4_after[3] = (uint32_t)shamem_read(0xC0F38024u);
        t4_after[4] = (uint32_t)shamem_read(0xC0F11394u);
        te2_n++;
        if (bnc_done)
            for (int k = 0; k < 8; k++)
                te2_oct1[k] = (uint32_t)shamem_read(0xC0F11548u + 4u * (uint32_t)k);
    }

    /* R043: prepnout vyber konfigurace EEKO — MUSI byt pred bouncem */
    if (GSEL && lv && lv_dispsize == 1 &&
        IS13V((uint32_t)shamem_read(0xC0F06804u)))
    {
        if (gsel_n == 0) {
            gsel_nat = (uint32_t)MEM(GC_BASE);
            gsel_t   = now ? now : 1;
            for (int k = 0; k < 8; k++)
                gsel_oct0[k] = (uint32_t)shamem_read(0xC0F11548u + 4u * (uint32_t)k);
            MEM(GC_BASE) = (uint32_t)GSEL;
            gsel_n = 1;
        } else if ((uint32_t)MEM(GC_BASE) != (uint32_t)GSEL) {
            MEM(GC_BASE) = (uint32_t)GSEL;      /* Canon ho vraci? spocitej to */
            gsel_rev++;
        }
        gsel_after = (uint32_t)MEM(GC_BASE);
        if (bnc_done)                            /* stav osmice PO bounci */
            for (int k = 0; k < 8; k++)
                gsel_oct1[k] = (uint32_t)shamem_read(0xC0F11548u + 4u * (uint32_t)k);
    }

    /* R040: JEDINA PAKA TOHOHLE KOLA — bounce, ktery ma prestavet LV cestu.
     * Snimame stav osmice PRED a PO, a kolik zasahu generatoru pribylo. */
    if (bnc_run && !bnc_done && lv && lv_dispsize == 1 &&
        IS13V((uint32_t)shamem_read(0xC0F06804u)) &&
        lv_since && (now - lv_since) > BOUNCE_DELAY)
    {
        int z;
        bnc_req++;
        bnc_ds0  = (int)lv_dispsize;
        bnc_gen0 = gen_hits;
        for (int k = 0; k < 8; k++)
            bnc_before[k] = (uint32_t)shamem_read(0xC0F11548u + 4u * (uint32_t)k);
        gui_uilock(UILOCK_EVERYTHING);
        z = 5; prop_request_change_wait(PROP_LV_DISPSIZE, &z, 4, 1000);
        z = 1; prop_request_change_wait(PROP_LV_DISPSIZE, &z, 4, 1000);
        gui_uilock(UILOCK_NONE);
        bnc_ds1  = (int)lv_dispsize;
        bnc_gen1 = gen_hits;
        for (int k = 0; k < 8; k++)
            bnc_after[k] = (uint32_t)shamem_read(0xC0F11548u + 4u * (uint32_t)k);
        bnc_done = now ? now : 1;
    }

    /* R041: JEDINA PAKA — az bounce dobehne a cesta se ustali */
    if (CFG_CALL && bnc_done && cfg_state == 0 && lv && lv_dispsize == 1 &&
        IS13V((uint32_t)shamem_read(0xC0F06804u)) && (now - bnc_done) > 2000)
    {
        for (int k = 0; k < 20; k++) cfg_before[k] = (uint32_t)MEM(CFG_STRUCT + 4u * (uint32_t)k);
        for (int k = 0; k < 8;  k++) cfg_ctrl[k]   = (uint32_t)MEM(CFG_CTRL   + 4u * (uint32_t)k);
        cfg_t = now ? now : 1;
        if (cfg_before[12] == 640u && cfg_before[13] == 637u) {
            for (int k = 0; k < 20; k++) cfg_copy[k] = cfg_before[k];
            cfg_copy[12] = (uint32_t)CFG_V_OUT;
            cfg_copy[13] = (uint32_t)CFG_V_IN;
            cfg_state = 2;
            write_row();                 /* log PRED volanim — prezije i hard hang */
            ((void (*)(uint32_t *))CFG_FUN)(cfg_copy);
            cfg_state = 3;
            for (int k = 0; k < 8; k++)
                cfg_oct[k] = (uint32_t)shamem_read(0xC0F11548u + 4u * (uint32_t)k);
        } else {
            cfg_state = 1;               /* struktura nepopisuje nahled ⇒ NEVOLAT */
        }
    }

    /* R035: plna sada po krocich, gated na zive 1x3 X1 */
    if (FULL_SET && lv && lv_dispsize == 1 &&
        IS13V((uint32_t)shamem_read(0xC0F06804u)))
    {
        if (fs_step == 0) {                       /* 1 — EDMAC#24 NEJDRIV */
            engio_write(fs_edmac); fs_t[0] = now ? now : 1;
            fs_after_e[0] = (uint32_t)shamem_read(0xC0F26808u);
            fs_after_e[1] = (uint32_t)shamem_read(0xC0F26810u);
            fs_step = 1;
        } else if (fs_step == 1) {                /* 2 — producent */
            engio_write(fs_prod); fs_t[1] = now ? now : 1;
            fs_after_p[0] = (uint32_t)shamem_read(0xC0F08184u);
            fs_after_p[1] = (uint32_t)shamem_read(0xC0F38024u);
            fs_after_p[2] = (uint32_t)shamem_read(0xC0F11394u);
            fs_step = 2;
        } else if (fs_step == 2) {                /* 3 — g_config ctverice */
            for (int k = 0; k < 4; k++) MEM(GC_BASE + gc_off[k]) = 1300;
            /* R039: g_config[1] = 0 — HRADLO resize vetve. Ve vsech bezich R033-R038
             * bylo g1=1 a memory rika, ze pri 1 resize vetev NEBEZI
             * ([[reference_who_writes_11548_in_X1_2026_08_25]]); MILNIK 5 mel g1=0
             * a pomer tam dosedl. Vyska zustava 1300 jako v R038, aby JEDINA
             * zmena proti nemu byl tenhle zapis. */
            MEM(GC_BASE + 0x04u) = 0;
            g1_after = (uint32_t)MEM(GC_BASE + 0x04u);
            gc_wr++; fs_t[2] = now ? now : 1;
            for (int k = 0; k < 4; k++) fs_after_g[k] = (uint32_t)MEM(GC_BASE + gc_off[k]);
            fs_step = 3;
        } else {                                  /* 4 — reassert g_config + hlidat SIZE */
            for (int k = 0; k < 4; k++)
                if (MEM(GC_BASE + gc_off[k]) != 1300) {
                    MEM(GC_BASE + gc_off[k]) = 1300; gc_rev++;
                }
            if ((uint32_t)shamem_read(0xC0F11394u) != 0x0513076Fu) size_rev++;
            if (MEM(GC_BASE + 0x04u) != 0) { MEM(GC_BASE + 0x04u) = 0; g1_rev++; }
        }
    }

    /* R033/R035: osmice resizeru — az PO tom, co tece 2340 */
    if (OCT_WRITE && FULL_SET && fs_step >= 3 && lv && lv_dispsize == 1 &&
        IS13V((uint32_t)shamem_read(0xC0F06804u)))
    {
        if (!oct_done)
        {
            oct_tries++;
            engio_write(oct_list);
            oct_done = now ? now : 1;
            for (int k = 0; k < 8; k++)
                oct_after[k] = (uint32_t)shamem_read(0xC0F11548u + 4u * k);
        }
        else if ((uint32_t)shamem_read(0xC0F11550u) != 0x00090000u)
        {
            oct_rev++;          /* nekdo nam to vratil — pocitame, ne hadame */
        }
    }

    /* ===== R008 — `C0F08184` z polling CBR ===================================
     * Doklad, ze to staci: R005 zmerilo, ze pair list s `C0F08184` se commituje
     * za cele sezeni **dvakrat** (`LST seen=2`), oboje brzy pri setupu, a pote uz
     * hodnotu nikdo nemeni (v tabulce drzi `525` po celou 1x3 fazi, 43 vzorku).
     * ⇒ pozdni zapis by mel drzet. `rev` pocita, kolikrat se hodnota vratila —
     * kdyby ji nekdo prepisoval, poznat to z logu, ne z domenky. */
    if (PROD_END && lv && IS13V((uint32_t)shamem_read(0xC0F06804u)) && lv_dispsize == 1)
    {
        capture_edmac();
        uint32_t cur = shamem_read(0xC0F08184u);
        if (cur != (uint32_t)PROD_END) {
            if (prod_subs) prod_rev++;          /* uz jsme psali a je to zpatky */
            EngDrvOutLV(0xC0F08184u, PROD_END);
            prod_subs++;
        }
        /* zbytek vetve A — tri clenove tehoz cisla v pair-listu */
        /* ===== R010 — NEPRAT SE ==================================================
         * R009: `ROVINA subs=423 rev=422` — Canon ty tri registry prepisuje zpet
         * zhruba KAZDY SNIMEK (~17/s). My je psali z pollingu porad dokola =>
         * roztrhany stav kazdy frame, a obraz zmrzl (43 ze 47 vzorku).
         * `C0F08184` se pritom zapsal DVAKRAT a DRZEL (`rev=0`).
         * ⇒ Rovina ma dva druhy clenu: **set-once** (08184) a **aktivne udrzovane**
         *   (37A70/37AD0/37B8C). Do jednoho pytle nepatri.
         * Tenhle build zapise trojici NEJVYS JEDNOU a dal uz jen POZORUJE, kolikrat
         * se vratila. Tim se oddeli otazka „vadi hodnota?" od „vadi souboj?". */
        /* ===== R012 — EDMAC#9 SPOLU S `C0F08184` ===============================
         * User 2026-08-27: „nechce to zvednout i edmac 9?" — ANO, a je to
         * doslova v Bilalove zdrojaku (r. 2274-2278 + 2283):
         *     MEM(EDMAC_9_Vertical_1) = (RAW_V-1) + Preview_V_Recover;
         *     MEM(EDMAC_9_Vertical_2) = (RAW_V-1) + Preview_V_Recover;
         *     case 0xC0F08184: return (RAW_V-1) + Preview_V_Recover;
         * = TATAZ hodnota do obou, komentar u nej: „it's being set in 0xC0F04910
         * register which control EDMAC#9 Size B".
         * My jsme zvedli jen `08184` ⇒ zase pulka sady, presne jako u roviny.
         *
         * ⚠️ KODOVANI NEZNAME. Stary log ukazoval `04910 = 0x009F0200`, coz na
         * prosty pocet radku nevypada. Proto se meni JEN HORNI PULKA a dolni se
         * zachova; nativni hodnota se loguje, takze pripadnou chybu v interpretaci
         * pozname z jednoho behu a ne az z chovani. */
        {
            uint32_t nat9 = shamem_read(0xC0F04910u);
            if (!ed9_nat) ed9_nat = nat9;
            /* ===== R013 — ZAPIS VYPNUT, PREDPOKLAD BYL SPATNY ==================
             * Zmereno: `nat = 0x009F0200` (hi=159, lo=512). Ani jedno neodpovida
             * rovine 1318 radku, ani staremu udaji „nat=1079". Muj predpoklad, ze
             * svisly rozmer je v horni pulce, tedy NEPLATI — zapsal jsem 1477 misto
             * 159, tj. devitinasobek, a stavovy struct spadl na nuly
             * (`req=0 app=0 mi1=0 g0=0 g1=0` v t=25826).
             * Registr se v ROM nevyskytuje ani jednou jako literal (nastavuje se pres
             * `SetEDmac` s indexem kanalu = pocitana adresa), takze kodovani z ROM
             * vycist nejde. Do doby, nez ho zname, se sem NEPISE — jen loguje. */
            uint32_t want9 = nat9;               /* = zadna zmena */
            if (0 && nat9 != want9) {
                if (ed9_subs) ed9_rev++;
                EngDrvOutLV(0xC0F04910u, want9);
                ed9_subs++;
            }
        }
        static int plane_done = 1;   /* trojici NEPSAT, jen pozorovat */
        static const uint32_t PLANE_REG[3] = { 0xC0F37A70u, 0xC0F37AD0u, 0xC0F37B8Cu };
        if (!plane_done) {
            for (int k = 0; k < 3; k++) { EngDrvOutLV(PLANE_REG[k], PLANE_VAL); plane_subs++; }
            plane_done = 1;
        } else {
            for (int k = 0; k < 3; k++)
                if (shamem_read(PLANE_REG[k]) != PLANE_VAL) { plane_rev++; break; }
        }
    }

    /* dumpy: az kdyz jsme v 1x3 a LV bezi */
    if (lv && IS13V((uint32_t)shamem_read(0xC0F06804u)))
    {
        dm_armed = 1;                       /* R027: sber az od prechodu do 1x3 */
        if (!lv1x3_since) lv1x3_since = now;
        if (UTAB_ON) { static int utab_done = 0;
            if (!utab_done && now - lv1x3_since >= 2000u) { utab_done = 1; utab_write(); } }
        if (!dump1_ms && now - lv1x3_since >= 1200u)  { dump1_ms = now; write_dump("002", "T"); }
        /* B1437 — primy zapis 08184, jen v zivem 1x3 X1 a jen na nativni hodnotu */
        /* B1450 — hradlo prehozeno z `te2r_run` na `e24_s_sub`.
         * B1449 zmeril, ze substitucni cesta pro `08184` je MRTVA
         * (`p84_seen = 0` na obou cestach => Canon ten registr v nasem okne
         * vubec nepise, neni co substituovat). Jediny funkcni mechanismus je
         * tenhle primy `engio_write` s read-backem — v B1437 DOSEDL (1317->2401).
         * Podminka `e24_s_sub` = Bilalovo poradi: producent musi dosednout DRIV.
         * B1449 dolozil, ze dosedne (`e24_s_sub = 2`, cesta `SetEDmac` :5055).
         * ⇒ [[project_B1449_producent_dosedl_08184_nema_kudy_2026_09_20]]
         * Rozdil proti B1437: develop V zustava NATIVNI a te2 netknute. */
        /* B1455: priprava Hiv tabulky + zapis sady/08184 se PRESUNULY do ctl_task (50 ms) */
        /* B1434 — dump AZ POTE, co EEKO prevzalo nas pomer */
        /* B1440 — Bilaluv PAR: predloha i registr na TUTEZ hodnotu nad RAW_V */
        if (p9r_sel && p9r_sel < 4u && lv && (uint32_t)lv_dispsize == 1u
            && IS13V((uint32_t)shamem_read(0xC0F06804u))) {
            uint32_t base = prod_v();                  /* = (6804>>16) - 1 = 2401 */
            uint32_t v    = base ? base + p9r_tab[p9r_sel] : 0u;
            /* B1441 — klic na OBE poloviny. V B1440 byl jen na predloze:
             * po prujezdu zoomem se `C0F08184` vratilo na 525, predloha si
             * nechala nasi hodnotu, klic nesedl a registr uz se NIKDY
             * neprepsal (`n=1`) ⇒ posledni tretina behu jela nativne.
             * ⇒ [[project_B1440_Bilaluv_par_DOSEDL_ale_nic_2026_09_19]] */
            if (v && ((uint32_t)MEM(P9R_YB) != v
                      || (uint32_t)shamem_read(0xC0F08184u) != v)) {
                p9r_yb_pre  = (uint32_t)MEM(P9R_YB);
                MEM(P9R_YB) = v;
                p9r_yb_post = (uint32_t)MEM(P9R_YB);       /* READ-BACK */
                p9r_84_pre  = (uint32_t)shamem_read(0xC0F08184u);
                p9r_list[1] = v;
                engio_write(p9r_list);
                p9r_84_post = (uint32_t)shamem_read(0xC0F08184u);  /* READ-BACK */
                p9r_val = v; p9r_t = now ? now : 1; p9r_n++;
            }
        }
        /* B1439 — spoustec i pro decimaci: jinak by v teto konfiguraci
         * `1154C` zustalo nativni a dumpy by nikdy nevznikly */
        if (!aft_done && lv
            && ((uint32_t)shamem_read(0xC0F1154Cu) == AFT_TARGET || bin_sub[0] || p9r_n)) {
            if (!aft_seen) {
                aft_seen = now ? now : 1;          /* prvni detekce — nechat usadit */
            } else if (now - aft_seen >= 1200u) {
                aft_1154c = (uint32_t)shamem_read(0xC0F1154Cu);
                aft_11558 = (uint32_t)shamem_read(0xC0F11558u);
                aft_1155c = (uint32_t)shamem_read(0xC0F1155Cu);
                aft_hdsz  = (uint32_t)shamem_read(0xC0F04A10u);
                aft_d8    = (uint32_t)shamem_read(0xC0F3B0D8u);
                aft_dc    = (uint32_t)shamem_read(0xC0F3B0DCu);
                write_dump("008", "A");            /* LCD nahled PO zmene */
                devd_done = 0;
                write_dev_dump("009_DEV.yuv");     /* develop buffer PO zmene */
                aft_t = now; aft_done = 1;
            }
        }   /* B1318: bylo 4000 — schodiste ted startuje ve 2500, dump musi byt PRED nim */
        if (!capd_done && now - lv1x3_since >= 1500u) write_capture_dump();   /* B1405: full-height capture dump */
        if (!devd_done && now - lv1x3_since >= 3000u) write_dev_dump("007_DEV.yuv");  /* B1427 */
        if (!cnv_done && ctl_since_first && now - ctl_since_first >= 2500u) write_canvas_dump();   /* B1466: 2,5 s po PRVNIM 1x3, bez resetu zoomem */
        /* B1447: druhy pruchod profilu az v 8 s — jine snimky, jina expozice.
         * Stejne hranice => orez je STRUKTURALNI, ne nahoda snimku. */
        /* B1448: v B1447 se hranice pruchodu B nedostaly do logu, protoze
         * `# PROF` se tiskne driv nez 8. s. Data byla jen v .bin. Proto se
         * druhy pruchod posouva na 6 s, pred zapis payloadu. */
        if (!prof_done && capd_a2 && now - lv1x3_since >= 6000u) {
            prof_tb = (uint32_t)get_ms_clock();
            prof_scan(prof_b, capd_a2, capd_x2, capd_y2, prof_yb0, prof_yb1, &prof_sb, &prof_lb, &prof_mb);
            prof_tb = (uint32_t)get_ms_clock() - prof_tb;
            prof_save("013_PROFB.bin", prof_b, prof_n);
            prof_report("015_PROFB.txt", prof_sb, prof_lb, prof_mb, prof_tb, prof_yb0, prof_yb1);
            hiv_dump("017_HIVB.bin", 1);   /* B1451 */
            hiv_report();
            prof_done = 1;
        }
        if (!edrec_done && now - lv1x3_since >= 1700u) write_edmac_recon();   /* B1406: EDMAC deskriptory */
        if (DECIM_ON && DECIM_POLL) {   /* B1414: cteni oddeleno. B1408: JEN cteni pro log — modifikaci dela sed_hook v config-case */
            if (!decim_n) { decim_pre_ybxb = (uint32_t)shamem_read(0xC0F26910u);
                            decim_pre_o1   = (uint32_t)shamem_read(0xC0F26918u); }
            decim_post_ybxb = (uint32_t)shamem_read(0xC0F26910u);
            decim_post_o1   = (uint32_t)shamem_read(0xC0F26918u);
            decim_n++;
        }
        /* ══ B1393 — HOTOVO SE VAZE NA SKUTECNE DOKONCENI, NE NA KONSTANTU ══
         * Do B1392 tu byl pevny cas (18 s, pak 40 s) a pokazde znovu spatne:
         * v B1391 padlo HOTOVO v 52,3 s, zatimco posledni stupen dobehl v 44,5 s
         * (= 8 s zbytecneho cekani), a kdyby se stupne o kousek zpozdily, padlo by
         * NAOPAK DRIV nez dobehnou a user by vytahl kartu pred poslednim dumpem.
         * Ted: hlasi se, jakmile je casova rada hotova (`o1s_i >= 4`), s pojistkou
         * na 75 s pro pripad, ze se rada zasekne. Hlaska rekne KTERY z tech dvou
         * pripadu nastal, at se to pozna primo na fotaku. */
        int o1s_hotova = (!O1S_ON || o1s_i >= 4u);
        int o1s_timeout = (now - lv1x3_since >= 75000u);
        if (!dump2_ms && (o1s_hotova || o1s_timeout)) {
            dump2_ms = now; write_dump("003", "N");
            /* User 2026-08-27: chce vedet PRIMO NA FOTAKU, kdy je hotovo a muze
             * vytahnout kartu. Az po obou dumpech, at do nich prekryv nezasahuje. */
            beep();
            if (o1s_hotova) {
                NotifyBox(8000, "HOTOVO - vsech 5 dumpu zapsano\n"
                                "muzes vypnout a vytahnout kartu");
            } else {
                /* Rada se nedobehla — kartu lze vytahnout, ale beh je NEUPLNY
                 * a musi se to poznat driv, nez se z nej neco odvodi. */
                NotifyBox(8000, "TIMEOUT 75 s - rada NEDOBEHLA\n"
                                "dumpy jsou NEUPLNE, beh opakovat");
            }
        }
    }

    if (now - last_ms >= PERIOD_MS && rows < ROWS_MAX)
    {
        last_ms = now;
        write_row();
    }
    return 0;
}

#define PROBE_TASK_ON 0   /* B1482 LEAN: lrm/f42 sonda vyp */
#define VBT_HOOK_ON   0   /* B1482 LEAN: VBT tail pasivni (PYR_MV_ON 0) */
/* MOD47: user 27.09. vyslovne chce tlacitko ⇒ JEDNORAZOVY zapis citacu na klik (mimo REC).
 * Vyjimka z [[feedback_zadne_logy_na_kartu]]: zadny prubezny log, zadny zapis pri vypinani. */
#undef FIO_CreateFile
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
#define FLK_OFF 1
#define FLK_PTR   (0x000263B4u + 0x18u)
#define FLK_LVX1  0xFF93F198u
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
    char fn[32]; uint32_t sz; int i;
    for (i = 0; i < 100; i++) { snprintf(fn, sizeof(fn), "ML/LOGS/LVR%02d.TXT", i); if (FIO_GetFileSize(fn, &sz) != 0) break; }
    if (i >= 100) { NotifyBox(4000, "LVR00..99 plne - smaz ML/LOGS/LVR*"); return; }
    if (!rl_buf) { NotifyBox(4000, "LVR: bez bufferu"); return; }
    rl_len = 0;
    FILE *f = (FILE *)1;   /* PL71: vse do rl_buf, na kartu az na konci jednim zapisem */
    char b[320]; int n;
    n = snprintf(b, sizeof(b), LVFIX_BUILD " %s | REC start t=%d ms | start-skip %d | early-abort %d | rov preskoceno %d listu %d rychle %d prenauc %d | ZAHOZENO %d (z toho fl0 %d, fl4/8 %d; skip_fn %x) | flicker OFF %d/%d tab=%x +4=%x puvodni=%x | abort ch4 %d (selhal %d) | fix=%d arb=%d | konzole @%x idx @%x (idx=%d)\n",
                 fn, (int)t0, (int)rs_sk, (int)sw_early, (int)rc_skip, (int)rc_used, (int)rc_fast, (int)rc_relearn, (int)sk_n, (int)sk_n0, (int)sk_n4, (unsigned)sk_fn, (int)flk_n, (int)flk_rest, (unsigned)flk_cur, (unsigned)flk_cur4, (unsigned)flk_orig, (int)sw_ab, (int)sw_abf, (int)lvfix_on, (int)lvfix_arb, (unsigned)cs_buf, (unsigned)cs_idx, cs_idx ? (int)MEM(cs_idx) : -1);
    rl_app(b, n);
    n = snprintf(b, sizeof(b), "\n=== PO REC (PL68): cbr %d obnov %d | pred: full/s %d rows %d duvod %x (1 pset 2 gate 4 full 8 rows 16 frozen) | reinit %d | po reinitu full/s %d ===\n",
                 (int)pr_cbr, (int)pr_n, (int)(pr_full0 & 0xFFFFu), (int)pr_rows0, (unsigned)pr_why, (int)pr_bounce, pr_full1 ? (int)(pr_full1 & 0xFFFFu) : -1);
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
static int lv_bounce(void)
{
    if (!PL_HW_ON || RECORDING || !lv || LV_PAUSED || lv_dispsize != 1 || gui_menu_shown()) return 0;   /* PL87: i reinit po prehravani v nativu */
    if (!fb_by_bounce) { canon_gui_disable_front_buffer(0); fb_by_bounce = 1; }
    fb_bounce_until = (uint32_t)get_ms_clock() + 1300u;
    gui_uilock(UILOCK_EVERYTHING);
    int z = 5; prop_request_change_wait(PROP_LV_DISPSIZE, &z, 4, 1000);
    msleep(100);   /* BETA9: bylo 300 */
    z = 1;     prop_request_change_wait(PROP_LV_DISPSIZE, &z, 4, 1000);
    gui_uilock(UILOCK_NONE);
    wd_have = 0; wd_okrun = 0; wd_badrun = 0;   /* po reinitu naucit znovu */
    return 1;
}
static void wd_step(uint32_t now, int sec)   /* BETA9: 5×/s registry, 1×/s statistika developu */
{
    static uint32_t prev[WD_NR]; static int frames_bad = 0;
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
            for (int k = 0; k < 64; k++) h = h * 31u + ((volatile uint8_t *)base)[(uint32_t)(k * 35 + 40) * 3808u + 1u + (uint32_t)(k & 15) * 234u];
            if (h == prev_h) same_s++; else same_s = 0;
            prev_h = h; wd_frozen = (same_s >= 2u);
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
/* PX5 (user 04.10.): misto tocitka |/-\ nabihajici tecky „Loading“ → „Loading.“ → „..“ → „...“; x = levy okraj
 * (centrovano podle sirky s „...“), pod textem nejdriv cerny obdelnik (tecky ruzne siroke nez mezery) */
static void ld_dots(int f, int x, int y, const char *w, uint32_t now)
{
    static const char *const d[4] = { "", ".", "..", "..." }; char t[32]; snprintf(t, sizeof(t), "%s%s", w, d[(now / 350u) & 3u]);
    char full[32]; snprintf(full, sizeof(full), "%s...", w);
    bmp_fill(COLOR_BLACK, x, y, bmp_string_width(f, full) + 4, fontspec_height(f));
    bmp_printf(f, x, y, "%s", t);
}
#define LD_X(f, w) (360 - (bmp_string_width((f), w "...")) / 2)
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
    for (int i = 0; i < 6; i++) if (i != 2 && i != 4) be_ret[i] = patch_hook_function(be_addr[i], MEM(be_addr[i]), h[i], "lvfix: boot blik diag");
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
static void bs_end(void) { be_dump(); be_remove(); bs_active = 0; if (!gui_menu_shown()) bmp_fill(COLOR_EMPTY, 0, 0, 720, 480); if (bs_fb_off) { if (!fb_by_bounce) canon_gui_enable_front_buffer(0); bs_fb_off = 0; } bars_burst((uint32_t)get_ms_clock()); }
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
    int healthy = pset_armed && decl_gate() && dv_s_full >= FIRE_FULL_MIN && dv_lastrows >= 2200u && dv_lastrows != 0xFFFFu && !wd_frozen;
    if (healthy) { if (++bs_ok_s >= 2u) { bs_ref_save(); bs_closing = 1; bs_close_t = now; } return; }   /* PL49: nejdriv smazat text, konec az za 150 ms */
    bs_ok_s = 0;
    if (now - bs_lv0 >= 5000u && bs_fix_n < 2u) {
        bs_regs_log(bs_fix_n ? "NEZDRAVY - 2. reinit" : "NEZDRAVY - reinit");
        /* PL45: reinit bez zoomu — Pause/Resume LV (pri pauze je LV cerne pod nasi obrazovkou); PL44 display_off ⇒ horsi blikani.
         * 2. pokus az pres lv_bounce (zoom), kdyby Pause/Resume FIRE nezapnul. */
        int bb = 0; be_add(6);
        if (0) {   /* PL48: Pause/Resume zhasina obrazovku ⇒ zpet reinit pres zoom (lv_bounce; blik delal NotifyBoxHide, uz osetreno) */
            PauseLiveView(); msleep(300); ResumeLiveView();
            { uint32_t t = (uint32_t)get_ms_clock(); while ((!lv || LV_PAUSED) && (uint32_t)get_ms_clock() - t < 5000u) msleep(50); }
            bb = 1; bs_pr_n++;
        } else bb = lv_bounce();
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
    if (e3_route && pl_nat) {   /* PL87: substituce na naucene sady (1 = pn_L0[0], 2 = pn_L0[1]) */
        uint32_t *mm = (uint32_t *)regs[0];
        if (mm && !((uint32_t)mm & 3u)) {
            e42_msg++;
            uint32_t m7 = mm[7], ns = 0;
            if (PN_SUBST && pn_nL == 2u && pn_span && pn_same) for (int k = 7; k <= 16; k++) {   /* PL88: jen kdyz Shrek stoji na 1 sade; PL90: v nativu vypnuto */
                uint32_t v = mm[k], u = v & ~0x40000000u, d = pn_L0[1] - pn_L0[0];
                if (e43_set == 2u && u - pn_L0[0] < pn_span) { mm[k] = v + d; e42_sub++; ns++; }
                if (e43_set == 1u && u - pn_L0[1] < pn_span) { mm[k] = v - d; e42_sub++; ns++; }
            }
            pn_d(1u, m7, e43_set | ns << 8 | pn_same << 16);
        }
    }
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
#define E2_ADDR 0xFF344FD0u   /* PLAY2c: SSLT_DRV_Start ff344f84 (KAZDY snimek) pred ff507ad4 a tail startem EDMAC — 0xFF344EE4 lezi v ff344bd0 = jen init LV (call_sslt 0 za REC) */
#define E2_ORIG 0xE3A00000u   /* mov r0,#0 — overeno ROM1.BIN, cache idx 0x7C0 */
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
static void e2_rd_done(void *ctx) { e2_rd_t = (uint32_t)get_us_clock(); e2_rd_n++;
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
static void e25_band(uint8_t *o, int mode, uint32_t v)
{
    uint8_t t[448]; memset(t, 0, sizeof(t));
    uint32_t bit = 0;
    for (int px = 0; px < 256; px++) for (int b = 0; b < 14; b++, bit++) {
        uint32_t val = mode == 2 ? (v >> b) & 1u : (v >> (13 - b)) & 1u;
        if (!val) continue;
        if (mode == 2) t[bit >> 3] |= (uint8_t)(1u << (bit & 7)); else t[bit >> 3] |= (uint8_t)(0x80u >> (bit & 7));
    }
    for (int i = 0; i < 448; i++) {
        int j = i;
        if (mode == 0) j = i ^ 1;          /* 16b slova LE */
        if (mode == 3) j = (i & ~3) | (3 - (i & 3));   /* 32b slova */
        if (mode == 4) j = (i & ~7) | (7 - (i & 7));   /* PLAY35: 64b bajty obracene */
        if (mode == 5) j = ((i & ~7) | ((3 - ((i >> 1) & 3)) << 1) | (i & 1)) ^ 1;   /* ML + 16b slova obracene v 64b */
        if (mode == 6) j = (i ^ 4) ^ 1;    /* ML + 32b slova prohozene v 64b */
        o[i] = t[j];
    }
}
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
    if (E10_PAT == 3) {
        memset(e10_pat, 0, sizeof(e10_pat));
        for (int k = 0; k < 8; k++) e25_band(e10_pat + 448 * k, k < 7 ? k : 0, k < 7 ? 8000u : 12000u);   /* PLAY35: 7 baleni @8000 + ML @12000 */
        sync_caches(); return;
    }
    if (E10_PAT == 2) {   /* PLAY24: 13 pasu po 20 blocich (160 px) s odstupnovanym jasem, presne v 5D3 14bit baleni (raw_pixblock) */
        struct raw_pixblock *pb = (struct raw_pixblock *)e10_pat;
        for (int k = 0; k < 260; k++) {
            uint32_t v = (uint32_t)(k / 20) * 1300u + 200u; if (v > 16383u) v = 16383u;
            pb[k].a = v; pb[k].b_hi = v >> 12; pb[k].b_lo = v & 0xFFFu; pb[k].c_hi = v >> 10; pb[k].c_lo = v & 0x3FFu;
            pb[k].d_hi = v >> 8; pb[k].d_lo = v & 0xFFu; pb[k].e_hi = v >> 6; pb[k].e_lo = v & 0x3Fu; pb[k].f_hi = v >> 4; pb[k].f_lo = v & 0xFu;
            pb[k].g_hi = v >> 2; pb[k].g_lo = v & 3u; pb[k].h = v;
        }
    } else for (int i = 0; i < 3648; i++) e10_pat[i] = ((i / 140) & 1) ? 0xFFu : 0x00u;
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
    if (TA_ON()) {   /* SER15 T-A: jen pad IN-A; IN-B, 37xxx, p1/p2 beze zmeny (LV uz IN-A pouziva) */
        W(0xC0F38088u, 0x00020130u); W(0xC0F38080u, 0x08E80002u); W(0xC0F38090u, 0x00030000u); W(0xC0F38094u, 0x08EB0000u);
        e3_route = 1; e2_arm = 3;
        return;
    }
    static const uint16_t blk[] = { 0x20, 0x24, 0x28, 0x2C, 0x64, 0x68, 0x6C, 0x70, 0x74, 0x78, 0x7C, 0x80, 0x84, 0x88, 0x8C, 0x90, 0x94, 0x98, 0x9C, 0xA0, 0xA4,
                                    0x3D0, 0x3D4, 0x3D8, 0x3DC,
                                    /* PLAY26 (agent 10: EEKO FUN_01e0d8a8 = blok zpracovani IN-B 0x830..0x858 + 0xBC0..0xBCC): zisky 3C/40, klip 50/54, 5C */
                                    0x30, 0x34, 0x38, 0x3C, 0x40, 0x44, 0x48, 0x4C, 0x50, 0x54, 0x58, 0x5C, 0x3C0, 0x3C4, 0x3C8, 0x3CC };
    for (unsigned i = 0; i < sizeof(blk) / 2; i++) W(0xC0F38000u + 0x800u + blk[i], (uint32_t)shamem_read(0xC0F38000u + blk[i]));   /* blok A → B */
    /* PLAY5 (agent 8): LV blok A = NE-pad rezim (38888=0x20030, 38880 H−3) — posledni radky dotlaci dalsi snimek ze senzoru; z pameti nic
     * neprijde ⇒ ch13/14 stoji na L0 r. 2271. Pad rezim (Canon pametova cesta): IN si vyrobi 3 radky navic ⇒ snimek se dokonci. */
    if (ser_on && (ser_fl & SV_PAD_OFF)) {   /* SER1 T5: LV (ne-pad) hodnoty z rozboru agenta */
        W(0xC0F38888u, 0x00020030u); W(0xC0F38880u, 0x08E50002u); W(0xC0F38890u, 0u); W(0xC0F38894u, 0x08E80000u);
    } else {
    if (TB_ON()) { W(0xC0F38088u, tb_88()); W(0xC0F38080u, tb_80()); W(0xC0F38090u, 0x00030000u);
                   W(0xC0F38094u, tb_94hi() | ((uint32_t)shamem_read(0xC0F38094u) & 0xFFFFu)); }   /* SER17: pad do A; PL87: nativ z stinu */
    W(0xC0F38888u, tb_88()); W(0xC0F38880u, tb_80()); W(0xC0F38890u, 0x00030000u);
    W(0xC0F38894u, tb_94hi() | ((uint32_t)shamem_read(0xC0F38094u) & 0xFFFFu));
    }
    if (!e13_saved && ser_on && ser_base_ok) { for (int k = 0; k < 6; k++) e14_o[k] = ser_b14[k]; e13_orig = e14_o[3]; e13_saved = 1; }   /* SER1: baseline jen z T0 */
    if (!e13_saved) { for (int k = 0; k < 6; k++) e14_o[k] = (uint32_t)shamem_read(e14_r[k]); e13_orig = e14_o[3]; e13_saved = 1; }
    W(0xC0F37000u, 0); W(0xC0F37004u, 0); W(0xC0F37008u, 0);                              /* PLAY14: sada ARM ff512f78 v Canon poradi */
    W(0xC0F37010u, (e14_o[3] & ~0x1C0u) | 0x80u);
    W(0xC0F3702Cu, (e14_o[4] & ~0x3Fu) | 1u);
    W(0xC0F37074u, (e14_o[5] & ~0x3F00u) | 0xE00u);   /* PLAY13 (agent 10b, ARM ff512f78/ff3c2f34): selektor zdroje portu 2 [8:6]=2 */
    if (E34_W1952) {   /* PLAY34 (agent 10e, EEKO 09e08 vzorce, q=W/4=488): vstup B pro W=1952 px (xb 3416 sude), H=2280 */
        /* PLAY36: q=520 (W=2080 = cely radek RAW, xb 3640, bez mezery off1b) — vzorce agent 10e */
        /* PLAY37: vstup 2080 px (38870 q_in-1 = 519), orez 3887C = zacatek 16 | konec 16+486 (vystup q=487 jako vystup A); 38878/38884/388A0/388A4 = LV (kopie A) */
        if (!(ser_on && (ser_fl & SV_NO_870))) { W(0xC0F38870u, ser_on ? ser_r38870 : 0x08E70207u); W(0xC0F3887Cu, ser_on ? ser_r3887C : ((16u + 486u) << 16 | 16u)); }   /* SER1 T1/T1b */
    }
    if (ser_on && ser_xreg) W(ser_xreg, ser_xval);   /* SER6: 1 promenna IN-B (PA/PB/PC/BC) po kopii A→B a padu */
    if (ser_on && ser_xl) for (const uint32_t *xp = ser_xl; xp[0]; xp += 2) W(xp[0], xp[1]);   /* SER9: koherentni sada */
    W(0xC0F08214u, 0); W(0xC0F08DB0u, 0);   /* PLAY9 (agent 10, EEKO FUN_01e13a72): otevreni privodu portu 2; LV ma 1 */
    W(0xC0F38804u, 0x80000000u); W(0xC0F38860u, 0);                                   /* reset vstupu B */
    if (TB_ON()) W(0xC0F3801Cu, 0x22u);   /* SER17: A ← port 2 (DSUNPACK); vystup A ← vstup A (nativne) */
    else { W(0xC0F3881Cu, 0x22u); W(0xC0F38120u, 2); W(0xC0F38018u, 1); W(0xC0F38124u, 0); }    /* B ← port 2; vystup A ← vstup B */
    if (!E21_DS) { W(0xC0F08BB8u, 1); W(0xC0F08074u, 0x20u); W(0xC0F08260u, 0); W(0xC0F08BC0u, 1);    /* UNPACK24 14 bit */
    W(0xC0F08BB8u, 0); W(0xC0F08BB8u, 1); }
    else {   /* PLAY21: cesta Canon „Zpracovani RAW“ (LVM01 3418 ms): rozbalovac 08060 na conn 1, 37270/37274, 37010 bit0 */
        if (!e21_saved) { e21_o37274 = (ser_on && ser_base_ok) ? ser_b37274 : (uint32_t)shamem_read(0xC0F37274u); e21_saved = 1; }
        W(0xC0F37010u, ((e14_o[3] & ~0x1C0u) | 0x80u) | 1u);
        W(0xC0F37270u, 0x80000000u); W(0xC0F37274u, 2u);
        W(0xC0F08060u, 0x80000000u); W(0xC0F08064u, E23_FMT); W(0xC0F08068u, 0); W(0xC0F08104u, 0); W(0xC0F08274u, 0); W(0xC0F08BA8u, 1);   /* PLAY33: rezim pristupu p7=2 (Canon RawToSsraw: DM_EN 0, mode2 1) — agent 10d */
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
    uint32_t i = e32_n; if (i >= 24u || !e32_on) { e32_on = 0; return; }
    e32_t[i] = (uint32_t)get_us_clock() - e32_t0; e32_p[i] = MEM(E18_BASE + 8u) & 0x3FFFFFFFu; e32_run[i] = MEM(E18_BASE) & 1u; e32_n = i + 1;
    SetHPTimerAfterNow(2000, e32_tick, e32_tick, 0);
}
/* PLAY38: OCHRANA ZDROJE — za testu ML slurp (ch4) prepisuje RAW buffer rozbitymi daty (nase zmeny prepro 37xxx/08214) ⇒ test cetl
 * vlastni smeti (PLAY36 S.RAW: horni ~45 % sum). Kazdy snimek testu: HP timer 200 us × 30 od startu RD, bezi-li ch4 ⇒ AbortEDmac(4). */
static volatile uint32_t e38_n = 0, e38_ab = 0, e38_on = 0, e38_cont = 0, e38_loop = 0;
static void e38_tick(int last_expiry, void *priv)
{
    if (!e38_on && !e38_cont) { e38_loop = 0; return; }
    if (MEM(0xC0F04400u) & 1u) { if (ser_on && (ser_fl & SV_NO_CH4AB)) ser_ch4_seen++; else { AbortEDmac(4u); e38_ab++; } }   /* SER1 T3 */
    if (e38_cont || ++e38_n < 30u) SetHPTimerAfterNow(200, e38_tick, e38_tick, 0); else { e38_on = 0; e38_loop = 0; }
}
static void e11_tick(int last_expiry, void *priv)
{
    uint32_t now = (uint32_t)get_us_clock();
    int run13 = (MEM(0xC0F26300u) & 1u) != 0;
    if (!run13 && now - e11_t < 4000u && e2_state == 2u) { e11_n++; SetHPTimerAfterNow(50, e11_tick, e11_tick, 0); return; }
    if (e2_state != 2u) return;
    if (run13) e11_ok++; else e11_to++;
    if (d4_n < 48u) e11_w[d4_n] = (now - e11_t) | (run13 ? 0 : 0x80000000u);
    if (TA_ON()) {   /* SER15 T-A: nejdriv RD, pak ctecka 085D0=1 (poradi foto cesty ff3a98bc) */
        e2_t0 = (uint32_t)get_us_clock();
        StartEDmac(E18_CH, 2);
        W(0xC0F085D0u, 1);
    } else {
    if (!TB_ON()) { W(0xC0F38804u, 1); W(0xC0F38860u, 1); W(0xC0F38808u, 1); }   /* SER1: pres denik; SER17: IN-B nestartovat */
    if (E21_DS) { W(0xC0F37270u, 1); W(0xC0F08060u, 1); }   /* PLAY21 */
    else W(0xC0F08070u, 1);
    e2_t0 = (uint32_t)get_us_clock();
    StartEDmac(E18_CH, 2);
    }
    if (MEM(0xC0F04400u) & 1u) { if (ser_on && (ser_fl & SV_NO_CH4AB)) ser_ch4_seen++; else { AbortEDmac(4u); e38_ab++; } }   /* SER1 T3 */
    e38_n = 0; e38_on = 1; if (!e38_loop) { e38_loop = 1; SetHPTimerAfterNow(200, e38_tick, e38_tick, 0); }   /* PLAY38 (PLAY40: jediny timer) */
    if (d4_n == 10u && !e32_n) { e32_t0 = e2_t0; e32_src = e2_src; e32_on = 1; SetHPTimerAfterNow(500, e32_tick, e32_tick, 0); }   /* PLAY32 */
}
static void e2_hook(uint32_t *regs, uint32_t *stack, uint32_t pc)   /* engio: C0F42000=1 (po Canon enables) */
{
    e2_kick++;
    if (e2_arm != 3u) return;
    e2_arm = 2;
    uint32_t src = MEM(0x25F1Cu + 0x34u);
    if (src) src += E3_SHIFT * 3640u;
    if (E10_PAT && E10_PAT != 4) src = 0x40000000u | (uint32_t)e10_pat;   /* PLAY10: vzor (nekesovany alias) */
    if (E10_PAT == 4) src = e39_buf ? (0x40000000u | (uint32_t)e39_buf) : 0;   /* PLAY39 */
    if (ser_on && (ser_fl & SV_SEQ) && ser_seq_n) src = 0x40000000u | (uint32_t)ser_seq[(e3_done / (ser_seq_hold ? ser_seq_hold : 1u)) % ser_seq_n];   /* SER24: dalsi snimek klipu */
    if (ser_on && (ser_fl & SV_SEQ) && ser_show) { src = 0x40000000u | ser_show; ser_shown_n++; if (ser_show != ser_show_last) { ser_show_last = ser_show; ser_show_new++; } }   /* SER29: proud — posledni dekodovany snimek */
    if (src && ser_on && (ser_fl & SV_ALT_SRC) && (e3_done & 1u)) src += 280u;   /* SER1 T2: +160 px = doplnkova sachovnice na lichych snimcich */                         /* E3: posun o 300 radku ⇒ viditelny rozdil */
    e2_src = src;
    if (!src) { e3_left = 1; e2_state = 2; return; }   /* PLAY40: bez zdroje ⇒ 1 prazdny snimek + NORMALNI uklid (stav 9 nechaval p1/p2 v pametovem rezimu ⇒ zamrznuti i po reinitu) */
    static struct edmac_info inf; memset(&inf, 0, sizeof(inf)); inf.xb = 3640u; inf.yb = 2309u + E4_EXTRA; if (E10_PAT && E10_PAT != 4) inf.off1b = (unsigned)-3640;
    if (!E10_PAT && !E34_W1952) { inf.xb = 3409u; inf.off1b = 3640u - 3409u; src += 98u; }
    if ((!E10_PAT || E10_PAT == 4) && E34_W1952) { inf.xb = 3640u; inf.off1b = 0u; inf.yb = (E10_PAT == 4) ? 2341u : 2279u; }
    inf.yb = lg->rd_yb(inf.yb);   /* GL5; PL87: nativ H + 62 radku (1x3: 2280 + 62 = 2342) */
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
    ConnectReadEDmac(E18_CH, E21_DS ? 1u : 0u);   /* PLAY21: Canon RAW processing C0F05024=0xD ⇒ conn 1 */   /* PLAY20: baze ConnectRead = C0F05020 (ROM lit. ffa03098) ⇒ Canon C0F05020=0xC = CONN 0 ← ch 0x28; conn 8 = zivy retezec (PLAY18) */ //   /* PLAY18: RD = ch 0x28 jako Canon (ff512f78 arg, LVM00 C0F05020=0xC) */ //   /* PLAY17: ffa02f28 = MEM(C0F05000+4*conn)=idx kanalu; Canon C0F05020=0xC = conn 8 ← ch 0x28 ⇒ UNPACK24 z pameti = CONN 8 */
    SetEDmac(E18_CH, (void *)src, &inf, 0x1000);   /* PLAY33: +4 bit12 (p7=2, EEKO FUN_01e02d34); 0x20000 = fakticky 0 (StartEDmac prepise b16..18) */
    e11_t = (uint32_t)get_us_clock(); e11_n = 0;
    SetHPTimerAfterNow(50, e11_tick, e11_tick, 0);   /* PLAY11: start az po StartEDmac(0x13) Canonem (poradi EEKO 1ad9a) */
    e2_state = 2;
    if (d4_n < D4_N) e7_regs(e7_st[d4_n]);
    if (d4_n == 10u) e7_block(2);
}
static uint32_t ser_mb[D4_N][3];   /* SER1 MB1 */
static void e2_finish(void);
static void e2_rollback(void)   /* STOP list kazdeho snimku testu */
{
    e2_ch13_stop = MEM(0xC0F26308u); e2_ch13_act = MEM(0xC0F26300u) & 1u;
    { uint32_t c13 = MEM(0xC0F26308u) & 0x3FFFFFFFu;
      if (pl_nat) { uint32_t st = 0;   /* PL87/PL88 */
          if (pn_nL == 2u && pn_span) { if (c13 - pn_L0[0] < pn_span) st = 1; else if (c13 - pn_L0[1] < pn_span) st = 2; }
          if (st) { if (pn_prev == st) { pn_eq++; pn_same = 1; } else if (pn_prev) { pn_chg++; pn_same = 0; } pn_prev = st; e43_set = st; }
          pn_d(0u, c13, st | pn_same << 16); }
      else if (c13 >= 0x0B600000u && c13 < 0x0C580000u) e43_set = 1; else if (c13 >= 0x10700000u && c13 < 0x11680000u) e43_set = 2; }   /* PLAY43 */
    if (d4_n < D4_N) { uint32_t i = d4_n++;
        e7_regs(e7_sp[i]); if (i == 10u) e7_block(3);
        d4_c13[i] = (MEM(0xC0F26308u) & 0x3FFFFFFFu) | ((MEM(0xC0F26300u) & 1u) << 31);
        d4_c14[i] = (MEM(0xC0F26408u) & 0x3FFFFFFFu) | ((MEM(0xC0F26400u) & 1u) << 31);
        d4_c08[i] = (MEM(E18_BASE + 8u) & 0x3FFFFFFFu) | ((MEM(E18_BASE) & 1u) << 31);
        d4_rd[i] = e2_rd_n ? (e2_rd_t - e2_t0) : 0xFFFFFFFFu;
        d4_ply[i] = ply_calls - d4_ply0; d4_ply0 = ply_calls;
        d4_fl[i] = (MEM(0x0002D324u + 4u) & 0xFFFFu) | (MEM(0x0002D324u + 8u) << 16);
        d4_int[i] = (MEM(0xC0F380E8u) & 0xFFFFu) | (MEM(0xC0F388E8u) << 16);
        {   uint32_t S = MEM(0x25E50u);   /* SER1 MB1: MEMNAVI pocitadla alloc/free + sady (stridaji se sady A/B?) */
            if (S >= 0x1000u && S < 0x40000000u && !(S & 3u)) { ser_mb[i][0] = MEM(S + 0xCCu); ser_mb[i][1] = MEM(S + 0xD0u); ser_mb[i][2] = MEM(S + 0x54u); }
            else ser_mb[i][0] = ser_mb[i][1] = ser_mb[i][2] = 0xDEADu; } }
    if (MEM(E18_BASE) & 1u) AbortEDmac(E18_CH);            /* ch 0x08 base C0F04800 */
    if (TB_ON() && e3_left <= 1u) { W(0xC0F3801Cu, 0x21u); W(0xC0F38088u, tbr_88()); W(0xC0F38080u, tbr_80()); W(0xC0F38090u, tbr_90()); W(0xC0F38094u, tbr_94()); }   /* SER17; PL87 nativ = ulozene */
    if (TA_ON()) {   /* SER15 T-A: ctecku stop; na poslednim snimku RCon8 zpet na RD 0x0B (jinak DEFM bez tabulky ⇒ zamrznuti jako PLAY19) */
        W(0xC0F085D0u, 0x80000000u); W(0xC0F08D3Cu, 0u);
        if (e3_left <= 1u && (ser_fl & SV_TA2)) { W(0xC0F37070u, ta2_save[0]); W(0xC0F37078u, ta2_save[1]); W(0xC0F3707Cu, ta2_save[2]); W(0xC0F37074u, ta2_save[3]); }
        if (e3_left <= 1u) { ConnectReadEDmac(0x0Bu, 8u);
            W(0xC0F38088u, 0x00020030u); W(0xC0F38080u, 0x08E50002u); W(0xC0F38090u, 0u); W(0xC0F38094u, 0x08E80000u); }
    }
    /* PLAY6: abort-only (PLAY4d) nahrazen previnutim ch13/14 na zastaveni SSLT (e6_rewind) */
    if (E21_DS) { W(0xC0F08060u, 0x80000000u); W(0xC0F37270u, 0x80000000u); }   /* PLAY21 */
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
            e3_left = 0;
            W(0xC0F38120u, 0); W(0xC0F38018u, 0); W(0xC0F3881Cu, 0);   /* konec: smerovani zpet PRED dalsim latchem */
            if (e3_p_saved) { MEM(0x0002D324u + 0x24u) = e3_p1; MEM(0x0002D324u + 0x28u) = e3_p2; e3_p_saved = 0; }   /* PLAY4b: SSLT p1/p2 zpet */
            e6_first = 0; e6_bounce_req = 1;   /* PLAY6: po testu plny reinit LV (Canon vse nastavi cisto) */
            if (E21_DS) { W(0xC0F08BA8u, 0); if (e21_saved) { W(0xC0F37274u, e21_o37274); e21_saved = 0; } }
            else { W(0xC0F08BC0u, 0); W(0xC0F08074u, 0); W(0xC0F08BB8u, 0); }
            W(0xC0F08214u, 1); W(0xC0F08DB0u, 1);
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
 * Spousteni BEZ MENU: na karte ML/SERIE.CFG (pismena serii, napr. "ABC") ⇒ 5 s po startu 1x3 LV (FIRE, menu zavrene, ne REC)
 * vlastni task projede serie; po dokonceni CFG ⇒ SERIE.DON. Za behu varianty NIC na kartu (zachyceni do RAM, zapis az po variante).
 * A (raw ON): T0 R1 T1 T1b T2 T4 R2 T5 T6 · B (raw OFF): T0 R1 T3 · C (pasivne): MLV hlavicky + rychlost cteni A:/B:.
 * Vystup: ML/LOGS/SnnSUM.TXT (souhrn + VERDIKTY, prepisuje se po kazde variante), SnnVk.TXT (log E2), SnnVkM.TXT (MB1, denik, otisk),
 * SnnVkL.BIN (L0 A|B pruh 512 B × 2368 r.), SnnVkD.BIN (develop A|B kazdy 16. r.), SnnVkC.422 (LCD). Nastroj: tools/ser_analyze.py */
#define SER_MARK "ML/SER30.DON"
typedef struct { const char *name; uint32_t fl, frames, r70, r7C, xreg, xval; const uint32_t *xl; } ser_var_t;   /* SER6: xreg/xval; SER9: xl = {reg,val}…,0 */
#define R70_P43 0x08E70207u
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
static const ser_var_t ser_D4 = { "D4 MLV snimek na LCD", SV_NO_870 | SV_EXT_SRC, 240u, R70_T1, R7C_P43, 0, 0 };
static const ser_var_t ser_D6[] = {   /* SER6: zdroj = dekodovany MLV snimek; 1 promenna na variantu (report pruhy/barva) */
    { "M0 zaklad (SER5 D4)",       SV_NO_870 | SV_EXT_SRC, 48u, R70_T1, R7C_P43, 0, 0 },
    { "PA 38874=0x31",             SV_NO_870 | SV_EXT_SRC, 48u, R70_T1, R7C_P43, 0xC0F38874u, 0x00000031u },
    { "PB 38880=0x08E8000E",       SV_NO_870 | SV_EXT_SRC, 48u, R70_T1, R7C_P43, 0xC0F38880u, 0x08E8000Eu },
    { "PC 38868=0x20A0",           SV_NO_870 | SV_EXT_SRC, 48u, R70_T1, R7C_P43, 0xC0F38868u, 0x000020A0u },
    { "BC 3883C=0x08000800",       SV_NO_870 | SV_EXT_SRC, 48u, R70_T1, R7C_P43, 0xC0F3883Cu, 0x08000800u },
};
static const ser_var_t ser_D7S[] = {   /* SER7: pruhy (doplnit z reportu agenta) — zdroj = snimek po CPU cerna+WB */
    { "S0 zaklad barvy OK",      SV_NO_870 | SV_EXT_SRC, 48u, R70_T1, R7C_P43, 0, 0 },
    { "S1 38888=201F0 (p32 15)", SV_NO_870 | SV_EXT_SRC, 48u, R70_T1, R7C_P43, 0xC0F38888u, 0x000201F0u },
    { "S2 3888C=46 (p35 70)",    SV_NO_870 | SV_EXT_SRC, 48u, R70_T1, R7C_P43, 0xC0F3888Cu, 0x00000046u },
    { "S3 3888C=460000 (p36 70)", SV_NO_870 | SV_EXT_SRC, 48u, R70_T1, R7C_P43, 0xC0F3888Cu, 0x00460000u },
};
/* SER9 pruhy (REPORT_PRUHY_2.md): T3 delka radku vystupu A, T4 SSLT sada Canon (PLAY15), T1 koherentni q=417 (vzorce EEKO 09e08/0ae18 z hodnot bloku A q=487), T2 roztec 4096 */
static const uint32_t xl_T4[] = { 0xC0F42020u, 0x00800080u, 0xC0F42024u, 0x80u, 0xC0F42028u, 0x200u, 0xC0F4202Cu, 0x200u, 0xC0F42030u, 0x00CD00FCu, 0xC0F42034u, 0x00020002u, 0 };
static const uint32_t xl_T1[] = { 0xC0F38870u, 0x08E701A0u, 0xC0F38878u, 0x01A10001u, 0xC0F3887Cu, 0x01A00000u, 0xC0F38884u, 0x01A20000u, 0xC0F388A0u, 0x01A20000u, 0xC0F388A4u, 0x01A20000u,
                                  0xC0F38134u, 0x08E301A0u, 0xC0F38150u, 0x01A40004u, 0 };
static const ser_var_t ser_D9S[] = {
    { "S0 zaklad",                SV_NO_870 | SV_EXT_SRC, 48u, R70_T1, R7C_P43, 0, 0, 0 },
    { "T3 38150=0x02300004",      SV_NO_870 | SV_EXT_SRC, 48u, R70_T1, R7C_P43, 0xC0F38150u, 0x02300004u, 0 },
    { "T4 SSLT 42020-34 Canon",   SV_NO_870 | SV_EXT_SRC, 48u, R70_T1, R7C_P43, 0, 0, xl_T4 },
    { "T1 sada q=417",            SV_NO_870 | SV_EXT_SRC, 48u, R70_T1, R7C_P43, 0, 0, xl_T1 },
};
static const ser_var_t ser_D9T2 = { "T2 roztec zdroje 4096", SV_NO_870 | SV_EXT_SRC | SV_P4096, 48u, R70_T1, R7C_P43, 0, 0, 0 };
static const uint32_t xl_T1c[] = { 0xC0F38878u, 0x01A10001u, 0xC0F3887Cu, 0x01A00000u, 0xC0F38884u, 0x01A20000u, 0xC0F388A0u, 0x01A20000u, 0xC0F388A4u, 0x01A20000u,
                                   0xC0F38134u, 0x08E301A0u, 0xC0F38150u, 0x01A40004u, 0 };   /* SER11: q=417 BEZ 38870 (vstup zustava 487) */
static const ser_var_t ser_D11S[] = {
    { "S0 zaklad",               SV_NO_870 | SV_EXT_SRC, 48u, R70_T1, R7C_P43, 0, 0, 0 },
    { "TB 38150=0x01EA0000",     SV_NO_870 | SV_EXT_SRC, 48u, R70_T1, R7C_P43, 0xC0F38150u, 0x01EA0000u, 0 },
    { "TC 38884=0x022E0000",     SV_NO_870 | SV_EXT_SRC, 48u, R70_T1, R7C_P43, 0xC0F38884u, 0x022E0000u, 0 },
    { "T1c q417 bez 38870",      SV_NO_870 | SV_EXT_SRC, 48u, R70_T1, R7C_P43, 0, 0, xl_T1c },
};
static const ser_var_t ser_D12S[] = {   /* SER12: perioda pruhu = (38884 hi + 2)/70 ⇒ sweep */
    { "S0 38884 hi 488",          SV_NO_870 | SV_EXT_SRC, 48u, R70_T1, R7C_P43, 0, 0, 0 },
    { "W1 38884 hi 700",          SV_NO_870 | SV_EXT_SRC, 48u, R70_T1, R7C_P43, 0xC0F38884u, 700u << 16, 0 },
    { "W2 38884 hi 1000",         SV_NO_870 | SV_EXT_SRC, 48u, R70_T1, R7C_P43, 0xC0F38884u, 1000u << 16, 0 },
    { "W3 38884 hi 2000",         SV_NO_870 | SV_EXT_SRC, 48u, R70_T1, R7C_P43, 0xC0F38884u, 2000u << 16, 0 },
    { "W4 38884 hi 4000",         SV_NO_870 | SV_EXT_SRC, 48u, R70_T1, R7C_P43, 0xC0F38884u, 4000u << 16, 0 },
    { "W5 38884 hi 0x3FFF",       SV_NO_870 | SV_EXT_SRC, 48u, R70_T1, R7C_P43, 0xC0F38884u, 0x3FFFu << 16, 0 },
};
static const uint32_t xl_TQ[] = { 0xC0F3887Cu, 0x01B30010u, 0xC0F38878u, 0x01A40001u, 0xC0F38134u, 0x08E301A3u, 0xC0F38150u, 0x01A70004u, 0 };
static const ser_var_t ser_D13S[] = {   /* SER13 pruhy (REPORT_PRUHY_4): T-C deleny RD, T-K 38884=608, T-Q orez q=420 */
    { "S0 zaklad",                SV_NO_870 | SV_EXT_SRC, 48u, R70_T1, R7C_P43, 0, 0, 0 },
    { "TC RD 2 poloviny +5 ms",   SV_NO_870 | SV_EXT_SRC | SV_SPLIT, 48u, R70_T1, R7C_P43, 0, 0, 0 },
    { "TK 38884 hi 608",          SV_NO_870 | SV_EXT_SRC, 48u, R70_T1, R7C_P43, 0xC0F38884u, 608u << 16, 0 },
    { "TQ orez q=420",            SV_NO_870 | SV_EXT_SRC, 48u, R70_T1, R7C_P43, 0, 0, xl_TQ },
};
static const uint32_t xl_TS16[]  = { 0xC0F38880u, 0x08E80003u, 0xC0F38884u, 0x022E0000u, 0xC0F388A0u, 0x01A90000u, 0 };   /* bits 16 (p2d idx 3), 38884 hi 16·489/14−1, 388A0 hi 487·14/16−1 */
static const uint32_t xl_TS16b[] = { 0xC0F38880u, 0x08E80003u, 0xC0F38884u, 0x022E0000u, 0xC0F388A0u, 0x01A90000u, 0xC0F08064u, 0x30u, 0 };
static const ser_var_t ser_D14S[] = {
    { "S0 zaklad (umisteni 152,60)", SV_NO_870 | SV_EXT_SRC, 48u, R70_T1, R7C_P43, 0, 0, 0 },
    { "TS16 IN-B 16 bit",            SV_NO_870 | SV_EXT_SRC, 48u, R70_T1, R7C_P43, 0, 0, xl_TS16 },
    { "TS16b +08064=0x30",           SV_NO_870 | SV_EXT_SRC, 48u, R70_T1, R7C_P43, 0, 0, xl_TS16b },
};
static const ser_var_t ser_D15S[] = {
    { "S0 IN-B (umisteni 152,60)", SV_NO_870 | SV_EXT_SRC, 48u, R70_T1, R7C_P43, 0, 0, 0 },
    { "TA1 pamet→085D0→prepro→IN-A", SV_EXT_SRC | SV_TA,  48u, R70_T1, R7C_P43, 0, 0, 0 },
};
static const ser_var_t ser_D16S[] = {
    { "S0 IN-B (umisteni 152,60)", SV_NO_870 | SV_EXT_SRC, 48u, R70_T1, R7C_P43, 0, 0, 0 },
    { "TA2 TA1 + crossbar 370xx foto", SV_EXT_SRC | SV_TA | SV_TA2, 48u, R70_T1, R7C_P43, 0, 0, 0 },
};
static const ser_var_t ser_D17S[] = {
    { "S0 IN-B (umisteni 152,60)",   SV_NO_870 | SV_EXT_SRC, 48u, R70_T1, R7C_P43, 0, 0, 0 },
    { "TB1 IN-A z portu 2, p 4/10011", SV_NO_870 | SV_EXT_SRC | SV_TB, 48u, R70_T1, R7C_P43, 0, 0, 0 },
    { "TB2 IN-A z portu 2, p nativ",   SV_NO_870 | SV_EXT_SRC | SV_TB | SV_TBN, 48u, R70_T1, R7C_P43, 0, 0, 0 },
};
static const ser_var_t ser_TB1 = { "TB1 IN-A z portu 2", SV_NO_870 | SV_EXT_SRC | SV_TB, 48u, R70_T1, R7C_P43, 0, 0, 0 };
static const ser_var_t ser_DFIN = { "FIN barvy+pruhy 10 s", SV_NO_870 | SV_EXT_SRC, 240u, R70_T1, R7C_P43, 0, 0 };
static const ser_var_t ser_DBA = { "BA cerna -1535 (CPU)", SV_NO_870 | SV_EXT_SRC, 48u, R70_T1, R7C_P43, 0, 0 };
static const ser_var_t ser_DBB = { "BB cerna+WB (CPU) 10 s", SV_NO_870 | SV_EXT_SRC, 240u, R70_T1, R7C_P43, 0, 0 };
static int ser_menu = 0;
static volatile uint32_t ser_req = 0, ser_started = 0, ser_abort = 0, ser_done = 0, ser_raw_changed = 0;
static char ser_plan[8] = "";
static char ser_stat[48] = "neaktivni";
static char ser_ph[40] = ""; static volatile uint32_t ser_t_start = 0, ser_t_done = 0, ser_nv = 0;
#define SER_PH(...) snprintf(ser_ph, sizeof(ser_ph), __VA_ARGS__)
static void ser_draw(uint32_t now)   /* SER1b: indikace na LCD, ze serie zije (rl_task 10×/s, ne v menu) */
{
    if (pl_on) return;   /* PL1: prehravac kresli vlastni OSD */
    if (!(ser_on || (ser_t_done && now - ser_t_done < 30000u)) || gui_menu_shown() || !lv) return;
    uint32_t s = (now - ser_t_start) / 1000u;
    static const char sp[4] = { '|', '/', '-', '\\' };
    bmp_printf(FONT(FONT_MED, ser_on ? COLOR_YELLOW : COLOR_GREEN1, COLOR_BLACK), 10, 40, "SERIE %s %c %d:%02d   ", ser_on ? "BEZI" : "HOTOVO - vypni", sp[(now / 250u) & 3u], (int)(s / 60u), (int)(s % 60u));
    bmp_printf(FONT(FONT_MED, COLOR_WHITE, COLOR_BLACK), 10, 70, "%-40s", ser_stat);
    bmp_printf(FONT(FONT_MED, COLOR_WHITE, COLOR_BLACK), 10, 100, "%-40s", ser_ph);
}
/* souhrn v RAM, prepis celeho souboru po kazde variante (preziti zamrznuti) */
static char ser_sum[49152]; static int ser_sn = 0;
#define SP(...) do { if (ser_sn < (int)sizeof(ser_sum) - 2) { ser_sn += snprintf(ser_sum + ser_sn, sizeof(ser_sum) - ser_sn, __VA_ARGS__); \
                     if (ser_sn > (int)sizeof(ser_sum) - 2) ser_sn = (int)sizeof(ser_sum) - 2; } } while (0)
static const char *ser_fpfx = "S";   /* PL1: prehravac pise PnnSUM.TXT */
static void ser_flush(void)
{
    char fn[32]; snprintf(fn, sizeof(fn), "ML/LOGS/%s%02dSUM.TXT", ser_fpfx, ser_idx);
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
static int cap_uv10(int *uo, int *vo)   /* SER19: prumer U,V (signed, x10) svetlych px developu A|B v zachyceni ⇒ |U|+|V| */
{
    if (!cap_dev || !cap_have) return 0x7FFFFFFF;
    int32_t su = 0, sv = 0, n = 0;
    for (uint32_t o = 0; o + 3u < 2u * CAP_DEV; o += 4u) { uint8_t y = cap_dev[o + 1]; if (y > 100) { su += (int8_t)cap_dev[o]; sv += (int8_t)cap_dev[o + 2]; n++; }   /* SER20: Canon U/V = signed int8 (SER19 mel b−128) */ }
    if (!n) return 0x7FFFFFFF;
    *uo = su * 10 / n; *vo = sv * 10 / n;
    return (*uo < 0 ? -*uo : *uo) + (*vo < 0 ? -*vo : *vo);
}
static void ser_shiftx1(uint8_t *buf_c, uint32_t W, uint32_t pitch)   /* SER19: posun radku o +1 px (repack 14 bit), px0 zopakovat */
{
    static uint32_t row[2080];
    for (uint32_t r = 0; r < 2340u; r++) {
        uint16_t *w = (uint16_t *)(buf_c + r * pitch);
        for (uint32_t b = 0; b < W / 8u; b++) { uint16_t *q = w + 7u * b; uint32_t *v = row + 8u * b;
            v[0] = q[0] >> 2; v[1] = (q[0] & 3u) << 12 | q[1] >> 4; v[2] = (q[1] & 0xFu) << 10 | q[2] >> 6; v[3] = (q[2] & 0x3Fu) << 8 | q[3] >> 8;
            v[4] = (q[3] & 0xFFu) << 6 | q[4] >> 10; v[5] = (q[4] & 0x3FFu) << 4 | q[5] >> 12; v[6] = (q[5] & 0xFFFu) << 2 | q[6] >> 14; v[7] = q[6] & 0x3FFFu; }
        for (int x = (int)W - 1; x > 0; x--) row[x] = row[x - 1];
        for (uint32_t b = 0; b < W / 8u; b++) { uint16_t *q = w + 7u * b; uint32_t *v = row + 8u * b;
            q[0] = (uint16_t)(v[0] << 2 | v[1] >> 12); q[1] = (uint16_t)((v[1] & 0xFFFu) << 4 | v[2] >> 10); q[2] = (uint16_t)((v[2] & 0x3FFu) << 6 | v[3] >> 8);
            q[3] = (uint16_t)((v[3] & 0xFFu) << 8 | v[4] >> 6); q[4] = (uint16_t)((v[4] & 0x3Fu) << 10 | v[5] >> 4); q[5] = (uint16_t)((v[5] & 0xFu) << 12 | v[6] >> 2);
            q[6] = (uint16_t)((v[6] & 3u) << 14 | v[7]); }
    }
    sync_caches();
}
static uint32_t cap_stripe_runs(void)   /* SER18: kratke behy nulovych radku (<=3) = pruhy; dlouhe = tma */
{
    uint8_t *c = (cap_set == 2u && cap_l0b) ? cap_l0b : cap_l0a; if (!c || !cap_have) return 0xFFFFFFFFu;
    uint32_t runs = 0, len = 0;
    for (uint32_t r = 0; r < 2272u; r++) { uint32_t *w = (uint32_t *)(c + r * 512u), o = 0; for (int k = 0; k < 126; k++) o |= w[k];
        if (!o) len++; else { if (len && len <= 3u) runs++; len = 0; } }
    return runs;
}
static uint32_t cap_zero_rows(void)   /* SER7: nulove radky aktivni sady L0 v zachyceni (prvnich 504 B pruhu, r < 2272) */
{
    uint8_t *c = (cap_set == 2u && cap_l0b) ? cap_l0b : cap_l0a; if (!c || !cap_have) return 0xFFFFFFFFu;
    uint32_t z = 0;
    for (uint32_t r = 0; r < 2272u; r++) { uint32_t *w = (uint32_t *)(c + r * 512u), o = 0; for (int k = 0; k < 126; k++) o |= w[k]; if (!o) z++; }
    return z;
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
static int ser_ok_lv(void) { return lv && !LV_PAUSED && !RECORDING && lv_dispsize == 1 && !gui_menu_shown() && PL_HW_ON; }   /* PL87 */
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
static void ser_variant(const ser_var_t *v)
{
    ser_vi++;
    snprintf(ser_stat, sizeof(ser_stat), "V%X/%d %s", (unsigned)ser_vi, (int)ser_nv, v->name); SER_PH("priprava");
    if (!ser_wait_lv(15000)) { SP("V%X %s: NEPROVEDENO (LV neni pripraveno 15 s)\n", (unsigned)ser_vi, v->name); ser_abort = 1; ser_flush(); return; }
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
    else have_src = e39_fill();
    uint32_t crc0 = ser_src_crc();
    pf_base_pre = pf_take(pf_pre); pf_have = 1;
    RegisterEDmacCompleteCBR(E18_CH, e2_rd_done, 0);
    e2_rows_i = 0; e3_done = 0; d4_n = 0; d4_ply0 = ply_calls; e3_rdmin = 0xFFFFFFFFu; e3_rdmax = 0;
    hd_max = 0;
    uint32_t cf0 = ser_cf, cs0 = ser_cs, t_arm = (uint32_t)get_ms_clock(), tmo = v->frames * 50u + 3000u, ok = 1;
    e3_left = v->frames; e2_arm = 1;
    for (;;) {
        msleep(20);
        uint32_t now = (uint32_t)get_ms_clock();
        SER_PH("test snimek %d/%d", (int)e3_done, (int)v->frames);
        if (!pl_on && !cap_have && e3_done >= v->frames / 2u && e3_left) ser_capture();
        if (pl_on && pl_quit && e3_left > 2u) e3_left = 2u;   /* PL1: konec prehravani ⇒ dobehnout 2 snimky a normalni uklid */
        if (e2_state == 3u && !e3_left) {   /* posledni snimek hotov ⇒ 4 snimky developu po testu (jako PLAY43) */
            uint32_t tw = now; while (e2_rows_i < 4u && (uint32_t)get_ms_clock() - tw < 600u) msleep(20);
            break;
        }
        if (now - t_arm > tmo) { ok = 0; ser_emergency(); break; }
        if (pl_nat && !e3_done && now - t_arm > 4000u) {   /* PL87: v nativu se test nerozbehl ⇒ nouzovy uklid (jinak timeout ~hodiny) */
            SP("NATIV: test nenabehl za 4 s | e2_arm %d e2_state %d e6_first %d kick %d | 2D324+18 %x\n", (int)e2_arm, (int)e2_state, (int)e6_first, (int)e2_kick, (unsigned)MEM(0x0002D324u + 0x18u));
            ok = 0; ser_emergency(); break; }
        if (pl_on && pl_shut) { ok = 0; break; }   /* PL24: vypinani — smerovani uz zrusil deinit (ser_emergency) */
    }
    uint32_t t_end = (uint32_t)get_ms_clock(), dt = t_end - t_arm; if (!dt) dt = 1;
    UnregisterEDmacCompleteCBR(E18_CH);
    e38_cont = 0;
    /* verdikt — PRED e2_write (ten nuluje citace) */
    uint32_t n = d4_n < D4_N ? d4_n : D4_N, fl_lo1 = 0, fl_hi1 = 0, rd_ok = 0;
    for (uint32_t i = 0; i < n; i++) { if ((d4_fl[i] & 0xFFFFu) == 1u) fl_lo1++; if ((d4_fl[i] >> 16) == 1u) fl_hi1++; if (d4_rd[i] != 0xFFFFFFFFu) rd_ok++; }
    uint32_t crc1 = ser_src_crc(), hdm = hd_max, set = e43_set, sub42 = e42_sub, ab = e38_ab, c4 = ser_ch4_seen, alt = ser_alt_sub, ok11 = e11_ok, to11 = e11_to, sub12 = e12_sub;
    uint32_t c1 = (uint32_t)shamem_read(0xC0F05024u), p_ok = (MEM(0x0002D324u + 0x24u) == ser_bp1 && MEM(0x0002D324u + 0x28u) == ser_bp2);
    SER_PH("zapis logu");
    if (pl_on) { e12_n = 0; e12_sub = 0; pf_have = 0; } else e2_write();   /* PL1: prehravac bez logu E2 */
    e2_state = 0; e2_arm = 0; e39_buf = 0; e6_bounce_req = 0; pf_have = 0;
    /* zachycene obrazy (az ted, mimo test) */
    if (cap_have && !pl_on) {
        ser_wfile("L.BIN", cap_l0a, cap_l0a ? CAP_L0 : 0, cap_l0b, cap_l0b ? CAP_L0 : 0);
        if (cap_dev) ser_wfile("D.BIN", cap_dev, 2u * CAP_DEV, 0, 0);
        if (cap_v && cap_vsz) ser_wfile("C.422", cap_v, cap_vsz, 0, 0);
    }
    /* meta: MB1 po snimcich + denik zapisu */
    if (!pl_on) {   static char mb[8192]; int m = 0;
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
    ser_flush();
    /* uklid LV: reinit + kontrola, pri zamoreni 2. pokus, pak ABORT */
    ser_fl = 0; ser_xreg = 0; ser_xl = 0;
    if (pl_on && pl_shut) { ser_fl = 0; ser_xreg = 0; ser_xl = 0; return; }   /* PL24: pri vypinani zadny reinit LV */
    if (pl_on && pl_release_hook) pl_release_hook();
    SER_PH("reinit LV + kontrola");
    int b1 = ser_bounce(), h = pl_on ? (ck_fps10 = 0, ck_frozen = 0, ck_rows = 0, ck_p = 1, ck_ot = 0, 1) : ser_check();   /* PL7: prehravac bez 3,5 s kontroly (7/7 behu LV CISTE na 1. pokus) */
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
static void ser_series(const char *nm, const ser_var_t *vv, int nn)
{
    ser_t0(nm);
    for (int k = 0; k < nn && !ser_abort; k++) ser_variant(&vv[k]);
}
static void ser_malloc_test(const char *tag)
{
    static const uint32_t sz[3] = { 2621440u, 8912896u, 16777216u };
    SER_PH("malloc test %s", tag); SP("MALLOC %s:", tag);
    for (int k = 0; k < 3; k++) { void *p = malloc(sz[k]); SP(" %d kB=%x", (int)(sz[k] >> 10), (unsigned)p); if (p) free(p); msleep(50); }
    SP("\n"); ser_flush();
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
/* ── C: pasivne MLV (hlavicky, spanning, rychlost cteni) ── */
typedef struct ser_mlv_s { char path[48]; uint32_t size, ts, span; uint16_t xr, yr; uint32_t vcls, nv, voff[32], vsz[32]; uint8_t mk; } ser_mlv_t;   /* PL74: mk = oznaceni v galerii (jde se seznamem pri razeni) */
#define SER_MLV_N 4096   /* PL74: jen pojistka; seznam je dynamicky (malloc, kapacita ×2, ~330 B/klip) */
static ser_mlv_t *ser_mlv = 0; static int ser_nmlv = 0, ser_mlv_cap = 0, ser_mlv_total = 0;   /* PL1: 8 → 32; PL74: dynamicky = vsechny klipy na karte; total = vsech .MLV */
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
            ser_mlv[slot].size = ff.size; ser_mlv[slot].ts = ff.timestamp; ser_mlv[slot].span = 0; ser_mlv[slot].mk = 0; ser_mlv[slot].xr = ser_mlv[slot].yr = 0;
        } while (FIO_FindNextEx(e, &ff) == 0);
        FIO_FindClose(e);
    } while (FIO_FindNextEx(d, &fd) == 0);
    FIO_FindClose(d);
}
static void ser_mlv_head(ser_mlv_t *m, uint8_t *buf)   /* buf = nekesovany, >= 64 kB */
{
    char m00[56]; uint32_t sz;
    snprintf(m00, sizeof(m00), "%s", m->path); m00[0] = 'B'; { int l = strlen(m00); m00[l - 3] = 'M'; m00[l - 2] = '0'; m00[l - 1] = '0'; }
    m->span = (FIO_GetFileSize(m00, &sz) == 0) ? sz : 0;
    SP("C %s %d kB ts %x | M00 na B: %d kB\n", m->path, (int)(m->size >> 10), (unsigned)m->ts, (int)(m->span >> 10));
    FILE *f = FIO_OpenFile(m->path, O_RDONLY | O_SYNC); if (!f) { SP("C   nelze otevrit\n"); return; }
    uint32_t fo = 0, bo = 0; int got = FIO_ReadFile(f, buf, 65536), nb = 0, nvidf = 0;
    m->nv = 0; if (got >= 64) m->vcls = *(uint16_t *)(buf + 32);   /* MLVI videoClass (0x20 = LJ92) */
    SP("C   bloky:");
    while (nb < 48 && got > 0 && fo + 32u <= m->size) {
        if (fo + 32u > bo + (uint32_t)got) {   /* hlavicka mimo nacteny kus ⇒ docist od fo */
            if (FIO_SeekSkipFile(f, (int64_t)fo, SEEK_SET) != (int64_t)fo) { SP(" [seek selhal %x]", (unsigned)fo); break; }
            bo = fo; got = FIO_ReadFile(f, buf, 65536); if (got < 32) break;
        }
        uint8_t *h = buf + (fo - bo);
        uint32_t bs = *(uint32_t *)(h + 4); char ty[5]; memcpy(ty, h, 4); ty[4] = 0;
        if (bs < 16u || bs > 0x4000000u) { SP(" [%s spatna velikost %x @%x]", ty, (unsigned)bs, (unsigned)fo); break; }
        SP(" %s:%x", ty, (unsigned)bs);
        if (!strcmp(ty, "RAWI")) { m->xr = *(uint16_t *)(h + 16); m->yr = *(uint16_t *)(h + 18);
            SP("(%dx%d ri:", m->xr, m->yr); for (int k = 0; k < 12; k++) SP(" %x", (unsigned)*(uint32_t *)(h + 20 + 4 * k)); SP(")"); }
        if (!strcmp(ty, "VIDF") && m->nv < 32u) { uint32_t fs = *(uint32_t *)(h + 28); m->voff[m->nv] = fo + 32u + fs; m->vsz[m->nv] = bs - 32u - fs; m->nv++; }
        if (!strcmp(ty, "VIDF") && nvidf < 3) { SP("(@%x fr %d crop %d,%d pan %d,%d fs %d)", (unsigned)fo, (int)*(uint32_t *)(h + 16), *(uint16_t *)(h + 20), *(uint16_t *)(h + 22),
                                          *(uint16_t *)(h + 24), *(uint16_t *)(h + 26), (int)*(uint32_t *)(h + 28)); }
        if (!strcmp(ty, "VIDF")) nvidf++;
        nb++; fo += bs;
        if (nvidf >= 32) break;
    }
    SP("\n");
    FIO_CloseFile(f);
}
static volatile uint32_t rd_bytes[2], rd_ms[2], rd_done[2]; static volatile int rd_err[2], rd_last[2];
typedef struct { const char *path; uint8_t *buf; uint32_t lim; int id; } rd_arg_t;
static rd_arg_t rd_args[2];
static void ser_rd_task(void *p)
{
    rd_arg_t *a = (rd_arg_t *)p; uint32_t t0 = (uint32_t)get_ms_clock(), tot = 0;
    FILE *f = FIO_OpenFile(a->path, O_RDONLY | O_SYNC); int r0 = 0x7FFFFFFF;
    if (f) { while (tot < a->lim) { int r = FIO_ReadFile(f, a->buf, 1048576); if (r0 == 0x7FFFFFFF) r0 = r; if (r != 1048576) { rd_last[a->id] = r; if (r <= 0) break; } tot += (uint32_t)r; } FIO_CloseFile(f); }
    rd_err[a->id] = f ? r0 : -1000;   /* SER2: diagnostika (SER1: B = 0 B) */
    rd_bytes[a->id] = tot; rd_ms[a->id] = (uint32_t)get_ms_clock() - t0; rd_done[a->id] = 1;
}
static void ser_rd_small(const char *path)   /* SER3: B: po mensich blocich — kde a s jakym navratem cteni konci */
{
    uint8_t *b = (uint8_t *)((uint32_t)cap_l0b | 0x40000000u); uint32_t t0 = (uint32_t)get_ms_clock(), tot = 0; int last = 0, n = 0;
    FILE *f = FIO_OpenFile(path, O_RDONLY | O_SYNC);
    if (f) { while (tot < (32u << 20)) { int r = FIO_ReadFile(f, b, 262144); n++; last = r; if (r <= 0) break; tot += (uint32_t)r; } FIO_CloseFile(f); }
    SP("CTENI B 256k: f %x | %d B v %d ctenich za %d ms | posledni navrat %d\n", (unsigned)f, (int)tot, n, (int)((uint32_t)get_ms_clock() - t0), last); ser_flush();
}
static void ser_rd(const char *pa, const char *pb, uint32_t lim, const char *tag)
{
    uint8_t *ba = (uint8_t *)((uint32_t)cap_l0a | 0x40000000u), *bb = (uint8_t *)((uint32_t)cap_l0b | 0x40000000u);
    rd_done[0] = rd_done[1] = 1; rd_bytes[0] = rd_bytes[1] = 0; rd_ms[0] = rd_ms[1] = 0; rd_err[0] = rd_err[1] = 0; rd_last[0] = rd_last[1] = 0x7FFFFFFF;
    uint32_t t0 = (uint32_t)get_ms_clock(); SER_PH("cteni %s", tag);
    if (pa) { rd_args[0] = (rd_arg_t){ pa, ba, lim, 0 }; rd_done[0] = 0; task_create("ser_rdA", 0x1e, 0x1000, ser_rd_task, &rd_args[0]); }
    if (pb) { rd_args[1] = (rd_arg_t){ pb, bb, lim, 1 }; rd_done[1] = 0; task_create("ser_rdB", 0x1e, 0x1000, ser_rd_task, &rd_args[1]); }
    while ((!rd_done[0] || !rd_done[1]) && (uint32_t)get_ms_clock() - t0 < 60000u) msleep(20);
    uint32_t dt = (uint32_t)get_ms_clock() - t0; if (!dt) dt = 1;
    SP("CTENI %s [%s | %s] err %d/%d posl.cteni %d/%d: A %d B za %d ms (%d kB/s) | B %d B za %d ms (%d kB/s) | celkem %d kB/s\n", tag, pa ? pa : "-", pb ? pb : "-", rd_err[0], rd_err[1], rd_last[0], rd_last[1],
       (int)rd_bytes[0], (int)rd_ms[0], rd_ms[0] ? (int)(rd_bytes[0] / rd_ms[0]) : 0, (int)rd_bytes[1], (int)rd_ms[1], rd_ms[1] ? (int)(rd_bytes[1] / rd_ms[1]) : 0,
       (int)((rd_bytes[0] + rd_bytes[1]) / dt));
    ser_flush();
}
static void ser_c(void)
{
    snprintf(ser_stat, sizeof(ser_stat), "C: MLV hlavicky + cteni karet"); SER_PH("");
    SP("\n=== SERIE C — MLV pasivne (MA2 dekodem = dalsi build) ===\n");
    if (!cap_l0a || !cap_l0b) { SP("C: bez bufferu (alokace pri initu selhala)\n"); ser_flush(); return; }
    sync_caches();   /* bufferem pak jen DMA (nekesovany alias) */
    ser_mlv_scan();
    int single = -1, span = -1;
    for (int i = 0; i < ser_nmlv; i++) for (int j = i + 1; j < ser_nmlv; j++) if (ser_mlv[j].ts > ser_mlv[i].ts) { ser_mlv_t t = ser_mlv[i]; ser_mlv[i] = ser_mlv[j]; ser_mlv[j] = t; }
    for (int i = 0; i < ser_nmlv; i++) {   /* od nejnovejsiho */
        ser_mlv_head(&ser_mlv[i], (uint8_t *)((uint32_t)cap_l0a | 0x40000000u));
        if (ser_mlv[i].span && span < 0) span = i;
        if (!ser_mlv[i].span && single < 0 && ser_mlv[i].yr > ser_mlv[i].xr) single = i;
        ser_flush();
    }
    SP("C vyber: 1x3 jednokartovy %s | spanning %s\n", single >= 0 ? ser_mlv[single].path : "ZADNY", span >= 0 ? ser_mlv[span].path : "ZADNY");
    if (single >= 0) ser_rd(ser_mlv[single].path, 0, 96u << 20, "A jednokartovy");
    if (span >= 0) {
        static char m00[56]; snprintf(m00, sizeof(m00), "%s", ser_mlv[span].path); m00[0] = 'B'; { int l = strlen(m00); m00[l - 3] = 'M'; m00[l - 2] = '0'; m00[l - 1] = '0'; }
        ser_rd(ser_mlv[span].path, 0, 64u << 20, "spanning A samo");
        ser_rd(0, m00, 64u << 20, "spanning B samo");
        if (rd_bytes[1] >= (32u << 20)) ser_rd(ser_mlv[span].path, m00, 64u << 20, "spanning A+B paralelne");
        else { SP("C: B samo < 32 MB ⇒ zkouska 2× B s 256 kB bloky\n"); ser_rd_small(m00); }
    }
    ser_flush();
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
static uint32_t smp_pf[SMP_N], smp_pmn[SMP_N], smp_pmx[SMP_N], smp_pch[SMP_N];
static void dec_done_cbr(int *c) { dec_done_t = (uint32_t)get_us_clock(); dec_done_n++; give_semaphore(dec_sem); }
static void dec_read_cbr(int *c) { dec_rd_n++; }
static uint8_t *ser_dbuf = 0; static volatile uint32_t dec_mask, dec_wrp, dec_wrr, dec_rdp, dec_rdr;
void enter_play_mode(void); void exit_play_qr_mode(void); void force_liveview(void); int is_play_mode(void);
/* SER4: own = vlastni zamek + RD2B/WR21 (jinak presne ML mlv_play: Canon zamek + RD0A/WR2, ale zamceny TryLockem ⇒ nemuze uviznout);
 * pitch = 0 ⇒ rozteč z Setupu (W·14/8), jinak SetEDmac(WR) s off1b = pitch − xb */
static uint32_t dec_rdch = 0x2Bu, dec_wrch = 0x21u;   /* SER5: kanaly pro own = 1 */
static int dec_full = 0; static uint32_t dec_w37074 = 0;
/* SER8: stiny po Setupu (C0F37000-373FC, C0F08000-085FC, C0F13000-130FC) + aplikace seznamu {reg,val} hned po Setupu */
#define SN_N 704
static uint32_t sn_reg(int i) { return i < 256 ? 0xC0F37000u + 4u * (uint32_t)i : i < 640 ? 0xC0F08000u + 4u * (uint32_t)(i - 256) : 0xC0F13000u + 4u * (uint32_t)(i - 640); }
static uint32_t *dec_snap = 0; static uint32_t snap_play[SN_N], snap_lv[SN_N];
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
    int tl = -1; for (int k = 0; k < 50; k++) { tl = RES_TRYLOCK(lock); if (tl == 0 || tl == 1) break; msleep(1); }
    *tl_out = tl;
    if (tl != 0 && tl != 1) { DeleteMemorySuite(su); return -13; }
    uint32_t m14 = MEM(0x31314u), m24 = MEM(0x31324u), m28 = MEM(0x31328u);
    if (own == 1) { MEM(0x31314u) = (uint32_t)dec_lock; MEM(0x31324u) = dec_rdch; MEM(0x31328u) = dec_wrch; }
    if (own == 2) MEM(0x31328u) = dec_wrch;   /* SER6 T1: Canon zamek + RD 0x0A, jen WR kanal */
    uint32_t wr = MEM(0x31328u), rd = MEM(0x31324u);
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
    {   uint32_t wb = (wr >> 4 == 0 ? 0xC0F04000u : wr >> 4 == 1 ? 0xC0F26000u : 0xC0F30000u) + ((wr & 0xFu) << 8);
        uint32_t rb = (rd >> 4 == 0 ? 0xC0F04000u : rd >> 4 == 1 ? 0xC0F26000u : 0xC0F30000u) + ((rd & 0xFu) << 8);
        dec_mask = MEM(0x3131Cu); dec_wrp = MEM(wb + 8u); dec_wrr = MEM(wb); dec_rdp = MEM(rb + 8u); dec_rdr = MEM(rb); }
    DEC_CLEANUP();
    MEM(0x31314u) = m14; MEM(0x31324u) = m24; MEM(0x31328u) = m28;
    p0_take(2);
    *lk_out = ((uint32_t *)lock)[1];                              /* 2 = zamceno, 3 = volno */
    DeleteMemorySuite(su);
    *t_us = r == 0 ? dec_done_t - t0 : t1 - t0; *err_out = err;
    return r;
}
static uint32_t ds_max, ds_avg, ds_crc;
static void ser_dstat(uint8_t *dst_unc, uint32_t W, uint32_t pitch, char *o, int on)   /* vzorky 14 bit (a, h) ve 3 radcich + crc */
{
    int n = 0; uint32_t crc = 0x5EED, gmx = 0, gs = 0, gc = 0;
    for (uint32_t r = 0; r < 2340u; r += 9u) { volatile uint32_t *w = (volatile uint32_t *)(dst_unc + r * pitch); for (uint32_t k = 0; k < W * 14u / 32u; k += 7u) crc = ((crc << 5) | (crc >> 27)) ^ w[k]; }
    n += snprintf(o + n, on - n, "crc %x |", (unsigned)crc);
    static const uint32_t rr[3] = { 100u, 1170u, 2200u };
    for (int q = 0; q < 3; q++) {
        uint32_t mn = 0xFFFF, mx = 0, sm = 0, c = 0;
        for (uint32_t b = 0; b < W / 8u; b += 4u) {
            struct raw_pixblock *pb = (struct raw_pixblock *)(dst_unc + rr[q] * pitch + b * 14u);
            uint32_t v1 = pb->a, v2 = pb->h;
            if (v1 < mn) mn = v1; if (v1 > mx) mx = v1; if (v2 < mn) mn = v2; if (v2 > mx) mx = v2; sm += v1 + v2; c += 2;
        }
        if (mx > gmx) gmx = mx; gs += sm; gc += c;
        n += snprintf(o + n, on - n, " r%d min %d max %d avg %d", (int)rr[q], (int)mn, (int)mx, c ? (int)(sm / c) : 0);
    }
    ds_max = gmx; ds_avg = gc ? gs / gc : 0; ds_crc = crc;
}
/* referencni obraz (offline lj92_decode, SER3 S00D0.LJ): hodnoty 2006..3390 ⇒ „data vypadaji spravne“ = max <= 6000 a avg 1950..4000 */
#define DS_GOOD() (ds_max <= 6000u && ds_avg >= 1950u && ds_avg <= 4000u)
static int ser_dread(ser_mlv_t *m, uint32_t k, uint8_t *src_unc, uint32_t *ms)
{
    uint32_t t0 = (uint32_t)get_ms_clock();
    FILE *f = FIO_OpenFile(m->path, O_RDONLY | O_SYNC); if (!f) return -1;
    int r = -2;
    if (FIO_SeekSkipFile(f, (int64_t)m->voff[k], SEEK_SET) == (int64_t)m->voff[k]) r = FIO_ReadFile(f, src_unc, m->vsz[k]);
    FIO_CloseFile(f);
    *ms = (uint32_t)get_ms_clock() - t0;
    return r;
}
static int ser_dtry(const char *tag, uint8_t *src, uint32_t sz, uint8_t *dst, uint32_t W, uint32_t H, int own, uint32_t pitch)   /* 1 pokus + zapis */
{
    static char st[256]; uint32_t tus, lk; int err, tl;
    SER_PH("%s dekod (zamrzne: baterka)", tag); ser_flush();
    memset(dst, 0, D_PITCH * D_ROWS);
    int dr = ser_decode(src, sz, dst, W, H, own, pitch, &tus, &err, &tl, &lk);
    uint32_t pp = pitch ? pitch : W * 14u / 8u;
    ser_dstat(dst, W, pp, st, sizeof(st));
    int good = (dr == 0) && dec_mask == 0u;   /* SER5: hotovo + vsechny bity masky (WR/RD/JPCORE) — rozsah hodnot zavisi na klipu (SER4) */
    SP("%s P0 5008/5010/521C/4F328 pred %x %x %x %x | po Setup %x %x %x %x | po Cleanup %x %x %x %x\n", tag,
       (unsigned)p0v[0][0], (unsigned)p0v[0][1], (unsigned)p0v[0][2], (unsigned)p0v[0][3], (unsigned)p0v[1][0], (unsigned)p0v[1][1], (unsigned)p0v[1][2], (unsigned)p0v[1][3],
       (unsigned)p0v[2][0], (unsigned)p0v[2][1], (unsigned)p0v[2][2], (unsigned)p0v[2][3]);
    SP("%s [%s zamek, RD %x WR %x, roztec %d, PLAY_MODE %d lv %d]: navrat %d za %d us | err %d | TryLock %d | zamek po %d | maska %x | WR ptr %x bezi %d | RD ptr %x bezi %d\n%s data: %s ⇒ %s\n",
       tag, own == 1 ? (dec_full ? "VLASTNI+9:0" : "VLASTNI") : own == 2 ? "CANON+WR" : "CANON", (unsigned)(own == 1 ? dec_rdch : MEM(0x31324u)), (unsigned)(own ? dec_wrch : MEM(0x31328u)), (int)pp, is_play_mode() ? 1 : 0, lv ? 1 : 0, dr, (int)tus, err, tl, (int)lk, (unsigned)dec_mask, (unsigned)dec_wrp, (int)(dec_wrr & 1u),
       (unsigned)dec_rdp, (int)(dec_rdr & 1u), tag, st, good ? "DOBEHL (maska 0)" : "NEDOBEHL");
    { char fn[32]; snprintf(fn, sizeof(fn), "ML/LOGS/S%02d%s.RAW", ser_idx, tag); FILE *f = FIO_CreateFile(fn); if (f) { FIO_WriteFile(f, dst, pp * 2340u); FIO_CloseFile(f); } }
    ser_flush();
    return good;
}
static void ser_place(uint8_t *dst, uint32_t from, uint32_t xoff, uint32_t yoff)   /* SER14: snimek (rozteč from) na pozici MLV crop (xoff B, yoff r.) v radku 3640 B, od spodu */
{
    for (int r = 2341; r >= 0; r--) {
        volatile uint32_t *d = (volatile uint32_t *)(dst + (uint32_t)r * D_PITCH);
        int sr = r - (int)yoff;
        if (sr < 0 || sr >= 2340) { for (uint32_t k = 0; k < D_PITCH / 4u; k++) d[k] = 0; continue; }
        uint8_t tmp[3360] __attribute__((aligned(4)));
        memcpy(tmp, (void *)(dst + (uint32_t)sr * from), from);
        for (uint32_t k = 0; k < D_PITCH / 4u; k++) d[k] = 0;
        memcpy((void *)((uint8_t *)d + xoff), tmp, from);
    }
}
static void ser_repitch(uint8_t *dst, uint32_t from, uint32_t to)   /* rozteč from → to na miste (od spodu), mezera = 0 */
{
    if (to < from) {   /* SER9: zmenseni roztece — kopirovat od zacatku */
        for (uint32_t r = 0; r < 2340u; r++) { volatile uint32_t *d = (volatile uint32_t *)(dst + r * to), *sr = (volatile uint32_t *)(dst + r * from); for (uint32_t k = 0; k < to / 4u; k++) d[k] = sr[k]; }
        return;
    }
    for (int r = 2339; r >= 0; r--) {   /* cil > zdroj ⇒ kopirovat od konce radku po 32b slovech */
        volatile uint32_t *d = (volatile uint32_t *)(dst + r * to), *sr = (volatile uint32_t *)(dst + r * from);
        for (int k = (int)(from / 4u) - 1; k >= 0; k--) d[k] = sr[k];
        for (uint32_t k = from / 4u; k < to / 4u; k++) d[k] = 0;
    }
}
static int ser_back_to_lv(void)
{
    exit_play_qr_mode();
    uint32_t t = (uint32_t)get_ms_clock();
    while ((!lv || LV_PAUSED) && (uint32_t)get_ms_clock() - t < 6000u) msleep(100);
    if (!lv) { force_liveview(); t = (uint32_t)get_ms_clock(); while (!lv && (uint32_t)get_ms_clock() - t < 6000u) msleep(100); }
    msleep(2000);
    return lv ? 1 : 0;
}
/* SER6: CPU uprava dekodovaneho snimku (14 bit raw_pixblock, RGGB R na (0,0)): mode 1 = cerna −1535 (2047→512),
 * mode 2 = (v−512)·g + 512 po mode 1 (WB gray-world z P1.RAW: gR 2,12 gB 1,81 ⇒ ×1024: 2171 / 1853) */
static uint32_t xf_pitch = D_PITCH, xf_gr = 2171u, xf_gb = 1853u;   /* SER20: zisky R/B ×1024 pro mode 4 */
static void ser_xform(uint8_t *buf_c, uint32_t W, int mode)
{
    sync_caches();
    for (uint32_t r = 0; r < 2340u; r++) {
        uint16_t *w = (uint16_t *)(buf_c + r * xf_pitch);
        for (uint32_t b = 0; b < W / 8u; b++, w += 7) {
            uint32_t v[8];
            v[0] = w[0] >> 2; v[1] = (w[0] & 3u) << 12 | w[1] >> 4; v[2] = (w[1] & 0xFu) << 10 | w[2] >> 6; v[3] = (w[2] & 0x3Fu) << 8 | w[3] >> 8;
            v[4] = (w[3] & 0xFFu) << 6 | w[4] >> 10; v[5] = (w[4] & 0x3FFu) << 4 | w[5] >> 12; v[6] = (w[5] & 0xFFFu) << 2 | w[6] >> 14; v[7] = w[6] & 0x3FFFu;
            for (int k = 0; k < 8; k++) {
                int32_t x = (int32_t)v[k];
                if (mode == 1) x -= 1535;
                else if (mode == 4) { uint32_t g = (r & 1u) ? ((k & 1) ? xf_gb : 1024u) : ((k & 1) ? 1024u : xf_gr); x = ((x - 2047) * (int32_t)g) / 1024 + 2047; }
                else if (mode == 3) { uint32_t g = (r & 1u) ? ((k & 1) ? 1853u : 1024u) : ((k & 1) ? 1024u : 2171u); x = ((x - 2047) * (int32_t)g) / 1024 + 2047; }
                else { uint32_t g = (r & 1u) ? ((k & 1) ? 1853u : 1024u) : ((k & 1) ? 1024u : 2171u); x = ((x - 512) * (int32_t)g) / 1024 + 512; }
                if (x < 0) x = 0; if (x > 16383) x = 16383; v[k] = (uint32_t)x;
            }
            w[0] = (uint16_t)(v[0] << 2 | v[1] >> 12); w[1] = (uint16_t)((v[1] & 0xFFFu) << 4 | v[2] >> 10); w[2] = (uint16_t)((v[2] & 0x3FFu) << 6 | v[3] >> 8);
            w[3] = (uint16_t)((v[3] & 0xFFu) << 8 | v[4] >> 6); w[4] = (uint16_t)((v[4] & 0x3Fu) << 10 | v[5] >> 4); w[5] = (uint16_t)((v[5] & 0xFu) << 12 | v[6] >> 2);
            w[6] = (uint16_t)((v[6] & 3u) << 14 | v[7]);
        }
    }
    sync_caches();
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
static int dlv_amask = 0; static const uint32_t *dlv_ap = 0; static int dlv_rec = 0; static int dlv_ch4 = 0;
static int dlv_cart = 0;   /* SER26 T-C1: 1 Flicker 2D1C0, 2 WbInteg 2D2C0, 4 ObInteg 2D1C8, 8 Af 2D240 — enable priznaky Cartridge StartPath vynulovat za dekodu */
static const uint32_t cart_a[4] = { 0x2D1C0u, 0x2D2C0u, 0x2D1C8u, 0x2D240u };   /* SER25 T-C2: WR4 (Flicker) z conn 0 (PACK32) pryc za dekodu */
static uint32_t dlv_fill = 0;   /* SER13: vypln bufferu pred dekodem; registry navic vyrazene ze START/STOP kopie */   /* SER8: 1 = rozdily C0F37, 2 = C0F08, 4 = C0F13 (hodnoty z prehravani po Setupu) */
static int ser_dlv(const char *tag, ser_mlv_t *m, uint32_t k, uint8_t *src, uint8_t *dst, int sup, int w74, uint32_t ref_crc, int quiet)
{
    uint32_t W = m->xr, H = m->yr, rms, tus, lk; int err, tl;
    if (ser_dread(m, k, src, &rms) != (int)m->vsz[k]) { SP("%s: cteni selhalo\n", tag); return 0; }
    uint32_t c4 = 0, w12 = 0; for (int q = 0; q < 20; q++) { if (MEM(0xC0F04400u) & 1u) c4++; if (MEM(0xC0F26200u) & 1u) w12++; msleep(1); }
    int rawlv = raw_lv_is_enabled();
    if (rawlv || c4 || w12) { SP("%s: HRADLO raw_lv %d ch4 %d WR12 %d ⇒ nedekoduji\n", tag, rawlv, (int)c4, (int)w12); ser_flush(); return 0; }
    uint32_t sv[9]; for (int q = 0; q < 9; q++) sv[q] = (uint32_t)shamem_read(dlv_r[q]);
    dec_sup_build(dec_sup_stop, 0xFF95C360u); dec_sup_build(dec_sup_start, 0xFF95C2F8u);
    if (!quiet) { SER_PH("%s dekod v LV (zamrzne: baterka)", tag); ser_flush(); }
    memset(dst, (int)(dlv_fill & 0xFFu), 3360u * 2340u);
    { uint32_t c = ser_cs, t = (uint32_t)get_ms_clock(); while (ser_cs == c && (uint32_t)get_ms_clock() - t < 200u) msleep(1); }   /* start hned po STOP */
    uint32_t n0 = dec_sup_n, s0 = ser_cs;
    static uint32_t ap_save[SN_N];
    dec_ap_n = 0;
    if (dlv_ap) for (const uint32_t *xp = dlv_ap; xp[0] && dec_ap_n < SN_N; xp += 2) {   /* SER9: explicitni seznam */
        dec_ap_r[dec_ap_n] = xp[0]; dec_ap_v[dec_ap_n] = xp[1]; ap_save[dec_ap_n] = (uint32_t)shamem_read(xp[0]); dec_ap_n++;
    }
    if (dlv_amask) for (int i = 0; i < SN_N; i++) {
        int blk = i < 256 ? 1 : i < 640 ? 2 : 4;
        uint32_t r = sn_reg(i);
        if (!(dlv_amask & blk) || r == 0xC0F08090u || snap_play[i] == snap_lv[i]) continue;
        dec_ap_r[dec_ap_n] = r; dec_ap_v[dec_ap_n] = snap_play[i]; ap_save[dec_ap_n] = snap_lv[i]; dec_ap_n++;
    }
    int apn = dec_ap_n;
    uint32_t c4m = MEM(0xC0F05010u), c4s = (uint32_t)shamem_read(0xC0F05010u), c4run0 = MEM(0xC0F04400u) & 1u;
    if (dlv_ch4 == 1) ConnectWriteEDmac(4u, 0x1Fu);
    if (dlv_ch4 == 2) { if (MEM(0xC0F04400u) & 1u) AbortEDmac(4u); ConnectWriteEDmac(4u, 0x1Fu); }
    uint32_t cart_sv[4]; for (int q = 0; q < 4; q++) cart_sv[q] = MEM(cart_a[q]);
    for (int q = 0; q < 4; q++) if (dlv_cart & (1 << q)) MEM(cart_a[q]) = 0;
    dec_sup = (uint32_t)sup; dec_w37074 = w74 ? sv[6] : 0;
    if (dlv_rec && m15_buf) { m15_n = 0; m15_t0 = (uint32_t)get_ms_clock(); ser_rec = 1; }
    dec_rdch = 0x2Bu; dec_wrch = 0x21u; dec_full = 0;
    int dr = ser_decode(src, m->vsz[k], dst, W, H, 1, 0, &tus, &err, &tl, &lk);
    ser_rec = 0;
    uint32_t cart_po[4]; for (int q = 0; q < 4; q++) cart_po[q] = MEM(cart_a[q]);
    for (int q = 0; q < 4; q++) if (dlv_cart & (1 << q)) MEM(cart_a[q]) = cart_sv[q];
    if (dlv_cart || !quiet) SP("%s: cartridge maska %x | pred Flicker %x WbInteg %x ObInteg %x Af %x | za dekodu %x %x %x %x\n", tag, dlv_cart,
       (unsigned)cart_sv[0], (unsigned)cart_sv[1], (unsigned)cart_sv[2], (unsigned)cart_sv[3], (unsigned)cart_po[0], (unsigned)cart_po[1], (unsigned)cart_po[2], (unsigned)cart_po[3]);
    uint32_t c4run1 = MEM(0xC0F04400u) & 1u, c4p = MEM(0xC0F04408u);
    if (dlv_ch4) ConnectWriteEDmac(4u, c4s);   /* zpet (stin; ML slurp ho pri raw ON prepoji sam) */
    if (dlv_ch4 || !quiet) SP("%s: ch4 5010 MMIO %x stin %x | ch4 bezi pred %d po %d ptr %x | ch4fix %d\n", tag, (unsigned)c4m, (unsigned)c4s, (int)c4run0, (int)c4run1, (unsigned)c4p, dlv_ch4);
    for (int q = 0; q < apn; q++) EngDrvOut(dec_ap_r[q], ap_save[q]);   /* SER8: LV hodnoty zpet */
    dec_ap_n = 0;
    for (int q = 0; q < 8; q++) EngDrvOut(dlv_r[q], sv[q]);   /* obnova stinu (08090 nechat 0x80000000), az pak vypnout podvrh */
    dec_sup = 0; dec_w37074 = 0;
    uint32_t nsup = dec_sup_n - n0, nstop = ser_cs - s0;
    static char st[256]; ser_dstat(dst, W, 3360u, st, sizeof(st));
    uint32_t fcrc = 0x5EED, fill_b = 0, fill_n = 0;   /* SER13: crc celeho bufferu + kolik bajtu 4..13 bloku zustalo vyplni */
    { volatile uint32_t *wv = (volatile uint32_t *)dst; for (uint32_t k = 0; k < 3360u * 2340u / 4u; k++) fcrc = ((fcrc << 5) | (fcrc >> 27)) ^ wv[k]; }
    if (dlv_fill) for (uint32_t r = 0; r < 2340u; r += 97u) for (uint32_t b = 0; b < 240u; b++) for (uint32_t q = 4; q < 14u; q++) { fill_n++; if (dst[r * 3360u + b * 14u + q] == (uint8_t)dlv_fill) fill_b++; }
    int good = (dr == 0) && dec_mask == 0u && (!ref_crc || ds_crc == ref_crc);
    if (!quiet) {
        SP("%s [LV, RD2B/WR21, podvrh08090 %d, 37074 po Setup %d, aplikovano z prehravani %d reg (maska %d)]: navrat %d za %d us | TryLock %d | zamek po %d | maska %x | WR ptr %x | podvrh listu %d (ROM %d) za %d STOPu\n",
           tag, sup, w74, apn, dlv_amask, dr, (int)tus, tl, (int)lk, (unsigned)dec_mask, (unsigned)dec_wrp, (int)nsup, (int)dec_sup_rom, (int)nstop);
        SP("%s stiny pred:", tag); for (int q = 0; q < 9; q++) SP(" %x=%x", (unsigned)(dlv_r[q] & 0xFFFFFu), (unsigned)sv[q]);
        SP("\n%s crc celeho bufferu %x | vypln %x: bajtu 4-13 bloku stale vyplni %d/%d\n", tag, (unsigned)fcrc, (unsigned)dlv_fill, (int)fill_b, (int)fill_n);
        SP("%s data: %s | crc %s ref %x ⇒ %s\n", tag, st, ds_crc == ref_crc ? "=" : "≠", (unsigned)ref_crc, good ? "SPRAVNE (bitove = prehravani)" : "SPATNE");
        { char fn[32]; snprintf(fn, sizeof(fn), "ML/LOGS/S%02d%s.RAW", ser_idx, tag); FILE *f = FIO_CreateFile(fn); if (f) { FIO_WriteFile(f, dst, 3360u * 2340u); FIO_CloseFile(f); } }
        int b = ser_bounce(), h = ser_check(); SP("%s po reinitu (%s): fps10 %d %s ⇒ %s\n", tag, b ? "ok" : "SELHAL", (int)ck_fps10, ck_frozen ? "STOJI" : "zive", h ? "LV CISTE" : "LV ZAMORENE");
        if (!h) { ser_bounce(); if (!ser_check()) { ser_abort = 1; SP("%s: LV nezije ⇒ ABORT\n", tag); } }
        ser_flush();
    } else SP(" %d:%d/%d/%d/%s", (int)k, (int)rms, (int)tus, dr, dec_mask ? "m" : "ok");
    return good;
}
static void ser_d_old6(void)
{
    snprintf(ser_stat, sizeof(ser_stat), "D: HW dekoder MLV"); SER_PH("vyber klipu");
    SP("\n=== SERIE D (SER6) — WR kanal (T1/T2) v prehravani, pak pruhy (PA/PB/PC) a barva (BC/BA/BB) na dekodovanem snimku ===\n");
    if (!ser_nmlv) ser_mlv_scan();
    int sel = -1;
    for (int i = 0; i < ser_nmlv; i++) { if (!ser_mlv[i].nv) ser_mlv_head(&ser_mlv[i], (uint8_t *)((uint32_t)cap_l0a | 0x40000000u)); if (ser_mlv[i].nv && (ser_mlv[i].vcls & 0x20u) && sel < 0) sel = i; }
    if (sel < 0) { SP("D: zadny LJ92 klip s VIDF\n"); ser_flush(); return; }
    ser_mlv_t *m = &ser_mlv[sel];
    SP("D klip %s %dx%d videoClass %x VIDF %d (0: @%x %d B)\n", m->path, m->xr, m->yr, (unsigned)m->vcls, (int)m->nv, (unsigned)m->voff[0], (int)m->vsz[0]);
    if (!ser_dbuf) ser_dbuf = malloc(15u << 20);
    SP("D malloc 15 MB = %x\n", (unsigned)ser_dbuf); ser_flush();
    if (!ser_dbuf) return;
    uint8_t *src = (uint8_t *)((((uint32_t)ser_dbuf + 0xFFFu) & ~0xFFFu) | 0x40000000u), *dst = src + (5u << 20);
    sync_caches();
    uint32_t W = m->xr, H = m->yr, rms, tus, lk; int err, tl;
    if (W > 2080u || H > 2340u || !W || !H) { SP("D: rozmery mimo (W %d H %d)\n", (int)W, (int)H); ser_flush(); return; }
    int rr = (m->vsz[0] <= (5u << 20) - 0x1000u) ? ser_dread(m, 0, src, &rms) : -3;
    SP("D cteni sn.0: %d B za %d ms\n", rr, (int)rms); ser_flush();
    if (rr != (int)m->vsz[0]) return;
    SER_PH("prechod do prehravani"); ser_flush();
    enter_play_mode(); msleep(1500);
    SP("prehravani: PLAY_MODE %d lv %d\n", is_play_mode() ? 1 : 0, lv ? 1 : 0); ser_flush();
    int gP1 = ser_dtry("P1", src, m->vsz[0], dst, W, H, 0, 0);
    dec_wrch = 0x21u; int gT1 = ser_dtry("T1", src, m->vsz[0], dst, W, H, 2, 0);                       /* Canon zamek, RD 0A, WR 21 */
    dec_rdch = 0x2Bu; dec_wrch = 0x21u; dec_full = 1; int gT2 = ser_dtry("T2", src, m->vsz[0], dst, W, H, 1, 0); dec_full = 0;   /* vlastni +WCon0 +9:0 */
    int have = 0;
    if (gP1) {
        SER_PH("dekod snimku 0 (Canon) pro LCD");
        if (ser_decode(src, m->vsz[0], dst, W, H, 0, 0, &tus, &err, &tl, &lk) == 0 && dec_mask == 0u) { ser_repitch(dst, W * 14u / 8u, D_PITCH); have = 1; }
    }
    SER_PH("navrat do LV"); ser_flush();
    int bl = ser_back_to_lv();
    SP("navrat do LV: lv %d PLAY_MODE %d | SHRNUTI: P1 %d T1(Canon zamek+WR21) %d T2(vlastni+9:0, RD2B/WR21) %d | zdroj D %d\n", bl, is_play_mode() ? 1 : 0, gP1, gT1, gT2, have); ser_flush();
    if (!bl) { ser_abort = 1; return; }
    { int b = ser_bounce(), h = ser_check(); SP("po navratu reinit (%s): fps10 %d ⇒ %s\n", b ? "ok" : "SELHAL", (int)ck_fps10, h ? "LV CISTE" : "LV ZAMORENE");
      if (!h) { ser_bounce(); if (!ser_check()) { ser_abort = 1; ser_flush(); return; } } }
    if (!have) { SP("D: bez dekodovaneho snimku ⇒ varianty vynechany\n"); ser_flush(); return; }
    ser_ext = (uint8_t *)((uint32_t)dst & ~0x40000000u);
    for (unsigned k = 0; k < COUNT(ser_D6) && !ser_abort; k++) ser_variant(&ser_D6[k]);
    if (!ser_abort) { SER_PH("CPU: cerna -1535"); ser_xform(ser_ext, W, 1); ser_variant(&ser_DBA); }
    if (!ser_abort) { SER_PH("CPU: WB"); ser_xform(ser_ext, W, 2); ser_variant(&ser_DBB); }
    ser_ext = 0;
    ser_flush();
}
static void ser_d7(void)   /* SER7 */
{
    snprintf(ser_stat, sizeof(ser_stat), "D: dekod v LV + pruhy"); SER_PH("vyber klipu");
    SP("\n=== SERIE D (SER7) — reference v prehravani, dekod v ZIVEM LV (L0/L1a/L1b/L2/L3V), pruhy na snimku s barvou ===\n");
    if (!ser_nmlv) ser_mlv_scan();
    int sel = -1;
    for (int i = 0; i < ser_nmlv; i++) { if (!ser_mlv[i].nv) ser_mlv_head(&ser_mlv[i], (uint8_t *)((uint32_t)cap_l0a | 0x40000000u)); if (ser_mlv[i].nv && (ser_mlv[i].vcls & 0x20u) && sel < 0) sel = i; }
    if (sel < 0) { SP("D: zadny LJ92 klip s VIDF\n"); ser_flush(); return; }
    ser_mlv_t *m = &ser_mlv[sel];
    SP("D klip %s %dx%d VIDF %d (0: @%x %d B)\n", m->path, m->xr, m->yr, (int)m->nv, (unsigned)m->voff[0], (int)m->vsz[0]);
    if (!ser_dbuf) ser_dbuf = malloc(15u << 20);
    SP("D malloc 15 MB = %x\n", (unsigned)ser_dbuf); ser_flush();
    if (!ser_dbuf) return;
    uint8_t *src = (uint8_t *)((((uint32_t)ser_dbuf + 0xFFFu) & ~0xFFFu) | 0x40000000u), *dst = src + (5u << 20);
    sync_caches();
    uint32_t W = m->xr, H = m->yr, rms, tus, lk; int err, tl;
    if (W > 2080u || H > 2340u || !W || !H || m->vsz[0] > (5u << 20) - 0x1000u) { SP("D: rozmery/velikost mimo\n"); ser_flush(); return; }
    /* reference: snimek 0 v prehravani (Canon) */
    if (ser_dread(m, 0, src, &rms) != (int)m->vsz[0]) { SP("D: cteni selhalo\n"); ser_flush(); return; }
    SER_PH("prehravani: reference"); ser_flush();
    enter_play_mode(); msleep(1500);
    int gP1 = ser_dtry("P1", src, m->vsz[0], dst, W, H, 0, 0);
    uint32_t ref = ds_crc;
    SER_PH("navrat do LV"); ser_flush();
    int bl = ser_back_to_lv();
    SP("reference P1 %d crc %x | navrat do LV %d\n", gP1, (unsigned)ref, bl); ser_flush();
    if (!bl || !gP1) { if (!bl) ser_abort = 1; return; }
    { int b = ser_bounce(), h = ser_check(); SP("po navratu reinit (%s) ⇒ %s\n", b ? "ok" : "SELHAL", h ? "LV CISTE" : "LV ZAMORENE"); if (!h) { ser_bounce(); if (!ser_check()) { ser_abort = 1; return; } } }
    /* L0 pasivne: stiny + kanaly v LV (5 vzorku za 1 s) */
    SP("L0 pasivne (raw_lv %d):", raw_lv_is_enabled());
    for (int q = 0; q < 5; q++) { SP(" [%d", q); for (int r = 0; r < 9; r++) SP(" %x", (unsigned)shamem_read(dlv_r[r])); SP(" 08090=%x ch4 %d WR12 %d]", (unsigned)shamem_read(0xC0F08090u), (int)(MEM(0xC0F04400u) & 1u), (int)(MEM(0xC0F26200u) & 1u)); msleep(200); }
    SP("\n"); ser_flush();
    int g1a = ser_dlv("L1a", m, 0, src, dst, 0, 0, ref, 0);
    int g1b = !ser_abort ? ser_dlv("L1b", m, 0, src, dst, 1, 0, ref, 0) : 0;
    int g2 = !ser_abort ? ser_dlv("L2", m, 0, src, dst, 1, 1, ref, 0) : 0;
    int sup = g2 ? 1 : g1b ? 1 : 0, w74 = g2 ? 1 : 0;
    /* L3V: video-like — snimky 1..11 v LV za sebou (1 dekod / 2 snimky), mereni */
    if (!ser_abort && (g1b || g2 || g1a)) {
        SER_PH("L3V: 11 snimku v LV"); ser_flush();
        uint32_t t0 = (uint32_t)get_ms_clock(), s0 = ser_cs, f0 = ser_cf; int okn = 0;
        SP("L3V (podvrh %d, 37074 %d) sn:cteni ms/dekod us/navrat/maska:", sup, w74);
        for (uint32_t k = 1; k < m->nv && k < 12u && !ser_abort; k++) okn += ser_dlv("L3V", m, k, src, dst, sup, w74, 0, 1);
        uint32_t dt = (uint32_t)get_ms_clock() - t0; if (!dt) dt = 1;
        SP("\nL3V: %d/%d dobehlo za %d ms (= %d ms/sn.) | LV behem: STOPu %d, celych dev %d (fps10 %d)\n", okn, (int)(m->nv - 1), (int)dt, (int)(dt / (m->nv - 1)),
           (int)(ser_cs - s0), (int)(ser_cf - f0), (int)((ser_cf - f0) * 10000u / dt));
        int b = ser_bounce(), h = ser_check(); SP("L3V po reinitu (%s): fps10 %d ⇒ %s\n", b ? "ok" : "SELHAL", (int)ck_fps10, h ? "LV CISTE" : "LV ZAMORENE");
        if (!h) { ser_bounce(); if (!ser_check()) ser_abort = 1; }
        ser_flush();
    }
    if (ser_abort) return;
    /* zdroj pro LCD: snimek 0 (v LV pokud slo, jinak prehravani) ⇒ rozteč 3640 ⇒ CPU cerna+WB */
    int have = 0;
    if (g1b || g2 || g1a) { have = ser_dlv("SRC", m, 0, src, dst, sup, w74, ref, 1);
        int bb = ser_bounce(), h = ser_check(); (void)bb; if (!h) { ser_bounce(); if (!ser_check()) { ser_abort = 1; return; } } }
    if (!have) {
        SER_PH("prehravani: dekod pro LCD"); enter_play_mode(); msleep(1500);
        have = (ser_dread(m, 0, src, &rms) == (int)m->vsz[0] && ser_decode(src, m->vsz[0], dst, W, H, 0, 0, &tus, &err, &tl, &lk) == 0 && dec_mask == 0u);
        if (!ser_back_to_lv()) { ser_abort = 1; return; }
        { int b = ser_bounce(), h = ser_check(); (void)b; if (!h) { ser_bounce(); if (!ser_check()) { ser_abort = 1; return; } } }
    }
    SP("\nzdroj pro LCD: %s\n", have ? "OK" : "SELHAL"); ser_flush();
    if (!have) return;
    ser_repitch(dst, W * 14u / 8u, D_PITCH);
    ser_ext = (uint8_t *)((uint32_t)dst & ~0x40000000u);
    SER_PH("CPU: cerna+WB"); ser_xform(ser_ext, W, 1); ser_xform(ser_ext, W, 2);
    int best = 0; uint32_t bz = 0xFFFFFFFFu;
    for (unsigned k = 0; k < COUNT(ser_D7S) && !ser_abort; k++) {
        ser_variant(&ser_D7S[k]);
        uint32_t z = cap_zero_rows();
        SP("   pruhy %s: nulovych radku L0 (r<2272) %d\n", ser_D7S[k].name, (int)z);
        if (cap_have && z < bz) { bz = z; best = (int)k; }
    }
    if (!ser_abort) { static ser_var_t fin; fin = ser_DFIN; fin.xreg = ser_D7S[best].xreg; fin.xval = ser_D7S[best].xval;
        SP("FIN = %s (nul %d)\n", ser_D7S[best].name, (int)bz); ser_flush(); ser_variant(&fin); }
    ser_ext = 0;
    ser_flush();
}
static void ser_d8(void)   /* SER8: diff registru po Setupu prehravani vs LV, L4-L6 aplikace, L3V, FIN */
{
    snprintf(ser_stat, sizeof(ser_stat), "D: diff prehravani/LV"); SER_PH("vyber klipu");
    SP("\n=== SERIE D (SER8) — stiny po Setupu: prehravani vs LV, L4 (37xxx), L5 (+08xxx), L6 (+13xxx), L3V, FIN ===\n");
    if (!ser_nmlv) ser_mlv_scan();
    int sel = -1;
    for (int i = 0; i < ser_nmlv; i++) { if (!ser_mlv[i].nv) ser_mlv_head(&ser_mlv[i], (uint8_t *)((uint32_t)cap_l0a | 0x40000000u)); if (ser_mlv[i].nv && (ser_mlv[i].vcls & 0x20u) && sel < 0) sel = i; }
    if (sel < 0) { SP("D: zadny LJ92 klip s VIDF\n"); ser_flush(); return; }
    ser_mlv_t *m = &ser_mlv[sel];
    SP("D klip %s %dx%d VIDF %d\n", m->path, m->xr, m->yr, (int)m->nv);
    if (!ser_dbuf) ser_dbuf = malloc(15u << 20);
    if (!ser_dbuf) { SP("D malloc selhal\n"); ser_flush(); return; }
    uint8_t *src = (uint8_t *)((((uint32_t)ser_dbuf + 0xFFFu) & ~0xFFFu) | 0x40000000u), *dst = src + (5u << 20);
    sync_caches();
    uint32_t W = m->xr, H = m->yr, rms, tus, lk; int err, tl;
    if (W > 2080u || H > 2340u || !W || !H || m->vsz[0] > (5u << 20) - 0x1000u) { SP("D: rozmery/velikost mimo\n"); ser_flush(); return; }
    if (ser_dread(m, 0, src, &rms) != (int)m->vsz[0]) { SP("D: cteni selhalo\n"); ser_flush(); return; }
    SER_PH("prehravani: reference + stiny"); ser_flush();
    enter_play_mode(); msleep(1500);
    dec_snap = snap_play; int gP1 = ser_dtry("P1", src, m->vsz[0], dst, W, H, 0, 0); dec_snap = 0;
    uint32_t ref = ds_crc;
    int bl = ser_back_to_lv();
    SP("reference P1 %d crc %x | navrat do LV %d\n", gP1, (unsigned)ref, bl); ser_flush();
    if (!bl || !gP1) { if (!bl) ser_abort = 1; return; }
    { int b = ser_bounce(), h = ser_check(); (void)b; if (!h) { ser_bounce(); if (!ser_check()) { ser_abort = 1; return; } } }
    dlv_amask = 0; dec_snap = snap_lv;
    int g1b = ser_dlv("L1b", m, 0, src, dst, 1, 0, ref, 0);
    dec_snap = 0;
    {   int n37 = 0, n08 = 0, n13 = 0;
        SP("DIFF po Setupu (reg prehravani LV):");
        for (int i = 0; i < SN_N; i++) if (snap_play[i] != snap_lv[i]) {
            uint32_t r = sn_reg(i); if (i < 256) n37++; else if (i < 640) n08++; else n13++;
            SP(" %x:%x/%x", (unsigned)(r & 0xFFFFFu), (unsigned)snap_play[i], (unsigned)snap_lv[i]);
        }
        SP("\nDIFF pocty: C0F37 %d | C0F08 %d | C0F13 %d\n", n37, n08, n13); ser_flush();
    }
    int good = g1b, gm = 0;
    if (!ser_abort && !good) { dlv_amask = 1; good = ser_dlv("L4", m, 0, src, dst, 1, 0, ref, 0); if (good) gm = 1; }
    if (!ser_abort && !good) { dlv_amask = 3; good = ser_dlv("L5", m, 0, src, dst, 1, 0, ref, 0); if (good) gm = 3; }
    if (!ser_abort && !good) { dlv_amask = 7; good = ser_dlv("L6", m, 0, src, dst, 1, 0, ref, 0); if (good) gm = 7; }
    dlv_amask = gm;
    SP("SHRNUTI LV dekod: %s (maska aplikace %d)\n", good ? "SPRAVNE" : "porad spatne", gm); ser_flush();
    if (ser_abort) { dlv_amask = 0; return; }
    if (good) {
        SER_PH("L3V: 11 snimku v LV"); ser_flush();
        uint32_t t0 = (uint32_t)get_ms_clock(), s0 = ser_cs, f0 = ser_cf; int okn = 0;
        SP("L3V (maska %d) sn:cteni ms/dekod us/navrat/maska:", gm);
        for (uint32_t k = 1; k < m->nv && k < 12u && !ser_abort; k++) okn += ser_dlv("L3V", m, k, src, dst, 1, 0, 0, 1);
        uint32_t dt = (uint32_t)get_ms_clock() - t0; if (!dt) dt = 1;
        SP("\nL3V: %d/%d dobehlo za %d ms (= %d ms/sn.) | LV behem: STOPu %d, celych dev %d (fps10 %d)\n", okn, (int)(m->nv - 1), (int)dt, (int)(dt / (m->nv - 1)),
           (int)(ser_cs - s0), (int)(ser_cf - f0), (int)((ser_cf - f0) * 10000u / dt));
        int b = ser_bounce(), h = ser_check(); SP("L3V po reinitu (%s): fps10 %d ⇒ %s\n", b ? "ok" : "SELHAL", (int)ck_fps10, h ? "LV CISTE" : "LV ZAMORENE");
        if (!h) { ser_bounce(); if (!ser_check()) ser_abort = 1; }
        ser_flush();
    }
    dlv_amask = 0;
    if (ser_abort) return;
    /* FIN: snimek 0 z prehravani ⇒ barvy ⇒ 10 s na LCD */
    SER_PH("prehravani: dekod pro LCD"); enter_play_mode(); msleep(1500);
    int have = (ser_dread(m, 0, src, &rms) == (int)m->vsz[0] && ser_decode(src, m->vsz[0], dst, W, H, 0, 0, &tus, &err, &tl, &lk) == 0 && dec_mask == 0u);
    if (!ser_back_to_lv()) { ser_abort = 1; return; }
    { int b = ser_bounce(), h = ser_check(); (void)b; if (!h) { ser_bounce(); if (!ser_check()) { ser_abort = 1; return; } } }
    if (!have) { SP("FIN: dekod selhal\n"); ser_flush(); return; }
    ser_repitch(dst, W * 14u / 8u, D_PITCH);
    ser_ext = (uint8_t *)((uint32_t)dst & ~0x40000000u);
    ser_xform(ser_ext, W, 1); ser_xform(ser_ext, W, 2);
    ser_variant(&ser_DFIN);
    ser_ext = 0;
    ser_flush();
}
static const uint32_t ap_L7a[] = { 0xC0F37270u, 0x80000000u, 0 };
static const uint32_t ap_L7b[] = { 0xC0F37078u, 0x00181205u, 0 };
static const uint32_t ap_L7c[] = { 0xC0F08020u, 0x80000000u, 0xC0F08130u, 0x80000000u, 0xC0F08180u, 0x80000000u, 0xC0F08540u, 0x80000000u, 0 };
static const uint32_t ap_L7d[] = { 0xC0F08578u, 0x100u, 0xC0F08598u, 0u, 0 };
static void ser_d9(void)   /* SER9 */
{
    snprintf(ser_stat, sizeof(ser_stat), "D: LV dekod po 1 reg + pruhy"); SER_PH("vyber klipu");
    SP("\n=== SERIE D (SER9) — LV dekod: rozdily po 1 (L7a-d, bez 37014/37074), pruhy T3/T4/T1/T2 ===\n");
    if (!ser_nmlv) ser_mlv_scan();
    int sel = -1;
    for (int i = 0; i < ser_nmlv; i++) { if (!ser_mlv[i].nv) ser_mlv_head(&ser_mlv[i], (uint8_t *)((uint32_t)cap_l0a | 0x40000000u)); if (ser_mlv[i].nv && (ser_mlv[i].vcls & 0x20u) && sel < 0) sel = i; }
    if (sel < 0) { SP("D: zadny LJ92 klip s VIDF\n"); ser_flush(); return; }
    ser_mlv_t *m = &ser_mlv[sel];
    SP("D klip %s %dx%d VIDF %d\n", m->path, m->xr, m->yr, (int)m->nv);
    if (!ser_dbuf) ser_dbuf = malloc(15u << 20);
    if (!ser_dbuf) { SP("D malloc selhal\n"); ser_flush(); return; }
    uint8_t *src = (uint8_t *)((((uint32_t)ser_dbuf + 0xFFFu) & ~0xFFFu) | 0x40000000u), *dst = src + (5u << 20);
    sync_caches();
    uint32_t W = m->xr, H = m->yr, rms, tus, lk; int err, tl;
    if (W > 2080u || H > 2340u || !W || !H || m->vsz[0] > (5u << 20) - 0x1000u) { SP("D: rozmery/velikost mimo\n"); ser_flush(); return; }
    if (ser_dread(m, 0, src, &rms) != (int)m->vsz[0]) { SP("D: cteni selhalo\n"); ser_flush(); return; }
    SER_PH("prehravani: reference"); ser_flush();
    enter_play_mode(); msleep(1500);
    int gP1 = ser_dtry("P1", src, m->vsz[0], dst, W, H, 0, 0);
    uint32_t ref = ds_crc;
    if (!ser_back_to_lv()) { ser_abort = 1; return; }
    SP("reference P1 %d crc %x\n", gP1, (unsigned)ref); ser_flush();
    { int b = ser_bounce(), h = ser_check(); (void)b; if (!h) { ser_bounce(); if (!ser_check()) { ser_abort = 1; return; } } }
    if (!gP1) return;
    static const struct { const char *t; const uint32_t *ap; } L7[] = { { "L7a", ap_L7a }, { "L7b", ap_L7b }, { "L7c", ap_L7c }, { "L7d", ap_L7d } };
    SP("L7a = 37270:80000000 | L7b = 37078:181205 | L7c = prepro stop 08020/130/180/540 | L7d = 8578:100 8598:0 (vse jen za dekodu, pak zpet)\n");
    int good = 0; const uint32_t *gap = 0;
    for (unsigned k = 0; k < COUNT(L7) && !ser_abort && !good; k++) { dlv_ap = L7[k].ap; good = ser_dlv(L7[k].t, m, 0, src, dst, 1, 0, ref, 0); if (good) gap = L7[k].ap; }
    dlv_ap = 0;
    SP("SHRNUTI LV dekod: %s\n", good ? "SPRAVNE" : "porad spatne"); ser_flush();
    if (good && !ser_abort) {
        dlv_ap = gap;
        SER_PH("L3V: 11 snimku v LV"); ser_flush();
        uint32_t t0 = (uint32_t)get_ms_clock(), s0 = ser_cs, f0 = ser_cf; int okn = 0;
        SP("L3V sn:cteni ms/dekod us/navrat/maska:");
        for (uint32_t k = 1; k < m->nv && k < 12u && !ser_abort; k++) okn += ser_dlv("L3V", m, k, src, dst, 1, 0, 0, 1);
        uint32_t dt = (uint32_t)get_ms_clock() - t0; if (!dt) dt = 1;
        SP("\nL3V: %d/%d za %d ms (= %d ms/sn.) | LV behem: STOPu %d, celych dev %d (fps10 %d)\n", okn, (int)(m->nv - 1), (int)dt, (int)(dt / (m->nv - 1)),
           (int)(ser_cs - s0), (int)(ser_cf - f0), (int)((ser_cf - f0) * 10000u / dt));
        dlv_ap = 0;
        int b = ser_bounce(), h = ser_check(); SP("L3V po reinitu (%s): fps10 %d ⇒ %s\n", b ? "ok" : "SELHAL", (int)ck_fps10, h ? "LV CISTE" : "LV ZAMORENE");
        if (!h) { ser_bounce(); if (!ser_check()) ser_abort = 1; }
        ser_flush();
    }
    if (ser_abort) return;
    /* pruhy: zdroj = snimek 0 z prehravani + barvy */
    SER_PH("prehravani: dekod pro LCD"); enter_play_mode(); msleep(1500);
    int have = (ser_dread(m, 0, src, &rms) == (int)m->vsz[0] && ser_decode(src, m->vsz[0], dst, W, H, 0, 0, &tus, &err, &tl, &lk) == 0 && dec_mask == 0u);
    if (!ser_back_to_lv()) { ser_abort = 1; return; }
    { int b = ser_bounce(), h = ser_check(); (void)b; if (!h) { ser_bounce(); if (!ser_check()) { ser_abort = 1; return; } } }
    if (!have) { SP("pruhy: dekod selhal\n"); ser_flush(); return; }
    ser_repitch(dst, W * 14u / 8u, D_PITCH);
    ser_ext = (uint8_t *)((uint32_t)dst & ~0x40000000u);
    ser_xform(ser_ext, W, 1); ser_xform(ser_ext, W, 2);
    int best = 0; uint32_t bz = 0xFFFFFFFFu;
    for (unsigned k = 0; k < COUNT(ser_D9S) && !ser_abort; k++) {
        ser_variant(&ser_D9S[k]); uint32_t z = cap_zero_rows();
        SP("   pruhy %s: nulovych radku L0 %d\n", ser_D9S[k].name, (int)z); if (cap_have && z < bz) { bz = z; best = (int)k; }
    }
    uint32_t zt2 = 0xFFFFFFFFu;
    if (!ser_abort) {
        ser_repitch(dst, D_PITCH, 4096u); sync_caches();
        ser_variant(&ser_D9T2); zt2 = cap_zero_rows();
        SP("   pruhy %s: nulovych radku L0 %d\n", ser_D9T2.name, (int)zt2);
    }
    if (!ser_abort) {
        static ser_var_t fin; fin = ser_DFIN;
        if (zt2 < bz) { fin.fl |= SV_P4096; SP("FIN = T2 (nul %d)\n", (int)zt2); }
        else { ser_repitch(dst, 4096u, D_PITCH); sync_caches(); fin.xreg = ser_D9S[best].xreg; fin.xval = ser_D9S[best].xval; fin.xl = ser_D9S[best].xl; SP("FIN = %s (nul %d)\n", ser_D9S[best].name, (int)bz); }
        ser_flush(); ser_variant(&fin);
    }
    ser_ext = 0;
    ser_flush();
}
static const uint32_t ap_L8a[] = { 0xC0F08094u, 0x30u, 0 };
static const uint32_t ap_L8b[] = { 0xC0F08094u, 0x30u, 0xC0F08020u, 0x80000000u, 0xC0F08130u, 0x80000000u, 0xC0F08180u, 0x80000000u, 0xC0F08540u, 0x80000000u, 0 };
static const uint32_t ap_L8c[] = { 0xC0F08094u, 0x30u, 0xC0F08578u, 0x100u, 0xC0F08598u, 0u, 0 };
static void ser_dump_blk(const char *tag, uint32_t a0, uint32_t a1)   /* pasivne: stin bloku do SUM */
{
    SP("BLK %s %x..%x:", tag, (unsigned)a0, (unsigned)a1);
    for (uint32_t a = a0; a <= a1; a += 4u) { uint32_t v = (uint32_t)shamem_read(a); if (v) SP(" %x:%x", (unsigned)(a & 0xFFFu), (unsigned)v); }
    SP("\n");
}
static void ser_d10(void)   /* SER10 */
{
    snprintf(ser_stat, sizeof(ser_stat), "D: LV dekod 08094 + pasivni bloky"); SER_PH("vyber klipu");
    SP("\n=== SERIE D (SER10) — LV dekod: 08094=0x30 (L8a/b/c), L3V, pasivni stiny bloku Shrek/rozbalovac, FIN ===\n");
    ser_dump_blk("38A (LV)", 0xC0F38000u, 0xC0F383FCu);
    ser_dump_blk("38B (LV)", 0xC0F38800u, 0xC0F38BFCu);
    ser_dump_blk("08 (LV)", 0xC0F08000u, 0xC0F0827Cu);
    ser_dump_blk("42 (LV)", 0xC0F42000u, 0xC0F420FCu);
    ser_flush();
    if (!ser_nmlv) ser_mlv_scan();
    int sel = -1;
    for (int i = 0; i < ser_nmlv; i++) { if (!ser_mlv[i].nv) ser_mlv_head(&ser_mlv[i], (uint8_t *)((uint32_t)cap_l0a | 0x40000000u)); if (ser_mlv[i].nv && (ser_mlv[i].vcls & 0x20u) && sel < 0) sel = i; }
    if (sel < 0) { SP("D: zadny LJ92 klip s VIDF\n"); ser_flush(); return; }
    ser_mlv_t *m = &ser_mlv[sel];
    SP("D klip %s %dx%d VIDF %d\n", m->path, m->xr, m->yr, (int)m->nv);
    if (!ser_dbuf) ser_dbuf = malloc(15u << 20);
    if (!ser_dbuf) { SP("D malloc selhal\n"); ser_flush(); return; }
    uint8_t *src = (uint8_t *)((((uint32_t)ser_dbuf + 0xFFFu) & ~0xFFFu) | 0x40000000u), *dst = src + (5u << 20);
    sync_caches();
    uint32_t W = m->xr, H = m->yr, rms, tus, lk; int err, tl;
    if (W > 2080u || H > 2340u || !W || !H || m->vsz[0] > (5u << 20) - 0x1000u) { SP("D: rozmery/velikost mimo\n"); ser_flush(); return; }
    if (ser_dread(m, 0, src, &rms) != (int)m->vsz[0]) { SP("D: cteni selhalo\n"); ser_flush(); return; }
    SER_PH("prehravani: reference"); ser_flush();
    enter_play_mode(); msleep(1500);
    int gP1 = ser_dtry("P1", src, m->vsz[0], dst, W, H, 0, 0);
    uint32_t ref = ds_crc;
    if (!ser_back_to_lv()) { ser_abort = 1; return; }
    SP("reference P1 %d crc %x\n", gP1, (unsigned)ref); ser_flush();
    { int b = ser_bounce(), h = ser_check(); (void)b; if (!h) { ser_bounce(); if (!ser_check()) { ser_abort = 1; return; } } }
    if (!gP1) return;
    static const struct { const char *t; const uint32_t *ap; } L8[] = { { "L8a", ap_L8a }, { "L8b", ap_L8b }, { "L8c", ap_L8c } };
    SP("L8a = 08094:30 | L8b = + prepro stop | L8c = + 8578:100 8598:0 (jen za dekodu)\n");
    int good = 0; const uint32_t *gap = 0;
    for (unsigned k = 0; k < COUNT(L8) && !ser_abort && !good; k++) { dlv_ap = L8[k].ap; good = ser_dlv(L8[k].t, m, 0, src, dst, 1, 0, ref, 0); if (good) gap = L8[k].ap; }
    dlv_ap = 0;
    SP("SHRNUTI LV dekod: %s\n", good ? "SPRAVNE" : "porad spatne"); ser_flush();
    if (good && !ser_abort) {
        dlv_ap = gap;
        SER_PH("L3V: 11 snimku v LV"); ser_flush();
        uint32_t t0 = (uint32_t)get_ms_clock(), s0 = ser_cs, f0 = ser_cf; int okn = 0;
        SP("L3V sn:cteni ms/dekod us/navrat/maska:");
        for (uint32_t k = 1; k < m->nv && k < 12u && !ser_abort; k++) okn += ser_dlv("L3V", m, k, src, dst, 1, 0, 0, 1);
        uint32_t dt = (uint32_t)get_ms_clock() - t0; if (!dt) dt = 1;
        SP("\nL3V: %d/%d za %d ms (= %d ms/sn.) | LV behem: STOPu %d, celych dev %d (fps10 %d)\n", okn, (int)(m->nv - 1), (int)dt, (int)(dt / (m->nv - 1)),
           (int)(ser_cs - s0), (int)(ser_cf - f0), (int)((ser_cf - f0) * 10000u / dt));
        dlv_ap = 0;
        int b = ser_bounce(), h = ser_check(); SP("L3V po reinitu (%s): fps10 %d ⇒ %s\n", b ? "ok" : "SELHAL", (int)ck_fps10, h ? "LV CISTE" : "LV ZAMORENE");
        if (!h) { ser_bounce(); if (!ser_check()) ser_abort = 1; }
        ser_flush();
    }
    if (ser_abort) return;
    /* FIN: snimek z LV (pokud spravne) nebo z prehravani ⇒ barvy ⇒ 10 s */
    int have = 0;
    if (good) { dlv_ap = gap; have = ser_dlv("SRC", m, 0, src, dst, 1, 0, ref, 1); dlv_ap = 0;
        int bb = ser_bounce(), h = ser_check(); (void)bb; if (!h) { ser_bounce(); if (!ser_check()) { ser_abort = 1; return; } } }
    if (!have) {
        SER_PH("prehravani: dekod pro LCD"); enter_play_mode(); msleep(1500);
        have = (ser_dread(m, 0, src, &rms) == (int)m->vsz[0] && ser_decode(src, m->vsz[0], dst, W, H, 0, 0, &tus, &err, &tl, &lk) == 0 && dec_mask == 0u);
        if (!ser_back_to_lv()) { ser_abort = 1; return; }
        { int b = ser_bounce(), h = ser_check(); (void)b; if (!h) { ser_bounce(); if (!ser_check()) { ser_abort = 1; return; } } }
    }
    SP("FIN zdroj: %s (%s)\n", have ? "OK" : "SELHAL", good ? "dekodovano v LV" : "dekodovano v prehravani"); ser_flush();
    if (!have) return;
    ser_repitch(dst, W * 14u / 8u, D_PITCH);
    ser_ext = (uint8_t *)((uint32_t)dst & ~0x40000000u);
    ser_xform(ser_ext, W, 1); ser_xform(ser_ext, W, 2);
    ser_variant(&ser_DFIN);
    SP("   pruhy FIN: nulovych radku L0 %d\n", (int)cap_zero_rows());
    ser_ext = 0;
    ser_flush();
}
static void ser_rec_dump(const char *tag)   /* SER11: Canon zapisy za dekodu (src 1 engio, 2 list, 3 EngDrvOuts) */
{
    uint32_t n = m15_n; if (n > 20000u) n = 20000u;
    uint32_t c05 = 0, c08 = 0, c13 = 0, c37 = 0, c38 = 0, c42 = 0, cE2 = 0;
    for (uint32_t k = 0; k < n; k++) { uint32_t r = m15_buf[3*k+1], b = r & 0xFFFFF000u;
        if (b == 0xC0F05000u) c05++; else if (b == 0xC0F08000u) c08++; else if (b == 0xC0F13000u) c13++; else if (b == 0xC0F37000u) c37++; else if (b == 0xC0F38000u) c38++; else if (b == 0xC0F42000u) c42++; else cE2++; }
    SP("%s ZAZNAM Canon zapisu za dekodu: %d (05 %d, 08 %d, 13 %d, 37 %d, 38 %d, 42 %d, E2 %d)\n%s Z (src ms reg val):", tag, (int)n, (int)c05, (int)c08, (int)c13, (int)c37, (int)c38, (int)c42, (int)cE2, tag);
    int shown = 0;
    for (uint32_t k = 0; k < n && shown < 260; k++) { uint32_t r = m15_buf[3*k+1], b = r & 0xFFFFF000u;
        if (b == 0xC0F38000u || b == 0xC0F42000u) continue;   /* Shrek/SSLT per snimek — jen pocet */
        SP(" %d/%d/%x/%x", (int)(m15_buf[3*k] >> 28), (int)(m15_buf[3*k] & 0x0FFFFFFFu), (unsigned)(r & 0xFFFFFFu), (unsigned)m15_buf[3*k+2]); shown++; }
    SP("\n"); ser_flush();
}
static void ser_d11(void)   /* SER11 */
{
    snprintf(ser_stat, sizeof(ser_stat), "D: zaznam za LV dekodu + pruhy"); SER_PH("vyber klipu");
    SP("\n=== SERIE D (SER11) — L9 zaznam Canon zapisu za LV dekodu, L9a bez STOP/START listu, pruhy TB/TC/T1c ===\n");
    if (!ser_nmlv) ser_mlv_scan();
    int sel = -1;
    for (int i = 0; i < ser_nmlv; i++) { if (!ser_mlv[i].nv) ser_mlv_head(&ser_mlv[i], (uint8_t *)((uint32_t)cap_l0a | 0x40000000u)); if (ser_mlv[i].nv && (ser_mlv[i].vcls & 0x20u) && sel < 0) sel = i; }
    if (sel < 0) { SP("D: zadny LJ92 klip s VIDF\n"); ser_flush(); return; }
    ser_mlv_t *m = &ser_mlv[sel];
    if (!ser_dbuf) ser_dbuf = malloc(15u << 20);
    if (!m15_buf) m15_buf = malloc(20000u * 12u);
    SP("D klip %s %dx%d | dbuf %x m15 %x\n", m->path, m->xr, m->yr, (unsigned)ser_dbuf, (unsigned)m15_buf);
    if (!ser_dbuf) { ser_flush(); return; }
    uint8_t *src = (uint8_t *)((((uint32_t)ser_dbuf + 0xFFFu) & ~0xFFFu) | 0x40000000u), *dst = src + (5u << 20);
    sync_caches();
    uint32_t W = m->xr, H = m->yr, rms, tus, lk; int err, tl;
    if (W > 2080u || H > 2340u || !W || !H || m->vsz[0] > (5u << 20) - 0x1000u) { SP("D: rozmery/velikost mimo\n"); ser_flush(); return; }
    if (ser_dread(m, 0, src, &rms) != (int)m->vsz[0]) { SP("D: cteni selhalo\n"); ser_flush(); return; }
    SER_PH("prehravani: reference"); ser_flush();
    enter_play_mode(); msleep(1500);
    dlv_rec = 0;
    if (m15_buf) { m15_n = 0; m15_t0 = (uint32_t)get_ms_clock(); ser_rec = 1; }
    int gP1 = ser_dtry("P1", src, m->vsz[0], dst, W, H, 0, 0);
    ser_rec = 0;
    if (m15_buf) ser_rec_dump("P1 (prehravani)");
    uint32_t ref = ds_crc;
    if (!ser_back_to_lv()) { ser_abort = 1; return; }
    SP("reference P1 %d crc %x\n", gP1, (unsigned)ref); ser_flush();
    { int b = ser_bounce(), h = ser_check(); (void)b; if (!h) { ser_bounce(); if (!ser_check()) { ser_abort = 1; return; } } }
    if (!gP1) return;
    dlv_rec = 1;
    int g9 = ser_dlv("L9", m, 0, src, dst, 1, 0, ref, 0);
    if (m15_buf) ser_rec_dump("L9 (LV)");
    int g9a = !ser_abort ? ser_dlv("L9a", m, 0, src, dst, 2, 0, ref, 0) : 0;   /* cele STOP/START listy potlacene */
    if (m15_buf) ser_rec_dump("L9a (LV bez listu)");
    dlv_rec = 0;
    SP("SHRNUTI LV dekod: L9 %d L9a %d\n", g9, g9a); ser_flush();
    if (ser_abort) return;
    /* pruhy: snimek z prehravani + barvy */
    SER_PH("prehravani: dekod pro LCD"); enter_play_mode(); msleep(1500);
    int have = (ser_dread(m, 0, src, &rms) == (int)m->vsz[0] && ser_decode(src, m->vsz[0], dst, W, H, 0, 0, &tus, &err, &tl, &lk) == 0 && dec_mask == 0u);
    if (!ser_back_to_lv()) { ser_abort = 1; return; }
    { int b = ser_bounce(), h = ser_check(); (void)b; if (!h) { ser_bounce(); if (!ser_check()) { ser_abort = 1; return; } } }
    if (!have) { SP("pruhy: dekod selhal\n"); ser_flush(); return; }
    ser_repitch(dst, W * 14u / 8u, D_PITCH);
    ser_ext = (uint8_t *)((uint32_t)dst & ~0x40000000u);
    ser_xform(ser_ext, W, 1); ser_xform(ser_ext, W, 2);
    int best = 0; uint32_t bz = 0xFFFFFFFFu;
    for (unsigned k = 0; k < COUNT(ser_D11S) && !ser_abort; k++) {
        ser_variant(&ser_D11S[k]); uint32_t z = cap_zero_rows();
        SP("   pruhy %s: nulovych radku L0 %d\n", ser_D11S[k].name, (int)z); if (cap_have && z < bz) { bz = z; best = (int)k; }
    }
    if (!ser_abort) { static ser_var_t fin; fin = ser_DFIN; fin.xreg = ser_D11S[best].xreg; fin.xval = ser_D11S[best].xval; fin.xl = ser_D11S[best].xl;
        SP("FIN = %s (nul %d)\n", ser_D11S[best].name, (int)bz); ser_flush(); ser_variant(&fin); }
    ser_ext = 0;
    ser_flush();
}
static void ser_d12(void)   /* SER12 */
{
    snprintf(ser_stat, sizeof(ser_stat), "D: LV dekod L10 + sweep 38884"); SER_PH("vyber klipu");
    SP("\n=== SERIE D (SER12) — L10a (vsechny listy prazdne), L10b (pauza LV + vlastni zamek s 9:0), sweep 38884 hi ===\n");
    if (!ser_nmlv) ser_mlv_scan();
    int sel = -1;
    for (int i = 0; i < ser_nmlv; i++) { if (!ser_mlv[i].nv) ser_mlv_head(&ser_mlv[i], (uint8_t *)((uint32_t)cap_l0a | 0x40000000u)); if (ser_mlv[i].nv && (ser_mlv[i].vcls & 0x20u) && sel < 0) sel = i; }
    if (sel < 0) { SP("D: zadny LJ92 klip s VIDF\n"); ser_flush(); return; }
    ser_mlv_t *m = &ser_mlv[sel];
    if (!ser_dbuf) ser_dbuf = malloc(15u << 20);
    SP("D klip %s %dx%d | dbuf %x\n", m->path, m->xr, m->yr, (unsigned)ser_dbuf);
    if (!ser_dbuf) { ser_flush(); return; }
    uint8_t *src = (uint8_t *)((((uint32_t)ser_dbuf + 0xFFFu) & ~0xFFFu) | 0x40000000u), *dst = src + (5u << 20);
    sync_caches();
    uint32_t W = m->xr, H = m->yr, rms, tus, lk; int err, tl;
    if (W > 2080u || H > 2340u || !W || !H || m->vsz[0] > (5u << 20) - 0x1000u) { SP("D: rozmery/velikost mimo\n"); ser_flush(); return; }
    if (ser_dread(m, 0, src, &rms) != (int)m->vsz[0]) { SP("D: cteni selhalo\n"); ser_flush(); return; }
    SER_PH("prehravani: reference"); ser_flush();
    enter_play_mode(); msleep(1500);
    int gP1 = ser_dtry("P1", src, m->vsz[0], dst, W, H, 0, 0);
    uint32_t ref = ds_crc;
    if (!ser_back_to_lv()) { ser_abort = 1; return; }
    SP("reference P1 %d crc %x\n", gP1, (unsigned)ref); ser_flush();
    { int b = ser_bounce(), h = ser_check(); (void)b; if (!h) { ser_bounce(); if (!ser_check()) { ser_abort = 1; return; } } }
    if (!gP1) return;
    int g10a = 0;   /* SER12b: L10a (vsechny listy prazdne) = ZAMRZNUTI LV (SER12, baterka) ⇒ vypusteno */
    SP("L10a vynechan (SER12: zamrzl)\n");
    /* L10b: pauza LV (PauseLiveView) + vlastni zamek vcetne 0x20000/0x90000, RD2B/WR21 */
    int g10b = 0;
    if (!ser_abort) {
        static char st[256];
        SER_PH("L10b pauza LV + dekod"); ser_flush();
        PauseLiveView(); msleep(500);
        int pz = LV_PAUSED ? 1 : 0;
        memset(dst, 0, 3360u * 2340u);
        dec_rdch = 0x2Bu; dec_wrch = 0x21u; dec_full = 1;
        uint32_t t0 = (uint32_t)get_ms_clock();
        int dr = ser_decode(src, m->vsz[0], dst, W, H, 1, 0, &tus, &err, &tl, &lk);
        dec_full = 0;
        ResumeLiveView();
        { uint32_t t = (uint32_t)get_ms_clock(); while ((!lv || LV_PAUSED) && (uint32_t)get_ms_clock() - t < 8000u) msleep(100); }
        uint32_t tr = (uint32_t)get_ms_clock() - t0;
        msleep(1500);
        ser_dstat(dst, W, 3360u, st, sizeof(st));
        g10b = (dr == 0 && dec_mask == 0u && ds_crc == ref);
        SP("L10b [pauza %d, vlastni+9:0, RD2B/WR21]: navrat %d za %d us | TryLock %d | maska %x | pauza+dekod+resume %d ms\nL10b data: %s ⇒ %s\n", pz, dr, (int)tus, tl,
           (unsigned)dec_mask, (int)tr, st, g10b ? "SPRAVNE (= prehravani)" : "SPATNE");
        int b = ser_bounce(), h = ser_check(); SP("L10b po resume+reinitu (%s): fps10 %d ⇒ %s\n", b ? "ok" : "SELHAL", (int)ck_fps10, h ? "LV CISTE" : "LV ZAMORENE");
        if (!h) { ser_bounce(); if (!ser_check()) ser_abort = 1; }
        ser_flush();
    }
    SP("SHRNUTI: L10a %d | L10b %d\n", g10a, g10b); ser_flush();
    if (ser_abort) return;
    /* pruhy: snimek (z L10b pokud OK, jinak prehravani) + barvy */
    int have = g10b;
    if (!have) {
        SER_PH("prehravani: dekod pro LCD"); enter_play_mode(); msleep(1500);
        have = (ser_dread(m, 0, src, &rms) == (int)m->vsz[0] && ser_decode(src, m->vsz[0], dst, W, H, 0, 0, &tus, &err, &tl, &lk) == 0 && dec_mask == 0u);
        if (!ser_back_to_lv()) { ser_abort = 1; return; }
        { int b = ser_bounce(), h = ser_check(); (void)b; if (!h) { ser_bounce(); if (!ser_check()) { ser_abort = 1; return; } } }
    }
    if (!have) { SP("pruhy: dekod selhal\n"); ser_flush(); return; }
    ser_repitch(dst, W * 14u / 8u, D_PITCH);
    ser_ext = (uint8_t *)((uint32_t)dst & ~0x40000000u);
    ser_xform(ser_ext, W, 1); ser_xform(ser_ext, W, 2);
    int best = 0; uint32_t bz = 0xFFFFFFFFu;
    for (unsigned k = 0; k < COUNT(ser_D12S) && !ser_abort; k++) {
        ser_variant(&ser_D12S[k]); uint32_t z = cap_zero_rows();
        uint32_t fl = 0; for (uint32_t q = 0; q < (d4_n < D4_N ? d4_n : D4_N); q++) if ((d4_fl[q] & 0xFFFFu) == 1u) fl++;
        SP("   pruhy %s: nulovych radku L0 %d | flagy %d\n", ser_D12S[k].name, (int)z, (int)fl);
        if (cap_have && fl >= 40u && z < bz) { bz = z; best = (int)k; }
    }
    if (!ser_abort) { static ser_var_t fin; fin = ser_DFIN; fin.xreg = ser_D12S[best].xreg; fin.xval = ser_D12S[best].xval; fin.xl = ser_D12S[best].xl;
        SP("FIN = %s (nul %d)\n", ser_D12S[best].name, (int)bz); ser_flush(); ser_variant(&fin); }
    ser_ext = 0;
    ser_flush();
}
static const uint32_t ap_T1x[] = { 0xC0F37A60u, 0x80000000u, 0xC0F37AB8u, 0x80000000u, 0xC0F37B7Cu, 0x80000000u, 0xC0F37450u, 0x80000000u, 0 };
static const uint32_t ex_T1x[] = { 0xC0F37A60u, 0xC0F37AB8u, 0xC0F37B7Cu, 0xC0F37450u, 0 };
static void ser_d13(void)   /* SER13 */
{
    snprintf(ser_stat, sizeof(ser_stat), "D: LV dekod T0/T1 + pruhy TC/TK/TQ"); SER_PH("vyber klipu");
    SP("\n=== SERIE D (SER13) — LV dekod: T0 vypln A5 (pasivni), T1 stop 37A60/37AB8/37B7C/37450; pruhy TC (RD 2 poloviny), TK 38884=608, TQ q=420 ===\n");
    if (!ser_nmlv) ser_mlv_scan();
    int sel = -1;
    for (int i = 0; i < ser_nmlv; i++) { if (!ser_mlv[i].nv) ser_mlv_head(&ser_mlv[i], (uint8_t *)((uint32_t)cap_l0a | 0x40000000u)); if (ser_mlv[i].nv && (ser_mlv[i].vcls & 0x20u) && sel < 0) sel = i; }
    if (sel < 0) { SP("D: zadny LJ92 klip s VIDF\n"); ser_flush(); return; }
    ser_mlv_t *m = &ser_mlv[sel];
    if (!ser_dbuf) ser_dbuf = malloc(15u << 20);
    SP("D klip %s %dx%d | dbuf %x\n", m->path, m->xr, m->yr, (unsigned)ser_dbuf);
    if (!ser_dbuf) { ser_flush(); return; }
    uint8_t *src = (uint8_t *)((((uint32_t)ser_dbuf + 0xFFFu) & ~0xFFFu) | 0x40000000u), *dst = src + (5u << 20);
    sync_caches();
    uint32_t W = m->xr, H = m->yr, rms, tus, lk; int err, tl;
    if (W > 2080u || H > 2340u || !W || !H || m->vsz[0] > (5u << 20) - 0x1000u) { SP("D: rozmery/velikost mimo\n"); ser_flush(); return; }
    if (ser_dread(m, 0, src, &rms) != (int)m->vsz[0]) { SP("D: cteni selhalo\n"); ser_flush(); return; }
    SER_PH("prehravani: reference"); ser_flush();
    enter_play_mode(); msleep(1500);
    int gP1 = ser_dtry("P1", src, m->vsz[0], dst, W, H, 0, 0);
    uint32_t ref = ds_crc;
    if (!ser_back_to_lv()) { ser_abort = 1; return; }
    SP("reference P1 %d crc %x\n", gP1, (unsigned)ref); ser_flush();
    { int b = ser_bounce(), h = ser_check(); (void)b; if (!h) { ser_bounce(); if (!ser_check()) { ser_abort = 1; return; } } }
    if (!gP1) return;
    dlv_fill = 0xA5u;
    int gT0 = ser_dlv("T0", m, 0, src, dst, 1, 0, ref, 0);
    dlv_fill = 0;
    int gT1 = 0;
    if (!ser_abort) { dlv_ap = ap_T1x; dlv_excl = ex_T1x; gT1 = ser_dlv("T1", m, 0, src, dst, 1, 0, ref, 0); dlv_ap = 0; dlv_excl = 0; }
    SP("SHRNUTI LV dekod: T0 %d | T1 %d\n", gT0, gT1); ser_flush();
    if (ser_abort) return;
    /* pruhy: zdroj = L10b (pauza LV + vlastni zamek) — overeno SER12B */
    SER_PH("pauza LV: dekod pro pruhy"); ser_flush();
    PauseLiveView(); msleep(500);
    memset(dst, 0, 3360u * 2340u);
    dec_rdch = 0x2Bu; dec_wrch = 0x21u; dec_full = 1;
    int dr = ser_decode(src, m->vsz[0], dst, W, H, 1, 0, &tus, &err, &tl, &lk);
    dec_full = 0;
    ResumeLiveView();
    { uint32_t t = (uint32_t)get_ms_clock(); while ((!lv || LV_PAUSED) && (uint32_t)get_ms_clock() - t < 8000u) msleep(100); }
    msleep(1500);
    { static char st[256]; ser_dstat(dst, W, 3360u, st, sizeof(st)); SP("zdroj pro pruhy (pauza LV): navrat %d maska %x crc %s ref\n", dr, (unsigned)dec_mask, ds_crc == ref ? "=" : "≠"); }
    { int b = ser_bounce(), h = ser_check(); (void)b; if (!h) { ser_bounce(); if (!ser_check()) { ser_abort = 1; return; } } }
    if (dr != 0 || dec_mask) { ser_flush(); return; }
    ser_repitch(dst, W * 14u / 8u, D_PITCH);
    ser_ext = (uint8_t *)((uint32_t)dst & ~0x40000000u);
    ser_xform(ser_ext, W, 1); ser_xform(ser_ext, W, 2);
    int best = 0; uint32_t bz = 0xFFFFFFFFu;
    for (unsigned k = 0; k < COUNT(ser_D13S) && !ser_abort; k++) {
        ser_variant(&ser_D13S[k]); uint32_t z = cap_zero_rows();
        uint32_t fl = 0; for (uint32_t q = 0; q < (d4_n < D4_N ? d4_n : D4_N); q++) if ((d4_fl[q] & 0xFFFFu) == 1u) fl++;
        SP("   pruhy %s: nulovych radku L0 %d | flagy %d | druha polovina RD %d\n", ser_D13S[k].name, (int)z, (int)fl, (int)sp_n); sp_n = 0;
        if (cap_have && fl >= 40u && z < bz) { bz = z; best = (int)k; }
    }
    if (!ser_abort) { static ser_var_t fin; fin = ser_DFIN; fin.fl |= ser_D13S[best].fl; fin.xreg = ser_D13S[best].xreg; fin.xval = ser_D13S[best].xval; fin.xl = ser_D13S[best].xl;
        SP("FIN = %s (nul %d)\n", ser_D13S[best].name, (int)bz); ser_flush(); ser_variant(&fin); }
    ser_ext = 0;
    ser_flush();
}
static void ser_xform_p(uint8_t *dst_unc, uint32_t W, uint32_t pitch)   /* cerna+WB na rozteci pitch (kesovany alias) */
{
    xf_pitch = pitch; uint8_t *c = (uint8_t *)((uint32_t)dst_unc & ~0x40000000u);
    ser_xform(c, W, 1); ser_xform(c, W, 2); xf_pitch = D_PITCH;
}
static void ser_d14(void)   /* SER14 */
{
    snprintf(ser_stat, sizeof(ser_stat), "D: umisteni + IN-B 16 bit"); SER_PH("vyber klipu");
    SP("\n=== SERIE D (SER14) — umisteni snimku na MLV crop (152,60), pruhy TS16 (IN-B 16 bit koherentne), TS16b (+08064 0x30) ===\n");
    if (!ser_nmlv) ser_mlv_scan();
    int sel = -1;
    for (int i = 0; i < ser_nmlv; i++) { if (!ser_mlv[i].nv) ser_mlv_head(&ser_mlv[i], (uint8_t *)((uint32_t)cap_l0a | 0x40000000u)); if (ser_mlv[i].nv && (ser_mlv[i].vcls & 0x20u) && sel < 0) sel = i; }
    if (sel < 0) { SP("D: zadny LJ92 klip s VIDF\n"); ser_flush(); return; }
    ser_mlv_t *m = &ser_mlv[sel];
    if (!ser_dbuf) ser_dbuf = malloc(15u << 20);
    SP("D klip %s %dx%d | dbuf %x\n", m->path, m->xr, m->yr, (unsigned)ser_dbuf);
    if (!ser_dbuf) { ser_flush(); return; }
    uint8_t *src = (uint8_t *)((((uint32_t)ser_dbuf + 0xFFFu) & ~0xFFFu) | 0x40000000u), *dst = src + (5u << 20);
    sync_caches();
    uint32_t W = m->xr, H = m->yr, rms, tus, lk; int err, tl;
    if (W > 2080u || H > 2340u || !W || !H || m->vsz[0] > (5u << 20) - 0x1000u) { SP("D: rozmery/velikost mimo\n"); ser_flush(); return; }
    if (ser_dread(m, 0, src, &rms) != (int)m->vsz[0]) { SP("D: cteni selhalo\n"); ser_flush(); return; }
    SER_PH("pauza LV: dekod"); ser_flush();
    PauseLiveView(); msleep(500);
    memset(dst, 0, 3360u * 2340u);
    dec_rdch = 0x2Bu; dec_wrch = 0x21u; dec_full = 1;
    int dr = ser_decode(src, m->vsz[0], dst, W, H, 1, 0, &tus, &err, &tl, &lk);
    dec_full = 0;
    ResumeLiveView();
    { uint32_t t = (uint32_t)get_ms_clock(); while ((!lv || LV_PAUSED) && (uint32_t)get_ms_clock() - t < 8000u) msleep(100); }
    msleep(1500);
    SP("dekod v pauze LV: navrat %d maska %x za %d us\n", dr, (unsigned)dec_mask, (int)tus);
    { int b = ser_bounce(), h = ser_check(); (void)b; if (!h) { ser_bounce(); if (!ser_check()) { ser_abort = 1; return; } } }
    if (dr != 0 || dec_mask) { ser_flush(); return; }
    ser_ext = (uint8_t *)((uint32_t)dst & ~0x40000000u);
    ser_xform_p(dst, W, 3360u);   /* barvy pred umistenim (rozteč 3360) */
    uint16_t cx = 152, cy = 60; (void)cx; (void)cy;
    ser_place(dst, W * 14u / 8u, 152u * 14u / 8u, 60u);
    sync_caches();
    SP("umisteni: x 152 px (266 B), y 60 r. (MLV crop)\n"); ser_flush();
    int best = 0; uint32_t bz = 0xFFFFFFFFu;
    for (unsigned k = 0; k < COUNT(ser_D14S) && !ser_abort; k++) {
        ser_variant(&ser_D14S[k]); uint32_t z = cap_zero_rows();
        uint32_t fl = 0; for (uint32_t q = 0; q < (d4_n < D4_N ? d4_n : D4_N); q++) if ((d4_fl[q] & 0xFFFFu) == 1u) fl++;
        SP("   pruhy %s: nulovych radku L0 %d | flagy %d\n", ser_D14S[k].name, (int)z, (int)fl);
        if (cap_have && fl >= 40u && z < bz) { bz = z; best = (int)k; }
    }
    if (!ser_abort) { static ser_var_t fin; fin = ser_DFIN; fin.xreg = ser_D14S[best].xreg; fin.xval = ser_D14S[best].xval; fin.xl = ser_D14S[best].xl;
        SP("FIN = %s (nul %d)\n", ser_D14S[best].name, (int)bz); ser_flush(); ser_variant(&fin); }
    ser_ext = 0;
    ser_flush();
}
static void ser_d15(void)   /* SER15 */
{
    snprintf(ser_stat, sizeof(ser_stat), "D: T-A Canon topologie"); SER_PH("vyber klipu");
    SP("\n=== SERIE D (SER15) — T-A: pamet → ctecka 085D0 (RD 0x2A na RCon8) → prepro → IN-A (LV topologie) vs S0 IN-B ===\n");
    SP("T-A0 pasivne C0F085E0..0860C MMIO:"); for (uint32_t a = 0xC0F085E0u; a <= 0xC0F0860Cu; a += 4u) SP(" %x", (unsigned)MEM(a));
    SP("\n      stin:"); for (uint32_t a = 0xC0F085E0u; a <= 0xC0F0860Cu; a += 4u) SP(" %x", (unsigned)shamem_read(a));
    SP("\n      085D0..DC stin: %x %x %x %x | 08D3C %x | 08D70..8C:", (unsigned)shamem_read(0xC0F085D0u), (unsigned)shamem_read(0xC0F085D4u), (unsigned)shamem_read(0xC0F085D8u),
       (unsigned)shamem_read(0xC0F085DCu), (unsigned)shamem_read(0xC0F08D3Cu));
    for (uint32_t a = 0xC0F08D70u; a <= 0xC0F08D8Cu; a += 4u) SP(" %x", (unsigned)shamem_read(a));
    SP(" | 05040 %x | IN-A 38080 %x 38088 %x 38090 %x 38094 %x | 3801C %x 3881C %x\n", (unsigned)shamem_read(0xC0F05040u), (unsigned)shamem_read(0xC0F38080u), (unsigned)shamem_read(0xC0F38088u),
       (unsigned)shamem_read(0xC0F38090u), (unsigned)shamem_read(0xC0F38094u), (unsigned)shamem_read(0xC0F3801Cu), (unsigned)shamem_read(0xC0F3881Cu));
    ser_flush();
    if (!ser_nmlv) ser_mlv_scan();
    int sel = -1;
    for (int i = 0; i < ser_nmlv; i++) { if (!ser_mlv[i].nv) ser_mlv_head(&ser_mlv[i], (uint8_t *)((uint32_t)cap_l0a | 0x40000000u)); if (ser_mlv[i].nv && (ser_mlv[i].vcls & 0x20u) && sel < 0) sel = i; }
    if (sel < 0) { SP("D: zadny LJ92 klip s VIDF\n"); ser_flush(); return; }
    ser_mlv_t *m = &ser_mlv[sel];
    if (!ser_dbuf) ser_dbuf = malloc(15u << 20);
    SP("D klip %s %dx%d | dbuf %x\n", m->path, m->xr, m->yr, (unsigned)ser_dbuf);
    if (!ser_dbuf) { ser_flush(); return; }
    uint8_t *src = (uint8_t *)((((uint32_t)ser_dbuf + 0xFFFu) & ~0xFFFu) | 0x40000000u), *dst = src + (5u << 20);
    sync_caches();
    uint32_t W = m->xr, H = m->yr, rms, tus, lk; int err, tl;
    if (W > 2080u || H > 2340u || !W || !H || m->vsz[0] > (5u << 20) - 0x1000u) { SP("D: rozmery/velikost mimo\n"); ser_flush(); return; }
    if (ser_dread(m, 0, src, &rms) != (int)m->vsz[0]) { SP("D: cteni selhalo\n"); ser_flush(); return; }
    SER_PH("pauza LV: dekod"); ser_flush();
    PauseLiveView(); msleep(500);
    memset(dst, 0, 3360u * 2340u);
    dec_rdch = 0x2Bu; dec_wrch = 0x21u; dec_full = 1;
    int dr = ser_decode(src, m->vsz[0], dst, W, H, 1, 0, &tus, &err, &tl, &lk);
    dec_full = 0;
    ResumeLiveView();
    { uint32_t t = (uint32_t)get_ms_clock(); while ((!lv || LV_PAUSED) && (uint32_t)get_ms_clock() - t < 8000u) msleep(100); }
    msleep(1500);
    SP("dekod v pauze LV: navrat %d maska %x\n", dr, (unsigned)dec_mask);
    { int b = ser_bounce(), h = ser_check(); (void)b; if (!h) { ser_bounce(); if (!ser_check()) { ser_abort = 1; return; } } }
    if (dr != 0 || dec_mask) { ser_flush(); return; }
    ser_xform_p(dst, W, 3360u);
    ser_place(dst, W * 14u / 8u, 152u * 14u / 8u, 60u);
    sync_caches();
    ser_ext = (uint8_t *)((uint32_t)dst & ~0x40000000u);
    uint32_t z[2] = { 0xFFFFFFFFu, 0xFFFFFFFFu }, fls[2] = { 0, 0 };
    for (unsigned k = 0; k < COUNT(ser_D15S) && !ser_abort; k++) {
        SER_PH("%s", ser_D15S[k].name); ser_flush();
        ser_variant(&ser_D15S[k]); z[k] = cap_zero_rows();
        uint32_t fl = 0; for (uint32_t q = 0; q < (d4_n < D4_N ? d4_n : D4_N); q++) if ((d4_fl[q] & 0xFFFFu) == 1u) fl++;
        fls[k] = fl;
        SP("   %s: nulovych radku L0 %d | flagy %d | RD konec %x\n", ser_D15S[k].name, (int)z[k], (int)fl, (unsigned)(MEM(0xC0F30A08u)));
    }
    if (!ser_abort) {   /* FIN: TA1 jen kdyz vyrazne mene nul a flagy OK (SER14: vyber jen podle nul ukazal rozpadly obraz) */
        int use_ta = (z[1] < 200u && fls[1] >= 40u);
        SP("FIN = %s\n", use_ta ? "TA1" : "S0"); ser_flush();
        ser_variant(use_ta ? &ser_D15S[1] : &ser_D15S[0]);
    }
    ser_ext = 0;
    ser_flush();
}
static void ser_d16(void)   /* SER16 */
{
    snprintf(ser_stat, sizeof(ser_stat), "D: TA2 crossbar"); SER_PH("vyber klipu");
    SP("\n=== SERIE D (SER16) — TA2: TA1 + crossbar C0F370xx foto vs S0 IN-B ===\n");
    SP("T-A0 pasivne C0F085E0..0860C MMIO:"); for (uint32_t a = 0xC0F085E0u; a <= 0xC0F0860Cu; a += 4u) SP(" %x", (unsigned)MEM(a));
    SP("\n      stin:"); for (uint32_t a = 0xC0F085E0u; a <= 0xC0F0860Cu; a += 4u) SP(" %x", (unsigned)shamem_read(a));
    SP("\n      085D0..DC stin: %x %x %x %x | 08D3C %x | 08D70..8C:", (unsigned)shamem_read(0xC0F085D0u), (unsigned)shamem_read(0xC0F085D4u), (unsigned)shamem_read(0xC0F085D8u),
       (unsigned)shamem_read(0xC0F085DCu), (unsigned)shamem_read(0xC0F08D3Cu));
    for (uint32_t a = 0xC0F08D70u; a <= 0xC0F08D8Cu; a += 4u) SP(" %x", (unsigned)shamem_read(a));
    SP(" | 05040 %x | IN-A 38080 %x 38088 %x 38090 %x 38094 %x | 3801C %x 3881C %x\n", (unsigned)shamem_read(0xC0F05040u), (unsigned)shamem_read(0xC0F38080u), (unsigned)shamem_read(0xC0F38088u),
       (unsigned)shamem_read(0xC0F38090u), (unsigned)shamem_read(0xC0F38094u), (unsigned)shamem_read(0xC0F3801Cu), (unsigned)shamem_read(0xC0F3881Cu));
    ser_flush();
    if (!ser_nmlv) ser_mlv_scan();
    int sel = -1;
    for (int i = 0; i < ser_nmlv; i++) { if (!ser_mlv[i].nv) ser_mlv_head(&ser_mlv[i], (uint8_t *)((uint32_t)cap_l0a | 0x40000000u)); if (ser_mlv[i].nv && (ser_mlv[i].vcls & 0x20u) && sel < 0) sel = i; }
    if (sel < 0) { SP("D: zadny LJ92 klip s VIDF\n"); ser_flush(); return; }
    ser_mlv_t *m = &ser_mlv[sel];
    if (!ser_dbuf) ser_dbuf = malloc(15u << 20);
    SP("D klip %s %dx%d | dbuf %x\n", m->path, m->xr, m->yr, (unsigned)ser_dbuf);
    if (!ser_dbuf) { ser_flush(); return; }
    uint8_t *src = (uint8_t *)((((uint32_t)ser_dbuf + 0xFFFu) & ~0xFFFu) | 0x40000000u), *dst = src + (5u << 20);
    sync_caches();
    uint32_t W = m->xr, H = m->yr, rms, tus, lk; int err, tl;
    if (W > 2080u || H > 2340u || !W || !H || m->vsz[0] > (5u << 20) - 0x1000u) { SP("D: rozmery/velikost mimo\n"); ser_flush(); return; }
    if (ser_dread(m, 0, src, &rms) != (int)m->vsz[0]) { SP("D: cteni selhalo\n"); ser_flush(); return; }
    SER_PH("pauza LV: dekod"); ser_flush();
    PauseLiveView(); msleep(500);
    memset(dst, 0, 3360u * 2340u);
    dec_rdch = 0x2Bu; dec_wrch = 0x21u; dec_full = 1;
    int dr = ser_decode(src, m->vsz[0], dst, W, H, 1, 0, &tus, &err, &tl, &lk);
    dec_full = 0;
    ResumeLiveView();
    { uint32_t t = (uint32_t)get_ms_clock(); while ((!lv || LV_PAUSED) && (uint32_t)get_ms_clock() - t < 8000u) msleep(100); }
    msleep(1500);
    SP("dekod v pauze LV: navrat %d maska %x\n", dr, (unsigned)dec_mask);
    { int b = ser_bounce(), h = ser_check(); (void)b; if (!h) { ser_bounce(); if (!ser_check()) { ser_abort = 1; return; } } }
    if (dr != 0 || dec_mask) { ser_flush(); return; }
    ser_xform_p(dst, W, 3360u);
    ser_place(dst, W * 14u / 8u, 152u * 14u / 8u, 60u);
    sync_caches();
    ser_ext = (uint8_t *)((uint32_t)dst & ~0x40000000u);
    ta2_save[0] = (uint32_t)shamem_read(0xC0F37070u); ta2_save[1] = (uint32_t)shamem_read(0xC0F37078u); ta2_save[2] = (uint32_t)shamem_read(0xC0F3707Cu); ta2_save[3] = (uint32_t)shamem_read(0xC0F37074u);
    SP("LV crossbar (obnova po TA2): 37070 %x 37078 %x 3707C %x 37074 %x\n", (unsigned)ta2_save[0], (unsigned)ta2_save[1], (unsigned)ta2_save[2], (unsigned)ta2_save[3]);
    uint32_t z[2] = { 0xFFFFFFFFu, 0xFFFFFFFFu }, fls[2] = { 0, 0 };
    for (unsigned k = 0; k < COUNT(ser_D16S) && !ser_abort; k++) {
        SER_PH("%s", ser_D16S[k].name); ser_flush();
        ser_variant(&ser_D16S[k]); z[k] = cap_zero_rows();
        uint32_t fl = 0; for (uint32_t q = 0; q < (d4_n < D4_N ? d4_n : D4_N); q++) if ((d4_fl[q] & 0xFFFFu) == 1u) fl++;
        fls[k] = fl;
        uint32_t rde = MEM(0xC0F30A08u) & 0x3FFFFFFFu, rdb = (uint32_t)dst & 0x3FFFFFFFu;
        SP("   %s: nulovych radku L0 %d | flagy %d | RD konec %x = %d radku zdroje\n", ser_D16S[k].name, (int)z[k], (int)fl, (unsigned)rde, rde > rdb ? (int)((rde - rdb) / 3640u) : -1);
    }
    if (!ser_abort) {   /* FIN: TA1 jen kdyz vyrazne mene nul a flagy OK (SER14: vyber jen podle nul ukazal rozpadly obraz) */
        int use_ta = (z[1] < 200u && fls[1] >= 40u);
        SP("FIN = %s\n", use_ta ? "TA1" : "S0"); ser_flush();
        ser_variant(use_ta ? &ser_D16S[1] : &ser_D16S[0]);
    }
    ser_ext = 0;
    ser_flush();
}
static void ser_d17(void)   /* SER17 */
{
    snprintf(ser_stat, sizeof(ser_stat), "D: IN-A z portu 2"); SER_PH("vyber klipu");
    SP("\n=== SERIE D (SER17) — TA2-1: recept S0, jen Shrek IN-B → IN-A (3801C=0x22) ===\n");
    SP("T-A0 pasivne C0F085E0..0860C MMIO:"); for (uint32_t a = 0xC0F085E0u; a <= 0xC0F0860Cu; a += 4u) SP(" %x", (unsigned)MEM(a));
    SP("\n      stin:"); for (uint32_t a = 0xC0F085E0u; a <= 0xC0F0860Cu; a += 4u) SP(" %x", (unsigned)shamem_read(a));
    SP("\n      085D0..DC stin: %x %x %x %x | 08D3C %x | 08D70..8C:", (unsigned)shamem_read(0xC0F085D0u), (unsigned)shamem_read(0xC0F085D4u), (unsigned)shamem_read(0xC0F085D8u),
       (unsigned)shamem_read(0xC0F085DCu), (unsigned)shamem_read(0xC0F08D3Cu));
    for (uint32_t a = 0xC0F08D70u; a <= 0xC0F08D8Cu; a += 4u) SP(" %x", (unsigned)shamem_read(a));
    SP(" | 05040 %x | IN-A 38080 %x 38088 %x 38090 %x 38094 %x | 3801C %x 3881C %x\n", (unsigned)shamem_read(0xC0F05040u), (unsigned)shamem_read(0xC0F38080u), (unsigned)shamem_read(0xC0F38088u),
       (unsigned)shamem_read(0xC0F38090u), (unsigned)shamem_read(0xC0F38094u), (unsigned)shamem_read(0xC0F3801Cu), (unsigned)shamem_read(0xC0F3881Cu));
    ser_flush();
    if (!ser_nmlv) ser_mlv_scan();
    int sel = -1;
    for (int i = 0; i < ser_nmlv; i++) { if (!ser_mlv[i].nv) ser_mlv_head(&ser_mlv[i], (uint8_t *)((uint32_t)cap_l0a | 0x40000000u)); if (ser_mlv[i].nv && (ser_mlv[i].vcls & 0x20u) && sel < 0) sel = i; }
    if (sel < 0) { SP("D: zadny LJ92 klip s VIDF\n"); ser_flush(); return; }
    ser_mlv_t *m = &ser_mlv[sel];
    if (!ser_dbuf) ser_dbuf = malloc(15u << 20);
    SP("D klip %s %dx%d | dbuf %x\n", m->path, m->xr, m->yr, (unsigned)ser_dbuf);
    if (!ser_dbuf) { ser_flush(); return; }
    uint8_t *src = (uint8_t *)((((uint32_t)ser_dbuf + 0xFFFu) & ~0xFFFu) | 0x40000000u), *dst = src + (5u << 20);
    sync_caches();
    uint32_t W = m->xr, H = m->yr, rms, tus, lk; int err, tl;
    if (W > 2080u || H > 2340u || !W || !H || m->vsz[0] > (5u << 20) - 0x1000u) { SP("D: rozmery/velikost mimo\n"); ser_flush(); return; }
    if (ser_dread(m, 0, src, &rms) != (int)m->vsz[0]) { SP("D: cteni selhalo\n"); ser_flush(); return; }
    SER_PH("pauza LV: dekod"); ser_flush();
    PauseLiveView(); msleep(500);
    memset(dst, 0, 3360u * 2340u);
    dec_rdch = 0x2Bu; dec_wrch = 0x21u; dec_full = 1;
    int dr = ser_decode(src, m->vsz[0], dst, W, H, 1, 0, &tus, &err, &tl, &lk);
    dec_full = 0;
    ResumeLiveView();
    { uint32_t t = (uint32_t)get_ms_clock(); while ((!lv || LV_PAUSED) && (uint32_t)get_ms_clock() - t < 8000u) msleep(100); }
    msleep(1500);
    SP("dekod v pauze LV: navrat %d maska %x\n", dr, (unsigned)dec_mask);
    { int b = ser_bounce(), h = ser_check(); (void)b; if (!h) { ser_bounce(); if (!ser_check()) { ser_abort = 1; return; } } }
    if (dr != 0 || dec_mask) { ser_flush(); return; }
    ser_xform_p(dst, W, 3360u);
    ser_place(dst, W * 14u / 8u, 152u * 14u / 8u, 60u);
    sync_caches();
    ser_ext = (uint8_t *)((uint32_t)dst & ~0x40000000u);
    SP("LV stin: 3801C %x 3881C %x 38080 %x 38088 %x 38090 %x 38094 %x 38120 %x 38018 %x | p1 %x p2 %x\n", (unsigned)shamem_read(0xC0F3801Cu), (unsigned)shamem_read(0xC0F3881Cu),
       (unsigned)shamem_read(0xC0F38080u), (unsigned)shamem_read(0xC0F38088u), (unsigned)shamem_read(0xC0F38090u), (unsigned)shamem_read(0xC0F38094u), (unsigned)shamem_read(0xC0F38120u),
       (unsigned)shamem_read(0xC0F38018u), (unsigned)MEM(0x0002D324u + 0x24u), (unsigned)MEM(0x0002D324u + 0x28u));
    uint32_t z[3] = { 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu }, fls[3] = { 0, 0, 0 }, rws[3] = { 0, 0, 0 };
    for (unsigned k = 0; k < COUNT(ser_D17S) && !ser_abort; k++) {
        SER_PH("%s", ser_D17S[k].name); ser_flush();
        ser_variant(&ser_D17S[k]); z[k] = cap_zero_rows();
        uint32_t fl = 0; for (uint32_t q = 0; q < (d4_n < D4_N ? d4_n : D4_N); q++) if ((d4_fl[q] & 0xFFFFu) == 1u) fl++;
        fls[k] = fl;
        uint32_t rde = MEM(0xC0F30A08u) & 0x3FFFFFFFu, rdb = (uint32_t)dst & 0x3FFFFFFFu;
        rws[k] = rde > rdb ? (rde - rdb) / 3640u : 0;
        SP("   %s: nulovych radku L0 %d | flagy %d | RD %d radku zdroje\n", ser_D17S[k].name, (int)z[k], (int)fl, (int)rws[k]);
    }
    if (!ser_abort) {   /* FIN: jen varianta, ktera precetla cely zdroj, ma flagy a vyrazne mene nul nez S0 */
        int b = 0;
        for (int k = 1; k < 3; k++) if (rws[k] >= 2300u && fls[k] >= 40u && z[k] + 100u < z[b]) b = k;
        SP("FIN = %s\n", ser_D17S[b].name); ser_flush();
        static ser_var_t fin; fin = ser_D17S[b]; fin.frames = 240u; fin.name = "FIN 10 s";
        ser_variant(&fin);
    }
    ser_ext = 0;
    ser_flush();
}
static void ser_d18(void)   /* SER18: uroven zdroje pro IN-A */
{
    snprintf(ser_stat, sizeof(ser_stat), "D: urovne pro IN-A"); SER_PH("vyber klipu");
    SP("\n=== SERIE D (SER18) — TB1 (IN-A, bez pruhu) s ruznou pripravou zdroje: U0 surove, U1 cerna 512, U2 WB kolem 2047, U3 cerna+WB ===\n");
    if (!ser_nmlv) ser_mlv_scan();
    int sel = -1;
    for (int i = 0; i < ser_nmlv; i++) { if (!ser_mlv[i].nv) ser_mlv_head(&ser_mlv[i], (uint8_t *)((uint32_t)cap_l0a | 0x40000000u)); if (ser_mlv[i].nv && (ser_mlv[i].vcls & 0x20u) && sel < 0) sel = i; }
    if (sel < 0) { SP("D: zadny LJ92 klip s VIDF\n"); ser_flush(); return; }
    ser_mlv_t *m = &ser_mlv[sel];
    if (!ser_dbuf) ser_dbuf = malloc(15u << 20);
    SP("D klip %s %dx%d | dbuf %x\n", m->path, m->xr, m->yr, (unsigned)ser_dbuf);
    if (!ser_dbuf) { ser_flush(); return; }
    uint8_t *src = (uint8_t *)((((uint32_t)ser_dbuf + 0xFFFu) & ~0xFFFu) | 0x40000000u), *dst = src + (5u << 20);
    sync_caches();
    uint32_t W = m->xr, H = m->yr, rms, tus, lk; int err, tl;
    if (W > 2080u || H > 2340u || !W || !H || m->vsz[0] > (5u << 20) - 0x1000u) { SP("D: rozmery/velikost mimo\n"); ser_flush(); return; }
    if (ser_dread(m, 0, src, &rms) != (int)m->vsz[0]) { SP("D: cteni selhalo\n"); ser_flush(); return; }
    static const char *un[4] = { "U0 surove (cerna 2047, bez WB)", "U1 cerna 512, bez WB", "U2 WB kolem 2047", "U3 cerna 512 + WB (SER17)" };
    uint32_t zr[4], sr[4], fl4[4], rw[4]; int best = -1;
    for (int u = 0; u < 4 && !ser_abort; u++) {
        SER_PH("%s: pauza LV + dekod", un[u]); ser_flush();
        PauseLiveView(); msleep(500);
        memset(dst, 0, D_PITCH * D_ROWS);
        dec_rdch = 0x2Bu; dec_wrch = 0x21u; dec_full = 1;
        int dr = ser_decode(src, m->vsz[0], dst, W, H, 1, 0, &tus, &err, &tl, &lk);
        dec_full = 0;
        ResumeLiveView();
        { uint32_t t = (uint32_t)get_ms_clock(); while ((!lv || LV_PAUSED) && (uint32_t)get_ms_clock() - t < 8000u) msleep(100); }
        msleep(1500);
        { int b = ser_bounce(), h = ser_check(); (void)b; if (!h) { ser_bounce(); if (!ser_check()) { ser_abort = 1; break; } } }
        if (dr != 0 || dec_mask) { SP("%s: dekod selhal %d\n", un[u], dr); continue; }
        if (u == 1) { xf_pitch = 3360u; ser_xform((uint8_t *)((uint32_t)dst & ~0x40000000u), W, 1); xf_pitch = D_PITCH; }
        if (u == 2) { xf_pitch = 3360u; ser_xform((uint8_t *)((uint32_t)dst & ~0x40000000u), W, 3); xf_pitch = D_PITCH; }
        if (u == 3) ser_xform_p(dst, W, 3360u);
        ser_place(dst, W * 14u / 8u, 152u * 14u / 8u, 60u);
        sync_caches();
        ser_ext = (uint8_t *)((uint32_t)dst & ~0x40000000u);
        static ser_var_t v; v = ser_TB1; v.name = un[u];
        ser_variant(&v);
        zr[u] = cap_zero_rows(); sr[u] = cap_stripe_runs();
        uint32_t fl = 0; for (uint32_t q = 0; q < (d4_n < D4_N ? d4_n : D4_N); q++) if ((d4_fl[q] & 0xFFFFu) == 1u) fl++;
        fl4[u] = fl;
        uint32_t rde = MEM(0xC0F30A08u) & 0x3FFFFFFFu, rdb = (uint32_t)dst & 0x3FFFFFFFu; rw[u] = rde > rdb ? (rde - rdb) / 3640u : 0;
        SP("   %s: nulovych radku L0 %d | kratkych der (pruhy) %d | flagy %d | RD %d r.\n", un[u], (int)zr[u], (int)sr[u], (int)fl, (int)rw[u]);
        if (rw[u] >= 2300u && fl >= 40u && sr[u] < 20u && (best < 0 || zr[u] < zr[best])) best = u;
        ser_flush();
    }
    if (!ser_abort && best >= 0) {   /* FIN: nejlepsi uroven ⇒ znovu dekodovat a 10 s */
        SP("FIN = %s\n", un[best]); ser_flush();
        PauseLiveView(); msleep(500);
        memset(dst, 0, D_PITCH * D_ROWS);
        dec_rdch = 0x2Bu; dec_wrch = 0x21u; dec_full = 1;
        int dr = ser_decode(src, m->vsz[0], dst, W, H, 1, 0, &tus, &err, &tl, &lk);
        dec_full = 0;
        ResumeLiveView();
        { uint32_t t = (uint32_t)get_ms_clock(); while ((!lv || LV_PAUSED) && (uint32_t)get_ms_clock() - t < 8000u) msleep(100); }
        msleep(1500);
        { int b = ser_bounce(), h = ser_check(); (void)b; if (!h) { ser_bounce(); if (!ser_check()) { ser_abort = 1; } } }
        if (!ser_abort && dr == 0 && !dec_mask) {
            if (best == 1) { xf_pitch = 3360u; ser_xform((uint8_t *)((uint32_t)dst & ~0x40000000u), W, 1); xf_pitch = D_PITCH; }
            if (best == 2) { xf_pitch = 3360u; ser_xform((uint8_t *)((uint32_t)dst & ~0x40000000u), W, 3); xf_pitch = D_PITCH; }
            if (best == 3) ser_xform_p(dst, W, 3360u);
            ser_place(dst, W * 14u / 8u, 152u * 14u / 8u, 60u); sync_caches();
            ser_ext = (uint8_t *)((uint32_t)dst & ~0x40000000u);
            static ser_var_t fin; fin = ser_TB1; fin.frames = 240u; fin.name = "FIN 10 s";
            ser_variant(&fin);
        }
    } else if (!ser_abort) SP("FIN: zadna varianta nesplnila (RD>=2300, flagy>=40, pruhu<20)\n");
    ser_ext = 0;
    ser_flush();
}
static void ser_d19(void)   /* SER19: Bayer faze pro IN-A (surova data) */
{
    snprintf(ser_stat, sizeof(ser_stat), "D: Bayer faze IN-A"); SER_PH("vyber klipu");
    SP("\n=== SERIE D (SER19) — TB1 (IN-A) + surova data (U0), posun umisteni o 1 px: Y60 (SER18), Y61, Y59, X+1, X+1/Y61 ===\n");
    if (!ser_nmlv) ser_mlv_scan();
    int sel = -1;
    for (int i = 0; i < ser_nmlv; i++) { if (!ser_mlv[i].nv) ser_mlv_head(&ser_mlv[i], (uint8_t *)((uint32_t)cap_l0a | 0x40000000u)); if (ser_mlv[i].nv && (ser_mlv[i].vcls & 0x20u) && sel < 0) sel = i; }
    if (sel < 0) { SP("D: zadny LJ92 klip s VIDF\n"); ser_flush(); return; }
    ser_mlv_t *m = &ser_mlv[sel];
    if (!ser_dbuf) ser_dbuf = malloc(15u << 20);
    SP("D klip %s %dx%d | dbuf %x\n", m->path, m->xr, m->yr, (unsigned)ser_dbuf);
    if (!ser_dbuf) { ser_flush(); return; }
    uint8_t *src = (uint8_t *)((((uint32_t)ser_dbuf + 0xFFFu) & ~0xFFFu) | 0x40000000u), *dst = src + (5u << 20);
    sync_caches();
    uint32_t W = m->xr, H = m->yr, rms, tus, lk; int err, tl;
    if (W > 2080u || H > 2340u || !W || !H || m->vsz[0] > (5u << 20) - 0x1000u) { SP("D: rozmery/velikost mimo\n"); ser_flush(); return; }
    if (ser_dread(m, 0, src, &rms) != (int)m->vsz[0]) { SP("D: cteni selhalo\n"); ser_flush(); return; }
    static const struct { const char *n; int x1; uint32_t y; } V[5] = { { "F0 Y60 (SER18 U0)", 0, 60 }, { "F1 Y61", 0, 61 }, { "F2 Y59", 0, 59 }, { "F3 X+1 Y60", 1, 60 }, { "F4 X+1 Y61", 1, 61 } };
    int best = -1, buv = 0x7FFFFFFF;
    for (int u = 0; u < 5 && !ser_abort; u++) {
        SER_PH("%s: pauza LV + dekod", V[u].n); ser_flush();
        PauseLiveView(); msleep(500);
        memset(dst, 0, D_PITCH * D_ROWS);
        dec_rdch = 0x2Bu; dec_wrch = 0x21u; dec_full = 1;
        int dr = ser_decode(src, m->vsz[0], dst, W, H, 1, 0, &tus, &err, &tl, &lk);
        dec_full = 0;
        ResumeLiveView();
        { uint32_t t = (uint32_t)get_ms_clock(); while ((!lv || LV_PAUSED) && (uint32_t)get_ms_clock() - t < 8000u) msleep(100); }
        msleep(1500);
        { int b = ser_bounce(), h = ser_check(); (void)b; if (!h) { ser_bounce(); if (!ser_check()) { ser_abort = 1; break; } } }
        if (dr != 0 || dec_mask) { SP("%s: dekod selhal %d\n", V[u].n, dr); continue; }
        if (V[u].x1) ser_shiftx1(dst, W, 3360u);   /* nekesovany alias (cerstvy DMA vystup) */
        ser_place(dst, W * 14u / 8u, 152u * 14u / 8u, V[u].y);
        sync_caches();
        ser_ext = (uint8_t *)((uint32_t)dst & ~0x40000000u);
        static ser_var_t v; v = ser_TB1; v.name = V[u].n;
        ser_variant(&v);
        uint32_t zr = cap_zero_rows(), sr = cap_stripe_runs();
        int uu = 0, vv = 0, uv = cap_uv10(&uu, &vv);
        uint32_t fl = 0; for (uint32_t q = 0; q < (d4_n < D4_N ? d4_n : D4_N); q++) if ((d4_fl[q] & 0xFFFFu) == 1u) fl++;
        uint32_t rde = MEM(0xC0F30A08u) & 0x3FFFFFFFu, rdb = (uint32_t)dst & 0x3FFFFFFFu, rw = rde > rdb ? (rde - rdb) / 3640u : 0;
        SP("   %s: nul %d | kratkych der %d | flagy %d | RD %d r. | develop U %d.%d V %d.%d (|U|+|V| x10 = %d)\n", V[u].n, (int)zr, (int)sr, (int)fl, (int)rw,
           uu / 10, (uu < 0 ? -uu : uu) % 10, vv / 10, (vv < 0 ? -vv : vv) % 10, uv);
        if (rw >= 2300u && fl >= 40u && sr < 20u && uv < buv) { buv = uv; best = u; }
        ser_flush();
    }
    if (!ser_abort && best >= 0) {
        SP("FIN = %s (|U|+|V| x10 = %d)\n", V[best].n, buv); ser_flush();
        PauseLiveView(); msleep(500);
        memset(dst, 0, D_PITCH * D_ROWS);
        dec_rdch = 0x2Bu; dec_wrch = 0x21u; dec_full = 1;
        int dr = ser_decode(src, m->vsz[0], dst, W, H, 1, 0, &tus, &err, &tl, &lk);
        dec_full = 0;
        ResumeLiveView();
        { uint32_t t = (uint32_t)get_ms_clock(); while ((!lv || LV_PAUSED) && (uint32_t)get_ms_clock() - t < 8000u) msleep(100); }
        msleep(1500);
        { int b = ser_bounce(), h = ser_check(); (void)b; if (!h) { ser_bounce(); if (!ser_check()) ser_abort = 1; } }
        if (!ser_abort && dr == 0 && !dec_mask) {
            if (V[best].x1) ser_shiftx1(dst, W, 3360u);   /* nekesovany alias (cerstvy DMA vystup) */
            ser_place(dst, W * 14u / 8u, 152u * 14u / 8u, V[best].y); sync_caches();
            ser_ext = (uint8_t *)((uint32_t)dst & ~0x40000000u);
            static ser_var_t fin; fin = ser_TB1; fin.frames = 240u; fin.name = "FIN 10 s";
            ser_variant(&fin);
        }
    }
    ser_ext = 0;
    ser_flush();
}
static void ser_d20(void)   /* SER20: WB pro IN-A (Y61) */
{
    snprintf(ser_stat, sizeof(ser_stat), "D: WB pro IN-A"); SER_PH("vyber klipu");
    SP("\n=== SERIE D (SER20) — TB1 (IN-A) + Y61 + CPU WB kolem cerne 2047; cil = barvy S0 (U +2.8 V -3.7) ===\n");
    if (!ser_nmlv) ser_mlv_scan();
    int sel = -1;
    for (int i = 0; i < ser_nmlv; i++) { if (!ser_mlv[i].nv) ser_mlv_head(&ser_mlv[i], (uint8_t *)((uint32_t)cap_l0a | 0x40000000u)); if (ser_mlv[i].nv && (ser_mlv[i].vcls & 0x20u) && sel < 0) sel = i; }
    if (sel < 0) { SP("D: zadny LJ92 klip s VIDF\n"); ser_flush(); return; }
    ser_mlv_t *m = &ser_mlv[sel];
    if (!ser_dbuf) ser_dbuf = malloc(15u << 20);
    SP("D klip %s %dx%d | dbuf %x\n", m->path, m->xr, m->yr, (unsigned)ser_dbuf);
    if (!ser_dbuf) { ser_flush(); return; }
    uint8_t *src = (uint8_t *)((((uint32_t)ser_dbuf + 0xFFFu) & ~0xFFFu) | 0x40000000u), *dst = src + (5u << 20);
    sync_caches();
    uint32_t W = m->xr, H = m->yr, rms, tus, lk; int err, tl;
    if (W > 2080u || H > 2340u || !W || !H || m->vsz[0] > (5u << 20) - 0x1000u) { SP("D: rozmery/velikost mimo\n"); ser_flush(); return; }
    if (ser_dread(m, 0, src, &rms) != (int)m->vsz[0]) { SP("D: cteni selhalo\n"); ser_flush(); return; }
    static const struct { const char *n; uint32_t gr, gb; } V[5] = {
        { "G0 bez WB (SER19 F1)", 1024u, 1024u }, { "G1 WB 1.8/1.6", 1843u, 1638u }, { "G2 WB 2.12/1.81", 2171u, 1853u }, { "G3 WB 2.4/2.0", 2458u, 2048u }, { "G4 WB 2.12/1.4", 2171u, 1434u } };
    int best = -1, bd = 0x7FFFFFFF;
    for (int u = 0; u < 5 && !ser_abort; u++) {
        SER_PH("%s: pauza LV + dekod", V[u].n); ser_flush();
        PauseLiveView(); msleep(500);
        memset(dst, 0, D_PITCH * D_ROWS);
        dec_rdch = 0x2Bu; dec_wrch = 0x21u; dec_full = 1;
        int dr = ser_decode(src, m->vsz[0], dst, W, H, 1, 0, &tus, &err, &tl, &lk);
        dec_full = 0;
        ResumeLiveView();
        { uint32_t t = (uint32_t)get_ms_clock(); while ((!lv || LV_PAUSED) && (uint32_t)get_ms_clock() - t < 8000u) msleep(100); }
        msleep(1500);
        { int b = ser_bounce(), h = ser_check(); (void)b; if (!h) { ser_bounce(); if (!ser_check()) { ser_abort = 1; break; } } }
        if (dr != 0 || dec_mask) { SP("%s: dekod selhal %d\n", V[u].n, dr); continue; }
        if (V[u].gr != 1024u || V[u].gb != 1024u) { xf_pitch = 3360u; xf_gr = V[u].gr; xf_gb = V[u].gb; ser_xform((uint8_t *)((uint32_t)dst & ~0x40000000u), W, 4); xf_pitch = D_PITCH; }
        ser_place(dst, W * 14u / 8u, 152u * 14u / 8u, 61u);
        sync_caches();
        ser_ext = (uint8_t *)((uint32_t)dst & ~0x40000000u);
        static ser_var_t v; v = ser_TB1; v.name = V[u].n;
        ser_variant(&v);
        uint32_t zr = cap_zero_rows(), sr = cap_stripe_runs();
        int uu = 0, vv = 0; cap_uv10(&uu, &vv);
        int d = (uu - 28 < 0 ? 28 - uu : uu - 28) + (vv + 37 < 0 ? -(vv + 37) : vv + 37);   /* vzdalenost od S0 (U +2.8 V -3.7) ×10 */
        uint32_t fl = 0; for (uint32_t q = 0; q < (d4_n < D4_N ? d4_n : D4_N); q++) if ((d4_fl[q] & 0xFFFFu) == 1u) fl++;
        uint32_t rde = MEM(0xC0F30A08u) & 0x3FFFFFFFu, rdb = (uint32_t)dst & 0x3FFFFFFFu, rw = rde > rdb ? (rde - rdb) / 3640u : 0;
        SP("   %s: nul %d | kratkych der %d | flagy %d | RD %d r. | develop U %d V %d (x10) | odchylka od S0 %d\n", V[u].n, (int)zr, (int)sr, (int)fl, (int)rw, uu, vv, d);
        if (rw >= 2300u && fl >= 40u && sr < 20u && d < bd) { bd = d; best = u; }
        ser_flush();
    }
    if (!ser_abort && best >= 0) {
        SP("FIN = %s (odchylka %d)\n", V[best].n, bd); ser_flush();
        PauseLiveView(); msleep(500);
        memset(dst, 0, D_PITCH * D_ROWS);
        dec_rdch = 0x2Bu; dec_wrch = 0x21u; dec_full = 1;
        int dr = ser_decode(src, m->vsz[0], dst, W, H, 1, 0, &tus, &err, &tl, &lk);
        dec_full = 0;
        ResumeLiveView();
        { uint32_t t = (uint32_t)get_ms_clock(); while ((!lv || LV_PAUSED) && (uint32_t)get_ms_clock() - t < 8000u) msleep(100); }
        msleep(1500);
        { int b = ser_bounce(), h = ser_check(); (void)b; if (!h) { ser_bounce(); if (!ser_check()) ser_abort = 1; } }
        if (!ser_abort && dr == 0 && !dec_mask) {
            if (V[best].gr != 1024u || V[best].gb != 1024u) { xf_pitch = 3360u; xf_gr = V[best].gr; xf_gb = V[best].gb; ser_xform((uint8_t *)((uint32_t)dst & ~0x40000000u), W, 4); xf_pitch = D_PITCH; }
            ser_place(dst, W * 14u / 8u, 152u * 14u / 8u, 61u); sync_caches();
            ser_ext = (uint8_t *)((uint32_t)dst & ~0x40000000u);
            static ser_var_t fin; fin = ser_TB1; fin.frames = 240u; fin.name = "FIN 10 s";
            ser_variant(&fin);
        }
    }
    ser_ext = 0;
    ser_flush();
}
static int ser_dec_place(ser_mlv_t *m, uint8_t *src, uint8_t *dst, uint32_t gr, uint32_t gb)   /* SER21: pauza LV + dekod + WB (×1024) + umisteni Y61 */
{
    uint32_t W = m->xr, H = m->yr, tus, lk; int err, tl;
    PauseLiveView(); msleep(500);
    memset(dst, 0, D_PITCH * D_ROWS);
    dec_rdch = 0x2Bu; dec_wrch = 0x21u; dec_full = 1;
    int dr = ser_decode(src, m->vsz[0], dst, W, H, 1, 0, &tus, &err, &tl, &lk);
    dec_full = 0;
    ResumeLiveView();
    { uint32_t t = (uint32_t)get_ms_clock(); while ((!lv || LV_PAUSED) && (uint32_t)get_ms_clock() - t < 8000u) msleep(100); }
    msleep(1500);
    { int b = ser_bounce(), h = ser_check(); (void)b; if (!h) { ser_bounce(); if (!ser_check()) { ser_abort = 1; return 0; } } }
    if (dr != 0 || dec_mask) return 0;
    if (gr != 1024u || gb != 1024u) { xf_pitch = 3360u; xf_gr = gr; xf_gb = gb; ser_xform((uint8_t *)((uint32_t)dst & ~0x40000000u), W, 4); xf_pitch = D_PITCH; }
    ser_place(dst, W * 14u / 8u, 152u * 14u / 8u, 61u);
    sync_caches();
    ser_ext = (uint8_t *)((uint32_t)dst & ~0x40000000u);
    return 1;
}
static void ser_d21(void)   /* SER21: auto-WB smycka pro IN-A */
{
    snprintf(ser_stat, sizeof(ser_stat), "D: auto WB pro IN-A"); SER_PH("vyber klipu");
    SP("\n=== SERIE D (SER21) — TB1 (IN-A) + Y61, auto-WB: 5 iteraci zisku R/B podle U/V developu, cil gray-world S0 (U +2.8 V -3.7) ===\n");
    if (!ser_nmlv) ser_mlv_scan();
    int sel = -1;
    for (int i = 0; i < ser_nmlv; i++) { if (!ser_mlv[i].nv) ser_mlv_head(&ser_mlv[i], (uint8_t *)((uint32_t)cap_l0a | 0x40000000u)); if (ser_mlv[i].nv && (ser_mlv[i].vcls & 0x20u) && sel < 0) sel = i; }
    if (sel < 0) { SP("D: zadny LJ92 klip s VIDF\n"); ser_flush(); return; }
    ser_mlv_t *m = &ser_mlv[sel];
    if (!ser_dbuf) ser_dbuf = malloc(15u << 20);
    SP("D klip %s %dx%d | dbuf %x\n", m->path, m->xr, m->yr, (unsigned)ser_dbuf);
    if (!ser_dbuf) { ser_flush(); return; }
    uint8_t *src = (uint8_t *)((((uint32_t)ser_dbuf + 0xFFFu) & ~0xFFFu) | 0x40000000u), *dst = src + (5u << 20);
    sync_caches();
    uint32_t rms;
    if (m->xr > 2080u || m->yr > 2340u || !m->xr || !m->yr || m->vsz[0] > (5u << 20) - 0x1000u) { SP("D: rozmery/velikost mimo\n"); ser_flush(); return; }
    if (ser_dread(m, 0, src, &rms) != (int)m->vsz[0]) { SP("D: cteni selhalo\n"); ser_flush(); return; }
    int gr = 1434, gb = 717;   /* start z odhadu SER20: R ~1.4, B ~0.7 (×1024) */
    int bgr = gr, bgb = gb, bd = 0x7FFFFFFF;
    for (int it = 0; it < 5 && !ser_abort; it++) {
        SER_PH("auto WB krok %d: R %d B %d", it, gr, gb); ser_flush();
        if (!ser_dec_place(m, src, dst, (uint32_t)gr, (uint32_t)gb)) { SP("krok %d: dekod selhal\n", it); continue; }
        static ser_var_t v; v = ser_TB1; static char nm[40]; snprintf(nm, sizeof(nm), "W%d R%d B%d", it, gr, gb); v.name = nm;
        ser_variant(&v);
        uint32_t sr = cap_stripe_runs(); int uu = 0, vv = 0; cap_uv10(&uu, &vv);
        int d = (uu - 28 < 0 ? 28 - uu : uu - 28) + (vv + 37 < 0 ? -(vv + 37) : vv + 37);
        uint32_t fl = 0; for (uint32_t q = 0; q < (d4_n < D4_N ? d4_n : D4_N); q++) if ((d4_fl[q] & 0xFFFFu) == 1u) fl++;
        SP("   krok %d: zisk R %d/1024 B %d/1024 | develop U %d V %d (x10) | odchylka %d | kratkych der %d | flagy %d\n", it, gr, gb, uu, vv, d, (int)sr, (int)fl);
        if (sr < 20u && fl >= 40u && d < bd) { bd = d; bgr = gr; bgb = gb; }
        /* Newton (SER20): dV/dR ~ 4.2 (x10 na 0.1 zisku) ⇒ 42 x10 na 1024; dU/dB ~ 38 x10 na 1024 */
        gr += ((-37 - vv) * 1024) / 420; gb += ((28 - uu) * 1024) / 380;
        if (gr < 300) gr = 300; if (gr > 3500) gr = 3500; if (gb < 200) gb = 200; if (gb > 3000) gb = 3000;
        ser_flush();
    }
    if (!ser_abort && bd < 0x7FFFFFFF) {
        SP("FIN = R %d B %d (odchylka %d)\n", bgr, bgb, bd); ser_flush();
        if (ser_dec_place(m, src, dst, (uint32_t)bgr, (uint32_t)bgb)) { static ser_var_t fin; fin = ser_TB1; fin.frames = 240u; fin.name = "FIN 10 s"; ser_variant(&fin); }
    }
    ser_ext = 0;
    ser_flush();
}
/* SER22: gray-world z dekodovanych dat (cerna 2047, RGGB R na (0,0)) ⇒ zisky G/R, G/B ×1024; korekce IN-A z SER21 (1312: GW 2.12/1.81 ⇒ dobre 1.40/0.70) */
static uint32_t INA_KR = 676u, INA_KB = 396u;   /* korekce IN-A ×1024 (SER21 pri AWB); SER23 kalibruje pro pevny WB 5500 K */
static void ser_grayworld(uint8_t *dst_unc, uint32_t W, uint32_t *gr, uint32_t *gb, uint32_t *mr, uint32_t *mg, uint32_t *mb)
{
    uint32_t sr = 0, sg = 0, sb = 0, nr = 0, ng = 0, nb = 0;
    for (uint32_t r = 0; r < 2340u; r += 6u) for (uint32_t rr = 0; rr < 2u; rr++) {
        volatile uint16_t *w = (volatile uint16_t *)(dst_unc + (r + rr) * 3360u);
        for (uint32_t b = 0; b < W / 8u; b += 3u) { volatile uint16_t *q = w + 7u * b; uint32_t v[8];
            v[0] = q[0] >> 2; v[1] = (q[0] & 3u) << 12 | q[1] >> 4; v[2] = (q[1] & 0xFu) << 10 | q[2] >> 6; v[3] = (q[2] & 0x3Fu) << 8 | q[3] >> 8;
            v[4] = (q[3] & 0xFFu) << 6 | q[4] >> 10; v[5] = (q[4] & 0x3FFu) << 4 | q[5] >> 12; v[6] = (q[5] & 0xFFFu) << 2 | q[6] >> 14; v[7] = q[6] & 0x3FFFu;
            for (int k = 0; k < 8; k++) { uint32_t x = v[k]; if (x >= 15000u) continue; x = x > 2047u ? x - 2047u : 0u;
                if (rr == 0) { if (k & 1) { sg += x; ng++; } else { sr += x; nr++; } }
                else { if (k & 1) { sb += x; nb++; } else { sg += x; ng++; } } }
        }
    }
    *mr = nr ? sr / nr : 1; *mg = ng ? sg / ng : 1; *mb = nb ? sb / nb : 1;
    if (!*mr) *mr = 1; if (!*mb) *mb = 1;
    *gr = (*mg * 1024u / *mr) * INA_KR / 1024u; *gb = (*mg * 1024u / *mb) * INA_KB / 1024u;
}
static int ser_dec_auto(ser_mlv_t *m, uint8_t *src, uint8_t *dst, uint32_t *gro, uint32_t *gbo, uint32_t *mro, uint32_t *mgo, uint32_t *mbo)   /* pauza LV + dekod + gray-world + umisteni Y61 */
{
    uint32_t W = m->xr, H = m->yr, tus, lk, rms; int err, tl;
    if (m->vsz[0] > (5u << 20) - 0x1000u || ser_dread(m, 0, src, &rms) != (int)m->vsz[0]) return 0;
    PauseLiveView(); msleep(500);
    memset(dst, 0, D_PITCH * D_ROWS);
    dec_rdch = 0x2Bu; dec_wrch = 0x21u; dec_full = 1;
    int dr = ser_decode(src, m->vsz[0], dst, W, H, 1, 0, &tus, &err, &tl, &lk);
    dec_full = 0;
    ResumeLiveView();
    { uint32_t t = (uint32_t)get_ms_clock(); while ((!lv || LV_PAUSED) && (uint32_t)get_ms_clock() - t < 8000u) msleep(100); }
    msleep(1500);
    { int b = ser_bounce(), h = ser_check(); (void)b; if (!h) { ser_bounce(); if (!ser_check()) { ser_abort = 1; return 0; } } }
    if (dr != 0 || dec_mask) return 0;
    uint32_t t0 = (uint32_t)get_ms_clock();
    ser_grayworld(dst, W, gro, gbo, mro, mgo, mbo);
    SP("   gray-world za %d ms: prumer R %d G %d B %d ⇒ zisky R %d B %d (/1024, vc. korekce IN-A)\n", (int)((uint32_t)get_ms_clock() - t0), (int)*mro, (int)*mgo, (int)*mbo, (int)*gro, (int)*gbo);
    xf_pitch = 3360u; xf_gr = *gro; xf_gb = *gbo; ser_xform((uint8_t *)((uint32_t)dst & ~0x40000000u), W, 4); xf_pitch = D_PITCH;
    ser_place(dst, W * 14u / 8u, 152u * 14u / 8u, 61u);
    sync_caches();
    ser_ext = (uint8_t *)((uint32_t)dst & ~0x40000000u);
    return 1;
}
static void ser_meas(const char *tag)
{
    uint32_t sr = cap_stripe_runs(); int uu = 0, vv = 0; cap_uv10(&uu, &vv);
    uint32_t fl = 0; for (uint32_t q = 0; q < (d4_n < D4_N ? d4_n : D4_N); q++) if ((d4_fl[q] & 0xFFFFu) == 1u) fl++;
    SP("   %s: develop U %d V %d (x10; cil S0 +28/-37) | kratkych der %d | flagy %d\n", tag, uu, vv, (int)sr, (int)fl);
}
static void ser_d22(void)   /* SER22: auto WB pro kazdy klip + zavislost na WB fotaku */
{
    snprintf(ser_stat, sizeof(ser_stat), "D: auto WB klipy"); SER_PH("vyber klipu");
    SP("\n=== SERIE D (SER22) — IN-A + Y61, gray-world z dat kazdeho klipu x korekce IN-A (R %d B %d /1024); test WB fotaku 3200K/6500K ===\n", INA_KR, INA_KB);
    if (!ser_nmlv) ser_mlv_scan();
    for (int i = 0; i < ser_nmlv; i++) if (!ser_mlv[i].nv) ser_mlv_head(&ser_mlv[i], (uint8_t *)((uint32_t)cap_l0a | 0x40000000u));
    if (!ser_dbuf) ser_dbuf = malloc(15u << 20);
    if (!ser_dbuf) { SP("D malloc selhal\n"); ser_flush(); return; }
    uint8_t *src = (uint8_t *)((((uint32_t)ser_dbuf + 0xFFFu) & ~0xFFFu) | 0x40000000u), *dst = src + (5u << 20);
    sync_caches();
    int done = 0, first = -1;
    uint32_t gr, gb, mr, mg, mb;
    for (int i = 0; i < ser_nmlv && done < 3 && !ser_abort; i++) {
        ser_mlv_t *m = &ser_mlv[i];
        if (!m->nv || !(m->vcls & 0x20u) || m->xr > 2080u || m->yr > 2340u || !m->xr || !m->yr) continue;
        SP("KLIP %d: %s %dx%d\n", done, m->path, m->xr, m->yr); ser_flush();
        SER_PH("klip %d: dekod + auto WB", done); ser_flush();
        if (!ser_dec_auto(m, src, dst, &gr, &gb, &mr, &mg, &mb)) { SP("   dekod selhal\n"); continue; }
        static ser_var_t v; v = ser_TB1; static char nm[48]; snprintf(nm, sizeof(nm), "K%d auto WB", done); v.name = nm;
        ser_variant(&v); ser_meas(nm);
        if (first < 0) first = i;
        done++; ser_flush();
    }
    /* WB fotaku: 3200 K a 6500 K na prvnim klipu (stejne zisky) ⇒ zavisi vystup na nastaveni fotaku? */
    if (!ser_abort && first >= 0) {
        uint32_t om = lens_info.wb_mode, ok = lens_info.kelvin;
        SP("WB fotaku puvodne: mode %d kelvin %d\n", (int)om, (int)ok);
        static const int kk[2] = { 3200, 6500 };
        for (int t = 0; t < 2 && !ser_abort; t++) {
            lens_set_kelvin(kk[t]); msleep(1500);
            SP("WB fotaku := %d K (mode %d kelvin %d)\n", kk[t], (int)lens_info.wb_mode, (int)lens_info.kelvin);
            SER_PH("klip 0 pri %d K", kk[t]); ser_flush();
            if (!ser_dec_auto(&ser_mlv[first], src, dst, &gr, &gb, &mr, &mg, &mb)) continue;
            static ser_var_t v; v = ser_TB1; static char nm[40]; snprintf(nm, sizeof(nm), "K0 pri %d K", kk[t]); v.name = nm;
            ser_variant(&v); ser_meas(nm); ser_flush();
        }
        if (om == 9u) lens_set_kelvin((int)ok); else { int x = (int)om; prop_request_change(PROP_WB_MODE_LV, &x, 4); }
        msleep(1000);
        SP("WB fotaku obnoveno: mode %d kelvin %d\n", (int)lens_info.wb_mode, (int)lens_info.kelvin);
    }
    /* FIN: prvni klip, auto WB, 10 s */
    if (!ser_abort && first >= 0 && ser_dec_auto(&ser_mlv[first], src, dst, &gr, &gb, &mr, &mg, &mb)) {
        static ser_var_t fin; fin = ser_TB1; fin.frames = 240u; fin.name = "FIN 10 s"; ser_variant(&fin);
    }
    ser_ext = 0;
    ser_flush();
}
static void ser_d23(void)   /* SER23: pevny WB 5500 K + kalibrace korekce IN-A + gray-world na klipy */
{
    snprintf(ser_stat, sizeof(ser_stat), "D: WB 5500K + klipy"); SER_PH("vyber klipu");
    SP("\n=== SERIE D (SER23) — WB fotaku 5500 K po dobu prehravani, kalibrace korekce IN-A (klip 0, 3 kroky), gray-world x korekce na dalsi klipy, pak WB zpet ===\n");
    if (!ser_nmlv) ser_mlv_scan();
    for (int i = 0; i < ser_nmlv; i++) if (!ser_mlv[i].nv) ser_mlv_head(&ser_mlv[i], (uint8_t *)((uint32_t)cap_l0a | 0x40000000u));
    if (!ser_dbuf) ser_dbuf = malloc(15u << 20);
    if (!ser_dbuf) { SP("D malloc selhal\n"); ser_flush(); return; }
    uint8_t *src = (uint8_t *)((((uint32_t)ser_dbuf + 0xFFFu) & ~0xFFFu) | 0x40000000u), *dst = src + (5u << 20);
    sync_caches();
    int cl[3], ncl = 0;
    for (int i = 0; i < ser_nmlv && ncl < 3; i++) { ser_mlv_t *m = &ser_mlv[i]; if (m->nv && (m->vcls & 0x20u) && m->xr && m->yr && m->xr <= 2080u && m->yr <= 2340u) cl[ncl++] = i; }
    if (!ncl) { SP("D: zadny klip\n"); ser_flush(); return; }
    uint32_t om = lens_info.wb_mode, ok = lens_info.kelvin;
    SP("WB fotaku puvodne: mode %d kelvin %d\n", (int)om, (int)ok);
    lens_set_kelvin(5500); msleep(1500);
    SP("WB fotaku := 5500 K (mode %d kelvin %d)\n", (int)lens_info.wb_mode, (int)lens_info.kelvin); ser_flush();
    uint32_t gr, gb, mr, mg, mb;
    /* kalibrace: klip 0, gray-world gains × k; k upravit Newtonem podle U/V (cil S0 +28/-37 x10) */
    int kR = 676, kB = 396, bkR = kR, bkB = kB, bd = 0x7FFFFFFF;
    for (int it = 0; it < 3 && !ser_abort; it++) {
        INA_KR = (uint32_t)kR; INA_KB = (uint32_t)kB;
        SER_PH("kalibrace %d: kR %d kB %d", it, kR, kB); ser_flush();
        if (!ser_dec_auto(&ser_mlv[cl[0]], src, dst, &gr, &gb, &mr, &mg, &mb)) { SP("kalibrace %d: dekod selhal\n", it); continue; }
        static ser_var_t v; v = ser_TB1; static char nm[48]; snprintf(nm, sizeof(nm), "KAL%d kR %d kB %d", it, kR, kB); v.name = nm;
        ser_variant(&v);
        int uu = 0, vv = 0; cap_uv10(&uu, &vv); uint32_t sr = cap_stripe_runs();
        int d = (uu - 28 < 0 ? 28 - uu : uu - 28) + (vv + 37 < 0 ? -(vv + 37) : vv + 37);
        SP("   KAL%d: kR %d kB %d ⇒ zisky R %d B %d | develop U %d V %d (x10) | odchylka %d | kratkych der %d\n", it, kR, kB, (int)gr, (int)gb, uu, vv, d, (int)sr);
        if (sr < 20u && d < bd) { bd = d; bkR = kR; bkB = kB; }
        /* dV/dgainR ~0.415 x10 na /1024 zisku; zisk = GW·k ⇒ dk = dgain·1024/GW */
        int dgr = ((-37 - vv) * 1024) / 425, dgb = ((28 - uu) * 1024) / 376;
        kR += (int)((int64_t)dgr * kR / (int)(gr ? gr : 1)); kB += (int)((int64_t)dgb * kB / (int)(gb ? gb : 1));
        if (kR < 200) kR = 200; if (kR > 2000) kR = 2000; if (kB < 100) kB = 100; if (kB > 1500) kB = 1500;
        ser_flush();
    }
    INA_KR = (uint32_t)bkR; INA_KB = (uint32_t)bkB;
    SP("KALIBRACE 5500 K: kR %d kB %d (odchylka %d)\n", bkR, bkB, bd); ser_flush();
    for (int c = 1; c < ncl && !ser_abort; c++) {
        ser_mlv_t *m = &ser_mlv[cl[c]];
        SP("KLIP %d: %s\n", c, m->path); ser_flush();
        SER_PH("klip %d (5500 K)", c); ser_flush();
        if (!ser_dec_auto(m, src, dst, &gr, &gb, &mr, &mg, &mb)) { SP("   dekod selhal\n"); continue; }
        static ser_var_t v; v = ser_TB1; static char nm[32]; snprintf(nm, sizeof(nm), "K%d 5500K", c); v.name = nm;
        ser_variant(&v); ser_meas(nm); ser_flush();
    }
    /* FIN: klip 0 pri 5500 K s kalibraci, 10 s; pak WB zpet */
    if (!ser_abort && ser_dec_auto(&ser_mlv[cl[0]], src, dst, &gr, &gb, &mr, &mg, &mb)) {
        static ser_var_t fin; fin = ser_TB1; fin.frames = 240u; fin.name = "FIN 10 s"; ser_variant(&fin); ser_meas("FIN");
    }
    if (om == 9u) lens_set_kelvin((int)ok); else { lens_set_kelvin_value_only((int)ok); int x = (int)om; prop_request_change(PROP_WB_MODE_LV, &x, 4); }
    msleep(1000);
    SP("WB fotaku obnoveno: mode %d kelvin %d\n", (int)lens_info.wb_mode, (int)lens_info.kelvin);
    ser_ext = 0;
    ser_flush();
}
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
static void ser_d24(void)   /* SER24: plynule video — predekodovane snimky v RAM, LV cesta IN-A, 24 fps */
{
    snprintf(ser_stat, sizeof(ser_stat), "D: video z RAM"); SER_PH("vyber klipu");
    SP("\n=== SERIE D (SER24) — video: N snimku predekodovanych v pauze LV, WB 5500 K (kR %d kB %d), Y61, IN-A, prehrat ve smycce 240 sn. ===\n", 482, 615);
    if (!ser_nmlv) ser_mlv_scan();
    int sel = -1; uint32_t bestnv = 0;
    for (int i = 0; i < ser_nmlv; i++) { if (!ser_mlv[i].nv) ser_mlv_head(&ser_mlv[i], (uint8_t *)((uint32_t)cap_l0a | 0x40000000u));
        ser_mlv_t *m = &ser_mlv[i]; if (m->nv > bestnv && (m->vcls & 0x20u) && m->xr && m->yr && m->xr <= 2080u && m->yr <= 2340u) { bestnv = m->nv; sel = i; } }
    for (int i = 0; i < ser_nmlv; i++) if (strstr(ser_mlv[i].path, "M28-1417") && ser_mlv[i].nv) { sel = i; break; }   /* SER24C: klip od stolu s pohybem kamery (user) */
    if (sel < 0) { SP("D: zadny klip\n"); ser_flush(); return; }
    ser_mlv_t *m = &ser_mlv[sel];
    SP("klip %s %dx%d, VIDF v .MLV %d:", m->path, m->xr, m->yr, (int)m->nv);
    for (uint32_t k = 0; k < m->nv; k++) SP(" %d", (int)(m->vsz[k] >> 10)); SP(" kB\n"); ser_flush();
    /* pamet: zdroj komprese 5 MB + co nejvic snimku po D_PITCH*D_ROWS */
    uint8_t *csrc_raw = malloc((5u << 20) + 0x1000u);
    SP("malloc zdroj 5 MB = %x\n", (unsigned)csrc_raw);
    if (!csrc_raw) { ser_flush(); return; }
    uint8_t *src = (uint8_t *)((((uint32_t)csrc_raw + 0xFFFu) & ~0xFFFu) | 0x40000000u);
    static uint8_t *raw_bufs[32]; uint32_t nb = 0;
    while (nb < 4u && nb < m->nv) {   /* SER24b: max 4 (~34 MB) — 12 (102 MB) ⇒ ASSERT RscMgr Memory.c:568 */ uint8_t *p = malloc(D_PITCH * D_ROWS + 0x1000u); if (!p) break; raw_bufs[nb++] = p; }
    SP("snimkovych bufferu (8,5 MB): %d (celkem %d MB)\n", (int)nb, (int)(nb * 85u / 10u));
    { void *rz = malloc(4u << 20); SP("rezerva 4 MB po alokaci: %x\n", (unsigned)rz); if (rz) free(rz);
      else { SP("BEZ REZERVY ⇒ uvolnit 1 buffer\n"); if (nb) { free(raw_bufs[--nb]); } } }
    ser_flush();
    if (nb < 2u) { for (uint32_t k = 0; k < nb; k++) free(raw_bufs[k]); free(csrc_raw); SP("malo pameti\n"); ser_flush(); return; }
    for (uint32_t k = 0; k < nb; k++) ser_seq[k] = (uint8_t *)((((uint32_t)raw_bufs[k] + 0xFFFu) & ~0xFFFu) | 0x40000000u);
    sync_caches();
    uint32_t om = lens_info.wb_mode, ok = lens_info.kelvin;
    SP("WB fotaku puvodne: mode %d kelvin %d\n", (int)om, (int)ok);
    lens_set_kelvin(5500); msleep(1500);
    /* dekod vsech N v jedne pauze LV */
    SER_PH("pauza LV: dekod %d snimku", (int)nb); ser_flush();
    uint32_t W = m->xr, H = m->yr, tus, lk, rms, tread = 0, tdec = 0, okn = 0; int err, tl;
    PauseLiveView(); msleep(500);
    uint32_t t0 = (uint32_t)get_ms_clock();
    for (uint32_t k = 0; k < nb; k++) {
        if (m->vsz[k] > (5u << 20) - 0x1000u) continue;
        uint32_t a = (uint32_t)get_ms_clock();
        if (ser_dread(m, k, src, &rms) != (int)m->vsz[k]) continue;
        tread += (uint32_t)get_ms_clock() - a;
        memset(ser_seq[k], 0, D_PITCH * D_ROWS);
        dec_rdch = 0x2Bu; dec_wrch = 0x21u; dec_full = 1;
        int dr = ser_decode(src, m->vsz[k], ser_seq[k], W, H, 1, 0, &tus, &err, &tl, &lk);
        dec_full = 0; tdec += tus;
        if (dr == 0 && !dec_mask) okn++;
    }
    uint32_t tp = (uint32_t)get_ms_clock() - t0;
    ResumeLiveView();
    { uint32_t t = (uint32_t)get_ms_clock(); while ((!lv || LV_PAUSED) && (uint32_t)get_ms_clock() - t < 8000u) msleep(100); }
    msleep(1500);
    SP("dekod: %d/%d OK za %d ms (cteni %d ms, dekod %d ms) ⇒ %d ms/sn.\n", (int)okn, (int)nb, (int)tp, (int)tread, (int)(tdec / 1000u), nb ? (int)(tp / nb) : 0); ser_flush();
    { int b = ser_bounce(), h = ser_check(); (void)b; if (!h) { ser_bounce(); if (!ser_check()) ser_abort = 1; } }
    if (!ser_abort && okn == nb) {
        /* WB: gray-world snimku 0 × korekce 5500 K, stejne zisky pro vsechny; umisteni Y61 */
        uint32_t gr, gb, mr, mg, mb; INA_KR = 482u; INA_KB = 615u;
        ser_grayworld(ser_seq[0], W, &gr, &gb, &mr, &mg, &mb);
        SP("WB z snimku 0: prumer R %d G %d B %d ⇒ zisky R %d B %d\n", (int)mr, (int)mg, (int)mb, (int)gr, (int)gb);
        uint32_t tc = (uint32_t)get_ms_clock();
        for (uint32_t k = 0; k < nb; k++) {
            SER_PH("CPU snimek %d/%d", (int)k + 1, (int)nb);
            xf_pitch = 3360u; xf_gr = gr; xf_gb = gb; ser_xform((uint8_t *)((uint32_t)ser_seq[k] & ~0x40000000u), W, 4); xf_pitch = D_PITCH;
            ser_place((uint8_t *)((uint32_t)ser_seq[k] & ~0x40000000u), W * 14u / 8u, 152u * 14u / 8u, 61u);   /* SER24C: kesovany alias (SER24B: 3,4 s/sn. nekesovane) */
        }
        sync_caches();
        SP("CPU priprava %d snimku za %d ms\n", (int)nb, (int)((uint32_t)get_ms_clock() - tc)); ser_flush();
        ser_seq_n = nb;
        ser_ext = (uint8_t *)((uint32_t)ser_seq[0] & ~0x40000000u);
        static ser_var_t v; v = ser_TB1; v.fl |= SV_SEQ; v.frames = 240u; v.name = "VIDEO 240 sn. (smycka)";
        SER_PH("VIDEO %d snimku ve smycce", (int)nb); ser_flush();
        ser_variant(&v);
        uint32_t sr = cap_stripe_runs(); int uu = 0, vv = 0; cap_uv10(&uu, &vv);
        SP("   VIDEO: kratkych der %d | develop U %d V %d | zachyceno pri snimku %d\n", (int)sr, uu, vv, (int)cap_fr);
        ser_seq_n = 0; ser_ext = 0;
    }
    ser_wb_restore(om, ok);
    for (uint32_t k = 0; k < nb; k++) free(raw_bufs[k]);
    free(csrc_raw);
    ser_flush();
}
static void ser_mark(uint8_t *buf_unc, uint32_t k)   /* SER25: bily ctverec ~240×240 px na x = 300 + k·360 (snimek k) */
{
    uint8_t blk[14] __attribute__((aligned(2))); e39_block(blk, 14000u);
    uint32_t x0 = (300u + k * 360u) / 8u, x1 = x0 + 30u;
    for (uint32_t r = 1000u; r < 1240u; r++) for (uint32_t b = x0; b < x1; b++) memcpy(buf_unc + r * D_PITCH + b * 14u, blk, 14);
}
static void smp_save(void) { for (int i = 0; i < SMP_N; i++) { smp_pf[i] = smp_f[i]; smp_pmn[i] = smp_mn[i]; smp_pmx[i] = smp_mx[i]; smp_pch[i] = smp_ch[i]; } }
static void smp_dump(const char *tag, int diff)   /* diff 0: vse nenulove/menici se; 1: jen rozdil vuci pauze */
{
    int n = 0; SP("%s MMIO za dekodu (%d pruchodu)%s:", tag, (int)smp_pass, diff ? " ROZDIL vs pauza [zive | pauza]" : "");
    for (int i = 0; i < SMP_N; i++) {
        uint32_t r = smp_reg(i) & 0xFFFFFu;
        if (diff) {
            if (smp_f[i] == smp_pf[i] && smp_mn[i] == smp_pmn[i] && smp_mx[i] == smp_pmx[i] && !smp_ch[i] == !smp_pch[i]) continue;
            SP(" %x=%x[%x..%x ch%d | %x[%x..%x ch%d]", (unsigned)r, (unsigned)smp_f[i], (unsigned)smp_mn[i], (unsigned)smp_mx[i], (int)smp_ch[i],
               (unsigned)smp_pf[i], (unsigned)smp_pmn[i], (unsigned)smp_pmx[i], (int)smp_pch[i]);
        } else {
            if (!smp_mx[i]) continue;
            SP(" %x=%x", (unsigned)r, (unsigned)smp_f[i]); if (smp_ch[i]) SP("[%x..%x ch%d]", (unsigned)smp_mn[i], (unsigned)smp_mx[i], (int)smp_ch[i]);
        }
        if (++n % 8 == 0) SP("\n  ");
    }
    SP("\n%s: registru %d\n", tag, n); ser_flush();
}
/* ── SER29: prehravani celeho klipu — dekod v ZIVEM LV (08BF0=0), WR primo na pozici (pitch 3640, y 61, x xoff), producent v samostatne uloze ── */
#define PV_N 16384   /* PL11: 4096 → 16384 (~11 min pri 24 sn/s) */
static uint32_t pv_off[PV_N], pv_sz[PV_N], pv_fr[PV_N], pv_n = 0; static uint8_t pv_fi[PV_N];
static int pv_scan_f(const char *path, uint32_t fsize, int fid, uint8_t *buf)   /* SER30: pripojit VIDF souboru (fid 0 = .MLV A:, 1 = .M00 B:), navrat = pocet */
{
    uint32_t n0 = pv_n; FILE *f = FIO_OpenFile(path, O_RDONLY | O_SYNC); if (!f) return -1;
    uint32_t fo = 0, bo = 0; int got = FIO_ReadFile(f, buf, 65536), nb = 0;
    if (got < 32) { FIO_CloseFile(f); return -2 - (got < 0 ? 0 : 0); }
    while (got > 0 && fo + 32u <= fsize && pv_n < PV_N && nb < 4000) {
        if (fo + 32u > bo + (uint32_t)got) {
            if (FIO_SeekSkipFile(f, (int64_t)fo, SEEK_SET) != (int64_t)fo) break;
            bo = fo; got = FIO_ReadFile(f, buf, 65536); if (got < 32) break;
        }
        uint8_t *h = buf + (fo - bo); uint32_t bs = *(uint32_t *)(h + 4);
        if (bs < 16u || bs > 0x4000000u) break;
        if (!memcmp(h, "VIDF", 4)) { uint32_t fs = *(uint32_t *)(h + 28); pv_off[pv_n] = fo + 32u + fs; pv_sz[pv_n] = bs - 32u - fs; pv_fr[pv_n] = *(uint32_t *)(h + 16); pv_fi[pv_n] = (uint8_t)fid; pv_n++; }
        nb++; fo += bs;
    }
    FIO_CloseFile(f);
    return (int)(pv_n - n0);
}
static void pv_scan(ser_mlv_t *m, uint8_t *buf) { pv_n = 0; pv_scan_f(m->path, m->size, 0, buf); }
static void pv_sort(void)   /* podle cisla snimku (insertion sort, PV_N male) */
{
    for (uint32_t i = 1; i < pv_n; i++) {
        uint32_t o = pv_off[i], z = pv_sz[i], fr = pv_fr[i]; uint8_t fi = pv_fi[i]; int j = (int)i - 1;
        while (j >= 0 && pv_fr[j] > fr) { pv_off[j + 1] = pv_off[j]; pv_sz[j + 1] = pv_sz[j]; pv_fr[j + 1] = pv_fr[j]; pv_fi[j + 1] = pv_fi[j]; j--; }
        pv_off[j + 1] = o; pv_sz[j + 1] = z; pv_fr[j + 1] = fr; pv_fi[j + 1] = fi;
    }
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
#define PR_NB 3
static uint8_t *pr_ring[PR_NB]; static uint8_t *pr_src; static ser_mlv_t *pr_m; static uint32_t pr_xoff = 266u;
static volatile int pr_stop = 0, pr_run = 0;
static volatile uint32_t pr_ok = 0, pr_bad = 0, pr_rsum = 0, pr_rmax = 0, pr_dsum = 0, pr_dmax = 0, pr_tsum = 0, pr_tmax = 0, pr_last_err = 0, pr_loops = 0, pr_k = 0;
/* SER30: ctecka (A: i B:) a dekoder v samostatnych ulohach, 2 zdrojove buffery */
static char pr_path[2][64]; static uint8_t *pr_sb[2]; static volatile uint32_t pr_sfull[2], pr_sk[2]; static volatile int rd_run = 0;
static volatile uint32_t rd_n[2], rd_ms_sum[2], rd_ms_max[2], rd_bad[2], rd_wait = 0, dc_wait = 0, pr_fr_last = 0, pr_fr_jump = 0;
static void ser_reader_task(void *unused)
{
    rd_run = 1;
    FILE *f[2]; f[0] = FIO_OpenFile(pr_path[0], O_RDONLY | O_SYNC); f[1] = pr_path[1][0] ? FIO_OpenFile(pr_path[1], O_RDONLY | O_SYNC) : 0;
    uint32_t k = 0, s = 0;
    while (!pr_stop) {
        if (pr_sfull[s]) { rd_wait++; msleep(5); continue; }
        if (k >= pv_n) { k = 0; pr_loops++; }
        int fi = pv_fi[k]; uint32_t t0 = (uint32_t)get_ms_clock();
        int ok = f[fi] && FIO_SeekSkipFile(f[fi], (int64_t)pv_off[k], SEEK_SET) == (int64_t)pv_off[k] && FIO_ReadFile(f[fi], pr_sb[s], pv_sz[k]) == (int)pv_sz[k];
        uint32_t dt = (uint32_t)get_ms_clock() - t0;
        if (!ok) { rd_bad[fi]++; k++; msleep(10); continue; }
        rd_n[fi]++; rd_ms_sum[fi] += dt; if (dt > rd_ms_max[fi]) rd_ms_max[fi] = dt;
        pr_sk[s] = k; pr_sfull[s] = 1; s ^= 1u; k++;
    }
    if (f[0]) FIO_CloseFile(f[0]); if (f[1]) FIO_CloseFile(f[1]);
    rd_run = 0;
}
static void ser_prod_task(void *unused)   /* dekoder: bere naplneny zdroj, dekoduje do kruhu, posune ser_show */
{
    pr_run = 1;
    uint32_t s = 0, slot = 1;
    while (!pr_stop) {
        if (!pr_sfull[s]) { dc_wait++; msleep(5); continue; }
        uint32_t k = pr_sk[s], t0 = (uint32_t)get_ms_clock(), tus = 0;
        int r = ser_dec_live(pr_sb[s], pv_sz[k], pr_ring[slot] + 61u * D_PITCH + pr_xoff, pr_m->xr, pr_m->yr, D_PITCH, &tus);
        pr_sfull[s] = 0; s ^= 1u;
        uint32_t tt = (uint32_t)get_ms_clock() - t0;
        if (r == 1) { ser_show = (uint32_t)pr_ring[slot] & ~0x40000000u; pr_ok++; slot = (slot + 1u) % PR_NB;
                      if (pr_ok > 1u && pv_fr[k] != pr_fr_last + 1u && pv_fr[k] != 0u) pr_fr_jump++; pr_fr_last = pv_fr[k]; }
        else { pr_bad++; pr_last_err = (uint32_t)r; msleep(20); }
        pr_dsum += tus; if (tus > pr_dmax) pr_dmax = tus; pr_tsum += tt; if (tt > pr_tmax) pr_tmax = tt;
        pr_k = k;
    }
    pr_run = 0;
}
static void ser_d(void)   /* SER30: proud celeho klipu z A: (.MLV) i B: (.M00 na SD), ctecka + dekoder */
{
    snprintf(ser_stat, sizeof(ser_stat), "D: proud A+B"); SER_PH("vyber klipu");
    SP("\n=== SERIE D (SER30) — proud CELEHO klipu vcetne lichych snimku z .M00 na SD (B:): sken obou souboru, razeni podle cisla snimku, ctecka a dekoder v samostatnych ulohach (2 zdrojove buffery, kruh 3), 40 s ===\n");
    if (!ser_nmlv) ser_mlv_scan();
    int sel = -1;
    for (int i = 0; i < ser_nmlv; i++) { if (!ser_mlv[i].nv) ser_mlv_head(&ser_mlv[i], (uint8_t *)((uint32_t)cap_l0a | 0x40000000u)); }
    for (int i = 0; i < ser_nmlv; i++) if (strstr(ser_mlv[i].path, "M28-1417") && ser_mlv[i].nv) { sel = i; break; }
    if (sel < 0) for (int i = 0; i < ser_nmlv; i++) if (ser_mlv[i].nv && (ser_mlv[i].vcls & 0x20u)) { sel = i; break; }
    if (sel < 0) { SP("D: zadny klip\n"); ser_flush(); return; }
    ser_mlv_t *m = &ser_mlv[sel]; pr_m = m;
    uint32_t t0 = (uint32_t)get_ms_clock();
    uint8_t *sbuf = (uint8_t *)((uint32_t)cap_l0a | 0x40000000u);
    snprintf(pr_path[0], sizeof(pr_path[0]), "%s", m->path);
    snprintf(pr_path[1], sizeof(pr_path[1]), "%s", m->path); pr_path[1][0] = 'B'; { int l = strlen(pr_path[1]); pr_path[1][l - 3] = 'M'; pr_path[1][l - 2] = '0'; pr_path[1][l - 1] = '0'; }
    pv_n = 0; int na = pv_scan_f(m->path, m->size, 0, sbuf);
    uint32_t t1 = (uint32_t)get_ms_clock();
    /* SD diagnostika: male a velke cteni */
    {   FILE *f = FIO_OpenFile(pr_path[1], O_RDONLY | O_SYNC); int r1 = -999, r2 = -999; uint32_t tq = (uint32_t)get_ms_clock();
        if (f) { r1 = FIO_ReadFile(f, sbuf, 65536); FIO_CloseFile(f); }
        SP("SD %s (%d kB): otevreni %s | cteni 64 kB navrat %d za %d ms | hlavicka %c%c%c%c\n", pr_path[1], (int)(m->span >> 10), f ? "OK" : "SELHALO", r1, (int)((uint32_t)get_ms_clock() - tq),
           r1 > 4 ? sbuf[0] : '?', r1 > 4 ? sbuf[1] : '?', r1 > 4 ? sbuf[2] : '?', r1 > 4 ? sbuf[3] : '?'); (void)r2; ser_flush(); }
    int nb_ = m->span ? pv_scan_f(pr_path[1], m->span, 1, sbuf) : -5;
    uint32_t t2 = (uint32_t)get_ms_clock();
    if (nb_ <= 0) pr_path[1][0] = 0;
    pv_sort();
    uint32_t gaps = 0; for (uint32_t i = 1; i < pv_n; i++) if (pv_fr[i] != pv_fr[i - 1] + 1u) gaps++;
    SP("klip %s %dx%d | VIDF A: %d (%d ms), B: %d (%d ms) | celkem %d, snimky %d..%d, mezer v cislovani %d\n", m->path, m->xr, m->yr, na, (int)(t1 - t0), nb_, (int)(t2 - t1),
       (int)pv_n, (int)pv_fr[0], (int)pv_fr[pv_n ? pv_n - 1 : 0], (int)gaps);
    SP("prvnich 12:"); for (uint32_t i = 0; i < pv_n && i < 12u; i++) SP(" %d%c", (int)pv_fr[i], pv_fi[i] ? 'B' : 'A'); SP("\n"); ser_flush();
    if (pv_n < 2u) return;
    uint8_t *csrc_raw = malloc((5u << 20) + 0x1000u), *csrc_raw2 = malloc((5u << 20) + 0x1000u);
    if (!csrc_raw || !csrc_raw2) { SP("malloc zdroj selhal\n"); ser_flush(); if (csrc_raw) free(csrc_raw); if (csrc_raw2) free(csrc_raw2); return; }
    pr_src = (uint8_t *)((((uint32_t)csrc_raw + 0xFFFu) & ~0xFFFu) | 0x40000000u);
    pr_sb[0] = pr_src; pr_sb[1] = (uint8_t *)((((uint32_t)csrc_raw2 + 0xFFFu) & ~0xFFFu) | 0x40000000u);
    static uint8_t *raw_bufs[PR_NB]; uint32_t nb = 0; const uint32_t RB = D_PITCH * (D_ROWS + 64u);
    while (nb < PR_NB) { uint8_t *p = malloc(RB + 0x1000u); if (!p) break; raw_bufs[nb++] = p; }
    SP("bufferu %d (po %d B)\n", (int)nb, (int)RB); ser_flush();
    if (nb < PR_NB) goto out;
    for (uint32_t k = 0; k < nb; k++) { pr_ring[k] = (uint8_t *)((((uint32_t)raw_bufs[k] + 0xFFFu) & ~0xFFFu) | 0x40000000u); memset(pr_ring[k], 0, RB); }
    uint32_t om = lens_info.wb_mode, ok = lens_info.kelvin;
    SP("WB fotaku puvodne: mode %d kelvin %d | custom zisky R %d G %d B %d\n", (int)om, (int)ok, (int)lens_info.WBGain_R, (int)lens_info.WBGain_G, (int)lens_info.WBGain_B);
    uint32_t W = m->xr, H = m->yr, tus, lk, rms; int err, tl;
    /* (0) reference snimku 0 v pauze LV do ring[2] (rozteč 3360) */
    if (ser_dread(m, 0, pr_src, &rms) != (int)m->vsz[0]) { SP("cteni selhalo\n"); goto wb; }
    PauseLiveView(); msleep(500);
    dec_rdch = 0x2Bu; dec_wrch = 0x21u; dec_full = 1;
    int dr0 = ser_decode(pr_src, m->vsz[0], pr_ring[2], W, H, 1, 0, &tus, &err, &tl, &lk);
    dec_full = 0;
    ResumeLiveView();
    { uint32_t t = (uint32_t)get_ms_clock(); while ((!lv || LV_PAUSED) && (uint32_t)get_ms_clock() - t < 8000u) msleep(100); }
    msleep(1500);
    { int b = ser_bounce(), h = ser_check(); (void)b; if (!h) { ser_bounce(); if (!ser_check()) { ser_abort = 1; goto wb; } } }
    SP("reference (pauza LV): navrat %d maska %x\n", dr0, (unsigned)dec_mask); ser_flush();
    /* (1) WR primo na pozici v zivem LV: x 266, pri neshode x 280 */
    static const uint32_t xo[2] = { 266u, 280u }; int placed = -1;
    for (int q = 0; q < 2 && placed < 0 && !ser_abort; q++) {
        uint8_t *rb = pr_ring[q]; memset(rb, 0, RB);
        int r = ser_dec_live(pr_src, m->vsz[0], rb + 61u * D_PITCH + xo[q], W, H, D_PITCH, &tus);
        uint32_t bad = 0, mz = 0;
        for (uint32_t row = 0; row < 2340u; row++) {
            volatile uint32_t *a32 = (volatile uint32_t *)(pr_ring[2] + row * 3360u); volatile uint8_t *pb = rb + (61u + row) * D_PITCH + xo[q];
            for (uint32_t k = 0; k < 3360u / 4u; k += 7u) { uint32_t w = a32[k]; uint8_t *wb = (uint8_t *)&w; if (pb[4*k] != wb[0] || pb[4*k+1] != wb[1] || pb[4*k+2] != wb[2] || pb[4*k+3] != wb[3]) { bad++; break; } }
            volatile uint8_t *rr = rb + (61u + row) * D_PITCH; for (uint32_t k = 0; k < xo[q]; k += 16u) if (rr[k]) { mz++; break; }
        }
        SP("P%d (WR x %d B, rozteč 3640, y 61): navrat %d za %d us | radku neshodnych s referenci %d / 2340 | levy okraj nenulovy v %d r.\n", q, (int)xo[q], r, (int)tus, (int)bad, (int)mz);
        ser_flush();
        if (r == 1 && bad == 0u) placed = q;
    }
    if (placed < 0) { SP("PRIMY ZAPIS NA POZICI SELHAL ⇒ konec\n"); ser_flush(); goto wb; }
    pr_xoff = xo[placed];
    if (placed != 0) { memset(pr_ring[0], 0, RB); ser_dec_live(pr_src, m->vsz[0], pr_ring[0] + 61u * D_PITCH + pr_xoff, W, H, D_PITCH, &tus); }
    for (uint32_t k = 1; k < nb; k++) memset(pr_ring[k], 0, RB);
    lens_set_kelvin(5500); msleep(1500);
    /* (2) proud: ctecka (A/B) + dekoder, displej ukazuje posledni hotovy */
    pr_stop = 0; pr_ok = pr_bad = pr_rsum = pr_rmax = pr_dsum = pr_dmax = pr_tsum = pr_tmax = pr_last_err = pr_loops = pr_k = 0;
    for (int q = 0; q < 2; q++) { rd_n[q] = rd_ms_sum[q] = rd_ms_max[q] = rd_bad[q] = 0; pr_sfull[q] = 0; }
    rd_wait = dc_wait = pr_fr_last = pr_fr_jump = 0;
    ser_show = (uint32_t)pr_ring[0] & ~0x40000000u; ser_show_last = 0; ser_show_new = 0; ser_shown_n = 0;
    {   static ser_var_t v; v = ser_TB1; v.fl |= SV_SEQ; v.frames = 960u; v.name = "PROUD A+B 40 s";
        task_create("ser_rdr", 0x1e, 0x2000, ser_reader_task, 0);
        task_create("ser_prod", 0x1e, 0x2000, ser_prod_task, 0);
        SER_PH("PREHRAVANI KLIPU A+B 40 s"); ser_flush();
        uint32_t ts = (uint32_t)get_ms_clock();
        ser_variant(&v);
        uint32_t dt = (uint32_t)get_ms_clock() - ts; if (!dt) dt = 1;
        pr_stop = 1; { uint32_t t = (uint32_t)get_ms_clock(); while ((pr_run || rd_run) && (uint32_t)get_ms_clock() - t < 3000u) msleep(20); }
        uint32_t n = pr_ok + pr_bad; if (!n) n = 1;
        SP("   PROUD: dekodovano OK %d, chyb %d (posledni %d), smycek %d, posledni snimek #%d | %d.%d dek. sn/s | dekod prum %d max %d us | dekoder/sn prum %d max %d ms | skoku v cislovani %d\n",
           (int)pr_ok, (int)pr_bad, (int)pr_last_err, (int)pr_loops, (int)pv_fr[pr_k], (int)(pr_ok * 1000u / dt), (int)((pr_ok * 10000u / dt) % 10u),
           (int)(pr_dsum / n), (int)pr_dmax, (int)(pr_tsum / n), (int)pr_tmax, (int)pr_fr_jump);
        for (int q = 0; q < 2; q++) SP("   CTENI %s: snimku %d, chyb %d, prum %d max %d ms\n", q ? "B: (SD)" : "A: (CF)", (int)rd_n[q], (int)rd_bad[q], rd_n[q] ? (int)(rd_ms_sum[q] / rd_n[q]) : 0, (int)rd_ms_max[q]);
        SP("   cekani: ctecka na volny buffer %d x5 ms, dekoder na data %d x5 ms ⇒ uzke misto %s\n", (int)rd_wait, (int)dc_wait, rd_wait > dc_wait ? "DEKOD" : "CTENI");
        SP("   PROUD displej: snimku %d, z toho novych zdroju %d | ulohy dobehly %s\n", (int)ser_shown_n, (int)ser_show_new, (pr_run || rd_run) ? "NE" : "ano");
    }
    ser_show = 0;
wb:
    ser_wb_restore(om, ok);
out:
    if (!pr_run && !rd_run) { for (uint32_t k = 0; k < nb; k++) free(raw_bufs[k]); free(csrc_raw); free(csrc_raw2); }
    else SP("producent stale bezi ⇒ pamet nevracim\n");
    ser_flush();
}
static void ser_task(void *unused)
{
    ser_t_start = (uint32_t)get_ms_clock(); ser_t_done = 0;
    ser_nv = (strchr(ser_plan, 'A') ? COUNT(ser_A) : 0) + (strchr(ser_plan, 'B') ? COUNT(ser_B) : 0) + (strchr(ser_plan, 'D') ? 2 : 0);
    snprintf(ser_stat, sizeof(ser_stat), "start"); SER_PH("");
    ser_on = 1;
    {   uint32_t sz; int i; char fn[32];
        for (i = 0; i < 99; i++) { snprintf(fn, sizeof(fn), "ML/LOGS/S%02dSUM.TXT", i); if (FIO_GetFileSize(fn, &sz) != 0) break; }
        ser_idx = i; }
    ser_sn = 0; ser_vi = 0;
    {   uint32_t sz; if (FIO_GetFileSize("ML/SERIE.CFG", &sz) == 0) { FIO_RemoveFile("ML/SERIE.DON"); FIO_RenameFile("ML/SERIE.CFG", "ML/SERIE.DON"); }   /* hned: pad uprostred ⇒ zadna smycka pri dalsim bootu */
        FILE *f = FIO_CreateFile(SER_MARK); if (f) { FIO_WriteFile(f, "SER30\n", 6); FIO_CloseFile(f); } }
    SP("SER1 serie testu prehravani | soubor S%02d | plan \"%s\" | start t=%d ms\n", ser_idx, ser_plan, (int)get_ms_clock());
    SP("KONFIG: E10_PAT %d E21_DS %d E23_FMT %x E34_W1952 %d FAST_HOOKS %d lvfix_on %d wd_menu %d (za serie VYP) | cap L0a %x L0b %x dev %x V %x\n",
       E10_PAT, E21_DS, (unsigned)E23_FMT, E34_W1952, (int)FAST_HOOKS, (int)lvfix_on, (int)wd_menu, (unsigned)cap_l0a, (unsigned)cap_l0b, (unsigned)cap_dev, (unsigned)cap_v);
    SP("VARIANTY A:"); for (unsigned k = 0; k < COUNT(ser_A); k++) SP(" [%s fl %x n %d 870 %x 87C %x]", ser_A[k].name, (unsigned)ser_A[k].fl, (int)ser_A[k].frames, (unsigned)ser_A[k].r70, (unsigned)ser_A[k].r7C);
    SP("\nVARIANTY B:"); for (unsigned k = 0; k < COUNT(ser_B); k++) SP(" [%s fl %x n %d]", ser_B[k].name, (unsigned)ser_B[k].fl, (int)ser_B[k].frames);
    SP("\nPREDIKCE SER30: SD .M00 otevreni OK a cteni 64 kB > 0 (jinak SD ovladac/OC); po razeni 0 mezer v cislovani; proud ~10-14 dek. sn/s, uzke misto cteni SD (~100 ms/sn.) ⇒ zpomaleny ale PLYNULY pohyb (vsechny snimky)\n");
    ser_flush();
    ser_passive("start");
    if (strchr(ser_plan, 'A') && !ser_abort) ser_series("A (raw ON)", ser_A, COUNT(ser_A));
    if (strchr(ser_plan, 'B') && !ser_abort) {
        ser_raw(0); ser_raw_changed = 1;
        ser_series("B (raw OFF)", ser_B, COUNT(ser_B));
    }
    if (strchr(ser_plan, 'C')) ser_c();
    if (strchr(ser_plan, 'D') && !ser_abort) {
        if (!ser_raw_changed) { ser_raw(0); ser_raw_changed = 1; }
        ser_d();
    }
    if (ser_dbuf) { free(ser_dbuf); ser_dbuf = 0; }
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
    if (ser_menu && !ser_req && !ser_started) { ser_alloc(); if (!ser_plan[0]) snprintf(ser_plan, sizeof(ser_plan), "D"); ser_req = 1; }
    if (!ser_req || ser_started) return;
    int good = ser_ok_lv() && pset_armed && init_gate();
    if (!good) { ok_since = 0; snprintf(ser_stat, sizeof(ser_stat), "ceka na 1x3 LV (plan %s)", ser_plan); return; }
    if (!ok_since) { ok_since = now ? now : 1; return; }
    if (now - ok_since < 5000u) { snprintf(ser_stat, sizeof(ser_stat), "start za %d s", (int)((5000u - (now - ok_since)) / 1000u) + 1); return; }
    ser_started = 1;
    task_create("lvfix_ser", 0x1f, 0x4000, ser_task, 0);
}
#define SER_AUTO 0                 /* SER1: watcher kopiruje jen moduly ⇒ bez SERIE.CFG spustit 1× sam (znacka SER_MARK) */
static void ser_init(void)   /* cam_dump_init: SERIE.CFG / SER_AUTO ⇒ plan + pamet (pri bootu, ne za LV) */
{
    uint32_t sz; char b[16];
    if (FIO_GetFileSize("ML/SERIE.CFG", &sz) != 0) {
        if (!SER_AUTO || FIO_GetFileSize(SER_MARK, &sz) == 0) return;
        snprintf(ser_plan, sizeof(ser_plan), "D"); ser_alloc(); ser_req = 1; return;
    }
    memset(b, 0, sizeof(b)); read_file("ML/SERIE.CFG", b, sizeof(b) - 1);
    int n = 0; for (int i = 0; b[i] && n < 6; i++) { char c = b[i]; if (c >= 'a' && c <= 'z') c -= 32; if ((c == 'A' || c == 'B' || c == 'C' || c == 'D') && !strchr(ser_plan, c)) { ser_plan[n++] = c; ser_plan[n] = 0; } }
    if (!n) snprintf(ser_plan, sizeof(ser_plan), "D");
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
#include "lvfix_play.inc"   /* PL1 — prehravac MLV (03.10.) */
static MENU_UPDATE_FUNC(ser_menu_upd) { MENU_SET_RINFO("%s", ser_stat); }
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
static char cb_txt[4][100];
static uint32_t cb_n = 0, cb_t = 0;
static uint32_t cb_pal(int i) { uint32_t v = (uint32_t)shamem_read(LCD_Palette[3*i]); return v ? v : LCD_Palette[3*i + 2]; }
static void cb_region(int y0, int y1, char *rows, char *idx)
{
    static uint16_t tot[256], cnt[256];
    memset(tot, 0, sizeof(tot));
    int n = 0, run_y = y0, run_i = -1;
    rows[0] = 0;
    for (int y = y0; y <= y1 + 1; y++) {
        int dom = -1, dc = 0;
        if (y <= y1) {
            memset(cnt, 0, sizeof(cnt));
            for (int x = 0; x < 720; x += 4) { int c = bmp_getpixel(x, y); cnt[c]++; tot[c]++; }
            for (int c = 0; c < 256; c++) if (cnt[c] > dc) { dc = cnt[c]; dom = c; }
        }
        if (dom != run_i || y > y1) {
            if (run_i >= 0 && n < 92) n += snprintf(rows + n, 100 - n, "%d-%d:%x ", run_y, y - 1, run_i);
            run_i = dom; run_y = y;
        }
    }
    n = 0; idx[0] = 0;
    for (int k = 0; k < 4; k++) {
        int best = -1, bc = 0;
        for (int c = 0; c < 256; c++) if (tot[c] > bc) { bc = tot[c]; best = c; }
        if (best < 0) break;
        if (n < 80) n += snprintf(idx + n, 100 - n, "%x=%08x ", best, (unsigned)cb_pal(best));
        tot[best] = 0;
    }
}
/* PL55: AUTOMATICKY zapis ML/LOGS/CBARnn.TXT (user: nic neopisovat) — 3 s a 12 s souvisleho LV mimo menu.
 * Jednorazovy zapis za behu (ne pri vypinani). Jen cte BMP vrstvu a paletu. */
int get_global_draw(void);
static int cb_file = -2; static uint32_t cb_lv0 = 0; static int cb_done = 0;
static void cb_write(uint32_t now, int pass)
{
    if (cb_file == -2) {
        char fn[32]; uint32_t sz; int i;
        for (i = 0; i < 100; i++) { snprintf(fn, sizeof(fn), "ML/LOGS/CBAR%02d.TXT", i); if (FIO_GetFileSize(fn, &sz) != 0) break; }
        cb_file = i < 100 ? i : -1;
    }
    if (cb_file < 0) return;
    char fn[32]; snprintf(fn, sizeof(fn), "ML/LOGS/CBAR%02d.TXT", cb_file);
    FILE *f = FIO_CreateFileOrAppend(fn); if (!f) return;
    static char b[2048]; int n;
    static uint16_t tot[256];
    memset(tot, 0, sizeof(tot));
    n = snprintf(b, sizeof(b), "=== PL55 Canon listy, pruchod %d, t=%d ms, LV %d ms, global_draw=%d, dispsize=%d, 6804=%08x, rec=%d\n"
                 "# radek: idx1(pocet/360) idx2(pocet) — dominantni a druhy index palety v radku (x krok 2)\n",
                 pass, (int)now, (int)(now - cb_lv0), get_global_draw(), (int)lv_dispsize, (unsigned)shamem_read(0xC0F06804u), RECORDING ? 1 : 0);
    FIO_WriteFile(f, b, n); n = 0;
    static uint16_t cnt[256];
    for (int y = 0; y < 480; y++) {
        memset(cnt, 0, sizeof(cnt));
        for (int x = 0; x < 720; x += 2) { int c = bmp_getpixel(x, y); cnt[c]++; tot[c]++; }
        int i1 = 0, i2 = -1;
        for (int c = 1; c < 256; c++) if (cnt[c] > cnt[i1]) i1 = c;
        for (int c = 0; c < 256; c++) if (c != i1 && cnt[c] && (i2 < 0 || cnt[c] > cnt[i2])) i2 = c;
        n += snprintf(b + n, sizeof(b) - n, "%3d: %02x(%d) %02x(%d)\n", y, i1, cnt[i1], i2 < 0 ? 0 : i2, i2 < 0 ? 0 : cnt[i2]);
        if (n > (int)sizeof(b) - 64) { FIO_WriteFile(f, b, n); n = 0; }
    }
    n += snprintf(b + n, sizeof(b) - n, "# pouzite indexy (cela obrazovka): idx pocet paleta\n");
    for (int c = 0; c < 256; c++) if (tot[c]) {
        n += snprintf(b + n, sizeof(b) - n, "U %02x %d %08x\n", c, tot[c], (unsigned)cb_pal(c));
        if (n > (int)sizeof(b) - 64) { FIO_WriteFile(f, b, n); n = 0; }
    }
    if (pass == 1) {
        n += snprintf(b + n, sizeof(b) - n, "# cela paleta: idx stin(shamem) cache(LCD_Palette+2)\n");
        for (int c = 0; c < 256; c++) {
            n += snprintf(b + n, sizeof(b) - n, "P %02x %08x %08x\n", c, (unsigned)shamem_read(LCD_Palette[3*c]), (unsigned)LCD_Palette[3*c + 2]);
            if (n > (int)sizeof(b) - 64) { FIO_WriteFile(f, b, n); n = 0; }
        }
    }
    if (n) FIO_WriteFile(f, b, n);
    FIO_CloseFile(f);
}
static void cb_step(uint32_t now)
{
    if (!lv || gui_menu_shown() || LV_PAUSED || RECORDING) { cb_lv0 = 0; return; }
    if (!cb_lv0) cb_lv0 = now ? now : 1u;
    if (cb_done == 0 && now - cb_lv0 >= 3000u)  { cb_write(now, 1); cb_done = 1; }
    if (cb_done == 1 && now - cb_lv0 >= 12000u) { cb_write(now, 2); cb_done = 2; NotifyBox(2000, "Canon bars logged (CBAR%02d)", cb_file); }
    if (now - cb_t < 1000u) return;
    cb_t = now;
    cb_region(0, 59, cb_txt[0], cb_txt[1]);
    cb_region(420, 479, cb_txt[2], cb_txt[3]);
    cb_n++;
}
static MENU_UPDATE_FUNC(cb_upd)
{
    int k = (int)(intptr_t)entry->priv;
    MENU_SET_VALUE("%s", cb_n ? cb_txt[k] : "no sample yet");
    MENU_SET_HELP("%s", cb_n ? cb_txt[k] : "Close menu, wait 2 s in LiveView (Global Draw OFF), open menu again.");
    MENU_SET_RINFO("#%d", (int)cb_n);
}

/* PL56: CANON 16:9 PRUHY (video, displej 3:2): CBAR00 = radky 0-33 idx 02 (03000000 krycí cerna) + 34-37 idx 2D
 * (03370000 seda linka), dole zrcadlove 442-445 / 446-479. User: odebrat linku, pozadi ~30 % kryti.
 * Paleta 02/2D sdileji jine UI ⇒ NEMENIT paletu, ale prebarvit pixely v pruzich (Canon je pri prekresleni vrati,
 * my je znovu prebarvime). Spoustec = seda linka 2D v sloupci x=2 (podpis Canon pruhu), jen prvnich/poslednich 120 r. */
#define CB_BORDER 0x2Du
#define CB_BLACK  0x02u
#define CB_SLOT   0x1Au      /* nepouzity slot Canonu (03604d61 = magenta zastupce) */
static CONFIG_INT("lvfix.cbars", cbars_mode, 1);
static uint32_t cbars_n = 0, cbars_slot_orig = 0; static int cbars_slot_set = 0;
static uint8_t cbars_color(void)
{
    switch (cbars_mode) {
        case 1: return 0x03;          /* Canon/ML transparent black 00000000 */
        case 2: return 0x14;          /* Canon 01200000 */
        case 3: case 4: return CB_SLOT;
    }
    return 0;
}
static void cbars_slot(void)
{
    if (cbars_mode == 3 || cbars_mode == 4) {
        uint32_t want = (cbars_mode == 3) ? 0x01000000u : 0x02000000u;
        if (!cbars_slot_set) { cbars_slot_orig = LCD_Palette[3*CB_SLOT + 2]; cbars_slot_set = 1; }
        if ((uint32_t)shamem_read(LCD_Palette[3*CB_SLOT]) != want) {
            EngDrvOut(LCD_Palette[3*CB_SLOT], want); EngDrvOut(LCD_Palette[3*CB_SLOT + 0x300], want);
        }
    } else if (cbars_slot_set) {
        EngDrvOut(LCD_Palette[3*CB_SLOT], cbars_slot_orig); EngDrvOut(LCD_Palette[3*CB_SLOT + 0x300], cbars_slot_orig);
        cbars_slot_set = 0;
    }
}
/* PL57: geometrie pruhu po prvnim nalezu (konec horniho / zacatek dolniho) ⇒ hlidat i castecne prekresleni */
static volatile int cb_top_end = 0, cb_bot_beg = 480;
static int cbars_find(uint8_t *bv, int y_from, int dir)
{
    /* vrati pocet radku od okraje vcetne sede linky, 0 = linka nenalezena (max 120 r.) */
    int yb = -1;
    for (int k = 0; k < 120; k++) if (bv[2 + (y_from + dir * k) * BMPPITCH] == CB_BORDER) { yb = k; break; }
    if (yb < 0) return 0;
    int ye = yb; while (ye < 120 && bv[2 + (y_from + dir * ye) * BMPPITCH] == CB_BORDER) ye++;
    return ye;
}
static void cbars_paint(uint8_t *bv, int y0, int y1, uint8_t col)
{
    for (int y = y0; y < y1; y++) {
        uint8_t *row = bv + y * BMPPITCH;
        for (int x = 0; x < 720; x++) { uint8_t c = row[x]; if (c == CB_BLACK || c == CB_BORDER) row[x] = col; }
    }
}
static int cbars_dirty(uint8_t *bv, int y0, int y1)
{
    /* vzorkovani: kazdy 2. radek, kazdy 4. pixel ⇒ Canon prekreslil (02/2D) aspon kus? */
    for (int y = y0; y < y1; y += 2) {
        const uint8_t *row = bv + y * BMPPITCH;
        for (int x = 1; x < 720; x += 4) { uint8_t c = row[x]; if (c == CB_BLACK || c == CB_BORDER) return 1; }
    }
    return 0;
}
static void cbars_step(void)
{
    if (pl_on || pl_req) return;   /* PL59: za prehravace nic (PL56+ prehravac zamrzal: 0 dekodu, PL50 OK) */
    if (RECORDING) return;   /* PL58: za REC nic (Canon pruhy zustanou) ⇒ zadna zatez v okne STOP->START (ASSERT mlv_lite.c:2828 v PL57) */
    if (!cbars_mode || !lv || gui_menu_shown() || bs_active) { cb_top_end = 0; cb_bot_beg = 480; return; }
    uint8_t col = cbars_color(); if (!col) return;
    uint8_t *bv = bmp_vram(); if (!bv) return;
    /* 1) cela linka 2D od okraje = Canon nakreslil pruhy (znovu) ⇒ nova geometrie */
    int t = cbars_find(bv, 0, 1), b = cbars_find(bv, 479, -1);
    if (t) cb_top_end = t;
    if (b) cb_bot_beg = 480 - b;
    /* 2) pruh uz neni (v rohu ani nase barva, ani Canon 02/2D) ⇒ zapomenout, nikdy nesahat do obrazu */
    { uint8_t c0 = bv[2], c1 = bv[2 + 479 * BMPPITCH];
      if (cb_top_end && c0 != col && c0 != CB_BLACK && c0 != CB_BORDER) cb_top_end = 0;
      if (cb_bot_beg < 480 && c1 != col && c1 != CB_BLACK && c1 != CB_BORDER) cb_bot_beg = 480; }
    int dt = cb_top_end && (t || cbars_dirty(bv, 0, cb_top_end));
    int db = cb_bot_beg < 480 && (b || cbars_dirty(bv, cb_bot_beg, 480));
    if (!dt && !db) return;
    BMP_LOCK( if (dt) cbars_paint(bv, 0, cb_top_end, col); if (db) cbars_paint(bv, cb_bot_beg, 480, col); )
    cbars_n++;
}
/* PL63 — CANON 16:9 LISTY PRES PALETU (bez ulohy, bez prebarvovani pixelu). PL57–61: uloha lvfix_cbars (10 ms) rozbijela REC
 * (ASSERT mlv_lite.c:2828), PL62 bez ni REC OK. CBAR00/01: v LV s Global Draw OFF pouzivaji indexy 02 (03000000) a 2D (03370000)
 * VYHRADNE lisy (24480 = 68 r. x 360, 2880 = 8 r. x 360) ⇒ jen v teto situaci prepnout 02/2D v palete na 00000000 (pruhledna),
 * jinak (menu ML/Canon, Global Draw ON, prehravac, boot screen) vratit. Kontrola v rl_task (100 ms), ZA REC NIC (paleta zustava). */
static CONFIG_INT("lvfix.cpal", cpal_mode, 1);   /* 0 = Canon, 1 = skryt pri Global Draw OFF */
static const uint8_t cpal_idx[2] = { 0x02u, 0x2Du };
static uint32_t cpal_orig[2]; static int cpal_set = 0; static uint32_t cpal_n = 0;
static void cpal_wr(int i, uint32_t v) { EngDrvOut(LCD_Palette[3*i], v); EngDrvOut(LCD_Palette[3*i + 0x300], v); }
static MENU_UPDATE_FUNC(cpal_upd) { MENU_SET_RINFO("set %d", (int)cpal_n); }   /* kolikrat paleta prepsana (Canon ji vraci?) */
static void cpal_tick(void)
{
    if (RECORDING) return;
    int want = cpal_mode && lv && !LV_PAUSED && !get_global_draw() && !gui_menu_shown() && gui_state == 0 && !pl_on && !pl_req && !bs_active;
    if (want) {
        for (int k = 0; k < 2; k++) {
            int i = cpal_idx[k]; uint32_t cur = (uint32_t)shamem_read(LCD_Palette[3*i]);
            if (!cpal_set) cpal_orig[k] = cur ? cur : (k ? 0x03370000u : 0x03000000u);
            if (cur != 0u) { cpal_wr(i, 0u); cpal_n++; }
        }
        cpal_set = 1;
    } else if (cpal_set) {
        for (int k = 0; k < 2; k++) cpal_wr(cpal_idx[k], cpal_orig[k]);
        cpal_set = 0;
    }
}
static void cbars_task(void *unused)
{
    /* PL61: pri prehravaci SKONCIT (uvolnit slot ulohy) — PL57+ trvala uloha ⇒ prehravaci pl_dec (3. uloha) nevznikla ⇒ 0 dekodu.
     * Znovu ji vytvori rl_task, az prehravac skonci. */
    while (!(pl_on || pl_req)) { msleep(10); cbars_slot(); cbars_step(); }
    cbars_alive = 0;   /* PL57: 10 ms (driv 100 ms v rl_task ⇒ viditelny problik) */
}

static void rl_task(void *unused)
{
    int was = 0; uint32_t t0 = 0, ts = 0, t_recend = 0;
    for (;;) {
        msleep(100);
        int rec = RECORDING ? 1 : 0;
        uint32_t now = (uint32_t)get_ms_clock();
        if (FLK_OFF) { if (rec && lvfix_on) flk_apply(); else flk_restore(); }   /* MOD53 */
        if (ply_arm && ply_n >= 6u) { ply_arm = 0; ply_write(); }   /* PLAY1 */
        /* PLAY2: menu ⇒ po zavreni menu +1 s ⇒ jednorazove E2 */
        { static uint32_t e2_mt = 0;
          if (e2_menu && !ser_on && !e2_arm && !e2_state && lv && !gui_menu_shown() && !RECORDING && lv_dispsize == 1) {
              if (!e2_mt) e2_mt = now;
              else if (now - e2_mt >= 1000u) {
                  { char fn[32]; uint32_t sz; int i; for (i = 0; i < 100; i++) { snprintf(fn, sizeof(fn), "ML/LOGS/LVE%02d.TXT", i); if (FIO_GetFileSize(fn, &sz) != 0) break; }
                    e7_idx = i < 100 ? i : -1; e7_vn = e7_dn = 0; e7_t0 = now; e7_tv = now; for (int w = 0; w < 4; w++) e7_bt[w] = 0; e7_post = 0; }
                  e10_fill();
                  if (E10_PAT == 4) { e38_cont = 1; if (!e38_loop) { e38_loop = 1; SetHPTimerAfterNow(200, e38_tick, e38_tick, 0); } msleep(100); if (!e39_fill()) NotifyBox(3000, "PLAY40: bez RAW bufferu"); }   /* PLAY40: ochrana nepretrzite od startu, pak vypln */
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
        bootdly_step(now);   /* PL35 */
        if (CPAL_ON) cpal_tick();   /* PL63 */
        if (CBARS_ON && !cbars_alive && !pl_on && !pl_req) { cbars_alive = 1; task_create("lvfix_cbars", 0x1f, 0x800, cbars_task, 0); }   /* PL61: po prehravaci znovu */
        heapwatch_step(now);   /* PL37 */
        bootscr_step(now);   /* PL39 */
        /* PL68: obnova FIRE po REC — 1: cekat na bezici LV; 2 s mereni (dv_s_* 1×/s); nezdravy ⇒ lv_bounce (MENU ⇒ zkouset do 10 s) */
        if (!pr_cbr && was && !RECORDING) { pr_state = 1; pr_t = now; pr_n++; pr_bounce = 0; pr_full0 = pr_rows0 = pr_full1 = 0; pr_why = 0; }   /* bez callbacku: konec RECORDING */
        /* PL80: tataz kontrola zdravi FIRE i po KAZDEM jinem startu LV (Crop mood restart 3x3 -> 1x3, Canon MENU) — dosud jen
         * po bootu (bs) a po REC. User 04.10. (PL79): po prepnuti do 1x3 se nahled seka = FIRE nabehl nezdrave (boot: 7–8 sn/s
         * ⇒ 1 reinit). Pri bootu resi bs (bs_active), po REC callback; tady hrana lv 0 -> 1 mimo ne. */
        {   static int lv_prev = 1;
            if (lv && !lv_prev && !bs_active && !RECORDING && !pl_on && lvfix_on && !pr_state) { pr_state = 1; pr_t = now; pr_n++; pr_bounce = 0; pr_full0 = pr_rows0 = pr_full1 = 0; pr_why = 0; }
            lv_prev = lv; }
        if (pr_state && RECORDING) pr_state = 0;                       /* novy klip driv nez obnova ⇒ nechat byt */
        if (pr_state && !lvfix_on) pr_state = 0;                       /* PL85: mimo 1x3 (3x3, OFF) neni FIRE co kontrolovat — driv
                                                                        * pr_state viselo do 10 s ⇒ „Saving“ (PL83 zamek) i LVR zapis ~10 s */
        if (pr_state == 1 && now - pr_t >= 2200u && lv && !LV_PAUSED && lvfix_on && lv_dispsize == 1) {
            int healthy = pset_armed && decl_gate() && dv_s_full >= FIRE_FULL_MIN && dv_lastrows >= 2200u && dv_lastrows != 0xFFFFu && !wd_frozen;
            if (!pr_full0) { pr_full0 = dv_s_full | 0x10000u; pr_rows0 = dv_lastrows; pr_why = (uint32_t)(!pset_armed) | ((uint32_t)!decl_gate() << 1) | ((uint32_t)(dv_s_full < FIRE_FULL_MIN) << 2) | ((uint32_t)(dv_lastrows < 2200u || dv_lastrows == 0xFFFFu) << 3) | ((uint32_t)wd_frozen << 4); }
            if (healthy) pr_state = 0;
            else if (lv_bounce()) { pr_bounce = 1; pr_state = 2; pr_t = now; }
            else if (now - pr_t >= 10000u) pr_state = 0;              /* menu otevrene apod. ⇒ vzdat */
        }
        if (pr_state == 2 && now - pr_t >= 3000u) { pr_full1 = dv_s_full | 0x10000u; pr_state = 0; }   /* zdravi po reinitu */
        if (pr_state == 1 && now - pr_t >= 10000u) pr_state = 0;
        {   static uint32_t nb = 0;   /* PL83: hlaska po dobu pripravy po REC */
            static int shown = 0;   /* PL90: user — hlaska vpravo nahore v miste indikatoru nahravani mlv_lite (500,40), ne NotifyBox uprostred */
            if (rr_recend && now - rr_recend < 15000u && rr_busy(now) && !gui_menu_shown() && !pl_on) {
                if (now - nb >= 200u) { nb = now; bmp_printf(FONT(FONT_MED, COLOR_YELLOW, COLOR_BLACK), 500, 40, RR_TEXT); shown = 1; } }
            else if (shown) { shown = 0; if (!gui_menu_shown()) bmp_fill(COLOR_EMPTY, 500, 40, 720 - 500, 32); } }
        if (fb_by_bounce && (int32_t)(now - fb_bounce_until) > 0) { fb_by_bounce = 0; if (!bs_active && !pl_gui_grab_ext()) canon_gui_enable_front_buffer(0); }   /* PL42 */
        ser_step(now);   /* SER1 */
        ser_draw(now);   /* SER1b */
        pl_step(now); pl_draw(now);   /* PL1 */
        m15_step(now);   /* PLAY15 */
        /* PL58: cb_step (diag + auto log CBARnn) vypnut — diagnostika hotova, zbytecna zatez LV */
        { static uint32_t wt = 0, ws = 0; if (now - wt >= 200u) { wt = now; int sec = (now - ws >= 1000u); if (sec) ws = now; wd_step(now, sec); } }   /* BETA9: 5×/s */
        /* BETA8 TEST: 8 s po zapnuti prepinace uminne rozbit nahled — C0F08184 (okno prepro) = nativ 0x525 do MMIO i stinu
         * (B1495: bez 08184 jen horni pulka) ⇒ watchdog ma do ~2–3 s sam opravit reinitem LV. Prepinac se pak sam vypne. */
        if (wd_test_menu && !wd_test_t) wd_test_t = now;
        if (!wd_test_menu) wd_test_t = 0;
        if (wd_test_menu && wd_test_t && now - wd_test_t >= 8000u && lv && !LV_PAUSED && !RECORDING && lv_dispsize == 1 && !gui_menu_shown()) {
            uint32_t sb = *(volatile uint32_t *)(0x00029B7Cu + 8u);
            if (sb) { *(volatile uint32_t *)0xC0F08184u = 0x525u; *(volatile uint32_t *)((0xC0F08184u & 0x3FFFFu) | sb) = 0x525u; wd_test_n++; }
            wd_test_menu = 0; wd_test_t = 0;
        }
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
            if (!rec && !pr_state && t_recend && now - t_recend >= 3000u && !gui_menu_shown()) { rl_write(t0); rl_state = 0; }   /* PL68: az po obnove FIRE */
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
static MENU_UPDATE_FUNC(lvfix_zapis_upd)
{
    if (rl_state) MENU_SET_RINFO("REC log bezi...");
    else if (rl_last >= 0) MENU_SET_RINFO("REC log LVR%02d", rl_last);
    else if (zap_last >= 0) MENU_SET_RINFO("posledni LVF%02d", zap_last);
    else MENU_SET_RINFO("to%d br%d zh%d", (int)sw_to, (int)sw_low, (int)hd_skip);
}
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
static MENU_UPDATE_FUNC(e2_menu_upd)   /* PLAY2b: stav testu primo v menu */
{
    MENU_SET_RINFO("hook %d kick %d arm %d st %d rd %d", e2_ret, (int)e2_kick, (int)e2_arm, (int)e2_state, (int)e2_rd_n);
}
static MENU_UPDATE_FUNC(hw_menu_upd)
{
    if (hw_bad) MENU_SET_RINFO("BAD %x lv%d", (unsigned)hw_bad_h, (int)hw_bad_lv);
    else MENU_SET_RINFO("ok %d | g%d a%d h%d", (int)hw_checks, (int)dg_calls, (int)dg_aborts, dg_ret);
}
static struct menu_entry lvfix_menu[] = {
    PL_MENU_ENTRY
    {
        .name    = "1x3 serie testu",
        .priv    = &ser_menu,
        .update  = ser_menu_upd,
        .max     = 1,
        .choices = CHOICES("OFF", "ON (A+B+C+D)"),
        .help    = "SER1: serie testu prehravani. Normalne se spusti sama, kdyz je na karte ML/SERIE.CFG.",
        .help2   = "ON = spustit rucne (5 s po zavreni menu v 1x3 LV). Vysledek ML/LOGS/SnnSUM.TXT.",
    },
    {
        .name    = "1x3 test prehravani E2",
        .priv    = &e2_menu,
        .update  = e2_menu_upd,
        .max     = 1,
        .choices = CHOICES("OFF", "ON (2 s z pameti, posun)"),
        .help    = "TEST: po zavreni menu 1× prepne Shrek (pyramidu) na RAW z pameti pres ADUNPACK na 1 snimek.",
        .help2   = "Ocekavano: 1 snimek muze problikl/strih, pak zase zivy. Log ML/LOGS/LVEnn.TXT. Pri zamrznuti vypni fotak.",
    },
    {
        .name    = "1x3 zaznam Canon cesty",
        .priv    = &m15_menu,
        .max     = 1,
        .choices = CHOICES("OFF", "ON (vicenas. expozice)"),
        .help    = "ON v LV, pak LV vypnout (foto+hledacek), vicenasobna expozice, vyfotit 2 snimky. Log LVMnn.TXT.",
        .help2   = "Zaznam konci 15 s po poslednim zapisu. Jen cte, nic nemeni.",
    },
    {
        .name    = "1x3 watchdog",
        .priv    = &wd_menu,
        .max     = 1,
        .choices = CHOICES("OFF", "ON"),
        .help    = "Hlida nahled 1x3 (registry, snimky, zamrzly obraz) a pri odchylce udela reinit LV.",
        .help2   = "Pri REC jen varuje a opravi po REC. Default OFF (testy prehravani).",
    },
    {
        .name    = "1x3 test watchdogu",
        .priv    = &wd_test_menu,
        .max     = 1,
        .choices = CHOICES("OFF", "ON (za 8 s rozbije)"),
        .help    = "TEST: 8 s po zapnuti (mimo menu) umyslne rozbije nahled (08184 = nativ => zive jen horni pulka).",
        .help2   = "Watchdog ma do ~3 s sam opravit (kratke bliknuti). Pak se prepinac sam vypne. Vysledek: 1x3 zapsat hodnoty.",
    },
    {
        .name    = "1x3 zapsat hodnoty",
        .select  = lvfix_zapis,
        .update  = lvfix_zapis_upd,
        .help    = "SET = hned zapise LVFnn.TXT. Automaticky: start REC => 15 s zaznam => ML/LOGS/LVRnn.TXT + hlaska.",
        .help2   = "Citace se sci od zapnuti fotaku.",
    },
    {
        .name    = "1x3 RAW priorita",
        .priv    = &lvfix_arb,
        .max     = 1,
        .choices = CHOICES("OFF", "ON"),
        .help    = "MOD44 test: EDMAC arbitraz — RAW kanal ch4 dostane 2 sloty navic (C0F30E0C). Po zmene restart LV.",
        .help2   = "Kdyby se LV zaseklo: baterka; po restartu je OFF jen kdyz se nastaveni neulozilo — vypnout v menu.",
    },
    {
        .name    = "1x3 boot screen",
        .priv    = &bs_on,
        .max     = 1,
        .choices = CHOICES("OFF", "ON"),
        .help    = "Black loading screen after power on until the 1x3 preview is ready (auto LV restart if it starts broken).",
        .help2   = "Problems are logged to ML/LOGS/BOOTFIX.TXT.",
    },
    {
        .name    = "1x3 heap test",
        .select  = menu_open_submenu,
        .update  = hw_menu_upd,
        .help    = "Crash hunt (RscMgr Memory.c:568). Watcher beeps 3x and writes ML/LOGS/HEAPBAD.TXT on corruption.",
        .children = (struct menu_entry[]) {
            { .name = "Black bars fill", .priv = &bars_on_cfg, .max = 1, .choices = CHOICES("OFF (test T2)", "ON"), .help = "CPU writes black rows into display buffers every 2 s." },
            { .name = "DMA guard",       .priv = &dg_on,       .max = 1, .choices = CHOICES("OFF", "ON (test T3)"), .help = "When LV ends, abort DMA channels still writing into LV memory before Canon reuses it." },
            MENU_EOL } },
    /* PL62: polozka „Canon 16:9 bars“ odebrana (CBARS_ON 0) */
    {
        .name    = "Canon 16:9 bars",
        .priv    = &cpal_mode,
        .max     = 1,
        .update  = cpal_upd,
        .choices = CHOICES("Canon", "Hide (Global Draw OFF)"),
        .help    = "Hide Canon 16:9 bars in LiveView when Global Draw is OFF (palette only, no task).",
        .help2   = "Bars come back with Global Draw ON, in menus and in playback.",
    },
    /* PL58: podmenu „Canon bars diag“ odebrano (diag hotova) */
    {
        .name    = "1x3 start delay",
        .priv    = &lvfix_bootdly,
        .max     = 3,
        .choices = CHOICES("OFF", "1 s", "2 s", "3 s"),
        .help    = "After power on, LiveView first runs natively; the 1x3 fix starts after this delay (one LV restart).",
        .help2   = "Test against rare crashes right after power on.",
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
/* MOD61: obalky hooku (mereni casu v okne STOP→START) */
static void sslt_hook(uint32_t *regs, uint32_t *stack, uint32_t pc) { hk_calls[0]++; sslt_hook_b(regs, stack, pc); }
static void engio_hook(uint32_t *regs, uint32_t *stack, uint32_t pc) { if (RECORDING) return;   /* PL64: za REC hned (jako FIRE_BETA: engio za REC nic) — Canon okno +130 us od 28.09. */
    if (m15_st == 2u || ser_rec) m15_note(1, regs[0], regs[1]); hk_calls[1]++; if (in_win) eng_win++; engio_hook_b(regs, stack, pc); }
static void b4_hook(uint32_t *regs, uint32_t *stack, uint32_t pc) { hk_calls[2]++; b4_hook_b(regs, stack, pc); }
static void edo_hook(uint32_t *regs, uint32_t *stack, uint32_t pc) { if (RECORDING) return;   /* PL64 */
    if ((m15_st == 2u || ser_rec) && regs[1] && !(regs[1] & 3u)) { uint32_t *bb = (uint32_t *)regs[1]; uint32_t c = regs[2] > 64u ? 64u : regs[2]; for (uint32_t k = 0; k < c; k++) m15_note(3, regs[0] + 4u * k, bb[k]); } hk_calls[3]++; edo_hook_b(regs, stack, pc); }
static void gen_hook(uint32_t *regs, uint32_t *stack, uint32_t pc) { hk_calls[4]++; gen_hook_b(regs, stack, pc); }
static void rov_hook(uint32_t *regs, uint32_t *stack, uint32_t pc) { if (!RECORDING && (m15_st == 2u || ser_rec) && regs[0] && !(regs[0] & 3u)) { uint32_t *bb = (uint32_t *)regs[0]; for (uint32_t q = 0; q < 512u && bb[2*q] != 0xFFFFFFFFu; q++) m15_note(2, bb[2*q], bb[2*q+1]); } hk_calls[5]++; if (in_win) rov_win++; uint32_t t = hk_t0(); rov_hook_b(regs, stack, pc); hk_t1(t, 5, regs); }
static void sed_hook(uint32_t *regs, uint32_t *stack, uint32_t pc) { hk_calls[6]++; if (in_win) sed_win++; sed_hook_b(regs, stack, pc); }
static void ssd_hook(uint32_t *regs, uint32_t *stack, uint32_t pc) { hk_calls[7]++; ssd_hook_b(regs, stack, pc); }
static void vbuf_hook(uint32_t *regs, uint32_t *stack, uint32_t pc) { hk_calls[8]++; vbuf_hook_b(regs, stack, pc); }
static void pya_gr_hook(uint32_t *regs, uint32_t *stack, uint32_t pc) { hk_calls[9]++; pya_gr_hook_b(regs, stack, pc); }
static void pya_aw_hook(uint32_t *regs, uint32_t *stack, uint32_t pc) { hk_calls[10]++; pya_aw_hook_b(regs, stack, pc); }
static void vbuf_tail_hook(uint32_t *regs, uint32_t *stack, uint32_t pc) { hk_calls[11]++; vbuf_tail_hook_b(regs, stack, pc); }
static void sel_hook(uint32_t *regs, uint32_t *stack, uint32_t pc) { hk_calls[12]++; sel_hook_b(regs, stack, pc); }
static void vsp_hook(uint32_t *regs, uint32_t *stack, uint32_t pc) { hk_calls[13]++; vsp_hook_b(regs, stack, pc); }
static unsigned int cam_dump_init(void)
{
    sk_fn = ((void *)mlv_rec_skip_frames != (void *)ret_0) ? mlv_rec_skip_frames : 0;   /* PL65: zahazovani jen na startu klipu (SK_OK) */
    rl_buf = (char *)fio_malloc(RL_BUF_SZ);   /* PL71 */
    if ((void *)mlv_rec_register_cbr != (void *)ret_0) pr_cbr = mlv_rec_register_cbr(1u << 3, (void *)pr_stopped_cbr, 0) ? 1u : 0u;   /* PL68 */
    lvfix_hold = (lvfix_cfg && lvfix_bootdly) ? 1 : 0;   /* PL35 */
    if (bs_on) { bs_active = 1; be_install(); bmp_fill(COLOR_BLACK, 0, 0, 720, 480); task_create("lvfix_boot", 0x1e, 0x1000, bs_task, 0); }   /* PL42: hned pri nacteni modulu; PL46 diag hacky */
    {   void *bb = fio_malloc(1440u * 100u + 64u);   /* PL40: cerna plocha pro DMA mazani pruhu (UYVY 0) */
        if (bb) { bars_blk = (uint8_t *)((((uint32_t)bb + 31u) & ~31u) | 0x40000000u); memset(bars_blk, 0, 1440u * 100u); } }
    menu_add("Movie", lvfix_menu, COUNT(lvfix_menu));   /* lvfix: prepinac (Movie, vedle crop_rec) */
    task_create("lvfix_rlog", 0x1f, 0x1000, rl_task, 0);   /* MOD49: 15 s REC log */
    if (CBARS_ON) { cbars_alive = 1; task_create("lvfix_cbars", 0x1f, 0x800, cbars_task, 0); }   /* PL57: Canon 16:9 pruhy, 10 ms; PL58: prio 0x1f (driv 0x1d = nad GUI/ML ulohami ⇒ lag) */
    for (int m = module_get_next_loaded(-1); m >= 0; m = module_get_next_loaded(m)) {
        const char *mn = module_get_name(m);
        if (mn && !strcmp(mn, "cam_dump")) { lvfix_blocked = 1; break; }
    }
    if (lvfix_blocked) { printf("lvfix: cam_dump nacten => lvfix NEAKTIVNI\n"); return 0; }
    vbr_alloc();      /* B1362 — pamet pri nacteni modulu, NE za behu LV */
    ser_init();       /* SER1: ML/SERIE.CFG ⇒ plan serie + pamet pro zachyceni (pri bootu) */
    if (PYA_SRM) pya_alloc();   /* B1513: SRM = disco mozaika (pyramida musi byt v poolu sady) ⇒ VYP */
    t_init = (uint32_t)get_ms_clock();
    /* B1400 — dedikovany probe task (oddeleny od pomaleho CBR_SHOOT pollu i od
     * Eeko develop callbacku). Prio 0x1e, stack 8 kB. Cisty read, nic nezapisuje. */
    /* B1430: BEZ hradla — sonda LRM musi bezet i kdyz je VBUF vypnuty.
     * Gatovany task, ktery tise nebezi, uz jednou stal cely den
     * ⇒ [[feedback_VSZ_banner_lze_hook_gatovan_VBUF_ON]]. Task je jen cteni. */
    if (PROBE_TASK_ON) task_create("prod_probe", 0x1e, 0x2000, prod_probe_task, 0);   /* B1482 LEAN */
    task_create("b1455_ctl", 0x1d, 0x2000, ctl_task, 0);   /* B1455 — ridici task 50 ms */
    if (EPF_ON) task_create("b1480_prof", 0x1f, 0x1000, epf_task, 0);   /* B1480 — profiler EDMAC */
    if (PNK_ON) task_create("b1516_pink", 0x1f, 0x1000, pnk_task, 0);   /* B1516 — lovec ruzoveho sumu */
    /* R062: pamet pro diferencni mapu — z INIT tasku, jinak `srm` vraci NULL
     * ⇒ [[project_R049_alokace_vysla_adresa_je_spatna_2026_08_29]] */
    /* 🐛 B1269: PORADI ALOKACI. `df_alloc()` bere `srm_malloc_suite(0)`, coz je
     * CELA SRM job pamet, a **nikdy ji nevraci** (`df_suite = su`). Kdyz bezel
     * prvni, `hd_probe()` uz dostal NULL ⇒ v B1268 `via=0 adr=0` a cely test
     * se neprovedl. Diff mapa (R062) uz nema pouziti, takze ma prednost buffer. */
    if (HDBUF || PLBUF) {
        hd_probe();
        if (hd_addr) {
            hd_size  = (HD_ROWS << 16) | HD_BYTES;
            hd_list[1] = hd_addr;
            hd_list[3] = hd_size;
        } else {
            hd_small = 1;   /* nic dost velkeho */
        }
    }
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
    if (!HOOKS_ON) {
        sslt_ret = engio_ret = b4_ret = edo_ret = gen_ret = -98;
        rov_ret = sed_ret = sel_ret = lst_ret = dm_ret = -98;
        for (int i = 0; i < PL_N; i++) pl_ret[i] = -98;
        return 0;
    }

    if (HOOK_SSLT)
    sslt_ret = patch_hook_function(SSLT_HOOK_ADDR, SSLT_HOOK_ORIG, &sslt_hook,
                                   "cam_dump RAMP: SSLT out-window +0x1c");
    /* B1252 — pasivni hooky na ICU obalky EekoRawToSsrawToYuvPath.c.
     * Jen ctou ukazatel v r0 a okoli bloku; nic nemeni. */
    if (PL_ON && HOOK_PL) {
        void (*const pl_fn[PL_N])(uint32_t *, uint32_t *, uint32_t) =
            { &pl_h0, &pl_h1, &pl_h2, &pl_h3, &pl_h4 };
        for (int i = 0; i < PL_N; i++)
            pl_ret[i] = patch_hook_function(pl_a[i], pl_o[i], pl_fn[i],
                                            "cam_dump B1252: Eeko payload wrapper");
    }
    if (HOOK_ENGIO)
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
    if (HOOK_B4)
    b4_ret = patch_hook_function(B4_HOOK_ADDR, B4_HOOK_ORIG, &b4_hook,
                                 "cam_dump B4: IPC payload recon (pasivni)");
    if (HOOK_EDO)
    edo_ret = patch_hook_function(EDO_HOOK_ADDR, EDO_HOOK_ORIG, &edo_hook,
                                  "cam_dump EDO: EngDrvOuts EDMAC#9 descriptor");

    /* R030 — generator instance C0F11548. Kolize vylouceny: crop_rec drzi 0xFF290F98
     * (viz R006/R007), tohle je jina funkce v jinem bloku. */
    if (HOOK_GEN)
    gen_ret = patch_hook_function(GEN_HOOK_ADDR, GEN_HOOK_ORIG, &gen_hook,
                                  "cam_dump GEN: FUN_ff68b91c (pise C0F11548)");

    ply_ret = patch_hook_function(PLY_ADDR, PLY_ORIG, &ply_hook, "lvfix: PLAY1 ssdev zprava");   /* PLAY1 pasivni */
    if (dg_on) dg_ret = patch_hook_function(0xFF1FA244u, MEM(0xFF1FA244u), &dg_hook, "lvfix: AddExMem1Unit DMA straz");   /* PL37 (aktivni jen dg_on) */
    e2_ret = 0;   /* PLAY2d: ROM hook E2 VYP (za behu nepusobil), spoustec pres engio hook C0F42000=1 */
    /* R028 — F9C, ne F98: crop_rec drzi F98, kolize by shodila 1x3 preset (R006). */
    if (HOOK_ROV)
    rov_ret = patch_hook_function(ROV_HOOK_ADDR, ROV_HOOK_ORIG, &rov_hook,
                                  "cam_dump ROV: kdo commituje rovinu (pair-list)");
    /* R048 — SetEDmac (RAM kopie); ORIG se CTE, nehada */
    sed_orig = (uint32_t)MEM(SED_ADDR);
    if (HOOK_SED)
    sed_ret  = patch_hook_function(SED_ADDR, sed_orig, &sed_hook,
                                   "cam_dump SED: SetEDmac ch10 = HD develop-OUT");

    /* R042 — selektor konfigurace (Bilaluv "select/toggle among YUV configuration") */
    /* B1357 — pasivni sonda alokatoru LV bufferu (nic nemeni) */
    /* B1423 — SSD: develop deskriptor na obj+8, hned ZA SetSsDevelopPathParam.
     * Instaluje se VZDY (i pri ssd_run == 0) — hradlo je runtime, ne codegen
     * ⇒ [[feedback_hradlo_pres_define_meni_codegen]] */
    ssd_ret = patch_hook_function(SSD_HOOK_ADDR, SSD_HOOK_ORIG, &ssd_hook,
                                  "cam_dump SSD: develop deskriptor 0x1F0 @obj+8");

    if (VBUF_ON)
    vbuf_ret = patch_hook_function(VBUF_ADDR, VBUF_ORIG, &vbuf_hook,
                                   "cam_dump VBUF: FUN_00166080 store (case 0xd/0xe)");
    /* B1473: dilci hooky B1470/B1472 NAHRAZENY celou pyramidou (pya_*) */
    /* B1530: odstraneno omylem zdedene `if (VBUF_ON)` — hlidalo pya_gr (ve FIRE VBUF_ON=1 ⇒ instalovano) */
    pya_gr_ret = patch_hook_function(PYA_GR, PYA_GR_O, &pya_gr_hook, "cam_dump: B1473 pyramida cteni");
    pya_aw_ret = patch_hook_function(PYA_AW, PYA_AW_O, &pya_aw_hook, "cam_dump: B1473 pyramida zapis");
    if (VBT_HOOK_ON)
    vbt_ret = patch_hook_function(VBT_ADDR, VBT_ORIG, &vbuf_tail_hook,
                                  "cam_dump VBT: FUN_00166080 spolecny tail");

    if (HOOK_SEL)
    sel_ret = patch_hook_function(SEL_HOOK_ADDR, SEL_HOOK_ORIG, &sel_hook,
                                  "cam_dump SEL: FUN_ff323660 (vyber konfigurace podle idx)");

    /* B1335 — pasivni sonda VRAM_StartVramPath (jen cteni) */
    if (HOOK_VSP)
    vsp_ret = patch_hook_function(VSP_ADDR, VSP_ORIG, &vsp_hook,
                                  "cam_dump VSP: VRAM_StartVramPath geometrie cest");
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
    if (DM_ARM) {
        dm_ret = patch_hook_function(DM_HOOK_ADDR, DM_HOOK_ORIG, &dm_hook,
                                     "cam_dump DM: Canon DebugMsg tap");
    }
    return 0;
}
static unsigned int cam_dump_deinit(void)
{
    pl_shutdown_now();   /* PL24 */
    prod_task_stop = 1;   /* B1400 — zastav probe task pred uvolnenim modulu */
    if (hd_suite) {
        if (hd_via == 1) srm_free_suite(hd_suite); else shoot_free_suite(hd_suite);
        hd_suite = 0;
    }
    if (hd_ptr) { free(hd_ptr); hd_ptr = 0; }
    return 0;
}

MODULE_CONFIGS_START()
    MODULE_CONFIG(lvfix_cfg)
    MODULE_CONFIG(lvfix_bootdly)
    MODULE_CONFIG(bs_on)
    MODULE_CONFIG(lvfix_arb)
    MODULE_CONFIG(pl_playbtn)   /* PL15 */
MODULE_CONFIGS_END()

MODULE_CBRS_START()
    MODULE_CBR(CBR_SHOOT_TASK, cam_dump_poll, 0)
    MODULE_CBR(CBR_DISPLAY_FILTER, swr_filter, 0)
    MODULE_CBR(CBR_KEYPRESS, pl_keypress, 0)   /* PL1 */   /* B1420 — SW render capture -> LCD */
MODULE_CBRS_END()

MODULE_INFO_START()
    MODULE_INIT(cam_dump_init)
    MODULE_DEINIT(cam_dump_deinit)
MODULE_INFO_END()
