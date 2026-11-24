/*
 * lvfix — SAMOSTATNY MODUL OPRAVY 1x3 NAHLEDU (2026-09-27), vyrobeny z cam_dump LVFIX3
 * (= FIRE B1527 lean: cela scena, ~23 fps, HW desqueeze, cerne pruhy) BEZ diagnostiky:
 *   - zadny zaznam konzole, zadny RAW dump (vyzkumne sondy cam_dump odstraneny 05.10.2026)
 *   - prepinac "1x3 LV fix" v Debug -> 1x3 debug -> Settings (jen s lvdbg); OFF = pasivni (nativni asintes_orig)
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
#include "boot_screen.h"   /* KIB: uvodni obrazovka jadra (prevzeti, nazev vydani, paleta) */
#include "lvfix_api.h"   /* rozhrani pro lvplay (prehravac); task/ld_dots pomucky */
#include "lvfix_mode.h"  /* deskriptor rezimu nahledu (06.10. refaktor) */
/* 25x (29.10.2026): DVA rezimy 1x3 — 24p (lm_1x3_24) a presne 25,000 (lm_1x3_25, cteni 2296 r.). Aktivni = podle crop_rec crop_p25 (kod aplikovany se startem LV /
 * zoomem; crop_rec podle nej zaroven pise 6804 / HEAD3 / casovace ⇒ deskriptor a zivy readout se nerozejdou); bez crop_rec (weak) = 24p jako driv.
 * te2 radky LCD (EEKO je cte jen pri initu cesty) se pripravuji pro CIL volby (crop_p25_req) jeste v bezicim LV ⇒ lm_te2 + export lvfix_te2m (crop_rec pred re-initem ceka). */
extern int __attribute__((weak)) crop_p25, __attribute__((weak)) crop_p25_req;
static inline const struct lvfix_mode *lm_app(void) { return (&crop_p25 && crop_p25 == 1) ? &lm_1x3_25 : &lm_1x3_24; }       /* aplikovany rezim (substituce v hacich) */
static inline const struct lvfix_mode *lm_req(void) { return (&crop_p25_req && crop_p25_req == 1) ? &lm_1x3_25 : &lm_1x3_24; }   /* cil volby (te2 pred re-initem) */
/* LM = cachovana kopie lm_app(): lm_sync() na vstupu kazdeho haku (rov_hook_b, engio_hook_b, edo/sed/ssd/sslt, display filtr — az ZA rychlymi navraty za REC)
 * a na zacatku smycky ctl_task / rl_task a API ⇒ v pouziti jen 1 nacteni ukazatele (jinak se crop_p25 + vyber rozbalily v kazdem klici: hooky +24 % kodu). */
static const struct lvfix_mode * lm_c = &lm_1x3_24;
static inline void lm_sync(void) { lm_c = lm_app(); }
#define LM (lm_c)
static const struct lvfix_mode * volatile lm_te2 = &lm_1x3_24;   /* 25x: rezim, pro ktery jsou zapsane te2 radky LCD (= dalsi init cesty) */
volatile uint32_t lvfix_te2m = 0xFFu;   /* 25x: export pro crop_rec — 0 = te2 pro 1x3 24p, 1 = pro 25x, 0xFF = te2 nativ / nepripraveno */
static volatile uint32_t p25x_te2n = 0;  /* 25x: kolikrat se te2 prepsalo na jiny rezim 1x3 (KONFIG) */

static volatile uint32_t pm_n = 0, hd_lastwin = 0;
 

/* PL68 (04.10.): OBNOVA FIRE PO NAHRAVANI. mlv_lite po kazdem klipu restartuje LV (cleanup: hack_liveview(1) + ResumeLiveView);
 * FIRE po startu LV nabehne nezdravy (BOOTFIX: develop ~6 celych sn./s) — pri zapnuti to opravuje boot screen reinitem, po REC nic
 * (watchdog v PL buildech VYP) ⇒ 2. klip se spanningem rozpadly (T1 04.10.: i bez OC SD). Po MLV_REC_EVENT_STOPPED zmerit zdravi
 * (stejne kriterium jako boot screen) a nezdravy FIRE reinitovat (lv_bounce). Vysledek do LVR klipu. */
static volatile uint32_t pr_state = 0, pr_t = 0, pr_cbr = 0, pr_n = 0, pr_bounce = 0, pr_full0 = 0, pr_rows0 = 0, pr_full1 = 0, pr_why = 0;
static volatile uint32_t pr_pyr0 = 0, pr_pyr1 = 0, pyr_watch_until = 0;   /* FX61: opakovani pyramidy za s pri 1. kontrole / po poslednim reinitu */
static volatile uint32_t rr_recend = 0;   /* PL83: cas konce posledniho REC (zamek „Please wait“) */
/* RR1 (FX591): stav konce klipu pro REC_READY — cbr mlv_lite jen pricitaji / ulozi cas (vyhodnoti rr_why / rr_tick u rr_busy). Pocitadla misto priznaku:
 * neuspesny start (Raw detect error = PREPARING + STOPPED bez REC) ani Movie Restart (PREPARING driv nez STOPPED minuleho klipu) je nerozhodi. */
static volatile uint32_t rr_np = 0, rr_ns = 0, rr_npl = 0, rr_raw = 0, rr_stop_t = 0, rr_m0 = 0;   /* PREPARING / STOPPED od zapnuti, rr_np pri konci REC, klip byl RAW, cas STOPPED, mlvl_mem[0] pri STOPPED */
static volatile uint32_t lvfix_rrs[RRS_N] = { 0 };   /* RR1: stav posledni epizody zamku po REC (lvfix_api.h RRS_*) — jen RAM, cte lvtest */
#include <raw.h>
/* LVFIX3 — PREPINAC V MENU (Overlay): LV fix 1x3 ON/OFF. OFF = vsechny hooky pasivni, te2 radky + okno histogramu
 * vraceny ⇒ nativni asintes_orig chovani (pro porovnani zaznamu). Zmena se plne projevi po restartu LV. */
static CONFIG_INT("lvfix.on39", lvfix_cfg, 1);   /* MOD39: novy klic ⇒ ON; PL35: konfigurace = lvfix_cfg */
/* PL79 (04.10.) — lvfix aktivni JEN kdyz crop_rec cili na 1x3 (crop_preset_index = efektivni preset Crop mood / Presets,
 * 1 = 1x3 5.7K). Zmereno (CMLV, user): restart LV z 1x3 do 3x3 s aktivnim lvfix ⇒ displej stoji (vram), s lvfix OFF
 * (rucne v menu) tentyz restart cisty. Takze zmena cile = presne to, co dela rucni „1x3 LV fix OFF“: lvfix_off_tick
 * vrati RAM zmeny, hooky jsou hradlovane lvfix_on, ctl_apply nearmuje (konec re-armu v nativu = 3x3 bez desqueeze).
 * Bez crop_rec (slaby symbol 0) = chovani jako driv. */
/* ═══ H1 (28.10.2026, research_2026_10_28_vecer/R10 A4; user: HDMI musi v prod fungovat) — EXTERNI VYSTUP ⇒ lvfix PASIVNI ═══════════
 * Vse, co lvfix v LV meni, predpoklada LCD: radek te2 LCD, bars_fill do 4 pevnych LCD bufferu, LAD hlida LCD EDMAC ch5, okno histogramu 720.
 * S HDMI nas kod nikdy nebezel [M 0 logu]. Detekce = SUROVE property Canonu (jadro ML pri zrcadleni 1.2.3 nuluje ext_monitor_hdmi a hdmi_code):
 * PROP_HDMI_CHANGE buf[0] (pripojeno), PROP_USBRCA_MONITOR buf[0] (AV vystup) + ext_monitor_hdmi jadra (kdyby modul nedostal pocatecni hodnotu);
 * PROP_HDMI_CHANGE_CODE a PROP_HOUTPUT_TYPE jen do logu HDMI1. V handleru jen ulozit + prepocet (pravidlo 4), po vypinaci nic (pravidlo 1).
 *   ho_ext    = surovy priznak, plati hned i za REC: LCD zapisy CPU (bars_fill, x5 pruhy) a LAD / pojistka ch5.
 *   lvfix_ext = ucinne hradlo (lvfix_on = FIRE 1x3, crop_rec 1x1 ⇒ Centre = nativni x5, lvplay): pripojeni hned, ale NE za REC (sada klipu
 *               se uprostred nemeni); odpojeni az kdyz LV stoji (Canon MENU / PLAY / zmena rezimu) ⇒ dalsi start LV = jako „1x3 LV fix“ OFF → ON. */
static volatile uint32_t ho_conn = 0, ho_code = 0, ho_hout = 0, ho_rca = 0, ho_ev = 0, ho_ext = 0, ho_lad = 0, ho_bars = 0;   /* ho_lad/ho_bars: tiky LAD a mazani pruhu potlacene (HD1) */
volatile uint32_t lvfix_ext = 0;   /* H1: export (crop_rec, lvplay); bit 0 HDMI, 1 AV, 2 ML ext_monitor_hdmi; HP1: 3 cesta EEKO/Evf, 4 HPD HDMI, 5 HPD AV */
/* ═══ HP1 (04.11.2026, TEST_V10 D: 1. start s HDMI vubec = ZAMRZ v 1x1 3.3K; memory research_2026_11_04_hdmi_ochrana) — VYSTUP OVERENY Z RADKU te2 ═══
 * [M 197 startu] PROP_HDMI_CHANGE modul pri startu NEDOSTANE (udalosti 0 — Canon pocatecni hodnotu pozdejsi registraci neposle) a jadro ext_monitor_hdmi
 * pri zrcadleni nuluje ⇒ s HDMI zapnutym uz pri startu mohlo byt lvfix_ext 0 a crop_rec vstoupil do x5 se sadou X5T1 (te2 i HDMI radky).
 * Nezavisla noha: radek te2, ktery EEKO prave pouziva (stav 0x01E8053C +0x10/+0x14 = mi1/mi2, necache; LCD [M] x1 1/4, x5 5/0, x10 6/0;
 * [R] VramType ⇒ mi2: HDMI 1080 x1 0, HDMI info 1, 480p/AV 2/3). hp_ext: x1 s mi2 != 4 nebo lupa s mi2 1..3 (lupa s 0 = LCD i HDMI 1080 ⇒ beze zmeny).
 * hp_lcd: overeno x1 (1,4). Zmena az po 2 shodnych ctenich (100 ms; zadny roztrzeny par pri x1 ⇄ x5). Prop udalost vystupu ⇒ znovu overit.
 * Dalsi nohy (R1 ROM, research_2026_11_04_hdmi_ochrana/R1_ROM_VYSTUP.md): HPD = uloziste master property Canonu [R FF0CB824..888 registrace
 * 0x80030018 → 0x23E6C, 0x8003002C → 0x23E74; uloha HPD od 70 ms po zapnuti, GPIO 1×/50 ms] ⇒ fyzicke HDMI / AV i PRED startem LV a i pri zrcadleni
 * (bit 4/5, jen hodnota presne 1); OutputType cesty Evf PathDriveMode+0x28 = 0x5643C [R ff180fbc; M 5111× 0 na LCD] (bit 3, jen kdyz +0x10 je
 * 0x10000/0x50000/0xA0000). Overeni LCD na PDM nezavisi (jen externi noha). gmt+0x120 (pozadavek GUI) jen do logu. */
static volatile uint32_t hp_ext = 0, hp_lcd = 0, hp_hw = 0, hp_mi = 0xFFFFFFFFu, hp_cand = 0xFFFFFFFFu, hp_n = 0, hp_logq = 0, hp_bad = 0;
#define HP_HPD_HDMI 0x23E74u   /* master PROP_HDMI_CHANGE (1 = pripojeno) */
#define HP_HPD_AV   0x23E6Cu   /* master PROP_USBRCA_MONITOR */
#define HP_PDM_ZOOM 0x56424u   /* PathDriveMode+0x10 */
#define HP_PDM_OUT  0x5643Cu   /* PathDriveMode+0x28 = OutputType cesty (0 LCD, 1/2 AV, 3/4 HDMI 1080, 7/8 480p/576p) */
static inline uint32_t hp_phys(void) { return (MEM(HP_HPD_HDMI) == 1u ? 0x10u : 0u) | (MEM(HP_HPD_AV) == 1u ? 0x20u : 0u); }
static inline uint32_t hp_pdm(void) { const uint32_t z = MEM(HP_PDM_ZOOM), o = MEM(HP_PDM_OUT); return ((z == 0x10000u || z == 0x50000u || z == 0xA0000u) && o <= 9u) ? o : 0xFFu; }
int lvfix_out_lcd(void);   /* HP1 export (definice u hp_tick) */
/* ═══ H2 (02.11.2026, memory research_2026_11_02_hdmi2/SYNTEZA.md) — Crop mood → „HDMI preview“: Native (H1, vychozi) / Same as LCD (TEST) ════════
 * [R] VRAM_SetVramPathParam FF343F98: EEKO cmd2 dostava VZDY TFT = 1 i HDMI = 1; HDMI obraz = vetev PLATNO (+0x1C, FUN_01e1744c, zdroj st+0x64) radku
 * te2 (mi1, mi2), mi2 z VramType: 0/9 → 4 (TFT), 3 → 0 (1620×1080 @150,0), 4 → 1 (1320×880 @300,48), 1/7 → 2 (656×388 @32,24), 2/8 → 3 (656×466 @32,36).
 * Same as LCD (TEST): 1x3 FIRE na HDMI nevypina (lvfix_ext13 bez HDMI bitu); pri priprave FIRE (ctl_apply) se radky (1,0..3) pripravi STEJNE jako LCD (1,4)
 * + pomery platna (h2_canvas, [E] emu_hdmi2.py: 0 assertu, platno uvnitr nativniho obdelniku). Umisteni (+0xD8..+0xE0) a smer H (+0x4C ≥ +0x48) zustavaji
 * nativni — cte je EEKO KAZDY snimek (FUN_01e1827e / FUN_01e1866a) ⇒ zapis za behu by se netrefil do initu. 1x1 (x5) a AV zustavaji H1, zrcadleni 1.2.3 = (1,4). */
extern int __attribute__((weak)) crop_mood_hdmi2(void);   /* crop_rec Crop mood → HDMI preview: 0 Native (H1), 1 Same as LCD, 2 Fill width (HV4) */
static volatile uint32_t h2_on = 0;          /* volba zachycena v h2_tick (jen kdyz neni nic pripraveno: te2p_n 0) */
static volatile uint32_t te2p_n, h2_n;       /* definice nize (priprava te2 / HDMI radky H2) */
static volatile uint32_t h2_bad = 0;         /* priprava nenasla vsechny 4 HDMI radky (klic) ⇒ do zmeny volby H1 (bez smycky priprava ⇄ navrat) */
static volatile uint32_t lvfix_ext13 = 0;    /* hradlo FIRE 1x3: = lvfix_ext; s H2 bez HDMI bitu (0, 2) */
volatile uint32_t lvfix_h2 = 0;              /* H2: export crop_rec (hlaska): 1 = HDMI s FIRE 1x3 (Same as LCD) */
static void ho_upd(void)   /* z prop handleru (jen RAM) a z rl_task 10×/s */
{
    const uint32_t e = (ho_conn ? 1u : 0u) | (ho_rca ? 2u : 0u) | (ext_monitor_hdmi ? 4u : 0u) | (hp_ext ? 8u : 0u) | hp_hw;
    ho_ext = e;
    if (RECORDING) return;
    if (e) lvfix_ext = e;
    else if (lvfix_ext && (!lv || LV_PAUSED)) lvfix_ext = 0;
    lvfix_ext13 = (h2_on && !h2_bad && (!te2p_n || h2_n == 4u)) ? (lvfix_ext & ((lvfix_ext & 0x15u) ? 0x22u : 0x2Au)) : lvfix_ext;   /* H2: HDMI FIRE nevypina (AV ano), ale jen kdyz je
                    * FIRE pripraveny i se VSEMI 4 HDMI radky (jinak (1,j) nativ + patch orezu EEKO ⇒ LCD vetev 0×0 [E] ⇒ radeji H1 pasivne);
                    * HP1: HDMI jiste (bity 0/2/4) ⇒ zustava jen AV (1/5); jen cesta (bit 3) bez HDMI (muze byt AV) ⇒ H1 */
    lvfix_h2 = (h2_on && (lvfix_ext & 0x15u) && !(lvfix_ext & 0x22u)) ? 1u : 0u;
}
#define lvfix_on (lvfix_cfg && !lvfix_ext13 && lvfix_tgt13())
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
 * Vse runtime: x5a1_on = 0 mimo krok testeru ⇒ mimo test se nic nemeni. LVM_X5 = 3 v lvfix_api.h (PLAY1: lvplay ho pouziva pro 1x1 klipy). */
static volatile uint32_t __attribute__((used, section(".data"))) x5a1_on = 0;      /* hradlo: krok testeru s HW cestou z RAM v x5 */
static const uint32_t x5a1_rtop = 60;   /* DC2: radek RAW pro radek 0 okna (sudy = faze jako okno y1 554) */
static volatile uint32_t x5a1_wt = 2048u;   /* FX160: cilova sirka kroku a1 (2048 / 1632) */
static volatile uint32_t x5a1_xb = 0, x5a1_rows = 0, x5a1_step = 1, x5a1_stop = 0, x5a1_stops = 0, x5a1_rd_ok = 0, x5a1_rd_bad = 0, x5a1_src = 0, x5a1_span = 0;
static volatile int32_t x5a1_r0 = 0;
/* OG2 (29.10.2026, dev/og2 — memory research_2026_10_29_open_gate/OG2_PLAN_NAHLED_ZA_REC.md): nahled open gate / anam. fullres z RAM (automat v lvfix_og.inc).
 * og2_en = paka (Debug → „Open gate preview (test)“), vychozi 0 (OG3: 0 = Auto podle Crop mood, viz og2_req). og2_r0 = radek RAW pro radek 0 vstupu IN-A (nativ aktivni r. 28 ↔ RAW 61 = 3·28 − 23;
 * CFA2 (17.11. [M ABAB FX653]: s r0 −24 („sude = parita“) ruzovy nadech pres cely obraz = svisla faze Bayer o 1 radek vedle — R/B pozice nesly G, po WB R ×1,9 purpur;
 * o 1 radek niz barvy prirozene ⇒ −23; Centre r. 1323 ze stejneho duvodu; HLAVNI_POZNATEK_OG2_ruzova_faze_Bayer_2026_11_17),
 * og2_c0 = bajtovy posun zacatku radku jen open gate (−296 px = −37 dlazdic po 14 B: nativ sl. 146 ↔ RAW 138). Mimo sezeni (og2_on 0) se nic nemeni. */
static volatile int __attribute__((used, section(".data"))) og2_en = 0;
static const int32_t og2_r0 = -23;   /* CFA2 */
static const int32_t og2_c0 = -518;
static volatile uint32_t og2_on = 0, og2_k = 0, og2_pitch = 0, og2_rdok = 0, og2_rdbad = 0, og2_kreq = 0;   /* og2_k: 1 = open gate (dlazdice 8 z 24 px), 2 = anam. fullres (plne radky, krok 3) */
/* OG3 (02.11.2026, memory research_2026_11_02_og3/SYNTEZA.md): pozadavek nahledu OG2 = paka og2_en (Debug: 1 Full, 2 Centre, 3 OFF = vynutit vypnuto), jinak (0 Auto)
 * volba Crop mood 5.8K / 5.7K 1.53 (crop_rec crop_mood_og(1): 1 Full, 2 Centre, 0 = Crop mood nahled nechce — vc. starych Presets 12/13 ⇒ chovani FX472).
 * og2_pv = pozadavek ZACHYCENY pri startu sezeni (og2_begin) — RD hak ho cte kazdy snimek, volba z menu plati od dalsiho sezeni (menu sezeni zastavi).
 * FX679: za REC 5.8K 7.4 og2_rec_prep prepne og2_pv na Centre (og2_pvs = puvodni, zpet po klipu) — Full RD se do terminu komprese nevejde. */
extern int crop_mood_og(int cfg) __attribute__((weak));
static volatile uint32_t og2_pv = 0;
/* FX679 (memory research_2026_11_17_74fps/SYNTEZA.md §7) [M FX676 OGT1]: po pozdnim slurpu (7.4 s HEAD3 0xF92) ML prezbrojuje ZIVY ch4 kazdy vsync ⇒ ch4 stoji
 * zbrojeny na zacatku bufferu bez dat (pri slurpu i ve STOP 0 radku, chybi 3930) — pres zmenu fps, vypnuty nahled i restart LV, az do vypnuti fotaku
 * (= FX58/FX59 typ B v 1x3). og2_slw = 5.8K / 5.7K 1.53 (og2_mode, rl_task) ⇒ FX59 cisty re-arm (abort ziveho ch4 pred slurpem ML) i tady, i za REC
 * (v OG zadna jina cesta ch4 neabortuje; snimek se zivym ch4 pri slurpu je uz vadny, abort zachrani dalsi). og2_slwab = takovych abortu (BOOTFIX OG2 STOP). */
static volatile uint32_t og2_slw = 0, og2_slwab = 0;
static inline uint32_t og2_req(void) { return og2_en == 3 ? 0u : og2_en ? (uint32_t)og2_en : (&crop_mood_og ? (uint32_t)crop_mood_og(1) : 0u); }
static void og2_tick(uint32_t now);
static void og2_rec_prep(uint32_t ev);
/* OG5 (17.11.2026, memory research_2026_11_17_og_rec_play/A_REC_SYNTEZA.md §B2.2–B2.3): nahled OG2 i ZA REC — jen 5.8K open gate (og2_k 1), perioda >= OG5_PMIN (5 / 6 fps).
 * Sezeni bezi pres REC (og2_rec = klip v tomto rezimu). Uklid FX668 (pravidlo 11): paka og2_rk (FX665 Debug „OG2 in REC“) ⇒ konstanta ON — user FX667 [M]: 5 i 6 fps
 * i za REC „moc pekne“, LVR 5 fps STOPu 131 / rezervaci 131 / RD konec 130 / komprese 128, chyb 0; vetev 0 (zastavit v PREPARING i v 5.8K 5 / 6 fps) pryc.
 * RD a komprese TTL sdileji read conn 1 ⇒ SERIOVE (vzor R5 x5): nativni STOP list (og2_nstop) = rezervace r4b_pend + termin og2_dl (HP casovac og2_dltick),
 * komprese (lvfix_ttl_wait → og2_ttl_wait) ceka na konec RD nejdele do STOP + og2_dl = perioda − T_c − rezerva ⇒ TTL skonci pred dalsim STOP; RD az v e11 a jen kdyz
 * TTL nebezi (og2_cpend); e2_rd_done hned stop 08060/37270 (R5 FX240); RD zdroj = cil posledniho slurpu ML pred STOP (og2_done = dopsany buffer double-bufferu
 * mlv_lite, tentyz komprimuje TTL). H_LATCH [M FX234–241 7/7: zapis C0F37/C0F08 za behu TTL ⇒ komprese visi]: bezi-li TTL, latch / rollback / konec sezeni nic do C0F37/C0F08.
 * og2_rc = citace klipu (PREPARING..dalsi PREPARING) pro LVR kitu: viz OG5_* indexy v lvfix_og.inc. */
static volatile uint32_t og2_rec = 0, og2_skipn = 0, og2_rdrun = 0, og2_cpend = 0, og2_fpend = 0, og2_slr = 0, og2_sln = 0, og2_sln0 = 0, og2_done = 0;
static volatile uint32_t og2_tst = 0, og2_per = 0, og2_dl = 0, og2_dlgen = 0, og2_ttid = 0;
enum { OG5_ACT = 0, OG5_STOPS, OG5_RES, OG5_SKTTL, OG5_SKWAIT, OG5_RDS, OG5_RDD, OG5_RDSUM, OG5_RDMAX, OG5_WN, OG5_WSUM, OG5_WMAX, OG5_GRD, OG5_GDL,
       OG5_ABORT, OG5_RBSKIP, OG5_LSKIP, OG5_E11SK, OG5_TRMIN, OG5_TRN, OG5_TEAR, OG5_SRC, OG5_DL, OG5_FPEND, OG5_KDEF, OG5_HPBAD, OG5_PER, OG5_TCMAX, OG5_NW, OG5_WHY, OG5_C4STOP, OG5_C4SES, OG5_N };   /* og2_rc[] — popis u og2_rclip (lvfix_og.inc) */
static volatile uint32_t og2_rc[OG5_N];
static int og2_ttl_wait(void);
static int og2_boot_hold(void);   /* FX673: uvodni obrazovka drzi, dokud nahled z RAM (5.8K) nema obraz (lvfix_og.inc) */
static int og2_kryt(void);   /* KRYT2 (FX668): 0 = nahled z RAM nebude, 1 = bude a 1. snimek jeste ne, 2 = 1. snimek OG2 hotov / FAULT (lvfix_og.inc) */
/* OGT1 (FX672 recon, memory research_2026_11_17_74fps/SYNTEZA.md): pasivni osa snimku 5.8K (lvfix_og.inc) — FX679 jen s debug kitem (overeni 7.4 HEAD3 a 7.4 za REC). */
static volatile uint32_t ogt_on = 0;   /* OGT1: zaznam bezi (debug kit + 5.8K LV ds 1), nastavuje rl_task (ogt_tick) */
static void ogt_stop(void);
static void ogt_slurp(uint32_t dst);
static void ogt_rd(uint32_t end);
static void ogt_regcbr(void);
static void ogt_tick(uint32_t now);
static void og2_nstop(void);
static void og2_rddone(void);
/* PLAY1 (FX271, research_2026_10_19_prehravac_1x1): prehravac 1x1 klipu v bezicim a1 (sada Full/Full REC/2K). pa_x5 = zdroj RD a1 je ps.show (slot = replika RAW
 * bufferu, obraz klipu na cropPos) misto ziveho RAW; vse ostatni (okno, O4, kopie, pyramida, LCD) beze zmeny. pa_en (.data) 0 = vypnuto (x5_geo 0 ⇒ chovani FX270). */
static const uint32_t pa_en = 1;
static volatile uint32_t pa_keep = 0;   /* PLAY1: prehravac si drzi a1 (start sezeni, zdroj jeste zivy) — ps.on neni duvod 32 */
static volatile uint32_t pa_set = 0, pa_rawrel = 0; static uint32_t pa_g[5];   /* PLAY1: geometrie a1 pri rezervaci (RAW pak VYP ⇒ raw_info.buffer 0); pozadavek RAW automatu uvolnen prehravacem */
static volatile uint32_t pa_x5 = 0, pa_n = 0, pa_t0 = 0, pa_off_t = 0, pa_off_n = 0, pa_s[6];
static volatile uint32_t dec_x5 = 0, dec_x5n[3];   /* PLAY1: dekod v x5 — podvrzeni STOP x5 / START x5 (RAM) bez PACK32, seznamu se C0F08090 videno */
/* FX273 (FX272 [M] 20.10.: za prehravani 1x1 kopie R zamek max 49,9 ms, zavod pravy 157, LCD bez cerstve kopie 138 ⇒ prava pulka trhala): dekoder psal WR 0x21 = tentyz
 * kanal jako kopie R (R5_WCH) ⇒ v PLAY1 WR 0x06 (volny dle edmac-memcpy.c 5D3: write 0x06 0x11 0x21; 0x11 = ML memcpy). Paka pa_wr6 pryc v UK24 (vzdy 0x21 jako FX272).
 * ❌ FX273 [M] 20.10.: s WR 0x06 klip „sekal“ a prehravani po ~9 s zamrzlo (P00SUM jen hlavicka, posledni FX190: RD ze slotu stoji 39 ms) ⇒ pa_wr6 0.
 * FX274: misto toho KOPIE R za prehravani 1x1 pres ML memcpy 0x19 → 0x11 (puvodni cesta mimo REC pred FX232; za prehravani RAW VYP, TTL nebezi, galerie v 1x1 neni)
 * ⇒ s dekoderem (WR 0x21 + RD 0x2B) uz zadny spolecny prostredek. Paka pa_cpml (.data) 0 = vlastni kanaly 0x1D/0x21 jako FX272. */
static volatile uint32_t pa_wr6n[2];   /* FX273: dekodu s WR 0x06 (od UK24 vzdy 0) / s 0x21 */
static const uint32_t pa_cpml = 1;
static volatile uint32_t pa_cpmln = 0;   /* FX274: kopii R pres ML memcpy za prehravani */
static uint32_t hg_x5_yb(uint32_t yb) { (void)yb; return x5a1_rows ? x5a1_rows - 1u : 0u; }
static const struct hw_geo hg_x5 = { LVM_X5, hg_nat_pad, hg_x5_yb };
static const struct hw_geo * volatile hg = &hg_13;
#define hw_nat (hg->kind == LVM_NAT)
#define PL_HW_ON (lvfix_on || hw_nat || x5a1_on)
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
#define IS13V(v)  (lm_is(&lm_1x3_24, (uint32_t)(v)) || lm_is(&lm_1x3_25, (uint32_t)(v)))   /* 25x: zivy readout = nektery rezim 1x3 FIRE (24p / 25x) */
#include <patch.h>
#include <notify_box.h>
#include <beep.h>
#include <lens.h>
#include <edmac.h>                     /* B1406: edmac_get_info() parsuje deskriptor */
static volatile int lvfix_blocked = 0;   /* 1 = nacten cam_dump ⇒ lvfix neaktivni */

/* ═══ DBG (08.10.) — LADICI PREPINACE (user: debug menu za modulem, release/debug). Hodnoty nastavuje JEN modul lvdbg
 * (menu Debug → „1x3 debug“ je cele v lvdbg; hodnoty pres tabulku stavu lvfix_dst). Bez lvdbg = RELEASE: vse 0 ⇒ zadne logy/vypisy na kartu, hlidace ani OSD. */
#include "lvfix_diag.h"   /* UK1: diag API (kit: lvdbg slot 0, lvtest slot 1) */
/* UK1/UK8 diag API (lvfix_diag.h): klienti kitu a predpocitane tapy (1 load + vetev; bez kitu 0 ⇒ v prod nic). */
static const struct lvfix_diag_hooks *volatile dh[LVFIX_DIAG_NSLOT];
static void (*volatile dh_engio)(const uint32_t *regs) = 0, (*volatile dh_edo)(const uint32_t *regs) = 0, (*volatile dh_rov)(const uint32_t *regs) = 0;
static void (*volatile dh_ev)(int ev, uint32_t now) = 0;                            /* UK8: udalosti logu (LVR / R0 / O4) z rl_task a a1 */
static void (*volatile dh_stop)(uint32_t fl, uint32_t r, uint32_t w) = 0;           /* UK8: STOP list (sw_stop_wait) — LVR po snimcich */
static void (*volatile dh_win)(void) = 0, (*volatile dh_start)(uint32_t t_us) = 0;  /* UK8: okno STOP→START (MOD61) a START list (MOD60) */
static void (*volatile dh_ev2)(uint32_t code, uint32_t arg) = 0;                    /* FL2 (v3): udalost s argumentem z haku i uloh (HZ1) */
static void (*volatile dh_log)(int kind, uint32_t a0, uint32_t a1, uint32_t a2) = 0;   /* FL2 (v3): radek logu z produktove funkce (formatuje kit) */
#define DIAG_EV(e, t)       do { void (*const t_)(int, uint32_t) = dh_ev; if (t_) t_((e), (t)); } while (0)
#define DIAG_STOP(f, r, w)  do { void (*const t_)(uint32_t, uint32_t, uint32_t) = dh_stop; if (t_) t_((f), (r), (w)); } while (0)
#define DIAG_WIN()          do { void (*const t_)(void) = dh_win; if (t_) t_(); } while (0)
#define DIAG_START(t)       do { void (*const t_)(uint32_t) = dh_start; if (t_) t_(t); } while (0)
#define DIAG_EV2(c, a)      do { void (*const t_)(uint32_t, uint32_t) = dh_ev2; if (t_) t_((c), (a)); } while (0)
#define DIAG_LOG(k, a, b, c) do { void (*const t_)(int, uint32_t, uint32_t, uint32_t) = dh_log; if (t_) t_((k), (a), (b), (c)); } while (0)
enum { DBG_LOG, DBG_LCDDUMP, DBG_SHREK, DBG_LAT, DBG_TASKS, DBG_FIRE, DBG_SMOOTH, DBG_FREEZE, DBG_M0, DBG_RECLOG, DBG_OSD, DBG_N };   /* UK4d: DBG_CARDGRD pryc (hlidac karty FX49 smazan) */
static int dbg_v[DBG_N];
#define DBG(i) (dbg_v[(i)])
/* CL1 (11.10.2026): ciste MERICI bloky (ROM hacky FX65/FX66 HeadError/DeadLine, cteni FX36–FX44/LAT v okne STOP, FX69/FX72, TASKS) byly pod
 * LVFIX_DIAG 0 (neprekladane); UK4 (11.11.) je ze zdroje odstranil — obnova z vetve archiv/diag-2026-11-11 (memory research_2026_11_11_uklid/ARCHIV_SEZNAM.md). */

/* CL2 (05.10.) — POJISTKA ZAPISU NA KARTU pro cely lvfix. PL67 (04.10.): nas FIO zapis soubezne s mlv_lite (CF+SD) ⇒ „busy“,
 * REC nejde zastavit ani vypnout ⇒ baterka. CL1 brana: v 1x3 2/3 starty REC presne takhle; uvodni obrazovka (bs) pri strop 15 s
 * zapisovala BOOTFIX i za REC (bs_regs_log/be_dump bez hradla). Misto hradla v kazde funkci: kazde vytvoreni souboru lvfix jde
 * pres fio_ok() — za REC a 6 s po stisku klavesy zaznamu (PREPARING, mlv_lite zaklada soubory) se NEzapise nic, jen se pocita. */
static volatile uint32_t hm_kt = 0;           /* cas posledniho stisku klavesy zaznamu (LV/REC), viz hm_key() */
static volatile uint32_t r0_hold = 0;         /* R0 (REC 1x1): od PREPARING mlv_lite do STOPPED — a1 dole, lvfix nic nezapisuje (viz r0_rec_cbr) */
static volatile int r0_en = 1;                /* R0 paka: 0 = REC v 1x1 blokovany jako FX213 */
static volatile uint32_t r0_cbr = 0;          /* R0: callback PREPARING/STOPPED registrovan */
extern WEAK_FUNC(ret_0) int mlvl_rec_cf(void);
extern WEAK_FUNC(ret_0) int crop_rec_ycut(void);   /* FX265: crop_rec — o kolik r. je cteni kratsi DOLE (0 = plne cteni) */
extern volatile int __attribute__((weak)) crop_x5_h169;   /* HALF1: crop_rec — Half 1637 ve 3.3K 16:9 (OB50), aplikovano pri initu LV */
extern volatile int __attribute__((weak)) crop_x0_top_ap;   /* X0F2: crop_rec OB posun X0 Full (aplikovano) */
#define CROP_X0_TOP   50   /* = crop_rec CROP_X0_TOP: OB posun X0 UHD / 3K (UK17 konstanta, driv paka crop_x0_top) — jen log (ob_tick, kit KONFIG X0F1) */
#define CROP_X0_TOP4K 58   /* = crop_rec CROP_X0_TOP4K: OB posun X0 4K 2.71 (X0F5; driv paka crop_x0_top4k) — jen log (ob_tick, kit KONFIG X0F5) */
extern volatile int __attribute__((weak)) crop_33k_top, crop_33k_top_ap, crop_k9;   /* FX302 R4: crop_rec posun zacatku zachytavani 3.3K 16:9 (paka / aplikovano) */
extern volatile int __attribute__((weak)) crop_33k_h1, crop_h1_cur, crop_h1_set, crop_h1_back, crop_h1_skip;   /* FX319 H1: HEAD1 (VD) = posun OB (paka, aktualni, zapisu, navratu, vynechano po vypinaci) */
extern volatile uint32_t __attribute__((weak)) mlvl_ttl[4];      /* FX234: mlv_lite TTL bezi / start / konec / pocet */
extern volatile uint32_t __attribute__((weak)) mlvl_cpk[7];      /* FX633 K-B: mlv_lite FS5 citace (readback hooku bez navratu za klip) */
extern volatile uint32_t __attribute__((weak)) lossless_seg[8], lossless_seg_on, mlvl_wbusy[2];   /* RB1: kroky komprese (lossless.c), zapis na kartu bezi (mlv_lite) */
extern volatile uint32_t __attribute__((weak)) mlvl_cpb[6], lossless_cbr_t;   /* FX321: priorita compress_task (zvyseni/navraty/chyby/ret/run_prio), SW − HW konec komprese, HW konec (CBR) */
     /* FX308: prisunuti slotu CAPTURING (paka, pocet) */
extern volatile uint32_t __attribute__((weak)) mlvl_tc[16];       /* R0: mlv_lite T_c (cas lossless komprese) — popis u mlvl_tc_note */
extern volatile uint32_t __attribute__((weak)) mlvl_og1[7];      /* OG1 (29.10.): mlv_lite uvolnil SRM pro RAW open gate / anam. fullres — popis u deklarace v mlv_lite */
extern volatile uint32_t __attribute__((weak)) mlvl_mem[11];      /* MEM1: mlv_lite pamet (realokace, uvolneni, obnova, REC bez bufferu) — popis u deklarace v mlv_lite */
extern volatile uint32_t __attribute__((weak)) mlvl_bits[5];      /* FX348 BIT1: bitova hloubka klipu (kontejner, efektivni, analog, white, format) — popis u deklarace v mlv_lite */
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
 * nize. UK4d: FIOGRD/VYPHANG/SHUTSEQ (zapis v okne vypinani) smazany. */
static FILE *fio_create(const char *p)        { return (DBG(DBG_LOG) && fio_ok()) ? FIO_CreateFile(p) : 0; }
static FILE *fio_append(const char *p)        { return (DBG(DBG_LOG) && fio_ok()) ? FIO_CreateFileOrAppend(p) : 0; }
#define FIO_CreateFile(p)         fio_create(p)
#define FIO_CreateFileOrAppend(p) fio_append(p)
/* U3: mazani / prejmenovani / mkdir stejnou branou (bez DBG — ML/DATA a SERIE nejsou log) */
static int fio_remove(const char *p)                { return fio_ok() ? FIO_RemoveFile(p) : -1; }
static int fio_mkdir(const char *p)                 { return fio_ok() ? FIO_CreateDirectory(p) : -1; }
static int __attribute__((unused)) fio_rename(const char *a, const char *b) { return fio_ok() ? FIO_RenameFile(a, b) : -1; }   /* UK4c: dnes bez volajiciho — brana zustava (pravidlo 2) */
#define FIO_RemoveFile(p)         fio_remove(p)
#define FIO_RenameFile(a, b)      fio_rename(a, b)
#define FIO_CreateDirectory(p)    fio_mkdir(p)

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
#define DSQ_NUM        (LM->dsq_num)  /* 16; B1520: desqueeze LCD (bylo 16/39 = 464 r.) */
#define DSQ_DEN        (LM->dsq_den)  /* 64; B1524: 16/32 (0,5 — bezpecne pasmo; 16/39 OK, 16/64+16/63 = stall) */
#define DSQ_DECIM      (LM->dsq_decim) /* 1; B1524: te2 +0x34 V decimace: 1 = /2 (nativ), 3 = /4 (B1474 /4·32/39 = 480 r. zil) */
#define SSLT_SH_V      lm_sslt(LM)    /* = ceil32(DEV_V+6) = 2272 = 71*32 (L4 142) */
static uint32_t __attribute__((aligned(32))) sslt_sh[0x120 / 4];
static volatile uint32_t sslt_sh_n = 0;
#define SSL_N 8
static uint32_t ssl_t[SSL_N], ssl_68[SSL_N], ssl_ds[SSL_N], ssl_src[SSL_N], ssl_w[SSL_N][24];
static volatile uint32_t ssl_n = 0;

extern int __attribute__((weak)) crop_preset_index;   /* orig crop_rec: 1 = 1x3 */
extern int crop_mood_hflat(void) __attribute__((weak));   /* HFLAT1: crop_rec — 1 = Hivshd H tabulky za REC 10/12 b nahradit plochou (jen nahled) */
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
extern volatile int __attribute__((weak)) mlvl_rx, mlvl_ry, mlvl_sx, mlvl_sy;   /* FX193: mlv_lite res_x/res_y/skip_x/skip_y (pasivni export) — kontrola ramovani v logu */
static volatile uint32_t x5t_w = 0;   /* sirka, pro kterou jsou te2 radky prepsane */
volatile uint32_t lvfix_te2w = 0;     /* FX178: zrcadlo x5t_w pro crop_rec (prechod do nativniho 5× ceka na te2 nativ) */
/* FX193 PRESNE NAHLEDY (user 16.10. odpoledne: „oprav nahledy at jsou presne k zobrazeni“; feedback_nahled_rameckem_odpovida_zaznamu): LCD orez te2 na PRESNY obdelnik
 * zaznamu mlv_lite (33K x5: sloupce 152 + (3264 − w)/2, radky 60 + (1836 − h)/2, focus box delta 0 = „centered zoom mode“ shoot.c). Orez +0x20 x0 / +0x24 y0 / +0x28 w / +0x2C h
 * = nativni orezovy blok LCD cesty x5 (C0F11930 = y0<<16|x0, C0F11934 = y1<<16|x1 [E]), H decim + frakce na 720 px, V frakce stejnym meritkem na RAW radek ⇒ 2.39/2.35 letterbox
 * (pruhy x5_bars_fill), 3K/2.8K/2.5K jen sirka zaznamu. Klic = sada × sirka × vyska zaznamu (crop_rec crop_x5_rec_req = w<<16 | h; 0 = beze zmeny = FX192).
 * Tabulka /ml_5d/analysis_presne_nahledy/gen_presne.py: 25 radku (+ 12 radku 1637 z /ml_5d/analysis_half_pomer/emu_half_pomer.py, HALF5), emulace LCD retezce 0 assertu, vystup 720, vyska = out. SSLT/pyramida/develop/RD BEZE ZMENY. */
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
    { 1635u, 2560u, 1090u,  172u,  122u, 1280u,  364u, 0u,   9u,  16u, 0u,  27u,  32u, 307u },   /* 2.5K 2.35: RAW 504..3063 × 432..1523, zaznam 504..3063 × 432..1521 [E 0 assertu, 720×307] */
    { 1639u, 2560u, 1090u,  362u,  122u, 2560u,  364u, 1u,   9u,  16u, 0u,  27u,  32u, 307u },   /* 2.5K 2.35: RAW 504..3063 × 432..1523, zaznam 504..3063 × 432..1521 [E 0 assertu, 720×307] */
    /* HALF5b (user 07.11. po FX539: „nechci umele delat letterbox“): Half = POCTIVY vyrez stredu — 1984 RAW sl. (HALF3 x0 24, ÷2·45/62 = 720; sirku omezuje develop ~2048 px,
     * DEAD END 30) × cely vyrez 1152 RAW r. (DEV 0..383 = RAW 402..1553), ctvercovy pixel V 135/124 [M FX539: registry = predikce, bez zamrzu] ⇒ 720×418.
     * Orez jen kde zaznam skutecne konci uvnitr vyrezu (2.5K 2.39 / 2.35: 1072 / 1090 r. < 1152) ⇒ 720×387 / 720×394. HALF5 (FX539) orezaval i zaznamenane radky
     * (3.3K 2.39 zaznam 294..1659, Half ukazoval jen 561..1394) = umely letterbox ❌. /ml_5d/analysis_half_pomer/emu_half_pravy.py: 0 assertu, 720, out = floor(ch·135/124). */
    { 1637u, 3264u, 1836u,   24u,    0u, 1984u,  384u, 1u,  45u,  62u, 0u, 135u, 124u, 418u },   /* HALF5b 3.3K 16:9: cely vyrez Half RAW 790..2773 x 402..1553 (zaznam vetsi) [E emu_half_pravy 0 assertu, 720x418] */
    { 1637u, 3264u, 1366u,   24u,    0u, 1984u,  384u, 1u,  45u,  62u, 0u, 135u, 124u, 418u },   /* HALF5b 3.3K 2.39: cely vyrez Half RAW 790..2773 x 402..1553 (zaznam vetsi) [E emu_half_pravy 0 assertu, 720x418] */
    { 1637u, 3264u, 1388u,   24u,    0u, 1984u,  384u, 1u,  45u,  62u, 0u, 135u, 124u, 418u },   /* HALF5b 3.3K 2.35: cely vyrez Half RAW 790..2773 x 402..1553 (zaznam vetsi) [E emu_half_pravy 0 assertu, 720x418] */
    { 1637u, 3072u, 1728u,   24u,    0u, 1984u,  384u, 1u,  45u,  62u, 0u, 135u, 124u, 418u },   /* HALF5b 3K 16:9: cely vyrez Half RAW 790..2773 x 402..1553 (zaznam vetsi) [E emu_half_pravy 0 assertu, 720x418] */
    { 1637u, 3072u, 1286u,   24u,    0u, 1984u,  384u, 1u,  45u,  62u, 0u, 135u, 124u, 418u },   /* HALF5b 3K 2.39: cely vyrez Half RAW 790..2773 x 402..1553 (zaznam vetsi) [E emu_half_pravy 0 assertu, 720x418] */
    { 1637u, 3072u, 1308u,   24u,    0u, 1984u,  384u, 1u,  45u,  62u, 0u, 135u, 124u, 418u },   /* HALF5b 3K 2.35: cely vyrez Half RAW 790..2773 x 402..1553 (zaznam vetsi) [E emu_half_pravy 0 assertu, 720x418] */
    { 1637u, 2880u, 1620u,   24u,    0u, 1984u,  384u, 1u,  45u,  62u, 0u, 135u, 124u, 418u },   /* HALF5b 2.8K 16:9: cely vyrez Half RAW 790..2773 x 402..1553 (zaznam vetsi) [E emu_half_pravy 0 assertu, 720x418] */
    { 1637u, 2880u, 1206u,   24u,    0u, 1984u,  384u, 1u,  45u,  62u, 0u, 135u, 124u, 418u },   /* HALF5b 2.8K 2.39: cely vyrez Half RAW 790..2773 x 402..1553 (zaznam vetsi) [E emu_half_pravy 0 assertu, 720x418] */
    { 1637u, 2880u, 1226u,   24u,    0u, 1984u,  384u, 1u,  45u,  62u, 0u, 135u, 124u, 418u },   /* HALF5b 2.8K 2.35: cely vyrez Half RAW 790..2773 x 402..1553 (zaznam vetsi) [E emu_half_pravy 0 assertu, 720x418] */
    { 1637u, 2560u, 1440u,   24u,    0u, 1984u,  384u, 1u,  45u,  62u, 0u, 135u, 124u, 418u },   /* HALF5b 2.5K 16:9: cely vyrez Half RAW 790..2773 x 402..1553 (zaznam vetsi) [E emu_half_pravy 0 assertu, 720x418] */
    { 1637u, 2560u, 1072u,   24u,   14u, 1984u,  356u, 1u,  45u,  62u, 0u, 135u, 124u, 387u },   /* HALF5b 2.5K 2.39: zaznam konci uvnitr vyrezu ⇒ skutecny okraj, RAW 790..2773 x 444..1511 [E emu_half_pravy 0 assertu, 720x387] */
    { 1637u, 2560u, 1090u,   24u,   10u, 1984u,  362u, 1u,  45u,  62u, 0u, 135u, 124u, 394u },   /* HALF5b 2.5K 2.35: zaznam konci uvnitr vyrezu ⇒ skutecny okraj, RAW 790..2773 x 432..1517 [E emu_half_pravy 0 assertu, 720x394] */
    { 1641u, 1920u, 1080u,   58u,   44u, 1920u, 1080u, 1u,   3u,   4u, 1u,   3u,   4u, 405u },   /* 2K 16:9: RAW 824..2743 × 438..1517, zaznam 824..2743 × 438..1517 [E 0 assertu, 720×405] */
    /* CZ1 3.5K (CENTER_Z, sada 1795, DEV 1792×576 ↔ RAW 152 + 2c, 60 + 3r [O r0 −75]; analysis_35k/emu_lcd_35k_crop.py): H ÷2·9/11, V 27/44 = 3·720/3520 (ctvercovy pixel) */
    /* CZ11: crop_rec cte ve 3.5K Fast/Full 1730 r. (crop_cz_cut 60) ⇒ max zaznam 1670 r. ⇒ zaznam 2.39 r. 158..1629, 2.35 r. 146..1643 ⇒ y0 43 → 33, 39 → 29 [E emu 0 assertu, 720×300/305] */
    { 1795u, 3520u, 1472u,   16u,   33u, 1760u,  490u, 1u,   9u,  11u, 0u,  27u,  44u, 300u },   /* 3.5K 2.39: RAW 184..3703 × 159..1628, zaznam 184..3703 × 158..1629 [E 0 assertu, 720×300] */
    { 1795u, 3520u, 1498u,   16u,   29u, 1760u,  498u, 1u,   9u,  11u, 0u,  27u,  44u, 305u },   /* 3.5K 2.35: RAW 184..3703 × 147..1640, zaznam 184..3703 × 146..1643 [E 0 assertu, 720×305] */
    /* CZ3 3.5K Full (sada 1799, LCD 3584 × 576 ↔ RAW 138 + c, 60 + 3r [O]; analysis_35k/emu_lcd_35k_full.py): H ÷4·9/11, V 27/44 */
    { 1799u, 3520u, 1472u,   46u,   33u, 3520u,  490u, 3u,   9u,  11u, 0u,  27u,  44u, 300u },   /* 3.5K 2.39 (CZ11): RAW 184..3703 × 159..1628 [E 0 assertu, 720×300] */
    { 1799u, 3520u, 1498u,   46u,   29u, 3520u,  498u, 3u,   9u,  11u, 0u,  27u,  44u, 305u },   /* 3.5K 2.35 (CZ11): RAW 184..3703 × 147..1640 [E 0 assertu, 720×305] */
    /* FX244 3.5K Full REC (sada 1803 = 1799 krok 5, DEV 3584 × 320 ↔ RAW 138 + c, 60 + 5r; /ml_5d/analysis_35k_k5/emu_lcd_35k_k5.py): H ÷4·9/11, V 1:1 (bez kodu 9 — FX238/239 [M]) */
    { 1803u, 3520u, 1472u,   46u,   19u, 3520u,  296u, 3u,   9u,  11u, 0u,   1u,   1u, 296u },   /* 3.5K 2.39: RAW 184..3703 × 155..1634, zaznam 184..3703 × 158..1629 [E 0 assertu, 720×296, −1,7 %] */
    { 1803u, 3520u, 1498u,   46u,   17u, 3520u,  300u, 3u,   9u,  11u, 0u,   1u,   1u, 300u },   /* 3.5K 2.35: RAW 184..3703 × 145..1644, zaznam 184..3703 × 146..1643 [E 0 assertu, 720×300, −2,0 %] */
    /* FX237 K5 (memory research_2026_10_18_o4_rec/K5_NAVRH.md, /ml_5d/analysis_o4_k5/gen_k5_rc.py): sada 1643 = O4 krok 5 (blok 368 r.), LCD V kod 9 (×2) + frakce [E 0 assertu] */
    /* FX311 K9 (memory research_2026_10_22_169_full_rec/R3_LEHCI_RD.md, research_2026_10_22_lehci_full_rec/K9_FX311.md): sada 1649 = K5 s krokem RD 9 (blok 208 r.), jen 3.3K 16:9 Full;
     * DEV 16:9 potreba 203 r. (RAW 66..1884 pred OB50) ⇒ ch 202 (jako K5 364 z 366, FX262); LCD V varianta 4: frakce zvetseni 9·720/3264 = 135/68 ⇒ 202 → 401 [E analysis_k9/emu_vup_k9.py 0 assertu]. */
    { 1649u, 3264u, 1836u,    0u,    0u, 3264u,  201u, 3u,  15u,  17u, 9u, 135u, 136u, 399u },   /* FX326: ch 202 → 201, out 401 → 399 — 2 r. pod poslednim DEV = obraz (FX244 dole) [E emu_lcd_k9_ch201 0 assertu, 720×399] */
    { 1643u, 3264u, 1836u,    0u,    0u, 3264u,  364u, 3u,  15u,  17u, 9u,  31u,  56u, 405u },   /* K5 3.3K 16:9: RAW 142..3405 × 66..1885, zaznam 152..3415 × 60..1895 [E 0 assertu, 720×405]; FX262: ch 366 → 364 (FX260 [M user] dole 1px cervenosedy radek = posledni radky bloku 368) */
    { 1643u, 3264u, 1366u,    0u,   45u, 3264u,  274u, 3u,  15u,  17u, 9u,  11u,  20u, 301u },   /* K5 3.3K 2.39: RAW 142..3405 × 291..1660, zaznam 152..3415 × 294..1659 [E 0 assertu, 720×301] */
    { 1643u, 3264u, 1388u,    0u,   43u, 3264u,  278u, 3u,  15u,  17u, 9u,  16u,  29u, 306u },   /* K5 3.3K 2.35: RAW 142..3405 × 281..1670, zaznam 152..3415 × 284..1671 [E 0 assertu, 720×306] */
    { 1643u, 3072u, 1728u,  106u,    9u, 3072u,  346u, 3u,  15u,  16u, 9u,  17u,  29u, 405u },   /* K5 3K 16:9: RAW 248..3319 × 111..1840, zaznam 248..3319 × 114..1841 [E 0 assertu, 720×405] */
    { 1643u, 3072u, 1286u,  106u,   53u, 3072u,  258u, 3u,  15u,  16u, 9u,   7u,  12u, 301u },   /* K5 3K 2.39: RAW 248..3319 × 331..1620, zaznam 248..3319 × 334..1619 [E 0 assertu, 720×301] */
    { 1643u, 3072u, 1308u,  106u,   51u, 3072u,  262u, 3u,  15u,  16u, 9u,  17u,  29u, 307u },   /* K5 3K 2.35: RAW 248..3319 × 321..1630, zaznam 248..3319 × 324..1631 [E 0 assertu, 720×307] */
    { 1643u, 2880u, 1620u,  202u,   20u, 2880u,  326u, 2u,   3u,   4u, 9u,  23u,  37u, 405u },   /* K5 2.8K 16:9: RAW 344..3223 × 166..1795, zaznam 344..3223 × 168..1787 [E 0 assertu, 720×405] */
    { 1643u, 2880u, 1206u,  202u,   61u, 2880u,  242u, 2u,   3u,   4u, 9u,   5u,   8u, 302u },   /* K5 2.8K 2.39: RAW 344..3223 × 371..1580, zaznam 344..3223 × 374..1579 [E 0 assertu, 720×302] */
    { 1643u, 2880u, 1226u,  202u,   59u, 2880u,  246u, 2u,   3u,   4u, 9u,   5u,   8u, 307u },   /* K5 2.8K 2.35: RAW 344..3223 × 361..1590, zaznam 344..3223 × 364..1589 [E 0 assertu, 720×307] */
    /* FX262: K5 2.5K — FX260 [M user] nahled zamrzly hned (16:9 i 2.39). Jedine radky, kde H decim ÷3 (kod 2) dostava sirku nedelitelnou 3 (2560/3 = 853,3)
     * a frakce nedava presne 720 (38/45 ⇒ 720,4); vsechny overene radky davaji presne 720 (3,3K 816·15/17, 3K 768·15/16, 2,8K 960·3/4) [O ⇒ hypoteza].
     * ⇒ cw 2556 (= 3 × 852), 852 · 60/71 = 720 presne, x0 364 (stred, nahled o 2 px z kazde strany uzsi nez zaznam). */
    { 1643u, 2560u, 1440u,  364u,   38u, 2556u,  290u, 2u,  60u,  71u, 9u,  44u,  63u, 405u },   /* K5 2.5K 16:9: RAW 504..3063 × 256..1705, zaznam 504..3063 × 258..1697 [E 0 assertu, 720×405] */
    { 1643u, 2560u, 1072u,  364u,   75u, 2556u,  216u, 2u,  60u,  71u, 9u,   7u,  10u, 302u },   /* K5 2.5K 2.39: RAW 504..3063 × 441..1520, zaznam 504..3063 × 442..1513 [E 0 assertu, 720×302] */
    { 1643u, 2560u, 1090u,  364u,   73u, 2556u,  218u, 2u,  60u,  71u, 9u,  12u,  17u, 307u },   /* K5 2.5K 2.35: RAW 504..3063 × 431..1520, zaznam 504..3063 × 432..1521 [E 0 assertu, 720×307] */
    { 1643u, 1920u, 1080u,  682u,   74u, 1920u,  218u, 1u,   3u,   4u, 9u,  27u,  29u, 405u },   /* FX299 K5 2K 16:9 (Preview Full): RAW 824..2743 × 436..1525, zaznam 824..2743 × 438..1517 [E 0 assertu, 720×405; V4 15/8 → 408] (research_2026_10_22_release/R5_2K.md, /ml_5d/analysis_r5_2k) */
    /* 2K32 (29.10.): ch 256 = 1280/5 ⇒ V4 (k5_lcdv 4) 256·15/8 = 480 presne (kryti 258 ⇒ 483 > 480); kod 9 2·256·15/16 = 480 [E analysis_2k32/emu_lcd_2k32.py 0 assertu] */
    { 1643u, 1920u, 1280u,  682u,   54u, 1920u,  256u, 1u,   3u,   4u, 9u,  15u,  16u, 480u },   /* K5 2K 3:2: RAW 824..2743 × 336..1615, zaznam 824..2743 × 338..1617 [E 0 assertu, 720×480] */
    /* C220 3.5K 2.20 (12.11., memory research_2026_11_12_35k_169/IMPL_220.md; na konci tabulky = kit lvdbg se starou hlavickou vidi prvnich 56 radku beze zmeny): zaznam 3520×1600 = r. 60..1659 ve vsech Preview (crop_rec C35_HCEN ⇒ cteni 1803 v cele rodine);
     * RAW nahledu jen do r. 1659 (konec cteni, FX262/FX245 cervenosedy radek) ⇒ 1795/1799 ch 532 (r. 60..1655), 1803 ch 320 (r. 60..1659) [E skripty/emu_lcd_35k_220.py 0 assertu] */
    { 1795u, 3520u, 1600u,   16u,    0u, 1760u,  532u, 1u,   9u,  11u, 0u,  27u,  44u, 326u },   /* 3.5K 2.20 Fast: RAW 184..3703 × 60..1655, zaznam × 60..1659 [E 0 assertu, 720×326, −0,3 %] */
    { 1799u, 3520u, 1600u,   46u,    0u, 3520u,  532u, 3u,   9u,  11u, 0u,  27u,  44u, 326u },   /* 3.5K 2.20 Full (O4): RAW 184..3703 × 60..1655 [E 0 assertu, 720×326, −0,3 %] */
    { 1803u, 3520u, 1600u,   46u,    0u, 3520u,  320u, 3u,   9u,  11u, 0u,   1u,   1u, 320u },   /* 3.5K 2.20 Full REC: RAW 184..3703 × 60..1659 = zaznam [E 0 assertu, 720×320, −2,1 %] */
    /* X0F1 (14.11., /ml_5d/analysis_x0_full/ROWS.md §2.4): X0 Full — DEV sl. c <-> RAW 138 + c (B0 64 + okno x1 13·4 + 22), DEV r. r <-> RAW 66 + 5r; zaznam X0 od sl. 152, r. 60 [M] */
    { 1905u, 3840u, 1536u,   14u,    0u, 3840u,  304u, 3u,   3u,   4u, 0u,  15u,  16u, 285u },   /* UHD 2.50 Full: RAW 152..3991 × 66..1585 (zaznam 60..1595, 98,96 %) [E 0 assertu, 720×285, ±0,0 %] */
    { 1545u, 3072u, 1920u,   14u,    0u, 3072u,  381u, 3u,  15u,  16u, 0u,  75u,  64u, 446u },   /* 3K 1.60 Full: RAW 152..3223 × 66..1970 (99,22 %), V zvetseni 75/64 bez kodu 9 (= k5_lcdv 4 [M]) [E 720×446, −0,1 %] */
    { 1909u, 3840u, 1536u,   14u,    0u, 3840u,  168u, 3u,   3u,   4u, 0u,  27u,  16u, 283u },   /* X0F3 UHD Full half: RAW 152..3991 × 70..1581 (98,4 %), V zvetseni 27/16 bez kodu 9 [E 720×283, −0,2 %] */
    { 1549u, 3072u, 1920u,   14u,    0u, 3072u,  211u, 3u,  15u,  16u, 0u, 135u,  64u, 445u },   /* X0F3 3K Full half: RAW 152..3223 × 70..1968 (98,9 %), V 135/64 (×2,11 > K9 ×1,99 [M]) [E 720×445] */
    /* X0F4 (14.11., /ml_5d/analysis_x0_full/half/HALF.md): X0 Half — DEV sl. c <-> RAW RX + c (RX = C + 4·18 + 22: UHD 1054, 3K 670), DEV r. r <-> RAW 252 / 372 + 3r;
     * vyrez 1984 px (cx 24, HALF3) na stred zaznamu se stejnym pomerem, ctvercovy pixel V 135/124 jako 1637 (HALF5 [M FX539]) */
    { 1907u, 3840u, 1536u,   24u,   60u, 1984u,  264u, 1u,  45u,  62u, 0u, 135u, 124u, 287u },   /* X0F4 UHD 2.50 Half: RAW 1078..3061 × 432..1223 (1984 × 792, pomer 2,505) [E emu_lcd_x0_half 720×287] */
    { 1547u, 3072u, 1920u,   24u,    9u, 1984u,  414u, 1u,  45u,  62u, 0u, 135u, 124u, 450u },   /* X0F4 3K 1.60 Half: RAW 694..2677 × 399..1640 (1984 × 1242, pomer 1,597) [E 720×450] */
    /* X0F5 (14.11., /ml_5d/analysis_x0_full/k4/ROWS_4K.md §3.4): 4K 2.71 — zaznam 4096 × 1510 = RAW sl. 152..4247 × r. 2..1511 bufferu (OB posun 58); Full / Full half
     * DEV sl. c <-> RAW 214 + c (RX = B0 64 px + 4·32 + 22), DEV r. r <-> buffer 10 + 5r / 18 + 9r; Half RX 1182, DEV r. r <-> 182 + 3r [E emu_lcd_4k 0 assertu, sirka 720] */
    { 2025u, 4096u, 1510u,    0u,    0u, 3968u,  299u, 3u,  45u,  62u, 0u, 225u, 248u, 271u },   /* X0F5 4K Full: RAW 214..4181 (96,9 %) × 10..1504 bufferu (99,0 %), V 225/248 = 5·720/3968 [E 720×271, −0,1 %] */
    { 2029u, 4096u, 1510u,    0u,    0u, 3968u,  164u, 3u,  45u,  62u, 0u,  49u,  30u, 267u },   /* X0F5 4K Full half: RAW 214..4181 × 18..1493 (97,7 %), V zvetseni 49/30 (×1,63 < K9 ×1,99 [M]) bez kodu 9 [E 720×267, −0,3 %] */
    { 2031u, 4096u, 1510u,    0u,    0u, 3968u,  212u, 3u,  45u,  62u, 0u,  47u,  37u, 269u },   /* FX633 4K Full ¾: RAW 214..4181 × 14..1497 bufferu (98,3 %), V 47/37 ≈ 7·720/3968 (×1,27, 2029 ×1,63 [M]) bez kodu 9 [E k4c/emu_lcd_4kc 720×269, −0,1 %] */
    { 2027u, 4096u, 1510u,   24u,   70u, 1984u,  244u, 1u,  45u,  62u, 0u, 135u, 124u, 265u },   /* X0F5 4K Half: RAW 1206..3189 × 392..1123 (1984 × 732 = 2,710, zaznam 2,713), V 135/124 = HALF5b [E 720×265, −0,2 %] */
};
#define X5RC_N ((int)(sizeof(x5rc_tab) / sizeof(x5rc_tab[0])))
static inline const x5rc_t *x5rc_find(uint32_t set, uint32_t rec) { if (!rec) return 0; for (int i = 0; i < X5RC_N; i++) if (x5rc_tab[i].set == set && x5rc_tab[i].w == (rec >> 16) && x5rc_tab[i].h == (rec & 0xFFFFu)) return &x5rc_tab[i]; return 0; }
extern int __attribute__((weak)) crop_x5_rec_req;   /* FX193: crop_rec (w<<16 | h zaznamu, 0 = beze zmeny) — volba v menu */
extern int __attribute__((weak)) crop_x5_rec;       /* FX193: crop_rec — aplikovano tesne pred restartem LV */
static volatile uint32_t x5t_rec = 0, x5t_out = 0, x5t_out_run = 0, x5rc_n = 0, x5rc_miss = 0;   /* FX193: geometrie zaznamu v te2 radcich, vyska LCD vystupu (te2 radky / bezici LV) */
volatile uint32_t lvfix_pwr_ev = 0;   /* FX319: zrcadlo fx_pwr_ev pro crop_rec (HEAD1 — po vypinaci zadny zapis) */
static volatile uint32_t lvfix_tev[LT_N] = { 0 };   /* T2v16: citace udalosti pro lvtest (lvfix_api.h LT_*), jen se pricita */
/* HZ1 (FX609): sonda zamrzleho LCD po Half→Half — popis u HZ_* v lvfix_api.h. Jen s debug kitem (bez kitu nic). Log dela lvtest (test/diag v separe modulu);
 * je to detektor zamrzu casti T2 „Half switch fast“ (UK15). UK17: paka hz_on (.data, vzdy 1) odstranena. FL2: udalosti jen tap DIAG_EV2 (kruh a cas v lvtest). */
extern volatile int lvfix_dbgkit;
static volatile uint32_t lvfix_hz[HZ_NL] = { 0 };   /* FL2: jen citace haku; vzorky K1–K4 + hrany DS/LV dela lvtest (hooks.tick) */
static inline int hz_ok(void) { return lvfix_dbgkit; }
static void hz_ev(uint32_t code, uint32_t arg)   /* z haku i z uloh: tap kitu (klient jen RAM, kratke cli/sei) */
{
    if (!hz_ok()) return;
    DIAG_EV2(code, arg);
}
/* FACE1 (14.11., memory project_FX620_CCQ1B_vysledek_zavod_ALO_lvface_x5_2026_11_14, /ml_5d/analysis_face_x5): EEKO stupen FACE (LESRSZ i0 C0F11344 + kanal C0F04600)
 * zmensuje VYSTUP developu pomery z tabulky 0x01E4C284 radku slotu (+0x20 frakce H velky/maly, V velky/maly, +0x30 decim H, +0x34 decim V) na obraz FaceYuv pro lvface.
 * Canon je ma pro nativ x1 (1904×1274) i x5 (1152×768) tak, ze vyjde PRESNE 428×286 = 183 612 B (= W·H·3/2 bufferu lvface se znackami 0x0BADFACE) [K tabulka + E].
 * Nase sady x5 dodaji jiny develop [M 11394 v M0] ⇒ Half 1637 754×143 = 161 590 B (konec neprepsan ⇒ lvface „Bad Face“ navzdy ⇒ ALO_TARGET visi ⇒ zamrz Half)
 * [M FX620 znacky + 0/69 detekci v x5], Full/Fast/3.5K 205–490 kB (zapis ZA buffer) [E]. Vstup derivace (pravidlo 8): pri initu nasi sady (x5_ssd_hook) radek 5 FACE
 * = hodnoty, ktere pro vystup developu sady daji nativnich 428×286 [E emu_face_fixsets.py 9/9, 0 assertu, mimo FACE registry beze zmeny]; nativ / nepoznany rozmer ⇒ ROM. */
/* UK15: pouziti rozhodnuto [M FX621 Half switch fast 0/72 zamrzu, All 100/100 + 30/30] ⇒ bez paky (vzdy). */
static volatile uint32_t face1_set = 0, face1_rest = 0, face1_bad = 0, face1_miss = 0, face1_cur = 0, face1_rb = 0, face1_rb2 = 0;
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
typedef struct { uint32_t w, l1, pad[5], hd, hn, hdn, vd, vn, vdn, i2n, i2d, out, sw, wd, wp, tile, lw, rz, ab, l1b, h, at, cx; } x5w_t;   /* HALF3: cx = LCD orez cx sloupcu developu z kazde strany (te2 +0x20 = cx, +0x28 = sw - 2*cx), jen vychozi cesta (bez radku x5rc) */   /* FX172: at = a1T casove dlazdice L/R z RAW (tile 0!) */   /* FX161: h = vyska SSLT/L0 sady vysky (0 = nativ 784) */   /* X5L1: l1b = develop z pyramidy L1 (1 = +0x178 L2, 2 = +0x178 beze zmeny) */   /* X5T16: ab = proud B L0/L1 na A+0xB80 */   /* X5T8: lw = sirka radku pro LCD (0 = sw); X5T13: rz = inst1 H 2:1 */
#define X5WT_N 50   /* FX311: + K9 1649; X0F1: + UHD 1905, 3K 1545; X0F3: + Full half 1909, 1549; X0F4: + Half 1907, 1547; X0F5: + 4K 2025, 2029, 2027; FX633: + 4K Full ¾ 2031 */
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
    { 1637u, 1024u, { 0x00680018u, 0x0034000Cu, 0x000C000Cu, 0x00080008u, 0x00040004u }, 1u,  45u,  62u, 0u,  31u,  32u,  1u,  1u, 372u, 2032u, 2032u, 2032u, 0u, 0u, 0u, 0u, 0u, 400u, 0u, 24u },   /* HALF3: DEV sl. 0..17 bez chromy (zeleny pruh vlevo) [M FX183-185, FX142/FX160] => LCD orez 24|1984|24, /2*45/62 => 720x372 [E emu_lcd_half_orez 0 assertu]; FX181 Half; FX182 V 31/32; FX184: H 90/127 ⇒ 720×372 (VRAM vzdy 720/radek, 660 = smyk [M FX183]) */
    /* FX185 O4 (memory research_2026_10_16_o4_skladani/PLAN.md §2): = 1636 (sirka 1632, wp 3264, LCD 3264, H ÷4·15/17, V ÷1·2/3, platno 10/17) + vyska h 1280 ⇒ develop 1632 × 1264
     * = L pulka (DEV 0..607) + okraj 2 × 24 + R pulka (DEV 656..1263) pod sebou; at 2 = a1 cte oba bloky v 1 snimku, kopie R vpravo nahoru; LCD V = O4_H (608), ne h − 16.
     * [E] SSLT / EEKO cmd2..kick2 / LCD 0 assertu (h 1248..1344); pyramida v nativnich slotech 73–81 %; vystup 7,88 MB v DEVA/DEVB (rezerva 646 kB). */
    { 1639u,  824u, { 0x00780018u, 0x003C000Cu, 0x000C000Cu, 0x000A0008u, 0x00050004u }, 3u,  15u,  17u, 0u,   2u,   3u, 10u, 17u, 405u, 1632u, 1632u, 3264u, 0u, 3264u, 0u, 0u, 0u, 1280u, 2u },   /* FX185 O4 */
    /* FX237 K5 (K5_NAVRH.md §1): = 1639 s krokem RD 5 — blok h 368 + okraj 24 ⇒ develop 1632 × 784, SSLT h 800 (/32, L4 suda); pady/l1 = 1639 (na vysce nezavisi [E pyr_emu]);
     * LCD 3264 × 368, H ÷4·15/17, V kod 9 (×2)·11/20 ⇒ 720 × 404 (16:9 pres x5rc 31/56 ⇒ 405) [E emu_lcd_k5 0 assertu]; kod 9 Canon v te2 nepouziva = riziko (paka k5_lcdv). */
    { 1643u,  824u, { 0x00780018u, 0x003C000Cu, 0x000C000Cu, 0x000A0008u, 0x00050004u }, 3u,  15u,  17u, 9u,  11u,  20u, 10u, 17u, 404u, 1632u, 1632u, 3264u, 0u, 3264u, 0u, 0u, 0u, 800u, 2u },   /* FX237 K5 */
    /* FX311 K9 (R3_LEHCI_RD.md §A): = 1643 s krokem RD 9 — blok h 208 + okraj 24 ⇒ develop 1632 × 464, SSLT h 480 (/32); pady/l1 = 1643 (na vysce nezavisi);
     * [E R3 sslt_kn 0 assertu: 38070 0x01E701A2, 3844C 0x01DF01A1; cmd2_kn 0 assertu: 1A00C 0x01CF065F, 04A10 0x01D00CC0, 3ADB4 0x00F00346]. LCD V kod 9 nahradi varianta 4 (k5_lcdv). */
    { 1649u,  824u, { 0x00780018u, 0x003C000Cu, 0x000C000Cu, 0x000A0008u, 0x00050004u }, 3u,  15u,  17u, 9u, 135u, 136u, 10u, 17u, 412u, 1632u, 1632u, 3264u, 0u, 3264u, 0u, 0u, 0u, 480u, 2u },   /* FX311 K9 */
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
    /* FX244 3.5K Full REC (memory research_2026_10_18_o4_rec/K5_35K_NAVRH.md): = 1799 s krokem RD 5 — blok h 320 + okraj 24 ⇒ develop 1792 × 688, SSLT h 704 (/32, L4 44 suda);
     * pady/l1 = 1799 (na vysce nezavisi); LCD 3584 × 320, H ÷4·45/56, V 1:1 (bez kodu 9) ⇒ 720 × 320, 2.39/2.35 pres x5rc 296/300 [E emu_cmd2/sslt/lcd_35k_k5 0 assertu]. */
    { 1803u,  904u, { 0x00580018u, 0x002C000Cu, 0x000C000Cu, 0x000A0008u, 0x00070004u }, 3u,  45u,  56u, 0u,   1u,   1u, 15u, 28u, 320u, 1792u, 1792u, 3584u, 0u, 3584u, 0u, 0u, 0u, 704u, 2u },   /* FX244 3.5K Full REC */
    /* X0F1 X0 Full (ROWS.md §2.1): = 1803 se sirkou bloku 1952 (UHD) / 1568 (3K; blok 384, h 832) — wd = nejmensi nasobek 32 pokryvajici zaznam od RAW 138 (RX ≡ 2 mod 4);
     * pady/l1 z pyr_emu (Ws = wd + 16; l1 = lvlW1 − 12), L0 1952 + pad = 2048 jako 1904 [M]; LCD H ÷4·45/61 / ÷4·45/49, V 1:1 (vychozi bez x5rc), platno 1920/lw [E sslt/cmd2/lcd 0 assertu] */
    { 1905u,  984u, { 0x00380018u, 0x001C000Cu, 0x000C000Cu, 0x000A0008u, 0x00050004u }, 3u,  45u,  61u, 0u,   1u,   1u, 30u, 61u, 320u, 1952u, 1952u, 3904u, 0u, 3904u, 0u, 0u, 0u, 704u, 2u },   /* X0F1 UHD 2.50 Full */
    { 1545u,  792u, { 0x00380018u, 0x001C000Cu, 0x000C000Cu, 0x000A0008u, 0x00050004u }, 3u,  45u,  49u, 0u,   1u,   1u, 30u, 49u, 384u, 1568u, 1568u, 3136u, 0u, 3136u, 0u, 0u, 0u, 832u, 2u },   /* X0F1 3K 1.60 Full */
    /* X0F3 X0 Full half (ROWS.md §6): = Full se sirkou bloku, krok RD 9 (jako K9 1649), blok 176 / 224 r., SSLT h 416 / 512 [E sslt/cmd2/lcd 0 assertu] */
    { 1909u,  984u, { 0x00380018u, 0x001C000Cu, 0x000C000Cu, 0x000A0008u, 0x00050004u }, 3u,  45u,  61u, 0u,   1u,   1u, 30u, 61u, 176u, 1952u, 1952u, 3904u, 0u, 3904u, 0u, 0u, 0u, 416u, 2u },   /* X0F3 UHD 2.50 Full half */
    { 1549u,  792u, { 0x00380018u, 0x001C000Cu, 0x000C000Cu, 0x000A0008u, 0x00050004u }, 3u,  45u,  49u, 0u,   1u,   1u, 30u, 49u, 224u, 1568u, 1568u, 3136u, 0u, 3136u, 0u, 0u, 0u, 512u, 2u },   /* X0F3 3K 1.60 Full half */
    /* X0F4 X0 Half (half/HALF.md): = radek 1637 (2032 px 1 pruchod, pady/l1 Ws 2048, LCD cx 24 ÷2·45/62, V 31/32 = zaloha bez x5rc); UHD h 400 = 1637 (h < 400 pri sirce 2032
     * = EEKO assert EekoOhyearKiPrm.c:167 [E emu_cmd2_hscan]), 3K h 448 (DEV 432 ⊇ vyrez 1242 r.) [E sslt/cmd2/lcd 0 assertu] */
    { 1907u, 1024u, { 0x00680018u, 0x0034000Cu, 0x000C000Cu, 0x00080008u, 0x00040004u }, 1u,  45u,  62u, 0u,  31u,  32u,  1u,  1u, 372u, 2032u, 2032u, 2032u, 0u, 0u, 0u, 0u, 0u, 400u, 0u, 24u },   /* X0F4 UHD 2.50 Half */
    { 1547u, 1024u, { 0x00680018u, 0x0034000Cu, 0x000C000Cu, 0x00080008u, 0x00040004u }, 1u,  45u,  62u, 0u,  31u,  32u,  1u,  1u, 418u, 2032u, 2032u, 2032u, 0u, 0u, 0u, 0u, 0u, 448u, 0u, 24u },   /* X0F4 3K 1.60 Half */
    /* X0F5 4K 2.71 (k4/ROWS_4K.md §1, §3.1): Full / Full half = O4 dva bloky 1984 (ne 2016: chroma mez L0 lvlW + pad ≤ 2048 [M FX115/FX123 dlazdice 1984, HALF3]) — pady/l1
     * = dlazdice 1984 [M FX115], LCD H ÷4·45/62, V 1:1, platno 15/31 (3968·15/31 = 1920), SSLT h 672 / 416; Half 2027 = radek 1637 (h 400 = nejnizsi bez assertu
     * EekoOhyearKiPrm.c:167 [E + M FX128]) [E sslt/cmd2/lcd 0 assertu; cmd2 2027 bitove = 1637] */
    { 2025u, 1000u, { 0x00180018u, 0x000C000Cu, 0x000C000Cu, 0x000A0008u, 0x00070004u }, 3u,  45u,  62u, 0u,   1u,   1u, 15u, 31u, 304u, 1984u, 1984u, 3968u, 0u, 3968u, 0u, 0u, 0u, 672u, 2u },   /* X0F5 4K Full */
    { 2029u, 1000u, { 0x00180018u, 0x000C000Cu, 0x000C000Cu, 0x000A0008u, 0x00070004u }, 3u,  45u,  62u, 0u,   1u,   1u, 15u, 31u, 176u, 1984u, 1984u, 3968u, 0u, 3968u, 0u, 0u, 0u, 416u, 2u },   /* X0F5 4K Full half */
    { 2031u, 1000u, { 0x00180018u, 0x000C000Cu, 0x000C000Cu, 0x000A0008u, 0x00070004u }, 3u,  45u,  62u, 0u,   1u,   1u, 15u, 31u, 224u, 1984u, 1984u, 3968u, 0u, 3968u, 0u, 0u, 0u, 512u, 2u },   /* FX633 4K Full ¾: sirka = 2025, h 512 = 1549 [M] (SSLT 38070 0x020701FA, cmd2 0 novych zapisu [E k4c]) */
    { 2027u, 1024u, { 0x00680018u, 0x0034000Cu, 0x000C000Cu, 0x00080008u, 0x00040004u }, 1u,  45u,  62u, 0u,  31u,  32u,  1u,  1u, 372u, 2032u, 2032u, 2032u, 0u, 0u, 0u, 0u, 0u, 400u, 0u, 24u },   /* X0F5 4K Half (= 1637) */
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
 * (vypis A1T3264.YUV paka a1t_dump pryc v UK24). Citace: RD L/R, poradi AW sel 7 → RD (ord), vystup A/B × L/R/zive (dq). */
static const uint32_t a1t_en = 1, a1t_b0 = 112;
static volatile uint32_t a1t_pi = 0, a1t_c = 0, a1t_n7 = 0, a1t_t7 = 0, a1t_ord_ok = 0, a1t_ord_bad = 0, a1t_dtmin = 0xFFFFFFFFu, a1t_dtmax = 0, a1t_rd[2], a1t_dq[2][3];
/* FX172: geometrie kopie z tabulky (3273 = 2560 B × 768 beze zmeny, 1636 = 3264 B × 608); uloha lvfix_x5cp konci returnem 2 s po odchodu z 3273/1636 (slot ulohy 102/104 zpet) */
static volatile uint32_t x5cp_w = 2560u, x5cp_h = 768u, x5cp_quit = 0, x5cp_alive = 0, x5cp_off_t = 0, x5cp_nq = 0;
static uint32_t x5cp_tf_t = 0;   /* RV1 (D1): cas posledniho selhani task_create (0 = zadne) */
volatile uint32_t lvfix_x5cp_tfail = 0;   /* RV1 (D1) export (lvplay/lvdbg weak): task_create lvfix_x5cp selhal — od zapnuti */
/* PZ7 (FX527, user FX526: „klip se po 1–3 s zastavi, zvuk jede, obraz stoji; po pauze naskoci spravne vteriny, pak uz ne“; dekodér [M] bezi dal):
 * PASIVNI otisk ZDROJE kopie zoomu na HDMI za prehravani (pml) — 32 slov radku zdroje v bufferu develop (nekesovane). Stoji-li obsah pri bezicim
 * dekoderu ⇒ obraz stoji uz pred kopii (a1 / develop); meni-li se ⇒ az za kopii. [0] vzorku [1] zmen [2] nejdelsi beh beze zmeny (kopii) [3] t zacatku
 * nejdelsiho behu (ms) [4] aktualni beh [5] posledni otisk [6] t zacatku aktualniho behu. Cte lvplay (weak) do P*SUM. */
volatile uint32_t lvfix_pz7[8] = { 0 };
/* FX173 (FX172_VYSLEDEK „motion blur“): cas kopie v 1636 — produkt = pozdni (FX172 pri startu jobu k; FX173 [M] casna bez rozdilu, paka a1t_ck pryc v UK24).
 * U13: ABAB a1t_ab (FX173) odstranen — FX174 rozhodnuto. Citace: a1t_gr = GetRead sel 0xD (LCD cte vystup), a1t_race = z toho buffer, do ktereho prave bezi kopie. */
static volatile uint32_t a1t_mode = 0, a1t_gr = 0, a1t_race = 0, a1t_grdmin = 0xFFFFFFFFu, a1t_grdmax = 0, a1t_taw = 0, a1t_kne = 0, a1t_nclr = 0;
/* FX175 „klik a nacist“ (user 16.10.: zrusit prepinani obrazu na zacatku): v 3.3K 16:9 (1635/1636) cte LCD v zive fazi x5 (nez a1 dava snimky) CERNY snimek — GetRead sel 0xD
 * presmerovan na A1T_BLK (UYVY cerna 0x3DC000 B = 6528 × 608 pro 1636 i 3264 × 608 pro 1635; DEVA + 0x4A4000 = za vystupem 1636 (+0x3CE000) i za relokovanym x1 (+0x4A26C0),
 * pred pyramidou A 0x4CE00000). Pojistka: nejvys 8 s od zacatku x5 zive faze / zavreni ML menu (a1 nenabehne ⇒ zivy obraz). Paka a1t_blank (.data). */
#define A1T_BLK (DEVA_BASE_X5 + 0x4A4000u)
#define A1T_BLK_SZ 0x3DC000u
static const uint32_t a1t_blank = 1;
static volatile uint32_t a1t_blk_kind = 0;   /* FX191: 0 = A1T_BLK (4 MB), 1 = 2K (DEVA + 0x2000, 4,75 MB) */
static volatile uint32_t a1t_blk_ok = 0, a1t_blk_until = 0, a1t_full_ok = 0, a1t_nblk = 0, a1t_nfill = 0, a1t_ninv = 0;
/* FX260 recon „x variant pri sestavovani“ (user 19.10.; O4 1639/1643/1799/1803 cerny start nema — FX185: A1T_BLK koliduje s vystupem O4): v zive fazi O4
 * (a1 nebezi) pasivne GetRead sel 0xD — puvodni adresa + velikost bufferu LCD, pool, a nejvzdalenejsi ukazatel developu (ch 0x0A) od zacatku DEV v zive fazi / v a1
 * ⇒ volne misto pro cerny snimek (dalsi build). */
static volatile uint32_t lgr_n = 0, lgr_a = 0, lgr_sz = 0, lgr_szmax = 0, lgr_pool = 0, lgr_dmax[2];
/* FX268 recon (FX260 adresa/velikost z GetRead = 0 — hak bezi pred vyplnenim): v zive fazi O4 (10. GetRead) projit EDMAC kanaly 0x00–0x2F, ktere maji adresu
 * v DEVA/DEVB (mimo zapis developu 0x0A) ⇒ kanal, kterym LCD cte, a jeho registry +0/+8/+C/+10/+14/+18 (velikost cteni ⇒ misto pro cerny snimek). Jen cteni MMIO. */
static volatile uint32_t ecs_n = 0, ecs_done = 0; static uint32_t ecs_r[4][7];
static void ecs_scan(void)
{
    ecs_n = 0;
    for (uint32_t ch = 0; ch < 0x30u && ecs_n < 4u; ch++) {
        if (ch == 0x0Au) continue;
        const uint32_t base = (ch < 0x10u) ? 0xC0F04000u + ch * 0x100u : (ch < 0x20u) ? 0xC0F26000u + (ch - 0x10u) * 0x100u : 0xC0F30000u + (ch - 0x20u) * 0x100u;
        const uint32_t a = MEM(base + 8u) & 0x1FFFFFFFu, da = DEVA_BASE_X5 & 0x1FFFFFFFu, dbb = DEVB_BASE_X5 & 0x1FFFFFFFu;
        if ((a >= da && a < da + 0x1000000u) || (a >= dbb && a < dbb + 0x1000000u)) {
            uint32_t *e = ecs_r[ecs_n++]; e[0] = ch; e[1] = MEM(base); e[2] = MEM(base + 8u); e[3] = MEM(base + 0xCu); e[4] = MEM(base + 0x10u); e[5] = MEM(base + 0x14u); e[6] = MEM(base + 0x18u);
        }
    }
    ecs_done++;
}
/* FX185 O4 „skladani“ (memory research_2026_10_16_o4_skladani/PLAN.md): sada 1639 = L a R pulka pod sebou (1632 × 1264, okraj O4_M r.), 1 develop pruchod za snimek, kopie R bloku
 * (DEV r. O4_H + 2·O4_M ..) vpravo nahoru do tehoz bufferu (x5cp) ⇒ LCD 3264 × 608 jako 1636. Paky (.data, runtime) (U13: ABAB o4_ab po FX186 odstranen):
 * o4_rd (1 = R1 jeden deskriptor xn 1 se skokem off2b zpet, 2 = R2 dva ploche starty RD — 2. z CBR bloku A + HP 50 us, vzor SER13 T-C [M]);
 * (recon paky o4_dump = vypis O4BUF.YUV a ph0_on = hash FIRE poolu A/B pryc v UK24). */
/* CZ3 (17.10.): O4 parametricky — 1639 = 3.3K (cisla FX185 [M]), 1799 = 3.5K CENTER_Z (2 × 1792, h 1216, RAW 3744 × 1790 rozteč 6552 [M CZ0 FX203]).
 * h = DEV r. bloku = LCD V (te2), m = okraj na blok, nb = RD r. na blok = (h + 73 + 1) / 2 (rows = y2 + 35, y2 = 30 + h + 8), xb = rozteč RAW,
 * db = sB − sA = (rB − rA)·xb + R pulka v RAW (wd·14/8); rB − rA = 3·(nb − h − 2m) = 63 v obou [O]; cpw = kopie / pulka vystupu (wd·2 B), wpb = rozteč vystupu (wp·2 B). */
typedef struct { uint16_t set, h, m, nb; uint32_t xb, db, cpw, wpb, st; } o4p_t;   /* FX237: st = krok RD (svisle) */
static const o4p_t o4p_tab[12] = {
    { 1639u, 608u, 24u, 677u, 5992u, 63u * 5992u + 2856u, 3264u, 6528u, 3u },   /* rA −69 / rB −6, R1 off2b 0xFF4C4A78 [M FX185] */
    { 1799u, 576u, 24u, 645u, 6552u, 63u * 6552u + 3136u, 3584u, 7168u, 3u },   /* rA −75 / rB −12, R1 off2b 0xFF4517F0 [O geom] */
    { 1643u, 368u, 24u, 437u, 5992u, 105u * 5992u + 2856u, 3264u, 6528u, 5u },   /* FX237 K5: rA −159 / rB −54 (rB − rA = 5·(nb − h − 2m) = 105), lean off2b 0xFF424728 [E o4_geom_k5] */
    { 1803u, 320u, 24u, 389u, 6552u, 105u * 6552u + 3136u, 3584u, 7168u, 5u },   /* FX244 3.5K Full REC: rA −165 / rB −60, lean (3360 B) off1 29400, off2b 0xFF488A98 [E analysis_35k_k5/geom_35k_k5.py] */
    { 1649u, 208u, 24u, 277u, 5992u, 189u * 5992u + 2856u, 3264u, 6528u, 9u },   /* FX311 K9: rA −339 / rB −150 (rB − rA = 9·(nb − h − 2m) = 189), RD 554 r. 1,63 MB, lean off1 50848 off2b 0xFF2E29C8 [E analysis_r3_k7k9/geom_kn.py] */
    { 1905u, 320u, 24u, 389u, 7000u, 105u * 7000u + 3416u, 3904u, 7808u, 5u },   /* X0F1 UHD Full: rA −159 / rB −54 (= K5), lean (3640 B) off1 31360, off2b 0xFF3BFF58 [O/E analysis_x0_full/geom_x0_full.py] */
    { 1545u, 384u, 24u, 453u, 5656u, 105u * 5656u + 2744u, 3136u, 6272u, 5u },   /* X0F1 3K Full: rA −159 / rB −54, lean (2968 B) off1 25312, off2b 0xFF460318 */
    { 1909u, 176u, 24u, 245u, 7000u, 189u * 7000u + 3416u, 3904u, 7808u, 9u },   /* X0F3 UHD Full half: rA −335 / rB −146 (= K9), lean off1 59360, off2b 0xFF29A038, RD 490 × 3640 B [E geom_x0_fullhalf] */
    { 1549u, 224u, 24u, 293u, 5656u, 189u * 5656u + 2744u, 3136u, 6272u, 9u },   /* X0F3 3K Full half: rA −335 / rB −146, lean off1 47936, off2b 0xFF2D8078, RD 586 × 2968 B */
    { 2025u, 304u, 24u, 373u, 7448u, 105u * 7448u + 3472u, 3968u, 7936u, 5u },   /* X0F5 4K Full: rA −215 / rB −110 (OB 58; zaklad −157), lean (3864 B) off1 33376, off2b 0xFF388AF0, RD 746 × 3864 B [E k4/geom_4k] */
    { 2029u, 176u, 24u, 245u, 7448u, 189u * 7448u + 3472u, 3968u, 7936u, 9u },   /* X0F5 4K Full half: rA −387 / rB −198 (OB 58; zaklad −329), lean off1 63168, off2b 0xFF1BE750, RD 490 × 3864 B */
    { 2031u, 224u, 24u, 293u, 7448u, 147u * 7448u + 3472u, 3968u, 7936u, 7u },   /* FX633 4K Full ¾: rA −301 / rB −154 (OB 58; zaklad −243), krok 7, lean off1 48272 off2b 0xFF2867A0, RD 586 × 3864 B = 2,16 MiB (3,6–3,9 ms) [E k4c/geom_4kc] */
};
static inline const o4p_t *o4p_of(uint32_t w) { for (uint32_t i = 1; i < sizeof(o4p_tab) / sizeof(o4p_tab[0]); i++) if (o4p_tab[i].set == w) return &o4p_tab[i]; return &o4p_tab[0]; }   /* X0F1: hledani v tabulce (drive ternar 1799/1643/1803/1649; neznama sada = 1639 beze zmeny) */   /* FX237: + 1643; FX244: + 1803; FX311: + K9 1649 */
static const o4p_t *volatile o4q = &o4p_tab[0];   /* sada O4 beziciho a1 sezeni (nastavi a1a_begin; te2 radky pripravuje o4p_of(volba) driv, nez sada bezi) */
/* X0F1 (14.11., /ml_5d/analysis_x0_full/ROWS.md): Full nahled X0 (sirsi / vyssi CENTER_Z, crop_rec czw) cestou 3.5K Full REC 1803 — O4 dva bloky vedle sebe, krok RD 5, lean;
 * 1905 = UHD 2.50 (RAW 4000 × 1596, roztec 7000 [M X0 sonda]), 1545 = 3K 1.60 (3232 × 1980, roztec 5656 [M]). Za REC zatim bez nahledu (r0_np, kryt 4): mezera po HEAD3
 * UHD 5,29 / 3K 4,70 ms < 5,37 [O research_2026_11_14_full_nahled §2] ⇒ nahled za REC az s OB posunem v CENTER_Z (dalsi krok). Na HDMI 1080 X5HC (K-H1x 24.11.: radky X0 na konci x5h_tab, lvfix_m0.inc; drive Centre). */
#define X5_X0(w) ((w) == 1905u || (w) == 1545u || (w) == 1909u || (w) == 1549u || (w) == 2025u || (w) == 2029u || (w) == 2031u)   /* X0F3: + Full half (krok 9); X0F5: + 4K Full / Full half; FX633: + 4K Full ¾ */
/* X0F4 (14.11., /ml_5d/analysis_x0_full/half/HALF.md): X0 Preview Half = vzor 1637 (stred zaznamu 1:1, 1 pruchod developem 2032, krok RD 3, Half-lean HL1, FACE1,
 * nahled i za REC s OB posunem X0F2) — 1907 UHD 2.50 (h 400 = 1637 ⇒ SSLT/develop/LCD/FACE shodne s [M] 1637), 1547 3K 1.60 (h 448). Vyrez 1984 px na stred zaznamu,
 * pomer = zaznam (x5rc). Half-lean: IN-A W 2176 / okno 18..537 / radek 3808 B jako 1637, start RD +C (UHD 960 px, 3K 576 px ⇒ hl_c) [E 0 assertu]. */
#define X5_X0H(w) ((w) == 1907u || (w) == 1547u || (w) == 2027u)   /* X0F5: + 4K Half */
#define X5_HALF(w) ((w) == 1637u || X5_X0H(w))   /* X0F4: sady Half (1 blok bez kopie R, Half-lean HL1, spolecna pojistka hl_off) */
/* X0F5 (14.11., /ml_5d/analysis_x0_full/k4/ROWS_4K.md): 4K 2.71 (czw 2, RAW 4256 × 1512 s OB posunem 58 r., rozteč 7448 B) — Full 2025 / Full half 2029 = O4 jako X0 Full,
 * blok 1984 (pokryti 96,88 %); Half 2027 = 1637 s Half-lean od RAW sl. 1088 (HL_C4K). OB posun 58 (crop_rec CROP_X0_TOP4K; UHD/3K 50 CROP_X0_TOP) ⇒ mezera dat po HEAD3
 * 3,92 → 5,31 ms [O]; r0 vlastni zaklad (x0_r0). Full za REC nad rozpoctem (RD + T_c typ. 39,1 > 38,7 ms [O §5]) ⇒ FS6 vynecha a1 v latchi, zaznam cisty. */
/* FX633 K-C (14.11., /ml_5d/analysis_x0_full/k4c/ROWS_4KC.md, memory research_2026_11_14_4k_rec): 2025 za REC nad rozpoctem [M FX632: RD 4,85–5,5 + T_c 34 ⇒ komprese pres STOP,
 * FS5 ocas ⇒ Canon START pozde ⇒ DeadLine ⇒ neuplne snimky]. 2031 „Full ¾“ = 2025 vodorovne beze zmeny, svisle krok RD 7 a blok H 224 (= 1549 [M]) ⇒ RD 586 r. (2,16 MiB,
 * 3,6–3,9 ms) ⇒ rozpocet c med −0,8 (14 b) / −1,1 (12 b) ms [O z M 2029]; develop 212 r. (71 % Full). Preview Full ve 4K = 2031; 2025 z menu nedosazitelna — k uklidu po potvrzeni FX633. */
#define X5_4K(w) ((w) == 2025u || (w) == 2029u || (w) == 2027u || (w) == 2031u)
static inline int x0_r0(uint32_t w)   /* X0F5: zaklad a1 r0 sad X0 (DEV r. 0 <-> RAW r. bez OB posunu; a1a_begin odecte crop_x0_top_ap) */
{
    return (w == 2025u) ? -157 : (w == 2029u) ? -329 : (w == 2027u) ? 105   /* 4K (OB 58 ⇒ DEV 0 <-> buffer 10 / 18 / 182: soused d2 v obrazu; k4/ROWS_4K.md §2) */
         : (w == 2031u) ? -243                                          /* FX633 4K Full ¾ krok 7 (DEV 0 <-> buffer 14, d2 = r. 0 OB; k4c/ROWS_4KC.md §2) */
         : (w == 1907u) ? 117 : (w == 1547u) ? 237                       /* X0F4 Half krok 3 (DEV 0 <-> senzor 252 / 372; half/HALF.md) */
         : (o4p_of(w)->st == 9u) ? -335 : -159;                         /* X0F3 Full half krok 9 (= K9) / X0F1 Full krok 5 (DEV 0 <-> RAW 66 = K5) */
}
static inline uint32_t x5_o4(uint32_t w) { return (w == 1639u || w == 1799u || w == 1643u || w == 1803u || w == 1649u || X5_X0(w)) ? 1u : 0u; }   /* X0F1: + X0 Full */   /* FX311: + K9 1649 */   /* FX237: + K5 1643; FX244: + 3.5K Full REC 1803 */
#define O4L_SET(w) ((w) == 1639u || (w) == 1643u || (w) == 1803u || (w) == 1649u || X5_X0(w) || (X5_HALF(w) && !hl_off))   /* X0F4: Half = 1637 + X0 Half */   /* X0F1: + X0 Full (lean jako 1803) */   /* HL1: + Half (W 2176), dokud pojistka hl_off nezasahla */   /* FX311: + K9 (W 1760 jako K5) */   /* FX237: sady s O4-lean (W 1760, radek 3080 B; 1799 = 3.5K bez lean); FX244: + 1803 (W 1920, 3360 B) */
#define X5_35(w) ((w) == 1795u || (w) == 1799u || (w) == 1803u || X5_X0(w) || X5_X0H(w))   /* sady CENTER_Z (X0F1: + X0 Full — cteni CENTER_Z, A1H_N35, hlidani paky hiv; X0F4: + X0 Half) */
#define K5_LCD(w) ((w) == 1643u || (w) == 1649u)   /* FX311: sady s LCD V variantou k5_lcdv (krok RD z o4p) */
/* HALF1 (user 07.11.: „přidat Half a vyřešit na něm REC“; memory research_2026_11_07_half_rec H-a): Half 1637 (1 blok, bez kopie R) = sada REC s náhledem —
 * stejná R5 cesta jako Full (rozpočet/ES2, keep, zdroj RD r5_done, OB50, zkrácené čtení). U13: páka half_rec (1) ⇒ konstanta (FX535/FX541 [M]); KONFIG HALF1 1. */
/* HALF2 [M FX535 07.11.]: Half ve 3.3K 16:9 za REC NEJDE — RD celych radku + komprese: T_c prum 42–84 ms, TTL pri STOP 75–78 % (Full K9 tyz den 0 %), Compression error -2/-3,
 * ASSERT slots[].size ⇒ predikce P4 vyvracena v neprospech ⇒ tam REC jako pred FX535 (bez nahledu, nejdelsi klipy); 2.39/2.35/3K/2.8K/2.5K s nahledem [M klip 1 a 7 cisto]. Dalsi krok = H-c Half-lean.
 * HALF2b [M FX537]: OB50 (crop_rec 6800 + a1 r0 -ap) Half ve 3.3K 16:9 MUSI zustat i mimo REC — bez nej a1 V1 cely 1/263, konec V 1733 ⇒ mozaika/sum (FX535 s OB50 cisto). */
/* HL1 (user 07.11.: Half obraz i za REC ve 3.3K 16:9; memory research_2026_11_07_half_lean): Half-lean = O4-lean pro sadu 1637 — IN-A W 2176 (HL_W), okno x 18..537 (crop_rec),
 * RD jen sloupce vyrezu (start +HL_C, radek HL_RL) ⇒ RD 2,83 → ~1,80 MB/snimek (za REC ~2,9 ms ≈ K9 2,83 [M FX311]; Half plny RD 4,58 ms ⇒ konec komprese 40,4–40,8 ms,
 * TTL pri STOP 75 % [M FX535 R5T]). Mimo i za REC tataz geometrie (develop dostane tytez RAW sl. 766..2797).
 * U13: paka hl_on (1) ⇒ konstanta — FX541 [M] lean RD 100 %, RD 2,8–3,0 ms, TTL pri STOP 0. POJISTKA zustava jako STAV hl_off (0 → 1 nejvys 1× za zapnuti):
 * po 12 nedojetych lean RD v sezeni 1637 (o4l_stl) hl_off = 1 ⇒ dalsi sezeni Half bez lean a 3.3K 16:9 Half za REC = kryt HALF4 bez nahledu (HALF2), ne plny RD = kaskada FX535. */
static volatile uint32_t hl_barm = 0, hl_off = 0;
#define HL_W  0x0563021Fu   /* IN-A W 2176 (nasobek 32 px ⇒ radek 3808 B = 68 × 56 B) */
#define HL_RL 3808u
#define HL_C  1176u         /* RD start +RAW sl. 672 (· 14 b / 8 B) — okno IN-A o 672 px vlevo ⇒ tytez RAW sl. */
#define HL_X1 18u
#define HL_C4K 1904u        /* X0F5: 4K Half 2027 — start RD +RAW sl. 1088 (okno IN-A 18..537 = 1637) ⇒ DEV <-> RAW 1182.. (stred zaznamu −2 px) [O k4/geom_4k §4] */
static inline uint32_t hl_c(uint32_t w) { return (w == 1907u) ? 1680u : (w == 1547u) ? 1008u : (w == 2027u) ? HL_C4K : HL_C; }   /* X0F4: start RD Half-lean podle sady — X0 UHD +960 px, 3K +576 px
                                                                                                       * (okno 18 ⇒ RAW 1032 / 648 = stred zaznamu; nasobek 32 px ⇒ start ≡ 0 mod 8) [E half/geom_x0_half] */
#define R5_SET(w) ((w) == 1643u || (w) == 1803u || (w) == 1649u || X5_X0(w) || (X5_X0H(w) && !hl_off) || ((w) == 1637u && (!hl_off || !(&crop_x5_h169 && crop_x5_h169))))   /* X0F4: + X0 Half (po pojistce hl_off REC bez nahledu, r0_rec_no) */   /* FX311: + K9; HALF1: + Half; HALF2: 3.3K 16:9 Half bez nahledu jen po pojistce hl_off */   /* FX247: REC s nahledem jen v sadach Full REC (K5 3.3K / 3.5K); Full 1639 za REC = tezke O4 bez zkraceni cteni [M FX233–241] */   /* FX244: sady 3.5K (CENTER_Z): Fast, Full, Full REC */
/* FX237 K5: LCD svisle (368 → 404/405) — 0 = V kod 9 (×2) + frakce (navrh B), 1 = jen frakce zvetseni ×2·vn/vdn (zaloha A), 2 = bez V skalovani 720×368 (zaloha C, nouze)
 * FX239: vychozi 3 = BEZ kodu 9, V 1:1 (bypass 11308/11310/11314 = 0, jako Half FX181 [M]) pro VSECHNY radky 1643 — FX238 [M]: s kodem 9 displej zaseknuty.
 * Zmenseni nejde nikde: DEV radky orezu = zaznam/5, LCD cil = zaznam·720/sirka (3.3K 0,2206·zaznam) ⇒ vzdy zvetseni ×1,10+ ⇒ C = 720 × orez (pomer 3.3K −9 %, 3K −14 %,
 * 2.8K −20 %, 2.5K −29 %) [E gen_k5_rc_c.py 13 radku 0 assertu, 118B0 = 720 × orez]. 3 = 2 + x5t_out (pruhy/histogram) = skutecna vyska. */
static const uint32_t k5_lcdv = 4;   /* FX264: 4 = V frakce ZVETSENI (bez kodu 9); 3 = V 1:1 (FX239–FX263, svisle smacknuto) */
static volatile uint32_t k5_lcdv_n = 0, k5_vup_n = 0, k5_vup_nd = 0;
/* FX264 POMER (memory research_2026_10_19_pomer_k5): V 1:1 pri kroku RD 5 smackne nahled svisle faktorem 5·720/cw (2.5K −29 % … 3.3K −10 % [M user FX262]).
 * Kod 9 (V ×2) zamrazil LCD [M FX238]; FX33 diagonala byla H zvetseni (720,74 px/r.). Tady H zustava zmenseni na presne 720 a jen V frakce zvetsuje
 * n/d = krok·720/cw (11304 0x11 = rezim zvetseni, V stupen vidi 720 px, 0 assertu ve 12 radcich [E analysis_pomer_k5/emu_vup.py, kalibrace FX262 5/5]).
 * Canon sam pouziva V zvetseni 5/4 v LCD frakci v x10 [M+K R6_scaler]; vic nez 1,25 (2.5K 1,41) neovereno. */
static int k5_vfrac(uint32_t cw, uint32_t st, uint32_t *n, uint32_t *d)   /* FX311: krok RD sady (K5 5, K9 9) */
{
    uint32_t a = st * 720u, b = cw, x = a, y = b;
    if (!cw) return 0;
    while (y) { const uint32_t t = x % y; x = y; y = t; }
    a /= x; b /= x;
    if (a < 2u || b < 2u || a > 255u || b > 255u || a <= b) return 0;   /* jen zvetseni, cleny 2..255 [K R6] */
    *n = a; *d = b; return 1;
}
#define O4_H  ((uint32_t)o4q->h)
#define O4_M  ((uint32_t)o4q->m)
#define O4_NB ((uint32_t)o4q->nb)
#define O4_DB (o4q->db)
static const uint32_t o4_rd = 1, o4_pyr = 1;   /* FX186: R1 natrvalo (FX185 [M] R1 = R2), o4_pyr = pyramida do slotu FIRE */
/* FX229 O4L (memory research_2026_10_18_o4_rec/O4_LEAN_NAVRH.md): O4-lean K3 — vstup IN-A W 1736 (C0F38024 0x056301B1 pres crop_rec crop_x5_8024, zapis ve STOP x5 jako okno P1S)
 * + RD jen 3038 B z kazdeho radku (dnes cely radek 5992 B, IN-A z nej bere 1632 px) ⇒ RD ~½? Faze O/L po 10 s v jednom sezeni 1639 (6 fazi, zacina O), 1× za zapnuti;
 * lean RD JEN kdyz readback 38024 lo = 0x1B1 (W a RD vzdy z tehoz snimku). Okno 383D4/DC, SSLT, pyramida, develop, te2, kopie beze zmeny.
 * U13: paka o4l_ab (2 = lean trvale, FX231 [M] RD 18,4 → 11,0 ms, obraz shodny) ⇒ konstanta; recon fazi O/L (o4l_ab 1, FX229/230: faze, sonda ukazatele, vypis LCD) odstranen. */
#define O4L_W  0x056301B7u   /* FX230: W 1760 (nasobek 16 px ⇒ radek 3080 B = 110 × 28 B, ≡ 0 mod 8) — FX229 W 1736 / 3038 B: RD nikdy nedojel [M], ukazatel stal presne na konci dat */
#define O4L_RL 3080u
#define O4L_W35  0x056301DFu   /* FX244: 3.5K Full REC (1803) W 1920 = konec okna IN-A 13..472 ·4 px (1888) + 32 px rezerva (3.3K 1760 vs 1732); nasobek 32 px ⇒ radek 3360 B = 120 × 28 B, ≡ 0 mod 8 [O geom_35k_k5] */
#define O4L_RL35 3360u
#define O4L_WUHD  0x05630207u   /* X0F1: UHD Full (1905) W 2080 = konec okna IN-A 13..512 ·4 px (2048) + 32 px; radek 3640 B = 130 × 28 B [O geom_x0_full] */
#define O4L_RLUHD 3640u
#define O4L_W3K   0x056301A7u   /* X0F1: 3K 1.60 Full (1545) W 1696 = konec okna 13..416 (1664) + 32 px; radek 2968 B = 106 × 28 B */
#define O4L_RL3K  2968u
#define O4L_W4K   0x05630227u   /* X0F5: 4K Full / Full half (2025 / 2029; FX633 + 2031) W 2208 = konec okna IN-A 32..539 ·4 px (2156) + 52 px; radek 3864 B = 138 × 28 B [O k4/geom_4k §1.1] */
#define O4L_RL4K  3864u
static inline uint32_t o4l_w(uint32_t w) { return (w == 1803u) ? O4L_W35 : (w == 1905u || w == 1909u) ? O4L_WUHD : (w == 1545u || w == 1549u) ? O4L_W3K : (w == 2025u || w == 2029u || w == 2031u) ? O4L_W4K : X5_HALF(w) ? HL_W : O4L_W; }   /* HL1; X0F1: + X0 Full */
static inline uint32_t o4l_rl(uint32_t w) { return (w == 1803u) ? O4L_RL35 : (w == 1905u || w == 1909u) ? O4L_RLUHD : (w == 1545u || w == 1549u) ? O4L_RL3K : (w == 2025u || w == 2029u || w == 2031u) ? O4L_RL4K : X5_HALF(w) ? HL_RL : O4L_RL; }
static volatile uint32_t o4l_req = 0, o4l_sw = 0, o4l_nl = 0, o4l_mis = 0, o4l_bad = 0, o4l_rdn = 0, o4l_rdsum = 0, o4l_rdmin = 0xFFFFFFFFu, o4l_rdmax = 0, o4l_rbf = 0xFFFFFFFFu, o4l_rbq = 0, o4l_rb[4];
/* FX230: lean RD, ktery do STOP nedojel, se NEpocita do o4_unf (FX229: 24× ⇒ STOP 0x800 + o4_r1bad ⇒ zbytek zapnuti R2, serie O4L skoncila po 1 s faze L) — vlastni citac,
 * po 12 nedojetych v sezeni zpet na plne cteni (o4l_stl). o4l_end = konec dat lean RD (ukazatel C0F30A08 pri rollbacku ⇒ o4l_unfend). */
static volatile uint32_t o4l_ph = 0, o4l_cur = 0, o4l_unf = 0, o4l_unfend = 0, o4l_stl = 0, o4l_end = 0;
/* FX232 R5 (memory research_2026_10_18_o4_rec/REC_PLAN.md): O4 (Full 1639, lean) i ZA REC. r5_on: REC povolen i ve Full; v PREPARING a1 NEzastavit, jen RAW strana do
 * „REC rezimu“ (r5_rm: odbocka 0x12 ani P/H/RAW2 se nepisi ⇒ nativni RAW 0x10 pro raw detect mlv_lite i zaznam), zdroj RD = cil posledniho slurpu (mlv_lite stridani bufferu),
 * protokol „RD prvni“ (R4b2: rezervace ve STOP x5, komprese ceka na konec RD, termin = STOP + 44,6 ms − T_c − 0,7 ms ⇒ zaznam ma prednost), okno a1 i za REC (crop_rec
 * crop_x5_a1rec), kopie R bloku na vlastnich kanalech 0x1D → 0x21 (spojeni 6; 0x19/0x11 drzi za REC komprese). Jas za REC ~0,65× (bez 0x12/P/H) — OBWB pozdeji. */
/* U13: paky r5_on / r5_cp (1 od FX232–FX247, produkt: REC s nahledem v sadach R5_SET, kopie R na vlastnich kanalech) ⇒ konstanty; komentar „pracovni build 0“ byl zastaraly. */
static volatile uint32_t r5_keep = 0, r5_rm = 0, r5_slr = 0, r5_done = 0, r5_srcn = 0, r5_srcno = 0, r5_ch4 = 0, r5_v1 = 0, r5_dl = 0, r5_tc = 0;
static volatile uint32_t r5_rdgive = 0, r5_dlgive = 0, r5_rmstops = 0, r5_res = 0, r5_twait = 0, r5_eng = 0;
static volatile uint32_t r5cp_n = 0, r5cp_busy = 0, r5cp_lkfail = 0;
/* FX234 (FX233 [M]: TTL timeout −2 / mozaika): za REC RD pripojit na read conn 1 az v e11 a jen kdyz TTL (mlv_lite mlvl_ttl[0]) nebezi — jinak cekat (≤ STOP + 22 ms),
 * pak snimek bez RD (H_CONN); RD vynechat, kdyz uz probehl slurp N+1 do tehoz bufferu, ze ktereho bychom cetli (H_BUF). Casova osa REC: prvnich 40 STOPu + posl. 8. */
/* FX235: za REC RD az po slurpu — ❌ FX235 [M] nepomohl (slurp dal 3,5–4,6 ms, ch4 nedopisuje) ⇒ FX236 0; U13: paka r5_aslr a jeji vetev odstraneny. */
/* FX236 (user „ochrana RAW + lehci O4“): za REC s R5 — kdyz ML chce prearmovat ch4 (slurp) a ch4 jeste pise predchozi snimek, pockat (max 2 ms), at se bezici kanal
 * neprearmuje (FX233–235 [M]: snimek po neuplnem = smeti 9–61 r. ⇒ nekomprimovatelny ⇒ TTL timeout). Meri i zpozdeni ch4 (jak moc sbernice nestiha). */
/* U13: paka r5_c4p (1) ⇒ konstanta. */
static volatile uint32_t r5_c4w = 0, r5_c4wsum = 0, r5_c4wmax = 0, r5_c4wto = 0;
/* FX272 (FX271 [M] 20.10. 3.3K 2.39 klip 3): RD #29 16 ms ⇒ komprese pustena terminem behem RD ⇒ ch4 #30 jen 1666/1776 r. i po 2 ms cekani ⇒ ML prearmoval ZIVY ch4
 * (ConnectWriteEDmac(4,0)+Start bez kontroly) ⇒ cesta ze senzoru zvisla: ch4 bezi s 0 r. pri kazdem STOPu az do konce (197/227), klip i nahled zamrzle i po REC
 * (= zamrz #8 typ B [M FX58/59]). Po timeoutu cekani ch4 zrusit (≤ 200 us), jako FX59 mimo REC. U13: paka r5_c4ab (1) ⇒ konstanta. */
static volatile uint32_t r5_c4abn = 0, r5_c4abf = 0;
static volatile uint32_t r5_xoffn = 0;
/* FX241 (FX234–240 [M]: 7/7 visicich kompresi bezelo jeste pri dalsim STOP, 0 z ostatnich): kdyz TTL pri STOP za REC bezi, v dalsim snimku NIC do C0F37/C0F08 —
 * rollback bez 08060/37270/08070, latch bez e2_hookA (snimek a1 vynechan, SSLT zive), lean W ne, bez rezervace. U13: paky r5_ttlg a r5_xoff (FX240, 1) ⇒ konstanty. */
static volatile uint32_t r5_skipn = 0, r5_lskip = 0, r5_rbskip = 0, r5_ttlstop = 0;
/* REC s nahledem — rozpocet RD → komprese (TTL) za snimek (memory HLAVNI_POZNATEK_169_Full_REC_plynule_priorita_komprese_2026_10_23.md, FX309–FX327):
 * - Komprese nikdy nebezi soubezne s nasim RD (sdileny read conn 1; prekryv = poskozeny zaznam [M FX309, FX319]): termin (r4b_tick) se odklada po 1 ms (max R5_DLMAX)
 *   do konce RD nebo dalsiho STOP. Zaseknuty RD (ukazatel kanalu 2 ms beze zmeny) se zrusi a komprese jede hned [M FX322–FX324: stoji vzdy na vystupnim radku 41];
 *   termin za REC nejpozdeji STOP + R5_DLSTK, aby komprese po zruseni stihla dalsi STOP.
 * - Politika klipu REC s nahledem (r5_fsc = keep z PREPARING; memory HLAVNI_POZNATEK_Full_ostry_K5_REC_plynule_FS5_FS6_2026_11_12.md,
 *   research_2026_11_12_vsechny_1x1/SYNTEZA.md), ve vsech 1x1 vcetne ES2:
 *   (1) compress_task nad Evf od cekani na RD do TTL_Start (lvfix_ttl_prio → mlv_lite cprio_*) — jinak ceka ~1 ms na Evf [M FX321];
 *   (2) FS5: nad Evf i ocas komprese (TTL_Stop/Finish, lvfix_ttl_keep) ⇒ SW konec ~0,75 ms po HW, pred dalsim STOP [M FX597 → FX600: bez nahledu 30 → 1,5 %];
 *   (3) FS6: bezi-li pri STOP komprese predchoziho snimku, o a1 rozhodne az latch (e2_hookA, ~STOP + 2,4 ms; r5_ltdp): TTL dobehla ⇒ a1 normalne (RD az po
 *       ocasu), nedobehla ⇒ bez a1 (FX241) a rezervace komprese se uvolni hned [M FX601: bez nahledu 0, a1 v latchi 11/11].
 *   HW brana FX322 (a1 propustit pri HW konci komprese + stop vstupu C0F371F0/C0F375A0) odstranena v UK14: v K5 visela [M FX596 Compression error + ASSERT],
 *   jinde riskantni (Half 3/111, K9 neuplne po propusteni ×4,8); od FS7 (FX602) nebezela v zadnem klipu. Paky r5_cpt, r5_ltd, r5_fsa (FX600–FX605) ⇒ konstanty. */
#define R5_DLMAX 45u      /* ms: odklad terminu komprese, dokud RD bezi (fakticky do STOP, ktery odklad nuluje) */
#define R5_CPRIO 0x0E     /* priorita compress_task od cekani na RD do TTL_Start (Evf 0x0F, mlvl_cprio 0x10) */
#define R5_DLSTK 10000u   /* us: termin komprese za REC nejpozdeji STOP + 10 ms (bezny RD konci do ~7,7, max 10,1 ms [M FX172]) */
static volatile uint32_t r5_cpbn = 0, r5_hws = 0, r5_hwr = 0, r5_hwsmax = 0, r5_hwl = 0, r5_hwlr = 0, r5_hwp = 0;   /* sonda: dotazy na prioritu; HW konec komprese pri STOP / latchi */
/* sonda zaseknuteho RD: [0] start RD po STOP us, [1] latch, [2] START (10 us), [3] ctx+0x3C pri startu RD, [4] posun kanalu RD pri terminu (B), [5] posun ve STOP / pri zruseni,
 * [6] kanal RD bezi, [7] zrusen, [8]/[9] ch 0x13/0x14 bezi, [10] zdroj RD, [11] snimek v klipu, [12] ch4 bezi, [13] zapis ch4 vuci cili slurpu, [14] cil slurpu */
#define R5H_N 4
#define R5S_N 4
static volatile uint32_t r5s_a[R5S_N], r5s_c[R5S_N], r5s_x = 0;   /* sonda: zdroje RD za REC (az 4 ruzne adresy + pocty, x = dalsi) */
static volatile int32_t r5h[R5H_N][15]; static volatile uint32_t r5h_n = 0, r5h_k = 0, r5h_p = 0, r5_vdrd = 0, r5h_ptr = 0, r5h_same = 0;
static void r5h_note(void);
static void r5h_stop(void);
static volatile uint32_t r5_rdstkn = 0;
static uint32_t r5h_stuck(void);
static volatile uint32_t r5_ttlq[4], r5_dlremax = 0, r5_dlstop = 0, r5_dlrd = 0, r5_gn = 0, r5_gs = 0, r5_gmax = 0, r5_g1 = 0;
/* FX243 (FX242 [M]: komprese pustena terminem 4× ⇒ TTL bezel pri dalsim STOP 4× ⇒ dalsi snimek bez a1): termin pocitat od dalsiho STOP (41 700 us), ne od dalsiho RD
 * (44 600, z doby pred FX241) ⇒ komprese pustena terminem skonci pred STOP. U13: paka r5_dlb ⇒ konstanta R5_DLB (us). */
#define R5_DLB 41700u
/* P25 (29.10., crop_rec Frame rate 25 v Crop mood 1x3 / 1x1 — memory research_2026_10_29_25p/IMPLEMENTACE.md): crop_p25 = kod aplikovany pri startu LV
 * (0 = 23.976, 1 = 1x3 25,000 (v1.0 VYP, crop_rec p25_cap), 3 = 1x1 33K A 480 / B 2000 + cteni 1712 r.), _req = volba, crop_p25_sub = zapisy casovace B 25p v haku crop_rec.
 * RC13: TEST paka A367 (kod 2, crop_p25a) odstranena v crop_rec i zde.
 * 1x1 25p: snimek 40 000 us misto 41 713 (472 × 2121 / 24) ⇒ terminy R5 od STOP (R5_DLB, R5_TTLMAX) o P25_X5_DT drive; 1x3 tyto terminy nema. */
extern int crop_p25 __attribute__((weak)), crop_p25_req __attribute__((weak));
#define P25_X5_DT 1713u
static inline uint32_t p25_dt(void) { return (&crop_p25 && crop_p25 == 3) ? P25_X5_DT : 0u; }
static volatile uint32_t r5_dlbe = R5_DLB;   /* P25: R5_DLB − p25_dt() pro tento klip (PREPARING) — hak STOP x5 cte jen tuto promennou (kod haku beze zmeny velikosti) */
#define R5_DLMIN 8500u   /* FX246: termin nikdy pred koncem RD (~7,8 ms); 16:9 vzorec 5 874 (U13: paka r5_dlmin ⇒ konstanta) */
static inline uint32_t r5_ttl_on(void) { return (&mlvl_ttl[0] != 0 && mlvl_ttl[0]) ? 1u : 0u; }   /* komprese (SW) bezi ⇒ brani a1 / RD (FX241, FX234) */
/* FX238 hlidac TTL (FX236 [M]: komprese #5 visela, prestoze RAW snimku byl cely a nas RD skoncil pred jejim startem): kdyz TTL za REC bezi > 36 ms, 2 snimky stavu
 * (A ve STOP, B o 3 ms pozdeji): TTL cteni 0x19 / zapis 0x11 (stav, prectene/zapsane B, delka), nas RD 0x2A, ch4, kopie 0x1D/0x21, SSLT ch13/14, DSUNPACK 08060, krizovy 37270.
 * Vstup stoji (0x19 ukazatel se nehybe, 0x11 pod limitem) ⇒ TTL nedostava data; vystup na konci bufferu ⇒ preteceni (nekomprimovatelne). Jen cteni MMIO. */
#define R5W_N 3u
static volatile uint32_t r5w_n = 0, r5w_id = 0xFFFFFFFFu, r5w_k = 0, r5w[R5W_N][16];
static volatile uint32_t r5_cpend = 0, r5_tfl = 0, r5_tw = 0, r5_twmax = 0, r5_rdskip = 0, r5_bufskip = 0, r5_tear = 0, r5_slrn0 = 0, r5_slrnrd = 0, r5_trn = 0, r5_tprev = 0;
#define R5_TRN 48u
static volatile uint32_t r5_tear_st = 0, r5_ttlp = 0;   /* FX257: roztrzene bez behu TTL od minuleho RD (= konec klipu, komprese uz nebezi) — pasivne */
typedef struct { uint16_t sl, c4, rg, re, ts, te, c4r, hw, c4e, kc, st, la; uint8_t fl, x, n7, a7, ds, sd, x3; } r5t_t;   /* FX314P: st/la = Canon START (C0F42000=1) / latch (C0F380F0=0) po STOP (10 us); ds = STOP hak − ISR ch4 (10 us); sd = doba naseho STOP haku (10 us); x3 = ctx evfReadOutDone: 1 +3C pri kopii LCD (po VD), 2 +38 pri kopii, 8 +38 ve STOP haku, 0x10 aw7_dl vynuloval, 0x20 +3C uz pri START haku (FX317), 0x40 +3C pri startu RD (FX317), 0x80 ctx neovereny */   /* FX312: kc = konec kopie R na LCD po STOP (10 us), n7 = pocet AW7 (sada pyramidy) od minuleho RD, a7 = AW7→RD (0,1 ms); FX309: c4e = radky ch4 noveho snimku pri KONCI RD; casy po STOP v 10 us (0xFFFF = nic), c4 = radky ch4 pri STOP; FX303: c4r = radky ch4 noveho snimku pri startu RD, hw = start RD − posledni ISR dokonceni ch4 (HW konec snimku; 10 us); fl: 1 TTL bezi pri dalsim STOP,
                                                                              * 2 RD vynechan (TTL), 4 RD vynechan (buffer), 8 roztrzeny (slurp do cteneho bufferu behem RD), 16 RD cekal na TTL, 32 RD cekal na slurp (FX235), 64 ch4 bezi pri STOP, 128 rewind */
static r5t_t r5_tr[R5_TRN];
static inline r5t_t *r5_tre(uint32_t i) { return &r5_tr[i < 40u ? i : 40u + ((i - 40u) & 7u)]; }
static inline r5t_t *r5_trc(void) { return (r5_keep && r5_trn) ? r5_tre(r5_trn - 1u) : 0; }
/* FX633 KC1 (memory research_2026_11_14_4k_rec B §6 V0 bod 2): celoklipove citace REC s nahledem (R5T vzorkuje jen 40 + 8 snimku) — jen RAM a casy, ktere
 * existujici haky uz maji (zadne MMIO cteni navic, nic v crop_rec engio haku). Klip = PREPARING (nulovani v r0_rec_cbr) .. STOPPED (radek „KC1“ v kitu).
 * kc_c: [0] DeadLine (+3C po VD pri kopii LCD, x3 & 1), [1] neuplny (ES2b / CB1 abort) s DL v predchozim intervalu, [2] neuplny bez DL, [3] neuplny bez kopie / ctx
 *       (DL neznamy), [4] komprese zmerene, [5] c > 0 (konec SW pres STOP), [6] komprese nezmerene (2 dokonceni v 1 intervalu), [7] RD n, [8] RD soucet us, [9] RD max us
 * c = SW konec komprese − nejblizsi STOP (us): kc_ch[14] kose < −2,0 | −2,0 … +1,0 po 0,25 ms | ≥ +1,0; H = ISR ch4 → START: kc_hh[8] < 3,5 | 3,5 … 5,0 po 0,25 | ≥ 5,0 ms. */
static volatile uint32_t kc_c[10], kc_ch[14], kc_hh[8], kc_tid = 0, kc_sp = 0;
static volatile int32_t kc_cmax = -100000;
static inline void kc_ab(const r5t_t *pe) { if (!pe || (pe->x3 & 0x80u) || pe->kc == 0xFFFFu) kc_c[3]++; else if (pe->x3 & 1u) kc_c[1]++; else kc_c[2]++; }   /* neuplny k+1 vs DL(k) */
static inline void kc_cnote(int32_t c) { kc_c[4]++; if (c > 0) kc_c[5]++; if (c > kc_cmax) kc_cmax = c; kc_ch[(c < -2000) ? 0 : (c >= 1000) ? 13 : 1 + (c + 2000) / 250]++; }
static inline void kc_hnote(uint32_t h) { kc_hh[(h < 3500u) ? 0 : (h >= 5000u) ? 7 : 1 + (h - 3500u) / 250u]++; }
/* FX314P (memory research_2026_10_22_lehci_full_rec/E_AW7_OB_SNIMEK.md) [M FX312 R5T]: za REC 3.3K 16:9 Full chybi AW7 (sada pyramidy) ob snimek a predpovida to
 * hw(k) ≥ ~4,0 ms (start RD po ISR ch4) ⇒ podezreni Blanking DeadLine [R]: VD CBR FF16AB00 nastavi ctx+0x3C, kdyz evfReadOutDone FF16C1F4 jeste bezi (ctx+0x38 = 1,
 * C218 → C56C), a pristi evfReadOutDone na C240 preskoci prideleni sad 7–0xB (AW7) ⇒ develop cte starou sadu. NotifyHeadErrorCBR FF16AB64 dava totez bez podminky.
 * Pasivne (jen cteni RAM ctx [M FX140 0x006A2B90, overeni +0x30 4 / +0x40 0x14] a casy v existujicich hacich): kdy konci handler (START/latch) vuci ISR,
 * kolik z toho je nas STOP hak, zda je +0x3C nastaven po VD ⇒ shoda s chybejicim AW7 v dalsim snimku. */
/* FX316 [R ROM 22.10.]: ctx se meni beh od behu (X5TSUM 0x6A2B1C..0x6A2EB8; FX315 pevna 0x6A2B90 neovereno 260/260). VD CBR FF16AB00 registruje ff16c588/ff16b3e0
 * pres ff33126c(handle, cbr, priv = ctx) → ff33f9b4: tabulka 0x5670C, 5 × {cbr, priv} ⇒ ctx = priv polozky s cbr FF16AB00 (jen cteni RAM). Overeni pro zapis (aw7_dl):
 * +0x30 == 4 [M FX140, vsechny x5 rezimy]. */
#define EVF_CBRT 0x0005670Cu
static volatile uint32_t evf_ctx = 0, evf_ctx_m = 0;   /* evf_ctx_m = pocet polozek s cbr FF16AB00 (ocekavano 1; vic = mozna stara registrace ⇒ ctx 0, nic nepsat) */
static uint32_t evf_ctx_find(void)
{
    uint32_t r = 0u, m = 0u;
    for (uint32_t i = 0; i < 5u; i++) { const uint32_t c = MEM(EVF_CBRT + 8u * i), p = MEM(EVF_CBRT + 8u * i + 4u);
        if (c == 0xFF16AB00u) { m++; if (p >= 0x1000u && p < 0x20000000u && !(p & 3u)) r = p; } }
    evf_ctx_m = m;
    return m == 1u ? r : 0u;
}
#define EVF_CTX evf_ctx
static inline uint32_t evf_ctx_ok(void) { return evf_ctx != 0u; }
/* FX316 aw7_dl (kazdy klip ES2 [M FX316 sude klipy AW7 40/40, vynulovano 103/140, bez zamrzu]): ve FX315 [M] dalsi snimek bez AW7 ⇔ H = ISR ch4 → Canon START ≥ ~3,7 ms (VD prisel, kdyz handler
 * jeste bezel ⇒ Blanking DeadLine nastavil +0x3C ⇒ pristi handler na C240 preskoci prideleni sad 7–0xB). V a1 cte SSLT nas RD z RAM po STARTu (ne zivy senzor) ⇒ pro
 * nasi cestu je preskoceni plane [O, vyzkum E]. Po kopii R (~16 ms po STOP, po VD, pred dalsim handlerem): +0x3C == 1, +0x38 == 0, H ≥ AW7_HMIN (DeadLine, ne HeadError
 * pri vcasnem konci handleru) a +0x30 == 4 ⇒ +0x3C = 0 (pod cli). Pocitadla: vynulovano / ponechano (H < AW7_HMIN = podezreni HeadError) / ctx neovereny. */
#define AW7_HMIN 350u   /* 10 us (3,5 ms) */
static volatile uint32_t aw7_act = 0, aw7_clr = 0, aw7_keep = 0, aw7_nv = 0;
/* FX316 vzorkovane casy (kazdy 4. snimek klipu ES2, jinak 0 cteni hodin): kolik z okna ISR→START je nase */
static volatile uint32_t es2_ref_req = 0;   /* FX316: reference FX306 (slot celeho snimku) vzorkovat az v uloze kopie */
static volatile int32_t es2_ref[4];   /* FX316: predbezna deklarace (definice u FX306) */
static void es2_rsample(volatile int32_t *q, uint32_t base, int32_t c4);
/* FX316/FX327 AWT (mereni casu nasich haku v okne STOP→START) — CZ1 (16.11.): mereni pryc; UK24: i citace awt_* (kit tiskne 0). Archiv: tag diag-archiv-2026-11-16. */
/* FX317 G1 (memory research_2026_10_22_169_plynule/G1_NAS_KOD_V_HANDLERU.md) [M FX316 R5T 4 klipy + vzorky klipu 3]: za REC ES2 RD startuje 0,2–0,35 ms po nasem
 * START haku, ale 0,7–0,95 ms, kdyz START hak prisel ≥ ~4,03 ms po ISR ch4 (12/42 snimku klipu 3) ⇒ RD 4,8–5,2 ms ⇒ ch4 prijde o radky; handler konci po VD ⇒ DeadLine.
 * Nase cast okna STOP→START [M klip 3]: engio hak ~148 volani × ~2,9 us (s merenim) = ~0,43 ms, e2_hookA 0,05, STOP hak 0,11; e2_hook (pred zapisem START) ~0,11 [M CZ9 mimo REC].
 * [R] _EngDrvOut FF290C80 = zapis + stin; shamem_read FF290D1C = 1 cteni stinu (levne); SSLT_DRV_Start FF344F84: p1/p2 0x2D324+0x24/+0x28 cte ff509c6c PRED zapisem
 * C0F42000=1 (⇒ e2_hookA pri latchi musi zustat synchronne, pravidlo 7), pak 11 zapisu ff507ad4 a StartEDmac 0x13/0x14 ⇒ RD (e11) az po nich.
 * Za REC v klipu ES2 bez diagnostiky v okne STOP→START: otisk RAW zdroje RD (o4_hash, 2 × 24 necachovanych cteni) a v1_stop (ch4 pri STOP) jen mimo REC (FX317 G1). */
static volatile uint32_t g1_hashn = 0, g1_v1n = 0, o4_hon = 0;
static volatile uint32_t g1_hn = 0, g1_h35 = 0, g1_h37 = 0, g1_h40 = 0, g1_hmax = 0, g1_rdn = 0, g1_rd45 = 0, g1_rd48 = 0, g1_rdmax = 0;   /* FX317: H a RD po ISR ch4 pres cely klip */
static volatile uint32_t aw_ag = 0, aw_d1 = 0, aw_d0 = 0, aw_ok = 0, aw_nv = 0;   /* FX314P: +3C(k) vs AW7(k+1): shoda / 3C ale AW7 / bez 3C bez AW7 / oboji ok / ctx neovereny */
static inline uint16_t r5_t10(uint32_t t, uint32_t t0) { uint32_t d = t - t0; return (d < 655340u) ? (uint16_t)(d / 10u) : (uint16_t)0xFFFFu; }
#define R5_RCH 0x1Du
#define R5_WCH 0x21u
static struct LockEntry *r5cp_lk = 0;
static volatile uint32_t o4_r1bad = 0, o4_cur = 0, o4_barm = 0, o4_bsrc = 0, o4_sb = 0, o4_bfr = 0, o4_tA = 0, o4_bgap = 0, o4_rawb = 0, o4_rbn = 0;
static volatile uint32_t o4_nfr = 0, o4_nA = 0, o4_nB = 0, o4_nBd = 0, o4_bskip = 0, o4_unf = 0, o4_geo_bad = 0, o4_cpdv = 0, o4_rb[7];
static volatile int32_t o4_c4[2][3];      /* ch4 (ML slurp snimku N+1) pri CBR RD: [0] konec bloku A (R2), [1] konec RD — radek RAW: posl., min, max */
static volatile uint32_t o4_c4n[2][2];    /* pocet vzorku (ch4 bezi), ch4 necinny */
static volatile uint32_t o4_pyn[5], o4_pyskip = 0, o4_job[5];   /* FX186: presmerovani sel 7..B (AW + GR) na uroven, mimo pool; job[0..4] developu pri AW sel 0xD (readback) */
/* FX187 RAW2 (memory research_2026_10_16_raw2/SYNTEZA.md): druhy RAW buffer = mlv_lite fullsize_buffers[0] (pasivni export, 11 372 816 B pri 3.3K 14 b; mimo REC necinny).
 * v1_stop (STOP x5): r2_done = cil posledniho slurpu (hotovy snimek N); slr_hook: slurp N+1 do r2_done ^ 1 (jen z vychoziho RAW1, !REC, a1, 1639); e2_hook_in: RD z r2_done.
 * Nezavisle na poradi slurp × e2_hook_in (0,3–0,7 ms, nezaruceno). RAW2 plati az po 1. celem zapisu (r2_ok bit 1). Paka raw2_on (.data). */
extern volatile uint32_t __attribute__((weak)) mlvl_fs0, mlvl_fs0_sz, mlvl_fs0_gen;
static const uint32_t raw2_on = 1;
static volatile uint32_t r2_act = 0, r2_fs = 0, r2_gen = 0, r2_tgt = 0, r2_done = 0, r2_wr = 0, r2_ok = 1, r2_n[2], r2_skip = 0, r2_inv = 0, r2_rd[2];
static volatile uint32_t o4_c4x[2];   /* FX187: ch4 pri CBR RD mimo cteny buffer (= RAW2 funguje) */
/* FX188 recon: kopie POZDNI (A, z e2_hook_in snimku k+1 = FX185–187) a CASNA (B, HP casovac po AW sel 0xD developu k, hned po konci zapisu);
 * FX189 produkt = CASNA (o4_ck 1 v kazdem sezeni O4); U13: ABAB paka o4_ckab odstranena;
 * citace: start kopie po AW, rezerva konec kopie → GetRead (LCD) tehoz bufferu, zavod (GetRead behem kopie do nej), bez kopie (GetRead bufferu bez cerstve kopie);
 * otisk RAW zdroje RD pri startu (e2_hook_in) a konci RD (CBR): zmena = buffer prepsan behem cteni (trhlina RAW) — zvlast RAW1 / RAW2. */
static volatile uint32_t o4_ck = 0, o4_cpbuf = 0, o4_cpend_buf = 0, o4_cpend_t = 0, o4_race = 0, o4_nocp = 0, o4_mgmin = 0xFFFFFFFFu, o4_mgmax = 0;
static volatile uint32_t o4_csmin = 0xFFFFFFFFu, o4_csmax = 0, o4_epo = 0, o4_etaw = 0, o4_etry = 0, o4_etmax = 0, o4_eto = 0, o4_erun = 0, o4_ekick = 0, o4_midl = 0;
static volatile uint32_t o4_h0 = 0, o4_hsrc = 0, o4_rch[2], o4_rsm[2];
/* FX190 recon „obcasne trhnuti“: vadny snimek O4 = RD do STOP neohlasil konec (o4_unf). Zaznam (max 12 za zapnuti) + radek do BOOTFIX hned z rl_task. */
typedef struct { uint32_t t, fr, age, st, rds, rdp, src, c13, c14, to, hpr, sl, cpb, rw, tk, t1, xs, old, dd, hb; } o4ev_t;   /* FX256: + e11 tiky / 1. tik / tiche / stare, HPTimer zahozeno v snimku, bity */
static o4ev_t o4_ev[12];
static volatile uint32_t o4_evn = 0, o4_evp = 0, o4_thk = 0, o4_hpr = 0, o4_sl0 = 0, o4_rwn = 0, o4_rwunf = 0, o4_rwage = 0, o4_rwrd = 0, o4_hpbad = 0;
static void o4_rwnote(void)   /* FX190: e6_rewind v 1639 (ch13/14 bezi pri SSLT stop) — kdy a zda RD bezel */
{
    o4_rwn++; o4_rwage = (uint32_t)get_us_clock() - o4_thk; o4_rwrd = MEM(0xC0F30A00u) & 1u; if (o4_barm) o4_rwunf++;
}
static volatile uint32_t a1t_zb = 0, a1t_zb_t0 = 0, a1t_nzb = 0, a1t_nzbg = 0;   /* FX179: cerno pri prechodu cely zaber → 5× (od lupy do crop_zm_done + 200 ms) */   /* FX176: a1t_ninv = cerny snimek zahozen (LV vypnuto) */   /* FX174: a1t_nclr = cerne prave pulky (zive faze 1636) */
/* FX252 (18.10.) rozklad kopie R bloku O4 (user FX251 1x1: „prava strana obcas zpomali + horizontalni trhnuti jen vpravo“; FX251 [M] stara/zavod/bez kopie ~1 %,
 * delka kopie max 128 ms): kick → probuzeni ulohy (wake) → zamek (lock) → EDMAC start → CBR (edma) → uloha si vsimne (post). Zavod pri GetRead rozdelen na PRAVY
 * (EDMAC jeste bezi = trhnuti) a POZDNI PROBUZENI (EDMAC hotov, uloha jeste ne = obraz OK, artefakt FX188); bez kopie: zadana (nedokoncena) / nezadana.
 * Jen cteni casu a citace, nic nemeni (pasivni). */
static volatile uint32_t x5cp_cbr_t = 0, o4_cbr_buf = 0, o4_race_t = 0, o4_race_l = 0, o4_nocp_k = 0, o4_nocp_s = 0, cpx_kaw = 0;
static volatile uint32_t o4_race_tm = 0, cpx_menu = 0;   /* FX256: pravy zavod pri otevrenem ML menu (FX253 S1 114 zavodu = hlavne menu) */
/* FX258 recon „prava cast uskoci uprostred“ (user FX257 za REC; zavod/skip/stara s tim nekoreluji): po kazde kopii R (O4) pasivne
 * (1) predcasny kick: develop do bufferu b psal i PO kicku (ch 0x0A bezi / ukazatel se pohnul uvnitr b) ⇒ R blok z predchoziho obsahu b (o 2 snimky stary);
 * (2) sev L/R: Y posledniho sloupce bloku A (B cpw−1) proti 1. sloupci R (B cpw+1), radky 8..h−8 po 8; zaklad = sousedni sloupce uvnitr pulek;
 *     nejlepsi svisly posun R −3..+3 r. ⇒ skok = sev ≥ 3× zaklad a ≥ 6/vzorek. Mimo REC / REC zvlast; kruh 12 poslednich skoku. ~0,6k necach. cteni na kopii. */
static volatile uint32_t cpk_p = 0, cpk_run = 0;
/* FX261 JAS (research_2026_10_19_jas_rec, fork): za REC odbocka 0x10 ⇒ nahled 0,65× [M FX157] ⇒ zisk SSLT C0F42748 (0x400 = 1,0; za Shrekem, RAW pro MLV netknuty)
 * = round(0x400·g_reg) v REC rezimu O4, zpet pri odchodu. Kalibracni ABAB po klipech (liche ON, sude OFF); pasivne Y bloku A developu (mrizka 16×16):
 * prumer + tma (prumer 8 nejnizsich) — 24 sn. pred REC vs sn. 48–72 za REC.
 * U13: zapis 42748/42744 (paka jas_ab, vychozi 0 = nikdy nepsat) odstranen — FX275 rozhodnuto; zustava jen pasivni mereni (g_reg, Y bloku A, stin 42748).
 * Historie paky jas_ab: FX275: 0 (FX272 [M] ON 0,935 = OFF 0,935 ⇒ 42748 bez ucinku na merenem Y) */   /* FX270: 3 = liche klipy 42748 = 0x380, sude nic (cista zakladna pred REC rezimem) */   /* FX263: 2 = test ucinku (klip 1 42748 = 0x800 ×2, klip 3 42744 = +1 EV, 2/4 nic); 1 = g_reg ABAB (FX261/262 [M]: g 1,112, ON 0,938 / OFF 0,974 ⇒ nerozhodne) */
static volatile uint32_t jas_g = 0, jas_w = 0, jas_rb = 0, jas_klip = 0;
static volatile uint32_t jy_pre[24], jy_pret[24], jy_pn = 0, jy_recn = 0, jy_rs = 0, jy_rt = 0, jy_rk = 0, jy_ps = 0, jy_pt = 0;
/* FX267 recon „za REC malinko tmavsi po stisknuti“ (FX266 [M] OFF klip 1 0,807 / klip 2 1,00): Y×10 po 0,5 s (12 sn.) — 6 binu pred REC, 16 binu (8 s) za REC. */
static uint32_t jt_pre[6], jt_pfz[6], jt_racc[16], jt_rn[16], jt_acc = 0, jt_an = 0, jt_pi = 0;
static uint32_t jb_pre[6], jb_pfz[6], jb_racc[16], jb_acc = 0;   /* FX268: totez pro dolni pulku bloku A (P/H ⇒ jas dole?) */
static volatile uint32_t jrm_t = 0, jrec_t = 0;   /* FX268: cas prvniho REC rezimu (r5_rm) a prvniho snimku za RECORDING ⇒ odstup */
static void jy_note(uint32_t b, uint32_t pitch, uint32_t cpw, uint32_t h)   /* z kopie R (uloha): Y bloku A po kopii */
{
    if (!b || h < 64u || cpw < 64u) return;
    uint32_t sum = 0, sumb = 0, lo[8]; for (int i = 0; i < 8; i++) lo[i] = 255u;
    for (uint32_t r = 0; r < 16u; r++) { const volatile uint8_t *rw = (const volatile uint8_t *)(b + (16u + r * ((h - 32u) / 16u)) * pitch);
        for (uint32_t c = 0; c < 16u; c++) { const uint32_t y = rw[1u + 2u * (8u + c * ((cpw / 2u - 16u) / 16u))]; sum += y; if (r >= 8u) sumb += y;
            if (y < lo[7]) { int k = 7; while (k > 0 && lo[k - 1] > y) { lo[k] = lo[k - 1]; k--; } lo[k] = y; } } }
    uint32_t t = 0; for (int i = 0; i < 8; i++) t += lo[i];
    const uint32_t ym = sum * 10u / 256u, tm = t * 10u / 8u, yb = sumb * 10u / 128u;   /* Y × 10; FX268 yb = dolni pulka */
    if (!r5_rm) { jy_pre[jy_pn % 24u] = ym; jy_pret[jy_pn % 24u] = tm; jy_pn++; jy_recn = 0;   /* FX270: zakladna pred REC REZIMEM (FX269: tmavnuti od PREPARING) */
        jt_acc += ym; jb_acc += yb; if (++jt_an >= 12u) { jt_pre[jt_pi % 6u] = jt_acc / 12u; jb_pre[jt_pi % 6u] = jb_acc / 12u; jt_pi++; jt_acc = 0; jb_acc = 0; jt_an = 0; } return; }   /* FX267; FX268 dolni */
    if (jy_recn == 0u) { jrec_t = (uint32_t)get_ms_clock(); for (uint32_t i = 0; i < 6u; i++) { jt_pfz[i] = (jt_pi >= 6u - i) ? jt_pre[(jt_pi + i) % 6u] : 0u; jb_pfz[i] = (jt_pi >= 6u - i) ? jb_pre[(jt_pi + i) % 6u] : 0u; } for (int i = 0; i < 16; i++) { jt_racc[i] = 0; jt_rn[i] = 0; jb_racc[i] = 0; } }   /* FX267: zmrazit pred-REC biny */
    if (jy_recn / 12u < 16u) { jt_racc[jy_recn / 12u] += ym; jb_racc[jy_recn / 12u] += yb; jt_rn[jy_recn / 12u]++; }   /* FX267; FX268 */
    if (jy_recn == 0u) { uint32_t a = 0, bb = 0, n = jy_pn < 24u ? jy_pn : 24u; for (uint32_t i = 0; i < n; i++) { a += jy_pre[i]; bb += jy_pret[i]; } jy_ps = n ? a / n : 0; jy_pt = n ? bb / n : 0; jy_rs = 0; jy_rt = 0; jy_rk = 0; }
    jy_recn++;
    if (jy_recn >= 48u && jy_recn < 72u) { jy_rs += ym; jy_rt += tm; jy_rk++; }
}
static void jas_step(void)   /* ze slr_hook (synchronne, jako odbocka 37014); U13: jen pasivni mereni, nic nepise */
{
    if (!x5a1_on || !x5_o4(x5_wm)) return;
    if (!r5_rm) {
        if (!RECORDING) {   /* g_reg ze zive cesty 0x12 tesne pred REC (× 1000) */
            const uint32_t s30 = (uint32_t)shamem_read(0xC0F08030u) & 0xFFFFu, s24 = (uint32_t)shamem_read(0xC0F08024u), sae4 = (uint32_t)shamem_read(0xC0F37AE4u) & 0xFFFFu;
            if (s30 && sae4) jas_g = (uint32_t)(((uint64_t)s30 * ((s24 & 0x100u) ? 2u : 1u) * sae4 * 1000u) / (4096u * 512u));
        }
        jas_w = 0; return;
    }
    if (jas_w) return;   /* tento klip uz zaznamenan */
    jas_w = 1; jas_klip++; jrm_t = (uint32_t)get_ms_clock();   /* FX268: 1. snimek REC rezimu */
    jas_rb = (uint32_t)shamem_read(0xC0F42748u);   /* stin 42748 (pasivne) */
}
/* FX259 oprava (FX258 [M]: za REC 37 kicku kopie R 1 ms po AW, z toho 37 „predcasne“ a VSECH 7 skoku svu L/R; user „17. s“ = skok t 269010):
 * 1. dotaz o4_etick projde, protoze ukazatel ch 0x0A STOJI na konci bufferu b z developu o 2 snimky driv (develop k jeste nezacal). Ted: kdyz se ukazatel
 * od AW nepohnul a develop nebyl viden bezet, cekat dal (develop k musi probehnout). Paka pk_on (.data) 0 = puvodni podminka. */
static const uint32_t pk_on = 1;
static volatile uint32_t o4_ep0 = 0, o4_estf = 0, o4_estale = 0;
static volatile uint32_t sm_n[2], sm_pre[2], sm_jmp[2], sm_sh[2], sm_k3[2], sm_k8[2], sm_tex[2], sm_jn = 0;
typedef struct { uint32_t t, kaw, seam, base; uint8_t rec, pre, sh, n; } smj_t;
static smj_t sm_j[12];
/* FX269 VLASEK (memory research_2026_10_19_vlasek_lcd): posledni radek, ktery LCD zapise do VRAM, = (posledni radek orezu + nulovy radek)/2 pocitano po bajtech
 * BEZ znamenka [M FX266/267 VRAM 24/24: Y, U, V = polovina radku nad] ⇒ U zaporne chroma (0xEE) → 0x77 = barevny „vlasek“ na spodni hrane letterboxu.
 * Oprava jen vstupem (develop buffer, pravidlo 8): po kopii R zacernit posledni radek orezu LCD (y0 + ch − 1, sloupce x0..x0+cw) ⇒ prolnuti 0 s 0 = cerna.
 * Ztrata 1 radku obrazu (~0,3 %). Paka vl_on (.data) 0 = beze zmeny. */
static const uint32_t vl_on = 1;
static volatile uint32_t vl_n = 0, vl_r = 0, vl_skip = 0;
static void vl_black(uint32_t b, uint32_t pitch, uint32_t h, uint32_t zbot)   /* FX519: zbot > 0 = spodek orezu po zvetseni v kopii (X5HZ), jinak y0 + ch */
{
    if (!vl_on || !b || x5t_w != x5_wm) return;
    const x5rc_t *q = x5rc_find(x5t_w, x5t_rec);
    if (!q || !q->ch || (q->x0 & 1u) || (q->cw & 1u)) { vl_skip++; return; }
    if (zbot) h = zbot + 1u;
    const uint32_t r = zbot ? zbot - 1u : (uint32_t)q->y0 + (uint32_t)q->ch - 1u;
    if (r >= h || r < 2u) { vl_skip++; return; }
    for (uint32_t k = 0; k < 2u; k++) {   /* FX270: 2 radky (FX269 [M] VRAM bot−2 dal ½ radku nad ⇒ 1 radek LCD necte; user „vpravo dole u 3.3K jeste trochu“) */
        volatile uint32_t *p = (volatile uint32_t *)(b + (r - k) * pitch + 2u * (uint32_t)q->x0);
        for (uint32_t i = 0; i < (uint32_t)q->cw / 2u; i++) p[i] = 0u; }   /* UYVY: 2 px = 4 B, cerna se znamenkem = 0 */
    vl_n++; vl_r = r;
}
static void sm_note(uint32_t b, uint32_t pitch, uint32_t cpw, uint32_t h, uint32_t kaw)
{
    const int rc = RECORDING ? 1 : 0;
    const uint32_t p2 = (MEM(0xC0F04A08u) & 0x1FFFFFFFu) | 0x40000000u, r2 = MEM(0xC0F04A00u) & 1u;
    const uint32_t pre = (r2 || (p2 != cpk_p && p2 >= b && p2 < b + 0x880000u)) ? 1u : 0u;
    sm_n[rc]++; if (pre) sm_pre[rc]++;
    if (kaw < 3000u) sm_k3[rc]++; else if (kaw < 8000u) sm_k8[rc]++;
    if (!b || h < 32u || cpw < 8u) return;
    uint32_t seam = 0, base = 0, n = 0, sv[7] = { 0, 0, 0, 0, 0, 0, 0 };
    for (uint32_t y = 8u; y + 8u <= h; y += 8u) {
        const volatile uint8_t *rw = (const volatile uint8_t *)(b + y * pitch);
        const int L = rw[cpw - 1u], Lb = rw[cpw - 3u], R = rw[cpw + 1u], Rb = rw[cpw + 3u];
        seam += (uint32_t)(L > R ? L - R : R - L);
        base += (uint32_t)(((L > Lb ? L - Lb : Lb - L) + (R > Rb ? R - Rb : Rb - R)) / 2);
        for (int k = -3; k <= 3; k++) { const int Rs = ((const volatile uint8_t *)(b + (uint32_t)((int)y + k) * pitch))[cpw + 1u]; sv[k + 3] += (uint32_t)(L > Rs ? L - Rs : Rs - L); }
        n++;
    }
    if (!n) return;
    int bs = 0; for (int k = 1; k < 7; k++) if (sv[k] < sv[bs]) bs = k;
    if (base >= 4u * n) { sm_tex[rc]++; if (bs != 3 && sv[bs] * 4u < sv[3] * 3u) sm_sh[rc]++; }   /* dost textury: posun R o ≠ 0 r. sedi o ≥ 25 % lip */
    if (seam >= 3u * base && seam >= 6u * n) { smj_t *e = &sm_j[sm_jn % 12u]; sm_jmp[rc]++; sm_jn++;
        e->t = (uint32_t)get_ms_clock(); e->kaw = kaw; e->seam = seam; e->base = base; e->rec = (uint8_t)rc; e->pre = (uint8_t)pre; e->sh = (uint8_t)bs; e->n = (uint8_t)(n > 255u ? 255u : n); }
}
static volatile uint32_t cpx_n = 0, cpx_wmax = 0, cpx_lmax = 0, cpx_emax = 0, cpx_pmax = 0, cpx_w5 = 0, cpx_e5 = 0, cpx_p5 = 0;
typedef struct { uint32_t t, wake, lock, edma, post, kaw, fl; } cpx_t;
static cpx_t cpx_w[6];   /* 6 nejhorsich podle kick → CBR */
static void cpx_note(uint32_t wake, uint32_t lock, uint32_t edma, uint32_t post, uint32_t fl)
{
    cpx_n++;
    if (wake > cpx_wmax) cpx_wmax = wake;
    if (wake > 5000u) cpx_w5++;
    if (lock > cpx_lmax) cpx_lmax = lock;
    if (!(fl & 4u)) { if (edma > cpx_emax) cpx_emax = edma; if (edma > 5000u) cpx_e5++; if (post > cpx_pmax) cpx_pmax = post; if (post > 5000u) cpx_p5++; }
    const uint32_t tot = wake + lock + ((fl & 4u) ? 100000u : edma);
    int mi = 0; for (int i = 1; i < 6; i++) if (cpx_w[i].wake + cpx_w[i].lock + cpx_w[i].edma < cpx_w[mi].wake + cpx_w[mi].lock + cpx_w[mi].edma) mi = i;
    if (tot > cpx_w[mi].wake + cpx_w[mi].lock + cpx_w[mi].edma) { cpx_t *e = &cpx_w[mi]; e->t = (uint32_t)get_ms_clock(); e->wake = wake; e->lock = lock; e->edma = (fl & 4u) ? 100000u : edma; e->post = post; e->kaw = cpx_kaw; e->fl = fl; }
}
/* CPS1 (28.10., FX370 [M]: prehravani 1x1 — prenos kopie R 0x19→0x11 trval az 62,8 ms (112× > 5 ms) = cela doba dekodu, zavod pravy 149 ⇒ trha prava pulka;
 * FX343–FX363 vzdy ≤ 3 ms pri stejnem klipu/sade): PASIVNE za prehravani (pml) — dekoder bezel pri startu kopie? a pri 1. probuzeni bez dokonceni
 * snimek stavu: dekoder MEM(0x31318), kanaly 0x19/0x11 (stav + prenesene B), dekoder 0x21/0x2B. Prenos 0 B = kopie nezacala (prostredek drzi nekdo jiny). */
static volatile uint32_t cps_n = 0, cps_d0n = 0, cps_slow = 0, cps_slowd0 = 0, cps_s[8];
/* CPS2 (vyzkum 28.10. research_2026_10_28_prehravac): edmac_get_address = STIN +8 (SetEDmac ho nemusi psat) ⇒ prenesene B vuci znamym adresam kopie;
 * pri 1. blokaci za sezeni jednorazove: bezici kanaly 0x00–0x2F (maska po 16), stin spojeni C0F05000–0501C / 05020–0511C / 05200–0523C, PACK32. */
static volatile uint32_t cps_cn_ok = 0, cps_run[3], cps_cn[88], cps_pk[8];
static const uint32_t cps_pkr[8] = { 0xC0F08090u, 0xC0F08094u, 0xC0F08264u, 0xC0F08268u, 0xC0F08100u, 0xC0F08114u, 0xC0F08398u, 0xC0F082D4u };
static void cps_note(uint32_t d0, uint32_t el)
{
    if (el <= 5000u) return;
    cps_slow++; cps_slowd0 += d0;
    cps_s[0] = el; cps_s[1] = MEM(0x31318u); cps_s[2] = edmac_get_state(0x19u); cps_s[3] = (edmac_get_pointer(0x19u) & 0x1FFFFFFFu) - ((x5cp_src & 0x1FFFFFFFu) + x5cp_x);
    cps_s[4] = edmac_get_state(0x11u); cps_s[5] = (edmac_get_pointer(0x11u) & 0x1FFFFFFFu) - ((x5cp_dst & 0x1FFFFFFFu) + x5cp_x); cps_s[6] = edmac_get_state(0x21u); cps_s[7] = edmac_get_state(0x2Bu);
    if (!cps_cn_ok) {   /* CPS2: jednou za sezeni (uloha kopie, ne hak) */
        cps_cn_ok = 1; cps_run[0] = cps_run[1] = cps_run[2] = 0;
        for (uint32_t c = 0; c < 48u; c++) if (edmac_get_state(c) & 1u) cps_run[c >> 4] |= 1u << (c & 15u);
        for (int i = 0; i < 8; i++) cps_cn[i] = (uint32_t)shamem_read(0xC0F05000u + 4u * (uint32_t)i);
        for (int i = 0; i < 64; i++) cps_cn[8 + i] = (uint32_t)shamem_read(0xC0F05020u + 4u * (uint32_t)i);
        for (int i = 0; i < 16; i++) cps_cn[72 + i] = (uint32_t)shamem_read(0xC0F05200u + 4u * (uint32_t)i);
        for (int i = 0; i < 8; i++) cps_pk[i] = (uint32_t)shamem_read(cps_pkr[i]);
    }
}
/* FX254 KP (18.10. noc): priorita ulohy kopie R ABAB po sezenich a1 O4 — liche sezeni kp_hi 0x15 (nad vsemi ulohami ML 0x16–0x1f, pod compress_task 0x0F),
 * sude kp_lo 0x1a (= FX253). FX252 [M]: EDMAC ≤ 4,9 ms, ale probuzeni ulohy po kicku az 22 ms (> 5 ms u 3–5 % kopii), za REC 4 prave zavody. Na 0x1a bezi
 * menu_task / menu_redraw_task / shoot_task / cls_task / crop_rec cm_overlay (stejna priorita = bez preruseni), nad ni livev_hiprio / focus / audio 0x18,
 * fps 0x17, write_q 0x16. DryOS/ML neumi menit prioritu za behu ⇒ na zacatku sezeni uloha skonci a m0_tick ji vytvori znovu s kp_want.
 * Uloha bezi ~1×/snimek na < 0,5 ms CPU (zamek, SetEDmac, StartEDmac, pak ceka na CBR) ⇒ nikoho nevyhladovi.
 * FX258: vzdy kp_hi — FX257 [M] 0x15 probuzeni max 6,5 / 0x1a 12,6 ms za REC, zavod 0 vs 2/klip; U13: ABAB paka kp_ab odstranena.
 * Pocatecni kp_want/kp_cur = 0x1a (= kp_lo): uloha vytvorena v m0_tick PRED 1. startem sezeni O4 po bootu bezi na 0x1a, start sezeni
 * ji pak restartuje s kp_hi (kp_rst++). kp_lo uz jen oznacuje rameno [0] kumulace v logu FX254 (uloha mimo kp_hi). */
static const uint32_t kp_hi = 0x15;
static const uint32_t kp_lo = 0x1a;
static volatile uint32_t kp_want = 0x1a, kp_cur = 0x1a, kp_nses = 0, kp_rst = 0;
static volatile uint32_t kp_n[2], kp_w5[2], kp_wmax[2], kp_rt[2], kp_nc[2];   /* kumulativne po ramenech [0] kp_lo, [1] kp_hi (z ukoncenych sezeni) */
static void x5cp_rcbr(void *c) { (void)c; x5cp_cbr_t = (uint32_t)get_us_clock(); o4_cbr_buf = o4_cpbuf; x5cp_flag = 1; give_semaphore(x5cp_done); }   /* FX252: cas konce EDMAC + buffer */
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
/* X5HZ (FX517–519, memory research_2026_11_06_x5h_zoom/SYNTEZA.md): 1x1 Full na HDMI 1620 px. FX518 [M]: V filtr inst2 (H → V) ma radkovou pamet 1280 px pro zvetseni
 * I zmenseni (za sl. 1280 vystup = f·radek ⇒ zaluzie) ⇒ V stupen 1:1 (bypass) a cele svisle zvetseni dela tato kopie jako opakovani radku (nejblizsi soused):
 * vzor p zdrojovych → q vystupnich radku, trida A = prvnich nA radku periody po cA = cB + 1 kopiich, trida B = zbylych p − nA po cB (q = nA·cA + (p − nA)·cB).
 * Poradi: R tridy A/B → prava pulka radku y0..y0+H−1 (zdroj vlevo, bez prekryvu), L presun pod vystup (radky y0+H..), L tridy A/B z presunute kopie → leva pulka.
 * Kazdy prenos = 1 EDMAC vzor: yn = periody, xn = radky tridy v periode, ya = yb = opakovani−1 (off1 −W = znovu tentyz radek), off2 = dalsi radek, off3 = dalsi perioda
 * [model R7 = edmac_get_total_size]. Geometrii zachyti x5_te2_tick (x5z_p*), prevezme x5z_tick na hranici restartu; kopie jen pri brane C0F04010 = platno (x5z_gate). */
static volatile uint32_t x5z_p = 0, x5z_q = 0, x5z_y0 = 0, x5z_ch = 0, x5z_H = 0;   /* q > 0 = te2 se zoomem (aktivni geometrie kopie) */
static volatile uint32_t x5z_n = 0, x5z_fail = 0, x5z_err = 0, x5z_bad = 0, x5z_tmin = 0xFFFFFFFFu, x5z_tmax = 0, x5z_tlast = 0, x5cp_o4b = 0;
static volatile uint32_t x5z_gate = 0, x5z_gmis = 0;   /* FX518: brana C0F04010 platna zoomu — kopie ztroji jen kdyz EEKO opravdu bezi s timto platnem (te2 cte jen cmd2) */
static volatile uint32_t r5z_rd = 0, r5z_wd = 0;
/* PH5 (07.11., memory research_2026_11_07_player_hdmi/PREHRAVAC.md): PASIVNE kopie X5HZ za prehravani 1x1 (pml = ML kanaly 0x19/0x11, nikdy na kamere) — snimek citacu
 * pri pripojeni a1 (api_x5_attach 1), za sezeni max cas a pocet kopii > 25 ms (FX370 [M]: prenos 0x19 za dekodu az 62,8 ms), posledni kod chyby. Jen RAM, zadne MMIO. */
static volatile uint32_t pz_s[4], pz_tmax = 0, pz_slow = 0, pz_err = 0, pz_pml = 0;
#define X5Z_DEV_USABLE 8904704u   /* DEVA/DEVB od +0x2000 [K, B §2] */
static void r5z_rcbr(void *c) { (void)c; r5z_rd = 1; }
static void r5z_wcbr(void *c) { (void)c; r5z_wd = 1; if (x5cp_done) give_semaphore(x5cp_done); }
static void r5z_set(struct edmac_info *e, uint32_t yn, uint32_t xn, uint32_t W, uint32_t y, int32_t off1, int32_t off2, int32_t off3)   /* ya = yb, off1a = off1b, off2a = off2b */
{
    memset(e, 0, sizeof(*e)); e->yn = yn; e->xn = xn; e->xa = W; e->xb = W; e->ya = y; e->yb = y;
    e->off1a = (uint32_t)off1; e->off1b = (uint32_t)off1; e->off2a = (uint32_t)off2; e->off2b = (uint32_t)off2; e->off3 = (uint32_t)off3;
}
static int r5z_xfer(uint32_t rch, uint32_t wch, uint32_t s, struct edmac_info *si, uint32_t d, struct edmac_info *di)   /* 0 = cteni i zapis dobehly (CBR), 1 kanal bezi, 2 timeout */
{
    if (edmac_get_state(rch) || edmac_get_state(wch)) return 1;
    r5z_rd = 0; r5z_wd = 0;
    RegisterEDmacCompleteCBR(rch, r5z_rcbr, 0); RegisterEDmacAbortCBR(rch, r5z_rcbr, 0); RegisterEDmacPopCBR(rch, r5z_rcbr, 0);
    RegisterEDmacCompleteCBR(wch, r5z_wcbr, 0); RegisterEDmacAbortCBR(wch, r5z_wcbr, 0); RegisterEDmacPopCBR(wch, r5z_wcbr, 0);
    ConnectWriteEDmac(wch, 6u); ConnectReadEDmac(rch, 6u);
    SetEDmac(rch, (void *)(s & 0x1FFFFFFFu), si, 0x40001000); SetEDmac(wch, (void *)(d & 0x1FFFFFFFu), di, 0x40001000);   /* 16 B/prenos jako r5cp_start */
    StartEDmac(wch, 0); StartEDmac(rch, 2);
    const uint32_t t0 = (uint32_t)get_us_clock();
    while (!(r5z_rd && r5z_wd) && (uint32_t)get_us_clock() - t0 < 100000u) { if (x5cp_done) take_semaphore(x5cp_done, 20); else msleep(1); }
    const int ok = r5z_rd && r5z_wd;
    if (!ok) { AbortEDmac(rch); AbortEDmac(wch); }
    UnregisterEDmacCompleteCBR(rch); UnregisterEDmacAbortCBR(rch); UnregisterEDmacPopCBR(rch);
    UnregisterEDmacCompleteCBR(wch); UnregisterEDmacAbortCBR(wch); UnregisterEDmacPopCBR(wch);
    return ok ? 0 : 2;
}
/* 1 trida: zdroj = radek sr (perioda 0, 1. radek tridy), k radku tridy v periode po c kopiich; cil = radek dr (1. vystupni radek tridy v periode 0) + pulka off; n period */
static int x5z_class(uint32_t rch, uint32_t wch, uint32_t b, uint32_t W, uint32_t P, uint32_t sr, uint32_t dr, uint32_t off, uint32_t n, uint32_t p, uint32_t q, uint32_t k, uint32_t c)
{
    if (!k) return 0;
    struct edmac_info si, di;
    r5z_set(&si, n - 1u, k - 1u, W, c - 1u, -(int32_t)W, (int32_t)(P - W), (int32_t)((p - k + 1u) * P) - (int32_t)W);   /* dalsi radek tridy / skok na dalsi periodu */
    r5z_set(&di, n - 1u, 0u, W, k * c - 1u, (int32_t)(P - W), 0, (int32_t)((q - k * c + 1u) * P) - (int32_t)W);         /* k·c souvislych radku, pak skok periody */
    return r5z_xfer(rch, wch, b + sr * P, &si, b + dr * P + off, &di);
}
/* Zvetseni v bufferu b (radek 0 = b, roztec P, pulka W B): L orez radky y0..y0+ch−1 (vlevo), R orez od radku rb0 + y0 (vlevo) ⇒ radky y0..y0+H−1 (H = ch·q/p) cele.
 * Vraci 0 = OK, jinak 10·krok + kod r5z_xfer (krok 1 R-A, 2 R-B, 3 presun L, 4 L-A, 5 L-B). Sdili ho Z-test (x5z_ztest) i kopie snimku (x5z_copy). */
static int x5z_copy_buf(uint32_t rch, uint32_t wch, uint32_t b, uint32_t W, uint32_t P, uint32_t rb0, uint32_t y0, uint32_t ch, uint32_t p, uint32_t q)
{
    const uint32_t n = ch / p, cB = q / p, nA = q - p * cB, H = ch * q / p, lo = y0 + H;
    int e;
    if ((e = x5z_class(rch, wch, b, W, P, rb0 + y0, y0, W, n, p, q, nA, cB + 1u))) return 10 + e;
    if ((e = x5z_class(rch, wch, b, W, P, rb0 + y0 + nA, y0 + nA * (cB + 1u), W, n, p, q, p - nA, cB))) return 20 + e;
    {   struct edmac_info si; r5z_set(&si, 0u, 0u, W, ch - 1u, (int32_t)(P - W), 0, 0);   /* presun L: prosta kopie (disjunktni — lo >= y0 + ch) */
        if ((e = r5z_xfer(rch, wch, b + y0 * P, &si, b + lo * P, &si))) return 30 + e; }
    if ((e = x5z_class(rch, wch, b, W, P, lo, y0, 0u, n, p, q, nA, cB + 1u))) return 40 + e;
    if ((e = x5z_class(rch, wch, b, W, P, lo + nA, y0 + nA * (cB + 1u), 0u, n, p, q, p - nA, cB))) return 50 + e;
    return 0;
}
static int x5z_copy(uint32_t own)   /* z x5cp_task (zamek kanalu drzen): kopie O4 snimku se zvetsenim podle aktivni geometrie */
{
    const uint32_t b = x5cp_o4b, W = x5cp_w, P = x5cp_pitch, y0 = x5z_y0, ch = x5z_ch, p = x5z_p, q = x5z_q;
    if (!b || !P || W > P || !p || q <= p || ch % p || x5cp_src <= b || (x5cp_src - b) % P || (y0 + ch * q / p + ch) * P > X5Z_DEV_USABLE || (x5cp_src - b) / P < y0 + ch) { x5z_bad++; return 1; }
    const uint32_t t0 = (uint32_t)get_us_clock();
    const int e = x5z_copy_buf(own ? R5_RCH : 0x19u, own ? R5_WCH : 0x11u, b, W, P, (x5cp_src - b) / P, y0, ch, p, q);
    const uint32_t dt = (uint32_t)get_us_clock() - t0;
    if (!e) { x5z_n++; x5z_tlast = dt; if (dt < x5z_tmin) x5z_tmin = dt; if (dt > x5z_tmax) x5z_tmax = dt; }
    return e;
}
static void pz7_sample(void)   /* FX527 PZ7: z x5cp_task po kopii (zamek kanalu drzen, jen cteni RAM, ~32 nekesovanych slov) */
{
    const uint32_t b = x5cp_o4b, P = x5cp_pitch, W = x5cp_w, ch = x5z_ch;
    if (!b || !P || !W || !ch || x5cp_src <= b) return;
    const uint32_t r0 = (x5cp_src - b) / P, u = (b & 0x1FFFFFFFu) | 0x40000000u;
    uint32_t h = 0;
    for (uint32_t i = 0; i < 32u; i++) { const uint32_t a = u + (r0 + 2u + i * (ch - 4u) / 32u) * P + ((i * 131u) % (W - 8u) & ~3u); h = (h << 5 | h >> 27) ^ MEM(a); }
    const uint32_t now = (uint32_t)get_ms_clock();
    lvfix_pz7[0]++;
    if (lvfix_pz7[0] > 1u && h == lvfix_pz7[5]) { if (!lvfix_pz7[4]) lvfix_pz7[6] = now; lvfix_pz7[4]++; if (lvfix_pz7[4] > lvfix_pz7[2]) { lvfix_pz7[2] = lvfix_pz7[4]; lvfix_pz7[3] = lvfix_pz7[6]; } }
    else { if (lvfix_pz7[0] > 1u) lvfix_pz7[1]++; lvfix_pz7[4] = 0; }
    lvfix_pz7[5] = h;
}
static void x5cp_task(void)
{
    while (1) {
        if (take_semaphore(x5cp_sem, 0) != 0) continue;   /* bez timeoutu: po vypinaci zadna cinnost (hak job ma fx_pwr_ev) */
        if (x5cp_quit) { x5cp_alive = 0; return; }   /* FX172: konec ulohy (m0_tick, mimo 3273/1636 ≥ 2 s, bez rozpracovane kopie) */
        uint32_t t0 = (uint32_t)get_us_clock();
        const uint32_t pml = (pa_cpml && pa_x5 && !RECORDING) ? 1u : 0u;   /* FX274: za prehravani 1x1 ML memcpy (WR 0x21 drzi dekoder) */
        const uint32_t own = (r5cp_lk && !pml) ? 1u : 0u;   /* FX232: vlastni kanaly 0x1D/0x21 (zamek kanalu + spojeni 6) — mimo kanaly TTL */
        if (pml) pa_cpmln++;
        if (own) { if (LockEngineResources(r5cp_lk) & 1u) { r5cp_lkfail++; x5cp_busy = 0; continue; } }
        else edmac_memcpy_res_lock();
        uint32_t t1 = (uint32_t)get_us_clock(); x5cp_lk_last = t1 - t0; if (x5cp_lk_last > x5cp_lk_max) x5cp_lk_max = x5cp_lk_last;
        /* X5T12 R1 (SAMEFRAME_REC.md): mlv_lite bere zamek PRED RECORDING ⇒ muzeme cekat cely REC a po nem kopirovat stara data tesne pred PauseLiveView
         * ⇒ po zamku znovu overit: LV bezi, nenahrava se, rezim 3273, zadost mladsi nez 50 ms. */
        if ((RECORDING && !(own && r5_keep)) || !lv || LV_PAUSED || (x5_wm != 3273u && x5_wm != 1636u && !x5_o4(x5_wm)) || t1 - x5cp_req_t > 50000u) { x5cp_stale++; if (own) UnLockEngineResources(r5cp_lk); else edmac_memcpy_res_unlock(); x5cp_busy = 0; continue; }   /* CZ3: + 1799; FX232: za REC jen vlastni kanaly */
        x5cp_flag = 0;
        const uint32_t ts = (uint32_t)get_us_clock();   /* FX252 */
        const uint32_t cps_d0 = (pml && MEM(0x31318u)) ? 1u : 0u;   /* CPS1 */
        void *r = 0;
        const uint32_t zc = (x5z_q && x5cp_o4b) ? (((uint32_t)shamem_read(0xC0F04010u) == x5z_gate) ? 1u : 2u) : 0u;   /* FX518: 2 = EEKO jeste se starym platnem ⇒ bezna kopie */
        if (zc == 2u) x5z_gmis++;
        if (zc == 1u) {   /* X5HZ: ztrojeni radku (synchronne oba prenosy; CBR zapisu = data v pameti) */
            const int e = x5z_copy(own);
            if (pml) { pz_pml++; if (!e) { if (x5z_tlast > pz_tmax) pz_tmax = x5z_tlast; if (x5z_tlast > 25000u) pz_slow++; } else pz_err = (uint32_t)e; }   /* PH5 */
            if (pml && !e) pz7_sample();   /* FX527 PZ7 */
            if (!e) { r = (void *)1; x5cp_flag = 1; x5cp_cbr_t = (uint32_t)get_us_clock(); o4_cbr_buf = o4_cpbuf; x5cp_n++; if (own) r5cp_n++; }
            else { x5z_fail++; x5z_err = (uint32_t)e; x5cp_fail++; }
        } else if ((r = own ? r5cp_start() : edmac_copy_rectangle_cbr_start((void *)x5cp_dst, (void *)x5cp_src, (int)x5cp_pitch, (int)x5cp_x, 0, (int)x5cp_pitch, (int)x5cp_x, 0, (int)x5cp_w, (int)x5cp_h, x5cp_rcbr, x5cp_wcbr, 0))) {   /* CZ3: rozteč sady */
            uint32_t tw = (uint32_t)get_us_clock(), sn = 0;
            if (pml) { cps_n++; cps_d0n += cps_d0; }   /* CPS1 */
            while (!x5cp_flag && (uint32_t)get_us_clock() - tw < 100000u) {
                take_semaphore(x5cp_done, 20);   /* stare „give“ jen probudi smycku */
                if (pml && !x5cp_flag && !sn) { sn = 1; cps_note(cps_d0, (uint32_t)get_us_clock() - ts); }   /* CPS1: 1. probuzeni bez dokonceni */
            }
            if (!x5cp_flag) { if (own) { AbortEDmac(R5_RCH); AbortEDmac(R5_WCH); } else { AbortEDmac(0x19u); AbortEDmac(0x11u); } x5cp_to++; }
            else { x5cp_n++; if (own) r5cp_n++; }
            if (own) r5cp_cleanup(); else edmac_copy_rectangle_adv_cleanup();
        } else x5cp_fail++;
        if (own) UnLockEngineResources(r5cp_lk); else edmac_memcpy_res_unlock();
        uint32_t dt = (uint32_t)get_us_clock() - t1;
        x5cp_last = dt; if (dt > x5cp_max) x5cp_max = dt; if (dt < x5cp_min) x5cp_min = dt;
        if (x5_o4(x5_wm)) { o4_cpend_buf = o4_cpbuf; o4_cpend_t = (uint32_t)get_us_clock();   /* FX188: kopie do o4_cpbuf hotova */
            if (r && x5cp_flag && RECORDING && r5_keep) { r5t_t *e = r5_trc(); if (e && r5_tprev) { e->kc = r5_t10(o4_cpend_t, r5_tprev);   /* FX312: novy obraz na LCD (kadence nahledu za REC) */
                if (!(e->x3 & 0x80u) && evf_ctx_ok()) e->x3 |= (MEM(EVF_CTX + 0x3Cu) ? 1u : 0u) | (MEM(EVF_CTX + 0x38u) ? 2u : 0u); else e->x3 |= 0x80u;   /* FX314P: +3C po VD */
                if ((e->x3 & 0x81u) == 1u) kc_c[0]++;   /* FX633 KC1: DeadLine (cely klip) */
                if (es2_ref_req) { es2_rsample(es2_ref, es2_ref_req, -1); es2_ref_req = 0; }   /* FX316: presunuto ze STOP haku */
                if (aw7_act && !fx_pwr_ev && (e->x3 & 1u) && !(e->x3 & 0x82u)) {   /* FX316 aw7_dl (po vypinaci nic — pravidlo 1) */
                    if (MEM(EVF_CTX + 0x30u) != 4u) aw7_nv++;
                    else if ((uint32_t)e->ds + (uint32_t)e->st < AW7_HMIN || !e->st) aw7_keep++;
                    else { const int o = cli(); if (MEM(EVF_CTX + 0x3Cu) == 1u && !MEM(EVF_CTX + 0x38u)) { MEM(EVF_CTX + 0x3Cu) = 0u; aw7_clr++; e->x3 |= 0x10u; } sei(o); } } } }
            if (r) { const uint32_t fl = (RECORDING ? 1u : 0u) | (gui_menu_shown() ? 2u : 0u) | (x5cp_flag ? 0u : 4u) | (kp_cur == kp_hi ? 8u : 0u);   /* FX252: rozklad (pasivne); FX254: 8 = rameno kp_hi */
                cpx_menu = (fl & 2u) ? 1u : 0u;   /* FX256 */
                cpx_note(t0 - x5cp_req_t, t1 - t0, x5cp_flag ? x5cp_cbr_t - ts : 0u, x5cp_flag ? o4_cpend_t - x5cp_cbr_t : 0u, fl);
                if (x5cp_flag) { if (lvfix_dbgkit && !RECORDING) { sm_note(x5cp_dst - x5cp_w, x5cp_pitch, x5cp_w, x5cp_h, cpx_kaw); jy_note(x5cp_dst - x5cp_w, x5cp_pitch, x5cp_w, x5cp_h); }   /* E2 (FX705): diag jen s kitem mimo REC (prod nikdy; 487–1 081 nekes. cteni/sn.) */
                    vl_black(x5cp_dst - x5cp_w, x5cp_pitch, x5cp_h, zc == 1u ? x5z_y0 + x5z_H : 0u); }   /* FX519: se zoomem spodek zvetseneho orezu */   /* FX269 */ } }   /* FX258 recon; FX261 jas */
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
    x5cp_pitch = 6528u; x5cp_o4b = 0;
    x5cp_req_t = (uint32_t)get_us_clock(); x5cp_busy = 1; give_semaphore(x5cp_sem);
}
static void x5cp_kick_e(void)   /* FX173 casna kopie (start SSLT snimku k, a1T): cerstva pulka developu k−1 (buffer cur_po) do druheho bufferu (k) na tutez pozici; develop k pak
                                 * zapise druhou pulku. LCD buffer k ted nezobrazuje (zobrazuje k−1 od dokonceni developu k−1, ~35 ms) ⇒ kopie hotova driv, nez ho LCD vezme. */
{
    if (RECORDING || !x5cp_sem || !x5cp_alive || x5cp_busy || !&edmac_copy_rectangle_cbr_start || !&edmac_memcpy_res_lock) { x5cp_skip++; return; }
    const x5w_t *e = x5w_find(x5_wm); uint32_t wd = e ? e->wd : 1632u, wp = e ? e->wp : 3264u, po = x5_cur_po & 1u;
    x5cp_src = (po ? DEVB_BASE_X5 : DEVA_BASE_X5) + 0x2000u;
    x5cp_dst = (po ? DEVA_BASE_X5 : DEVB_BASE_X5) + 0x2000u;
    x5cp_x = x5_cur_t ? (wp - wd) * 2u : 0u; x5cp_w = wd * 2u; x5cp_h = (e && e->h) ? e->h - 16u : 768u; x5cp_pitch = 6528u; x5cp_o4b = 0;   /* cerstva pulka: L [0,wd), R [wp−wd,wp) */
    x5cp_req_t = (uint32_t)get_us_clock(); x5cp_busy = 1; a1t_kne++; give_semaphore(x5cp_sem);
}
static void x5cp_kick_o4p(uint32_t po, uint32_t taw)   /* FX188: buffer po + cas AW jeho developu */   /* FX185 O4 (PLAN §4): z e2_hook_in a1 snimku k+1 — develop k (buffer cur_po) hotov ⇒ R blok (DEV r. O4_H + 2·O4_M .., levych 3264 B) do prave pulky
                                 * radku 0..O4_H−1 tehoz bufferu; LCD ho cte ~41 ms po AW k [M FX173] ⇒ okno ~17–30 ms, kopie 2,9–14 ms [M 1636] */
{
    if ((RECORDING && !(r5_keep && r5cp_lk)) || !x5cp_sem || !x5cp_alive || x5cp_busy || !&edmac_copy_rectangle_cbr_start || !&edmac_memcpy_res_lock) { x5cp_skip++; return; }   /* FX232: za REC jen vlastni kanaly */
    if (MEM(0xC0F04A00u) & 1u) { o4_cpdv++; return; }   /* vystup developu (ch 0x0A) jeste bezi ⇒ R blok neuplny, kopii vynechat */
    uint32_t b = ((po & 1u) ? DEVB_BASE_X5 : DEVA_BASE_X5) + 0x2000u, d = (uint32_t)get_us_clock() - taw;
    if (d < o4_csmin) o4_csmin = d;
    if (d > o4_csmax) o4_csmax = d;
    o4_cpbuf = b; o4_cbr_buf = 0; cpx_kaw = d;   /* FX252: CBR teto kopie jeste nebyl */
    x5cp_pitch = o4q->wpb; x5cp_src = b + (O4_H + 2u * O4_M) * o4q->wpb; x5cp_dst = b + o4q->cpw; x5cp_x = 0u; x5cp_w = o4q->cpw; x5cp_h = O4_H; x5cp_o4b = b;   /* X5HZ: baze bufferu ⇒ ztrojeni */   /* 1639 +0x415800 → +3264, 3264 B × 608; CZ3 1799 +0x444000 → +3584, 3584 B × 576 (w·h mod 16 = 0) */
    x5cp_req_t = (uint32_t)get_us_clock(); x5cp_busy = 1; a1t_kne++; give_semaphore(x5cp_sem);
}
/* FX253 (18.10.): HP casovace retezu nahledu S KONTROLOU NAVRATU. FX190/FX252 [M]: „RD nezacal“ 0,3 % snimku mimo REC / 2,2 % za REC = spodek prave pulky
 * 1 snimek stary (FX190 README H_NOSTART; user „prava strana zpomali + horizontalni trhnuti vpravo“). FX190 #1 navrat 0x15 = OVERRUN (src/timer.h); retez e11 se
 * nastavuje znovu az ~74×/snimek z preruseni a navrat se nekontroloval ⇒ 1 OVERRUN = RD toho snimku nikdy nezacne. Pri chybe 2 pokusy s +100 us, pak obsluha HNED
 * (cas uz uplynul). Paka hpk_on (.data) 0 = puvodni chovani. Citace kumulativne (FX252 KOPIE R radek): [0] e11 RD, [1] o4_etick kopie R, [2] e38, [3] cz10. */
static const uint32_t hpk_on = 1;
/* FX256: struktura HPTimer DryOS v RAM (base 0x24CC0 = literal ROM FF9F7A5C): −8 zahozena preruseni ne-celniho kanalu, −4 jejich bity, −0x14 maska kanalu */
#define HPT_DISC (*(volatile uint32_t *)0x00024CB8u)
#define HPT_BITS (*(volatile uint32_t *)0x00024CBCu)
static volatile uint32_t hpk_ovr[4], hpk_err[4], hpk_now[4], hpk_last = 0;
static const uint32_t r0_np = 1;   /* FX270: REC bez nahledu (3.3K 16:9 Full REC, 2K); popis u r0_rec_no */
static volatile uint32_t r0_np_now = 0, r0_np_n = 0;
/* FX276 (user 20.10.: 3.3K 16:9 za REC „mozaika, ruzovy sum, skakal nepravidelne“): REC BEZ nahledu (FX270 r0_np, a1 dolu od PREPARING) — LCD ukazuje vystup Canonu
 * ze sady K5 bez a1 = smeti ⇒ po dobu klipu zakryt obraz cernou BMP (pas y 32..447; horni/dolni pruh volny pro indikatory ML), 10×/s kontrola 6 bodu, smazane ⇒ znovu.
 * Po konci REC odkryt (COLOR_EMPTY) 1×; po vypinaci nic (pravidlo 1). Paka r0_npblk (.data): 0 nic, 1 jen K5 (1643/1803) bez nahledu, 2 vsechny klipy bez nahledu (i 2K). */
uint8_t bmp_getpixel(int x, int y);
static const uint32_t r0_npblk = 2;   /* FX299: 2 = i 2K 1:1 (1641) za REC cerne (MATICE G1; drive 1 = jen K5) */
static volatile uint32_t r0_npcur = 0, r0_blk_on = 0, r0_blk_n = 0, r0_blk_re = 0, r0_hand = 0;   /* FX299: r0_hand = kryt predan a1c (FX296) bez odkryti */
static volatile uint32_t vr_out = 0, vr_n = 0, vr_bot = 0; static uint8_t vr_y[2][8], vr_u[2][8], vr_v[2][8];   /* FX266 recon VRAM spodni hrana (plni lvfix_m0.inc x5_vram_probe) */
static volatile int hpk_depth = 0;
/* FX256 [K ROM SetHPTimerAfterNow FF9F79D8]: pri 0x15 (OVERRUN) ROM SAM zavola overrun cbr (= cb) synchronne a vrati 0x15 ⇒ opakovani z FX253
 * zakladalo 2. paralelni retez (e11: 2× e11_go, kopie R: 2× kick). Ted: 0x15 = jen citac; opakovat jen jine chyby (0x05 pamet, 0x17), kdy cb nebezi. */
static void hpk_arm(int us, timerCbr_t cb, int k, void *pv)
{
    if (!hpk_on) { SetHPTimerAfterNow(us, cb, cb, pv); return; }
    for (int i = 0; i < 3; i++) {
        const uint32_t r = (uint32_t)SetHPTimerAfterNow(us, cb, cb, pv);
        if (!(r & 1u)) return;
        hpk_last = r;
        if (r == 0x15u) { hpk_ovr[k]++; return; }   /* cb uz probehla v ROM */
        hpk_err[k]++;
        us += 100;
    }
    if (hpk_depth < 2) { hpk_depth++; hpk_now[k]++; cb(0, pv); hpk_depth--; }   /* casovac nejde nastavit (pamet) ⇒ obsluha hned */
}
/* FX188 casna kopie (sezeni B): HP casovac od AW sel 0xD developu k (O4) — ceka, az vystup developu (ch 0x0A) dobehne, pak kopie R bloku hned (~15–20 ms drive nez z e2_hook_in k+1).
 * Hotovo = kanal stoji a (byl viden v behu nebo ukazatel za r. 1200 bufferu). Max 60 × 300 us. Po vypinaci / mimo a1 / za REC nic (pravidlo 1). */
static void o4_etick(int last_expiry, void *priv)
{
    (void)last_expiry; (void)priv;
    if (fx_pwr_ev || !x5a1_on || !x5_o4(x5_wm) || (RECORDING && !r5_keep)) return;   /* CZ3: + 1799; FX232: za REC s R5 */
    uint32_t b = ((o4_epo & 1u) ? DEVB_BASE_X5 : DEVA_BASE_X5) + 0x2000u, run = MEM(0xC0F04A00u) & 1u, p = (MEM(0xC0F04A08u) & 0x1FFFFFFFu) | 0x40000000u;
    if (run) o4_erun = 1u;
    const uint32_t inend = (p >= b + (2u * O4_H + 2u * O4_M - 64u) * o4q->wpb && p < b + 0x880000u) ? 1u : 0u;   /* CZ3: konec vystupu − 64 r. (1639: 1200 r. × 6528 jako drive) */
    const uint32_t stale = (pk_on && !o4_erun && inend && p == o4_ep0) ? 1u : 0u;   /* FX259: ukazatel od AW stoji (konec b z developu k−2) ⇒ develop k jeste nebezel */
    if (stale && !o4_estf) { o4_estf = 1u; o4_estale++; }
    if (run || stale || !(o4_erun || inend)) {
        if (++o4_etry < 60u) { hpk_arm(300, o4_etick, 1, 0); return; }   /* FX253 */
        o4_eto++; return;
    }
    if (o4_etry > o4_etmax) o4_etmax = o4_etry;
    o4_ekick++; cpk_p = p; cpk_run = run; x5cp_kick_o4p(o4_epo, o4_etaw);   /* FX258: ukazatel developu pri kicku */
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
    if ((crop_preset_index == 5) != X5_35(w)) return 0;   /* CZ1/CZ3: sady 1795/1799 (FX244: + 1803) jen v CENTER_Z (3.5K), sady 33K jen v 3.3K */
    return (x5w_find(w) && w == x5t_w) ? w : 0u;
}
static inline uint32_t x5_full(uint32_t a) { return (a == 1635u || a == 1636u || a == 1637u || a == 1639u || a == 1641u || a == 1643u || a == 1649u || a == 1795u || a == 1799u || a == 1803u || X5_X0(a) || X5_X0H(a)) ? 1u : 0u; }   /* X0F4: + X0 Half */   /* X0F1: + X0 Full */   /* FX311: + K9 */   /* CZ1: + 3.5K Fast; CZ3: + 3.5K Full */   /* FX191: + 2K */   /* FX181: + Half; FX185: + O4 (Full24 test) */   /* FX172: „3.3K full“ (1635) i „3.3K full sharp“ (1636 a1T) — automat, klavesy, F10 */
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
/* X5L1v (FX148, research_2026_10_14_3k3_nahled/R5_V_CHROMA.md [E+M]): SUSAN-0 „dalsi uroven“ slotu L1 = L2 196×824 (+0x17C z cerstveho slotu Canonu).
 * Jen pri initu (x5_ssd_hook — B1458: zapis sady za behu zabije develop). CZ1: varianty V0/V1 testeru (x5_vnx 1/2) pryc — archiv diag-archiv-2026-11-16. */
static volatile uint32_t x5_vnx_ap = 0, x5_vnx_rb[2], x5_vnx_o17c = 0x00200020u, x5_vnx_have = 0;
static volatile uint32_t x5_iw = 0;   /* CZ3: sada, se kterou se naposledy inicializovala cesta x5 (0 = nativ) — cerny start 3.5K az po initu se sadou */
static void x5_sslt(uint32_t *regs, uint32_t *stack)
{
    if (regs[0] != 0xFF9600BCu) return;   /* x5 deskriptor S (x10 = 0xFF961DFC nesahat) */
    uint32_t w = x5_act();
    hz_ev(HZE_SSLT, w ? 1u : 0u);   /* HZ1 K3: init x5 (SSLT) — kratke x5 sezeni pri zoom bounce? */
    x5_iw = (w && regs[2] == 0xFF960060u) ? w : 0u;
    if (!w || regs[2] != 0xFF960060u) { if (w) x5_sl_ign++; return; }
    for (int k = 0; k < (int)(0x11Cu / 4u); k++) x5_S[k] = MEM(regs[0] + 4u * (uint32_t)k);
    for (int k = 0; k < (int)(0x5Cu / 4u); k++) x5_M[k] = MEM(regs[2] + 4u * (uint32_t)k);
    const x5w_t *e5 = x5w_find(w); if (e5) w = e5->sw;   /* X5T7: SSLT/pyramida vzdy cely radek */
    if (e5 && e5->ab) { x5_S[0xA4 / 4] = X5AB_OFF; x5_S[0xA8 / 4] = X5AB_OFF; x5ab_sl++; }   /* X5T16: proud B L0/L1 (ROM 0x800) */
    x5_S[0x14 / 4] = w + 16u;                       /* Ws: 1168 → 1920 */
    x5_M[0x20 / 4] = w + 44u; x5_M[0x3C / 4] = w + 44u;   /* okno: 1196 → 1948 */
    if (e5 && e5->h) { x5_S[0x1C / 4] = e5->h; x5_M[0x24 / 4] = e5->h + 8u; x5_M[0x40 / 4] = e5->h + 7u; x5hh_sl++; }   /* FX161: vyska (ROM 784 / 792 / 791), jen sady vysky */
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
static const uint32_t x5k_delay = 3000u;   /* UK24: konstanta (X5AT pryc az s U8) */
static volatile uint32_t x5k_pend = 0, x5k_arm = 0, x5k_n = 0, x5k_ok = 0, x5k_retry = 0, x5k_nost = 0, x5k_lat = 0, x5k_latmax = 0, x5k_att = 0, x5k_t0 = 0;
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
extern int __attribute__((weak)) crop_x5_cm(int m);
extern volatile int __attribute__((weak)) crop_edo_n1, crop_edo_skip;
extern volatile int __attribute__((weak)) crop_a1_hold, crop_a1_live;   /* FX170 I2: crop_rec zada stop a1 / lvfix hlasi bezici a1 */
extern volatile int __attribute__((weak)) crop_x5_a1rec;
extern volatile int __attribute__((weak)) crop_x5_8024, crop_x5_hy1, crop_x5_a1win;   /* FX161 paka B, FX162 TEST y1 okna (crop_rec) */   /* FX157 L1 (crop_rec): zapisy okna jednou za hak engio_write */
extern int GetBatteryLevel(void);      /* FX157: hlavicka testeru (extern i u FX95 nize) */
extern volatile int __attribute__((weak)) crop_f10, crop_x5_wn10;
extern volatile int __attribute__((weak)) crop_zm, crop_zm_req, crop_zm_n, crop_zm_t, crop_menu_run, crop_nb_n, crop_zm_done, crop_zm_xreq, crop_zm_xn, crop_zm_xt;   /* FX178 (crop_rec): rezim zoomu, menu bez bounce */   /* FX177 (crop_rec): skryti Canon indikatoru zoomu v 1x1 */   /* FX171 F10 (crop_rec): okno X5C1 v x10, citac haku s potlacenou sadou */
/* ═══ FX154 (x5t47, 14.10.2026) — a1_fast + OKNO STOP→START (memory research_2026_10_14_3k3_nahled/FX154_ROZBOR.md) ═══
 * [M FX153] a1: SSTOP 0,19 → LATCH 4,45 → SSTART 4,70 ms (zive 0,09 / 2,95 / 3,03), VD 3,89 ⇒ DeadLine ⇒ ctx+0x3C ⇒ zamrzly vystup.
 * Paka a1_fast (runtime .data, vychozi 0, jen krok testeru Z3) = NASE nenutna prace pryc z okna Stop→Start:
 *  F1 e38 (HP casovac 5 kHz; v a1 se SV_NO_CH4AB jen pocita ser_ch4_seen) VYP | F2 diagnosticka cteni MMIO (e7_regs/e7_block, ch13/14/RD/Shrek int, MEMNAVI, e32) VYP
 *  | F3 v TB kopie bloku Shrek A→B + pad B VYP (TB: IN-B se nestartuje, vystup A ← vstup A) | F4 e12 (PLAY12 engio + e12_list) od 4. snimku VYP
 *    (e2_hookA pri latchi prepisuje celou mapovanou sadu TB; [M prehravac x1/1x3] e12 subst 1 za sezeni).
 * CZ1: casova osa FX153 (a1o_ev) a OKNO FX154 (a1w_ev) testeru pryc — archiv diag-archiv-2026-11-16. */
static volatile uint32_t __attribute__((used, section(".data"))) a1_fast = 0;
#define A1F() (x5a1_on || og2_on)   /* OG2: i nahled open gate (TB, zivy RAW) bez e38/e7/e32 diagnostiky, e12 od 4. snimku; FX167 I0: F1–F4 natrvalo v a1 (produkt = jedine chovani, R4 §4); a1_fast jen do logu */
/* ═══ FX155 (x5t48, 14.10.2026) — RAW ch4 v a1: mereni per snimek + paka V1 (memory research_2026_10_14_3k3_nahled/R16_A1_RAW_POSUN.md) ═══
 * [M kruhy osy FX153/FX154] ch4 pise 19,75 us/radek i behem RD (RD ho nebrzdi), konec dat t_e 41,1–41,3 ms po STOP (= RO); proud snimku zacina
 * t_s = VD − 0,135 ms (3,7–3,9 ms po STOP). Zive: ML slurp (prearm ch4) 3,0–3,6 ms < t_s ⇒ ch4 cely. a1: slurp 3,5–4,0 ms + FX59 ceka 150 us a abortuje
 * ⇒ prearm PO t_s ⇒ novy prenos zacne uprostred proudu (k radku + rem B) ⇒ snimek posunuty (k liche ⇒ Bayer ⇒ purpur [M DEV Z3 dy +3]; rem % 14 ⇒ mozaika)
 * a pri STOP mu chybi presne tolik ⇒ ch4 „bezi“ ⇒ FX59 zase ceka a abortuje pozde ⇒ RETEZ (tentyz mechanismus jako PL69 v 1x3 REC 04.10.).
 * Paka V1 (runtime .data, vychozi 0, jen kroky a1 testeru): pri STOP x5 v a1, bezi-li ch4 (zbytek uz neprijde: proud skoncil ~0,3–0,5 ms pred STOP [M]),
 * HNED AbortEDmac(4), bez cekani v okne ⇒ ve slurpu ch4 stoji ⇒ FX59 neceka ⇒ ML prearmuje hned (~3,6 ms < t_s) ⇒ dalsi snimek cely (jako PL69).
 * Mereni (pasivni, pri x5a1_on): pri STOP ch4 bezi? + offset ⇒ chybejici bajty sf (0 = cely) + casy vstupu/vystupu slurpu, ktery ten prenos ozbrojil. */
static volatile uint32_t __attribute__((used, section(".data"))) a1_v1 = 0;
/* FX158 G1 (memory research_2026_10_14_jas_a1/SYNTEZA.md): a1 0,65× tmavsi [M FX157] = RAW odbocka C0F37014 0x10 (CCD) je PRED digitalnim ziskem prepro
 * (SHAD_GAIN C0F08030 × C0F37AE4..) [K ML raw.c, ROM FF494248]; zivy develop ho ma. Ve slr_hook (po zapisu ML 0x10 v raw_lv_vsync, pred ozbrojenim ch4)
 * zapsat a1_tap (a1a: 0x12 = odbocka za ziskem jako ML lv_raw_gain); jen x5a1_on, nikdy RECORDING; ML vraci 0x10 kazdy vsync. CZ1: paka G1 testeru pryc. */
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
#define A1H_NUHD 1705u   /* X0F1: UHD 1905 — proud 0x12 = cely RAW 7000 × 1596 = 11 172 000 B / 6552 (jako 3.3K n = RAW [M]; ROWS.md §2.7) */
#define A1H_N3K  1709u   /* X0F1: 3K 1.60 1545 — 5656 × 1980 / 6552 (1700 by nechal RAW r. >= 1969 v a1 neobnovene) */
#define A1H_N4K  1784u   /* X0F5: 4K (2025/2029/2027) — 7448 × 1570 / 6552 (neposunuty RAW jako OB50 UHD/3K [M]; s OB 58 o 66 j. za daty) ⇒ P 0x06F703A7, 08184 0x6F7 */
#define A1H_NMAX 1789u   /* CZ10b: velikost alokace / horni mez n = max(3.3K 1733, 3.5K CZ1 1789) — FX207–210 omylem A1H_N35 (1700) ⇒ 3.3K a1h_prep(1733) −5 ⇒ 3.3K bez P+H (jas 0,65×) [M FX209/210] */
static volatile uint32_t a1h_n = A1H_N;   /* CZ1: radku vlastni V-tabulky / HIV (1733 3.3K, 3.5K A1H_N35 = 1700 od CZ6) — meni jen a1h_prep (a1h_on 0) */
#define A1H_DESC 0x000329D8u   /* desc V-tabulky ch 0x18 (literal ROM FF494960) [K]; H1st/H2nd maji 0x329AC ⇒ netknute */
static volatile uint32_t a1h_on = 0, a1h_seen = 0, a1h_sub = 0, a1h_rst = 0, a1h_bad = 0, a1h_notab = 0, a1h_vseen = 0, a1h_vsub = 0, a1h_vbad = 0, a1h_amis = 0;
static volatile uint32_t a1h_src = 0, a1h_csrc = 0, a1h_tab = 0, a1h_mode = 0, a1h_chk = 0, a1h_hdr = 0, a1h_crc = 0, a1h_pre84 = 0, a1h_post84 = 0, a1h_rst84 = 0;
static volatile uint32_t a1h_curad = 0, a1h_end = 0, a1h_e1733 = 0, a1h_e1380 = 0, a1h_eoth = 0, a1h_eothv = 0;
static volatile uint32_t a1h_cnz = 0xFFFFFFFFu, a1h_ccrc = 0;   /* CZ4: nenulova slova V-tabulky Canonu (r. 0..1379, 2760 slov; 3.3K [M FX165] = 0) + crc */
static uint32_t a1h_desc[11];
static void *a1h_mem = 0;
/* FX166 T1 (memory research_2026_10_15_integrace_a1 R6 §1, R1 §4/§5): recon integrace v testeru. a1_p1s = okno P1 (crop_x5_hy1 0 ⇒ y1 30) a e2_arm az v haku STOP listu x5
 * (crop_rec hak 0xFF290F98 pak zapise okno v dalsich listech TEHOZ okna STOP→START), 1. latch overi stin 383D4 (y1 30, jinak ceka snimek = wmiss), konec: okno zpet v e2_finish (hak);
 * a1_nore = konec a1 bez Pause/Resume; a1_lite = start-sonda (HEADERROR hak pres start i konec, bez merici faze); a1_sec = po sekundach; a1_menu = v a1_sec ML menu s 8..16. Vse jen tester. */
static volatile uint32_t __attribute__((used, section(".data"))) a1_p1s = 0, a1_nore = 0;
/* FX170 I2 (memory research_2026_10_15_integrace_a1 R1 §2/§5, R6 I2): automat a1 v presetu „3.3K full 16:9“ (a1a_*, kod u enginu a1e_*). U13: a1a_en (1 = produkt; 0 bylo jen zivy vyrez 1:1
 * jako FX168) a a1a_rawg (2 = FX297) ⇒ konstanty; A1A_SETTLE = ms klidu LV pred startem a1; x5at_autoen 0 = tester X5AT se po novem buildu NESPOUSTI sam (jen z menu crop_rec). */
#define A1A_SETTLE 400u
/* FX295 (FX294 [M] BOOTFIX: kazdy navrat prehravace do 1x1 = „A1 START NELZE (a1e_begin -2) … brana raw 0“ v LV x5 + 1 s, start a1 az o dalsi settle pozdeji
 * (od LV x5 2260–2409 ms misto ~1010): RAW video se pri navratu zapina az v cilovem 1x1 (FX279) ⇒ raw_info.buffer ML je do te doby jiny nez zivy buffer Canonu)
 * ⇒ WAIT nepocita klid, dokud tento clen brany g_raw neplati (bit 0x10000 v „FX294 WAIT blok“). 0 = chovani FX294.
 * FX297 (FX295 [M]: RAW pripraven az +1242 ms od LV x5 ⇒ settle 1000 az potom ⇒ A1 ON 2352 ms; research_2026_10_20_sensor_switch R4 E3): 2 = klid se pocita od LV x5
 * SOUBEZNE s pripravou RAW, RAW jen brani startu (po settle se ceka na a1a_rawok, klid se nenuluje) ⇒ start = max(settle, RAW). U13: paka a1a_rawg (2) ⇒ konstanta, vetev 1 = FX295 pryc. */
/* FX297 (PLWAIT FX295 [M]: PLAY v zivem 1x1 → START 1x1 1592–1669 ms = A1 STOP „duvod 4“ z klavesy + novy settle 1000; prehravac se pripojuje k BEZICIMU a1 (x5_attach 2)):
 * PLAY, kterou spolkne lvplay (lvplay_takes_play — start / zruseni prehravace, pod Loading), Canon LV neukonci ⇒ a1 nezastavovat. 0 = FX296 (stop na kazde PLAY). */
static const uint32_t a1k_play = 1;
/* [RC4: ODSTRANENO — a1a_settle = 400 konstanta] FX298 D-ST (NAVRH: duvod settle 1000 v kodu ani pameti nenalezen, R1 #2): 1 = ABAB — lichy start a1 (2., 4., …) s klidem 400 ms, sudy s a1a_settle. 0 = vzdy a1a_settle. */
static volatile uint32_t a1a_sset = 1000;   /* klid pouzity pro posledni start (radek A1 ON) */
static volatile uint32_t a1k_pn = 0;   /* PLAY prevzata lvplay bez stopu a1 */
extern int __attribute__((weak)) lvplay_takes_play(void);
#define A1A_OFF 0u
#define A1A_WAIT 1u
#define A1A_ON 2u
#define A1A_STOP 3u
#define A1A_FAULT 4u
static volatile uint32_t a1a_st = 0, a1a_kreq = 0, a1a_tk = 0, a1a_kkey = 0, a1a_why = 0, a1a_non = 0, a1a_nstop = 0, a1a_nkill = 0, a1a_nrec = 0;
static volatile uint32_t a1a_s8180 = 0, a1a_s8180n = 0;   /* a1a_kreq/tk/kkey: lvfix_keypress (jen priznaky); CZ4 test 3.5K (crop_x5_hiv) pryc v UK24 — crop_rec ho od CZ4 nedefinoval */
static volatile uint32_t a1s_req = 0, a1s_ok = 0, a1s_wmiss = 0, a1s_rb0 = 0, a1s_rb1 = 0, a1s_end = 0, a1s_tarm = 0, a1s_tl = 0, a1s_te = 0, a1s_dl = 0;
static volatile uint32_t e2_rdab = 0, a1_late = 0, a1_latemax = 0;   /* FX166: RD jeste bezi pri STOP (abort) / latch > 3,5 ms po STOP x5 */
/* R4a (17.10.; FX227 uzavren [M FX215 Full, FX226 Half: k 2 zaseknuty snimek, k 3 ghosting]): faze „RD kazdy k-ty snimek“ pryc v UK24 (paka r4a_on bez zapisovatele).
 * Zbyle maxima latch / slurp a1 (cte O4L log); citace RD start/dojel (cetl jen log R4a/A0) pryc. */
static volatile uint32_t r4a_latmax = 0, r4a_slmax = 0;
/* A0 (17.10., research_2026_10_17_nahled_za_rec/DRUHE_DVERE.md, emulace EEKO RawToSsraw [E 0 assertu]): „druhe dvere“ pro nahled za REC — RD a1 na READ CONN 0 + rozbalovac
 * UNPACK24 08070 (08BB8 1, 08074 0x20, 08260 0, 08BC0 1) misto conn 1 + DSUNPACK 08060 (conn 1 = lossless TTL za REC). Recon MIMO REC: v sezeni Half 1637 faze A (dnes) / B
 * (UNPACK24) po 10 s; volba latchnuta 1× za snimek v e2_hookA (a0_fb). FX225 VYP ⇒ paka a0_on, sezeni A/B3 (a0_tick) a vzorky LCD pryc v UK24 (a0_b vzdy 0). */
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
static volatile uint32_t a0_s3 = 0, a0_b3n = 0;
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
static void a1p_stop(int nx)   /* ze sw_stop_wait pri STOP listu x5 (x5a1_stop) — synchronne v haku engio (pravidlo 7); nx = dalsi snimek je a1 (stav HW cesty) */
{
    if (fx_pwr_ev) return;   /* pravidlo 1: po vypinaci nic (init list pri dalsim startu LV vrati nativ) */
    /* FX164b: hradlo NE ze stinu 3801C — a1 ho prepina pres hw_w (jen MMIO) ⇒ stin v a1 = 0x21 [M FX158–163 17/17] ⇒ FX164 by P nikdy nezapsal */
    a1h_endnote();   /* FX165: i v zivych/nativnich krocich serie (x5a1_stop) = reference 1380 */
    a1p_ph(nx ? 1u : 0u);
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
/* FX161 (vyska_a1 §2/§5): x5a1_rdw 1 = RD radku y2 + 3 + 32 (konec okna + dHW + vyplach) misto vstupu IN-A + 32 (1412) — V624 697, V608 681 ⇒ RD s G8 ~21 ms
 * (a1a nastavuje 1). CZ1: paky testeru a1_8024 / x5_live8024 (IN-A 38024 v kroku a1 / v zive ceste) pryc — archiv diag-archiv-2026-11-16. */
static volatile uint32_t __attribute__((used, section(".data"))) x5a1_rdw = 0;
/* FX163 (FX162 [M]: zive y1 30 = SMO FIFO, y1 714 OK): x5_a1sw 1 = v kroku a1 okno nahore (crop_x5_hy1 0 ⇒ y1 30) prepnute ZA BEHU pred branou a1, po a1 zpet na zive
 * x5_hy1 (pred Pause/Resume) — jako Canon posun zoomu x5 (poloha okna se meni za behu, velikost/sada ne). Vychozi 0, jen tester. */
static volatile uint32_t __attribute__((used, section(".data"))) x5_a1sw = 0;
static volatile uint32_t a1k_sf = 0, a1k_inv = 0;
#define V1_N 400u
typedef struct { uint32_t f; uint16_t tin, tout; } v1_e;   /* f: b0..23 sf B (0xFFFFFF = jiny stav) | b24 ch4 bezi pri STOP | b25 abort V1 | b26 slurp: ch4 bezel | b27 slurp: abort FX59 | b28 slurp viden */
static v1_e v1_a[V1_N];
static volatile uint32_t v1_cnt[3];   /* FX166: ch4 pri STOP cely / kratky o 6336 (P+H) / jiny — za cely krok */
static volatile uint32_t v1_bo = 0xFFFFFFFFu, v1_brun = 0;
static volatile uint32_t cz8_tstop = 0, cz8_n = 0, cz8_run = 0; static volatile int32_t cz8_so[16], cz8_dt[16];   /* CZ8: cas STOP x5 (vzdy), ch4 − baze pri STOP (vzdy, i nativ), slurp − STOP */
/* CZ9 (17.10., user volba A „zrychlit nas nahled“; FX209 [M]: slurp ML po ~3,0–3,4 ms ⇒ snimek bez zacatku): PASIVNI osa okna po snimcich — us od STOP x5 pro SSLT stop,
 * latch (C0F380F0=0), SSLT start (C0F42000=1), konec e2_hook_in, start RD, slurp ML; ch4 − baze pri STOP; 16 snimku (vypis v radku CZ5). Jen get_us_clock + zapis do RAM. */
typedef struct { uint16_t ss, la, st, eo, rd, sl; int32_t c4; } cz9_t;
static cz9_t cz9_r[16];
#define CZ9_EV(f) do { if (cz8_tstop) { uint32_t _d = (uint32_t)get_us_clock() - cz8_tstop; cz9_t *_e = &cz9_r[cz8_n & 15u]; if (!_e->f) _e->f = (uint16_t)(_d > 65535u ? 65535u : (_d ? _d : 1u)); } } while (0)
static volatile int32_t v1_so[16]; static volatile uint32_t v1_son = 0, v1_srun = 0;   /* CZ5: ch4 − baze RAW pri STOP x5 (posl. 16 snimku a1) + bezel (bity) */
static volatile int32_t slr_to[16]; static volatile uint32_t slr_ton = 0;               /* CZ5: cil slurpu ML (regs[0]) − Canon RAW (posl. 16, i nativ) */   /* CZ3: offset ch4 od baze RAW pri poslednim „jiny“ (0xFFFFFFFF = mimo) + bezel */
static volatile uint32_t v1_n = 0, v1_ts = 0, v1_full4 = 0, v1_rb = 0, v1_ab = 0, v1_abmax = 0, v1_pin = 0xFFFFu, v1_pout = 0xFFFFu, v1_pfl = 0, v1_sfh = 6336u;   /* CZ1: v1_sfh = ocekavany kratky ch4 s P+H */
static void v1_reset(uint32_t full, uint32_t rb)   /* jen z ulohy testeru, PRED x5a1_on */
{
    v1_n = 0; v1_ts = 0; v1_ab = 0; v1_abmax = 0; v1_pin = 0xFFFFu; v1_pout = 0xFFFFu; v1_pfl = 0; v1_full4 = full; v1_rb = rb & 0x1FFFFFFFu; v1_bo = 0xFFFFFFFFu; v1_brun = 0;
    v1_sfh = (full > 6552u * a1h_n) ? full - ((6552u * a1h_n) & ~127u) : 0u;   /* CZ1: proud 0x12 = plocha 3744 px (6552 B) × a1h_n, ch4 hlasi floor128 ⇒ 3.3K 6336, 3.5K 6608 */
    a1k_sf = 0; a1k_inv = 0;   /* FX156 */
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
static volatile uint32_t a1f_e12skip = 0, e38_tk = 0;
void display_on(void);   /* ML (deklarovano az nize u FX59) */
typedef struct { uint32_t n, ms, al, c3c, run13, run14, st13, st14, o13, o14, lf, l13, l14, f[4], p13[4], c13[4], p14[4], c14[4]; } x5q_t;
static uint32_t x5r_ptr(uint32_t s)   /* *(*(s+8)+0x14) s kontrolou ukazatele (RAM nebo ROM) */
{
    uint32_t q = MEM(s + 8u);
    return (q >= 0x1000u && (q < 0x20000000u || q >= 0xFF000000u) && !(q & 3u)) ? MEM(q + 0x14u) : 0u;
}
/* ═══ X5W (FX151, 14.10.2026; research_2026_10_14_3k3_nahled/R13_RAW_BUFFER.md §4) — FX59 I PRO x5 (paka slw_x5) ABAB + INTEGRITA RAW + SVISLA GEOMETRIE ═══
 * R13 [M FX150R + K]: „smeti“ v RAW bufferu x5 = platny 14b RAW posunuty o par B (ML edmac_raw_slurp prearmuje ZIVY ch4 kazdy vsync; abort FX59 jen v 1x3).
 * Integrita BEZ kopii: 10×/s 8 px OB okraje (px 32..39) na 4 radcich primo z necache RAM ⇒ posun baleni s ∈ {0,2,..,12} B (vsech 8 px = cerna 2047 ± 400);
 * + kontrolni soucet 64 B (r. 600, px 1000) = zivost RAW. Citace FX59 (slr_n, slw_busy, slw_ab, slw_to, slw_max) za okno kroku.
 * Geometrie (W7, 2048, slw_x5 1): PROUZKY ze stejneho snimku (ply_hook): RAW r. 0..1399 × 336 B (px 992..1183) a L0 proud A 784 r. × 392 B (bajty 224..615 = hodnoty
 * 128..351 ↔ RAW px 996..1442 dle FX150R: L0 sl. 0 = RAW px 740) — kusy po ≤ 120 kB (FX150R: fio_malloc 2,4 MB = NULL). Rozteč L0 2048 = 4880 B [M FX150R]. */
static volatile uint32_t slr_n, slw_busy, slw_ab, slw_to, slw_max;   /* FX151: tentativni deklarace — definice u slr_hook (FX59) */
static volatile int slw_x5;
#define X5W_NR 4
typedef struct { uint32_t n, smp, al, mis, unk, chg, run4, sh[7], mr[X5W_NR]; } x5w_st;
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
    static char b[560]; int n = snprintf(b, sizeof(b), "t=%d FX168 X5 sezeni %d (%s): x5_act %d crop_x5_w %d req %d x5t_w %d | okno 383D4 %x 383DC %x a1win %d hy1 %d | SSLT vyska subst %d | L1 n1 %d skip %d | alloc %d/s | 6804 %x\n",
                         (int)now, (int)x5ss_n, LVFIX_BUILD, (int)x5_act(), &crop_x5_w ? crop_x5_w : -1, &crop_x5_w_req ? crop_x5_w_req : -1, (int)x5t_w,
                         (unsigned)shamem_read(0xC0F383D4u), (unsigned)shamem_read(0xC0F383DCu), &crop_x5_a1win ? crop_x5_a1win : -1, &crop_x5_hy1 ? crop_x5_hy1 : -1, (int)x5hh_sl,
                         &crop_edo_n1 ? crop_edo_n1 : -1, &crop_edo_skip ? crop_edo_skip : -1, (int)(al - x5ss_a0), (unsigned)shamem_read(0xC0F06804u));
    if (n > (int)sizeof(b) - 1) n = (int)sizeof(b) - 1;   /* FX196: static 400 + orez */
    if (n > 0) FIO_WriteFile(f, b, (size_t)n);
    {   uint32_t c2 = MEM(0x2D30Cu), hy = (c2 >= 0x1000u && c2 < 0x20000000u && !(c2 & 3u)) ? MEM(c2 + 0xACu) : 0xFFFFu;   /* FX193: ramovani = zaznam (predikce README) */
        n = snprintf(b, sizeof(b), "t=%d FX193 RAMOVANI sada %d zaznam %x (apl %x, te2 %x) out %d/%d hist y1 %d | LCD 11930 %x 11934 %x 112C8 %x 11308 %x 118B0 %x 11304 %x 11310 %x | K5 V var %d vup %d nd %x | mlv_lite %dx%d @ %d,%d | tab %d miss %d\n",
                     (int)now, (int)x5t_w, &crop_x5_rec_req ? (unsigned)crop_x5_rec_req : 0u, &crop_x5_rec ? (unsigned)crop_x5_rec : 0u, (unsigned)x5t_rec, (int)x5t_out, (int)x5_out_eff(), (int)hy,
                     (unsigned)shamem_read(0xC0F11930u), (unsigned)shamem_read(0xC0F11934u), (unsigned)shamem_read(0xC0F112C8u), (unsigned)shamem_read(0xC0F11308u), (unsigned)shamem_read(0xC0F118B0u),
                     (unsigned)shamem_read(0xC0F11304u), (unsigned)shamem_read(0xC0F11310u), (int)k5_lcdv, (int)k5_vup_n, (unsigned)k5_vup_nd,
                     &mlvl_rx ? mlvl_rx : -1, &mlvl_ry ? mlvl_ry : -1, &mlvl_sx ? mlvl_sx : -1, &mlvl_sy ? mlvl_sy : -1, (int)x5rc_n, (int)x5rc_miss);
        n = (n > (int)sizeof(b) - 1) ? (int)sizeof(b) - 1 : n; if (n > 0) FIO_WriteFile(f, b, (size_t)n); }
    FIO_CloseFile(f);
}
static void a1a_tick(uint32_t now);   /* FX170 I2: automat a1 (definice u enginu a1e_*) */
static void a1c_tick(uint32_t now);   /* FX296: cerny kryt zive faze do startu a1 (definice za a1a_tick) */
static volatile int ky_st;   /* KRYT2: epizoda krytu sluzby bezi (definice v lvfix_kryt.inc) */
/* FX299 GD1 (research_2026_10_22_release/GD_ON_NAVRH.md): Global Draw ON = nas HW nahled + ML overlaye. mlv_lite se pta lvfix_native_preview() (hradlo Framingu,
 * auto kill GD za REC, ne Frozen LV) a lvfix_gd_rect() (obdelnik zaznamu na LCD ⇒ ML default cropmarks + zrcadlo 0x80 ⇒ zebry/peaking/FC jen v obraze).
 * S GD OFF nulovy ucinek. Paky (.data): gd1_on 0 = mlv_lite jako FX298 (Framing), gd1_rect 0 = ML obdelnik z Canon geometrie, gd1_msk 0 = 1x3 masky/cary lvfix i s GD. */
static const uint32_t gd1_on = 1, gd1_rect = 1, gd1_msk = 1;
static volatile uint32_t gd1_q = 0, gd1_nat = 0, gd1_why = 0, gd1_rq = 0, gd1_rok = 0, gd1_lx = 0, gd1_ly = 0, gd1_lw = 0, gd1_lh = 0;
extern volatile int kib_pwr_off __attribute__((weak));              /* KIB jadro (falsecolor.c) */
static void ob_tick(uint32_t now);    /* FX302 R4 (definice u lvfix_native_preview) */
static void fx297_tick(uint32_t now);   /* FX297: znacky E1/E2 (definice za fire_healthy) */
volatile int lvfix_a1cover = 0;   /* FX296: kryt plati ⇒ lvplay / bs_end nemazou BMP do pruhledna (lvplay: weak extern) */
volatile int lvfix_nobnc = 0;   /* FX298 D-SE (lvplay weak): pred stream_end — hned nasleduje PB6 nebo restart PX6 do NE-1x3 rezimu ⇒ ser_var_end bez lv_bounce (nuluje ser_var_end) */
volatile uint32_t lvfix_ctl_n = 0;   /* FX298 C1 (crop_rec weak): kopie ctl_loops — handshake „ctl_task zpracoval novy crop_lv_target“ misto pevnych 300 ms pred restartem */
static uint32_t fx298_nbn = 0;   /* FX298: stream_end bez bounce */
static const uint32_t a1c_on = 1;   /* FX296 paka (0 = FX295) */
static uint32_t a1c_t0 = 0, a1c_cap = 0, a1c_n = 0, a1c_rd = 0, a1c_last = 0, a1c_ncap = 0;   /* FX296: epizoda, strop, citace, posledni doba krytu */
static void a1_ticks(void)   /* rl_task (m0_tick); UK4b: drive x5at_tick — X5 autotest odstranen, zustaly tiky produktu */
{
    a1a_tick((uint32_t)get_ms_clock());   /* FX170 */
    a1c_tick((uint32_t)get_ms_clock());   /* FX296 */
    DIAG_EV(LVFIX_EV_GD1, (uint32_t)get_ms_clock());   /* FX299 GD1 (kit) */
    DIAG_EV(LVFIX_EV_KIBOV, (uint32_t)get_ms_clock());   /* KIB FC0/HG1/KEY1 (kit) */
    ob_tick((uint32_t)get_ms_clock());   /* FX302 R4 */
    fx297_tick((uint32_t)get_ms_clock());   /* FX297 */
    x5_sess_log((uint32_t)get_ms_clock());   /* FX168 */
}
/* X5H-B (FX512, memory research_2026_11_06_x5h_hdmi/SYNTEZA.md): FX510 [M] na HDMI v x5 (mi 3050000 = (5,0)) platno X5H vzniklo (C0F04008 0x0B3CF6D4) a STALO ⇒ pojistka;
 * hypoteza H-hist: okno histogramu Canonu {0,0,1620,1080} mimo platno X5H, lvfix ho opravuje jen tickem rl_task (zavod). Tady synchronne v haku develop jobu FF34310C
 * (po zapisu okna Canonem v ssdevInit, pred kopii okna do zpravy snimku [R]): jen RAM ctx MEM(0x2D30C)+0xA0, poradi h → w → y0 → x0 (kazdy mezistav uvnitr [E 56/56]).
 * Ozbrojeno jen X5H na HDMI (x5hb_H != 0, nastavuje x5_te2_tick), radek EEKO (5,0). Zadne cekani ani MMIO (pravidla 4/5). */
static volatile uint32_t x5hb_W = 0, x5hb_H = 0, x5hb_y1 = 0, x5hb_jn = 0, x5hb_fix = 0, x5hb_pre = 0;
static void x5hb_job(void)
{
    const uint32_t H = x5hb_H;
    if (!H) return;
    if (*(volatile uint32_t *)((0x01E8053Cu + 0x10u) | 0x40000000u) != 5u || *(volatile uint32_t *)((0x01E8053Cu + 0x14u) | 0x40000000u) != 0u) return;
    const uint32_t c = MEM(0x2D30Cu);
    if (c < 0x1000u || c >= 0x20000000u || (c & 3u)) return;
    volatile uint32_t *hw = (volatile uint32_t *)(c + 0xA0u);
    x5hb_jn++;
    if (hw[0] + hw[2] > x5hb_W || hw[1] + hw[3] > H) {
        x5hb_pre = (hw[2] << 16) | (hw[3] & 0xFFFFu);
        const int o = cli(); hw[3] = x5hb_y1; hw[2] = 720u; hw[1] = 0u; hw[0] = 0u; sei(o);
        x5hb_fix++;
    }
}
static void x5_job_hook(uint32_t *regs, uint32_t *stack, uint32_t pc)
{
    (void)stack; (void)pc;
    const x5w_t *e = x5w_find(x5_act());
    uint32_t *job = (uint32_t *)regs[1];
    if (x5d_inner) return;   /* X5T15: nas 2. start (prava) — nic neposouvat */
    x5j_all++;   /* X5L1: develop joby Canonu (fps testeru) */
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
static void x5_job_hook_w(uint32_t *regs, uint32_t *stack, uint32_t pc) { if (fx_pwr_ev) return; x5hb_job(); x5_job_hook(regs, stack, pc); }   /* X5H-B: okno pred puvodnim hakem */

static volatile int      sslt_ret     = -1;
static volatile uint32_t sslt_hits    = 0;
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

static volatile int      engio_ret  = -1;
static volatile uint32_t prod_seen = 0;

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

 

 

/* B1315 — vytazeno z `dg_tick`, aby sla sonda spustit i mimo poll:
 * po zapisu sady potrebujeme vzorky po 500 ms, ne az za dalsich 5 s. */




/* B1318 BUG z B1317: guard `!= pvs_tab[i][4]` (piš jen registr, který má ještě
 * NATIVNÍ hodnotu) je správný pro JEDNORÁZOVÝ zápis, ale zabíjí schodiště —
 * po kroku 1 už žádný registr nativní není ⇒ kroky 2..8 postaví k=0, `pvs_late_n=0`
 * a `engio_write` se vůbec nezavolá. B1317 tedy fakticky změřilo jen krok 1.
 * ⇒ `only_native=0` guard vypne (schodiště přepisuje vlastní předchozí hodnotu). */

 

/* B1318 — zivost tehoz bufferu ve dvou okamzicich (jedine platne mereni,
 * [[feedback_liveness_jen_ze_stejneho_bufferu]]). Vraci 1 = zije. */

 

/* B1320 — sledovani POMALE smrti po schodisti: 8 vzorku po ~3 s (~24 s).
 * Log `SLOW <cas> zije|ZAMRZLO`; prvni `ZAMRZLO` rika, ZA JAK DLOUHO po zapisu
 * obraz umrel. Bez toho by se pomala smrt (B1317: az ve 20,7 s) jevila jako
 * „schodiste proslo, vse zije". */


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
/* okoli prvni predlohy: -0x10 .. +0x30 (aby byla videt i pripadna dvojice) */


#define EDO_HOOK_ADDR 0xFF290DA4
#define EDO_HOOK_ORIG 0xE92D47FC

static volatile int      edo_ret  = -1;
static volatile uint32_t edo_hits = 0;


/* ══ R031: LOV NA C0F115xx — kdo v X1 zapisuje instanci C0F11548 ═════════════
 * R030 dokazal, ze FUN_ff68b91c se v X1 NEVOLA (hits=0), ale hodnota
 * 1154c=0x027D0280 v shadow JE ⇒ musela projit jednou ze dvou cest:
 *   ROV = engio_write pair-list (0xFF290F9C)  ... 12270 volani/beh
 *   EDO = EngDrvOuts blokovy zapis (0xFF290DA4) ... 7887 volani/beh
 * Filtrujeme obe na C0F115xx. Pasivni. */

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
/* R059: TimerB substituce — nativ se ZACHYTI v pollu (2599, ne 2600 — nehadat),
 * a substituuje se v okamziku, kdy hodnotu pise Canon/crop_rec. */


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
/* U13: hradlo lsz_run (LSZ_RUN_INIT 0) se nikde necetlo ⇒ odstraneno. B1428: VYP natvrdo. B1427 zmeril `# LSZ seen=0` pri
                          * `EDO hits=16243` ⇒ blokovy zapis oktetu C0F11548 NEJDE
                          * pres EngDrvOuts, substituce by byla no-op. Nezapinat,
                          * dokud se nenajde skutecny zapisovac.
                          * ⇒ [[project_B1427_DUMP_ROZHODL_produkce_konci_na_1274_2026_09_19]] */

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
static const uint32_t te2r_run = TE2R_RUN_INIT;

#define E24_RUN_INIT 1   /* B1436: ZAP — posledni chybejici clanek.
                          * B1435 zmeril: capture ch 0x04 = 2399, prepro ch 0x17
                          * cte 2339, ale ch 0x16 (= C0F08184) je 1317 => OREZ je
                          * na vystupu prepro, ne v resizerech (ty jen skaluji —
                          * instanci 1 jsme prenastavili a vyrez se nehnul).
                          * E24 zveda presne tohle pole (SetEDmac(0x18) -> prod_v()
                          * = 2401); dosedlo v B1429 (ch 0x16 = 9610010).
                          * ⇒ [[reference_KTERA_LESRSZ_instance_rozhoduje_ODPOVED_2026_09_19]] */
static const uint32_t e24_run = E24_RUN_INIT;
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
static const uint32_t prod_run = PROD_RUN_INIT;
#define PROD_ON          prod_run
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
#define HIVT_ROWS        (LM->hivt_rows)   /* 2402 */
#define HIVT_NAT         (LM->nat->hivt)   /* 0x01BD2C78 */
#define HIVT_KEY(v)      ((((uint32_t)(v)) & ~0x40000000u) == HIVT_NAT)
static volatile uint32_t hivt_ready = 0, hivt_addr = 0, hivt_try = 0, hivt_bad = 0;
static volatile uint32_t hivt_hdr = 0, hivt_t = 0, hivt_chk = 0, hivt_nomem = 0;
static volatile uint32_t arm_t = 0, hivt_last_try = 0;   /* B1459/B1460 */
#define E24_REDIR_ADDR   (hivt_ready)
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
static volatile uint32_t pset_armed = 0;
static volatile uint32_t ps_rov = 0, ps_eng = 0, in_win = 0, eng_win = 0, rov_win = 0, sed_win = 0;   /* MOD64 */
static volatile uint32_t pset_seen[PSET_N], pset_subn[PSET_N], pset_pre[PSET_N];
static inline int pset_idx(uint32_t r)
{
    for (int i = 0; i < PSET_N; i++) if (pset_reg[i] == r) return i;
    return -1;
}
/* B1458 — SCHODISTE: hodnota se meni po krocich; klic = hi16 v rozsahu
 * nasich hodnot (0x524..0x961), cil = aktualni krok `stair_cur`. */
#define stair_cur (lm_p84(LM))   /* 25x: 08184 aktivniho rezimu (driv RAM kopie ARM_ROWS − 1 z armovani — pri prepnuti 24p ⇄ 25x by zustala stara) */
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
static uint32_t e24_st[12]; static volatile uint32_t e24_st_addr = 0;
static volatile int e24_st_cap = 0;
static uint32_t e24_pp[4], e24_pw[4][16];
static volatile uint32_t e24_np = 0;
static volatile uint32_t hd10_sub = 0, hd10_addr = 0, hd10_calls = 0, hd10_gate = 0;
static uint32_t hd10_r2[4];
static uint32_t hd10_cw[2][16], hd10_ca[2];
static volatile uint32_t hd10_ncap = 0;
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
    return rawv - 1u;   /* Bilal: (RAW_V − 1) + PREVIEW_RECOVER, na 5D3 vzdy 0 (U13: #define odstranen) */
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

static volatile uint32_t geo_lists = 0;

#define ROV_HOOK_ADDR 0xFF290F9Cu
#define ROV_HOOK_ORIG 0xE8900006u        /* ldm r0,{r1,r2} */
#define ROV_MAXPAIR   512                /* B1509: bylo 128 — ROM list 0xFF95BCD0 ma 196 paru, C0F37AD0 je na pozici 146 ⇒ nikdy nesubstituovan */

static volatile int      rov_ret  = -1;
static volatile uint32_t rov_hits = 0;   /* vsechny commity pair-listu */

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
static volatile uint32_t arb_seen = 0;   /* UK24: arb_sub (bez zapisovatele) pryc ⇒ logy 0 */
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
    uint32_t t = h4_sub + h3_sub + p84_sub + e24_a_sub + e24_s_sub;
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
/* FX250 HP (18.10., research_2026_10_18_o4_rec/OKNO_1x3_REC_2026_10_18.md [M]): okno STOP→START v 1x3 REC o ~150 us delsi nez fx100 (11.10.), rov 4,5 → 8,3 us
 * na volani pri STEJNE logice (rov_fast/hd_start_note beze zmeny) ⇒ cena volani = rozlozeni kodu/dat; roztrzene snimky 1x3 REC (−25 r.) za nejdelsimi okny.
 * Za REC v 1x3 se listy, ktere rov_fast uz naucene preskakuje (rc_skip: bez PSET/HEAD/6804, bez substituce), vraci hned na zacatku rov_hook (rq, 2 radky
 * cache dat, zadne dalsi volani). STOP/START listy nikdy (sw_stop_wait / hd_start_note). Semantika = rc_skip; vynechane jsou jen citace rov_win/hk_t*.
 * FX251: HP natrvalo (FX250 [M] ON med 2555 / max 2729 / 0 vadnych vs OFF 2645 / 2890 / 4 + ASSERT) ⇒ U13: paky hp_ab (ABAB) a hp_def pryc, rq.on = 1 na startu klipu. */
#define RQ_N 12u
static struct { volatile uint32_t on, n, a[RQ_N], hit; } rq __attribute__((aligned(32)));
static volatile uint32_t hp_clip = 0, hp_log_on = 0, hp_log_n = 0, rs_tear = 0;   /* FX251: stav paky zachyceny pred vynulovanim (LVR az ~3 s po REC); roztrzene snimky za CELY klip */
static uint8_t rc_rq[RC_N];
static volatile uint32_t eng_rwin = 0;   /* FX250: zapisy EngDrvOut v okne za REC (engio_hook vraci hned, PL64) */
/* FX250: okno STOP→START MIMO REC po sekundach (max, pocet > 2,6 ms, > 2,7 ms = wd_late, opakovani pyramidy) — 16 s pred REC do LVR */
static volatile uint32_t ow_max = 0, ow_26 = 0, ow_i = 0, ow_snap_ok = 0, ow_sum = 0, ow_n = 0, ow_mean_last = 0;   /* TS1: soucet/pocet pro prumer okna za s */
static uint16_t ow_r[16][4], ow_snap[16][4];
/* FX252 CM (18.10.): crop_rec CM53 (cache adtg_hook i MIMO REC, ~340–446 us v okne) MIMO REC jen v 1x3 (lvfix_on, LV, ne menu) — rozhodnuto ON
 * (FX272 [M] ABAB: ON 0,55 opak. pyramidy/s vs OFF 7–11/s); mimo 1x3 / za REC / v menu crop_aclive = 0 (= FX251). Za kazdou 20s fazi: sekundy, opakovani
 * pyramidy, oken > 2,7 ms, max okna, zasahy / plne vypocty / neshody kontroly + duvody plnych vypoctu (CC1) ⇒ LVR (posl. 12) + BOOTFIX po parech. */
extern volatile int crop_aclive __attribute__((weak));
extern int crop_czw __attribute__((weak)), crop_czw_req __attribute__((weak));   /* X0: crop_rec varianta cteni CENTER_Z (0 3.5K, 1 UHD, 2 4K, 3 3K vys.) — KONFIG + sonda X0 (lvfix_m0.inc) */
extern volatile int crop_czw_ina __attribute__((weak)), crop_czw_n __attribute__((weak));   /* X0: paka IN-A/okno (1 koherentne) + citac zapisu v engio haku */
extern int crop_mood_hfr(int cfg) __attribute__((weak));   /* HFR1: crop_rec — fps×1000 HFR presetu, na ktery cili (0 = fps Canonu; 3x3 39 = 38977, K2a FX721); cfg 1 = volba v menu (KONFIG);
                                                           * FPS1: cfg 2 = A << 16 | B, 3 = HEAD3 << 16 | HEAD4 bezicího radku Frame rate (0 = preset 14 neaktivni), 4 = pocet zachyceni */
extern int fps_get_current_x1000();   /* jadro (fps.h): fps ze stinu casovacu A/B */
extern volatile uint32_t crop_ac_lhit __attribute__((weak)), crop_ac_lmiss __attribute__((weak)), crop_ac_mism __attribute__((weak));
extern volatile uint32_t crop_ac_mnew __attribute__((weak)), crop_ac_mfull __attribute__((weak)), crop_ac_mchg __attribute__((weak)), crop_ac_mlong __attribute__((weak)), crop_ac_fl __attribute__((weak));
#define CM_PH_S 20u
#define CM_RN 24u
#define CM_LOGMAX 80u   /* CC1: fazi do BOOTFIX (driv 20 ⇒ T2 25 min zalogoval jen prvnich ~5 min) */
typedef struct { uint8_t post, s; uint16_t pyr, n27, wmax, hit, miss, mism, mnew, mfull, mchg, mlong, fl; } cmph_t;
static uint32_t cm_c0[5];   /* CC1: citace crop_rec na zacatku faze (novy klic, plna cache, zmena obsahu, dlouhy seznam, vyprazdneni) */
static inline uint32_t cm_cc(int i) { return !&crop_ac_mnew ? 0u : i == 0 ? crop_ac_mnew : i == 1 ? crop_ac_mfull : i == 2 ? crop_ac_mchg : i == 3 ? crop_ac_mlong : crop_ac_fl; }
static cmph_t cm_r[CM_RN];
static volatile uint32_t cm_n = 0, cm_s = 0, cm_pyr = 0, cm_n27 = 0, cm_wmax = 0, cm_h0 = 0, cm_m0 = 0, cm_x0 = 0, cm_dumped = 0, cm_post = 0;   /* cm_post: faze zacala do 5 s po konci REC (on |= 2) */
static void cm_close(uint32_t now, uint32_t ch, uint32_t cmi, uint32_t cx)   /* FX256/FX258: uzavrit fazi (i prerusenou ≥ 5 s), par hned do BOOTFIX */
{
    cmph_t *e = &cm_r[cm_n % CM_RN]; cm_n++;
    e->post = (uint8_t)cm_post; e->s = (uint8_t)cm_s; e->pyr = (uint16_t)(cm_pyr > 65535u ? 65535u : cm_pyr); e->n27 = (uint16_t)(cm_n27 > 65535u ? 65535u : cm_n27);
    e->wmax = (uint16_t)(cm_wmax > 65535u ? 65535u : cm_wmax); e->hit = (uint16_t)((ch - cm_h0) > 65535u ? 65535u : ch - cm_h0);
    e->miss = (uint16_t)((cmi - cm_m0) > 65535u ? 65535u : cmi - cm_m0); e->mism = (uint16_t)((cx - cm_x0) > 65535u ? 65535u : cx - cm_x0);
    {   uint16_t *cc[5] = { &e->mnew, &e->mfull, &e->mchg, &e->mlong, &e->fl };   /* CC1 */
        for (int i = 0; i < 5; i++) { const uint32_t d = cm_cc(i) - cm_c0[i]; *cc[i] = (uint16_t)(d > 65535u ? 65535u : d); } }
    cm_s = 0;
    if (!(cm_n & 1u) && cm_n <= CM_LOGMAX && fio_ok()) { cm_dumped = cm_n;
        FILE *fb = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT");
        if (fb) { static char cb[640]; int m = snprintf(cb, sizeof(cb), "t=%d FX252 CM53 mimo REC par %d (1x3, %d s/faze, prerusena >= 5 s se pocita) [po REC: s pyr >2700 max hit miss mism | novy plna zmena dlouhy vyprazd]:", (int)now, (int)(cm_n / 2u), (int)CM_PH_S);
            for (uint32_t j = cm_n - 2u; j < cm_n && m < (int)sizeof(cb) - 48; j++) { const cmph_t *q = &cm_r[j % CM_RN]; m += snprintf(cb + m, sizeof(cb) - m, " [%d: %d %d %d %d %d %d %d | %d %d %d %d %d]", (int)q->post, (int)q->s, (int)q->pyr, (int)q->n27, (int)q->wmax, (int)q->hit, (int)q->miss, (int)q->mism,
                                                                                                          (int)q->mnew, (int)q->mfull, (int)q->mchg, (int)q->mlong, (int)q->fl); }
            if (m > (int)sizeof(cb) - 2) m = (int)sizeof(cb) - 2;
            cb[m++] = '\n'; FIO_WriteFile(fb, cb, (size_t)m); FIO_CloseFile(fb); } }
}
static void rov_fast_b(uint32_t *regs);
static void rov_fast(uint32_t *regs)
{
    uint32_t *b = (uint32_t *)regs[0];
    int rec = (RECORDING && lvfix_on) ? 1 : 0;
    if (rec != (int)rc_rec) { rc_rec = (uint32_t)rec; rc_used = 0; rq.n = 0; }      /* novy REC / konec REC ⇒ zapomenout; FX250: i rychla vetev rq */
    if (!rec || !b || ((uint32_t)b & 3)) { rov_fast_b(regs); return; }
    int ri = -1;
    for (uint32_t i = 0; i < rc_used; i++) if (rc_a[i] == (uint32_t)b) { ri = (int)i; break; }
    if (ri >= 0 && !rc_crit[ri] && rc_scan[ri] >= RC_LEARN && !rc_sub[ri]) { rc_skip++;
        if (!rc_rq[ri]) { rc_rq[ri] = 1; const uint32_t a = (uint32_t)b & 0x0FFFFFFFu, n = rq.n;   /* FX250 HP: naucit rychlou vetev (jednou za list a REC) */
            if (n < RQ_N && a != (0xFF95C360u & 0x0FFFFFFFu) && a != (0xFF95C2F8u & 0x0FFFFFFFu) && a != (0xFF95FD6Cu & 0x0FFFFFFFu)) { rq.a[n] = (uint32_t)b; rq.n = n + 1u; } }
        return; }
    if (ri >= 0 && rc_scan[ri] >= RC_LEARN && !rc_oth[ri] && rc_np[ri]) {   /* MOD67: rychla cesta (sub nebo citlivy); PL70: i tvrde */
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
    if (ri < 0 && rc_used < RC_N) { ri = (int)rc_used; rc_a[ri] = (uint32_t)b; rc_scan[ri] = 0; rc_sub[ri] = 0; rc_crit[ri] = rc_is_crit(b); rc_hard[ri] = rc_is_hard(b); rc_oth[ri] = 0; rc_np[ri] = 0; rc_rq[ri] = 0; rc_used++; }
    uint32_t s0 = rov_subsum(), p0 = pset_sum();
    rov_fast_b(regs);
    if (ri >= 0) {
        uint32_t ds = rov_subsum() - s0, dp = pset_sum() - p0;
        rc_scan[ri]++; if (ds) rc_sub[ri]++; if (ds != dp) rc_oth[ri] = 1;
        if (rc_scan[ri] == RC_LEARN && !rc_oth[ri] && (rc_sub[ri] || rc_crit[ri])) {   /* naucit pozice PSET/HEAD/08184/6804 (1× za REC) */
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
 * ceka (lvfix_ttl_wait, max 8 ms = termin, nahravani ma prednost). Overi, ze zaznam snese posun komprese o RD (Half 5–7 ms). Paka r4b1_on pryc v UK24 (FX228 0) ⇒ jen R5 (r5_keep).
 * FX227 v2: FX226 [M] „cekala prum 9 us“ = mereni NEPLATNE — (1) pocitaci semafor nastradal give ze snimku pred 1. kompresi (arm 213 / komprese 195), (2) CBR_VSYNC
 * (mlv_lite posle kompresi) bezi PRED raw_lv_vsync (slurp; state-object.c r. 83/87) ⇒ casovac od slurpu startoval az po zacatku komprese. Ted: rezervace ve STOP x5
 * (r4b_pend, jako c1_res v R4b2), konec fiktivniho RD = STOP + 8,9 ms (RD a1 startuje ~2,9 ms po STOP [M] + 6 ms); give jen kdyz komprese opravdu ceka (r4b_wait pod cli). */
static void *r4b_sem = 0;
static volatile uint32_t r4b_arm = 0, r4b_give = 0, r4b_hpbad = 0, r4b_n = 0, r4b_sum = 0, r4b_max = 0, r4b_to = 0, r4b_pend = 0, r4b_wait = 0, r4b_nw = 0;
/* FX309 Ř1 (memory research_2026_10_22_lehci_full_rec/A_ROZPOCET_SBERNICE.md) [M FX303–FX308 R5T]: 7/8 neuplnych snimku prislo po intervalu, kde termin komprese
 * (r4b_tick, STOP + r5_dl ~8,5 ms) pustil TTL drive, nez dobehl RD nahledu (konec 8,6–9,9 ms); bez prekryvu 0 z ~180. RD a TTL navic sdili read conn 1 (FX234).
 * ⇒ v klipu ES2 termin TTL nepusti, dokud RD bezi (r5_rdrun); pusti ho konec RD (e2_rd_done, FX232 R4b2). Pojistka: semafor lvfix_ttl_wait 45 ms; r5_rdrun se nuluje i ve STOP. */
static volatile uint32_t r5_rdrun = 0, r5_dldefer = 0, r5_dlre = 0, r5_dlforce = 0;   /* FX313: odklad terminu po 1 ms max 4× (RD bez e2_rd_done = rewind/abort), pak komprese jede */
/* BPP1 (16.10.2026): roztec ch4 z deskriptoru slurpu (SetEDmac(4) xb = raw_info.pitch) — driv pevne 0xE38 = 2080 · 14/8 ⇒ s nekomprimovanym
 * 12/10 b (PACK32 za REC: 3120 / 2600 B) by r vychazel 0,857× / 0,714× ⇒ r < ch4_early 2375 ⇒ PL69 abort ch4 KAZDY snimek. 14 b beze zmeny. */
static volatile uint32_t sw_pitch4 = 0xE38u, sw_p4n = 0, sw_p4clip = 0;
volatile int lvfix_ld_ok = 0;   /* BPP1: export pro mlv_lite — 1x3 FIRE s plnou sadou prepro (digitalni zisk 0x12 nese celou vysku) */
static const uint32_t ld_fire_on = 1;   /* FX194: paka — 0 = mlv_lite heuristika jako driv (LD ve FIRE tise 14 b) */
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
static volatile uint32_t hk_cur[HK_N], hk_calls[HK_N];   /* MOD63: pocet volani kazdeho hooku */
#define WL_N 64
typedef struct { uint32_t n, canon, hk; uint32_t b[WL_N], t[WL_N], d[WL_N]; } wl_t;
  static wl_t wl_cur;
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
/* FX297 E2 (research_2026_10_20_sensor_switch R3 E2): FIRE po snimcich — epocha = 1. STOP x1 po mezere > 120 ms (restart / bounce / Pause-Resume); od nej cas
 * 1. plneho snimku developu a 1. rady 3 / 6 plnych po sobe (STOP hak, jen citace) vs 1. fire_healthy (tik) ⇒ podklad FX299 (N plnych misto min 1200 ms + okno 1 s).
 * Casy ulozene +1 (0 = nevideno). Rezim epochy (lvfix_on) cte az tik — v haku zadne volani crop_rec. */
static volatile uint32_t e2f_tl = 0, e2f_t0 = 0, e2f_ep = 0, e2f_nfr = 0, e2f_run = 0, e2f_f1 = 0, e2f_n1 = 0, e2f_f3 = 0, e2f_f6 = 0, e2f_n6 = 0;
static inline void e2f_frame(uint32_t full)
{
    const uint32_t tu = (uint32_t)get_us_clock();
    if (!e2f_tl || tu - e2f_tl > 120000u) { e2f_t0 = tu; e2f_ep++; e2f_nfr = 0; e2f_run = 0; e2f_f1 = 0; e2f_n1 = 0; e2f_f3 = 0; e2f_f6 = 0; e2f_n6 = 0; }
    e2f_tl = tu; e2f_nfr++;
    if (!full) { e2f_run = 0; return; }
    e2f_run++;
    const uint32_t dt = (tu - e2f_t0) / 1000u + 1u;
    if (!e2f_f1) { e2f_f1 = dt; e2f_n1 = e2f_nfr; }
    if (e2f_run == 3u && !e2f_f3) e2f_f3 = dt;
    if (e2f_run == 6u && !e2f_f6) { e2f_f6 = dt; e2f_n6 = e2f_nfr; }
}
/* FX36 (07.10., user: v 16:9 orezu „mini zaseky“ = vynechane snimky) — PASIVNI mereni plynulosti po snimcich (STOP list): kumulativne
 * develop vynechal (ukazatel ch 0x0A beze zmeny) a LCD nove snimky (ch5 C0F04508 presel do jineho ze 4 display bufferu). Osa 1×/s v ht[]. */
static volatile uint32_t fx36_dvd = 0;   /* UK24: fx36_lcd (bez zapisovatele) pryc ⇒ ht.lcd 0 */
static volatile uint32_t is13_cache = 0;   /* B1508: zivy 6804 = rezim 1x3 (ctl uloha) — FX46 deklarace driv kvuli STOP hacku */
/* FX37 (07.10.): FX36 = 16:9 30 s plynule (lcd = sw, dvd 0), pak zamrz s ZDRAVYM ch4 a developem 25 celych/s (fz 7) ⇒ develop zpracovava STARA data.
 * Vstup developu = pyramida/Shrek zapisovaci kanaly 0x13/0x14 (C0F26308/C0F26408; 26.09. SHREK1[W]/SHREK2[W] nedobehl). Po snimcich: ukazatel beze zmeny = kanal stal. */
static volatile uint32_t fx37_s13 = 0, fx37_s14 = 0;
/* FX56 (08.10., FX55: 1. beh „laggy“ od startu — sady pyramidy A/B se opakuji po dvou, s13 6–12/s, pak zviseni Shreku ve 46 s;
 * 2. beh s13 0/s, 246 s bez zaseku; zdrave FIRE ~0–0,6/s) ⇒ opakovani pyramidy za posledni s je kriterium zdravi FIRE: > PYR_REP_MAX
 * ⇒ nezdravy ⇒ boot screen / PL80 udela reinit LV (jako u malo celych snimku). */
static volatile uint32_t pyr_rep_s = 0, pyr_bad_s = 0;   /* FX64: pyr_bad_s = sekund v kuse s opakovanim > PYR_REP_MAX */
#define PYR_REP_MAX 3u
#define PYR_BAD_SEC 3u
/* FX38 (07.10.): FX37 zachytil zamrz — 0x13/0x14 stoji od te same sekundy jako ch4 (#8), p13 = PRESNY konec L0 (0x8DFF00 = 2272 r. × 4096) ⇒ kanal dopsal snimek
 * a uz nebyl znovu spusten. Po snimcich pri STOP: bezi-li 0x13/0x14 (C0F26300/C0F26400 bit 0) a posunul-li se vstup prepro ch 0x18 (C0F26808). */
/* FX38b: + Canonovy priznaky dokonceni zapisu pyramidy MEM(0x2D328)/(0x2D32C) (CBR FF344BA8/FF344B80; START FF34554C je nuluje a pri 0 hlasi SHREK1/2[W]).
 * UK24: citace fx38_r13/r14/m18/c13/c14 nemely zapisovatele ⇒ pryc, ht.r13/r14/m18/c13/c14 = 0. */
/* K4 (18.11., memory SESSION_SAVE_2026_11_18_FX691/FX692/FX693_VYSLEDEK, research_2026_11_18_ch4/SYNTEZA): strazce RAW kanalu ch4 (slurp ML).
 * [M FX689–693] ve 3x3 40p 8 b po REC stop / prehravaci / prepnuti rezimu prenos ch4 obcas prestane dobihat (bit0 drzi, ML ho kazdy snimek zive
 * prezbroji); abort takoveho kanalu (FX59 ve FIRE, PL37, es_gate) nastavi +0x34 = 3, ktere uz nikdo nevynuluje ⇒ REC se nerozbehne do vypnuti.
 * Zaverecna sekvence zapisoveho ISR Canonu (+4 := 0, +0x34 := 0, +0 := 4, stav ovladace 4EE20 := 0 [R B_rom §3]) ch4 zastavi za <= 1 us [M FX691–693 32/32].
 * Spoustece (jen mimo REC a prehravac, po vypinaci nic; max 1× za 2 s):
 *  (a) x1 mimo FIRE: ch4 bezi pri K4_N x1 STOPech po sobe (typ 2: data tecou, prenos nedobehne); prirozene rady [M FX692 + FX693 55 491 rad] <= 7;
 *  (b) kdekoli: stin +0x34 != 0 pri bezicim ch4 ve 3 STOPech po sobe (zaklineni; zdravy abort ISR dokonci za us);
 *  (c) x1 mimo FIRE: pri slurpu ML zivy ch4 s 0 B (ukazatel = adresa) v K4_Z slurpech po sobe (typ 1) — ve zdravem LV 0× [M FX691 + FX692 ~60 000
 *      slurpu]; FX693 4/4 epizod po 2 slurpech bez opakovanych snimku (FX692 se spoustecem jen a pri 20: 6× „LV opakuje snimky“).
 * Pricina onsetu (odbocka 0x12 ve 40p) = v1.1. Stav jen RAM (lvtest, KONFIG): lvfix_k4 [0] zasahu, [1] ok (bit0 0 do 200 us), [2] fail, [3] a, [4] b,
 * [5] ms posledniho, [6] pre bit0 | 0x34<<8 | stav<<16, [7] post, [8] pre ukazatel − adresa, [9] us do bit0 0, [10] c, [11] rad >= 40 STOPu (K4 nepomohl);
 * lvfix_k4h: prirozene konce rad ch4 mimo FIRE delky 1–3 / 4–7 / 8–11 / (12+ = K4 a). */
#define K4_N 12u
#define K4_Z 2u
static volatile uint32_t lvfix_k4[12] = { 0 }, lvfix_k4h[4] = { 0 };
/* K4R (FX719, 23.11.2026, memory research_2026_11_23_40p_KD_robustnost/B_robustnost.md §2): mrtvy ch4 za REC = tentyz HW stav jako K4 typ 1 v LV (ch4 zbrojeny, 0 B,
 * ukazatel = adresa) vznikly na prechodu LV→REC; K4 (a/b/c) je hradlovan !RECORDING ⇒ prezije cely klip (2/1 769 klipu: FX716 LVR77, FX718 LVR82, rows 0 od STOP 0,
 * E40 ISR 0, stary obsah do komprese). Detektor (i) x1 STOP za REC v klipu E40: ch4 bezi, E40 nezbrojil, 0 radku [M 0 z ~285 000 cistych STOPu]; (ii) nasledny slurp ML:
 * ch4 bezi a pd 0 (kriterium K4 c). Akce: snimek (i) zahodit BEZ abortu (abort ⇒ 0x34 := 3), ve (ii) sekvence K4 (zaverecna sekvence zapisoveho ISR Canonu, 348/348
 * v LV za <= 2 us) PRED prezbrojenim ML ⇒ ML zbroji stojici kanal, E40 se vrati sam. Vlastni rozpocet 3/klip, >= 2 snimky mezi zasahy. KONSTANTA od FX720
 * (FX719 [M]: provokace paka 0 ⇒ 3/3 mrtve, paka 1 ⇒ 1/1 obnoveno presne dle predikce, 0 falesnych zasahu; detektor 0/285 000 cistych STOPu; K4 v LV 348/348).
 * Testova provokace FX719 (lvfix_k4c_defer / lvfix_k4c_pending, lvtest cast „40p K4R provoke“) splnila ucel ⇒ pryc v UK24. Po vypinaci nic. */
static volatile uint32_t lvfix_k4r[16] = { 0 };   /* KLIP: [0] 1 = aktivni (konstanta FX720) [1] STOP s (i) [2] slurp s (ii) [3] zasahu [4] ok [5] fail [6] max us do bit0 0 [7] zahozeno [8] pre-stav
                                             (bit0 | 0x34 << 8 | 4EE20 << 16) [9] snimek posl. zasahu [10] znovu-zaklineni do 8 sn. [11] rozpocet vycerpan
                                             CELKEM: [12] [13] rezerva (provokace K4R pryc v UK24) [14] klipu s (i) [15] rezerva */
static volatile uint32_t k4r_i = 0, k4r_n = 0, k4r_last = 0, k4r_clip = 0;
static volatile uint32_t rs_n;   /* K4R: predbezna deklarace (definice u PL65 nize) — snimek klipu pro rozpocet */
static inline uint32_t k4_st(void) { return (MEM(0xC0F04400u) & 1u) | (((uint32_t)shamem_read(0xC0F04434u) & 0xFFu) << 8) | ((MEM(0x4EE20u) & 0xFFu) << 16); }
static void k4_stop(int why)   /* why: 0 = a, 1 = b, 2 = c */
{
    const uint32_t now = (uint32_t)get_ms_clock();
    if (lvfix_k4[5] && now - lvfix_k4[5] < 2000u) return;
    lvfix_k4[0]++; lvfix_k4[why == 2 ? 10 : why ? 4 : 3]++; lvfix_k4[5] = now;
    lvfix_k4[6] = k4_st(); lvfix_k4[8] = MEM(0xC0F04408u) - (uint32_t)shamem_read(0xC0F04408u);
    const int o = cli(); EngDrvOut(0xC0F04404u, 0u); EngDrvOut(0xC0F04434u, 0u); EngDrvOut(0xC0F04400u, 4u); MEM(0x4EE20u) = 0u; sei(o);
    const uint32_t t0 = (uint32_t)get_us_clock(); uint32_t d = 0;
    while ((MEM(0xC0F04400u) & 1u) && (d = (uint32_t)get_us_clock() - t0) < 200u) { }
    lvfix_k4[9] = (uint32_t)get_us_clock() - t0; lvfix_k4[7] = k4_st();
    if (MEM(0xC0F04400u) & 1u) lvfix_k4[2]++; else lvfix_k4[1]++;
}
static void k4r_fix(void)   /* K4R (ii): sekvence K4 za REC (jako k4_stop, vlastni rozpocet a citace) */
{
    if (k4r_n >= 3u || (k4r_n && rs_n - k4r_last < 2u)) { lvfix_k4r[11]++; return; }
    if (k4r_n && rs_n - k4r_last <= 8u) lvfix_k4r[10]++;
    k4r_n++; k4r_last = rs_n; lvfix_k4r[3]++; lvfix_k4r[9] = rs_n; lvfix_k4r[8] = k4_st();
    const int o = cli(); EngDrvOut(0xC0F04404u, 0u); EngDrvOut(0xC0F04434u, 0u); EngDrvOut(0xC0F04400u, 4u); MEM(0x4EE20u) = 0u; sei(o);
    const uint32_t t0 = (uint32_t)get_us_clock(); uint32_t d = 0;
    while ((MEM(0xC0F04400u) & 1u) && (d = (uint32_t)get_us_clock() - t0) < 200u) { }
    d = (uint32_t)get_us_clock() - t0; if (d > lvfix_k4r[6]) lvfix_k4r[6] = d;
    if (MEM(0xC0F04400u) & 1u) lvfix_k4r[5]++; else lvfix_k4r[4]++;
}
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
static volatile uint32_t slr_t = 0, slr_n = 0; static int slr_ret = -99, slr_inst = 0;
/* FX246 ES „early slurp“ (FX241/FX243 [M]: za REC s nahledem slurp ML az 2,7–4,1 ms po STOP — state-object vsync_func vola module_exec_cbr(CBR_VSYNC) PRED
 * raw_lv_vsync; proud dalsiho snimku 3.3K startuje ~3,7 ms po STOP ⇒ pozdni slurp = posunuty RAW / mozaika; 16:9 nema radky na zkraceni cteni):
 * za REC (R5) zbrojime ch4 pro dalsi snimek HNED ve STOP x5 (edmac_raw_slurp do ciloveho bufferu mlv_lite = mlvl_next_raw) a pozdni slurp ML preskocime —
 * volani BL edmac_raw_slurp v raw_lv_vsync presmerovano na es_gate. Bez raneho zbrojeni es_gate = slr_hook + edmac_raw_slurp (= drivejsi logovaci hacek FX59). */
extern void raw_lv_vsync(void);
extern WEAK_FUNC(ret_0) uint32_t mlvl_next_raw(void);
/* U13: paka r5_es (1, FX246/FX301 ES za REC) ⇒ konstanta; ES zbroji jen pri es_ok (hak edmac_raw_slurp nainstalovan). */
#define R5_TTLMAX 39500u   /* U13: paka r5_ttlmax ⇒ konstanta. FX249: REC s nahledem jen kdyz konec RD + T_c ≤ tohle (us po STOP) — FX246 [M] 16:9 3.3K rozbiti od 41,2 ms, OK ≤ 40,4 */   /* FX247: 16:9 Full REC s nahledem za REC (FX246 [M] ✗ sbernice) — jen experiment */
static volatile uint32_t es_site = 0, es_ok = 0, es_dst = 0, es_w = 0, es_h = 0, es_ing = 0;
static volatile uint32_t es_arm = 0, es_skip = 0, es_flow = 0, es_lost = 0, es_mis = 0, es_mab = 0, es_busy = 0, es_tmin = 0, es_tmax = 0;
static int es_ret = -99;
/* FX301 ES2 (memory research_2026_10_22_169_full_rec/R1_CH4_ISR.md): 3.3K 16:9 Full REC s nahledem se rozbiji v ZACHYTAVANI — ch4 dalsiho snimku zbroji ES (STOP hak)
 * nebo slurp ML (vsync), oba v uloze Evf; s a1 prijdou o 0,6–2,3 ms pozdeji [M FX246 slurp az 5,4 ms] ⇒ pri blankingu 4,42 ms ch4 prijde o zacatek snimku a dalsi
 * snimky se retezi (ES nezbroji, protoze ch4 jeste bezi). ES2 = zbrojit ch4 na dalsi slot HNED v ISR dokonceni ch4 (WriteDMACInterrupt FFA028C8 vola complete CBR
 * v ISR a sam tam restartuje kanaly [R]; Connect/Set/StartEDmac = jen MMIO) ⇒ cas zbrojeni = HW konec snimku, nezavisle na Evf/vsync/compress_task.
 * Faze: dokonceni ≥ 20 ms po poslednim STOP haku (jinak snimek posunuty ⇒ zalozni ES/slurp), vsync predchoziho snimku probehl (mlvl_next_raw plati), ch4 stoji.
 * ES2b: ve STOP haku ch4 jeste pise stary (neuplny) cil ⇒ proud uz netece ⇒ hned abort ⇒ ES zbroji dalsi snimek ⇒ ztrata jen 1 snimku misto kaskady.
 * ES2 + ES2b vzdy v klipu 3.3K 16:9 Full (FX301/FX303). Jen za REC v R5 (r5_keep), po vypinaci nic. */
static volatile uint32_t es2_n = 0, es2_late = 0, es2_nov = 0, es2_busy = 0, es2_reg = 0, es2_nd0 = 0, es2_vsn = 0xFFFFFFFFu, es2_tarm = 0, es2_dtn = 0, es2_ab_n = 0, es2_ab_f = 0, es2_ab_mv = 0;
static volatile int32_t es2_dtmin = 0, es2_dtmax = 0;
static volatile uint32_t es2_now = 0, es2_act = 0;   /* es2_now = r0_rec_no zvolil 16:9 plne cteni s nahledem (jen pres ES2); es2_act = tento klip (PREPARING ⇒ STOPPED) */
static volatile uint32_t es2_ivn = 0, es2_ivbad = 0, es2_tprev = 0; static volatile int32_t es2_ivmin = 0, es2_ivmax = 0;   /* R2: interval STOP→STOP − 41 708 us (zpozdeni Evf, M3) */
static volatile uint32_t es2_tisr = 0;   /* FX303: cas posledniho ISR dokonceni ch4 (= HW konec snimku) pro osu RD vuci proudu (R5T hw) */
/* FX317 recon (pasivne, 1 cteni RAM ctx): VD (Blanking DeadLine nastavi ctx+0x3C, kdyz handler bezi) uz pred nasim START hakem? [M FX316: RD +0,5 ms jen kdyz
 * START hak ≥ ~4,03 ms po ISR] ⇒ x3 0x20 = +3C uz pri START haku, 0x40 = +3C pri startu RD; citace VD pred START × RD pozde (> 4,5 ms). */
static volatile uint32_t g1_vdst = 0, g1_vdrd = 0, g1_lvd = 0, g1_lnvd = 0;
static void g1_hnote(uint32_t now, r5t_t *e)   /* FX317: z engio START haku (1× za snimek za REC) — H = ISR ch4 → nas START hak (us) */
{
    const uint32_t h = now - es2_tisr;
    if (!es2_tisr || h >= 20000u) return;
    g1_hn++; if (h > 3500u) g1_h35++; if (h > 3700u) g1_h37++; if (h > 4000u) g1_h40++; if (h > g1_hmax) g1_hmax = h;
    kc_hnote(h);   /* FX633 KC1: histogram H po 0,25 ms */
    if (evf_ctx_ok() && MEM(EVF_CTX + 0x3Cu)) { e->x3 |= 0x20u; g1_vdst++; }
}
static void g1_rdnote(uint32_t now, r5t_t *e)   /* FX317: z e11 pri startu RD za REC — RD start po ISR ch4 (us); proud dalsiho snimku ~5,37 ms [M FX303] */
{
    const uint32_t d = now - es2_tisr;
    if (!es2_tisr || d >= 20000u) return;
    g1_rdn++; if (d > 4500u) g1_rd45++; if (d > 4800u) g1_rd48++; if (d > g1_rdmax) g1_rdmax = d;
    if (!e) return;
    if (evf_ctx_ok() && MEM(EVF_CTX + 0x3Cu)) { e->x3 |= 0x40u; g1_vdrd++; }
    if (d > 4500u) { if (e->x3 & 0x20u) g1_lvd++; else g1_lnvd++; }
}
static volatile uint32_t r0_keepm = 0, r0_lost = 0, r0_lostm = 0; static volatile int32_t r0_ka1 = -1;   /* FX309: podminky keep pri PREPARING, ztraceny souhrn R0 */
/* FX304 [M FX303]: s posunem OB 50 zacina proud 5,37 ms po HW konci snimku; RD start ≤ 5,0 ms ⇒ snimek cely (n 54), 5,1–5,2 ms ⇒ ch4 prisel o 3–12 r. (3/3)
 * ⇒ start RD pozdeji nez R5_RDLATE us po ISR dokonceni ch4 = snimek bez RD (cesta jako TTL: rollback + rewind, komprese neceka). Jen klip ES2 (3.3K 16:9 Full). 0 = vyp. */
#define R5_RDLATE 5000u   /* us: FX327 [M FX326] po HEAD1 neuplne 10/10 po RD 5,09–5,16 ms po ISR, bezne klipy max 4,45 ms ⇒ pojistka zaznamu (FX305: pred HEAD1 nepomahala) */
static volatile uint32_t r5_rdlate_n = 0;
/* FX306 (user 22.10. „obcas blika ruzovy snimek“) [M FX305]: ruzove bliknuti = nahled snimku, ktery ES2b pri STOP nasel neuplny (ch4 prisel o 6–12 r.; licha ztrata
 * = prohozena Bayer faze) — RD tohoto intervalu cte prave jeho slot (r5_done) ⇒ neuplny snimek bez a1 (nahled drzi posledni cely snimek). FX306/FX307: ridsi a1 (kazdy 3.) vratil zapisu jen +5 % ⇒ zamitnuto. Pasivne: u prvnich 4 neuplnych snimku prumer RAW r. 9 (posledni OB r. pri OB50) a r. 10 (1. obrazovy) + levy OB
 * ⇒ r. 9 jako obraz = snimek posunuty (ztrata na zacatku), r. 9 jako cerna = chybi konec; reference = 1 cely snimek klipu. */
static volatile uint32_t es2_skrd_n = 0, es2_clip = 0, es2_pk_n = 0, es2_ref_ok = 0, es2_done_dst = 0;
static volatile int32_t es2_pk[4][4], es2_ref[4];   /* [c4 / -1, prumer r. 9, r. 10, levy OB r. 300] */
static volatile int32_t es2_pc[4][5]; static volatile uint32_t es2_pc_n = 0, es2_pc_late = 0;   /* FX326 sonda: neuplny snimek — [sn, RD po ISR predchoziho intervalu (10 us), START (10 us), HW brana FX322 (0 od UK14), fl]; late = RD ≥ 4,8 ms */
static int es2_rmean(uint32_t base, int y, int x0, int x1, int dx)
{
    if (!base || y < 0 || y >= (int)raw_info.height || x1 > (int)raw_info.width || x1 <= x0 || dx <= 0) return -1;
    uint32_t sum = 0, n = 0; void *b = (void *)((base & 0x1FFFFFFFu) | 0x40000000u);   /* necachovany alias (slot psal DMA) */
    for (int x = x0; x < x1; x += dx) { sum += (uint32_t)raw_get_pixel_ex(b, x, y); n++; }
    return n ? (int)(sum / n) : -1;
}
static void es2_rsample(volatile int32_t *q, uint32_t base, int32_t c4) { q[0] = c4; q[1] = es2_rmean(base, 9, 200, 3200, 100); q[2] = es2_rmean(base, 10, 200, 3200, 100); q[3] = es2_rmean(base, 300, 16, 136, 8); }
static void es2_cbr(void *ctx)   /* ISR WriteDMACInterrupt(4): ch4 dopsal snimek */
{
    (void)ctx;
    if (!es2_act || fx_pwr_ev || !es_ok || !r5_keep || !RECORDING || !es_w || !es_h) return;
    const uint32_t now = (uint32_t)get_us_clock();
    es2_tisr = now | 1u;   /* FX303 */
    if (!r0_tstop || (int32_t)(now - r0_tstop) < 20000) { es2_late++; return; }   /* dokonceno az PO STOP haku tohoto snimku ⇒ posunuty ⇒ zalozni cesta */
    if (es2_vsn != r0_n) { es2_nov++; return; }   /* vsync predchoziho snimku jeste neprobehl ⇒ cil mlv_lite neznamy */
    if (MEM(0xC0F04400u) & 1u) { es2_busy++; return; }   /* nikdy neprezbrojit zivy ch4 (zamrz #8 typ B) */
    const uint32_t nd = mlvl_next_raw();
    if (!nd) { es2_nd0++; return; }   /* buffer_full / konec REC */
    struct edmac_info in; memset(&in, 0, sizeof(in)); in.xb = es_w; in.yb = es_h - 1u;   /* jako ML edmac_raw_slurp (bez jeho CBR) */
    ConnectWriteEDmac(4u, 0u); SetEDmac(4u, (void *)nd, &in, EDMAC_8_BYTES_PER_TRANSFER); StartEDmac(4u, 0);
    es2_done_dst = sw_dst4;   /* FX306: slot prave dokonceneho (celeho) snimku — reference */
    es_dst = nd & 0x1FFFFFFFu; sw_dst4 = nd; es2_tarm = now | 1u; es2_n++;   /* es_gate: ch4 = nas cil ⇒ slurp ML preskoci; sw_rows meri vuci nemu */
}
static inline void es2_reg_cbr(void) { if (es2_act && r5_keep && RECORDING && !fx_pwr_ev) { RegisterEDmacCompleteCBR(4, es2_cbr, 0); es2_reg++; } }   /* ML ji prepise pri kazdem svem slurpu */
/* E40 (FX708, 20.11.2026, memory project_40p_fl4_pozdni_slurp_ES2_kandidat_2026_11_20): 3x3 40p (crop_rec radek id 1; od FX721 39 fps K2a A 397 / B 1551, drive B 1512; lvfix_on 0) za REC — rozbite snimky 12/14 b
 * = ch4 zbrojen POZDE (slurp ML az po startu proudu: fl4 slurp med 2,65 vs 2,26 ms po STOP, nad 2,63 ms 100 % fl4 [M FX707 L0]; ocas roste s bity) ⇒ snimek bez zacatku.
 * E40 = ES2 (FX301) pro x1: ch4 na dalsi slot mlv_lite (mlvl_next_raw = cil pristiho vsyncu, double buffer) zbrojit HNED v ISR dokonceni ch4; es_gate pak slurp ML
 * preskoci. Cil i okamzik zapisu dat jako dnes (proud startuje az po STOP) — meni se jen KDY je ch4 naprogramovany. Faze: dokonceni ≥ 20 ms po x1 STOPu (jinak pozdni
 * snimek ⇒ zalozni slurp ML), vsync tohoto snimku probehl (e40_vsn), ch4 stoji. Vyska = lv_raw_height Canonu = vyska proudu [K src/raw.c:643–651].
 * FX709: KONSTANTA (paka lvfix_e40_on odstranena) — FX708 ABAB [M]: fl4 1/10 293 vs 169/9 491 STOPu, komprese 0/65 vs 3/59 klipu, LCD Y 46/46
 * (memory project_40p_FX708_E40_vysledek_2026_11_20; zamek faze ½ E40 neodstranil — viz F-E nize; HeadError odstranil az K2a FX720/FX721). Citace lvfix_e40[] = read-only stav pro lvtest (REC+ E40, detektor faze ½) a lvdbg. Po vypinaci nic (fx_pwr_ev). */
static volatile uint32_t lvfix_e40[20] = { 0 };   /* [0] 1 = E40 konstanta (FX709) [1] klip E40 [2] ISR [3] zbrojeno [4] pozde (< 20 ms po STOP) [5] bez vsync [6] ch4 bezi [7] nd 0
                                               [8] x1 STOPu za REC [9] STOP s nasim zbrojenim (ch4 ceka) [10] STOP se zbrojenim, ch4 stoji [11] slurp ML preskocen
                                               [12] slurp ML normalne [13] min zbrojeni po STOP (us) [14] max [15] STOP s ch4 bez naseho zbrojeni (fl 4 / 8)
                                               [16] F-E: ISR odmitnut (posledni STOP fl 4/8) [17..19] rezerva */
/* F-E (FX711, 20.11.2026, memory research_2026_11_20_40p_zamek/A_data_kod.md §4 + project_40p_FX709_E40K_vysledek_2026_11_20): E40 predpoklada, ze dokonceni ch4 = konec
 * snimku. V zamku faze ½ (Canon HeadError 2-cyklus) to neplati: zachyt zbrojeny slurpem ML po startu proudu je sikmy a konci UPROSTRED dalsiho snimku ⇒ E40 zbrojil
 * z dokonceni 20,0–24,24 ms po STOP ⇒ dalsi zachyt pres dva snimky ⇒ ROZBITY 2/3 zamku [M FX709 LVR77/93, FX710 LVRe2]. Ciste zbrojeni vzdy >= 24 016 us a vzdy po STOPu
 * „E“ (nase zbrojeni ceka) nebo „H“ (ch4 stoji) [M 331 klipu]; casem samotnym oddelit nejde (prekryv 24,0–24,24) ⇒ rozlisi stav posledniho STOPu: po STOPu s ch4
 * bezicim bez naseho zbrojeni (fl 4/8) v tomto intervalu nezbrojit (slurp ML jako L0). Zamek tim nezmizi (F_LATE dal CHYBA), jen klip neni ROZBITY. */
static volatile uint32_t e40_act = 0, e40_sn = 0, e40_vsn = 0xFFFFFFFFu, e40_tstop = 0, e40_tarm = 0, e40_ok = 0;
static void e40_cbr(void *ctx)   /* ISR WriteDMACInterrupt(4): ch4 dopsal snimek (3x3 40p za REC) — jako es2_cbr */
{
    (void)ctx;
    if (!e40_act || fx_pwr_ev || !es_ok || !RECORDING || !es_w || !es_h) return;
    const uint32_t now = (uint32_t)get_us_clock();
    lvfix_e40[2]++;
    if (!e40_tstop || now - e40_tstop < 20000u) { lvfix_e40[4]++; return; }   /* dokonceno az po STOP tohoto snimku ⇒ pozdni ⇒ slurp ML */
    if (!e40_ok) { lvfix_e40[16]++; return; }   /* F-E (FX711): posledni STOP fl 4/8 ⇒ dokoncuje se sikmy zachyt ⇒ nezbrojit (slurp ML) */
    if (e40_vsn != e40_sn) { lvfix_e40[5]++; return; }   /* vsync tohoto snimku jeste neprobehl ⇒ cil mlv_lite neznamy */
    if (MEM(0xC0F04400u) & 1u) { lvfix_e40[6]++; return; }   /* nikdy neprezbrojit zivy ch4 */
    const uint32_t nd = mlvl_next_raw();
    if (!nd) { lvfix_e40[7]++; return; }   /* buffer_full / konec REC */
    struct edmac_info in; memset(&in, 0, sizeof(in)); in.xb = es_w; in.yb = es_h - 1u;   /* jako ML edmac_raw_slurp (bez jeho prazdneho CBR) */
    ConnectWriteEDmac(4u, 0u); SetEDmac(4u, (void *)nd, &in, EDMAC_8_BYTES_PER_TRANSFER); StartEDmac(4u, 0);
    es_dst = nd & 0x1FFFFFFFu; sw_dst4 = nd; e40_tarm = now | 1u; lvfix_e40[3]++;   /* es_gate: ch4 = nas cil ⇒ slurp ML preskoci; sw_rows meri vuci nemu */
    { const uint32_t d = now - e40_tstop; if (d < lvfix_e40[13]) lvfix_e40[13] = d; if (d > lvfix_e40[14]) lvfix_e40[14] = d; }
}
static inline void e40_reg_cbr(void) { if (e40_act && RECORDING && !fx_pwr_ev) RegisterEDmacCompleteCBR(4, e40_cbr, 0); }   /* ML ji prepise pri kazdem svem slurpu */
static void e40_prep(void)   /* MLV PREPARING (uloha): politika klipu E40 — kazdy klip 3x3 39 fps (radek id 1 = K2a A 397 / B 1551, x1, bez FIRE) */
{
    const int r40 = &crop_mood_hfr ? crop_mood_hfr(10) == 1 : 0;   /* FX719: 3x3 39 fps podle id radku 1 (K2a A 397 / B 1551), ne podle B */
    for (uint32_t k = 0; k < 20u; k++) lvfix_e40[k] = 0;
    lvfix_e40[13] = 0xFFFFFFFFu;
    e40_sn = 0; e40_vsn = 0xFFFFFFFFu; e40_tstop = 0; e40_tarm = 0; e40_ok = 0;
    k4r_i = 0; k4r_n = 0; k4r_last = 0; k4r_clip = 0; for (uint32_t k = 1; k <= 11u; k++) lvfix_k4r[k] = 0; lvfix_k4r[0] = 1u;   /* K4R (FX719; konstanta FX720): citace klipu, [0] = 1 aktivni */
    e40_act = (es_ok && !lvfix_on && lv_dispsize == 1 && r40) ? 1u : 0u;
    lvfix_e40[0] = 1u; lvfix_e40[1] = e40_act;   /* politika klipu (pravidlo 14): 1 = E40 bezi v tomto klipu */
    if (e40_act) { es_dst = 0; es_skip = 0; es_flow = 0; es_lost = 0; es_mis = 0; es_mab = 0; }
}
/* LVF1 (FX710, 20.11.2026, memory research_2026_11_20_40p_pyramida/SYNTEZA.md §5 K-A + project_40p_FX709_E40K_vysledek_2026_11_20): 3x3 40p v LV ma rezervu
 * VD−START 0,30 ms (za REC 0,86) a cely rozdil je v okne STOP→START (+0,55 ms) [M FX707/708]; tenka rezerva ⇒ Canon 2-cyklus preskoku AW7 v LV (L0 8 % snimku, K1 +0,65 ms
 * 0 % [M FX707]); ABAB pri startu REC = zamek faze ½ na cely klip (5/5, 0/328 cistych [M FX708/709]). Kandidat [K+M, kauzalita nedokazana]: lvfix engio_hook / edo_hook
 * mimo REC jde pres obalku + hfr_eng + engio_hook_b (~142 _EngDrvOut v okne), za REC vraci hned (PL64). LVF1 = predfiltr na vrcholu haku MIMO REC jen ve 3x3 40p, kdyz
 * lvfix nic nesubstituuje a nic neni zbrojeno (PL_HW_ON 0 = lvfix_on/hw_nat/x5a1_on 0, prehravac ps.on 0, e2/e3 0, x5d_trk 0, diag tapy 0, HFR60 0); propousti
 * C0F42000 / C0F380F0 / C0F383D4 / C0F383DC (CZ9, e2_hook, X5T12 — jako K-D1). Rozhodnuti 1× za snimek v x1 STOP haku (lvf1_upd), v haku jen zive RAM kontroly
 * (zastaraly act pri prechodu rezimu / zbrojeni nic nezablokuje).
 * FX711: KONSTANTA (runtime paka LVF1 odstranena) — FX710 ABAB [M]: s13 0,36 → 0,08 /s, pyramida pri vstupu prum 0,42 → 0,07 (CHYBA 1 → 0), okna > 2 600 us
 * 3,2 → 1,1 /s; median STOP→START jen −49 us (K-A „hak = 0,55 ms“ ❌) — memory project_40p_FX710_LVF1_vysledek_2026_11_20.
 * Citace jen RAM (feedback_engio_hak_crop_rec_nic_necist). Po vypinaci nic (fx_pwr_ev v haku pred filtrem). */
static volatile uint32_t lvfix_lvf1[16] = { 0 };   /* [0] 1 = LVF1 konstanta (FX711) [1] act tohoto snimku [2] STOPu 3x3 40p LV zpusobilych [3] z nich s act 1
                                               [4] engio videno pri act [5] engio odfiltrovano [6] engio propusteno (4 registry) [7] edo odfiltrovano [8] act zrusen zivou podminkou
                                               [9..15] = [2..8] za usek od minuleho PREPARING do tohoto (LVR „R40F LVF1“) */
static volatile uint32_t lvf1_act = 0;
static void lvf1_upd(void);   /* definice pred engio_hook (vsechny podminky uz deklarovane) */
static void lvf1_prep(void)   /* MLV PREPARING (uloha): usek LV pred timto REC = citace od minuleho PREPARING */
{
    static uint32_t l[7] = { 0 };
    for (uint32_t k = 0; k < 7u; k++) { const uint32_t c = lvfix_lvf1[2u + k]; lvfix_lvf1[9u + k] = c - l[k]; l[k] = c; }
}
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
/* UK5: FX59 cisty re-arm ch4 vzdy (drive paka slw_on 1, kit „Clean RAW ch4 re-arm“) */
/* FX151 (14.10., research_2026_10_14_3k3_nahled/R13_RAW_BUFFER.md): FX59 i v x5 1x1 (3.3K / 2048) — lvfix_on je tam 0 ⇒ ML prearmuje ZIVY ch4 ⇒ snimek v RAW bufferu
 * posunuty o par B (FX150R [M]: „smeti“ = platny 14b RAW s posunem 4–6 B). Runtime paka testeru (ABAB), vychozi 0 = chovani beze zmeny; mimo REC a prehravac jako 1x3. */
static volatile int slw_x5 = 0;
static volatile uint32_t slr_b = 0, slw_busy = 0, slw_to = 0, slw_max = 0, slw_last = 0, slw_ab = 0;
static void r4b_tick(int last_expiry, void *priv)   /* R4b1 v2: konec fiktivniho RD (STOP + 8,9 ms) — give jen cekajici kompresi */
{
    (void)last_expiry; (void)priv;
    if (fx_pwr_ev || !r4b_sem) return;
    if (r5_rdrun && r5_keep) {   /* FX309 Ř1: RD jeste bezi ⇒ kompresi pusti az jeho konec (r4b_pend zustava); FX320 A: vsechny rezimy REC s nahledem */
        if (!r5_dlre) r5h_note();   /* FX322: sonda visiciho RD (1. odklad) */
        if (r5_dlre && r5h_stuck()) r5_rdstkn++;   /* FX323: RD zaseknuty ⇒ zrusen, komprese hned (r5_rdrun 0) */
        else { if (r5_dlre < R5_DLMAX) { if (r5_dlre >= r5_dlremax) r5_dlremax = r5_dlre + 1u; r5_dlre++; r5_dldefer++; const uint32_t hr = (uint32_t)SetHPTimerAfterNow(1000, r4b_tick, r4b_tick, 0); if (!(hr & 1u) || hr == 0x15u) return; }   /* FX313 [M FX312 #6–#16]: RD bez konce ⇒ driv komprese cekala na pojistku 45 ms ⇒ 5–7 sn. bez nahledu; stav pred armovanim (0x15 = cb uz probehla), jina chyba casovace ⇒ pustit hned */
        r5_dlforce++; }   /* FX313: RD visi > 4 ms po terminu ⇒ komprese jede */
    }
    if (r5_dlre && !r5_rdrun) r5_dlrd++;   /* FX320: odklad skoncil koncem RD po terminu (STOP pocita r5_dlstop) */
    r5_dlre = 0;
    r4b_pend = 0;
    if (r4b_wait) { r4b_wait = 0; give_semaphore(r4b_sem); r4b_give++; if (r5_keep) r5_dlgive++; }   /* FX232: termin (RD nestihl / nebezel) */
}
int lvfix_ttl_wait(uint32_t ms)   /* R4b1: mlv_lite compress_task pred kompresi snimku; 0 = bez cekani / RD hotov, 1 = termin (komprese jede tak jako tak) */
{
    if (og2_rec) return og2_ttl_wait();   /* OG5: 5.8K s nahledem OG2 za REC (lvfix_og.inc) */
    if (!r5_keep || !r4b_sem || !RECORDING || !r0_tstop || !(&crop_cm_norec && crop_cm_norec) || fx_pwr_ev) return 0;
    uint32_t t0 = (uint32_t)get_us_clock();
    int o = cli();
    if (!r4b_pend) { sei(o); r4b_nw++; return 0; }   /* fiktivni RD tohoto snimku uz dobehl (nebo rezervace chybi) */
    r4b_wait = 1; sei(o);
    int r = take_semaphore(r4b_sem, r5_keep ? 60 : (int)ms);   /* FX320: odklad az do dalsiho STOP (~42 ms) */   /* FX232: termin hlida HP casovac (r5_dl), semafor jen pojistka */
    if (r) { o = cli(); const uint32_t late = r4b_wait ? 0u : 1u; r4b_wait = 0; sei(o); if (late) take_semaphore(r4b_sem, 10); }   /* give mezi terminem a cli ⇒ vybrat, at se nic nestradi */
    uint32_t d = (uint32_t)get_us_clock() - t0; r4b_n++; r4b_sum += d; if (d > r4b_max) r4b_max = d; if (r) r4b_to++;
    return r ? 1 : 0;
}
/* Politika klipu REC s nahledem (FX321 + FS5 + FS6, prehled u R5_DLMAX): r5_fsc = keep klipu (PREPARING), plati do dalsiho PREPARING 1x1.
 * FS5 proti HLAVNI_POZNATEK 23.10. bod 4 — viz mlv_lite FS5. FS6 ve STOP pri odlozeni: rollback dal bez C0F37/08 (FX241, 08060/37270 stoji uz po RD), O4L lean W
 * i rezervace r5res jako snimek s a1; zaznam chrani beze zmeny R5_RDLATE (RD pozde ⇒ bez RD) a e11 (RD ceka, dokud TTL bezi). */
static volatile uint32_t r5_fsc = 0, r5_ltdp = 0;   /* klip s politikou; FS6: snimek odlozen ve STOP (rozhodne latch) */
/* FX633 K-B (memory research_2026_11_14_4k_rec B §5, user „kc pojď“ 14.11.): FS5 jen kdyz ocas komprese skonci pred dalsim STOP. Jinak ocas nad Evf odsune Canon START
 * (+0,8 ms [M FX632 4K 2025]) za VD ⇒ DeadLine ⇒ neuplny dalsi snimek a samoudrzna smycka. Pravidlo 9 vuci FS5 (HLAVNI_POZNATEK Full ostry K5): FS5 zustava vsude, kde
 * ocas skonci pred STOP (= jediny pripad, ktery FS5 [M FX597–FX601] overil); K-B meni jen pripad „ocas by stejne pretekl“, ktery FS5 nikdy nemerila jako prinos.
 * Rozhodnuti 1× za kompresi: 1. volani (mlv_lite cprio_started hned po TTL_Start) s klicem mlvl_ttl[1] (start komprese); 2. volani (readback po kompresi) vrati totez.
 * Odhad: rezerva = r5_dlbe − ((ted − STOP) + HW delka predchozi komprese (lossless_cbr_t − jeji start) + KB_TAIL + KB_REZ); rezerva < 0 ⇒ drop (mlv_lite vrati prioritu hned,
 * ocas pod Evf; a1 dalsiho snimku rozhodne FS6 latch). Bez odhadu (1. komprese klipu, neplatny HW cas) ⇒ keep = FS5 jako FX632. Jen 4K sady X5_4K (ozbrojeni kb_arm
 * v PREPARING; UK17: paka kb_on odstranena — rozhodnuto 1 = jen 4K; 0 vyp = FX632 a 2 = vsechny klipy s politikou pryc). Jen RAM + hodiny, nic neblokuje, po vypinaci nic (fx_pwr_ev). */
#define KB_TAIL 750u   /* us: ocas SW po HW konci komprese s FS5 [M FX632 „konec SW − HW“ ~0,72 ms] */
#define KB_REZ  200u   /* us: rezerva */
static volatile uint32_t kb_arm = 0, kb_key = 0, kb_val = 1, kb_cpk0 = 0;
static volatile uint32_t kb_c[8];   /* klip: [0] rozhodnuti, [1] keep, [2] drop, [3] keep bez odhadu, [4] 2. volani (readback), [5] HW delka posledni pouzite komprese us,
                                    * FX634: [6] soucet / [7] max (hak po TTL_Start − tc0) us = priprava komprese */
static volatile int32_t kb_mmin = 100000, kb_mlast = 0;   /* rezerva odhadu (us): min za klip, posledni */
int lvfix_ttl_keep(void)   /* FS5: mlv_lite cprio_started — po TTL_Start prioritu nevracet; FX633 K-B */
{
    if (!(r5_fsc && r5_keep && RECORDING && !fx_pwr_ev)) return 0;
    if (!kb_arm || &mlvl_ttl[0] == 0) return 1;   /* FS5 beze zmeny (FX632) */
    const uint32_t k = mlvl_ttl[1];
    if (k == kb_key) { kb_c[4]++; return (int)kb_val; }   /* 2. volani tehoz behu komprese = readback */
    const uint32_t now = (uint32_t)get_us_clock(), pk = kb_key, hw = (&lossless_cbr_t != 0) ? lossless_cbr_t - pk : 0u;
    kb_key = k; kb_c[0]++;
    { const uint32_t s = now - k; if (s < 20000u) { kb_c[6] += s; if (s > kb_c[7]) kb_c[7] = s; } }   /* FX634: priprava komprese tc0 → hak (pasivne) */
    if (!pk || !r0_tstop || hw < 20000u || hw > 60000u) { kb_c[3]++; kb_c[1]++; kb_val = 1u; return 1; }   /* bez odhadu ⇒ FS5 */
    const int32_t m = (int32_t)r5_dlbe - (int32_t)((k - r0_tstop) + hw + KB_TAIL + KB_REZ);   /* FX634 K-B1: zaklad tc0 (= zaklad hw); FX633 „ted“ zapocital pripravu 2× [M FX633 KC1 drop 25–55 % pri c ≤ −0,8] */
    kb_c[5] = hw; kb_mlast = m; if (m < kb_mmin) kb_mmin = m;
    kb_val = (m >= 0) ? 1u : 0u; kb_c[kb_val ? 1 : 2]++;
    return (int)kb_val;
}
/* FS6 citace (klip): [0] odlozeno ve STOP, [1] a1 v latchi, [2] bez a1 v latchi (TTL bezi), [3] rezervace uvolnena v latchi, [4] SW konec − STOP max us (a1),
 * [5..9] SW konec po STOP ≤ 0,5 / ≤ 1 / ≤ 1,5 / ≤ 2 / > 2 ms (a1), [10] latch − STOP max us, [11]/[12] posl. a1: snimek / SW konec us, [13]/[14] posl. bez a1: snimek / latch us,
 * [15] readback politiky klipu (pravidlo 14; bity: 1 politika, 8 ES2, 16 FS5, 32 FS6; 2 „K5 16:9“ doplnuje kit z R0, 4 brana FX322 = 0 od UK14) */
static volatile uint32_t __attribute__((used)) r5_ltdc[16] = { 0 };   /* FS6: cte kit (tabulka stavu) */
int lvfix_ttl_prio(void)   /* FX321: mlv_lite compress_task pred cekanim na RD — priorita do TTL_Start (0 = beze zmeny); klip s politikou */
{
    if (!r5_keep || !r5_fsc || !RECORDING || fx_pwr_ev) return 0;   /* es2_act ⇒ r5_fsc (oba z keep v PREPARING) */
    r5_cpbn++;
    return R5_CPRIO;
}
static void slr_hook(uint32_t *regs, uint32_t *stack, uint32_t pc)
{
    if (fx_pwr_ev) return;   /* FX81: po vypinaci nic (viz fx_pwr_hook) */
    if (!RECORDING && !lvfix_on && !es_ing) {   /* K4 (c): pred prezbrojenim ML (zasah ⇒ ML pak zbroji zastaveny kanal) */
        static uint32_t z0 = 0;
        const uint32_t run = MEM(0xC0F04400u) & 1u, pd = MEM(0xC0F04408u) - (uint32_t)shamem_read(0xC0F04408u);
        if (run && !pd) { if (++z0 >= K4_Z && lv_dispsize == 1 && !ps.on) { k4_stop(2); if (!(MEM(0xC0F04400u) & 1u)) z0 = 0; } } else z0 = 0;
    }
    if (k4r_i && RECORDING && e40_act && lv_dispsize == 1 && !ps.on && !es_ing) {   /* K4R (ii) (FX719): slurp ML po STOPu s (i) — uvolnit PRED prezbrojenim ML */
        const uint32_t run = MEM(0xC0F04400u) & 1u, pd = MEM(0xC0F04408u) - (uint32_t)shamem_read(0xC0F04408u);
        k4r_i = 0u;
        if (run && !pd) { lvfix_k4r[2]++; k4r_fix(); }
    }
    if (ogt_on) ogt_slurp(regs[0]);   /* OGT1 (FX672): slurp ML — cas a stav ch4 PRED prezbrojenim (zivy = predchozi snimek nedopsany) */
    if (r5_keep && RECORDING && !es_ing && (MEM(0xC0F04400u) & 1u)) {   /* FX246: ne pri ES (ch4 = nase rane zbrojeni) */   /* FX236: ch4 jeste pise ⇒ pockat, nez ho ML prearmuje (uloha vsync, max 2 ms) */
        const uint32_t tw0 = (uint32_t)get_us_clock(); uint32_t tw = 0;
        while ((MEM(0xC0F04400u) & 1u) && (tw = (uint32_t)get_us_clock() - tw0) < 2000u) { }
        tw = (uint32_t)get_us_clock() - tw0; r5_c4w++; r5_c4wsum += tw; if (tw > r5_c4wmax) r5_c4wmax = tw; if (MEM(0xC0F04400u) & 1u) r5_c4wto++;
        { r5t_t *e = r5_trc(); if (e) e->x = (uint8_t)(tw / 10u > 255u ? 255u : tw / 10u); }
        if (MEM(0xC0F04400u) & 1u) {   /* FX272: ani po 2 ms nedopsal ⇒ cisty abort, ML prearmuje STOJICI ch4 (pravidlo zamrzu #8 / FX59; mimo REC slw, 1x3 REC MOD51) */
            AbortEDmac(4u); r5_c4abn++;
            const uint32_t ta = (uint32_t)get_us_clock();
            while ((MEM(0xC0F04400u) & 1u) && ((uint32_t)get_us_clock() - ta) < 200u) { }
            if (MEM(0xC0F04400u) & 1u) r5_c4abf++;
        }
    }
    if (x5a1_on && !RECORDING && !r5_rm) { uint32_t tp = a1_tap; if (tp) { EngDrvOut(0xC0F37014u, tp); a1g1_n++; a1tap_n++; } }   /* FX158 G1 / FX164 a1_tap: RAW odbocka (jen a1, nikdy REC) */
    if (lvfix_dbgkit && !RECORDING) jas_step();   /* FX261; E2 (FX705): pasivni mereni jen s kitem mimo REC (prod nikdy) */
    uint32_t t0 = (uint32_t)get_us_clock();
    slr_t = t0; slr_n++;
    { uint32_t cr = MEM(0x25F1Cu + 0x34u) & 0x1FFFFFFFu; slr_to[slr_ton & 15u] = (int32_t)((regs[0] & 0x1FFFFFFFu) - cr); cz8_dt[slr_ton & 15u] = cz8_tstop ? (int32_t)(t0 - cz8_tstop) : -1; slr_ton++; }   /* CZ5: kam ML prave prezbroji ch4; CZ8: slurp − posledni STOP x5 (us) */
    if (r5_rm) r5_slr = regs[0] & 0x1FFFFFFFu;   /* FX232: skutecny cil slurpu (po presmerovani mlv_lite za REC) */
    if (og2_rec) { og2_slr = regs[0] & 0x1FFFFFFFu; og2_sln++; }   /* OG5: cil slurpu (za REC presmerovany double-buffer mlv_lite) */
    if (RECORDING) { r5t_t *e = r5_trc(); if (e && !e->sl && r0_tstop) e->sl = r5_t10(t0, r0_tstop); }   /* FX234: osa — slurp po STOP */
    if (raw2_on && x5a1_on && x5_o4(x5_wm) && !RECORDING && !r5_rm && &mlvl_fs0) {   /* CZ3: + 1799 */   /* FX187 RAW2: cil slurpu = buffer, ktery RD necte (r2_done ^ 1) */
        uint32_t fs = mlvl_fs0 & 0x1FFFFFFFu, g = &mlvl_fs0_gen ? mlvl_fs0_gen : 0u, fsz = &mlvl_fs0_sz ? mlvl_fs0_sz : 0u, d = regs[0] & 0x1FFFFFFFu, r1 = v1_rb;
        if (fs && r1 && fs != r1 && v1_full4 && fsz >= v1_full4 && d == r1) {   /* jen z vychoziho RAW1 (redirect mlv_lite nikdy neprebit) */
            if (g != r2_gen || fs != r2_fs) { r2_gen = g; r2_fs = fs; r2_ok = 1u; r2_inv++; if (r2_done) r2_done = 0; }   /* novy fs0 ⇒ RAW2 neplatny do 1. zapisu */
            uint32_t nt = (r2_done & 1u) ^ 1u;
            regs[0] = nt ? fs : r1; r2_tgt = nt; r2_wr = 1u; r2_n[nt]++; r2_act = 1u;
        } else { r2_skip++; r2_tgt = 0; r2_wr = 1u; }
    }
    slr_b = es_ing ? 0u : (MEM(0xC0F04400u) & 1u);   /* ch4 (raw_write_chan 4 na 5D3.123) jeste bezi? FX246: pri ES bezi nase zbrojeni ⇒ 0 */
    if (x5a1_on && cz8_tstop) { uint32_t d = t0 - cz8_tstop; if (d < 20000u && d > r4a_slmax) r4a_slmax = d; }   /* R4a: slurp po STOP x5 v a1 (max za fazi) */
    /* R4b1 v2 (FX227): rezervace „fiktivniho RD“ presunuta do STOP x5 (sw_stop_wait) — slurp je az po postu komprese (CBR_VSYNC pred raw_lv_vsync) */
    if (RECORDING && r0_tstop) { uint32_t d = t0 - r0_tstop; r0_sln++; if (d < r0_slmin) r0_slmin = d; if (d > r0_slmax) r0_slmax = d; if (d > 3800u) r0_sllate++; if (slr_b) r0_slb++; }   /* R0 */
    CZ9_EV(sl);
    if (x5a1_on && v1_ts) { v1_pin = t0 - v1_ts; v1_pfl = (1u << 28) | (slr_b << 26); }   /* FX155: slurp v a1 (cas od STOP x5) */
    if (!slr_b) { V1_OUT(0u); return; }
    slw_busy++;
    if (!(lvfix_on || (slw_x5 && x5_act()) || og2_slw) || (RECORDING && !og2_slw) || (ps.on && !pa_x5 && !pa_keep)) { V1_OUT(0u); return; }   /* FX151: + x5 1x1 jen s pakou slw_x5; PLAY1: prehravac v a1 = zivy RAW dal tece; FX679: + 5.8K / 5.7K 1.53 i za REC */
    uint32_t d = 0, ab = 0;
    while ((MEM(0xC0F04400u) & 1u) && (d = (uint32_t)get_us_clock() - t0) < SLW_WAIT_US) { }
    if (MEM(0xC0F04400u) & 1u) {   /* zbytek RAW uz neprijde ⇒ cisty abort */
        AbortEDmac(4u); slw_ab++; ab = 1u; if (og2_slw) og2_slwab++;   /* FX679 */
        uint32_t ta = (uint32_t)get_us_clock();
        while ((MEM(0xC0F04400u) & 1u) && ((uint32_t)get_us_clock() - ta) < 200u) { }
        if (MEM(0xC0F04400u) & 1u) { slw_to++; ab |= 2u; }   /* abort nezabral */
    }
    d = (uint32_t)get_us_clock() - t0; slw_last = d; if (d > slw_max) slw_max = d;
    V1_OUT((ab & 1u) << 27);   /* FX155 */
}
static void es_gate(void *dst, int w, int h)   /* FX246: misto BL edmac_raw_slurp v raw_lv_vsync (uloha vsync ML, po CBR_VSYNC) */
{
    uint32_t rg[16] = { (uint32_t)dst, (uint32_t)w, (uint32_t)h };
    es_w = (uint32_t)w; es_h = (uint32_t)h;
    es2_vsn = r0_n;   /* FX301 ES2: vsync tohoto snimku probehl (mlvl_next_raw ukazuje na dalsi snimek) */
    e40_vsn = e40_sn;   /* E40 (FX708): totez pro x1 STOP */
    const uint32_t a = es_dst; es_dst = 0;
    if (a && !fx_pwr_ev) {
        const uint32_t run = MEM(0xC0F04400u) & 1u, d = (uint32_t)dst & 0x1FFFFFFFu, p = MEM(0xC0F04408u) & 0x1FFFFFFFu;
        if (run && d == a) { es_skip++; if (e40_act) lvfix_e40[11]++; if (p != a) es_flow++; es_ing = 1u; slr_hook(rg, 0, 0); es_ing = 0; return; }   /* ch4 = nase zbrojeni (ceka / uz zapisuje) ⇒ neprezbrojit */
        if (!run) es_lost++;   /* zbrojeni nekdo zrusil ⇒ normalni slurp */
        else if (p == a) { es_mis++; es_mab++; AbortEDmac(4u); const uint32_t t = (uint32_t)get_us_clock(); while ((MEM(0xC0F04400u) & 1u) && (uint32_t)get_us_clock() - t < 200u) { } }   /* jiny cil, proud netece ⇒ zrusit, zbrojit cil ML */
        else { es_mis++; es_ing = 1u; slr_hook(rg, 0, 0); es_ing = 0; return; }   /* jiny cil a proud uz tece do naseho ⇒ nechat */
    }
    slr_hook(rg, 0, 0);
    edmac_raw_slurp((void *)rg[0], (int)rg[1], (int)rg[2]);
    if (e40_act && RECORDING) lvfix_e40[12]++;   /* E40: slurp ML normalne (prvni snimky / zalozni cesta) */
    es2_reg_cbr();   /* FX301 */
    e40_reg_cbr();   /* E40 (FX708) */
    if (ogt_on) ogt_regcbr();   /* OGT1 (FX672): complete CBR ch4 = cas ISR (misto prazdneho CBR ML) */
}
static fx42_e fx42_r[FX42_N]; static volatile uint32_t fx42_n = 0;
static volatile uint32_t py_w7 = 0, py_r7 = 0, py_wp = 0, py_rp = 0, py_w7_lr = 0, py_r7_lr = 0, py_w7_t = 0, py_r7_t = 0;
static char py_w7_task[11], py_r7_task[11];
static fx42_e fx63_d[2][FX42_N]; static volatile uint32_t fx63_have = 0, fx63_t[2];   /* FX63: kruh 0 = zdravy, 1 = laggy (pyramida po dvou) */
/* DBG TASKS (08.10., FX53: pred zvisenim Shreku STOP +1,2 ms pozde, pak −1,35 ms; 2/2 epizody) — ZAZNAMNIK PREPINANI ULOH:
 * ML hacek dispecera DryOS (task_dispatch_hook, retezime predchozi) zapise (us, jmeno nove ulohy) do kruhu 64; pri POZDNIM STOPu
 * (dv > +400 us) se zkopiruje poslednich 24 prepnuti ⇒ BOOTFIX „TASKS LAT“: kdo bezel v ~2 ms pred pozdnim STOPem (napraska zdrzovatele). */
extern void (*task_dispatch_hook)();
static void (*ts_prev)() = 0; static volatile int ts_inst = 0;
#define TS_N 64
typedef struct { uint32_t t; const char *nm; } ts_e;
static ts_e ts_r[TS_N]; static volatile uint32_t ts_n = 0;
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
/* PX7 (04.10.): prah zdraveho FIRE (celych snimku developu za s). Dosud 12 (boot: nezdravy 7–8 sn/s). Data: ~110 zaznamu
 * „PO REC“ v LVR = zdravy 24–34, nikdy min; PX6 navrat do 1x3 prosel s 13 ⇒ user: 1x3 laggy, pak zaseknute ⇒ 20. */
#define FIRE_FULL_MIN 20u
static volatile uint32_t dv_s_full = 0, dv_s_part = 0, dv_s_drop = 0, dv_s_other = 0;                            /* BETA8: posledni sekunda */
/* ═══ LVG1 (R11 28.10. vecer; user 28.10.: „v produktu mechanismus obnovy nahledu MUSI byt“) — PREVIEW GUARD ═══════════════════
 * Jeden arbitr vsech reinitu LV (lvg_bounce: uvodni obrazovka, obnova po REC / startu LV, LAD, LAD-OFF, hlidac, prehravac, testy) se spolecnym
 * rozpoctem + spojity hlidac ustaleneho 1x3 (wd_step, drive BETA6–9 „wd_menu“ — v produktu nikdy nejel, 242/242 KONFIG „wd_menu 0“).
 * Rezim hlidace (jen hlidac; ostatni mechanismy jedou jako drive): 0 Auto = bez debug kitu (release) ON, s lvdbg Log-only (feedback 05.10.:
 * v dev chyby nemaskovat; zaroven zmerit prirozenou osu jevu pred zasahem), 1 OFF, 2 Log-only (detekce + log, bez reinitu), 3 ON.
 * Vse runtime .data (neuklada se, lvdbg persist 0) ⇒ po restartu fotaku vzdy vychozi. */
static volatile int __attribute__((used, section(".data"))) lvg_mode = 3;   /* RC1: hlidac ON i s debug kitem (prod rozhodnuti 28.10. bod 7: obnova nahledu MUSI byt); 0 = Auto */
#define LVG_GAP_MS 5000u    /* U13: paka ⇒ konstanta; jiny zdroj nez posledni reinit (a hlidac vzdy) az po 5 s = tataz porucha se neopravuje 2× */
#define LVG_MAX_MIN 6u      /* U13: paka ⇒ konstanta; strop reinitu / 60 s ze vsech zdroju (1..8; smycka) — dnes max bs 2 + LAD 3 nebo PR 3 */
#define LVG_WD_MAX 3u       /* U13: paka ⇒ konstanta; hlidac: strop reinitu na LV sezeni (hrana lv 0→1 / zmena Crop mood) ⇒ GIVEUP */
#define LVG_CHK_MS 3000u    /* U13: paka ⇒ konstanta; kontrola zdravi FIRE po reinitu (jako PL68 stav 2) */
enum { LVG_BOOT = 0, LVG_PR, LVG_LAD, LVG_OFF, LVG_WD, LVG_PLAY, LVG_TEST, LVG_SRC_N };
static volatile uint32_t lvg_n[LVG_SRC_N], lvg_dn[LVG_SRC_N];   /* reinitu provedeno / odmitnuto rozpoctem (kazde volani) po zdrojich */
static volatile uint32_t lvg_relearn = 0, lvg_bad = 0, lvg_fail_run = 0, lvg_held = 0;   /* HOLD1 (31.10.): fail_run = po sobe jdouci reinity bez uzdraveni; held = hlidac dal jen loguje */          /* hlidac: preuceni po zmene rezimu / kontrol po reinitu NEZDRAVY */
extern volatile int lvfix_dbgkit;   /* REL2a: lvdbg pritomen (definice u diag_attach) */
static inline int lvg_eff(void) { const int m = lvg_mode; return m == 1 ? 0 : m == 2 ? 1 : m == 3 ? 2 : (lvfix_dbgkit ? 1 : 2); }   /* 0 OFF / 1 Log-only / 2 ON */
static int lvg_konfig(char *b, int n);   /* LVG1: segment KONFIG / LVR (definice u arbitru lvg_bounce) */
/* LVG2 (08.11.2026) — LOG-ONLY sonda zivosti ZOBRAZOVANEHO bufferu (LCD i HDMI podle ho_ext).
 * Proc: FX550 [M] 1x1 2.8K 2.35 Half — nahled stal 4983 ms, ale LVG1 „detekce 0“: zdravi meri z citacu lvfix a MMIO sady (wd_reg),
 * ne z toho, co je videt. Tahle sonda meri prave to: kazdych ~100 ms otisk 64 vzorku + adresa bufferu; beze zmeny = stani.
 * ZADNY ZASAH (pravidlo „automaticky zasah az po zmereni prirozene osy jevu“) — jen citace do radku LVG1 v KONFIG/LVR.
 * Cena: 64 necache ctyrbajtovych cteni / 100 ms mimo okno (ctl_task), za REC i mimo REC. lvg2_on = konstanta (UK24). */
static const int lvg2_on = 1;
static volatile uint32_t lvg2_n = 0, lvg2_ge1s = 0, lvg2_max = 0, lvg2_last_ms = 0, lvg2_last_t = 0, lvg2_last_w = 0, lvg2_last_rec = 0, lvg2_noaddr = 0;
static void lvg2_tick(uint32_t now);
static volatile uint32_t wd_test_n = 0, wd_inj_until = 0;   /* LVG1: test hlidace — injekce D1 (diag API v3 inject, spousti kit) */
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
/* FX298 B (export, lvplay weak): FIRE nabity a zivy + poslednich n snimku developu plnych v rade (E2 citac STOP haku) + snimek v poslednich 100 ms
 * (stara rada z doby pred restartem behem mezery neplati). Doplnek fire_healthy (ten dal rozhoduje boot screen a obnovu po REC). */
int lvfix_fire_run_ok(int n)
{
    lm_sync();   /* 25x: API (uloha lvplay) */
    return pset_armed && decl_gate() && !wd_frozen && pyr_bad_s < PYR_BAD_SEC && dv_lastrows >= LM->rows_full && dv_lastrows != 0xFFFFu
        && n > 0 && e2f_run >= (uint32_t)n && (uint32_t)get_us_clock() - e2f_tl < 100000u;
}
/* FX297: radky E1 (osa zoom bounce z crop_rec cm_lv_apply_menu) a E2 (FIRE po snimcich) do BOOTFIX — vlastni strop 40, ne za REC, po vypinaci nic. */
extern volatile uint32_t __attribute__((weak)) crop_e1[32];   /* crop_rec FX297 E1: [0] poradi, casy od req5 +1 (0 = nevideno) — popis u crop_e1 */
static uint32_t fx297_nlog = 0, e2f_epl = 0, e2f_fire = 0, e2f_th = 0, e2f_done = 0;
static void fx297_put(const char *b)
{
    if (fx297_nlog >= 40u || RECORDING || fx_pwr_ev) return;
    FILE *f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT"); if (!f) return;
    fx297_nlog++; FIO_WriteFile(f, (void *)b, strlen(b)); FIO_CloseFile(f);
}
static void fx297_tick(uint32_t now)   /* rl_task (a1_ticks) */
{
    if (fx_pwr_ev) return;
    static char b[440];
    if (e2f_ep != e2f_epl) { e2f_epl = e2f_ep; e2f_fire = lvfix_on ? 1u : 0u; e2f_th = 0; e2f_done = 0; }   /* nova epocha: rezim v 1. tiku */
    if (e2f_ep && !e2f_done) {
        const uint32_t tu = (uint32_t)get_us_clock(), el = (tu - e2f_t0) / 1000u;
        if (!e2f_fire) e2f_done = 1;
        else {
            if (!e2f_th && fire_healthy()) e2f_th = el + 1u;
            if ((e2f_th && e2f_f6) || el > 8000u || tu - e2f_tl > 120000u) {   /* hotovo / strop 8 s / epocha skoncila */
                e2f_done = 1;
                snprintf(b, sizeof(b), "t=%d FX297 E2 FIRE epocha %d: 1. plny %d ms (snimek %d), 3 plne v rade %d ms, 6 v rade %d ms (snimek %d), 1. zdravy %d ms | snimku %d za %d ms | 6804 %x\n",
                         (int)now, (int)e2f_ep, e2f_f1 ? (int)e2f_f1 - 1 : -1, (int)e2f_n1, e2f_f3 ? (int)e2f_f3 - 1 : -1, e2f_f6 ? (int)e2f_f6 - 1 : -1, (int)e2f_n6,
                         e2f_th ? (int)e2f_th - 1 : -1, (int)e2f_nfr, (int)el, (unsigned)shamem_read(0xC0F06804u));
                fx297_put(b);
            }
        }
    }
}
static volatile uint32_t fz_half = 0;   /* CL10: 1 = stoji horni cast (r. < 1318), 2 = stoji spodni (>= 1318) — jen hlidac */
/* MOD56: vadny (roztrzeny) snimek k zahodit v mlv_lite PRED kompresi — mlv_rec_skip_frames je exportovana (mlv_snd ji vola),
 * process_frame ji testuje drive nez vybere slot/posle kompresi. Dynamicky (lvfix se nacita pred mlv_lite). */
/* MOD57: module_get_symbol na 5D3 NEJDE (CONFIG_TCC_UNLOAD ⇒ module_state NULL, MOD56 skip_fn 0) ⇒ slaby import pri linkovani
 * (moduly se linkuji naraz; tak silent.c importuje mlv_fill_* z mlv_lite). Bez mlv_lite zustane ret_0 ⇒ nic. */
extern WEAK_FUNC(ret_0) void mlv_rec_skip_frames(uint32_t count);
extern WEAK_FUNC(ret_0) uint32_t * crop_rec_sio_stats(void);   /* PL72: mereni CM7 (ADTG/CMOS hooky v okne) */
extern WEAK_FUNC(ret_0) uint32_t mlv_rec_register_cbr(uint32_t event, void *cbr, void *ctx);   /* PL68 */
static void pr_stopped_cbr(uint32_t ev, void *ctx, void *hdr)   /* PL68: MLV_REC_EVENT_STOPPED (1<<3), konec cleanup mlv_lite (po ResumeLiveView) */
{
    if (ev & (1u << 3)) { pr_state = 1; pr_t = (uint32_t)get_ms_clock(); pr_n++; pr_bounce = 0; pr_full0 = pr_rows0 = pr_full1 = 0; pr_why = 0; }
}
static void (* volatile sk_fn)(uint32_t) = 0;
/* MOD69: zahazovani uprostred klipu VYP (user: nezahazovat; MOD68 ustaleny stav 0 timeoutu) — U13: prepinac SKIP_ON (0) odstranen. */
/* PL65 (04.10.): ASSERT mlv_lite.c:2828 pri REC = START zaznamu — 1. snimek dostane jen ~38 r. RAW (fl4), dalsi fl0/r4095,
 * pak „Compression error -3 at frame 1“ (FIRE_BETA i PL50/PL64, logy 03.–04.10.; kazdy klip nahodne, ne „3. klip“).
 * Zahodit vadny snimek JEN v prvnich RS_START_N snimcich klipu (= zaznam zacne o snimek pozdeji, uprostred klipu se dal NEzahazuje). */
#define RS_START_N 4u
#ifndef LVFIX_BUILD
#define LVFIX_BUILD "dev"   /* ID buildu dodava Makefile z `git describe` (TODO #11) */
#endif
static volatile uint32_t rs_n = 0, rs_was = 0, rs_sk = 0, sw_early = 0;   /* PL69: sw_early = predcasne aborty r<2375 */   /* snimku (STOP listu) od startu REC, zahozeno na startu */
#define SK_OK() (rs_n <= RS_START_N)
/* PL86 (04.10.): zahazovani vadnych snimku NA STARTU klipu i v NATIVNIM rezimu (Crop mood 3x3 = crop_rec OFF, x1). Brana PL84/85:
 * 3x3 klipy (lvfix vyp, fix=0) — snimky 1 a 3 jen 38 r. RAW (ch4 bezi pri STOPu, fl4), dalsi cele ⇒ CE -3 / ASSERT mlv_lite.c:2828
 * = TATAZ porucha startu klipu jako PL65 v 1x3, jen hradlo bylo lvfix_on. Ostatni crop rezimy (3K, 3.5K...) ne — prahy radku
 * jsou z 1x3, tam neovereno.
 * HFR1 (28.10., R9 K1): + 3x3 40p (crop_rec jen casovace, 6804 / STOP list 0xFF95C360 / RAW 1920x1290 nativni ⇒ PL86 vetev r < ch4_low beze zmeny);
 * zahazuje se dal jen v prvnich RS_START_N snimcich klipu (SK_OK), uprostred klipu nic. */
#define SK_MODE() (lvfix_on || (&crop_preset_index && lv_dispsize == 1 && (crop_preset_index == 0 || (&crop_mood_hfr && crop_mood_hfr(0)))))
static volatile uint32_t sk_n = 0;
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
static volatile uint32_t tm_run = 0;   /* FX446: STOP listu, kdy TTL (mlvl_ttl[0]) jeste bezel (jen cteni RAM) */
static volatile uint32_t fr_on = 0, fr_n = 0;
static void hd_start_note(uint32_t *b)
{
    if ((((uint32_t)b) & 0x0FFFFFFFu) != (0xFF95C2F8u & 0x0FFFFFFFu)) return;   /* START list prepro */
    uint32_t t = (uint32_t)get_us_clock();
    if (hd_tstop) { uint32_t d = t - hd_tstop; hd_lastwin = d; if (d < 100000u && d > hd_max) hd_max = d; }   /* PL71: hd_lastwin */
    if (hd_tstart) { uint32_t g = t - hd_tstart; if (g < 2000000u) { if (g > 60000u) hd_skip++; if (g > hd_gapmax) hd_gapmax = g; } }
    hd_tstart = t; hd_n++;
    if (!RECORDING && hd_tstop) { const uint32_t d = t - hd_tstop; if (d < 100000u) { if (d > 2700u) wd_late++; if (d > 2600u) ow_26++; if (d > ow_max) ow_max = d; ow_sum += d; ow_n++; } }   /* BETA7 info; TS1: + soucet/pocet (jen RAM, bez cteni); FX250: okno mimo REC po sekundach */
    DIAG_START(t);   /* UK8 C2: MOD60 / MOD61 = kit */
    in_win = 0;   /* MOD64 */
}
/* FX446 TTLM (30.10. noc): FX445 [M] — komprese 1x3 za REC NEzacina v okne STOP→START (TTL_Start 0/438 pred START, jediny -3 mel start 32,4 ms po STOP).
 * H-C37b [H]: TTL bezi jeste pri dalsim STOP listu (41,7 ms; STOP pise C0F37270 = 0x80000000, [M FX241] zapis do C0F37270 za behu TTL zabil kompresi 7/7) ⇒ -3.
 * Cisty merici kod (zadny zasah do chovani): pre() v compress_task pred TTL snimne posledni STOP + citac STOPu, post() po kompresi zapise
 * tabulku [dalsi STOP behem TTL][chyba], histogramy startu (TTL − posl. STOP) a delky TTL po 2 ms a prvnich 8 chyb. Jen 1x3 (ne ES2 / r5_keep). */
static volatile uint32_t tm_s0 = 0, tm_t0 = 0, tm_n0 = 0, tm_ok = 0, tm_tab[2][2], tm_hs[24], tm_hd[24], tm_ev[8][6], tm_evn = 0, tm_all = 0;
int lvfix_ttlm_pre(void)
{
    tm_ok = 0;
    if (!RECORDING || fx_pwr_ev || !hd_tstop || r5_keep || !lvfix_tgt13()) return 0;
    tm_s0 = hd_tstop; tm_n0 = sw_n; tm_t0 = (uint32_t)get_us_clock(); tm_ok = 1;
    return 0;
}
void lvfix_ttlm_post(uint32_t t_end, int sz)
{
    if (!tm_ok) return;
    tm_ok = 0;
    const uint32_t rs = tm_t0 - tm_s0, dur = t_end - tm_t0, ov = (sw_n != tm_n0) ? 1u : 0u, er = sz < 0 ? 1u : 0u;
    if (rs > 100000u || dur > 200000u) return;
    tm_all++; tm_tab[ov][er]++;
    { uint32_t k = rs / 2000u; if (k > 23u) k = 23u; tm_hs[k]++; }
    { uint32_t k = dur / 2000u; if (k > 23u) k = 23u; tm_hd[k]++; }
    if (er && tm_evn < 8u) { const uint32_t i = tm_evn++; tm_ev[i][0] = rs; tm_ev[i][1] = dur; tm_ev[i][2] = ov; tm_ev[i][3] = (uint32_t)sz; tm_ev[i][4] = sw_n - tm_n0; tm_ev[i][5] = tm_all; }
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
typedef struct { uint32_t kind, fi, trig, end, tot; uint32_t dt[RG_N]; uint32_t p[RG_N][RG_CH + 1]; uint8_t a[RG_N]; } rg_t;
static rg_t * volatile rg = 0;
static volatile int rg_run = 0, rg_ref = 0;
static volatile uint32_t rg_post = 0;   /* UK24: rg_cur / rg_idx bez zapisovatele pryc (ring se nikdy neplni ⇒ zaznam udalosti nikdy) */
static void rg_trigger(uint32_t kind)   /* 0 = normalni reference, 1 = timeout */
{
    if (!rg_run || !rg || rg_post) return;
    if (kind == 0) { if (rg_ref || fr_n != 60u) return; rg_ref = 1; }
}
static volatile uint32_t sk_n0 = 0, sk_n4 = 0, sk_prev = 0;   /* sk_prev: predchozi snimek byl vadny */
static void sk_bad(int ab)   /* MOD58: vadny snimek mimo timeout — (abort ch4 kdyz bezi) + zahodit v mlv_lite */
{
    if (!RECORDING || !sk_fn || !SK_MODE() || !SK_OK()) return;   /* PL65: jen start klipu (SK_OK); PL86 SK_MODE */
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
static volatile uint32_t ser_on = 0, ser_fl = 0, ser_alt_sub = 0, ser_ch4_seen = 0, ser_conn1_bad = 0, ser_conn1_last = 0;
static volatile uint32_t ser_cf = 0, ser_cs = 0;
static const uint32_t *dlv_excl = 0;   /* SER13: registry navic vyrazene ze START/STOP kopie */   /* SER11: zaznam Canon zapisu (m15) za dekodu v LV */
static volatile int ser_idx = 0; static volatile uint32_t ser_vi = 0;
static volatile uint32_t ser_xreg = 0, ser_xval = 0; static const uint32_t *volatile ser_xl = 0;
static volatile uint32_t ser_r38870 = 0x08E70207u, ser_r3887C = (16u + 486u) << 16 | 16u;
static uint32_t ser_bp1 = 0, ser_bp2 = 0;
static volatile uint32_t e3_done, e3_route;
#define SER_ALTREG(r) ((r) == 0xC0F3845Cu || (r) == 0xC0F3847Cu || (r) == 0xC0F3848Cu || (r) == 0xC0F384ACu || (r) == 0xC0F384BCu || \
                       (r) == 0xC0F384DCu || (r) == 0xC0F384ECu || (r) == 0xC0F3850Cu || (r) == 0xC0F3851Cu || (r) == 0xC0F3853Cu)
static void r5w_snap(uint32_t *w, uint32_t t0)
{
    w[0] = (uint32_t)get_us_clock() - t0;
    w[1] = edmac_get_state(0x19u); w[2] = edmac_get_pointer(0x19u) - edmac_get_address(0x19u); w[3] = edmac_get_length(0x19u);
    w[4] = edmac_get_state(0x11u); w[5] = edmac_get_pointer(0x11u) - edmac_get_address(0x11u); w[6] = edmac_get_length(0x11u);
    w[7] = (edmac_get_state(0x2Au) ? 1u : 0u) | ((MEM(0xC0F04400u) & 1u) << 1) | (edmac_get_state(0x1Du) ? 4u : 0u) | (edmac_get_state(0x21u) ? 8u : 0u)
         | ((MEM(0xC0F26300u) & 1u) << 4) | ((MEM(0xC0F26400u) & 1u) << 5);
    w[8] = edmac_get_pointer(0x2Au) - edmac_get_address(0x2Au); w[9] = (MEM(0xC0F04408u) & 0x1FFFFFFFu) - (sw_dst4 & 0x1FFFFFFFu);
    w[10] = MEM(0xC0F08060u); w[11] = MEM(0xC0F37270u); w[12] = (&mlvl_ttl[0] != 0) ? mlvl_ttl[3] : 0u;
}
static void r5w_tick(int last_expiry, void *priv)   /* FX238: snimek B (3 ms po A) — jen cteni */
{
    (void)last_expiry; (void)priv;
    if (fx_pwr_ev || r5w_k >= R5W_N) return;
    uint32_t b[16]; r5w_snap(b, (&mlvl_ttl[0] != 0) ? mlvl_ttl[1] : 0u);
    r5w[r5w_k][13] = b[2]; r5w[r5w_k][14] = b[5]; r5w[r5w_k][15] = b[1] | (b[4] << 1) | (b[7] << 2);
    r5w_k = R5W_N;   /* B hotov */
}
/* CB1 (24.10., FX335 [M] T2 krok 34 3K 16:9 Full klip 7): 1 pozdni komprese (#4) ⇒ od #10 ch4 ve STOP nedopsany (c4 1755..1822 < 1846) 89/99 STOPu ⇒ ES nezbroji
 * (ch4 bezi, es_busy 76), slurp ML ceka 2 ms (FX236) ⇒ ch4 zbrojen az po startu proudu ⇒ dalsi snimek zase neuplny = RETEZ do konce klipu ⇒ 52× Compression -3
 * ⇒ ASSERT mlv_lite 3067. 3.3K 16:9 (klip ES2) retez prerusuje ES2b; ostatni Full REC (3K/2.8K/2.5K 16:9, 2.39/2.35, 3.5K) jistic nemely.
 * Normalne je ch4 ve STOP dopsany (FX333 [M] 0/101) ⇒ zasah jen pri poruse [M FX336/FX337: 0 zasahu ve 32 klipech] ⇒ pevne (paka zrusena). */
static volatile uint32_t cb1_n = 0, cb1_ab = 0, cb1_f = 0, cb1_mv = 0;
/* RB1 (15.11.2026, recon rozpoctu snimku — memory research_2026_11_14_rozpocet_snimku SYNTEZA §4 bod 1; A §5 M1/M2, B §5.2–5.4, C §6 OK1, D §6):
 * pasivne za REC s nahledem, JEN s debug kitem (rb_on = kit pripojen && klip s politikou, nastavi PREPARING; bez kitu nic). Chovani beze zmeny: zadne MMIO cteni ani zapis navic,
 * hodiny navic: 4× za kompresi (lossless_seg v compress_task, 2 z nich v ocasu) + pk 1× + eh 1× za snimek (efekt pozorovatele ~6 us/snimek, z toho ~2 us v ocasu a ~1 us po START).
 * rb_u[] = paralelni zaznam k r5_tr (tytez indexy, 40 + poslednich 8): tp priprava tc0 → po TTL_Start, tq tc0 → po TTL_Prepare, tl ocas SW konec − CBR (vse 10 us),
 * ee E = SW konec komprese intervalu − ISR ch4 dalsiho snimku (10 us, se znamenkem; 0x7FFF = neplatne / komprese bezi), pk START list (FF95FD04) po STOP (10 us),
 * eh delka e2_hook (10 us), ne / nl = volani engio / par-listu STOP → START, rb: 1 W (TTL_Prepare cekal v zamku), 2 zapis CF bezi pri STOP, 4 zapis SD bezi pri STOP,
 * 8 segmenty platne, 16 START list rozpoznan obsahem (ne adresou ROM), 32 ocas nad Evf (run_prio 0x0E v ocasu = readback FS5). */
typedef struct { uint16_t tp, pk; int16_t ee; uint8_t tq, tl, eh, ne, nl, rb; } rbu_t;
static rbu_t rb_u[R5_TRN];
static volatile uint32_t rb_on = 0, rb_sid = 0, rb_eng0 = 0, rb_rov0 = 0, rb_tst = 0;
/* rb_sg (klip): [0] zmereno, [1] W, [2..7] soucet/max A (tc0 → po Prepare), B (po Prepare → pred Start = nase EngDrvOut/SetEDmac/CBR/SetFlags), C (TTL_Start),
 * [8] n ocas nad Evf, [9..14] soucet/max D (CBR → probuzeni), E (TTL_Stop), F (TTL_Finish + navrat do mlv_lite), [15] n ocas pod Evf, [16..18] soucet D/E/F pod Evf, [19] F max pod Evf,
 * [20..22] HW (CBR − po Start) soucet/min/max, [23] nekonzistentni casy, [24] nezmereno (bezi pri STOP / bez nove komprese / 2 dokonceni v 1 intervalu),
 * [25] n bez RD, [26] priprava soucet bez RD, [27] priprava soucet s RD, [28..35] n / soucet pripravy podle startu komprese po STOP (< 5 / 5–6,5 / 6,5–7,5 / > 7,5 ms).
 * rb_ehk: E kose < −1 | −1 … +1,5 po 0,25 | ≥ +1,5 ms | neplatne; rb_e2: eh n/soucet/max us; rb_pk: [0] START list adresou ROM, [1] obsahem, [2] n s st, [3] soucet pk − st (10 us), [4] max;
 * rb_nn: n, ne soucet/max, nl soucet/max; rb_wst: st podle zapisu pri STOP (zadny / CF / SD / oba): n, soucet (10 us). */
static volatile uint32_t rb_sg[36], rb_ehk[13], rb_e2[3], rb_pk[5], rb_nn[5], rb_wst[8];
static volatile int32_t rb_emax = -1000000;
#define RB_ACC(s, m, v) do { (s) += (v); if ((v) > (m)) (m) = (v); } while (0)
static inline uint8_t rb_s8(uint32_t v) { return (uint8_t)(v > 255u ? 255u : v); }
static inline rbu_t *rb_ue(uint32_t i) { return &rb_u[i < 40u ? i : 40u + ((i - 40u) & 7u)]; }
static inline rbu_t *rb_uc(void) { return (r5_keep && r5_trn) ? rb_ue(r5_trn - 1u) : 0; }
static void rb_fin(uint32_t i, uint32_t a, uint32_t z)   /* STOP hak: dokoncit zaznam intervalu i (r5_tprev = jeho STOP); jen RAM, zadne hodiny */
{
    rbu_t *u = rb_ue(i);
    const uint32_t run = (&mlvl_ttl[0] != 0) ? mlvl_ttl[0] : 1u;
    if (!run && z && es2_tisr && (uint32_t)(z - r5_tprev) < 90000u) {   /* E vuci ISR ch4 tohoto (dalsiho) snimku [B §0.3, D §6.3] */
        const int32_t E = (int32_t)(z - es2_tisr);
        u->ee = (E <= -327670 || E >= 327670) ? (int16_t)0x7FFF : (int16_t)(E / 10);
        rb_ehk[(E < -1000) ? 0 : (E >= 1500) ? 11 : 1 + (E + 1000) / 250]++; if (E > rb_emax) rb_emax = E;
    } else rb_ehk[12]++;
    if (run || !a || &lossless_seg[0] == 0 || (uint32_t)(a - r5_tprev) > 45000u) { rb_sg[24]++; return; }
    const uint32_t id = lossless_seg[6];
    if (id == rb_sid) { rb_sg[24]++; return; }
    if (id - rb_sid > 1u) rb_sg[24] += id - rb_sid - 1u;   /* 2+ dokonceni v 1 intervalu: zmereno jen posledni */
    rb_sid = id;
    const uint32_t s0 = lossless_seg[0], s1 = lossless_seg[1], s2 = lossless_seg[2], s3 = lossless_seg[3], s4 = lossless_seg[4], cb = (&lossless_cbr_t != 0) ? lossless_cbr_t : 0u;
    if (!(s0 - a < 20000u && s1 - s0 < 20000u && s2 - s1 < 20000u && cb - s2 < 60000u && s3 - cb < 20000u && s4 - s3 < 20000u && z - s4 < 20000u)) { rb_sg[23]++; return; }
    const uint32_t A = s0 - a, B = s1 - s0, C = s2 - s1, D = s3 - cb, E2 = s4 - s3, F = z - s4, hw = cb - s2, P = s2 - a, kp = (lossless_seg[7] == R5_CPRIO) ? 1u : 0u, w = lossless_seg[5] ? 1u : 0u;
    volatile uint32_t *g = rb_sg;
    u->rb |= (uint8_t)(8u | w | (kp ? 32u : 0u)); u->tp = (uint16_t)(P / 10u); u->tq = rb_s8(A / 10u); u->tl = rb_s8((z - cb) / 10u);
    g[0]++; g[1] += w; RB_ACC(g[2], g[3], A); RB_ACC(g[4], g[5], B); RB_ACC(g[6], g[7], C);
    if (kp) { g[8]++; RB_ACC(g[9], g[10], D); RB_ACC(g[11], g[12], E2); RB_ACC(g[13], g[14], F); }
    else { g[15]++; g[16] += D; g[17] += E2; g[18] += F; if (F > g[19]) g[19] = F; }
    g[20] += hw; if (hw < g[21]) g[21] = hw; if (hw > g[22]) g[22] = hw;
    { const r5t_t *e = r5_tre(i); if (e->rg == 0xFFFFu || !e->rg) { g[25]++; g[26] += P; } else g[27] += P; }   /* H3b: priprava bez RD vs s RD [A §3] */
    { const uint32_t ts = a - r5_tprev, b = ts < 5000u ? 0u : ts < 6500u ? 1u : ts < 7500u ? 2u : 3u; g[28u + 2u * b]++; g[29u + 2u * b] += P; }   /* H3a: priprava podle faze snimku */
}
static void rb_new(uint32_t i)   /* STOP hak: novy zaznam (jen RAM) */
{
    rbu_t *u = rb_ue(i); memset(u, 0, sizeof(*u)); u->ee = (int16_t)0x7FFF;
    if (&mlvl_wbusy[0] != 0) u->rb = (uint8_t)((mlvl_wbusy[0] ? 2u : 0u) | (mlvl_wbusy[1] ? 4u : 0u));
    rb_eng0 = r5_eng; rb_rov0 = hk_calls[5]; rb_tst = 0;
}
static void rb_stn(uint32_t tn, uint16_t st)   /* engio hak, 1. START (C0F42000=1) intervalu: ne / nl, st podle zapisu, cas pro eh */
{
    rbu_t *u = rb_uc(); if (!u) return;
    const uint32_t ne = r5_eng - rb_eng0, nl = hk_calls[5] - rb_rov0, c = (u->rb >> 1) & 3u;
    u->ne = rb_s8(ne); u->nl = rb_s8(nl);
    rb_nn[0]++; RB_ACC(rb_nn[1], rb_nn[2], ne); RB_ACC(rb_nn[3], rb_nn[4], nl);
    rb_wst[2u * c]++; rb_wst[2u * c + 1u] += st;
    rb_tst = tn | 1u;
}
static void rb_ehn(void)   /* engio hak hned po e2_hook (1 cteni hodin) */
{
    const uint32_t d = (uint32_t)get_us_clock() - rb_tst; rb_tst = 0;
    rbu_t *u = rb_uc(); if (u) u->eh = rb_s8(d / 10u);
    rb_e2[0]++; RB_ACC(rb_e2[1], rb_e2[2], d);
}
static void rb_pkn(const uint32_t *b)   /* rov hak (par-list): START list cesty RAW x5 FF95FD04 = 12 paru, prvni C0F37270=1, posledni C0F08090=1 [R ROM 15.11.] */
{
    if (!r5_keep || !r5_tprev) return;
    rbu_t *u = rb_uc(); if (!u || u->pk) return;
    const uint32_t a = (uint32_t)b; uint32_t how;
    if ((a & 0x0FFFFFFFu) == (0xFF95FD04u & 0x0FFFFFFFu)) how = 0u;
    else if (a >= 0x1000u && !(a & 3u) && b[0] == 0xC0F37270u && b[1] == 1u && b[22] == 0xC0F08090u && b[23] == 1u) how = 16u;
    else return;
    u->pk = r5_t10((uint32_t)get_us_clock(), r5_tprev); u->rb |= (uint8_t)how; rb_pk[how ? 1 : 0]++;
    { const r5t_t *e = r5_trc(); if (e && e->st) { const uint32_t d = u->pk >= e->st ? (uint32_t)(u->pk - e->st) : 0u; rb_pk[2]++; RB_ACC(rb_pk[3], rb_pk[4], d); } }
}
/* K-D1 (15.11., memory research_2026_11_14_rozpocet_snimku C §2 / §5, RB1 [M FX635]: STOP→START 112–117 volani engio haku, kazde plne engio_hook_b; zapis SD pri
 * spanningu zdrzi okno o dalsich 0,15 ms [M 2× AB]): predfiltr na VRCHOLU engio_hook za REC a1 — propusti jen C0F42000 (e2_hook, e6_sslt_stop, st/ss),
 * C0F380F0 (e2_hookA, la) a C0F383D4/DC (X5T12 okno), ostatni r5_eng++ a hned zpet. Ekvivalence [K 15.11.]: za REC v a1 (A1F, e3_done ≥ 4) engio_hook_b pro jine
 * registry dela jen diagnostiku (lm_sync = ukazatel rezimu, a1w/x5s/CZ9/a1o jen pro propoustene registry, e12 → jen citac a1f_e12skip, e9 citac). Testerove paky
 * (x5d_trk) predfiltr vypne. g1_pf (FX317) nikdy nebezel kvuli hradlu !ser_on [C §2] — tady hradlo bez ser_on.
 * Vzdy zap pro kazdy klip s politikou nahledu (kd1_arm = keep v PREPARING) — rozhodnuto FX637 [M FX636 ABAB: 2031 DL 0/0 vs 47/69, st −0,33 ms],
 * HLAVNI_POZNATEK_KD1_engio_predfiltr_4K_Full_REC_2026_11_15; UK17: paka kd1_on (0 navrat, 2 ABAB po klipech) odstranena. Rozhodnuti 1× za snimek ve STOP haku (kd1_upd).
 * Citace klipu kd1_c: [0] snimku s predfiltrem, [1] preskoceno, [2] propusteno (pri kd1_act), [3] readback kd1_arm v PREPARING. Po vypinaci nic (fx_pwr_ev v haku). */
static volatile uint32_t kd1_arm = 0, kd1_act = 0, kd1_c[4];
static void kd1_upd(void);   /* definice za e3_done */
/* ES2b / CB1: ch4 ve STOP jeste bezi ⇒ dopisuje-li zbytek radku, nechat (max 300 us, stani 50 us); stoji-li, proud skoncil a ch4 ceka na radky dalsiho snimku
 * ⇒ cisty abort hned (jako FX272), at ES / slurp ML zbroji dalsi snimek vcas. Vraci 0 = dopsal / nebezi, 1 = abort, 2 = abort nezabral do 200 us. */
static uint32_t c4_stop_abort(uint32_t t0, volatile uint32_t *mv)
{
    uint32_t lp = MEM(0xC0F04408u), tl = t0, now = t0;
    while (MEM(0xC0F04400u) & 1u) { now = (uint32_t)get_us_clock(); const uint32_t q = MEM(0xC0F04408u); if (q != lp) { lp = q; tl = now; (*mv)++; } else if (now - tl > 50u || now - t0 > 300u) break; }
    if (!(MEM(0xC0F04400u) & 1u)) return 0u;
    AbortEDmac(4u);
    const uint32_t ta = (uint32_t)get_us_clock(); while ((MEM(0xC0F04400u) & 1u) && ((uint32_t)get_us_clock() - ta) < 200u) { }
    return (MEM(0xC0F04400u) & 1u) ? 2u : 1u;
}
static void sw_stop_wait(uint32_t *b)
{
    if (RECORDING && (((uint32_t)b) & 0x0FFFFFFFu) == (0xFF95FD6Cu & 0x0FFFFFFFu)) {   /* R0: STOP x5 za REC (pasivne, 3 cteni) */
        uint32_t run = MEM(0xC0F04400u) & 1u, r = sw_rows(), h = (int)raw_info.height > 0 ? (uint32_t)raw_info.height : 0u;
        r0_n++; if (run) r0_run++;
        if (r == 0xFFFFu) r0_inv++;
        else { if (r < r0_rmin) r0_rmin = r; if (r > r0_rmax) r0_rmax = r; uint32_t d = h > r ? h - r : 0u; r0_b[d <= 2u ? 0 : d < 32u ? 1 : d < 256u ? 2 : 3]++; }
        r0_tstop = (uint32_t)get_us_clock();
        if (es2_act && r5_keep && !fx_pwr_ev) {   /* FX301: R2 interval STOP→STOP; ES2 dt (zbrojeni − STOP hak, zaporne = pred STOP); ES2b */
            if (es2_tprev) { const int32_t iv = (int32_t)(r0_tstop - es2_tprev) - 41708; es2_ivn++; if (iv < es2_ivmin) es2_ivmin = iv; if (iv > es2_ivmax) es2_ivmax = iv; if (iv > 300 || iv < -300) es2_ivbad++; }
            es2_tprev = r0_tstop;
            const uint32_t armed = es2_tarm ? 1u : 0u;   /* ES2 zbrojil dalsi snimek pred timto STOPem ⇒ bezici ch4 = ceka na novy proud (OK) */
            if (es2_tarm) { const int32_t dt = (int32_t)(es2_tarm - r0_tstop); es2_dtn++; if (dt < es2_dtmin) es2_dtmin = dt; if (dt > es2_dtmax) es2_dtmax = dt; es2_tarm = 0; }
            if (run && !armed) {   /* ES2b: ch4 pri STOP jeste pise snimek zbrojeny pozde (ES/slurp ML) = neuplny ⇒ kaskada by pokracovala */
                const uint32_t ab = c4_stop_abort(r0_tstop, &es2_ab_mv);
                if (ab) {   /* stoji ⇒ proud skoncil ⇒ abort hned */
                    es2_ab_n++; if (ab == 2u) es2_ab_f++; kc_ab(r5_trc());   /* FX633 KC1: DL(k) → neuplny k+1 */
                    r5_skipn = 1u; es2_skrd_n++;   /* FX306: neuplny snimek nikdy do nahledu */
                    if (es2_pk_n < 4u) es2_rsample(es2_pk[es2_pk_n++], sw_dst4, (int32_t)r);   /* FX306 pasivne: kde chybi radky */
                    { const r5t_t *pe = r5_trc(); const int32_t hw = (pe && pe->hw != 0xFFFFu) ? (int32_t)pe->hw : -1; if (hw >= 480) es2_pc_late++;   /* FX326: RD intervalu, ktery predchazel */
                      if (es2_pc_n < 4u) { volatile int32_t *q = es2_pc[es2_pc_n++]; q[0] = (int32_t)r0_n; q[1] = hw; q[2] = pe ? (int32_t)pe->st : -1; q[3] = 0; q[4] = pe ? (int32_t)pe->fl : -1; } }
                }
            }
            else if (armed && !es2_ref_ok && r0_n > 5u && es2_done_dst) { es2_ref_req = es2_done_dst; es2_ref_ok = 1u; }   /* FX306: reference = cely snimek; FX316: ~80 necachovanych cteni az po kopii R (mimo okno ISR→START) */
        }
        if (r5_keep && !es2_act && run && !fx_pwr_ev) {   /* CB1: ostatni Full REC — retez neuplnych snimku prerusit jako ES2b (pred ES nize) */
            cb1_n++;
            const uint32_t ab = c4_stop_abort(r0_tstop, &cb1_mv);
            if (ab) { cb1_ab++; if (ab == 2u) cb1_f++; r5_skipn = 1u; kc_ab(r5_trc()); }   /* neuplny snimek ne do nahledu; FX633 KC1 */
        }
        if (r5_keep && &mlvl_ttl[0] != 0 && mlvl_ttl[0] && r0_tstop - mlvl_ttl[1] > 36000u && r5w_n < R5W_N && mlvl_ttl[3] != r5w_id && !fx_pwr_ev) {   /* FX238 hlidac TTL */
            const uint32_t k = r5w_n++; r5w_id = mlvl_ttl[3]; r5w_snap((uint32_t *)r5w[k], mlvl_ttl[1]); r5w_k = k;
            SetHPTimerAfterNow(3000, r5w_tick, r5w_tick, 0);
        }
        if (r5_keep && &mlvl_ttl[0] != 0) {   /* FX633 KC1: c = SW konec posledni dokoncene komprese − nejblizsi STOP (komprese trva ~34 ms ⇒ |c| < 20 ms jednoznacne) */
            const uint32_t tid = mlvl_ttl[3], z = mlvl_ttl[2];
            if (tid != kc_tid && kc_sp) { if (tid - kc_tid > 1u) kc_c[6] += tid - kc_tid - 1u; kc_cnote(((int32_t)(z - kc_sp) > 20000) ? (int32_t)(z - r0_tstop) : (int32_t)(z - kc_sp)); }
            kc_tid = tid; kc_sp = r0_tstop; }
        if (r5_keep) {   /* FX234: osa — dokoncit predchozi snimek (TTL start/konec vuci jeho STOP), zalozit novy */
            if (r5_trn) { r5t_t *e = r5_tre(r5_trn - 1u); const uint32_t a = (&mlvl_ttl[0] != 0) ? mlvl_ttl[1] : 0u, z = (&mlvl_ttl[0] != 0) ? mlvl_ttl[2] : 0u;
                e->ts = a ? r5_t10(a, r5_tprev) : 0xFFFFu; e->te = z ? r5_t10(z, r5_tprev) : 0xFFFFu; if (&mlvl_ttl[0] != 0 && mlvl_ttl[0]) e->fl |= 1u; e->fl |= (uint8_t)r5_tfl;
                if (e->ts != 0xFFFFu && e->re && e->re != 0xFFFFu && e->ts >= e->re) { const uint32_t g = (uint32_t)(e->ts - e->re); r5_gn++; r5_gs += g; if (g > r5_gmax) r5_gmax = g; if (g > 100u) r5_g1++; } }   /* FX320: start TTL − konec RD (10 us) */
            kd1_upd();   /* K-D1: rozhodnuti pro okno tohoto snimku */
            if (rb_on) { if (r5_trn) rb_fin(r5_trn - 1u, (&mlvl_ttl[0] != 0) ? mlvl_ttl[1] : 0u, (&mlvl_ttl[0] != 0) ? mlvl_ttl[2] : 0u); rb_new(r5_trn); }   /* RB1 */
            r5t_t *n = r5_tre(r5_trn); memset(n, 0, sizeof(*n)); n->kc = 0xFFFFu; n->c4 = (uint16_t)(r > 0xFFFFu ? 0xFFFFu : r); if (run) n->fl |= 64u;   /* FX312: kc −1 = v intervalu bez kopie */
            { const uint32_t d = es2_tisr ? r0_tstop - es2_tisr : 0xFFFFFFFFu; n->ds = (uint8_t)(d / 10u > 255u ? 255u : d / 10u);   /* FX314P: ISR ch4 → nas STOP hak */
              if (!evf_ctx_ok()) n->x3 = 0x80u; else if (MEM(EVF_CTX + 0x38u)) n->x3 = 8u; }
            if (r5_dlre) { r5_dlstop++; r5h_stop(); }   /* FX320: RD bezel az do STOP ⇒ kompresi pusti STOP; FX322 sonda */
            r5_trn++; r5_tprev = r0_tstop; r5_tfl = 0; r5_cpend = 0; r5_slrn0 = slr_n; r5_rdrun = 0; r5_dlre = 0;   /* FX309: RD minuleho intervalu uz neplati; FX313 */
        }
        if (r5_keep && !r5_dl && &mlvl_rx && &mlvl_ry && mlvl_rx > 0 && mlvl_ry > 0) {   /* FX232: termin komprese = STOP + 44,6 ms − T_c − 0,7 ms (T_c ≈ 1,8 + 5,17 ms/Mpx [M FX214]) */
            const uint32_t kp = (uint32_t)mlvl_rx * (uint32_t)mlvl_ry / 1000u; r5_tc = 1800u + kp * 517u / 100u;
            { const uint32_t tcl = r5_tc + r5_tc / 16u; r5_dl = (tcl + 4000u < r5_dlbe) ? r5_dlbe - 1000u - tcl : 1u; } if (r5_dl > 30000u) r5_dl = 30000u; if (r5_dl >= 3000u && r5_dl < R5_DLMIN) r5_dl = R5_DLMIN; if (r5_dl > R5_DLSTK) r5_dl = R5_DLSTK; }   /* FX324: termin max STOP + R5_DLSTK; FX233: T_c ×1,06 + 1 ms (FX232 [M] 2.39 T_c 25,9 vs odhad 24,85) */
        r5_hwp = 0; r5_ltdp = 0;   /* FS6 */
        if (r5_keep && r5_ttl_on()) { r5_ttlstop++; r5_ttlq[(r0_n >> 6) > 3u ? 3u : (r0_n >> 6)]++;   /* FX320: kde v klipu (po 64 sn.) */
            { const uint32_t hw = &lossless_cbr_t ? lossless_cbr_t : 0u;   /* FX321 D: HW konec teto komprese (CBR) uz byl? */
              if (hw && (int32_t)(hw - mlvl_ttl[1]) > 0) { r5_hws++; const int32_t d = (int32_t)(r0_tstop - hw); if (d > (int32_t)r5_hwsmax) r5_hwsmax = (uint32_t)d; } else { r5_hwr++; r5_hwp = 1u; } }
            if (r5_fsc && RECORDING && !fx_pwr_ev && !r5_skipn) { r5_ltdp = 1u; r5_ltdc[0]++; }   /* FS6: rozhodne latch (TTL tam testuje znovu) */
            else r5_skipn = 1u; }   /* FX241: komprese jeste bezi ⇒ dalsi snimek bez a1 (zadne zapisy C0F37/C0F08) */
        const uint32_t r5res = (r5_keep && x5a1_on && e3_left > 1u && r5_dl >= 3000u && !r5_skipn) ? 1u : 0u;   /* FX232: RD tohoto snimku pobezi ⇒ komprese pocka na jeho konec */
        if (r5res && r4b_sem && &crop_cm_norec && crop_cm_norec && !fx_pwr_ev) {   /* R4b1 v2: fiktivni RD snimku = STOP + 2,9 … 8,9 ms (komprese predchoziho snimku ceka) */
            r4b_arm++; r4b_pend = 1; if (r5res) r5_res++;
            if ((uint32_t)SetHPTimerAfterNow(r5res ? (int)r5_dl : 8900, r4b_tick, r4b_tick, 0) & 1u) { r4b_hpbad++; r4b_pend = 0; }
        }
    }
    if (x5a1_stop && (((uint32_t)b) & 0x0FFFFFFFu) == (x5a1_stop & 0x0FFFFFFFu)) {   /* X5A (FX152): STOP list x5 (0xFF95FD6C, obsah = x1 0xFF95C360 [K]) */
        {   uint32_t k = cz8_n++ & 15u, cb = MEM(0x25F1Cu + 0x34u) & 0x1FFFFFFFu;   /* CZ8 pasivne (3 cteni): ch4 pri STOP i v nativu + cas STOP pro slurp */
            cz8_so[k] = (int32_t)((MEM(0xC0F04408u) & 0x1FFFFFFFu) - cb); if (MEM(0xC0F04400u) & 1u) cz8_run |= 1u << k; else cz8_run &= ~(1u << k);
            { cz9_t *e = &cz9_r[(k + 1u) & 15u]; e->ss = 0; e->la = 0; e->st = 0; e->eo = 0; e->rd = 0; e->sl = 0; e->c4 = cz8_so[k]; }   /* CZ9: zaznam okna po tomto STOP (index cz8_n) */
            cz8_tstop = (uint32_t)get_us_clock(); }
        if (a1s_end == 1u) { a1s_rb1 = (uint32_t)shamem_read(0xC0F383D4u); a1s_end = 2u; }   /* FX166: stin okna v 1. STOP po konci a1 (crop_rec uz zapsal) */
        a1p_stop(x5a1_on && (TB_ON() || a0_s3) && e2_state == 2u && e3_left > 1u);   /* FX164: plocha prepro v a1 / navrat; FX164b: hradlo = snimek a1 bezi a dalsi bude a1 (pred e2_rollback); FX223: i v sezeni B3 (ne-TB) — P+H jsou na strane RAW, ne vstupu Shreku */
        if (x5a1_on && !fx_pwr_ev) {   /* = PLAY2 v x1: konec snimku testu (pravidlo 1: po vypinaci nic) */
            x5a1_stops++;
            if (!RECORDING || !r5_keep || !es2_act) v1_stop();   /* FX155: ch4 per snimek + paka V1 (abort jen kdyz a1_v1 a ch4 bezi) — pred rollbackem HW cesty */
            else { v1_ts = (uint32_t)get_us_clock(); g1_v1n++; }   /* FX317 G1: za REC jen cas STOP (latence latche v e2_hookA); statistika ch4 pri STOP je v R0 */
            if (e2_state == 2u) e2_rollback();
            else if (e2_state == 3u && e2_rows_i < 4u) e2_rows_after[e2_rows_i++] = dv_lastrows;
            if (r5_rm) { r5_done = r5_slr; if (!a1p_on && !a1h_on) r5_rmstops++; }   /* FX232: snimek N je v cili posledniho slurpu; REC rezim RAW potvrzen (P/H vraceny) */
            if (a1s_req) { if (&crop_x5_a1win) crop_x5_a1win = 1; a1s_req = 0; a1s_tarm = (uint32_t)get_us_clock(); e2_arm = 1; }   /* FX166 P1S: okno a1 + start v TEMZE haku (pravidlo 7) */
            if (O4L_SET(x5a1_wt) && &crop_x5_8024) { const int v = (o4l_req && (!RECORDING || r5_keep) && e3_left > 1u && !r5_skipn) ? (int)o4l_w(x5a1_wt) : 0; if (crop_x5_8024 != v) { crop_x5_8024 = v; o4l_sw++; } }   /* FX229 O4L: IN-A W od dalsiho snimku (crop_rec v okne STOP→START, jako okno P1S) */
        }
        if (es_ok && r5_keep && RECORDING && x5a1_on && !fx_pwr_ev && es_w && es_h) {   /* FX246 ES: ch4 pro dalsi snimek hned (proud startuje ~3,7 ms po STOP) */
            const uint32_t nd = mlvl_next_raw();
            if (nd && !(MEM(0xC0F04400u) & 1u)) {
                edmac_raw_slurp((void *)nd, (int)es_w, (int)es_h); es_dst = nd & 0x1FFFFFFFu; es_arm++; es2_reg_cbr();   /* FX301: ML CBR ⇒ znovu nase */
                const uint32_t dt = (uint32_t)get_us_clock() - r0_tstop; if (!es_tmin || dt < es_tmin) es_tmin = dt; if (dt > es_tmax) es_tmax = dt;
            } else if (nd) es_busy++;
        }
        if (r5_keep) { r5t_t *e = r5_trc(); if (e) { const uint32_t d = (uint32_t)get_us_clock() - r0_tstop; e->sd = (uint8_t)(d / 10u > 255u ? 255u : d / 10u); } }   /* FX314P: doba naseho STOP haku za REC */
        return;
    }
    if ((((uint32_t)b) & 0x0FFFFFFFu) == (0xFF95C360u & 0x0FFFFFFFu)) hd_tstop = (uint32_t)get_us_clock();   /* MOD41 */
    if ((((uint32_t)b) & 0x0FFFFFFFu) != (0xFF95C360u & 0x0FFFFFFFu)) return;
    sw_n++;
    lvf1_upd();   /* LVF1 (FX710): rozhodnuti predfiltru pro okno tohoto snimku (jen RAM) */
    if (ogt_on) ogt_stop();   /* OGT1 (FX672): osa snimku 5.8K — 1. akce STOP x1 (cas + stav ch4), lvfix_og.inc */
    if (&mlvl_ttl[0] && mlvl_ttl[0]) tm_run++;   /* FX446 TTLM */
    {   /* BETA8: kolik radku develop (ch 0x0A, C0F04A08) vyrobil v tomto snimku — A 0x4C580000 / B 0x51680000, 3808 B/r. (1 cteni) */
        uint32_t p = MEM(0xC0F04A08u) & 0x3FFFFFFFu, rows = 0xFFFFu;
        if (p >= 0x0C580000u && p < 0x0C580000u + 0x880000u) rows = (p - 0x0C580000u) / 3808u;
        else if (p >= 0x11680000u && p < 0x11680000u + 0x880000u) rows = (p - 0x11680000u) / 3808u;
        const uint32_t e2full = (p != dv_lastp && rows != 0xFFFFu && rows >= LM->rows_full) ? 1u : 0u;   /* FX297 E2: tataz trida jako dv_full */
        if (p == dv_lastp) { dv_drop++; fx36_dvd++; } else if (rows == 0xFFFFu) dv_other++; else if (rows >= LM->rows_full) { dv_full++; ser_cf++; } else dv_part++;
        dv_lastp = p; dv_lastrows = rows; ser_cs++;   /* SER1: kumulativni (celych snimku developu / STOPu) */
        e2f_frame(e2full);   /* FX297 E2 */
    }
    {   static uint32_t l13 = 0, l14 = 0; uint32_t a = MEM(0xC0F26308u), c = MEM(0xC0F26408u);   /* FX37 */
        if (a == l13) fx37_s13++;
        if (c == l14) fx37_s14++;
        l13 = a; l14 = c; }
    {   static uint32_t c4run = 0;   /* K4 (a): rada x1 STOPu s bezicim ch4 mimo FIRE (ve FIRE ch4 pri STOP bezne [M FX690 krok 1: 98 %]) */
        if (MEM(0xC0F04400u) & 1u) {
            if (lvfix_on || (RECORDING && e40_act)) c4run = 0;   /* E40: za REC ch4 pri STOP = nase zbrojeni dalsiho snimku */
            else {
                if (++c4run == 40u) lvfix_k4[11]++;
                if (c4run >= K4_N && lv_dispsize == 1 && !ps.on && !RECORDING && !fx_pwr_ev) { k4_stop(0); if (!(MEM(0xC0F04400u) & 1u)) c4run = 0; }
            }
        } else { if (!lvfix_on && c4run && c4run < K4_N) lvfix_k4h[c4run < 4u ? 0 : c4run < 8u ? 1 : c4run < 12u ? 2 : 3]++; c4run = 0; }   /* K4: prirozene konce rad */
        {   static uint32_t w34 = 0;   /* K4 (b): zaklineni = stin +0x34 != 0 pri bezicim ch4 ve 3 STOPech po sobe (kdekoli mimo REC / prehravac) */
            if ((MEM(0xC0F04400u) & 1u) && shamem_read(0xC0F04434u) && !RECORDING && !ps.on && !fx_pwr_ev) { if (++w34 >= 3u) { k4_stop(1); if (!(MEM(0xC0F04400u) & 1u)) w34 = 0; } } else w34 = 0;
        }
    }
    if (ser_on) { uint32_t c1 = (uint32_t)shamem_read(0xC0F05024u); ser_conn1_last = c1; if (c1 == 0x0Eu && !e3_route) ser_conn1_bad++; }   /* SER1: conn 1 mimo test */
    if (e2_state == 2u) e2_rollback();                                        /* PLAY2 */
    else if (e2_state == 3u && e2_rows_i < 4u) e2_rows_after[e2_rows_i++] = dv_lastrows;
    if (og2_on && !fx_pwr_ev) og2_nstop();   /* OG5: perioda STOP (i mimo REC); za REC rezervace RD → komprese nebo dalsi snimek bez a1 (lvfix_og.inc) */
    /* BETA5: cekani na RAW + abort JEN ZA REC. FIRE_ALPHA: po REC lag / po reinitu 1 s cisto pak lag — cekani/abort bezelo kazdy snimek
     * i mimo REC (MOD39+ bylo kvuli nahravani); nahled RAW nepotrebuje ⇒ mimo REC STOP list jako FIRE B1527. */
    if (!RECORDING) { sw_prev_nr++; rs_was = 0; return; }
    if (!rs_was) { rs_was = 1; rs_n = 0; rs_sk = 0; sk_prev = 0; pm_n = 0; sw_p4clip = sw_pitch4; hp_clip++; rq.hit = 0; eng_rwin = 0; rs_tear = 0; hp_log_on = 0; hp_log_n = 0; rq.on = 1u; }   /* FX251 HP natrvalo */   /* PL65: novy klip; PL71 pm; BPP1: roztec ch4 klipu */
    rs_n++;
    if (e40_act && !fx_pwr_ev) {   /* E40 (FX708): x1 STOP za REC — cas + pocitadlo pro fazi ISR; nase zbrojeni ⇒ ch4 ceka na proud dalsiho snimku = v poradku (ne fl 4) */
        const uint32_t armed = e40_tarm ? 1u : 0u, run = MEM(0xC0F04400u) & 1u;
        e40_tstop = (uint32_t)get_us_clock() | 1u; e40_sn++; e40_tarm = 0; lvfix_e40[8]++;
        e40_ok = (run && !armed) ? 0u : 1u;   /* F-E (FX711): E (nase zbrojeni ceka) / H (ch4 stoji) = srovnany zachyt; fl 4/8 = sikmy ⇒ v tomto intervalu ISR nezbroji */
        if (armed && run) { lvfix_e40[9]++; DIAG_STOP(0, 0xFFEu, 0); sk_prev = 0; in_win = 1; DIAG_WIN(); return; }   /* fl 0, r 0xFFE = zbrojeno E40 */
        if (armed) lvfix_e40[10]++;   /* zbrojeni nekdo zrusil ⇒ bezna logika nize */
        else if (run) lvfix_e40[15]++;   /* ch4 bezi bez naseho zbrojeni (pozdni slurp ML) ⇒ bezna logika (fl 4) */
        if (run && !armed && sw_rows() == 0u) {   /* K4R (i) (FX719): ch4 zbrojeny slurpem ML a za cely interval 0 B = zaklineni [M 0/285 000 cistych STOPu] */
            lvfix_k4r[1]++; if (!k4r_clip) { k4r_clip = 1u; lvfix_k4r[14]++; }
            k4r_i = 1u;
            if (sk_fn && SK_MODE()) { sk_fn(1); sk_n++; lvfix_k4r[7]++; }   /* 0 B snimek neni zaznam (stary obsah = smeti) ⇒ zahodit; BEZ abortu (⇒ 0x34 := 3) */
            DIAG_STOP(4, 0, 0); sk_prev = 0; in_win = 1; DIAG_WIN(); return;
        }
    }
    /* MOD58: MOD57 zbyla 3× -3 = snimky, ktere nedobehly „cisty“ (fl 4 = ch4 bezi s ~30 r., fl 0 = ch4 skoncil PRED STOPem) —
     * v 5 bezich je normalni snimek VZDY fl=1 (bezi, dojede do 400 us); 0/4/8 jen v poruchovych sekvencich ⇒ i ty zahodit. */
    /* fl 0 = RAW hotovy uz pred STOPem: nativne / pri nizsich fps NORMALNI stav ⇒ zahodit JEN hned po vadnem snimku */
    if (!(MEM(0xC0F04400u) & 1u)) { DIAG_STOP(0, 0xFFFu, 0); if (sk_prev) sk_bad(0); sk_prev = 0; in_win = 1; DIAG_WIN(); return; }   /* jen 1 snimek po poruse, neretezit */
    sk_prev = 0;
    uint32_t r = sw_rows();
    if (r == 0xFFFFu || r >= LM->ch4_max) { DIAG_STOP(8, 0xFFFu, 0); sk_bad(1); in_win = 1; DIAG_WIN(); return; }
    if (r < LM->ch4_low) { sw_low++; DIAG_STOP(4, r, 0); sk_bad(1); in_win = 1; DIAG_WIN(); return; }   /* MOD42: RAW moc brzo — MOD58: abort + zahodit */
    /* PL69 (04.10.): r < 2375 pri STOPu ⇒ snimek NIKDY nedojede (logy 03.–04.10.: 290/290 fl3, cekani 470–640 us), protoze mu chybi
     * zacatek (pozdni START predchoziho snimku). Cekani do zastaveni ukazatele posouva START ⇒ dalsi snimek zase prijde o zacatek ⇒
     * RETEZ timeoutu (serie 8–26 snimku, CE -3). ⇒ necekat, hned abort (jako timeout) ⇒ START vcas ⇒ dalsi snimek cely. */
    if (r < LM->ch4_early) {
        uint32_t fl = 3u;
        sw_to++; sw_early++; rs_tear++;   /* FX251 */
        AbortEDmac(4);
        uint32_t ta = (uint32_t)get_us_clock();
        while ((MEM(0xC0F04400u) & 1u) && ((uint32_t)get_us_clock() - ta) < 200u) { }
        sw_ab++;
        if (MEM(0xC0F04400u) & 1u) { sw_abf++; fl |= 16u; }
        if (sk_fn && RECORDING && SK_MODE() && SK_OK()) { sk_fn(1); sk_n++; sk_prev = 1; rs_sk++; }   /* jako timeout: zahodit jen na startu klipu */
        DIAG_STOP(fl, r, 0);
        in_win = 1; DIAG_WIN();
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
        sw_to++; fl |= 2u; rs_tear++;   /* FX251 */
        /* MOD51 (MOD50 zmereno): po timeoutu ~45 r. RAW uz NETECE, ch4 by zustal bezet ⇒ mlv_lite ho prearmuje zivy ⇒
         * roztrzeny buffer 11–13 MB preteče slot ⇒ -3 v paru. Abort ⇒ cisty prearm; cena = spodek tohoto snimku stary. */
        AbortEDmac(4);
        uint32_t ta = (uint32_t)get_us_clock();
        while ((MEM(0xC0F04400u) & 1u) && ((uint32_t)get_us_clock() - ta) < 200u) { }
        sw_ab++;
        if (MEM(0xC0F04400u) & 1u) { sw_abf++; fl |= 16u; }
        if (sk_fn && RECORDING && SK_MODE() && SK_OK()) { sk_fn(1); sk_n++; sk_prev = 1; rs_sk++; }   /* PL65: jen start klipu */   /* MOD56: roztrzeny snimek do komprese nepustit (cele REC, ne jen 15 s logu) */
    }
    DIAG_STOP(fl, r, w);
    in_win = 1; DIAG_WIN();   /* MOD64 okno; MOD61 mereni = kit */
}
/* PLAY12 — stin ukazal, ze Canon za testu pise IN-B enable (38804/08/60=1), ale smerovani ve stinu = LV (3801C=0x21, 3881C=0,
 * 38120=0, 38018=0) ⇒ podezreni: Canon po nasem W() prepise smerovani zpet. Bilalova metoda: SYNCHRONNI substituce ve vsech cestach
 * zapisu (engio _EngDrvOut i pair-list engio_write) + zaznam kazdeho Canon zapisu C0F38xxx za testu (adresa, puvodni, nova, cesta). */
static volatile uint32_t e3_route;   /* definice nize (PLAY3e) */
static volatile uint32_t e2_arm, e3_left, d4_n;
#define E12_N 1200
static uint32_t *e12_a, *e12_v, *e12_nv; static uint8_t *e12_src, *e12_fr;   /* MEM1: pool (driv .bss 16,8 kB) */ static volatile uint32_t e12_n = 0, e12_sub = 0;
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
    uint32_t i = e12_n; if (i >= E12_N || !e12_a) return; e12_n = i + 1;   /* UK8 C1: zaznam jen s poolem kitu */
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
    lm_sync();   /* 25x: rezim 1x3 (24p / 25x) pro STOP list a substituce listu */
    sw_stop_wait((uint32_t *)regs[0]);   /* MOD39 */
    if (rb_on && RECORDING) rb_pkn((const uint32_t *)regs[0]);   /* RB1 pk */
    hd_start_note((uint32_t *)regs[0]);  /* MOD41 */
    if (!RECORDING) {   /* PL64: prehravac/diag jen mimo REC */
    if (dec_sup == 3u) { static uint32_t empty3[2] = { 0xFFFFFFFFu, 0 }; regs[0] = (uint32_t)empty3; dec_sup_n++; }   /* SER12 L10a: VSECHNY listy prazdne */
    else if (dec_sup) {   /* SER7: za dekodu v LV podvrhnout STOP/START list kopii BEZ dvojice C0F08090 (PACK32), ROM list nejde prepsat */
        uint32_t a = regs[0] & 0x0FFFFFFFu;
        static uint32_t empty[2] = { 0xFFFFFFFFu, 0 };
        if (a == (0xFF95C360u & 0x0FFFFFFFu)) { if (regs[0] >= 0xF0000000u) dec_sup_rom++; regs[0] = (uint32_t)(dec_sup == 2u ? empty : dec_sup_stop); dec_sup_n++; }
        else if (a == (0xFF95C2F8u & 0x0FFFFFFFu)) { regs[0] = (uint32_t)(dec_sup == 2u ? empty : dec_sup_start); dec_sup_n++; }
        else if (dec_x5 && dec_sup == 1u) {   /* PLAY1: x5 — STOP x5 0xFF95FD6C = bitove obsah x1 0xFF95C360 [K ROM] ⇒ tataz kopie; jiny list s C0F08090 (START x5 = RAM 0x32A30.. [K FF494248]) ⇒ kopie bez PACK32 */
            if (a == (0xFF95FD6Cu & 0x0FFFFFFFu)) { regs[0] = (uint32_t)dec_sup_stop; dec_sup_n++; dec_x5n[0]++; }
            else if (regs[0] >= 0x1000u && !(regs[0] & 3u)) {
                static uint32_t dl[132]; const uint32_t *b = (const uint32_t *)regs[0]; uint32_t q = 0, hit = 0;
                for (; q < 64u && b[2u * q] != 0xFFFFFFFFu; q++) if (b[2u * q] == 0xC0F08090u) hit = 1u;
                if (hit && q < 64u) { uint32_t m = 0; dec_x5n[2]++;
                    for (uint32_t k = 0; k < q; k++) if (b[2u * k] != 0xC0F08090u) { dl[m++] = b[2u * k]; dl[m++] = b[2u * k + 1u]; }
                    dl[m] = 0xFFFFFFFFu; dl[m + 1u] = 0; regs[0] = (uint32_t)dl; dec_sup_n++; dec_x5n[1]++; }
            }
        }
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


/* R021/R023 (cteni DebugMsg trampoliny jadra pres pevnou adresu literalu 0x86004) ODSTRANENO 27.10. (KIB): adresa platila jen v jadre
 * 2024Mar27 — ve vlastnim jadre MEM(0x86004) = instrukce ⇒ cteni z neplatne adresy v initu ⇒ module_task stal, ERR70 hJpegMemSuite
 * (FX362 [M]; stejne CORE_BARS2/3 3.10.). Promenne se nikde necetly. Pravidlo: zadne pevne adresy do jadra ML ([[feedback-moduly-bez-pevnych-adres-jadra]]). */

/* R027 — UZSI FILTR + OKNO KOLEM PRECHODU.
 * Prvni beh: `videno=367481`, filtrem proslo `15466`, kruh 192 ⇒ ulozeno jen
 * poslednich **84 ms** z 30 s behu. Prechod do 1x3 (~2800 ms) byl davno pryc.
 * Zahlcuji zpravy opakovane KAZDY SNIMEK:
 *     [WBITG] · [FST] · [AEITG] (0xFF499xxx) · Rec_HD_* (0xFF497xxx)
 * ⇒ filtr jen na `LVx1_*` rodinu (0xFF491000..0xFF492200) + SSDEV + asserty,
 *   kruh 1024, a hlavne: sber se ARMUJE az pri prepnuti do 1x3 a ZASTAVI se,
 *   kdyz je kruh plny ⇒ dostaneme presne to okno, ktere nas zajima. */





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
/* B1440: VYP — B1439 dokazal, ze je inertni. U13: hradlo bin_run (0) se nikde necetlo ⇒ odstraneno. */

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
static volatile int      prod_task_stop = 0;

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
#define TE2_LCD_I 1u   /* H0: radek te2 LCD x1 = (mi1 1, mi2 4) [M FX17 100/100]; ostatni j = HDMI / AV vystupy (viz ctl_apply) */
#define TE2_LCD_J 4u
#define TE2_ZOOM_LCD_J 0u   /* HP1 (04.11.): LCD v lupe cte (5,0) x5 / (6,0) x10 [M log „mi 5/0“ 11×, „mi 6/0“; R VramType 0 ⇒ mi2 0 v zoomu];
                             * (5,1) HDMI info, (5,2)/(5,3) 480p / AV — X5T1 je drive prepisoval taky (klic 1152/768, „te2 radku 4“ [M 339×]) */
#define TE2R_VIN  (lm_te2->dev_v)   /* B1498, bylo 2340; 25x: vyska developu rezimu, pro ktery se te2 pise (cil volby) */          /* B1435: +0x08 vstup resizeru, bylo 1274 */
static volatile uint32_t te2r_row=0;
/* ══ R1 (25.10.2026) — PRACOVNI KOPIE te2 PRO EEKO V NECACHOVANE PAMETI ══════════════════════════════════════════════════════════════
 * Pricina zaseku LCD 1x3 → 3x3 (LAD-OFF) i 3x3/prehravac → 1x3 (FX8 LAD), 24.10. E+M+K (memory research_2026_10_24_te2_cache/ZPRAVA.md):
 * EEKO cte te2 pres WB D-cache (MPU region 2 = 0x01E00000–0x01EFFFFF), za behu ji nikdo neinvaliduje ⇒ cmd2 vezme stary 32B radek
 * (nativ po 1x3: 112C8 001C0911 = FIRE zlomky; 1x3 po prehravaci: 112C8 550304 = nativni). R1 (R1_PLAN.md): kopie cele tabulky
 * (i < 7, j < 5 = 0x1FB8 B) v DRAM ARM — pro EEKO MPU region 0 = Normal NECACHE (Canon tak predava EEKO buffery, map[14]) — a 7 literalu
 * 0x01E4C52C v eeko_main (jen ty cte tabulku: 28 LDR v EekoYuvToVramPathCore) prepsat na FYZICKOU adresu kopie ⇒ zapis ARM vidi EEKO hned.
 * DEAD END 29 neplati (pravidlo 9): literal se cte LDR [pc] = datovy cyklus pres D-cache, ne I-cache; dokud EEKO drzi starou linku poolu,
 * cte original ⇒ te2 se VZDY pise do OBOU (te2_w) a tabulky jsou obsahove shodne (prechod neskodny, navrat kdykoli). Pravidlo 8: hodnoty
 * stejne jako dnes, meni se jen misto vstupni tabulky. eeko_main se kopiruje jen pri bootu (FF21C0B4) ⇒ pooly preziji prehravac / menu,
 * kazdy WakeUp EEKO invaliduje cache ⇒ od nej 100 %. Po vypinaci NIC (zadna uloha / hak / casovac; r1_tick v rl_task, ten po vypinaci spi).
 * [M] FX345 (25.10.): presmerovano v initu (t ~1,4 s, kopie 0x00C8xxxx), T2 cast 1x3 -> 3x3 LAD-OFF 0/6 (driv 6/12), T2 All LAD 0 / LAD-OFF 0 (driv ~2/beh),
 * podpis LCD bez smisene sady, 23 klipu ciste ⇒ R1 trvale (paka r1_on zrusena; navrat = STABLE_9). */
#define TE2_SZ 0x1FB8u   /* 6·0x488 + 4·0xE8 + 0xE8 */
static const uint32_t r1_pool[7] = { 0x41E17540u, 0x41E17980u, 0x41E17D94u, 0x41E181D8u, 0x41E185F0u, 0x41E18A70u, 0x41E18D58u };   /* necache alias ARM */
static uint32_t r1_buf[(TE2_SZ + 31u) / 4u + 8u];   /* .bss; zarovnana kopie i se vsemi svymi 32B linkami lezi uvnitr pole */
static volatile uint32_t r1_copy = 0;   /* FYZICKA adresa kopie; != 0 ⇒ dvoji zapis */
/* MEM1 (03.11.2026, memory project_ERR70_start_FX483_blob_modulu_shoot_malloc_2026_11_03): kod+data+bss VSECH modulu = JEDEN souvisly blok
 * (jadro module.c, CONFIG_TCC_UNLOAD: malloc(size)). Kdyz AllocateMemory nema souvisly blok ≥ blob, mem.c ho da do shoot_malloc ⇒ Canon LV
 * nedostane hJpegMemSuite ⇒ ERR70 hned po startu (FX483 [M] 2/2: R1 kopie 0x1614AB20, driv 282× 0x00C8xxxx). Proto velke diagnosticke buffery
 * NE v .bss, ale v jednom poolu z AllocateMemory pri initu (samostatny blok, nemusi navazovat na kod) — mem1_alloc u cam_dump_init. */
#define MEM1_LOW 0x01E00000u   /* fyzicka adresa pod regiony EEKO = halda / AllocateMemory; vys = pamet obrazu Canonu (shoot / SRM) */
static uint32_t mem1_pool = 0, mem1_sz = 0, mem1_free0 = 0, mem1_max0 = 0;
static int mem1_low(uint32_t a) { return (a & ~0x40000000u) < MEM1_LOW; }
static volatile uint32_t r1_red = 0, r1_bad = 0, r1_pre = 0, r1_rb = 0, r1_diff = 0, r1_pass = 0, r1_t = 0, r1_n = 0, r1_lost = 0, r1_try = 0, r1_logq = 0;
static inline void te2_w(uint32_t a, uint32_t v)   /* a = necache alias v originalu (0x41E4C52C + o); mimo tabulku jen original */
{
    MEM(a) = v;
    const uint32_t o = (a & ~0x40000000u) - TE2R_BASE, c = r1_copy;
    if (c && o < TE2_SZ) MEM((c | 0x40000000u) + o) = v;
}
static void r1_set(uint32_t now)   /* init modulu (pred ulohami lvfix) a rl_task 5×/s; zadne cekani */
{
    if (r1_bad || lvfix_blocked || r1_red) return;
    r1_try++;
    uint32_t n = 0;
    for (int k = 0; k < 7; k++) if (MEM(r1_pool[k]) == TE2R_BASE) n++;
    r1_pre = n;
    if (n != 7u) return;   /* obraz EEKO jeste neni nahrany (nebo cizi stav) ⇒ znovu priste */
    if (!r1_copy) {
        const uint32_t a = (((uint32_t)r1_buf & ~0x40000000u) + 31u) & ~31u;
        /* fyzicka adresa: nad TCM EEKO (ATCM od 0), v DRAM (512 MB), mimo regiony 2–4 EEKO (0x01E00000–0x01F3FFFF) */
        if (a < 0x00100000u || a + TE2_SZ > 0x20000000u || (a < 0x01F40000u && a + TE2_SZ > 0x01E00000u)) { r1_bad = 1; r1_logq = 1; return; }
        sync_caches();   /* nuly .bss od loaderu (cachovane) zapsat ted ⇒ zadny pozdejsi write-back pres necache zapisy */
        r1_copy = a;     /* OD TED dvoji zapis: zapis jineho tasku behem kopirovani skonci v obou (read-back nize to overi) */
    }
    volatile uint32_t *src = (volatile uint32_t *)(TE2R_BASE | 0x40000000u), *dst = (volatile uint32_t *)(r1_copy | 0x40000000u);
    uint32_t d = 1;
    for (r1_pass = 0; d && r1_pass < 3u; r1_pass++) {
        for (uint32_t i = 0; i < TE2_SZ / 4u; i++) if (dst[i] != src[i]) dst[i] = src[i];
        d = 0; for (uint32_t i = 0; i < TE2_SZ / 4u; i++) if (dst[i] != src[i]) d++;
    }
    r1_diff = d;
    if (d) return;   /* kopie se nesrovnala (souběh zapisu) ⇒ znovu priste */
    for (int k = 0; k < 7; k++) MEM(r1_pool[k]) = r1_copy;
    n = 0; for (int k = 0; k < 7; k++) if (MEM(r1_pool[k]) == r1_copy) n++;
    r1_rb = n;
    if (n != 7u) { for (int k = 0; k < 7; k++) MEM(r1_pool[k]) = TE2R_BASE; r1_bad = 2; r1_logq = 1; return; }
    r1_red = 1; r1_t = now ? now : 1u; r1_n++; r1_logq = 1;
}
static void r1_tick(uint32_t now, int sec)   /* rl_task (wd_step 5×/s) */
{
    if (sec && r1_red && MEM(r1_pool[5]) != r1_copy) { r1_red = 0; r1_lost++; r1_logq = 1; }   /* pool zpet (nove nahrani obrazu EEKO?) ⇒ znovu */
    r1_set(now);
    if (!r1_logq || !fio_ok()) return;
    r1_logq = 0;
    FILE *f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT"); if (!f) return;
    const uint32_t an = MEM(0x41F2004Cu + 0x24u);
    char nm[24] = "-"; if (an >= 0x01E00000u && an < 0x01F3FFE8u) { for (int i = 0; i < 23; i++) { nm[i] = *(volatile char *)((an + (uint32_t)i) | 0x40000000u); if (!nm[i]) break; } nm[23] = 0; }
    char b[320]; int n = snprintf(b, sizeof(b), "t=%d R1 te2 kopie: bad %d red %d (#%d, t %d) kopie %x pooly pred %d/7 rb %d/7 diff %d pruchodu %d | ztraceno %d pokusu %d | pool 18A70 %x | EEKO assert ř. %d %s\n",
                          (int)now, (int)r1_bad, (int)r1_red, (int)r1_n, (int)r1_t, (unsigned)r1_copy, (int)r1_pre, (int)r1_rb, (int)r1_diff, (int)r1_pass,
                          (int)r1_lost, (int)r1_try, (unsigned)MEM(r1_pool[5]), (int)MEM(0x41F2004Cu + 0x20u), nm);
    if (n > (int)sizeof(b) - 1) { n = (int)sizeof(b) - 1; b[n - 1] = '\n'; }
    FIO_WriteFile(f, b, n); FIO_CloseFile(f);
}
/* B1434 — B1433 zmenil pomer az v t≈54 s (po prujezdu x5), ale vsechny dumpy
 * byly z t=2..10 s ⇒ obrazek ukazoval stav PRED zmenou a nedal se vylozit.
 * Ted se dump prezbroji az v okamziku, kdy uz je `C0F1154C` NASE hodnota.
 * ⇒ [[project_B1433_PRVNI_ZMENA_RESIZERU_2026_09_19]] */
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
/* U13: hradlo p84w_run (P84W_RUN_INIT 1) se nikde necetlo ⇒ odstraneno. B1450: ZAP, hradlo = e24_s_sub (ne te2r_run). Bylo B1438: VYP. B1437 ho mel a po par sekundach zamrzl;
                           * `08184=2401` sice DOSEDLO (read-back 1317->2401), ale
                           * develop stejne vyrobil jen 1274 radku a pod nimi byl
                           * bily sum ⇒ zed neni v ingest okne a zapis jen skodi.
                           * ⇒ [[project_B1437_08184_DOSEDLO_ale_zed_1274_je_v_developu_2026_09_19]] */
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
/* U13: selektor p9r_sel (0 = VYP · 1 = +64 · 2 = +256 · 3 = +1066) se nikde necetl ⇒ odstranen. */

/* U13: hradlo f42_run (1; 0 = sken vypnuty) se nikde necetlo ⇒ odstraneno. */

/* prvni (A) a posledni (B) vzorek kazdeho rezimu — rozdil rekne, jestli
 * hodnota DRZI, nebo se za behu meni (to sam jeden vzorek nepozna) */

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

static uint32_t vbr_to[3] = { 0, 0, 0 };
static volatile uint32_t vbr_ok = 0, vbr_try = 0, vbr_via = 0;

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
/* B1396 — citace SKUTECNYCH engio_write() sady (deklarace nahore, pouziti v logu) */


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
static const uint32_t ssd_run = SSD_RUN_INIT;
/* U13: hradlo bnc_run (BOUNCE_RUN_INIT 0) se nikde necetlo ⇒ odstraneno. */

#define SSD_N 6
#define SSD_F 16
static const uint16_t ssd_off[SSD_F] = {
    0x000,0x004,0x028,0x13C,0x144,0x150,0x15C,0x164,
    0x168,0x16C,0x170,0x184,0x188,0x194,0x19C,0x1DC };
static volatile uint32_t ssd_hits=0, ssd_ns=0, ssd_sub=0, ssd_bad=0, ssd_last=0;
/* B1423c — `hits = 0` musi byt VYLOZITELNE: bez casu zapisu sondy je nulovy citac
 * jen snimek, ne mereni ⇒ [[feedback_payload_padleho_behu_je_zastaraly_snimek]] */
static volatile uint32_t ssd_pre=0, ssd_post=0, ssd_t_sub=0;
static volatile uint32_t ssd_l55=0, ssd_l54=0;   /* B1428 */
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


/* bajt na libovolne adrese (MEM je 32b, little-endian — stejne jako 006_ROW) */
static inline uint32_t capd_byte(uint32_t a)
{
    return ((uint32_t)MEM(a & ~3u) >> ((a & 3u) * 8u)) & 0xFFu;
}

/* Vybere fazi vzorkovani z jednoho radku. Skore = var/(diff+1)^2, tedy
 * (sd/(diff+1))^2 — maximum ma prubeh, ktery ma KONTRAST a je zaroven HLADKY.
 * Sum ma vysoke oboji, plocha sed nizke oboji; obraz ma vysoky prvni a nizky druhy. */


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
static int pya_gr_ret, pya_aw_ret;
static volatile uint32_t pya_gr_n, pya_aw_n, pya_skip, pya_pool_last;



/* B1522 — DESQUEEZE NA DISPLEJI. LCD vetev da 464 r. (16/39) vystredene v 720x480 (r. 8..471);
 * spravny pomer 1x3 = 5712:2266 = 2,52:1 ⇒ na 714 px sirky 283 r. Filtr: dst r. [top,top+OUT) = src
 * r. 8 + (y-top)*464/OUT, zbytek cerny (U=Y=V=0, chroma int8). Za Canonem/EEKO ⇒ nemuze zamrznout cestu. */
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
#define HW_OUT (lcd_out ? lcd_out : lm_hw_out(lm_te2))   /* 25x: vystup LCD podle te2 (= rezim dalsiho / bezici initu) */
/* FX7c: sirka LCD vystupu pro okno histogramu. EEKO ceka na IRQ histogramu (bit 0x80 masky 0x01E80548); okno z ICU (ctx+0xA0) mimo
 * vystup ⇒ IRQ neprijde ⇒ LCD stoji (reference_EEKO_YuvToVram_maska_cekajicich_bitu). T2a: vystup 510 px, okno 720 ⇒ stall. */
#define HW_W 720u
static volatile uint32_t hw_ctx, hw_orig[4], hw_have, hw_set, hw_rest, hw_bad, hw_now[4], hw_hdmi = 0;
/* HV2 (05.11., FX485–488 [M]: H2 na HDMI jede 1–2 s, pak ch0 + ch5 stoji na KONCI snimku — chybi jen bit 0x80 histogramu (maska 0x01E80548 0x99) [K+E R4]):
 * na HDMI je histogram na PLATNE ([R] FF3444CC [9e] = HDMI ? 2 : 1) a Canon mu pri kazdem initu (ssdevInit, vzorec FF342158 h·27/32 vystredene)
 * dava okno 0,84,1620,911 (y1 994) [M log 13X „hist“ 6×] > platno H2 637 r. ⇒ B1525 na HDMI. Oprava jako B1526: nase okno i na HDMI s H2 —
 * (0,0,720,out−1) lezi v TFT vystupu i ve vsech platnech H2 1080/INFO (>= 1320×489); radky 480p (1,2)/(1,3) (platno >= 440×237) ⇒ (0,0,440,236).
 * Okno HDMI se NIKDY neuklada jako puvodni (navrat jen LCD okna) — HDMI okno na LCD = B1525. Pri navratu na HDMI ho Canon prepise sam (ssdevInit). */
static uint32_t lcd_h_run(void);   /* 25c: vyska LCD bezici sady (LM) v geometrii te2 (0 = desqueeze) — definice u te2_geom */
static void hist_win_tick(int want)
{
    if (!lvfix_on) want = 0;   /* LVFIX3 */
    uint32_t c = MEM(0x2D30Cu);
    if (c < 0x1000u || c > 0x20000000u) { hw_bad++; return; }
    hw_ctx = c;
    volatile uint32_t *w = (volatile uint32_t *)(c + 0xA0u);
    uint32_t ho = HW_OUT; { const uint32_t hl = lcd_h_run(), ha = hl ? hl : lm_hw_out(LM); if (ha < ho) ho = ha; }   /* 25x: okno uvnitr vystupu obou rezimu (te2 uz pro cil, bezi jeste stary); 25c: i 2.46 s orezem */
    uint32_t nw[4] = { 0u, 0u, HW_W, ho - 1u };
    const int hd = lvfix_h2 && w[0] < 1920u && w[1] < 1080u && w[2] <= 1920u && w[3] <= 1080u;   /* HV2: Canon okno platna HDMI */
    if (lvfix_h2) {   /* HV2: aktivni radek 480p ⇒ mensi okno */
        const uint32_t mj = *(volatile uint32_t *)((0x01E8053Cu + 0x14u) | 0x40000000u);
        if (mj == 2u || mj == 3u) { nw[2] = 440u; nw[3] = 236u; }
        if (nw[2] > 720u) nw[2] = 720u;
    }
    int ours = (w[0] == nw[0] && w[1] == nw[1] && w[2] == nw[2] && w[3] == nw[3]);
    if (want) {
        if (!ours) {
            const int lcdw = (w[2] == 0x2D0u && w[3] <= 480u);   /* Canon okno LCD */
            if (!hw_have && !lcdw && !hd) { hw_bad++; }
            else {
                if (!hw_have && lcdw) { for (int i = 0; i < 4; i++) hw_orig[i] = w[i]; hw_have = 1; }   /* FX7c: puvodni jen LCD okno, 1× (HV2: HDMI nikdy) */
                if (hd && !lcdw) hw_hdmi++;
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
    if (hz_ok()) lvfix_hz[(cnt == &pya_aw_n ? HZ_AW : HZ_GR) + (sel <= 16u ? sel : 16u)]++;   /* HZ1: ktery producent za SSLT stoji */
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
    if (cnt == &pya_gr_n && !lvfix_on && sel == 0xDu && regs[0] && regs[1] && x5_o4(x5_wm) && lv_dispsize == 5) {   /* FX260 recon (jen cteni) */
        const uint32_t on = (a1a_st == A1A_ON) ? 1u : 0u, pp = (MEM(0xC0F04A08u) & 0x1FFFFFFFu) | 0x40000000u;
        const uint32_t ba = DEVA_BASE_X5 + 0x2000u, bb = DEVB_BASE_X5 + 0x2000u, d = (pp >= ba && pp < ba + 0x1000000u) ? pp - ba : (pp >= bb && pp < bb + 0x1000000u) ? pp - bb : 0u;
        if (d > lgr_dmax[on]) lgr_dmax[on] = d;
        if (!on) { lgr_n++; if (lgr_n == 10u) ecs_scan(); lgr_a = *(volatile uint32_t *)regs[0]; lgr_sz = *(volatile uint32_t *)regs[1]; if (lgr_sz > lgr_szmax) lgr_szmax = lgr_sz; lgr_pool = *(volatile uint32_t *)(regs[2] + (regs[12] << 2) + 0xCu); }
    }
    if (cnt == &pya_gr_n && !lvfix_on && sel == 0xDu && a1t_blank && a1t_blk_ok && lv_dispsize == 5 && regs[0] && regs[1] && !RECORDING && !r0_hold   /* FX225: za PREPARING/REC nikdy cerno (zivy obraz) */
        && ((xe && x5_full(xe->w) && !a1t_full_ok && (int32_t)(a1t_blk_until - (uint32_t)get_ms_clock()) > 0) || a1t_zb)) {   /* FX179: + prechod do 5× (i nativni sada) */   /* FX175: zive faze 3.3K 16:9 ⇒ LCD cte cerny snimek (klik a nacist) */
        uint32_t pool = *(volatile uint32_t *)(regs[2] + (regs[12] << 2) + 0xCu);
        if (pool == 0x4AE00000u || pool == 0x50000000u) {
            *(volatile uint32_t *)regs[0] = a1t_blk_kind ? (DEVA_BASE_X5 + 0x2000u) : A1T_BLK; *(volatile uint32_t *)regs[1] = a1t_blk_kind ? 0x488000u : A1T_BLK_SZ;   /* FX191 */
            regs[0] = (uint32_t)&pya_dummy[0]; regs[1] = (uint32_t)&pya_dummy[1];
            if (hz_ok()) {   /* HZ1 K1: je LCD v okamziku presmerovani uz x5? (radek EEKO necache, jako x5hb_job; jen RAM) */
                static uint32_t hz_x1 = 0;
                const uint32_t e0 = *(volatile uint32_t *)((0x01E8053Cu + 0x10u) | 0x40000000u), e1 = *(volatile uint32_t *)((0x01E8053Cu + 0x14u) | 0x40000000u);
                if (e0 == 5u && e1 == 0u) { lvfix_hz[HZ_BLK5]++; hz_x1 = 0; }
                else { lvfix_hz[HZ_BLK1]++; if (!hz_x1) { hz_x1 = 1; hz_ev(HZE_BLK1, ((e0 & 0xFFu) << 8) | (e1 & 0xFFu)); } }
            }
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
                if (xe->at == 2u && t == 0u && o4_ck && x5cp_alive && !fx_pwr_ev && (!RECORDING || r5_keep)) { o4_epo = po; o4_etaw = a1t_taw; o4_etry = 0; o4_erun = 0; o4_ep0 = (MEM(0xC0F04A08u) & 0x1FFFFFFFu) | 0x40000000u; o4_estf = 0; hpk_arm(1000, o4_etick, 1, 0); }   /* FX253 */   /* FX188 B */
            }
            if (cnt == &pya_gr_n && xe->at && x5_cur_t <= 1u) {   /* FX173 pasivne: LCD (GetRead sel 0xD) cte buffer — bezi prave kopie DO nej? (H_COPYLATE) */
                uint32_t b = ((pool == 0x50000000u) ? DEVB_BASE_X5 : DEVA_BASE_X5) + 0x2000u, d = (uint32_t)get_us_clock() - a1t_taw;
                a1t_gr++;
                if (x5cp_busy && x5cp_dst == b) a1t_race++;
                if (xe->at == 2u) {   /* FX188: LCD bere buffer b — je v nem cerstva kopie R? */
                    if (x5cp_busy && o4_cpbuf == b) { o4_race++; if (o4_cbr_buf == b) o4_race_l++; else { o4_race_t++; if (cpx_menu) o4_race_tm++; } }   /* FX252: pravy zavod / pozdni probuzeni; FX256: + v menu */
                    else if (o4_cpend_buf == b) { uint32_t m = (uint32_t)get_us_clock() - o4_cpend_t; if (m < o4_mgmin) o4_mgmin = m; if (m > o4_mgmax) o4_mgmax = m; }
                    else { o4_nocp++; if (o4_cpbuf == b) o4_nocp_k++; else o4_nocp_s++; }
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
    const uint32_t *t = (pool == 0x4AE00000u) ? pya_A : (pool == 0x50000000u) ? pya_B : 0;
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
static void e6_sslt_stop(void)   /* engio: C0F42000=0x80000000 (SSLT stop, kazdy snimek) */
{
    if (e2_arm == 1u && !e6_first) { e7_block(1); e6_rewind(); e6_first = 1; return; }                  /* start testu: cisty zacatek */
    if (e6_first && (e3_left || e2_state) && ((MEM(0xC0F26300u) | MEM(0xC0F26400u)) & 1u)) { if (x5_o4(x5_wm)) o4_rwnote(); { r5t_t *e = r5_trc(); if (e && RECORDING) e->fl |= 128u; } e6_rewind(); }   /* behem testu: nedobehly ⇒ previnout */   /* FX190 */
}
static volatile uint32_t e9_cw = 0, e9_last = 0;   /* PLAY9 */
static void e2_hookA(void);
static void e6_sslt_stop(void);
static volatile uint32_t e2_state;
static void engio_hook_b(uint32_t *regs, uint32_t *stack, uint32_t pc)
{
    lm_sync();   /* 25x */
    if (regs[0] == 0xC0F380F0u && regs[1] == 0u) CZ9_EV(la);   /* CZ9 */
    else if (regs[0] == 0xC0F42000u) { if (regs[1] == 1u) CZ9_EV(st); else if (regs[1] == 0x80000000u) CZ9_EV(ss); }
    if (!PL_HW_ON) return;   /* LVFIX3 prepinac; PL87: prehravac v nativu jen radky prehravace nize */
    /* PLAY2d: E2 spoustec = SSLT_DRV_Start ff344f84 → ff507ad4: prvni _EngDrvOut C0F42000=1 (start SSLT, kazdy snimek, pred tail startem
     * EDMAC 0x13/0x14). ROM hook 0xFF344FD0 (PLAY2c) mel kick 0 pri ret 0 ⇒ ROM patch tam za behu nepusobi; engio hook prokazane bezi. */
    if ((e2_arm || e3_left || e3_route) && ((regs[0] & 0xFFFFF000u) == 0xC0F38000u || (regs[0] & 0xFFFFF000u) == 0xC0F08000u || (regs[0] & 0xFFFFF000u) == 0xC0F05000u || E14_REG(regs[0]))) {
        if (A1F() && e3_done >= 4u) a1f_e12skip++;   /* FX154 F4: a1_fast od 4. snimku bez e12 (e2_hookA pri latchi prepise celou mapovanou sadu TB) */
        else { uint32_t v = regs[1], nv = e12_map(regs[0], v); if (nv != v) regs[1] = nv; e12_note(regs[0], v, nv, 1); } }   /* PLAY12 */
    if ((regs[0] == 0xC0F08214u || regs[0] == 0xC0F08DB0u) && (e2_arm || e3_left || e2_state)) { e9_cw++; e9_last = regs[0] << 12 | (regs[1] & 0xFFFu); }   /* PLAY9: prepisuje Canon? */
    if (regs[0] == 0xC0F42000u && regs[1] == 0x80000000u && (e2_arm || e3_left || e2_state)) e6_sslt_stop();   /* PLAY6 */
    if (RECORDING && r5_keep && r5_tprev && ((regs[0] == 0xC0F42000u && regs[1] == 1u) || (regs[0] == 0xC0F380F0u && regs[1] == 0u))) {   /* FX314P: konec handleru evfReadOutDone (latch C568, START) */
        r5t_t *e = r5_trc(); if (e) { const uint32_t tn = (uint32_t)get_us_clock(); const uint16_t t = r5_t10(tn, r5_tprev);
            if (regs[0] == 0xC0F42000u) { if (!e->st) { e->st = t; g1_hnote(tn, e); if (rb_on) rb_stn(tn, t); } } else if (!e->la) e->la = t; } }   /* FX317: H = ISR ch4 → START (cely klip) */
    if (regs[0] == 0xC0F380F0u && regs[1] == 0u && e2_arm == 1u) e2_hookA();   /* PLAY3e: pred latchem */
    if (regs[0] == 0xC0F42000u && regs[1] == 1u && e2_arm == 1u && !e6_first) e7_block(0);   /* PLAY7: nativ start */
    if (regs[0] == 0xC0F42000u && regs[1] == 1u) { uint32_t fr[16]; fr[4] = 0x0002D324u; e2_hook(fr, stack, pc); if (rb_tst) rb_ehn(); }
    if (!lvfix_on) return;   /* PL87: v nativu (hw_nat) zadne substituce FIRE */
    /* MOD68: za REC engio NIC nesubstituuje (MOD63/64: h3/h4/p84/x4/pset/dset pres engio = 0), ale mezi listem 40452fa8 a START
     * je ~80 _EngDrvOut do C0F37/08/38/42 ⇒ predfiltr + 3× init_gate + pset/dset hledani ≈ +130 us okna STOP→START (agent 28.09.).
     * RECORDING mlv_lite nastavi PO startovni a smaze PRED koncovou reinit LV ⇒ tam hook pracuje normalne. */
    if (RECORDING) return;
    engio_fast(regs); return;
}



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








   /* B1335: 0 = NIC se nesubstituuje. Sonda musi videt
                        * NATIVNI 1x3 a NATIVNI x5, jinak neni co porovnavat. */



  /* B1325: bez toho
                       * neslo dokazat outH=1785; V min/max chytlo 1135, H nic. */





static struct memSuite *hd_suite = 0;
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
static volatile uint32_t sed_hits = 0, sed_ch10 = 0, sed_seen = 0;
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



/* B1423 — vlastni soubor, at se to nevejde do sdileneho `b[3000]`
 * ⇒ [[feedback_log_buffer_pretekl_a_blok_zmizel]] */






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

static void hfr_sslt(uint32_t *regs);   /* HFR60 (definice u ctl_task) */
static void sslt_hook_b(uint32_t *regs, uint32_t *stack, uint32_t pc)
{
    x5_sslt(regs, stack);    /* X5T1: 3.3K sirka (lvfix_on je v 3.3K 0); X5L1v: stack kvuli P6 */
    hfr_sslt(regs);          /* HFR60: 3x3 45–59.94 (lvfix_on je ve 3x3 0) */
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



/* ══ B1406 — RECON EDMAC deskriptorů (CH19 capture-read vs CH18 0x41, kde crop) ═
 * ROM 3:1 (master mapa): CH19 čte full 2339 z capture (preview-side, recording-safe),
 * crop 2339->1317 je na Hiv okně do 0x41 intermediate — a ten kód v ROM image NENÍ
 * (relokovaný). ⇒ změřit živě: projít kanály, vypsat yb/off1b/adr, najít capture-read
 * (adr 0x_d3_, yb~2339) a 0x41 (yb~1317) + kdo ho plní. PASIVNI, jen shamem_read. */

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

extern void gui_uilock(int what);




static volatile uint32_t hiv_pending = 0;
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
#define TE2S_N 20   /* FX6: + orez +0x20..+0x2C; FX7: + H decim/frakce +0x30/+0x38/+0x3C; FX17: + topologie platna +0xD0; FX19: + inst1 H +0x10/+0x14; HV3: + okno platna +0x58..+0x64 */
static const uint32_t te2s_off[TE2S_N] = { 0x08u, 0x18u, 0x1Cu, 0x34u, 0x40u, 0x44u, 0x20u, 0x24u, 0x28u, 0x2Cu, 0x30u, 0x38u, 0x3Cu, 0xD0u, 0x10u, 0x14u, 0x58u, 0x5Cu, 0x60u, 0x64u };
static uint32_t te2s_rw[64], te2s_w[64][TE2S_N];
static volatile uint32_t te2s_n = 0, lvfix_rest = 0;
/* H2 — HDMI radky (1,0..3): pole radku jdou pres te2s (te2s_save), pomery platna +0x48..+0x54 navic tady (plne navraty h2_restore).
 * [E] /ml_5d/analysis_hdmi2/emu_hdmi2.py (cmd2 FUN_01e17834 s lcd 1 / platno 1, kalibrace nativ = ICU/ML 1620×1080 @150,0 … 656×466 @32,36):
 *   (1,0) 1620 × VIN·9/32 (2266 ⇒ 637, 2138 ⇒ 601) @150,0 · (1,1) 1320 × VIN·11/48 (519 / 489) @300,48 — topologie 0, platno z inst1 (nezavisi na orezu LCD);
 *   (1,2)/(1,3) topologie 1 = SDILENA decimace LCD vetve (FUN_01e17386/1732e konfiguruje jen prvni volajici = LCD) ⇒ klic = pole LCD; H pomer tak, aby i vstup
 *   bez orezu (1920, patch EEKO neprovedeny / FX40) dal ≤ 656 px: 24p 2.46 650×254, 16:9 453×251, 25p 2.46 625×243, 16:9 440×237; vse 0 assertu, uvnitr nativniho obdelniku. */
#define H2_NROW 4u
static const uint16_t h2_key[H2_NROW][6] = {   /* nativni klic radku (1,j): +0x48 +0x4C +0x50 +0x54 (pomery platna) +0xD8 +0xDC (rozteč, x) [K dump eeko_main.bin] */
    { 27u, 32u, 27u, 32u, 1920u, 150u }, { 11u, 16u, 11u, 16u, 1920u, 300u }, { 41u, 60u, 97u, 160u, 720u, 32u }, { 41u, 60u, 233u, 320u, 720u, 32u } };
static const uint8_t h2_t0[2][4] = { { 27u, 32u, 9u, 32u }, { 11u, 16u, 11u, 48u } };   /* (1,0)/(1,1): H nativ, V = H/3 (desqueeze ×3) */
static const uint8_t h2_t1[4][8] = {   /* (1,2)/(1,3): klic +0x30 +0x34 +0x40 +0x44 (LCD) → H n/d, V n/d */
    { 1u, 1u, 16u,  64u, 41u, 60u,  9u,  40u },   /* 24p 2.46/2.39/2.35, 25p 2.39/2.35, FX40 navrat */
    { 0u, 0u,  3u,  17u,  2u,  6u,  2u,  18u },   /* 24p 16:9 Fit; HV3: 2/6 · 2/18 misto 1/3 · 1/9 (citatel 1 ⇒ normalizace LESRSZ +8 = 0 [E R6 §B]) */
    { 1u, 1u, 60u, 229u, 41u, 60u, 41u, 180u },   /* 25p 2.46 (25c) */
    { 0u, 0u,  2u,  11u,  2u,  6u,  2u,  18u } }; /* 25p 16:9 Fit; HV3: 2/6 · 2/18 */
static uint32_t h2_rw[H2_NROW], h2_sv[H2_NROW][4], h2_pre[H2_NROW], h2_post[H2_NROW];
/* HV1 (04.11.2026, user: HDMI Same as LCD do v1.0; FX485 [M]: platno H2 nahore y 0, pod nim stary obsah) — VYSTREDENI platna radku HDMI 1080 (1,0)/(1,1)
 * polem umisteni y +0xE0. EEKO ho cte KAZDY snimek (FUN_01e1827e, adresa = buf + 2·(rozteč·y + x)) ⇒ PEVNE y z nejvetsiho platna H2 (VIN 2266:
 * (1,0) 637 r. ⇒ y 220, (1,1) 519 r. v 48..928 ⇒ y 228): y + h <= 857 / 747 pro kazdou vysku platna H2 (i 25p, i pri castecnem navratu VIN).
 * [K+E R3_EMU_H2_CENTER]: +0xE0 cte JEN per-snimkovy start (adresa C0F04008), vysku platna EEKO bere z POSLEDNIHO cmd2 (cmd2 +0xE0 necte, bez assertu)
 * ⇒ nativni 1620×1080 na y 220 = +848 340 B do dalsiho bufferu. INVARIANT: y != nativ jen kdyz posledni cmd2 aktivniho radku uz byl s pomery H2.
 * Proto y NE v h2_canvas, ale h2y_tick: radek prave neaktivni (jiny radek / pauza / LV stoji ⇒ jeho dalsi aktivace = cmd2 s pomery H2), nebo od zapisu
 * pomeru videt reinit cesty. Navrat (h2_restore) NEJDRIV y. Nezachyceny reinit = obraz zustane nahore (bezpecny smer). Radky 480p (1,2)/(1,3) beze zmeny. */
static const uint16_t h2_yn[H2_NROW] = { 0u, 48u, 24u, 36u };   /* nativni +0xE0 radku (1,0..3) [K dump eeko_main.bin, E emu_hdmi2 kalibrace] */
static const uint16_t h2_yc[2] = { 220u, 228u };                 /* HV1: vystredene y (1,0)/(1,1) */
static volatile uint32_t h2y_set = 0, h2y_wait = 0;   /* HV1/HV3: zapsane cilove umisteni / cekani na branu */
/* ═══ HV3 (05.11. noc, user: HDMI „Same as LCD“ 1:1 jako LCD; memory research_2026_11_05_h2_zamrz/R6_HDMI_OREZ_169.md §C/§D [E 0 assertu 18/18, kalibrace FX489 M]) ═══
 * Sada platna HDMI podle OREZU LCD radku (klic +0x20 x0 / +0x24 y0 / +0x28 w / +0x2C h / +0x08 VIN — zapsal te2_geom):
 *   24p 2.46: topologie 0, H 1/1 (bypass) V 2/6 ⇒ 1920×755 @0,162 (FX489: 1620×637 @150,220).
 *   orezy (16:9, 2.39/2.35, 2.20, 2:1, UHD, 25p 2.46/16:9): topologie 3 = inst1 → OKNO +0x58..+0x64 (= orez LCD ×120/119, x0/w sude) → inst2 →
 *     platno = jen zaznamenane sloupce jako na LCD; H vzdy <= 1 (zvetseni H v inst2 nejde [K+E]) ⇒ sirka platna = sirka okna (ostre, 1:1 pixel develop).
 *   Topologie 3 jen s RAW video ON (okno sdili NV12/H.264 OUT2 +0x60/+0x64 [K]); jinak / neznamy orez ⇒ sada FX489 (topologie 0, cely 2.46 snimek).
 * UMISTENI (jedine pametove nebezpeci [E R6 §D]): kazdy snimek x + W_cmd2 <= 1920, y + H_cmd2 <= 1080 (velikost EDMAC0 z POSLEDNIHO cmd2).
 *   1. pri zapisu novych pomeru HNED x ← min(x, 1920 − W), y ← min(y, 1080 − H) (plati pro starou i novou velikost);
 *   2. cilove (x, y) az kdyz shamem C0F04010 == brana sady ((H−1)<<16 | 2W; [M] 13X loguje „04010 27c0ca8“ = FX489);
 *   3. navrat: y nativ hned, x ← min(x, 300) hned (nativ 1620 @x<=300 se vejde), x 150 (1,0) az po nativni brane 04370CA8. */
typedef struct { uint16_t kx0, ky0, kw, kh, kvin; uint8_t d0; uint16_t wx, wy, ww, wh; uint8_t hn, hd, vn, vd; uint16_t W, H, x, y; uint32_t gate; } h3s_t;
#define H3_N 8
static const h3s_t h3_t[H3_N][2] = {   /* [rezim][radek (1,0) / (1,1) INFO] — R6 §C */
    { {   0u,  0u, 1904u, 2266u, 2266u, 0u,   0u, 100u, 1920u, 1080u,   1u,   1u,  2u,   6u, 1920u, 755u,   0u, 162u, 0x02F20F00u },   /* 24p 2.46 */
      {   0u,  0u, 1904u, 2266u, 2266u, 0u,   0u, 100u, 1920u, 1080u,  11u,  16u, 11u,  48u, 1320u, 519u, 300u, 228u, 0x02060A50u } },
    { { 278u,  0u, 1360u, 2266u, 2266u, 3u, 280u,   0u, 1372u, 2266u,   1u,   1u, 39u, 116u, 1372u, 761u, 274u, 159u, 0x02F80AB8u },   /* 24p 16:9 */
      { 278u,  0u, 1360u, 2266u, 2266u, 3u, 280u,   0u, 1372u, 2266u,  51u,  53u, 21u,  65u, 1320u, 732u, 300u, 122u, 0x02DB0A50u } },
    { {  54u,  0u, 1808u, 2266u, 2266u, 3u,  54u,   0u, 1824u, 2266u,  33u,  34u, 15u,  46u, 1770u, 738u,  74u, 171u, 0x02E10DD4u },   /* 2.39 / 2.35 (HV9 strop 1770) */
      {  54u,  0u, 1808u, 2266u, 2266u, 3u,  54u,   0u, 1824u, 2266u,  21u,  29u,  8u,  33u, 1320u, 549u, 300u, 213u, 0x02240A50u } },
    { { 102u,  0u, 1712u, 2266u, 2266u, 3u, 102u,   0u, 1728u, 2266u,   1u,   1u, 39u, 116u, 1728u, 761u,  96u, 159u, 0x02F80D80u },   /* 2.20 */
      { 102u,  0u, 1712u, 2266u, 2266u, 3u, 102u,   0u, 1728u, 2266u,  55u,  72u,  9u,  35u, 1320u, 582u, 300u, 197u, 0x02450A50u } },
    { { 182u,  0u, 1552u, 2266u, 2266u, 3u, 184u,   0u, 1566u, 2266u,   1u,   1u, 34u, 101u, 1566u, 762u, 176u, 159u, 0x02F90C3Cu },   /* 2:1 */
      { 182u,  0u, 1552u, 2266u, 2266u, 3u, 184u,   0u, 1566u, 2266u,  43u,  51u, 15u,  53u, 1320u, 641u, 300u, 167u, 0x02800A50u } },
    { { 318u, 84u, 1280u, 2160u, 2266u, 3u, 320u,  84u, 1292u, 2160u,   1u,   1u, 31u,  92u, 1292u, 727u, 314u, 176u, 0x02D60A18u },   /* UHD */
      { 318u, 84u, 1280u, 2160u, 2266u, 3u, 320u,  84u, 1292u, 2160u,   1u,   1u, 31u,  92u, 1292u, 727u, 314u, 124u, 0x02D60A18u } },
    { {  38u,  0u, 1832u, 2138u, 2138u, 3u,  38u,   0u, 1848u, 2138u,  91u,  95u, 19u,  59u, 1770u, 688u,  74u, 196u, 0x02AF0DD4u },   /* 25p 2.46 (25c) (HV9 strop 1770) */
      {  38u,  0u, 1832u, 2138u, 2138u, 3u,  38u,   0u, 1848u, 2138u,   5u,   7u,  6u,  25u, 1320u, 513u, 300u, 231u, 0x02000A50u } },
    { { 294u,  0u, 1320u, 2138u, 2138u, 3u, 296u,   0u, 1332u, 2138u,   1u,   1u, 38u, 113u, 1332u, 718u, 294u, 181u, 0x02CD0A68u },   /* 25p 16:9 */
      { 294u,  0u, 1320u, 2138u, 2138u, 3u, 296u,   0u, 1332u, 2138u, 110u, 111u,  2u,   6u, 1320u, 712u, 300u, 132u, 0x02C70A50u } },
};
static const uint16_t h3_xn[2] = { 150u, 300u };   /* nativni x radku (1,0)/(1,1) [K dump] */
static volatile uint32_t h3_m[2] = { 0xFFu, 0xFFu }, h3_tx[2], h3_ty[2], h3_W[2], h3_H[2], h3_gate[2], h3_t3 = 0, h3_xpend = 0, h3_fb = 0, h3_noraw = 0;
static struct config_var *h3_rawv = 0;
static int h3_raw(void)   /* mlv_lite „raw.video.enabled“ (trvala volba; ne raw_lv_is_enabled — ten pri restartu LV chvili 0) */
{
    if (!h3_rawv) h3_rawv = module_get_config_var("raw.video.enabled");
    return (h3_rawv && h3_rawv->value) ? *h3_rawv->value : 0;
}
/* PH3 (05.11. noc): sada s topologii 3 (okno +0x58..+0x64 sdili NV12/H.264 OUT2) je bezpecna, dokud Canon nemuze zacit H.264 REC: RAW video ON, nebo RAW vypnul
 * prehravac a drzi klavesu REC/LV (lvfix_raw_hold). [M FX505]: prehravani s RAW VYP v LV — z 14 zapisovacich EDMAC zmizel jen ch4 (RAW), zadny novy kanal
 * ⇒ NV12 v LV bez REC nebezi; T3 s RAW ON bezi hodiny (HV3+) [M]; NV12 cte okno jen pri H.264 [K R6]. Vyber sady i pravidlo HV3 podle teto jedne funkce. */
volatile uint32_t lvfix_raw_hold = 0;   /* export (lvplay weak): 1 = RAW video vypnul prehravac a drzi klavesu REC/LV (Canon H.264 nemuze zacit) */
static uint32_t h3_hold_n = 0;   /* tiku h2_tick, kdy T3 + RAW VYP drzela jen vyjimka prehravace (log HDMI2) */
static int h3_t3_ok(void) { return h3_raw() || (lvfix_raw_hold && !RECORDING); }
static inline void h3_clamp(uint32_t rw, uint32_t W, uint32_t H)   /* HV3 §D1: umisteni hned dovnitr pro novou (i starou) velikost */
{
    const uint32_t x = MEM(rw + 0xDCu), y = MEM(rw + 0xE0u);
    if (W <= 1920u && x > 1920u - W) te2_w(rw + 0xDCu, 1920u - W);
    if (H <= 1080u && y > 1080u - H) te2_w(rw + 0xE0u, 1080u - H);
}
/* ═══ HV4 (05.11.2026, user: HDMI 16:9 a vsechny orezy 1x3 od kraje ke kraji; memory research_2026_11_05_hdmi_fit/R7_HDMI_PLNA_SIRKA.md §3/§5) ═══
 * Crop mood → HDMI preview „Fill width“ (volba 2, h4_on): radek (1,0) orezu = inst1 V ZMENSENI 640/d (prvni, radky 1904 px) + H ZVETSENI 120/d (posledni)
 * ⇒ vystup inst1 1904·120/d (2021…2856) → okno topologie 3 (x0', y0', 1920, H) → inst2 bypass 32/32 · 2/2 → platno 1920×H @0,y. Canon builder inst1
 * FUN_01e17758 pri H zvetseni stavi V→H a variantu V pocita sam [K] (inst2 FUN_01e17186 smisene neumi). [E] 11 sad: 0 assertu, LCD/TFT bit-identicke.
 * ⛔ HV6 (FX493 [M]: 2.39/2.20/2:1 Fill „prilis zoomnuty, chybi spodek“ pri spravne brane/EDMAC0; B1435 [M]: inst1 V 637/1170 nastaveno a dosedlo, vyrez skala 0,96
 * misto 0,545): ZMENSENI inst1 V V ZIVE CESTE NEPUSOBI (radky projdou nezmensene) ⇒ inst1 jen H zvetseni, V bypass 640/640, cele svisle zmenseni v inst2
 * (jako HV3 / 2.46 [M]). Platna, brany a EDMAC0 = FX492/493; cena: inst1 H zpracuje vsech VIN radku (2.39 4,58 … UHD 6,47 Mpx/sn. proti FIRE 4,35).
 * ⛔ HV7 (FX494 [M foto 2.20 + user]): [❌ HV9: mez je SIRKA PLATNA ~1792 v topologii 3, ne vystup inst1] PLATNY VYSTUP inst1 v zive HDMI ceste jen ~1908 px (pruh vpravo od HDMI x ~1794 = vystup inst1 ~1908; data jinych radku,
 * „meni se ostrost“) ⇒ okno musi koncit ve vystupu inst1 <= 1888 (rezerva) ⇒ Fill = max. sirka s pravym okrajem orezu na vystupu <= 1888 (ne 1920; plna sirka jen
 * s orezem VSTUPU — vyzkum R7b_HDMI_OREZ_VSTUPU.md). 24p 2.46 = top 0 1920×755 (bypass
 * zapsany jako 640/640 · 32/32 kvuli jednoslovnym prechodum); (1,1) INFO = sady HV3. Citatele pevne: inst1 H 120 (nativ 120/119), inst1 V 640 (nativ 640/637). */
typedef struct { uint8_t d0; uint16_t i1hd, i1vd, wx, wy, ww, wh; uint8_t hn, hd, vn, vd; uint16_t W, H, x, y; uint32_t gate; } h4s_t;
static const h4s_t h4_t[H3_N] = {   /* [rezim jako h3_t] radek (1,0) Fill width — HV7: okno konci ve vystupu inst1 <= 1888 (platnych ~1908 px [M FX494 foto 2.20]) */
    { 0u, 119u, 640u,   0u, 100u, 1920u, 1080u, 32u, 32u,  2u,   6u, 1920u,  755u,   0u, 162u, 0x02F20F00u },   /* 24p 2.46 (top 0, = HV3 geometrie) */
    { 3u, 105u, 640u, 318u,   0u, 1554u, 2266u, 32u, 32u, 19u,  50u, 1554u,  861u, 182u, 109u, 0x035C0C24u },   /* 24p 16:9: inst1 120/105, okno 318..1872 */
    { 3u, 119u, 640u,  54u,   0u, 1824u, 2266u, 33u, 34u, 15u,  46u, 1770u,  738u,  74u, 171u, 0x02E10DD4u },   /* 2.39 / 2.35 = Same as LCD (HV9: okno 54..1878, inst2 H 33/34 ⇒ 1770) */
    { 3u, 116u, 640u, 106u,   0u, 1770u, 2266u, 32u, 32u, 32u,  93u, 1770u,  779u,  74u, 150u, 0x030A0DD4u },   /* 2.20: 120/116, okno 106..1876 */
    { 3u, 111u, 640u, 196u,   0u, 1678u, 2266u, 32u, 32u, 31u,  86u, 1678u,  816u, 120u, 132u, 0x032F0D1Cu },   /* 2:1: 120/111, okno 196..1874 */
    { 3u, 102u, 640u, 374u,  84u, 1506u, 2160u, 32u, 32u, 20u,  51u, 1506u,  847u, 206u, 116u, 0x034E0BC4u },   /* UHD: 120/102, okno 374..1880 × r. 84.. */
    { 3u, 119u, 640u,  38u,   0u, 1848u, 2138u, 91u, 95u, 19u,  59u, 1770u,  688u,  74u, 196u, 0x02AF0DD4u },   /* 25p 2.46 = Same as LCD (HV9: okno 38..1886, inst2 H 91/95 ⇒ 1770) */
    { 3u, 103u, 640u, 342u,   0u, 1538u, 2138u, 32u, 32u, 19u,  49u, 1538u,  829u, 190u, 125u, 0x033C0C04u },   /* 25p 16:9: 120/103, okno 342..1880 */
};
/* ═══ HV8 (06.11.2026, user FX495/496: „16:9 by melo byt jako 3:2 na LCD“ = Fill width OSTRE od kraje ke kraji; memory research_2026_11_05_hdmi_fit/R7b + R10) ═══
 * Mez [M FX494/495]: platny vystup inst1 v zive HDMI ceste jen ~1908 px ⇒ orez musi na VYSTUPU inst1 zacinat u ~0 ⇒ VSTUP radku posunout o s = x0 & ~15 px:
 * hak na FUN_00512c14 (PathDrvWrap EekoYuvToVramPath; jediny volajici VRAM_StartVramPath FF3444CC, per snimek [M B1335 595×/beh]) pricte k r0 (param_1 =
 * msg[0] = adresa vstupu; EEKO msg 3 → FUN_01e1827e → FUN_01e02f24 → jediny per-snimek rozdil C0F04808 [K + E R10]) 2s B. Jen REGISTR (ne pamet Canonu)
 * ⇒ stav bufferu ICU beze zmeny. Rozteč 1904 zustava ⇒ radek r = sloupce s..1903 radku r + 0..s−1 radku r+1 (ocas lezi za koncem orezu); cteni konci
 * 2s B (<= 608) za koncem bufferu (jen cteni). Koherentni sada h8_t (jen Fill, radek (1,0), [E R10_sady 0 assertu, LCD 720×ho a TFT konec = FX496]):
 * orez LCD +0x20 = x0 − s, inst1 120/d, okno (x0−s)·120/d s koncem <= 1888, inst2 32/32 · V, platno uprostred. Posun podle BRANY: hv8_add = 2s jen kdyz
 * C0F04010 = brana posunute sady (EEKO bezi s te2 te sady), jinak 0 (prechod, Same as LCD, nativ, x5) — nesoulad posunu a te2 je jen vizualni (vstup se
 * jen cte). Hak az s pripravou HDMI radku (h2_prep ⇒ jen HDMI, nikdy LCD); po vypinaci nic. Bez haku (instalace selze) Fill = h4_t (bez posunu).
 * ═══ HV9 (05.11.2026 vecer, FX497 [M] regrese „zaluzie“ vpravo): hak posouval KAZDY snimek (sub = seen 100 % po intervalech; „75 %“ = kumulativni citace ❌),
 * pruh dela SIRKA PLATNA: topologie 3 + neceloc. inst2 V ⇒ platny radek platna ~1792 px [M: FX497 vrt c1744–1762 cisto / c1824–1836 pruh ve 3 sadach,
 * FX494 foto pruh od 1794, FX495 2.20 1770 cisto, FX492 2.39 1824 „zuby“; topologie 0 2.46 1920 cisto]. „Platny vystup inst1 ~1908“ (HV7) ❌ nahrazeno.
 * ⇒ VSECHNY sady topologie 3 (h3_t / h4_t / h8_t) sirka <= 1770 (R11_sady.py [E] 0 assertu, LCD/TFT = FX496): posun jen 16:9 / 2:1 / UHD / 25p 16:9;
 * 2.39 a 25p 2.46 (orez > 1770 pri 1:1) inst2 H zmenseni 33/34 a 91/95 (nativni mechanismus, Canon HDMI 27/32); 2.20 = h4_t 1770 [M]. */
static const h4s_t h8_t[H3_N] = {   /* [rezim jako h3_t] radek (1,0) Fill width s posunem vstupu — HV9 strop sirky 1770 (R11_sady_out.md [E]);
                                    * HQ1 (user 05.11. FX499: „at to nezasahuje do ML overlaye“): vyska <= 920, platno v y 80..1000 mezi listami ML (HDMI 12..75 / 1004..1067) [E R12] */
    { 0u, 119u, 640u,   0u, 100u, 1920u, 1080u, 32u, 32u,  2u,   6u, 1920u,  755u,   0u, 162u, 0x02F20F00u },   /* 24p 2.46: bez posunu (h8_sh 0) */
    { 3u,  99u, 640u,   6u,   0u, 1650u, 2266u, 32u, 32u, 23u,  57u, 1650u,  914u, 134u,  83u, 0x03910CE4u },   /* 16:9: s 272 (544 B), orez LCD 6 (HQ1 vyska <= 920) */
    { 0u,   0u,   0u,   0u,   0u,    0u,    0u,  0u,  0u,  0u,   0u,    0u,    0u,   0u,   0u, 0u },            /* 2.39/2.35: bez posunu ⇒ h4_t (strop inst2 H) */
    { 0u,   0u,   0u,   0u,   0u,    0u,    0u,  0u,  0u,  0u,   0u,    0u,    0u,   0u,   0u, 0u },            /* 2.20: h4_t 1770 [M FX495 cisto] = stejna sirka ⇒ bez posunu */
    { 3u, 106u, 640u,   6u,   0u, 1758u, 2266u, 32u, 32u, 20u,  53u, 1758u,  855u,  80u, 112u, 0x03560DBCu },   /* 2:1: s 176 (352 B), orez LCD 6 */
    { 3u,  94u, 640u,  18u,  84u, 1634u, 2160u, 32u, 32u, 20u,  47u, 1634u,  919u, 142u,  80u, 0x03960CC4u },   /* UHD: s 304 (608 B), orez LCD 14 (HQ1 vyska <= 920) */
    { 0u,   0u,   0u,   0u,   0u,    0u,    0u,  0u,  0u,  0u,   0u,    0u,    0u,   0u,   0u, 0u },            /* 25p 2.46: bez posunu ⇒ h4_t (strop inst2 H) */
    { 3u,  93u, 640u,   8u,   0u, 1702u, 2138u, 32u, 32u, 79u, 184u, 1702u,  917u, 108u,  81u, 0x03940D4Cu },   /* 25p 16:9: s 288 (576 B), orez LCD 6 (HQ1 vyska <= 920) */
};
static const uint16_t h8_sh[H3_N] = { 0u, 272u, 0u, 0u, 176u, 304u, 0u, 288u };   /* HV9: posun jen kde pridava sirku (2.39/2.20/25p 2.46 = h4_t) */   /* s = x0 & ~15 (px; posun vstupu 2s B, zarovnani 32 B) */
#define HV8_ADDR 0xFF512C14u   /* FUN_00512c14: push {r0-fp,lr} [K ROM1.BIN]; I-cache idx 0x400 — zadny jiny ROM patch (R10 tabulka) */
#define HV8_ORIG 0xE92D4FFFu
#define H8B_US 40000u   /* HQ3 (FX502 [M]: po kosi zpet 0,4–0,6 s malovani + restart LV ⇒ user „1–2 s poblikava“) ⇒ 40 ms. HV8 C / HV9 / HQ1: casovy strop pasu za tik rl_task (us); 2000 ⇒ ~5 s [M FX497]; 6000 ⇒ 1,0–3,0 s [M FX498/499, 30–100 MB/s] = stary obraz
                         * v pasech ruznych bufferu bliká (user FX499 „po prepnuti bliká artefakt“) ⇒ 20000 (~0,3–0,8 s; rl_task prio 0x1f, jen po zmene sady, ne za REC) */
static volatile int hv8_ret = -99;   /* patch_hook_function (−99 nezkouseno, −97 po vypinaci) */
static volatile uint32_t hv8_add = 0, hv8_seen = 0, hv8_sub = 0, hv8_rej = 0, hv8_pre = 0, hv8_post = 0, hv8_a0 = 0, hv8_a1 = 0, hv8_set = 0, hv8_chg = 0;
static volatile uint32_t hv8_x0w = 0, hv8_x0l = 0, hv8_m = 0xFFu;   /* nami zapsany posunuty orez (1,0) +0x20 a jeho logicky klic; sada posunu (brana) */
static volatile uint32_t h2_set_t = 0;   /* HV8 C: cas posledni volby sady (h2_canvas) — „zmena sady → hotovo 4“ */
static void hv8_hook(uint32_t *regs, uint32_t *stack, uint32_t pc)   /* per snimek, uloha VRAM cesty: jen RAM, zadne MMIO, zadne cekani (pravidla 4/5) */
{
    (void)stack; (void)pc;
    const uint32_t a = regs[0], add = hv8_add, p = a & ~0x40000000u;
    hv8_seen++; hv8_pre = a;
    if (a != hv8_a0 && a != hv8_a1) { hv8_a1 = hv8_a0; hv8_a0 = a; }   /* posledni 2 ruzne vstupy (develop A/B) — recon */
    if (add) {
        if (lv && !lv_paused && !(a & 0x1Fu) && p >= 0x01000000u && p < 0x1F000000u) { regs[0] = a + add; hv8_sub++; }
        else hv8_rej++;
    }
    hv8_post = regs[0];
}
static void hv8_ensure(void)   /* h2_prep (ctl_task) a hv8_tick (rl_task): hak jednou za sezeni, jen s HDMI (HPD / H1 / kod); bez nej Fill = h4_t (FX496) */
{
    if (hv8_ret != -99) return;
    if (fx_pwr_ev) { hv8_ret = -97; return; }   /* pravidlo 1 */
    if (!(hp_phys() & 0x10u) && !(lvfix_ext & 1u) && hdmi_code < 5) return;   /* LCD: nikdy (radky H2 se pripravuji i bez HDMI) */
    if (RECORDING) return;
    {   const int o = cli(); const int busy = hv8_ret != -99; if (!busy) hv8_ret = -98; sei(o); if (busy) return; }   /* ctl_task × rl_task: instaluje jen jeden */
    hv8_ret = patch_hook_function(HV8_ADDR, HV8_ORIG, &hv8_hook, "lvfix: HV8 HDMI Fill posun vstupu");
}
static int hv8_use(uint32_t m)   /* posunuta sada pro rezim m (h2_canvas): paka + hak nainstalovan. HV9: [M FX497] HDMI 1080 jde pres FUN_00512c14 KAZDY
                                  * snimek od startu (seen 24,0/s i v 2.46, sub = seen 100 % pri posunute sade) ⇒ podminka „uz volan“ (seen >= 2) pryc — drzela
                                  * pri startu primo ve Fill sadu FX496 az do 1. prepnuti (hak se instaluje teprve v h2_prep) */
{
    return hv8_ret == 0 && m < H3_N && h8_sh[m];   /* FX499: paka hv8_on (1) rozhodnuta [M FX498] ⇒ konstanta */
}
static volatile uint32_t h4_on = 0, h4_m = 0xFFu, h4_fb = 0;   /* volba Fill zachycena v h2_tick spolu s h2_on; sada (1,0); zaloha bez sady */
static volatile uint32_t h4_req = 0, h4_live = 0;   /* HV5: pozadovana volba Fill (h2_tick) / pocet zivych prepnuti Same as LCD ↔ Fill width (ctl_apply) */
/* HV4-TX-BEGIN — BEZPECNE PORADI zapisu (R7 §5): te2 = 32b slova (n a d zvlast), cmd2 muze prijit mezi kterymikoli dvema zapisy ⇒ kazdy PREFIX musi dat
 * koherentni cestu. Greedy: v kazdem kroku zapsat prvni slovo (v poradi h4w_off), po jehoz zapisu je stav bezpecny podle modelu builderu EEKO
 * [K FUN_01e17758/17186/05b70/05c90/05b52]; neni-li zadne bezpecne, nejmene spatne (citace mekke/tvrde v logu). [E] 62/62 prechodu R7, vsechny prefixy. */
#define H4W_N 14u
enum { W_I2VN, W_I2VD, W_I2HN, W_I2HD, W_I1HD, W_I1HN, W_I1VN, W_I1VD, W_VIN, W_D0, W_WX, W_WW, W_WY, W_WH };
static const uint8_t h4w_off[H4W_N] = { 0x50u, 0x54u, 0x48u, 0x4Cu, 0x14u, 0x10u, 0x18u, 0x1Cu, 0x08u, 0xD0u, 0x58u, 0x60u, 0x5Cu, 0x64u };
static volatile uint32_t h4tx_n = 0, h4tx_w = 0, h4tx_soft = 0, h4tx_hard = 0;
static uint32_t h4_rs(uint32_t n, uint32_t d, uint32_t x, uint32_t *sev)   /* vystup LESRSZ (n/d, vstup x) jako builder; past citatel 1 / > 0x400 */
{
    if (!d) d = 1u;
    if (n == d) return x;
    if (n > 0x400u) { *sev = 2u; return x; }   /* FUN_01e05b52: 0x400/n = 0 ⇒ nekonecna smycka v cmd2 */
    if (n < 2u && *sev < 1u) *sev = 1u;        /* citatel 1 ⇒ normalizace +8 = 0 */
    return x * n / d;
}
static uint32_t h4_sev(const uint32_t *v, uint32_t w0, uint32_t x, uint32_t y)   /* 0 bezpecne; 1 mekke (citatel 1, zalomeni radku, inst1 H ne zvetseni); 2 tvrde */
{
    uint32_t s = 0u;
    const uint32_t W1 = h4_rs(v[W_I1HN], v[W_I1HD], w0, &s), H1 = h4_rs(v[W_I1VN], v[W_I1VD], v[W_VIN], &s);
    if (!W1 || !H1 || W1 > 4096u || H1 > 4096u) return 2u;
    if (v[W_I1HD] >= v[W_I1HN] && s < 1u) s = 1u;   /* per-snimek poradi inst1 (FUN_01e188b8) by se otocilo */
    uint32_t iw = W1, ih = H1;
    if (v[W_D0] == 3u) {   /* okno musi lezet ve vystupu inst1 */
        if (!v[W_WW] || !v[W_WH] || v[W_WX] + v[W_WW] > W1 || v[W_WY] + v[W_WH] > H1) return 2u;
        iw = v[W_WW]; ih = v[W_WH];
    } else if (v[W_D0] != 0u) return 2u;
    if (v[W_I2HN] > v[W_I2HD] || v[W_I2VN] > v[W_I2VD]) return 2u;   /* inst2 zvetseni = smiseny smer / mux 0x1C (R6 A3/A4) */
    const uint32_t Wc = h4_rs(v[W_I2HN], v[W_I2HD], iw, &s), Hc = h4_rs(v[W_I2VN], v[W_I2VD], ih, &s);
    if (!Wc || !Hc || Wc > 4096u || Hc > 4096u) return 2u;   /* 0 radku ⇒ vyska EDMAC −1 */
    if ((y + Hc - 1u) * 3840u + 2u * (x + Wc) > 4147200u) return 2u;   /* konec EDMAC0 za ramcem 1920×1080 */
    if (x + Wc > 1920u && s < 1u) s = 1u;
    return s;
}
static void h4_cur(uint32_t rw, uint32_t *v) { for (uint32_t i = 0; i < H4W_N; i++) v[i] = MEM(rw + h4w_off[i]); }
static void h4_tx(uint32_t rw, const uint32_t *t)   /* zapis cilovych slov t[] v bezpecnem poradi; umisteni (+0xDC/+0xE0) uz upravil h3_clamp */
{
    uint32_t v[H4W_N], left = 0u;
    const uint32_t w0 = MEM(rw + 0x00u), x = MEM(rw + 0xDCu), y = MEM(rw + 0xE0u);
    h4_cur(rw, v);
    for (uint32_t i = 0; i < H4W_N; i++) if (v[i] != t[i]) left |= 1u << i;
    h4tx_n++;
    while (left) {
        uint32_t pick = 0u, best = 3u;
        for (uint32_t i = 0; i < H4W_N; i++) {
            if (!(left & (1u << i))) continue;
            const uint32_t o = v[i];
            v[i] = t[i];
            const uint32_t sv = h4_sev(v, w0, x, y);
            v[i] = o;
            if (sv < best) { best = sv; pick = i; if (!sv) break; }
        }
        v[pick] = t[pick]; te2_w(rw + h4w_off[pick], t[pick]); left &= ~(1u << pick); h4tx_w++;
        if (best == 1u) h4tx_soft++; else if (best >= 2u) h4tx_hard++;
    }
}
static void h4_tx2(uint32_t rw, const uint32_t *t)   /* top 0 → 3: nejdriv D0 3 s oknem = cely vystup inst1 (R7 §5 krok 3), pak cil */
{
    if (MEM(rw + 0xD0u) == 0u && t[W_D0] == 3u) {
        uint32_t m[H4W_N], s = 0u;
        h4_cur(rw, m);
        m[W_D0] = 3u; m[W_WX] = 0u; m[W_WY] = 0u;
        m[W_WW] = h4_rs(m[W_I1HN], m[W_I1HD], MEM(rw + 0x00u), &s); m[W_WH] = h4_rs(m[W_I1VN], m[W_I1VD], m[W_VIN], &s);
        h4_tx(rw, m);
    }
    h4_tx(rw, t);
}
/* HV4-TX-END */
static volatile uint32_t h2_n = 0, h2_seen = 0, h2_sub = 0, h2_miss = 0, h2_rb = 0, h2_fb = 0, h2_set = 0, h2_rest = 0;
static void h2_canvas(uint32_t rw)   /* te2_geom a castecne navraty: pomery platna HDMI radku podle aktualnich poli LCD vetve (jen pole, ktera cte cmd2) */
{
    uint32_t k = 0; while (k < h2_n && h2_rw[k] != rw) k++;
    if (k >= h2_n) return;   /* radek LCD (1,4) / x5 / bez H2 */
    const uint32_t j = ((rw & ~0x40000000u) - TE2R_BASE - TE2_LCD_I * 0x488u) / 0xE8u;
    uint32_t hn = 1u, hd = 4u, vn = 1u, vd = 8u;   /* zaloha: male bezpecne platno (≤ 480 × VIN/8) */
    if (j < 2u) { hn = h2_t0[j][0]; hd = h2_t0[j][1]; vn = h2_t0[j][2]; vd = h2_t0[j][3]; }
    else {
        const uint32_t a = MEM(rw + 0x30u), b = MEM(rw + 0x34u), c = MEM(rw + 0x40u), d = MEM(rw + 0x44u);
        int hit = 0;
        for (int i = 0; i < 4 && !hit; i++)
            if (a == h2_t1[i][0] && b == h2_t1[i][1] && c == h2_t1[i][2] && d == h2_t1[i][3]) { hn = h2_t1[i][4]; hd = h2_t1[i][5]; vn = h2_t1[i][6]; vd = h2_t1[i][7]; hit = 1; }
        if (!hit) h2_fb++;
    }
    if (j < 2u) {   /* HV3: sada podle orezu LCD (tabulka h3_t), jinak FX489 (topologie 0, cely 2.46) */
        uint32_t kx = MEM(rw + 0x20u);
        if (j == 0u && hv8_x0w && kx == hv8_x0w) kx = hv8_x0l;   /* HV8: nami posunuty orez LCD (1,0) ⇒ logicky klic (te2_geom pise logicky a nuluje hv8_x0w) */
        const uint32_t ky = MEM(rw + 0x24u), kw = MEM(rw + 0x28u), kh = MEM(rw + 0x2Cu), kv = MEM(rw + 0x08u);
        uint32_t sh = 0u;   /* HV8: posun vstupu sady (px), 0 = bez */
        int m = -1;
        for (int q = 0; q < H3_N && m < 0; q++) { const h3s_t *t = &h3_t[q][j];
            if (t->kx0 == kx && t->ky0 == ky && t->kw == kw && t->kh == kh && t->kvin == kv && (!t->d0 || h3_t3_ok())) m = q; }   /* PH3: i s vyjimkou prehravace */
        if (m < 0 && kv && (kx || ky || kw != 1904u)) h3_fb++;   /* orez bez sady (nebo RAW OFF) ⇒ FX489 */
        uint32_t W, H, x, y, d0 = 0u, gate;
        const uint32_t ow[4] = { 0u, 100u, 1920u, 1080u };   /* nativni okno (sdili NV12) */
        const uint32_t *wv = ow;
        uint32_t tw[4];
        if (m >= 0) { const h3s_t *t = &h3_t[m][j];
            hn = t->hn; hd = t->hd; vn = t->vn; vd = t->vd; W = t->W; H = t->H; x = t->x; y = t->y; d0 = t->d0; gate = t->gate;
            if (d0 == 3u) { tw[0] = t->wx; tw[1] = t->wy; tw[2] = t->ww; tw[3] = t->wh; wv = tw; } }
        else { W = j ? 1320u : 1620u; H = kv * vn / vd; x = h3_xn[j]; y = h2_yc[j]; gate = ((H - 1u) << 16) | (2u * W); }
        uint32_t tv[H4W_N]; h4_cur(rw, tv);   /* HV4 §5: cilova slova; inst1/VIN beze zmeny (HV3 = bajtove FX490/FX491) */
        if (j == 0u && h4_on) {   /* HV4 Fill width: radek (1,0) z h4_t; zaloha = FX489 s inst1 120/119 · 640/640 (top 0 nesmi vzit 2688 px vystup inst1) */
            tv[W_I1HN] = 120u; tv[W_I1HD] = 119u; tv[W_I1VN] = 640u; tv[W_I1VD] = 640u;
            if (m >= 0) { const int u = hv8_use((uint32_t)m); const h4s_t *f = u ? &h8_t[m] : &h4_t[m];   /* HV8: posunuta sada (paka + hak) / FX496 */
                if (u) sh = h8_sh[m];
                d0 = f->d0; tw[0] = f->wx; tw[1] = f->wy; tw[2] = f->ww; tw[3] = f->wh; wv = tw; hn = f->hn; hd = f->hd; vn = f->vn; vd = f->vd;
                W = f->W; H = f->H; x = f->x; y = f->y; gate = f->gate; tv[W_I1HD] = f->i1hd; tv[W_I1VD] = f->i1vd; }
            else { wv = ow; h4_fb++; }
            h4_m = m >= 0 ? (uint32_t)m : 0xFFu;
        }
        tv[W_D0] = d0; tv[W_WX] = wv[0]; tv[W_WY] = wv[1]; tv[W_WW] = wv[2]; tv[W_WH] = wv[3];
        tv[W_I2HN] = hn; tv[W_I2HD] = hd; tv[W_I2VN] = vn; tv[W_I2VD] = vd;
        if (j == 0u) {   /* HV8: orez LCD (1,0) = logicky x0 − posun (jen vetev LCD/TFT: x0 + w <= 1904 pro obe hodnoty ⇒ libovolne poradi bezpecne [E R10]) */
            const uint32_t want = kx >= sh ? kx - sh : kx;
            if ((uint32_t)MEM(rw + 0x20u) != want) te2_w(rw + 0x20u, want);
            hv8_x0w = sh ? want : 0u; hv8_x0l = kx; hv8_set++;
        }
        h3_clamp(rw, W, H);   /* §D1 */
        h4_tx2(rw, tv);       /* HV4 §5: bezpecne poradi (drive D0, okno, inst2 po slovech) */
        h3_m[j] = m >= 0 ? (uint32_t)m : 0xFFu; h3_tx[j] = x; h3_ty[j] = y; h3_W[j] = W; h3_H[j] = H; h3_gate[j] = gate;
        if (d0 == 3u) h3_t3 = 1;
    } else { te2_w(rw + 0x48u, hn); te2_w(rw + 0x4Cu, hd); te2_w(rw + 0x50u, vn); te2_w(rw + 0x54u, vd); }   /* 480p (1,2)/(1,3) */
    h2_post[k] = (hn << 24) | (hd << 16) | (vn << 8) | vd; h2_set++; h2_set_t = (uint32_t)get_ms_clock();
}
static void h2_fix(void) { for (uint32_t k = 0; k < h2_n; k++) h2_canvas(h2_rw[k]); }   /* po castecnem navratu poli LCD (FX40, pojistka) */
/* HV5 (05.11., user FX492: prepinat Same as LCD ↔ Fill width bez restartu) — obe volby pouzivaji tytez radky (1,0)/(1,1), lisi se jen cilova sada (1,0)
 * a „bypass rodiny“ (Same as LCD: inst1 V 1/1, inst2 H 1/1 = FX490 bajtove; Fill: 640/640, 32/32). Zmena rodiny = dve dvouslovna slova ⇒ jen pres mezistav
 * „2.46 dosavadni volby“ (top 0, nativni okno, inst1 H 120/119, inst2 V 2/6): tam je mezistav s citatelem 1 platno 1 r. / 60 px (pametove bezpecne) [E].
 * Tentyz park pred zmenou VIN (24p ↔ 25p). Provadi ctl_task (ctl_apply, jako FX7); EEKO sadu prevezme pri cmd2 (bounce crop_rec po zavreni menu). */
static uint32_t h2_row_j(uint32_t rw) { return ((rw & ~0x40000000u) - TE2R_BASE - TE2_LCD_I * 0x488u) / 0xE8u; }
static void h4_park(uint32_t rw, uint32_t j)
{
    uint32_t t[H4W_N];
    const int fl = (j == 0u && h4_on);
    const uint32_t hn = fl ? h4_t[0].hn : h3_t[0][j].hn, hd = fl ? h4_t[0].hd : h3_t[0][j].hd, vn = fl ? h4_t[0].vn : h3_t[0][j].vn, vd = fl ? h4_t[0].vd : h3_t[0][j].vd;
    h4_cur(rw, t);
    t[W_D0] = 0u; t[W_WX] = 0u; t[W_WY] = 100u; t[W_WW] = 1920u; t[W_WH] = 1080u; t[W_I1HN] = 120u; t[W_I1HD] = 119u;
    t[W_I1VN] = t[W_I1VD] = fl ? 640u : 1u;
    t[W_I2HN] = hn; t[W_I2HD] = hd; t[W_I2VN] = vn; t[W_I2VD] = vd;
    h3_gate[j] = 0xFFFFFFFFu;   /* h2y_tick: cil neplati, dokud ho h2_canvas neprepise */
    h3_clamp(rw, fl ? h4_t[0].W : h3_t[0][j].W, fl ? h4_t[0].H : h3_t[0][j].H);
    h4_tx(rw, t);
}
static void h4_switch(void)   /* HV5: Same as LCD ↔ Fill width za behu (radek (1,0); (1,1) INFO ma v obou volbach sady HV3) */
{
    const uint32_t f = h4_req;
    for (uint32_t k = 0; k < h2_n; k++) {
        const uint32_t rw = h2_rw[k];
        if (h2_row_j(rw) != 0u) continue;
        h4_park(rw, 0u);   /* 1. 2.46 dosavadni volby */
        uint32_t t[H4W_N];
        h4_cur(rw, t);
        t[W_I1VN] = t[W_I1VD] = f ? 640u : 1u; t[W_I2HN] = t[W_I2HD] = f ? 32u : 1u;   /* 2. bypass nove volby */
        h4_tx(rw, t);
    }
    h4_on = f; if (!f) h4_m = 0xFFu;
    h4_live++;
    for (uint32_t k = 0; k < h2_n; k++) if (h2_row_j(h2_rw[k]) == 0u) h2_canvas(h2_rw[k]);   /* 3. cilova sada nove volby */
}
/* HV6 (FX493 [M]: FX40 „PATCH VYP duvod 1“ pri 2.39 → 2.20 Fill, pak „tvrde 1“): fx40_te2_restore psal na radky HDMI PRIMO inst1 120/119 · 1/1 a D0 nativ ⇒
 * ve Fill (inst2 bypass) mezistav top 0 s platnem 1920×2266 (preteceni pri soubehu s cmd2). Radek HDMI (1,0)/(1,1) proto nejdriv do parku a inst1/D0
 * neprepisovat primo — po polich LCD je nastavi h2_fix (transakce na zalohu FX489 / sadu). Vraci 1 = radek HDMI obslouzen. */
static int h4_fx40_row(uint32_t rw)
{
    uint32_t k = 0; while (k < h2_n && h2_rw[k] != rw) k++;
    if (k >= h2_n || h2_row_j(rw) >= 2u) return 0;
    h4_park(rw, h2_row_j(rw));
    return 1;
}
static void h4_native(uint32_t rw, uint32_t k)   /* HV4 §5: cil = nativni slova radku z te2s (ulozena v h2_prep) + pomery platna h2_sv */
{
    uint32_t i = 0; while (i < te2s_n && te2s_rw[i] != rw) i++;
    if (i >= te2s_n) { for (int q = 0; q < 4; q++) te2_w(rw + 0x48u + 4u * (uint32_t)q, h2_sv[k][q]); return; }   /* bez zalohy: jako drive */
    uint32_t t[H4W_N];
    h4_cur(rw, t);
    for (uint32_t q = 0; q < TE2S_N; q++) for (uint32_t w = 0; w < H4W_N; w++) if (te2s_off[q] == h4w_off[w]) t[w] = te2s_w[i][q];
    t[W_I2HN] = h2_sv[k][0]; t[W_I2HD] = h2_sv[k][1]; t[W_I2VN] = h2_sv[k][2]; t[W_I2VD] = h2_sv[k][3];
    h4_tx(rw, t);
}
static void h2_restore(void)   /* plne navraty (LV fix OFF, nativ, vypinac s fx_pwr_restore): pomery platna zpet (ostatni pole vraci te2s) */
{
    for (uint32_t k = 0; k < h2_n; k++) {
        const uint32_t j = ((h2_rw[k] & ~0x40000000u) - TE2R_BASE - TE2_LCD_I * 0x488u) / 0xE8u;
        if (j < H2_NROW) te2_w(h2_rw[k] + 0xE0u, h2_yn[j]);   /* HV1: umisteni NEJDRIV (nikdy nativni pomery s posunutym y) */
        if (j < 2u && MEM(h2_rw[k] + 0xDCu) > 300u) te2_w(h2_rw[k] + 0xDCu, 300u);   /* HV3 §D3: x <= 300 hned (nativ 1620 / 1320 se vejde) */
        if (j == 0u && MEM(h2_rw[k] + 0xDCu) != h3_xn[0]) h3_xpend = 1;   /* x 150 az po nativni brane (h2y_tick) */
        if (j < 2u) h4_native(h2_rw[k], k);   /* HV4 §5: platno, okno, inst1, VIN zpet v bezpecnem poradi (te2s pak zapise tytez hodnoty) */
        else for (int i = 0; i < 4; i++) te2_w(h2_rw[k] + 0x48u + 4u * (uint32_t)i, h2_sv[k][i]);
    }
    if (h2_n) { h2_n = 0; h2_rest++; }
    h3_m[0] = h3_m[1] = 0xFFu; h3_t3 = 0; h4_m = 0xFFu;
    hv8_x0w = 0u;   /* HV8: orez +0x20 vrati te2s (nativ); posun vstupu sleduje branu (hv8_tick) ⇒ 0, jakmile EEKO nebezi s posunutou sadou */
}
/* FX6 (06.10., #16 krok T1 — plan project_PLAN_169): LCD OREZ CANONU i v x1. EEKO FUN_01e17666 vola orez (blok C0F11928.., zdroj 0x15)
 * jen pro mi1 5/6 (x5/x10): 0x01E176B6 `cmp r5,#5; beq crop; cmp r5,#6; bne nocrop`. Patch slova 0x01E176B8 0x2D06D001 → 0x2D01D201
 * (`bcs crop; cmp r5,#1`) ⇒ orez pro mi1 ≥ 5 (beze zmeny) a mi1 == 1. Overeno v eeko_main.bin; precedens v228 (MEM + sync_caches).
 * T1 = orez PRES CELY obraz (0,0,+0x00,+0x08) ⇒ obraz se nema zmenit, jen LCD zdroj 110C0 6 → 0x15. VZDY vratit pred navratem te2
 * (nativ x1 s orezem 0×0 = rozbite LCD). */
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
static volatile uint32_t c169_own = 0;   /* C169: 1 = patch EEKO zapnul c169_tick (3x3 16:9) ⇒ FIRE cesty (off_tick, native_tick, FX8 pojistka) ho nevraci */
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
#define FX7_SCALE 1   /* FX32: V 6/17 ⇒ 720×399 (16:9) v konfiguraci FX26 (FX31 T2a 720×283 ZDRAVY). FX7a: 0 = jen orez (T2a); 1 = orez + skalovani 720×399 (FX7, LCD stalo) */
static volatile int te2_geo = -2;   /* pomer, pro ktery jsou radky te2 zapsane */
/* 13X (03.11.2026, user: „1x3 dalsi orezy se SKUTECNYM orezem nahledu“; memory research_2026_11_03_13x/13X_IMPLEMENTACE.md, /ml_5d/analysis_13x/emu_lcd_13x.py):
 * Crop mood 1x3 24p orezy zaznamu uvnitr cteni 5.7K — crop_rec_ratio = klic geometrie: 1 2.39 / 2 2.35 (1808 @ RAW 208, cteni 0x093A011B), 4 2.20 (1712 @ 256),
 * 5 2:1 (1552 @ 336), 6 UHD (1280 × 2160 @ 472,120; cteni 0x0962011B). LCD = jen sloupce (a u UHD radky) zaznamu: te2 (1,4) orez x0/y0/w/h (develop sl. = RAW − 154 [M PL51]),
 * desqueeze ×3 (V meritko = H / 3). Struktura „B“ (÷2 H i V + frakce 720 px) = nativni FIRE 2.46 [M] / 25c: H vystup decim w/2 ≤ 1024, frakce H ≥ 0,76, V ≥ 0,25;
 * UHD „A“ (÷1 + frakce) = FX62 16:9 [M] (1280 < 1360, V 3/16 > 3/17), y0 84 = RAW 121 − 37 (model develop r. = RAW − 37 jako 3x3 [M GL4] / 08184 = SSLT + 37 [K]).
 * [E] cmd2 0 assertu: LCD 720×300 (2.39/2.35), 720×317 (2.20), 720×350 (2:1), 720×405 (UHD). Jen 24p (lm_1x3_24, DEV 2266); 25x orezy nema (1x3 25p vypnuto, p25_cap). */
struct c13x { uint16_t x0, y0, w, h, hdec, hn, hd, vdec, vn, vd; };   /* h 0 = cely vstup (+0x2C = VIN); hdec/vdec = te2 +0x30/+0x34 (1 = ÷2, 0 = ÷1) */
static const struct c13x c13x_t[7] = {
    [1] = {  54u,  0u, 1808u,    0u, 1u, 90u, 113u, 1u, 30u, 113u },   /* 5.4K 2.39 1808×2268 */
    [2] = {  54u,  0u, 1808u,    0u, 1u, 90u, 113u, 1u, 30u, 113u },   /* 5.4K 2.35 1808×2300 (vyska zaznamu > DEV 2266 ⇒ LCD jako 2.39) */
    [4] = { 102u,  0u, 1712u,    0u, 1u, 90u, 107u, 1u, 30u, 107u },   /* 5.1K 2.20 1712×2334 */
    [5] = { 182u,  0u, 1552u,    0u, 1u, 90u,  97u, 1u, 30u,  97u },   /* 4.7K 2:1 1552×2328 */
    [6] = { 318u, 84u, 1280u, 2160u, 0u,  9u,  16u, 0u,  3u,  16u },   /* UHD 1280×2160 */
};
static const struct c13x *c13x_of(const struct lvfix_mode *m, int r) { return (m == &lm_1x3_24 && r > 0 && r < 7 && c13x_t[r].w) ? &c13x_t[r] : 0; }
static uint32_t te2_lcd_h(const struct lvfix_mode *m, int r)   /* FX62 / 25x: vyska LCD 16:9; 25c: 2.46 s orezem; 13X: orezy 1x3 (0 = podle desqueeze) */
{
    if (r == 3 && FX7_SCALE) return fit169 ? m->dev_v * m->c169_vn / m->c169_vd : m->dev_v / 2u / 3u;
    if (r == 0 && m->c246_w) return m->dev_v / 2u * m->c246_vn / m->c246_vd;
    {   const struct c13x *c = c13x_of(m, r);
        if (c) { const uint32_t h = c->h ? c->h : m->dev_v; return (c->vdec ? h / 2u : h) * c->vn / c->vd; } }
    return 0u;
}
static uint32_t te2_lcd169(int r) { return te2_lcd_h(lm_te2, r); }
static uint32_t lcd_h_run(void) { return te2_lcd_h(LM, te2_geo); }
static volatile uint32_t fx7_regeo = 0;
static int fx7_ratio(void) { return &crop_rec_ratio ? crop_rec_ratio() : 0; }
static void te2_geom(uint32_t rw, int r)
{
    if (FX17_D0) te2_w(rw + 0xD0u, 0u);   /* FX17: topologie platna jako Canon x10 */
    /* FX19 (Ghidra FUN_01e17758 + M0 stin): inst1 konfiguruji te2 +0x10/+0x14 (H) a +0x18/+0x1C (V), vstup inst1 = zdroj 0x10 = VSTUPNI EDMAC.
     * Canon v orezovych rezimech x5/x10: +0x10..+0x1C = 0 ⇒ 11508 i 11548 = 0x80000000 (inst1 BYPASS), orez bere zdroj 0x10 primo.
     * x1 FIRE: 11508 = 0x2001 (inst1 H AKTIVNI) ⇒ s orezem kombinace, kterou Canon nepouziva ⇒ inst1 bypass jako x5/x10. */
    if (FX19_I1) { te2_w(rw + 0x10u, 0u); te2_w(rw + 0x14u, 0u); te2_w(rw + 0x18u, 0u); te2_w(rw + 0x1Cu, 0u); }
    if (r == 3 && FX7_SCALE && fit169) {   /* FX62: presne 1360 ⇒ 720×399, bez decimatoru (jako Canon x5/720p); 25x: orez/frakce z deskriptoru te2 (25x 1320 ⇒ 720×388 [E]) */
        const struct lvfix_mode *m = lm_te2;
        te2_w(rw + 0x20u, m->c169_x0); te2_w(rw + 0x24u, 0u); te2_w(rw + 0x28u, m->c169_w); te2_w(rw + 0x2Cu, MEM(rw + 0x08u));
        te2_w(rw + 0x30u, 0u); te2_w(rw + 0x38u, m->c169_hn); te2_w(rw + 0x3Cu, m->c169_hd);
        te2_w(rw + 0x34u, 0u); te2_w(rw + 0x40u, m->c169_vn); te2_w(rw + 0x44u, m->c169_vd);
    } else if (r == 3 && FX7_SCALE) {
        /* FX34: OREZ 1440 (x0 238 = zaznam 278/1360 vycentrovany, +40 px raw na kazde strane) ⇒ jen NATIVNI /2 + ZMENSENI (presne jako 2.46):
         * H /2 * 1/1 = 720, V /2 * 1/3 = 1133/3 = 377 r. (4320:2266 = 720:377,7). FX33 (H /2 * 18/17 = ZVETSENI) ⇒ HW 720,74 px/radek = diagonala;
         * FX31/32 (H /1 * 9/17) ⇒ od 1024 px vstupu tmavy pruh. Canon v LCD vetvi zvetseni nepouziva (te2 x1/720p/x5 jen zmenseni). */
        te2_w(rw + 0x20u, 238u); te2_w(rw + 0x24u, 0u); te2_w(rw + 0x28u, 1440u); te2_w(rw + 0x2Cu, MEM(rw + 0x08u));
        te2_w(rw + 0x30u, 1u); te2_w(rw + 0x38u, 1u); te2_w(rw + 0x3Cu, 1u);
        te2_w(rw + 0x34u, 1u); te2_w(rw + 0x40u, 1u); te2_w(rw + 0x44u, 3u);
    } else if (r == 0 && lm_te2->c246_w) {
        /* 25c (29.10.): 2.46 se zaznamem uzsim nez develop (1x3 25p 1832 px) — orez x0/w jako 16:9, pak ÷2 v obou osach jako nativni 2.46
         * (H vystup decim w/2 ≤ 1024 [LCD_WIDTH_PATH], frakce ≥ 0,25) ⇒ LCD 720 × 280 [E emu_lcd_25c.py] */
        const struct lvfix_mode *m = lm_te2;
        te2_w(rw + 0x20u, m->c246_x0); te2_w(rw + 0x24u, 0u); te2_w(rw + 0x28u, m->c246_w); te2_w(rw + 0x2Cu, MEM(rw + 0x08u));
        te2_w(rw + 0x30u, 1u); te2_w(rw + 0x38u, m->c246_hn); te2_w(rw + 0x3Cu, m->c246_hd);
        te2_w(rw + 0x34u, 1u); te2_w(rw + 0x40u, m->c246_vn); te2_w(rw + 0x44u, m->c246_vd);   /* kod 1 = ÷2 (te2_lcd_h dev_v/2) */
    } else if (r == 3) {   /* FX7a (T2a): JEN orez 278/1360, skalovani jako T1 (H ÷2·3/4, V desqueeze) ⇒ 510×283 — FX7 (orez + H ÷1 9/17 + V 6/17) = LCD stoji */
        /* FX7b: T2a (x0 278) = LCD stoji taky ⇒ zarovnani x0 jako Canon x10 (0x120 = 288, nasobek 32; w 578 Canon nezarovnava) */
        te2_w(rw + 0x20u, FX7_X0); te2_w(rw + 0x24u, 0u); te2_w(rw + 0x28u, 1360u); te2_w(rw + 0x2Cu, MEM(rw + 0x08u));
        /* FX7e: FX7d zmeril masku 8 = ch5 nedokoncen pri vystupu 510 px; ch5 pise radky pevne 1440 B (720 px, MASTER_DISPLEJOVA_VETEV §2).
         * 714 (T1) zije ⇒ vystup musi zustat ~720 siroky ⇒ H ÷1 · 21/40 (1360 → 714), V jako T1 ⇒ vystup 714×283 = TOTEZ co T1. */
        te2_w(rw + 0x30u, 0u); te2_w(rw + 0x38u, 9u); te2_w(rw + 0x3Cu, 17u);   /* FX23: 1360·9/17 = 720 PRESNE (vystup = rozteč LCD) */
        te2_w(rw + 0x34u, DSQ_DECIM); te2_w(rw + 0x40u, DSQ_NUM); te2_w(rw + 0x44u, DSQ_DEN);
    } else if (c13x_of(lm_te2, r)) {   /* 13X: orez zaznamu 1x3 (koherentni sada z c13x_t, [E] emu_lcd_13x.py) */
        const struct c13x *c = c13x_of(lm_te2, r);
        te2_w(rw + 0x20u, c->x0); te2_w(rw + 0x24u, c->y0); te2_w(rw + 0x28u, c->w); te2_w(rw + 0x2Cu, c->h ? c->h : MEM(rw + 0x08u));
        te2_w(rw + 0x30u, c->hdec); te2_w(rw + 0x38u, c->hn); te2_w(rw + 0x3Cu, c->hd);
        te2_w(rw + 0x34u, c->vdec); te2_w(rw + 0x40u, c->vn); te2_w(rw + 0x44u, c->vd);
    } else {
        te2_w(rw + 0x20u, 0u); te2_w(rw + 0x24u, 0u); te2_w(rw + 0x28u, MEM(rw + 0x00u)); te2_w(rw + 0x2Cu, MEM(rw + 0x08u));
        for (uint32_t i = 0; i < te2s_n; i++) if (te2s_rw[i] == rw) { te2_w(rw + 0x30u, te2s_w[i][10]); te2_w(rw + 0x38u, te2s_w[i][11]); te2_w(rw + 0x3Cu, te2s_w[i][12]); }
        /* FX23 (video FX22: zkosene radky + strida radku = rozteč vystupu 714 ≠ LCD 720 / 1440 B; Canon x10 vystup 720): H frakce 90/119 ⇒ 952·90/119 = 720 PRESNE */
        te2_w(rw + 0x38u, 90u); te2_w(rw + 0x3Cu, 119u);   /* FX6 orezova cesta (od FX29b vzdy) */
        te2_w(rw + 0x34u, DSQ_DECIM); te2_w(rw + 0x40u, DSQ_NUM); te2_w(rw + 0x44u, DSQ_DEN);
    }
    if ((rw & ~0x40000000u) == TE2R_BASE + TE2_LCD_I * 0x488u) hv8_x0w = 0u;   /* HV8: +0x20 radku (1,0) je ted logicky orez (vsechny vetve vyse ho pisou) */
    h2_canvas(rw);   /* H2: HDMI radek ⇒ pomery platna podle prave zapsanych poli LCD (bez H2 / radek LCD: nic) */
}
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
        if (FX8_SRC) MEM(EEKO_SRC_A) = EEKO_SRC_NEW; MEM(EEKO_CROP_A) = EEKO_CROP_NEW; sync_caches(); eeko_crop_on = 1; eeko_crop_n++; }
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
    if (!c169_own) { fx40_why = 1; eeko_crop_patch(0); }   /* FX6: patch pryc DRIV nez orez v te2 zpet na 0; C169: patch nativu vraci jen c169_tick */
    lcd_out = 0; te2_geo = -2;
    h2_restore();   /* H2: pomery platna HDMI radku zpet (ostatni pole nize pres te2s) */
    if (te2s_n) {
        for (uint32_t i = 0; i < te2s_n; i++)
            for (int k = 0; k < TE2S_N; k++) te2_w(te2s_rw[i] + te2s_off[k], te2s_w[i][k]);
        te2s_n = 0; lvfix_rest++;
    }
    te2p_n = 0;          /* po zapnuti se radek pripravi znovu */
    lvfix_te2m = 0xFFu;  /* 25x */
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
    static int tgt_l = -2;
    {   const int tg = &crop_lv_target ? crop_lv_target : -1;   /* FX342: tolerance 2,5 s od APLIKACE rezimu, ne od zacatku nativniho sezeni — FX341 [M] 3x3 → 1x3:
                                                                  * patch ZAP/VYP 25–26× za 1,7 s pred bounce (native_tick proti ctl_apply, FX47 hradlo jen do aplikace) */
        if (tg != tgt_l) { tgt_l = tg; t_nat = 0; } }
    if (!lv || lv_dispsize != 1 || IS13V((uint32_t)shamem_read(0xC0F06804u))) { t_nat = 0; return; }
    if (&crop_preset_index && crop_preset_index == 1 && !(&crop_lv_target && crop_lv_target == 1)) { t_nat = 0; return; }   /* FX47: 1x3 VYBRANY, ale jeste
                                       * neaplikovany (menu) ⇒ priprava (te2 + patch, PL82) MUSI zustat — aplikace (zoom x1→x5→x1) probehne jeste v menu; FX45 smycka
                                       * ZAP/VYP = native_tick proti prvnimu pruchodu, FX46 hradlo na menu priprave branilo ⇒ patch az po initu ⇒ pojistka ⇒ nativ */
    if (!t_nat) { t_nat = now ? now : 1; return; }
    if (now - t_nat < 2500u) return;
    if (!te2s_n && !pset_armed && !hw_have && (!eeko_crop_on || c169_own)) return;   /* C169: vlastni patch v nativu vraci jen c169_tick */
    if (!c169_own) { fx40_why = 2; eeko_crop_patch(0); }   /* FX6 */
    lcd_out = 0; te2_geo = -2;
    h2_restore();   /* H2 */
    if (te2s_n) {
        for (uint32_t i = 0; i < te2s_n; i++)
            for (int k = 0; k < TE2S_N; k++) te2_w(te2s_rw[i] + te2s_off[k], te2s_w[i][k]);
        te2s_n = 0;
    }
    te2p_n = 0; lvfix_te2m = 0xFFu;   /* 25x */
    pset_armed = 0;
    hist_win_tick(0);
    hw_have = 0;
    nat_rest++;
}
/* H2 — priprava HDMI radku (1,0..3) ve STEJNE chvili jako radek LCD (ctl_apply, pred initem cesty, mimo zive 1x3 x1): klic = nativni hodnoty radku
 * (inst1 640/637, vstup 1274, pomery a rozteč/x platna) ⇒ te2s_save (navrat se vsemi radky) + pomery platna do h2_sv; zapis = presne pole LCD radku
 * (vstup, inst1 V 1/1, decimace/frakce, te2_geom vc. orezu T1 — jinak by patch orezu EEKO dal v HDMI radku LCD 0×0 [E]) + h2_canvas (v te2_geom). */
static void h2_prep(void)
{
    hv8_ensure();   /* HV8: hak posunu vstupu (jen HDMI, jednou) — PRED volbou sady v h2_canvas */
    for (uint32_t j = 0; j < H2_NROW; j++) {
        const uint32_t rw = (TE2R_BASE + TE2_LCD_I * 0x488u + j * 0xE8u) | 0x40000000u;   /* necachovany alias (FX41) */
        h2_seen++;
        int ok = (uint32_t)MEM(rw + 0x18u) == 640u && (uint32_t)MEM(rw + 0x1Cu) == 637u && (uint32_t)MEM(rw + 0x08u) == 1274u
                 && (uint32_t)MEM(rw + 0xD8u) == h2_key[j][4] && (uint32_t)MEM(rw + 0xE0u) == h2_yn[j]   /* HV1: + y */
                 && (j < 2u ? ((uint32_t)MEM(rw + 0xDCu) <= 300u && (uint32_t)MEM(rw + 0xD0u) == 0u) : (uint32_t)MEM(rw + 0xDCu) == h2_key[j][5])   /* HV3: x 0..300 (po navratu ceka na branu), topologie nativ */
                 && (uint32_t)MEM(rw + 0x58u) == 0u && (uint32_t)MEM(rw + 0x5Cu) == 100u && (uint32_t)MEM(rw + 0x60u) == 1920u && (uint32_t)MEM(rw + 0x64u) == 1080u;   /* HV3: okno nativ */
        for (uint32_t i = 0; i < 4u && ok; i++) if ((uint32_t)MEM(rw + 0x48u + 4u * i) != h2_key[j][i]) ok = 0;
        if (!ok || h2_n >= H2_NROW) { h2_miss++; continue; }
        const uint32_t k = h2_n;
        h2_pre[k] = ((uint32_t)MEM(rw + 0x50u) << 16) | (uint32_t)MEM(rw + 0x54u);   /* log: V pomer platna pred */
        te2s_save(rw);
        for (uint32_t i = 0; i < 4u; i++) h2_sv[k][i] = (uint32_t)MEM(rw + 0x48u + 4u * i);
        h2_rw[k] = rw; h2_n = k + 1u;
        if (j < 2u) te2_w(rw + 0x54u, 2u * (uint32_t)MEM(rw + 0x54u));   /* HV4 §5 park: V platna ÷2 PRED zvetsenim VIN (nativ 27/32 × 2276 r. = 1920 r. ⇒ preteceni
                                                                              * pri soubehu s cmd2; ÷2 ne ÷4: mezistav inst1 1/637 = 3 r. musi dat >= 1 r.) */
        te2_w(rw + 0x08u, TE2R_VIN);
        if (h4_on && j == 0u) te2_w(rw + 0x1Cu, 640u);   /* HV4: inst1 V bypass 640/640 (citatel 640 = nativ) — jeden zapis z 640/637 */
        else { te2_w(rw + 0x18u, 1u); te2_w(rw + 0x1Cu, 1u); }   /* jako radek LCD (B1477) */
        te2_w(rw + 0x34u, DSQ_DECIM); te2_w(rw + 0x40u, DSQ_NUM); te2_w(rw + 0x44u, DSQ_DEN);
        te2_geom(rw, te2_geo);   /* te2_geom vola h2_canvas */
        const uint32_t rb = ((uint32_t)MEM(rw + 0x48u) << 24) | ((uint32_t)MEM(rw + 0x4Cu) << 16) | ((uint32_t)MEM(rw + 0x50u) << 8) | (uint32_t)MEM(rw + 0x54u);
        if ((uint32_t)MEM(rw + 0x08u) == TE2R_VIN && rb == h2_post[k]) h2_rb++;   /* read-back: vstup + pomery platna */
        h2_sub++;
    }
    if (h2_n != H2_NROW) h2_bad = 1;   /* chybi HDMI radek ⇒ HDMI pasivne (H1), pripravene radky vrati bezny navrat */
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
        if (hivt_ready && !pset_armed && lv && !decl_gate()
            && (lvfix_out_lcd() == 1 || (lvfix_ext && !lvfix_ext13))) {   /* HP1: armovat jen na overenem LCD, nebo na HDMI s H2 Same as LCD (lvfix_ext13 0) */
            for (int k = 0; k < PSET_N; k++) pset_pre[k] = (uint32_t)shamem_read(pset_reg[k]);
            pset_armed = 1;
            arm_t = now ? now : 1;
            hiv_pending = 1;
        }
        /* B1460 — te2 radek (resizer 2340 -> 1274) PRED initem: projit vsech 8x8
         * radku tabulky a prepsat JEN ty s klicem X1 1x3 (640/637/1274).
         * B1434 zjistil, ze EEKO radek prebira az pri prujezdu x5 -> x1 = pri initu. */
        /* FX7: zmena pomeru v 1x3 (2.46 ⇄ 16:9, Crop mood) ⇒ prepsat ulozene radky te2 hned (EEKO je prevezme pri initu LCD cesty) */
        if (te2p_n && te2s_n && te2_geo != -2) {
            int r = fx7_ratio();
            const struct lvfix_mode *mq = lm_req();   /* 25x: cil volby Frame rate */
            if (r != te2_geo || mq != lm_te2) {
                if (mq != lm_te2) { for (uint32_t k = 0; k < h2_n; k++) if (h2_row_j(h2_rw[k]) < 2u) h4_park(h2_rw[k], h2_row_j(h2_rw[k]));   /* HV5: platno HDMI do parku PRED VIN */
                    lm_te2 = mq; for (uint32_t i = 0; i < te2s_n; i++) te2_w(te2s_rw[i] + 0x08u, TE2R_VIN); p25x_te2n++; }   /* 25x: VIN pred geometrii (+0x2C = VIN) */
                for (uint32_t i = 0; i < te2s_n; i++) te2_geom(te2s_rw[i], r);
                te2_geo = r; lcd_out = te2_lcd169(r); hist_win_tick(1); fx7_regeo++; }
            lvfix_te2m = (lm_te2 == &lm_1x3_25) ? 1u : 0u;
        }
        if (h4_req != h4_on && !RECORDING) {   /* HV5: zive prepnuti Same as LCD ↔ Fill width (menu otevrene; cmd2 az bounce crop_rec po zavreni) */
            if (h2_n && te2p_n && te2_geo != -2) h4_switch();
            else if (!h2_n) { h4_on = h4_req; h4_m = 0xFFu; }
        }
        if (te2r_run && pset_armed && !te2p_n && lv && !decl_gate()) {
            /* H0 (28.10., R10 A4): klic 640/637/1274 maji VSECHNY radky x1 (1, 0..4) — dosud se prepisovalo vsech 5 (R1 sken 8×8), ale LCD
             * cte jen (1, 4) [M FX17 „mi 10004“ 100/100]; (1,0)/(1,1) = HDMI platno 1620×1080 / 1320×880, (1,2)/(1,3) = 656×388/466.
             * [E] research_2026_10_28_vecer/emu_hdmi_h0.py (cmd2 FUN_01e17834): prepsany (1,0) ⇒ platno 1620×1911 (C0F11450 0x07760653)
             * do bufferu 1080 r. (nativ 1620×1080), (1,1) ⇒ 1320×1557; kalibrace LCD (1,4) FIRE 720×283 = kamera. ⇒ jen radek LCD. */
            {   const uint32_t ii = TE2_LCD_I, jj = TE2_LCD_J;
                    uint32_t rw = (TE2R_BASE + ii * 0x488u + jj * 0xE8u) | 0x40000000u;   /* FX41: NECACHOVANY alias — EEKO (jine jadro) cte RAM; cachovane zapisy
                                                                       * se propsaly po kouskach (radky cache 32 B) ⇒ prikaz 2 EEKO precetl roztrzeny radek (ořez novy, +0x2C.. stary)
                                                                       * ⇒ frakce 540×0 ⇒ ch5 0 radku ⇒ zasek pri startu (FX40, agent 07.10.) */
                    if ((uint32_t)MEM(rw + 0x18u) == 640u && (uint32_t)MEM(rw + 0x1Cu) == 637u
                        && (uint32_t)MEM(rw + 0x08u) == 1274u) {
                        te2s_save(rw);   /* LVFIX3: puvodni hodnoty pro navrat pri OFF */
                        lm_te2 = lm_req();   /* 25x: te2 pro cil volby (24p / 25x) */
                        te2_w(rw + 0x08u, TE2R_VIN);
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
                        te2_w(rw + 0x18u, 1u);   /* B1477: zpet 1/1 (bypass) — B1475/B1476 aktivni inst1 = ERR70 / LCD stoji */
                        te2_w(rw + 0x1Cu, 1u);
                        /* B1474: /4 (case 3, mocnina 2) misto /3 (case 2, Canon nikdy
                         * nepouziva) — od B1467 ma prava ~25 % sirky nulovou chromu
                         * (overlay) + ruzovy sum na hranici. EEKO FUN_01e05328:
                         * 0=1:1 1=/2 2=/3 3=/4 4=/8 5=/16 9=x2. 2340/4 = 585 * 32/39 = 480. */
                        te2_w(rw + 0x34u, DSQ_DECIM);   /* B1524 (bylo 1 = /2). B1478 DIAGNOSTIKA: /2 nativni (B1477 /4 + 3/4 = overlay zustal).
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
                        te2_w(rw + 0x40u, DSQ_NUM);
                        te2_w(rw + 0x44u, DSQ_DEN);
                        { int r = fx7_ratio(); te2_geom(rw, r); te2_geo = r; lcd_out = te2_lcd169(r); }   /* FX23: vystup 720 ⇒ okno 720. FX22: okno histogramu = sirka vystupu orezove cesty (FX21: maska 0x80 = histogram, okno 720 > vystup 714) */   /* FX6 T1 / FX7 T2 */
                        hist_win_tick(1);   /* B1526: okno histogramu uvnitr vystupu PRED initem */
                        if ((uint32_t)MEM(rw + 0x08u) == TE2R_VIN) te2p_rows++;   /* read-back */
                        lvfix_te2m = (lm_te2 == &lm_1x3_25) ? 1u : 0u;   /* 25x */
                        if (!te2r_row) te2r_row = rw;
                        if (h2_on) h2_prep();   /* H2: HDMI radky (1,0..3) touz sadou + pomery platna (te2_geo uz plati) */
                    }
                }
            te2p_n++; te2p_t = now ? now : 1;
            if (te2r_row) {   /* FX6: patch az s orezem v te2 (pred initem cest) */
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
    { uint32_t su = p84_sub; for (int k = 0; k < PSET_N; k++) su += pset_subn[k]; tl_sub[i] = su; }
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
             | ((IS13V((uint32_t)shamem_read(0xC0F06804u))) << 8);
    tl_n = i + 1;
}
/* B1486 — MERIC CPU (ML tskmon, CONFIG_TSKMON na 5D3). User: „nedrti nam tam neco
 * CPU?" Profiler dal volny cas nativne ~61 %, v HORI2 ~23 %. Kazdych 500 ms:
 * celkova zatez (tskmon_update_loads, promile), 6 nejnarocnejsich tasku (us)
 * a pocty volani nasich hooku ⇒ 025_CPU.txt (zapisuje POLL). */
typedef struct { uint32_t absolute, relative, absolute_avg, relative_avg, microseconds; } cd_tl_t;
static void cpu_sample(uint32_t now)
{
    return;
}
/* B1516 — LOVEC RUZOVEHO SUMU. Snimek LCD z B1514 byl cisty ⇒ sum jen problikava. Task (nizka prio)
 * nasnima 40 snimku LCD po ~70 ms; v kazdem po 16-radkovych pasech spocita „ruzove" body
 * (U i V > lokalni prumer pasu o 10+, chroma int8), a nejhorsi snimek si zkopiruje. Zapis v pollu. */
/* B1518 — kde pas vznika: RAW (capture 0x4D31A000, 3640 B/r.) r. 1250..1549 = prumer+rozptyl bajtu (64 vzorku),
 * develop A (DEVA_BASE) a B (0x54000000), 3808 B/r., r. 1280..1459 = ruzove body (U,V int8 > 8). */

/* B1521 — BLACK BARS: vystup LCD vetve je ~287 r., Canon ho vystredi, ale horni/dolni pas display bufferu
 * nikdo neprepisuje ⇒ zustava stary obraz („VRAM artefakty", Bilal je taky cisti). Po vstupu do 1x3
 * (a znovu po 1 a 3 s) vyplnit radky mimo obraz ve vsech 4 display bufferech cernou (UYVY, chroma int8 0). */
/* B1527: HW desqueeze (B1526) zije ⇒ cerne pruhy = vynulovat radky mimo obraz ve 4 display bufferech (UK5: drive paka bars_on_cfg 1, kit „Black bars fill“) */
static volatile uint32_t bars_since = 0, bars_step = 0;   /* bars_n deklarovan u HISTWIN (B1527) */
static volatile uint32_t bars_t0 = 0, bars_dur = 0;   /* FX51: kdy a jak dlouho CPU mazalo pruhy (hlidac zviseni Shreku) */
static void bars_clear(uint32_t out)   /* out = radky obrazu (vystup LCD vetve, Canon ho vystredi); FIRE pres bars_fill, C169 / HFR60 pres nat_bars_tick */
{
    if (ho_ext) { ho_bars++; return; }   /* H1: 4 pevne buffery jsou LCD (720×480); na externim vystupu muze byt pamet jinak pouzita (R10 HC2) */
    uint32_t t_in = (uint32_t)get_ms_clock();
    static const uint32_t db[4] = { 0x47000000u, 0x470AF000u, 0x4715E000u, 0x4B546800u };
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
static void bars_fill(void) { bars_clear(HW_OUT); }   /* FIRE: radky obrazu (B1524 DSQ_DIV) */
/* PL40: pruhy mazat EDMAC kopii z cerne plochy (rychle) a po kazde zmene (start/reinit LV, zavreni menu, konec prehravace)
 * hned 1,5 s kazdych 50 ms — jinak po reinitu ~0,3–2 s problikl v pruzich obsah od Canonu. */
void *edmac_copy_rectangle_adv(void *dst, void *src, int src_width, int src_x, int src_y, int dst_width, int dst_x, int dst_y, int w, int h);
static uint8_t *bars_blk = 0; static volatile uint32_t bars_burst_until = 0;
static volatile uint32_t bars_bi = 0;
static void bars_burst(uint32_t now) { bars_bi = 0; bars_burst_until = (now ? now : 1u) + 1500u; }
static void bars_fill_fast(void)
{
    bars_fill(); return;
}
static void bars_tick(uint32_t now)
{
    if (!lvfix_on) return;   /* LVFIX3 prepinac */
    if (!pset_armed) return;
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
/* RC2 (user 31.10.: overlay se prerusuje focus boxem / startem, nase kresleni ma byt jen v zivem LV): fatalni hlaska jadra (debug.c ml_fatal_step) je
 * cela cerna obrazovka — zadny nas BMP zasah (masky, cary, Saving, a1 kryt, intro) ji nesmi prekreslit ani smazat (COLOR_EMPTY = pruhledne = zive LV skrz). */
extern volatile int __attribute__((weak)) ml_fatal_state;
#define FATAL_UP (&ml_fatal_state && ml_fatal_state)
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
    int want = rl_on && !fit169 && lvfix_on && pset_armed && lv && lv_dispsize == 1 && !ps.on && !bs_active && eeko_crop_on && te2_geo == 3 && lcd_out
            && !(gd1_msk && gd1_on && gd1_rect && get_global_draw());   /* FX62: pri Fit zaznam = cely obraz ⇒ bez car */   /* FX299: s GD ramecek zaznamu kresli ML */
    if (gui_menu_shown() || FATAL_UP) { rl_drawn = 0; return; }   /* menu si BMP prekresli samo; RC2: pri fatalni hlasce nic */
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
            && te2_geo != 3   /* FX7: pri orezu 16:9 obraz pres celou sirku ⇒ bez masky */
            && !c13x_of(lm_te2, te2_geo)   /* 13X: 2.39 / 2.35 orezem te2 ⇒ LCD = jen zaznam, maska netreba */
            && !(gd1_msk && gd1_on && gd1_rect && get_global_draw());   /* FX299: s GD masku kresli ML (cerna + zrcadlo 0x80) */
    if (gui_menu_shown() || FATAL_UP) { msk_drawn = 0; return; }   /* menu si BMP prekresli samo; RC2: pri fatalni hlasce nic */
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
/* FX68: hlidac karty je v souboru az za ctl_task */
/* FX79 (10.10., dioda trva i se zdravou SD): OSA VYPNUTI z rl_task (prezije deinit modulu — ctl_task konci na prod_task_stop, proto FX68
 * po deinitu nic nevidi). Kdyz fotak zije >= 6 s po vypinaci: casy vypinac → shutreq → lvfix deinit in/out, stav LV/GUI, ASIF/SoundDev/AudioIC
 * (prehravac AU1 pouziva DAC), SD ovladac, tabulka uloh (stav/cekani). Jen DBG Card guard, cely soubor ML/LOGS/SHUTSEQ.TXT. */
/* ═══ HFR60 (02.11.2026, memory research_2026_11_02_hfr60/SYNTEZA.md) — INIT CAST ZMENSENE SADY pro Crop mood 3x3 45 / 48 / 50 / 59.94 v Canon 1080p ═══
 * crop_rec (radek cm_frt s dev) pise per-snimkove klice v pair listech (6804, 08184, PSET, x4, DSET, casovace, HEAD3/HEAD4) a vynucuje 08B64/37AD0/08B6C/2E03C
 * pri seznamu rezimu; tady je zbytek koherentni sady, kterou FIRE (1x3) dela pri initu cesty — stejne mechanismy, jen mensi cisla, BEZ 1x3 casti
 * (relokace developu, vlastni Hiv-V, desqueeze, orez EEKO, cekani na RAW): Canon buffery (1280 r.) i Hiv tabulka (1318 r.) jsou nadmnozina.
 *   SSLT stin S+0x1C 1280 → dev + 6 (B1463)  · slot SSDEV k1 V rada → dev (B1425/B1438; [E] analysis_hfr60/emu_hfr60.py 0 assertu, zivy slot = ROM k1 [M HFRR])
 *   EngDrvOut / EDO pri initu (mimo REC) pres crop_hfr_key (tytez klice jako pair listy) · te2 LCD (1,4): +0x08 = dev, inst1 V 1/1 (bypass jako FIRE B1477),
 *   decim/frakce nativni ⇒ LCD 720 × dev·3/8 [E] · okno histogramu (0, 0, 720, LCD − 1) (B1525/B1526: okno mimo vystup ⇒ IRQ 0x80 neprijde ⇒ LCD stoji).
 * Hradla: hooky jen kdyz crop_rec radek BEZI (crop_hfr_run) a zivy 6804 = cteni radku v x1 (pair list commitne 6804 pred SSLT hookem, R007);
 * te2 + okno se pripravi pro CIL (crop_mood_hfr(5)) v bezicim LV pred re-initem (jako 25x / FIRE PL82) a vrati se, jakmile cil neni radek dev;
 * lvfix_te2h = dev potvrzeny read-backem — crop_rec bez nej radek dev nezachyti (pojistka ⇒ 40p). Za REC nic, po vypinaci nic (ctl_task). */
extern volatile uint32_t __attribute__((weak)) crop_hfr_run;   /* crop_rec: bezici radek dev << 16 | r6804hi, 0 = zadny */
extern uint32_t crop_hfr_key(uint32_t reg, uint32_t v) __attribute__((weak));
volatile uint32_t lvfix_hfr_ok = 1;   /* export (crop_rec): lvfix umi init sadu HFR60 (LV fix ON, bez HDMI / AV, bez cam_dump); 1 uz pred 1. tikem ctl_task
                                      * (poradi initu modulu neni dane: crop_rec cm_sync pri initu) — radek dev stejne nezachyti bez te2 (pojistka lvfix_te2h ⇒ 40p) */
#define NAT_HFR  1u
#define NAT_C169 2u
static volatile uint32_t nat_own = 0;   /* C169: vlastnik te2 (1,4) v nativu 3x3 — 0 nikdo, NAT_HFR (hfr_tick), NAT_C169 (c169_tick); prevezme jen ten, kdo najde 0 */
volatile uint32_t lvfix_te2h = 0;     /* export (crop_rec): dev, pro ktery jsou te2 LCD + okno histogramu pripravene (0 = nativ) */
static uint32_t hfr_sh[0x11Cu / 4u];  /* stin SSLT deskriptoru (Canon z nej hned memcpy do 0x567C8) */
static volatile uint32_t hfr_sl_n = 0, hfr_sl_v = 0, hfr_sd_n = 0, hfr_sd_pre = 0, hfr_sd_post = 0, hfr_sd_bad = 0, hfr_eng_n = 0, hfr_edo_n = 0;
static volatile uint32_t hfr_te2_n = 0, hfr_te2_rest = 0, hfr_te2_bad = 0, hfr_hw_n = 0, hfr_hw_rest = 0, hfr_hw_bad = 0, hfr_hw_have = 0;
static uint32_t hfr_te2_rw = 0, hfr_te2_o[3], hfr_hw_ctx = 0, hfr_hw_o[4];
static inline uint32_t hfr_run(void) { return &crop_hfr_run ? crop_hfr_run : 0u; }
static inline int hfr_live(uint32_t run) { return run && lv_dispsize == 1 && (uint32_t)shamem_read(0xC0F06804u) == (((run & 0xFFFFu) << 16) | 0x11Bu); }
static void hfr_sslt(uint32_t *regs)   /* z sslt_hook_b (FUN_00344BD0 pri initu cesty x1) */
{
    const uint32_t run = hfr_run();
    if (!hfr_live(run)) return;
    const uint32_t a = regs[0];
    if (!a || (a & 3u)) return;
    const volatile uint32_t *p = (const volatile uint32_t *)a;
    if (p[0x1Cu / 4u] != 1280u) return;   /* klic: nativni x1 deskriptor (ROM 0x95C75C = 1280 [M]) */
    for (uint32_t k = 0; k < 0x11Cu / 4u; k++) hfr_sh[k] = p[k];
    hfr_sh[0x1Cu / 4u] = (run >> 16) + 6u;   /* SSLT = dev + 6 (32 × k) */
    regs[0] = (uint32_t)hfr_sh; hfr_sl_n++; hfr_sl_v = hfr_sh[0x1Cu / 4u];
}
static void hfr_ssd(uint32_t *regs)   /* z ssd_hook (SSDEV develop deskriptor 0x1F0 pri initu) */
{
    const uint32_t run = hfr_run();
    if (!hfr_live(run)) return;
    uint32_t h1 = 0, h2 = 0, h = ssd_handle(regs[4], &h1, &h2);
    if (!h) { hfr_sd_bad++; return; }
    const uint32_t d = h + 8u, v = run >> 16, rec = v + 6u;   /* rec = SSLT = ceil16(v + 6) (k1) */
    if ((uint32_t)MEM(d + 0x144u) != SSD_NAT_V) return;   /* klic: nativni slot k1 (1274) */
    hfr_sd_pre = (uint32_t)MEM(d + 0x144u);
    MEM(d + 0x144u) = v; MEM(d + 0x164u) = v; MEM(d + 0x188u) = rec - 6u;
    for (uint32_t i = 0, r = rec; i < 5u; i++, r >>= 1) MEM(d + 0x44u + i * 0x34u) = r << 16;   /* pyramida V, lo16 0 */
    MEM(d + 0x178u) = ((rec >> 1) << 16) | ((uint32_t)MEM(d + 0x178u) & 0xFFFFu);   /* B1438: +0x178 hi = rec/2 */
    hfr_sd_post = (uint32_t)MEM(d + 0x144u); hfr_sd_n++;   /* read-back */
}
static inline int hfr_blk(uint32_t r) { const uint32_t bk = r & 0xFFFFF000u; return bk == 0xC0F06000u || bk == 0xC0F07000u || bk == 0xC0F08000u || bk == 0xC0F2E000u || bk == 0xC0F37000u || bk == 0xC0F38000u || bk == 0xC0F42000u; }
static void hfr_eng(uint32_t *regs)   /* _EngDrvOut (reg, val) — jen mimo REC (obalka engio_hook) */
{
    if (!hfr_run() || !&crop_hfr_key || !hfr_blk(regs[0]) || !hfr_live(hfr_run())) return;
    const uint32_t v = crop_hfr_key(regs[0], regs[1]);
    if (v != regs[1]) { regs[1] = v; hfr_eng_n++; }
}
static void hfr_edo(uint32_t *regs)   /* EngDrvOuts (base, buf, n) — jen mimo REC (obalka edo_hook) */
{
    if (!hfr_run() || !&crop_hfr_key) return;
    const uint32_t base = regs[0], cnt = regs[2]; uint32_t *b = (uint32_t *)regs[1];
    if (!b || ((uint32_t)b & 3u) || !cnt || cnt > 256u || !hfr_blk(base) || !hfr_live(hfr_run())) return;
    for (uint32_t i = 0; i < cnt; i++) { const uint32_t v = crop_hfr_key(base + 4u * i, b[i]); if (v != b[i]) { b[i] = v; hfr_edo_n++; } }
}
static void hfr_hist(uint32_t lcd)   /* okno histogramu Canonu (ctx MEM(0x2D30C) + 0xA0) uvnitr vystupu LCD (jako hist_win_tick FIRE) */
{
    const uint32_t c = MEM(0x2D30Cu);
    if (c < 0x1000u || c > 0x20000000u) { hfr_hw_bad++; return; }
    volatile uint32_t *w = (volatile uint32_t *)(c + 0xA0u);
    const uint32_t nw[4] = { 0u, 0u, 720u, lcd - 1u };
    if (w[0] == nw[0] && w[1] == nw[1] && w[2] == nw[2] && w[3] == nw[3]) return;
    if (!hfr_hw_have) {
        if (w[2] != 0x2D0u || w[3] > 480u) { hfr_hw_bad++; return; }   /* jen z Canonova okna (ne cizi stav) */
        for (int i = 0; i < 4; i++) hfr_hw_o[i] = w[i];
        hfr_hw_ctx = c; hfr_hw_have = 1;
    }
    for (int i = 0; i < 4; i++) w[i] = nw[i];
    hfr_hw_n++;
}
static int hfr_hist_ok(uint32_t lcd)
{
    const uint32_t c = MEM(0x2D30Cu);
    if (!hfr_hw_have || c != hfr_hw_ctx) return 0;
    const volatile uint32_t *w = (const volatile uint32_t *)(c + 0xA0u);
    return w[0] == 0u && w[1] == 0u && w[2] == 720u && w[3] == lcd - 1u;
}
static void hfr_hist_rest(void)
{
    if (!hfr_hw_have) return;
    volatile uint32_t *w = (volatile uint32_t *)(hfr_hw_ctx + 0xA0u);
    for (int i = 0; i < 4; i++) w[i] = hfr_hw_o[i];
    hfr_hw_have = 0; hfr_hw_rest++;
}
static int hfrh_can(void);   /* HFR60-H (definice u C169-H): na HDMI 1080 radek (1,0) misto (1,4) */
static uint32_t hfrh_tick(uint32_t tgt);
static void hfr_tick(void)   /* ctl_task 20×/s: schopnost + te2 LCD a okno histogramu pro CIL; za REC beze zmeny (sada klipu) */
{
    const int hh = hfrh_can();
    lvfix_hfr_ok = ((lvfix_cfg && !lvfix_ext && !lvfix_blocked) || hh) ? 1u : 0u;
    if (RECORDING) return;
    const uint32_t tga = (lvfix_hfr_ok && &crop_mood_hfr) ? (uint32_t)crop_mood_hfr(5) : 0u;
    const uint32_t th = hfrh_tick(hh ? tga : 0u);   /* HFR60-H: dev pripraveny na (1,0) + okno (0 = ne); bez HDMI nic */
    const uint32_t tgt = hh ? 0u : tga;   /* LCD (1,4) jen bez HDMI (na HDMI vraci pripadnou LCD sadu) */
    const uint32_t rw = (TE2R_BASE + TE2_LCD_I * 0x488u + TE2_LCD_J * 0xE8u) | 0x40000000u;   /* necachovany alias (FX41) */
    if (tgt) {
        if (!hfr_te2_rw) {   /* prevzeti jen z NATIVNIHO radku (FIRE ho mezitim vraci lvfix_off_tick) a jen bez jineho vlastnika (C169 vraci c169_tick) */
            if (nat_own) { lvfix_te2h = 0; return; }
            if ((uint32_t)MEM(rw + 0x08u) != 1274u || (uint32_t)MEM(rw + 0x18u) != 640u || (uint32_t)MEM(rw + 0x1Cu) != 637u) { hfr_te2_bad++; lvfix_te2h = 0; return; }
            hfr_te2_o[0] = 1274u; hfr_te2_o[1] = 640u; hfr_te2_o[2] = 637u; hfr_te2_rw = rw; nat_own = NAT_HFR;
        }
        if ((uint32_t)MEM(rw + 0x08u) != tgt || (uint32_t)MEM(rw + 0x18u) != 1u || (uint32_t)MEM(rw + 0x1Cu) != 1u) {
            te2_w(rw + 0x18u, 1u); te2_w(rw + 0x1Cu, 1u); te2_w(rw + 0x08u, tgt); hfr_te2_n++; }
        const uint32_t lcd = (tgt >> 1) * 3u / 4u;   /* [E] 1018 ⇒ 381, 954 ⇒ 357, 890 ⇒ 333, 698 ⇒ 261 */
        hfr_hist(lcd);
        lvfix_te2h = ((uint32_t)MEM(rw + 0x08u) == tgt && (uint32_t)MEM(rw + 0x18u) == 1u && (uint32_t)MEM(rw + 0x1Cu) == 1u && (hfr_hist_ok(lcd) || (!lv && hfr_hw_have))) ? tgt : 0u;   /* LV stoji (Canon menu): okno zustava z drivejska */
    } else if (hfr_te2_rw) {   /* cil uz neni radek dev ⇒ vratit (okno histogramu az s te2: nativni okno 37..441 by bylo mimo maly vystup) */
        hfr_hist_rest();
        te2_w(hfr_te2_rw + 0x08u, hfr_te2_o[0]); te2_w(hfr_te2_rw + 0x18u, hfr_te2_o[1]); te2_w(hfr_te2_rw + 0x1Cu, hfr_te2_o[2]);
        hfr_te2_rw = 0; hfr_te2_rest++; lvfix_te2h = 0; nat_own = 0;
    } else { if (hfr_hw_have && !nat_own) hfr_hist_rest(); lvfix_te2h = 0; }   /* C169: okno drzi c169 (sdileny stav hfr_hw_*) */
    if (hh) lvfix_te2h = th;   /* HFR60-H: crop_rec bere radek dev jen s lvfix_te2h == dev */
}
static int hfr_text(char *b, int n)   /* KONFIG a LVR: radek + citace (jen RAM) */
{
    const int run = (int)hfr_run(), ab = &crop_mood_hfr ? crop_mood_hfr(2) : 0, h34 = &crop_mood_hfr ? crop_mood_hfr(3) : 0;
    return snprintf(b, n, "HFR60 cil dev %d | bezi dev %d cteni 0x%x A %d B %d HEAD3 0x%x HEAD4 0x%x | lvfix ok %d te2h %d: SSLT stin %d (S+0x1C %d) slot %d (%d -> %d, bad %d) EngDrvOut %d EDO %d te2 %d/%d/%d hist %d/%d/%d | crop_rec klice %d x4 %d pojistka 40p %d",
                    &crop_mood_hfr ? crop_mood_hfr(5) : -1, run >> 16, run & 0xFFFF, ab >> 16, ab & 0xFFFF, h34 >> 16, h34 & 0xFFFF,
                    (int)lvfix_hfr_ok, (int)lvfix_te2h, (int)hfr_sl_n, (int)hfr_sl_v, (int)hfr_sd_n, (int)hfr_sd_pre, (int)hfr_sd_post, (int)hfr_sd_bad, (int)hfr_eng_n, (int)hfr_edo_n,
                    (int)hfr_te2_n, (int)hfr_te2_rest, (int)hfr_te2_bad, (int)hfr_hw_n, (int)hfr_hw_rest, (int)hfr_hw_bad,
                    &crop_mood_hfr ? crop_mood_hfr(7) : -1, &crop_mood_hfr ? crop_mood_hfr(8) : -1, &crop_mood_hfr ? crop_mood_hfr(9) : -1);
}

/* ═══ C169 (02.11.2026, memory research_2026_11_02_3x3crop/R1_SYNTEZA.md) — Crop mood 3x3 1080p 16:9 (radky bez dev 23.976 / 25 / 40): SKUTECNY OREZ NAHLEDU ═══
 * User 02.11. (test FX473): Canon 16:9 pruhy = „simulovany“ orez ⇒ LCD ukazuje jen radky zaznamu, nad / pod cerno; Canon pruhy jen jako volba ui.cbars.
 * Nativni cteni, develop, inst1, platno i zaznam beze zmeny. LCD radek te2 (1,4): orez na radky zaznamu (develop 96..1175 = RAW 133..1212; develop = RAW − 37,
 * GL4 lvplay [M 60×]) + H frakce 90/119 (orez bere vstupni EDMAC 1904 px jako FIRE T1) a TYZ patch EEKO jako FIRE (FX6 + FX25) ⇒ LCD 720×405 na r. 37..441
 * [E analysis_3x3crop/emu_3x3crop.py: 0 assertu, 11930 00600000, 11934 0497076F, 110C0 0x15, 11590 021B03B7, 04010 019405A0]; svisly orez s y0 ≠ 0 pouziva
 * sam Canon v x10 (te2 (6,x) 288,192,578,385 [K]). V 3/4 nativni (11308 beze zmeny), platno (HD buffer) beze zmeny [E].
 * Poradi [E]: patch nad nativnim radkem = LCD 0×0, orez bez patche = 726 px ⇒ zapnout: orez + read-back → patch; vypnout: patch (FX40 duvod 7) → orez zpet.
 * Vlastnik: patch c169_own (FIRE cesty ho nevraci), te2 (1,4) nat_own (s HFR60), okno histogramu = sdileny stav hfr_hw_* (vystup 405 ⇒ (0,0,720,404), B1525).
 * Pole LCD v te2 cte EEKO jen v cmd2 (init) [K] ⇒ zapis z ctl_task pred bounce (pravidlo 7, jako FIRE PL82 / HFR60); crop_rec ceka na lvfix_c169 pred zoom bounce.
 * Za REC nic, po vypinaci nic (ctl_task FX100). Init bez zoom bounce crop_rec (start LV) ⇒ 1 reinit LVG_BOOT 0x169 po 1,5 s. Zasek ch5 (fx8_step) ⇒ c169_lreq. */
#define C169_Y0  96u           /* prvni radek zaznamu v developu (RAW 133 − 37) */
#define C169_H   1080u         /* radky zaznamu 16:9 */
#define C169_W   1904u         /* sirka vstupu orezu = te2 +0x00 nativ (vstupni EDMAC) */
#define C169_OUT 405u          /* vyska LCD vystupu [E] = 1080 / 2 · 3/4 */
#define C169_SIG 0x021B03B7u   /* C0F11590 po initu s orezem [E]; shamem_read LCD vetve = emulace v 18/18 archivnich radcich LAD [M] */
extern int __attribute__((weak)) crop_mood_c169(void);   /* crop_rec: 1 = Crop mood 3x3 16:9 s radkem bez dev (bez prepisu prehravace) */
static int lvg_bounce(int src, uint32_t why, int nat);
static volatile int __attribute__((used, section(".data"))) c169_cfg = 1;   /* runtime hradlo (debug kit „3x3 16:9 real crop“), neuklada se */
volatile uint32_t lvfix_c169 = 0;      /* export (crop_rec cm_c169_wait): 1 = te2 + patch + okno pripravene */
volatile uint32_t lvfix_c169_ok = 1;   /* export (crop_rec): C169 povolen (cfg, LV fix ON, EEKO patch, bez HDMI / AV, bez pojistky); 1 uz pred 1. tikem jako lvfix_hfr_ok */
static const uint8_t c169_fo[6] = { 0x20, 0x24, 0x28, 0x2C, 0x38, 0x3C };   /* orez x, y, w, h + H frakce */
static const uint32_t c169_val[6] = { 0u, C169_Y0, C169_W, C169_H, 90u, 119u };
static uint32_t c169_sv[6];            /* nativni hodnoty tychz poli */
static uint32_t c169_mm[5];            /* MMIO pri poslednim overeni initu: 11930 11934 110C0 11590 04010 */
static volatile uint32_t c169_seen = 0, c169_sub = 0, c169_rb = 0, c169_miss = 0, c169_bad = 0, c169_rest = 0, c169_init = 0, c169_bn = 0, c169_ladn = 0, c169_vyp = 0;
static volatile uint32_t c169_app = 0, c169_wt = 0, c169_nb = 0, c169_dis = 0, c169_lad_t = 0, c169_lreq = 0, c169_logn = 0;
static inline uint32_t c169_rw(void) { return (TE2R_BASE + TE2_LCD_I * 0x488u + TE2_LCD_J * 0xE8u) | 0x40000000u; }   /* necachovany alias (FX41) */
static int c169_rb_ok(void)
{
    const uint32_t rw = c169_rw();
    for (int k = 0; k < 6; k++) if ((uint32_t)MEM(rw + c169_fo[k]) != c169_val[k]) return 0;
    return 1;
}
static uint32_t nat_out(void)   /* vyska LCD vystupu nativni sady se zmensenym obrazem (C169 / HFR60), 0 = cely 720×480 */
{
    if (c169_own && c169_app) return C169_OUT;
    const uint32_t run = hfr_run();
    if (nat_own == NAT_HFR && lvfix_te2h && hfr_live(run) && (run >> 16) == lvfix_te2h) return (lvfix_te2h >> 1) * 3u / 4u;   /* [E] 1018 ⇒ 381 … 698 ⇒ 261 */
    return 0u;
}
int lvfix_raw_partial(void);   /* BLK1 (nize) */
static int c169_text(char *b, int n)   /* KONFIG, LVR a udalosti (jen RAM) */
{
    return snprintf(b, n, "C169 3x3 16:9 real crop cfg %d mozno %d cil %d vlastnik %d nat %d | seen %d sub %d rb %d miss %d bad %d navrat %d | patch %x/%x/%x on %d | okno %d"
                    " | init %d (11930 %x 11934 %x 110C0 %x 11590 %x 04010 %x) bounce %d LAD %d vyp %d | K4 N %d Z %d zasahu %d (a %d b %d c %d) ok %d fail %d rad40 %d | BLK1 40p %d",
                    c169_cfg, (int)lvfix_c169_ok, (&crop_mood_c169 && crop_mood_c169()) ? 1 : 0, (int)c169_own, (int)nat_own,
                    (int)c169_seen, (int)c169_sub, (int)c169_rb, (int)c169_miss, (int)c169_bad, (int)c169_rest,
                    (unsigned)MEM(EEKO_CROP_A), (unsigned)MEM(EEKO_L1_A), (unsigned)MEM(EEKO_L2_A), eeko_crop_on, (c169_own && hfr_hist_ok(C169_OUT)) ? 1 : 0,
                    (int)c169_init, (unsigned)c169_mm[0], (unsigned)c169_mm[1], (unsigned)c169_mm[2], (unsigned)c169_mm[3], (unsigned)c169_mm[4],
                    (int)c169_bn, (int)c169_ladn, (int)c169_vyp,
                    (int)K4_N, (int)K4_Z, (int)lvfix_k4[0], (int)lvfix_k4[3], (int)lvfix_k4[4], (int)lvfix_k4[10], (int)lvfix_k4[1], (int)lvfix_k4[2], (int)lvfix_k4[11], lvfix_raw_partial());   /* K4, BLK1 */
}
static void c169_log(uint32_t now, const char *what)   /* udalost do BOOTFIX (max 32 za zapnuti, jen pres fio_ok, ne po vypinaci) */
{
    if (c169_logn >= 32u || fx_pwr_ev || !fio_ok()) return;
    FILE *f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT"); if (!f) return;
    c169_logn++;
    const uint32_t rw = c169_rw();
    char b[640];
    int n = snprintf(b, sizeof(b), "t=%d C169 %s | te2 %x: +20 %d +24 %d +28 %d +2C %d +38 %d +3C %d | 6804 %x disp %d ch5 %x | ", (int)now, what, (unsigned)rw,
                     (int)MEM(rw + 0x20u), (int)MEM(rw + 0x24u), (int)MEM(rw + 0x28u), (int)MEM(rw + 0x2Cu), (int)MEM(rw + 0x38u), (int)MEM(rw + 0x3Cu),
                     (unsigned)shamem_read(0xC0F06804u), (int)lv_dispsize, (unsigned)MEM(0xC0F04508u));
    if (n > (int)sizeof(b) - 2) n = (int)sizeof(b) - 2;
    n += c169_text(b + n, (int)sizeof(b) - 2 - n);
    if (n > (int)sizeof(b) - 2) n = (int)sizeof(b) - 2;
    b[n++] = '\n';
    FIO_WriteFile(f, b, n); FIO_CloseFile(f);
}
static int c169_on(uint32_t now)   /* prevzeti nativniho radku (1,4) ⇒ orez + read-back ⇒ patch; 1 = ozbrojeno */
{
    const uint32_t rw = c169_rw();
    c169_seen++;
    if ((uint32_t)MEM(rw + 0x00u) != C169_W || (uint32_t)MEM(rw + 0x08u) != 1274u || (uint32_t)MEM(rw + 0x18u) != 640u || (uint32_t)MEM(rw + 0x1Cu) != 637u
        || MEM(rw + 0x20u) || MEM(rw + 0x24u) || MEM(rw + 0x28u) || MEM(rw + 0x2Cu) || (uint32_t)MEM(rw + 0x38u) != 3u || (uint32_t)MEM(rw + 0x3Cu) != 4u) { c169_miss++; return 0; }   /* klic = nativ 3x3 1080p (preset_g_state2 = M0 [M]) */
    for (int k = 0; k < 6; k++) { c169_sv[k] = (uint32_t)MEM(rw + c169_fo[k]); te2_w(rw + c169_fo[k], c169_val[k]); }
    if (!c169_rb_ok()) { for (int k = 0; k < 6; k++) te2_w(rw + c169_fo[k], c169_sv[k]); c169_bad++; return 0; }
    c169_rb++;
    eeko_crop_patch(1);
    if (!eeko_crop_on) { for (int k = 0; k < 6; k++) te2_w(rw + c169_fo[k], c169_sv[k]); c169_bad++; return 0; }   /* slova EEKO necista ⇒ orez bez patche nenechat (726 px [E]) */
    c169_own = 1; nat_own = NAT_C169; c169_sub++; c169_app = 0; c169_wt = now | 1u; c169_nb = 0; c169_ladn = 0; c169_lreq = 0;
    return 1;
}
static void c169_off(void)   /* patch pryc (FX40 duvod 7) ⇒ orez te2 zpet ⇒ okno histogramu zpet (obracene poradi = LCD 0×0 [E]) */
{
    fx40_why = 7; eeko_crop_patch(0);   /* fx40_te2_restore nic (te2_geo −2 mimo FIRE); citac FX40 = okno LAD-OFF jako u FIRE */
    const uint32_t rw = c169_rw();
    for (int k = 0; k < 6; k++) te2_w(rw + c169_fo[k], c169_sv[k]);
    hfr_hist_rest();
    c169_own = 0; c169_app = 0; nat_own = 0; lvfix_c169 = 0; c169_lreq = 0; c169_rest++;
}
/* ═══ C169-H (05.11.2026 noc, user: prehravac na HDMI „vse co na LCD“ + galerie 16:9; memory research_2026_11_05_ph/C169H_SYNTEZA.md) ═══
 * 3x3 16:9 na HDMI 1080 PRES CELOU OBRAZOVKU (na LCD to dela C169 radkem (1,4)). Na HDMI bezi radek (1,0) (mi2 0) — v nativu 3x3 1620×1080 @150,0
 * (cely 3:2 snimek; C169 LCD je na HDMI zakazany). Sada (1,0) = jen VSTUPY derivace EEKO, koherentne [E C169H_emu.py: 0 assertu, kazdy prefix poradi]:
 *  T0 (paka 1): VIN 1080 + inst1 V 640/640 + inst2 32/32 · 32/32 (bypass) + okno NV12 0,0,1920,1080 (lezi ve vystupu inst1; velikost OUT2 beze zmeny)
 *     + x 0 ⇒ platno 1920×1080 @0,0 v TOPOLOGII 0 (sirka 1920 v top. 0 cista [M FX497 vrt 2.46]); radky pasu = posun VSTUPU o 96 r. developu (hak HV8
 *     FUN_00512c14 +96·3808 B) ⇒ develop r. 96..1175 = RAW 133..1212 = zaznam 3x3 16:9 (jako C169 LCD); cteni konci 373 184 B pred koncem bufferu.
 *  T3 (paka 2, TEST): topologie 3 s NATIVNIM oknem 0,100,1920,1080 (jako Canon (1,4) HD buffer) + inst2 bypass ⇒ 1920×1080 bez posunu a bez zmeny VIN
 *     (develop r. 99,5..1174); meri, zda mez ~1792 px topologie 3 [M FX494/497] plati i s inst2 V bypass.
 * Poradi (c169h_wt): x, okno, VIN, inst1 V, D0, inst2 V, inst2 H POSLEDNI ⇒ sirka 1920 (brana C0F04010 04370F00) jen s celou sadou; navrat obracene,
 * x 150 az po nativni brane (h3_xpend, h2y_tick). Posun T0 jen kdyz brana 04370F00 a EEKO bezi z (1,0) (hv8_tick); navrat: posun 0 atomicky s vlastnikem
 * PRED vracenim VIN (posun s VIN 1274 = cteni 96 r. za koncem bufferu). Patch orezu EEKO musi byt VYP (radek bez orezu LCD + patch = LCD vetev 0×0 [E]).
 * Okno histogramu Canonu na HDMI (0,84,1620,911 [M FX488]) lezi v 1920×1080 ⇒ beze zmeny. Zapis jen z ctl_task pred restartem LV (pravidlo 7: crop_rec
 * ceka na lvfix_c169 a restartuje LV pri zmene crop_mood_c169; prehravac pres crop_mood_play 2 | 0x2000). Za REC nic, po vypinaci nic (ctl_task). */
#define C169H_SHIFT (96u * 3808u)   /* T0: posun vstupu = 96 r. × roztec 1904 px (0x59400 B, zarovnani 32 B) */
#define C169H_GATE  0x04370F00u     /* C0F04010 platna 1920×1080 (na (1,0) jen cilova sada; nativ 04370CA8 [M]) */
#define C169H_NW    7
static volatile int __attribute__((used, section(".data"))) c169h_cfg = 1;   /* paka (debug kit „3x3 16:9 on HDMI“): 0 VYP (= FX505), 1 T0, 2 T3 test; neuklada se; FX524: vychozi 1 (overeno FX507/509 [M]; drive po kazdem zapnuti 3x3 16:9 na HDMI = cely 3:2 — research_2026_11_07_hdmi_rest K1) */
volatile uint32_t lvfix_c169h = 0;   /* export (lvplay): 1 T0 / 2 T3 = sada (1,0) zapsana a vlastnena ⇒ obraz HDMI = pas 16:9 pres celou obrazovku; 0 = nativ */
static volatile uint32_t c169h_own = 0, c169h_live = 0, c169h_livn = 0, c169h_dis = 0, c169h_wt0 = 0, c169h_nb = 0, c169h_logn = 0;
static volatile uint32_t c169h_seen = 0, c169h_sub = 0, c169h_rb = 0, c169h_miss = 0, c169h_bad = 0, c169h_rest = 0, c169h_hookf = 0, c169h_bn = 0;
static const uint16_t c169h_wt[C169H_NW][4] = {   /* { offset, nativ, T0, T3 } v poradi ZAPNUTI (navrat obracene) */
    { 0xDCu,  150u,    0u,    0u },   /* x (per snimek): nativ 1620 na x 0 se vejde; zpet 150 az po nativni brane */
    { 0x5Cu,  100u,    0u,  100u },   /* okno NV12 y: 0,0,1920,1080 ⊆ vystup inst1 1080 i 1280 r. */
    { 0x08u, 1274u, 1080u, 1274u },   /* VIN */
    { 0x1Cu,  637u,  640u,  637u },   /* inst1 V bypass 640/640 (citatel 640 = nativ) */
    { 0xD0u,    0u,    0u,    3u },   /* topologie platna */
    { 0x50u,   27u,   32u,   32u },   /* inst2 V bypass 32/32 */
    { 0x48u,   27u,   32u,   32u } }; /* inst2 H bypass 32/32 — POSLEDNI */
static inline uint32_t c169h_rw(void) { return (TE2R_BASE + TE2_LCD_I * 0x488u) | 0x40000000u; }   /* radek (1,0), necachovany alias */
static inline int c169h_row10(void) { return *(volatile uint32_t *)((0x01E8053Cu + 0x10u) | 0x40000000u) == TE2_LCD_I && *(volatile uint32_t *)((0x01E8053Cu + 0x14u) | 0x40000000u) == 0u; }   /* EEKO bezi z (1,0) */
static int c169h_is(uint32_t rw, uint32_t col)   /* slova tabulky = sloupec col (1 nativ, 2 T0, 3 T3); x se nativu nekontroluje (vraci h2y_tick) */
{
    for (int k = col == 1u ? 1 : 0; k < C169H_NW; k++) if ((uint32_t)MEM(rw + c169h_wt[k][0]) != c169h_wt[k][col]) return 0;
    return 1;
}
static int c169h_key(uint32_t rw)   /* nativni (1,0) 3x3 (dump eeko_main.bin), x 150 a bez cekajiciho navratu x (zavod s h2y_tick), bez radku H2 */
{
    return !h2_n && !h3_xpend && c169h_is(rw, 1u) && (uint32_t)MEM(rw + 0xDCu) == 150u && (uint32_t)MEM(rw + 0x00u) == 1904u && (uint32_t)MEM(rw + 0x10u) == 120u
        && (uint32_t)MEM(rw + 0x14u) == 119u && (uint32_t)MEM(rw + 0x18u) == 640u && (uint32_t)MEM(rw + 0x4Cu) == 32u && (uint32_t)MEM(rw + 0x54u) == 32u
        && (uint32_t)MEM(rw + 0x58u) == 0u && (uint32_t)MEM(rw + 0x60u) == 1920u && (uint32_t)MEM(rw + 0x64u) == 1080u && (uint32_t)MEM(rw + 0xD8u) == 1920u && (uint32_t)MEM(rw + 0xE0u) == 0u;
}
static void c169h_back(uint32_t rw)   /* obracene poradi na nativ (kazdy prefix [E]); x 150 az po nativni brane */
{
    for (int k = C169H_NW - 1; k >= 1; k--) if ((uint32_t)MEM(rw + c169h_wt[k][0]) != c169h_wt[k][1]) te2_w(rw + c169h_wt[k][0], c169h_wt[k][1]);
    if ((uint32_t)MEM(rw + 0xDCu) != 150u) h3_xpend = 1;
}
static uint32_t c169h_can(void)   /* paka, HDMI 1080 bez AV, Crop mood → HDMI preview Same as LCD / Fill width, LV fix ON, bez pojistky; T0 jen s hakem posunu */
{
    if (!c169h_cfg || c169h_dis || !lvfix_cfg || lvfix_blocked || fx8_off || !h2_on || hdmi_code < 5 || !(lvfix_ext & 0x15u) || (lvfix_ext & 0x22u)) return 0u;
    if (c169h_cfg == 1 && hv8_ret != 0 && hv8_ret != -99) return 0u;
    return c169h_cfg == 1 ? 1u : 2u;
}
static void c169h_log(uint32_t now, const char *what)   /* udalost do BOOTFIX (max 24 za zapnuti, jen pres fio_ok, ne po vypinaci) */
{
    if (c169h_logn >= 24u || fx_pwr_ev || !fio_ok()) return;
    FILE *f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT"); if (!f) return;
    c169h_logn++;
    static char b[400];
    const uint32_t rw = c169h_rw();
    const int n = snprintf(b, sizeof(b), "t=%d C169H %s | cfg %d mozno %d vlastnik %d zivy %d | (1,0) +08 %d +1C %d +48 %d +50 %d +5C %d +D0 %d x %d | 04010 %x radek %d,%d"
                           " | seen %d sub %d rb %d miss %d bad %d navrat %d hak %d (selhal %d) posun %d bounce %d\n",
                           (int)now, what, c169h_cfg, (int)c169h_can(), (int)c169h_own, (int)c169h_live, (int)MEM(rw + 0x08u), (int)MEM(rw + 0x1Cu), (int)MEM(rw + 0x48u),
                           (int)MEM(rw + 0x50u), (int)MEM(rw + 0x5Cu), (int)MEM(rw + 0xD0u), (int)MEM(rw + 0xDCu), (unsigned)shamem_read(0xC0F04010u),
                           (int)*(volatile uint32_t *)((0x01E8053Cu + 0x10u) | 0x40000000u), (int)*(volatile uint32_t *)((0x01E8053Cu + 0x14u) | 0x40000000u),
                           (int)c169h_seen, (int)c169h_sub, (int)c169h_rb, (int)c169h_miss, (int)c169h_bad, (int)c169h_rest, (int)hv8_ret, (int)c169h_hookf, (int)hv8_add, (int)c169h_bn);
    FIO_WriteFile(f, b, n < (int)sizeof(b) ? n : (int)sizeof(b) - 1); FIO_CloseFile(f);
}
static int c169h_on(uint32_t var)   /* prevzeti nativniho (1,0) ⇒ sada var (1 T0 / 2 T3) + read-back; 1 = ozbrojeno */
{
    const uint32_t rw = c169h_rw();
    c169h_seen++;
    if (!c169h_key(rw)) { c169h_miss++; return 0; }
    if (var == 1u) { hv8_ensure(); if (hv8_ret != 0) { c169h_hookf++; c169h_dis = 1; return 0; } }   /* T0 bez haku posunu = pas posunuty o 96 r. ⇒ radeji nativ */
    for (int k = 0; k < C169H_NW; k++) if ((uint32_t)MEM(rw + c169h_wt[k][0]) != c169h_wt[k][1u + var]) te2_w(rw + c169h_wt[k][0], c169h_wt[k][1u + var]);
    if (!c169h_is(rw, 1u + var)) { c169h_back(rw); c169h_bad++; c169h_dis = 1; return 0; }
    c169h_rb++; c169h_sub++; c169h_own = var; lvfix_c169h = var; c169h_live = 0; c169h_wt0 = (uint32_t)get_ms_clock() | 1u; c169h_nb = 0;
    return 1;
}
static void c169h_off(void)   /* posun 0 atomicky s vlastnikem (hv8_tick ho uz neobnovi) ⇒ slova zpet (obracene) */
{
    {   const int o = cli(); c169h_own = 0; lvfix_c169h = 0; c169h_live = 0; if (hv8_add == C169H_SHIFT) { hv8_add = 0; hv8_chg++; } sei(o); }
    c169h_back(c169h_rw()); c169h_rest++;
}
static uint32_t c169h_shift(uint32_t g)   /* hv8_tick (rl_task 10×/s): EEKO bezi s celou sadou z (1,0)? ⇒ zivy; T0 ⇒ posun vstupu */
{
    const uint32_t live = (c169h_own && lv && !LV_PAUSED && g == C169H_GATE && c169h_row10()) ? 1u : 0u;
    if (live && !c169h_live) c169h_livn++;
    c169h_live = live;
    return (live && c169h_own == 1u) ? C169H_SHIFT : 0u;
}
static void c169h_tick(uint32_t now, uint32_t want)   /* c169_tick (ctl_task, mimo REC): want = sada (0 nic / 1 T0 / 2 T3) */
{
    const uint32_t rw = c169h_rw();
    if (c169h_own) {
        if (want != c169h_own) { c169h_off(); c169h_log(now, "VYP (navrat nativu)"); return; }
        if (!c169h_is(rw, 1u + c169h_own)) { c169h_bad++; c169h_dis = 1; c169h_off(); c169h_log(now, "(1,0) prepsan zvenku => VYP"); return; }
        if (c169h_live || !lv || LV_PAUSED || lv_dispsize != 1 || gui_menu_shown() || !display_is_on() || ps.on || !c169h_row10()) { c169h_wt0 = now | 1u; return; }
        if (c169h_nb < 2u && now - c169h_wt0 >= 1500u) {   /* init LV probehl bez nasi sady (sada zapsana az po restartu) ⇒ reinit pres arbitr jako C169 LCD */
            c169h_nb++; c169h_wt0 = now | 1u; c169h_log(now, "INIT chybi (brana jina) => lv_bounce");
            if (lvg_bounce(LVG_BOOT, 0x16Bu, 1)) c169h_bn++;
        }
        return;
    }
    if (want && !c169_own && !eeko_crop_on && c169h_on(want)) c169h_log(now, want == 1u ? "ZAP T0 (sada (1,0) + posun vstupu pred initem)" : "ZAP T3 (topologie 3, okno nativ)");
}
/* ═══ HFR60-H (05.11.2026 noc, user: HDMI ≈ 1:1 s LCD; memory research_2026_11_05_ph/C169H_SYNTEZA.md §HFR60-H) — 3x3 45/48/50/59.94p (radek „dev“) na HDMI 1080 ═══
 * Na LCD pise hfr_tick (1,4) VIN = dev; na HDMI bezi (1,0) ⇒ stejna koherentni sada jako C169-H T0 bez posunu: VIN dev, inst1 V 640/640, inst2 32/32 · 32/32,
 * okno NV12 0,0,1920,dev (⊆ vystup inst1; RAW video — NV12 v LV bez REC nebezi [M FX505]), x 0 ⇒ platno 1920×dev v topologii 0, vystredene y = (1080 − dev)/2
 * [E HFR60H_emu.py: 1018 ⇒ 1920×1018 @0,31 brana 03F90F00 … 698 ⇒ 1920×698 @0,191 brana 02B90F00; 0 assertu, kazdy prefix poradi]. y cte EEKO KAZDY snimek
 * ⇒ cilove y az po brane C0F04010 = (dev−1)<<16 | 3840 (sirka 1920 = inst2 H posledni ⇒ jen cela sada) v rl_task (hfrh_y_tick), navrat y 0 PRVNI (pod cli,
 * nativ 1080 r. na y > 0 = preteceni [E]). Okno histogramu Canonu na HDMI 0,84,1620,911 [M FX488] je pro 954/890/698 MIMO platno ⇒ (0,0,720,dev−1) kazdy tik
 * (jako FX489 / hfr_hist; Canon ho prepise pri initu, tik 50 ms vyhraje). Pasy nad/pod platnem cerne (h2b_tick, vypln 0). Za REC nic, po vypinaci nic. */
#define HFRH_NW 7
static volatile int __attribute__((used, section(".data"))) hfrh_cfg = 0;   /* paka (debug kit „3x3 HFR on HDMI“): 0 VYP (radky dev na HDMI skryte jako FX506), 1 ZAP; neuklada se */
static volatile uint32_t hfrh_own = 0, hfrh_ylive = 0, hfrh_set = 0, hfrh_n = 0, hfrh_rest = 0, hfrh_miss = 0, hfrh_bad = 0, hfrh_ywr = 0, hfrh_hw = 0;
static const uint16_t hfrh_off_t[HFRH_NW] = { 0xDCu, 0x5Cu, 0x64u, 0x08u, 0x1Cu, 0x50u, 0x48u };   /* poradi zapnuti (navrat obracene, y 0 predem) */
static const uint16_t hfrh_nat[HFRH_NW] = { 150u, 100u, 1080u, 1274u, 637u, 27u, 27u };
static uint32_t hfrh_val(int k, uint32_t dev) { static const uint16_t t[HFRH_NW] = { 0u, 0u, 0u, 0u, 640u, 32u, 32u }; return (k == 2 || k == 3) ? dev : t[k]; }
static inline uint32_t hfrh_gate(uint32_t dev) { return ((dev - 1u) << 16) | 0x0F00u; }
static int hfrh_can(void) { return hfrh_cfg && lvfix_cfg && !lvfix_blocked && h2_on && hdmi_code >= 5 && (lvfix_ext & 0x15u) && !(lvfix_ext & 0x22u); }
static int hfrh_is(uint32_t rw, uint32_t dev)
{
    for (int k = 0; k < HFRH_NW; k++) if ((uint32_t)MEM(rw + hfrh_off_t[k]) != hfrh_val(k, dev)) return 0;
    const uint32_t y = (uint32_t)MEM(rw + 0xE0u); return y == 0u || y == (1080u - dev) / 2u;
}
static void hfrh_back(uint32_t rw)
{
    for (int k = HFRH_NW - 1; k >= 1; k--) if ((uint32_t)MEM(rw + hfrh_off_t[k]) != hfrh_nat[k]) te2_w(rw + hfrh_off_t[k], hfrh_nat[k]);
    if ((uint32_t)MEM(rw + 0xDCu) != 150u) h3_xpend = 1;
}
static void hfrh_off(void)   /* y 0 atomicky s vlastnikem (hfrh_y_tick ho uz neprepise) ⇒ slova zpet (obracene) */
{
    const uint32_t rw = c169h_rw();
    {   const int o = cli(); hfrh_own = 0; hfrh_ylive = 0; te2_w(rw + 0xE0u, 0u); sei(o); }
    hfrh_back(rw); hfrh_rest++;
}
static uint32_t hfrh_tick(uint32_t tgt)   /* hfr_tick (ctl_task, mimo REC): sada (1,0) pro dev tgt (0 = nativ); vraci dev pripraveny vc. okna histogramu */
{
    const uint32_t rw = c169h_rw();
    if (hfrh_own && (tgt != hfrh_own || !hfrh_is(rw, hfrh_own))) { if (tgt == hfrh_own) hfrh_bad++; hfrh_off(); }
    if (!hfrh_own && tgt >= 600u && tgt < 1080u && !c169h_own) {
        if (!c169h_key(rw)) { hfrh_miss++; return 0u; }
        for (int k = 0; k < HFRH_NW; k++) te2_w(rw + hfrh_off_t[k], hfrh_val(k, tgt));
        if (!hfrh_is(rw, tgt)) { hfrh_back(rw); hfrh_bad++; return 0u; }
        hfrh_own = tgt; hfrh_set++; hfrh_n++;
    }
    if (!hfrh_own) return 0u;
    const uint32_t c = MEM(0x2D30Cu);   /* okno histogramu (ctx Canonu) uvnitr platna dev r.; puvodni se neuklada — Canon ho zapise pri dalsim initu cesty */
    if (c < 0x1000u || c > 0x20000000u) return lv ? 0u : hfrh_own;
    volatile uint32_t *w = (volatile uint32_t *)(c + 0xA0u);
    if (w[0] || w[1] || w[2] != 720u || w[3] != hfrh_own - 1u) { w[0] = 0u; w[1] = 0u; w[2] = 720u; w[3] = hfrh_own - 1u; hfrh_hw++; }
    return hfrh_own;
}
static void hfrh_y_tick(void)   /* rl_task 10×/s (ho1_tick): cilove y az kdyz EEKO bezi s celou sadou z (1,0) */
{
    if (fx_pwr_ev || !hfrh_own) { hfrh_ylive = 0; return; }
    const uint32_t dev = hfrh_own, rw = c169h_rw(), y = (1080u - dev) / 2u;
    if (!lv || LV_PAUSED || (uint32_t)shamem_read(0xC0F04010u) != hfrh_gate(dev) || !c169h_row10()) { hfrh_ylive = 0; return; }
    const int o = cli();
    if (hfrh_own == dev) { if ((uint32_t)MEM(rw + 0xE0u) != y) { te2_w(rw + 0xE0u, y); hfrh_ywr++; } hfrh_ylive = 1; }
    sei(o);
}
static void c169_tick(uint32_t now)   /* ctl_task 20×/s (po hfr_tick, pred ctl_apply) */
{
    const int tgt = (&crop_mood_c169 && crop_mood_c169()) ? 1 : 0;
    if (!tgt) { c169_dis = 0; c169h_dis = 0; }   /* zmena rezimu ⇒ po vypnuti zebrikem (c169_lreq 2) zase zkusit; C169-H: totez po chybe */
    const int ok_lcd = c169_cfg && eekocrop_cfg && lvfix_cfg && !lvfix_ext && !lvfix_blocked && !fx8_off && !c169_dis;
    const uint32_t ok_h = c169h_can();   /* C169-H: na HDMI 1080 misto LCD vetve (ta vyzaduje !lvfix_ext) */
    lvfix_c169_ok = (ok_lcd || ok_h) ? 1u : 0u;
    if (RECORDING) { c169_lreq = 0; return; }   /* sada klipu se za REC nemeni; zasek za REC = jen log FX8, reinit za REC nejde (lvg_bounce) */
    c169h_tick(now, tgt ? ok_h : 0u);   /* pred LCD vetvi */
    const int want = tgt && ok_lcd;
    if (!c169_own) {
        lvfix_c169 = c169h_own ? 1u : 0u;   /* C169-H: sada (1,0) pripravena (crop_rec cm_c169_wait) */
        if (want && lv && !nat_own && !eeko_crop_on && !c169h_own && c169_on(now)) c169_log(now, "ZAP (orez te2 + patch pred initem)");   /* FIRE vraci patch v off_tick pred nami */
        return;
    }
    if (!want) { c169_off(); c169_log(now, "VYP (navrat nativu)"); return; }
    if (c169_lreq) {   /* fx8_step: ch5 stoji 2 s s patchem C169 (LV x1, mimo menu a prehravac) */
        const uint32_t q = c169_lreq; c169_lreq = 0;
        if (q == 1u) { c169_ladn = 1; c169_lad_t = now | 1u; c169_wt = now | 1u; c169_log(now, "LAD: ch5 stoji 2 s => lv_bounce s orezem"); if (lvg_bounce(LVG_LAD, 0x169u, 1)) c169_bn++; }
        else { c169_dis = 1; c169_vyp++; c169_off(); c169_log(now, "LAD znovu => C169 VYP do zmeny rezimu (nativ + Canon pruhy podle ui.cbars)"); lvg_bounce(LVG_LAD, 0x16Au, 1); }
        return;
    }
    if (!c169_rb_ok()) { c169_bad++; c169_off(); c169_log(now, "te2 (1,4) prepsan zvenku => VYP"); return; }
    if (lv && !LV_PAUSED) hfr_hist(C169_OUT);
    lvfix_c169 = (eeko_crop_on && (hfr_hist_ok(C169_OUT) || (!lv && hfr_hw_have))) ? 1u : 0u;   /* LV stoji (Canon menu): okno zustava z drivejska */
    if (!lv || LV_PAUSED || lv_dispsize != 1 || gui_menu_shown() || !display_is_on()) { c169_wt = now | 1u; return; }   /* init overovat jen v klidnem LV x1 (i pod uvodni obrazovkou: reinit schovany jako FIRE LVG_BOOT) */
    const uint32_t s = (uint32_t)shamem_read(0xC0F11590u);
    if (s == C169_SIG) {
        if (!c169_app) {
            c169_app = 1; c169_init++;
            c169_mm[0] = (uint32_t)shamem_read(0xC0F11930u); c169_mm[1] = (uint32_t)shamem_read(0xC0F11934u); c169_mm[2] = (uint32_t)shamem_read(0xC0F110C0u);
            c169_mm[3] = s; c169_mm[4] = (uint32_t)shamem_read(0xC0F04010u);
            c169_log(now, "INIT OK (LCD 720x405)");
        }
        if (c169_ladn && now - c169_lad_t >= 8000u) { c169_ladn = 0; c169_log(now, "LAD vyreseno (8 s bez zaseku)"); }
        return;
    }
    c169_app = 0;
    if (ps.on) { c169_wt = now | 1u; return; }   /* FX475: v sezeni prehravace jen podpis (c169_app pro pasy), reinit ne */
    if (c169_nb < 2u && now - c169_wt >= 1500u) {   /* init LV probehl bez naseho radku (start LV do 3x3 16:9) ⇒ reinit pres arbitr */
        c169_mm[3] = s; c169_nb++; c169_wt = now | 1u;
        c169_log(now, "INIT chybi (11590 jiny) => lv_bounce");
        if (lvg_bounce(LVG_BOOT, 0x169u, 1)) c169_bn++;
    }
}
static void nat_bars_tick(uint32_t now)   /* C169 / HFR60: pasy display bufferu mimo zmenseny vystup cerne (B1521: Canon je neprepisuje) — davka po initu / menu, pak 1× za 2 s */
{
    static uint32_t nb_out = 0, nb_t0 = 0, nb_k = 0;
    static const uint16_t nb_bt[5] = { 0, 150, 400, 800, 1400 };   /* davka jako PL41 */
    const uint32_t out = (lv && !LV_PAUSED && lv_dispsize == 1 && !RECORDING && !gui_menu_shown()) ? nat_out() : 0u;   /* FX475: i v sezeni prehravace (jako FIRE bars_tick; ZP1 [M] stara VRAM v pasu) */
    if (!out) { nb_out = 0; return; }
    if (out != nb_out) { nb_out = out; nb_t0 = now | 1u; nb_k = 0; }
    const uint32_t el = now - nb_t0;
    if (nb_k < 5u ? el >= nb_bt[nb_k] : el >= 1400u + 2000u * (nb_k - 4u)) { nb_k++; bars_clear(out); }
}

static void ctl_task(void *unused)
{
    (void)unused;
    uint32_t since = 0, last_flush = 0;
    while (!prod_task_stop || fx_pwr_ev) {   /* FX80: po deinitu pri vypinani uloha jen spi (UK4d: osa vypnuti SHUTSEQ smazana — konec smycky drive cekal na sq_done, ktery se s fx_cg_window 0 nikdy nenastavil) */
        uint32_t now = (uint32_t)get_ms_clock();
        if (prod_task_stop) { msleep(50); continue; }
        /* FX100 (11.10.): od vypinace (89 LOCK_OFF / 91 OPEN_SLOT_COVER / 95 START_AS_CHECK) ctl_task JEN SPI — driv az do SHUT_REQ (~2,2 s)
         * psal do HW/Canon RAM (hist_win_tick, bars_tick, mask_tick, lvfix_off/native_tick, hm_lv_step) prave kdyz Canon zastavuje LV
         * a zhasina displej. Mereni dne: cim vic nase cinnost po vypinaci, tim jistejsi dioda (Card guard okno 18/18, jen hacky 0/3). */
        if (fx_pwr_ev) { msleep(50); continue; }
        lm_sync();      /* 25x */
        lvg2_tick(now);   /* LVG2: log-only zivost zobrazovaneho bufferu (po fx_pwr_ev guardu vyse ⇒ po vypinaci se nevola) */
        ctl_loops++; lvfix_ctl_n = ctl_loops;   /* FX298 C1: ++ PRED lvfix_off_tick ⇒ +2 = cela smycka s novym cilem */
        if (lv && IS13V((uint32_t)shamem_read(0xC0F06804u))) {
            if (!since) since = now ? now : 1;
            if (!ctl_since_first) ctl_since_first = since;
        } else since = 0;
        lvfix_off_tick();   /* LVFIX3 */
        lvfix_native_tick(now);   /* PL52 */
        hfr_tick();   /* HFR60: te2 LCD + okno histogramu pro cil 3x3 45–59.94 (po navratu FIRE te2, pred FIRE pripravou) */
        c169_tick(now);   /* C169: 3x3 16:9 skutecny orez (po HFR, pred FIRE pripravou) */
        if (lv && !fx_pwr_ev) ctl_apply(now, since);   /* B1459: i mimo 1x3 (tabulka + armovani); FX90: po vypinaci nic nearmovat */
        tl_sample(now);
        cpu_sample(now);   /* B1486 */
        is13_cache = lv && IS13V((uint32_t)shamem_read(0xC0F06804u));   /* B1508 */
        if (is13_cache && lvfix_dbgkit && !RECORDING) { dsq_gate_sample(); ek_sample(); }   /* B1523/B1525; E2 (FX705): mrtva diagnostika jen s kitem mimo REC (prod nikdy) */
        if (lv) hist_win_tick(pset_armed ? 1 : 0);   /* B1526 */
        bars_tick(now);   /* B1521 */
        nat_bars_tick(now);   /* C169 / HFR60 */
        mask_tick(now);   /* PL51 */
        hm_lv_step(now);  /* CL3 */
        (void)last_flush;   /* B1458: FIO JEN z pollu — B1457 task ustal v 7,8 s (nejspis FIO) */
        msleep(50);
    }
}

/* B1480 — PROFILER EDMAC ukazatelu (ciste cteni, nic nepise).
 * Otazka: jede develop v 1x3 BEZ PRESTAVKY (strop vykonu), nebo STOJI a ceka
 * (planovani ⇒ opravitelne)? Kazdych ~100 us cte aktualni ukazatel (MEM base+8)
 * 8 kanalu + us cas. A = 3x3 (2 s po startu LV), B = 1x3 (5 s po 1. vstupu).
 * Soubory 024_PROFA.bin / 024_PROFB.bin (9 slov na vzorek) zapisuje POLL. */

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
/* MOD49: user 27.09. — pri startu REC automaticky 15 s zaznamu (historie konzole ML + citace kazdou 1 s),
 * pak jeden zapis ML/LOGS/LVRnn.TXT + hlaska „stahovani logu dokonceno“. Nic za behu nezapisuje. */
#define RL_HIST 32768u
#define RL_MS   15000u
static char *rl_hist;   /* MEM1: v poolu z initu (driv .bss 32 kB) */ 
 
static volatile int rl_state = 0, rl_last = -1;   /* 0 ceka, 1 zaznamenava */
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
static uint32_t cs_sum(volatile uint32_t *a, int n) { uint32_t t = 0; for (int i = 0; i < n; i++) t += a[i]; return t; }
/* ═══ BETA6 — WATCHDOG NAHLEDU (Bilal CheckPreviewRegsValuesAndForce, 5D3 zpusobem) ═════════════════════════
 * Bilal (crop_rec.c:3825): idle 10 Hz porovna ~35 registru nahledu, pri odchylce je PRIMO prepise (EngDrvOutLV). Na 5D3 primy
 * zapis vystupu = EEKO prepocita / rot=0 ⇒ tady HLIDAT (stin nasi sady + fps developu) a OPRAVIT plnym reinitem LV (x5⇒x1,
 * jako crop_rec refresh) ⇒ nase synchronni substituce nastavi sadu koherentne. Bezi v rl_task (nizka priorita), 1×/s,
 * NIC v okne STOP→START. Jen mimo REC/menu, 1x3+FIRE; hlida jen registry stabilni pri uceni.
 * LVG1: hlidac = soucast Preview guard (rezim lvg_eff, opravy jen pres arbitr lvg_bounce nize). */
#define WD_NR 19
static const uint32_t wd_reg[WD_NR] = { 0xC0F37A70u, 0xC0F37B8Cu, 0xC0F37AD0u, 0xC0F2E02Cu, 0xC0F08548u, 0xC0F08B64u, 0xC0F080B0u,
    0xC0F38024u, 0xC0F383DCu, 0xC0F38070u, 0xC0F38080u, 0xC0F38094u, 0xC0F42014u, 0xC0F4204Cu, 0xC0F08B6Cu, 0xC0F2E03Cu,
    0xC0F0713Cu, 0xC0F07150u, 0xC0F08184u };
static uint32_t wd_good[WD_NR]; static volatile uint32_t wd_mask = 0;
static volatile uint32_t wd_have = 0, wd_okrun = 0, wd_badrun = 0, wd_n = 0, wd_fps = 0, wd_why = 0, wd_why_reg = 0;
void canon_gui_disable_front_buffer(int); void canon_gui_enable_front_buffer(int); void display_off(void); void display_on(void);
static volatile int fb_by_bounce = 0; static volatile uint32_t fb_bounce_until = 0;   /* PL42: pri reinitu skryt Canon ikonu zoomu */
static volatile uint32_t lb_ph = 0, lb_n = 0;   /* CL3: faze lv_bounce (0 = mimo), pocet dokoncenych */
/* ═══ ZB3 (24.11.2026; user 24.11.: x5 hybrid VYRESIT do v1.0) — x1 POZADAVEK ZOOM BOUNCE AZ PO DOKONCENI x5 V CANONU ══════════════════════════
 * memory research_2026_11_24_x5_hybrid/NAVRH_SONDA_OPRAVA.md §3. [R] PropMgr doruci PROP_LV_DISPSIZE vsem odberatelum hned (ML ack 13–37 ms [M ZB1]),
 * Gmt ale x1 pozadavek behem rozpracovane x5 zmeny (GMTState 5) jen ULOZI (gmtSaveModeChangeEvent, +0xAD4 |= 1) a provede ho az 4 VD po masce hotovo 0x13
 * ⇒ crop_rec update_patch a lvfix maji ds 1 o ~150–250 ms driv, nez Canon x1 spusti (jedina cast bounce odlisna od nativniho zoom-out usera).
 * Brana: misto pevnych 100 ms (BETA9) cekat na predikat P_x1 (lvfix_zb.h zb_px1) 2× po sobe (po 10 ms), min 100 ms, strop 1000 ms ⇒ pak x1 presto
 * (= dnesni chovani). Jen cteni RAM Canonu (zadny zapis, hak ani MMIO). Samokontrola adres (zb_adr: matice stavovych objektu + handlery COM_ACT z ROM)
 * nesedi ⇒ brana se nepouzije (dnesnich 100 ms). Ceka jen tam, kde dnes bezi msleep (lvg_bounce v rl_task / uloze lvplay; crop_rec cm_lv_apply_menu
 * v shoot_task / uloze lvplay), nikdy v PropMgr / GuiMainTask (pravidlo 4); vypinac / SHUT_REQ ⇒ hned konec cekani bez dalsiho cteni (pravidlo 1),
 * konec LV / REC ⇒ konec cekani. Paka lvfix_zb_gate (runtime .data, VYCHOZI 1 — proti „paky 0“: oprava rozhodnuta userem do v1.0 a brana STABLE musi
 * bezet na vydavanem kodu; strop 1000 ms + navrat k dnesnimu chovani; 0 = dnesni chovani = rameno A v lvtest ZBS, ktery na konci vraci 1).
 * Citace lvfix_zb[] (lvfix_api.h ZB_*), segment ZB3 v KONFIG (lvg_konfig). ZB2: faze bounce jdou do kitu (lvfix_zb_ph → hooks.ev; bez kitu nic). */
#include "lvfix_zb.h"
volatile uint32_t lvfix_zb[ZB_N] = { 0 };   /* ZB2/ZB3: ack/ms bounce + citace brany (cte lvdbg ZB2, lvtest ZBS weak) */
volatile int __attribute__((used, section(".data"))) lvfix_zb_gate = 1;      /* ZB3 paka (viz vyse); lvtest ZBS ABAB A = 0 / B = 1 */
volatile int __attribute__((used, section(".data"))) lvfix_lvg_stress = 0;   /* ZBS test-only: 1 = strop LVG_MAX_MIN neplati pro zdroj TEST (nastavuje jen lvtest ZBS, na konci 0) */
void lvfix_zb_ph(int src, int ph)   /* ZB2 (export, crop_rec weak): faze bounce 0 pred x5, 1 po waitu x5, 2 pred x1, 3 po waitu x1 ⇒ kit (bez kitu nic) */
{
    if (fx_pwr_ev || ml_shutdown_requested) return;   /* pravidlo 1 */
    DIAG_EV(LVFIX_EV_ZB | ((ph & 0xF) << 16) | ((src & 0xF) << 20), (uint32_t)get_ms_clock());
}
int lvfix_zb_wait_x1(int min_ms, int max_ms)   /* ZB3 (export, crop_rec weak): −1 = brana se nepouzije (volajici ceka postaru), jinak cekano ms */
{
    lvfix_zb[ZB_GSEEN]++; lvfix_zb[ZB_GW] = 0;
    if (!lvfix_zb_gate) { lvfix_zb[ZB_GR] = ZBG_OFF; return -1; }
    if (fx_pwr_ev || ml_shutdown_requested || !lv || RECORDING) { lvfix_zb[ZB_GAB]++; lvfix_zb[ZB_GR] = ZBG_AB; return -1; }
    {   const char *tn = get_current_task_name();
        if (!tn || streq(tn, "PropMgr") || streq(tn, "GuiMainTask")) { lvfix_zb[ZB_GAB]++; lvfix_zb[ZB_GR] = ZBG_TASK; return -1; } }   /* pravidlo 4: nikdy neblokovat ulohu Canonu */
    const uint32_t bad = zb_adr(); lvfix_zb[ZB_ADR] = bad;
    if (bad) { lvfix_zb[ZB_GADR]++; lvfix_zb[ZB_GR] = ZBG_ADR; return -1; }
    lvfix_zb[ZB_GSUB]++;
    const uint32_t t0 = (uint32_t)get_ms_clock(); uint32_t run = 0, dt = 0; int r = ZBG_TO; struct zb_st s;
    for (;;) {
        msleep(10);
        if (fx_pwr_ev || ml_shutdown_requested) { r = ZBG_AB; break; }   /* pravidlo 1: hned pryc, nic dalsiho necist */
        dt = (uint32_t)get_ms_clock() - t0;
        if (!lv || RECORDING) { r = ZBG_AB; break; }
        zb_read(&s, 0); run = zb_px1(&s) ? run + 1u : 0u;
        if (run >= 2u && dt >= (uint32_t)min_ms) { r = ZBG_OK; break; }
        if (dt >= (uint32_t)max_ms) break;
    }
    lvfix_zb[ZB_GW] = dt; lvfix_zb[ZB_GR] = (uint32_t)r;
    if (r == ZBG_OK) lvfix_zb[ZB_GOK]++; else if (r == ZBG_TO) lvfix_zb[ZB_GTO]++; else lvfix_zb[ZB_GAB]++;
    if (dt > lvfix_zb[ZB_GMAX]) lvfix_zb[ZB_GMAX] = dt;
    return (int)dt;
}
/* LVG1 ARBITR — jedine misto, kde lvfix restartuje LV (zoom x1→x5→x1, ~1,3 s cerno, rl_task blokovana <= 2,1 s).
 * Stav (drive lv_bounce_x): po vypinaci / SHUT_REQ NIC (pravidlo 1, ani log), ne za REC, jen zive LV x1 mimo menu, ne behem jineho reinitu (lb_ph;
 * lvplay vola pres API ze sve ulohy). Rozpocet (lvg_gate): jiny zdroj nez posledni reinit az po LVG_GAP_MS (tataz porucha ⇒ 1 oprava; vlastni retez
 * mechanismu — bs 2. pokus, PR kontrola po 3 s, LAD → stara pojistka — ma vlastni strop a projde), hlidac vzdy az po LVG_GAP_MS; max LVG_MAX_MIN / 60 s.
 * Po kazdem reinitu kontrola za LVG_CHK_MS (lvg_tick): FIRE zdravy ⇒ LT_LVG_OK. Log 1 radek BOOTFIX pres fio_append (DBG Log to card + fio_ok). */
static const char *const lvg_name[LVG_SRC_N] = { "BOOT", "PR", "LAD", "LAD-OFF", "WD", "PLAY", "TEST" };
static volatile uint32_t lvg_last_t = 0, lvg_last_src = 0xFFu, lvg_ring[8], lvg_ri = 0, lvg_dmask = 0, lvg_logn = 0, lvg_chk_t = 0, lvg_chk_src = 0;
static void lvg_log(uint32_t now, int src, uint32_t why, const char *what)
{
    if (lvg_logn >= 48u) return;   /* strop radku za zapnuti */
    FILE *f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT"); if (!f) return;
    lvg_logn++;
    char b[300]; int n = snprintf(b, sizeof(b), "t=%d LVG %s %s | duvod %x | full/s %d rows %d fz %d half %d 6804 %x lvfix %d | reinit %d ok %d odm %d det %d giveup %d | rezim %d\n",
                                  (int)now, (src >= 0 && src < LVG_SRC_N) ? lvg_name[src] : "?", what, (unsigned)why, (int)dv_s_full, (int)dv_lastrows, (int)wd_frozen, (int)fz_half,
                                  (unsigned)shamem_read(0xC0F06804u), (int)lvfix_on, (int)lvfix_tev[LT_LVG], (int)lvfix_tev[LT_LVG_OK], (int)lvfix_tev[LT_LVG_DENY],
                                  (int)lvfix_tev[LT_LVG_DET], (int)lvfix_tev[LT_LVG_GIVEUP], lvg_eff());
    if (n > (int)sizeof(b) - 1) n = (int)sizeof(b) - 1;
    FIO_WriteFile(f, b, n); FIO_CloseFile(f);
}
static int lvg_gate(int src, uint32_t now)   /* rozpocet (bez stavu LV): 1 = smi; odmitnuti se pocita 1× za epizodu zdroje */
{
    const uint32_t bit = 1u << src, k = LVG_MAX_MIN;   /* 1..8 */
    uint32_t r = 0;   /* 1 = mezera od posledniho reinitu, 2 = strop za minutu */
    if (lvg_last_t && (src != (int)lvg_last_src || src == LVG_WD) && (int32_t)(now - lvg_last_t) < (int32_t)LVG_GAP_MS) r |= 1u;
    if (lvg_ri >= k && (int32_t)(now - lvg_ring[(lvg_ri - k) & 7u]) < 60000) r |= 2u;
    if (src == LVG_TEST && lvfix_lvg_stress) { lvfix_zb[ZB_SSEEN]++; if (r & 2u) { r &= ~2u; lvfix_zb[ZB_SSUB]++; } }   /* ZBS: test-only paka zrusi strop za minutu jen pro TEST (mezera 5 s od jineho zdroje plati dal) */
    if (!r) { lvg_dmask &= ~bit; return 1; }
    lvg_dn[src]++;
    if (!(lvg_dmask & bit)) { lvg_dmask |= bit; lvfix_tev[LT_LVG_DENY]++; lvg_log(now, src, r, "ODLOZENO (rozpocet: 1 mezera po reinitu, 2 strop za minutu)"); }
    return 0;
}
static int lvg_bounce(int src, uint32_t why, int nat)   /* nat = 1 i v nativnim LV bez lvfix (FX340 LAD-OFF; PL_HW_ON tam 0) */
{
    if (fx_pwr_ev || ml_shutdown_requested) return 0;   /* pravidlo 1: po vypinaci NIC (LVG0 2638cfc: fx_pwr_ev; LVG1: + SHUT_REQ) */
    if ((!PL_HW_ON && !nat) || RECORDING || !lv || LV_PAUSED || lv_dispsize != 1 || gui_menu_shown() || lb_ph) return 0;   /* PL87: i reinit po prehravani v nativu */
    uint32_t now = (uint32_t)get_ms_clock();
    if (!lvg_gate(src, now)) return 0;
    lvg_log(now, src, why, "REINIT (stav pred)");
    if (!fb_by_bounce) { canon_gui_disable_front_buffer(0); fb_by_bounce = 1; }
    fb_bounce_until = (uint32_t)get_ms_clock() + 1300u;
    lb_ph = 1; gui_uilock(UILOCK_EVERYTHING);
    lvfix_zb[ZB_SRC] = (uint32_t)src; lvfix_zb[ZB_WHY] = why;
    lb_ph = 2; lvfix_zb_ph(src, 0); uint32_t zt = (uint32_t)get_ms_clock(); int z = 5;   /* ZB2: ack + ms obou waitu (driv zahozeno) + faze pro kit */
    lvfix_zb[ZB_A5] = (uint32_t)prop_request_change_wait(PROP_LV_DISPSIZE, &z, 4, 1000); lvfix_zb[ZB_M5] = (uint32_t)get_ms_clock() - zt; lvfix_zb_ph(src, 1);
    lb_ph = 3; if (lvfix_zb_wait_x1(100, 1000) < 0) msleep(100);   /* BETA9: bylo 300; ZB3: x1 az po dokonceni x5 v Canonu (paka 0 / adresy nesedi ⇒ pevnych 100 ms) */
    lvfix_zb_ph(src, 2);
    lb_ph = 4; zt = (uint32_t)get_ms_clock(); z = 1;
    lvfix_zb[ZB_A1] = (uint32_t)prop_request_change_wait(PROP_LV_DISPSIZE, &z, 4, 1000); lvfix_zb[ZB_M1] = (uint32_t)get_ms_clock() - zt;
    lvfix_zb[ZB_TO] += (lvfix_zb[ZB_A5] ? 0u : 1u) + (lvfix_zb[ZB_A1] ? 0u : 1u); lvfix_zb[ZB_N0]++; lvfix_zb_ph(src, 3);
    lb_ph = 5; gui_uilock(UILOCK_NONE); lb_ph = 0; lb_n++;
    wd_have = 0; wd_okrun = 0; wd_badrun = 0;   /* po reinitu naucit znovu */
    now = (uint32_t)get_ms_clock() | 1u;
    lvg_last_t = now; lvg_last_src = (uint32_t)src; lvg_ring[lvg_ri & 7u] = now; lvg_ri++;
    lvg_n[src]++; lvfix_tev[LT_LVG]++; lvg_chk_t = now; lvg_chk_src = (uint32_t)src;
    return 1;
}
static int lvg_api_bounce(void) { return lvg_bounce(LVG_PLAY, 0, 0); }   /* api->lv_bounce (lvplay: navrat do 1x3 bez zdraveho FIRE do 3,5 s) */
int lvfix_zbs_bounce(uint32_t why) { return lvg_bounce(LVG_TEST, why, 1); }   /* ZBS (lvtest weak): bounce zdroje TEST pres arbitr (i v nativu / 3x3); 1 = proveden, 0 = odmitnut */
static void lvg_tick(uint32_t now)   /* rl_task: vysledek posledniho reinitu */
{
    if (!lvg_chk_t || (int32_t)(now - lvg_chk_t) < (int32_t)LVG_CHK_MS) return;
    const int src = (int)lvg_chk_src;
    if (!lv || LV_PAUSED || RECORDING || lv_dispsize != 1 || gui_menu_shown() || ps.on) {
        if ((int32_t)(now - lvg_chk_t) > 10000) { lvg_chk_t = 0; lvg_log(now, src, 0, "po: bez vysledku (menu / REC / zoom / prehravac)"); }
        return; }
    lvg_chk_t = 0;
    if (!lvfix_on) { lvg_log(now, src, 0, "po: nativ (vysledek hlasi LAD-OFF)"); return; }
    if (fire_healthy()) { lvfix_tev[LT_LVG_OK]++; lvg_fail_run = 0; lvg_log(now, src, 0, "po: FIRE ZDRAVY"); }
    else { lvg_bad++; lvg_fail_run++; lvg_log(now, src, 0, "po: FIRE NEZDRAVY"); }
}
static volatile uint32_t hf_kind, hf5_seen, hf5_sub, hf5_reset, hf_nsl, hf_sub, hf_bad;   /* HFLAT5: definice u hflat_sed (vypis v KONFIG) */
static int lvg_konfig(char *b, int n)   /* LVG1: konfigurace + citace (KONFIG pri startu, hlavicka LVR) */
{
    int r = snprintf(b, n, " | LVG1 Preview guard rezim %d ucinny %d (0 VYP 1 Log-only 2 ON; kit %d) mezera %d ms strop %d/min hlidac %d/LV kontrola %d ms | reinit %d ok %d nezdravy %d odlozeno %d detekce %d giveup %d preuceni %d test %d",
                     (int)lvg_mode, lvg_eff(), (int)lvfix_dbgkit, (int)LVG_GAP_MS, (int)LVG_MAX_MIN, (int)LVG_WD_MAX, (int)LVG_CHK_MS,
                     (int)lvfix_tev[LT_LVG], (int)lvfix_tev[LT_LVG_OK], (int)lvg_bad, (int)lvfix_tev[LT_LVG_DENY], (int)lvfix_tev[LT_LVG_DET], (int)lvfix_tev[LT_LVG_GIVEUP], (int)lvg_relearn, (int)wd_test_n);
    if (r > n - 1) r = n - 1;
    r += snprintf(b + r, n - r, " | LVG2 zivost zobrazeni (log-only, paka %d): vzorku %d, stani >= 1 s %d (posledni %d ms), max %d ms (sada %d, za REC %d, t %d), bez adresy %d",
                  (int)lvg2_on, (int)lvg2_n, (int)lvg2_ge1s, (int)lvg2_last_ms, (int)lvg2_max, (int)lvg2_last_w, (int)lvg2_last_rec, (int)lvg2_last_t, (int)lvg2_noaddr);
    if (r > n - 1) r = n - 1;
    r += snprintf(b + r, n - r, " | zdroje BOOT/PR/LAD/OFF/WD/PLAY/TEST reinit %d/%d/%d/%d/%d/%d/%d odm %d/%d/%d/%d/%d/%d/%d",
                  (int)lvg_n[0], (int)lvg_n[1], (int)lvg_n[2], (int)lvg_n[3], (int)lvg_n[4], (int)lvg_n[5], (int)lvg_n[6],
                  (int)lvg_dn[0], (int)lvg_dn[1], (int)lvg_dn[2], (int)lvg_dn[3], (int)lvg_dn[4], (int)lvg_dn[5], (int)lvg_dn[6]);
    if (r > n - 1) r = n - 1;
    r += snprintf(b + r, n - r, " | HFLAT5 Hiv H Flat v x5 (X0 / 3.5K, 12/10 b za REC): tabulek videno %d nahrazeno %d slotu %d druh %d znovu %d | x1 nahrazeno %d spatne %d",
                  (int)hf5_seen, (int)hf5_sub, (int)hf_nsl, (int)hf_kind, (int)hf5_reset, (int)hf_sub, (int)hf_bad);
    if (r > n - 1) r = n - 1;
    r += snprintf(b + r, n - r, " | FACE1 obraz lvface v x5: nastaveno %d vraceno %d ROM nesedi %d rozmer neznamy %d | posledni develop %dx%d radek %x / %x",
                  (int)face1_set, (int)face1_rest, (int)face1_bad, (int)face1_miss, (int)(face1_cur >> 16), (int)(face1_cur & 0xFFFFu), (unsigned)face1_rb, (unsigned)face1_rb2);
    if (r > n - 1) r = n - 1;
    r += snprintf(b + r, n - r, " | ZB3 brana x1 (paka zb_gate %d, lvg_stress %d): volani %d pouzita %d ok %d strop %d preruseno %d adresy nesedi %d (maska %x) | posledni %d ms vysledek %d max %d ms | stres videno %d zruseno %d | bounce %d timeoutu %d posledni x5 %d/%d ms x1 %d/%d ms",
                  (int)lvfix_zb_gate, (int)lvfix_lvg_stress, (int)lvfix_zb[ZB_GSEEN], (int)lvfix_zb[ZB_GSUB], (int)lvfix_zb[ZB_GOK], (int)lvfix_zb[ZB_GTO], (int)lvfix_zb[ZB_GAB], (int)lvfix_zb[ZB_GADR],
                  (unsigned)lvfix_zb[ZB_ADR], (int)lvfix_zb[ZB_GW], (int)lvfix_zb[ZB_GR], (int)lvfix_zb[ZB_GMAX], (int)lvfix_zb[ZB_SSEEN], (int)lvfix_zb[ZB_SSUB],
                  (int)lvfix_zb[ZB_N0], (int)lvfix_zb[ZB_TO], (int)lvfix_zb[ZB_A5], (int)lvfix_zb[ZB_M5], (int)lvfix_zb[ZB_A1], (int)lvfix_zb[ZB_M1]);   /* ZB3: 20 konverzi = 20 argumentu */
    if (r > n - 1) r = n - 1;
    return r;
}
static volatile uint32_t fx5_n = 0;
static void fx5_step(uint32_t now)
{
    if (!lvfix_on || !pset_armed || RECORDING || !lv || LV_PAUSED || ps.on || ser_on || lv_dispsize != 1) return;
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
/* FX28 (#13 pri orezove ceste, user: „nechci fotak nicit“): pri POZADAVKU NA VYPNUTI (prop PROP_TERMINATE_SHUT_REQ = 0, jadro ML ho vola synchronne
 * pred zastavenim LV) HNED vratit patch EEKO i vsechna pole te2, ktera orezova cesta meni (inst1, orez, H decim/frakce, topologie) — driv az
 * fx8_step 5×/s ⇒ pozde ⇒ LV se zastavovalo v nestandardni konfiguraci EEKO ⇒ vypnuti se nedokoncilo (dioda). */
static void fx40_te2_restore(void)   /* FX40: geometrie orezu v te2 zpet na ulozeny FIRE stav (z FX28 fx_crop_undo) */
{
    if (te2_geo == -2) return;
    for (uint32_t i = 0; i < te2s_n; i++) {
        uint32_t rw = te2s_rw[i];
        const int hd = h4_fx40_row(rw);   /* HV6: radek HDMI (1,0)/(1,1) — platno v parku, inst1/D0 nastavi h2_fix */
        if (!hd) { te2_w(rw + 0x10u, te2s_w[i][14]); te2_w(rw + 0x14u, te2s_w[i][15]); te2_w(rw + 0x18u, 1u); te2_w(rw + 0x1Cu, 1u); }
        te2_w(rw + 0x20u, te2s_w[i][6]); te2_w(rw + 0x24u, te2s_w[i][7]); te2_w(rw + 0x28u, te2s_w[i][8]); te2_w(rw + 0x2Cu, te2s_w[i][9]);
        te2_w(rw + 0x30u, te2s_w[i][10]); te2_w(rw + 0x38u, te2s_w[i][11]); te2_w(rw + 0x3Cu, te2s_w[i][12]); if (!hd) te2_w(rw + 0xD0u, te2s_w[i][13]);
        te2_w(rw + 0x34u, DSQ_DECIM); te2_w(rw + 0x40u, DSQ_NUM); te2_w(rw + 0x44u, DSQ_DEN);   /* FX40: V zpet na FIRE desqueeze (FX32/34 menily i V) */
    }
    h2_fix();   /* H2: pomery platna HDMI radku k vracenym polim LCD (sdilena decimace (1,2)/(1,3)) [E emu_hdmi2.py D] */
    te2_geo = -2; lcd_out = 0;
}
/* FX35 (#13 s orezem: FX34 dioda po vypnuti): HACEK VYPINACE vlastni lvfix (driv lvplay PL28 — ML dovoli na adresu jen 1 hacek).
 * Udalost vypinace (95/91/89) prijde za ZIVEHO LV, driv nez Canon LV zastavi (PL27 log) ⇒ vratit orez EEKO + te2 synchronne (jen zapisy RAM,
 * zadne cekani/FIO — [[feedback-gui-hacek-neblokovat]]), pak prehravac (cl->power ⇒ pl_fast_stop). fx8_step to delal az 5×/s pres ml_shutdown_requested. */
extern int handle_common_events_startup(struct event * event);
static void rl_task(void *unused);
static volatile uint32_t fx_pwr_ev = 0;
static volatile int fx94_as0 = -1, fx94_ad0 = -1;   /* hodnoty pred zapisem ⇒ hlavicka FIOGRD (proces. pravidlo 4: efektivni konfigurace) */
extern int config_autosave, module_autoload_disabled;
/* prvni instrukce musi byt premistitelna (push / str lr / tst imm) — jinak hacek NEinstalovat (ret -2) */
static int fg_safe(uint32_t ins) { return (ins & 0xFFFF0000u) == 0xE92D0000u || ins == 0xE52DE004u || (ins & 0xFFF00000u) == 0xE3100000u; }
extern int GetBatteryLevel(void), GetBatteryPerformance(void);
static volatile uint32_t apo_seen = 0, apo_last = 0xFFFFFFFFu, apo_zero = 0, apo_93 = 0, apo_logged = 0, apo_log_t = 0;   /* APO2 (definice u fx_pwr_enter) */
/* HB1 (popis u bs_hdmi_stall) — paka a citace (zde kvuli KONFIG) */
static const uint32_t bs_hdmi_chk = 1;
static volatile uint32_t hv2_live = 0, bs_hdmi_n = 0, bs_hdmi_dead = 0;   /* zmeny konce EDMAC0 (ho1_tick, nenuluje se); reinity kvuli HDMI; kontroly s mrtvym HDMI */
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
    const uint32_t lo = 0x00069500u, hi = 0x00069500u + 0x80000u;   /* cely obraz jadra ML od RESTARTSTART (autoexec ≤ 512 kB; KIB: driv .text jadra 2024Mar27
                                                                      * natvrdo 0x74ED0 — vlastni jadro je jinak velke); jedinecnost hlida n == 1 */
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
static int fx_pwr_ret = -99; 
static void api_hw_fast_stop(void);   /* FX152: predbezna deklarace (definice u API prehravace) */
/* APO2 (25.10., FX345/FX346 [M] + research_2026_10_25_apo/ZPRAVA.md [K]): Canon Auto power off NEPOSILA GUI udalost 95/91/89 — MPU posle 0x80030009 = 0,
 * EventMgr ji zrcadli do PROP_ICU_AUTO_POWEROFF 0x80030024 (jadro ML ji ma registrovanou) a teprve pak ICU zhasne displej (LV stop) a prijde SHUT_REQ.
 * Bez toho: brana karty az z rl_task po SHUT_REQ ⇒ FX345 smazany crop_rec.cfg, FX346 zasek vypinani (baterka). ⇒ stejna cesta jako vypinac:
 * fx_pwr_enter(p) = jen priznaky (vola ji GUI hacek i prop handler v PropMgr — nic necekat, zadne FIO). p: 95/91/89 vypinac, 0x100 | v Auto power off. */
static void fx_pwr_enter(int p)
{
    if (!kg_on && !RECORDING) kg_on = 1;   /* FX97: od teto chvile ML na kartu nesahne (brana v jadre ML) — PRVNI, pred cimkoli dalsim */
    /* FX81 (10.10., R3 plan z 08.10.): fx_pwr_ev != 0 = PWR BYPASS vsech hooku FIRE (sslt/engio/edo/rov/sed/ssd/pya/slr/shw) — Canon LV zastavi
     * do 60 ms po vypinaci (FIOGRD lv 0), ale shutreq nikdy neprijde a nase ulohy po ~2 s uz nebezi (Canon smycka s vyssi prioritou mezi koncem LV
     * a vypnutim); s „1x3 LV fix“ VYP vypnuti projde, EEKO patch vyvracen (FX80 A/B). Jako pl_fast_stop u prehravace: od vypinace Canon dostane
     * svuj vlastni LV (zadne substituce), zadne cekani, zadne FIO. Plati do restartu. */
    fx_pwr_ev = (uint32_t)p; lvfix_pwr_ev = 1u;   /* FX319 */
    if (&kib_pwr_off) kib_pwr_off = 1;     /* KIB: jadro od ted nezapisuje paletu FC (pravidlo 1); jen zapis promenne */
    a1_fast = 0;   /* FX154: jen priznak */
    a1_v1 = 0;                              /* FX155: jen priznak */
    if (fx94_as0 < 0) {   /* FX94: jadro ML pri SHUT_REQ bez operaci se soubory (jen RAM; autosave PRVNI ⇒ module.autoload=1 se nikdy neulozi) */
        fx94_as0 = config_autosave; fx94_ad0 = module_autoload_disabled;
        config_autosave = 0; module_autoload_disabled = 1;
    }
    /* HP timery / zbrojeni HW cesty prehravace zastavi cl->power ⇒ pl_fast_stop ⇒ api_hw_fast_stop (nize) */
    /* FX90 (10.10. vecer, user: „jiny pristup“): jediny tvrdy fakt dne = „1x3 LV fix OFF“ v menu ⇒ vypnuti ciste. Diff lvfix_off_tick vs tento hacek:
     * off-cesta vraci VSECHNA ulozena slova te2 (vcetne V desqueeze +34/+40/+44, ktere fx40_te2_restore nechava na FIRE hodnotach), nuluje pripravu
     * (te2p_n, pset_armed) a vraci okno histogramu Canonu (hist_win_tick(0)). Hacek delal jen podmnozinu ⇒ od vypinace udelat PRESNE to, co LV fix OFF. */
    /* FX93: pri vypinaci NEVRACET nic (nechat zive-koherentni desqueezed stav dojet). UK5: paka fx_pwr_restore (1 = FX90 navrat na nativ) smazana. */
    if (og2_on) { api_hw_fast_stop(); og2_on = 0; hg = &hg_13; }   /* OG2: nahled open gate ⇒ jen zapisy registru + p1/p2 (PL31), zadne cekani/FIO/timer */
    if (x5a1_on) { api_hw_fast_stop(); x5a1_on = 0; hg = &hg_13; }   /* X5A (FX152): krok testeru s HW cestou v x5 ⇒ v hacku udalosti OKAMZITE vratit smerovani
                                                                                  * Canonu (= pl_fast_stop prehravace PL29–31: jen zapisy registru + p1/p2, zadne cekani/FIO/timer) */
    if (cl && cl->power) cl->power(p);
}
static void fx_pwr_hook(uint32_t *regs, uint32_t *stack, uint32_t pc)
{
    struct event *e = (struct event *)regs[0];
    if (!e || e->type != 0) return;
    int p = e->param;
    if (p == 93) apo_93++;   /* APO2: GUICMD_PRE_AUTO_POWER_OFF — odesilatel v ROM nenalezen, jen pocitat */
    if (p != 95 && p != 91 && p != 89) return;
    fx_pwr_enter(p);
}
PROP_HANDLER(PROP_ICU_AUTO_POWEROFF)   /* APO2: PropMgr — 1 permit, 2 prohibit, 3 prolong (ML menu, mlv_lite REC, lvtest T2) ignorovat; 0 = vyprsel, 6 = HDMI-CEC vypnout */
{
    const uint32_t v = buf[0];
    apo_seen++; apo_last = v;
    if (v == 0u || v == 6u) { apo_zero++; fx_pwr_enter(0x100 | (int)v); }
}
/* H1: externi vystup — jen ulozit + prepocet priznaku (pravidlo 4: zadne cekani, zadny HW); po vypinaci nic (pravidlo 1) */
PROP_HANDLER(PROP_HDMI_CHANGE)      { if (fx_pwr_ev) return; ho_conn = buf[0]; ho_ev++; hp_lcd = 0; ho_upd(); }   /* 1 = HDMI pripojeno (i pri zrcadleni) */
PROP_HANDLER(PROP_HDMI_CHANGE_CODE) { if (fx_pwr_ev) return; ho_code = buf[0]; ho_ev++; }            /* rezim HDMI (ML: 5 = 1080) — jen log */
PROP_HANDLER(PROP_HOUTPUT_TYPE)     { if (fx_pwr_ev) return; const uint32_t h = (buf[0] & 0xFFu) | (len >= 8u ? (buf[1] & 0xFFu) << 8 : 0u); if ((h ^ ho_hout) & 0x200u) ho_ev++; ho_hout = h; }   /* buf[1] & 2 = zrcadleni — jen log; udalost jen pri zmene zrcadleni (DISP/INFO meni bit 0) */
PROP_HANDLER(PROP_USBRCA_MONITOR)   { if (fx_pwr_ev) return; ho_rca = buf[0]; ho_ev++; hp_lcd = 0; ho_upd(); }    /* AV vystup (radky te2 (1,2)/(1,3)) */
static void apo_tick(uint32_t now)   /* rl_task 1×/s: citace APO2 do BOOTFIX (po detekci fio_ok = 0 ⇒ nic) */
{
    if (apo_seen == apo_logged || (apo_log_t && now - apo_log_t < 10000u) || !fio_ok()) return;
    apo_logged = apo_seen; apo_log_t = now ? now : 1u;
    FILE *f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT"); if (!f) return;
    char b[120]; int n = snprintf(b, sizeof(b), "t=%d APO2 Auto power off prop: seen %d last %d zero %d | GUI 93 %d\n", (int)now, (int)apo_seen, (int)apo_last, (int)apo_zero, (int)apo_93);
    FIO_WriteFile(f, b, n); FIO_CloseFile(f);
}
/* FX8 POJISTKA (06.10., user: zaseknuta LCD vetev ⇒ foťák nejde vypnout, baterka): patch zapnuty a adresa ch5 (C0F04508) 2 s beze zmeny
 * ⇒ patch pryc, te2 radky zpet, fx8_off (do vypnuti uz ne), lv_bounce. Mimo x1 (x5/x10) patch hned pryc (zdroj 6 by rozbil zoom). */
static volatile uint32_t fx8_trip = 0, fx8_psn = 0;   /* FX304: fx8_psn = zasah pojistky potlaceny v sezeni prehravace */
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
        " | FX62 fit %d te2 %d lcd_out %d | 11588 %x 11590 %x 11308 %x 11314 %x 112C8 %x 110C0 %x | hacek FX59 slurp %d\n",
        (int)now, fx17_st[0] ? "ZASEK" : "ZDRAVY 15 s", (unsigned)fx17_st[1], (int)fx17_st[2], (int)fx17_st[3], (int)fx17_st[4], (unsigned)fx17_st[5], (unsigned)fx17_st[6],
        (unsigned)fx17_st[7], (int)fx17_st[8], (int)fx17_st[9], (int)fx17_st[10], (int)fx17_st[11], fx_pwr_ret,
        fit169, te2_geo, (int)lcd_out, (unsigned)MEM(0xC0F11588u), (unsigned)MEM(0xC0F11590u), (unsigned)MEM(0xC0F11308u), (unsigned)MEM(0xC0F11314u),
        (unsigned)MEM(0xC0F112C8u), (unsigned)MEM(0xC0F110C0u), slr_ret);
    if (n > (int)sizeof(b) - 1) n = (int)sizeof(b) - 1;
    n += snprintf(b + n, sizeof(b) - n, "FX76 pamet: malloc %d, AllocateMemory %d\n", GetFreeMemForMalloc(), GetFreeMemForAllocateMemory()); FIO_WriteFile(f, b, n); FIO_CloseFile(f);
}
/* FX8 LAD (24.10., T2 FX331–FX333 [M] 3/3): po sezeni prehravace 1x1 (krok 19) se LV vrati do 1x3, patch se znovu aplikuje (n 2) a ch5 stoji
 * 2 s (b546800 / 715e000) ⇒ pojistka ⇒ lepivy fx8_off ⇒ kazdy dalsi 1x3 bez patche = „mixer“ (user: na konci T2 obraz slozeny spatne) a po vypnuti ERR70.
 * Historie: 4/4 zaseky po prehravaci, ~20 jinych reaplikaci od 15.10. bez zaseku; patch kodu EEKO za behu je bezpecny jen pri resetu EEKO (DEAD END 29).
 * ⇒ zebrik misto okamzite pojistky: 1) zasek ch5 2 s ⇒ lv_bounce S PATCHEM (init EEKO jako pri bootu), 2) zasek i potom (nebo strop FX8_NB bounce
 * za zapnuti) ⇒ puvodni pojistka. FX335 [M]: samovolny rozjezd za 4 s cekani 0/1 (historie 0/4) ⇒ cekani zruseno (jen prodluzovalo zasek).
 * [M FX336/FX337: 2×/T2 (krok 19 + zaverecny navrat) vyreseno bounce, zadna pojistka, konec bez mixeru, bez ERR70] ⇒ pevne (paka zrusena). */
#define FX8_OK2_MS  8000u   /* stupen 2: tak dlouho po bounce bez noveho zaseku = vyreseno (bounce ~1–2 s + 6 s provozu) */
#define FX8_NB      3u      /* strop reinitu s patchem za zapnuti (ochrana pred smyckou) */
/* LAD-OFF (24.10., FX338 [M] T2 krok 11: 1x3 4.1K → 3x3 ⇒ patch vypnut (FX40 duvod 1) ~100 ms PRED zoom bounce prepnuti [M FX339 BOOTFIX; „1,7 s po startu“ ❌] ⇒ zobrazovany buffer 0 zmen za 12 s,
 * user: spodni pulka sum, stoji az do REC; 5/6 behu T2) = zrcadlo zaseku po ZAPNUTI patche (DEAD END 29) ⇒ ch5 v nativnim x1 do FX8_OFFWIN_MS po vypnuti stoji
 * FX8_OFFN tiku (5/s) ⇒ jeden lv_bounce (init EEKO uz bez patche). */
#define FX8_OFFWIN_MS 15000u
#define FX8_OFFN      7u   /* ~1,4 s (v nativu ch5 jinak meni buffer kazdy snimek [M FX337: 77–150 zmen / okno]) */
/* FX340: FX339 [M] LAD-OFF zasek poznal (2,4 s po vypnuti), ale lv_bounce v nativu nic neudelal (PL_HW_ON 0) ⇒ lv_bounce_x(1) + vysledek do logu
 * (ch5 po bounce 5 zmen = vyreseno / FX8_OFFN tiku stoji = ne) se stavem LCD vetve EEKO (pole FX17) pri zaseku i po nem.
 * PRICINA (24.10. potvrzeno E+M+K, memory research_2026_10_24_te2_cache/ZPRAVA.md): radek te2 cte EEKO pres WB D-cache (MPU region 2), ARM ji neinvaliduje;
 * cmd2 nativu (FUN_01e17834) vezme zlomky ze stareho 32B radku (+0x2C..+0x4B, FIRE 9/17 a 3/17) ⇒ out 1016x224/225, 112C8 001C0911 (zdravy 720x480, 00550304).
 * Radek vypadne jen nahodnym vyhozenim (P ≈ exp(−λΔt), λ ≈ 1/s) ⇒ bounce ~100 ms po obnove selze ~57 %, po ~2,5 s 6/6. Deterministicka oprava = R1 (r1_set / te2_w:
 * EEKO cte kopii te2 necache) — LAD-OFF zustava jako pojistka a jeho citac (LT_OFF) jako mereni, ze R1 drzi. */
static uint32_t fx8_offw = 0, fx8_offb = 0, fx8_offr = 0, fx8_offt = 0;   /* fx8_offr navrat lv_bounce_x, fx8_offt cas po bounce (0 = necekame na vysledek) */
static void lad_off_log(uint32_t now, const char *what, uint32_t p)
{
    if (!fio_ok()) return;
    FILE *f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT"); if (!f) return;
    #define U(a) (*(volatile uint32_t *)((a) | 0x40000000u))
    char b[520]; int n = snprintf(b, sizeof(b), "t=%d FX8 LAD-OFF %s | ch5 %x | FX40 #%d pred %d ms duvod %d | bounce #%d ret %d | 6804 %x | EEKO maska %x +28 %x +2C %x mi %x out %dx%d",
                                  (int)now, what, (unsigned)p, (int)fx40_n, (int)(now - fx40_t), (int)fx40_why, (int)fx8_offb, (int)fx8_offr, (unsigned)shamem_read(0xC0F06804u),
                                  (unsigned)U(0x01E80548u), (unsigned)U(0x01E8053Cu + 0x28u), (unsigned)U(0x01E8053Cu + 0x2Cu),
                                  (unsigned)((U(0x01E8053Cu + 0x10u) << 16) | (U(0x01E8053Cu + 0x14u) & 0xFFFFu)), (int)U(0x01E81F74u + 4u), (int)U(0x01E81F74u + 0x10u));
    /* FX342 [M]: radek te2 v DRAM pri zaseku = po bounce (nativ) ⇒ stary radek v D-cache EEKO. S9: aktivni radek z mi (i,j) (log FX342 tiskl te2r_row = (1,0), aktivni je (1,4))
     * + podpis HW LCD (shamem jako M0): zasek 11590 04F9077F / 04FF077F, 112C8 001C0911, 11308 00550311; zdravy nativ 027F03BF / 00550304 / 00550304. */
    {   const uint32_t i1 = U(0x01E8053Cu + 0x10u), j1 = U(0x01E8053Cu + 0x14u);
        const uint32_t row = (i1 < 7u && j1 < 5u) ? (0x41E4C52Cu + i1 * 0x488u + j1 * 0xE8u) : te2r_row;
        static const uint8_t o[17] = { 0x00, 0x08, 0x10, 0x14, 0x18, 0x1C, 0x20, 0x24, 0x28, 0x2C, 0x30, 0x34, 0x38, 0x3C, 0x40, 0x44, 0xD0 };
        if (n > (int)sizeof(b) - 1) n = (int)sizeof(b) - 1;
        n += snprintf(b + n, sizeof(b) - n, " | LCD 11590 %x 112C8 %x 11308 %x | R1 red %d pool %x", (unsigned)shamem_read(0xC0F11590u), (unsigned)shamem_read(0xC0F112C8u), (unsigned)shamem_read(0xC0F11308u), (int)r1_red, (unsigned)MEM(r1_pool[5]));
        if (row) { if (n > (int)sizeof(b) - 1) n = (int)sizeof(b) - 1;
            n += snprintf(b + n, sizeof(b) - n, " | te2 %x:", (unsigned)row);
            for (int k = 0; k < 17 && n < (int)sizeof(b) - 12; k++) n += snprintf(b + n, sizeof(b) - n, " %x", (unsigned)MEM(row + o[k])); } }
    #undef U
    if (n > (int)sizeof(b) - 2) n = (int)sizeof(b) - 2;
    b[n++] = '\n';
    FIO_WriteFile(f, b, n); FIO_CloseFile(f);
}
static uint32_t fx8_st = 0, fx8_t = 0, fx8_nb = 0, fx8_ok2 = 0, fx8_fb = 0, fx8_pse = 0, ps_was = 0, fx17s_done = 0;   /* fx8_st 0 klid, 2 po bounce s patchem */
static void fx8_lad_log(uint32_t now, const char *what, uint32_t p)
{
    if (!fio_ok()) return;
    FILE *f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT"); if (!f) return;
    char b[320]; int n = snprintf(b, sizeof(b), "t=%d FX8 LAD %s | ch5 %x | od konce prehravace %d ms | FIRE v rade %d, patch n %d | 6804 %x disp %d | bounce %d ok %d, stara %d | LCD 11590 %x 112C8 %x 11308 %x | R1 red %d pool %x\n",
                                  (int)now, what, (unsigned)p, fx8_pse ? (int)(now - fx8_pse) : -1, (int)e2f_run, (int)eeko_crop_n, (unsigned)shamem_read(0xC0F06804u),
                                  display_is_on() ? 1 : 0, (int)fx8_nb, (int)fx8_ok2, (int)fx8_fb,
                                  (unsigned)shamem_read(0xC0F11590u), (unsigned)shamem_read(0xC0F112C8u), (unsigned)shamem_read(0xC0F11308u), (int)r1_red, (unsigned)MEM(r1_pool[5]));   /* S9: zrcadlo te2 v D-cache EEKO pri ZAPNUTI (hypoteza) */
    FIO_WriteFile(f, b, n); FIO_CloseFile(f);
}
static void fx8_step(uint32_t now)
{
    static uint32_t lp = 0, same = 0, mv = 0;   /* mv: zmeny ch5 po bounce LAD-OFF */
    fx17_write(now);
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
    if (ps.on) fx8_pse = 0u; else if (ps_was) fx8_pse = now | 1u;   /* LAD: konec sezeni prehravace (do logu) */
    ps_was = ps.on ? 1u : 0u;
    if (ho_ext) { same = 0; mv = 0; fx8_offt = 0u; fx8_st = 0u; ho_lad++; return; }   /* H1: externi vystup ⇒ LCD vetev EEKO stoji z principu (ch5 C0F04508 bez zmen)
                                                                                     * ⇒ zadny LAD / LAD-OFF bounce ani pojistka (R10 HC3: smycka restartu = resync monitoru) */
    if (!eeko_crop_on) {   /* LAD-OFF: zasek LCD po VYPNUTI patche v nativnim x1 (1x3 → 3x3) */
        fx8_st = 0u;
        if (fx_pwr_ev) { fx8_offt = 0u; same = 0; return; }   /* po vypinaci nic (ani log) */
        const int ok = lv && !LV_PAUSED && lv_dispsize == 1 && !gui_menu_shown() && !ps.on && !RECORDING && display_is_on()
                       && !(&crop_preset_index && (crop_preset_index == 12 || crop_preset_index == 13));   /* OG3: 5.8K / 5.7K 1.53 (7,4–15 sn/s, OG2 / OG1) = mimo opraveny rezim ⇒ zadny bounce */
        const uint32_t p = MEM(0xC0F04508u);
        if (fx8_offt) {   /* FX340: vysledek bounce — 1 s na rozjezd, pak ch5 5 zmen = vyreseno / FX8_OFFN tiku stoji = ne / jinak po FX8_OK2_MS bez vysledku */
            if ((int32_t)(now - fx8_offt) < 1000) { lp = p; same = 0; mv = 0; return; }
            if (!ok || (int32_t)(now - fx8_offt) > (int32_t)FX8_OK2_MS) { lvfix_tev[LT_OFF_BAD]++; lad_off_log(now, "bez vysledku (menu / REC / strop)", p); fx8_offt = 0u; same = 0; return; }
            if (p == lp) same++; else { same = 0; mv++; }
            lp = p;
            if (mv >= 5u) { lvfix_tev[LT_OFF_OK]++; lad_off_log(now, "VYRESENO: ch5 po bounce bezi", p); fx8_offt = 0u; same = 0; }
            else if (same >= FX8_OFFN) { lvfix_tev[LT_OFF_BAD]++; lad_off_log(now, "NEVYRESENO: ch5 po bounce stoji", p); fx8_offt = 0u; same = 0; }
            return;
        }
        if (fx40_n != fx8_offw && now - fx40_t < FX8_OFFWIN_MS && ok) {
            if (p == lp) same++; else same = 0;
            lp = p;
            if (same >= FX8_OFFN && !lvg_gate(LVG_OFF, now)) same = 0;   /* LVG1: rozpocet ⇒ pockat dalsich ~1,4 s (okno FX8_OFFWIN_MS bezi dal) */
            if (same >= FX8_OFFN) { same = 0; fx8_offw = fx40_n; fx8_offb++; fx8_offr = 0u; lvfix_tev[LT_OFF]++;
                lad_off_log(now, "ch5 stoji po vypnuti patche => lv_bounce", p);
                fx8_offr = (uint32_t)lvg_bounce(LVG_OFF, fx40_n, 1);
                if (fx8_offr) fx8_offt = (uint32_t)get_ms_clock() | 1u;
                else { lvfix_tev[LT_OFF_BAD]++; lad_off_log(now, "bounce NEPROVEDEN", p); } }
        } else same = 0;
        return;
    }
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
    if (fx8_st == 2u && now - fx8_t >= FX8_OK2_MS) { fx8_ok2++; lvfix_tev[LT_LAD_OK]++; fx8_lad_log(now, "VYRESENO: po bounce s patchem bez zaseku", p); fx8_st = 0u; }   /* LAD: FX8_OK2_MS bez noveho zaseku */
    if (same < 10u) return;
    same = 0;
    if (ps.on) {   /* FX304 [M r4ob2 t=179369, okno24 t=354533]: obe zasahy pojistky padly do sezeni prehravace (displej drzi prehravac, ch5 smi stat) ⇒ lepivy fx8_off
                    * ⇒ kazdy dalsi 1x3 bez orezoveho patche = „mixer“ (user 22.10.) ⇒ v sezeni prehravace jen zapsat, nic nevracet */
        fx8_psn++;
        if (fio_ok()) { FILE *f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT"); if (f) { char b[120]; int n = snprintf(b, sizeof(b), "t=%d FX304 FX8 pojistka v prehravaci potlacena #%d (ch5 %x stoji 2 s)\n", (int)now, (int)fx8_psn, (unsigned)p); FIO_WriteFile(f, b, n); FIO_CloseFile(f); } }
        return;
    }
    if (!lvg_gate(LVG_LAD, now)) return;   /* LVG1: jiny zdroj reinitoval < 5 s / strop za minutu ⇒ nic nemenit, dalsi kontrola za 2 s zaseku */
    if (c169_own) { if (!c169_lreq) c169_lreq = c169_ladn ? 2u : 1u; return; }   /* C169: vlastni zebrik v c169_tick (bounce s orezem, pak C169 VYP); FIRE zebrik / pojistka beze zmeny */
    if (!fx_pwr_ev) {   /* LAD: zasek mimo prehravac ⇒ reinit LV S PATCHEM (EEKO si ho nacte pri initu jako pri bootu, DEAD END 29); stara pojistka az kdyz ani to */
        if (fx8_st == 0u && fx8_nb < FX8_NB) {
            fx8_st = 2u; fx8_t = now; fx8_nb++; lvfix_tev[LT_LAD]++;
            if (fx17_done && !fx17s_done) { fx17s_done = 1u; fx17_have = 0; fx17_done = 0; }   /* FX17 jednou i pro zasek (ZDRAVY 15 s ho po bootu spotreboval) */
            if (!fx17_have) fx17_snap(now, 1);
            fx8_lad_log(now, "ch5 stoji 2 s ⇒ lv_bounce S PATCHEM", p);
            lvg_bounce(LVG_LAD, 1, 0); return;
        }
        fx8_lad_log(now, fx8_st == 2u ? "zasek i po bounce s patchem ⇒ stara pojistka" : "strop bounce ⇒ stara pojistka", p);
        fx8_fb++;
    }
    fx8_st = 0u;
    fx8_trip++; fx8_off = 1; lvfix_tev[LT_LAD_POJ]++;
    if (!fx17_have) fx17_snap(now, 1);   /* FX17: stav PRED vracenim patche */
    fx40_why = 5; eeko_crop_patch(0);
    hist_win_tick(1);   /* FX22: okno histogramu zpet na 720 (bezna cesta) */
    for (uint32_t i = 0; i < te2s_n; i++) { te2_w(te2s_rw[i] + 0x10u, te2s_w[i][14]); te2_w(te2s_rw[i] + 0x14u, te2s_w[i][15]);
        te2_w(te2s_rw[i] + 0x18u, 1u); te2_w(te2s_rw[i] + 0x1Cu, 1u);   /* FX19: inst1 zpet na FIRE stav (H nativ, V 1/1 = B1477) */
        te2_w(te2s_rw[i] + 0x30u, te2s_w[i][10]); te2_w(te2s_rw[i] + 0x38u, te2s_w[i][11]); te2_w(te2s_rw[i] + 0x3Cu, te2s_w[i][12]); }   /* FX26: H decim/frakce zpet (FX25: po pojistce „mixer“ s 90/119) */
    for (uint32_t i = 0; i < te2s_n; i++) te2_w(te2s_rw[i] + 0xD0u, te2s_w[i][13]);   /* FX17: topologie platna zpet (jinak platno bez orezu = nic nespusti) */   /* FX9: te2 NEvracet (bez patche se pole orezu nepouzivaji; navrat nativnich radku + hned bounce = rozsypany obraz FX8) */
    h2_fix();   /* H2: pomery platna k vracenym H polim LCD */
    if (fio_ok()) { FILE *f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT"); if (f) { char b[120]; int n = snprintf(b, sizeof(b), "t=%d FX8 POJISTKA: ch5 %x stoji 2 s ⇒ patch pryc, te2 zpet, lv_bounce\n", (int)now, (unsigned)p); FIO_WriteFile(f, b, n); FIO_CloseFile(f); } }
    lvg_bounce(LVG_LAD, 2, 0);
}
static volatile int bs_active; static int rr_busy(uint32_t now);   /* LVG1: hlidac stoji za uvodni obrazovky a ukladani po REC (definice nize) */
static void wd_step(uint32_t now, int sec)   /* BETA9: 5×/s registry, 1×/s statistika developu */
{
    r1_tick(now, sec);   /* R1 */
    if (sec) apo_tick(now);   /* APO2 */
    fx8_step(now);    /* FX8 */
    static uint32_t prev[WD_NR]; static int frames_bad = 0;
    fx5_step(now);   /* FX5 */
    if (sec) {
        uint32_t late = wd_late; wd_late = 0; wd_fps = late;       /* snimku/s s oknem STOP→START > 2700 us (info) */
        if (late > wd_late_max) wd_late_max = late;
        {   const uint32_t k = ow_i & 15u, om = ow_max;   /* FX250: okno mimo REC po sekundach; snimek 16 s pri startu REC (pro LVR) */
            ow_r[k][0] = (uint16_t)(om > 65535u ? 65535u : om); ow_r[k][1] = (uint16_t)ow_26; ow_r[k][2] = (uint16_t)late; ow_r[k][3] = (uint16_t)pyr_rep_s;
            ow_mean_last = ow_n ? ow_sum / ow_n : 0u; ow_sum = 0; ow_n = 0;   /* TS1 */
            ow_i++; ow_max = 0; ow_26 = 0;
            if (&crop_aclive && &crop_ac_lhit) {   /* FX252 CM53 mimo REC v 1x3 */
                const uint32_t ch = crop_ac_lhit, cmi = crop_ac_lmiss, cx = crop_ac_mism;
                if (!lvfix_on || !lv || LV_PAUSED || RECORDING || gui_menu_shown() || fx_pwr_ev) { if (crop_aclive) crop_aclive = 0; if (cm_s >= 5u) cm_close(now, ch, cmi, cx); cm_s = 0; }   /* FX258: rozpracovana faze ≥ 5 s se zapocita (driv zahozena ⇒ 3 behy bez paru) */
                else {
                    if (!cm_s) { cm_h0 = ch; cm_m0 = cmi; cm_x0 = cx; cm_pyr = 0; cm_n27 = 0; cm_wmax = 0; cm_post = (rr_recend && now - rr_recend < 5000u) ? 1u : 0u; crop_aclive = 1;
                                 for (int i = 0; i < 5; i++) cm_c0[i] = cm_cc(i); }   /* CC1 */
                    cm_s++; cm_pyr += pyr_rep_s; cm_n27 += late; if (om > cm_wmax) cm_wmax = om;
                    if (cm_s >= CM_PH_S) cm_close(now, ch, cmi, cx);   /* FX258: spolecny helper */
                }
            }
            if (RECORDING) { if (!ow_snap_ok) { for (uint32_t j = 0; j < 16u; j++) for (int q = 0; q < 4; q++) ow_snap[j][q] = ow_r[(ow_i + j) & 15u][q]; ow_snap_ok = 1; } }
            else { ow_snap_ok = 0; if (rq.n || rq.on) { hp_log_on = rq.on; hp_log_n = rq.n; rq.on = 0; rq.n = 0; } } }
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
    /* LVG1 HLIDAC (Preview guard) — kriteria jen merena (R11 1.3): D1 develop < 1/2 celych snimku za s (why 3), D2 otisk obrazu stoji 2 s (why 4;
     * fz_half jen do logu), D4 19 registru proti naucenemu stavu (why 2). Bez pyramidy (AABB/typ B restart nezmeni). Odchylka 2 kontroly = 0,4 s.
     * Preuceni (R11 1.2/7: drive wd_have nuloval jen lv_bounce ⇒ po zmene Crop mood stary wd_good ⇒ 1 zbytecny reinit na kazdou zmenu):
     *   nova epocha FIRE (e2f_ep: mezera STOP > 120 ms = restart / zoom / Pause-Resume) ⇒ naucit znovu;
     *   aplikace Crop mood (crop_rec crop_e1[0]), preset, 6804, hrana lv 0→1 ⇒ naucit znovu + nove LV sezeni (strop LVG_WD_MAX od nuly).
     * Za REC, v menu, za uvodni obrazovky, obnovy po REC / startu LV (pr_state, ukladani), prehravace a serie NIC (ani NotifyBox) — po REC to resi PL68. */
    static uint32_t s_ep = 0, s_e1 = 0, s_pi = 0, s_68 = 0, wd_lvn = 0, wd_inc = 0, wd_clr = 0, wd_gave = 0; static int s_lv = 0;
    {   const uint32_t e1 = &crop_e1[0] ? crop_e1[0] : 0u, pi = &crop_preset_index ? (uint32_t)crop_preset_index : 0u,
                       r68 = (lv && !LV_PAUSED && lv_dispsize == 1) ? (uint32_t)shamem_read(0xC0F06804u) : s_68;   /* 6804 jen v x1 (B1464: pri navratu z x5 se prepne driv nez dispsize) */
        const int lvn = lv ? 1 : 0, sess = (e1 != s_e1) || (pi != s_pi) || (r68 != s_68) || (lvn && !s_lv);
        if (sess || e2f_ep != s_ep) {
            if (wd_have) lvg_relearn++;
            wd_have = 0; wd_okrun = 0; wd_badrun = 0; wd_inc = 0;
            if (sess) { wd_lvn = 0; wd_gave = 0; }
            s_ep = e2f_ep; s_e1 = e1; s_pi = pi; s_68 = r68; }
        s_lv = lvn; }
    const int eff = lvg_eff(), inj = wd_inj_until && (int32_t)(wd_inj_until - now) > 0;   /* inj: test lvdbg (injekce D1) */
    if (wd_inj_until && !inj) wd_inj_until = 0;
    if (!eff || ser_on || !lvfix_on || !lv || LV_PAUSED || lv_dispsize != 1 || gui_menu_shown() || !pset_armed || !init_gate()
        || RECORDING || bs_active || pr_state || ps.on || rr_busy(now) || fx_pwr_ev || ml_shutdown_requested)
        { wd_okrun = 0; wd_badrun = 0; return; }
    uint32_t cur[WD_NR]; int same = 1;
    for (int i = 0; i < WD_NR; i++) { cur[i] = shamem_read(wd_reg[i]); if (cur[i] != prev[i]) same = 0; prev[i] = cur[i]; }
    if (!wd_have) {
        if (same && !frames_bad && !inj) { if (++wd_okrun >= 15u) { for (int i = 0; i < WD_NR; i++) wd_good[i] = cur[i]; wd_mask = (1u << WD_NR) - 1u; wd_have = 1; lvg_fail_run = 0; lvg_held = 0; } }   /* 3 s; HOLD1: stabilni zdravy stav uvolni hlidac */
        else wd_okrun = 0;
        return;
    }
    uint32_t why = (frames_bad || inj) ? 3u : (wd_frozen && !e3_left && !e2_arm ? 4u : 0u), wr = 0;
    for (int i = 0; i < WD_NR && !why; i++) if ((wd_mask & (1u << i)) && cur[i] != wd_good[i]) { why = 2; wr = wd_reg[i]; }
    if (!why) { wd_badrun = 0; if (wd_inc && ++wd_clr >= 10u) { wd_inc = 0; wd_clr = 0; } return; }   /* incident konci po 2 s bez odchylky */
    wd_clr = 0;
    if (++wd_badrun < 2u) return;                              /* odchylka 2 kontroly = 0,4 s */
    if (!wd_inc) { wd_inc = 1; wd_why = why; wd_why_reg = wr; lvfix_tev[LT_LVG_DET]++;
        if (lvfix_tev[LT_LVG_DET] <= 24u) lvg_log(now, LVG_WD, (why << 24) | (wr & 0xFFFFFFu), eff == 1 ? "DETEKCE Log-only bez zasahu (duvod>>24: 2 reg 3 develop 4 stoji)" : "DETEKCE (duvod>>24: 2 reg 3 develop 4 stoji)"); }
    if (eff == 1) return;                                      /* Log-only (debug kit): jen zmerit */
    /* HOLD1 (user 31.10., B2 FX453: 15 reinitu, ok 0, blikani + ruzova): 2 reinity po sobe bez uzdraveni (BOOT, PLAY i WD) ⇒ reinit stav neopravuje ⇒ dal jen log, dokud se FIRE
     * samo neuzdravi (stabilni uceni 3 s, wd_have) — pocitadlo NEZAVISLE na LV sezeni (restart LV z prehravace ho nenuluje). */
    if (lvg_fail_run >= 2u) { if (!lvg_held) { lvg_held = 1; lvfix_tev[LT_LVG_GIVEUP]++; lvg_log(now, LVG_WD, why, "HOLD: 2 reinity po sobe bez uzdraveni - hlidac dal jen loguje (do stabilniho stavu)"); } return; }
    if (wd_lvn >= LVG_WD_MAX) { if (!wd_gave) { wd_gave = 1; lvfix_tev[LT_LVG_GIVEUP]++; lvg_log(now, LVG_WD, why, "GIVEUP: strop hlidace na LV sezeni (dal nic do zmeny rezimu)"); } return; }
    if (lvg_bounce(LVG_WD, (why << 24) | (wr & 0xFFFFFFu), 0)) { wd_n++; wd_lvn++; wd_inc = 0; }   /* rozpocet (5 s od jakehokoli reinitu) hlida arbitr */
}
/* ═══ PL39 — NACITACI OBRAZOVKA PO ZAPNUTI + KONTROLA STARTU FIRE ═══════════════════════════════════════
 * Cerna obrazovka „Magic Lantern“ + „Loading“ od nacteni modulu, dokud FIRE nahled neni zdravy: develop cele snimky (>= 2200 r.)
 * >= 12/s 2 s po sobe, obraz nestoji. Mimo 1x3 / FIRE OFF: az LV bezi 1 s. Nezdravy 5 s ⇒ reinit LV (max 2×) + zapis BOOTFIX.TXT
 * s duvodem a registry, ktere se lisi od reference ML/DATA/FIREREF.TXT (ulozi se pri prvnim zdravem startu). Strop 15 s. */
static CONFIG_INT("lvfix.bootscr", bs_on, 1);
void PauseLiveView(void); int ResumeLiveView(void);
extern int kib_global_draw_lv(int on) __attribute__((weak));   /* GDI1: jadro (zebra.c) — Global Draw v LV zapnout/vypnout, vraci predchozi hodnotu */
static volatile int bs_gd_prev = 0;   /* GDI1: Global Draw (bit 0) pred uvodni obrazovkou — obnovi se v bs_end */
static volatile int bs_active = 1, bs_closing = 0; static volatile uint32_t bs_close_t = 0; static volatile uint32_t bs_t0 = 0, bs_lv0 = 0, bs_ok_s = 0, bs_fix_n = 0;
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
    (void)h;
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
/* KIB HF3 (user 05.11. FX493: „pri startu jsou na HDMI po stranach videt pozadi“): na HDMI 1080 je videt cela BMP 960x540 (×2) a izolace palety
 * jadra kryje jen LCD ⇒ intro na externim vystupu pres celou BMP (fill + kopie cele BMP); texty na stredu BMP beze zmeny. LCD beze zmeny. */
static int bs_hd(void) { return hdmi_code >= 5 || ext_monitor_hdmi; }
static void bs_fill(int c) { if (bs_hd()) bmp_fill(c, BMP_W_MINUS, BMP_H_MINUS, BMP_TOTAL_WIDTH, BMP_TOTAL_HEIGHT); else bmp_fill(c, 0, 0, 720, 480); }
static void bs_draw(uint32_t now)
{
    if (gui_menu_shown() || FATAL_UP) return;   /* RC2: intro nesmi prekreslit fatalni hlasku */
    BMP_LOCK( bmp_draw_to_idle(1); bs_fill(COLOR_BLACK); bs_text(now); bmp_idle_copy(1, bs_hd()); bmp_draw_to_idle(0); )   /* PL45: jako EOS M slim — skryty buffer, pak cely najednou */
}
/* INTRO (TODO prod #14, user 22.10.): 1. faze = nazev vydani + verze, 2. faze = Special thanks (seznam schvaluje user).
 * Nacitani samo trva od nacteni modulu ~1,2 s (1x1, mimo FIRE) / ~2,2–3,2 s (1x3) ⇒ obrazovka drzi aspon INTRO_MIN_MS (0 = nikdy neprodluzovat);
 * neplati pro foto bez LV / Canon prehravani ani strop 15 s. Texty mimo kontrolni body hlidace bs_task (x 100 / 620 na y 240, x 360 na y 40 / 440). */
#define INTRO_THANKS_MS 1500
#define INTRO_MIN_MS    3000
/* Special thanks: 1. blok = kdo pracoval na 5D3 (git + Mercurial archiv ML + forum, research_2026_10_27_credits), 2. blok = dalsi vyvojari ML (git, CREDITS.txt).
 * Rozlozeni overeno nahledem z RBF fontu: tools/intro_preview.py (sirky, kontrolni body) — pri zmene textu pustit znovu. */
static const char *const intro_names1[] = { "a1ex   g3gg0   Danne   asintes   Bilal", "Ilia3101   names_are_hard   dfort   nanomad", "stephen-e   kitor   Coutts   Audionut   masc", "bouncyball   Chris Miller   David Milligan", "Pawel Pluciennik   Antony Pavlov   Erwin Houtsma" };
static const char *const intro_names2[] = { "Trammell Hudson  scrax  Miyake  pravdomil  Marsu42  Mathew Kelly  Albert Shih",
                                            "coon  jplxpto  escho  Pelican  Gr3g01  1%  nikfreak  tecgen  Arm.Indy  SztupY",
                                            "Maqs  Rafael Brune  Jarno Paananen  Vinicius Atique  GregoryO  Nicholas Sherlock",
                                            "ArcziPL  Alessandro Profiti  Andreas Kotes" };
static volatile int intro_ph = 0; static volatile uint32_t intro_t0 = 0, intro_t2 = 0;
static volatile uint32_t intro_hd_t = 0;   /* FX523: prvni cas, kdy je cesta Evf = HDMI (hp_pdm 3) */
static volatile int ia_cand = 0, ia_on = 0, ia_key = 0, ia_drawn = 0, ia_cl = 0;   /* alternate intro page (see ia_step) */
static int intro_done(uint32_t now)
{
    if (ia_on) return ia_key;   /* alternate page ends on a key */
    if ((int32_t)(now - intro_t0) < INTRO_MIN_MS) return 0;
    /* FX523 (FX522 [M]: INTRO 3,3–6,3 s, cesta HDMI az 6,0 s (HPD 3,8 s) ⇒ monitor se teprve synchronizuje, user „Special thanks se neukazuje“): na externim vystupu
     * drzet do 2,5 s po ustaleni cesty HDMI, strop 10 s od startu intra; LCD beze zmeny (lvfix_out_lcd 1 nebo neurcito ⇒ hotovo) */
    if ((int32_t)(now - intro_t0) >= 10000) return 1;
    if (hp_pdm() == 3u) { if (!intro_hd_t) intro_hd_t = now | 1u; return (int32_t)(now - intro_hd_t) >= 2500; }
    return lvfix_out_lcd() != 0;
}
static void intro_center(int f, int y, const char *s) { bmp_printf(f, 360 - bmp_string_width(f, s) / 2, y, "%s", s); }
/* LOGO1 (10.11.2026, user): ikonu ML (puvodni barvy) kresli jadro v boot_screen_title (od startu); lvfix jen blika diodou (500 ms) na 1. strane intra.
 * Weak: se starym jadrem bez boot_screen_led dioda neblika (modul se nacte). */
extern void __attribute__((weak)) boot_screen_led(int on);
static void bs_text(uint32_t now)
{
    if (!intro_ph) {
        boot_screen_title();   /* KIB: totez, co jadro nakreslilo od startu (LOGO1: vc. ikony ML) */
    } else {
        intro_center(FONT(FONT_LARGE, COLOR_WHITE, COLOR_BLACK), 50, "Special thanks");
        for (int i = 0; i < (int)COUNT(intro_names1); i++) intro_center(FONT(FONT_MED, COLOR_GRAY(80), COLOR_BLACK), 95 + 28 * i, intro_names1[i]);
        for (int i = 0; i < (int)COUNT(intro_names2); i++) intro_center(FONT(FONT_SMALL, COLOR_GRAY(60), COLOR_BLACK), 245 + 15 * i, intro_names2[i]);
        intro_center(FONT(FONT_MED, COLOR_GRAY(60), COLOR_BLACK), 318, "and the whole Magic Lantern community");
        intro_center(FONT(FONT_SMALL, COLOR_YELLOW, COLOR_BLACK), 368, "by MajiQu & Claude Opus");   /* LOGO2: zlute jako „THE KING IS BACK“ (user 10.11.) */   /* user 27.10.: autori buildu jako podpis pod podekovanim (ne na 1. strane) */
    }
    ld_spin(LD_SPIN_X, LD_SPIN_Y, COLOR_GRAY(60), COLOR_GRAY(40), now);   /* LD2: ikona nacitani dole uprostred (seda, nezari — user) */
}
int bmp_is_on(void); uint8_t bmp_getpixel(int x, int y);
/* Alternate second intro page: a 720x480 8-bit image appended after the ELF of this module (the Makefile appends lvfix_tab.bin; TCC loads the .mo
 * section by section, so the appended data is never read or allocated at load). Indices are masked per word (xorshift32) and end with a check word;
 * palette ia_pal is 0x03YYUUVV (like the core PB table: Y 0..235, signed U/V; entries 0 and 2 are black = borders and COLOR_BLACK). Drawn through the
 * idle buffer like bs_draw, palette like the core bs_palette (restored by boot_screen_end). The page stays until any key (lvfix_keypress only sets a flag).
 * LV only; nothing after the first power-off event. Missing data or a bad check word => the normal Special thanks page. Read in 8 kB chunks (fio_malloc). */
#define IA_FILE "ML/MODULES/LVFIX.MO"
#define IA_LEN  (720 * 480 + 4)
static int ia_sel(int m, int d)   /* RTC selector of the alternate page */
{
    uint32_t h = (uint32_t)(m * 32 + d) * 0x9E3779B1u;
    h ^= h >> 15; h *= 0x85EBCA77u; h ^= h >> 13;
    return h == 0xD6A19411u || h == 0xE31D76FDu;
}
static const uint32_t ia_pal[256] = {
    0x03000000, 0x03ea0000, 0x03000000, 0x03e20000, 0x03d002fd, 0x03c301fe, 0x03bbff00, 0x03b3fb05,
    0x03b200ff, 0x03acfe02, 0x03a8f907, 0x03a5fb04, 0x03a2f809, 0x03a0f806, 0x03a2fe01, 0x039efb04,
    0x039cfa05, 0x039bfa05, 0x039af809, 0x0398f807, 0x0397f906, 0x0396fc02, 0x0395f805, 0x0392f909,
    0x0391f905, 0x038df90a, 0x0389f90c, 0x038ffb03, 0x038e01ff, 0x038bfb03, 0x0388fc04, 0x0386fb07,
    0x0384f808, 0x0382fd02, 0x0380f80c, 0x037df909, 0x037dfa05, 0x0378fa09, 0x037a0100, 0x0378fb04,
    0x0374fc05, 0x0372f80c, 0x036ffa09, 0x036ffb05, 0x036cfb07, 0x036af80d, 0x0368fa0a, 0x0364f60f,
    0x036e01fe, 0x0368fd03, 0x0366fb05, 0x0364ff01, 0x0364fc08, 0x0362f70a, 0x0361fc04, 0x035fff00,
    0x035ffa0b, 0x035ef60d, 0x035dfc06, 0x035bf907, 0x035b01ff, 0x035801fe, 0x0359fd02, 0x035802fc,
    0x0359f610, 0x0358f80d, 0x0358f80c, 0x0358fb09, 0x0356f80b, 0x0353f80c, 0x0356ff01, 0x0355fb04,
    0x0352fc07, 0x0351f809, 0x035601ff, 0x035501fe, 0x035201ff, 0x0353fe00, 0x0351ff01, 0x034fff01,
    0x034e0000, 0x034ffc04, 0x034efd01, 0x0350f70e, 0x034cf611, 0x034df90b, 0x0349f70e, 0x034cfc07,
    0x034af80a, 0x0346f80c, 0x034dfd03, 0x034afd04, 0x0349fc04, 0x0347fc07, 0x0345f80a, 0x0342f80b,
    0x034d00ff, 0x034aff00, 0x0348fd03, 0x03470000, 0x0347fd03, 0x0347fc04, 0x0346fc04, 0x0346fc04,
    0x0346ff01, 0x0345fd04, 0x0344fe01, 0x0345fc04, 0x0343fd02, 0x0344fc04, 0x0343fc04, 0x0343fe01,
    0x0343ff00, 0x0342fd05, 0x0341fd03, 0x0340fe02, 0x033efe03, 0x0340fb07, 0x033ffc04, 0x033efc04,
    0x033ffe02, 0x033efd02, 0x033efe01, 0x033dffff, 0x033ff70e, 0x033df90b, 0x033cfa09, 0x033cfc04,
    0x033bfd06, 0x0339fa08, 0x033cff01, 0x033bfd03, 0x033bfd03, 0x033afd03, 0x033afc04, 0x0339fc04,
    0x0337fc05, 0x033afe01, 0x0338ff01, 0x0338fd03, 0x03370001, 0x0336ff02, 0x0338fc02, 0x0336fc04,
    0x0335fd02, 0x0337f811, 0x0334f90b, 0x0335fb07, 0x0330f90c, 0x0335fc04, 0x0334fd05, 0x0333fb06,
    0x032ffa0a, 0x0334fe02, 0x0334fd02, 0x0333fd03, 0x0332fc04, 0x0331fd04, 0x0330fb05, 0x032efb07,
    0x032afa0a, 0x0332ff00, 0x0330fe03, 0x0330ff01, 0x0330fe02, 0x032ffe03, 0x032ffd04, 0x032efe01,
    0x032eff02, 0x032efe03, 0x032dfd04, 0x032cfe01, 0x032cfe04, 0x032cfe02, 0x032cfd04, 0x032aff01,
    0x032bfd04, 0x0329fe06, 0x032afe03, 0x0328fe03, 0x0329fb06, 0x0328fb07, 0x0327fd05, 0x0328ff02,
    0x0328fe02, 0x0327ff02, 0x0327fd03, 0x0326fe03, 0x0326fd04, 0x0325ff00, 0x0327f90d, 0x0324fb09,
    0x0325fd05, 0x0322fa08, 0x0324fe04, 0x0322fc05, 0x0323fe04, 0x0322fd04, 0x0321fd05, 0x0323fe02,
    0x0321fd03, 0x0320fd04, 0x0322ff01, 0x0320ff02, 0x031fff02, 0x0320fd02, 0x031ffd04, 0x031efe02,
    0x031ffb09, 0x031dfd05, 0x031dfd04, 0x031cfc05, 0x031dff01, 0x031cfe02, 0x031bfe04, 0x031bfb08,
    0x031afd05, 0x0319fd04, 0x0316fb09, 0x031c00fe, 0x031aff01, 0x0319ff01, 0x031800ff, 0x0317fe04,
    0x0316ff01, 0x0316fe03, 0x0316fd05, 0x0314ff01, 0x0314ff03, 0x0313ff01, 0x0314fc05, 0x03110000,
    0x0311fd06, 0x0310ff02, 0x030efc07, 0x030fff01, 0x030eff01, 0x030cfe03, 0x030d0000, 0x030b02ff,
    0x030aff01, 0x0309fd06, 0x0307fe04, 0x0306ff02, 0x03040100, 0x03010001, 0x03ea0000, 0x03000000,
    0x035aea69, 0x0350ed5e, 0x0344f150, 0x0337f33f, 0x032af72f, 0x031dfa1f, 0x03000000, 0x03000000
};
static const short ia_px[4][2] = { { 40, 40 }, { 680, 40 }, { 40, 440 }, { 680, 440 } };
static uint8_t ia_chk[4]; static int ia_tries = 0;
static void ia_pal_set(void)
{
    if ((LCD_Palette[0] & 0xF0000000) != 0xC0000000) return;   /* tabulka Canonu jeste neni naplnena (jako bs_palette) */
    for (int c = 0; c < 0x100; c++) { EngDrvOut(LCD_Palette[3 * c], ia_pal[c]); EngDrvOut(LCD_Palette[3 * c + 0x300], ia_pal[c]); }
}
static int ia_draw(void)
{
    if (fx_pwr_ev || gui_menu_shown() || FATAL_UP || ++ia_tries > 20) return 0;
    uint32_t sz = 0; if (FIO_GetFileSize(IA_FILE, &sz) != 0 || sz < IA_LEN + 0x10000u) return 0;
    FILE *f = FIO_OpenFile(IA_FILE, O_RDONLY | O_SYNC); if (!f) return 0;
    if (FIO_SeekSkipFile(f, sz - IA_LEN, SEEK_SET) != (int64_t)(sz - IA_LEN)) { FIO_CloseFile(f); return 0; }
    uint8_t *b = fio_malloc(8192); if (!b) { FIO_CloseFile(f); return 0; }
    int ok = 1; uint32_t r = 0x6A09E667u;
    BMP_LOCK(
        bmp_draw_to_idle(1); bs_fill(COLOR_BLACK);
        uint8_t *const v = bmp_vram();
        for (int off = 0; v && off < 720 * 480; off += 8192) {
            const int n = MIN(8192, 720 * 480 - off);
            if (FIO_ReadFile(f, b, n) != n) { ok = 0; break; }
            uint32_t *const w = (uint32_t *)b;
            for (int i = 0; i < n / 4; i++) { r ^= r << 13; r ^= r >> 17; r ^= r << 5; w[i] ^= r; }
            for (int i = 0, q = off; i < n; i++, q++) v[(q / 720) * BMPPITCH + q % 720] = b[i];
        }
        if (!v) ok = 0;
        if (ok) { uint32_t t = 0; r ^= r << 13; r ^= r >> 17; r ^= r << 5; ok = FIO_ReadFile(f, &t, 4) == 4 && (t ^ r) == 0x7E3A91C5u; }   /* kontrolni slovo */
        if (ok) { ia_pal_set(); bmp_idle_copy(1, bs_hd()); }
        bmp_draw_to_idle(0);
    )
    fio_free(b); FIO_CloseFile(f);
    if (ok) for (int k = 0; k < 4; k++) ia_chk[k] = bmp_getpixel(ia_px[k][0], ia_px[k][1]);
    return ok;
}
static void ia_step(void)   /* bs_task every 25 ms, only with ia_on */
{
    if (gui_menu_shown()) return;
    if (!bmp_is_on()) bmp_on();
    if (ia_key || bs_closing) {   /* po klavese cista cerna (COLOR_BLACK je cerna v obou paletach) ⇒ zadny problik pri navratu palety */
        if (!ia_cl) { ia_cl = 1; BMP_LOCK( bmp_draw_to_idle(1); bs_fill(COLOR_BLACK); bmp_idle_copy(1, bs_hd()); bmp_draw_to_idle(0); ) }
        return;
    }
    int bad = !ia_drawn;
    for (int k = 0; k < 4 && !bad; k++) if (bmp_getpixel(ia_px[k][0], ia_px[k][1]) != ia_chk[k]) bad = 1;
    if (bad) { if (ia_draw()) ia_drawn = 1; else if (!ia_drawn || ia_tries > 20) ia_on = 0; return; }   /* soubor chybi / opakovane selhani ⇒ normalni intro */
    const uint32_t v0 = (uint32_t)shamem_read(LCD_Palette[0]);
    if (v0 && v0 != ia_pal[0]) ia_pal_set();   /* Canon paletu prepsal */
}
static volatile uint32_t bs_redraw_n = 0, bs_bmpon_n = 0;
static uint32_t bs_pal0 = 0;   /* KIB: paleta indexu 0 pri nacteni modulu (radek KIB v BOOTFIX) */
static volatile uint32_t bp_init_end = 0;   /* KIB: konec lvfix initu (ms) */
static void bs_task(void *unused)   /* PL43: hlidac kazdych 25 ms — BMP vrstva zapnuta? kontrolni body cerne? jinak hned prekreslit */
{
    static const short px[8][2] = { { 4, 4 }, { 715, 4 }, { 4, 475 }, { 715, 475 }, { 360, 40 }, { 360, 440 }, { 100, 240 }, { 620, 240 } };
    if (!bs_fb_off) { canon_gui_disable_front_buffer(0); bs_fb_off = 1; }   /* Canon nekresli (ramecek zoomu, ikony) */
    uint32_t lt = 0;
    while (bs_active && bs_on) {
        uint32_t now = (uint32_t)get_ms_clock();
        if (ia_on) {   /* alternate page */
            if (fx_pwr_ev) break;   /* po vypinaci nic */
            ia_step();
            if (ia_on) { msleep(25); continue; }
            lt = 0;   /* alternate page not shown => normal 2nd phase */
        }
        if (gui_menu_shown()) { msleep(50); continue; }
        if (!bmp_is_on()) { be_add(8); bmp_on(); bs_bmpon_n++; }
        boot_screen_keep();   /* KIB: Canon prepsal paletu ⇒ znovu kryci cerna (citac boot_screen_reiso) */
        int bad = 0; for (int k = 0; k < 8 && !bad; k++) if (bmp_getpixel(px[k][0], px[k][1]) != COLOR_BLACK) bad = 1;
        if (!bad && bs_hd() && (bmp_getpixel(-100, 240) != COLOR_BLACK || bmp_getpixel(820, 240) != COLOR_BLACK)) bad = 1;   /* HF3: HDMI zjisten pozdeji / okraje prepsane */
        {   static int pl = -1, pp = -1; int l = lv ? 1 : 0, ps = LV_PAUSED ? 1 : 0; if (l != pl) { be_add(l ? 9 : 10); pl = l; } if (ps != pp) { if (pp >= 0) be_add(ps ? 11 : 12); pp = ps; } }
        if (bs_closing) { static int cl = 0; if (!cl) { cl = 1; BMP_LOCK( bmp_draw_to_idle(1); bs_fill(COLOR_BLACK); bmp_idle_copy(1, bs_hd()); bmp_draw_to_idle(0); ) } msleep(25); continue; }   /* PL49: cista cerna bez textu */
        if (!intro_ph && (int32_t)(now - intro_t0) >= INTRO_THANKS_MS) { intro_ph = 1; intro_t2 = now; lt = 0; if (ia_cand && lv && !fx_pwr_ev) ia_on = 1; }   /* INTRO: 2. faze ⇒ cele prekreslit */
        if (bad || !lt) { if (bad) be_add(7); bs_draw(now); lt = now; if (bad) bs_redraw_n++; }   /* PL48: jen kdyz je potreba (ne kazdych 500 ms) */
        else {   /* jen text (spinner) */
            ld_spin(LD_SPIN_X, LD_SPIN_Y, COLOR_GRAY(60), COLOR_GRAY(40), now); if (!intro_ph && &boot_screen_led) boot_screen_led(!((now / 500u) & 1u));   /* LD2 + LOGO1 dioda */
        }
        msleep(25);
    }
}
static void bs_end(void) {
    DIAG_EV(LVFIX_EV_BOOTEND, 0);   /* UK8 C3: CL6 / KIB / KONFIG / BE radky = kit */
    be_remove(); bs_active = 0; boot_screen_end(); if (&kib_global_draw_lv && bs_gd_prev) { kib_global_draw_lv(1); bs_gd_prev = 0; }   /* GDI1 */ if (!gui_menu_shown() && !FATAL_UP) bs_fill(lvfix_a1cover ? COLOR_BLACK : COLOR_EMPTY);   /* FX296: v 1x1 Full plynule do cerneho krytu (zadny probliknuti zive faze) */ if (bs_fb_off) { if (!fb_by_bounce) canon_gui_enable_front_buffer(0); bs_fb_off = 0; } bars_burst((uint32_t)get_ms_clock()); }
/* HB1 (05.11. vecer, user FX498: „full nahled uz po startu“): s HDMI (H2) po 1. rozjezdu LV pri startu HDMI cesta STOJI, i kdyz FIRE je zdrave
 * [M FX498: hak FF512C14 3 volani a EDMAC0 platna 1 zmena / 74 tiku od ~4 s do reinitu ve 32 s (zavreni menu); FX497: hak ~0 az do boot reinitu
 * 11,5 s, ktery tehdy vyvolal NEZDRAVY FIRE; samo se neoziví (26 s)] ⇒ boot screen bere HDMI v uvahu: plátno H2 mrtve (za 1 s < 3 zmeny konce
 * EDMAC0 a < 5 volani haku) = nezdrave ⇒ tentyz reinit (Pause/Resume, max 2×). Paka bs_hdmi_chk (.data) 0 = jako FX499; citac bs_hdmi_n. */
static int bs_hdmi_stall(void)   /* 1×/s z bootscr_step: H2 na HDMI 1080 a platno se neprepisuje */
{
    static uint32_t c0 = 0, s0 = 0;
    const uint32_t c = hv2_live, sn = hv8_seen;
    const int dead = bs_hdmi_chk && lvfix_h2 && h2_n == H2_NROW && hdmi_code >= 5 && (c - c0) < 3u && (sn - s0) < 5u;
    c0 = c; s0 = sn;
    if (dead) bs_hdmi_dead++;
    return dead;
}
/* FX673 (user FX671: start primo v 5.8K ⇒ po konci intra ruzovy sum Canonu): mimo FIRE konci uvodni obrazovka po INTRO_MIN (3 s) [M FX671 1. boot: INTRO konec
 * 5463 ms, OG2 start 7485 ms ⇒ ~2,2 s ruzovy sum, KRYT2 epizoda pri bootu neni (lv 0→1 probehl pod uvodem)]. V 5.8K s nahledem z RAM (og2_kryt) drzet, dokud OG2
 * nema 1. snimek + 3 dalsi (= cil OG v KRYT2: 1. snimek + 3 zive zmeny displeje); FAULT / nahled nebude ⇒ hned. Strop BS_OG_CAP od startu LV (pak jako dosud),
 * celkovy strop uvodu 15 s beze zmeny. bs_ogw = ms drzeni navic (bit 31 = konec stropem) ⇒ radek CL6 v BOOTFIX (kit). */
#define BS_OG_CAP 9000u
static volatile uint32_t bs_ogw = 0; static uint32_t bs_ogt = 0;
static int bs_oghold(uint32_t now)
{
    if (!og2_boot_hold()) { if (bs_ogt) { bs_ogw = now - bs_ogt; bs_ogt = 0; } return 0; }
    if (!bs_ogt) bs_ogt = now | 1u;
    if ((int32_t)(now - bs_lv0) >= (int32_t)BS_OG_CAP) { bs_ogw = (now - bs_ogt) | 0x80000000u; bs_ogt = 0; return 0; }
    return 1;
}
static void bootscr_step(uint32_t now)
{
    if (!bs_active) return;
    if (!bs_on) { bs_active = 0; return; }
    if (bs_closing) { if (now - bs_close_t >= 150u) bs_end(); return; }
    if (!bs_t0) bs_t0 = now ? now : 1u;
    if (now - bs_t0 > 15000u && !(ia_on && !ia_key)) { bs_regs_log("STROP 15 s"); bs_end(); return; }   /* alternate page: no time cap until a key */   /* PL42: kresleni ve vlastni uloze bs_task (reinit blokuje rl_task ~1 s) */
    if (!lv && (is_play_mode() || now - bs_t0 > 2500u)) { bs_end(); return; }   /* foto bez LV / prehravani Canon: neblokovat */
    if (!lv || LV_PAUSED || RECORDING || gui_menu_shown()) { bs_lv0 = 0; bs_ok_s = 0; return; }
    if (!bs_lv0) { bs_lv0 = now ? now : 1u; return; }
    if (!lvfix_on || lv_dispsize != 1 || (!decl_gate() && now - bs_lv0 > 1500u)) { if (now - bs_lv0 >= 1000u && intro_done(now) && !bs_oghold(now)) bs_end(); return; }   /* mimo FIRE / 1x3; INTRO min. delka; FX673 5.8K: do obrazu OG2 */
    {   static uint32_t lastchk = 0; if (now - lastchk < 1000u) return; lastchk = now; }   /* dv_s_* se obnovuje 1×/s (wd_step) */
    const int fh = fire_healthy(), hdead = bs_hdmi_stall();
    int healthy = fh && !hdead;   /* HB1: s HDMI i zive platno */
    if (healthy) { if (++bs_ok_s >= 2u && intro_done(now)) { bs_ref_save(); bs_closing = 1; bs_close_t = now; pyr_watch_until = now + 10000u; } return; }   /* FX64: po bootu 10 s hlidat trvale opakovani pyramidy */   /* PL49: nejdriv smazat text, konec az za 150 ms */
    bs_ok_s = 0;
    if (now - bs_lv0 >= 5000u && bs_fix_n < 2u && lvg_gate(LVG_BOOT, now)) {   /* LVG1: rozpocet pred logem (odlozeno ⇒ znovu za 1 s, bez opakovaneho radku) */
        bs_regs_log(fh ? (bs_fix_n ? "NEZDRAVY HDMI - 2. reinit" : "NEZDRAVY HDMI - reinit") : (bs_fix_n ? "NEZDRAVY - 2. reinit" : "NEZDRAVY - reinit"));
        if (fh) bs_hdmi_n++;
        /* PL45: reinit bez zoomu — Pause/Resume LV (pri pauze je LV cerne pod nasi obrazovkou); PL44 display_off ⇒ horsi blikani.
         * 2. pokus az pres lv_bounce (zoom), kdyby Pause/Resume FIRE nezapnul. */
        int bb = 0; be_add(6);
        bb = lvg_bounce(LVG_BOOT, bs_fix_n + 1u, 0);
        if (bb) { bs_fix_n++; bs_lv0 = 0; }
    }
}
/* REL1 B4 (R4 28.10.): jadro ML zaklada ML/MODULES/LOADING.LCK pri nacteni modulu a maze ho jen module_shutdown pri SHUT_REQ — to FX94
 * od vypinace vypina (module_autoload_disabled = 1, po vypinaci nic na kartu) ⇒ zamek zustaval po kazdem vypnuti; bez module.ignore_crashes = 1
 * (vychozi 0) ⇒ kazdy 2. start „Camera was not shut down cleanly. Skipping module loading.“ ⇒ smazat ho tady, az start dobehl (uvodni
 * obrazovka skoncila nebo je VYP) a nejdriv LCK_MIN_MS od bootu: pad behem startu dal vypne moduly pri dalsim bootu (ochrana jadra zustava).
 * Jen pres fio_ok (ne za REC, ne po vypinaci); brana zavrena ⇒ znovu v dalsim tiku. */
#define LCK_MIN_MS 10000u
static volatile int lck_done = 0, lck_ret = -99;   /* lck_ret = navrat FIO_RemoveFile (0 = smazan, jinak zamek nebyl) */
static void lck_step(uint32_t now)
{
    if (lck_done || bs_active || now < LCK_MIN_MS || !fio_ok()) return;
    lck_done = 1; lck_ret = FIO_RemoveFile(MODULE_PATH "LOADING.LCK");
    FILE *f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT");
    if (f) { static char b[64]; int n = snprintf(b, sizeof(b), "LCK1 LOADING.LCK ret %d v %d ms\n", lck_ret, (int)now); FIO_WriteFile(f, b, n); FIO_CloseFile(f); }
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
#define E4_EXTRA 32u   /* PLAY4c: PLAY4b ch13/14 stoji na L0 r. ~2271 (0x0BEDFF00) kazdy snimek ⇒ Shrek ceka na dalsi radky (flush) */
#define E3_SHIFT 300u    /* E3: posun zdroje v radcich */
static volatile uint32_t e3_left = 0, e3_done = 0, e3_rdmin = 0xFFFFFFFFu, e3_rdmax = 0;
static void kd1_upd(void)   /* K-D1: STOP hak x5 za REC (r5_keep) — jen RAM */
{
    kd1_act = (kd1_arm && r5_keep && RECORDING && x5a1_on && A1F() && e3_done >= 4u && !x5d_trk && !fx_pwr_ev) ? 1u : 0u;
    if (kd1_act) kd1_c[0]++;
}
static int e2_ret = -1;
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
        if (o4_hon) { if (o4_hash(o4_rawb) != o4_h0) o4_rch[o4_hsrc & 1u]++; else o4_rsm[o4_hsrc & 1u]++; } }   /* FX188: zdroj RD se behem cteni zmenil? FX317: jen kdyz byl otisk pri startu */
}
static void e2_rd_done(void *ctx) { e2_rd_t = (uint32_t)get_us_clock(); e2_rd_n++;
    if (ogt_on) ogt_rd(1u);   /* OGT1 (FX672): konec RD (ISR) */
    r5_rdrun = 0;   /* FX309 Ř1 */
    if (og2_rec) og2_rddone();   /* OG5: za REC stop 08060/37270 hned, pak komprese (lvfix_og.inc) */
    if (r5_keep && RECORDING && !fx_pwr_ev) { *(volatile uint32_t *)0xC0F08060u = 0x80000000u; *(volatile uint32_t *)0xC0F37270u = 0x80000000u; r5_xoffn++; }   /* = W() z e2_rollback (hw_w, MMIO) */   /* FX240: DSUNPACK + krizovatka stop HNED po RD (driv az ve STOP) — jinak cast proudu komprese (read conn 1) odteka do nasi cesty [M FX239 R5W: TTL cteni hotovo, zapis stoji] */
    if (r5_keep && r4b_pend) { r4b_pend = 0; if (r4b_wait) { r4b_wait = 0; give_semaphore(r4b_sem); r4b_give++; r5_rdgive++; } }   /* FX232 R4b2: RD prvni ⇒ ted komprese */
    if (r5_keep && RECORDING) { r5t_t *e = r5_trc(); if (e) { e->re = r5_t10(e2_rd_t, r0_tstop); e->c4e = (uint16_t)sw_rows();
        if (e->rg && e->rg != 0xFFFFu && e->re != 0xFFFFu && e->re > e->rg) { const uint32_t d = 10u * (uint32_t)(e->re - e->rg); kc_c[7]++; kc_c[8] += d; if (d > kc_c[9]) kc_c[9] = d; } }   /* FX633 KC1: delka RD (cely klip) */   /* FX309: radky ch4 pri konci RD (zaostavani FIFO) */ if (slr_n != r5_slrnrd && r5_slr == r5_done) { r5_tear++; if (e) e->fl |= 8u; if (&mlvl_ttl[0] && mlvl_ttl[3] == r5_ttlp) r5_tear_st++; }   /* FX234; FX257: + bez TTL */
        r5_ttlp = &mlvl_ttl[0] ? mlvl_ttl[3] : 0u; }
    { uint32_t d = e2_rd_t - e2_t0; if (d < a0_rdmin) a0_rdmin = d; if (d > a0_rdmax) a0_rdmax = d; }   /* A0: doba RD za fazi */
    if (O4L_SET(x5a1_wt)) { uint32_t d = e2_rd_t - e2_t0; o4l_rdn++; o4l_rdsum += d; if (d < o4l_rdmin) o4l_rdmin = d; if (d > o4l_rdmax) o4l_rdmax = d; }   /* FX229 O4L: doba RD za fazi */
    if (o4_barm) o4_cbr();   /* FX185 O4 */
    hl_barm = 0u;   /* HL1: lean RD dojel */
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
static uint32_t (*e7_st)[E7_NR], (*e7_sp)[E7_NR];   /* start / STOP; MEM1: pool */
static uint32_t (*e7_blk)[2][128]; static volatile uint32_t e7_bt[4];   /* 0 nativ start, 1 nativ stop, 2 test start sn.10, 3 test STOP sn.10 */
static volatile int e7_idx = -1; 
static void e7_regs(uint32_t (*t)[E7_NR], uint32_t i) { if (!t || i >= D4_N) return; uint32_t *o = t[i]; for (unsigned k = 0; k < E7_NR; k++) o[k] = MEM(e7_r[k]); }   /* UK8 C1: jen s poolem kitu */
static void e7_block(int w)
{
    if (e7_bt[w] || !e7_blk) return;   /* UK8 C1: jen s poolem kitu */
    for (int k = 0; k < 128; k++) { e7_blk[w][0][k] = (uint32_t)shamem_read(0xC0F38000u + 4u * k); e7_blk[w][1][k] = (uint32_t)shamem_read(0xC0F38800u + 4u * k); }   /* PLAY8: MMIO C0F38 cte 0 (jen zapis) ⇒ stin */
    e7_bt[w] = (uint32_t)get_us_clock() | 1u;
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
static volatile uint32_t e13_orig = 0, e13_saved = 0;   /* PLAY13 */
#define E21_DS 1   /* PLAY21: 1 = rozbalovac 08060 (Canon RAW processing), 0 = UNPACK24 08070 */
#define E23_FMT 0x20u   /* PLAY27: raw_twk.c MODE_14BIT=0x20 (ML raw buffer); 0x30 = vystup dekoderu lossless (agent 10c) */
static volatile uint32_t e21_o37274 = 0, e21_saved = 0;
static const uint32_t e14_r[6] = { 0xC0F37000u, 0xC0F37004u, 0xC0F37008u, 0xC0F37010u, 0xC0F3702Cu, 0xC0F37074u }; static uint32_t e14_o[6];
static void e2_hookA(void)   /* engio: pred zapisem C0F380F0=0 (latch) */
{
    if (e2_arm != 1u || !e6_first) return;   /* PLAY6: az po prvnim previnuti */
    if (MEM(0x0002D324u + 0x18u) != 0u) return;                 /* jen LV rezim s vystupem A */
    if (og2_rec && RECORDING && (og2_skipn || r5_ttl_on())) {   /* OG5 H_LATCH: TTL bezi (nebo STOP rozhodl bez a1) ⇒ tento snimek bez a1, zadny zapis C0F37/C0F08 (e2_arm zustava 1) */
        og2_skipn = 0; og2_rc[OG5_LSKIP]++;
        uint32_t g = 0; { const int o = cli(); r4b_pend = 0; if (r4b_wait) { r4b_wait = 0; g = 1u; } sei(o); }   /* rezervace bez RD ⇒ komprese hned */
        if (g) { give_semaphore(r4b_sem); r4b_give++; }
        return; }
    if (r5_hwp) { r5_hwp = 0; const uint32_t hw = &lossless_cbr_t ? lossless_cbr_t : 0u; if (hw && &mlvl_ttl[0] && (int32_t)(hw - mlvl_ttl[1]) > 0) r5_hwl++; else r5_hwlr++; }   /* FX321 D: HW komprese pri latchi */
    if (r5_skipn || (r5_keep && RECORDING && r5_ttl_on())) { r5_skipn = 0; r5_lskip++; { r5t_t *e = r5_trc(); if (e) e->fl |= 4u; }   /* FX241: TTL bezi ⇒ tento snimek bez a1 (e2_arm zustava 1) */
        if (r5_ltdp) { r5_ltdp = 0; r5_ltdc[2]++; r5_ltdc[13] = r0_n; r5_ltdc[14] = (uint32_t)get_us_clock() - r0_tstop;   /* FS6: TTL ani v latchi nedobehla */
            uint32_t g = 0; { const int o = cli(); if (r4b_pend) { r4b_pend = 0; r5_ltdc[3]++; if (r4b_wait) { r4b_wait = 0; g = 1u; } } sei(o); }   /* rezervace RD bez RD ⇒ komprese hned */
            if (g) { give_semaphore(r4b_sem); r4b_give++; } }
        return; }
    if (r5_ltdp) { r5_ltdp = 0; r5_ltdc[1]++;   /* FS6: TTL dobehla do latche ⇒ snimek s a1 */
        const uint32_t dl = (uint32_t)get_us_clock() - r0_tstop; if (dl > r5_ltdc[10]) r5_ltdc[10] = dl;
        const int32_t z = (&mlvl_ttl[0] != 0) ? (int32_t)(mlvl_ttl[2] - r0_tstop) : 0; const uint32_t d = z > 0 ? (uint32_t)z : 0u;
        r5_ltdc[d <= 500u ? 5 : d <= 1000u ? 6 : d <= 1500u ? 7 : d <= 2000u ? 8 : 9]++; r5_ltdc[11] = r0_n; r5_ltdc[12] = d;
        if (d > r5_ltdc[4]) r5_ltdc[4] = d; }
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
        if (!e21_saved) { e21_o37274 = (uint32_t)shamem_read(0xC0F37274u); e21_saved = 1; }
        W(0xC0F37010u, ((e14_o[3] & ~0x1C0u) | 0x80u) | 1u);
        W(0xC0F37270u, 0x80000000u); W(0xC0F37274u, 2u);
        W(0xC0F08060u, 0x80000000u); W(0xC0F08064u, E23_FMT); W(0xC0F08068u, 0); W(0xC0F08104u, 0); W(0xC0F08274u, 0); W(0xC0F08BA8u, 1);   /* PLAY33: rezim pristupu p7=2 (Canon RawToSsraw: DM_EN 0, mode2 1) — agent 10d */
    }
    }
    /* PLAY4b (agent 7): LV per snimek ff509c6c(p1=2 port1, p2=0x10011 IN-A) ⇒ port1/IN-A bez konzumenta ⇒ backpressure ⇒ stall.
     * Canon pametova cesta: p1=4 (port2), p2=0x40002 (IN-B + zdroj vystupu A = IN-B) ⇒ prepsat SSLT stav, Canon start/stop to udela sam. */
    if (!e3_p_saved) { e3_p1 = MEM(0x0002D324u + 0x24u); e3_p2 = MEM(0x0002D324u + 0x28u); e3_p_saved = 1; }
    if (TB_ON()) { if (!(ser_fl & SV_TBN)) { MEM(0x0002D324u + 0x24u) = 4u; MEM(0x0002D324u + 0x28u) = 0x10011u; } }   /* SER17: port 2 + IN-A */
    else { MEM(0x0002D324u + 0x24u) = 4u; MEM(0x0002D324u + 0x28u) = 0x40002u; }
    e3_route = 1; e2_arm = 3;                                                          /* ⇒ Canon ted udela latch 380F0 0→1 */
}
/* PLAY11 — PORADI STARTU jako Canon (agent 10: EEKO 1ad9a/c9fe case 6): StartEDmac wA/wB (ch13/14) → enable Shreku
 * (38804/38860/38808) → 08070=1 → StartEDmac RD POSLEDNI. My jsme vse delali v C0F42000=1, tj. PRED Canon startem ch13.
 * HP timer 50 us poll: jakmile ch13 bezi ⇒ enable + start ch08; strop 4 ms ⇒ spustit i tak (e11_to). */
static volatile uint32_t e11_t = 0, e11_n = 0, e11_to = 0, e11_ok = 0; static uint32_t e11_w[48];
/* FX256 recon „RD nezacal“ (pasivne, chovani beze zmeny): retez e11 nese znacku snimku (priv = e11_gen) ⇒ tiky tohoto snimku, 1. tik od armovani,
 * tiche konce (e2_state != 2), stare tiky (znacka jineho snimku); ISR HPTimer DryOS [K ROM FF9F723C, base 0x24CC0]: obsluhuje JEN celni casovac seznamu,
 * preruseni jineho kanalu zahodi (citac base−8, bity base−4, maska kanalu base−0x14) ⇒ ten casovac nevystreli (az po pretoceni 20bit citace ~1,05 s?). */
static volatile uint32_t e11_gen = 0, e11_tk = 0, e11_t1 = 0, e11_xs = 0, e11_old = 0, e11_oldage = 0, e11_tkmax = 0, e11_d0 = 0, hpt_d0 = 0;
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
    if (e38_cont || ++e38_n < 30u) hpk_arm(200, e38_tick, 2, 0); else { e38_on = 0; e38_loop = 0; }   /* FX253 */
}
static void e11_go(uint32_t now, int run13);
static void e11_tick(int last_expiry, void *priv)
{
    if (fx_pwr_ev) return;   /* FX152 (R10 §2.2 bod 5, pravidlo 1): po 1. udalosti vypinace zadny start RD ani prevzbrojeni casovace */
    uint32_t now = (uint32_t)get_us_clock();
    if ((uint32_t)priv != e11_gen) { e11_old++; e11_oldage = now - e11_t; }   /* FX256 recon: tik retezu stareho snimku (jen citac) */
    else { if (!e11_tk) e11_t1 = now - e11_t; if (++e11_tk > e11_tkmax) e11_tkmax = e11_tk; }
    int run13 = (MEM(0xC0F26300u) & 1u) != 0;
    if (!run13 && now - e11_t < 4000u && e2_state == 2u) { e11_n++; hpk_arm(50, e11_tick, 0, priv); return; }   /* FX253; FX256: znacka snimku dal */
    if (e2_state != 2u) { e11_xs++; return; }   /* FX256 recon: tichy konec retezu */
    if (r5_cpend) {   /* FX234 H_CONN/H_BUF: RD za REC */
        const uint32_t ttl = r5_ttl_on(), ds = now - r0_tstop;
        r5t_t *e = r5_trc();
        if (ttl && ds < 22000u) { if (!(r5_tfl & 16u)) { r5_tw++; r5_tfl |= 16u; if (e) e->fl |= 16u; } hpk_arm(100, e11_tick, 0, priv); return; }
        r5_cpend = 0;
        const uint32_t bufc = (slr_n != r5_slrn0 && r5_slr == r5_done) ? 1u : 0u;
        const int32_t dh = (int32_t)(now - es2_tisr); const uint32_t late = (es2_act && es2_tisr && dh > (int32_t)R5_RDLATE && dh < 20000) ? 1u : 0u;   /* FX304 (cas se znamenkem) */
        if (ttl || bufc || late) {   /* snimek bez RD: SSLT bez dat ⇒ ve STOP rollback + rewind (jako R4a); komprese uz necekat */
            if (ttl) { r5_rdskip++; if (e) e->fl |= 2u; } else if (bufc) { r5_bufskip++; if (e) e->fl |= 4u; } else { r5_rdlate_n++; if (e) { e->fl |= 4u; e->hw = r5_t10(now, es2_tisr); } }   /* FX304: rd 0..0 + hw = vynechan pozde */
            o4_barm = 0;
            if (r4b_pend) { r4b_pend = 0; if (r4b_wait) { r4b_wait = 0; give_semaphore(r4b_sem); r4b_give++; } }
            return;
        }
        if ((r5_tfl & 16u) && ds > r5_twmax) r5_twmax = ds;
        ConnectReadEDmac(E18_CH, 1u);
        if (es2_act) g1_rdnote(now, e);   /* FX317 */
        r5_slrnrd = slr_n; if (e) { e->rg = r5_t10(now, r0_tstop); const uint32_t c = sw_rows(); e->c4r = (uint16_t)c; e->hw = es2_tisr ? r5_t10(now, es2_tisr) : 0xFFFFu; }   /* FX303: kolik radku noveho snimku uz ch4 ma pri startu RD (0 = RD pred proudem) */
    }
    if (og2_cpend) {   /* OG5: RD za REC — read conn 1 az tady (preruseni HP casovace ⇒ atomicky vuci compress_task) a jen kdyz TTL nebezi a rezervace plati */
        og2_cpend = 0;
        if (r5_ttl_on() || !r4b_pend) {   /* TTL uz bezi / termin uplynul ⇒ snimek bez RD (SSLT bez dat ⇒ STOP rollback + rewind, LCD drzi predchozi), zadny zapis C0F37/C0F08 */
            og2_rc[OG5_E11SK]++;
            r4b_pend = 0; if (r4b_wait) { r4b_wait = 0; give_semaphore(r4b_sem); r4b_give++; }
            return;
        }
        ConnectReadEDmac(E18_CH, 1u);
        og2_sln0 = og2_sln; og2_rdrun = 1u; og2_rc[OG5_RDS]++;   /* do e2_rd_done / abortu */
    }
    e11_go(now, run13);
}
static void r5h_note(void)   /* FX322: z r4b_tick pri 1. odkladu terminu (RD jeste bezi) */
{
    r5h_n++;
    if (r5h_k >= R5H_N) return;
    volatile int32_t *h = r5h[r5h_k];
    r5t_t *e = r5_trc();
    h[0] = (int32_t)(e2_t0 - r0_tstop); h[1] = e ? (int32_t)e->la : -1; h[2] = e ? (int32_t)e->st : -1; h[3] = (int32_t)r5_vdrd;
    h[4] = (int32_t)((MEM(E18_BASE + 8u) & 0x1FFFFFFFu) - (e2_src & 0x1FFFFFFFu)); h[5] = -1; h[6] = -1; h[7] = 0; h[8] = -1; h[9] = -1; h[10] = (int32_t)(e2_src & 0x1FFFFFFFu); h[11] = (int32_t)r0_n; h[12] = -1; h[13] = 0; h[14] = 0; r5h_p = 1u;
    r5h_ptr = MEM(E18_BASE + 8u); r5h_same = 0;
}
static void r5h_stop(void)   /* FX322: ve STOP, kdyz odklad trval az sem */
{
    if (!r5h_p || r5h_k >= R5H_N) return;
    volatile int32_t *h = r5h[r5h_k];
    h[6] = (MEM(E18_BASE) & 1u) ? 1 : 0; h[5] = (int32_t)((MEM(E18_BASE + 8u) & 0x1FFFFFFFu) - (e2_src & 0x1FFFFFFFu));
    r5h_p = 0; r5h_k++;
}
static uint32_t r5h_stuck(void)   /* FX323: z r4b_tick (HP casovac) po kazdem 1 ms odkladu — 1 = RD byl zaseknuty a je zruseny */
{
    if (!(MEM(E18_BASE) & 1u)) return 0;
    const uint32_t p = MEM(E18_BASE + 8u);
    if (p != r5h_ptr) { r5h_ptr = p; r5h_same = 0; return 0; }
    if (++r5h_same < 2u) return 0;
    const int32_t c13 = (MEM(0xC0F26300u) & 1u) ? 1 : 0, c14 = (MEM(0xC0F26400u) & 1u) ? 1 : 0, c4r = (MEM(0xC0F04400u) & 1u) ? 1 : 0;   /* FX325: + ch4 (zapis dalsiho snimku) */
    const uint32_t c4p = MEM(0xC0F04408u) & 0x1FFFFFFFu;
    AbortEDmac(E18_CH);
    const uint32_t ta = (uint32_t)get_us_clock();
    while ((MEM(E18_BASE) & 1u) && ((uint32_t)get_us_clock() - ta) < 200u) { }
    W(0xC0F08060u, 0x80000000u); W(0xC0F37270u, 0x80000000u);   /* jako e2_rd_done (FX240): proud komprese (read conn 1) nesmi odtekat do nasi cesty */
    r5_rdrun = 0;
    { r5t_t *e = r5_trc(); if (e) e->x3 |= 0x04u; }   /* R5T x3 4 = RD zrusen v terminu (zaseknuty) */
    if (r5h_p && r5h_k < R5H_N) { volatile int32_t *h = r5h[r5h_k]; h[7] = 1; h[8] = c13; h[9] = c14; h[12] = c4r; h[13] = (int32_t)(c4p - (r5_slr & 0x1FFFFFFFu)); h[14] = (int32_t)(r5_slr & 0x1FFFFFFFu); h[5] = (int32_t)((p & 0x1FFFFFFFu) - (e2_src & 0x1FFFFFFFu)); h[6] = (MEM(E18_BASE) & 1u) ? 1 : 0; r5h_p = 0; r5h_k++; }
    return 1;
}
static void e11_go(uint32_t now, int run13)   /* start RD (drive telo e11_tick) */
{
    if (r5_keep && RECORDING) r5_vdrd = (evf_ctx_ok() && MEM(EVF_CTX + 0x3Cu)) ? 1u : 0u;   /* FX322 sonda: ctx+0x3C pri startu RD */
    if (r5_keep && RECORDING) r5_rdrun = 1u;   /* FX309 Ř1: RD za REC bezi (do e2_rd_done / STOP) */
    if (r5_keep && RECORDING) { const uint32_t a = e2_src & 0x1FFFFFFFu; uint32_t k = 0; while (k < R5S_N && r5s_a[k] && r5s_a[k] != a) k++; if (k < R5S_N) { r5s_a[k] = a; r5s_c[k]++; } else r5s_x++; }   /* FX325 sonda */
    if (run13) e11_ok++; else e11_to++;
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
    if (MEM(0xC0F04400u) & 1u) { if (RECORDING || r5_rm) r5_ch4++; else if (ser_on && (ser_fl & SV_NO_CH4AB)) ser_ch4_seen++; else { AbortEDmac(4u); e38_ab++; } }   /* SER1 T3; FX232: za REC ch4 = zaznam ⇒ nikdy abort */
    CZ9_EV(rd);
    if (ogt_on) ogt_rd(0u);   /* OGT1 (FX672): start RD — radky noveho snimku v ch4 */
    if (!A1F()) { e38_n = 0; e38_on = 1; if (!e38_loop) { e38_loop = 1; hpk_arm(200, e38_tick, 2, 0); } }   /* PLAY38 (PLAY40: jediny timer); FX154 F1: a1_fast bez e38 */
    if (d4_n == 10u && !e32_n && !A1F()) { e32_t0 = e2_t0; e32_src = e2_src; e32_on = 1; SetHPTimerAfterNow(500, e32_tick, e32_tick, 0); }   /* PLAY32; FX154 F2 */
}
static void e2_hook_in(uint32_t *regs, uint32_t *stack, uint32_t pc)   /* engio: C0F42000=1 (po Canon enables); FX156: telo, obal e2_hook nize */
{
    e2_kick++;
    if (e2_arm != 3u) return;
    e2_arm = 2;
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
        uint32_t st = x5a1_step ? x5a1_step : 1u, xb = x5a1_xb, rows = inf.yb + 1u, ks = 0u;   /* FX167 I0: K mimo cestu (K ❌ FX157 Z7) */
        if (pa_x5 && ps.on && ps.show) { src = 0x40000000u | ps.show; pa_n++; ps.shown_n++; if (ps.show != ps.show_last) { ps.show_last = ps.show; ps.show_new++; } }   /* PLAY1: prehravac 1x1 — slot = replika RAW (radek 0 = ps.show), x5 posuny beze zmeny */
        else if ((x5_o4(x5_wm) || X5_HALF(x5_wm)) && r5_rm) { if (r5_done) { src = 0x40000000u | r5_done; r5_srcn++; } else r5_srcno++; }   /* FX232: REC rezim — snimek N v cili posledniho slurpu (mlv_lite) */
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
            if (rows == 2u * O4_NB - 1u && st == o4q->st && xb == o4q->xb) { o4 = 1u; o4_sb = s2 + O4_DB; span = O4_DB + ((O4_NB - 1u) * st + 1u) * xb; x5_tof[a1t_pi & 1u] = 0u; o4_nfr++; }
            else o4_geo_bad++;   /* okno/krok jine nez plan ⇒ ploche cteni L, vystup „zive“ (2) bez kopie */
            if (RECORDING && r5_keep) { r5t_t *e = r5_trc(); if (e) { e->n7 = (uint8_t)(a1t_n7 > 255u ? 255u : a1t_n7); e->a7 = (uint8_t)(dt / 100u > 255u ? 255u : dt / 100u); }   /* FX312: sada pyramidy pro tento RD */
                const r5t_t *p = (r5_trn >= 2u) ? r5_tre(r5_trn - 2u) : 0;   /* FX314P: +3C predchoziho intervalu (po VD) ⇒ AW7 tohoto snimku? */
                if (p && p->kc != 0xFFFFu) { if (p->x3 & 0x80u) aw_nv++; else if (p->x3 & 1u) { if (!a1t_n7) aw_ag++; else aw_d1++; } else { if (!a1t_n7) aw_d0++; else aw_ok++; } } }
            if (a1t_n7 == 1u && dt < 5000u) a1t_ord_ok++;
            else a1t_ord_bad++;
            if (dt < a1t_dtmin) a1t_dtmin = dt;
            if (dt > a1t_dtmax) a1t_dtmax = dt;
            a1t_n7 = 0;
            if (!o4_ck && x5_cur_t == 0u && x5cp_alive) x5cp_kick_o4p(x5_cur_po, a1t_taw);   /* FX188 A (pozdni) */   /* develop k−1 = O4 snimek (AW sel 0xD) ⇒ kopie R bloku vpravo nahoru */
            if (o4) { o4_thk = (uint32_t)get_us_clock(); o4_sl0 = slr_n; o4_hsrc = (r2_fs && o4_rawb == r2_fs) ? 1u : 0u;
                      o4_hon = (!RECORDING || !es2_act) ? 1u : 0u; if (o4_hon) o4_h0 = o4_hash(o4_rawb); else g1_hashn++; }   /* FX317 G1: za REC bez otisku (24 necachovanych cteni pred zapisem START) */   /* FX190: + cas e2_hook_in, slurpy */   /* FX188: otisk RAW zdroje pri startu RD */
        }
        if (xb && rows > 1u && s2 >= 0x40001000u && s2 < 0x60000000u && span < 0x60000000u - s2) {
            src = s2; e2_src = s2; inf.xb = xb; inf.off1b = xb * (st - 1u); x5a1_rd_ok++; x5a1_src = s2; x5a1_span = span;
            if (g8) {   /* FX160 G8: xb/28 dlazdic po 14 B se skokem 14 B + vypln xb/2, skok zpet −xb/2 (+ krok DC2); 3.3K 214 / 2996, CZ1 3.5K 234 / 3276 */
                inf.xa = 14u; inf.xn = xb / 28u; inf.off2a = 14u; inf.off2b = 14u; inf.ya = 0u; inf.yb = 0u; inf.xb = xb / 2u;
                inf.off3 = (uint32_t)((int32_t)(xb * (st - 1u)) - (int32_t)(xb / 2u)); inf.yn = rows - 1u; inf.off1a = 0u; inf.off1b = 0u; a1g8_n++;
            }
            if (o4 && o4_cur == 1u) {   /* FX185 R1: 1 start, 2 dlazdice (xn 1, yn 0) — A O4_NB r. z sA, skok off2b, B O4_NB r. z sB [E o4_geom model R7]; ⚠️ DC1 D3 (xn 0 + yn, zaporny off3) dojel 2/48 */
                const uint32_t i24 = (O4L_SET(x5a1_wt) && xb == o4q->xb && st == o4q->st) ? ((uint32_t)shamem_read(0xC0F38024u) & 0xFFFFu) : 0u, rl = (i24 == (o4l_w(x5a1_wt) & 0xFFFFu)) ? o4l_rl(x5a1_wt) : xb;   /* FX244: W/radek podle sady (3.5K 1920 / 3360 B) */   /* FX229 O4L: delka cteni podle IN-A W tohoto snimku */
                if (O4L_SET(x5a1_wt)) { if (o4l_rbf == 0xFFFFFFFFu) o4l_rbf = (uint32_t)shamem_read(0xC0F38024u); if (rl != xb) o4l_nl++; if (o4l_req && rl == xb) o4l_mis++; if (!o4l_req && rl != xb) o4l_bad++; }
                o4l_cur = (rl != xb) ? 1u : 0u; o4l_end = (o4_sb + (O4_NB - 1u) * st * xb + rl) & 0x1FFFFFFFu;   /* FX230 */
                inf.xn = 1u; inf.xa = rl; inf.xb = rl; inf.ya = 0u; inf.yb = O4_NB - 1u; inf.off1b = xb * st - rl; inf.off1a = inf.off1b; inf.off2a = 0u; inf.yn = 0u; inf.off3 = 0u;   /* rl = xb ⇒ totez co driv (off1 xb·(st−1)) */
                inf.off2b = (uint32_t)((int32_t)o4_sb - (int32_t)(s2 + (O4_NB - 1u) * st * xb + rl));   /* −11 777 416 = 0xFF4C4A78 (rl = xb); O4L rl 3038 ⇒ 0xFF4C5602 [E o4_lean_geom] */
                o4_barm = 4u;
            } else if (o4) { o4l_cur = 0u; inf.yb = O4_NB - 1u; o4_bsrc = o4_sb; o4_bfr = e3_done; o4_barm = 1u; }   /* FX185 R2: blok A ted, blok B z CBR (o4_btick) */
            else if (X5_HALF(x5_wm) && !hl_off && !g8) {   /* X0F4: + X0 Half (start +hl_c) */   /* HL1 Half-lean: lean RD JEN kdyz readback IN-A W i okna x tohoto snimku = lean (W a okno z jednoho zapisu crop_rec) */
                const uint32_t i24 = (uint32_t)shamem_read(0xC0F38024u) & 0xFFFFu, w1 = (uint32_t)shamem_read(0xC0F383D4u) & 0x7FFFu;
                if (o4l_rbf == 0xFFFFFFFFu) o4l_rbf = (uint32_t)shamem_read(0xC0F38024u);
                if (i24 == (HL_W & 0xFFFFu) && w1 == HL_X1) { src = s2 + hl_c(x5_wm); e2_src = src; x5a1_src = src; inf.xb = HL_RL; inf.off1b = xb * st - HL_RL; o4l_nl++; o4l_cur = 1u; hl_barm = 1u;
                                                              o4l_end = (src + (rows - 1u) * st * xb + HL_RL) & 0x1FFFFFFFu; }
                else { o4l_cur = 0u; if (o4l_req) o4l_mis++; if (i24 == (HL_W & 0xFFFFu)) o4l_bad++; }
            }
        } else { x5a1_rd_bad++; e2_src = 0; e3_left = 1; e2_state = 2; return; }   /* mimo RAM ⇒ 1 prazdny snimek + normalni uklid (jako PLAY40) */
    }
    if (src && ps.on && hg == &hg_nat && hr_step > 1u) {   /* DC2: 1x3 klip v nativu — jen ctecka; geometrie Shreku/developu nativni */
        uint32_t s2 = src + (uint32_t)(hr_row0 * (int32_t)inf.xb), hi = s2 + (inf.yb * hr_step + 1u) * inf.xb;
        if ((s2 & 0xE0000000u) == 0x40000000u && hi < 0x5F000000u && hi > s2) { src = s2; inf.off1b = (hr_step - 1u) * inf.xb; hr_n++; }
        else hr_skip++;
    }
    if (src && og2_on && hg == &hg_nat) {   /* OG2: zivy RAW open gate / anam. fullres; geometrie Shreku/developu/LCD nativni (H + 62 r.) */
        if (og2_rec && RECORDING && og2_done) { src = 0x40000000u | og2_done; og2_rc[OG5_SRC]++; }   /* OG5: za REC dopsany buffer double-bufferu mlv_lite (cil slurpu pred timto STOP; TTL komprimuje tentyz) — ne raw_info.buffer */
        const uint32_t p = og2_pitch, rows = inf.yb + 1u, ctr = (og2_k == 1u && og2_pv == 2u) ? 1u : 0u;   /* OG3: pozadavek zachyceny pri startu sezeni */
        /* Full: radek j vstupu IN-A = RAW og2_r0 + 3j (+ og2_c0 B jen OG); Centre (jen OG): stred 1:1 plochy — RAW sl. 1920..3999 (3360 B), r. 1323..2672 (CFA2)
         * (nativ aktivni stred 1111,5 / 672,5 ↔ RAW 3035,5 / 1994,5; sude ⇒ parita CFA), krok 1 */
        const uint32_t s2 = ctr ? src + 1323u * p + 3360u : (uint32_t)((int32_t)src + og2_r0 * (int32_t)p + (og2_k == 1u ? og2_c0 : 0));   /* CFA2: Centre r. 1323 (faze Bayer) */
        const uint32_t span = ctr ? (rows - 1u) * p + 3640u : ((rows - 1u) * 3u + 1u) * p + 1024u;   /* nejvzdalenejsi cteny bajt od s2 */
        if (p && rows > 1u && s2 >= 0x40001000u && s2 < 0x60000000u && span < 0x60000000u - s2) {   /* jako X5A: cteni jen v RAM (necachovany alias) */
            src = s2; e2_src = s2; og2_rdok++;
            if (ctr) inf.off1b = p - 3640u;   /* 6748 B = zbytek radku RAW; xb 3640 (2080 px) */
            else if (og2_k == 1u) {   /* OGF: 259 dlazdic po 14 B se skokem 28 B + posledni 14 B = 3640 B (2080 px) na radek; dalsi o 3 RAW r.: off3 = 3·10388 − (259·42 + 14) = 20 272 */
                inf.xa = 14u; inf.xn = 259u; inf.off2a = 28u; inf.off2b = 28u; inf.xb = 14u; inf.ya = 0u; inf.yb = 0u;
                inf.yn = rows - 1u; inf.off1a = 0u; inf.off1b = 0u; inf.off3 = 3u * p - (259u * 42u + 14u);
            } else inf.off1b = 2u * p;   /* AF: plne radky 3640 B, krok 3 (DC2 tvar) */
        } else { og2_rdbad++; e2_src = 0; e3_left = 1; e2_state = 2; return; }   /* mimo RAM ⇒ 1 prazdny snimek + normalni uklid (jako X5A / PLAY40) */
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
        e11_t = (uint32_t)get_us_clock(); e11_n = 0; e11_gen++; e11_tk = 0; e11_d0 = HPT_DISC;   /* FX256 recon */
        e2_state = 2;   /* FX256: PRED armovanim (viz hlavni cesta) */
        hpk_arm(50, e11_tick, 0, (void *)e11_gen);
        e7_regs(e7_st, d4_n);
        return;
    }
    og2_cpend = 0u;   /* OG5: priznak jen pro retez e11 tohoto snimku */
    if (r5_keep && RECORDING && !a0_fb && E21_DS) r5_cpend = 1u;   /* FX234: za REC pripojit conn 1 az pri startu RD, jen kdyz TTL nebezi (e11_tick) */
    else if (og2_rec && RECORDING) og2_cpend = 1u;   /* OG5: tataz zasada pro OG2 za REC (e11_tick) */
    else ConnectReadEDmac(E18_CH, a0_fb ? 0u : (E21_DS ? 1u : 0u));   /* A0 B: read conn 0 (C0F05020 = idx 0xE [E]) */
    if (a0_fb && a0_rbn == 1u) { a0_rb[3] = MEM(0xC0F05020u); a0_rb[4] = MEM(0xC0F05024u); a0_rbn = 2u; }   /* PLAY21: Canon RAW processing C0F05024=0xD ⇒ conn 1 */   /* PLAY20: baze ConnectRead = C0F05020 (ROM lit. ffa03098) ⇒ Canon C0F05020=0xC = CONN 0 ← ch 0x28; conn 8 = zivy retezec (PLAY18) */ //   /* PLAY18: RD = ch 0x28 jako Canon (ff512f78 arg, LVM00 C0F05020=0xC) */ //   /* PLAY17: ffa02f28 = MEM(C0F05000+4*conn)=idx kanalu; Canon C0F05020=0xC = conn 8 ← ch 0x28 ⇒ UNPACK24 z pameti = CONN 8 */
    if (o4_barm == 1u) o4_ib = inf;   /* FX185 R2: blok B = tentyz plochy deskriptor */
    SetEDmac(E18_CH, (void *)src, &inf, 0x1000);
    if (o4_barm && o4_rbn < 3u) { static const uint8_t ro[7] = { 0x0C, 0x10, 0x14, 0x18, 0x1C, 0x20, 0x28 }; o4_rbn++;   /* FX185 readback (pravidlo 14), 3 snimky za sezeni */
        for (int k = 0; k < 7; k++) o4_rb[k] = (uint32_t)shamem_read(E18_BASE + ro[k]); }
    if (o4l_rbq && (o4_barm || hl_barm) && --o4l_rbq == 0u) { o4l_rb[0] = shamem_read(E18_BASE + 0x10u); o4l_rb[1] = shamem_read(E18_BASE + 0x14u); o4l_rb[2] = shamem_read(E18_BASE + 0x18u); o4l_rb[3] = shamem_read(E18_BASE + 0x1Cu); }   /* FX229 O4L readback (pravidlo 14) */
    if (a1_g8 && x5a1_on) { a1g8_rb[0] = shamem_read(E18_BASE + 0x0Cu); a1g8_rb[1] = shamem_read(E18_BASE + 0x10u); a1g8_rb[2] = shamem_read(E18_BASE + 0x14u);
                            a1g8_rb[3] = shamem_read(E18_BASE + 0x1Cu); a1g8_rb[4] = shamem_read(E18_BASE + 0x24u); a1g8_rb[5] = shamem_read(E18_BASE + 0x28u); }   /* FX160 readback */
    if (ser_on && (ser_fl & (SV_DEC3 | SV_DEC2 | SV_DEC3S))) { dc_rb[0] = shamem_read(E18_BASE + 0x0Cu); dc_rb[1] = shamem_read(E18_BASE + 0x14u); dc_rb[2] = shamem_read(E18_BASE + 0x28u); }   /* R7: pasivne */
    /* PLAY33: +4 bit12 (p7=2, EEKO FUN_01e02d34); 0x20000 = fakticky 0 (StartEDmac prepise b16..18) */
    e11_t = (uint32_t)get_us_clock(); e11_n = 0; e11_gen++; e11_tk = 0; e11_d0 = HPT_DISC;   /* FX256 recon */
    e2_state = 2;   /* FX256 [K ROM FF9F79D8]: PRED armovanim — pri 0x15 ROM vola e11_tick synchronne; s e2_state 0 retez tise skoncil (FX252 vadny #1 navrat 0x15) */
    o4_hpr = (uint32_t)SetHPTimerAfterNow(50, e11_tick, e11_tick, (void *)e11_gen); if (o4_hpr & 1u) { o4_hpbad++; if (hpk_on) { if (o4_hpr == 0x15u) hpk_ovr[0]++; else { hpk_err[0]++; hpk_arm(150, e11_tick, 0, (void *)e11_gen); } } }   /* FX256: 0x15 = cb uz bezela, neopakovat */   /* FX190: navrat (DryOS chyba = bit 0) */   /* PLAY11: start az po StartEDmac(0x13) Canonem (poradi EEKO 1ad9a) */
    e2_state = 2;
    if (!A1F()) e7_regs(e7_st, d4_n);   /* FX154 F2 */
    if (d4_n == 10u && !A1F()) e7_block(2);
}
static void e2_hook(uint32_t *regs, uint32_t *stack, uint32_t pc)   /* FX156: obal (CZ1: bez osy FX153) */
{
    if (e2_arm != 3u) { e2_hook_in(regs, stack, pc); return; }
    e2_hook_in(regs, stack, pc); CZ9_EV(eo);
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
    e->tk = e11_tk; e->t1 = e11_tk ? e11_t1 : 0xFFFFFFFFu; e->xs = e11_xs; e->old = e11_old; e->dd = HPT_DISC - e11_d0; e->hb = HPT_BITS;   /* FX256 */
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
        if (!f2) { e7_regs(e7_sp, i); if (i == 10u) e7_block(3);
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
    if (hl_barm) { o4l_unf++; if ((MEM(E18_BASE + 8u) & 0x1FFFFFFFu) == o4l_end) o4l_unfend++; hl_barm = 0u; }   /* HL1: lean RD Half do STOP nedojel */
    if (o4_barm) { if (x5_o4(x5_wm)) o4_evcap(); if (o4l_cur) { o4l_unf++; if ((MEM(E18_BASE + 8u) & 0x1FFFFFFFu) == o4l_end) o4l_unfend++; } else o4_unf++; o4_barm = 0u; }   /* FX230: lean nedojel ⇒ vlastni citac (ne R1 vadne) */   /* FX190: zaznam */   /* FX185: RD O4 do STOP nedojel (R1 nebo blok B) */
    if (MEM(E18_BASE) & 1u) { AbortEDmac(E18_CH); e2_rdab++; }   /* ch 0x08 base C0F04800; FX166: citac */
    og2_rdrun = 0u;   /* OG5: RD tohoto snimku dobehl / zrusen */
    if (og2_rec && RECORDING && r5_ttl_on() && e3_left <= 1u) {   /* OG5 H_LATCH: konec sezeni, ale TTL bezi ⇒ e2_finish (zapisy C0F37/C0F08) az ve STOP po TTL (og2_nstop) */
        if (TB_ON()) { W(0xC0F3801Cu, 0x21u); W(0xC0F38088u, tbr_88()); W(0xC0F38080u, tbr_80()); W(0xC0F38090u, tbr_90()); W(0xC0F38094u, tbr_94()); }   /* C0F38 smi */
        W(0xC0F38808u, 0); W(0xC0F38804u, 0x80000000u); W(0xC0F38860u, 0);
        e2_rb_t = (uint32_t)get_us_clock(); e2_arm = 0; e2_state = 0; og2_fpend = 1u; og2_rc[OG5_FPEND]++;
        return;
    }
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
    if (r5_keep && RECORDING && r5_ttl_on()) r5_rbskip++;   /* FX241: TTL bezi ⇒ C0F37/C0F08 nechat (08060/37270 zastavene uz po RD — FX240) */
    else if (og2_rec && RECORDING && r5_ttl_on()) og2_rc[OG5_RBSKIP]++;   /* OG5: tataz straz (08060/37270 zastavene po RD v og2_rddone) */
    else { W(0xC0F08060u, 0x80000000u); W(0xC0F37270u, 0x80000000u); W(0xC0F08070u, 0x80000000u); }
    W(0xC0F38808u, 0); W(0xC0F38804u, 0x80000000u); W(0xC0F38860u, 0);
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
            if (&crop_x5_8024 && (crop_x5_8024 == (int)O4L_W || crop_x5_8024 == (int)O4L_W35 || crop_x5_8024 == (int)O4L_WUHD || crop_x5_8024 == (int)O4L_W3K || crop_x5_8024 == (int)O4L_W4K || crop_x5_8024 == (int)HL_W)) crop_x5_8024 = 0;   /* HL1: + HL_W; X0F1: + X0; X0F5: + 4K */   /* FX229 O4L: zive snimky zase W 3424 */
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
/* ═══ SER1 — SERIE TESTU PREHRAVANI (02.10.) ═══════════════════════════════════════════════════════════════════
 * Spousteni BEZ MENU: na karte ML/SERIE.CFG (pismena serii, napr. "ABD"; D = DC1 decimace nahledu) ⇒ 5 s po startu 1x3 LV (FIRE, menu zavrene, ne REC)
 * vlastni task projede serie; po dokonceni CFG ⇒ SERIE.DON. Za behu varianty NIC na kartu (zachyceni do RAM, zapis az po variante).
 * A (raw ON): T0 R1 T1 T1b T2 T4 R2 T5 T6 · B (raw OFF): T0 R1 T3 · C (pasivne): MLV hlavicky + rychlost cteni A:/B:.
 * Vystup: ML/LOGS/SnnSUM.TXT (souhrn + VERDIKTY, prepisuje se po kazde variante), SnnVk.TXT (log E2), SnnVkM.TXT (MB1, denik, otisk),
 * SnnVkL.BIN (L0 A|B pruh 512 B × 2368 r.), SnnVkD.BIN (develop A|B kazdy 16. r.), SnnVkC.422 (LCD). Nastroj: tools/ser_analyze.py */
typedef struct { const char *name; uint32_t fl, frames, r70, r7C, xreg, xval; const uint32_t *xl; } ser_var_t;   /* SER6: xreg/xval; SER9: xl = {reg,val}…,0 */
#define R7C_P43 ((16u + 486u) << 16 | 16u)
#define R70_T1  0x08E701E6u
static const ser_var_t ser_TB1 = { "TB1 IN-A z portu 2", SV_NO_870 | SV_EXT_SRC | SV_TB, 48u, R70_T1, R7C_P43, 0, 0, 0 };
static volatile uint32_t ser_abort = 0;
static char ser_stat[48] = "neaktivni";
static char ser_ph[40] = ""; static volatile uint32_t ser_t_start = 0, ser_nv = 0;
#define SER_PH(...) snprintf(ser_ph, sizeof(ser_ph), __VA_ARGS__)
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
#define OT_MAX 224
static uint32_t ot_r[OT_MAX], ot_base[OT_MAX], ot_cur[OT_MAX]; static uint8_t ot_vol[OT_MAX]; static int ot_n = 0;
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
    for (int k = 0; k < 20; k++) { if (ser_ok_lv() && lvg_bounce(LVG_TEST, 1, 0)) return 1; msleep(250); }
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
    e38_cont = 1; if (!e38_loop) { e38_loop = 1; hpk_arm(200, e38_tick, 2, 0); }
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
    if (ps.on) { e12_n = 0; e12_sub = 0; pf_have = 0; } else DIAG_EV(LVFIX_EV_E2W, 0);   /* PL1: prehravac bez logu E2; UK8 C3: log = kit */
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
    const int nb = (ps.on && lvfix_nobnc) ? 1 : 0; lvfix_nobnc = 0; if (nb) fx298_nbn++;   /* FX298 D-SE: hned PB6 / restart PX6 ⇒ reinit tady zbytecny (BOD1 §4c: CBR odregistrovan, e2 stoji, RAW VYP) */
    int b1 = nb ? 1 : ser_bounce(), h = ps.on ? (ck_fps10 = 0, ck_frozen = 0, ck_rows = 0, ck_p = 1, ck_ot = 0, 1) : ser_check();   /* PL7: prehravac bez 3,5 s kontroly (7/7 behu LV CISTE na 1. pokus) */
    SP("   po reinitu (%s): fps10 %d %s rows %d | p1/p2 %s | otisk rozdilu %d | conn1 mimo test 0E %d", nb ? "VYNECHAN FX298 - nasleduje PB6 / PX6" : b1 ? "ok" : "SELHAL", (int)ck_fps10, ck_frozen ? "STOJI" : "zive",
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
/* FX155: x5a1_y1/y2/rawb/c4full deklarovany u promennych A0 (FX220: B6 je cte v e2_hook_in) */
static uint32_t x5a1_pre[10];   /* stiny pred krokem a1 (navratova kontrola po Pause/Resume) */
static const uint32_t x5a1_prr[10] = { 0xC0F3801Cu, 0xC0F38080u, 0xC0F38088u, 0xC0F38090u, 0xC0F38094u, 0xC0F38024u, 0xC0F383D4u, 0xC0F383DCu, 0xC0F37010u, 0xC0F37074u };
typedef struct { uint32_t n, ms, al, jobs, c3c, f[4], run13, run14, run4, smp, alg, mis, unk, chg, d_n, d_0a, d_13, d_2a, d_4, sl_n, sl_b, sl_a, sl_t; } x5a_st;
/* ═══ FX165 — funkce testeru (jen z ulohy testeru, nikdy z haku): H (HIV 1733 r.), L2K (zisk IN-A), L1C (grab L0/L1) ═══ */
static void a1h_reset(void)   /* citace H / L2 / readback P za krok */
{
    a1h_seen = 0; a1h_sub = 0; a1h_rst = 0; a1h_bad = 0; a1h_notab = 0; a1h_vseen = 0; a1h_vsub = 0; a1h_vbad = 0; a1h_amis = 0;
    a1h_e1733 = 0; a1h_e1380 = 0; a1h_eoth = 0; a1h_eothv = 0; a1h_end = 0; a1h_pre84 = 0; a1h_post84 = 0; a1h_rst84 = 0;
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
/* ═══ FX166 — start-sonda P1/P1S a sber po sekundach (jen uloha testeru) ═══ */
static void a1s_reset(void)
{
    a1s_req = 0; a1s_ok = 0; a1s_wmiss = 0; a1s_rb0 = 0; a1s_rb1 = 0; a1s_end = 0; a1s_tarm = 0; a1s_tl = 0; a1s_te = 0; a1s_dl = 0;
    e2_rdab = 0; a1_late = 0; a1_latemax = 0; v1_cnt[0] = 0; v1_cnt[1] = 0; v1_cnt[2] = 0;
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
    int g_win = (x2 > x1 && y2 > y1 && (i70 & 0xFFFFu) + 1u == (x2 - x1) / 4u && ((i70 >> 16) & 0x1FFFu) + 1u == y2 - y1 && PN_H() == y2 - y1 && y2 + 3u <= rows && rows <= rh) ? 1 : 0;
    int g_pad = ((pn_80 >> 16) + 3u == (pn_94 >> 16) && (pn_80 & 0xFFFFu) == 2u && pn_88 == 0x00020030u && pn_90 == 0u && (pn_94 & 0xFFFFu) == 0u && r1c == 0x21u) ? 1 : 0;
    int g_st = (o18 == 0u && p1 == 2u && p2 == 0x10011u && q5 == 0xFF95FD6Cu && same) ? 1 : 0;
    int ok = g_raw && g_win && g_pad && g_st && x5_act() == x5a1_wt;   /* FX160: cilova sirka */
    x5a1_c4full = g_raw ? (uint32_t)i4.xb * ((uint32_t)i4.yb + 1u) : 0u;   /* FX155 */
    x5a1_xb = xb; x5a1_rows = rows; x5a1_y1 = y1; x5a1_y2 = y2; x5a1_rawb = rb; x5a1_stop = (q5 == 0xFF95FD6Cu && same) ? q5 : 0u;
    snprintf(t, sz, "  %s a1 prep: 38024 %x (vstup %dx%d, radek %d B) | RAW %x %dx%d pitch %d ch4 xb %d yb %d | okno %d..%d x %d..%d 38070 %x | RD radku %d (rdw ? y2+35 : vstup+32) dy %d rtop %d | pad 80 %x 88 %x 90 %x 94 %x 801C %x | SSLT vystup %d p1 %x p2 %x | STOP x5 %x obsah=x1 %d | brana raw %d okno %d pad %d stav %d ⇒ %s\n",
             tag, (unsigned)i24, (int)win, (int)hin, (int)xb, (unsigned)rb, (int)rw, (int)rh, (int)rp, (int)i4.xb, (int)i4.yb, (int)x1, (int)x2, (int)y1, (int)y2, (unsigned)i70, (int)rows, 0, (int)x5a1_rtop,
             (unsigned)pn_80, (unsigned)pn_88, (unsigned)pn_90, (unsigned)pn_94, (unsigned)r1c, (int)o18, (unsigned)p1, (unsigned)p2, (unsigned)q5, (int)same, g_raw, g_win, g_pad, g_st, ok ? "OK" : "NELZE");
    return ok;
}
/* ═══ X5T (FX153) — reference STOP list x5 i v nativu, vypis osy, okna haku 1 s (RO / HEADERROR ISR / DeadLine) — jeden volny slot postupne ═══ */
static void a1o_stopset(void)   /* jako x5a1_prep: STOP list x5 = 0xFF95FD6C s obsahem x1 0xFF95C360 (12 dvojic) [K FX152] — jinak bez reference */
{
    uint32_t q5 = x5r_ptr(0x32958u), same = 0;
    if (q5 == 0xFF95FD6Cu) { same = 1; for (uint32_t k = 0; k < 24u; k++) if (MEM(q5 + 4u * k) != MEM(0xFF95C360u + 4u * k)) { same = 0; break; } if (same && MEM(q5 + 96u) != 0xFFFFFFFFu) same = 0; }
    x5a1_stop = same ? q5 : 0u;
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
    sp_cl = 0; ser_xreg = 0; ser_xl = 0; e13_saved = 0; e21_saved = 0; e3_p_saved = 0;
    e2_kick = 0; e12_sub = 0; e12_n = 0; e6_rw = 0; e6_rw_fail = 0; e42_msg = 0; e38_tk = 0; a1f_e12skip = 0;
    slw_x5 = 1; slw_max = 0;   /* FX59 v x5 (FX151) */
    a1_fast = 1;               /* jen do logu (A1F = x5a1_on) */
    v1_reset(x5a1_c4full, x5a1_rawb); a1_v1 = c->v1 ? 1u : 0u; a1g1_n = 0; a1_g8 = c->g8 ? 1u : 0u; a1g8_n = 0; for (int q = 0; q < 6; q++) a1g8_rb[q] = 0;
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
static void a1e_stop_req(void) { if (e3_left > 1u) e3_left = 1u; }   /* dobehnout: hak STOP x5 udela e2_finish (+ okno P1S zpet) — opakovat do a1e_poll (zavod s e3_left-- v haku) */
static void a1e_end(void)   /* uklid z ulohy po a1e_poll == 1 (BEZ Pause/Resume, H_NOREINIT [M FX166]) */
{
    UnregisterEDmacCompleteCBR(E18_CH); e38_cont = 0; a1s_req = 0;
    e2_state = 0; e2_arm = 0; e39_buf = 0; e6_bounce_req = 0; pf_have = 0; ser_fl = 0; ser_xreg = 0; ser_xl = 0; e12_n = 0; e12_sub = 0; cap_have = 0;
    x5a1_on = 0; a1_fast = 0; a1_v1 = 0; a1_g8 = 0; hg = &hg_13; ser_on = 0;
    a1e_on = 0; a1e_nend++;
}
/* ═══ FX170 I2 — AUTOMAT a1 v presetu „3.3K full 16:9“ (memory research_2026_10_15_integrace_a1 R1 §2/§5/§7, R6 I2; FX166–169 [M]) ═══
 * rl_task 10×/s (a1_ticks). OFF → WAIT (x5_act 1635: raw_lv_request + slw_x5 [FX151]) → po A1A_SETTLE ms klidu (LV x5 bez pauzy a REC, bez ML menu, crop_a1_hold 0, bez prehravace
 * a testeru, bez klavesy MENU/PLAY/zoom) a1e_begin: jas 0x12 + P + H (FX165; bez tabulky H 0x10), P1S = okno a1 i start v haku STOP x5 (FX166) → ON (nekonecny proud) → STOP
 * (a1e_stop_req opakovane; hak dobehne snimek, vrati smerovani, P/H i okno) → a1e_end BEZ Pause/Resume (H_NOREINIT [M FX166]) → WAIT. KILL jen kdyz LV zmizi (pauza / !lv /
 * zoom ≠ x5 / REC: api_hw_fast_stop, vzor vypinace PL31) nebo kdyz STOP nedobehne do 500 ms / a1 nenabehne do 4 s (a1e_kill = ser_emergency). 5 selhani brany za LV sezeni ⇒ FAULT
 * do dalsiho startu LV. Po vypinaci nic (fx_pwr_hook dela api_hw_fast_stop sam). BOOTFIX: radek ON (~1 s po startu a1), STOP (duvod, cas, citace), START NELZE; max 30 na zapnuti.
 * Duvod (bity a1a_why): 1 ML menu, 2 crop_rec hold (restart LV / zoom bounce), 4 klavesa MENU/PLAY/zoom, 8 rezim opusten, 16 tester, 32 prehravac,
 * 64 LV zmizelo (KILL), 128 REC (KILL), 256 STOP > 500 ms (KILL), 512 nenabehl za 4 s (KILL), 1024 hak dobehl bez znameho pozadavku (FX171), 2048 O4 R1 RD 24× nedojel (FX185),
 * 4096 jina varianta testu 3.5K (CZ4), 8192 PREPARING klipu mlv_lite (R0), 16384 konec 10 s sezeni A0 A/B3 (FX222). */
static uint32_t a1a_tc = 0, a1a_tlv = 0, a1a_lvok = 0, a1a_raw = 0, a1a_slw = 0, a1a_nfail = 0, a1a_nflog = 0, a1a_t0 = 0, a1a_tsr = 0, a1a_logon = 0, a1a_nlog = 0;
static uint32_t a1a_bb = 0, a1a_bl = 0, a1a_btl = 0, a1a_sbb = 0, a1a_sbl = 0, a1a_sbt = 0;   /* FX294 znacky WAIT: co drzelo klid od LV x5 (bity jako a1a_why), posledni, kdy naposled; s* = snimek pri startu a1 */
static uint32_t a1a_al0 = 0, a1a_tf = 0, a1a_jok = 0, a1a_hp = 0, a1a_lst = 0, a1a_lkill = 0, a1a_lv[16];
static char a1a_tb[640];
static void a1a_put(const char *b)   /* 1 radek do BOOTFIX (FIO_CreateFileOrAppend = fio_append: fio_ok + DBG_LOG); ne za REC, ne po vypinaci, max 30 na zapnuti */
{
    if (a1a_nlog >= 100u || RECORDING || fx_pwr_ev) return;   /* FX185: 45 → 60 (+ radky O4/PH0); FX258: 60 → 100 (FX257 6 sezeni = 60 ⇒ konec 6. chybel) */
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
    x5a1_wt = x5_act(); x5a1_rdw = 1u; x5_a1sw = 1u; a1_p1s = 1u; a1_nore = 1u;
    a0_s3 = 0u; a0_b = 0u;   /* A0: sezeni A / B3 pryc (paka a0_on, UK24) */
    a1t_c = 0; a1t_n7 = 0; a1t_ord_ok = 0; a1t_ord_bad = 0; a1t_dtmin = 0xFFFFFFFFu; a1t_dtmax = 0; a1t_rd[0] = 0; a1t_rd[1] = 0;   /* FX172: citace za ON sezeni */
    for (int q = 0; q < 6; q++) a1t_dq[q / 3][q % 3] = 0;
    a1t_gr = 0; a1t_race = 0; a1t_grdmin = 0xFFFFFFFFu; a1t_grdmax = 0; a1t_kne = 0;   /* FX173 */
    a1t_mode = 0u;   /* FX173: pozdni kopie (casna = paka a1t_ck pryc v UK24) */
    o4q = o4p_of(x5a1_wt);   /* CZ3 */
    o4_cur = x5_o4(x5a1_wt) ? (o4_r1bad ? 2u : o4_rd) : 0u;   /* FX186: R1 (o4_rd); po selhani R1 jen R2 */
    for (int q = 0; q < 5; q++) { o4_pyn[q] = 0; o4_job[q] = 0; } o4_pyskip = 0;   /* FX186 */
    o4_ck = x5_o4(x5a1_wt);   /* FX189: casna kopie (B) v kazdem sezeni O4 — FX188 [M] zavod 0, user „uplne cisty“ */
    {   const int ka = (kp_cur == kp_hi) ? 1 : 0;   /* FX254: predchozi sezeni do kumulace jeho ramene (pred nulovanim FX252) */
        kp_n[ka] += cpx_n; kp_w5[ka] += cpx_w5; if (cpx_wmax > kp_wmax[ka]) kp_wmax[ka] = cpx_wmax; kp_rt[ka] += o4_race_t; kp_nc[ka] += o4_nocp; }
    if (x5_o4(x5a1_wt)) { kp_nses++; kp_want = kp_hi;   /* FX258: vzdy kp_hi */
        if (x5cp_alive && x5cp_sem && kp_cur != kp_want && !x5cp_quit) { x5cp_quit = 1; kp_rst++; give_semaphore(x5cp_sem); } }   /* uloha skonci, m0_tick ji vytvori s kp_want */   /* FX188 ABAB: A pozdni, B casna, A …; FX189: bez ABAB casna (B) */
    o4_race_tm = 0; hpt_d0 = HPT_DISC; e11_xs = 0; e11_old = 0; e11_oldage = 0; e11_tkmax = 0;   /* FX256 */
    o4_estale = 0;   /* FX259 */
    for (int q = 0; q < 2; q++) { sm_n[q] = 0; sm_pre[q] = 0; sm_jmp[q] = 0; sm_sh[q] = 0; sm_k3[q] = 0; sm_k8[q] = 0; sm_tex[q] = 0; } sm_jn = 0; memset(sm_j, 0, sizeof(sm_j));   /* FX258 */
    o4_cbr_buf = 0; o4_race_t = 0; o4_race_l = 0; o4_nocp_k = 0; o4_nocp_s = 0; cpx_n = 0; cpx_wmax = 0; cpx_lmax = 0; cpx_emax = 0; cpx_pmax = 0; cpx_w5 = 0; cpx_e5 = 0; cpx_p5 = 0; memset(cpx_w, 0, sizeof(cpx_w));   /* FX252 */
    cps_n = 0; cps_d0n = 0; cps_slow = 0; cps_slowd0 = 0; memset((void *)cps_s, 0, sizeof(cps_s)); cps_cn_ok = 0;   /* CPS1/CPS2 */
    o4_cpbuf = 0; o4_cpend_buf = 0; o4_race = 0; o4_nocp = 0; o4_mgmin = 0xFFFFFFFFu; o4_mgmax = 0; o4_csmin = 0xFFFFFFFFu; o4_csmax = 0; o4_etmax = 0; o4_eto = 0; o4_ekick = 0; o4_midl = 0;
    o4_rch[0] = o4_rch[1] = 0; o4_rsm[0] = o4_rsm[1] = 0;
    r2_act = 0; r2_tgt = 0; r2_done = 0; r2_wr = 0; r2_ok = 1u; r2_n[0] = r2_n[1] = 0; r2_rd[0] = r2_rd[1] = 0; r2_skip = 0; r2_inv = 0; o4_c4x[0] = o4_c4x[1] = 0;   /* FX187 */
    o4_barm = 0; hl_barm = 0; o4_rbn = 0; o4_nfr = 0; o4_nA = 0; o4_nB = 0; o4_nBd = 0; o4_bskip = 0; o4_unf = 0; o4_geo_bad = 0; o4_cpdv = 0; o4_bgap = 0;
    for (int q = 0; q < 6; q++) o4_c4[q / 3][q % 3] = 0;
    for (int q = 0; q < 4; q++) o4_c4n[q / 2][q % 2] = 0;
    for (int q = 0; q < 7; q++) o4_rb[q] = 0;
    x5_cur_t = 2u; x5cp_n = 0; x5cp_to = 0; x5cp_skip = 0; x5cp_fail = 0; x5cp_stale = 0; x5cp_min = 0xFFFFFFFFu; x5cp_max = 0; x5cp_last = 0; x5cp_lk_max = 0;
    a1a_s8180 = 0; a1a_s8180n = 0;
    int hp = a1h_on ? -9 : a1h_prep(1u, (x5a1_wt == 1905u || x5a1_wt == 1909u || x5a1_wt == 1907u) ? A1H_NUHD : (x5a1_wt == 1545u || x5a1_wt == 1549u || x5a1_wt == 1547u) ? A1H_N3K : X5_4K(x5a1_wt) ? A1H_N4K : X5_35(x5a1_wt) ? A1H_N35 : A1H_N);   /* X0F1: + X0 */   /* vlastni V-tabulka H (1733 r. / CZ1 3.5K 1789 r.) jen kdyz ji hak sed prave nepouziva */
    a1a_hp = (uint32_t)hp; a1a_jok = hp == 0 ? 1u : 0u;
    a1e_cfg_t c; c.frames = 0x7FFFFFFFu; c.step = (x5a1_wt == 1641u) ? 1u : X5_X0(x5a1_wt) ? o4p_of(x5a1_wt)->st : (x5a1_wt == 1643u || x5a1_wt == 1803u) ? 5u : (x5a1_wt == 1649u) ? 9u : 3u; c.r0 = (x5a1_wt == 1637u) ? 267 - (&crop_33k_top_ap ? crop_33k_top_ap : 0) : (x5a1_wt == 1641u) ? 349 : (x5a1_wt == 1643u) ? -159 - (&crop_33k_top_ap ? crop_33k_top_ap : 0) : (x5a1_wt == 1649u) ? -335 - (&crop_33k_top_ap ? crop_33k_top_ap : 0) : (x5a1_wt == 1803u) ? -165 : (X5_X0(x5a1_wt) || X5_X0H(x5a1_wt)) ? x0_r0(x5a1_wt) - (&crop_x0_top_ap ? crop_x0_top_ap : 0) : (x5a1_wt == 1795u || x5a1_wt == 1799u) ? -75 : -69;   /* X0F5: X0 r0 = zaklad x0_r0 (4K vlastni: 2025 −157, 2029 −329, 2027 105) − OB posun */   /* X0F4: X0 Half r0 117 / 237 (krok 3, DEV 0 <-> senzor 252 / 372 = DEV blok na stred zaznamu; half/HALF.md) */   /* FX191: 2K krok 1, r0 349 (DEV 0 ↔ RAW 394); CZ1 3.5K −75 (DEV 0 ↔ RAW 60 = r0 + 45·3 [O]) */ c.v1 = 1u; c.g8 = (x5a1_wt == 1636u || X5_HALF(x5a1_wt) || x5_o4(x5a1_wt) || x5a1_wt == 1641u) ? 0u : 1u; c.tap = a1a_jok ? 0x12u : 0x10u; c.p = a1a_jok ? (((a1h_n - 1u) << 16) | 0x3A7u) : 0u;   /* plocha prepro 3744 × a1h_n: 3.3K 0x06C403A7, CZ1 3.5K 0x06FC03A7 */ c.h = a1a_jok ? 1u : 0u; c.p1s = 1u;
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
/* ═══ FX229/FX231 O4L — lean trvale: 1 radek logu za sezeni (faze 7, a1a_end) ═══ */
static uint32_t o4l_ts = 0, o4l_s[12];
static void o4l_snap(uint32_t now)
{
    o4l_ts = now; o4l_s[0] = e3_done; o4l_s[1] = e6_rw; o4l_s[2] = e6_rw_fail; o4l_s[3] = a1a_alloc(); o4l_s[4] = a1t_ord_ok; o4l_s[5] = a1t_ord_bad; o4l_s[6] = o4_geo_bad;
    o4l_s[7] = o4l_nl; o4l_s[8] = o4l_mis; o4l_s[9] = o4l_bad; o4l_s[10] = o4l_unf; o4l_s[11] = o4l_unfend;
    o4l_stl = 0;
    o4l_rdn = 0; o4l_rdsum = 0; o4l_rdmin = 0xFFFFFFFFu; o4l_rdmax = 0; o4l_rbf = 0xFFFFFFFFu; o4l_rbq = 3u; for (int q = 0; q < 4; q++) o4l_rb[q] = 0;
    r4a_latmax = 0; r4a_slmax = 0;
}
static void o4l_log(uint32_t now, uint32_t end)
{
    static char b[520]; const uint32_t dt = now - o4l_ts, al = a1a_alloc() - o4l_s[3];
    snprintf(b, sizeof(b), "t=%d O4L faze %d %s%s | %d ms snimku %d | RD n %d min %d max %d prum %d us | lean RD %d mis %d bad %d prepnuti %d | rewind %d fail %d | alloc/s %d | ord ok %d bad %d geo_bad %d | 38024 prvni %x posl %x | RD rb 10 %x 14 %x 18 %x 1C %x | latch max %d us | slurp max %d us\n",
             (int)now, (int)o4l_ph, X5_HALF(x5a1_wt) ? "trvale L (Half-lean W 2176, radek 3808 B)" : "trvale L (lean W 1760, radek 3080 B)", end ? " (konec sezeni)" : "", (int)dt, (int)(e3_done - o4l_s[0]),
             (int)o4l_rdn, o4l_rdmin == 0xFFFFFFFFu ? -1 : (int)o4l_rdmin, (int)o4l_rdmax, o4l_rdn ? (int)(o4l_rdsum / o4l_rdn) : -1,
             (int)(o4l_nl - o4l_s[7]), (int)(o4l_mis - o4l_s[8]), (int)(o4l_bad - o4l_s[9]), (int)o4l_sw,
             (int)(e6_rw - o4l_s[1]), (int)(e6_rw_fail - o4l_s[2]), dt ? (int)(al * 1000u / dt) : 0,
             (int)(a1t_ord_ok - o4l_s[4]), (int)(a1t_ord_bad - o4l_s[5]), (int)(o4_geo_bad - o4l_s[6]),
             (unsigned)o4l_rbf, (unsigned)shamem_read(0xC0F38024u), (unsigned)o4l_rb[0], (unsigned)o4l_rb[1], (unsigned)o4l_rb[2], (unsigned)o4l_rb[3], (int)r4a_latmax, (int)r4a_slmax);
    a1a_put(b);
    snprintf(b, sizeof(b), "  O4L faze %d ukazatel: RD nedojel %d (ukazatel na konci dat %d) stall %d\n",
             (int)o4l_ph, (int)(o4l_unf - o4l_s[10]), (int)(o4l_unfend - o4l_s[11]), (int)o4l_stl);   /* U13: casova osa ukazatele (recon sonda FX230) pryc */
    a1a_put(b);
}
static void o4l_tick(uint32_t now)   /* a1a_tick ve stavu ON: FX231 lean trvale — faze 7 od 1. ticku sezeni; po 12 nedojetych lean RD v sezeni zpet na plne cteni (o4l_stl) */
{
    if (O4L_SET(x5a1_wt) && (o4_cur == 1u || !x5_o4(x5a1_wt)) && !o4l_ph) { o4l_ph = 7u; o4l_snap(now); }   /* HL1: Half nema rezim R1/R2 */
    if (o4l_ph == 7u && !o4l_stl && o4l_unf - o4l_s[10] >= 12u) { o4l_stl = 1u; if (X5_HALF(x5a1_wt) && !hl_off) hl_off = 1u; }   /* X0F4: + X0 Half (spolecna pojistka) */   /* HL1 pojistka: lean nedojizdi ⇒ dalsi klipy bez lean (kryt), ne plny RD za REC */
    o4l_req = (o4l_ph == 7u && O4L_SET(x5a1_wt) && (o4_cur == 1u || !x5_o4(x5a1_wt)) && (!RECORDING || r5_keep) && !o4l_stl) ? 1u : 0u;
}
static void a1a_end(uint32_t now, uint32_t kill)   /* z ulohy: po dobehnuti haku (kill 0) / po nouzovem uklidu (kill 1) */
{
    o4l_req = 0u; if (o4l_ph) o4l_log(now, 1u); o4l_ph = 0;   /* FX231 O4L: radek sezeni do logu */
    a0_b = 0u; a0_s3 = 0u;   /* A0 (LV hodnoty vratil e2_finish) */
    uint32_t dt = now - a1a_t0;
    a1a_lv[0] = e3_done; a1a_lv[1] = dt; a1a_lv[2] = a1a_tsr ? now - a1a_tsr : 0u; a1a_lv[3] = e2_rdab; a1a_lv[4] = e6_rw; a1a_lv[5] = a1_late; a1a_lv[6] = a1_latemax;
    a1a_lv[7] = v1_cnt[0]; a1a_lv[8] = v1_cnt[1]; a1a_lv[9] = v1_cnt[2]; a1a_lv[10] = a1h_e1733; a1a_lv[11] = a1h_e1380 + a1h_eoth; a1a_lv[12] = dt >= 100000u ? (a1a_alloc() - a1a_al0) / (dt / 1000u) : dt ? (a1a_alloc() - a1a_al0) * 1000u / dt : 0u;   /* bez preteceni i pro hodiny */
    a1a_lv[13] = a1a_why; a1a_lv[14] = a1s_wmiss; a1a_lv[15] = a1p_on;
    a1e_end();
    if (&crop_a1_live) crop_a1_live = 0;
    if (kill) { a1a_nkill++; hz_ev(HZE_KILL, a1a_why); } else a1a_nstop++;   /* HZ1: K2 (KILL pri prepnuti) — cas vuci hranam ds */
    a1a_lkill = kill; a1a_lst = now | 1u;   /* radek STOP az za 200 ms (stin okna po konci = 1. STOP x5 po a1, a1s_rb1) */
    a1a_st = A1A_WAIT; a1a_tc = 0; a1a_tsr = 0;
}
static void a1a_log_on(uint32_t now)
{
    static char b[560];
    snprintf(b, sizeof(b), "t=%d FX170 A1 ON #%d: od LV x5 %d %d ms, od klidu %d ms (settle %d) | 1. snimek do %d ms po zbrojeni | jas %s (H prep %d) | rb0 %x wmiss %d arm->latch %d us | okno 383D4 %x a1win %d | P on %d bad %d H notab %d Vsub %d | snimku %d | a1e beg %d end %d kill %d fail %d | FX294 WAIT blok %x (posl %x) naposled +%d ms od LV x5 | FX296 kryt %d ms (epizod %d, prekresleni %d, strop %d)\n",
             (int)now, (int)a1a_non, (int)x5a1_wt, (int)(a1a_t0 - a1a_tlv), (int)(a1a_t0 - a1a_tc), (int)a1a_sset, a1a_tf ? (int)(a1a_tf - a1a_t0) : -1, a1a_jok ? "0x12+P+H" : "0x10 bez P/H", (int)a1a_hp,
             (unsigned)a1s_rb0, (int)a1s_wmiss, (int)a1s_dl, (unsigned)shamem_read(0xC0F383D4u), &crop_x5_a1win ? crop_x5_a1win : -1, (int)a1p_on, (int)a1p_bad, (int)a1h_notab, (int)a1h_vsub,
             (int)e3_done, (int)a1e_nbeg, (int)a1e_nend, (int)a1e_nkill, (int)a1e_fail, (unsigned)a1a_sbb, (unsigned)a1a_sbl, (int)a1a_sbt, (int)a1c_last, (int)a1c_n, (int)a1c_rd, (int)a1c_ncap);
    a1a_put(b);
    if (X5_35(x5a1_wt) && a1a_non <= 6u) a1a_put(a1a_tb);   /* CZ4: + Full; FX244: + Full REC */
    if (x5a1_wt == 1795u || x5a1_wt == 1799u) NotifyBox(2500, "3.5K test A: RD as before");   /* CZ10 (rameno B pryc v UK24; 1795/1799 viz plan C U8) */   /* CZ1: geometrie brany (RAW/ch4/okno/pady/STOP) i pri uspechu — 3.5K dosud nemerena [O] */
}
/* FX174 (FX172 [M user] „pred prepnutim leva cast ziva, prava noise“): zive faze 1636 (start LV sezeni, nez naskoci a1) pise jen levou pulku ⇒ prava pulka obou vystupnich
 * bufferu (DEVA/DEVB + 0x2000 + 3264 B, 608 r. po 3264 B, rozteč 6528) CERNA (UYVY Y 16, U/V 128). CPU zapis do necachovane pameti (~4 MB), z rl_task, jen v 1636 mimo a1. */
static void a1t_fill_blk(void)   /* FX175: cerny snimek pro LCD v zive fazi (UYVY Y 16, U/V 128), ~4 MB necachovane, z rl_task; v 3.3K oblast nikdo jiny nepouziva */
{
    volatile uint32_t *p = (volatile uint32_t *)(a1t_blk_kind ? (DEVA_BASE_X5 + 0x2000u) : A1T_BLK);   /* FX191: 2K vlastni misto */
    const uint32_t hz_t0 = (uint32_t)get_us_clock(); hz_ev(HZE_FILL0, (uint32_t)lv_dispsize);   /* HZ1 K1b: vypln uprostred prechodu? */
    for (uint32_t k = 0; k < (a1t_blk_kind ? 0x488000u : A1T_BLK_SZ) / 4u; k++) p[k] = 0x00000000u;
    a1t_nfill++;
    if (hz_ok()) { const uint32_t d = (uint32_t)get_us_clock() - hz_t0; lvfix_hz[HZ_FILL_US] = d; hz_ev(HZE_FILL1, d / 1000u); }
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
/* ═══ R0 (17.10.2026) — REC 1x1 POVOLEN s pasivnim merenim (research_2026_10_16_1x1_rec §1/§6, release PLAN R0A + R0) ═══
 * Povoleno jen: sady s bezpecnym zivym oknem 1635 (Fast) / 1637 (Half) v presetech se ctenim 3.3K a 3.5K Centre (nativ CENTER_Z, bez a1);
 * Full 1639 (zive okno y1 44 = SMO FIFO), 3.5K Fast/Full, 2K a zoom dal blokovane. Jen CF nebo spanning CF+SD (user 17.10.), nikdy jen SD — pravidlo 3.
 * PREPARING (raw_rec_task, smi cekat): a1 dolu PRED raw_update_params mlv_lite (cerna z OB s odbockou 0x10, P/H zpet; cekani ≤ 1,5 s), drzet dole do STOPPED;
 * lvfix po celou dobu nic nezapisuje (fio_ok). Za REC pasivne STOP x5 (ch4) + slurp (sw_stop_wait / slr_hook), T_c z mlv_lite; 1 radek do BOOTFIX ~3 s po klipu. */
static volatile uint32_t r0_tprep = 0, r0_wait = 0, r0_was = 0, r0_npre = 0, r0_nto = 0, r0_tstopped = 0, r0_logp = 0, r0_trec = 0, r0_nhto = 0, r0_mode = 0;
static volatile uint32_t r0_nok = 0, r0_nno = 0, r0_nlog = 0, r0_tcm = 0;
int lvfix_a1_active(void) { return (x5a1_on || og2_on) ? 1 : 0; }   /* mlv_lite: mereni pomeru v menu ne soubezne s RD a1 (read conn 1 = lossless TTL); OG5 (A4.4): i nahled OG2 */
/* BLK1 (24.10., TODO prod #11): FIRE 1x3 ceka na dopsani RAW jen za REC (BETA5, sw_stop_wait) ⇒ mimo REC je RAW buffer posunuty o zbytek predchoziho
 * snimku (MASTER_RAW §2, R13) ⇒ OB neplatny pro autodetekci cerne; mlv_lite ji meri pri startu REC jeste pred RECORDING ⇒ do RAWI pevnou cernou.
 * FX693: + zive 3x3 radek id 1 (tehdy 40p B 1512, od FX721 39 fps K2a B 1551) — ch4 pri STOP 30–48 % [M FX692 S40] ⇒ RAW mimo REC neuplny;
 * cerna RAWI 40p [M FX692] 31/45 klipu 93..8212 (14 b), FX688 9/24 6665–9128; ostatni rezimy 2047. 45–59.94 (B < 1512) nemereno ⇒ beze zmeny. */
int lvfix_raw_partial(void)
{
    const int r40 = &crop_mood_hfr ? crop_mood_hfr(10) == 1 : 0;   /* FX719: bezici radek id 1 presetu 3x3 (39 fps K2a) */
    return (lvfix_on || r40) ? 1 : 0;
}
/* FX299 GD1: bezi nas HW nahled? (mlv_lite: Framing ne, kill GD za REC, ne Frozen LV). Bity duvodu: 1 FIRE 1x3, 2 sada 1x1 lvfix, 4 a1, 8 prehravac, 16 Crop mood (i 3x3 / 3.5K Centre).
 * 0 = Crop mood OFF bez FIRE ⇒ ML chovani. Vola se i z LiveViewHiPrio (display_filter_enabled) ⇒ jen cteni promennych. */
int lvfix_native_preview(void)
{
    if (!gd1_on || fx_pwr_ev) return 0;
    uint32_t r = 0;
    if (lvfix_on) r |= 1u;
    if (x5_act()) r |= 2u;
    if (x5a1_on) r |= 4u;
    if (ps.on || hw_nat) r |= 8u;
    if (&crop_x5_cm && crop_x5_cm(-1) > 0) r |= 16u;   /* m < 0 = jen cte cm_mode (crop_rec) */
    gd1_q++; if (r) { gd1_nat++; gd1_why |= r; }
    return (int)r;
}
/* FX299 GD1: obdelnik ZAZNAMU na LCD (BMP souradnice = LCD 1:1 na vestavenem displeji) pro mlv_lite refresh_cropmarks ⇒ ML default cropmarks (cerna mimo + zrcadlo 0x80).
 * 0 = nevi (3x3 nativ, 3.5K Centre, x10, prehravac, HDMI) ⇒ ML z Canon geometrie. 1x3: vyska HW_OUT, sloupce jako mask_tick (2.46) / rl_tick (16:9 bez Fit); 1x1: 720 × vystup FX193. */
/* HV3: radek te2 aktivniho LCD/HDMI radku (j), jehoz platno HDMI je presne nase sada HV3 (orez 1:1 / 2.46 cely); -1 = sada neplati */
static int hv3_live_row(void)
{
    const uint32_t mj = *(volatile uint32_t *)((0x01E8053Cu + 0x14u) | 0x40000000u), j = mj < 2u ? mj : 0u;   /* HV3: obdelnik aktivniho radku */
    const uint32_t rw = (TE2R_BASE + TE2_LCD_I * 0x488u + j * 0xE8u) | 0x40000000u;
    return (h3_m[j] != 0xFFu && (uint32_t)MEM(rw + 0xDCu) == h3_tx[j] && (uint32_t)MEM(rw + 0xE0u) == h3_ty[j]) ? (int)j : -1;
}
/* KIB HF1/MF1: jadro (WEAK — lvfix se nacte i se starsim jadrem; pak HF1 nic nedela a log ukaze 0/-1) */
extern WEAK_FUNC(ret_0) void kib_hdmi_full_set(int on);
extern WEAK_FUNC(ret_0) int kib_hdmi_full_on(void);
extern WEAK_FUNC(ret_0) int kib_hdmi_full_count(void);
extern WEAK_FUNC(ret_0) int kib_cropmarks_cfg(void);
extern WEAK_FUNC(ret_0) int kib_menu_hdmi_fit_count(void);
static uint32_t hf1_state = 0, hf1_off_tk = 0, hf1_on_n = 0;
/* KIB HF2 (user 05.11. FX491: po prepnuti pomeru ramecek „zas vlevo nahore“): radek se ZVOLENOU sadou HV3 (h2_canvas ji zapsal do te2).
 * hv3_live_row navic chce te2 x/y = cil, ale y dosadi h2y_tick az po cmd2 ⇒ pri zmene pomeru 1–6 s [M FX491 HDMI2 44,5 s: x 0 y 159 ≠ 162,
 * 50,2 s y 162] HF1 spadl (jadro 1/3: os −45..765 ⇒ Dim + linky 150/1770 pres boky obrazu 2.46) a lvfix_gd_rect vracel obdelnik FX489
 * (HDMI 150..1770 × 220..856). Sada je cil, na ktery platno dosedne ⇒ obdelnik i HF1 podle ni; FX489 jen bez sady (h3_m 0xFF). */
static int hv3_set_row(void)
{
    const uint32_t mj = *(volatile uint32_t *)((0x01E8053Cu + 0x14u) | 0x40000000u), j = mj < 2u ? mj : 0u;   /* jako hv3_live_row */
    return h3_m[j] != 0xFFu ? (int)j : -1;
}
/* HF2: tiky prechodu (sada zvolena, te2 jeste ne); zdroj posledniho obdelniku lvfix 0 zadny / 1 HV3 / 2 FX489 / 3 C169-H; skryti default cropmarks na HDMI (stav / prepnuti) */
static volatile uint32_t hf2_tr = 0, hf2_src = 0, hf2_hide = 0, hf2_hide_n = 0;
#define HF2_RN 6u
static int16_t hf2_r[HF2_RN][7]; static uint32_t hf2_rt[HF2_RN], hf2_rn = 0;   /* HF2 diag (hf2_tick): x1 x2 y1 y2 os.x0 os.x_ex zdroj|HF1<<4 */
/* H2 na HDMI 1080 se zvolenou sadou HV3 (stejne podminky jako HDMI vetev lvfix_gd_rect) */
static int hv3_hdmi_active(void)
{
    if (!lvfix_h2 || !lvfix_on || !pset_armed || !lv || lv_dispsize != 1 || hdmi_code < 5 || !h2_n) return -1;
    return hv3_set_row();
}

/* FX677 (user FX676 + ZB1 [M]: v lupe 1x3 zoom 1 → 5 cropmarks Dim se starym obdelnikem 1x3 y 98..381 ~0,4–0,5 s; „ML overlay v zoomu 5x neni potreba,
 * ale JEN v lupe usera“): lupa usera = zoom 5 / 10 mimo nase sady x5 (x5_act 0) a mimo nativni Centre 1x1 (3.3K / 3.5K Centre = produktovy nahled v x5, lupa crop_zm ne). */
extern volatile int __attribute__((weak)) lvinfo_zoom_hide;   /* jadro KIB ZM1 (lvinfo.c) */
extern void __attribute__((weak)) lvinfo_zoom_clear(void);     /* jadro KIB ZM2: smazat plochu listu hned */
/* ZM2 (FX683, user FX682: „listy / audio meter v lupe jeste chvili zustavaji — at zmizi hned po kliknuti“; [M FX682 ZB1]: spodni list pryc az 3. vzorek, horni (audio meter)
 * celou lupu): stisk lupy v 1x mimo sady x5 ⇒ v haku klavesy JEN priznaky + obdelnik cropmarks (cteni 4 int, pravidlo 4); smazani listu, meteru a letterboxu Dim
 * (mimo obdelnik zaznamu) udela rl_task v nejblizsim tiku (<= 100 ms); zm2_t drzi skryti, nez Canon zoom opravdu prepne (strop 700 ms). */
static volatile uint32_t zm2_t = 0, zm2_clr = 0, zm2_n = 0; static volatile int zm2_y1 = 0, zm2_y2 = 480;
int get_movie_cropmarks_rect(int *x1, int *x2, int *y1, int *y2);   /* jadro (cropmarks.c) — prototyp i v lvfix_m0.inc */
static int gd1_lupa(void)
{
    if (zm2_t && lv_dispsize == 1) return 1;   /* ZM2: stisk lupy, Canon jeste neprepnul ⇒ obdelnik cropmarks uz cely displej (mlv_lite <= 50 ms), jadro Dim znovu nekresli */
    if (lv_dispsize <= 1 || x5_act()) return 0;
    const int cpi = &crop_preset_index ? crop_preset_index : -1;
    if (lv_dispsize == 5 && (cpi == 3 || cpi == 5) && !(&crop_zm && crop_zm)) return 0;
    return 1;
}
int lvfix_gd_rect(int *x, int *y, int *w, int *h)
{
    gd1_rq++; hf2_src = 0;
    if (!gd1_on || !gd1_rect || fx_pwr_ev || !lv || ps.on) return 0;
    if (hdmi_code >= 5 || ext_monitor_hdmi) {   /* _ext_monitor_rca jadro neexportuje (5D3_123.sym) */
        /* H2: HDMI 1080 s FIRE 1x3 ⇒ obraz radku (1,0) = 1620 × VIN·9/32 @ 150,220 (HV1) [E emu_hdmi2.py]; BMP na HDMI = ML os (x0 −45 = 150/2 − 120, y0 −30, meritko 2)
         * [K src/vram.c]. Sloupce zaznamu (raw_info) jako LCD maska, jen meritko 1620/1904. Jinak (H1, VGA, x5) ML z Canon geometrie jako drive. */
        if (x5hb_H && lv_dispsize == 5 && hdmi_code >= 5) {   /* FX513 X5H-B (user 06.11. FX512: „vpravo prekryti cerne pruhledne“, GD1 rect ok 0 ⇒ ML ramecek z geometrie Canonu x5 Centre):
                                                                * platno 1x1 Full = cely zaznam ⇒ obdelnik = platno (5,0) x/y z te2, W×H z X5H; BMP = HDMI/2 − (120, 30) */
            const uint32_t rw5 = (TE2R_BASE + 5u * 0x488u) | 0x40000000u, tx = MEM(rw5 + 0xDCu), ty = MEM(rw5 + 0xE0u);
            if (tx + x5hb_W <= 1920u && ty + x5hb_H <= 1080u) {
                *x = (int)tx / 2 - 120; *y = (int)ty / 2 - 30; *w = (int)x5hb_W / 2; *h = (int)x5hb_H / 2; hf2_src = 4;
                gd1_rok++; gd1_lx = (uint32_t)*x; gd1_ly = (uint32_t)*y; gd1_lw = (uint32_t)*w; gd1_lh = (uint32_t)*h;
                return 1;
            }
        }
        if ((c169h_live || hfrh_ylive) && lv_dispsize == 1 && hdmi_code >= 5) {   /* C169-H: platno 1920×1080 @0,0 = pas zaznamu 3x3 16:9 ⇒ cela BMP 960×540; HFR60-H 1920×dev vystredene */
            *x = -120; *y = c169h_live ? -30 : -30 + (int)(1080u - hfrh_own) / 4; *w = 960; *h = c169h_live ? 540 : (int)hfrh_own / 2; hf2_src = 3;
            gd1_rok++; gd1_lx = (uint32_t)*x; gd1_ly = (uint32_t)*y; gd1_lw = (uint32_t)*w; gd1_lh = (uint32_t)*h;
            return 1;
        }
        if (!lvfix_h2 || !lvfix_on || !pset_armed || lv_dispsize != 1 || hdmi_code < 5 || !h2_n) return 0;
        {   const int j = hv3_set_row();   /* HF2: cil sady (i behem prechodu te2), ne az ustalene platno */
            if (j >= 0) {   /* sada HV3 = platno je presne zaznam (orez 1:1 / 2.46 cely) */
                *x = (int)h3_tx[j] / 2 - 120; *y = (int)h3_ty[j] / 2 - 30; *w = (int)h3_W[j] / 2; *h = (int)h3_H[j] / 2;   /* BMP 960×540 ×2, tx 240 [K src/vram.c] */
                gd1_rok++; gd1_lx = (uint32_t)*x; gd1_ly = (uint32_t)*y; gd1_lw = (uint32_t)*w; gd1_lh = (uint32_t)*h;
                hf2_src = 1;
                return 1;
            }
        }
        hf2_src = 2;   /* FX489 (bez sady HV3) */
        const int sl = raw_info.active_area.x1, sx2 = raw_info.active_area.x2;
        int c0 = 0, c1 = 1904;
        if (sl >= 100 && sl <= 900 && sx2 >= 1200 && sx2 <= 2080 && sx2 > sl) { c0 = sl - MSK_RAW_X0; c1 = sx2 - MSK_RAW_X0; }
        if (c0 < 0) c0 = 0;
        if (c1 > 1904) c1 = 1904;
        const int px0 = 150 + c0 * 1620 / 1904, px1 = 150 + c1 * 1620 / 1904;
        *x = px0 / 2 - 120; *w = (px1 - px0) / 2; *y = -30 + (int)h2_yc[0] / 2; *h = (int)(TE2R_VIN * 9u / 32u) / 2;   /* HV1: + vystredeni */
        gd1_rok++; gd1_lx = (uint32_t)*x; gd1_ly = (uint32_t)*y; gd1_lw = (uint32_t)*w; gd1_lh = (uint32_t)*h;
        return 1;
    }
    int rx = 0, ry = 0, rw = 0, rh = 0;
    if (gd1_lupa()) { rw = 720; rh = 480; hf2_src = 5; }   /* FX677: lupa usera ⇒ obdelnik = cely displej ⇒ zadna plocha „mimo“ (cropmarks Dim / Black nic nekresli) */
    else if (lvfix_on && pset_armed && lv_dispsize == 1) {   /* 1x3 FIRE */
        rh = (int)HW_OUT; ry = (480 - rh) / 2; rx = 0; rw = 720;
        const int sl = raw_info.active_area.x1, sx2 = raw_info.active_area.x2;
        const int rok = sl >= 100 && sl <= 900 && sx2 >= 1200 && sx2 <= 2080 && sx2 > sl;
        if (c13x_of(lm_te2, te2_geo)) {   /* 13X: orez te2 = sloupce (UHD i radky) zaznamu ⇒ cely vystup 720 × HW_OUT */
        } else if (te2_geo != 3) {   /* 2.46: zaznamove sloupce = mask_tick */
            if (!rok) return 0;
            rx = (sl - MSK_RAW_X0) * 714 / 1904 + MSK_LCD_X0; rw = (sx2 - MSK_RAW_X0) * 714 / 1904 + MSK_LCD_X0 - rx;
            if (rx < 0) { rw += rx; rx = 0; }
            if (rx + rw > 720) rw = 720 - rx;
        } else if (!fit169) {   /* 16:9 orez bez Fit: zaznam uzsi nez obraz (cary rl_tick) */
            if (!rok) return 0;
            rx = (sl - MSK_RAW_X0 - RL_CROP_X0) / 2; rw = (sx2 - MSK_RAW_X0 - RL_CROP_X0) / 2 - rx;
        }
    } else if (lv_dispsize == 1 && nat_out()) {   /* C169 / HFR60: vystup 720 × out, vystredeny Canonem */
        rh = (int)nat_out(); ry = (480 - rh) / 2; rw = 720;
    } else if (x5_act() && lv_dispsize == 5) {   /* 1x1: vystup 720 × out, vystredeny Canonem */
        const uint32_t o = x5_out_eff();
        if (o >= 100u && o <= 480u) { rh = (int)o; ry = (480 - rh) / 2; rw = 720; }
    }
    if (rw < 100 || rh < 100 || ry < 0) return 0;
    *x = rx; *y = ry; *w = rw; *h = rh;
    gd1_rok++; gd1_lx = (uint32_t)rx; gd1_ly = (uint32_t)ry; gd1_lw = (uint32_t)rw; gd1_lh = (uint32_t)rh;
    return 1;
}
/* FX302 R4: 1× za LV sezeni 3.3K 16:9 Full (a1 bezi ≥ 2 s, mimo REC) pasivne: paka/aplikovano, 6800/6804 readback, RAW geometrie, cerna (levy OB vs ML),
 * prumer RAW radku 0..9 (horni zbytek OB?) vs obraz, okno Canon ObInteg (RAM 0x2D1D4 → 6× u16, priznak 0x2D1C8), a1 r0, mlv_lite skip_y. Strop 10 radku za start. */
static int ob_mean(int y0, int y1, int x0, int x1, int dx)
{
    if (!raw_info.buffer || y0 < 0 || y1 > raw_info.height || x0 < 0 || x1 > raw_info.width || y1 <= y0 || x1 <= x0 || dx <= 0) return -1;
    uint32_t s = 0, n = 0;
    for (int y = y0; y < y1; y++) for (int x = x0; x < x1; x += dx) { s += (uint32_t)raw_get_pixel(x, y); n++; }
    return n ? (int)(s / n) : -1;
}
static void ob_tick(uint32_t now)
{
    static uint32_t done = 0, nlog = 0;
    const int x0 = (X5_X0(x5_act()) || X5_X0H(x5_act())) ? 1 : 0;   /* X0F2: + X0 Full (OB posun CROP_X0_TOP); X0F4: + X0 Half */
    if (fx_pwr_ev || !lv || (!x0 && ((x5_act() != 1643u && x5_act() != 1649u) || !&crop_x5_rec || crop_x5_rec != ((3264 << 16) | 1836)))) { done = 0; return; }   /* FX311: + K9 */
    if (done || nlog >= 10u || LV_PAUSED || RECORDING || r0_hold || gui_menu_shown() || a1a_st != A1A_ON || e3_done < 48u || !raw_info.buffer) return;
    done = 1u; nlog++;
    const int ay1 = raw_info.active_area.y1, ax1 = raw_info.active_area.x1;
    const int top = ob_mean(0, 10, 200, 3200, 100), img = ob_mean(ay1 + 100, ay1 + 110, 200, 3200, 100), lob = ob_mean(ay1 + 100, ay1 + 300, 16, ax1 > 32 ? ax1 - 16 : 16, 8);
    const uint32_t op = *(volatile uint32_t *)0x2D1D4u; uint16_t oi[6] = { 0 };
    if (op >= 0x1000u && op < 0x20000000u && !(op & 1u)) for (int k = 0; k < 6; k++) oi[k] = *(volatile uint16_t *)(op + 2u * (uint32_t)k);
    static char b[560];   /* FX319: + HEAD1 */
    int n = snprintf(b, sizeof(b), "t=%d FX302 R4 OB %s: topskip paka %d aplikovano %d | 6800 %x 6804 %x | FX319 HEAD1 paka %d akt %d 7050 %x (zapsano %d zpet %d vynech %d) | RAW %dx%d active y1 %d x1 %d y2 %d | cerna ML %d levy OB %d | RAW r. 0..9 %d obraz %d | ObInteg %d %d %d %d %d %d (priznak %x) | a1 r0 %d | mlv_lite zaznam %dx%d @ %d,%d\n",
                     (int)now, LVFIX_BUILD, x0 ? (&crop_x0_top_ap ? (X5_4K(x5_act()) ? CROP_X0_TOP4K : CROP_X0_TOP) : -1) : &crop_33k_top ? crop_33k_top : -1, x0 ? (&crop_x0_top_ap ? crop_x0_top_ap : -1) : &crop_33k_top_ap ? crop_33k_top_ap : -1, (unsigned)shamem_read(0xC0F06800u), (unsigned)shamem_read(0xC0F06804u),
                     &crop_33k_h1 ? crop_33k_h1 : -1, &crop_h1_cur ? crop_h1_cur : -1, (unsigned)shamem_read(0xC0F07050u), &crop_h1_set ? crop_h1_set : -1, &crop_h1_back ? crop_h1_back : -1, &crop_h1_skip ? crop_h1_skip : -1,
                     raw_info.width, raw_info.height, ay1, ax1, raw_info.active_area.y2, raw_info.black_level, lob, top, img,
                     (int)oi[0], (int)oi[1], (int)oi[2], (int)oi[3], (int)oi[4], (int)oi[5], (unsigned)*(volatile uint32_t *)0x2D1C8u, (int)x5a1_r0,
                     &mlvl_rx ? mlvl_rx : -1, &mlvl_ry ? mlvl_ry : -1, &mlvl_sx ? mlvl_sx : -1, &mlvl_sy ? mlvl_sy : -1);
    if (n > (int)sizeof(b) - 1) n = (int)sizeof(b) - 1;
    FILE *f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT"); if (!f) return;
    FIO_WriteFile(f, b, (size_t)n); FIO_CloseFile(f);
}
/* ═══ P25 (29.10.2026) — Frame rate 25 v Crop mood 1x3 / 1x1: PASIVNI kontrola (memory research_2026_10_29_25p/IMPLEMENTACE.md) ═══
 * Zadny zapis do HW, jen rl_task (ne hak). (1) p25_tick: 1 radek BOOTFIX za LV sezeni (i 23.976 = zakladna pro ABAB), mimo REC / menu, 4 s po ustaleni + 3 s mereni:
 *   kod a predikce casovacu ⇄ readback (shamem) ⇒ VERDIKT casovace; zmerene sn/s (1x3: STOP listy x1 a cas STOPu, 1x1: a1 snimky); 1x3 okno STOP→START posledni s,
 *   develop/s, opakovani pyramidy; RAW pasy 48 sl. vlevo / stred / vpravo − cerna (1x3 A pod 385 nikdy nemereno ⇒ riziko cerneho pruhu vpravo [K fps-engio.c x5]);
 *   crop_rec_ycut, mlv_lite ramovani. (2) p25_rec (rs1_cap): pocet a cas STOPu na startu a konci REC ⇒ LVR „P25 klip“ (fps x1000 ⇄ predikce). */
typedef struct { int a, b, h3, hi; } p25p_t;
static void p25_pred(int c, int x5, p25p_t *p)   /* predikce podle kodu crop_p25 (h3 / hi -1 = podle pomeru / sady, nekontroluje se) */
{
    p->hi = -1; p->h3 = 0x930;   /* 1x3: HEAD3 sady FIRE [M M0 24p] */
    if (c == 1) { p->a = 384; p->b = 2500; p->h3 = (int)lm_h3(&lm_1x3_25); p->hi = 0x8F8; }   /* 25x: presne 25,000, cteni 2296 r., HEAD3 FIRE 0x8C6 */
    else if (c == 3) { p->a = 480; p->b = 2000; p->h3 = 1712; p->hi = 1712; }
    else if (x5) { p->a = 472; p->b = 2121; p->h3 = -1; }
    else { p->a = 385; p->b = 2600; }
}
static int p25_fps1k(uint32_t a, uint32_t b) { const uint32_t ab = a * b; return ab ? (int)((2400000000u / ab) * 10u + ((2400000000u % ab) * 10u) / ab) : 0; }   /* 24e9 / (A·B) bez 64 b deleni */
static int p25_fpsm(uint32_t dn, uint32_t dt_us) { if (!dn || dt_us < 100000u) return 0; const uint32_t per = (dt_us + dn / 2u) / dn; return per ? (int)((1000000000u + per / 2u) / per) : 0; }   /* sn/s x1000 z periody */
static int gd1_yrow(int y, int x0, int w)   /* prumer Y 16 vzorku radku zobrazovaneho bufferu (UYVY, pitch 1440), -1 = nelze */
{
    const uint32_t b = *(volatile uint32_t *)(*(volatile uint32_t *)0x24758u + 4u);   /* YUV422_LV_BUFFER_DISPLAY_ADDR */
    if (b < 0x40000000u || b >= 0x60000000u || y < 0 || y > 479 || w < 16) return -1;
    uint32_t sum = 0;
    for (int k = 0; k < 16; k++) sum += *(volatile uint8_t *)(b + (uint32_t)y * 1440u + (uint32_t)(x0 + k * w / 16) * 2u + 1u);
    return (int)(sum / 16u);
}
/* FX270 (user 19.10. „dodelat vsechno nahravani“): kde REC s nahledem nejde, nahravat BEZ nahledu (a1 dolu v PREPARING jako Fast/Half — overena cesta FX214/FX247):
 * 3.3K 16:9 Full REC (zaznam = cele cteni 1896 r., blanking 4,4 ms [M FX260]) a 2K (sada 1641 mimo R5). Paka r0_np (.data) 0 = hlaska jako FX262. */
static const char *r0_rec_no(void)   /* NULL = REC v 1x1 povolen; jinak hlaska (UI anglicky) */
{
    r0_np_now = 0u; es2_now = 0u;
    if (!r0_en) return "1x1: REC not available yet";
    const uint32_t a = x5_act();
    const int c35 = (a == 0u && &crop_preset_index && crop_preset_index == 5 && lv_dispsize == 5) ? 1 : 0;   /* 3.5K Centre */
    const int c33 = (a == 0u && &crop_preset_index && crop_preset_index == 3 && lv_dispsize == 5 && &crop_x5_w_req && crop_x5_w_req == 0 && !(&crop_zm && crop_zm)) ? 1 : 0;   /* FX300: 3.3K Centre (ne lupa crop_zm) (Preview Centre = nativni x5 stred, bez a1 — jako 3.5K Centre) */
    if (r0_np && a == 1641u) { if (!mlvl_rec_cf()) return "1x1 REC needs a CF card (RAW video: Preferred card OFF/CF)"; r0_np_now = 1u; return 0; }   /* FX270: 2K bez nahledu */
    if (r0_np && X5_X0H(a) && hl_off) { if (!mlvl_rec_cf()) return "1x1 REC needs a CF card (RAW video: Preferred card OFF/CF)"; r0_np_now = 1u; return 0; }   /* X0F4: X0 Half po pojistce hl_off = REC bez nahledu (plny RD UHD 3,2 MB ~5,3–5,8 ms za REC neovereno) */
    if (a != 1635u && a != 1637u && !c35 && !c33 && !R5_SET(a)) return "1x1 REC: use Preview Full, Half or Centre";   /* FX300: + c33 */   /* FX247: Full 1639 ne */   /* FX237: + Full REC 1643 */   /* FX232: + Full 1639 (R5) */
    if (!mlvl_rec_cf()) return "1x1 REC needs a CF card (RAW video: Preferred card OFF/CF)";
    if (r0_np && a == 1637u && &crop_x5_h169 && crop_x5_h169 && hl_off) { r0_np_now = 1u; return 0; }   /* HL1: kryt jen po pojistce hl_off */   /* HALF4 [M FX538]: Half 3.3K 16:9 = REC bez nahledu (HALF2) ⇒ kryt FX276 s textem; bez nej LCD po a1 dolu = nativ x5 pres te2 radky Half (roztazeny, „asintes“ — user) */
    if (R5_SET(a)) {   /* FX249: Full REC (K5 1643 / 3.5K 1803) — REC s nahledem podle rozpoctu komprese, ne podle pomeru (FX239–FX247: jen h·100 ≤ w·45 = 2.39/2.35) */
        const uint32_t rq = (&crop_x5_rec_req && crop_x5_rec_req) ? (uint32_t)crop_x5_rec_req : 0u;
        const uint32_t rw = rq ? (rq >> 16) : (&mlvl_rx && mlvl_rx > 0) ? (uint32_t)mlvl_rx : 0u, rh = rq ? (rq & 0xFFFFu) : (&mlvl_ry && mlvl_ry > 0) ? (uint32_t)mlvl_ry : 0u;
        const uint32_t tc = 1800u + (rw * rh / 1000u) * 517u / 100u;   /* T_c [M FX214 model; FX243 2.39 25,2 / FX245 3.5K 29,0 / FX247 16:9 32,8 ms] */
        const uint32_t shortr = (a == 1803u || rh <= 1400u || ((a == 1643u || a == 1637u) && crop_rec_ycut() > 0)) ? 1u : 0u;   /* HALF1: + Half */   /* FX265: + 16:9 3K/2.8K/2.5K se zkracenym ctenim (crop_rec) */
        const uint32_t rde = shortr ? 8400u : 9000u;   /* konec RD: se zkracenym ctenim ≤ 8,4 ms [M FX247], plne cteni ≤ 8,9 [M FX246 16:9] */
        if (!rw || !rh) return "1x1 REC: recording size unknown - reopen LiveView";
        const int es169 = es_ok;   /* FX301: ES2 zbroji ch4 v ISR ⇒ 3.3K 16:9 (plne cteni, blanking 4,42 ms) s nahledem */
        es2_now = (!shortr && es169) ? 1u : 0u;   /* FX301: ES2 jen tam, kde je potreba (ostatni Full REC beze zmeny = ES ve STOP) */
        if (!shortr && !es169) { if (r0_np) { r0_np_now = 1u; return 0; } return "1x1 REC: this size cannot record with live preview.\nUse Preview Centre."; }   /* FX270: 3.3K 16:9 bez nahledu */   /* FX262: FX260 [M] 2.8K 16:9 chyb 117 (model 35,7 ms), 3K 16:9 chyb 18 — plne cteni 1896 r. (bez zkraceni jako 2.39/2.35/3.5K) ⇒ zpet jen 2.39/2.35 */
        if (rde + tc + tc / 32u > R5_TTLMAX - p25_dt() && !es169) return "1x1 REC: this size is too large to record with preview.\nUse Preview Centre.";   /* FX249: 3.3K 16:9 (42,8 ms) */
    }
    return 0;
}
static void r0_rec_cbr(uint32_t ev, void *ctx, void *hdr)   /* MLV_REC_EVENT_PREPARING (1<<7) / STOPPED (1<<3) */
{
    (void)ctx; (void)hdr;
    if (fx_pwr_ev) return;   /* pravidlo 1 */
    if (ev & (1u << 7)) { r0_npcur = 0u; rr_np++; }   /* FX276; RR1: PREPARING = klip RAW (zamek po REC ceka na jeho STOPPED) */
    if (ev & (1u << 3)) { rr_stop_t = (uint32_t)get_ms_clock() | 1u; rr_m0 = &mlvl_mem[0] ? mlvl_mem[0] : 0u; rr_ns = rr_np; }   /* RR1: mlv_lite dokoncil konec klipu (cas, pocet realokaci); RR1b: STOPPED uzavre vsechny PREPARING (citace se nerozjedou) */
    if (ev & (1u << 7)) { e40_prep(); lvf1_prep(); }   /* E40 (FX708): politika klipu 3x3 40p; LVF1 (FX710): usek LV pred REC */
    if (ev & (1u << 3)) e40_act = 0;
    og2_rec_prep(ev);   /* OG2: nahled open gate dolu pred startem komprese (read conn 1); STOPPED ⇒ smi zase */
    if ((ev & (1u << 7)) && &crop_cm_norec && crop_cm_norec) {   /* jen 1x1 (1x3 / 3x3 beze zmeny) */
        uint32_t t0 = (uint32_t)get_ms_clock();
        r0_n = 0; r0_run = 0; r0_inv = 0; r0_rmin = 0xFFFFFFFFu; r0_rmax = 0; r0_b[0] = r0_b[1] = r0_b[2] = r0_b[3] = 0; r0_tstop = 0;
        r0_sln = 0; r0_slmin = 0xFFFFFFFFu; r0_slmax = 0; r0_sllate = 0; r0_slb = 0;
        r4b_arm = 0; r4b_give = 0; r4b_hpbad = 0; r4b_n = 0; r4b_sum = 0; r4b_max = 0; r4b_to = 0; r4b_nw = 0; r4b_pend = 0; r4b_wait = 0;   /* R4b1 */
        r0_mode = x5_act() | ((&crop_preset_index ? (uint32_t)crop_preset_index : 99u) << 16);
        r0_was = (a1a_st == A1A_ON || a1a_st == A1A_STOP) ? 1u : 0u;
        const uint32_t np = (r0_rec_no() == 0 && r0_np_now) ? 1u : 0u; if (np) { r0_np_n++; lvfix_tev[LT_NOPRV]++; }   /* FX270: REC bez nahledu */
        r0_npcur = np ? (x5_act() == 1641u ? 2u : x5_act() == 1637u ? 3u : X5_X0H(x5_act()) ? 5u : X5_X0(x5_act()) ? 4u : 1u) : 0u;   /* FX276: 1 = K5 bez nahledu (cerna BMP), 2 = 2K; HALF4: 3 = Half 3.3K 16:9; X0F1: 4 = X0 Full; X0F4: 5 = X0 Half (hl_off) */ r0_blk_n = 0; r0_blk_re = 0; r0_hand = 0;
        const uint32_t keep = (!np && a1a_st == A1A_ON && R5_SET(x5a1_wt) && x5_act() == x5a1_wt && (!x5_o4(x5a1_wt) || o4_cur == 1u) && x5a1_on) ? 1u : 0u;   /* FX247: jen Full REC; HALF1: o4_cur jen u O4 (Half nema rezim R1/R2) */
        if (r0_logp) { r0_lost++; r0_lostm = r0_keepm; }   /* FX309 (C F1): souhrn minuleho klipu se jeste nezapsal (rr_busy) a ted se prepise */
        r0_keepm = (np ? 1u : 0u) | (a1a_st == A1A_ON ? 0u : 4u) | (R5_SET(x5a1_wt) ? 0u : 8u) | (x5_act() == x5a1_wt ? 0u : 16u) | ((!x5_o4(x5a1_wt) || o4_cur == 1u) ? 0u : 32u) | (x5a1_on ? 0u : 64u) | (keep ? 0x100u : 0u);
        r0_ka1 = (a1a_st == A1A_ON) ? (int32_t)(t0 - a1a_t0) : -1;   /* FX309 (C F2): ms od A1 ON pri PREPARING */   /* FX237: + 1643 */   /* FX232 R5: O4 bezi dal */
        es_arm = 0; es_skip = 0; es_flow = 0; es_lost = 0; es_mis = 0; es_mab = 0; es_busy = 0; es_tmin = 0; es_tmax = 0; es_dst = 0;   /* FX246 */
        cb1_n = 0; cb1_ab = 0; cb1_f = 0; cb1_mv = 0;   /* CB1 */
        es2_n = 0; es2_late = 0; es2_nov = 0; es2_busy = 0; es2_reg = 0; es2_nd0 = 0; es2_vsn = 0xFFFFFFFFu; es2_tarm = 0; es2_dtn = 0; es2_dtmin = 0; es2_dtmax = 0; es2_ab_n = 0; es2_ab_f = 0; es2_ab_mv = 0; es2_tisr = 0; r5_rdlate_n = 0;   /* FX301; FX303; FX304 */
        es2_ivn = 0; es2_ivbad = 0; es2_tprev = 0; es2_ivmin = 0; es2_ivmax = 0;
        r5_dl = 0; r5_tc = 0; r5_rmstops = 0; r5_res = 0; r5_eng = 0; r5w_n = 0; r5w_id = 0xFFFFFFFFu; r5w_k = R5W_N; r5_xoffn = 0; r5_skipn = 0; r5_lskip = 0; r5_rbskip = 0; r5_ttlstop = 0; r5_ttlq[0] = r5_ttlq[1] = r5_ttlq[2] = r5_ttlq[3] = 0; r5_dlremax = 0; r5_dlstop = 0; r5_dlrd = 0; r5_gn = 0; r5_gs = 0; r5_gmax = 0; r5_g1 = 0; r5_cpend = 0; r5_tfl = 0; r5_c4w = 0; r5_c4wsum = 0; r5_c4wmax = 0; r5_c4wto = 0; r5_c4abn = 0; r5_c4abf = 0; r5_tw = 0; r5_twmax = 0; r5_rdskip = 0; r5_bufskip = 0; r5_tear = 0; r5_tear_st = 0; r5_ttlp = 0; r5_trn = 0; r5_rdgive = 0; r5_dlgive = 0; r5_srcn = 0; r5_srcno = 0; r5_ch4 = 0; r5_v1 = 0; r5_twait = 0; r5cp_n = 0; r5cp_busy = 0;
        es2_act = (keep && es2_now) ? 1u : 0u;   /* FX301 */
        r5_dldefer = 0; r5_rdrun = 0; r5_dlre = 0; r5_dlforce = 0;   /* FX309; FX313 */
        r5_dlbe = R5_DLB - p25_dt();   /* P25: termin komprese od STOP podle delky snimku klipu (25p o 1 713 us drive) */
        r5_cpbn = 0; r5_hws = 0; r5_hwr = 0; r5_hwsmax = 0; r5_hwl = 0; r5_hwlr = 0; r5_hwp = 0;   /* FX321 */
        r5h_n = 0; r5h_k = 0; r5h_p = 0; r5_rdstkn = 0;   /* FX322 sonda; FX323 */
        for (uint32_t k = 0; k < R5S_N; k++) { r5s_a[k] = 0; r5s_c[k] = 0; } r5s_x = 0;   /* FX325 */
        aw_ag = 0; aw_d1 = 0; aw_d0 = 0; aw_ok = 0; aw_nv = 0;   /* FX314P */
        evf_ctx = evf_ctx_find(); es2_ref_req = 0; aw7_clr = 0; aw7_keep = 0; aw7_nv = 0;   /* FX316 */
        g1_hashn = 0; g1_v1n = 0; g1_hn = 0; g1_h35 = 0; g1_h37 = 0; g1_h40 = 0; g1_hmax = 0; g1_rdn = 0; g1_rd45 = 0; g1_rd48 = 0; g1_rdmax = 0; g1_vdst = 0; g1_vdrd = 0; g1_lvd = 0; g1_lnvd = 0;   /* FX317 */
        es2_pc_n = 0; es2_pc_late = 0;   /* FX326 */
        es2_skrd_n = 0; es2_pk_n = 0; es2_ref_ok = 0; es2_done_dst = 0; memset((void *)es2_pk, 0, sizeof(es2_pk));   /* FX306; FX307: vzorky klipu od nuly */
        if (es2_act) es2_clip++;
        r5_fsc = keep; r5_ltdp = 0; memset((void *)r5_ltdc, 0, sizeof(r5_ltdc));   /* politika klipu REC s nahledem (FX321 + FS5 + FS6), prehled u R5_DLMAX */
        kb_arm = (keep && X5_4K(x5_act())) ? 1u : 0u; kb_key = 0; kb_val = 1u; kb_mmin = 100000; kb_mlast = 0;   /* FX633 K-B */
        memset((void *)kb_c, 0, sizeof(kb_c)); kb_cpk0 = (&mlvl_cpk[0] != 0) ? mlvl_cpk[0] : 0u;
        memset((void *)kc_c, 0, sizeof(kc_c)); memset((void *)kc_ch, 0, sizeof(kc_ch)); memset((void *)kc_hh, 0, sizeof(kc_hh)); kc_cmax = -100000; kc_sp = 0; kc_tid = (&mlvl_ttl[0] != 0) ? mlvl_ttl[3] : 0u;   /* FX633 KC1 */
        rb_on = (keep && dh_ev) ? 1u : 0u; if (&lossless_seg_on != 0) lossless_seg_on = rb_on;   /* RB1: jen s debug kitem */
        memset((void *)rb_sg, 0, sizeof(rb_sg)); rb_sg[21] = 0xFFFFFFFFu; memset((void *)rb_ehk, 0, sizeof(rb_ehk)); rb_emax = -1000000; memset((void *)rb_e2, 0, sizeof(rb_e2));
        memset((void *)rb_pk, 0, sizeof(rb_pk)); memset((void *)rb_nn, 0, sizeof(rb_nn)); memset((void *)rb_wst, 0, sizeof(rb_wst)); rb_tst = 0; rb_sid = (&lossless_seg[0] != 0) ? lossless_seg[6] : 0u;
        r5_ltdc[15] = (keep ? 0x31u : 0u) | (es2_act ? 8u : 0u);   /* readback politiky klipu (pravidlo 14): 1 politika, 16 FS5, 32 FS6, 8 ES2 */
        aw7_act = (es2_act && evf_ctx) ? 1u : 0u;   /* FX317/U1c: aw7_dl = kazdy klip ES2 (konstanta, paka i ABAB rezim 2 FX316 odstraneny v U1c) [M FX316 2./4. klip AW7 40/40, bez zamrzu] */
        if (keep) { r2_act = 0; r2_ok = 0; r5_done = 0; r5_slr = 0; r5_rm = 1u; if (&crop_x5_a1rec) crop_x5_a1rec = 1; r5_keep = 1u; }   /* RAW strana do REC rezimu od dalsiho STOP (synchronne) */
        r0_hold = 1u; r0_tprep = t0 | 1u; r0_trec = 0; r0_npre++;
        kd1_act = 0; memset((void *)kd1_c, 0, sizeof(kd1_c)); kd1_arm = keep; kd1_c[3] = kd1_arm;   /* K-D1 (UK17: bez paky = kazdy klip s politikou nahledu) */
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
    if ((ev & (1u << 3)) && r0_hold) { r0_hold = 0; r0_tstopped = (uint32_t)get_ms_clock() | 1u; r0_logp = 1u; r5_rm = 0;   /* FX232: RAW strana zpet (r5_keep az po !RECORDING v r0_tick) */
        lvfix_tev[LT_CLIP11]++; lvfix_tev[LT_PART] += es2_act ? es2_ab_n : r0_b[1] + r0_b[2] + r0_b[3];   /* T2v16: neuplne = FX326 (ES2) / R0 radky pri STOP */
        if (r5_keep) lvfix_tev[LT_PSKIP] += r5_lskip + r5_rdskip + r5_bufskip; }
}
static int rr_busy(uint32_t now);
static void r0_tick(uint32_t now)   /* rl_task 10×/s (a1a_tick) */
{
    if (RECORDING) r0_trec = now | 1u;
    if (r5_keep && !r0_hold && !RECORDING) { r5_keep = 0; r5_rm = 0; if (&crop_x5_a1rec) crop_x5_a1rec = 0; }   /* FX232: konec klipu */
    if (r0_hold && !RECORDING) {   /* pojistka: STOPPED neprisel ⇒ 20 s bez REC uvolnit */
        uint32_t tl = (r0_trec && (int32_t)(r0_trec - r0_tprep) > 0) ? r0_trec : r0_tprep;
        if ((int32_t)(now - tl) > 20000) { r0_hold = 0; r0_nhto++;   /* FX350: se znamenkem — now z a1_ticks muze byt starsi nez r0_tprep = t0 | 1 (raw_rec_task) ⇒ bez znamenka okamzita pojistka (FX349 klip 8, FX348 klip 4) */
            r0_tstopped = now | 1u; r0_logp = 1u; r5_rm = 0; }
    }
    /* FX299 (research_2026_10_22_release/REC_NP_LCD.md §3): kryt uz od PREPARING (a1 jde dolu pred startem REC) pres FINISHING az do STOPPED (r0_hold) — driv
     * jen RECORDING ⇒ mozaika videt pred 1. tikem REC a po STOP; na konci ho prevezme FX296 kryt a1c (bez odkryti ⇒ zadny zablesk mezi kryty). */
    {   const uint32_t want = ((RECORDING || r0_hold) && r0_npcur && r0_npblk && (r0_npblk >= 2u || r0_npcur == 1u) && lv && !gui_menu_shown()) ? 1u : 0u;   /* FX276 */
        if (want) {
            static const uint16_t px[6][2] = { { 100, 100 }, { 360, 240 }, { 620, 380 }, { 200, 300 }, { 520, 150 }, { 360, 420 } };
            int bad = r0_blk_on ? 0 : 1;
            for (int i = 0; i < 6 && !bad; i++) if (bmp_getpixel(px[i][0], px[i][1]) != COLOR_BLACK) bad = 1;
            if (bad) { if (bs_hd()) bmp_fill(COLOR_BLACK, BMP_W_MINUS, 32, BMP_TOTAL_WIDTH, 416); else bmp_fill(COLOR_BLACK, 0, 32, 720, 416); if (r0_blk_on) r0_blk_re++;   /* X5H: na HDMI cela sirka */ r0_blk_on = 1u; r0_blk_n++;
                /* FX300 (user 22.10. „cerno je nepouzitelne“): 1× s krytem rict, co dela nahled za REC — text y 176..227 mimo kontrolni body (y 150 / 240) */
                const uint32_t fc = FONT(FONT_MED, COLOR_WHITE, COLOR_BLACK) | FONT_ALIGN_CENTER;
                bmp_printf(fc, 360, 176, r0_npcur == 2u ? "No preview while recording (2K 1:1)" : r0_npcur == 3u ? "No preview while recording (3.3K 16:9 Half)" : r0_npcur == 4u ? "No preview while recording (Full)" : r0_npcur == 5u ? "No preview while recording (Half)" : "No preview while recording (3.3K 16:9 Full)");
                bmp_printf(fc, 360, 204, r0_npcur == 2u ? "Preview Full: live view while recording" : (r0_npcur == 3u || r0_npcur == 5u) ? "Preview Full or Centre: live view while recording" : "Preview Centre: live view while recording"); }   /* HALF4 */
        } else if (r0_blk_on && !RECORDING && !r0_hold) {
            const int take = (a1c_on && x5_full(x5_act()) && lv && !LV_PAUSED && !ps.on) ? 1 : 0;   /* FX299: a1c v temze ticku (a1_ticks: a1a_tick → a1c_tick) kryje dal */
            if (take) r0_hand++; else if (!gui_menu_shown()) { if (bs_hd()) bmp_fill(COLOR_EMPTY, BMP_W_MINUS, 32, BMP_TOTAL_WIDTH, 416); else bmp_fill(COLOR_EMPTY, 0, 32, 720, 416); }   /* X5H */
            r0_blk_on = 0u;
        }
    }
    if (r0_nlog >= 30u || r0_hold || RECORDING) return;
    if (r0_logp && (int32_t)(now - r0_tstopped) >= 3000 && !rr_busy(now)) { r0_logp = 0; DIAG_EV(LVFIX_EV_R0LOG, now); return; }   /* UK8 C2: R0 radek = kit */
    if (&mlvl_tc[0] != 0 && mlvl_tc[0] != r0_tcm && !gui_menu_shown() && lv && !LV_PAUSED && &crop_cm_norec && crop_cm_norec) { r0_tcm = mlvl_tc[0]; DIAG_EV(LVFIX_EV_R0MENU, now); }
}
static int a1a_rawok(void)   /* FX295: clen brany g_raw (x5a1_prep), ktery po restartu LV s RAW video VYP neplati: raw_info.buffer ML = zivy RAW buffer Canonu */
{
    const uint32_t rb = MEM(0x25F1Cu + 0x34u), rbi = (uint32_t)raw_info.buffer;
    return rb >= 0x40100000u && rb < 0x5F000000u && (rb & 0x1FFFFFFFu) == (rbi & 0x1FFFFFFFu);
}
static void a1a_tick(uint32_t now)
{
    if (fx_pwr_ev) return;   /* pravidlo 1 (rl_task od vypinace stejne spi; fx_pwr_hook uz vratil smerovani) */
    r0_tick(now);   /* R0 */
    f10_tick(now);   /* FX171 */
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
    if (a1a_lst && now - a1a_lst >= 200u && !r0_hold) { a1a_lst = 0; DIAG_EV(LVFIX_EV_A1STOP, now); }   /* R0: za klipu 1x1 az po STOPPED */
    const uint32_t lvok = (lv && !LV_PAUSED && lv_dispsize == 5 && (!RECORDING || r5_keep)) ? 1u : 0u;   /* FX232: s R5 a1 i za REC */
    const uint32_t mode = (is_movie_mode() && x5_full(x5_act())) ? 1u : 0u;
    const uint32_t hold = (&crop_a1_hold && crop_a1_hold) ? 1u : 0u;
    if (a1a_st == A1A_ON || a1a_st == A1A_STOP) {
        if (e2_state == 3u && !e3_left) {   /* hak dobehl (e2_finish: smerovani + okno zpet) ⇒ uklid z ulohy */
            if (!a1a_why) {   /* FX171: stop z klavesy (lvfix_keypress → a1e_stop_req) hak dokoncil driv, nez tick videl kreq (FX170 „duvod 0“) ⇒ duvod + cas pozadavku dopocitat */
                a1a_why = (gui_menu_shown() ? 1u : 0u) | (hold ? 2u : 0u) | (a1a_kreq ? 4u : 0u) | (!mode ? 8u : 0u) | ((ps.on && !pa_x5 && !pa_keep) ? 32u : 0u);   /* PLAY1 */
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
            o4l_tick(now);   /* FX229 O4L */
            if (!a1a_tf && e3_done) a1a_tf = now;
            uint32_t w = ((gui_menu_shown() && !(&crop_menu_run && crop_menu_run)) ? 1u : 0u) | (hold ? 2u : 0u) | (a1a_kreq ? 4u : 0u) | (!mode ? 8u : 0u) | ((ps.on && !pa_x5 && !pa_keep) ? 32u : 0u)   /* PLAY1 */
                       | ((x5_o4(x5a1_wt) && o4_cur == 1u && o4_unf >= 24u) ? 2048u : 0u)   /* FX185: R1 RD 24× nedojel (DC1 D3 varovani) ⇒ STOP, dalsi sezeni jen R2 */
                       | ((r0_hold && !r5_keep) ? 8192u : 0u);   /* R0: PREPARING klipu ⇒ a1 dolu pred raw_update_params mlv_lite (FX232: s R5 ne) */
            if (w & 2048u) o4_r1bad = 1u;
            if (w) { a1a_why = w; a1a_st = A1A_STOP; a1a_tsr = (a1a_kreq && a1a_tk) ? a1a_tk : now; a1a_kreq = 0; a1a_tk = 0; }
            else if (!a1a_logon && e3_done >= 24u) { a1a_logon = 1; a1a_log_on(now); }
            else if (!a1a_s8180n && e3_done >= 48u) { a1a_s8180 = (uint32_t)shamem_read(0xC0F08180u); a1a_s8180n = 1; }   /* CZ4: stav HIV v a1 (nativ 3.5K 0x80000000, 3.3K 1) */
            else if ((x5_o4(x5a1_wt) || x5a1_wt == 1641u) && !o4_midl && e3_done >= 720u) { o4_midl = 1; DIAG_EV(LVFIX_EV_O4LOG, now); }   /* FX188: radky O4 po 30 s (i kdyz se vypne bez STOPu) */
            else if (o4_evp < o4_evn && o4_evp < 12u) { DIAG_EV(LVFIX_EV_O4EV | (int)(o4_evp << 16), now); o4_evp++; }   /* FX190: vadny snimek hned do logu */
        }
        if (a1a_st == A1A_STOP) a1e_stop_req();   /* opakovat (zavod s e3_left-- v haku) */
        return;
    }
    if (!mode) { if (a1a_st != A1A_OFF) a1a_off(); return; }
    if (a1a_st == A1A_OFF) {
        if (!a1a_raw) { raw_lv_request(); a1a_raw = 1; }   /* RAW v LV (ch4) = zdroj a1; uvolni a1a_off */
        slw_x5 = 1; slw_max = 0; a1a_slw = 1;   /* FX59 i v x5 (FX151; tester Z4–Z10; a1e_begin ho stejne nastavi) — v rezimu ho vlastni automat, a1a_off vrati 0 */
        a1a_st = A1A_WAIT; a1a_tc = 0; a1a_lvok = 0;
    }
    if (!lvok) { a1a_tc = 0; a1a_lvok = 0; a1a_nfail = 0; if (a1a_st == A1A_FAULT) a1a_st = A1A_WAIT; return; }
    if (!a1a_lvok) { a1a_lvok = 1; a1a_tlv = now; a1a_bb = 0; a1a_bl = 0; a1a_btl = 0; }
    if (a1a_st == A1A_FAULT) return;
    {   const uint32_t wb = ((gui_menu_shown() && !(&crop_menu_run && crop_menu_run)) ? 1u : 0u) | (hold ? 2u : 0u) | (a1a_kreq ? 4u : 0u) | ((ps.on && !pa_x5 && !pa_keep) ? 32u : 0u) | (r0_hold ? 8192u : 0u)   /* FX294: tytez podminky, bity jako a1a_why */
                         ;   /* U13: vetev FX295 (a1a_rawg 1 = klid az od RAW) odstranena — FX297: RAW jen brana startu (nize) */
        if (wb) { a1a_bb |= wb; a1a_bl = wb; a1a_btl = now; a1a_kreq = 0; a1a_tk = 0; a1a_tc = 0; return; } }   /* PLAY1: s pripojenym prehravacem smi a1 znovu nabehnout */   /* FX178: start i pod menu; R0: ne od PREPARING do STOPPED */
    if (!a1a_tc) { a1a_tc = now ? now : 1u; return; }
    const uint32_t st = A1A_SETTLE;   /* RC4: 400 ms (FX298 D-ST ABAB odstraneno) */
    if ((int32_t)(now - a1a_tc) < (int32_t)st) return;   /* FX294: se znamenkem (a1a_tc = now ? now : 1 — tady bez rizika, sjednoceno s pravidlem) */
    if (!a1a_rawok()) { a1a_bb |= 0x10000u; a1a_bl = 0x10000u; a1a_btl = now; return; }   /* FX297: klid uz bezel soubezne s RAW ⇒ RAW jen brana startu (klid se nenuluje; znacka jako FX294 bit 0x10000) */
    a1a_sbb = a1a_bb; a1a_sbl = a1a_bl; a1a_sbt = a1a_btl ? a1a_btl - a1a_tlv : 0u; a1a_bb = 0; a1a_bl = 0; a1a_btl = 0;   /* FX294 znacka do radku A1 ON */
    a1a_sset = st;   /* FX298 */
    a1a_begin(now);
}
/* FX296 (user 20.10.: „1x1 se konfiguruje 2× — nejdriv jen pulka vlevo, pak blikne a teprve pak se slozi cely obraz“): CERNY KRYT pres BMP od zive faze LV
 * (x1 po restartu, x5 pred a1 — O4 zive faze kresli jen levou pulku) do 3. snimku a1 (skryje i bliknuti startu). Cerny start v pameti DEV nejde (FX269: LCD cte ch 0x15
 * do konce vystupu O4 ⇒ ≥ 4,9 MB, volne ~3,4). Jen rezim a1 (Full), mimo REC / PREPARING, prehravac (ps.on — kresli lvplay), tester, FAULT; ML menu a boot screen
 * se nekryji (kryji samy); po vypinaci nic; strop 5 s na epizodu (a1 nenabehl ⇒ odkryt, znovu az po novem LV / zivem a1). Paka a1c_on 0 = FX295. */
static void a1c_tick(uint32_t now)
{
    if (FATAL_UP) return;   /* RC2: kryt cerne by smazal text fatalni hlasky (4 kontrolni body = i stred) */
    if (fx_pwr_ev) { lvfix_a1cover = 0; return; }   /* pravidlo 1: po vypinaci ani kreslit */
    if (gui_menu_shown()) { a1c_t0 = 0; lvfix_a1cover = 0; return; }   /* menu kryje samo; epizoda (a strop) znovu od zavreni */
    const int lvrun = lv && !LV_PAUSED ? 1 : 0;
    const int a1live = (a1a_st == A1A_ON && e3_done >= 3u) ? 1 : 0;
    if (!lvrun || a1live) a1c_cap = 0;
    const int want = a1c_on && is_movie_mode() && x5_full(x5_act()) && lvrun && (lv_dispsize == 5 || lv_dispsize == 1) && !RECORDING && !r0_hold
                     && !ps.on && !ps.ui_lock && a1a_st != A1A_FAULT && !a1live && !a1c_cap;   /* ui_lock = cerna obrazovka Loading prehravace (xs) kryje sama */
    if (want && !a1c_t0) { a1c_t0 = now ? now : 1u; a1c_n++; }
    if (want && (int32_t)(now - a1c_t0) > 5000) { a1c_cap = 1; a1c_ncap++; }   /* strop: a1 nenabehl */
    lvfix_a1cover = want && !a1c_cap;
    if (lvfix_a1cover) {
        if (bs_active || ky_st) return;   /* boot screen / KRYT2 kryji samy (konec krytu prejde rovnou do cerne) */
        static const short px[4][2] = { { 4, 4 }, { 715, 475 }, { 360, 240 }, { 100, 300 } };
        int bad = 0; for (int k = 0; k < 4 && !bad; k++) if (bmp_getpixel(px[k][0], px[k][1]) != COLOR_BLACK) bad = 1;
        if (bad) { BMP_LOCK( bmp_draw_to_idle(1); bs_fill(COLOR_BLACK); bmp_idle_copy(1, bs_hd()); bmp_draw_to_idle(0); ) a1c_rd++; }   /* X5H: na HDMI cela BMP (bs_fill) */   /* jako bs_draw: skryty buffer, pak najednou */
        return;
    }
    if (a1c_t0) {   /* konec epizody (a1 zivy / strop / REC / prehravac / jiny rezim) ⇒ odkryt */
        a1c_last = now - a1c_t0; a1c_t0 = 0;
        if (!bs_active && !ps.on && !ps.ui_lock && !RECORDING) { bs_fill(COLOR_EMPTY); bars_burst(now); }   /* X5H: na HDMI cela BMP */
    }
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
static volatile uint32_t rb71_chg = 0, rb71_dec = 0;   /* FX73: chg = dekodu se zmenenym stinem RABBIT */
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
/* Registry vracene po dekodu ze stinu (posledni 0521C se jen cte, nevraci). FX576 (10.11.2026, memory HLAVNI_POZNATEK_prazdny_REC_po_prehravaci_ILIM_2026_11_10):
 * C0F085B0 (PACK32_ILIM = horni orez LV RAW) se NEVRACI — stin ma hodnotu kolem cerne ⇒ 1. REC po prehravaci byl prazdny (konstantni snimek, 5 b/px) a spravil
 * ho jen Pause/Resume (reset bloku 4). Dekoder nechava 0x3FFF = hodnota Canonu (foto cesta) [R]; LV list 085B0 nepise. [M FX574 2/2, FX575 9/9 PLNY bez P/R]. */
static const uint32_t dlv_r[8] = { 0xC0F08094u, 0xC0F08264u, 0xC0F08268u, 0xC0F082BCu, 0xC0F37014u, 0xC0F37074u, 0xC0F370A4u, 0xC0F0521Cu };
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
    uint32_t sv[8]; for (int q = 0; q < 8; q++) sv[q] = (uint32_t)shamem_read(dlv_r[q]);
    uint32_t bf0 = (uint32_t)shamem_read(0xC0F08BF0u);
    dec_ap_r[0] = 0xC0F08BF0u; dec_ap_v[0] = 0u; dec_ap_n = 1;
    dec_x5 = (pa_x5 || hg == &hg_x5 || lv_dispsize == 5) ? 1u : 0u;   /* PLAY1: v x5 jine STOP/START listy (x1 cesta beze zmeny: dec_x5 0) */
    dec_sup = 1u; dec_w37074 = 0; dec_rdch = 0x2Bu; dec_wrch = 0x21u; dec_full = 0;
    if (dec_x5 && pa_x5) pa_wr6n[1]++;   /* FX273 (paka pa_wr6 pryc v UK24: vzdy WR 0x21): WR 0x21 sdili kopie R (0x1D→0x21) ⇒ za dekodu (45 ms) cekala na zamek ⇒ prava pulka trhala */
    int err, tl; uint32_t lk;
    int dr = ser_decode(src_unc, sz, dst_unc, W, H, 1, pitch, tus, &err, &tl, &lk);
    EngDrvOut(0xC0F08BF0u, bf0); dec_ap_n = 0;
    for (int q = 0; q < 7; q++) EngDrvOut(dlv_r[q], sv[q]);
    dec_sup = 0; dec_x5 = 0;
    if (dr == 0 && dec_mask == 0u) return 1;
    return dr ? dr : -100;
}
/* PL83 (04.10.) — ZAMEK PO NAHRAVANI (user, STABLE brana CM41: REC hned po predchozim klipu obcas rozbity, ASSERT mlv_lite.c:3907
 * slots[].size < max_frame_size = snimek s vadnymi RAW daty se pri kompresi nafoukne). Novy klip nesmi startovat do rozpracovaneho konce
 * predchoziho (mlv_lite cleanup + Resume LV, realokace pameti, obnova FIRE PL68). Klavesa zaznamu (LV/REC) se po tu dobu spolkne (lvfix je
 * pred mlv_lite — moduly abecedne, module.c), hlaska NotifyBox (bez NotifyBoxHide — PL46: hide = blik). Strop = pojistka, nikdy natrvalo.
 * PL84/PL90 drzel pevne minimum 6 s; od FX594 jen REC_READY nize (FX591 [M] ABAB 36/36 epizod: kryt 1x3 2,0 s, 3x3 3,6 s, 1x1 2,3–3,1 s
 * misto 5,9 s; user 11.11. „jde o zpracovani, dynamicky“ ⇒ konstanta, paka lvfix_rr_mode + PL90 vetev pryc). */
#define RR_TEXT "Saving..."   /* PL84: user (TODO: nahradit ikonou) */
/* RR1 (11.11.2026, FX591 — memory research_2026_11_11_rec_ready; TODO_pred_prod #7/#12): REC_READY ZE STAVU MISTO PEVNEHO CASU. 6 s (PL84/PL90) bylo
 * empiricke proti mlv_lite „portrait“ pred CL4/MLVFIX5/MEM1/BLK1/PL86; vse, co musi po klipu dobehnout, ma dnes signal:
 *   MLV  mlv_lite dokoncil konec klipu = cbr STOPPED k poslednimu PREPARING (flush slotu, SD zapisovac, free_buffers, bity, UI, Resume LV, RAW_IDLE)
 *        [+ export mlvl_rec_state: ne FINISHING, SD zapisovac nebezi (30s timeout), Movie Restart neceka]; jinak REC klavesu stejne ignoruje (jen z IDLE)
 *   MEM  pamet po REC zpet: realokace ShootTask (zmena stavu lv 0→1 pres Pause/Resume) dobehla = mlvl_mem[10] != 0 nebo pokus probehl (mlvl_mem[0] != pri STOPPED)
 *        [+ export: realokace neceka] — R1: REC pred ni = MEM1 realokace pri startu + visici `realloc` v pollingu ⇒ 2. realokace v PREPARING pod sloty
 *   LV   LV bezi, ne pauza, ne lv_bounce
 *   FIRE PL68 (pr_state) — pr_state 1 a FIRE prokazane zdravy snimky epochy (rr_fire_fast) uz nedrzi (PL68 sam dobehne a pripadne reinitne)
 * Logy NEJSOU clen: soubeh nasich FIO s mlv_lite hlida fio_ok (za REC, r0_hold, 6 s po klavese REC); LVR / R0 / KRYT2 radek se jen odlozi (r0_lost).
 * Kryt REC (KRYT2) konci az REC_READY ∧ LV_SLOZENO (lvfix_kryt.inc own); za krytu klavesy polyka KL1; mimo kryt rr_busy (lvfix_keypress). */
#define RR_CAP_MS     15000u   /* strop (pojistka) jako PL83 */
#define RR_CAP_FIN_MS 35000u   /* strop, dokud mlv_lite konec klipu nedokoncil (SD zapisovac az 30 s) — REC by mlv_lite stejne nespustil (klavesa jen z RAW_IDLE) */
#define RR_FIRE_N     12u      /* RR1: plnych snimku developu v rade (12 / 23,976 sn/s = 0,5 s) misto 1s okna PL68 (2,2 s) */
extern int mlvl_rec_state(void) __attribute__((weak));   /* RR1: mlv_lite — bity 0–2 RAW stav, 8 SD zapisovac, 16 Movie Restart ceka, 32 realokace ceka, 64 pamet drzi */
static int rr_fire_fast(void)   /* = fire_healthy bez 1s okna: nabity, zivy, n plnych v rade, snimek < 100 ms a >= FIRE_FULL_MIN sn/s od zacatku epochy (e2f, STOP hak) */
{
    if (!lvfix_fire_run_ok((int)RR_FIRE_N)) return 0;
    const uint32_t n = e2f_nfr, dt = e2f_tl - e2f_t0;   /* snimku epochy, us od 1. snimku epochy k poslednimu */
    return n > RR_FIRE_N && dt <= (n - 1u) * (1000000u / FIRE_FULL_MIN);
}
static uint32_t rr_why(uint32_t now)   /* REC_READY: 0 = pripraveno, jinak maska RRW_* (jen cteni RAM; vola se z klaves, rl_task i ctl_task) */
{
    uint32_t w = 0;
    if (rr_recend && now - rr_recend < RR_CAP_FIN_MS) {   /* epizoda po konci klipu */
        if (rr_raw) {
            const int st = &mlvl_rec_state ? mlvl_rec_state() : -1;
            if ((int32_t)(rr_ns - rr_npl) < 0 || (st >= 0 && ((st & 7) == 3 || (st & 0x18)))) w |= RRW_MLV;   /* STOPPED chybi / FINISHING / SD zapisovac / Movie Restart */
            else if ((&mlvl_mem[0] && !mlvl_mem[10] && mlvl_mem[0] == rr_m0) || (st >= 0 && (st & 0x20))) w |= RRW_MEM;   /* realokace po REC jeste neprobehla / ceka */
        }
        if (!lv || LV_PAUSED || lb_ph) w |= RRW_LV;
    }
    if (pr_state && lv && !LV_PAUSED && !(pr_state == 1u && rr_fire_fast())) w |= RRW_FIRE;   /* PL68 / PL80: obnova FIRE po startu LV */
    return w;
}
static int rr_busy(uint32_t now)   /* RR1: 1 = kamera po REC neni pripravena ⇒ REC / LV klavesu spolknout, kryt REC drzet — JEDINA pravda (kryt, KL1, klavesy, LVG1, R0, OSD) */
{
    if (RECORDING || !is_movie_mode()) return 0;   /* za REC nic (R0: zastaveni klipu nikdy neblokovat), mimo film nic */
    const uint32_t w = rr_why(now);
    if (!w) return 0;
    if (w & RRW_FIRE) return 1;                                                  /* PL68 drzi jako dosud (vlastni strop 10 s / 3 reinity) */
    return now - rr_recend < ((w & RRW_MLV) ? RR_CAP_FIN_MS : RR_CAP_MS);        /* strop = pojistka (rr_tick: RRS_END 2, RRS_NCAP) */
}
static int rr_saving(uint32_t now)   /* RR1: zamek drzi KONEC KLIPU (ne jen PL68 po startu LV) — jedno misto stropu (driv 3× rucne „rr_recend ∧ < 15 s ∧ rr_busy“) */
{
    return rr_recend && now - rr_recend < RR_CAP_FIN_MS && rr_busy(now);
}
static void rr_tick(uint32_t now)   /* RR1: rl_task pred kryt_tick (po vypinaci se nevola) — stav epizody do lvfix_rrs, jen RAM, zadne FIO */
{
    volatile uint32_t *r = lvfix_rrs;
    if (rr_recend != r[RRS_T0]) {   /* nova epizoda = konec klipu */
        for (int k = RRS_T0; k < RRS_NCAP; k++) r[k] = 0;
        r[RRS_EP]++; r[RRS_T0] = rr_recend; r[RRS_RAW] = rr_raw;
    }
    if (!rr_recend || r[RRS_END]) return;
    if (RECORDING) { r[RRS_END] = 3u; r[RRS_REL] = now | 1u; return; }   /* novy klip driv nez uvolneni (Movie Restart / cizi start) */
    const uint32_t w = rr_why(now);
    if (!rr_raw || (int32_t)(rr_ns - rr_npl) >= 0) {   /* cleny az po STOPPED (u RAW klipu) */
        if (!r[RRS_STOP]) r[RRS_STOP] = rr_raw ? rr_stop_t : now | 1u;
        if (!(w & RRW_MEM) && !r[RRS_MEM]) r[RRS_MEM] = now | 1u;
        if (!(w & RRW_LV) && !r[RRS_LV]) r[RRS_LV] = now | 1u;
        if (!r[RRS_FFAST] && (!lvfix_on || rr_fire_fast())) r[RRS_FFAST] = now | 1u;
        if (!r[RRS_PR0] && !pr_state) r[RRS_PR0] = now | 1u;
    }
    if (w) r[RRS_WHY] = w;
    if (!rr_busy(now)) {
        r[RRS_REL] = now | 1u; r[RRS_END] = w ? 2u : 1u;
        if (w) r[RRS_NCAP]++;
        r[RRS_MST] = &mlvl_rec_state ? (uint32_t)mlvl_rec_state() : 0xFFFFFFFFu;
    }
}
#include "lvfix_kryt.inc"   /* KRYT2: dynamicky kryt prechodu do LV (KR1: automaticke vstupy REC / LV / RESUME) */
/* CL2 (05.10.) — HLIDAC ZASEKNUTI REC na displeji (jen cte, nic nezapisuje). CL1 brana: v 1x3 2/3 starty REC — cas nebezi,
 * „busy“, REC nejde zastavit ⇒ baterka; log nevznikne. Kresli JEN ve stavu zaseknuti (periodicke kresleni za REC = ASSERT, PL61):
 *   A start: klavesa zaznamu mimo REC a po 4 s RECORDING stale 0      B snimky: RECORDING, ale 2 s zadny STOP list (sw_n stoji)
 *   C stop:  klavesa za REC a po 6 s RECORDING stale 1
 * User displej vyfoti. Radky: stav GUI/zamku, citace snimku a zasahu lvfix do startu klipu, ch4/develop, zamek SD + pojistka FIO.
 * U13 (07.11.): text „HANG“ jen s debug kitem (lvfix_dbgkit) — prod nic nekresli; stavovy automat (hm_kt/hm_ks = okno pojistky
 * FIO v fio_ok) bezi dal vzdy. Do souboru hm_step nikdy nepsal. */
static volatile uint32_t hm_ks = 0, hm_sw0 = 0, hm_sw_t = 0, hm_sw_last = 0, hm_n = 0, hm_lk = 0, hm_logged = 0;   /* HM2: posledni klavesa zaznamu + epizoda zapsana do logu */
static void hm_key(unsigned int key)   /* z lvfix_keypress, az za zamkem „Saving“ (spolknuty stisk se nepocita) */
{
    if (key != MODULE_KEY_LV && key != MODULE_KEY_REC) return;
    uint32_t now = (uint32_t)get_ms_clock();
    hm_lk = key;   /* HM2 */
    if (RECORDING) hm_ks = now ? now : 1u;          /* stop */
    else { hm_kt = now ? now : 1u; hm_ks = 0; }     /* start (otevre i 6s okno pojistky FIO) */
    hm_sw0 = sw_n;
}
static void x5h_put(const char *b);   /* HM2: radek do BOOTFIX (definice lvfix_m0.inc) */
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
    if (!why || !lvfix_dbgkit || now - drawn < 500u) return;   /* U13: bez debug kitu nic nekreslit */
    drawn = now; hm_n++;
    if (hm_logged != since && !RECORDING) {   /* HM2 (FX554 [M] „HANG A“ bez stopy v logu): 1 radek za epizodu (mimo REC, x5h_put = fio_ok + jen debug kit) */
        static char hb[240]; hm_logged = since;
        snprintf(hb, sizeof(hb), "t=%d HM2 HANG %s %d ms od klavesy %d | REC %d lv %d pau %d menu %d rr %d pr %d pl %d | 1x1 REC ok %d ne %d (odmitnuto vc. lupy %d) | x5 %d ds %d zm %d\n",
                 (int)now, why, (int)(now - since), (int)hm_lk, (int)RECORDING, (int)lv, (int)LV_PAUSED, (int)gui_menu_shown(), rr_busy(now), (int)pr_state, (int)ps.on,
                 (int)r0_nok, (int)r0_nno, (int)a1a_nrec, (int)x5_act(), (int)lv_dispsize, (&crop_zm && crop_zm) ? 1 : 0);
        x5h_put(hb); }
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
 * hlidac REC nic (mimo REC), foták nesel vypnout ⇒ baterka; hlidac LVG (wd_step) je s debug kitem jen Log-only. Bezi v ctl_task (50 ms, nezavisle na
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
typedef struct { uint32_t t, ch4st, ch4p, ch4sz, r6804; uint16_t sw, full; uint8_t menu, gm, lvp, fz, lcd, dvd, s13, s14, r13, r14, m18, c13, c14; uint32_t p13, p14, h18; uint16_t lmax; } ht_t;   /* FX36: + lcd, dvd za s; FX37: + 0x13/0x14 stoji za s, ukazatel 0x13 */
static ht_t ht[HT_N]; static volatile uint32_t ht_n = 0;
static void hm_lv_step(uint32_t now)
{
    static uint32_t t1 = 0, sw1 = 0, cf1 = 0, hd1 = 0, sws = 0, cfs = 0, hds = 0, drawn = 0, bad_since = 0, dd1 = 0, a1 = 0, c1 = 0;
    if (now - t1 >= 1000u) { sws = sw_n - sw1; cfs = ser_cf - cf1; hds = hd_n - hd1; sw1 = sw_n; cf1 = ser_cf; hd1 = hd_n; t1 = now;
        ht_t *e = &ht[ht_n % HT_N]; ht_n++;   /* CL8 */
        e->t = now; e->ch4st = MEM(0xC0F04400u); e->ch4p = MEM(0xC0F04408u); e->ch4sz = MEM(0xC0F04410u); e->r6804 = (uint32_t)shamem_read(0xC0F06804u);
        e->sw = (uint16_t)sws; e->full = (uint16_t)cfs; e->menu = (uint8_t)gui_menu_shown(); e->gm = (uint8_t)MEM(0x26574u);   /* CURRENT_GUI_MODE (platform/5D3.123/consts.h, RAM Canonu) */
        e->lvp = (uint8_t)((lv ? 1 : 0) | (LV_PAUSED ? 2 : 0) | (RECORDING ? 4 : 0)); e->fz = (uint8_t)(wd_frozen | (fz_half << 1));   /* T2v7: 8 = lcd se meri (jen DIAG) */
        e->lcd = 0; e->dvd = (uint8_t)(fx36_dvd - dd1); dd1 = fx36_dvd;   /* FX36 */
        e->s13 = (uint8_t)(fx37_s13 - a1); e->s14 = (uint8_t)(fx37_s14 - c1); a1 = fx37_s13; c1 = fx37_s14; e->p13 = MEM(0xC0F26308u);   /* FX37 */
        pyr_rep_s = e->s13;   /* FX56: kriterium zdravi */
        if (pyr_rep_s > PYR_REP_MAX && !RECORDING && !rr_saving(now)) pyr_bad_s++; else pyr_bad_s = 0;   /* FX64: ne za REC / ukladani po REC */
        if (DBG(DBG_SHREK) && is13_cache && fx42_n > FX42_N) {   /* FX63: snimek kruhu zdravy (pyramida 0/s po >= 25 s) a prvni laggy */
            int k = (pyr_rep_s > PYR_REP_MAX) ? 1 : (pyr_rep_s == 0 && ht_n > 25u) ? 0 : -1;
            if (k >= 0 && !(fx63_have & (1u << k))) { uint32_t n0 = fx42_n; for (uint32_t i = 0; i < FX42_N; i++) fx63_d[k][i] = fx42_r[(n0 + i) % FX42_N]; fx63_t[k] = now; fx63_have |= 1u << k; } }
        e->r13 = 0; e->r14 = 0; e->m18 = 0; e->c13 = 0; e->c14 = 0;   /* FX38/FX38b: citace bez zapisovatele pryc (UK24) */
        e->lmax = 0;   /* FX55: lat_smax_s bez zapisovatele pryc (UK24) */
        e->p14 = MEM(0xC0F26408u); e->h18 = MEM(0xC0F26808u); }   /* FX38 */   /* CL10: bit0 cely, bit1 horni, bit2 spodni */
    uint32_t rl_age = rl_beat ? now - rl_beat : 0;
    int scope = lvfix_on && lv && !RECORDING && !LV_PAUSED && !gui_menu_shown() && !ps.on && !ser_on && !bs_active && lv_dispsize == 1;
    int bad = scope && (sws == 0u || cfs * 2u < sws || wd_frozen || fz_half || rl_age >= 3000u);   /* CL10: i pul obrazu */
    if (!bad) { bad_since = 0; if (hd_since) { hd_since = 0; hd_log = 0; if (hd_shown && !gui_menu_shown()) bmp_fill(COLOR_EMPTY, 0, 60, 720, 150); hd_shown = 0; } return; }
    if (!bad_since) bad_since = now ? now : 1u;
    if (now - bad_since < 3000u) return;
    if (!hd_since) hd_since = bad_since;
    if (now - drawn < 500u) return;
    drawn = now; hd_shown = DBG(DBG_OSD) ? 1 : 0;   /* LVG0 (R11 28.10.): text „LV FREEZE“ jen s debug kitem (On-screen stats), driv i v release */
    uint32_t dev = MEM(0x39960u + 4u), s50 = 0xFFu, s4c = 0xFFu;
    if (dev >= 0x1000u && dev < 0x20000000u) { s50 = MEM(dev + 0x50u); s4c = MEM(dev + 0x4Cu); }
    char d[64]; int n = 0; d[0] = 0;
    if (wd_have) for (int i = 0; i < WD_NR && n < 48; i++) { uint32_t v = (uint32_t)shamem_read(wd_reg[i]);
        if (v != wd_good[i]) n += snprintf(d + n, sizeof(d) - n, " %x:%x", (unsigned)(wd_reg[i] & 0xFFFFFu), (unsigned)v); }
    snprintf(hd_line[0], sizeof(hd_line[0]), "%s LV FREEZE %ds rl %dms lb %d/%d", LVFIX_BUILD, (int)((now - hd_since) / 1000u), (int)rl_age, (int)lb_ph, (int)lb_n);
    snprintf(hd_line[1], sizeof(hd_line[1]), "sw/s %d full/s %d hd/s %d rows %d fz %d half %d", (int)sws, (int)cfs, (int)hds, (int)dv_lastrows, (int)wd_frozen, (int)fz_half);
    snprintf(hd_line[2], sizeof(hd_line[2]), "lvg %d have %d n %d why %d bad %d | pr %d", lvg_eff(), (int)wd_have, (int)wd_n, (int)wd_why, (int)wd_badrun, (int)pr_state);
    snprintf(hd_line[3], sizeof(hd_line[3]), "ch4 %x p %x sz %x 0A %x 6804 %x SD %x/%x", (unsigned)MEM(0xC0F04400u), (unsigned)MEM(0xC0F04408u), (unsigned)MEM(0xC0F04410u),
             (unsigned)MEM(0xC0F04A08u), (unsigned)shamem_read(0xC0F06804u), (unsigned)s50, (unsigned)s4c);
    snprintf(hd_line[4], sizeof(hd_line[4]), "diff%s", wd_have ? (n ? d : " none") : " (wd not learned)");
    int fnt = FONT(FONT_MED, COLOR_WHITE, COLOR_BLACK);
    if (hd_shown) for (int k = 0; k < 5; k++) bmp_printf(fnt, 0, 60 + 24 * k, "%s            ", hd_line[k]);
}
/* ═══ API PRO lvplay (prehravac MLV, samostatny modul od 05.10.) — lvfix_api.h ═══════════════════════════════════════════
 * Prehravac ridi sezeni pres tyto funkce; lvfix o nem vi jen pres ps (stav) a cl (tick, release, log). */
/* AB1 (31.10.2026) — RECON „pomaleho Canon sezeni“ (typ B, research_2026_10_24_aabb): PASIVNI, 0 paka, jen za debug kitem (lvdbg). Canon STOP→START je v nekterych bootech o 0,15–0,35 ms
 * pomalejsi (DMA beze zmeny), pricina neznama (H1 ISR, H2 uklohy/cache, H3 rozlozeni kodu v cache, H4 pamet). Kazdy vzorek (rl_task, mimo REC/menu/prehravac, po >= 6 s nepretrzitem LV,
 * 15 s mezi vzorky, max 40/boot) zmeri: CPU smycku s cli (cista rychlost) a bez cli (+ISR = H1), cteni cached 4 kB (H2/H3), nekesovane (H4), 300 volani funkce modulu (H3) — 7 pokusu,
 * min/med/max us; k tomu z poslednich plne zaznamenanych vterin LV: pyramida/s, okno max, sw, full, fz, teplotu. Jednou otisk: adresy kodu/dat modulu (H3: ruzne mezi boty?), pamet.
 * RC2 (01.11.): sondy CPU/ISR/cache/pamet ODSTRANENY — 10 bootu [M] identicke i v nejhorsim sezeni (H1/H2/H4 ❌), navic cli ~75 us v testovaci sade; zustava otisk + K1–K4 + s-1. */
static volatile uint32_t ab1_n = 0, ab1_since = 0, ab1_last = 0, ab1_fp = 0;
extern int efic_temp;
extern const struct lvplay_tapi *lvplay_get_tapi(int ver) __attribute__((weak));
/* AB1b (31.10., Ghidra agent research_2026_10_31_slow_session): cisty POMOCNY CTENI Canon RAM (zadny hook, zadny zapis), akumulace mezi vzorky AB1 (~10×/s, rl_task):
 * K1 = popcount(ctx+0x2C) = historie preskoku alokace sady v FF16C1F4 [R] (dobry <= 1, mirny 1–6, AABB ~16, AAAA 28–32); K2 = ctx+0x38/+0x3C/+0x30;
 * K3 = delta MEM(S+0xCC)/s, S = MEM(0x25E50) (dobry ~24/s, AABB ~12/s, AAAA ~0–3/s); K4 = MEM(MEM(0x25EC0+0x40)+8) (DOF preview; ocekavano 0) + delta MEM(0x25EF4)/s (VD ~24/s).
 * ctx z tabulky 0x5670C (evf_ctx_find). Ukazatele se pred ctenim overuji (rozsah 0x1000..0x1FFFFFFF, zarovnani) — cteni CPU-zapsane RAM beznym MEM (ne necache alias: dirty radky). */
static volatile uint32_t ab1_kn = 0, ab1_ksum = 0, ab1_kmax = 0, ab1_klast = 0, ab1_kor = 0, ab1_kt = 0, ab1_kt3 = 0, ab1_k3 = 0, ab1_k3p = 0, ab1_k4vd = 0, ab1_k4p = 0, ab1_k38 = 0, ab1_k3c = 0, ab1_k30 = 0, ab1_kdof = 0, ab1_kctx = 0;
static inline int ab1_pok(uint32_t p) { return p >= 0x1000u && p < 0x1FFFFF00u && !(p & 3u); }
static void ab1_acc(uint32_t now)
{
    if ((int32_t)(now - ab1_kt) < 100) return;
    ab1_kt = now | 1u;
    const uint32_t c = evf_ctx_find(); ab1_kctx = c;
    if (ab1_pok(c) && ab1_pok(c + 0x40u)) {
        const uint32_t h = MEM(c + 0x2Cu); uint32_t pc = 0, v = h; while (v) { pc += v & 1u; v >>= 1; }
        ab1_kn++; ab1_ksum += pc; if (pc > ab1_kmax) ab1_kmax = pc; ab1_klast = h; ab1_kor |= h;
        ab1_k38 = MEM(c + 0x38u); ab1_k3c = MEM(c + 0x3Cu); ab1_k30 = MEM(c + 0x30u);
    }
    if ((int32_t)(now - ab1_kt3) >= 1000) {   /* K3 / K4 delty za ~1 s */
        const uint32_t dt = now - ab1_kt3; const uint32_t S = MEM(0x25E50u);
        if (ab1_kt3 && ab1_pok(S) && ab1_pok(S + 0xCCu)) { const uint32_t v = MEM(S + 0xCCu); ab1_k3 = (v - ab1_k3p) * 1000u / (dt ? dt : 1u); ab1_k3p = v; }
        else if (ab1_pok(S) && ab1_pok(S + 0xCCu)) ab1_k3p = MEM(S + 0xCCu);
        { const uint32_t v = MEM(0x25EF4u); if (ab1_kt3) ab1_k4vd = (v - ab1_k4p) * 1000u / (dt ? dt : 1u); ab1_k4p = v; }
        { const uint32_t p1 = MEM(0x25EC0u + 0x40u); ab1_kdof = (ab1_pok(p1) && ab1_pok(p1 + 8u)) ? MEM(p1 + 8u) : 0xFFFFFFFFu; }
        ab1_kt3 = now | 1u;
    }
}
static int ab1_okf(void)   /* klidne zive 1x3 LV, nic nerozdelane, karta pripravena */
{
    return lvfix_on && lv && !LV_PAUSED && lv_dispsize == 1 && !RECORDING && !gui_menu_shown() && !ps.on && !bs_active && !pr_state && !lb_ph && !FATAL_UP
           && !fx_pwr_ev && !ml_shutdown_requested && fio_ok();
}

/* TS1 (31.10.2026, PASIVNI recon, jen debug kit): [M] 31.10. — tezky stav pyramidy (opakovani snimku ~12/s) se v 1x3 PREPINA UVNITR jednoho sezeni po 30–90 s (342, 89, 371, 255, 99, 17, 12, 388…
 * opakovani / 30 s v boot 2) ⇒ neni to latch pri bootu, BG1/restart nepomaha. Cil: souvisla casova rada PO SEKUNDACH, co se deje ve chvili prepnuti: okno STOP→START (max, PRUMER, pocet > 2,6 ms
 * a > 2,7 ms), pyramida/s, K1 (popcount historie preskoku ctx+0x2C), K3 (SSLT delta/s), teplota (raw efic_temp), priznaky (REC, menu, 1x3 klidne). Zadna paka, zadny hak navic
 * (okno: jen 2 scitani RAM v existujicim hd_start_note). Radky do BOOTFIX po 100 sekundach (jen kdyz ab1_okf), format ‚t_s:max/mean/o26/late/pyr/k1/k3/tmp/fl‘ (fl: 1 REC, 2 menu, 4 klidne 1x3, 8 dispsize 1). */
#define TSR_N 256
typedef struct { uint32_t t; uint16_t om, mean; uint8_t o26, late, pyr, k1, k3, tmp, fl, pad; } tsr_e;
static tsr_e *tsr_r;   /* MEM1: pool */
#define TSR_BUF_SZ 5400
static char *tsr_buf;   /* MEM1: pool */
static void ab1_step(uint32_t now)
{
    if (!lvfix_dbgkit) return;
    const int ok = ab1_okf();
    if (!ok) { ab1_since = 0; return; }
    ab1_acc(now);   /* AB1b: K1–K4 prubezne, jen cteni RAM */
    if (!ab1_since) { ab1_since = now | 1u; return; }
    if ((int32_t)(now - ab1_since) < 6000 || (ab1_last && (int32_t)(now - ab1_last) < 15000) || ab1_n >= 40u) return;
    ab1_last = now | 1u;
    int pyr = -1, lmx = -1, sw = -1, fl = -1, fz = -1;
    { const uint32_t hn = ht_n; if (hn >= 2u) { const ht_t *e = &ht[(hn - 2u) % HT_N]; pyr = e->s13; lmx = e->lmax; sw = e->sw; fl = e->full; fz = e->fz; } }
    FILE *f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT"); if (!f) return;
    char b[700]; int n = 0;
    if (!ab1_fp) {
        ab1_fp = 1;
        n += snprintf(b + n, sizeof(b) - n, "AB1 FP | lvfix kod %x data %x (offset 8k %x %x) | lvplay %x mlv_lite %x crop_rec %x | malloc %d alloc %d\n", (unsigned)(uint32_t)&ab1_acc, (unsigned)(uint32_t)&ab1_kn,
                      (unsigned)((uint32_t)&ab1_acc & 0x1FFFu), (unsigned)((uint32_t)&ab1_kn & 0x1FFFu), &lvplay_get_tapi ? (unsigned)(uint32_t)&lvplay_get_tapi : 0u,
                      &mlvl_ttl[0] ? (unsigned)(uint32_t)&mlvl_ttl[0] : 0u, &crop_preset_index ? (unsigned)(uint32_t)&crop_preset_index : 0u, GetFreeMemForMalloc(), GetFreeMemForAllocateMemory());
        FIO_WriteFile(f, b, n); n = 0;
    }
    n += snprintf(b + n, sizeof(b) - n, "t=%d AB1 n %d 6804 %x | temp raw %d C %d | s-1: pyr %d lmax %d sw %d full %d fz %d | K1 n %d avg10 %d max %d last %x or %x | K2 38 %x 3c %x 30 %x | K3 %d/s | K4 dof %x vd %d/s ctx %x\n",
                  (int)now, (int)ab1_n, (unsigned)shamem_read(0xC0F06804u), (int)efic_temp, (int)efic_temp * 60 / 100 - 65, pyr, lmx, sw, fl, fz,
                  (int)ab1_kn, ab1_kn ? (int)(ab1_ksum * 10u / ab1_kn) : -1, (int)ab1_kmax, (unsigned)ab1_klast, (unsigned)ab1_kor, (unsigned)ab1_k38, (unsigned)ab1_k3c, (unsigned)ab1_k30, (int)ab1_k3, (unsigned)ab1_kdof, (int)ab1_k4vd, (unsigned)ab1_kctx);
    ab1_kn = 0; ab1_ksum = 0; ab1_kmax = 0; ab1_kor = 0;
    if (n > (int)sizeof(b) - 1) n = (int)sizeof(b) - 1;
    FIO_WriteFile(f, b, n); FIO_CloseFile(f);
    ab1_n++;
}
/* RC5 (user 31.10.): Canon focus box ma byt jako v originale; nema se ukazovat jen pri NASEM overlayi (intro, cerny kryt, zmena rozliseni / restart LV, hlaska) — pak se pere s nasim obrazem.
 * Pulka spouste se v tech stavech nepusti ke Canonu (box se nenakresli); ML menu a REC netknuto (menu box nema, v REC ho original nema). Jen priznak + citac (pravidlo 4). */
static volatile uint32_t lvfix_hs_blk = 0;
/* CR86 (FX526; user FX524/FX525: Canon „Creative picture“ problikne pri prepinani klipu v prehravaci; memory research_2026_11_07_creative86 §4) — PASIVNI sonda.
 * Canon dialog GUI 86 jde do BMP jen pres kompozitor pri otevrenem gate MEM(0x32334+0x2C) == 0 a ROM gate nikdy neotevira [R] ⇒ otevira ho ML.
 * (1) Kazde MLEV_REDRAW (-7) v raw cbr: jadro _redraw_do uz probehlo (handle_tricky_canon_calls PRED moduly) a gate vraci na puvodni hodnotu ⇒ stav po = stav pred.
 *     L1 = GUI 86 + menu zavrene + enable nepatchnute + gate zavreny (A: _redraw_do docasne otevrel a kreslil 86), L0 = totez s gate otevrenym (B),
 *     P = 86 a enable patchnuty (Loading xs / Applying cm_ov — chraneno), M = 86 v ML menu, N = jiny GUI rezim; casy poslednich 4 L (ms od zapnuti).
 * (2) kib_ov_tick: GUI 86 + menu zavrene + gate otevreny (B trvale) ⇒ vzorky, nejdelsi beh, posledni cas.
 * Radek BOOTFIX „CR86“ pri zmene L1/L0/FBW (strop 30). Jen cteni RAM (pravidlo 4), po vypinaci nic. */
volatile uint32_t lvfix_cr86[16] = { 0 };   /* 0 L1, 1 L0, 2 P, 3 M, 4 N, 5..8 posledni casy L, 9 FBW vzorku, 10 FBW nejdelsi beh ms, 11 FBW posledni t,
                                             * FX527: 12 PL42 otevreni gate, 13 z toho pri GUI 86 mimo menu, 14 posledni t (13), 15 rezerva */
static uint32_t cr86_li = 0;
#define CR86_GM() (*(volatile int *)0x26574)   /* 5D3 consts.h CURRENT_GUI_MODE (= lvplay PL_GUIMODE, GL12 [M] 86 po cele sezeni) */
int canon_gui_front_buffer_disabled(void);
static unsigned int lvfix_keypress_raw(unsigned int raw)
{
    const struct event *e = (const struct event *)raw;
    if (!e || e->param != -7 || fx_pwr_ev) return 1;   /* jen MLEV_REDRAW (gui-common.h); vse ostatni dal beze zmeny */
    const int gm = CR86_GM(), mn = gui_menu_shown() ? 1 : 0, pt = MEM((uint32_t)&canon_gui_enable_front_buffer) == 0xE12FFF1Eu, fb = canon_gui_front_buffer_disabled();
    const int k = gm != 86 ? 4 : pt ? 2 : mn ? 3 : fb ? 0 : 1;
    lvfix_cr86[k]++;
    if (k <= 1) lvfix_cr86[5u + (cr86_li++ & 3u)] = (uint32_t)get_ms_clock();
    return 1;
}
static unsigned int lvfix_keypress(unsigned int key)   /* PL83 zamek „Saving“ + CL2 hlidac REC; klavesy prehravace resi lvplay (je za lvfix) */
{
    if (ia_on && !ia_key && key) { ia_key = 1; return 0; }   /* alternate intro page: any key ends it (flag only) */
    if (ps.on || (ps.ui_lock && key)) return 1;   /* sezeni / obrazovka Loading prehravace: klavesy patri lvplay */
    {   const int kl = key && !kl_unpress(key) ? kryt_keylock() : 0;   /* KL1: KRYT2 + uvodni obrazovka + a1c */
        if (kl) { if (kl == 1) ky_keys++; kl_eat[kl - 1]++; return 0; } }   /* KRYT2 (user 19:15): za krytu nic nejde kliknout (vc. REC / PLAY / MENU);
                                     * uvolneni tlacitek dal (Canon jinak „drzi“ pulstisk); vypinac sem nechodi (gui-common.c ho pusti pred moduly) */
    if (key == MODULE_KEY_PRESS_HALFSHUTTER && !RECORDING && !gui_menu_shown() && (bs_active || lvfix_a1cover || lb_ph || pr_state || fb_by_bounce || a1t_zb || FATAL_UP)) { lvfix_hs_blk++; return 0; }   /* RC5 */
    if ((key == MODULE_KEY_LV || key == MODULE_KEY_REC) && !gui_menu_shown() && rr_busy((uint32_t)get_ms_clock())) { lvfix_rrs[RRS_NEAT]++; NotifyBox(1200, RR_TEXT); return 0; }   /* PL83/PL84; RR1: citac (lvtest) */
    if ((key == MODULE_KEY_LV || key == MODULE_KEY_REC) && RECORDING) { hm_key(key); return 1; }   /* R0: zastaveni klipu nikdy neblokovat (1x1 i jinde) */
    if (lv && !gui_menu_shown() && is_movie_mode() && &crop_zm && crop_zm && &crop_zm_xreq && lv_dispsize == 10 && key == MODULE_KEY_PRESS_ZOOMIN) {   /* FX180: 10× + lupa ⇒ rovnou cely zaber */
        a1t_zb = 1; a1t_zb_t0 = (uint32_t)get_ms_clock(); crop_zm_xreq = 1; return 0;   /* jen priznaky (pravidlo 4); crop_rec 10× → 5× v pollingu */
    }
    if (lv && !gui_menu_shown() && is_movie_mode() && &crop_zm && crop_zm && (key == MODULE_KEY_LV || key == MODULE_KEY_REC)) { a1a_nrec++; NotifyBox(2000, "3.3K zoom view: exit the zoom to record"); return 0; }   /* FX178: 5×/10× */
    if (lv && !gui_menu_shown() && is_movie_mode() && &crop_cm_norec && crop_cm_norec && (key == MODULE_KEY_LV || key == MODULE_KEY_REC)) {   /* FX191: 1x1; R0: test REC jen Fast/Half + 3.5K Centre, jen CF */
        const char *no = r0_rec_no();
        if (no) { a1a_nrec++; r0_nno++; NotifyBox(3000, "%s", no); return 0; }
        r0_nok++; hm_key(key); return 1;   /* mlv_lite spusti klip; a1 dolu v PREPARING (r0_rec_cbr) */
    }
    if (og2_on && (key == MODULE_KEY_MENU || key == MODULE_KEY_PLAY || key == MODULE_KEY_PRESS_ZOOMIN)) { og2_kreq = 1; if (e3_left > 1u) e3_left = 1u; }   /* OG2: hak STOP dobehne snimek (jen priznaky, pravidlo 4) */
    if (key == MODULE_KEY_PRESS_ZOOMIN && lv && !gui_menu_shown() && !RECORDING && lv_dispsize == 1 && !x5_act() && &lvinfo_zoom_hide) {   /* ZM2: vstup do lupy usera — jen priznaky */
        int x1 = 0, x2 = 720, y1 = 0, y2 = 480; get_movie_cropmarks_rect(&x1, &x2, &y1, &y2);
        zm2_y1 = y1; zm2_y2 = y2; lvinfo_zoom_hide = 1; zm2_t = (uint32_t)get_ms_clock() | 1u; zm2_clr = 1;
    }
    if (lv && !gui_menu_shown() && is_movie_mode() && x5_full(x5_act())) {   /* FX170 I2: „3.3K full“ — jen priznaky (pravidlo 4), cekani a uklid dela automat v rl_task */
        if (key == MODULE_KEY_PRESS_ZOOMIN && lv_dispsize == 5 && &crop_zm_req && &crop_zm && !crop_zm) {   /* FX178: celý záběr ⇒ nativni 5× (crop_rec); klavesa Canonu NEjde */
            a1t_zb = 1; a1t_zb_t0 = (uint32_t)get_ms_clock();   /* FX179: cerno hned od stisku */
            crop_zm_req = 1; a1a_kkey = key; a1a_tk = (uint32_t)get_ms_clock() | 1u; a1a_kreq = 1;
            if (a1e_on) a1e_stop_req();
            return 0;
        }
        if (key == MODULE_KEY_PLAY && a1k_play && &lvplay_takes_play && lvplay_takes_play()) a1k_pn++;   /* FX297: PLAY spolkne lvplay ⇒ LV bezi dal, prehravac se pripoji k bezicimu a1 */
        else if (key == MODULE_KEY_MENU || key == MODULE_KEY_PLAY || key == MODULE_KEY_PRESS_ZOOMIN) {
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
static void api_hw_mode(int kind) { if (a1e_on && hg == &hg_x5) { hr_step = 1; return; } hg = kind == LVM_NAT ? &hg_nat : &hg_13; hr_step = 1; }   /* PLAY1: a1 vlastni hg_x5 (LVM_X5 / konec sezeni v x5 nic nemeni) */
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
static void api_session(int on)   /* sezeni prehravace: HW cesta „serie“ (ser_on), logy do souhrnu lvplay */
{
    if (on) { ser_vi = 0; ser_abort = 0; ser_nv = 1; ser_t_start = (uint32_t)get_ms_clock(); e43_set = 0; hr_step = 1; hr_n = 0; hr_skip = 0; hr_row0 = 0; sp_cl = cl != 0; ser_on = 1; }   /* PL87: e43 nezdedit z minuleho sezeni */
    else { if (hr_n || hr_skip) SP("DC2 sezeni: snimku decimovano %d, mimo RAM (bez decimace) %d\n", (int)hr_n, (int)hr_skip);
           rc72_dec = 0; rc72_leak = 0;
           rb71_chg = 0; rb71_dec = 0; hr_step = 1; ser_on = a1e_on ? 1u : 0u; sp_cl = 0; }   /* PLAY1: a1 (x5) bezi dal ⇒ jeho ser_on nechat */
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
    pa_x5 = 0; pa_keep = 0; pa_set = 0;   /* PLAY1 (RAW pozadavek po vypinaci NEvracet — pravidlo 1) */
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
static uint32_t api_lv_sec(uint32_t k, uint32_t *o, int n)   /* FX74 / T2: sekundovy zaznam LV (kruh ht z hm_lv_step) — diag API lv_sec (lvfix_diag.h) */
{
    uint32_t hn = ht_n;
    if (o && n > 0 && k + 1u < hn && hn - k <= HT_N) {   /* posledni zaznam (hn − 1) se prave muze plnit ⇒ jen starsi */
        const ht_t *e = &ht[k % HT_N];
        const uint32_t v[12] = { e->t, e->sw, e->full, e->lcd, e->s13, 0u, 0u, e->fz, e->lvp, e->r6804, 0u, e->s14 };   /* [10] FX44 epizody zviseni: citac bez zapisovatele pryc (UK24) ⇒ 0 */   /* [5]/[6] HeadError/DeadLine: mereni FX65 odstraneno (UK4) ⇒ 0 */
        for (int i = 0; i < n && i < 12; i++) o[i] = v[i];
    }
    return hn;
}
static void api_dec_diag(uint32_t *o, int n)   /* FX67: posledni dekod — viz lvfix_api.h */
{
    const uint32_t v[10] = { dec_dst, dec_wrch_used, dec_wrp0, dec_wrp, dec_wrr, dec_rdp, dec_rdr, dec_mask, dec_tl_n, dec_tl_us };
    for (int i = 0; i < n && i < 10; i++) o[i] = v[i];
}
/* ═══ PLAY1 (FX271) — prehravac 1x1 v a1 (lvfix_api.h x5_geo / x5_attach / x5_poll) ═══
 * Rozsah cteni RD vuci zdroji (radek 0 = ps.show) z parametru beziciho a1: blok A od r0 (krok st, nb r.), blok B od r0 + db/xb (O4) [K e2_hook_in; E analysis_play1/geom.py]. */
static uint32_t api_x5_geo(uint32_t *o, int n)
{
    if (!pa_en || a1a_st != A1A_ON || !a1e_on || hg != &hg_x5 || e3_done < 2u || !x5a1_xb || fx_pwr_ev) return 0;
    if (pa_keep && pa_set) { for (int i = 0; o && i < n && i < 5; i++) o[i] = pa_g[i]; return pa_set; }   /* za sezeni: snimek z rezervace (RAW VYP) */
    const int32_t r0 = x5a1_r0, st = (int32_t)(x5a1_step ? x5a1_step : 1u), xb = (int32_t)x5a1_xb;
    int32_t hi;
    if (x5_o4(x5a1_wt)) { const int32_t rb = r0 + (int32_t)(o4q->db / (uint32_t)xb); hi = (rb > r0 ? rb : r0) + ((int32_t)o4q->nb - 1) * st + 2; }
    else hi = r0 + ((int32_t)x5a1_rows - 1) * st + 2;   /* +1 r. vypln G8 / cast radku */
    const uint32_t top = r0 < 0 ? (uint32_t)(-r0) + 2u : 0u, bot = hi > 0 ? (uint32_t)hi : 0u;
    const uint32_t v[5] = { (uint32_t)xb, (uint32_t)raw_info.height, (uint32_t)raw_info.width, top, bot };
    for (int i = 0; o && i < n && i < 5; i++) o[i] = v[i];
    return x5a1_wt;
}
static void pa_release(void)   /* PLAY1: konec rezervace — zdroj zivy, RAW pozadavek automatu zpet (z ulohy / rl_task, ne po vypinaci) */
{
    pa_x5 = 0; pa_keep = 0; pa_set = 0;
    if (pa_rawrel) { pa_rawrel = 0; if (!a1a_raw && a1a_st != A1A_OFF && !fx_pwr_ev) { raw_lv_request(); a1a_raw = 1; } }
}
static int api_x5_attach(int on)   /* 1 pripojit, 0 odpojit, −1 = odpojit + zastavit a1 a pockat (≤ 1,5 s; pred Pause/Resume PB6 — LV nesmi zmizet pod nasim smerovanim) */
{
    if (on < 0) {
        pa_release();
        if (a1a_st == A1A_ON) { a1a_kkey = 0; a1a_tk = (uint32_t)get_ms_clock() | 1u; a1a_kreq = 1; }   /* jako klavesa MENU/PLAY (duvod 4): hak dobehne snimek, automat uklidi */
        uint32_t t = (uint32_t)get_ms_clock(); while ((a1a_st == A1A_ON || a1a_st == A1A_STOP) && (uint32_t)get_ms_clock() - t < 1500u) msleep(50);
        SP("PLAY1 a1 ZASTAVENO pred resetem LV: stav %d za %d ms\n", (int)a1a_st, (int)((uint32_t)get_ms_clock() - t));
        return (a1a_st == A1A_ON || a1a_st == A1A_STOP) ? 0 : 1;
    }
    if (!on) {
        if (pa_x5) SP("PLAY1 a1 ODPOJENO po %d ms: snimku a1 ze slotu %d (a1 celkem %d) | a1 mimo ON %d x | dekod x5: STOP x5 podvrzen %d, list bez PACK32 %d / s C0F08090 %d | RD O4 nedojel %d, RD mimo RAM %d, a1 kill %d | FX273 WR dekodu 0x06 %d / 0x21 %d (paka %d) | FX274 kopie R pres ML memcpy %d (paka %d) | PH5 X5HZ %d->%d: kopii pml %d ok %d chyb %d (kod %d) jina brana %d bad %d | t max %d us, > 25 ms %d\n",
                      (int)((uint32_t)get_ms_clock() - pa_t0), (int)pa_n, (int)(e3_done - pa_s[0]), (int)pa_off_n, (int)dec_x5n[0], (int)dec_x5n[1], (int)dec_x5n[2],
                      (int)(o4_unf - pa_s[1]), (int)(x5a1_rd_bad - pa_s[2]), (int)(a1e_nkill - pa_s[3]), (int)pa_wr6n[0], (int)pa_wr6n[1], 0, (int)pa_cpmln, (int)pa_cpml,
                      (int)x5z_p, (int)x5z_q, (int)pz_pml, (int)(x5z_n - pz_s[0]), (int)(x5z_fail - pz_s[1]), (int)pz_err, (int)(x5z_gmis - pz_s[2]), (int)(x5z_bad - pz_s[3]), (int)pz_tmax, (int)pz_slow);
        pa_release(); return 1;
    }
    if (on == 2) {   /* start sezeni: a1 nezastavovat kvuli ps.on; RAW automatu uvolnit (dekoder sdili PACK32 s zivym RAW: C0F37014 = RAW_TYPE pise ML raw_lv_vsync + slr_hook kazdy snimek [K SER7, ML raw.c]) */
        if (RECORDING || !api_x5_geo(pa_g, 5)) return 0;
        pa_set = x5a1_wt; pa_keep = 1;
        if (a1a_raw) { raw_lv_release(); a1a_raw = 0; pa_rawrel = 1; }
        SP("PLAY1 a1 REZERVACE: sada %d, RAW automatu uvolnen %d (ch4 %d)\n", (int)pa_set, (int)pa_rawrel, (int)(MEM(0xC0F04400u) & 1u));
        return 1; }
    uint32_t g[5] = { 0 };
    if (RECORDING || !api_x5_geo(g, 5)) return 0;
    pa_n = 0; pa_off_t = 0; pa_off_n = 0; pa_t0 = (uint32_t)get_ms_clock(); dec_x5n[0] = dec_x5n[1] = dec_x5n[2] = 0; pa_wr6n[0] = pa_wr6n[1] = 0; pa_cpmln = 0;
    pa_s[0] = e3_done; pa_s[1] = o4_unf; pa_s[2] = x5a1_rd_bad; pa_s[3] = a1e_nkill;
    pz_s[0] = x5z_n; pz_s[1] = x5z_fail; pz_s[2] = x5z_gmis; pz_s[3] = x5z_bad; pz_tmax = 0; pz_slow = 0; pz_err = 0; pz_pml = 0;   /* PH5 */
    SP("PLAY1 a1 PRIPOJENO: sada %d krok %d r0 %d radku RD %d O4 %d (nb %d db %d) | RAW %dx%d roztec %d | slot: nad radkem 0 %d r., od radku 0 %d r. | B0 %d | a1 snimku %d | FX297 PLAY bez stopu a1 %d (paka %d), a1 startu %d | PH5 X5HZ kopie %d->%d (q 0 = bez zoomu) brana %x C0F04010 %x\n",
       (int)x5a1_wt, (int)x5a1_step, (int)x5a1_r0, (int)x5a1_rows, (int)x5_o4(x5a1_wt), (int)o4q->nb, (int)o4q->db, (int)g[2], (int)g[1], (int)g[0], (int)g[3], (int)g[4], (int)a1t_b0, (int)e3_done, (int)a1k_pn, (int)a1k_play, (int)a1a_non,
       (int)x5z_p, (int)x5z_q, (unsigned)x5z_gate, (unsigned)shamem_read(0xC0F04010u));
    pa_x5 = 1; pa_keep = 1; return 1;
}
static int api_x5_poll(uint32_t now)   /* ~po 20 ms z dekoderu lvplay; 1 = konec */
{
    if (!pa_x5 || ps.shut || ps.quit || fx_pwr_ev) return 1;
    if (a1a_st == A1A_ON && a1e_on) { pa_off_t = 0; return 0; }
    if (!pa_off_t) { pa_off_t = now | 1u; pa_off_n++; }
    return (now - pa_off_t > 4000u) ? 1 : 0;   /* a1 nebezi 4 s (restart a1 po preruseni ~1–2 s [M FX170]) ⇒ konec */
}
static const struct lvfix_api lvfix_api_v1 = {
    .ver = LVFIX_API_VER, .ps = &ps, .set_client = api_set_client,
    .fire_on = api_fire_on, .fire_cfg = api_fire_cfg, .tgt13 = api_tgt13, .armed = api_armed, .healthy = api_healthy, .hivt_ready = api_hivt_ready,
    .fire_stats = api_fire_stats, .fb_bounce = api_fb_bounce, .lv_bounce = lvg_api_bounce, .bars_burst = bars_burst, .fio_ok = api_fio_ok,
    .hw_mode = api_hw_mode, .nat_enter = api_nat_enter, .nat_H = api_nat_H, .nat_report = api_nat_report, .session = api_session,
    .stream_begin = api_stream_begin, .stream_poll = ser_var_poll, .stream_end = ser_var_end,
    .hw_status = api_hw_status, .hw_finish_soon = api_hw_finish_soon, .hw_emergency = ser_emergency, .hw_fast_stop = api_hw_fast_stop,
    .lv_check = ser_check, .lv_reinit = ser_bounce, .dec_live = ser_dec_live, .dec_paused = api_dec_paused,
    .hw_rd = api_hw_rd, .fire_mode = api_fire_mode, .dec_diag = api_dec_diag,
    .x5_geo = api_x5_geo, .x5_attach = api_x5_attach, .x5_poll = api_x5_poll,   /* PLAY1 */
};
const struct lvfix_api *lvfix_get_api(int ver) { return ver == LVFIX_API_VER && !lvfix_blocked ? &lvfix_api_v1 : 0; }
static void edo_hook(uint32_t *regs, uint32_t *stack, uint32_t pc);
static uint32_t e7_tv = 0, e7_post = 0;   /* PLAY7 */
/* PL37: PAD RscMgr Memory.c:568 = prepsana hlavicka haldy ExMem1 po konci LV (Add) — report /ml_5d/REPORT_FIRE_PAMET.md.
 * (a) HLIDAC HALD (jen cte): podpis +0x28 == MEM(MEM(0x24D3C)+4); ExMem1 U0–U3 jen pri lv==0, mlv_lite haldy vzdy; neshoda po shode
 *     ⇒ pipnuti + ML/LOGS/HEAPBAD.TXT (16 slov hlavicky + ukazatele kanalu 04/0A/13/14/15/18) — obsah prozradi pachatele.
 * (b) T3 DMA STRAZ: hacek AddExMem1UnitToShootMemoryObject 0xFF1FA244 (RscMgr, pred vznikem haldy) ⇒ AbortEDmac kanalu s ukazatelem
 *     v 0x4AE00000–0x55000000, kratke cekani bez msleep (≤5 ms). */
/* FX279 (FX278 [M] 20.10.: ERR70 RscMgr Memory.c:568 pri prechodu 1x3 → 1x1 z prehravace; strazce nikdy nebezel): stráž ZAPNUTA, po vypinaci nic (pravidlo 1),
 * kazde Add 1 radek do BOOTFIX z rl_task (kanaly, ktere jeste bezely do ExMem1 = pachatel). */
static int dg_ret = -99; static volatile uint32_t dg_last_lo = 0, dg_last_hi = 0, dg_last_n = 0;   /* UK5: DMA straz vzdy (drive paka dg_on 1) */
static volatile uint32_t dg_calls = 0, dg_aborts = 0, dg_mask_lo = 0, dg_mask_hi = 0, dg_wait_max = 0;
/* DG1 (FX559, 08.11.2026; memory project_err70_po_REC_dma_straz_ch6_2026_11_08 + research_2026_11_08_err70_dmastraz/SYNTEZA.md):
 * [M] vsechny 3 ERR70 hAbortSem EekoSsrawToYuvLvPath.c:617 (FX400, FX428, FX558) mely pri Add bezici CANON kanal 6 (EEKO develop v x5 = g_state2+0x4C,
 * FencingMan 0xFF0FDF60 [K ROM]) a straz ho abortovala; EEKO pri ruseni jobu (FUN_01E15886) ceka i na jeho bit ⇒ odpoved 0x30f neprisla ⇒ assert.
 * V 1005 Add z 50 sezeni jinak jen ch4 (822×) nebo nic (179×). ⇒ abortovat JEN NASE kanaly; Canonovy LV kanaly (i ty, ktere lvfix pro FIRE jen
 * preprogramuje: 0x0A/0x0B/0x12/0x18/8/9/0x13/0x14) zastavuje Canon pri konci LV sam. Cizi bezici kanal do ExMem1 se jen zapise do radku PL37. */
static volatile uint32_t dg_last_lv = 0, dg_last_flo = 0, dg_last_fhi = 0, dg_last_rlo = 0, dg_last_rhi = 0, dg_f6p = 0, dg_fn = 0;   /* DG1: lv v haku, cizi nechane, cizi bezi po cekani, ukazatel ch6, Add s cizim */
static uint32_t edm_base(uint32_t ch) { return (ch >> 4 == 0 ? 0xC0F04000u : ch >> 4 == 1 ? 0xC0F26000u : 0xC0F30000u) + ((ch & 0xFu) << 8); }
static inline int dg_inrange(uint32_t p) { p &= 0x3FFFFFFFu; return p >= 0x0AE00000u && p < 0x15000000u; }
static inline int dg_ours(uint32_t ch)   /* DG1: kanaly, ktere programuje nase kod (ML jadro, lvfix, mlv_lite pres ML memcpy) */
{
    switch (ch) {
        case 0x04u:              /* RAW slurp (ML edmac_raw_slurp, lvfix ES/ES2) — puvodni pachatel Memory.c:568 (FX278) */
        case 0x11u: case 0x19u:  /* ML edmac_memcpy zapis / cteni (5D3: src/edmac-memcpy.c) — lvfix x5cp, mlv_lite */
        case 0x1Du: case 0x21u:  /* lvfix vlastni kopie R5_RCH / R5_WCH, zapis dekodu prehravace */
        case 0x2Au: case 0x2Bu:  /* lvfix E18_CH, cteni dekodu prehravace */
            return 1;
    }
    return 0;
}
static void dg_hook(uint32_t *regs, uint32_t *stack, uint32_t pc)
{
    dg_calls++;
    if (fx_pwr_ev) return;   /* FX279: po vypinaci nic */
    DIAG_EV(LVFIX_EV_DGSNAP, 0);   /* RC70 (FX701): snimek ch6 + kanaly developu PRED nasim abortem = kit (jen cteni; bez kitu nic) */
    dg_last_lv = lv ? 1u : 0u;
    uint32_t lo = 0, hi = 0, na = 0, flo = 0, fhi = 0;
    for (uint32_t ch = 0; ch < 0x30u; ch++) {
        const uint32_t b = edm_base(ch);
        if (!(MEM(b) & 1u) || !dg_inrange(MEM(b + 8u))) continue;
        if (dg_ours(ch)) { AbortEDmac(ch); dg_aborts++; na++; if (ch < 32u) lo |= 1u << ch; else hi |= 1u << (ch - 32u); }
        else { if (ch < 32u) flo |= 1u << ch; else fhi |= 1u << (ch - 32u); if (ch == 6u) dg_f6p = MEM(b + 8u); }   /* DG1: cizi nechat */
    }
    dg_mask_lo |= lo; dg_mask_hi |= hi; dg_last_lo = lo; dg_last_hi = hi; dg_last_n = na;
    dg_last_flo = flo; dg_last_fhi = fhi; if (flo | fhi) dg_fn++;
    uint32_t t0 = (uint32_t)get_us_clock(), busy = (lo | hi) ? 1u : 0u;   /* DG1: cekat jen na nase */
    while (busy && (uint32_t)get_us_clock() - t0 < 5000u) { busy = 0; for (uint32_t ch = 0; ch < 0x30u; ch++) { const uint32_t b = edm_base(ch); if (dg_ours(ch) && (MEM(b) & 1u) && dg_inrange(MEM(b + 8u))) { busy = 1; break; } } }
    uint32_t w = (uint32_t)get_us_clock() - t0; if (w > dg_wait_max) dg_wait_max = w;
    uint32_t rlo = 0, rhi = 0;   /* DG1: ktere cizi po cekani jeste bezi (jen cteni stavu) */
    for (uint32_t ch = 0; ch < 0x30u && (flo | fhi); ch++) { const uint32_t m = ch < 32u ? (flo & (1u << ch)) : (fhi & (1u << (ch - 32u))); if (m && (MEM(edm_base(ch)) & 1u)) { if (ch < 32u) rlo |= m; else rhi |= m; } }
    dg_last_rlo = rlo; dg_last_rhi = rhi;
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
            if (f) { char b[640]; int n = snprintf(b, sizeof(b), "HALDA %x PREPSANA t=%d lv=%d podpis %x | hlavicka:", (unsigned)hw_heads[i], (int)now, (int)hw_bad_lv, (unsigned)sig);
                     for (int k = 0; k < 16; k++) n += snprintf(b + n, sizeof(b) - n, " %x", (unsigned)MEM(hw_heads[i] + 4u * (uint32_t)k));
                     static const uint32_t chs[6] = { 0x04u, 0x0Au, 0x13u, 0x14u, 0x15u, 0x18u };
                     n += snprintf(b + n, sizeof(b) - n, "\nkanaly (ch bezi ptr):");
                     for (int k = 0; k < 6; k++) { uint32_t bb = edm_base(chs[k]); n += snprintf(b + n, sizeof(b) - n, " %x:%d:%x", (unsigned)chs[k], (int)(MEM(bb) & 1u), (unsigned)MEM(bb + 8u)); }
                     n += snprintf(b + n, sizeof(b) - n, "\n"); FIO_WriteFile(f, b, n); FIO_CloseFile(f); }
            if (lvfix_dbgkit) beep_times(3);   /* UK0 (AUDIT 11.11.): v prod nepipat (zadna hlaska, log nevznika) */
        }
        hw_ok[i] = 0;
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
/* UK1: volby a paky lvfix v JEDNE tabulce (KONFIG segment CFG/PAKY i diag API cfg) — nova paka = 1 radek zde */
static const struct lvfix_cfg_item uk_cfg_tab[] = {
    { "on39", &lvfix_cfg, 1 }, { "eekocrop", &eekocrop_cfg, 1 }, { "fit169", &fit169, 1 }, { "reclines", &rl_on, 1 }, { "cbars", &cbars_mode, 1 },
    { "bootscr", &bs_on, 1 },
    { "vl", (const volatile int *)&vl_on, 0 },
    { "lvg2", (const volatile int *)&lvg2_on, 0 }, { "kit", &lvfix_dbgkit, 0 },
    { "zb_gate", &lvfix_zb_gate, 0 }, { "lvg_stress", &lvfix_lvg_stress, 0 },   /* ZB3 brana x1 (vychozi 1), ZBS test-only (vychozi 0) */
};
 
/* PL57: geometrie pruhu po prvnim nalezu (konec horniho / zacatek dolniho) ⇒ hlidat i castecne prekresleni */

#include "lvfix_m0.inc"   /* M0 pasivni zaznamnik rezimu (06.10.) */
#include "lvfix_og.inc"   /* OG2: nahled open gate / anam. fullres z RAM (29.10.) */
/* ═══ HD1 (28.10.2026, R10 A5) — PASIVNI RECON EXTERNIHO VYSTUPU pro pozdejsi test s monitorem: radek HDMI1 do BOOTFIX ═══════════════════
 * Jen cteni: property vystupu, stav EEKO (necache alias), aktivni radek te2, zobrazovane buffery *(*(0x24758 + 0/4) + 4), vram_lv, adresy zapisovacich
 * EDMAC (ktery kanal se hybe = kanal HDMI; ch5 = LCD), citace H1/LAD/pruhu/bounce, volna pamet. Zapis jen fio_append (Log to card + fio_ok: ne za REC,
 * ne 6 s po klavese REC, ne po vypinaci); rl_task po vypinaci spi. Kdy: 1× 10 s po 1. startu LV (reference, i na LCD), 2 s po udalosti vystupu
 * (pripojeni / odpojeni / kod / zrcadleni) a dokud je externi vystup aktivni 1×/10 s; strop HO1_MAX radku za zapnuti. */
#define HO1_MAX 150u   /* HV2: 40 ⇒ FX488 log uriznut po 377 s */
static uint32_t ho1_ea[14];   /* adresy zapisovacich EDMAC ch 0–6 (C0F04x08) a 0x10–0x16 (C0F26x08) pri poslednim vzorku */
static volatile uint32_t ho1_n = 0, ho1_mv = 0, ho1_evl = 0, ho1_evt = 0, ho1_last = 0, ho1_lv0 = 0, ho1_ref = 0, ho1_s = 0;
static uint32_t ho1_disp(uint32_t a) { const uint32_t p = MEM(a); return (p >= 0x1000u && p < 0x20000000u && !(p & 3u)) ? MEM(p + 4u) : 0u; }   /* zobrazovany buffer (consts.h 5D3) */
static void lvg2_tick(uint32_t now)   /* LVG2: viz komentar u deklarace (log-only) */
{
    static uint32_t t_last = 0, hash_last = 0, addr_last = 0, since = 0;
    if (!lvg2_on || !lvfix_dbgkit) return;   /* UK0 (AUDIT 11.11.): sonda jen s debug kitem (vystup jen do logu kitu) */
    if (!lv || LV_PAUSED || fx_pwr_ev || gui_menu_shown()) { since = 0; t_last = 0; return; }   /* menu / pauza / vypinac = nehodnotit */
    if (t_last && (uint32_t)(now - t_last) < 100u) return;
    t_last = now ? now : 1u;
    const uint32_t a = ho1_disp(0x24758u + (ho_ext ? 4u : 0u));
    if (!a) { since = 0; lvg2_noaddr++; return; }
    const volatile uint32_t *q = (const volatile uint32_t *)((a & 0x1FFFFFFFu) | 0x40000000u);
    uint32_t h = 2166136261u;
    for (uint32_t i = 0; i < 64u; i++) h = (h ^ q[i * 977u]) * 16777619u;   /* 64 vzorku rozptylenych po bufferu (64 × 977 slov < 250 kB) */
    lvg2_n++;
    if (a == addr_last && h == hash_last) {
        if (!since) since = t_last;
        const uint32_t d = (uint32_t)(now - since);
        if (d > lvg2_max) { lvg2_max = d; lvg2_last_w = x5_act(); lvg2_last_rec = RECORDING ? 1u : 0u; lvg2_last_t = now; }
    } else {
        if (since) { const uint32_t d = (uint32_t)(now - since); if (d >= 1000u) { lvg2_ge1s++; lvg2_last_ms = d; } }
        since = 0;
    }
    addr_last = a; hash_last = h;
}
static volatile uint32_t h2_lat = 0;   /* pocet zachyceni volby */
/* PH2 (06.11., FX504 [M]: boot v 1x3 16:9 Fill (D0 3) ⇒ prepnuti na 2.46 (D0 0) ⇒ HDMI2 „top3 1“ dal 50 s ⇒ prehravac vypnul RAW ⇒ h2_bad ⇒ FIRE pryc (FX40 duvod 1
 * 313 ms po startu sezeni) ⇒ „LV neni pripraveno 15 s“): h3_t3 se nastavoval pri zapisu sady s topologii 3 a nuloval jen v h2_restore ⇒ zustal 1 i po prepsani
 * na topologii 0 (h2_canvas / h4_park pisi nativni okno 0,100,1920,1080). Pravidlo HV3 chrani okno NV12/H.264 ⇒ rozhoduje topologie PRAVE zapsana v HDMI radcich. */
static uint32_t h3_t3_now(void)
{
    for (uint32_t k = 0; k < h2_n; k++) if (h2_row_j(h2_rw[k]) < 2u && MEM(h2_rw[k] + 0xD0u) == 3u) return 1u;
    return 0u;
}
static void h2_tick(void)   /* ho1_tick (rl_task 10×/s): volbu prevzit, jen kdyz neni nic pripraveno (te2p_n 0: FIRE vypnuty / jiny rezim / po startu) ⇒
                            * HDMI radky vznikaji a vraceji se jen spolu s pripravou / navratem FIRE (nikdy FIRE bez HDMI radku pri h2_on) */
{
    const int c = &crop_mood_hdmi2 ? crop_mood_hdmi2() : 0;
    const uint32_t q = (c == 1 || c == 2) ? 1u : 0u, f = (c == 2) ? 1u : 0u;   /* HV4: 2 = Fill width (H2 + orezy (1,0) pres 1920) */
    if ((q != h2_on || f != h4_on) && !RECORDING && !te2p_n) { h2_on = q; h4_on = f; h4_req = f; h2_lat++; h2_bad = 0; }
    else if (q && h2_on) h4_req = f;   /* HV5: Same as LCD ↔ Fill width za behu — provede ctl_apply (ctl_task); Native ↔ H2 dal jen bez pripravy (restart) */
    h3_t3 = h3_t3_now();   /* PH2: stav radku, ne „od pripravy“ (log HDMI2 „top3“ tataz hodnota) */
    if (h3_t3 && h2_n && !RECORDING && !h3_raw()) { if (h3_t3_ok()) h3_hold_n++; else { h2_bad = 1; h3_noraw++; } }   /* PH3: vyjimka prehravace (lvfix_raw_hold) */   /* HV3: RAW video OFF s topologii 3 (okno sdili NV12/H.264) ⇒ H1 (FIRE na HDMI pryc, navrat te2) */
}
/* H2 — radek HDMI2 (spolu s HDMI1): volba, citace pripravy, pomery platna HDMI radku (pred → po), aktivni radek, vystupni EDMAC platna (ch 0 [M LCD B1464])
 * a LCD (ch 5), jas Y zobrazovaneho HDMI bufferu ve 3 bodech (obraz / pas pod obrazem / levy sloupec) — jen cteni DRAM, adresa overena (rozsah, zarovnani). */
static uint32_t h2_y(uint32_t buf, uint32_t x, uint32_t y)   /* Y (UYVY) pixelu bufferu 1920×1080 pres necache alias; 0xFFFF = neplatna adresa */
{
    const uint32_t a = buf & ~0x40000000u;
    if (a < 0x1000u || (a & 3u) || a + 1920u * 1080u * 2u > 0x20000000u) return 0xFFFFu;
    return *(volatile uint8_t *)(((a + (y * 1920u + x) * 2u + 1u)) | 0x40000000u);
}
/* HV1 cerne pasy — stav (logika h2b_tick nize) */
static volatile uint32_t hv2_chg = 0, hv2_tk = 0, hv2_prev = 0;   /* HV2: zmeny konce EDMAC0 (platno HDMI) / tiky — zivy HDMI obraz (okno logu) */
static volatile uint32_t h2b_n = 0, h2b_key = 0xFFFFFFFFu, h2b_done = 0, h2b_skip = 0, h2b_rows = 0;
/* HV4: identita HDMI bufferu pro pasy platna Fill — baze = MEM(C0F04008) (konec EDMAC0 po snimku [M FX490: buf + konec]) − konec sady; vzorek uprostred
 * prenosu neni zarovnany na 0x800 ⇒ zahozen; baze plati po >= 2 shodach. Jen cteni registru EDMAC (ne zamcene bloky). */
#define H4B_N 6u
static uint32_t h4b_a[H4B_N], h4b_c[H4B_N]; static volatile uint32_t h4b_n = 0, h2b_fill = 0xFFFFFFFFu;   /* HV6: posledni cerna pasu (HV3 = slovo Canonu z (1860,1000)) */
/* HV8 (C, user 06.11. FX496 [M]: po startu ve Fill nekolik s v pasech stary „zoomnuty“ nativni obraz — preskoceno 33 ≈ 3,3 s uceni baze (>= 2 shody), hotovo 4
 * az ~10 s (160 r./tik jen ZOBRAZOVANEHO bufferu)) ⇒ pasy VSECH overenych bufferu kazdy tik s casovym stropem H8B_US. Overena baze: ze ZNAMEHO seznamu
 * 4 rotujicich HDMI bufferu 1920×1080 [M FX485 R3, FX490–FX496 EDMAC0] po 1 potvrzeni (konec EDMAC0 − konec sady zarovnany na 0x800, NEBO ukazatel
 * zobrazovaneho bufferu Canonu); mimo seznam jako HV4 (>= 2 shody EDMAC0 A zaroven videna jako zobrazovany buffer). Zapis jen 1920×1080×2 od overene baze. */
static const uint32_t h8b_kn[4] = { 0x0B152000u, 0x15207800u, 0x15617800u, 0x15A27800u };
static uint32_t h4b_d[H4B_N], h8b_cur[H4B_N], h8b_fw[H4B_N];   /* baze videna jako zobrazovany buffer; radek pasu; slovo vyplne (Same as LCD = cerna Canonu) */
static volatile uint32_t h8b_redo = 0;   /* HQ2: prekresleni pasu po nalezu obrazu v pasu */
static volatile uint32_t h8b_t0 = 0, h8b_ms = 0xFFFFFFFFu, h8b_ms_set = 0xFFFFFFFFu, h8b_us = 0, h8b_us_max = 0, h8b_bytes = 0, h8b_nver = 0;
static int h8b_kn_has(uint32_t a) { for (uint32_t i = 0; i < 4u; i++) if (h8b_kn[i] == a) return 1; return 0; }
static void h4b_add(uint32_t a, int disp)   /* a = fyzicka baze (bez 0x40000000) */
{
    for (uint32_t k = 0; k < h4b_n; k++) if (h4b_a[k] == a) { if (disp) h4b_d[k] = 1u; else if (h4b_c[k] < 1000000u) h4b_c[k]++; return; }
    if (disp && !h8b_kn_has(a)) return;   /* zobrazovany buffer mimo seznam sam bazi nezaklada */
    if (h4b_n < H4B_N) { h4b_a[h4b_n] = a; h4b_c[h4b_n] = disp ? 0u : 1u; h4b_d[h4b_n] = disp ? 1u : 0u; h8b_cur[h4b_n] = 0u; h8b_fw[h4b_n] = 0xFFFFFFFFu; h4b_n++; }
}
static void h4b_learn(uint32_t end)
{
    const uint32_t e = MEM(0xC0F04008u) & ~0x40000000u;
    if (e <= end || ((e - end) & 0x7FFu)) return;
    h4b_add(e - end, 0);
}
static int h4b_ver(uint32_t k)
{
    const uint32_t a = h4b_a[k];
    if ((a & 0x7FFu) || a < 0x08000000u || a + 1920u * 1080u * 2u > 0x20000000u) return 0;
    return h8b_kn_has(a) ? (h4b_c[k] >= 1u || h4b_d[k]) : (h4b_c[k] >= 2u && h4b_d[k]);
}
static int h4_tex(uint32_t buf, uint32_t x, uint32_t y)   /* HV4: textura Y = Σ|Y(x+2k+2) − Y(x+2k)| k < 16 (replikace / cerna ⇒ ~0 = mez sirky 2048); −1 neplatne */
{
    if (y >= 1080u || x + 34u > 1920u) return -1;
    int t = 0; uint32_t p = h2_y(buf, x, y);
    if (p == 0xFFFFu) return -1;
    for (uint32_t k = 1; k <= 16u; k++) { const uint32_t q = h2_y(buf, x + 2u * k, y); t += (int)(q > p ? q - p : p - q); p = q; }
    return t;
}
static int h4_edge(uint32_t buf, uint32_t xe, uint32_t y, int right)   /* HV5: textura Y 12 px u okraje platna (uvnitr): vlevo od xe dovnitr, vpravo pred xe */
{
    if (y >= 1080u || xe > 1920u || (right ? xe < 14u : xe + 14u > 1920u)) return -1;
    const uint32_t x0 = right ? xe - 13u : xe;
    int t = 0; uint32_t p = h2_y(buf, x0, y);
    if (p == 0xFFFFu) return -1;
    for (uint32_t k = 1; k <= 12u; k++) { const uint32_t q = h2_y(buf, x0 + k, y); t += (int)(q > p ? q - p : p - q); p = q; }
    return t;
}
static int h4_vrt(uint32_t buf, uint32_t x)   /* HV7: Σ |Y(x,r) − Y(x,r+1)| pres 16 dvojic radku od stredu platna (1,0); −1 neplatne */
{
    if (h3_m[0] == 0xFFu || x >= 1920u || h3_H[0] < 40u) return -1;
    int t = 0;
    const uint32_t y0 = h3_ty[0] + h3_H[0] / 2u - 8u;
    for (uint32_t k = 0; k < 16u; k++) {
        const uint32_t a = h2_y(buf, x, y0 + k), c = h2_y(buf, x, y0 + k + 1u);
        if (a == 0xFFFFu || c == 0xFFFFu) return -1;
        t += (int)(a > c ? a - c : c - a);
    }
    return t;
}
static int h2_line(char *b, int sz, uint32_t now, uint32_t i1, uint32_t j1, uint32_t disp_hdmi)
{
    int n = snprintf(b, sz, "t=%d HDMI2 volba %d (prevzato %d, %dx, bad %d) ext13 %x h2 %d | radky n %d seen %d sub %d miss %d rb %d set %d zaloha %d navrat %d",
                     (int)now, &crop_mood_hdmi2 ? crop_mood_hdmi2() : -1, (int)h2_on, (int)h2_lat, (int)h2_bad, (unsigned)lvfix_ext13, (int)lvfix_h2,
                     (int)h2_n, (int)h2_seen, (int)h2_sub, (int)h2_miss, (int)h2_rb, (int)h2_set, (int)h2_fb, (int)h2_rest);
    for (uint32_t k = 0; k < h2_n && n < sz - 48; k++) {
        const uint32_t rw = h2_rw[k];
        n += snprintf(b + n, sz - n, " | (1,%d) V %d/%d -> %x +08 %d", (int)(((rw & ~0x40000000u) - TE2R_BASE - TE2_LCD_I * 0x488u) / 0xE8u),
                      (int)(h2_pre[k] >> 16), (int)(h2_pre[k] & 0xFFFFu), (unsigned)h2_post[k], (int)MEM(rw + 0x08u));
    }
    if (n < sz - 700) {   /* HV4/HV5: + ~330 znaku */
        n += snprintf(b + n, sz - n, " | HV3 sada %d/%d (FX489 %d, RAW %d, top3 %d, hold %d/%d) cil (1,0) %d,%d %dx%d brana %x (1,1) %d,%d brana %x | 04010 %x (1,0) x %d D0 %d"
                      " | HV2 hist okno %d,%d,%d,%d set %d hdmi %d bad %d maska EEKO %x EDMAC0 zmen %d / %d tiku | HV1 y (1,0) %d (1,1) %d zapsano %d ceka %d pasy bufferu %d/%d hotovo %d radku %d preskoceno %d",
                      (int)h3_m[0], (int)h3_m[1], (int)h3_fb, h3_raw(), (int)h3_t3, (int)lvfix_raw_hold, (int)h3_hold_n, (int)h3_tx[0], (int)h3_ty[0], (int)h3_W[0], (int)h3_H[0], (unsigned)h3_gate[0],
                      (int)h3_tx[1], (int)h3_ty[1], (unsigned)h3_gate[1], (unsigned)shamem_read(0xC0F04010u),
                      (int)MEM((TE2R_BASE + TE2_LCD_I * 0x488u + 0xDCu) | 0x40000000u), (int)MEM((TE2R_BASE + TE2_LCD_I * 0x488u + 0xD0u) | 0x40000000u),
                      (int)hw_now[0], (int)hw_now[1], (int)hw_now[2], (int)hw_now[3], (int)hw_set, (int)hw_hdmi, (int)hw_bad,
                      (unsigned)*(volatile uint32_t *)(0x01E80548u | 0x40000000u), (int)hv2_chg, (int)hv2_tk, (int)MEM((TE2R_BASE + TE2_LCD_I * 0x488u + 0xE0u) | 0x40000000u),
                      (int)MEM((TE2R_BASE + TE2_LCD_I * 0x488u + 0xE8u + 0xE0u) | 0x40000000u), (int)h2y_set, (int)h2y_wait, (int)h2b_n, (int)h4b_n, (int)h2b_done, (int)h2b_rows, (int)h2b_skip);
        hv2_chg = 0; hv2_tk = 0;
        {   const uint32_t r0 = (TE2R_BASE + TE2_LCD_I * 0x488u) | 0x40000000u, ym = h3_m[0] != 0xFFu ? h3_ty[0] + h3_H[0] / 2u : 540u;   /* HV4: radek (1,0), stred platna */
            n += snprintf(b + n, sz - n, " | HV4 fill %d pozad %d zive %d sada %d zaloha %d i1 %d/%d %d/%d okno %d,%d,%d,%d i2 %d/%d %d/%d tx %d zapisu %d mekke %d tvrde %d baze %d cerna %x tex %d %d %d %d",
                          (int)h4_on, (int)h4_req, (int)h4_live, (int)h4_m, (int)h4_fb, (int)MEM(r0 + 0x10u), (int)MEM(r0 + 0x14u), (int)MEM(r0 + 0x18u), (int)MEM(r0 + 0x1Cu),
                          (int)MEM(r0 + 0x58u), (int)MEM(r0 + 0x5Cu), (int)MEM(r0 + 0x60u), (int)MEM(r0 + 0x64u),
                          (int)MEM(r0 + 0x48u), (int)MEM(r0 + 0x4Cu), (int)MEM(r0 + 0x50u), (int)MEM(r0 + 0x54u), (int)h4tx_n, (int)h4tx_w, (int)h4tx_soft, (int)h4tx_hard,
                          (int)h4b_n, (unsigned)h2b_fill, h4_tex(disp_hdmi, 64u, ym), h4_tex(disp_hdmi, 960u, ym), h4_tex(disp_hdmi, 1700u, ym), h4_tex(disp_hdmi, 1880u, ym));
            if (h3_m[0] != 0xFFu) {   /* HV5 sonda okraje (zuby vpravo 2.39 FX492): r. 1/8,3/8,5/8,7/8 platna: textura 12 px uvnitr | Y pasu 4 px vne; vlevo, vpravo */
                const uint32_t xl = h3_tx[0], xr = h3_tx[0] + h3_W[0];
                n += snprintf(b + n, sz - n, " okraj L/P");
                for (uint32_t q = 1; q < 8u; q += 2u) {
                    const uint32_t yy = h3_ty[0] + h3_H[0] * q / 8u;
                    n += snprintf(b + n, sz - n, " %d,%d/%d,%d", h4_edge(disp_hdmi, xl, yy, 0), xl >= 4u ? (int)h2_y(disp_hdmi, xl - 4u, yy) : -1,
                                  h4_edge(disp_hdmi, xr, yy, 1), xr + 4u < 1920u ? (int)h2_y(disp_hdmi, xr + 4u, yy) : -1);
                }
                /* HV7 (pruh vpravo FX494 = data jinych radku za platnym vystupem inst1 ~1908): svisly rozdil Σ pres 16 dvojic radku |Y(x,r) − Y(x,r+1)| vlevo (x0+40)
                 * a vpravo (pravy okraj − 120/40/8); pruh z jinych radku ⇒ vpravo vyrazne vic nez vlevo a nez o 80 px dal (skok) */
                n += snprintf(b + n, sz - n, " vrt L %d P %d %d %d", h4_vrt(disp_hdmi, xl + 40u), h4_vrt(disp_hdmi, xr - 120u), h4_vrt(disp_hdmi, xr - 40u), h4_vrt(disp_hdmi, xr - 8u));
            } }
        if (n < sz - 420) {   /* HV8: posun vstupu (paka, hak, citace, pre → post, readback vstupniho EDMAC C0F04808 = konec cteni) + rychle pasy */
            const uint32_t ia = MEM(0xC0F04808u), iv = MEM(0xC0F04810u), isz = (((iv >> 16) & 0x7FFFu) + 1u) * (iv & 0xFFFFu);
            n += snprintf(b + n, sz - n, " | HV8 hak %d seen %d sub %d rej %d posun %d B sada %d zmen %d pre %x post %x A %x B %x | vstup C0F04808 %x vel %x zacatek %x"
                          " | orez (1,0) %d (log %d zap %d) | pasy %d ms od sady %d ms tik %d/%d us %d B redo %d baze %x %x %x %x %x %x",
                          (int)hv8_ret, (int)hv8_seen, (int)hv8_sub, (int)hv8_rej, (int)hv8_add, (int)hv8_m, (int)hv8_chg, (unsigned)hv8_pre, (unsigned)hv8_post,
                          (unsigned)hv8_a0, (unsigned)hv8_a1, (unsigned)ia, (unsigned)iv, (unsigned)(ia - isz),
                          (int)MEM((TE2R_BASE + TE2_LCD_I * 0x488u + 0x20u) | 0x40000000u), (int)hv8_x0l, (int)hv8_x0w,
                          (int)h8b_ms, (int)h8b_ms_set, (int)h8b_us, (int)h8b_us_max, (int)h8b_bytes, (int)h8b_redo,
                          (unsigned)(h4b_n > 0u ? h4b_a[0] | (h4b_c[0] ? 1u : 0u) | (h4b_d[0] ? 2u : 0u) : 0u), (unsigned)(h4b_n > 1u ? h4b_a[1] | (h4b_c[1] ? 1u : 0u) | (h4b_d[1] ? 2u : 0u) : 0u),
                          (unsigned)(h4b_n > 2u ? h4b_a[2] | (h4b_c[2] ? 1u : 0u) | (h4b_d[2] ? 2u : 0u) : 0u), (unsigned)(h4b_n > 3u ? h4b_a[3] | (h4b_c[3] ? 1u : 0u) | (h4b_d[3] ? 2u : 0u) : 0u),
                          (unsigned)(h4b_n > 4u ? h4b_a[4] | (h4b_c[4] ? 1u : 0u) | (h4b_d[4] ? 2u : 0u) : 0u), (unsigned)(h4b_n > 5u ? h4b_a[5] | (h4b_c[5] ? 1u : 0u) | (h4b_d[5] ? 2u : 0u) : 0u));
        }
        n += snprintf(b + n, sz - n, " | HFR60H cfg %d dev %d y %d zivy %d okno %d", hfrh_cfg, (int)hfrh_own, (int)MEM((TE2R_BASE + TE2_LCD_I * 0x488u + 0xE0u) | 0x40000000u), (int)hfrh_ylive, (int)hfrh_hw);
        n += snprintf(b + n, sz - n, " | C169H cfg %d vlastnik %d zivy %d/%d (1,0) +08 %d +1C %d +5C %d", c169h_cfg, (int)c169h_own, (int)c169h_live, (int)c169h_livn,
                      (int)MEM((TE2R_BASE + TE2_LCD_I * 0x488u + 0x08u) | 0x40000000u), (int)MEM((TE2R_BASE + TE2_LCD_I * 0x488u + 0x1Cu) | 0x40000000u), (int)MEM((TE2R_BASE + TE2_LCD_I * 0x488u + 0x5Cu) | 0x40000000u));
        n += snprintf(b + n, sz - n, " | mi %d/%d | EDMAC0 adr %x EDMAC5 adr %x | vel (+0x10) W ch 0-6, 0x10-0x16:", (int)i1, (int)j1, (unsigned)MEM(0xC0F04008u), (unsigned)MEM(0xC0F04508u));
        for (uint32_t c = 0; c < 14u; c++) n += snprintf(b + n, sz - n, " %x", (unsigned)MEM(c < 7u ? 0xC0F04010u + c * 0x100u : 0xC0F26010u + (c - 7u) * 0x100u));   /* kanal platna = vel (H-1)<<16 | 2·W [E] */
        n += snprintf(b + n, sz - n, " | HDMI buf %x Y obraz %d pas %d sloupec %d\n", (unsigned)disp_hdmi, (int)h2_y(disp_hdmi, 960u, 300u), (int)h2_y(disp_hdmi, 960u, 900u), (int)h2_y(disp_hdmi, 60u, 540u));
    } else if (n < sz - 1) { b[n++] = '\n'; b[n] = 0; }
    if (n > sz - 1) { n = sz - 1; b[n - 1] = '\n'; }
    return n;
}
extern volatile int __attribute__((weak)) crop_hp_defer, crop_hp_centre;
extern volatile int __attribute__((weak)) crop_hp_rearm; extern int __attribute__((weak)) crop_hp_rearm_on(void);   /* FX526 crop_rec: navrat sady 1x1 po overeni HDMI (citac, paka) */   /* HP1: crop_rec — vstup do x5 odlozen (vystup neovereny) / sada → Centre (externi) */
static void hp_tick(void)   /* HP1: rl_task 10×/s — HPD vzdy; radek te2 EEKO + OutputType cesty jen v bezicim LV (popis u hp_ext) */
{
    {   const uint32_t h = MEM(HP_HPD_HDMI), a = MEM(HP_HPD_AV), w = hp_phys();
        if (h > 1u || a > 1u) hp_bad++;   /* jina hodnota nez 0/1 ⇒ neni bool master property — nepocita se (jen log) */
        if (w != hp_hw) { hp_hw = w; hp_lcd = 0; hp_logq = 1; } }   /* fyzicka zmena ⇒ LCD znovu overit */
    if (!lv || LV_PAUSED || RECORDING) { hp_cand = 0xFFFFFFFFu; return; }
    const uint32_t i = *(volatile uint32_t *)((0x01E8053Cu + 0x10u) | 0x40000000u), j = *(volatile uint32_t *)((0x01E8053Cu + 0x14u) | 0x40000000u), o = hp_pdm();
    if (i >= 7u || j >= 5u) { hp_cand = 0xFFFFFFFFu; return; }
    const uint32_t v = (o << 24) | (i << 16) | j;
    if (v != hp_cand) { hp_cand = v; return; }
    if (v == hp_mi) return;
    hp_mi = v; hp_n++;
    const uint32_t x0 = hp_ext, l0 = hp_lcd, po = (o != 0xFFu && o != 0u) ? 1u : 0u;   /* cesta Evf != LCD */
    if (i == TE2_LCD_I) { hp_ext = (j != TE2_LCD_J || po) ? 1u : 0u; hp_lcd = (hp_ext || hp_hw) ? 0u : 1u; }
    else if (po || ((i == 5u || i == 6u) && j != TE2_ZOOM_LCD_J)) { hp_ext = 1u; hp_lcd = 0u; }
    if (hp_ext != x0 || hp_lcd != l0) hp_logq = 1;
}
/* HP1 export (crop_rec): 1 = overene LCD, 0 = externi vystup, -1 = zatim neovereno (po zapnuti pred 1. ctenim x1, po udalosti vystupu) */
/* HP2 (FX486 [M]: start na LCD ⇒ LCD overeno az 4,8 s, FIRE se pri startu neozbrojil (armed 0, priprava bezi ve fazi x5 = radek (5,0) LCD neprokaze)
 * ⇒ LVG reinit): LCD overi i cesta Evf OutputType 0 (0x5643C, platna zoom 0x56424) s HPD 0 — [M] 5111× 0 na LCD x1/x5/x10, na HDMI 3 (FX485/486). */
int lvfix_out_lcd(void) { return (ho_ext || lvfix_ext || hp_ext || hp_phys()) ? 0 : (hp_lcd || hp_pdm() == 0u) ? 1 : -1; }   /* HPD a cesta zive (crop_rec init pred LV) */
static void hp_log(uint32_t now)
{
    static uint32_t nl = 0;
    if (!hp_logq || nl >= 12u) return;
    FILE *f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT");   /* fio_append */
    if (!f) return;   /* brana zavrena ⇒ znovu priste */
    static char b[400];
    const uint32_t g = MEM(0x240F8u), gv = (g >= 0x1000u && g < 0x20000000u && !(g & 3u)) ? MEM(g + 0x120u) : 0xFFFFFFFFu;   /* GMT pozadovany OutputType — jen log */
    int n = snprintf(b, sizeof(b), "t=%d HP1 %s vystup %s | mi %d/%d cesta %x (zmen %d) | HPD hdmi %d av %d (jine %d) gmt %x pdm %x/%x | lvfix_ext %x ho_ext %x (prop hdmi %d av %d ML ext %d hdmi_code %d) | crop_rec x5 odlozeno %d Centre %d navrat %d (paka %d) | lvfix_on %d x5_act %d crop %d lv %d\n",
                     (int)now, LVFIX_BUILD, hp_ext ? "EXTERNI" : hp_lcd ? "LCD" : hp_hw ? "EXTERNI(HPD)" : "?", (int)((hp_mi >> 16) & 0xFFu), (int)(hp_mi & 0xFFFFu), (unsigned)(hp_mi >> 24), (int)hp_n,
                     (int)MEM(HP_HPD_HDMI), (int)MEM(HP_HPD_AV), (int)hp_bad, (unsigned)gv, (unsigned)MEM(HP_PDM_ZOOM), (unsigned)MEM(HP_PDM_OUT), (unsigned)lvfix_ext, (unsigned)ho_ext,
                     (int)ho_conn, (int)ho_rca, ext_monitor_hdmi, hdmi_code, &crop_hp_defer ? crop_hp_defer : -1, &crop_hp_centre ? crop_hp_centre : -1,
                     &crop_hp_rearm ? crop_hp_rearm : -1, &crop_hp_rearm_on ? crop_hp_rearm_on() : -1, (int)lvfix_on, (int)x5_act(), &crop_preset_index ? crop_preset_index : -1, (int)lv);
    if (n > (int)sizeof(b) - 1) { n = (int)sizeof(b) - 1; b[n - 1] = '\n'; }
    FIO_WriteFile(f, b, (size_t)n); FIO_CloseFile(f);
    hp_logq = 0; nl++;
}
/* HV1 — CERNE PASY na HDMI s H2: EEKO pise jen radky platna (y 220..857 / 228..747); zbytek zobrazovaneho bufferu nese posledni nativni snimek
 * [M FX485 HDMI2: Y pas 30–85 > obraz 13–24]. Kazdy zobrazovany HDMI buffer (MEM(MEM(0x24758+4)+4), rotuji 3–4 [M HDMI1]) jednou po ustaleni 1x3 x1
 * vyplnit mimo radky platna slovem z nativniho sloupce Canonu (x 60 — sloupce 0..149 nepise nativ ani H2). Pojistky: adresa zarovnana a v RAM,
 * 3 body sloupce Y <= 16 (jinak buffer neni 1920×1080 s cernym sloupcem ⇒ nic). Zmena (zoom, pauza, REC, nova priprava, INFO radek) ⇒ znovu.
 * Jen rl_task, HV8: vsechny overene buffery s casovym stropem H8B_US za tik; za REC nic. */
static inline uint32_t h2b_y(uint32_t b, uint32_t x, uint32_t y) { return *(volatile uint8_t *)(b + (y * 1920u + x) * 2u + 1u); }   /* UYVY: Y = lichy bajt */
static int h2b_dirty(uint32_t b, uint32_t x0, uint32_t y0, uint32_t W, uint32_t H)   /* HQ2: 1 = v pasech (mimo platno) je obraz (Y > 24) */
{
    static const uint16_t bx[3] = { 200u, 960u, 1720u };
    int n = 0;
    if (y0 >= 8u) for (int i = 0; i < 3; i++) n += h2b_y(b, bx[i], y0 / 2u) > 24u;
    if (y0 + H + 8u <= 1080u) for (int i = 0; i < 3; i++) n += h2b_y(b, bx[i], (y0 + H + 1080u) / 2u) > 24u;
    if (x0 >= 8u) for (uint32_t i = 1; i <= 3u; i++) n += h2b_y(b, x0 / 2u, y0 + H * i / 4u) > 24u;
    if (x0 + W + 8u <= 1920u) for (uint32_t i = 1; i <= 3u; i++) n += h2b_y(b, (x0 + W + 1920u) / 2u, y0 + H * i / 4u) > 24u;
    return n > 0;
}
static void h2y_tick(void)   /* HV3 (rl_task 10×/s): cilove umisteni radku (1,0)/(1,1) az po brane C0F04010 (popis u h3_t) */
{
    const uint32_t g = (uint32_t)shamem_read(0xC0F04010u);   /* velikost EDMAC0 platna z posledniho cmd2 */
    if (h2_n != H2_NROW) {   /* po navratu: x (1,0) 150 az po nativni brane */
        if (h3_xpend && g == 0x04370CA8u) { te2_w((TE2R_BASE + TE2_LCD_I * 0x488u + 0xDCu) | 0x40000000u, h3_xn[0]); h3_xpend = 0; }
        return;
    }
    h3_xpend = 0;
    for (uint32_t j = 0; j < 2u; j++) {
        const uint32_t rw = (TE2R_BASE + TE2_LCD_I * 0x488u + j * 0xE8u) | 0x40000000u;
        if ((uint32_t)MEM(rw + 0xDCu) == h3_tx[j] && (uint32_t)MEM(rw + 0xE0u) == h3_ty[j]) continue;
        if (g != h3_gate[j] || h3_tx[j] + h3_W[j] > 1920u || h3_ty[j] + h3_H[j] > 1080u) { h2y_wait++; continue; }   /* aktivni platno jeste stare velikosti */
        te2_w(rw + 0xE0u, h3_ty[j]); te2_w(rw + 0xDCu, h3_tx[j]); h2y_set++;
    }
}
static void h8b_fill(uint32_t *d, uint32_t n, uint32_t f)   /* HV8 C: vypln n slov (necache); 0 ⇒ memset (blokove zapisy) */
{
    if (!f) memset(d, 0, n * 4u);
    else for (uint32_t q = 0; q < n; q++) ((volatile uint32_t *)d)[q] = f;
}
static void hv8_tick(void)   /* HV8 (rl_task 10×/s, po h2y_tick): posun vstupu = 2s jen kdyz EEKO bezi s posunutou sadou (brana C0F04010 = brana h8_t) */
{
    if (fx_pwr_ev) return;   /* pravidlo 1: po vypinaci nic (posun zustava koherentni s te2, LV konci) */
    if (hv8_ret == -99 && h2_n == H2_NROW && lv && !LV_PAUSED) hv8_ensure();   /* HPD jeste nebyl pri h2_prep ⇒ posunuta sada az pri dalsi priprave/prepnuti */
    uint32_t add = 0u, m = 0xFFu, ch = 0u;
    if (c169h_own) ch = c169h_shift((uint32_t)shamem_read(0xC0F04010u));   /* C169-H: zivost sady (1,0) (i T3 bez haku); T0 ⇒ posun 96 r. */
    else c169h_live = 0u;
    if (hv8_ret == 0 && lv && !LV_PAUSED) {
        const uint32_t g = (uint32_t)shamem_read(0xC0F04010u);   /* EDMAC0 platna — EEKO pise kazdy snimek z posledniho cmd2 [E] */
        for (uint32_t q = 1; q < H3_N; q++) if (h8_sh[q] && h8_t[q].gate == g) { add = 2u * h8_sh[q]; m = q; break; }
        if (!add) add = ch;   /* brany h8_t (1x3 Fill) a C169-H (04370F00) se nekryji */
    }
    if (add == C169H_SHIFT || hv8_add == C169H_SHIFT) {   /* C169-H: atomicky s vlastnikem — c169h_off (ctl_task, vyssi priorita) nuluje posun pred navratem VIN */
        const int o = cli(); if (add == C169H_SHIFT && c169h_own != 1u) add = 0u; if (add != hv8_add) { hv8_add = add; hv8_chg++; } sei(o);
    } else if (add != hv8_add) { hv8_add = add; hv8_chg++; }
    hv8_m = m;
}
static void h2b_tick(void)   /* HV1/HV3: cerne pasy mimo obdelnik platna (popis u h2b_buf) */
{
    const uint32_t i = *(volatile uint32_t *)((0x01E8053Cu + 0x10u) | 0x40000000u), j = *(volatile uint32_t *)((0x01E8053Cu + 0x14u) | 0x40000000u);
    /* HQ2 (user 05.11. FX501: „v 4.1K jsem sel do ML menu a zpet a zacalo to za obrazem nahore a dole blikat“ [M log: ML menu ⇒ brana nativ 4370ca8 ⇒
     * Canon zapsal nativni obraz i do pasu, po navratu klic stejny ⇒ pasy se neprekreslily]): kazdy neusazeny stav zneplatni klic ⇒ po navratu pasy znovu. */
    const int nh = hfrh_ylive && !RECORDING && lv_dispsize == 1 && hdmi_code >= 5 && i == TE2_LCD_I && j == 0u;   /* HFR60-H: platno (1,0) v nativu (y usazene po brane) */
    /* FX513 X5H-B (user 06.11. FX512: „dole blika 5x zoom s bilym sumem“): platno (5,0) 1620×H nahore, pod nim stary obsah rotujicich HDMI bufferu ⇒ pasy cerne (vypln 0) */
    /* FX515: bez podminky radku (i,j) — FX514 [M] v ustalenem a1 hlasi EEKO (1,0) (mi 3010000), platno je pritom X5H (brana 02A70CA8, konec +2 610 900) ⇒ klic = brana sady */
    const uint32_t x5h_h = (x5hb_H && !RECORDING && lv && !LV_PAUSED && lv_dispsize == 5 && hdmi_code >= 5
                            && (uint32_t)shamem_read(0xC0F04010u) == (((x5hb_H - 1u) << 16) | (x5hb_W * 2u))) ? x5hb_H : 0u;   /* jen ustalena brana sady */
    if (!nh && !x5h_h && (!lvfix_h2 || h2_n != H2_NROW || !pset_armed || !lv || LV_PAUSED || RECORDING || lv_dispsize != 1 || hdmi_code < 5 || i != TE2_LCD_I || j > 1u)) { h2b_n = 0; h2b_key = 0xFFFFFFFFu; return; }
    const uint32_t rw = x5h_h ? ((TE2R_BASE + 5u * 0x488u) | 0x40000000u) : ((TE2R_BASE + TE2_LCD_I * 0x488u + j * 0xE8u) | 0x40000000u);
    const uint32_t x0 = MEM(rw + 0xDCu), y0 = MEM(rw + 0xE0u), W = x5h_h ? x5hb_W : nh ? 1920u : h3_W[j], H = x5h_h ? x5h_h : nh ? hfrh_own : h3_H[j];
    const int fl = x5h_h || nh || (j == 0u && h4_on && h4_m != 0xFFu);   /* FX513: X5H vypln 0 (cerna) */   /* HV4: platno Fill (sirka >= 1908, radky az 0..1079) ⇒ kontrolni sloupec 1860 / r. >= 1000 je obraz; HFR60-H: vypln 0 */
    if (x5h_h ? (x0 + W > 1920u || y0 + H > 1080u)
       : nh ? (x0 || y0 != (1080u - H) / 2u)
           : (x0 != h3_tx[j] || y0 != h3_ty[j] || (uint32_t)shamem_read(0xC0F04010u) != h3_gate[j] || x0 + W > 1920u || (!fl && y0 + H > 1000u))) { h2b_n = 0; h2b_key = 0xFFFFFFFFu; return; }   /* jen ustalena sada (kontrolni radky >= 1000 mimo platno); HQ2 */
    h4b_learn((y0 + H - 1u) * 3840u + 2u * (x0 + W));   /* HV4: baze HDMI bufferu = konec EDMAC0 − konec sady (HV8: i Same as LCD — baze nezavisi na sade) */
    {   const uint32_t bd = ho1_disp(0x24758u + 4u);   /* HV8: ukazatel zobrazovaneho bufferu Canonu = 2. nezavisle potvrzeni baze */
        if ((bd & 0x40000000u) && !(bd & 0x7FFu)) h4b_add(bd & ~0x40000000u, 1); }
    const uint32_t key = x5h_h ? (0x40000000u | ((x5t_set & 0x7Fu) << 23) | ((x0 & 0x3FEu) << 13) | ((y0 & 0x3FEu) << 2) | (x5h_h & 3u)) : nh ? (0x80000000u | (hfrh_set << 16) | (hfrh_ywr & 0xFFFFu)) : ((h2_set << 16) | ((h2y_set & 0x7FFFu) << 1) | j);   /* nova priprava / zapsane umisteni / INFO radek ⇒ znovu; HFR60-H vlastni klic */   /* X5HC: + umisteni x/y (stred az po brane ⇒ pasy znovu) */
    const uint32_t now = (uint32_t)get_ms_clock();
    if (key != h2b_key) {
        h2b_key = key;
        for (uint32_t k = 0; k < h4b_n; k++) { h8b_cur[k] = 0u; h8b_fw[k] = 0xFFFFFFFFu; }
        h8b_t0 = now | 1u; h8b_ms = h8b_ms_set = 0xFFFFFFFFu;
    }
    /* kontrola Same as LCD = PRAVY nativni cerny sloupec Canonu (x >= 1770, mimo nativni platno 150..1769) v radcich >= 1000: sady HV3 konci <= 921, nativni platno
     * pri prechodu (pred branou) lezi na x 0 / 150 (konec 1619 / 1769) ⇒ sloupec 1860 se za H2 nikdy nepise; INFO nativ 300..1619 taky ne. Fill: vypln 0 — chroma
     * LV/HDMI je SE ZNAMENKEM (ML imgconv int8_t U/V [K]) ⇒ 0x80 = −128 = zelena [M FX493], 0 = cerna [M FX494]. */
    const uint32_t xa = x0 & ~1u, xb = (x0 + W + 1u) & ~1u;   /* bocni pasy po parech pixelu (slovo = 2 px) */
    const uint32_t t0 = (uint32_t)get_us_clock();
    uint32_t nver = 0, ndone = 0, rows = 0, bytes = 0, act = 0;   /* act = overene buffery s nedokoncenymi pasy (bit k) */
    for (uint32_t k = 0; k < h4b_n; k++) {
        if (!h4b_ver(k)) continue;
        nver++;
        const uint32_t b = h4b_a[k] | 0x40000000u;   /* necache alias overeneho bufferu 1920×1080×2 */
        if (h8b_cur[k] >= 1080u) { ndone++; continue; }
        if (h8b_fw[k] == 0xFFFFFFFFu) {
            if (fl) h8b_fw[k] = 0u;
            else if (h2b_y(b, 1860u, 1000u) > 16u || h2b_y(b, 1860u, 1060u) > 16u || h2b_y(b, 1900u, 1040u) > 16u) { h2b_skip++; h8b_cur[k] = 1080u; ndone++; continue; }
            else h8b_fw[k] = *(volatile uint32_t *)(b + (1000u * 1920u + 1860u) * 2u);   /* cerna Canonu (U Y V Y) */
        }
        h2b_fill = h8b_fw[k];
        act |= 1u << k;
    }
    /* HV9 (FX497 [M user]: „nahore/dole blika“ — buffery se malovaly jeden po druhem, 4 rotuji 24×/s ⇒ ~5 s stridani pasu hotovych / starych):
     * LOCKSTEP — krok = radek r (nejmensi rozpracovany) ve VSECH bufferech, ktere na nem stoji ⇒ zaostaly (pozde overeny) dohani, pak vsechny spolu;
     * zobrazovane buffery se lisi nejvyse o 1 krok ⇒ jednorazovy „stirac“ misto blikani. Strop H8B_US za tik (rl_task priorita 0x1f — kdokoli ji predbehne). */
    while (act) {
        if ((uint32_t)get_us_clock() - t0 >= H8B_US) break;   /* casovy strop tiku (rl_task) */
        uint32_t r = 1080u;
        for (uint32_t k = 0; k < h4b_n; k++) if ((act & (1u << k)) && h8b_cur[k] < r) r = h8b_cur[k];
        for (uint32_t k = 0; k < h4b_n; k++) {
            if (!(act & (1u << k)) || h8b_cur[k] != r) continue;
            uint32_t *d = (uint32_t *)((h4b_a[k] | 0x40000000u) + r * 3840u);
            const uint32_t fill = h8b_fw[k];
            if (r >= y0 && r < y0 + H) {   /* radek platna: jen boky */
                if (xa || xb < 1920u) { h8b_fill(d, xa / 2u, fill); h8b_fill(d + xb / 2u, 960u - xb / 2u, fill); bytes += 2u * (xa + 1920u - xb); }
            } else { h8b_fill(d, 960u, fill); bytes += 3840u; }
            rows++;
            if (++h8b_cur[k] >= 1080u) { act &= ~(1u << k); ndone++; h2b_done++; }
        }
    }
    /* HQ2 hlidka pasu: 1 hotovy buffer za tik (kolem dokola) — obraz v pasu (Y > 24 v 1 z az 12 bodu) ⇒ znovu namalovat (Canon/EEKO zapsal jinou geometrii,
     * kterou brana 10×/s nezachytila). Jen cteni necache RAM bufferu. */
    {   static uint32_t rr = 0;
        for (uint32_t n = 0; n < h4b_n; n++) {
            const uint32_t k = (rr + n) % h4b_n;
            if (!h4b_ver(k) || h8b_cur[k] < 1080u) continue;
            rr = k + 1u;
            if (h2b_dirty(h4b_a[k] | 0x40000000u, x0, y0, W, H)) { h8b_cur[k] = 0u; h8b_redo++; }
            break;
        } }
    const uint32_t us = (uint32_t)get_us_clock() - t0;
    if (rows) { h8b_us = us; if (us > h8b_us_max) h8b_us_max = us; h8b_bytes = bytes; }
    h2b_n = nver; h8b_nver = nver; h2b_rows += rows;
    if (!nver) h2b_skip++;
    if (ndone >= 4u && h8b_ms == 0xFFFFFFFFu && h8b_t0) { h8b_ms = now - h8b_t0; h8b_ms_set = h2_set_t ? now - h2_set_t : 0xFFFFFFFFu; }
}
/* KIB HF1 (user 05.11.: „menu a overlay hezky fitnout“, sedy ramecek + vlasove linky na HDMI 150/1770): plati-li sada HV3 na HDMI,
 * jadro rozsiri os ML na celou HDMI obrazovku (cropmarks/zebry/listy az ke krajum obrazu). Zapnout hned, vypnout po 1 s bez podminky
 * (prepnuti pomeru bez bliknuti). Jen RAM priznak jadra (WEAK — starsi jadro = nic); zadne MMIO/FIO; po vypinaci nic (pravidlo 1). */
static void hf1_tick(void)
{
    if (fx_pwr_ev) return;
    if (hv3_hdmi_active() >= 0 || ((c169h_live || hfrh_ylive) && lv_dispsize == 1 && hdmi_code >= 5)) {   /* C169-H / HFR60-H: obraz pres celou sirku HDMI */
        hf1_off_tk = 0;
        if (hv3_live_row() < 0) hf2_tr++;   /* HF2: prechod sady (te2 x/y jeste ne cil) — drive tady HF1 spadl */
        if (!hf1_state) { hf1_state = 1; hf1_on_n++; kib_hdmi_full_set(1); }
    } else if (hf1_state && ++hf1_off_tk >= 10u) {
        hf1_state = 0; kib_hdmi_full_set(0);
    }
}
/* KIB HF2 diag (pasivni, jen RAM): posledni zmeny obdelniku cropmarks v JADRE (to, co ML opravdu kresli) + os + zdroj lvfix + HF1 ⇒ log GD1.
 * Odpovi, kde byl ramecek, kdyz ho user videl „vlevo nahore“ (FX489/FX491 [M user], z geometrie nevysvetleno). Po vypinaci nic (pravidlo 1). */
extern WEAK_FUNC(ret_0) int get_movie_cropmarks_rect(int *x1, int *x2, int *y1, int *y2);
extern WEAK_FUNC(ret_0) void kib_cropmarks_hide_set(int on);
/* KIB HF2 (user 05.11. FX492: „anchor point do leveho horniho rohu … pokud bychom ho neumeli fixnout, tak dame pryc pri externim monitoru“):
 * H2 na HDMI ma obdelnik zaznamu jen s USAZENOU sadou HV3/HV4 (te2 x/y = cil, tj. po cmd2 a h2y); behem prechodu orezu (stare platno, nove pole)
 * a bez sady (FX489) jadro default cropmarks na HDMI NEKRESLI (Dim / Record frame / 0x80). Nativ a LCD beze zmeny (LCD: jadro hlida hdmi_code). */
static void hf2_tick(uint32_t now)
{
    if (fx_pwr_ev) return;
    {   const int h2on = lvfix_h2 && lvfix_on && pset_armed && lv && lv_dispsize == 1 && hdmi_code >= 5 && h2_n;
        const uint32_t hide = (h2on && hv3_live_row() < 0) ? 1u : 0u;
        if (hide != hf2_hide) { hf2_hide = hide; hf2_hide_n++; }
        kib_cropmarks_hide_set((int)hide); }   /* jadro meni jen pri zmene (crop_set_dirty) */
    int c[4] = { -1, -1, -1, -1 };
    if (!get_movie_cropmarks_rect(&c[0], &c[1], &c[2], &c[3])) c[0] = c[1] = c[2] = c[3] = -1;
    const int v[7] = { c[0], c[1], c[2], c[3], os.x0, os.x_ex, (int)hf2_src | (kib_hdmi_full_on() ? 16 : 0) };
    if (hf2_rn) { const uint32_t k = (hf2_rn - 1u) % HF2_RN; int same = 1; for (int i = 0; i < 7; i++) if (hf2_r[k][i] != (int16_t)v[i]) same = 0; if (same) return; }
    const uint32_t q = hf2_rn % HF2_RN;
    for (int i = 0; i < 7; i++) hf2_r[q][i] = (int16_t)v[i];
    hf2_rt[q] = now; hf2_rn++;
}

/* FX508 R10 (FX507 [M] zamrz 3x3 50 po kos/kos; memory research_2026_11_06_fx507/ZAMRZ_720P_HDMI_MENU.md): PASIVNI zaznam crop_rec 720p —
 * pri zmene citace crop_nb7_n (bounce vynechan) / crop_b7_n (bounce proveden) za 1 s readback 6804/6008/6014/713C/7150 + fps z casovacu
 * (5D3 TG 24 MHz: fps = 24e6 / (A+1) / (B+1)); max 16 radku za zapnuti, jen pres fio_ok, po vypinaci nic. Nic nezapisuje do HW. */
extern volatile int __attribute__((weak)) cm_720_nb, crop_nb7_n, crop_b7_n;
static uint32_t r10_nb = 0, r10_b = 0, r10_t = 0, r10_logn = 0;
static void r10_tick(uint32_t now)
{
    if (!&crop_nb7_n || !&crop_b7_n || fx_pwr_ev) return;
    const uint32_t nb = (uint32_t)crop_nb7_n, b = (uint32_t)crop_b7_n;
    if (nb != r10_nb || b != r10_b) { r10_t = now ? now : 1u; r10_nb = nb; r10_b = b; return; }
    if (!r10_t || now - r10_t < 1000u) return;
    r10_t = 0;
    if (r10_logn >= 16u || !lv || !fio_ok()) return;
    FILE *f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT"); if (!f) return;
    r10_logn++;
    static char z[300];
    const uint32_t a = (uint32_t)shamem_read(0xC0F06008u), tb = (uint32_t)shamem_read(0xC0F06014u);
    const uint32_t a1 = (a & 0xFFFFu) + 1u, b1 = (tb & 0xFFFFu) + 1u, f1000 = (24000000u / a1) * 1000u / b1;
    const int n = snprintf(z, sizeof(z), "t=%d R10 720p menu: paka %d bez bounce %d bounce %d | +1 s: 6804 %x 6008 %x 6014 %x 713C %x 7150 %x | fps %d.%d | ds %d preset %d hdmi %d\n",
                           (int)now, &cm_720_nb ? cm_720_nb : -1, (int)nb, (int)b, (unsigned)shamem_read(0xC0F06804u), (unsigned)a, (unsigned)tb,
                           (unsigned)shamem_read(0xC0F0713Cu), (unsigned)shamem_read(0xC0F07150u), (int)(f1000 / 1000u), (int)(f1000 % 1000u),
                           (int)lv_dispsize, &crop_preset_index ? (int)crop_preset_index : -1, (int)hdmi_code);
    FIO_WriteFile(f, z, n < (int)sizeof(z) ? n : (int)sizeof(z) - 1); FIO_CloseFile(f);
}
static void ho1_tick(uint32_t now)   /* rl_task 10×/s */
{
    r10_tick(now);   /* FX508 R10: pasivni zaznam 720p po zavreni menu */
    h2_tick();  /* H2: volba Crop mood → HDMI preview (pred ho_upd: lvfix_ext13 z prevzate volby) */
    hp_tick();  /* HP1: radek te2 Canonu (pred ho_upd: bit 3 lvfix_ext) */
    ho_upd();   /* H1: konec REC / zastaveni LV ⇒ ucinne hradlo (odpojeni plati az pri zastavenem LV) */
    hp_log(now);
    {   const uint32_t a = MEM(0xC0F04008u); if (a != hv2_prev) { hv2_prev = a; hv2_chg++; hv2_live++; } hv2_tk++; }   /* HV2: konec EDMAC0 (platno) se meni = HDMI obraz zije (HB1 hv2_live) */
    h2y_tick();   /* HV1: vystredeni platna HDMI (y az po cmd2 s pomery H2) */
    hv8_tick();   /* HV8: posun vstupu Fill podle brany */
    hfrh_y_tick();   /* HFR60-H: vystredeni platna dev r. (y az po brane) */
    h2b_tick();   /* HV1: cerne pasy HDMI (H2) */
    hf1_tick();   /* KIB HF1: os ML pres celou HDMI obrazovku, kdyz plati sada HV3 */
    hf2_tick(now);   /* KIB HF2 diag: zmeny obdelniku cropmarks jadra (log GD1) */
    if (now - ho1_s >= 1000u) {   /* 1×/s: ktere zapisovaci EDMAC se za 1 s pohnuly */
        uint32_t m = 0;
        for (uint32_t k = 0; k < 14u; k++) {
            const uint32_t a = MEM(k < 7u ? 0xC0F04008u + k * 0x100u : 0xC0F26008u + (k - 7u) * 0x100u);
            if (a != ho1_ea[k]) m |= 1u << k;
            ho1_ea[k] = a;
        }
        ho1_mv = m; ho1_s = now;
    }
    if (ho1_n >= HO1_MAX) return;
    if (!lv || LV_PAUSED) ho1_lv0 = 0; else if (!ho1_lv0) ho1_lv0 = now | 1u;
    if (!ho1_ref) ho1_evl = ho_ev;   /* pocatecni hodnoty property (nacteni modulu) jdou do reference */
    else if (ho1_evl != ho_ev) { ho1_evl = ho_ev; ho1_evt = now | 1u; }
    int why = 0;
    if (ho1_evt && (int32_t)(now - ho1_evt) >= 2000) why = 2;
    else if (!ho1_ref && ho1_lv0 && (int32_t)(now - ho1_lv0) >= 10000) why = 1;
    else if (ho1_ref && (ho_ext || lvfix_ext) && (int32_t)(now - ho1_last) >= 10000) why = 3;
    if (!why) return;
    FILE *f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT");   /* fio_append */
    if (!f) return;   /* brana zavrena (REC, release bez logu) ⇒ znovu priste */
    #define U(a) (*(volatile uint32_t *)((a) | 0x40000000u))
    const uint32_t st = 0x01E8053Cu, i1 = U(st + 0x10u), j1 = U(st + 0x14u);
    const uint32_t rw = (i1 < 7u && j1 < 5u) ? TE2R_BASE + i1 * 0x488u + j1 * 0xE8u : 0u;
    static char b[1024]; int n = 0;
    n += snprintf(b + n, sizeof(b) - n, "t=%d HDMI1 %s #%d | ext %d (surove %d) prop hdmi %d kod %d hout %x av %d udalosti %d | ML ext_monitor_hdmi %d hdmi_code %d",
                  (int)now, why == 1 ? "reference po startu LV" : why == 2 ? "udalost vystupu" : "trva", (int)ho1_n + 1, (int)lvfix_ext, (int)ho_ext, (int)ho_conn, (int)ho_code,
                  (unsigned)ho_hout, (int)ho_rca, (int)ho_ev, ext_monitor_hdmi, hdmi_code);
    if (n > (int)sizeof(b) - 1) n = (int)sizeof(b) - 1;
    n += snprintf(b + n, sizeof(b) - n, " | EEKO vetve lcd %d platno %d hdmi %d mi %d/%d", (int)U(st + 0x18u), (int)U(st + 0x1Cu), (int)U(st + 0x20u), (int)i1, (int)j1);
    if (n > (int)sizeof(b) - 1) n = (int)sizeof(b) - 1;
    if (rw) n += snprintf(b + n, sizeof(b) - n, " radek +08 %d +0C %d platno %d/%d %d/%d +D0 %d +D4 %d", (int)U(rw + 0x08u), (int)U(rw + 0x0Cu),
                          (int)U(rw + 0x48u), (int)U(rw + 0x4Cu), (int)U(rw + 0x50u), (int)U(rw + 0x54u), (int)U(rw + 0xD0u), (int)U(rw + 0xD4u));
    if (n > (int)sizeof(b) - 1) n = (int)sizeof(b) - 1;
    n += snprintf(b + n, sizeof(b) - n, " | disp LCD %x HDMI %x | vram %x %dx%d p %d | EDMAC zmena 1 s %x (bit 0-6 = ch 0-6, 7-13 = ch 0x10-0x16) ch5 %x",
                  (unsigned)ho1_disp(0x24758u), (unsigned)ho1_disp(0x24758u + 4u), (unsigned)(uint32_t)vram_lv.vram, vram_lv.width, vram_lv.height, vram_lv.pitch,
                  (unsigned)ho1_mv, (unsigned)MEM(0xC0F04508u));
    if (n > (int)sizeof(b) - 1) n = (int)sizeof(b) - 1;
    n += snprintf(b + n, sizeof(b) - n, " | lvfix_on %d te2p_rows %d te2s_n %d x5_act %d crop %d | pruhy %d (potlaceno %d, x5 %d) LAD %d poj %d LAD-OFF %d (potlaceno tiku %d) bounce %d off %d nat %d | volno malloc %d kB alloc %d kB\n",
                  (int)lvfix_on, (int)te2p_rows, (int)te2s_n, (int)x5_act(), &crop_preset_index ? crop_preset_index : -1, (int)bars_n, (int)ho_bars, (int)x5b_n,
                  (int)lvfix_tev[LT_LAD], (int)lvfix_tev[LT_LAD_POJ], (int)lvfix_tev[LT_OFF], (int)ho_lad, (int)lb_n, (int)lvfix_rest, (int)nat_rest,
                  GetFreeMemForMalloc() / 1024, GetFreeMemForAllocateMemory() / 1024);
    if (n > (int)sizeof(b) - 1) { n = (int)sizeof(b) - 1; b[n - 1] = '\n'; }
    #undef U
    FIO_WriteFile(f, b, (size_t)n);
    {   static char b2[2000]; const int n2 = h2_line(b2, (int)sizeof(b2), now, i1, j1, ho1_disp(0x24758u + 4u));   /* H2: radek HDMI2 (vzdy s HDMI1); HV4/HV5 +500 B (max 761 [M FX490] + ~330) */
        FIO_WriteFile(f, b2, (size_t)n2); }
    FIO_CloseFile(f);
    if (why == 1) ho1_ref = 1;
    if (why == 2) ho1_evt = 0;
    ho1_last = now; ho1_n++;
}
static void rl_task(void *unused)
{
    int was = 0; uint32_t t0 = 0, t_recend = 0;
    for (;;) {
        RLPH(0); msleep(100); RLPH(1);   /* FX68 */
        /* FX100: od vypinace rl_task JEN SPI (zadna kontrola zdravi FIRE / lv_bounce / hlidace / klient lvplay / logy / instalace hacku);
         * jedine: branu karty FX97 zavrit, az skonci REC (vypinac za REC). */
        if (fx_pwr_ev) { if (!kg_on && !RECORDING) kg_on = 1; continue; }
        lm_sync();   /* 25x */
        ts_install();   /* DBG TASKS (instalace az po zapnuti v lvdbg) */
        RLPH(2); DIAG_EV(LVFIX_EV_OSD, (uint32_t)get_ms_clock());   /* DBG OSD (On-screen stats) = kit */
        DIAG_EV(LVFIX_EV_CON, (uint32_t)get_ms_clock());   /* CON1: snimek konzole ML (az za kontrolou vypinace vyse) = kit */
        int rec = RECORDING ? 1 : 0;
        uint32_t now = (uint32_t)get_ms_clock();
        RLPH(3); if (rec && lvfix_on) flk_apply(); else flk_restore();
        if (ply_arm && ply_n >= 6u) { ply_arm = 0; DIAG_EV(LVFIX_EV_PLY, now); }   /* PLAY1 (radek = kit) */
        /* PLAY2 uklid po E2/a1e (stav 3 = posledni snimek dobehl). UK4c: spoustec E2 z menu kitu odstranen (archiv/diag-2026-11-11). */
        {
          if (!ser_on && pf_have == 1u && e3_done >= 24u && e3_left) { pf_base_mid = pf_take(pf_mid); pf_have = 2; DIAG_EV(LVFIX_EV_E2DUMP, now); }
          if ((e2_arm || e3_left) && now - e7_tv >= 250u) { e7_tv = now; DIAG_EV(LVFIX_EV_E7V, now); }   /* PLAY7: LCD behem testu */
          if (e7_post && now - e7_post >= 1500u) { e7_post = 0; DIAG_EV(LVFIX_EV_E7V, now); e7_idx = -1; }   /* PLAY7: LCD 1,5 s po reinitu */   /* PLAY3b uprostred E3 */
          if (!ser_on && e2_state == 3u && e2_rows_i >= 4u) { UnregisterEDmacCompleteCBR(E18_CH); DIAG_EV(LVFIX_EV_E7V, now); DIAG_EV(LVFIX_EV_E2W, now); e2_state = 0; e2_arm = 0; e39_buf = 0; e38_cont = 0;
              if (e6_bounce_req) { e6_bounce_req = 0; msleep(200); lvg_bounce(LVG_TEST, 6, 0); } e7_post = (uint32_t)get_ms_clock(); }   /* PLAY6 */
          if (!ser_on && e2_state == 9u) { DIAG_EV(LVFIX_EV_E2W, now); e2_state = 0; e2_arm = 0; }
        }
        RLPH(4);
        RLPH(5); heapwatch_step(now);   /* PL37 */
        DIAG_EV(LVFIX_EV_DG1, now);   /* FX279 DG1: radek za kazde Add (DMA straz) = kit */
        RLPH(6); bootscr_step(now);   /* PL39 */
        lck_step(now);                /* REL1 B4 */
        RLPH(7); hm_step(now);        /* CL2: hlidac zaseknuti REC */
        RLPH(8); rl_beat = now ? now : 1u; DIAG_EV(LVFIX_EV_HDLOG, now);   /* CL3 (FX40 radek, LV FREEZE) = kit */
        RLPH(9); m0_tick(now);        /* M0: 1× zapis kazdeho noveho rezimu LV */
        ho1_tick(now);                /* H1/HD1: hradlo externiho vystupu (konec REC, zastaveni LV) + recon HDMI1 */
        DIAG_EV(LVFIX_EV_P25, now);   /* P25 (kit): pasivni kontrola Frame rate 25 (1 radek BOOTFIX za LV sezeni; volani az za horkymi haky v .text) */
        DIAG_EV(LVFIX_EV_C13X, now);  /* 13X (kit): pasivni kontrola orezu nahledu 1x3 (1 radek BOOTFIX za LV sezeni a geometrii) */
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
            else if (lvg_bounce(LVG_PR, pr_why, 0)) { pr_bounce = 1; pr_state = 2; pr_t = now; }
            else if (now - pr_t >= 10000u) pr_state = 0;              /* menu otevrene apod. ⇒ vzdat */
        }
        /* FX61 (08.10., FX60b: po KAZDEM REC 3/3 „duvod 20“ = pyramida po dvou ⇒ 1 reinit; kontrola po nem jen fps ⇒ user: po REC nahled
         * „delsi cas, mene fps“ = lag zustal). Po reinitu znovu cele zdravi (vc. pyramidy); nezdravy ⇒ dalsi reinit, max 3. */
        if (pr_state == 2 && now - pr_t >= 3000u) {
            pr_full1 = dv_s_full | 0x10000u; pr_pyr1 = pyr_rep_s;
            if (!fire_healthy() && pr_bounce < 3u && lv && !LV_PAUSED && !RECORDING && lvfix_on && lvg_bounce(LVG_PR, 0x100u | pr_bounce, 0)) { pr_bounce++; pr_t = now; }
            else pr_state = 0;
        }
        if (pr_state == 1 && now - pr_t >= 10000u) pr_state = 0;
        {   static int rb_prev = 0; int rb = rr_recend && rr_busy(now);   /* FX65: po REC hlidat az PO skonceni ukladani (FX64 okno vyprselo behem rr_busy) */
            if (rb_prev && !rb && lvfix_on) pyr_watch_until = now + 10000u;
            rb_prev = rb; }
        if (pyr_watch_until && (int32_t)(pyr_watch_until - now) <= 0) pyr_watch_until = 0;
        rr_tick(now);     /* RR1: stav epizody zamku po REC (jen RAM) — pred krytem, ten z nej cte konec „Saving“ */
        kryt_tick(now);   /* KRYT2 (rl_task po fx_pwr_ev jen spi ⇒ po vypinaci se nevola) */
        if (&lvinfo_zoom_hide) {   /* KIB ZM1 (FX682): v lupe usera jadro nekresli info listy ML ani audio meter; ZM2 (FX683): po stisku lupy hned */
            const int hold = zm2_t && lv_dispsize == 1 && (int32_t)(now - zm2_t) < 700;   /* stisk lupy, Canon zoom jeste neprepnul */
            if (!hold) zm2_t = 0;
            const int prev = lvinfo_zoom_hide;
            lvinfo_zoom_hide = hold || gd1_lupa();
            if (zm2_clr || (!prev && lvinfo_zoom_hide)) {   /* plocha listu hned; letterbox Dim jen pri stisku (obdelnik pred lupou) a jen LCD */
                const int lb = zm2_clr && hdmi_code < 5, y1 = zm2_y1, y2 = zm2_y2;
                zm2_clr = 0; zm2_n++;
                BMP_LOCK( if (&lvinfo_zoom_clear) lvinfo_zoom_clear();
                          if (lb && y1 > 0 && y1 < 240) bmp_fill(COLOR_EMPTY, 0, 0, 720, y1);
                          if (lb && y2 > 240 && y2 < 480) bmp_fill(COLOR_EMPTY, 0, y2, 720, 480 - y2); )
            }
        }
        /* SV1 (user 12.11.): zluta hlaska „Saving...“ vpravo nahore (PL83/PL90) pryc — konec klipu zakryva kryt „Saving clip“ (KRYT2);
         * mimo kryt (napr. kontrola FIRE PL80 po restartu LV do 35 s po klipu) se kreslila bez ukladani a na HDMI ujizdela doprava. */
        if (fb_by_bounce && (int32_t)(now - fb_bounce_until) > 0) { fb_by_bounce = 0; if (!bs_active && !ps.gui_grab && !ky_st) { canon_gui_enable_front_buffer(0);   /* PL42; KRYT2: gate otevre konec krytu */
                lvfix_cr86[12]++; if (CR86_GM() == 86 && !gui_menu_shown()) { lvfix_cr86[13]++; lvfix_cr86[14] = now; } } }   /* FX527 CR86: kdo otevira gate pri GUI 86 */
        {   static uint32_t fbw_t = 0;   /* FX527 CR86 FBW: tady (bezi ve vsech rezimech vc. sezeni prehravace), ne v kib_ov_tick (stoji v 1x3/3x3) */
            if (lv && CR86_GM() == 86 && !gui_menu_shown() && !canon_gui_front_buffer_disabled()) {
                lvfix_cr86[9]++; lvfix_cr86[11] = now;
                if (!fbw_t) fbw_t = now | 1u; else if (now - fbw_t > lvfix_cr86[10]) lvfix_cr86[10] = now - fbw_t;
            } else fbw_t = 0; }
        RLPH(10);
        if (!kg_on && ml_shutdown_requested && !RECORDING) kg_on = 2;   /* FX97 fallback: SHUT_REQ bez udalosti vypinace / konec REC */
        RLPH(11); if (cl && cl->tick) cl->tick(now);   /* PL1: prehravac (lvplay) — pl_step + pl_draw */
        RLPH(12); for (int k = 0; k < LVFIX_DIAG_NSLOT; k++) { const struct lvfix_diag_hooks *h = dh[k]; if (h && h->tick) h->tick(now); }   /* UK1: kit (lvdbg/lvtest); prod: dh = 0 */
        /* PL58: cb_step (diag + auto log CBARnn) vypnut — diagnostika hotova, zbytecna zatez LV */
        RLPH(13); { static uint32_t wt = 0, ws = 0; if (now - wt >= 200u) { wt = now; int sec = (now - ws >= 1000u); if (sec) ws = now; wd_step(now, sec); } }   /* BETA9: 5×/s */
        lvg_tick(now);   /* LVG1: kontrola 3 s po reinitu */
        ab1_step(now);   /* AB1: recon pomaleho sezeni (jen debug kit, pasivne) */
        DIAG_EV(LVFIX_EV_TSR, now);   /* TS1: casova rada po sekundach (kit, pasivne) */
        RLPH(14);
        /* UK8 C2: automat rl_state (0 ceka / 1 klip bezi do RL_MS / 2 po klipu do obnovy FIRE + R0 + 3 s) zustava v lvfix jen kvuli
         * udalostem kitu (zamek ho od FX594 necte — TODO douklid: presun do lvdbg); sber a zapis REC logu LVR (MOD49/50/63/64, RS1, HFR1, PL72) = kit pres DIAG_EV (bez kitu nic). */
        if (rec && !was && !rl_state) {
            t0 = now; rl_state = 1;
            DIAG_EV(LVFIX_EV_LVR_START | LVFIX_EV_F_REC, now);
        }
        if (was && !rec) { t_recend = now; rr_raw = rr_np != rr_npl ? 1u : 0u; rr_npl = rr_np; rr_recend = now ? now : 1u; if (rl_state) DIAG_EV(LVFIX_EV_LVR_RECEND, now); }   /* PL83; FX349 RS1; RR1: RAW klip = PREPARING od minuleho konce */
        was = rec;
        if (!rl_state) continue;
        /* PL67: zapis LVR NIKDY behem REC — 04.10. kamera umirala uprostred zapisu logu (LVR useknute, „busy“, nejde stop REC
         * ani vypnout ⇒ baterka) = soubeh nasich FIO zapisu s mlv_lite (CF+SD). Data se sesbiraji jako drive (prvnich 15 s),
         * zapis az 3 s po konci REC; novy klip mezitim se neloguje (rl_state 2). */
        if (rl_state == 2) {
            if (!rec && !pr_state && !r0_hold && t_recend && now - t_recend >= 3000u && !gui_menu_shown()) { DIAG_EV(LVFIX_EV_LVR_WRITE, now); rl_state = 0; }   /* PL68: az po obnove FIRE; R0: klip 1x1 az po STOPPED */
            continue;
        }
        DIAG_EV(LVFIX_EV_LVR_RUN | (rec ? LVFIX_EV_F_REC : 0), now);
        if (now - t0 >= RL_MS || !rec) {
            DIAG_EV(LVFIX_EV_LVR_END | (rec ? LVFIX_EV_F_REC : 0), now);
            rl_state = 2;   /* PL67: jen sber, zapis po REC */
            if (!rec && !t_recend) t_recend = now;
        }
    }
}
/* REL2a (28.10.): debug kit pritomen (lvdbg se pripojil jako slot 0 diag API) ⇒ ostatni moduly ukazi sve testovaci polozky menu (lvplay); bez lvdbg = release.
 * Po odpojeni zustava 1 (jako driv: kit se odpojuje jen pri deinitu). */
volatile int lvfix_dbgkit = 0;
/* UK1 diag API: attach = ulozit ukazatel klienta a predpocitat tapy (kazdy tap max 1 klient). Slot 0 = lvdbg (zapne lvfix_dbgkit), 1 = lvtest. */
static int diag_attach(int slot, const struct lvfix_diag_hooks *h)
{
    if (slot < 0 || slot >= LVFIX_DIAG_NSLOT || lvfix_blocked) return -1;
    if (slot == LVFIX_DIAG_SLOT_DBG && h) lvfix_dbgkit = 1;
    const struct lvfix_diag_hooks *o = dh[slot ^ 1];
    if (h && o && ((h->engio && o->engio) || (h->edo && o->edo) || (h->rov && o->rov) || (h->ev && o->ev) || (h->stop && o->stop) || (h->win && o->win) || (h->start && o->start)
                   || (h->ev2 && o->ev2) || (h->log && o->log))) return -2;
    dh_engio = 0; dh_edo = 0; dh_rov = 0; dh_ev = 0; dh_stop = 0; dh_win = 0; dh_start = 0; dh_ev2 = 0; dh_log = 0;   /* prepnuti: tapy nejdriv vypnout (hak si ukazatel cte jednou) */
    dh[slot] = h;
    const struct lvfix_diag_hooks *a = dh[0], *b = dh[1];
    dh_engio = (a && a->engio) ? a->engio : (b && b->engio) ? b->engio : 0;
    dh_edo   = (a && a->edo)   ? a->edo   : (b && b->edo)   ? b->edo   : 0;
    dh_rov   = (a && a->rov)   ? a->rov   : (b && b->rov)   ? b->rov   : 0;
    dh_ev    = (a && a->ev)    ? a->ev    : (b && b->ev)    ? b->ev    : 0;
    dh_stop  = (a && a->stop)  ? a->stop  : (b && b->stop)  ? b->stop  : 0;
    dh_win   = (a && a->win)   ? a->win   : (b && b->win)   ? b->win   : 0;
    dh_start = (a && a->start) ? a->start : (b && b->start) ? b->start : 0;
    dh_ev2   = (a && a->ev2)   ? a->ev2   : (b && b->ev2)   ? b->ev2   : 0;
    dh_log   = (a && a->log)   ? a->log   : (b && b->log)   ? b->log   : 0;
    return 0;
}
static void lvf1_upd(void)   /* LVF1 (FX710): x1 STOP (kazdy snimek) — rozhodnuti pro okno tohoto snimku; jen RAM + crop_mood_hfr(2) (crop_rec, RAM) */
{
    lvfix_lvf1[0] = 1u;
    if (RECORDING || fx_pwr_ev || PL_HW_ON || lv_dispsize != 1 || ps.on || (e2_arm | e3_left | e3_route | e2_state) || x5d_trk || dh_engio || dh_edo || hfr_run()
        || !&crop_mood_hfr || crop_mood_hfr(10) != 1) { lvf1_act = 0; lvfix_lvf1[1] = 0; return; }   /* jen 3x3 40p LV (id radku 40, K-D FX719; jako E40) */
    lvfix_lvf1[2]++;
    lvf1_act = 1u; lvfix_lvf1[1] = 1u; lvfix_lvf1[3]++;
}
static int __attribute__((noinline)) lvf1_filt(const uint32_t *regs)   /* LVF1 (FX710): 1 = _EngDrvOut odfiltrovat; zive jen RAM — REC / zbrojeni / zmena rezimu mezi STOPy ⇒ act 0 do dalsiho STOP */
{
    if (RECORDING) { lvf1_act = 0; return 0; }
    if (PL_HW_ON || (e2_arm | e3_left | e3_route | e2_state) || x5d_trk || dh_engio || hfr_run()) { lvf1_act = 0; lvfix_lvf1[8]++; return 0; }
    const uint32_t r = regs[0]; lvfix_lvf1[4]++;
    if (r != 0xC0F42000u && r != 0xC0F380F0u && r != 0xC0F383D4u && r != 0xC0F383DCu) { lvfix_lvf1[5]++; return 1; }   /* propustit CZ9 / e2_hook / X5T12 (jako K-D1) */
    lvfix_lvf1[6]++; return 0;
}
/* MOD61: obalky hooku (mereni casu v okne STOP→START) */
static void sslt_hook(uint32_t *regs, uint32_t *stack, uint32_t pc) { if (fx_pwr_ev) return; lm_sync(); hk_calls[0]++; sslt_hook_b(regs, stack, pc); }   /* 25x: lm_sync */
static void engio_hook(uint32_t *regs, uint32_t *stack, uint32_t pc) { if (fx_pwr_ev) return;
    if (kd1_act && RECORDING && regs[0] != 0xC0F42000u && regs[0] != 0xC0F380F0u && regs[0] != 0xC0F383D4u && regs[0] != 0xC0F383DCu) { r5_eng++; kd1_c[1]++; return; }   /* K-D1 predfiltr */
    if (RECORDING) {
        if (!r5_keep && !og2_rec) { if (in_win) eng_rwin++; return; }   /* FX250: PL64 zase hned na zacatku (X5T16/X5T12 jen x5 mimo REC); citac EDO v okne za REC; OG5: a1 OG2 za REC */
    }
    if (lvf1_act && lvf1_filt(regs)) return;   /* LVF1 (FX710): predfiltr mimo REC ve 3x3 40p — az ZA navraty za REC (K-D1, PL64 beze zmeny); telo noinline (registry REC cesty jako FX709) */
    if (x5d_trk) x5d_poll();   /* X5T16 */
    uint32_t xa;
    if ((regs[0] == 0xC0F383D4u || regs[0] == 0xC0F383DCu) && (xa = x5_wm) >= 3270u && xa <= 3273u
        && crop_preset_index == 3 && (uint32_t)crop_x5_w == xa) {   /* X5T12 R2: predpocitany rezim (m0_tick) + levna ziva kontrola (prepnuti presetu), ne x5_act() ~470×/snimek */   /* X5T8b: okno leve/prave dlazdice (crop_rec pise levou); X5T9: x5_wt */
        uint32_t x1 = ((xa == 3270u) ? x5_win_tile() : x5_wt) ? 349u : 29u, x2 = x1 + 507u;
        regs[1] = (regs[0] == 0xC0F383D4u) ? (0x822A8000u | x1) : (0x85428000u | x2); x5_wsub++; }
    if (RECORDING) { if (r5_keep || og2_rec) { r5_eng++; hk_calls[1]++; if (kd1_act) kd1_c[2]++;
            engio_hook_b(regs, stack, pc); }
        return; }   /* PL64: za REC hned (jako FIRE_BETA: engio za REC nic) — Canon okno +130 us od 28.09.; FX233: s R5 a1 hak i za REC (bez m15; v x5 lvfix_on 0 ⇒ engio_fast ne) */
    { void (*const t)(const uint32_t *) = dh_engio; if (t) t(regs); }   /* UK1: diag tap (lvtest Canon path log); bez kitu 0 */
    hfr_eng(regs);   /* HFR60: init 3x3 45–59.94 (mimo REC) */
    hk_calls[1]++; if (in_win) eng_win++; engio_hook_b(regs, stack, pc); }
static void edo_hook(uint32_t *regs, uint32_t *stack, uint32_t pc) { if (fx_pwr_ev) return; if (RECORDING) return;
    if (lvf1_act && !PL_HW_ON && !(e2_arm | e3_left | e3_route | e2_state) && !dh_edo && !hfr_run()) { lvfix_lvf1[7]++; return; }   /* LVF1 (FX710): predfiltr mimo REC ve 3x3 40p */
    lm_sync();   /* PL64; 25x: lm_sync */
    hfr_edo(regs);   /* HFR60: init 3x3 45–59.94 */
    { void (*const t)(const uint32_t *) = dh_edo; if (t) t(regs); }   /* UK1: diag tap */ hk_calls[3]++; edo_hook_b(regs, stack, pc); }
static void rov_hook(uint32_t *regs, uint32_t *stack, uint32_t pc) { if (fx_pwr_ev) return;
    if (rq.on && RECORDING) { const uint32_t b = regs[0], n = rq.n; for (uint32_t i = 0; i < n; i++) if (rq.a[i] == b) { rq.hit++; return; } }   /* FX250 HP: naucene rc_skip listy hned zpet */
    { void (*const t)(const uint32_t *) = dh_rov; if (t && !RECORDING) t(regs); }   /* UK1: diag tap (mimo REC) */ hk_calls[5]++; if (in_win) rov_win++; uint32_t t = hk_t0(); rov_hook_b(regs, stack, pc); hk_t1(t, 5, regs); }
/* HFLAT1 (29.10.2026, memory research_2026_10_29_noc/E_vypnout_stupen_pruhu.md §5, HYPOTEZA — <3 nohy): svisle pruhy 10/12 b v nahledu za REC (RAW cisty, prehravac cisty) = nejspis Hivshd H
 * (jedina sloupcova tabulka mezi RAW odbockou 0x10 a pushem; Canon ji nahrava KAZDY snimek: SetEDmac(0x18, r4[0x30]+0x1040, desc 0x325C0, 0x40000000) = H1st, pak r4[0x30] = H2nd; 2080 × u16).
 * Nahrada plochou tabulkou stejne velikosti (median zvlast sudych a lichych sloupcu) VSTUP derivace pres SetEDmac (vzor a1h_sed), jen za REC v 1x3 s analog bit depth 10/12/9/8 b a volbou On;
 * jinak Canon beze zmeny. Pasivne (i pri Off) 1x za zdrojovou adresu / zmenu podpisu (8 slov) opise obsah do logu (min/max/median/hlava). Bez cteni mimo RAM tabulku, bez MMIO. */
#define HF_N 2080u
#define HF_SL 4u   /* HFLAT2: FX407 [M] bad 6076/6486 = Canon cte tabulku z vic nez 2 adres ⇒ klic podle OBSAHU (podpis), 4 sloty */
static uint16_t hf_buf[HF_SL][HF_N] __attribute__((aligned(64)));
static volatile uint32_t hf_nsl = 0;
/* HFLAT5 (14.11., memory research_2026_11_12_4k_pruhy_zelena §3 A + 4): v x5 (X0 4K/UHD/3K, 3.5K = crop_preset_index 5) nahrava Canon Hivshd H STEJNE, jen jinym deskriptorem
 * a delkou: SetEDmac(0x18, r4[0x30]+0x1D40 / r4[0x30], desc 0x329AC, 0x40000000), 7488 B = 3744 u16 [K ROM FF4942B4–C8, FF4943C4–D4] ⇒ v X0 12 b za REC push ×4 + zdvih G+8
 * BEZ Flat = konfigurace „OFF G+8“, ktera v 1x3 mela pruhy [M 30.10.]; hf_sub v X0 0 [M FX605/FX621]. Sloty x5 (2 × 3744) ve stejnem bufferu (X0 a 1x3 nikdy soucasne);
 * sloty jen pro druh tabulky AKTIVNIHO presetu (1x3 = x1, index 5 = x5) ⇒ obcasna x1 tabulka v X0 [M seen +12 / 68 s] je nerozbije. */
#define HF_N5 3744u
static volatile uint32_t hf_kind = 0, hf5_seen = 0, hf5_sub = 0, hf5_reset = 0;
static inline uint16_t *hf_slot(uint32_t k) { return hf_kind == 5u ? (uint16_t *)hf_buf + k * HF_N5 : hf_buf[k]; }   /* x5: slot 1 od 7488 B (64 B zarovnani) */
static uint16_t hf_tmp[HF_N5 / 2u];
static volatile uint32_t hf_src[HF_SL], hf_sig[HF_SL], hf_seen, hf_sub, hf_bad, hf_chg;
static uint32_t hf_med[HF_SL][2], hf_min[HF_SL], hf_max[HF_SL], hf_dist[HF_SL];
static uint16_t hf_head[HF_SL][8];
static void hf_sort(uint16_t *a, uint32_t n) { for (uint32_t gap = n / 2u; gap; gap /= 2u) for (uint32_t i = gap; i < n; i++) { uint16_t v = a[i]; uint32_t j = i; while (j >= gap && a[j - gap] > v) { a[j] = a[j - gap]; j -= gap; } a[j] = v; } }
static int8_t hf_adj[4];   /* PVS1: soucet k hodnotam tabulky po fazich (slot&1)*2 + sudy/lichy sloupec — jen test (menu Debug -> Preview sweep), 0 = beze zmeny */
static uint8_t hf_bm[HF_SL];   /* HFLAT3: rezim, pro ktery je slot postaven (1 Smooth, 2 Flat) */
static void hf_build(uint32_t k, uint32_t sa, uint32_t mode, uint32_t n)   /* HFLAT5: n = delka tabulky (x1 2080, x5 3744) */
{
    volatile const uint16_t *s = (volatile const uint16_t *)(sa | 0x40000000u);
    volatile uint16_t *w = (volatile uint16_t *)((uint32_t)hf_slot(k) | 0x40000000u);
    uint32_t mn = 0xFFFFu, mx = 0;
    for (uint32_t i = 0; i < n; i++) { uint32_t v = s[i]; if (v < mn) mn = v; if (v > mx) mx = v; }
    for (uint32_t ph = 0; ph < 2u; ph++) {
        for (uint32_t i = 0; i < n / 2u; i++) hf_tmp[i] = s[2u * i + ph];
        hf_sort(hf_tmp, n / 2u);
        hf_med[k][ph] = hf_tmp[n / 4u];
        if (ph == 0) { uint32_t d = 1; for (uint32_t i = 1; i < n / 2u; i++) if (hf_tmp[i] != hf_tmp[i - 1u]) d++; hf_dist[k] = d; }
    }
    if (mode == 2u) for (uint32_t i = 0; i < n; i++) w[i] = (uint16_t)hf_med[k][i & 1u];   /* Flat (FX408): zelený nadech pres cely obraz [M user] — ztrata pomaleho barevneho prubehu */
    else {   /* HFLAT4 Smooth: FX409 [M user] klouzavy MEDIAN = zelený nadech vic tam, kde bylo pruhu vic ⇒ [O] zlomkovy zisk Canon vyjadruje strídanim o 1 krok mezi sousednimi sloupci (= pruhy; krok 1/512 × pedestal ~2047 ≈ 4 LSB),
         * medián zlomek zahodi ⇒ posun pedestalu po fazich (tint). Misto toho: bloky 32 odberu jedne faze, PRESNY PRUMER bloku zachovan (celociselne: r odberu o 1 vyssi v souvisle rade, zbytek base; rade se strida zacatek/konec po blocich),
         * nuly (OB sloupce) zustavaji 0 a do prumeru nejdou ⇒ jemne stridani pryc, v bloku max 1 schod, mistni prumer zisku (barva, jas) beze zmeny. */
        for (uint32_t ph = 0; ph < 2u; ph++) {
            for (uint32_t i = 0; i < n / 2u; i++) hf_tmp[i] = s[2u * i + ph];
            for (uint32_t b0 = 0, bi = 0; b0 < n / 2u; b0 += 32u, bi++) {
                const uint32_t b1 = b0 + 32u < n / 2u ? b0 + 32u : n / 2u;
                uint32_t sum = 0, n = 0;
                for (uint32_t i = b0; i < b1; i++) if (hf_tmp[i]) { sum += hf_tmp[i]; n++; }
                if (!n) { for (uint32_t i = b0; i < b1; i++) w[2u * i + ph] = 0; continue; }
                const uint32_t base = sum / n, r = sum - base * n;   /* r odberu dostane base + 1 */
                uint32_t seen = 0;
                for (uint32_t i = b0; i < b1; i++) {
                    if (!hf_tmp[i]) { w[2u * i + ph] = 0; continue; }
                    const uint32_t hi = (bi & 1u) ? (seen >= n - r) : (seen < r);   /* sudy blok: +1 na zacatku, lichy: na konci */
                    w[2u * i + ph] = (uint16_t)(base + (hi ? 1u : 0u)); seen++;
                }
            }
        }
    }
    { const int a0 = hf_adj[(k & 1u) * 2u], a1 = hf_adj[(k & 1u) * 2u + 1u];   /* PVS1 */
      if (a0 || a1) for (uint32_t i = 0; i < n; i++) { const int a = (i & 1u) ? a1 : a0; if (w[i] && a) w[i] = (uint16_t)((int)w[i] + a); } }
    hf_bm[k] = (uint8_t)mode;
    for (uint32_t i = 0; i < 8u; i++) hf_head[k][i] = s[i];
    hf_min[k] = mn; hf_max[k] = mx; hf_src[k] = sa;
}
static void lvfix_hflat_adj(int a0, int a1, int a2, int a3)   /* PVS1: pro lvtest (diag API v3 tel) — nastavit korekce a vynutit prestavbu tabulek (mimo REC, v dalsim volani) */
{
    hf_adj[0] = (int8_t)a0; hf_adj[1] = (int8_t)a1; hf_adj[2] = (int8_t)a2; hf_adj[3] = (int8_t)a3;
    for (uint32_t k = 0; k < HF_SL; k++) hf_bm[k] = 0xFFu;
}
static int lvfix_rs_tear(void) { return (int)rs_tear; }   /* PVS4: roztrzene snimky klipu (lvtest, tel) */
static int lvfix_hflat_sub(void) { return (int)(hf_sub + hf5_sub); }   /* PVS2: pocet nahrazeni (lvtest, tel); HFLAT5: + x5 */
static void hflat_sed(uint32_t *regs)
{
    if (regs[0] != 0x18u || regs[3] != 0x40000000u) return;
    const uint32_t kind = regs[2] == 0x325C0u ? 1u : regs[2] == 0x329ACu ? 5u : 0u;   /* HFLAT5: x1 H (2080) / x5 H (3744) */
    if (!kind) return;
    if (kind == 1u) hf_seen++; else hf5_seen++;
    const int pi = &crop_preset_index ? crop_preset_index : -1;
    if (pi != (kind == 5u ? 5 : 1)) return;   /* HFLAT5: sloty jen pro druh tabulky aktivniho presetu (1x3 x1, index 5 x5); jinde Canon beze zmeny jako dosud */
    if (kind != hf_kind) { hf_kind = kind; hf_nsl = 0; }   /* sdileny buffer ⇒ jiny druh = sloty znovu */
    const uint32_t n = kind == 5u ? HF_N5 : HF_N, nsl = kind == 5u ? 2u : HF_SL;
    const uint32_t sa = regs[1] & ~0x40000000u;
    volatile const uint16_t *s = (volatile const uint16_t *)(sa | 0x40000000u);
    const uint32_t sig = s[2] * 31u + s[100] * 17u + s[517] * 13u + s[1034] * 7u + s[1301] * 5u + s[1700] * 3u + s[2002] * 11u + s[2078];
    const uint32_t mode = &crop_mood_hflat && crop_mood_hflat() == 2 ? 2u : 1u;   /* 0 Off a 1 Smooth stavi Smooth (pasivni dump), 2 Flat */
    uint32_t k = 0; while (k < hf_nsl && hf_sig[k] != sig) k++;
    if (k == hf_nsl && hf_nsl >= nsl && kind == 5u && !RECORDING) { hf_nsl = 0; k = 0; hf5_reset++; }   /* HFLAT5: x5 jen 2 sloty ⇒ dalsi obsah mimo REC = sloty znovu */
    if (k == hf_nsl) { if (hf_nsl >= nsl) { hf_bad++; return; } hf_build(k, sa, mode, n); hf_sig[k] = sig; hf_nsl = k + 1u; hf_chg++; }   /* nova tabulka (obsah) ⇒ vlastni slot */
    else if (hf_bm[k] != mode && !RECORDING) { hf_build(k, sa, mode, n); hf_chg++; }   /* zmena rezimu v menu (mimo REC) ⇒ prestavit */
    const int act = &crop_mood_hflat && crop_mood_hflat() && RECORDING
        && &mlvl_bits[0] && mlvl_bits[2] != 0 && mlvl_bits[2] < 5u && hf_max[k] != hf_min[k];   /* preset uz overen nahore (HFLAT5) */
    if (!act) return;
    regs[1] = ((uint32_t)hf_slot(k)) | 0x40000000u; if (kind == 5u) hf5_sub++; else hf_sub++;
}
static void sed_hook(uint32_t *regs, uint32_t *stack, uint32_t pc) { if (fx_pwr_ev) return; lm_sync(); hk_calls[6]++; if (in_win) sed_win++; hflat_sed(regs); a1h_sed(regs); x5t0_sed(regs); sed_hook_b(regs, stack, pc); }   /* X5T0; FX165: a1h_sed (V-tabulka HIV) pred zaznamem M0 */
static void ssd_hook(uint32_t *regs, uint32_t *stack, uint32_t pc) { if (fx_pwr_ev) return; lm_sync(); hk_calls[7]++; x5_ssd_hook(regs); hfrr_ssd_hook(regs); hfr_ssd(regs); ssd_hook_b(regs, stack, pc); }   /* HFR60: slot k1 V rada (po pasivnim zachytu HFRR) */   /* X5T0/X5T1; HFRR: x1 slot 3x3 (pasivni) */
static void pya_gr_hook(uint32_t *regs, uint32_t *stack, uint32_t pc) { if (fx_pwr_ev) return; hk_calls[9]++; pya_gr_hook_b(regs, stack, pc); }
static void pya_aw_hook(uint32_t *regs, uint32_t *stack, uint32_t pc) { if (fx_pwr_ev) return; hk_calls[10]++; pya_aw_hook_b(regs, stack, pc); }
extern int GetSizeOfMaxRegion(int *max_region);   /* Canon (jadro: mem.c GetMaxRegionForAllocateMemory) */
/* UK8 C1: diag pool (LVR historie, E12/E7 zaznam prehravace, TS1) NEALOKUJE lvfix — v prod zadna diagnosticka pamet a lvfix
 * na ni nezavisi (driv: pool selhal ⇒ lvfix NEAKTIVNI). Kit (lvdbg) v hooks.init: n = mem(0, 0), alokuje, mem(p, n); lvfix jen
 * rozdeli. Bez poolu jsou ukazatele 0 a zapisovace nic nezaznamenaji (rl_add, e12_note, e7_*, tsr_tick). */
static uint32_t diag_mem(void *pv, uint32_t got)   /* p = 0 ⇒ potrebna velikost; jinak 0 = prijato, 1 = odmitnuto (mala / pamet obrazu Canonu) */
{
    uint32_t o[9], n = 0;
#define MEM1_ADD(i, b) do { n = (n + 31u) & ~31u; o[i] = n; n += (uint32_t)(b); } while (0)
    MEM1_ADD(0, RL_HIST);
    MEM1_ADD(4, E12_N * 4u * 3u + E12_N * 2u); MEM1_ADD(5, D4_N * E7_NR * 4u * 2u); MEM1_ADD(6, 4u * 2u * 128u * 4u);
    MEM1_ADD(7, TSR_N * sizeof(tsr_e)); MEM1_ADD(8, TSR_BUF_SZ);
#undef MEM1_ADD
    n = (n + 31u) & ~31u;
    if (!pv) return n + 32u;
    uint8_t *p = pv;
    if (got < n + 32u || !mem1_low((uint32_t)p) || mem1_pool || lvfix_blocked) return 1;   /* nikdy do pameti obrazu Canonu */
    memset(p, 0, n + 32u);
    uint8_t *b = (uint8_t *)(((uint32_t)p + 31u) & ~31u);
    rl_hist = (char *)(b + o[0]);
    e12_a = (uint32_t *)(b + o[4]); e12_v = e12_a + E12_N; e12_nv = e12_v + E12_N; e12_src = (uint8_t *)(e12_nv + E12_N); e12_fr = e12_src + E12_N;
    e7_st = (void *)(b + o[5]); e7_sp = e7_st + D4_N; e7_blk = (void *)(b + o[6]);
    tsr_r = (tsr_e *)(b + o[7]); tsr_buf = (char *)(b + o[8]);
    mem1_pool = (uint32_t)p; mem1_sz = n + 32u;
    return 0;
}
static unsigned int cam_dump_init(void)
{
    if (!is_camera("5D3", "1.2.3")) { lvfix_blocked = 1; printf("lvfix: only for 5D3 1.2.3 => disabled\n"); return 1; }   /* U0: ROM patche a MMIO jen pro 5D3 1.2.3; chyba initu ⇒ ML vypne cbr + prop handlery, API vraci 0 */
    {   int mx = 0; mem1_free0 = (uint32_t)GetFreeMemForAllocateMemory(); if (!GetSizeOfMaxRegion(&mx)) mem1_max0 = (uint32_t)mx;   /* MEM1: AllocateMemory hned po nacteni modulu */
        const struct lvfix_diag_hooks *k = dh[LVFIX_DIAG_SLOT_DBG]; if (k && k->init) k->init(); }   /* UK8 C1: kit si alokuje diag pool (prod nic) */
    sk_fn =((void *)mlv_rec_skip_frames != (void *)ret_0) ? mlv_rec_skip_frames : 0;   /* PL65: zahazovani jen na startu klipu (SK_OK) */
    if ((void *)mlv_rec_register_cbr != (void *)ret_0) pr_cbr = mlv_rec_register_cbr(1u << 3, (void *)pr_stopped_cbr, 0) ? 1u : 0u;   /* PL68 */
    if ((void *)mlv_rec_register_cbr != (void *)ret_0) r0_cbr = mlv_rec_register_cbr((1u << 7) | (1u << 3), (void *)r0_rec_cbr, 0) ? 1u : 0u;
    r4b_sem = create_named_semaphore("lvfix_r4b", 0);   /* R4b1 */
    ky_sem = create_named_semaphore("lvfix_kryt", 1);   /* KRYT2: paleta (tik vs kryt_yield) */   /* R0: PREPARING / STOPPED */
    bs_pal0 = (uint32_t)shamem_read(LCD_Palette[0]);   /* KIB: paleta indexu 0 pri nacteni (kryci cerna = izolace jadra drzi) */
    if (bs_on) { { struct tm t; LoadCalendarFromRTC(&t); ia_cand = ia_sel(t.tm_mon, t.tm_mday); }   /* alternate intro page */
        intro_t0 = (uint32_t)get_ms_clock() | 1u; bs_active = 1; be_install();
        /* KIB: obrazovku od startu kresli jadro (boot_screen.h; bez hlasky „Config“, paleta kryje zivy obraz) ⇒ jen prevzit;
         * vlastni cerny podklad jen kdyz jadro obrazovku nezobrazilo */
        if (boot_screen_active()) boot_screen_claim(); else bs_fill(COLOR_BLACK);   /* HF3 */
        /* GDI1 (user 29.10.: s Global Draw ON se pres intro ukazal overlay ML a mezi tim probliknul zivy obraz): GD VYP po dobu uvodni obrazovky, bs_end ho vrati */
        if (&kib_global_draw_lv) bs_gd_prev = kib_global_draw_lv(0) & 1;
        /* FX361: prio 0x1d (driv 0x1e). FX360 [M] 2/2: jadro ml_init (0x1e) ~1,9 s po startu vola scan_A5A5 (5D3: 16 MB ROM1 po slovech, ~1,6 s CPU
         * naplno, pak uloha konci = tskmon „?“ 1595/1599 ms) ⇒ bs_task se stejnou prioritou cekal 3,3–3,4 s v msleep (faze 2 az +3,9 s);
         * b1455_ctl (0x1d) CPU dostaval. UI uloha boot screen nad tim (spotreba ~0,1 s za cele intro). */
        task_create("lvfix_boot", 0x1d, 0x1000, bs_task, 0); }   /* PL42: hned pri nacteni modulu; PL46 diag hacky */
    {   void *bb = fio_malloc(1440u * 100u + 64u);   /* PL40: cerna plocha pro DMA mazani pruhu (UYVY 0) */
        if (bb) { bars_blk = (uint8_t *)((((uint32_t)bb + 31u) & ~31u) | 0x40000000u); memset(bars_blk, 0, 1440u * 100u); } }
    task_create("lvfix_rlog", 0x1f, 0x2000, rl_task, 0);   /* MOD49: 15 s REC log. FX75 (10.10.): 4 kB ⇒ 12 kB, FX76: 8 kB (retezy max ~3,5 kB; setrit haldu) — v rl_task bezi i tick prehravace (pl_tick)
                                                            * a tick autotestu (lvtest t0_tick 588 B + cteni hlavicek klipu + FIO); FX74 T2 ⇒ ML „stack overflow“ (tskmon, free < 256) */
    for (int m = module_get_next_loaded(-1); m >= 0; m = module_get_next_loaded(m)) {
        const char *mn = module_get_name(m);
        if (mn && !strcmp(mn, "cam_dump")) { lvfix_blocked = 1; break; }
    }
    if (lvfix_blocked) { printf("lvfix: cam_dump nacten => lvfix NEAKTIVNI\n"); return 0; }
    r1_set((uint32_t)get_ms_clock());   /* R1: hned pri nacteni, pred ctl_task (kdyz obraz EEKO jeste neni, dokonci rl_task) */
    vbr_alloc();      /* B1362 — pamet pri nacteni modulu, NE za behu LV */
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
    dg_ret = patch_hook_function(0xFF1FA244u, 0xE92D4FF8u, &dg_hook, "lvfix: AddExMem1Unit DMA straz");   /* FX279: ocekavana instrukce push {r3-fp,lr} [K ROM1.BIN] */   /* PL37 (aktivni jen dg_on) */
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
   /* FX58 — VYP ⇒ ROM hacek ani neinstalovat (cache slot 0x7E0 volny) */
    {   uint32_t a = (uint32_t)&edmac_raw_slurp, ins = MEM(a); slr_inst = 1;   /* FX59: oprava (ne diagnostika) ⇒ vzdy, v initu s ostatnimi hacky */
        uint32_t v = (uint32_t)&raw_lv_vsync, site = 0, ns = 0;   /* FX246 ES: presne 1 BL edmac_raw_slurp v raw_lv_vsync ⇒ es_gate (slot patche misto hacku FX59) */
        for (uint32_t i = 0; i < 96u; i++) { const uint32_t pc = v + 4u * i; if (MEM(pc) == BL_INSTR(pc, a)) { site = pc; ns++; } }
        const int32_t off = (int32_t)((uint32_t)&es_gate - site - 8u);
        if (ns != 1u) es_ret = -10 - (int)ns;
        else if (off < -0x2000000 || off >= 0x2000000) es_ret = -20;
        else { es_ret = patch_instruction(site, MEM(site), BL_INSTR(site, &es_gate), "lvfix: FX246 ES slurp gate"); if (!es_ret) { es_site = site; es_ok = 1u; slr_ret = 0; } }
        if (!es_ok) slr_ret = fg_safe(ins) ? patch_hook_function(a, ins, slr_hook, "lvfix: FX59 wait for RAW ch4") : -2; }
    kg_install();   /* FX97 brana karty — datovy patch 10 literalu veneeru jadra ML + samotest */

    bp_init_end = (uint32_t)get_ms_clock();   /* KIB: radek v BOOTFIX (bs_end) */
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
    prod_task_stop = 1;   /* B1400 — zastav probe task pred uvolnenim modulu */
    if (hd_suite) {
        if (hd_via == 1) srm_free_suite(hd_suite); else shoot_free_suite(hd_suite);
        hd_suite = 0;
    }
    if (hd_ptr) { free(hd_ptr); hd_ptr = 0; }
    return 0;
}

/* UK8: tabulka stavu lvfix pro kit (GENEROVANO kitgen.py: lvfix_dst.h + lvfix_dst_init.inc) — na konci, za vsemi definicemi */
#include "lvfix_dst.h"
#include "lvfix_dst_init.inc"
/* UK1 diag API v1 (definice diag_attach u lvfix_dbgkit) */
static int diag_attach(int slot, const struct lvfix_diag_hooks *h);
static uint32_t diag_mem(void *pv, uint32_t got);   /* UK8 C1 (definice u cam_dump_init) */
/* FL2 (v3): test hlidace z kitu (driv polozka lvfix „1x3 test watchdogu“) — LVG1 injekce D1 (develop „< 1/2 celych“) na ms: cesta detekce → arbitr →
 * reinit → kontrola bez skutecne poruchy; jen az je hlidac naucen (wd_have). Volat jen z hooks.tick (rl_task — lvg_log pise jako driv z rl_task). */
static int diag_inject(int kind, uint32_t ms)
{
    if (kind != LVFIX_INJ_D1 || !ms || ms > 10000u || lvfix_blocked || fx_pwr_ev || !wd_have) return -1;
    const uint32_t now = (uint32_t)get_ms_clock();
    wd_inj_until = (now + ms) | 1u; wd_test_n++; lvg_log(now, LVG_TEST, 1, "TEST: injekce D1 na 3 s");
    return 0;
}
static const struct lvfix_tel lvfix_tel_v3 = {   /* FL2: driv exporty jen pro kit */
    .rrs = lvfix_rrs, .hz = lvfix_hz, .k4 = lvfix_k4, .k4h = lvfix_k4h, .k4r = lvfix_k4r, .e40 = lvfix_e40, .hs_blk = &lvfix_hs_blk,
    .rs_tear = lvfix_rs_tear, .hflat_sub = lvfix_hflat_sub, .hflat_adj = lvfix_hflat_adj,
};
static const struct lvfix_diag lvfix_diag_v1 = {
    .ver = LVFIX_DIAG_VER, .size = (int)sizeof(struct lvfix_diag), .attach = diag_attach, .fio_ok = api_fio_ok, .build_id = LVFIX_BUILD,
    .tev = lvfix_tev, .tev_n = LT_N, .hk = hk_calls, .hk_n = HK_N, .lv_sec = api_lv_sec, .cfg = uk_cfg_tab, .cfg_n = (int)COUNT(uk_cfg_tab),
    .mem = diag_mem, .dst = &lvfix_dst, .dst_hash = LVFIX_DST_HASH, .dst_n = LVFIX_DST_N, .inject = diag_inject, .tel = &lvfix_tel_v3,
};
const struct lvfix_diag *lvfix_get_diag(int ver) { return (ver == LVFIX_DIAG_VER && !lvfix_blocked) ? &lvfix_diag_v1 : 0; }

MODULE_CONFIGS_START()
    MODULE_CONFIG(lvfix_cfg)
    MODULE_CONFIG(bs_on)
    MODULE_CONFIG(rl_on)   /* RL1 */
    MODULE_CONFIG(fit169)  /* FX62 */
    MODULE_CONFIG(eekocrop_cfg)   /* FX80 */
MODULE_CONFIGS_END()

/* FX28b: obsluha PROP_TERMINATE_SHUT_REQ v modulu ODSTRANENA — FX28 s ni dioda pri vypnuti i bez orezu */
MODULE_CBRS_START()
    MODULE_CBR(CBR_KEYPRESS_RAW, lvfix_keypress_raw, 0)   /* FX526 CR86: PRED CBR_KEYPRESS (MLEV_REDRAW = klavesa 0) */
    MODULE_CBR(CBR_KEYPRESS, lvfix_keypress, 0)   /* PL83 zamek Saving, CL2 */   /* B1420 — SW render capture -> LCD */
MODULE_CBRS_END()

MODULE_PROPHANDLERS_START()   /* APO2: Canon Auto power off (0 = vyprsel) ⇒ fx_pwr_enter */
    MODULE_PROPHANDLER(PROP_ICU_AUTO_POWEROFF)
    MODULE_PROPHANDLER(PROP_HDMI_CHANGE)        /* H1: externi vystup */
    MODULE_PROPHANDLER(PROP_HDMI_CHANGE_CODE)
    MODULE_PROPHANDLER(PROP_HOUTPUT_TYPE)
    MODULE_PROPHANDLER(PROP_USBRCA_MONITOR)
MODULE_PROPHANDLERS_END()

MODULE_INFO_START()
    MODULE_INIT(cam_dump_init)
    MODULE_DEINIT(cam_dump_deinit)
MODULE_INFO_END()
