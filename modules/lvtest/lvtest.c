/*
 * lvtest — AUTOTEST prehravace a zaznamu pro 5D3.123 (09.10.2026). T0 = prehravac, T1 = zaznam (REC) + prehrani noveho klipu.
 *
 * 09.10.: „tester modul, ktery vsechny moznosti sam proklika, hlidac to behem toho sleduje ⇒ otestujes kameru sam
 * a hned vidis, jestli ve vsech testech uspel a jestli je stable.“
 *
 * Jak: menu Debug → „LV autotest“ → Run T0 / Run T1. Zadna vlastni uloha (tabulka uloh DryOS je plna 101/104, prehravac bere 3) —
 * stavovy automat bezi z ticku prehravace (rl_task lvfix 10×/s, lvplay_tapi.h set_tick). Akce = presne to, co dela 
 * Play s vybranym klipem, ▲▼ jiny klip, MENU konec (lvplay_tapi), REC start/stop (schedule_movie_start/end = press_rec_button).
 * Krok = posloupnost akci (A_PLAY klip typu, A_GOTO za proudu, A_REC 5 s, A_PLAYNEW nejnovejsi klip). Usek prehravani: start ⇒ 6 s
 * proudu ⇒ verdikt z merenych hodnot: dekody a chyby, PB2 RAW zobrazeneho slotu / LCD YUV, PB4 velikosti snimku (vsechny stejne =
 * prazdny klip, 5 b/px), NOUZOVY UKLID v PnnSUM, navrat LV ⇒ OK / CHYBA (+ duvody); chybejici typ klipu ⇒ VYNECHANO.
 * Snimek LCD 360×240 UYVY na usek (ML/LOGS/<T>R<r>S<s><A-C>.YUV) ⇒ PC tools/t0_yuv2png.py ⇒ vizualni kontrola (agent / user).
 * Log ML/LOGS/<T>SUM.TXT (append): hlavicka s konfiguraci, „KROK …“ a akce PRED provedenim (pri zamrznuti je videt kde), radek na usek.
 * T1 (09.10. vecer): klipy M09-1706 a M09-1729 natocene PO prehravani v tomtez bootu = prazdne (kazdy snimek stejne velky);
 * 1701/1703/1704 natocene PRED prehravanim v poradku ⇒ T1 to overi primo.
 * T1c (10.10.): (1) novy klip se overuje ZE SOUBORU (A_CHECK: hlavicky VIDF po blocich, velikosti snimku) BEZ prehravani — T1b tim,
 * ze kazdy novy klip hned prehral, sam vyrabel „prvni REC po prehrani“ a falesne hlasil „prazdne az do restartu“; (2) „LCD cerne“
 * je chyba jen u svetle sceny (RAW prum − cerna z RAWI > 300), tmava scena (FX72 T1: LCD Y 7, snimek platny) = OK.
 * T2 STABLE (10.10., „stable nesmi projit bez kontroly LV mimo nahravani, behem nahravani atd.; LV nesmi vynechavat / opakovat
 * snimky; vsechny rezimy, prehravac, LV“): pro kazdy rezim (1x3 5.7K 2.46, 1x3 4.1K 16:9, 3x3 1080p — prepnuti tapi lv_goto = cesta
 * prehravace / Crop mood) okna LV mereni ze sekundoveho zaznamu lvfix (API 7 lv_sec: sw/full/lcd za s, opakovana pyramida 0x13 = lag,
 * zamrznuti, lv/pauza, 6804, epizody SSLT) + 2 snimky LCD (stejne = stoji): po prepnuti, po REC (15 s), po ML menu,
 * po prehravaci; REC 8 s s kontrolou klipu ze souboru CF (+SD .M00): pocet VIDF vs delka, cisla snimku bez mezer, velikosti ruzne.
 * Na konci navrat puvodniho rezimu. Log T2SUM.TXT; PC brana tools/stable_check.py T2 vyzaduje.
 * T2f / T3 (10.10., OCHRANA KARTY): lvplay uz mimo sezeni nesaha na SD (PB10). Test loguje priznaky Canon ovladace SD (dev+0x50 zamek po
 * chybe prenosu pri 160 MHz, dev+0x4C) pred/po kazdem REC a sezeni; spanning z ML/SETTINGS/mlv_lite.cfg; po prehrani noveho klipu
 * kontrola, ze SD cast (.M00) ma snimky (b_frames ze sezeni, cteno pri 96 MHz). SD cast chybi / REC selhal ⇒ dalsi kroky s REC se
 * VYNECHAJI (nepsat dal do karty), sd_fix (odemknout ovladac). Na konci testu sd_fix + hlaska „SAFE TO POWER OFF“ + pipnuti.
 * T3 = rychly SD test (~1,5 min): 2x REC 5 s + kontrola + prehrani noveho klipu.
 * T2g (10.10.): log testu se drzi v RAM (16 kB) a pise se VZDY CELY (FIO_CreateFile) — od vypnuti FX74 dava Canon na teto SD u KAZDEHO
 * pripojovaneho souboru (BOOTFIX, TnSUM, FIOGRD; open+seek end+write) samé nuly (94–97 %), jednorazove zapisy (Pnn, LVR) jsou OK;
 * i na STABLE_7 ⇒ stav exFAT karty, ne kod. T4 „FIO“ (3 s): create / append / append z uncached bufferu + cteni zpet na A: i B:
 * ⇒ FIOTEST.TXT (jeden zapis) + NotifyBox — overeni karty po formatu.
 * Menu otevrene za testu / konec LV ⇒ test prerusen. Bez lvplay (tapi v2) se nespusti. UI anglicky, logy a komentare cesky.
 * T2v16 (25.10.; „hlavne sledovat cistotu obrazu —
 * nevypadavaji / neopakuji se framy, nerozpadl se obraz, noise, pink frames, mozaika“; „at se na stable muzeme stoprocentne spolehnout“):
 * (1) zivost LCD po 100 ms: otisk 64 bodu ZOBRAZOVANEHO bufferu na teze adrese v case (pred fotakem bezi video) — v kazdem okne LV i za REC;
 * stal >= 1 s = CHYBA (vysvetleny zasekem lvfix LAD, ktery se opravil = VAROVANI); (2) citace udalosti lvfix (lvfix_tev: LAD / LAD-OFF,
 * neuplne snimky zaznamu 1x1) za krok a klip; (3) KONTROLA: opakovane snimky (stejna velikost po sobe), pocet snimku z mlv_lite i se spanningem;
 * (4) metriky snimku LCD (Y, U, V, |dY|) proti 1. oknu rezimu ⇒ odchylka = INFO + snimky L/M na kartu (prahy z cisteho behu); referencni snimek M kazdeho rezimu;
 * (5) dlouhy klip 3.3K 2.39 60 s, prehrani 1x3 se skokem na spanning klip; (6) na konci STABLE VERDIKT (VHODNY / S VYHRADOU / NEVHODNY / NEUPLNY).
 * XT1 (12.11.2026): rucni kroky README FX605 (A–G) / FX607 (2–8) jako cast
 * „Release extras“ (T2P12.TXT): 1. REC od zapnuti 3.3K 16:9 Full do samovolneho zastaveni 2×, FS7 nahledy (Full half, 3K, 3.5K), X0 Centre 14/12 b
 * po >= 30 s klidneho LV, 1x3 5.7K 60 s 2×. „All (STABLE)“ = nejdriv tato cast, pak dalsi faze (ch_list), brana beze zmeny (T2SUM.TXT) — vlastni log, protoze All sam
 * plni 128 kB log [M FX594 T2SUM 128 256 B, KROK 93/97] a 1. REC od zapnuti musi byt prvni REC behu. Popis u tabulky t2p_ext.
 * ⚠️ ML snprintf umi jen %d %x %08x %s (zadne %c — T01 tim rozbil log).
 */

#include <module.h>
#include <dryos.h>
#include <menu.h>
#include <property.h>
#include <propvalues.h>
#include <config.h>
#include <bmp.h>
#include <vram.h>
#include <shoot.h>
#include <lens.h>   /* PVS1: lens_info.raw_iso do logu */
#include <raw.h>    /* OBV (FX819): raw_info + struct raw_pixblock (profil leveho OB pruhu pri startu REC) */
#include <zebra.h>   /* T2v18: get_global_draw do logu OSD */
#include <notify_box.h>
#include <beep.h>
#include <powersave.h>   /* APO1: powersave_prohibit / permit (Auto power off po dobu testu) */
#include "../lvplay/lvplay_tapi.h"
#include "../lvfix/lvfix_api.h"
#include "../lvfix/lvfix_diag.h"   /* UK1: diag API lvfix (tick + tapy haku) */

#ifndef LVTEST_BUILD
#define LVTEST_BUILD "dev"
#endif

extern const struct lvplay_tapi *lvplay_get_tapi(int ver) __attribute__((weak));
static const struct lvplay_tapi *T = 0;
extern const struct lvfix_api *lvfix_get_api(int ver) __attribute__((weak));   /* T2: fire_mode (jen cteni); lv_sec z diag API (LSEC) */
/* FL2: citace lvfix jen pro kit cte lvtest pres diag API v3 (tel, tev) — driv weak exporty lvfix_*; makra drzi tvar weak symbolu
 * (bez lvfix = ukazatel 0 ⇒ &lvfix_x[0] == 0), TL / LTEV nastavi t0_attach. */
static const struct lvfix_tel *TL = 0;
static const volatile uint32_t *LTEV = 0;
static uint32_t (*LSEC)(uint32_t k, uint32_t *o, int n) = 0;   /* T2 okno LV: sekundovy zaznam lvfix (diag API lv_sec; driv lvfix_api) */
#define lvfix_hs_blk (*(TL ? TL->hs_blk : (const volatile uint32_t *)0))   /* RC5: kolikrat lvfix spolknul pulku spouste (nas overlay) */
#define lvfix_tev    (LTEV)                                                 /* T2v16: citace udalosti (lvfix_api.h LT_*), kumulativne od zapnuti */
#define lvfix_rrs    (TL ? TL->rrs : (const volatile uint32_t *)0)          /* RR1: stav posledni epizody zamku po REC (lvfix_api.h RRS_*) */
#define lvfix_k4r    (TL ? TL->k4r : (const volatile uint32_t *)0)          /* K4R (FX719; konstanta FX720): citace lvfix */
#define lvfix_e40    (TL ? TL->e40 : (const volatile uint32_t *)0)          /* E40: citace klipu lvfix (REC+ E40, detektor faze ½) */
#define lvfix_k4     (TL ? TL->k4 : (const volatile uint32_t *)0)           /* K4: strazce ch4 */
#define lvfix_k4h    (TL ? TL->k4h : (const volatile uint32_t *)0)
#define lvfix_hz     (TL ? TL->hz : (const volatile uint32_t *)0)           /* HZ1 (lvfix_api.h HZ_*) */
#define lvfix_hflat_sub (TL ? TL->hflat_sub : (int (*)(void))0)             /* lvfix: pocet nahrazeni H tabulky (Flat) */
static const struct lvfix_api *LF = 0;
extern int GetFreeMemForMalloc(void); extern int GetFreeMemForAllocateMemory(void);   /* T2d (FX76): pamet do logu (SD „File create error“ po FX74/75) */

/* ── scenare ── */
enum { C57 = 0, C57SD = 1, C41 = 2, CNAT = 3, NCAT };
static const char *const cat_name[NCAT] = { "5.7K CF", "5.7K+SD", "4.1K", "1080p" };
enum { A_END = 0, A_PLAY, A_GOTO, A_REC, A_PLAYNEW, A_CHECK, A_MODE, A_LVMEAS, A_MENU, A_BITS, A_FR, A_GATE, A_PREV, A_RECNOW, A_RECFULL, A_HZW, A_MHACK, A_CMS, A_CMO, A_V720, A_IFOK, A_ARM, A_DISO, A_BLK, A_HDMI, A_ZBP, A_ZBG, A_ZBS, A_DRISO, A_HP1, A_HP1S, A_LVRS, A_HDOG, A_PL7, A_HD7, A_X5F, A_R59, A_HFRM, A_PS, A_PSC, A_PSALL, A_PSST, A_PSM, A_TKW, A_HUF, A_A3, A_R13, A_DFMT, A_ZM, A_KEY, A_WAIT, A_MASH, A_RSK, A_GAL, A_VMS, A_CSC, A_RATE };   /* A_VQDM (VQ3 zaznamnik Canon DebugMsg) a A_NOHOLD (MK2 paka mlvl_idle_nohold) odlozeny po vyreseni Err70 (git show fx1053:modules/lvtest/lvtest.c) */
/* A_CHECK (T1c): nejnovejsi klip ze souboru, bez prehravani; A_REC c = sekund (0 = REC_MS)
 * T2: A_MODE c = rezim (1 = 1x3 5.7K 2.46, 3 = 1x3 4.1K 16:9, 2 = 3x3 1080p, W11(p) = 1x1 preset p z crop_rec cm_p11t, 0 = puvodni); A_LVMEAS c = sekund mereni LV; A_MENU = ML menu otevrit + zavrit
 * P5X0 (FX649): A_PLAYNEW c = sada 1x1 (crop_x5_w), kterou musi mit LV pri rozjezdu proudu (prepnuti prehravacem P5), 0 = bez kontroly; K-H1x (24.11.): hodnoti se i na HDMI 1080 (X0 X5HC) */
/* A_VMS (RC5Y, 31.12.): prepnuti Canon Movie rec. size z modulu (crop_rec crop_canon_size) jednim restartem LV; c 0 = 1080p 23.976, 1 = 720p 50 / 60, 2 = velikost usera; VMS_Z = predtim lupa 5x;
 * VMS_SER(n, h, m, r) = serie n x tam a zpet: 720p radek HFR h <-> 1080p rezim m radek r, po kazdem prepnuti 2,5 s klid + kontrola (velikost, lupa, 6804) */
/* RC6A: A_CSC c = kontrola po prepnuti, ktere udelal produkt: CSC(velikost 0 1080p 23.976 / 1 720p, pocet prepnuti od minuleho A_CSC; 15 = nehodnotit);
 * A_MENU 2 = volby A_CMS / A_CMO kroku zapsat v otevrenem ML menu a zavrit ho (Trash); A_MENU 3 (RC6B) = zapsat, SET v podmenu Crop mood, menu samo zpet, pak Trash; A_RATE c = radek rychleho menu RATE (0 = 5.7K 2.46) */
#define CSC(d, n) ((d) | ((n) << 4))
#define VMS_Z 4
#define VMS_SER(n, h, m, r) (3 | ((n) << 4) | ((h) << 12) | ((m) << 16) | ((r) << 20))
typedef struct __attribute__((packed)) { uint8_t a; int32_t c; } act_t;   /* T2v8: c 32 b (1x1 = 4 | preset << 16, kod crop_mood_play); UK863 (02.12.): packed — 5 B misto 8 B (krok 24 B misto 36 B, tabulky T2 -29 kB blobu), hodnoty beze zmeny */
#define W11(p) (4 | ((p) << 16))
/* MX2: A_CMS c = rezim | radek << 8 (crop_rec crop_mood_t2set: rezim 0 OFF / 1 1x3 / 2 3x3 / 3 1x1 / 4 3x3 HFR, radek tabulky rezimu; 1x3 radek 7 = 5.7K 1.53, 1x1 radek 20 = 5.8K,
 * 3x3 HFR radek 0 1080p 45 / 1 1050p 48 / 2 960p 50 / 3 804p 59.94 = Resolution v menu, Frame rate s ni svazany),
 * c = -1 = volby usera zpet; A_CMO c = klic << 8 | hodnota (crop_mood_t2opt: 1 3x3 Frame rate id, 2 5.8K Frame rate, 3 5.8K Preview, 4 2K Preview, 5 2.46 nahled z RAM 0/1);
 * RA4 (09.12.): A_A3 c 0 = vynulovat casovou osu lvfix A3 (2.46 23.976), 1 = souhrn A3SUM + poslednich 64 snimku (radky A3) do logu;
 *   (RA6-RA37 historie; od RA38 jsou paky 2.46 v lvfix konstanty a zbyva: 0 / 11 reset, 1 souhrn, 4 podminky, 42 / 43 a3d)
 *   RA6: 2 / 3 = paka lvfix_a3_arm 0 / 1 (zbrojeni ch4 pri x1 STOP), 4 = podminky casti (2.46 23.976 bezi, 1x3 LV fix OFF, jinak STOP);
 *   RA7: 5 / 6 = paka lvfix_og2pf 0 / 1 (predfiltr nasich haku v okne x1 STOP -> START); souhrn c 1 navic A3H (histogramy) + OG2PF citace;
 *   RA8: 7 / 8 = paka lvfix_og2c 0 / 1 (stred obrazu), 9 / 10 = paka lvfix_es246 0 / 1 (za REC zbrojeni ch4 pri STOP + OG2PF), 11 = reset + jen snimky za REC;
 *   souhrn c 1 navic A3R (citace za REC), OG5 (posledni klip), OG2C (stred: starty / dokonceni / readback);
 *   RA9-RA12: 12 / 13 = og5sk 0 / 1, 14 / 15 = og5to 0 / 1, 16 / 17 = es246p 0 / 1, 18 / 19 = og5rz 0 / 1; RA15: 20 / 21 = og5rs 0 / 1; RA16: 22 / 23 = og2pfs 0 / 1; RA17: 24 / 25 = og5rv 0 / 1; RA18: 26 / 27 = og6rw 0 / 1; RA20: 28 / 29 = og7ed 0 / 1; RA21: 30 / 31 = og8c4 0 / 1; RA24: 32 / 33 = og9pf 0 / 1; RA25: 34 / 35 = og10ls (odstraneno FX983); RA27: 36 / 37 = og11lr 0 / 1; RA28: 38 / 39 = og11lv 0 / 1; RA29: 40 / 41 = a3off 0 / 1; RA31: 42 / 43 = a3d 0 / 1; RA32: 44 / 45 = a3i 0 / 1; RA36: 49 / 50 = og13lv 0 / 15; RA37: 51 / 52 = og14pk 0 / 1;
 * A_MODE W_CFG = rezim podle voleb Crop mood (lvplay lv_goto(0) = SET v menu), volby usera se NEvraci; A_V720 = brana Canon 720p 50/60 (jinak STOP). */
#define BLK_DISO 0x10   /* T2F S4: blok Dual ISO — podminka dual_iso.mo nacten (crop_qm_diso(-1) >= 0) */
#define BLK_HDMI 0x20   /* T2F S5: blok HDMI — podminka hdmi_code >= 5 */
#define HD7_ST 9   /* HD7: A_HD7 = stav HDMI 720p (paka lvfix_hd7_on zrusena FX1103) */
#define CMS(m, p) (((m) & 0xFF) | ((p) << 8))
#define CMO(k, v) (((k) << 8) | ((v) & 0xFF))
#define W_CFG 0x8000
#define PSC(cat, k) ((cat) | (((k) + 1) << 4))   /* CMCAT2: kategorie 0 OFF / 1 Anamorphic / 2 16:9 / 3 3:2 / 4 HFR + ocekavany preset (-1 = OFF) */
/* CMPEND1 (02.12.): A_PSM c = PSM(k1, k2) v otevrenem ML menu (polling crop_rec v menu neprepina crop_lv_target => zadny polovicni stav lvfix v LV).
 * 800 ms: kurzor Movie > Crop mood, zmena k1, zmena k2; Canon 720p (RS7: v menu se nic neaplikuje): SET => pickbox OTEVREN (FX852: SET spolknut = hlaseni usera).
 * 1400 ms: navrat na bezici k0 (720p: SET zavre pickbox); 2500 zavrit; 4500 verdikt. Log „PSM k0: r1..r9 ⇒ OK / CHYBA maska“ (pm_r), predikce pm_e: k0, pending pred 0, po zmenach 1 1,
 * edit po SET 1 (1080p bez SET 0), pending po navratu 0, edit po 2. SET 0, pauza LV 0 vzorku (restart pri zavreni menu = Pause/Resume), pending po zavreni 0,
 * preset po zavreni = k0 1. k1 25 / 34 (3x3 16:9 / 3:2) meni klic p33, ktery 3x3 HFR nepouziva (FX852: pending po navratu 1 = zbytecny restart). */
#define PSM(k1, k2) ((k1) | ((k2) << 8))
#define KW(k, sec, n) ((k) | ((sec) << 8) | ((n) << 16))   /* PR2: klavesa, cekani po stisku s, max stisku (lupa do navratu na vychozi zoom, MENU do bezici LV) */   /* PR1: A_KEY klavesa modulu + cekani s po stisku */
#define T2_PSM(k1, k2) { "PSM Crop mood menu + LV 8 s", { { A_PSM, PSM(k1, k2) }, { A_LVMEAS, 8 } } }
#define PSALL(n, a, b, c, d) ((n) | ((a) << 8) | ((b) << 13) | ((c) << 18) | ((d) << 23))   /* CMCAT2: ocekavany pocet presetu a v kategoriich */
typedef struct { const char *name; act_t act[4]; } tstep_t;
static const tstep_t t0_steps[] = {
    { "5.7K CF",                 { { A_PLAY, C57 } } },
    { "5.7K CF znovu",           { { A_PLAY, C57 } } },
    { "5.7K+SD",                 { { A_PLAY, C57SD } } },
    { "5.7K+SD znovu",           { { A_PLAY, C57SD } } },
    { "4.1K",                    { { A_PLAY, C41 } } },
    { "4.1K znovu",              { { A_PLAY, C41 } } },
    { "1080p -> 4.1K",           { { A_PLAY, CNAT }, { A_GOTO, C41 } } },                  /* rano 09.10.: rozsypany sum */
    { "5.7K -> 5.7K+SD -> 4.1K", { { A_PLAY, C57 }, { A_GOTO, C57SD }, { A_GOTO, C41 } } },
};
static const tstep_t t1_steps[] = {
    { "REC pred prehravanim",             { { A_REC, 0 }, { A_CHECK, 0 } } },
    { "REC znovu (bez prehravani)",       { { A_REC, 0 }, { A_CHECK, 0 } } },
    { "5.7K CF, pak REC",                 { { A_PLAY, C57 }, { A_REC, 0 }, { A_CHECK, 0 }, { A_PLAYNEW, 0 } } },
    { "1080p (zmena rezimu), pak REC",    { { A_PLAY, CNAT }, { A_REC, 0 }, { A_CHECK, 0 }, { A_PLAYNEW, 0 } } },
    { "REC po prehrani noveho klipu",     { { A_REC, 0 }, { A_CHECK, 0 } } },
};   /* T1c: kazdy REC se overi ze souboru (A_CHECK) drive, nez se cokoli prehraje */
#define T2_MODE(NM, W, R) \
    { NM ": rezim + LV 12 s",                    { { A_MODE, W }, { A_LVMEAS, 12 } } }, \
    { NM ": REC " #R " s + kontrola + LV po REC 15 s", { { A_REC, R }, { A_CHECK, 0 }, { A_LVMEAS, 15 } } }, \
    { NM ": ML menu + LV 8 s",                   { { A_MENU, 0 }, { A_LVMEAS, 8 } } }, \
    { NM ": prehrani noveho klipu + LV 10 s",    { { A_PLAYNEW, 0 }, { A_LVMEAS, 10 } } }, \
    { NM ": REC po prehrani + kontrola",         { { A_MODE, W }, { A_REC, R }, { A_CHECK, 0 } } }   /* T2v7: prehravac vraci LV do rezimu Crop mood, ne do docasneho rezimu T2 (FX328 [M] 4.1K ⇒ 6f201c3) */
/* T2v8 (23.10.): ostatni presety 1x1 lehce — rezim, REC 3 s (16:9 Full
 * buffer_full az po >= 4 s [M FX328 98 sn.]), prehrani; jmeno = jmeno presetu crop_rec (ST_MODE overi crop_mood_p11_name ⇒ tabulka nesmi ujet) */
#define T2_M11(NM, P) \
    { "1x1 " NM ": rezim + LV 8 s",                    { { A_MODE, W11(P) }, { A_LVMEAS, 8 } } }, \
    { "1x1 " NM ": REC 3 s + kontrola + LV po REC 8 s", { { A_REC, 3 }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }, \
    { "1x1 " NM ": prehrani noveho klipu + LV 8 s",    { { A_PLAYNEW, 0 }, { A_LVMEAS, 8 } } }
/* T2v16: skok za proudu na starsi klip (A_GOTO c < 0 = relativni index v seznamu: −2 = 5.7K se spanningem z kroku 5) = rucni bod brany „skok kolecky“ */
#define T2_ALL13 T2_MODE("1x3 5.7K 2.46", 1, 8), T2_MODE("1x3 4.1K 16:9", 3, 8), \
    { "1x3: prehrani 4.1K + skok na 5.7K (spanning) + LV 8 s", { { A_PLAYNEW, 0 }, { A_GOTO, -2 }, { A_LVMEAS, 8 } } }
#define T2_ALL11 \
    T2_MODE("1x1 3.3K 16:9", W11(0), 3), \
    T2_M11("3.3K 2.39", 1), \
    { "1x1 3.3K 2.39: dlouhy REC 60 s + kontrola + LV 8 s", { { A_MODE, W11(1) }, { A_REC, 60 }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } },   /* T2v16: rucni bod brany „dlouhy klip >= 60 s“ */ \
    T2_M11("3.3K 2.35", 2), T2_M11("3.5K 2.39", 3), T2_M11("3.5K 2.35", 4), T2_M11("3.5K 2.20", 19),   /* C220: index 19 = konec cm_p11t (crop_rec) */ \
    T2_M11("3K 16:9", 5), T2_M11("3K 2.39", 6), T2_M11("3K 2.35", 7), \
    T2_M11("2.8K 16:9", 8), T2_M11("2.8K 2.39", 9), T2_M11("2.8K 2.35", 10), \
    T2_M11("2.5K 16:9", 11), T2_M11("2.5K 2.39", 12), T2_M11("2.5K 2.35", 13), T2_M11("2K 16:9", 14)
/* T2v17 (30.10.; Preview 8/9/10/12 b maji jine problemy nez 14 b — FX418–425): zaklad T2 bezi ve 14 b (t_start), na konci matice
 * rodina x bit: 1x3 5.7K, 3x3 1080p, 1x1 3.3K 16:9 x 12/10/9/8 b — REC 4 s + kontrola ze souboru; posledni bit rodiny navic prehrani noveho klipu + LV. Matice je posledni (ASSERT mlv_lite.c:3131 muze beh ukoncit). */
#define T2_BITREC(NM, B, CFG) { NM ": " B " REC 4 s + kontrola", { { A_BITS, CFG }, { A_REC, 4 }, { A_CHECK, 0 } } }
#define T2_BITFAM(NM, W) \
    { NM ": 14 b + rezim + LV 8 s", { { A_BITS, 0 }, { A_MODE, W }, { A_LVMEAS, 8 } } }, \
    T2_BITREC(NM, "12 b", 4), T2_BITREC(NM, "10 b", 3), T2_BITREC(NM, "9 b", 2), \
    T2_BITREC(NM, "8 b", 1), \
    { NM ": prehrani 8 b klipu + LV 10 s", { { A_PLAYNEW, 0 }, { A_LVMEAS, 10 } } }
#define T2_BITS T2_BITFAM("1x3 5.7K bity", 1), T2_BITFAM("3x3 1080p bity", 2), T2_BITFAM("1x1 3.3K 16:9", W11(0))   /* 1x1: jmeno kroku pred „:“ MUSI byt jmeno presetu crop_rec (ST_MODE; FX426 [M]: „bity 1x1 …“ = CHYBA „jmeno NESEDI“) */
#define T2_BACK { "navrat puvodniho rezimu + LV 10 s",       { { A_BITS, 0 }, { A_MODE, 0 }, { A_LVMEAS, 10 } } }   /* T2v17: + zpet 14 b (Bit depth usera vraci bits_restore) */
/* PMX1 (15.11., user „pridej, at je ve STABLE testovani vsech nahledu, co mame opravenych“): MATICE NAHLEDU — kazdy preset 1x1 × kazda volba Preview z menu Crop mood
 * (crop_rec cm_fr_update): 3.3K / 3K / 2.8K / 2.5K a X0 UHD 2.50 / 3K 1.60 / 4K 2.71 Full (kazdy ve 3 hloubkach) / Centre,
 * 3.5K Full / Centre (55 klipu). Bity rotuji 14/12/10/9/8 (kazda volba Preview kazdou hloubku aspon 1×, kazdy preset 1x1 3 ruzne). REC do samovolneho zastaveni
 * (strop 6 s 1x1, 10 s X0 s metrikou pruhu, 8 s 3.5K) + kontrola ze souboru (neuplne, nahled za REC vynechal) + LV po REC 8 s; kontrola sady ST_MODE:
 * X0 sady. Blok zacina pres 1x3 (zmena Preview v bezicim 1x1 rusi sadu drive, nez LV restartuje). Mimo T2 API: 2K Full / 1:1,
 * 5.8K Full-res, HDMI. Generovano patch_pmx.py. */
#define T2_PMX \
    { "1x1 3.3K 16:9: matice 1x3 + Preview Full + 14 b + rezim", { { A_MODE, 1 }, { A_PREV, 3 }, { A_BITS, 0 }, { A_MODE, W11(0) } } }, \
    { "1x1 3.3K 16:9: matice LV 8 s", { { A_LVMEAS, 8 } } }, \
    { "1x1 3.3K 16:9: matice Preview Full 14 b REC 6 s + kontrola + LV po REC 8 s", { { A_RECFULL, 6 }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }, \
    { "1x1 3.3K 2.39: matice 12 b + rezim + LV 8 s", { { A_BITS, 4 }, { A_MODE, W11(1) }, { A_LVMEAS, 8 } } }, \
    { "1x1 3.3K 2.39: matice Preview Full 12 b REC 6 s + kontrola + LV po REC 8 s", { { A_RECFULL, 6 }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }, \
    { "1x1 3.3K 2.35: matice 10 b + rezim + LV 8 s", { { A_BITS, 3 }, { A_MODE, W11(2) }, { A_LVMEAS, 8 } } }, \
    { "1x1 3.3K 2.35: matice Preview Full 10 b REC 6 s + kontrola + LV po REC 8 s", { { A_RECFULL, 6 }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }, \
    { "1x1 3K 16:9: matice 9 b + rezim + LV 8 s", { { A_BITS, 2 }, { A_MODE, W11(5) }, { A_LVMEAS, 8 } } }, \
    { "1x1 3K 16:9: matice Preview Full 9 b REC 6 s + kontrola + LV po REC 8 s", { { A_RECFULL, 6 }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }, \
    { "1x1 3K 2.39: matice 8 b + rezim + LV 8 s", { { A_BITS, 1 }, { A_MODE, W11(6) }, { A_LVMEAS, 8 } } }, \
    { "1x1 3K 2.39: matice Preview Full 8 b REC 6 s + kontrola + LV po REC 8 s", { { A_RECFULL, 6 }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }, \
    { "1x1 3K 2.35: matice 14 b + rezim + LV 8 s", { { A_BITS, 0 }, { A_MODE, W11(7) }, { A_LVMEAS, 8 } } }, \
    { "1x1 3K 2.35: matice Preview Full 14 b REC 6 s + kontrola + LV po REC 8 s", { { A_RECFULL, 6 }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }, \
    { "1x1 2.8K 16:9: matice 12 b + rezim + LV 8 s", { { A_BITS, 4 }, { A_MODE, W11(8) }, { A_LVMEAS, 8 } } }, \
    { "1x1 2.8K 16:9: matice Preview Full 12 b REC 6 s + kontrola + LV po REC 8 s", { { A_RECFULL, 6 }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }, \
    { "1x1 2.8K 2.39: matice 10 b + rezim + LV 8 s", { { A_BITS, 3 }, { A_MODE, W11(9) }, { A_LVMEAS, 8 } } }, \
    { "1x1 2.8K 2.39: matice Preview Full 10 b REC 6 s + kontrola + LV po REC 8 s", { { A_RECFULL, 6 }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }, \
    { "1x1 2.8K 2.35: matice 9 b + rezim + LV 8 s", { { A_BITS, 2 }, { A_MODE, W11(10) }, { A_LVMEAS, 8 } } }, \
    { "1x1 2.8K 2.35: matice Preview Full 9 b REC 6 s + kontrola + LV po REC 8 s", { { A_RECFULL, 6 }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }, \
    { "1x1 2.5K 16:9: matice 8 b + rezim + LV 8 s", { { A_BITS, 1 }, { A_MODE, W11(11) }, { A_LVMEAS, 8 } } }, \
    { "1x1 2.5K 16:9: matice Preview Full 8 b REC 6 s + kontrola + LV po REC 8 s", { { A_RECFULL, 6 }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }, \
    { "1x1 2.5K 2.39: matice 14 b + rezim + LV 8 s", { { A_BITS, 0 }, { A_MODE, W11(12) }, { A_LVMEAS, 8 } } }, \
    { "1x1 2.5K 2.39: matice Preview Full 14 b REC 6 s + kontrola + LV po REC 8 s", { { A_RECFULL, 6 }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }, \
    { "1x1 2.5K 2.35: matice 12 b + rezim + LV 8 s", { { A_BITS, 4 }, { A_MODE, W11(13) }, { A_LVMEAS, 8 } } }, \
    { "1x1 2.5K 2.35: matice Preview Full 12 b REC 6 s + kontrola + LV po REC 8 s", { { A_RECFULL, 6 }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }, \
    { "1x1 3.3K 16:9: matice 1x3 + Preview Full + 12 b + rezim", { { A_MODE, 1 }, { A_PREV, 3 }, { A_BITS, 4 }, { A_MODE, W11(0) } } }, \
    { "1x1 3.3K 16:9: matice LV 8 s", { { A_LVMEAS, 8 } } }, \
    { "1x1 3.3K 16:9: matice Preview Full 12 b REC 6 s + kontrola + LV po REC 8 s", { { A_RECFULL, 6 }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }, \
    { "1x1 3.3K 16:9: matice 10 b + rezim + LV 8 s", { { A_BITS, 3 }, { A_MODE, W11(0) }, { A_LVMEAS, 8 } } }, \
    { "1x1 3.3K 16:9: matice Preview Full 10 b REC 6 s + kontrola + LV po REC 8 s", { { A_RECFULL, 6 }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }, \
    { "1x1 3.3K 2.39: matice 10 b + rezim + LV 8 s", { { A_BITS, 3 }, { A_MODE, W11(1) }, { A_LVMEAS, 8 } } }, \
    { "1x1 3.3K 2.39: matice Preview Full 10 b REC 6 s + kontrola + LV po REC 8 s", { { A_RECFULL, 6 }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }, \
    { "1x1 3.3K 2.35: matice 9 b + rezim + LV 8 s", { { A_BITS, 2 }, { A_MODE, W11(2) }, { A_LVMEAS, 8 } } }, \
    { "1x1 3.3K 2.35: matice Preview Full 9 b REC 6 s + kontrola + LV po REC 8 s", { { A_RECFULL, 6 }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }, \
    { "1x1 3K 16:9: matice 8 b + rezim + LV 8 s", { { A_BITS, 1 }, { A_MODE, W11(5) }, { A_LVMEAS, 8 } } }, \
    { "1x1 3K 16:9: matice Preview Full 8 b REC 6 s + kontrola + LV po REC 8 s", { { A_RECFULL, 6 }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }, \
    { "1x1 3K 2.39: matice 14 b + rezim + LV 8 s", { { A_BITS, 0 }, { A_MODE, W11(6) }, { A_LVMEAS, 8 } } }, \
    { "1x1 3K 2.39: matice Preview Full 14 b REC 6 s + kontrola + LV po REC 8 s", { { A_RECFULL, 6 }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }, \
    { "1x1 3K 2.35: matice 12 b + rezim + LV 8 s", { { A_BITS, 4 }, { A_MODE, W11(7) }, { A_LVMEAS, 8 } } }, \
    { "1x1 3K 2.35: matice Preview Full 12 b REC 6 s + kontrola + LV po REC 8 s", { { A_RECFULL, 6 }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }, \
    { "1x1 2.8K 16:9: matice 10 b + rezim + LV 8 s", { { A_BITS, 3 }, { A_MODE, W11(8) }, { A_LVMEAS, 8 } } }, \
    { "1x1 2.8K 16:9: matice Preview Full 10 b REC 6 s + kontrola + LV po REC 8 s", { { A_RECFULL, 6 }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }, \
    { "1x1 2.8K 2.39: matice 9 b + rezim + LV 8 s", { { A_BITS, 2 }, { A_MODE, W11(9) }, { A_LVMEAS, 8 } } }, \
    { "1x1 2.8K 2.39: matice Preview Full 9 b REC 6 s + kontrola + LV po REC 8 s", { { A_RECFULL, 6 }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }, \
    { "1x1 2.8K 2.35: matice 8 b + rezim + LV 8 s", { { A_BITS, 1 }, { A_MODE, W11(10) }, { A_LVMEAS, 8 } } }, \
    { "1x1 2.8K 2.35: matice Preview Full 8 b REC 6 s + kontrola + LV po REC 8 s", { { A_RECFULL, 6 }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }, \
    { "1x1 2.5K 16:9: matice 14 b + rezim + LV 8 s", { { A_BITS, 0 }, { A_MODE, W11(11) }, { A_LVMEAS, 8 } } }, \
    { "1x1 2.5K 16:9: matice Preview Full 14 b REC 6 s + kontrola + LV po REC 8 s", { { A_RECFULL, 6 }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }, \
    { "1x1 2.5K 2.39: matice 12 b + rezim + LV 8 s", { { A_BITS, 4 }, { A_MODE, W11(12) }, { A_LVMEAS, 8 } } }, \
    { "1x1 2.5K 2.39: matice Preview Full 12 b REC 6 s + kontrola + LV po REC 8 s", { { A_RECFULL, 6 }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }, \
    { "1x1 2.5K 2.35: matice 10 b + rezim + LV 8 s", { { A_BITS, 3 }, { A_MODE, W11(13) }, { A_LVMEAS, 8 } } }, \
    { "1x1 2.5K 2.35: matice Preview Full 10 b REC 6 s + kontrola + LV po REC 8 s", { { A_RECFULL, 6 }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }, \
    { "1x1 3.3K 16:9: matice 1x3 + Preview Centre + 10 b + rezim", { { A_MODE, 1 }, { A_PREV, 4 }, { A_BITS, 3 }, { A_MODE, W11(0) } } }, \
    { "1x1 3.3K 16:9: matice LV 8 s", { { A_LVMEAS, 8 } } }, \
    { "1x1 3.3K 16:9: matice Preview Centre 10 b REC 6 s + kontrola + LV po REC 8 s", { { A_RECFULL, 6 }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }, \
    { "1x1 3.3K 2.39: matice 9 b + rezim + LV 8 s", { { A_BITS, 2 }, { A_MODE, W11(1) }, { A_LVMEAS, 8 } } }, \
    { "1x1 3.3K 2.39: matice Preview Centre 9 b REC 6 s + kontrola + LV po REC 8 s", { { A_RECFULL, 6 }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }, \
    { "1x1 3.3K 2.35: matice 8 b + rezim + LV 8 s", { { A_BITS, 1 }, { A_MODE, W11(2) }, { A_LVMEAS, 8 } } }, \
    { "1x1 3.3K 2.35: matice Preview Centre 8 b REC 6 s + kontrola + LV po REC 8 s", { { A_RECFULL, 6 }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }, \
    { "1x1 3K 16:9: matice 14 b + rezim + LV 8 s", { { A_BITS, 0 }, { A_MODE, W11(5) }, { A_LVMEAS, 8 } } }, \
    { "1x1 3K 16:9: matice Preview Centre 14 b REC 6 s + kontrola + LV po REC 8 s", { { A_RECFULL, 6 }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }, \
    { "1x1 3K 2.39: matice 12 b + rezim + LV 8 s", { { A_BITS, 4 }, { A_MODE, W11(6) }, { A_LVMEAS, 8 } } }, \
    { "1x1 3K 2.39: matice Preview Centre 12 b REC 6 s + kontrola + LV po REC 8 s", { { A_RECFULL, 6 }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }, \
    { "1x1 3K 2.35: matice 10 b + rezim + LV 8 s", { { A_BITS, 3 }, { A_MODE, W11(7) }, { A_LVMEAS, 8 } } }, \
    { "1x1 3K 2.35: matice Preview Centre 10 b REC 6 s + kontrola + LV po REC 8 s", { { A_RECFULL, 6 }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }, \
    { "1x1 2.8K 16:9: matice 9 b + rezim + LV 8 s", { { A_BITS, 2 }, { A_MODE, W11(8) }, { A_LVMEAS, 8 } } }, \
    { "1x1 2.8K 16:9: matice Preview Centre 9 b REC 6 s + kontrola + LV po REC 8 s", { { A_RECFULL, 6 }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }, \
    { "1x1 2.8K 2.39: matice 8 b + rezim + LV 8 s", { { A_BITS, 1 }, { A_MODE, W11(9) }, { A_LVMEAS, 8 } } }, \
    { "1x1 2.8K 2.39: matice Preview Centre 8 b REC 6 s + kontrola + LV po REC 8 s", { { A_RECFULL, 6 }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }, \
    { "1x1 2.8K 2.35: matice 14 b + rezim + LV 8 s", { { A_BITS, 0 }, { A_MODE, W11(10) }, { A_LVMEAS, 8 } } }, \
    { "1x1 2.8K 2.35: matice Preview Centre 14 b REC 6 s + kontrola + LV po REC 8 s", { { A_RECFULL, 6 }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }, \
    { "1x1 2.5K 16:9: matice 12 b + rezim + LV 8 s", { { A_BITS, 4 }, { A_MODE, W11(11) }, { A_LVMEAS, 8 } } }, \
    { "1x1 2.5K 16:9: matice Preview Centre 12 b REC 6 s + kontrola + LV po REC 8 s", { { A_RECFULL, 6 }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }, \
    { "1x1 2.5K 2.39: matice 10 b + rezim + LV 8 s", { { A_BITS, 3 }, { A_MODE, W11(12) }, { A_LVMEAS, 8 } } }, \
    { "1x1 2.5K 2.39: matice Preview Centre 10 b REC 6 s + kontrola + LV po REC 8 s", { { A_RECFULL, 6 }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }, \
    { "1x1 2.5K 2.35: matice 9 b + rezim + LV 8 s", { { A_BITS, 2 }, { A_MODE, W11(13) }, { A_LVMEAS, 8 } } }, \
    { "1x1 2.5K 2.35: matice Preview Centre 9 b REC 6 s + kontrola + LV po REC 8 s", { { A_RECFULL, 6 }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }, \
    { "1x1 UHD 2.50: matice 1x3 + Preview Full + 14 b + rezim", { { A_MODE, 1 }, { A_PREV, 0x103 }, { A_BITS, 0 }, { A_MODE, W11(16) } } }, \
    { "1x1 UHD 2.50: matice LV 8 s", { { A_LVMEAS, 8 } } }, \
    { "1x1 UHD 2.50: matice Preview Full 14 b REC 10 s + kontrola + LV po REC 8 s", { { A_RECFULL, 10 | 0x10000 /* RF_STR */ }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }, \
    { "1x1 3K 1.60: matice 12 b + rezim + LV 8 s", { { A_BITS, 4 }, { A_MODE, W11(17) }, { A_LVMEAS, 8 } } }, \
    { "1x1 3K 1.60: matice Preview Full 12 b REC 10 s + kontrola + LV po REC 8 s", { { A_RECFULL, 10 | 0x10000 /* RF_STR */ }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }, \
    { "1x1 4K 2.71: matice 10 b + rezim + LV 8 s", { { A_BITS, 3 }, { A_MODE, W11(15) }, { A_LVMEAS, 8 } } }, \
    { "1x1 4K 2.71: matice Preview Full 10 b REC 10 s + kontrola + LV po REC 8 s", { { A_RECFULL, 10 | 0x10000 /* RF_STR */ }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }, \
    { "1x1 UHD 2.50: matice 1x3 + Preview Full + 9 b + rezim", { { A_MODE, 1 }, { A_PREV, 0x103 }, { A_BITS, 2 }, { A_MODE, W11(16) } } }, \
    { "1x1 UHD 2.50: matice LV 8 s", { { A_LVMEAS, 8 } } }, \
    { "1x1 UHD 2.50: matice Preview Full 9 b REC 10 s + kontrola + LV po REC 8 s", { { A_RECFULL, 10 | 0x10000 /* RF_STR */ }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }, \
    { "1x1 3K 1.60: matice 8 b + rezim + LV 8 s", { { A_BITS, 1 }, { A_MODE, W11(17) }, { A_LVMEAS, 8 } } }, \
    { "1x1 3K 1.60: matice Preview Full 8 b REC 10 s + kontrola + LV po REC 8 s", { { A_RECFULL, 10 | 0x10000 /* RF_STR */ }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }, \
    { "1x1 4K 2.71: matice 14 b + rezim + LV 8 s", { { A_BITS, 0 }, { A_MODE, W11(15) }, { A_LVMEAS, 8 } } }, \
    { "1x1 4K 2.71: matice Preview Full 14 b REC 10 s + kontrola + LV po REC 8 s", { { A_RECFULL, 10 | 0x10000 /* RF_STR */ }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }, \
    { "1x1 UHD 2.50: matice 1x3 + Preview Full + 12 b + rezim", { { A_MODE, 1 }, { A_PREV, 0x103 }, { A_BITS, 4 }, { A_MODE, W11(16) } } }, \
    { "1x1 UHD 2.50: matice LV 8 s", { { A_LVMEAS, 8 } } }, \
    { "1x1 UHD 2.50: matice Preview Full 12 b REC 10 s + kontrola + LV po REC 8 s", { { A_RECFULL, 10 | 0x10000 /* RF_STR */ }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }, \
    { "1x1 3K 1.60: matice 10 b + rezim + LV 8 s", { { A_BITS, 3 }, { A_MODE, W11(17) }, { A_LVMEAS, 8 } } }, \
    { "1x1 3K 1.60: matice Preview Full 10 b REC 10 s + kontrola + LV po REC 8 s", { { A_RECFULL, 10 | 0x10000 /* RF_STR */ }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }, \
    { "1x1 4K 2.71: matice 9 b + rezim + LV 8 s", { { A_BITS, 2 }, { A_MODE, W11(15) }, { A_LVMEAS, 8 } } }, \
    { "1x1 4K 2.71: matice Preview Full 9 b REC 10 s + kontrola + LV po REC 8 s", { { A_RECFULL, 10 | 0x10000 /* RF_STR */ }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }, \
    { "1x1 UHD 2.50: matice 1x3 + Preview Centre + 8 b + rezim", { { A_MODE, 1 }, { A_PREV, 0x100 }, { A_BITS, 1 }, { A_MODE, W11(16) } } }, \
    { "1x1 UHD 2.50: matice LV 8 s", { { A_LVMEAS, 8 } } }, \
    { "1x1 UHD 2.50: matice Preview Centre 8 b REC 10 s + kontrola + LV po REC 8 s", { { A_RECFULL, 10 | 0x10000 /* RF_STR */ }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }, \
    { "1x1 3K 1.60: matice 14 b + rezim + LV 8 s", { { A_BITS, 0 }, { A_MODE, W11(17) }, { A_LVMEAS, 8 } } }, \
    { "1x1 3K 1.60: matice Preview Centre 14 b REC 10 s + kontrola + LV po REC 8 s", { { A_RECFULL, 10 | 0x10000 /* RF_STR */ }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }, \
    { "1x1 4K 2.71: matice 12 b + rezim + LV 8 s", { { A_BITS, 4 }, { A_MODE, W11(15) }, { A_LVMEAS, 8 } } }, \
    { "1x1 4K 2.71: matice Preview Centre 12 b REC 10 s + kontrola + LV po REC 8 s", { { A_RECFULL, 10 | 0x10000 /* RF_STR */ }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }, \
    { "1x1 3.5K 2.39: matice 1x3 + Preview Full + 14 b + rezim", { { A_MODE, 1 }, { A_PREV, 0x103 }, { A_BITS, 0 }, { A_MODE, W11(3) } } }, \
    { "1x1 3.5K 2.39: matice LV 8 s", { { A_LVMEAS, 8 } } }, \
    { "1x1 3.5K 2.39: matice Preview Full 14 b REC 8 s + kontrola + LV po REC 8 s", { { A_RECFULL, 8 }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }, \
    { "1x1 3.5K 2.35: matice 12 b + rezim + LV 8 s", { { A_BITS, 4 }, { A_MODE, W11(4) }, { A_LVMEAS, 8 } } }, \
    { "1x1 3.5K 2.35: matice Preview Full 12 b REC 8 s + kontrola + LV po REC 8 s", { { A_RECFULL, 8 }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }, \
    { "1x1 3.5K 2.20: matice 10 b + rezim + LV 8 s", { { A_BITS, 3 }, { A_MODE, W11(19) }, { A_LVMEAS, 8 } } }, \
    { "1x1 3.5K 2.20: matice Preview Full 10 b REC 8 s + kontrola + LV po REC 8 s", { { A_RECFULL, 8 }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }, \
    { "1x1 3.5K 2.39: matice 1x3 + Preview Centre + 9 b + rezim", { { A_MODE, 1 }, { A_PREV, 0x100 }, { A_BITS, 2 }, { A_MODE, W11(3) } } }, \
    { "1x1 3.5K 2.39: matice LV 8 s", { { A_LVMEAS, 8 } } }, \
    { "1x1 3.5K 2.39: matice Preview Centre 9 b REC 8 s + kontrola + LV po REC 8 s", { { A_RECFULL, 8 }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }, \
    { "1x1 3.5K 2.35: matice 8 b + rezim + LV 8 s", { { A_BITS, 1 }, { A_MODE, W11(4) }, { A_LVMEAS, 8 } } }, \
    { "1x1 3.5K 2.35: matice Preview Centre 8 b REC 8 s + kontrola + LV po REC 8 s", { { A_RECFULL, 8 }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }, \
    { "1x1 3.5K 2.20: matice 14 b + rezim + LV 8 s", { { A_BITS, 0 }, { A_MODE, W11(19) }, { A_LVMEAS, 8 } } }, \
    { "1x1 3.5K 2.20: matice Preview Centre 14 b REC 8 s + kontrola + LV po REC 8 s", { { A_RECFULL, 8 }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }, \
    { "1x3 5.7K 2.46: matice konec - 14 b + rezim + Preview Full + LV 8 s", { { A_BITS, 0 }, { A_MODE, 1 }, { A_PREV, 3 }, { A_LVMEAS, 8 } } }
/* MX2 (17.11.2026, user „all stable, ktery bude testovat vsechny varianty, co nyni umime — rozliseni i bitove hloubky“): MATICE v1.0 — kazdy rezim Crop mood
 * PRODUKCNI cestou (volby jako menu crop_mood_t2set / t2opt + navrat do Crop mood = SET v menu), 135 klipu, kazdy REC 3 s (do samovolneho zastaveni) + kontrola
 * ze souboru vc. ROZLISENI (RAWI = tabulka crop_rec) a fps: 1x3 vsech 7 pomeru × 14/12/10/9/8 b (+ prehrani), 5.7K 1.53 × 5 b, 3x3 3:2 / 16:9 × 23.976 / 25 / 39 × 5 b,
 * OFF 14 b, 1x1 presety Preview Full v bitech, ktere matice PMX nema (s PMX kazdy preset × 5 b), 2K 16:9 Full / 1:1, 2K 3:2, 5.8K 7.4 / 6 / 5 × 5 b (Full) + Centre.
 * T2F S1 (24.11.2026, audit B G1): popisky 3x3 „40“ → „39“ (K2a 38,977 = menu „39“) a 5.8K Centre i pro 7.4 / 6 fps
 * (menu Preview 5.8K nabizi Full / Centre pro kazde Frame rate — crop_rec cm_fr_update cm_ogc 1): 7.4 Centre 12 b, 6 Centre 10 b (5 Centre 14 b uz byl).
 * Konci v rezimu testu — navrat (T2_BACK: A_MODE 0) vrati volby usera. 3x3 45–59.94 (Canon 720p) = cast „3x3 720p HFR“. Generovano patch_mx2.py. */
#define T2_MX2 \
    { "1x3 5.7K 2.46: MX2 start 14 b + rezim + Preview Full (3.3K i CENTER_Z)", { { A_BITS, 0 }, { A_MODE, 1 }, { A_PREV, 3 }, { A_PREV, 0x103 } } }, \
    { "1x3 5.7K 2.46: MX2 rezim (Crop mood jako menu) + LV 8 s", { { A_CMS, CMS(1, 0) }, { A_MODE, W_CFG }, { A_LVMEAS, 8 } } }, \
    { "1x3 5.7K 2.46: MX2 14 b REC 3 s + kontrola", { { A_BITS, 0 }, { A_RECFULL, 3 }, { A_CHECK, 0 } } }, \
    { "1x3 5.7K 2.46: MX2 12 b REC 3 s + kontrola", { { A_BITS, 4 }, { A_RECFULL, 3 }, { A_CHECK, 0 } } }, \
    { "1x3 5.7K 2.46: MX2 10 b REC 3 s + kontrola", { { A_BITS, 3 }, { A_RECFULL, 3 }, { A_CHECK, 0 } } }, \
    { "1x3 5.7K 2.46: MX2 9 b REC 3 s + kontrola", { { A_BITS, 2 }, { A_RECFULL, 3 }, { A_CHECK, 0 } } }, \
    { "1x3 5.7K 2.46: MX2 8 b REC 3 s + kontrola + LV po REC 8 s", { { A_BITS, 1 }, { A_RECFULL, 3 }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }, \
    { "1x3 5.7K 2.46: MX2 prehrani 8 b klipu + LV 8 s", { { A_PLAYNEW, 0 }, { A_LVMEAS, 8 } } }, \
    { "1x3 5.4K 2.39: MX2 rezim (Crop mood jako menu) + LV 8 s", { { A_CMS, CMS(1, 1) }, { A_MODE, W_CFG }, { A_LVMEAS, 8 } } }, \
    { "1x3 5.4K 2.39: MX2 14 b REC 3 s + kontrola", { { A_BITS, 0 }, { A_RECFULL, 3 }, { A_CHECK, 0 } } }, \
    { "1x3 5.4K 2.39: MX2 12 b REC 3 s + kontrola", { { A_BITS, 4 }, { A_RECFULL, 3 }, { A_CHECK, 0 } } }, \
    { "1x3 5.4K 2.39: MX2 10 b REC 3 s + kontrola", { { A_BITS, 3 }, { A_RECFULL, 3 }, { A_CHECK, 0 } } }, \
    { "1x3 5.4K 2.39: MX2 9 b REC 3 s + kontrola", { { A_BITS, 2 }, { A_RECFULL, 3 }, { A_CHECK, 0 } } }, \
    { "1x3 5.4K 2.39: MX2 8 b REC 3 s + kontrola + LV po REC 8 s", { { A_BITS, 1 }, { A_RECFULL, 3 }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }, \
    { "1x3 5.4K 2.39: MX2 prehrani 8 b klipu + LV 8 s", { { A_PLAYNEW, 0 }, { A_LVMEAS, 8 } } }, \
    { "1x3 5.4K 2.35: MX2 rezim (Crop mood jako menu) + LV 8 s", { { A_CMS, CMS(1, 2) }, { A_MODE, W_CFG }, { A_LVMEAS, 8 } } }, \
    { "1x3 5.4K 2.35: MX2 14 b REC 3 s + kontrola", { { A_BITS, 0 }, { A_RECFULL, 3 }, { A_CHECK, 0 } } }, \
    { "1x3 5.4K 2.35: MX2 12 b REC 3 s + kontrola", { { A_BITS, 4 }, { A_RECFULL, 3 }, { A_CHECK, 0 } } }, \
    { "1x3 5.4K 2.35: MX2 10 b REC 3 s + kontrola", { { A_BITS, 3 }, { A_RECFULL, 3 }, { A_CHECK, 0 } } }, \
    { "1x3 5.4K 2.35: MX2 9 b REC 3 s + kontrola", { { A_BITS, 2 }, { A_RECFULL, 3 }, { A_CHECK, 0 } } }, \
    { "1x3 5.4K 2.35: MX2 8 b REC 3 s + kontrola + LV po REC 8 s", { { A_BITS, 1 }, { A_RECFULL, 3 }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }, \
    { "1x3 5.4K 2.35: MX2 prehrani 8 b klipu + LV 8 s", { { A_PLAYNEW, 0 }, { A_LVMEAS, 8 } } }, \
    { "1x3 5.1K 2.20: MX2 rezim (Crop mood jako menu) + LV 8 s", { { A_CMS, CMS(1, 3) }, { A_MODE, W_CFG }, { A_LVMEAS, 8 } } }, \
    { "1x3 5.1K 2.20: MX2 14 b REC 3 s + kontrola", { { A_BITS, 0 }, { A_RECFULL, 3 }, { A_CHECK, 0 } } }, \
    { "1x3 5.1K 2.20: MX2 12 b REC 3 s + kontrola", { { A_BITS, 4 }, { A_RECFULL, 3 }, { A_CHECK, 0 } } }, \
    { "1x3 5.1K 2.20: MX2 10 b REC 3 s + kontrola", { { A_BITS, 3 }, { A_RECFULL, 3 }, { A_CHECK, 0 } } }, \
    { "1x3 5.1K 2.20: MX2 9 b REC 3 s + kontrola", { { A_BITS, 2 }, { A_RECFULL, 3 }, { A_CHECK, 0 } } }, \
    { "1x3 5.1K 2.20: MX2 8 b REC 3 s + kontrola + LV po REC 8 s", { { A_BITS, 1 }, { A_RECFULL, 3 }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }, \
    { "1x3 5.1K 2.20: MX2 prehrani 8 b klipu + LV 8 s", { { A_PLAYNEW, 0 }, { A_LVMEAS, 8 } } }, \
    { "1x3 4.7K 2:1: MX2 rezim (Crop mood jako menu) + LV 8 s", { { A_CMS, CMS(1, 4) }, { A_MODE, W_CFG }, { A_LVMEAS, 8 } } }, \
    { "1x3 4.7K 2:1: MX2 14 b REC 3 s + kontrola", { { A_BITS, 0 }, { A_RECFULL, 3 }, { A_CHECK, 0 } } }, \
    { "1x3 4.7K 2:1: MX2 12 b REC 3 s + kontrola", { { A_BITS, 4 }, { A_RECFULL, 3 }, { A_CHECK, 0 } } }, \
    { "1x3 4.7K 2:1: MX2 10 b REC 3 s + kontrola", { { A_BITS, 3 }, { A_RECFULL, 3 }, { A_CHECK, 0 } } }, \
    { "1x3 4.7K 2:1: MX2 9 b REC 3 s + kontrola", { { A_BITS, 2 }, { A_RECFULL, 3 }, { A_CHECK, 0 } } }, \
    { "1x3 4.7K 2:1: MX2 8 b REC 3 s + kontrola + LV po REC 8 s", { { A_BITS, 1 }, { A_RECFULL, 3 }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }, \
    { "1x3 4.7K 2:1: MX2 prehrani 8 b klipu + LV 8 s", { { A_PLAYNEW, 0 }, { A_LVMEAS, 8 } } }, \
    { "1x3 4.1K 16:9: MX2 rezim (Crop mood jako menu) + LV 8 s", { { A_CMS, CMS(1, 5) }, { A_MODE, W_CFG }, { A_LVMEAS, 8 } } }, \
    { "1x3 4.1K 16:9: MX2 14 b REC 3 s + kontrola", { { A_BITS, 0 }, { A_RECFULL, 3 }, { A_CHECK, 0 } } }, \
    { "1x3 4.1K 16:9: MX2 12 b REC 3 s + kontrola", { { A_BITS, 4 }, { A_RECFULL, 3 }, { A_CHECK, 0 } } }, \
    { "1x3 4.1K 16:9: MX2 10 b REC 3 s + kontrola", { { A_BITS, 3 }, { A_RECFULL, 3 }, { A_CHECK, 0 } } }, \
    { "1x3 4.1K 16:9: MX2 9 b REC 3 s + kontrola", { { A_BITS, 2 }, { A_RECFULL, 3 }, { A_CHECK, 0 } } }, \
    { "1x3 4.1K 16:9: MX2 8 b REC 3 s + kontrola + LV po REC 8 s", { { A_BITS, 1 }, { A_RECFULL, 3 }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }, \
    { "1x3 4.1K 16:9: MX2 prehrani 8 b klipu + LV 8 s", { { A_PLAYNEW, 0 }, { A_LVMEAS, 8 } } }, \
    { "1x3 UHD 16:9: MX2 rezim (Crop mood jako menu) + LV 8 s", { { A_CMS, CMS(1, 6) }, { A_MODE, W_CFG }, { A_LVMEAS, 8 } } }, \
    { "1x3 UHD 16:9: MX2 14 b REC 3 s + kontrola", { { A_BITS, 0 }, { A_RECFULL, 3 }, { A_CHECK, 0 } } }, \
    { "1x3 UHD 16:9: MX2 12 b REC 3 s + kontrola", { { A_BITS, 4 }, { A_RECFULL, 3 }, { A_CHECK, 0 } } }, \
    { "1x3 UHD 16:9: MX2 10 b REC 3 s + kontrola", { { A_BITS, 3 }, { A_RECFULL, 3 }, { A_CHECK, 0 } } }, \
    { "1x3 UHD 16:9: MX2 9 b REC 3 s + kontrola", { { A_BITS, 2 }, { A_RECFULL, 3 }, { A_CHECK, 0 } } }, \
    { "1x3 UHD 16:9: MX2 8 b REC 3 s + kontrola + LV po REC 8 s", { { A_BITS, 1 }, { A_RECFULL, 3 }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }, \
    { "1x3 UHD 16:9: MX2 prehrani 8 b klipu + LV 8 s", { { A_PLAYNEW, 0 }, { A_LVMEAS, 8 } } }, \
    { "1x3 5.7K 1.53: MX2 rezim (Crop mood jako menu) + LV 12 s", { { A_CMS, CMS(1, 7) }, { A_MODE, W_CFG }, { A_LVMEAS, 12 } } }, \
    { "1x3 5.7K 1.53: MX2 14 b REC 3 s + kontrola", { { A_BITS, 0 }, { A_RECFULL, 3 }, { A_CHECK, 0 } } }, \
    { "1x3 5.7K 1.53: MX2 12 b REC 3 s + kontrola", { { A_BITS, 4 }, { A_RECFULL, 3 }, { A_CHECK, 0 } } }, \
    { "1x3 5.7K 1.53: MX2 10 b REC 3 s + kontrola", { { A_BITS, 3 }, { A_RECFULL, 3 }, { A_CHECK, 0 } } }, \
    { "1x3 5.7K 1.53: MX2 9 b REC 3 s + kontrola", { { A_BITS, 2 }, { A_RECFULL, 3 }, { A_CHECK, 0 } } }, \
    { "1x3 5.7K 1.53: MX2 8 b REC 3 s + kontrola + LV po REC 8 s", { { A_BITS, 1 }, { A_RECFULL, 3 }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }, \
    { "1x3 5.7K 1.53: MX2 prehrani 8 b klipu + LV 8 s", { { A_PLAYNEW, 0 }, { A_LVMEAS, 8 } } }, \
    { "3x3 1080p 3:2 23.976: MX2 rezim (Crop mood jako menu) + LV 8 s", { { A_CMS, CMS(2, 0) }, { A_CMO, CMO(1, 0) }, { A_MODE, W_CFG }, { A_LVMEAS, 8 } } }, \
    { "3x3 1080p 3:2 23.976: MX2 14 b REC 3 s + kontrola", { { A_BITS, 0 }, { A_RECFULL, 3 }, { A_CHECK, 0 } } }, \
    { "3x3 1080p 3:2 23.976: MX2 12 b REC 3 s + kontrola", { { A_BITS, 4 }, { A_RECFULL, 3 }, { A_CHECK, 0 } } }, \
    { "3x3 1080p 3:2 23.976: MX2 10 b REC 3 s + kontrola", { { A_BITS, 3 }, { A_RECFULL, 3 }, { A_CHECK, 0 } } }, \
    { "3x3 1080p 3:2 23.976: MX2 9 b REC 3 s + kontrola", { { A_BITS, 2 }, { A_RECFULL, 3 }, { A_CHECK, 0 } } }, \
    { "3x3 1080p 3:2 23.976: MX2 8 b REC 3 s + kontrola + LV po REC 8 s", { { A_BITS, 1 }, { A_RECFULL, 3 }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }, \
    { "3x3 1080p 3:2 23.976: MX2 prehrani 8 b klipu + LV 8 s", { { A_PLAYNEW, 0 }, { A_LVMEAS, 8 } } }, \
    { "3x3 1080p 3:2 25: MX2 rezim (Crop mood jako menu) + LV 8 s", { { A_CMS, CMS(2, 0) }, { A_CMO, CMO(1, 2) }, { A_MODE, W_CFG }, { A_LVMEAS, 8 } } }, \
    { "3x3 1080p 3:2 25: MX2 14 b REC 3 s + kontrola", { { A_BITS, 0 }, { A_RECFULL, 3 }, { A_CHECK, 0 } } }, \
    { "3x3 1080p 3:2 25: MX2 12 b REC 3 s + kontrola", { { A_BITS, 4 }, { A_RECFULL, 3 }, { A_CHECK, 0 } } }, \
    { "3x3 1080p 3:2 25: MX2 10 b REC 3 s + kontrola", { { A_BITS, 3 }, { A_RECFULL, 3 }, { A_CHECK, 0 } } }, \
    { "3x3 1080p 3:2 25: MX2 9 b REC 3 s + kontrola", { { A_BITS, 2 }, { A_RECFULL, 3 }, { A_CHECK, 0 } } }, \
    { "3x3 1080p 3:2 25: MX2 8 b REC 3 s + kontrola + LV po REC 8 s", { { A_BITS, 1 }, { A_RECFULL, 3 }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }, \
    { "3x3 1080p 3:2 25: MX2 prehrani 8 b klipu + LV 8 s", { { A_PLAYNEW, 0 }, { A_LVMEAS, 8 } } }, \
    { "3x3 1080p 3:2 39: MX2 rezim (Crop mood jako menu) + LV 8 s", { { A_CMS, CMS(2, 0) }, { A_CMO, CMO(1, 1) }, { A_MODE, W_CFG }, { A_LVMEAS, 8 } } }, \
    { "3x3 1080p 3:2 39: MX2 14 b REC 3 s + kontrola", { { A_BITS, 0 }, { A_RECFULL, 3 }, { A_CHECK, 0 } } }, \
    { "3x3 1080p 3:2 39: MX2 12 b REC 3 s + kontrola", { { A_BITS, 4 }, { A_RECFULL, 3 }, { A_CHECK, 0 } } }, \
    { "3x3 1080p 3:2 39: MX2 10 b REC 3 s + kontrola", { { A_BITS, 3 }, { A_RECFULL, 3 }, { A_CHECK, 0 } } }, \
    { "3x3 1080p 3:2 39: MX2 9 b REC 3 s + kontrola", { { A_BITS, 2 }, { A_RECFULL, 3 }, { A_CHECK, 0 } } }, \
    { "3x3 1080p 3:2 39: MX2 8 b REC 3 s + kontrola + LV po REC 8 s", { { A_BITS, 1 }, { A_RECFULL, 3 }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }, \
    { "3x3 1080p 3:2 39: MX2 prehrani 8 b klipu + LV 8 s", { { A_PLAYNEW, 0 }, { A_LVMEAS, 8 } } }, \
    { "3x3 1080p 16:9 23.976: MX2 rezim (Crop mood jako menu) + LV 8 s", { { A_CMS, CMS(2, 1) }, { A_CMO, CMO(1, 0) }, { A_MODE, W_CFG }, { A_LVMEAS, 8 } } }, \
    { "3x3 1080p 16:9 23.976: MX2 14 b REC 3 s + kontrola", { { A_BITS, 0 }, { A_RECFULL, 3 }, { A_CHECK, 0 } } }, \
    { "3x3 1080p 16:9 23.976: MX2 12 b REC 3 s + kontrola", { { A_BITS, 4 }, { A_RECFULL, 3 }, { A_CHECK, 0 } } }, \
    { "3x3 1080p 16:9 23.976: MX2 10 b REC 3 s + kontrola", { { A_BITS, 3 }, { A_RECFULL, 3 }, { A_CHECK, 0 } } }, \
    { "3x3 1080p 16:9 23.976: MX2 9 b REC 3 s + kontrola", { { A_BITS, 2 }, { A_RECFULL, 3 }, { A_CHECK, 0 } } }, \
    { "3x3 1080p 16:9 23.976: MX2 8 b REC 3 s + kontrola + LV po REC 8 s", { { A_BITS, 1 }, { A_RECFULL, 3 }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }, \
    { "3x3 1080p 16:9 23.976: MX2 prehrani 8 b klipu + LV 8 s", { { A_PLAYNEW, 0 }, { A_LVMEAS, 8 } } }, \
    { "3x3 1080p 16:9 25: MX2 rezim (Crop mood jako menu) + LV 8 s", { { A_CMS, CMS(2, 1) }, { A_CMO, CMO(1, 2) }, { A_MODE, W_CFG }, { A_LVMEAS, 8 } } }, \
    { "3x3 1080p 16:9 25: MX2 14 b REC 3 s + kontrola", { { A_BITS, 0 }, { A_RECFULL, 3 }, { A_CHECK, 0 } } }, \
    { "3x3 1080p 16:9 25: MX2 12 b REC 3 s + kontrola", { { A_BITS, 4 }, { A_RECFULL, 3 }, { A_CHECK, 0 } } }, \
    { "3x3 1080p 16:9 25: MX2 10 b REC 3 s + kontrola", { { A_BITS, 3 }, { A_RECFULL, 3 }, { A_CHECK, 0 } } }, \
    { "3x3 1080p 16:9 25: MX2 9 b REC 3 s + kontrola", { { A_BITS, 2 }, { A_RECFULL, 3 }, { A_CHECK, 0 } } }, \
    { "3x3 1080p 16:9 25: MX2 8 b REC 3 s + kontrola + LV po REC 8 s", { { A_BITS, 1 }, { A_RECFULL, 3 }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }, \
    { "3x3 1080p 16:9 25: MX2 prehrani 8 b klipu + LV 8 s", { { A_PLAYNEW, 0 }, { A_LVMEAS, 8 } } }, \
    { "3x3 1080p 16:9 39: MX2 rezim (Crop mood jako menu) + LV 8 s", { { A_CMS, CMS(2, 1) }, { A_CMO, CMO(1, 1) }, { A_MODE, W_CFG }, { A_LVMEAS, 8 } } }, \
    { "3x3 1080p 16:9 39: MX2 14 b REC 3 s + kontrola", { { A_BITS, 0 }, { A_RECFULL, 3 }, { A_CHECK, 0 } } }, \
    { "3x3 1080p 16:9 39: MX2 12 b REC 3 s + kontrola", { { A_BITS, 4 }, { A_RECFULL, 3 }, { A_CHECK, 0 } } }, \
    { "3x3 1080p 16:9 39: MX2 10 b REC 3 s + kontrola", { { A_BITS, 3 }, { A_RECFULL, 3 }, { A_CHECK, 0 } } }, \
    { "3x3 1080p 16:9 39: MX2 9 b REC 3 s + kontrola", { { A_BITS, 2 }, { A_RECFULL, 3 }, { A_CHECK, 0 } } }, \
    { "3x3 1080p 16:9 39: MX2 8 b REC 3 s + kontrola + LV po REC 8 s", { { A_BITS, 1 }, { A_RECFULL, 3 }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }, \
    { "3x3 1080p 16:9 39: MX2 prehrani 8 b klipu + LV 8 s", { { A_PLAYNEW, 0 }, { A_LVMEAS, 8 } } }, \
    { "OFF (Canon nativ): MX2 rezim (Crop mood jako menu) + LV 8 s", { { A_CMS, CMS(0, 0) }, { A_MODE, W_CFG }, { A_LVMEAS, 8 } } }, \
    { "OFF (Canon nativ): MX2 14 b REC 3 s + kontrola + LV po REC 8 s", { { A_BITS, 0 }, { A_RECFULL, 3 }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }, \
    { "OFF (Canon nativ): MX2 prehrani 14 b klipu + LV 8 s", { { A_PLAYNEW, 0 }, { A_LVMEAS, 8 } } }, \
    { "1x1 3.3K 16:9: MX2 rezim (Crop mood jako menu) + LV 8 s", { { A_CMS, CMS(3, 0) }, { A_MODE, W_CFG }, { A_LVMEAS, 8 } } }, \
    { "1x1 3.3K 16:9: MX2 9 b REC 3 s + kontrola", { { A_BITS, 2 }, { A_RECFULL, 3 }, { A_CHECK, 0 } } }, \
    { "1x1 3.3K 16:9: MX2 8 b REC 3 s + kontrola + LV po REC 8 s", { { A_BITS, 1 }, { A_RECFULL, 3 }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }, \
    { "1x1 3.3K 2.39: MX2 rezim (Crop mood jako menu) + LV 8 s", { { A_CMS, CMS(3, 1) }, { A_MODE, W_CFG }, { A_LVMEAS, 8 } } }, \
    { "1x1 3.3K 2.39: MX2 14 b REC 3 s + kontrola", { { A_BITS, 0 }, { A_RECFULL, 3 }, { A_CHECK, 0 } } }, \
    { "1x1 3.3K 2.39: MX2 8 b REC 3 s + kontrola + LV po REC 8 s", { { A_BITS, 1 }, { A_RECFULL, 3 }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }, \
    { "1x1 3.3K 2.35: MX2 rezim (Crop mood jako menu) + LV 8 s", { { A_CMS, CMS(3, 2) }, { A_MODE, W_CFG }, { A_LVMEAS, 8 } } }, \
    { "1x1 3.3K 2.35: MX2 14 b REC 3 s + kontrola", { { A_BITS, 0 }, { A_RECFULL, 3 }, { A_CHECK, 0 } } }, \
    { "1x1 3.3K 2.35: MX2 12 b REC 3 s + kontrola + LV po REC 8 s", { { A_BITS, 4 }, { A_RECFULL, 3 }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }, \
    { "1x1 3K 16:9: MX2 rezim (Crop mood jako menu) + LV 8 s", { { A_CMS, CMS(3, 5) }, { A_MODE, W_CFG }, { A_LVMEAS, 8 } } }, \
    { "1x1 3K 16:9: MX2 12 b REC 3 s + kontrola", { { A_BITS, 4 }, { A_RECFULL, 3 }, { A_CHECK, 0 } } }, \
    { "1x1 3K 16:9: MX2 10 b REC 3 s + kontrola + LV po REC 8 s", { { A_BITS, 3 }, { A_RECFULL, 3 }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }, \
    { "1x1 3K 2.39: MX2 rezim (Crop mood jako menu) + LV 8 s", { { A_CMS, CMS(3, 6) }, { A_MODE, W_CFG }, { A_LVMEAS, 8 } } }, \
    { "1x1 3K 2.39: MX2 10 b REC 3 s + kontrola", { { A_BITS, 3 }, { A_RECFULL, 3 }, { A_CHECK, 0 } } }, \
    { "1x1 3K 2.39: MX2 9 b REC 3 s + kontrola + LV po REC 8 s", { { A_BITS, 2 }, { A_RECFULL, 3 }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }, \
    { "1x1 3K 2.35: MX2 rezim (Crop mood jako menu) + LV 8 s", { { A_CMS, CMS(3, 7) }, { A_MODE, W_CFG }, { A_LVMEAS, 8 } } }, \
    { "1x1 3K 2.35: MX2 9 b REC 3 s + kontrola", { { A_BITS, 2 }, { A_RECFULL, 3 }, { A_CHECK, 0 } } }, \
    { "1x1 3K 2.35: MX2 8 b REC 3 s + kontrola + LV po REC 8 s", { { A_BITS, 1 }, { A_RECFULL, 3 }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }, \
    { "1x1 2.8K 16:9: MX2 rezim (Crop mood jako menu) + LV 8 s", { { A_CMS, CMS(3, 8) }, { A_MODE, W_CFG }, { A_LVMEAS, 8 } } }, \
    { "1x1 2.8K 16:9: MX2 14 b REC 3 s + kontrola", { { A_BITS, 0 }, { A_RECFULL, 3 }, { A_CHECK, 0 } } }, \
    { "1x1 2.8K 16:9: MX2 8 b REC 3 s + kontrola + LV po REC 8 s", { { A_BITS, 1 }, { A_RECFULL, 3 }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }, \
    { "1x1 2.8K 2.39: MX2 rezim (Crop mood jako menu) + LV 8 s", { { A_CMS, CMS(3, 9) }, { A_MODE, W_CFG }, { A_LVMEAS, 8 } } }, \
    { "1x1 2.8K 2.39: MX2 14 b REC 3 s + kontrola", { { A_BITS, 0 }, { A_RECFULL, 3 }, { A_CHECK, 0 } } }, \
    { "1x1 2.8K 2.39: MX2 12 b REC 3 s + kontrola + LV po REC 8 s", { { A_BITS, 4 }, { A_RECFULL, 3 }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }, \
    { "1x1 2.8K 2.35: MX2 rezim (Crop mood jako menu) + LV 8 s", { { A_CMS, CMS(3, 10) }, { A_MODE, W_CFG }, { A_LVMEAS, 8 } } }, \
    { "1x1 2.8K 2.35: MX2 12 b REC 3 s + kontrola", { { A_BITS, 4 }, { A_RECFULL, 3 }, { A_CHECK, 0 } } }, \
    { "1x1 2.8K 2.35: MX2 10 b REC 3 s + kontrola + LV po REC 8 s", { { A_BITS, 3 }, { A_RECFULL, 3 }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }, \
    { "1x1 2.5K 16:9: MX2 rezim (Crop mood jako menu) + LV 8 s", { { A_CMS, CMS(3, 11) }, { A_MODE, W_CFG }, { A_LVMEAS, 8 } } }, \
    { "1x1 2.5K 16:9: MX2 10 b REC 3 s + kontrola", { { A_BITS, 3 }, { A_RECFULL, 3 }, { A_CHECK, 0 } } }, \
    { "1x1 2.5K 16:9: MX2 9 b REC 3 s + kontrola + LV po REC 8 s", { { A_BITS, 2 }, { A_RECFULL, 3 }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }, \
    { "1x1 2.5K 2.39: MX2 rezim (Crop mood jako menu) + LV 8 s", { { A_CMS, CMS(3, 12) }, { A_MODE, W_CFG }, { A_LVMEAS, 8 } } }, \
    { "1x1 2.5K 2.39: MX2 9 b REC 3 s + kontrola", { { A_BITS, 2 }, { A_RECFULL, 3 }, { A_CHECK, 0 } } }, \
    { "1x1 2.5K 2.39: MX2 8 b REC 3 s + kontrola + LV po REC 8 s", { { A_BITS, 1 }, { A_RECFULL, 3 }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }, \
    { "1x1 2.5K 2.35: MX2 rezim (Crop mood jako menu) + LV 8 s", { { A_CMS, CMS(3, 13) }, { A_MODE, W_CFG }, { A_LVMEAS, 8 } } }, \
    { "1x1 2.5K 2.35: MX2 14 b REC 3 s + kontrola", { { A_BITS, 0 }, { A_RECFULL, 3 }, { A_CHECK, 0 } } }, \
    { "1x1 2.5K 2.35: MX2 8 b REC 3 s + kontrola + LV po REC 8 s", { { A_BITS, 1 }, { A_RECFULL, 3 }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }, \
    { "1x1 UHD 2.50: MX2 rezim (Crop mood jako menu) + LV 8 s", { { A_CMS, CMS(3, 16) }, { A_MODE, W_CFG }, { A_LVMEAS, 8 } } }, \
    { "1x1 UHD 2.50: MX2 10 b REC 3 s + kontrola + LV po REC 8 s", { { A_BITS, 3 }, { A_RECFULL, 3 }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }, \
    { "1x1 3K 1.60: MX2 rezim (Crop mood jako menu) + LV 8 s", { { A_CMS, CMS(3, 17) }, { A_MODE, W_CFG }, { A_LVMEAS, 8 } } }, \
    { "1x1 3K 1.60: MX2 9 b REC 3 s + kontrola + LV po REC 8 s", { { A_BITS, 2 }, { A_RECFULL, 3 }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }, \
    { "1x1 4K 2.71: MX2 rezim (Crop mood jako menu) + LV 8 s", { { A_CMS, CMS(3, 15) }, { A_MODE, W_CFG }, { A_LVMEAS, 8 } } }, \
    { "1x1 4K 2.71: MX2 8 b REC 3 s + kontrola + LV po REC 8 s", { { A_BITS, 1 }, { A_RECFULL, 3 }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }, \
    { "1x1 3.5K 2.39: MX2 rezim (Crop mood jako menu) + LV 8 s", { { A_CMS, CMS(3, 3) }, { A_MODE, W_CFG }, { A_LVMEAS, 8 } } }, \
    { "1x1 3.5K 2.39: MX2 12 b REC 3 s + kontrola", { { A_BITS, 4 }, { A_RECFULL, 3 }, { A_CHECK, 0 } } }, \
    { "1x1 3.5K 2.39: MX2 10 b REC 3 s + kontrola", { { A_BITS, 3 }, { A_RECFULL, 3 }, { A_CHECK, 0 } } }, \
    { "1x1 3.5K 2.39: MX2 8 b REC 3 s + kontrola + LV po REC 8 s", { { A_BITS, 1 }, { A_RECFULL, 3 }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }, \
    { "1x1 3.5K 2.35: MX2 rezim (Crop mood jako menu) + LV 8 s", { { A_CMS, CMS(3, 4) }, { A_MODE, W_CFG }, { A_LVMEAS, 8 } } }, \
    { "1x1 3.5K 2.35: MX2 14 b REC 3 s + kontrola", { { A_BITS, 0 }, { A_RECFULL, 3 }, { A_CHECK, 0 } } }, \
    { "1x1 3.5K 2.35: MX2 10 b REC 3 s + kontrola", { { A_BITS, 3 }, { A_RECFULL, 3 }, { A_CHECK, 0 } } }, \
    { "1x1 3.5K 2.35: MX2 9 b REC 3 s + kontrola + LV po REC 8 s", { { A_BITS, 2 }, { A_RECFULL, 3 }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }, \
    { "1x1 3.5K 2.20: MX2 rezim (Crop mood jako menu) + LV 8 s", { { A_CMS, CMS(3, 19) }, { A_MODE, W_CFG }, { A_LVMEAS, 8 } } }, \
    { "1x1 3.5K 2.20: MX2 12 b REC 3 s + kontrola", { { A_BITS, 4 }, { A_RECFULL, 3 }, { A_CHECK, 0 } } }, \
    { "1x1 3.5K 2.20: MX2 9 b REC 3 s + kontrola", { { A_BITS, 2 }, { A_RECFULL, 3 }, { A_CHECK, 0 } } }, \
    { "1x1 3.5K 2.20: MX2 8 b REC 3 s + kontrola + LV po REC 8 s", { { A_BITS, 1 }, { A_RECFULL, 3 }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }, \
    { "1x1 2K 16:9 Full: MX2 rezim (Crop mood jako menu) + LV 8 s", { { A_CMS, CMS(3, 14) }, { A_CMO, CMO(4, 0) }, { A_MODE, W_CFG }, { A_LVMEAS, 8 } } }, \
    { "1x1 2K 16:9 Full: MX2 14 b REC 3 s + kontrola", { { A_BITS, 0 }, { A_RECFULL, 3 }, { A_CHECK, 0 } } }, \
    { "1x1 2K 16:9 Full: MX2 12 b REC 3 s + kontrola", { { A_BITS, 4 }, { A_RECFULL, 3 }, { A_CHECK, 0 } } }, \
    { "1x1 2K 16:9 Full: MX2 10 b REC 3 s + kontrola", { { A_BITS, 3 }, { A_RECFULL, 3 }, { A_CHECK, 0 } } }, \
    { "1x1 2K 16:9 Full: MX2 9 b REC 3 s + kontrola", { { A_BITS, 2 }, { A_RECFULL, 3 }, { A_CHECK, 0 } } }, \
    { "1x1 2K 16:9 Full: MX2 8 b REC 3 s + kontrola + LV po REC 8 s", { { A_BITS, 1 }, { A_RECFULL, 3 }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }, \
    { "1x1 2K 16:9 Full: MX2 prehrani 8 b klipu + LV 8 s", { { A_PLAYNEW, 0 }, { A_LVMEAS, 8 } } }, \
    { "1x1 2K 16:9 1:1: MX2 rezim (Crop mood jako menu) + LV 8 s", { { A_CMS, CMS(3, 14) }, { A_CMO, CMO(4, 1) }, { A_MODE, W_CFG }, { A_LVMEAS, 8 } } }, \
    { "1x1 2K 16:9 1:1: MX2 14 b REC 3 s + kontrola", { { A_BITS, 0 }, { A_RECFULL, 3 }, { A_CHECK, 0 } } }, \
    { "1x1 2K 16:9 1:1: MX2 10 b REC 3 s + kontrola + LV po REC 8 s", { { A_BITS, 3 }, { A_RECFULL, 3 }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }, \
    { "1x1 2K 16:9 1:1: MX2 prehrani 10 b klipu + LV 8 s", { { A_PLAYNEW, 0 }, { A_LVMEAS, 8 } } }, \
    { "1x1 2K 3:2: MX2 rezim (Crop mood jako menu) + LV 8 s", { { A_CMS, CMS(3, 18) }, { A_MODE, W_CFG }, { A_LVMEAS, 8 } } }, \
    { "1x1 2K 3:2: MX2 14 b REC 3 s + kontrola", { { A_BITS, 0 }, { A_RECFULL, 3 }, { A_CHECK, 0 } } }, \
    { "1x1 2K 3:2: MX2 12 b REC 3 s + kontrola", { { A_BITS, 4 }, { A_RECFULL, 3 }, { A_CHECK, 0 } } }, \
    { "1x1 2K 3:2: MX2 10 b REC 3 s + kontrola", { { A_BITS, 3 }, { A_RECFULL, 3 }, { A_CHECK, 0 } } }, \
    { "1x1 2K 3:2: MX2 9 b REC 3 s + kontrola", { { A_BITS, 2 }, { A_RECFULL, 3 }, { A_CHECK, 0 } } }, \
    { "1x1 2K 3:2: MX2 8 b REC 3 s + kontrola + LV po REC 8 s", { { A_BITS, 1 }, { A_RECFULL, 3 }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }, \
    { "1x1 2K 3:2: MX2 prehrani 8 b klipu + LV 8 s", { { A_PLAYNEW, 0 }, { A_LVMEAS, 8 } } }, \
    { "1x1 5.8K 3:2 7.4 fps Full: MX2 rezim (Crop mood jako menu)", { { A_CMS, CMS(3, 20) }, { A_CMO, CMO(2, 0) }, { A_CMO, CMO(3, 0) }, { A_MODE, W_CFG } } }, \
    { "1x1 5.8K 3:2 7.4 fps Full: MX2 LV 12 s", { { A_LVMEAS, 12 } } }, \
    { "1x1 5.8K 3:2 7.4 fps Full: MX2 14 b REC 3 s + kontrola", { { A_BITS, 0 }, { A_RECFULL, 3 }, { A_CHECK, 0 } } }, \
    { "1x1 5.8K 3:2 7.4 fps Full: MX2 12 b REC 3 s + kontrola", { { A_BITS, 4 }, { A_RECFULL, 3 }, { A_CHECK, 0 } } }, \
    { "1x1 5.8K 3:2 7.4 fps Full: MX2 10 b REC 3 s + kontrola", { { A_BITS, 3 }, { A_RECFULL, 3 }, { A_CHECK, 0 } } }, \
    { "1x1 5.8K 3:2 7.4 fps Full: MX2 9 b REC 3 s + kontrola", { { A_BITS, 2 }, { A_RECFULL, 3 }, { A_CHECK, 0 } } }, \
    { "1x1 5.8K 3:2 7.4 fps Full: MX2 8 b REC 3 s + kontrola + LV po REC 8 s", { { A_BITS, 1 }, { A_RECFULL, 3 }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }, \
    { "1x1 5.8K 3:2 7.4 fps Full: MX2 prehrani 8 b klipu + LV 8 s", { { A_PLAYNEW, 0 }, { A_LVMEAS, 8 } } }, \
    { "1x1 5.8K 3:2 6 fps Full: MX2 rezim (Crop mood jako menu)", { { A_CMS, CMS(3, 20) }, { A_CMO, CMO(2, 1) }, { A_CMO, CMO(3, 0) }, { A_MODE, W_CFG } } }, \
    { "1x1 5.8K 3:2 6 fps Full: MX2 LV 12 s", { { A_LVMEAS, 12 } } }, \
    { "1x1 5.8K 3:2 6 fps Full: MX2 14 b REC 3 s + kontrola", { { A_BITS, 0 }, { A_RECFULL, 3 }, { A_CHECK, 0 } } }, \
    { "1x1 5.8K 3:2 6 fps Full: MX2 12 b REC 3 s + kontrola", { { A_BITS, 4 }, { A_RECFULL, 3 }, { A_CHECK, 0 } } }, \
    { "1x1 5.8K 3:2 6 fps Full: MX2 10 b REC 3 s + kontrola", { { A_BITS, 3 }, { A_RECFULL, 3 }, { A_CHECK, 0 } } }, \
    { "1x1 5.8K 3:2 6 fps Full: MX2 9 b REC 3 s + kontrola", { { A_BITS, 2 }, { A_RECFULL, 3 }, { A_CHECK, 0 } } }, \
    { "1x1 5.8K 3:2 6 fps Full: MX2 8 b REC 3 s + kontrola + LV po REC 8 s", { { A_BITS, 1 }, { A_RECFULL, 3 }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }, \
    { "1x1 5.8K 3:2 6 fps Full: MX2 prehrani 8 b klipu + LV 8 s", { { A_PLAYNEW, 0 }, { A_LVMEAS, 8 } } }, \
    { "1x1 5.8K 3:2 5 fps Full: MX2 rezim (Crop mood jako menu)", { { A_CMS, CMS(3, 20) }, { A_CMO, CMO(2, 2) }, { A_CMO, CMO(3, 0) }, { A_MODE, W_CFG } } }, \
    { "1x1 5.8K 3:2 5 fps Full: MX2 LV 12 s", { { A_LVMEAS, 12 } } }, \
    { "1x1 5.8K 3:2 5 fps Full: MX2 14 b REC 3 s + kontrola", { { A_BITS, 0 }, { A_RECFULL, 3 }, { A_CHECK, 0 } } }, \
    { "1x1 5.8K 3:2 5 fps Full: MX2 12 b REC 3 s + kontrola", { { A_BITS, 4 }, { A_RECFULL, 3 }, { A_CHECK, 0 } } }, \
    { "1x1 5.8K 3:2 5 fps Full: MX2 10 b REC 3 s + kontrola", { { A_BITS, 3 }, { A_RECFULL, 3 }, { A_CHECK, 0 } } }, \
    { "1x1 5.8K 3:2 5 fps Full: MX2 9 b REC 3 s + kontrola", { { A_BITS, 2 }, { A_RECFULL, 3 }, { A_CHECK, 0 } } }, \
    { "1x1 5.8K 3:2 5 fps Full: MX2 8 b REC 3 s + kontrola + LV po REC 8 s", { { A_BITS, 1 }, { A_RECFULL, 3 }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }, \
    { "1x1 5.8K 3:2 5 fps Full: MX2 prehrani 8 b klipu + LV 8 s", { { A_PLAYNEW, 0 }, { A_LVMEAS, 8 } } }, \
    { "1x1 5.8K 3:2 5 fps Centre: MX2 rezim (Crop mood jako menu)", { { A_CMS, CMS(3, 20) }, { A_CMO, CMO(2, 2) }, { A_CMO, CMO(3, 1) }, { A_MODE, W_CFG } } }, \
    { "1x1 5.8K 3:2 5 fps Centre: MX2 LV 12 s", { { A_LVMEAS, 12 } } }, \
    { "1x1 5.8K 3:2 5 fps Centre: MX2 14 b REC 3 s + kontrola + LV po REC 8 s", { { A_BITS, 0 }, { A_RECFULL, 3 }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }, \
    { "1x1 5.8K 3:2 7.4 fps Centre: MX2 rezim (Crop mood jako menu)", { { A_CMS, CMS(3, 20) }, { A_CMO, CMO(2, 0) }, { A_CMO, CMO(3, 1) }, { A_MODE, W_CFG } } }, \
    { "1x1 5.8K 3:2 7.4 fps Centre: MX2 LV 12 s", { { A_LVMEAS, 12 } } }, \
    { "1x1 5.8K 3:2 7.4 fps Centre: MX2 12 b REC 3 s + kontrola + LV po REC 8 s", { { A_BITS, 4 }, { A_RECFULL, 3 }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }, \
    { "1x1 5.8K 3:2 6 fps Centre: MX2 rezim (Crop mood jako menu)", { { A_CMS, CMS(3, 20) }, { A_CMO, CMO(2, 1) }, { A_CMO, CMO(3, 1) }, { A_MODE, W_CFG } } }, \
    { "1x1 5.8K 3:2 6 fps Centre: MX2 LV 12 s", { { A_LVMEAS, 12 } } }, \
    { "1x1 5.8K 3:2 6 fps Centre: MX2 10 b REC 3 s + kontrola + LV po REC 8 s", { { A_BITS, 3 }, { A_RECFULL, 3 }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }   /* T2F S1 */
/* MX2: 3x3 45 / 48 / 50 / 59.94 v1.0 = puvodni presety 3x3_1X_45p..60p — jen s Canon Movie rec. size 1280x720 50/60 (user prepne v Canon menu).
 * T2F HFR (24.11.2026, „testy na HFR jako jedna separatni polozka, kterou vyzkousime stranou, ale provede vse, co je potreba otestovat v HFR (prvne
 * manualne prepnu na 720p 60 fps v Canonu)“): cast 24, mimo branu STABLE. Na radek: rezim (Crop mood
 * jako menu) + LV 8 s; bity 14 / 12 / 10 / 9 / 8 — REC 5 s (do samovolneho zastaveni) + kontrola ze souboru (rozmer MLV, fps MLVI, chyby komprese)
 * + LV po REC 8 s; ML menu otevrit / zavrit + LV 8 s; u 59.94 navic dlouhy
 * REC 20 s 14 b (zapis / buffer full, radky REC+). S2 (BMP1) a S3 (x5 hybrid) jako vsude. Souhrn casti = tabulka radek × bity (radky HFR TAB: rozmer, fps MLV,
 * ocekavane fps crop_rec, komprese, KONTROLA, nahled za REC stal; obdelnik nahledu radku = pozorovani pro usera, LCD ukazuje jen horni cast obrazu [M 04.11.]).
 * Rozmery 48 / 59.94 = MERENI (crop_mood_rec_dims 0 ⇒ nehodnoceno; otazka 1040 / 800 vs 1.85 / 2.50) — od FX850 max cteni 1050 / 804 a hodnoceno (crop_mood_rec_dims + HFRM). Na konci T2_BACK + hlaska „HFR done - set Canon 1080p 23.976“.
 * HFR1 (25.11.2026, [M] T2P24 lvtest fx732: pred krokem 1 cekani 45 s „needs 1x3 or 1080p LiveView (crop OFF)“ 3× ⇒ PRERUSENO): prehravac lvplay se
 * v Canon 720p nespusti nikdy (lvplay pl_ready: bez FIRE a 6804 ≠ nativni 1080p) ⇒ radky „prehrani 8 b klipu“ a „REC po prehravaci“ pryc (39 ⇒ 31 kroku),
 * cast ceka na klidne LV bez prehravace (t2_idle) a sw lvfix (STOP seznam x1 0xFF95C360, lvfix sw_n) hodnoti jen, kdyz ho lvfix v rezimu pocita.
 * Prehrani HFR klipu = rucne z 1080p (PLAY ⇒ galerie). */
#define T2_V7B(NM, B, CFG) { "3x3 720p " NM ": " B " REC 5 s + kontrola + LV po REC 8 s", { { A_BITS, CFG }, { A_RECFULL, 5 }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }
#define T2_V7R(NM, ID, P) \
    { "3x3 720p " NM ": rezim (Crop mood jako menu) + LV 8 s", { { A_CMS, CMS(4, (ID) - 3) }, { A_MODE, W_CFG }, { A_LVMEAS, 8 } } }, \
    P(NM, "14 b", 0), P(NM, "12 b", 4), P(NM, "10 b", 3), P(NM, "9 b", 2), P(NM, "8 b", 1), \
    { "3x3 720p " NM ": ML menu otevrit / zavrit + LV 8 s", { { A_MENU, 0 }, { A_LVMEAS, 8 } } }
/* HP1 (28.11.2026): nahled 50 fps ve spravnem pomeru (lvfix_hp1_on). Rameno = paka + restart LV (sada plati jen od initu:
 * te2 (2,4) pred bounce, SSLT / slot / klice pri initu), pak 5 bitu; poradi A B A B, na konci paka 0 + restart. Souhrn „HP1 ABAB“ v HFR TAB. */
#define T2_V7H5(NM) T2_V7B(NM, "14 b", 0), T2_V7B(NM, "12 b", 4), T2_V7B(NM, "10 b", 3), T2_V7B(NM, "9 b", 2), T2_V7B(NM, "8 b", 1)
/* HP1 B BEZ Canon path logu (FX827 [M]: zamek ramene B = artefakt path logu testu, H-PL): rameno B = produktova sada F2 + R-B (A_HP1). */
#define T2_V7HN(NM, T) \
    { "3x3 720p " NM ": HP1 rameno " T " BEZ path logu + restart LV (Pause/Resume) + LV 8 s", { { A_HP1, 1 }, { A_LVRS, 0 }, { A_LVMEAS, 8 } } }, \
    { "3x3 720p " NM ": HP1 rameno " T " stav po restartu", { { A_HP1S, 0 } } }
#define T2_V7R3(NM) T2_V7B(NM, "14 b", 0), T2_V7B(NM, "12 b", 4), T2_V7B(NM, "10 b", 3)
/* FX836 [M FX835]: stani po nastupu drzi do restartu LV ⇒ okna za sebou nejsou nezavisla. Pokus = paka + plny restart LV v B (Pause/Resume, HP1 init) + LV 8 s;
 * 12 pokusu S0 S1 S0 S1 … v 59.94 a 48p (nastup na pokus; zaroven overi, ze restart LV v B stani zrusi = akce budouciho hlidace). */
#define T2_T7(NM) { "3x3 720p " NM ": pokus = restart LV v B (Pause/Resume) + LV 8 s (SLW720 konstanta)", { { A_LVRS, 0 }, { A_LVMEAS, 8 } } }
#define T2_T7x2(NM) T2_T7(NM), T2_T7(NM)
#define T2_T7x12(NM) T2_T7x2(NM), T2_T7x2(NM), T2_T7x2(NM), T2_T7x2(NM), T2_T7x2(NM), T2_T7x2(NM)
#define T2_V7R1(NM) T2_V7B(NM, "14 b", 0)
/* PL720 (02.12.2026): prehravac v Canon 720p = sezeni v BEZICIM LV 720p (HP1 B) bez prepinani rezimu;
 * krok = maska lvplay_pl720 VSE + udaje noveho klipu (galerie: binning / stitek / rozliseni / fps, H = ocekavana vyska) + prehrani noveho klipu (radek REC 14 b) 6 s
 * (lista prehravace, realny cas 1,5–3 s, zpomaleni 3,5–5,5 s) + vyhodnoceni citacu lvfix_pl7 / lvplay_pl7 s predikci + cerne radky mimo klip a stred obrazu (p7c_eval) + maska zpet + LV 8 s
 * (detektory LCD po restartu Pause/Resume na konci sezeni), pak stav HP1 po restartu. Predikce v A_PL7 2 / pl7_eval2 a README FX871. */
#define PL7C(H) (1 | ((H) << 8))   /* A_PL7 1 + ocekavana vyska klipu (720 = nativ Canon 720p 3x5) */
#define T2_V7PL(NM, H) \
    { "3x3 720p " NM ": PL720 prehrani noveho klipu v LV 720p + LV 8 s", { { A_PL7, PL7C(H) }, { A_PLAYNEW, 0 }, { A_PL7, 2 }, { A_LVMEAS, 8 } } }, \
    { "3x3 720p " NM ": PL720 stav HP1 po prehravaci", { { A_HP1S, 0 } } }
#define T2_V7GL(T) { T ": galerie z LV 720p (bezi v 1080p) + LV 8 s", { { A_PLAYNEW, 0 }, { A_GAL, 0 }, { A_CSC, CSC(1, 15) }, { A_LVMEAS, 8 } } }   /* RC6A: prehravac si Canon velikost prepne a vrati */
#define T2_V7HL(T) { T ": prepnuti na starsi nizsi klip (radky mimo klip cerne)", { { A_PL7, 1 }, { A_PLAYNEW, 0 }, { A_GOTO, -1 }, { A_PL7, 2 } } }   /* RC5T: 48p 1050 → 59.94 804 */
/* AC720 konstanta od FX875 (ABAB FX873 / FX874 [M], tag fx874 = paka): okno LV 8 s v HP1 B + TK2 okno kroku (volno CPU, probuzeni/s po ulohach).
 * PL7A / RLY1 / VSX odlozeny (FX873 [M], archiv_kodu/2026_12_03_fx874). */
#define T2_HCLT(NM) { "3x3 720p " NM ": HP1 B LV 8 s + TK2", { { A_TKW, 1 }, { A_LVMEAS, 8 }, { A_TKW, 0 } } }
/* LRU konstanta od FX877 (ABAB FX876 [M], paka LRU pod tagem fx876): okno po restartu LV (flush, rozjezdove klice) + ustalene okno, 2x. */
#define T2_RSW(NM) { "3x3 720p " NM ": restart LV + LV 8 s (po flush cache)", { { A_LVRS, 0 }, { A_LVMEAS, 8 } } }
#define T2_RS2(NM) T2_RSW(NM), T2_HCL(NM), T2_RSW(NM), T2_HCL(NM)
/* PS7 (konstanta od FX884, [M FX883 B 2/2]): PLAY v LV 59.94 (LCD) ⇒ sezeni v 50p (RS7 tam i zpet); 2 sezeni
 * + REC 14 b v 59.94 po bloku (REC po prehravaci). Na HDMI se PS7 nepouziva (Canon prohlizec) ⇒ program HDMI bez prehrani (s HD7 0 je PLAY v 720p na HDMI Canon prohlizec). PX59 odlozen (archiv_kodu/2026_12_04_fx883). */
#define T2_PSBLK T2_V7PL("59.94", 804), T2_V7PL("59.94", 804), T2_V7R1("59.94")
#define T2_V7END(NM) \
    { "3x3 720p " NM ": ML menu otevrit / zavrit + LV 8 s", { { A_MENU, 0 }, { A_LVMEAS, 8 } } }, \
    { "3x3 720p " NM ": HP1 rameno zpet A BEZ path logu + restart LV (Pause/Resume) + LV 8 s", { { A_HP1, 0 }, { A_LVRS, 0 }, { A_LVMEAS, 8 } } }
/* HFRC2 (02.12.2026, FX848): cast 24 = OVERENI konstant HP1F + RS7 (bez ABAB), cely cas Canon 720p, LCD (HDMI
 * odpojene). Diag R59 1 (cas 720p START listu, cena HP1 rov haku). Na preset (59.94, 48, 50, 45): rezim (A) + LV, HP1 B + restart + LV (okno 1 = po restartu),
 * stav, 2 dalsi okna LV, REC 14 b + kontrola + LV po REC (59.94 navic REC 20 s), 50p PL720, zpet A. Pak 8 prepnuti presetu RS7 v HP1 B (kazde + LV 8 s =
 * hodnoceni az po ustaleni, FX847: LV 4 s ⇒ „2 s hodnoceno“ ⇒ falesna CHYBA „LV neni / pauza“) + stav HP1. Nakonec 59.94 REC 14 b + PL720 (FX838: PL720
 * v 59.94 jednou zamrzl pred streamem ⇒ az na konci, at nezmari zbytek). Predikce v README buildu (TMP_hfrclean_2). */
#define T2_HCE(NM, ID) \
    { "3x3 720p " NM ": rezim (Crop mood jako menu) + LV 8 s", { { A_CMS, CMS(4, (ID) - 3) }, { A_MODE, W_CFG }, { A_LVMEAS, 8 } } }, \
    { "3x3 720p " NM ": HP1 B + restart LV + LV 8 s", { { A_HP1, 1 }, { A_LVRS, 0 }, { A_LVMEAS, 8 } } }, \
    { "3x3 720p " NM ": HP1 B stav", { { A_HP1S, 0 } } }
#define T2_HCL(NM) { "3x3 720p " NM ": HP1 B LV 8 s", { { A_LVMEAS, 8 } } }
#define T2_HCX(NM) { "3x3 720p " NM ": zpet A + restart LV + LV 8 s", { { A_HP1, 0 }, { A_LVRS, 0 }, { A_LVMEAS, 8 } } }
#define T2_HCP(NM, ID) \
    { "3x3 720p RS7 prepnuti -> " NM " (menu) + LV 8 s", { { A_CMS, CMS(4, (ID) - 3) }, { A_MODE, W_CFG }, { A_LVMEAS, 8 } } }, \
    { "3x3 720p RS7 " NM ": HP1 B stav", { { A_HP1S, 0 } } }
#define T2_HCP4 T2_HCP("50", 5), T2_HCP("59.94", 6), T2_HCP("48", 4), T2_HCP("45", 3)
/* HFRM (02.12.2026, FX850): Crop mood ma rezim „3x3 HFR“ (A_CMS 4, radek = Resolution 1080p / 1050p / 960p / 804p, Frame rate
 * svazany) a zaznam = max cteni jako puvodni ML ⇒ po REC 14 b kazdeho presetu krok: klip 1920 x vyska (RAWI) + text menu Resolution / Aspect ratio / Recorded.
 * lvfix_hp1_on je od FX850 vychozi 1 (produkt) ⇒ brana casti nastavi rameno A (paka 0) jako driv, hp1_restore vrati hodnotu pred casti. */
#define T2_HFRM(NM, H) { "3x3 720p " NM ": HFRM klip 1920x" #H " + text menu Resolution / Aspect ratio / Recorded", { { A_HFRM, H } } }
#define T2_V720 \
    { "3x3 720p: brana Canon 1280x720 50/60 fps + HP1 rameno A (paka 0, vychozi produktu je 1) + restart LV", { { A_V720, 0 }, { A_HP1, 0 }, { A_LVRS, 0 } } }, \
    { "3x3 720p: diag R59 0 (bez casovaci diagnostiky v haku)", { { A_R59, 0 } } }, \
    T2_HCE("59.94", 6), T2_RS2("59.94"), T2_V7R1("59.94"), T2_HFRM("59.94", 804), \
    { "3x3 720p 59.94: 14 b REC 20 s + kontrola + LV po REC 8 s", { { A_BITS, 0 }, { A_RECFULL, 20 }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }, \
    T2_HCX("59.94"), \
    T2_HCE("48", 4), T2_RS2("48"), T2_V7R1("48"), T2_HFRM("48", 1050), T2_HCX("48"), \
    T2_HCE("50", 5), T2_HCLT("50"), T2_HCLT("50"), T2_V7R1("50"), T2_HFRM("50", 960), T2_V7PL("50", 960), T2_V7PL("50", 960), T2_HCX("50"), \
    T2_HCE("45", 3), T2_HCL("45"), T2_HCL("45"), T2_V7R1("45"), T2_HFRM("45", 1080), T2_V7PL("45", 1080), T2_V7GL("3x3 720p 45"), \
    T2_HCP4, T2_HCP4, \
    T2_HCP("59.94", 6), T2_V7R1("59.94"), T2_PSBLK, \
    T2_HCP("48", 4), T2_V7R1("48"), T2_V7PL("48", 1050), T2_V7HL("3x3 720p 48"), T2_V7GL("3x3 720p 48"), T2_HCX("48")   /* FX871: 48 / 59.94 v 720p nikdy nehrany ⇒ az na konci (FX838: zamrz 59.94 by zmaril zbytek) */
/* T2F S4 (24.11.2026, audit B G5): DUAL ISO — dual_iso.mo se vydava, T2 ho netestoval (posledni FX195 16.10.).
 * Crop mood > Dual ISO „Clean preview“ (crop_qm_diso 1 = jako menu: jedno ISO v LV, dual od PREPARING mlv_lite, line fix) v 1x3 5.7K 2.46 a 3x3 1080p 3:2 39:
 * rezim + LV 8 s, REC 3 s + kontrola ze souboru + LV po REC 8 s, prehrani; pak Dual ISO OFF + readback a navrat rezimu usera (A_MODE 0 = volby Crop mood usera zpet + LV v nich).
 * T2D1 (24.11., T2 All FX728 [M] krok 88): samotne A_CMS -1 nechalo LV ve 3x3 39 pri volbach usera 1x3 (fire_on 1, 6804 528011b) ⇒ cekani na pripraveny
 * prehravac („1x3 preset not active“) pred KAZDOU akci dalsiho kroku ⇒ 109 kroku CHYBA za sebou, jejich A_MODE se nespustilo; LV musi souhlasit s volbami uz na konci bloku.
 * Bez dual_iso.mo = blok VYNECHANO (A_BLK). Volbu usera vraci diso_restore (konec i preruseni). Zaklad 14 b (Dual ISO nejlepe 14 b). */
#define T2_DISO \
    { "1x3 5.7K 2.46: Dual ISO Clean preview + rezim + LV 8 s", { { A_BLK, BLK_DISO | 1 }, { A_DISO, 1 }, { A_MODE, 1 }, { A_LVMEAS, 8 } } }, \
    { "1x3 5.7K 2.46: Dual ISO REC 3 s + kontrola + LV po REC 8 s", { { A_DRISO, 1 }, { A_RECFULL, 3 }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }, \
    { "1x3 5.7K 2.46: Dual ISO prehrani noveho klipu + LV 8 s", { { A_PLAYNEW, 0 }, { A_LVMEAS, 8 } } }, \
    { "3x3 1080p 3:2 39: Dual ISO rezim (Crop mood jako menu) + LV 8 s", { { A_CMS, CMS(2, 0) }, { A_CMO, CMO(1, 1) }, { A_MODE, W_CFG }, { A_LVMEAS, 8 } } }, \
    { "3x3 1080p 3:2 39: Dual ISO REC 3 s + kontrola + LV po REC 8 s", { { A_DRISO, 1 }, { A_RECFULL, 3 }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }, \
    { "3x3 1080p 3:2 39: Dual ISO prehrani noveho klipu + LV 8 s", { { A_PLAYNEW, 0 }, { A_LVMEAS, 8 } } }, \
    { "Dual ISO OFF + readback, volby Crop mood usera zpet", { { A_DRISO, 0 }, { A_DISO, 0 }, { A_MODE, 0 }, { A_BLK, BLK_DISO } } }   /* T2D1: A_MODE 0 misto A_CMS -1 */
static const tstep_t t2_steps[] = {   /* T2 STABLE: vsechny rezimy Crop mood; plne: klid / REC / po REC / menu / prehravac / REC po prehrani */
    { "Smaller files ON + ISO 8000 (vychozi produktu / podminka brany; volby usera se vrati na konci)", { { A_HUF, 1 }, { A_HUF, 0x300 | 123 } } },   /* ISO1: 0x300 | 123 = HUF_ISO(123); makro je definovane az za touto tabulkou */   /* HUF (05.12.): brana testuje vychozi stav produktu (raw.smaller_files 1), i kdyz ma karta ulozeno OFF */
    T2_ALL13,
    T2_MODE("3x3 1080p", 2, 8),
    T2_ALL11,
    T2_DISO,   /* T2F S4: Dual ISO Clean preview (1x3 5.7K + 3x3 39) */
    T2_PMX,    /* PMX1: matice nahledu */
    T2_MX2,    /* MX2: vsechny rezimy × bity (nahrazuje T2_BITS — ta zustava jako cast „jen bity“; posledni: ASSERT 12 b muze beh ukoncit) */
    T2_BACK,
};
/* T2v15 (24.10.): CAST T2 = tataz kriteria a T2SUM, jen vybrane kroky; STABLE brana = jen „All“.
 * 1x3 → 3x3: krok 11 (zasek LCD po vypnuti patche, FX330–FX339 6/9) ABAB — holy prechod / prechod po REC + prehravaci jako v T2 (kroky 6–11 bez menu). */
#define T2_SW_PLAIN \
    { "1x3 4.1K 16:9: rezim + LV 8 s",                              { { A_MODE, 3 }, { A_LVMEAS, 8 } } }, \
    { "3x3 1080p (po 4.1K): rezim + LV 12 s",                       { { A_MODE, 2 }, { A_LVMEAS, 12 } } }
#define T2_SW_HIST \
    { "1x3 4.1K 16:9: rezim + LV 8 s",                              { { A_MODE, 3 }, { A_LVMEAS, 8 } } }, \
    { "1x3 4.1K 16:9: REC 8 s + kontrola",                          { { A_REC, 8 }, { A_CHECK, 0 } } }, \
    { "1x3 4.1K 16:9: prehrani noveho klipu + LV 8 s",              { { A_PLAYNEW, 0 }, { A_LVMEAS, 8 } } }, \
    { "1x3 4.1K 16:9: REC po prehrani + kontrola",                  { { A_MODE, 3 }, { A_REC, 8 }, { A_CHECK, 0 } } }, \
    { "3x3 1080p (po 4.1K REC+prehr.): rezim + LV 12 s",            { { A_MODE, 2 }, { A_LVMEAS, 12 } } }
static const tstep_t t2p_13[] = { T2_ALL13, T2_BACK };
static const tstep_t t2p_11[] = { T2_ALL11, T2_BACK };
static const tstep_t t2p_bits[] = { T2_BITS, T2_BACK };
static const tstep_t t2p_half[] = { T2_BACK };   /* 26.12.2026: volba Preview Half zrusena; puvodni kroky: git show rc4b:modules/lvtest/lvtest.c */
static const tstep_t t2p_rchk[] = { T2_ALL13, T2_BITS, T2_BACK };   /* T2v19c (07.11.): 1x3 + bity v 1 behu = 1 T2SUM (kazdy beh soubor prepise) */
/* RR1 (11.11.2026, FX591; driv FX469 „1x3 tune“ s pakou crop_lazy2, ta v crop_rec od RC5 neni): REC HNED PO REC.
 * Par = REC + REC HNED (A_RECNOW: <= 100 ms po odkryti, bez IDLE_MS a bez cteni karty) + kontrola nejnovejsiho klipu ze souboru a existence
 * predposledniho (A_CHECK 2); LV 8 s po bloku; RRS1 radek za kazdou epizodu (casy clenu REC_READY). FX594: paka zamku pryc (REC_READY = konstanta
 * v lvfix, FX591 [M] ABAB 36/36) ⇒ regresni test zamku: 4 pary na rezim + 2 dlouhe v 1x3, vse REC_READY. */
#define T2_RRP(NM, R) { NM ": REC " #R " s + REC HNED 3 s + kontrola", { { A_REC, R }, { A_RECNOW, 3 }, { A_CHECK, 2 } } }
#define T2_RRM(NM, W, PA, PC) \
    { NM ": rezim + LV 8 s", { { A_MODE, W }, { A_LVMEAS, 8 }, { PA, PC } } }, \
    T2_RRP(NM, 3), T2_RRP(NM, 3), T2_RRP(NM, 3), T2_RRP(NM, 3), \
    { NM ": LV po REC 8 s", { { A_LVMEAS, 8 } } }
static const tstep_t t2p_rrn[] = { T2_BACK };   /* PARK13 (22.12.2026): tabulka odlozena (blok modulu u meze ERR70 kvuli casti 52; zamek REC_READY konstanta od FX594, neni v brane); puvodni kroky: git show rc2f:modules/lvtest/lvtest.c */   /* 1x3 krok 1: Preview Full pro 1x1 (T2v19b) */
/* K2: cast „1x3 K2 A/B“ odstranena 08.11. — K2 je v crop_rec konstanta [M FX549 ABAB: ADTG 51–55 vs 115–123 us/sn, canon 2116–2123 vs 2390–2473 us,
 * CE 0/4 vs 1/4 klipu]; cisla v logu behu FX549. Blok 1x3 zustava jako cast „jen 1x3“ (t2p_13). */
/* Cast „3x3 Frame rate“ — 3x3 23.976 → 25 → 39 (id cm_frt 0 2 1; 39 = K2a 38,977), u kazdeho radek + rezim + LV 20 s, REC 10 s + kontrola ze souboru + LV po REC,
 * prehrani + LV. Pred kazdym rychlejsim radkem brana: CHYBA v predchozim kroku ⇒ STOP. 45–59.94 (Canon 720p presety) = cast „3x3 720p HFR“. */
#define T2_HFR(NM, ID) \
    { "3x3 " NM ": brana + radek + rezim + LV 20 s", { { A_GATE, 0 }, { A_FR, ID }, { A_MODE, 2 }, { A_LVMEAS, 20 } } }, \
    { "3x3 " NM ": REC 10 s + kontrola + LV po REC 8 s", { { A_REC, 10 }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }, \
    { "3x3 " NM ": prehrani noveho klipu + LV 8 s", { { A_PLAYNEW, 0 }, { A_LVMEAS, 8 } } }
static const tstep_t t2p_hfr[] = { T2_HFR("23.976", 0), T2_HFR("25", 2), T2_HFR("39", 1), T2_BACK };
static const tstep_t t2p_sw[] = { T2_BACK };   /* PARK16 (25.12.2026): tabulka odlozena (blok modulu u meze ERR70 kvuli konci prehravace ve FOTO; prepinani 1x3 -> 3x3 je v All a Prechody); puvodni kroky: git show rc3i:modules/lvtest/lvtest.c */
/* RC3 / ABAB rozptylu (31.10.): 1 promenna = „kamera uz v tomto sezeni prehravala klip (lvplay)“. Mod pevne 1x1 3.3K 16:9 (tam padaly
 * kroky 18/21/78–82). A = klid: LV 2× 28 s bez prehravace (ms_len strop 28 s) (TODO „stav po prehravaci“: ~40 s pomalejsi LV/START +0,3 ms), pak rezim + REC 3 s + kontrola;
 * B = prehrani noveho klipu + LV 8 s, pak rezim + REC 3 s + kontrola. Blok A ZACINA 60 s LV po B, aby dobehl stav po prehravaci. Poradi A B A B A B A B A B (5 dvojic). */
/* krok smi mit nejvyse 4 akce (act[4]) — A i B proto po 2 krocich (RC3 oprava: puvodni 5 akci tise zahodilo A_CHECK) */
#define T2_VAR_A { "1x1 3.3K 16:9: A klid LV 2x28 s", { { A_LVMEAS, 28 }, { A_LVMEAS, 28 } } }, \
    { "1x1 3.3K 16:9: A rezim + REC 3 s + kontrola", { { A_MODE, W11(0) }, { A_REC, 3 }, { A_CHECK, 0 } } }
#define T2_VAR_B { "1x1 3.3K 16:9: B prehrani noveho klipu + LV 8 s", { { A_PLAYNEW, 0 }, { A_LVMEAS, 8 } } }, \
    { "1x1 3.3K 16:9: B rezim + REC 3 s + kontrola", { { A_MODE, W11(0) }, { A_REC, 3 }, { A_CHECK, 0 } } }
static const tstep_t t2p_var[] = { T2_BACK };   /* PARK13 (22.12.2026): tabulka odlozena (blok modulu u meze ERR70 kvuli casti 52; rozptyl ABAB prehravace uzavren, neni v brane); puvodni kroky: git show rc2f:modules/lvtest/lvtest.c */
/* T2v23 (FX559): zatez konce LV — 2 z 3 ERR70 hAbortSem byly v kroku „1x1 2.8K … REC 3 s“
 * (Add ExMem1 po PauseLiveView mlv_lite); kazdy krok = prepnuti presetu + REC 3 s (1 Add [M FX559]; 1x1→1x1 LV nekonci) + kontrola + LV 8 s. Strida 2.8K 16:9 / 2.8K 2.35, 24 kroku ~9 min.
 * Vysledek opravy DG1 je v BOOTFIX (radky PL37: „cizi nechano“, „Add s cizim“), T2SUM jen hlida, ze nic nespadne. */
#define T2_DG(NM, P) { "1x1 " NM ": rezim + REC 3 s + kontrola + LV 8 s", { { A_MODE, W11(P) }, { A_REC, 3 }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }   /* T2v24: 8 s (6 s = jen 2 s hodnoceno [M FX559]) */
#define T2_DG2 T2_DG("2.8K 16:9", 8), T2_DG("2.8K 2.35", 10)
static const tstep_t t2p_dg[] = { T2_BACK };   /* PARK16 (25.12.2026): tabulka odlozena (blok modulu u meze ERR70 kvuli konci prehravace ve FOTO; DMA straz ch6 uzavrena 08.11.); puvodni kroky: git show rc3i:modules/lvtest/lvtest.c */
/* REC po prehravaci (T-PB6 09.11. → FX580 regrese bez paky): 1. REC hned po sezeni
 * prehravace musi byt PLNY (driv PRAZDNY = vsechny VIDF stejne = F_SAMESZ — orez C0F085B0 vraceny lvfixem po dekodu; od FX576 konec sezeni bez Pause/Resume).
 * Rodina: rezim + LV, REC (zdroj klipu) + kontrola, pak prehrani nejnovejsiho + HNED REC 5 s + kontrola ze souboru. Preview Full pro 1x1 nastavi krok 1x3
 * (T2v19b: nikdy v bezicim 1x1). Kazde sezeni zacina cistym stavem (krok „REC 4 s“ konci Pause/Resume v mlv_lite). */
#define T2_RAP(NM, W, PA, PC) \
    { NM ": rezim + LV 8 s", { { A_MODE, W }, { A_LVMEAS, 8 }, { PA, PC } } }, \
    { NM ": REC 4 s + kontrola", { { A_REC, 4 }, { A_CHECK, 0 } } }, \
    { NM ": prehrani + hned REC 5 s + kontrola", { { A_PLAYNEW, 0 }, { A_REC, 5 }, { A_CHECK, 0 } } }
#define T2_RAPSET T2_RAP("1x3 5.7K 2.46", 1, A_PREV, 3), T2_RAP("3x3 1080p", 2, A_END, 0), T2_RAP("1x1 3.3K 16:9", W11(0), A_END, 0)   /* PA/PC = posledni akce kroku 1 (A_END = zadna) */
static const tstep_t t2p_rap[] = { T2_BACK };   /* PARK16 (25.12.2026): tabulka odlozena (blok modulu u meze ERR70 kvuli konci prehravace ve FOTO; FX580 uzavreno, REC po prehravani je v All); puvodni kroky: git show rc3i:modules/lvtest/lvtest.c */
/* XT1 (12.11.2026): „Release extras“ = rucni kroky README FX605 A–G / FX607 2–8. A_RECFULL c = strop s: REC do samovolneho
 * zastaveni; samo s buffer_full = OK (fakt), samo BEZ buffer_full = CHYBA (F_REC ⇒ ochrana karty). Radky „REC+ pred / vysledek“: t od bootu, klip od zapnuti
 * (mlv_lite mlvl_bst[2]), volno CF / SD, karta logu, zapis CF / SD MiB/s (mlvl_wr), fronta BUF1 pri konci, rezim / bity / Preview / vystup.
 * 1) 1. REC od zapnuti — 3.3K 16:9 Preview Full (K5 LCD / K9 HDMI) do samovolneho zastaveni 2× (strop 60 s);
 *    MUSI byt prvni REC behu (proto je blok prvni a All tuto cast spousti PRED branou). 2) FS7: 3.3K 16:9 Full half (K9) 2× 20 s — Preview 5 jen kdyz ho
 *    crop_mood_prevset umi (readback crop_mood_prev); na HDMI je Full = K9 ⇒ beh s Full; 3K 16:9 Full 2× 20 s; 3.5K 2.35 20 s, 3.5K 2.20 a 2.39 15 s.
 * 3) X0 Centre (UHD 2.50, 4K 2.71, 3K 1.60) 14 b a 12 b: >= 30 s klidneho LV (X0 VERDIKT lvfix potrebuje 28 s), REC 10 s (4K 14 b strop 30 s — buffer_full
 *    6–17 s je predikce FX605 E); pruhy LCD (Preview sweep „str“) v LV pred REC a v pulce klipu + lvfix_hflat_sub za klip. crop_mood_play (fx607) 1x1 preset
 *    bez sady nahledu (x5w 0) odmitne ⇒ dotaz crop_mood_play(W11 | 0x800) = −1 ⇒ VYNECHANO „chybi API produkce“ (verdikt neovlivni), dokud crop_rec neumi.
 * 4) 1x3 5.7K 2.46 2× 60 s (nebo do samovolneho zastaveni). Rucne zustava: 3.5K 2.20 Preview Centre a Full-res (5.8K 3:2 Frame rate 6 / 5, 1x3 5.7K 1.53) —
 *    crop_rec nema T2 API (Preview 3.5K, open gate); prepnuti HDMI / LCD; vypnuti / zapnuti; MLV App; PROD cista karta. */
#define HUF_SLOT(k) (0x100 | (k))   /* HUF: A_HUF snimek klipu do slotu k (0..HUF_NS-1) */
#define HUF_SUM 0x200
#define HUF_ISO_RND (0x300 | 0xFF)   /* RP1: ISO podle kola (rp_iso: 1. 12800, 2. 8000, 3. 3200) */
#define HUF_ISO_AUTO (0x300 | 0xFE)   /* SL1: Auto ISO (raw 0) pro dalsi klip; ISO usera se vrati jako u HUF_ISO */
#define SL1_STAT 0x500   /* SL1: A_HUF radek „SL1“ (mlv_lite mlvl_slr: max_frame_size, rezerva14, prestavby) */
#define HUF_ISO(r) (0x300 | (r))   /* HUF: raw ISO pro dalsi klip (lens_set_rawiso; 88 ISO 400, 112 3200, 120 6400, 128 12800, 136 25600), 0 = ISO usera zpet */
#define HUF_SHUT(d) (0x400 | ((d) & 0xFF))   /* HUF (FX901): cas o d raw jednotek kratsi (8 = 1 EV; lens_set_rawshutter), 0 = cas usera zpet; FM2: d < 0 = delsi cas (svetlejsi), int8 */
#define HUF_NA 2    /* HUF: ramena na konfiguraci A OFF, B ON (srovnavaci ramena nase pevna / Crop Mor3 FX903–FX904 v archivu: archiv-pred-uklid-fx904) */
#define HUF_NS 20
#define RF_STR 0x10000   /* XT1: A_RECFULL c | RF_STR = metrika pruhu LCD pred REC a za REC (X0) */
#define T2_FIRST \
    { "1x1 3.3K 16:9: rezim + LV 8 s + 1. REC od zapnuti do samovolneho zastaveni (max 60 s) + kontrola", { { A_MODE, W11(0) }, { A_LVMEAS, 8 }, { A_RECFULL, 60 }, { A_CHECK, 0 } } }, \
    { "1x1 3.3K 16:9: LV 20 s + 2. REC do samovolneho zastaveni (max 60 s) + kontrola + LV po REC 8 s", { { A_LVMEAS, 20 }, { A_RECFULL, 60 }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }
#define T2_XREC(NM, P, R) \
    { "1x1 " NM ": FS7 rezim + LV 8 s", { { A_MODE, W11(P) }, { A_LVMEAS, 8 } } }, \
    { "1x1 " NM ": FS7 REC " #R " s + kontrola + LV po REC 8 s", { { A_RECFULL, R }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }
#define T2_FS7 \
    { "1x1 3K 16:9: FS7 1x3 + Preview Full + rezim + LV 8 s", { { A_MODE, 1 }, { A_PREV, 3 }, { A_MODE, W11(5) }, { A_LVMEAS, 8 } } }, \
    { "1x1 3K 16:9: FS7 REC 20 s + kontrola", { { A_RECFULL, 20 }, { A_CHECK, 0 } } }, \
    { "1x1 3K 16:9: FS7 REC 20 s + kontrola + LV po REC 8 s", { { A_RECFULL, 20 }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }, \
    T2_XREC("3.5K 2.35", 4, 20), T2_XREC("3.5K 2.20", 19, 15), T2_XREC("3.5K 2.39", 3, 15)
#define T2_X0(NM, P, R14) \
    { "1x1 " NM ": X0 14 b + rezim + klidne LV 28 s", { { A_BITS, 0 }, { A_MODE, W11(P) }, { A_LVMEAS, 28 } } }, \
    { "1x1 " NM ": X0 14 b REC " #R14 " s + kontrola + LV po REC 8 s", { { A_RECFULL, (R14) | RF_STR }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }, \
    { "1x1 " NM ": X0 12 b + klidne LV 28 s", { { A_BITS, 4 }, { A_LVMEAS, 28 } } }, \
    { "1x1 " NM ": X0 12 b REC 10 s + kontrola + LV po REC 8 s", { { A_RECFULL, 10 | RF_STR }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }
#define T2_X13 \
    { "1x3 5.7K 2.46: 14 b + rezim + Preview Full + LV 8 s", { { A_BITS, 0 }, { A_MODE, 1 }, { A_PREV, 3 }, { A_LVMEAS, 8 } } }, \
    { "1x3 5.7K 2.46: REC 60 s (nebo do samovolneho zastaveni) + kontrola", { { A_RECFULL, 60 }, { A_CHECK, 0 } } }, \
    { "1x3 5.7K 2.46: REC 60 s (nebo do samovolneho zastaveni) + kontrola + LV po REC 8 s", { { A_RECFULL, 60 }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }
/* T2F S5 (24.11.2026, audit B G3): HDMI MATICE — HDMI 13 dni bez behu. Jen s HDMI (hdmi_code >= 5, A_BLK), jinak VYNECHANO.
 * Pro HDMI preview = Native / Same as LCD / Fill width (menu Display > External monitor > HDMI preview: menu_set_value_from_script — jadro menu.c
 * entry_find_by_name hleda i v podmenu, podmenu „External monitor“ je vlastni struct menu se jmenem rodicovske polozky; polozka bez select ⇒ prime nastaveni
 * crop_rec cm_hdmi2, readback menu + crop_mood_hdmi2): 3x3 1080p 16:9 39 (prvni = zmena rezimu ⇒ restart LV ⇒ volba plati), 1x3 5.7K 2.46, 1x3 4.1K 16:9,
 * 1x1 4K 2.71 Centre (X0 Centre; X0 Full / Full half / Half na HDMI = cast „X0 na HDMI“, K-H1x), 1x1 3.3K 16:9 Full + Half (v 1x1 HDMI preview nic nedela [K] — overeni, ze nic nerozbije), kazde LV 8 s + REC 3 s
 * + kontrola (1x3 / 3x3 + LV po REC). lvtest meri LCD buffer — na HDMI loguje hdmi_code, os a obdelnik GD1 (radky BMP1), snimky 1920x1080 (T2v20); vizualne user.
 * Na konci HDMI preview usera zpet (hd_restore i pri preruseni) a volby Crop mood usera zpet. */
#define T2_HDV(V, VN) \
    { "3x3 1080p 16:9 39: HDMI " VN " rezim (Crop mood jako menu)", { { A_HDMI, V }, { A_CMS, CMS(2, 1) }, { A_CMO, CMO(1, 1) }, { A_MODE, W_CFG } } }, \
    { "3x3 1080p 16:9 39: HDMI " VN " LV 8 s + REC 3 s + kontrola + LV po REC 8 s", { { A_LVMEAS, 8 }, { A_RECFULL, 3 }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }, \
    { "1x3 5.7K 2.46: HDMI " VN " rezim (Crop mood jako menu) + LV 8 s", { { A_CMS, CMS(1, 0) }, { A_MODE, W_CFG }, { A_LVMEAS, 8 } } }, \
    { "1x3 5.7K 2.46: HDMI " VN " REC 3 s + kontrola + LV po REC 8 s", { { A_RECFULL, 3 }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }, \
    { "1x3 4.1K 16:9: HDMI " VN " rezim (Crop mood jako menu) + LV 8 s", { { A_CMS, CMS(1, 5) }, { A_MODE, W_CFG }, { A_LVMEAS, 8 } } }, \
    { "1x3 4.1K 16:9: HDMI " VN " REC 3 s + kontrola + LV po REC 8 s", { { A_RECFULL, 3 }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }, \
    { "1x1 4K 2.71: HDMI " VN " Preview Centre + rezim (Crop mood jako menu) + LV 8 s", { { A_PREV, 0x100 }, { A_CMS, CMS(3, 15) }, { A_MODE, W_CFG }, { A_LVMEAS, 8 } } }, \
    { "1x1 4K 2.71: HDMI " VN " Centre REC 3 s + kontrola", { { A_RECFULL, 3 }, { A_CHECK, 0 } } }, \
    { "1x1 3.3K 16:9: HDMI " VN " 1x3 + Preview Full + X0 Full + rezim", { { A_MODE, 1 }, { A_PREV, 3 }, { A_PREV, 0x103 }, { A_MODE, W11(0) } } }, \
    { "1x1 3.3K 16:9: HDMI " VN " Full LV 8 s + REC 3 s + kontrola", { { A_LVMEAS, 8 }, { A_RECFULL, 3 }, { A_CHECK, 0 } } }, \
    { "1x3 5.7K 2.46: HDMI " VN " rezim + Preview Full + LV 8 s", { { A_MODE, 1 }, { A_PREV, 3 }, { A_LVMEAS, 8 } } }
#define T2_HDMX \
    { "HDMI matice: zacatek (14 b, HDMI preview usera se ulozi)", { { A_BLK, BLK_HDMI | 1 }, { A_BITS, 0 } } }, \
    T2_HDV(0, "Native"), T2_HDV(1, "Same as LCD"), T2_HDV(2, "Fill width"), \
    { "HDMI matice: konec - HDMI preview usera zpet + readback, volby Crop mood usera zpet", { { A_HDMI, -1 }, { A_MODE, 0 }, { A_BLK, BLK_HDMI } } }   /* T2D1: A_MODE 0 (volby + LV usera), samotne A_CMS -1 = past kroku 88 T2 All FX728 */
static const tstep_t t2p_ext[] = { { "Podminka brany: ISO 8000 (ISO usera se vrati na konci)", { { A_HUF, HUF_ISO(123) } } }, T2_FIRST, T2_FS7, T2_X0("UHD 2.50", 16, 10), T2_X0("4K 2.71", 15, 30), T2_X0("3K 1.60", 17, 10), T2_X13, T2_HDMX, T2_BACK };   /* T2F S5: + HDMI matice */
/* X0F1 (14.11.): Full nahled X0 — UHD 2.50 (sada 1905) a 3K 1.60 (1545): Preview Full rodiny CENTER_Z, pak kroky T2_X0 (klidne LV 28 s = X0 sonda + a1, REC 14 b / 12 b bez nahledu
 * = kryt 4, LV po REC), na konci Preview Centre + navrat (Preview usera vraci crop_t2_restore). ~6 min. */
#define T2_X0L(NM) { "1x1 " NM ": X0 12 b REC 30 s (nahled za REC) + kontrola + LV po REC 8 s", { { A_RECFULL, 30 | RF_STR }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }   /* X0F2 */
#define T2_4KF \
    { "1x1 4K 2.71: X0 Full 14 b + rezim + klidne LV 28 s", { { A_BITS, 0 }, { A_MODE, W11(15) }, { A_LVMEAS, 28 } } }, \
    { "1x1 4K 2.71: X0 Full 14 b REC 10 s + kontrola + LV po REC 8 s", { { A_RECFULL, 10 | RF_STR }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }, \
    { "1x1 4K 2.71: X0 Full 12 b + klidne LV 28 s", { { A_BITS, 4 }, { A_LVMEAS, 28 } } }, T2_X0L("4K 2.71")   /* FX633: 4K Full (sada 2031) — spolecne casti X0 Full a 4K 2.71 */
static const tstep_t t2p_x0f[] = { { "1x1 X0 Full: Preview Full (CENTER_Z)", { { A_PREV, 0x103 } } }, T2_X0("UHD 2.50", 16, 10), T2_X0L("UHD 2.50"), T2_X0("3K 1.60", 17, 10), T2_X0L("3K 1.60"),
    T2_4KF,   /* X0F5: 4K Full; FX633: sada 2031 „Full ¾“ (k4c/ROWS_4KC.md) */
    { "1x1 X0 Full: Preview Centre (CENTER_Z)", { { A_PREV, 0x100 } } }, { "1x1 UHD 2.50: X0 Preview Centre + rezim + LV 10 s", { { A_MODE, W11(16) }, { A_LVMEAS, 10 } } }, T2_BACK };
/* FX633 (14.11., at netestuje 25 min): cast „4K 2.71“ — jen 4K: Full (sada 2031 „Full ¾“, K-C) 14 b LV + REC 10 s, 12 b LV + REC 30 s ×2, Full half (2029) 12 b REC 30 s,
 * Half (2027) 12 b REC 30 s, Centre LV; ~10 min, ~25 GB. Ocekavane sady hodnoti kontrola rezimu (X0 Full: sada, F_MODE). Preview usera vraci crop_t2_restore. */
static const tstep_t t2p_x4k[] = { T2_BACK };   /* PARK12 (22.12.2026): tabulka odlozena (blok modulu u meze ERR70 kvuli SL1 / LR14; samostatna kopie 4K 2.71 FX633, kroky X0 jsou v All t2p_ext); puvodni kroky: git show lr13:modules/lvtest/lvtest.c */
#define T2P_EXT 12   /* index v T2P = jmeno logu T2P12.TXT (i jako 1. faze „All“) */
/* HZ1 (FX609, 12.11.2026): „Half ping-pong“ — zamrzly LCD po Half→Half (FX550 2.8K 2.35, FX608 3K 16:9 [M]: 2 z 52 vstupu, OBA po kroku „Half REC 4 s + kontrola
 * + LV po REC 8 s“ v predchozim presetu) ⇒ cyklus kopiruje branu presne: prepnuti 3.3K 2.39 (6804 6f201c3) ↔ 3K 16:9 (73801c3), po kazdem REC 4 s + kontrola
 * + LV 8 s. 24 cyklu = 48 prepnuti po REC (~20 min, ~20 GB); Rounds nechat 1. V kazdem okne LV radky HZ1 (sonda lvfix_hz, jen s debug kitem); log po ~90 kB
 * do dalsiho dilu (T2P13.TXT, T2P13_2.TXT, …). Pri 4 % na prepnuti P(>= 1 zamrz) 0,86, P(>= 2) 0,58. */
#define T2P_HZ 13
#define T2_HZC \
    { "1x1 3K 16:9: Half rezim (po REC) + LV 8 s",               { { A_MODE, W11(5) }, { A_LVMEAS, 8 } } }, \
    { "1x1 3K 16:9: Half REC 4 s + kontrola + LV po REC 8 s",     { { A_REC, 4 }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }, \
    { "1x1 3.3K 2.39: Half rezim (po REC) + LV 8 s",             { { A_MODE, W11(1) }, { A_LVMEAS, 8 } } }, \
    { "1x1 3.3K 2.39: Half REC 4 s + kontrola + LV po REC 8 s",   { { A_REC, 4 }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }
#define T2_HZC4 T2_HZC, T2_HZC, T2_HZC, T2_HZC
static const tstep_t t2p_hz[] = { T2_BACK };   /* PARK1 (16.12.2026): tabulka odlozena (blok modulu u meze ERR70); puvodni kroky: git show fx1054:modules/lvtest/lvtest.c */
/* HZ2 (FX612, 13.11.2026): „Half switch fast“ — jen prepinani Half ↔ Half cestou T2 /
 * prehravace (zoom bounce), verdikt ze sondy (stav startu Evf ctx+0x30 + MEMNAVI alloc) do ~3 s po prepnuti misto okna LV 8 s + REC 4 s + kontrola klipu.
 * Cyklus 8 kroku: REC 2 s (restart LV), 3 prepnuti, REC 2 s, 3 prepnuti ⇒ tridy „po REC“ (2) a „po prepnuti“ (4); 18 cyklu = 108 prepnuti ~24 min, ~6 GB.
 * Pri zamrzu: pasivni snimek (GC, LastRamClear, udalosti) a dalsi prepnuti az po REC (restart LV). UK15: paky hz2_unstick / hz2_pace / hz2_wf pryc (koren FACE1 [M FX621]). */
#define T2P_HZ2 14
#define T2_HZ2R { "REC 2 s (restart LV pred prepnutim)", { { A_REC, 2 } } }
#define T2_HZ2A(TAG) { "1x1 3K 16:9: Half prepnuti " TAG " + hlidani startu",   { { A_MODE, W11(5) }, { A_HZW, 3 } } }
#define T2_HZ2B(TAG) { "1x1 3.3K 2.39: Half prepnuti " TAG " + hlidani startu", { { A_MODE, W11(1) }, { A_HZW, 3 } } }
/* HZ3 (FX612 [M]: zamrz 1/47 po REC, 0/92 po prepnuti; historie po REC 6/298 = 2,0 %): vsechna prepnuti PO REC ⇒ 72 prepnuti, vic zamrzu za minutu nez smes 1:2 */
#define T2_HZ2C T2_HZ2R, T2_HZ2A("(po REC)"), T2_HZ2R, T2_HZ2B("(po REC)")
#define T2_HZ2C6 T2_HZ2C, T2_HZ2C, T2_HZ2C, T2_HZ2C, T2_HZ2C, T2_HZ2C, T2_HZ2C, T2_HZ2C, T2_HZ2C, T2_HZ2C, T2_HZ2C, T2_HZ2C
static const tstep_t t2p_hz2[] = { T2_BACK };   /* PARK2 (16.12.2026): tabulka odlozena (blok modulu u meze ERR70); puvodni kroky: git show fx1056:modules/lvtest/lvtest.c */
#define T2P_IS_HZ(P) ((P) == T2P_HZ || (P) == T2P_HZ2)   /* casti se sondou HZ1 v kazdem kroku + deleny log */
/* RB1 (15.11.): recon rozpoctu snimku — sady s nejmensi rezervou za REC s nahledem:
 * 4K Full 3/4 2031 (14 b 10 s, 12 b 30 s), 4K Full half 2029, 3K 1.60 Full 1545, na konci 2031 znovu (drift sezeni +0,1–0,25 ms/klip [M C §Pro ostatni]). T2P17.TXT. */
static const tstep_t t2p_rb1[] = { T2_BACK };   /* PARK8 (22.12.2026): tabulka odlozena (blok modulu u meze ERR70 kvuli CR1; recon RB1 15.11. uzavren); puvodni kroky: git show lr11:modules/lvtest/lvtest.c */
/* K-D1 (15.11.): ABAB paky kd1_on 2 (lvfix strida po klipech: lichy klip od zapnuti = zap) — 4× 4K Full 3/4 2031 + 2× 3K 1.60 Full 1545, 12 b, nahled za REC. T2P18.TXT. */
static const tstep_t t2p_kd1[] = { T2_BACK };   /* PARK4 (18.12.2026): tabulka odlozena (blok modulu u meze ERR70: HDMI program casti 24 zpet + HB1); puvodni kroky: git show fx1092:modules/lvtest/lvtest.c */
static const tstep_t t2p_pmx[] = { T2_BACK };   /* PARK11 (22.12.2026): samostatna kopie odlozena (blok modulu u meze ERR70; kroky T2_PMX jsou v All); puvodni: { T2_PMX, T2_BACK } */
static const tstep_t t2p_mx2[] = { T2_BACK };   /* PARK2 (16.12.2026): tabulka odlozena (blok modulu u meze ERR70; kroky T2_MX2 jsou v All); puvodni: { T2_MX2, T2_BACK } (git show fx1056) */
static const tstep_t t2p_v720[] = { T2_V720, T2_PSM(25, 38), T2_PSM(34, 38),
    { "3x3 720p: Crop mood OFF (nativ Canon 720p, reference PL1) + LV 8 s", { { A_CMS, CMS(0, 0) }, { A_MODE, W_CFG }, { A_LVMEAS, 8 } } },   /* PL2 (02.12.): plynulost Canon 720p bez nasi cesty */
    { "nativ 720p: 14 b REC 5 s + kontrola + LV po REC 8 s", { { A_BITS, 0 }, { A_RECFULL, 5 }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } },   /* FX871: nativ 720p (3x5) klip pro PL720 */
    { "nativ 720p: PL720 prehrani noveho klipu v LV 720p + LV 8 s", { { A_PL7, PL7C(720) }, { A_PLAYNEW, 0 }, { A_PL7, 2 }, { A_LVMEAS, 8 } } },
    T2_V7GL("nativ 720p"),
    T2_BACK };   /* CMPEND1: + Crop mood v menu (k0 = 40, 59.94; p33 -> 1 a -> 0) */
/* HD7 (02.12.2026): cast 24 spustena s HDMI 1080 (hdmi_code >= 5 pri startu) = HDMI PROGRAM misto LCD (HP1 B na LCD chce HDMI odpojene).
 * FX1103 (19.12.2026, uklid HD7): HD7 je v lvfix vzdy zapnute (driv paka lvfix_hd7_on 2) ⇒ program jen v produktovem stavu; na radek (45, 50, 59.94, 48):
 * rezim + LV 8 s → stav (GEO1: nahled Canonu 16:9 v HFR = CHYBA) → REC 14 b → PL720 prehrani (ne 59.94: prehravac na HDMI = Canon prohlizec, PS7 jen LCD)
 * → ML menu + stav; na konci prepnuti presetu Crop mood bez restartu testu (handshake crop_rec HP1 + HD7). Po kazdem stavu: brana C0F04010, te2 (2,0),
 * okno histogramu, pasy, zivost EDMAC0. Ramena A0 (Canon) / A1 (jen pomer stran): git show fx1102:modules/lvtest/lvtest.c. */
#define T2_H7S(NM, T) { "720p " NM " HDMI " T ": stav", { { A_HD7, HD7_ST }, { A_HP1S, 0 } } }
#define T2_H7R(NM) { "720p " NM " HDMI: REC 14 b 5 s + LV 8 s", { { A_BITS, 0 }, { A_RECFULL, 5 }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }
#define T2_H7M(NM, ID) \
    { "720p " NM " HDMI: rezim + LV 8 s", { { A_CMS, CMS(4, (ID) - 3) }, { A_MODE, W_CFG }, { A_LVMEAS, 8 } } }, T2_H7S(NM, "rezim"), T2_H7R(NM)
#define T2_H7PL(NM) { "720p " NM " HDMI: PL720 prehrani + LV 8 s", { { A_PL7, 1 }, { A_PLAYNEW, 0 }, { A_PL7, 2 }, { A_LVMEAS, 8 } } }
#define T2_H7Z(NM) { "720p " NM " HDMI: ML menu + LV 8 s", { { A_MENU, 0 }, { A_LVMEAS, 8 }, { A_HD7, HD7_ST } } }
#define T2_H7P(NM, ID) { "720p " NM " HDMI B: preset + restart LV + LV 8 s", { { A_CMO, CMO(1, ID) }, { A_MODE, W_CFG }, { A_LVRS, 0 }, { A_LVMEAS, 8 } } }, T2_H7S(NM, "B po prepnuti")   /* jako SET v menu (bounce) + zavreni menu (Pause/Resume; HP1 + samotny bounce = x5 hybrid [M]) */
static const tstep_t t2p_v720h[] = {
    { "720p HDMI: brana Canon 1280x720 + HDMI 1080", { { A_V720, 0 }, { A_BLK, BLK_HDMI | 1 } } },
    T2_H7M("45", 3), T2_H7PL("45"), T2_V7GL("720p 45 HDMI"), T2_H7Z("45"),
    T2_H7M("50", 5), T2_H7PL("50"), T2_V7GL("720p 50 HDMI"), T2_H7Z("50"),
    T2_H7M("59.94", 6), T2_H7Z("59.94"),
    T2_H7M("48", 4), T2_H7PL("48"), T2_H7Z("48"),
    T2_H7P("45", 3), T2_H7P("59.94", 6), T2_H7P("50", 5), T2_H7S("50", "konec"),
    { "720p HDMI: konec bloku", { { A_BLK, BLK_HDMI } } }, T2_BACK };
/* HB1 (18.12.2026, FX1092): cast 47 „HDMI 720p hist fix“ = ABAB paky lvfix_hd7_hb [M FX1092: hak 4/4 bezi, jen tick 4/4 stoji] ⇒ paka je konstanta (FX1093). */
static const tstep_t t2p_hg[] = { T2_BACK };   /* PARK5 (18.12.2026): rozhodnuto; puvodni kroky: git show fx1092:modules/lvtest/lvtest.c */
/* 40p stres 8 b (FX691–FX693): cilena cast pro strazce ch4 K4 (lvfix) — jen 8 b, jedno rameno; cyklus =
 * 1x3 FIRE (obnova LV) → 3:2 40 → 2× REC + LV po REC → prehrani → 16:9 40 → 2× REC + LV po REC → prehrani; REC jen po OK kroku (A_IFOK). T2P25.TXT. */
#define T2_K40R(M) { M ": 8 b REC 3 s + kontrola + LV po REC 8 s", { { A_IFOK, 0 }, { A_RECFULL, 3 }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }
#define T2_K40 { "1x3 5.7K 2.46: obnova LV + 8 b + LV 8 s", { { A_ARM, 2 }, { A_BITS, 1 }, { A_MODE, 1 }, { A_LVMEAS, 8 } } }, \
    { "3x3 1080p 3:2 39: rezim + LV 8 s", { { A_CMS, CMS(2, 0) }, { A_CMO, CMO(1, 1) }, { A_MODE, W_CFG }, { A_LVMEAS, 8 } } }, \
    T2_K40R("3x3 1080p 3:2 39"), T2_K40R("3x3 1080p 3:2 39"), \
    { "3x3 1080p 3:2 39: prehrani 8 b klipu + LV 8 s", { { A_PLAYNEW, 0 }, { A_LVMEAS, 8 } } }, \
    { "3x3 1080p 16:9 39: rezim + LV 8 s", { { A_CMS, CMS(2, 1) }, { A_CMO, CMO(1, 1) }, { A_MODE, W_CFG }, { A_LVMEAS, 8 } } }, \
    T2_K40R("3x3 1080p 16:9 39"), T2_K40R("3x3 1080p 16:9 39"), \
    { "3x3 1080p 16:9 39: prehrani 8 b klipu + LV 8 s", { { A_PLAYNEW, 0 }, { A_LVMEAS, 8 } } }
static const tstep_t t2p_k40[] = { T2_BACK };   /* PARK1 (16.12.2026): tabulka odlozena (blok modulu u meze ERR70); puvodni kroky: git show fx1054:modules/lvtest/lvtest.c */
/* K4R (FX719): cast 27 „40p K4R provoke“ (provokace paka 9 lvfix_k4c_defer + A_WAITJAM) pryc v UK24 — K4R konstanta (FX720), provokace splnila ucel. */
/* HE1 (FX711, 20.11.2026): tataz cast jako FX709 „40p stres E40“ (bez paky) — lvfix E40 + F-E + LVF1
 * konstanty, lvdbg pasivni sonda HeadError HE1 (jen kit); 80 REC 40p ⇒ ~1 zamek faze ½ (1,3 %) + vsechny HE v LV 40p. Puvodni popis (FX709):
 * E40 (FX709, 20.11.2026): 40p stres E40 — E40 je konstanta lvfix (ch4 3x3 40p zbrojen v ISR), cast jen overuje:
 * struktura jako FX708 bez paky (vstup pres 1x3 = prechody 40p ↔ 1x3 pro sondu ZB1), blok = 1x3 + vstup do 40p + 5 REC 14/12/14/12/10 b, konec cyklu prehrani.
 * 4 cykly = 80 REC 40p (32× 14 b, 32× 12 b, 16× 10 b). T2P26.TXT. Detektor faze ½ (F_LATE) v kontrole klipu. */
#define T2_E4L(V) { "1x3 5.7K 2.46: obnova LV + LV 8 s", { { A_MODE, 1 }, { A_LVMEAS, 8 } } }
#define T2_E4R(M, NB, B) { M ": E40 " NB " REC 3 s + kontrola", { { A_IFOK, 0 }, { A_BITS, B }, { A_RECFULL, 3 }, { A_CHECK, 0 } } }
#define T2_E4B(M, P, V) T2_E4L(V), \
    { M ": rezim (Crop mood jako menu) + LV 8 s", { { A_CMS, CMS(2, P) }, { A_CMO, CMO(1, 1) }, { A_MODE, W_CFG }, { A_LVMEAS, 8 } } }, \
    T2_E4R(M, "14 b", 0), T2_E4R(M, "12 b", 4), T2_E4R(M, "14 b", 0), T2_E4R(M, "12 b", 4), T2_E4R(M, "10 b", 3)
#define T2_E4C T2_E4B("3x3 1080p 3:2 39", 0, 0), T2_E4B("3x3 1080p 3:2 39", 0, 1), T2_E4B("3x3 1080p 16:9 39", 1, 1), T2_E4B("3x3 1080p 16:9 39", 1, 0), \
    { "3x3 1080p 16:9 39: prehrani noveho klipu + LV 8 s", { { A_PLAYNEW, 0 }, { A_LVMEAS, 8 } } }
/* RA8 (09.12.2026): 5.7K 2.46 nahled z RAM. FX951 + FX952 [M]: zbrojeni ch4 pri x1 STOP + predfiltr haku = 0/693 vypadku (paky vychozi 1).
 * Blok 1 (ABAB paka lvfix_og2c): stred obrazu (RD cerna / obraz / cerna) — radek STRED = aktivni radky snimku M (dnes 0..145 z 240, stred ~47..193).
 * Blok 2 (ABAB paka lvfix_es246): REC 5 s s nahledem z RAM — za REC zbrojeni ch4 pri STOP do slotu mlv_lite + predfiltr i za REC;
 * A3 casova osa jen ze snimku za REC (A_A3 11), A3R / OG5 citace, kontrola klipu. Stred za REC vypnuty (1 promenna). Podminky:
 * 2.46 23.976 uz bezi a 1x3 LV fix OFF (jinak STOP); bez restartu LV, zadne A_MODE. ~5 min, 4 klipy po 5 s. */
/* RA9 (09.12.2026 vecer): FX953 [M] za REC relace nahledu konci po 10-15 snimcich (ochrana 7.4 fps og2_c4k platila i pro 2.46) => FX954 ochrana jen 5.8K;
 * paky og2c + es246 vychozi 1. Blok REC 8 s A / B / A / B = paka og5sk (A dnes: RD se spusti a na deadline zrusi; B: RD vubec, kdyz deadline < 14 ms),
 * stred 1 v obou. Mereni: T_c a start komprese (OG5H), rezervace (OG5X), zacatek klipu (kruh A3 = prvnich 64 snimku). */
/* RA10 (09.12.2026 vecer): FX954 [M] v ramenu A (RD pokus) komprese ceka na semaforu s timeoutem v ms, DryOS ho ale konci na hrane tiku 10 ms
 * => start komprese rovnomerne 5-13 ms po STOP, RD zrusen uprostred obrazu ve ~3/4 snimku (cekani max 10004 us, HP deadline uvolnil 25 z 207).
 * Blok REC 8 s A / B / A / B = paka og5to (A dnes: timeout na hrane tiku; B: timeout + 1 tik, rozhoduje HP deadline), og5sk 0 v obou.
 * Mereni: OG5T (timeouty pred deadline), OG5H ts (start komprese), LZ1 radek mrizky LCD bez zmeny za REC, kruh A3 (roztrzene zaznamy, pasivne). */
/* RA11 (09.12.2026 vecer): FX955 [M] roztrzene zachyty za REC (ch4 ztrati 1-51 radku zacatku proudu; licha ztrata = Bayer => ruzovy snimek)
 * prave kdyz Canon START prijde pozdeji nez ~2,83-2,9 ms po STOP; nase zpracovani STOP (vc. zbrojeni ES246) pridava 145-180 us.
 * Blok REC 8 s A / B / A / B = paka es246p (A dnes: zbrojeni pri STOP; B: zbrojeni uz v ISR dokonceni ch4 ~0,3 ms pred STOP), og5to 1 v obou.
 * Mereni: ES246P citace, A3R roztrzene, LZ1 magenta, LVR start_minus_stop / canon_us (tools/ra_torn_start.py). */
/* RA12 (09.12.2026 vecer): FX956 [M] zbrojeni v ISR nepomohlo (roztrzenych B 79 vs A 43). Za REC RD dobehne jen v ~10 % snimku (deadline
 * 12,7 ms ho zrusi v dolnim cernem pasu); po zrusenem RD (i bez RD) prijde dalsi Canon START o 150-500 us pozdeji (start SSLT ceka na
 * nedopsanou pyramidu) a pozdni START = ztrata zacatku dalsiho zachytu. Blok REC 8 s A / B / A / B = paka og5rz (A dnes: rezerva TTL konec
 * -> STOP 3,0 ms, deadline ~12,7 ms; B: 1,5 ms, deadline ~14,2 ms), es246p 0 v obou. Mereni: OG5 (RD dokonceno / zruseno, deadline),
 * OG5X (min rezerva TTL -> STOP, komprese pri STOP), A3H in, A3R roztrzene, LZ1 magenta, LVR START (tools/ra_rd_start.py). */
/* RA13 (09.12.2026 noc): [M FX954-FX957, 16 klipu] roztrzene zachyty = 1:1 preskoky AW7 (Blanking DeadLine: VD prisel, kdyz obsluha
 * evfReadOutDone jeste bezela); i bez RD (FX954 B). Snimky 1-4 klipu rychle (nas START hak ~1,65 ms), od 5. pomale (2,0-2,4 ms).
 * Pasivne: A3X = cas kazdeho Canon listu po x1 STOP + bity ctx pri START haku => kde v okne Canon ztraci ~0,4 ms. Kroky jako RA12. */
/* RA14 (10.12.2026): FX958 [M 20/20 klipu] presne 3 rychle snimky na zacatku REC, pak +0,5 ms; FX953 [M] ve stejnem klipu po konci relace
 * Canon cast okna 1,87-2,27 ms vs s relaci 2,2-2,8 => relace prodluzuje hlavne CANON cast (~0,5 ms), nase STOP zpracovani jen +130 us;
 * srovnani s FIRE FX907 je zkreslene (12 b, ~3 MiB/snimek, SD ~11 % zapisu vs 14 b 4,4 MiB, SD ~48 %). Blok REC 8 s R / N / R / N =
 * nahled z RAM (relace za REC) / nahled Canonu, vse ostatni stejne. Pasivne: osa A3X (20 polozek) + znacky nasich haku (a0 konec STOP,
 * a1 / a2 latch e2_hookA, a3 konec START haku) + zapis karet CF / SD pri STOP a pri START listu (w) => kde v okne relace pridava cas
 * a zda skok od 4. snimku klipu = 1. zapis karet. */
/* RA15 (10.12.2026): FX959 [M, R / N v jednom behu] x1 STOP -> 452FA8 stoji relaci jen +40 us (Canon tam ceka na HW a nase zpozdeni
 * spolkne), 452FA8 -> START list +440..560 us KAZDY snimek: nase telo latch + START haku ~160 us, zbytek Canon kod pomalejsi, zatimco
 * tika HP poll e11 a bezi RD (START list = start RD + 142 us, korelace 0,99); SHREK[W] (priznaky SSLT) bez vlivu. Blok REC 8 s
 * R / S / R / S = paka og5rs (R dnes: retez e11 HP poll 50 us od C0F42000=1; S: jeden casovac 40 us po START listu), vse ostatni stejne. */
/* RA16 (10.12.2026): FX960 [M] og5rs 1 (start RD po START listu): START list -100 us, preskoky AW7 72 -> 34 (-53 %), a3 -> START 342 -> 191 us.
 * Zbyva: nase tela latch / START haku ~128 us, a3 -> START 191 (nativ nezmeren), ocasy +170 us v kazdem 2. snimku pred latch v S.
 * Bloky S / F / N / S / F / N: S = og5rs 1, F = og5rs 1 + og2pfs 1 (jedina promenna vs S), N = nahled Canonu (nativni rozklad usek u
 * znackami a4 / a5). Pasivne: obsluha Canonu bezi pri nasem startu RD (w 16) a u listu 33c38 (w 32). */
/* RA17 (10.12.2026): FX961 [M] preskok AW7 jen kdyz obsluha Canonu jeste bezi u VD listu 33c38 (47/54, jinak 0/198), obsluha bezi pri nasem
 * startu RD ve 100 % snimku, preskoky vzdy se zapisem CF; og2pfs START -23 us bez vlivu na preskoky. V = og5rs + og5rv (start RD u 33c38),
 * jedina promenna vs S; og2pfs 0. Pasivne a6 / a7 (SSLT stop) rozdeli a0 -> 33e28 (S - N +157 us). */
/* RA18 (10.12.2026): FX962 [M] V (start RD u VD listu) preskoky AW7 47 vs S 108 (0,44, oba pary), START beze zmeny, obsluha bezi pri startu RD
 * 27 % (S 100 %); a6 -> a7 = nas hak SSLT stop 136 us v ustalenem REC (e6_rewind ch13/14 po RD zrusenem deadline), 14 us v 1. snimcich.
 * Zaklad og5rs + og5rv; V / W x3, W = + og6rw (rewind uz pri zruseni RD v uloze komprese), jedina promenna. */
/* RA19 (10.12.2026): FX963 [M] og6rw: nas hak SSLT stop 141 -> 21 us, START list -172 us, preskoky AW7 V 61 -> W 15 (0,25, 2 ze 3 paru).
 * Zaklad og5rs + og5rv + og6rw; W / P x3, P = + og2pfs (jedina promenna). Pasivne a8 / a9 / aa / ab / ac = rozpad cen nasich haku. */
/* RA20 (10.12.2026): FX964 [M] rozpad: SetEDmac(E18) v START haku 50 us, es246_arm 81 us, kopie A->B 10 us, zbytek latch 53 us;
 * og2pfs bez prinosu (START +2). Zaklad og5rs + og5rv + og6rw; W / Z x3, Z = + og7ed (SetEDmac RD az pri startu RD). */
/* RA21 (10.12.2026): FX965 [M] og7ed START -42 us, AW7 Z 4 vs W 10; es246_arm 81 us (Connect + SetEDmac ch4 = 11 zapisu registru + stin
 * a kod v ROM). Zaklad og5rs + og5rv + og6rw + og7ed; W / Q x3, Q = + og8c4 (RA22: kopie Connect + SetEDmac, zapis jen lisicich se). */
/* RA23 (10.12.2026): FX967 [M] og8c4 v2 nastaveni ch4 62 -> 14 us (prepis jen flags +4), START jen -15 => zaklad. Prebytek proti nahledu Canonu
 * je za latch (a4 -> a5 +110 us, a5 -> START +160 us). Pasivni A3G (vsechny zapisy Canonu latch -> START list) W / N x3. */
/* RA24 (10.12.2026): FX968 [M] A3G: kazdy zapis Canonu po C0F42000=1 stoji ve W o ~3 us vic nez v N (rovnomerne, Canon necekal).
 * W / G x3, G = + og9pf (engio hak za REC hned zpet mimo mapovane bloky a C0F42000). */
/* RA25 (10.12.2026): FX969 [M] og9pf START list -92 us, AW7 W 42 / G 5; zbyva latch hak (~26 zapisu MMIO ~56 us) + START hak.
 * G / L x3, L = + og10ls (latch hak zapisuje jen registry sady, ktere Canon prepsal nebo se zmenily). */
/* RA27 (10.12.2026): FX971 [M] A3W: zapis < 1 us, ale ~2,3 us na zapis latch sady a ~10 us na par radku START haku = studena cache.
 * G / R x3, R = + og11lr (latch sada z tabulky v tesne smycce, kazdy 16. snimek prepocet + porovnani). */
/* RA28 (10.12.2026): FX972 [M] og11lr: START list -105 us, AW7 R 0/0/0 vs G 0/6/4; mozaika LCD v LV mimo REC 4 / 12 oken (og11lr jen za REC).
 * R / V x3, V = + og11lv (latch z tabulky i v LV); A3X i v oknech LV (reset 0 + vypis). */
/* RA29 (10.12.2026): FX973 [M] og11lv: START v LV -2 us (Canon usporu latch haku pohltil); po zapnuti A3X/A3G v oknech LV (reset 0 + vypis)
 * pyramida v LV 1,2-4,7 / s v OBOU ramenech (FX972 bez toho 0) => [H] diagnostika / logy. G / D x3, D = a3off (A3X + A3G vypnuto). */
/* RA30 (10.12.2026): FX973 [M] v LV po REC ztraci ch4 radky (mene radku 6-35 z 300, pred 1. REC 0), ale s A3X + A3G v LV (cena ~135 us).
 * Recon: produktova sada (a3off 1 = jen zaznam snimku), A3SUM + in v kazdem okne LV: 2x pred REC, po kazdem ze 3 REC 2x; nakonec a3off 0. */
#define T2_RA_LW(NM) { NM ": LV 8 s (A3 vse)", { { A_A3, 0 }, { A_LVMEAS, 8 }, { A_A3, 1 } } }
#define T2_RA_RC(NM) { NM ": REC 8 s", { { A_A3, 11 }, { A_REC, 8 }, { A_A3, 1 } } }, { NM ": kontrola klipu", { { A_CHECK, 0 } } }
/* RA38 (11.12.2026): uklid 2.46 — sada okna STOP->START je v lvfix konstanta (F4b PACK32 v nasem START haku [M FX983]: ztrata 0,04 %),
 * lvtest uz zadne paky nenastavuje. Overuje produktovou sadu: rozjezd, L0 pred REC, 4 REC a po kazdem 2 okna LV, na konci nahled Canonu.
 * Kumulativni „OG14 SOUHRN … VERDIKT“ = ztrata zachytu v oknech LV (OG12S = Canon START list x ztrata). */
/* SV1 / SV2 (14.12.2026): sev ve spodni casti nahledu z RAM za REC = RD stred zrusen deadlinem uvnitr obrazu [M FX1021 ABAB: rezerva 3,0 ms
 * sev 252 / 437 snimku, 1,5 ms 0 / 442] => rezerva 1,5 ms je v lvfix konstanta (FX1022). OG5SV za kazdym REC; sev ve > 1 % snimku klipu = CHYBA (F2_SEV). */
static uint32_t sv_s[4], sv_pend = 0;   /* SV2: za beh [snimky RD stred, sev, max neprectenych radku, klipu] */
static const tstep_t t2p_ra[] = { T2_BACK };   /* PARK17 (25.12.2026): tabulka odlozena (blok modulu u meze ERR70 kvuli TS1; SV2 14.12. hotovo, 2.46 z RAM je v casti „Full RAM matrix“ i v All); puvodni kroky: git show rc3n:modules/lvtest/lvtest.c */
/* FR1 (11.12.2026): 1x3 Preview = 1. Full (z RAM, vychozi), 2. Full LL (zivy develop). Full z RAM na LCD s RAW video ON a 14b kontejnerem
 * (Data format nekomprimovany 12 / 10 => Full LL, HDMI / AV => Full LL); vsechny pomery (vyrez LCD, A_R13 kontroluje sadu a cteni 6804; RC5U i 2.39 / 2.35 / 4.1K). T2 A_MODE 1 = prepis prehravace = vzdy Full LL,
 * Full z RAM jen pres volby Crop mood (A_CMS / A_CMO + A_MODE W_CFG = SET v menu). Matice: start, okna LV se ztratou zachytu (A3 / OG14), REC 14 / 12 / 10 b
 * analog, prehravac tam a zpet, ML menu, Full <-> Full LL, Data format, ostatni pomery, Dual ISO. A_R13 = stav + 1. snimek z RAM do 4 s. PREDIKCE v README buildu. */
#define T2_FR_SET(NM, ROW, RAM, EXP) { NM ": volba + restart LV (SET v menu)", { { A_CMS, CMS(1, ROW) }, { A_CMO, CMO(5, RAM) }, { A_MODE, W_CFG }, { A_R13, EXP } } }
static const tstep_t t2p_rm[] = {
    { "podminky + 14-bit lossless + 14 b", { { A_R13, 2 }, { A_DFMT, 3 }, { A_BITS, 0 } } },
    T2_FR_SET("2.46 Full", 0, 1, 1),
    T2_RA_LW("2.46 Full L0"),
    T2_RA_RC("2.46 Full REC 14 b"), T2_RA_LW("2.46 Full po REC"),
    { "2.46 Full 12 b: REC 8 s", { { A_BITS, 4 }, { A_A3, 11 }, { A_REC, 8 }, { A_A3, 1 } } }, { "2.46 Full 12 b: kontrola + Full z RAM", { { A_CHECK, 0 }, { A_R13, 1 } } },
    { "2.46 Full 10 b: REC 8 s", { { A_BITS, 3 }, { A_A3, 11 }, { A_REC, 8 }, { A_A3, 1 } } }, { "2.46 Full 10 b: kontrola + Full z RAM", { { A_CHECK, 0 }, { A_R13, 1 } } },
    { "2.46 Full: prehravac tam a zpet + LV 8 s", { { A_BITS, 0 }, { A_PLAYNEW, 0 }, { A_R13, 1 }, { A_LVMEAS, 8 } } },
    { "2.46 Full: ML menu + LV 8 s", { { A_MENU, 0 }, { A_R13, 1 }, { A_LVMEAS, 8 } } },
    { "2.46 Full: zoom 10x a zpet 2x (overlay do 1. snimku z RAM) + Full z RAM + LV 8 s", { { A_ZM, 1 }, { A_ZM, 1 }, { A_R13, 1 }, { A_LVMEAS, 8 } } },   /* ZR1 */
    { "2.46 Full: prehrani + REC po prehrani 8 s + kontrola", { { A_PLAYNEW, 0 }, { A_R13, 1 }, { A_REC, 8 }, { A_CHECK, 0 } } },   /* U9: jako 1x3 only, ale z RAM */
    T2_RRP("2.46 Full", 3), T2_RRP("2.46 Full", 3),   /* U9: REC hned po REC (zamek REC_READY) z RAM */
    { "2.46 Full: po REC HNED Full z RAM + LV 8 s", { { A_R13, 1 }, { A_LVMEAS, 8 } } },
    { "2.46 Full: REC 60 s (nebo do samovolneho zastaveni) + kontrola + Full z RAM", { { A_RECFULL, 60 }, { A_CHECK, 0 }, { A_R13, 1 } } },   /* U9: dlouhy klip / spanning */
    { "2.46 Full: prehrani dlouheho klipu + Full z RAM + LV 8 s", { { A_PLAYNEW, 0 }, { A_R13, 1 }, { A_LVMEAS, 8 } } },
    T2_FR_SET("2.46 Full LL", 0, 0, 0), { "2.46 Full LL: LV 8 s + REC 8 s", { { A_LVMEAS, 8 }, { A_REC, 8 }, { A_CHECK, 0 } } },
    { "2.46 Full LL: zoom 10x a zpet (bez overlaye) + Full LL", { { A_ZM, 0 }, { A_R13, 0 } } },   /* ZR1 */
    T2_FR_SET("2.46 Full znovu", 0, 1, 1), T2_RA_LW("2.46 Full po Full LL"),
    { "Data format 12-bit (nekomprimovany) => Full LL", { { A_DFMT, 1 }, { A_MODE, W_CFG }, { A_R13, 0 }, { A_LVMEAS, 8 } } },
    { "Data format 14-bit lossless => Full z RAM", { { A_DFMT, 3 }, { A_MODE, W_CFG }, { A_R13, 1 }, { A_LVMEAS, 8 } } },
    T2_FR_SET("2.39 Full", 1, 1, 1), T2_RA_LW("2.39 Full L0"), T2_RA_RC("2.39 Full REC 14 b"), T2_RA_LW("2.39 Full po REC"),
    T2_FR_SET("2.39 Full LL (vlastni cteni)", 1, 0, 0), { "2.39 Full LL: LV 8 s + REC 8 s", { { A_LVMEAS, 8 }, { A_REC, 8 }, { A_CHECK, 0 } } },
    T2_FR_SET("2.35 Full (z 2.39 Full LL)", 2, 1, 1), T2_RA_LW("2.35 Full L0"), T2_RA_RC("2.35 Full REC 14 b"),
    { "2.35 Full: prehravac tam a zpet + LV 8 s", { { A_PLAYNEW, 0 }, { A_R13, 1 }, { A_LVMEAS, 8 } } },
    T2_FR_SET("4.1K Full", 5, 1, 1), T2_RA_LW("4.1K Full L0"), T2_RA_RC("4.1K Full REC 14 b"),
    { "4.1K Full: prehravac tam a zpet + LV 8 s", { { A_PLAYNEW, 0 }, { A_R13, 1 }, { A_LVMEAS, 8 } } },
    { "4.1K Full: ML menu + LV 8 s", { { A_MENU, 0 }, { A_R13, 1 }, { A_LVMEAS, 8 } } },
    { "4.1K Full: zoom 10x a zpet + Full z RAM + LV 8 s", { { A_ZM, 1 }, { A_R13, 1 }, { A_LVMEAS, 8 } } },
    T2_FR_SET("2.20 Full", 3, 1, 1), T2_RA_LW("2.20 Full L0"), T2_RA_RC("2.20 Full REC 14 b"), T2_RA_LW("2.20 Full po REC"),
    T2_FR_SET("2:1 Full", 4, 1, 1), T2_RA_LW("2:1 Full L0"), T2_RA_RC("2:1 Full REC 14 b"),
    T2_FR_SET("UHD Full", 6, 1, 1), T2_RA_LW("UHD Full L0"), T2_RA_RC("UHD Full REC 14 b"),
    { "UHD Full: prehravac tam a zpet + LV 8 s", { { A_PLAYNEW, 0 }, { A_R13, 1 }, { A_LVMEAS, 8 } } },
    { "UHD Full: ML menu + LV 8 s", { { A_MENU, 0 }, { A_R13, 1 }, { A_LVMEAS, 8 } } },
    { "UHD Full: zoom 10x a zpet + Full z RAM + LV 8 s", { { A_ZM, 1 }, { A_R13, 1 }, { A_LVMEAS, 8 } } },   /* ZR1 */
    T2_FR_SET("UHD Full LL", 6, 0, 0), { "UHD Full LL: LV 8 s", { { A_LVMEAS, 8 } } },
    T2_FR_SET("2.20 Full (z UHD Full LL)", 3, 1, 1), { "2.20 Full: LV 8 s", { { A_LVMEAS, 8 } } },
    { "3x3 1080p 16:9 23.976 C169 (regrese)", { { A_CMS, CMS(2, 1) }, { A_CMO, CMO(1, 0) }, { A_MODE, W_CFG }, { A_R13, 3 } } }, { "3x3 16:9 C169: LV 8 s", { { A_LVMEAS, 8 } } },
    T2_FR_SET("2.46 Full zpet", 0, 1, 1),
    { "Dual ISO Clean preview + Full z RAM", { { A_BLK, BLK_DISO | 1 }, { A_DISO, 1 }, { A_MODE, W_CFG }, { A_R13, 1 } } },
    { "Dual ISO: REC 8 s + kontrola + Full z RAM", { { A_DRISO, 1 }, { A_REC, 8 }, { A_CHECK, 0 }, { A_R13, 1 } } },   /* PY1: vlastni Recovery ISO (Canon ISO 6400 + usera +2 EV = Canon ISO ⇒ dual +0, FX1023) */
    { "Dual ISO OFF + Recovery ISO usera zpet", { { A_DRISO, 0 }, { A_DISO, 0 }, { A_BLK, BLK_DISO } } },
    { "volby usera zpet (Data format, Crop mood) + LV 10 s", { { A_DFMT, -1 }, { A_BITS, 0 }, { A_MODE, 0 }, { A_LVMEAS, 10 } } } };
/* PR1 (13.12.2026): cast „Prechody“ — co uzivatel VIDI pri kazdem prechodu (BL2 osa kroku + okna znacek), 8 typu nahledu v1.0:
 * Zmena rezimu jako user: volby Crop mood (t2set / t2opt) + ML menu + SET na radku Crop mood (Applying v menu) + Trash (restart za zhasnutym displejem).
 * Crop mood OFF (Canon), 1x3 2.46 Full z RAM, 1x3 UHD Full z RAM (vyrez C169), 1x3 2.46 Full LL (zivy develop), 1x1 3.3K Full (a1), 1x1 2K 1:1 (ES2L),
 * 1x1 3.3K Centre, 3x3 1080p 16:9 — v kazdem: zmena rezimu (SET v menu = Applying), ML menu (2,5 s + Trash), lupa 3x (x5 / x10 / zpet; ne Centre
 * a 2K 1:1), REC 3 s (Saving), prehravac tam a zpet, Canon MENU (2x klavesa), restart LV (Pause / Resume = zavreni menu se zmenou); na konci
 * navrat do rezimu usera. Jen mereni (BL2 + BL1 lvfix), zadna paka; ~14 min, ~3 GB. Podminky jako Full RAM matrix (RAW video ON, LCD, 1080p 23.976). */
#define T2_PRB(NM) \
    { NM ": menu", { { A_MENU, 0 }, { A_WAIT, 6 } } }, \
    { NM ": REC 3 s", { { A_REC, 3 }, { A_WAIT, 6 } } }, \
    { NM ": prehravac", { { A_PLAYNEW, 0 }, { A_WAIT, 6 } } }, \
    { NM ": Canon MENU", { { A_KEY, KW(MODULE_KEY_MENU, 4, 3) }, { A_WAIT, 6 } } }, \
    { NM ": restart LV", { { A_LVRS, 0 }, { A_WAIT, 6 } } }
#define T2_PRZ(NM) { NM ": lupa", { { A_KEY, KW(MODULE_KEY_PRESS_ZOOMIN, 4, 4) }, { A_WAIT, 6 } } }   /* PR2: stisky v JEDNE akci (mezi akcemi ST_IDLE_WAIT ceka na prehravac, v x10 / Canon menu neni pripraven ⇒ 45 s [M FX1010]) */
static const tstep_t t2p_pr[] = {
    { "podminky, 14b lossless, Preview Full", { { A_R13, 2 }, { A_DFMT, 3 }, { A_BITS, 0 }, { A_PREV, 3 } } },
    { "OFF (Canon): styl + SET", { { A_PSST, 0 }, { A_CMS, CMS(0, 0) }, { A_MENU, 1 }, { A_WAIT, 6 } } }, T2_PRZ("OFF (Canon)"), T2_PRB("OFF (Canon)"),
    { "2.46 RAM: SET", { { A_CMS, CMS(1, 0) }, { A_CMO, CMO(5, 1) }, { A_MENU, 1 }, { A_WAIT, 6 } } }, T2_PRZ("2.46 RAM"), T2_PRB("2.46 RAM"),
    { "UHD RAM: SET", { { A_CMS, CMS(1, 6) }, { A_CMO, CMO(5, 1) }, { A_MENU, 1 }, { A_WAIT, 6 } } }, T2_PRZ("UHD RAM"), T2_PRB("UHD RAM"),
    { "2.46 LL: SET", { { A_CMS, CMS(1, 0) }, { A_CMO, CMO(5, 0) }, { A_MENU, 1 }, { A_WAIT, 6 } } }, T2_PRZ("2.46 LL"), T2_PRB("2.46 LL"),
    { "3.3K Full: SET", { { A_CMS, CMS(3, 0) }, { A_MENU, 1 }, { A_WAIT, 6 } } }, T2_PRZ("3.3K Full"), T2_PRB("3.3K Full"),
    { "2K 1:1: SET", { { A_CMS, CMS(3, 14) }, { A_CMO, CMO(4, 1) }, { A_MENU, 1 }, { A_WAIT, 6 } } }, T2_PRB("2K 1:1"),
    { "3.3K Centre: SET", { { A_PREV, 4 }, { A_CMS, CMS(3, 0) }, { A_MENU, 1 }, { A_WAIT, 6 } } }, T2_PRB("3.3K Centre"),
    { "3x3 1080p: SET", { { A_CMS, CMS(2, 1) }, { A_CMO, CMO(1, 0) }, { A_MENU, 1 }, { A_WAIT, 6 } } },
    T2_PRZ("3x3 1080p"), T2_PRB("3x3 1080p"),
    { "volby usera zpet + LV 10 s", { { A_DFMT, -1 }, { A_BITS, 0 }, { A_MODE, 0 }, { A_LVMEAS, 10 } } } };
static const tstep_t t2p_e40[] = { T2_BACK };   /* PARK1 (16.12.2026): tabulka odlozena (blok modulu u meze ERR70); puvodni kroky: git show fx1054:modules/lvtest/lvtest.c */
/* MH1 (16.11.): More hacks ABC 2 / 0 / 1 / 2 na 4K Full 3/4 2031 a 3K 1.60 Full 1545, 12 b, nahled za REC,
 * kazdy klip do samovolneho zastaveni (strop 60 s). Radky „REC+ zapis“ / „REC+ hacks klipu“ nesou MiB/s, readback hacks z BUF1 klipu a tik VD AEWB / lvface
 * pred / za / po REC. T2P20.TXT. Hodnotu usera vraci mh_restore (konec i preruseni). Scena staticka a detailni (zapis / delka), stejna pro vsechna ramena. */
#define T2_MHR(NM, V) { "1x1 " NM ": More hacks " #V " + REC do samovolneho zastaveni (max 60 s) + kontrola + LV po REC 8 s", { { A_MHACK, V }, { A_RECFULL, 60 }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }
static const tstep_t t2p_mh[] = { T2_BACK };   /* PARK4 (18.12.2026): tabulka odlozena (blok modulu u meze ERR70: HDMI program casti 24 zpet + HB1); puvodni kroky: git show fx1092:modules/lvtest/lvtest.c */
/* 4K REC + PX0 (FX647; rameno SND1 pryc — meta-pool zvuku v mlv_lite odstranen, sloty = upstream): 4K Full 3/4 2031, 14 b, se zvukem do buffer_full 2×
 * (regrese slotu po C7). PX0 (16.11.): pak prehrat nejnovejsi 4K klip; pak 3K 1.60 X0 Full REC 5 s + prehrat. T2P21.TXT. */
#define T2_LVR(NM) { "1x1 " NM ": REC se zvukem do samovolneho zastaveni (max 60 s) + kontrola + LV po REC 8 s", { { A_RECFULL, 60 }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }
static const tstep_t t2p_hs[] = { T2_BACK };   /* PARK12 (22.12.2026): tabulka odlozena (blok modulu u meze ERR70 kvuli SL1 / LR14; PX0 / 4K REC hotovo 16.11.); puvodni kroky: git show lr13:modules/lvtest/lvtest.c */
/* P5X0 (FX649, 16.11.): prehravac sam prepne LV do X0 Full presetu klipu (crop_rec cm_play_ovr 4,
 * cm_p5x0_ok) — z jineho X0 Full, z X0 Half, z X0 Centre, z 3.3K 16:9 Full a z 1x3; A_PLAYNEW c = ocekavana sada pri proudu (2031 4K Full ¾ / 1905 UHD Full).
 * Po kazdem prehrani vraci prehravac rezim CONFIGU (Crop mood usera s Preview z posledniho A_PREV), ne docasny rezim T2. LCD; od K-H1x (24.11.) i HDMI 1080 (X0 X5HC). T2P22.TXT. */
static const tstep_t t2p_px5[] = { T2_BACK };   /* PARK12 (22.12.2026): tabulka odlozena (blok modulu u meze ERR70 kvuli SL1 / LR14; P5X0 hotovo 16.11.); puvodni kroky: git show lr13:modules/lvtest/lvtest.c */
/* K-H1x (24.11.2026a): „X0 na HDMI“ — Full nahled X0 na HDMI 1080 (lvfix x5h_tab: radky X0 = X5HC W <= 1280,
 * Full half mensi — strop V 45/16). Jen s HDMI (A_BLK BLK_HDMI), jinak VYNECHANO. Poradi podle [M] obalky H stupne inst2 (vstup <= 3520 px, H >= 20/51): pojistka x5h_trip
 * (platno stoji ⇒ X5H vyp) plati do vypnuti ⇒ padla sada vypne X5H pro zbytek sezeni (dalsi kroky CHYBA „sada 0“) ⇒ trida I (uvnitr obalky: Half ×3, 3K Full) → II (3K Full half,
 * H 0,3125) → III (UHD / 4K Full a Full half: vstup 3840 / 3968). Kazda sada: 1x3 + Preview X0 + rezim + LV 20 s (kontrola rezimu: sada jako LCD, vystup HDMI), REC 12 b 10 s
 * + kontrola + LV po REC 8 s; 4K Full navic 2× REC 30 s (rozpocet toku); prehrani noveho klipu 3K / UHD / 4K Full (P5X0 proud v sade X0 Full i na HDMI); X0 Centre (sada 0);
 * na konci regrese X5H na HDMI (3.3K 2.39 Full, 3.3K 16:9 Half, 3.5K 2.39 Full: LV 10 s — radky X5H lvfix beze zmeny). Snimek M 1. okna LV rezimu = cele HDMI (360x240)
 * ⇒ check_kh1x.py (obraz jen v platne, tma od sloupce = mez vstupu inst2). T2P27.TXT, ~14 min, ~18 GB CF. */
#define T2_XH(NM, P, PV, PN) \
    { "1x1 " NM ": HDMI X0 " PN " 1x3 + Preview + rezim + LV 20 s", { { A_MODE, 1 }, { A_PREV, PV }, { A_MODE, W11(P) }, { A_LVMEAS, 20 } } }, \
    { "1x1 " NM ": HDMI X0 " PN " 12 b REC 10 s + kontrola + LV po REC 8 s", { { A_RECFULL, 10 }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }
#define T2_XHP(NM, S) { "1x1 " NM ": HDMI prehrani noveho klipu (P5 -> " #S ") + LV 8 s", { { A_PLAYNEW, S }, { A_LVMEAS, 8 } } }
#define T2_XHG(NM, P, PV, PN) { "1x1 " NM ": HDMI regrese " PN " 1x3 + Preview + rezim + LV 10 s", { { A_MODE, 1 }, { A_PREV, PV }, { A_MODE, W11(P) }, { A_LVMEAS, 10 } } }
static const tstep_t t2p_x0h[] = {
    { "HDMI X0: zacatek (12 b; jen s HDMI)", { { A_BLK, BLK_HDMI | 1 }, { A_BITS, 4 } } },
    T2_XH("3K 1.60", 17, 0x103, "Full"), T2_XHP("3K 1.60", 1545),   /* trida I: 1545 (vstup 3072, H 20/48) */
    T2_XH("UHD 2.50", 16, 0x103, "Full"), T2_XHP("UHD 2.50", 1905),   /* trida III: 1905 (vstup 3840, H 20/60) */
    T2_XH("4K 2.71", 15, 0x103, "Full"),   /* trida III: 2031 (vstup 3968, H 20/62) */
    { "1x1 4K 2.71: HDMI X0 Full 12 b REC 30 s + kontrola + LV po REC 8 s", { { A_RECFULL, 30 }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } },
    { "1x1 4K 2.71: HDMI X0 Full 12 b REC 30 s + kontrola + LV po REC 8 s", { { A_RECFULL, 30 }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } },
    T2_XHP("4K 2.71", 2031),
    { "1x1 UHD 2.50: HDMI X0 Centre 1x3 + Preview + rezim + LV 10 s", { { A_MODE, 1 }, { A_PREV, 0x100 }, { A_MODE, W11(16) }, { A_LVMEAS, 10 } } },
    T2_XHG("3.3K 2.39", 1, 3, "Full"), T2_XHG("3.5K 2.39", 3, 0x103, "Full"),   /* regrese: X5HZ / X5HC jako FX555 / FX706 [M] */
    { "HDMI X0: konec bloku", { { A_BLK, BLK_HDMI } } }, T2_BACK };
/* ZBS (24.11.2026; 24.11.: x5 hybrid VYRESIT do v1.0): zoom bounce stres — popis u zbs_tick. Cast 28 „ZBS0“ = beh 0 (jen rameno A, pasivni overeni sondy ZB2:
 * 100× 3x3 39 + 50× 1x3 24p + 20× prepnuti Crop mood, ~12 min), cast 29 „ZBS ABAB“ (S1 3x3 16:9 39 24 bloku po 50 lvg bounce A/B, S2 1x3 5.7K 24p 12 × 50,
 * S3 prepnuti Crop mood 3x3 39 ↔ 1x3 8 bloku po 26 A/B; ~3 h 25 min [M fx741: blok A 366–461 s vc. obnov ZB4 ~7 s/hybrid, blok B 179 s, krok S3 6–7 s]).
 * ZBK1 (25.11.): cast 30 „ZBS ABAB kratka“ = bez S1 (rozhodnuto T2P29 fx741: A 376/550, B 0/530), S2 3+3 bloky, S3 cele 8 bloku; ~55 min.
 * Logy T2P28.TXT / T2P29.TXT / T2P30.TXT + sonda ML/LOGS/ZB2.TXT (PC: tools/check_zbs.py). */
#define ZBC(n, arm, sec, blk) (((n) & 0xFF) | ((arm) << 8) | ((sec) << 12) | ((blk) << 16))
#define ZB_CR 0x4000   /* A_ZBS bez vlastniho bounce: okno po bounce crop_rec z predchozi akce kroku (A_MODE) */
#define T2_ZBM3 { "3x3 1080p 16:9 39: rezim (Crop mood jako menu) + LV 8 s", { { A_CMS, CMS(2, 1) }, { A_CMO, CMO(1, 1) }, { A_MODE, W_CFG }, { A_LVMEAS, 8 } } }
#define T2_ZBM1 { "1x3 5.7K 2.46 24p: rezim + LV 8 s", { { A_MODE, 1 }, { A_LVMEAS, 8 } } }
#define T2_ZBP0 { "ZBS: predpoklady (debug kit, Movie, Global Draw OFF, baterie)", { { A_ZBP, 0 } } }
#define T2_ZBP1 { "3x3 39 ZBS: predpoklady v LV (samokontrola adres, AF Live)", { { A_ZBP, 1 } } }
#define T2_ZB1(B, A, AN) { "3x3 39 ZBS S1: blok " #B " rameno " AN " - 50 lvg bounce", { { A_ZBS, ZBC(50, A, 1, B) } } }
#define T2_ZB2(B, A, AN) { "1x3 24p ZBS S2: blok " #B " rameno " AN " - 50 lvg bounce", { { A_ZBS, ZBC(50, A, 2, B) } } }
#define T2_ZB1AB(a, b) T2_ZB1(a, 0, "A"), T2_ZB1(b, 1, "B")
#define T2_ZB2AB(a, b) T2_ZB2(a, 0, "A"), T2_ZB2(b, 1, "B")
#define T2_ZB3P(B, A) { "3x3 39 ZBS S3: prepnuti Crop mood + okno bounce", { { A_MODE, W_CFG }, { A_ZBS, ZBC(1, A, 3, B) | ZB_CR } } }, \
                      { "1x3 24p ZBS S3: prepnuti Crop mood + okno bounce", { { A_MODE, 1 }, { A_ZBS, ZBC(1, A, 3, B) | ZB_CR } } }
#define T2_ZB3B(B, A, AN) { "Crop mood ZBS S3: blok " #B " rameno " AN " - 26 prepnuti 3x3 39 / 1x3", { { A_ZBG, ZBC(0, A, 3, B) } } }, T2_ZB3P(B, A), T2_ZB3P(B, A), T2_ZB3P(B, A), T2_ZB3P(B, A), T2_ZB3P(B, A), T2_ZB3P(B, A), T2_ZB3P(B, A), T2_ZB3P(B, A), T2_ZB3P(B, A), T2_ZB3P(B, A), T2_ZB3P(B, A), T2_ZB3P(B, A), T2_ZB3P(B, A)
#define T2_ZB3S { "Crop mood ZBS S3: volby 3x3 16:9 39 (bez prepnuti)", { { A_CMS, CMS(2, 1) }, { A_CMO, CMO(1, 1) } } }
static const tstep_t t2p_zb0[] = { T2_BACK };   /* PARK8 (22.12.2026): tabulka odlozena (blok modulu u meze ERR70 kvuli CR1; sonda ZBS 24.11. uzavrena); puvodni kroky: git show lr11:modules/lvtest/lvtest.c */
/* ST1 (15.12.2026): zatez nastavenim usera — ISO 100 az H2 v rezimech s nejvetsimi snimky (velikost snimku LJ92 roste se sumem a detailem):
 * 1x1 3.3K 16:9 14 b (zdroje prehravace, FX1040 ISO 12800 = 7,8 MB), 1x3 5.7K 2.46 14 b z RAM (cas komprese => deadline RD / sev), 5.8K 3:2 14 b
 * (zdroj 23 MiB), 3x3 1080p 14 b; dlouhy REC 120 s pres 4 GiB na CF (.M01); H1 / H2 na konec (vetsi nez 85 % nekomprimovaneho = mlv_lite zastavi REC
 * => CHYBA REC by vypnula dalsi REC). Kazdy krok REC + KONTROLA + prehrani noveho klipu. ISO usera se vraci na konci (HUF_ISO(0)).
 * Rezimy jako z menu Crop mood (A_CMS + W_CFG): prepnuti A_MODE (jako prehravac) prehravac po konci vrati na rezim z menu [M FX1041: 3.3K => 1x3]. */
/* MS1 (15.12.2026): zbesile klikani - A_MASH c = MW(klavesa modulu, stisku, rozestup x 10 ms, ns): stisky BEZ cekani na zamky / overlay (jako user),
 * pak usazeni: do 45 s klidne LV (t2_idle 2 s v kuse), jinak CHYBA (F_MODE). Oprava jako user nejvys 1x / 4 s: REC stop, prehravac quit, ML menu zavrit,
 * Canon PLAY, Canon MENU (az po 6 s bez LV), lupa x1. ns 1 = bez usazeni (REC start pred mixem pri REC). Mix 100 = lupa / INFO / REC / Q / MENU / PLAY,
 * 101 = lupa / INFO / Q (pri REC). Bez SET a kolecka (nemeni nastaveni). Klavesy s REC vynechany pri ochrane karty (sd_abort). */
#define MW(k, n, g, ns) ((k) | ((n) << 8) | ((g) << 16) | ((ns) << 24))
#define MS_MIXREC 101
#define MS_RECPLAY 102   /* KP1: REC + za 120 ms PLAY (FX1046–FX1061: 0 snimku, 19 s zamek) */
#define MS_RECMENU 103
#define MS_ZMENU 104     /* KC1: lupa, pak ML menu otevrit a zavrit v 5x */
#define MS_Z10REC 105    /* RZ1: lupa 5x, 10x, REC (5.8K: odmitnout), lupa zpet */
#define MS_RUNPLAY 106   /* CW1: REC, za 2,4 s (zaznam uz bezi) PLAY / MENU ⇒ Canon vypne LV za REC */
#define MS_RUNMENU 107
#define MS_ZRUNPLAY 108   /* totez z lupy x5 (RC1 krok 31: REC zacal v x5) */
#define MS_ZRUNMENU 109
static const uint8_t ms_mix[10][8] = {
    { MODULE_KEY_PRESS_ZOOMIN, MODULE_KEY_INFO, MODULE_KEY_LV, MODULE_KEY_Q, MODULE_KEY_PRESS_ZOOMIN, MODULE_KEY_MENU, MODULE_KEY_LV, MODULE_KEY_PLAY },
    { MODULE_KEY_PRESS_ZOOMIN, MODULE_KEY_INFO, MODULE_KEY_Q, MODULE_KEY_PRESS_ZOOMIN, MODULE_KEY_INFO, MODULE_KEY_Q, MODULE_KEY_PRESS_ZOOMIN, MODULE_KEY_INFO },
    { MODULE_KEY_LV, MODULE_KEY_PLAY }, { MODULE_KEY_LV, MODULE_KEY_MENU }, { MODULE_KEY_PRESS_ZOOMIN, MODULE_KEY_TRASH, MODULE_KEY_TRASH },
    { MODULE_KEY_PRESS_ZOOMIN, MODULE_KEY_PRESS_ZOOMIN, MODULE_KEY_LV, MODULE_KEY_PRESS_ZOOMIN },
    { MODULE_KEY_LV, MODULE_KEY_PLAY }, { MODULE_KEY_LV, MODULE_KEY_MENU },
    { MODULE_KEY_PRESS_ZOOMIN, MODULE_KEY_LV, MODULE_KEY_PLAY }, { MODULE_KEY_PRESS_ZOOMIN, MODULE_KEY_LV, MODULE_KEY_MENU } };
static uint32_t ms_c, ms_np, ms_t, ms_t0, ms_ok, ms_fix, ms_recn, ms_nolv; static int ms_rec0;
extern volatile uint32_t __attribute__((weak)) lvfix_face3[FACE3_N];   /* lvfix: kratky obraz FaceYuv (FACE3_*) */
extern volatile int __attribute__((weak)) crop_zm;   /* crop_rec: nativni lupa z 1x1 */
static int ms_info = 0, ms_dm0 = 0, ms_inf = 0;   /* OZ1: klikani macklo INFO (do navratu displeje), lv_disp_mode pred nim, navratovych stisku */
extern volatile uint32_t __attribute__((weak)) crop_lz_n;   /* crop_rec: seznam x1 prepsany, kdyz lv_dispsize jeste hlasil lupu (OZ1) */
static uint32_t ms_kp0;   /* KC1: lvfix_kp1[0] na zacatku kroku */
static uint32_t ms_qr0, ms_hl0, ms_ds10;   /* RZ1: mlvl_qrec[0] a mlvl_mem[5] na zacatku kroku, videno 10x */
static uint32_t ms_rg2, ms_rg3, ms_rg4, ms_rd0;   /* RG1 / RL1: mlvl_rsg[2], [3], [4], mlvl_rd2[0] na zacatku kroku */
extern volatile uint32_t __attribute__((weak)) mlvl_rd2[4];
extern volatile uint32_t __attribute__((weak)) mlvl_rsg[5];   /* mlv_lite RG1: mezera REC -> PREPARING [0] posledni ms, [1] max; spolknuto v mezere [2] REC, [3] lupa; RL1 [4] prealokaci odlozeno za start REC */
extern volatile uint32_t __attribute__((weak)) mlvl_og1[7];   /* mlv_lite og1_tick: [0] pokusu o velky RAW buffer, [1] ok, [6] cas posledniho */
static uint32_t ms_lvs, ms_lvh, ms_lv0, ms_m0, ms_t0n; static int ms_st0;   /* ms_t0n: odchodu Canonu z LV (shooting_type -> 0) v kroku */   /* MK1: LV start / stop pri drzene pameti mlv_lite v kroku, hrana lv, realokace mlv_lite na zacatku kroku */
#define MS(NM, K, N, G) { "MS1 " NM, { { A_MASH, MW(K, N, G, 0) } } }
#define ST_RP(NM, S) { NM ": REC " #S " s + kontrola + prehrani", { { A_REC, S }, { A_CHECK, 0 }, { A_PLAYNEW, 0 } } }
#define ST_ISO(NM, R, S) { NM ": ISO raw " #R " + REC " #S " s + kontrola + prehrani", { { A_HUF, HUF_ISO(R) }, { A_REC, S }, { A_CHECK, 0 }, { A_PLAYNEW, 0 } } }
static const tstep_t t2p_st[] = {
    { "ST1: 1x3 + Preview Full + 14 b", { { A_MODE, 1 }, { A_PREV, 3 }, { A_BITS, 0 } } },
    { "1x1 3.3K 16:9: ST1 rezim (Crop mood jako menu) + LV 8 s", { { A_CMS, CMS(3, 0) }, { A_MODE, W_CFG }, { A_LVMEAS, 8 } } },
    ST_ISO("1x1 3.3K 16:9: ST1 ISO 100", 72, 8), ST_ISO("1x1 3.3K 16:9: ST1 ISO 1600", 104, 8), ST_ISO("1x1 3.3K 16:9: ST1 ISO 6400", 120, 8),
    ST_ISO("1x1 3.3K 16:9: ST1 ISO 12800", 128, 8), ST_ISO("1x1 3.3K 16:9: ST1 ISO 25600", 136, 8),
    { "ST1 1x3 5.7K 2.46 14 b Preview Full (RAM) + LV 8 s", { { A_CMS, CMS(1, 0) }, { A_MODE, W_CFG }, { A_PREV, 3 }, { A_LVMEAS, 8 } } },
    ST_ISO("ST1 1x3 2.46 ISO 1600", 104, 8), ST_ISO("ST1 1x3 2.46 ISO 12800", 128, 8), ST_ISO("ST1 1x3 2.46 ISO 25600", 136, 8),
    { "1x1 5.8K 3:2 5 fps Full: ST1 rezim (Crop mood jako menu)", { { A_CMS, CMS(3, 20) }, { A_CMO, CMO(2, 2) }, { A_CMO, CMO(3, 0) }, { A_MODE, W_CFG } } },
    ST_ISO("ST1 5.8K ISO 3200", 112, 6), ST_ISO("ST1 5.8K ISO 25600", 136, 6),
    MS("5.8K PLAY 5x po 200 ms", MODULE_KEY_PLAY, 5, 20), MS("5.8K mix 16x po 150 ms", 100, 16, 15),
    { "ST1 3x3 1080p 14 b + LV 8 s", { { A_CMS, CMS(2, 0) }, { A_CMO, CMO(1, 0) }, { A_MODE, W_CFG }, { A_LVMEAS, 8 } } }, ST_ISO("ST1 3x3 1080p ISO 25600", 136, 8),
    { "ST1 1x3 5.7K 2.46 12 b + LV 8 s", { { A_CMS, CMS(1, 0) }, { A_MODE, W_CFG }, { A_BITS, 4 }, { A_LVMEAS, 8 } } }, ST_ISO("ST1 1x3 2.46 12 b dlouhy pres 4 GiB ISO 1600", 104, 120),
    { "ST1 14 b zpet", { { A_BITS, 0 } } },
    { "ST1: ISO usera zpet", { { A_HUF, HUF_ISO(0) } } },
    { "MS1 1x3 2.46 Preview Full + 14 b", { { A_CMS, CMS(1, 0) }, { A_MODE, W_CFG }, { A_PREV, 3 }, { A_BITS, 0 } } },
    MS("lupa 12x po 120 ms", MODULE_KEY_PRESS_ZOOMIN, 12, 12), MS("INFO 10x po 100 ms", MODULE_KEY_INFO, 10, 10), MS("Q 7x po 150 ms", MODULE_KEY_Q, 7, 15),
    MS("MENU 7x po 150 ms", MODULE_KEY_MENU, 7, 15), MS("PLAY 5x po 200 ms", MODULE_KEY_PLAY, 5, 20), MS("PLAY 4x po 700 ms (nacitani)", MODULE_KEY_PLAY, 4, 70),
    MS("ML menu 5x po 150 ms", MODULE_KEY_TRASH, 5, 15), MS("REC 6x po 250 ms", MODULE_KEY_LV, 6, 25), MS("REC 5x po 700 ms (zamek po REC)", MODULE_KEY_LV, 5, 70),
    MS("mix 24x po 120 ms", 100, 24, 12),
    { "MS1 REC + mix pri REC 16x + REC stop + prehrani", { { A_MASH, MW(MODULE_KEY_LV, 1, 0, 1) }, { A_MASH, MW(MS_MIXREC, 16, 15, 1) }, { A_MASH, MW(MODULE_KEY_LV, 1, 0, 0) }, { A_PLAYNEW, 0 } } },
    { "1x1 3.3K 16:9: MS1 rezim (Crop mood jako menu) + LV 8 s + mix 24x po 120 ms", { { A_CMS, CMS(3, 0) }, { A_MODE, W_CFG }, { A_LVMEAS, 8 }, { A_MASH, MW(100, 24, 12, 0) } } },
    MS("REC + PLAY po 120 ms", MS_RECPLAY, 2, 12), MS("REC + MENU po 120 ms", MS_RECMENU, 2, 12), MS("REC + PLAY po 120 ms", MS_RECPLAY, 2, 12), MS("REC + MENU po 120 ms", MS_RECMENU, 2, 12),
    { "MS1 3x3 1080p + mix 24x po 120 ms", { { A_CMS, CMS(2, 0) }, { A_CMO, CMO(1, 0) }, { A_MODE, W_CFG }, { A_MASH, MW(100, 24, 12, 0) } } },
    { "1x1 3.3K 16:9: ST1 rezim (Crop mood jako menu) + LV 8 s", { { A_CMS, CMS(3, 0) }, { A_MODE, W_CFG }, { A_LVMEAS, 8 } } },
    ST_ISO("1x1 3.3K 16:9: ST1 ISO H1 51200", 144, 8), ST_ISO("1x1 3.3K 16:9: ST1 ISO H2 102400", 152, 8),
    { "ST1: ISO usera zpet (konec)", { { A_HUF, HUF_ISO(0) } } }, T2_BACK };
/* MK1 (15.12.2026): klikani ve 3x3 1080p opakovane — FX1043 Stress ISO krok 36 (3x3 mix 24x) skoncil Err70 hJpegMemSuite (VramStage pri restartu LV,
 * mlv_lite drzel celou shoot pamet). Kazdy stisk a oprava jde se stavem do kruhu E80 (lvdbg; pri Err ML/LOGS/E80Sxx.TXT), na konec kroku radek
 * „MK1 LV start / stop pri drzene pameti mlv_lite“. Po mixech jednotlive klavesy (ktera restartuje LV), pak 1x3 a 3.3K jako regrese. T2P30.TXT, ~15 min. */
#define MK3 { "MK1 3x3 1080p (Crop mood jako menu) + LV 8 s", { { A_CMS, CMS(2, 0) }, { A_CMO, CMO(1, 0) }, { A_MODE, W_CFG }, { A_LVMEAS, 8 } } }
#define MKX MS("mix 24x po 120 ms", 100, 24, 12)
static const tstep_t t2p_mk[] = {   /* MK1 (FX1044 / FX1045 / FX1047 / FX1048 Err70 4/4 pred QREC1; FX1053 0 = regrese QREC1) */
    { "MK1: 14 b", { { A_BITS, 0 } } }, MK3, MKX, MKX, MKX, MKX, MKX, MKX, MKX, MKX,
    MS("MENU 7x po 150 ms", MODULE_KEY_MENU, 7, 15), MS("PLAY 5x po 200 ms", MODULE_KEY_PLAY, 5, 20), MS("Q 7x po 150 ms", MODULE_KEY_Q, 7, 15),
    MS("REC 6x po 250 ms", MODULE_KEY_LV, 6, 25), MS("INFO 10x po 100 ms", MODULE_KEY_INFO, 10, 10), MS("lupa 12x po 120 ms", MODULE_KEY_PRESS_ZOOMIN, 12, 12),
    MKX, MKX, MKX, MKX,
    { "MK1 1x3 5.7K 2.46 (Crop mood jako menu)", { { A_CMS, CMS(1, 0) }, { A_MODE, W_CFG } } }, MKX, MKX, MKX,
    { "1x1 3.3K 16:9: MK1 rezim (Crop mood jako menu)", { { A_CMS, CMS(3, 0) }, { A_MODE, W_CFG } } }, MKX, MKX, MKX,
    MK3, MKX, MKX, MKX, MKX, T2_BACK };
/* MK2 (A/B paka mlvl_idle_nohold, FX1046 nerozhodl) odlozena po vyreseni Err70 (git show fx1053:modules/lvtest/lvtest.c). */
static const tstep_t t2p_diso[] = { T2_DISO, T2_BACK };   /* DIS4 (26.11.): blok Dual ISO samostatne (T2P31.TXT, ~4 min) — doplneni pokryti, kdyz ho All prosel naprazdno */
/* HDF (02.12.2026): „HDMI full“ = cely zaznamenavany zaber na HDMI 1080 ve vsech
 * rezimech mimo Canon 720p (ten = cast 24 / agent hd720). Jen s HDMI (A_BLK BLK_HDMI, jinak VYNECHANO), HDMI preview Fill width (usera vraci hd_restore).
 * I: 5.8K 3:2 5 fps Full a 5.7K 1.53 — prepinac lvfix_hdog_on ABAB (A 0 = nahled Canonu = TEST, B 1 = nahled z RAM i na HDMI = vychozi od 05.12.
 *    [M blok 1]), v B REC 3 s + kontrola + prehrani noveho klipu; prepinac zpet 1. Rameno A zustava jako dukaz ucinku v brane.
 * II: 1x3 vsech 7 pomeru (regrese Fill width [M FX498–FX501]); III: 3x3 3:2 23.976, 16:9 23.976 / 25 (C169-H), 16:9 39 (nativ 3:2 jako LCD);
 * IV: 1x1 sady Full, ktere na HDMI nikdy nebezely (X5HZ / X5HC jen [E]) + 3.3K 16:9 Full jako reference [M] + Half (X5HC) + 1 REC.
 * Na konci kazdeho okna LV radek HDF1 (brana platna C0F04010, obdelnik obrazu ze snimku M, U/V uvnitr, citace HDOG) a snimek M vzdy na kartu
 * (T2R1S<n>M.YUV) ⇒ check_hdfull.py (predikce z tabulek lvfix). Scena SVETLA a s detailem (tma = obdelnik nezmeren). T2P32.TXT, ~22 min, ~1,5 GB CF. */
#define T2_HDFP(NM, P, PV, PN) { "1x1 " NM ": HDF 1x3 + " PN " + LV 10 s", { { A_MODE, 1 }, { A_PREV, PV }, { A_MODE, W11(P) }, { A_LVMEAS, 10 } } }
#define T2_HDFM(NM, P, PN) { "1x1 " NM ": HDF " PN " LV 10 s", { { A_MODE, W11(P) }, { A_LVMEAS, 10 } } }   /* jmeno pred „:“ = jmeno presetu crop_rec (kontrola ST_MODE) */
#define T2_HDF13(NM, R) { "1x3 " NM ": HDF LV 10 s (Full => Full LL)", { { A_CMS, CMS(1, R) }, { A_MODE, W_CFG }, { A_R13, 0 }, { A_LVMEAS, 10 } } }   /* U9: Preview Full (z RAM) na HDMI = Full LL (U5) */
#define T2_HDF33(NM, P, F) { "3x3 1080p " NM ": HDF LV 10 s", { { A_CMS, CMS(2, P) }, { A_CMO, CMO(1, F) }, { A_MODE, W_CFG }, { A_LVMEAS, 10 } } }
#define T2_HDFAB(NM) \
    { NM ": HDF rameno A LV 12 s", { { A_HDOG, 0 }, { A_LVMEAS, 12 } } },   /* A = paka 0 = nahled Canonu */ \
    { NM ": HDF rameno B LV 12 s", { { A_HDOG, 1 }, { A_LVMEAS, 12 } } }   /* B = paka 1 = nahled z RAM */
#define T2_HDFRP(NM) \
    { NM ": HDF B REC 3 s + LV 8 s", { { A_RECFULL, 3 }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }, \
    { NM ": HDF B prehrani + LV 8 s", { { A_PLAYNEW, 0 }, { A_LVMEAS, 8 } } }
static const tstep_t t2p_hdf[] = {
    { "HDF: zacatek (jen s HDMI; HDMI preview Fill width, paka HDOG 0, 12 b)", { { A_BLK, BLK_HDMI | 1 }, { A_HDMI, 2 }, { A_HDOG, 0 }, { A_BITS, 4 } } },
    { "1x1 5.8K 3:2 5 fps Full: HDF rezim (Crop mood jako menu)", { { A_CMS, CMS(3, 20) }, { A_CMO, CMO(2, 2) }, { A_CMO, CMO(3, 0) }, { A_MODE, W_CFG } } },
    T2_HDFAB("1x1 5.8K 3:2"), T2_HDFAB("1x1 5.8K 3:2"), T2_HDFRP("1x1 5.8K 3:2"),
    { "1x3 5.7K 1.53: HDF rezim (Crop mood jako menu), paka 0", { { A_HDOG, 0 }, { A_CMS, CMS(1, 7) }, { A_MODE, W_CFG } } },
    T2_HDFAB("1x3 5.7K 1.53"), T2_HDFAB("1x3 5.7K 1.53"), T2_HDFRP("1x3 5.7K 1.53"),
    { "HDF: paka HDOG 1 (vychozi)", { { A_HDOG, 1 } } },
    { "1x3 HDF: Preview Full (z RAM) jako volba usera", { { A_CMO, CMO(5, 1) } } },   /* U9: HDMI ji musi prevest na Full LL */
    T2_HDF13("5.7K 2.46", 0), T2_HDF13("5.4K 2.39", 1), T2_HDFRP("1x3 5.4K 2.39"), T2_HDF13("5.4K 2.35", 2), T2_HDF13("5.1K 2.20", 3), T2_HDFRP("1x3 5.1K 2.20"),
    T2_HDF13("4.7K 2:1", 4), T2_HDFRP("1x3 4.7K 2:1"), T2_HDF13("4.1K 16:9", 5), T2_HDFRP("1x3 4.1K 16:9"), T2_HDF13("UHD 16:9", 6),   /* PG1 (26.12.): prehrani v geometrii klipu i na HDMI */
    { "1x3 UHD 16:9: HDF Full REC 10 s + LV 8 s", { { A_RECFULL, 10 }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } },   /* E2E1 (26.12.): plne platno 1920x1080 za REC */
    { "1x3 UHD 16:9: HDF prehrani + LV 8 s", { { A_PLAYNEW, 0 }, { A_LVMEAS, 8 } } },
    T2_HDF33("3:2 23.976", 0, 0),
    { "3x3 1080p 3:2 23.976: HDF prehrani klipu 1x3 UHD (prepnuti prehravacem) + LV 8 s", { { A_PLAYNEW, 0 }, { A_LVMEAS, 8 } } },   /* PG1: nejnovejsi klip = UHD z kroku REC 10 s */
    T2_HDF33("16:9 23.976", 1, 0), T2_HDF33("16:9 25", 1, 2), T2_HDF33("16:9 39", 1, 1),
    T2_HDFP("3.3K 16:9", 0, 3, "Full"),   /* reference [M]: od k5h1 na HDMI ostra K5 1643 pres T4 1920x1066 */
    T2_HDFM("3.3K 2.35", 2, "Full"), T2_HDFM("3K 2.39", 6, "Full"), T2_HDFM("3K 2.35", 7, "Full"), T2_HDFM("2.8K 16:9", 8, "Full"),
    { "1x1 2.8K 16:9: HDF Full REC 3 s + LV 8 s", { { A_RECFULL, 3 }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } },
    T2_HDFM("2.8K 2.39", 9, "Full"), T2_HDFM("2.8K 2.35", 10, "Full"), T2_HDFM("2.5K 16:9", 11, "Full"), T2_HDFM("2.5K 2.35", 13, "Full"), T2_HDFM("2K 16:9", 14, "Full"), T2_HDFM("2K 3:2", 18, "Full"),
    T2_HDFP("3.5K 2.35", 4, 0x103, "Full"), T2_HDFM("3.5K 2.20", 19, "Full"),
    { "HDF: konec - paka 1 (vychozi), HDMI preview usera zpet + readback, volby Crop mood usera zpet", { { A_HDOG, 1 }, { A_HDMI, -1 }, { A_MODE, 0 }, { A_BLK, BLK_HDMI } } }, T2_BACK };
/* Casti 33 „HDMI 1x1 width“ a 35 „HDMI 1x1 REC“ (X5HF, kopie do 1920 px): nahradilo je platno T4 a cast 52; puvodni kroky: git show rc3n:modules/lvtest/lvtest.c */
/* Cast 33 „HDMI 1x3 width“ (31.12.2026, user RC6J 9:44: „zebricek“ vpravo na HDMI v kroku 4.1K 16:9 REC): platno 1920 px z LCD vetve za REC. W13R = svisly rozdil Y
 * pred REC a za REC, snimky P / R = pravy okraj HDMI 1:1 (x 1560..1919, y 420..659). 2:1 a 2.39 = kontrola (jina sada, stejna cesta). */
#define T2_HDWR(NM) { "1x3 " NM ": REC 5 s + LV 8 s", { { A_RECFULL, 5 }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }
#define T2_HDWP(NM) { "1x3 " NM ": prehrani + LV 8 s", { { A_PLAYNEW, 0 }, { A_LVMEAS, 8 } } }
static const tstep_t t2p_x5f[] = {
    { "HDMI width: zacatek (jen s HDMI; Fill width, 12 b)", { { A_BLK, BLK_HDMI | 1 }, { A_HDMI, 2 }, { A_HDOG, 1 }, { A_BITS, 4 } } },
    { "HDMI width: Preview Full jako volba usera", { { A_CMO, CMO(5, 1) } } },
    T2_HDF13("4.1K 16:9", 5), T2_HDWR("4.1K 16:9"), T2_HDWP("4.1K 16:9"), T2_HDF13("4.7K 2:1", 4), T2_HDWR("4.7K 2:1"),
    T2_HDF13("5.4K 2.39", 1), T2_HDWR("5.4K 2.39"), T2_HDWP("5.4K 2.39"), T2_HDF13("5.1K 2.20", 3), T2_HDF13("UHD 16:9", 6), T2_HDF13("5.7K 2.46", 0),
    { "HDMI width: konec - HDMI preview usera zpet + readback, volby Crop mood usera zpet", { { A_HDOG, 1 }, { A_HDMI, -1 }, { A_MODE, 0 }, { A_BLK, BLK_HDMI } } }, T2_BACK };
static const tstep_t t2p_x5r[] = { T2_BACK };
/* HUF (05.12.): cast 36 „Smaller files ABAB“ — Huffman tabulka LJ92 (mlv_lite Smaller files, tabulka podle nahranych snimku). Vysledky FX899–FX904
 * nikdy vetsi nez Canon, proti pevnym tabulkam / Crop Mor3 0–26 % mensi. PARY po 8 s A = OFF / B = ON:
 * 1x3 5.7K 2.46 12 / 10 / 8 / 14 b, 1x1 3.3K 16:9 12 b, 4K 2.71 12 b, 1x3 12 b ISO 6400, tma (ISO 400, cas -4 EV), 3x3 1080p 12 / 14 b; PLAY 12 / 8 / 14 b ON
 * a 3x3 12 b ON. Telemetrie mlvl_huf po kazde kontrole do slotu HUF_NA * k + rameno. */
static const tstep_t t2p_huf[] = { T2_BACK };   /* PARK3 (17.12.2026): tabulka odlozena (blok modulu u meze ERR70; HUF rozhodnuto FX904); puvodni kroky: git show fx1076:modules/lvtest/lvtest.c */
/* CMSTYLE1 (02.12.): cast 34 „Crop mood presets“ — predikce z prelozeneho kodu crop_rec na hostu (na PC):
 * 41 presetu = Anamorphic 18, 16:9 10, 3:2 9, HFR 4; mapovani 41 x 43 = 1763 bez chyby; indexy: 1 = 1x3 5.4K 2.39 24, 11 = 1x1 3.3K 2.35 24,
 * 18 = 1x3 4.1K 16:9 24 (1. 16:9), 28 = 1x1 5.8K 3:2 5 (1. 3:2), 36 = 3x3 1080p 3:2 39, 37 = 3x3 1080p 16:9 45 (1. HFR). Test zacina s prazdnou pameti kategorii. */
static const tstep_t t2p_ps[] = { T2_BACK };   /* PARK12 (22.12.2026): tabulka odlozena (blok modulu u meze ERR70 kvuli SL1 / LR14; CMSTYLE1 presety hotovo 02.12.); puvodni kroky: git show lr13:modules/lvtest/lvtest.c */
/* Cast 37 „Centre 8b rows“ (08.12.): vodorovne radky nahledu 1x1 Preview Centre 8 b ZA REC (
 * oprava crop_rec 37AD0 = IN-A). Kazdy postizeny rezim + 3.5K: Centre 8 b REC 6 s + KONTROLA + LV; radek „pruhy za REC (C8)“ = LCD radky / sloupce d2,
 * readback 37AD0. Krytka (tma ⇒ nejcitlivejsi). PREDIKCE [M FX938]: radky V <= 20 vsude, 37AD0 33K 05630357, UHD 056303e7, 4K 05630427, 3K 1.60 05630327,
 * 3.5K nativ 056303a7. ~8 min. */
#define T2_C8M(NM, I) { NM ": Centre 8 b rezim + LV", { { A_MODE, W11(I) }, { A_LVMEAS, 4 } } }, \
                      { NM ": Centre 8 b REC + kontrola + LV", { { A_RECFULL, 6 }, { A_CHECK, 0 }, { A_LVMEAS, 4 } } }
static const tstep_t t2p_c8[] = { T2_BACK };   /* PARK6 (22.12.2026): tabulka odlozena (blok modulu u meze ERR70 kvuli CR1 Preview smoothness; vysledek FX1085 hotov); puvodni kroky: git show lr11:modules/lvtest/lvtest.c */
#define T2P_ZB0 28   /* ZBS: cast 28 beh 0 (T2P28.TXT) */
#define T2P_ZBS 29   /* ZBS: cast 29 ABAB (T2P29.TXT) */
#define T2P_ZBK 30   /* ZBK1: cast 30 zkracene ABAB S2 + S3 (T2P30.TXT) */
#define T2P_IS_ZBS(P) ((P) == T2P_ZB0 || (P) == T2P_ZBS || (P) == T2P_ZBK)
#define T2P_V720 24   /* T2F: cast 24 „3x3 720p HFR“ (T2P24.TXT) — index v T2P */
#define T2P_HG 47   /* HB1 (18.12.): cast 47 „HDMI 720p hist fix“ (T2P47.TXT), bezi v Canon 720p jako cast 24 */
#define T2P_IS_720(r) ((r) == T2P_V720 || (r) == T2P_HG || (r) == T2P_HO || (((r) == T2P_VMS || (r) == T2P_FX) && video_mode_resolution == 1))   /* RC5Y: cast 53 podle prave bezici velikosti */   /* LR13B: + cast 50 HFR smoothness */   /* cast bezi v Canon 1280x720 (rezim, LV bez prehravace, HR1 / ST1 / LZ1) */
#define T2P_RM 39     /* FR1 (11.12.): cast 39 „Full RAM matrix“ (T2P39.TXT) — index v T2P */
#define T2P_RA 38     /* RA5: cast 38 „RAM 2.46“ (T2P38.TXT) — index v T2P; prehravac nepotrebuje (FX949 [M]: LV fix OFF => „1x3 LV fix is OFF“ 3x 45 s => PRERUSENO) */
#define T2P_KDS 26   /* FX721: cast 26 „40p stres HE1“ (3x3 39 fps) — snimek LCD M v kazdem kroku mereni (barva / saturace; FX719/FX720 poucka) */
#define T2P_X0H 27   /* K-H1x: cast 27 „X0 na HDMI“ (T2P27.TXT) — index v T2P */
#define T2P_HDW 33   /* „HDMI 1x3 width“ — index v T2P */
#define T2P_HDF 32   /* HDF (02.12.): cast 32 „HDMI full“ (T2P32.TXT) — index v T2P */
#define T2P_PS 34   /* CMSTYLE1 (02.12.): cast 34 „Crop mood presets“ (T2P34.TXT) — index v T2P */
#define T2P_PR 40    /* PR1 (13.12.): cast 40 „Prechody“ (T2P40.TXT) — index v T2P; BL2 jen v ni */
#define T2P_PY 41    /* PY1 (14.12.): cast 41 „Full LL prepnuti ABAB“ (T2P41.TXT) */
#define T2P_RP 42   /* RP1 (16.12.): cast 42 „Repro 16.12. fails“ (T2P42.TXT) */
#define T2P_PV 43   /* PV1 (17.12.): cast 43 „Preview brightness“ (T2P43.TXT); FX1057–FX1061 tu byly DQ1–DQ3: git show fx1061:modules/lvtest/lvtest.c */
#define T2P_KC 44   /* KC1 (17.12.): cast 44 „Keys check“ (T2P44.TXT) */
#define T2P_K8 45   /* RZ1 (17.12.): cast 45 „5.8K zoom + REC“ (T2P45.TXT) */
#define T2P_CC 46   /* CC2 (17.12.): cast 46 „Preview compare“ (T2P46.TXT) */
#define T2P_CR 49   /* CR1 (22.12.): cast 49 „Preview smoothness“ (T2P49.TXT) */
#define PL_GATE 990   /* CR1: PL1 brana (promile novych snimku) v castech T2P_CR a T2P_V720 */
#define ST_GATE 6u   /* H7Q (31.12.): ST1 brana v casti T2P_HO: nejvys tolik promile snimku bez developu (alloc <= 1) v okne >= 1000 snimku.
                      * PL1 pozna opakovani jen z bitove shodneho obrazu a 30.-31.12. nenasla ve 3 behech nic, kdyz ST1 melo 2,6-7,0 promile */
#define T2P_HO 50   /* H7O (22.12.): cast 50 „HFR smoothness“ (T2P50.TXT) */
#define T2P_FX 51   /* RC6J (31.12.): cast 51 „48 fps check“ (T2P51.TXT); misto odlozene SL1 */
#define T2P_RE 52   /* CW1 (22.12.): cast 52 „REC end by PLAY / MENU“ (T2P52.TXT) */
#define T2P_MK 30    /* MK1: cast 30 „Stress keys“ (T2P30.TXT) */
#define T2P_VMS 53   /* RC6A (31.12.): cast 53 „Canon size auto“ (T2P53.TXT) */
#define T2P_N 54   /* FM1 (19.12.): + 48 Frame margin K163 (T2P48.TXT; FX1109 rezerva slotu 14 b); */   /* HB1 (18.12.): 47 HDMI 720p hist fix (T2P47.TXT; FX1091 HDG1 geometrie); */   /* CC1 (17.12.): + 46 Centre colour (T2P46.TXT); DQ1 (16.12.): + 43 Dual ISO 5.7K loop (T2P43.TXT); RP1 (16.12.): + 42 Repro 16.12. (T2P42.TXT); PY1 (14.12.): + 41 Full LL prepnuti ABAB (T2P41.TXT); PR1 (13.12.): + 40 Prechody (T2P40.TXT); FR1 (11.12.): + 39 Full RAM matrix (T2P39.TXT); RA4 (09.12.): + 38 RAM 2.46 casova osa A3 (T2P38.TXT); C8 (07.12.): + 37 C8 rady Centre 8 b ABAB (T2P37.TXT); HUF (05.12.): + 36 Smaller files ABAB (T2P36.TXT); X5R (05.12.): + 35 HDMI 1x1 REC (T2P35.TXT); CMCAT2 (02.12.): + 34 Crop mood presets (T2P34.TXT);  X5HF (02.12.): + 33 HDMI 1x1 width (T2P33.TXT);  HDF (02.12.): + 32 HDMI full (T2P32.TXT);  DIS4 (26.11.): + 31 Dual ISO (T2P31.TXT); ZBK1 (25.11.): + 30 zoom bounce ABAB kratka (S2 + S3); ZBS (24.11.): + 28 zoom bounce beh 0, 29 zoom bounce ABAB; K-H1x: + X0 na HDMI (27, T2P27.TXT); UK24: cast 27 „40p K4R provokace“ pryc (K4R konstanta, provokace v lvfix odstranena); FX721: K2a konstanta ⇒ cast K2a ABAB pryc, K4R provokace = 27 (T2P27.TXT); K4R (FX719): + 40p K4R ABAB; K-D (FX719): + 40p K-D schody (T2P27.TXT); HE1 (FX711): 40p stres HE1 (T2P26.TXT; FX710 LVF1 ABAB); E40 (FX709): 40p stres E40 (FX708 ABAB); R40F (FX707): + 40p K1 ABAB; UK40: + 40p stres 8 b (K4, T2P25.TXT; casti TR40 / B40 / G40 odstraneny);  MX2: + Matice v1.0 (T2P23.TXT), 3x3 720p HFR (T2P24.TXT);  X0F1: + X0 Full; FX633: + 4K 2.71 (T2P16.TXT); RB1: + Budget RB1 (T2P17.TXT); K-D1: + K-D1 ABAB (T2P18.TXT); PMX1: + Matice nahledu (T2P19.TXT); MH1: + More hacks ABC (T2P20.TXT); SND1/PX0: T2P21.TXT; P5X0: + PLAY X0 switch (T2P22.TXT) */
/* PY1 / PY2 (14.12.2026): pyramida (opakovany vystup developu) ve Full LL 2.46 po prepnuti [M FX1022 krok 21, FX1023 krok 25; fx991 0].
 * A = z Full z RAM do Full LL, B = Full LL 2.39 -> 2.46 (restart LV bez nahledu z RAM); 1x ABAB, opakovat volbou Rounds; radek PY1 po sekundach.
 * OW1: po kazdem okne REC 1 s => radek FX250 v LVR = okno STOP->START 16 s pred REC (rezerva zivego 1x3). */
#define PY_SET(NM, ROW, RAM) { NM, { { A_CMS, CMS(1, ROW) }, { A_CMO, CMO(5, RAM) }, { A_MODE, W_CFG }, { A_R13, RAM } } }
static const tstep_t t2p_py[] = { T2_BACK };   /* PARK4 (18.12.2026): tabulka odlozena (blok modulu u meze ERR70: HDMI program casti 24 zpet + HB1); puvodni kroky: git show fx1092:modules/lvtest/lvtest.c */
/* RP1 (16.12.2026, FX1056): CILENA CAST misto cele brany — kroky, ktere v T2 All FX1054 (ISO 12800 misto 8000, 411 / 420) selhaly, + BARVA1.
 * 3 kola (vynucena, kola usera se vrati), jedina promenna mezi koly = ISO (HUF_ISO_RND): 1. 12800 = kontrola reprodukce (cekat CHYBY jako FX1054),
 * 2. 8000 = podminka brany (cekat OK jako FX1040), 3. 3200 = reference barvy (zdvih cerne 10 / 12 b ladeny pri nizkem ISO; ISO 1600 by byl pri teze scene
 * o 3 EV tmavsi ⇒ pred REC Y < 20). ISO usera vrati hf_restore (konec i preruseni). Kroky FX1054: 19 / 21 (1x1 3.3K 16:9 REC + prehrani), 84 / 87 (Dual ISO),
 * 223 / 231 / 258 / 366 (MX2 12 / 10 b nahled za REC cerny), 242 (1x3 4.7K 2:1 mozaika po prehrani 5.1K 8 b; 2x za kolo), 156 / 157 (1x1 3K 2.35 Centre 10 b,
 * zeleny nadech); + 1x1 3.5K 2.20 10 / 9 / 8 b (FX996 [M] 1x1 Full 10 / 9 b za REC Y 0,55) a 5.7K / 3x3 vsechny bity (radky BARVA1 n >= 8 v kazdem kole). */
static const tstep_t t2p_rp[] = { T2_BACK };   /* PARK3 (17.12.2026): tabulka odlozena (blok modulu u meze ERR70; vysledek FX1056 / FX1061 hotov); puvodni kroky: git show fx1076:modules/lvtest/lvtest.c */
/* PV3 (17.12.2026, FX1066): nahled za REC ma mit stejny jas jako pred REC. FX1065 [M, 44 REC]: 1x1 14 b bez opravy 712, s opravou 1000 promile, propad pred startem REC pryc;
 * 12 / 10 / 9 b 909–946 ⇒ tabulka zvysena. Kratka kontrola konstant: nehybna scena; mimo 900–1100 promile nebo |dU|, |dV| > 5 = CHYBA (8 b jen INFO: push je na maximu). */
#define PV_R(NM, B, CFG) { NM ": PV " B " REC 4 s + kontrola", { { A_BITS, CFG }, { A_REC, 4 }, { A_CHECK, 0 } } }
static const tstep_t t2p_pv[] = { T2_BACK };   /* PARK7 (22.12.2026): tabulka odlozena (blok modulu u meze ERR70 kvuli CR1 Preview smoothness; konstanty PV3 rozhodnuty 17.12.); puvodni kroky: git show lr11:modules/lvtest/lvtest.c */
/* RZ1 (17.12.2026, FX1070): jen misto, kde Keys check FX1069 selhal (krok 17): 5.8K, lupa 10x + REC ⇒ „Raw detect error“, pamet uvolnena, 9 s cerna. ~3 min. */
#define RG7 MS("5.8K mix 7x po 200 ms", 100, 7, 20)
static const tstep_t t2p_k8[] = { T2_BACK };   /* PARK10 (22.12.2026): tabulka odlozena (blok modulu u meze ERR70 kvuli H7O / AO1; RZ1 hotovo 17.12.); puvodni kroky: git show lr12:modules/lvtest/lvtest.c */
/* KC1 (17.12.2026, FX1067): kratka kontrola klaves. FX1066 [M]: jeden stisk lupy ve 2.46 / UHD z RAM = 9,2 s cerna (kryt cekal na nahled v 1x, LV bylo v 5x), v Full LL 4,1 s;
 * kroky REC + PLAY nic nedokazovaly (klid preskocen, dalsi krok klip zastavil). CHYBA = kryt skoncil pojistkou, REC + PLAY / MENU bez klipu, LV se nevratilo. ~6 min. */
static const tstep_t t2p_kc[] = { T2_BACK };   /* PARK10 (22.12.2026): tabulka odlozena (blok modulu u meze ERR70 kvuli H7O / AO1; KC1 hotovo 17.12.); puvodni kroky: git show lr12:modules/lvtest/lvtest.c */
/* X5C (18.12.2026, FX1085): production check of the Centre preview colour during REC at 8 bit in the x5 presets (Flat x5 table + black lift +1,
 * decided by FX1080-FX1084 [M, 5 pictures]). 3.3K 2.35 and 3.5K 2.39 Centre: 14 bit reference, 8 bit twice, 14 bit reference = 8 REC, ~4 min.
 * LV 8 s after the mode switch (6 s left only 2 s evaluated = false "no LV" [M FX1084]). Measures only; the PC applies the limits (x5c_eval).
 * X0C (19.12.2026, FX1108): + X0 Centre (UHD 2.50 / 4K 2.71 / 3K 1.60, lift +1 since FX1107, measured 0 / +1 / +2 / +3 on the grey gradient)
 * and 3.3K 16:9 Full, each 14 bit ref, 8 bit twice, 14 bit ref; BARVA2 = colour by brightness third (shadows / mid / highlights). 24 REC, ~8 min. */
/* GC12 (23.12.2026, RC3A), LCD or HDMI, ~4 min: 3x3 at 8 / 9 / 10 bit with the corrected black level of the preview (mlv_lite dg_black, every frame) against
 * 14 bit, in LV and REC; the value must be gone in 1x1 and back after the return. Calibration: git show rc2y; full matrices: rc2u (LCD), rc2w (HDMI);
 * comparison with Canon: rc2x. */
#define GCM(M, R, K, V) { A_CMS, CMS(M, R) }, { A_CMO, CMO(K, V) }, { A_MODE, W_CFG }
#define GCL(NM, B) { "3x3 " NM " LV", { { A_BITS, B }, { A_WAIT, 2 }, { A_LVMEAS, 7 } } }
#define GCR(NM) { "grey: " NM " REC", { { A_REC, 3 } } }
/* GC18 (28.12.2026, RC5L): overeni barvy a jasu zivych nahledu 8 b za REC podle ISO (crop_rec pblk_c / pblk_l) proti LV pred REC (BARVA2): 1x1 Centre a 1x3 live x ISO 100-12800
 * + dalsi rezimy tychz dvou cest pri ISO 400 / 3200 / 12800. Kalibrace, ze ktere hodnoty jsou: git show rc5k:modules/lvtest/lvtest.c. */
#define GCS(NM, I, S) { NM " 8 b ISO " #I, { { A_HUF, HUF_ISO(I) }, { A_HUF, HUF_SHUT(S) }, { A_LVMEAS, 8 }, { A_REC, 3 } } }
#define GCS9(NM) GCS(NM, 72, -16), GCS(NM, 80, -16), GCS(NM, 88, -16), GCS(NM, 96, -8), GCS(NM, 104, -8), GCS(NM, 112, 0), GCS(NM, 120, 8), GCS(NM, 123, 8), GCS(NM, 128, 16)
#define GCS3(NM) GCS(NM, 88, -16), GCS(NM, 112, 0), GCS(NM, 128, 16)
#define GC1(NM, F, P) { NM ": rezim", { { A_MODE, 1 }, { A_PREV, F }, { A_MODE, W11(P) } } }
#define GC3(NM, R) { NM ": rezim", { { A_CMS, CMS(1, R) }, { A_CMO, CMO(5, 0) }, { A_MODE, W_CFG } } }
static const tstep_t t2p_cc[] = {
    { "8 bit", { { A_BITS, 1 } } },
    GC1("1x1 UHD 2.50: Centre", 0x100, 16), GCS9("1x1 UHD 2.50: Centre"), GC1("1x1 3.3K 16:9: Centre", 4, 0), GCS3("1x1 3.3K 16:9: Centre"),
    GC1("1x1 3.5K 2.39: Centre", 0x100, 3), GCS3("1x1 3.5K 2.39: Centre"),
    GC3("1x3 5.7K 2.46 LL", 0), GCS9("1x3 5.7K 2.46 LL"), GC3("1x3 2.39 live", 1), GCS3("1x3 2.39 live"),
    { "CC: ISO, cas a Crop mood usera zpet", { { A_HUF, HUF_ISO(0) }, { A_HUF, HUF_SHUT(0) }, { A_CMS, -1 } } }, T2_BACK };
/* FM1 (19.12.2026, K163): rezerva slotu mlv_lite pro prave 14 b (+15 %, FX1109). FX1106 All krok 163: 1x1 2.8K 2.35 Centre 14 b ISO 8000, svetla scena
 * => snimky 118-120 vetsi nez RAW (Canon tabulka T5: |d| 512-1023 = 15 b/px) => 3x Compression -3 => REC stop „Frames too large“.
 * FM2 (FX1110): FM1 [M FX1109] overil slot (readback 7 106 560 / 12 058 624 B, 12 b bez rezervy 10 485 760 B = predikce), ale snimky jen 671-749 promile RAW
 * (scena LCD Y 113-143) a po 1. prehrani se rezim vratil na 3.3K z menu (A_MODE W11 = docasny jako prehravac) => rezimy pres Crop mood (A_CMS),
 * ISO 12800 (raw 136 = 25600 Canon v movie neprijme: readback 128 i ve vsech behach Stress ISO) a jas pres cas: usera, +1/3, +2/3, +1 EV (HUF_SHUT zaporny).
 * Kazdy klip: REC 10 s + KONTROLA (chyb komprese = mlvl_tc[14]) + HUF slot (max snimek v promile slotu BEZ rezervy = RAW: > 1000 = snimek vetsi nez RAW,
 * drive chyba -3). 2.8K + prehrani; 3.3K bez prehrani (klip ~2,5 s do buffer full = kriterium „malo dekodu“, FX1053 / FX1054 / FX1109 stejne).
 * FM3 (FX1111): FM2 [M FX1110] 758 -> 804 promile pri casu usera -> +1 EV (~50 promile / EV), scena LCD Y 129-176 = tmava => user sviti vic; aby prepal
 * nezmensil snimky (bila plocha = levna), rada casu obousmerne: -1 / -2/3 / -1/3 EV (kratsi), cas usera, +1/3 / +2/3 / +1 EV => vrchol najde test sam. */
#define FM_REC(NM, S, K) { NM ": cas " #S " + REC 10 s + kontrola + HUF slot " #K, { { A_HUF, HUF_SHUT(S) }, { A_REC, 10 }, { A_CHECK, 0 }, { A_HUF, HUF_SLOT(K) } } }
#define FM_PLAY(NM) { NM ": prehrani noveho klipu", { { A_PLAYNEW, 0 } } }
static const tstep_t t2p_fm[] = { T2_BACK };   /* PARK15 (23.12.2026): tabulka odlozena (blok modulu u meze ERR70 kvuli GC2; K163 rozhodnuto); puvodni kroky: git show rc2o:modules/lvtest/lvtest.c */
/* RSK (22.12.2026, user: „udelej na to autotest“): „Preview smoothness“ — nahled Full z RAM 2.46 / 2.20 / 2:1 / UHD jen produkt, 4 kola s novym
 * startem LV v kazdem kroku (ztraty zavisi na case START haku a ten na fazi VD LCD po startu LV) + 4.1K 16:9 Full LL. Okno 28 s: tail + lost z A3,
 * cas START haku / RD po STOP, strida sudy / lichy snimek (~125 us = VD LCD v okne). PL1 a ztraty = BRANA. Canon 1920x1080 23.976, RAW video ON,
 * SVETLA scena, ~17 min. PREDIKCE v README buildu. */
#define T2_RSK(NM, ROW, M) T2_FR_SET(NM " Full", ROW, 1, 1), { NM ": rozjezd LV 8 s", { { A_LVMEAS, 8 } } }, { NM ": LV 28 s", { { A_RSK, 0 }, { A_LVMEAS, 28 }, { A_RSK, M } } }
#define T2_RSK4 T2_RSK("2.46", 0, 4), T2_RSK("2.20", 3, 1), T2_RSK("2:1", 4, 2), T2_RSK("UHD", 6, 3)
static const tstep_t t2p_cr[] = {
    { "podminky + 14-bit lossless + 14 b", { { A_R13, 2 }, { A_DFMT, 3 }, { A_BITS, 0 } } },
    T2_RSK4, T2_RSK4, T2_RSK4, T2_RSK4,
    T2_FR_SET("4.1K 16:9 => Full LL", 5, 1, 0), { "4.1K 16:9 Full LL: LV 28 s (PL1)", { { A_LVMEAS, 28 } } },
    { "RSK souhrn", { { A_RSK, 0x200 } } }, T2_BACK };
/* „HFR smoothness“ (22.12.2026): 3x3 720p HFR jen produkt (HP1 B), 59.94 / 48 / 50 / 45, okna 28 s; PL1 = brana (PL_GATE).
 * RS1 (31.12.): + REC s merenim nahledu po snimcich (brana RS1 = mez ST_GATE za REC).
 * HW1 (31.12.): po kratkem REC v 50 fps se nahled zastavil hned po navratu do LV (okno histogramu Canonu mimo zmenseny obraz, smycka lvfix prisla pozde)
 * => 50 fps: tatez dvojice kroku (REC 20 s, LV 28 s) + 12x REC 3 s + LV 10 s, ostatni snimkove frekvence 4x; citace haku = radek HW1.
 * Canon 1280x720 59.94, HDMI odpojene, svetla scena. ~12 min. */
#define T2_HOW(NM) { "3x3 720p " NM ": LV 28 s", { { A_LVMEAS, 28 } } }
#define T2_HOR(NM, S) { "3x3 720p " NM ": REC " #S " s, plynulost nahledu + kontrola", { { A_RECFULL, S }, { A_CHECK, 0 } } }
#define T2_HOS(NM) { "3x3 720p " NM ": REC 3 s + LV 10 s", { { A_RECFULL, 3 }, { A_LVMEAS, 10 } } }   /* 7 s dalo jen 2 hodnocene sekundy (RC6I) */
#define T2_HOS4(NM) T2_HOS(NM), T2_HOS(NM), T2_HOS(NM), T2_HOS(NM)
static const tstep_t t2p_ho[] = {
    { "3x3 720p: brana Canon 1280x720 50/60 fps + HP1 rameno A (paka 0, vychozi produktu je 1) + restart LV", { { A_V720, 0 }, { A_HP1, 0 }, { A_LVRS, 0 } } },
    { "3x3 720p: diag R59 0 (bez casovaci diagnostiky v haku)", { { A_R59, 0 } } },
    T2_HCE("50", 5), T2_HOW("50"), T2_HOR("50", 20), T2_HOW("50"), T2_HOS4("50"), T2_HOS4("50"), T2_HOS4("50"),
    T2_HCE("48", 4), T2_HOS4("48"), T2_HCE("59.94", 6), T2_HOS4("59.94"), T2_HCE("45", 3), T2_HOS4("45"), T2_BACK };
/* CW1 (22.12.2026, RC2C): konec REC s vypnutym LV — za behu REC PLAY / MENU (Canon vypne LV, wait_lv_frames se vrati hned) ⇒ posledni snimek muze byt
 * jeste v kompresi [M RC1 Stress keys krok 31: ASSERT size < max_frame_size, lv 0, zamrz]. Faze snimku pri stisku je nahodna ⇒ 30 opakovani. */
#define T2_REP MS("REC + PLAY za behu po 2,4 s", MS_RUNPLAY, 2, 240)
#define T2_REM MS("REC + MENU za behu po 2,4 s", MS_RUNMENU, 2, 240)
/* z lupy x5: rozestup 1,0-2,4 s (REC se rozjizdi ~0,9 s, stisk behem rozjezdu lvfix spolkne = krok jen bez ukonceni klavesou) */
#define T2_REZ(G) { "MS1 lupa x5 + REC + PLAY, rozestup " #G "0 ms", { { A_MASH, MW(MS_ZRUNPLAY, 3, G, 0) } } }, { "MS1 lupa x5 + REC + MENU, rozestup " #G "0 ms", { { A_MASH, MW(MS_ZRUNMENU, 3, G, 0) } } }
#define T2_REZ8 T2_REZ(100), T2_REZ(113), T2_REZ(127), T2_REZ(141), T2_REZ(156), T2_REZ(172), T2_REZ(199), T2_REZ(240)
/* T4 (26.12.2026): cast 52 „HDMI 1x1 REC“ — siroky nahled 1x1 na HDMI z vystupu LCD vetve (lvfix t4_tab, bez kopie; 2K 16:9 = sada 1641 1:1; s kopii uz jen 2K 3:2). Kazda sada Full: restart LV pres 1x3,
 * LV 8 s (radek X5F1: platno podle tabulky + brana), REC 20 s + kontrola (chyb komprese, neuplne, vynechane nahledy; radek X5F3 zapis). X0 = cast 27. Mereni A/B: git show t4w4 / hw1 / k5h1. */
#define T2_HW(NM, P) { "1x1 " NM ": T4 1x3 + LV 8 s", { { A_MODE, 1 }, { A_MODE, W11(P) }, { A_LVMEAS, 8 } } }, { "1x1 " NM ": T4 REC 20 s", { { A_RECFULL, 20 }, { A_CHECK, 0 } } }
#define T2_HWP(NM, S) { "1x1 " NM ": T4 prehrani + LV 8 s", { { A_PLAYNEW, S }, { A_LVMEAS, 8 } } }, { "1x1 " NM ": T4 ML menu + LV 8 s", { { A_MENU, 0 }, { A_LVMEAS, 8 } } }
static const tstep_t t2p_re[] = {
    { "T4: zacatek (jen s HDMI; 12 b, Preview Full)", { { A_BLK, BLK_HDMI | 1 }, { A_BITS, 4 }, { A_MODE, 1 }, { A_PREV, 3 } } }, { "T4: Preview Full i pro 3.5K", { { A_PREV, 0x103 } } },
    T2_HW("3.3K 16:9", 0), T2_HWP("3.3K 16:9", 1643), T2_HW("3.3K 2.39", 1), T2_HW("3.3K 2.35", 2), T2_HW("3.5K 2.39", 3), T2_HWP("3.5K 2.39", 1803),
    T2_HW("3.5K 2.35", 4), T2_HW("3.5K 2.20", 19), T2_HW("3K 16:9", 5), T2_HW("3K 2.39", 6), T2_HW("3K 2.35", 7), T2_HW("2.8K 16:9", 8), T2_HW("2.8K 2.39", 9), T2_HW("2.8K 2.35", 10),
    T2_HW("2.5K 16:9", 11), T2_HW("2.5K 2.39", 12), T2_HW("2.5K 2.35", 13), T2_HW("2K 16:9", 14), T2_HWP("2K 16:9", 1643), T2_HW("2K 3:2", 18),
    { "T4: konec - volby usera zpet", { { A_MODE, 0 }, { A_BLK, BLK_HDMI } } }, T2_BACK };
/* SL1 (22.12.2026, LR14): „Slot 14b ISO“ — adaptivni rezerva slotu 14 b v mlv_lite (slot_margin14: +15 % jen pri ISO > 3200 / Auto / Dual ISO / HDR,
 * jinak slot jako pred K163 = vic snimku v bufferu), prestavba jen slotu pri prechodu prahu v klidu (fullsize buffer a lvfix nedotceny, mlvl_slr) a B1
 * (ztraceny snimek = blok NULL, klip zustane prehratelny). Radek „SL1“ po kazdem REC / prechodu prahu. PL1 jen INFO (okna 1x1 bez baseline); kriterium oken 2.46 v README.
 * 1x1 pres Crop mood (A_CMS), jas casem (FM_REC). Svetla scena s detailem, ~8 min. PREDIKCE v README buildu LR14. */
/* PARK14 (23.12.2026): kroky SL1 odlozeny (adaptivni sloty rozhodnuty RC1): git show rc2l:modules/lvtest/lvtest.c */
/* RC6A (31.12.2026, user: „aby uzivatel nikdy nemusel uz delat manualne“): Canon Movie rec. size prepina produkt sam. Volba v otevrenem ML menu (A_MENU 2 = zapis volby
 * a Trash, dal uz jen crop_rec cm_cs_*), RATE (crop_qm_set v CBR_SHOOT_TASK), prehravac z 720p (klip 1x3 / 1x1 / 3x3 a galerie v 1080p, HFR klip bez prepnuti). A_CSC za
 * kazdym krokem = velikost, pocet prepnuti, zadna cekajici zmena. Zbytek = krok 39 RC5Z (lupa a hned prepnuti) a 1 serie 20 prepnuti po uprave crop_canon_size.
 * Rozhodnute serie RC5Z (91 prepnuti bez chyby [M]): git show rc5z:modules/lvtest/lvtest.c. PREDIKCE v README buildu RC6A. */
#define VMS_R(NM) { NM ": 14 b REC 5 s + kontrola + LV 8 s", { { A_BITS, 0 }, { A_RECFULL, 5 }, { A_CHECK, 0 }, { A_LVMEAS, 8 } } }
#define VMS_P(NM) { NM ": prehrani + LV 8 s", { { A_PLAYNEW, 0 }, { A_LVMEAS, 8 } } }
#define VMS_S(NM, N, H, M, ROW) { "serie " NM ": " #N "x tam a zpet + LV 8 s", { { A_VMS, VMS_SER(N, H, M, ROW) }, { A_LVMEAS, 8 } } }
#define CSM(NM, M, ROW, D) { NM ": volba v ML menu + LV 8 s", { { A_CMS, CMS(M, ROW) }, { A_MENU, 2 }, { A_CSC, CSC(D, 1) }, { A_LVMEAS, 8 } } }
#define CSS(NM, M, ROW, D, N) { NM ": SET v ML menu + LV 8 s", { { A_CMS, CMS(M, ROW) }, { A_MENU, 3 }, { A_CSC, CSC(D, N) }, { A_LVMEAS, 8 } } }   /* RC6B */
#define CSP(NM, N) { NM ": prehrani + LV 8 s", { { A_PLAYNEW, 0 }, { A_CSC, CSC(1, N) }, { A_LVMEAS, 8 } } }
static const tstep_t t2p_vms[] = {
    { "1080p 5.7K 2.46: rezim (Crop mood jako menu) + LV 8 s", { { A_CMS, CMS(1, 0) }, { A_CMO, CMO(5, 1) }, { A_MODE, W_CFG }, { A_LVMEAS, 8 } } },
    VMS_R("1080p 5.7K 2.46"), { "1080p 5.7K 2.46: stav pred prepinanim", { { A_R13, 1 }, { A_CSC, CSC(0, 15) } } },
    CSS("720p 48", 4, 1, 1, 1), VMS_R("720p 48 po SET"), CSS("720p 59.94", 4, 3, 1, 0), CSS("720p 50", 4, 2, 1, 0),   /* N = pocet prepnuti Canon velikosti; HFR -> HFR 0 */
    CSS("1080p 1x1 3.3K 16:9", 3, 0, 0, 1), CSS("720p 45", 4, 0, 1, 1), CSS("1080p 3x3 16:9", 2, 1, 0, 1), CSS("720p 48 podruhe", 4, 1, 1, 1),
    { "1080p 5.7K Full LL: SET v ML menu", { { A_CMS, CMS(1, 0) }, { A_CMO, CMO(5, 0) }, { A_MENU, 3 }, { A_CSC, CSC(0, 1) } } }, { "1080p 5.7K Full LL: zivy nahled po SET + LV 8 s", { { A_R13, 0 }, { A_LVMEAS, 8 } } },
    CSS("720p 59.94 podruhe", 4, 3, 1, 1),
    { "1080p 5.7K 2.46: SET v ML menu", { { A_CMS, CMS(1, 0) }, { A_CMO, CMO(5, 1) }, { A_MENU, 3 }, { A_CSC, CSC(0, 1) } } }, VMS_R("1080p 5.7K 2.46 po SET"), { "1080p 5.7K 2.46: Full z RAM po SET", { { A_R13, 1 } } },
    CSM("720p 59.94", 4, 3, 1), CSP("720p 59.94 (klip 5.7K)", 2), VMS_R("720p 59.94"), CSP("720p 59.94 (HFR klip)", 0),
    { "720p 59.94 (HFR klip, skok na 5.7K): prehrani + LV 8 s", { { A_PLAYNEW, 0 }, { A_GOTO, -1 }, { A_CSC, CSC(1, 2) }, { A_LVMEAS, 8 } } },
    T2_V7GL("720p 59.94"), VMS_R("720p 59.94 po galerii"),
    CSM("1080p 1x1 3.3K 16:9", 3, 0, 0), VMS_R("1080p 1x1 3.3K"),
    CSM("720p 48", 4, 1, 1), CSP("720p 48 (klip 1x1)", 2), VMS_R("720p 48"),
    { "1080p 5.7K Full LL: volba v ML menu", { { A_CMS, CMS(1, 0) }, { A_CMO, CMO(5, 0) }, { A_MENU, 2 }, { A_CSC, CSC(0, 1) } } },
    { "1080p 5.7K Full LL: zivy nahled + LV 8 s", { { A_R13, 0 }, { A_LVMEAS, 8 } } }, VMS_R("1080p 5.7K Full LL"),
    CSM("720p 50", 4, 2, 1), CSP("720p 50 (klip 5.7K)", 2),
    { "720p 50: ML menu beze zmeny + LV 8 s", { { A_MENU, 0 }, { A_CSC, CSC(1, 0) }, { A_LVMEAS, 8 } } },
    CSM("1080p 3x3 16:9", 2, 1, 0), VMS_R("1080p 3x3 16:9"),
    CSM("720p 45", 4, 0, 1), CSP("720p 45 (klip 3x3)", 2),
    { "1080p 5.7K 2.46: volba v RATE + LV 8 s", { { A_CMO, CMO(5, 1) }, { A_RATE, 0 }, { A_CSC, CSC(0, 1) }, { A_LVMEAS, 8 } } }, VMS_R("1080p 5.7K 2.46 po RATE"),
    CSM("720p 59.94 podruhe", 4, 3, 1),
    CSM("Crop mood OFF (vrati Canon 1080p)", 0, 0, 0),
    CSM("720p 48 po OFF", 4, 1, 1),
    { "720p 48: PLAY 5x po 200 ms (klip 5.7K)", { { A_MASH, MW(MODULE_KEY_PLAY, 5, 20, 0) } } },
    { "720p 48: stav po klikani + LV 8 s", { { A_CSC, CSC(1, 15) }, { A_LVMEAS, 8 } } }, VMS_R("720p 48 po klikani"),
    { "1080p 5.7K 2.46: volba v ML menu + mix 24x po 120 ms", { { A_CMS, CMS(1, 0) }, { A_MENU, 2 }, { A_MASH, MW(100, 24, 12, 0) } } },
    { "1080p 5.7K 2.46: stav po klikani + LV 8 s", { { A_CSC, CSC(0, 15) }, { A_LVMEAS, 8 } } }, VMS_R("1080p 5.7K 2.46 po klikani"),
    { "720p 59.94: lupa 5x po 100 ms a hned prepnuti + LV 8 s", { { A_MASH, MW(MODULE_KEY_PRESS_ZOOMIN, 5, 10, 1) }, { A_CMS, CMS(4, 3) }, { A_VMS, 1 }, { A_LVMEAS, 8 } } },
    VMS_R("720p 59.94 po lupe"),
    VMS_S("59.94 <-> 5.7K 2.46", 10, 3, 1, 0), VMS_P("1080p: HFR klip 59.94"),
    { "navrat: Canon velikost a rezim usera + LV 10 s", { { A_VMS, 2 }, { A_BITS, 0 }, { A_MODE, 0 }, { A_LVMEAS, 10 } } } };
/* RC6J (31.12.2026): jen mista, kde All na RC6I chyboval: 48 fps zaznam (HEAD3 zpet 0x421) 10 klipu s kontrolou, radek RAW video po SET (i Full LL), prepnuti klipu v prehravaci;
 * 50 fps 2 klipy (posun HEAD3 / HEAD4 tam zustal). LCD, HDMI odpojene, ~13 min. PREDIKCE v README buildu RC6J. */
#define FX_R(NM, S) { NM ": 14 b REC " #S " s + kontrola", { { A_BITS, 0 }, { A_RECFULL, S }, { A_CHECK, 0 } } }
#define FX_LL(NM, S) { "1080p 5.7K Full LL" NM ": SET v ML menu", { { A_CMS, CMS(1, 0) }, { A_CMO, CMO(5, 0) }, { A_MENU, 3 }, { A_CSC, CSC(0, S) } } }, { "1080p 5.7K Full LL" NM ": zivy nahled + LV 8 s", { { A_R13, 0 }, { A_LVMEAS, 8 } } }
static const tstep_t t2p_fx[] = {
    { "1080p 5.7K 2.46: rezim (Crop mood jako menu) + LV 8 s", { { A_CMS, CMS(1, 0) }, { A_CMO, CMO(5, 1) }, { A_MODE, W_CFG }, { A_LVMEAS, 8 } } }, { "1080p 5.7K 2.46: stav pred prepinanim", { { A_R13, 1 }, { A_CSC, CSC(0, 15) } } },   /* prepnuti na zacatku casti se do kroku 2 nepocita (RC6J [M] falesna CHYBA) */
    CSS("720p 48", 4, 1, 1, 1), FX_R("720p 48", 5), FX_R("720p 48", 5), FX_R("720p 48", 5), FX_R("720p 48", 5),
    CSS("720p 59.94", 4, 3, 1, 0), FX_R("720p 59.94", 5), CSS("720p 48 podruhe", 4, 1, 1, 0), FX_R("720p 48", 5), T2_V7HL("720p 48"),   /* starsi klip = 59.94 804 */
    FX_LL("", 1), CSS("720p 48 potreti", 4, 1, 1, 1), FX_R("720p 48", 5), FX_R("720p 48", 5), FX_R("720p 48", 5), FX_R("720p 48", 5), FX_R("720p 48", 30),
    FX_LL(" podruhe", 1), CSS("720p 59.94 podruhe", 4, 3, 1, 1),
    { "1080p 5.7K 2.46: SET v ML menu", { { A_CMS, CMS(1, 0) }, { A_CMO, CMO(5, 1) }, { A_MENU, 3 }, { A_CSC, CSC(0, 1) } } }, { "1080p 5.7K 2.46: Full z RAM po SET", { { A_R13, 1 } } },
    CSS("720p 50", 4, 2, 1, 1), FX_R("720p 50", 5), FX_R("720p 50", 5),
    { "navrat: Canon velikost a rezim usera + LV 10 s", { { A_VMS, 2 }, { A_BITS, 0 }, { A_MODE, 0 }, { A_LVMEAS, 10 } } } };
static const struct { const char *name; const tstep_t *st; int n; } T2P[T2P_N] = {
    { "vse (STABLE)", t2_steps, (int)COUNT(t2_steps) }, { "jen 1x3", t2p_13, (int)COUNT(t2p_13) },
    { "jen 1x1", t2p_11, (int)COUNT(t2p_11) }, { "1x3 -> 3x3 6x - ODLOZENO (PARK16)", t2p_sw, (int)COUNT(t2p_sw) }, { "jen bity (matice)", t2p_bits, (int)COUNT(t2p_bits) },
    { "rozptyl ABAB - ODLOZENO (PARK13)", t2p_var, (int)COUNT(t2p_var) }, { "REC hned po REC - ODLOZENO (PARK13)", t2p_rrn, (int)COUNT(t2p_rrn) }, { "3x3 Frame rate (23.976 / 25 / 39)", t2p_hfr, (int)COUNT(t2p_hfr) },
    { "1x1 Half - ZRUSENO", t2p_half, (int)COUNT(t2p_half) },   /* T2v19 */
    { "1x3 + bity", t2p_rchk, (int)COUNT(t2p_rchk) },   /* T2v19c */
    { "1x1 REC stop x24 - ODLOZENO (PARK16)", t2p_dg, (int)COUNT(t2p_dg) },   /* T2v23 */
    { "REC po prehravaci - ODLOZENO (PARK16)", t2p_rap, (int)COUNT(t2p_rap) },   /* T-PB6 → FX580 regrese */
    { "navic k vydani (README FX605 / FX607)", t2p_ext, (int)COUNT(t2p_ext) },   /* XT1 */
    { "Half ping-pong (sonda HZ1) - ODLOZENO (PARK1)", t2p_hz, (int)COUNT(t2p_hz) },   /* HZ1 */
    { "Half switch fast (HZ2) - ODLOZENO (PARK2)", t2p_hz2, (int)COUNT(t2p_hz2) },   /* HZ2 */
    { "X0 Full (UHD + 4K + 3K 1.60)", t2p_x0f, (int)COUNT(t2p_x0f) },   /* X0F1; X0F5: + 4K */
    { "4K 2.71 (Full 3/4 2031, Full half, Half, Centre)", t2p_x4k, (int)COUNT(t2p_x4k) },   /* FX633 */
    { "Budget RB1 (4K Full 3/4 x3, 4K Full half, 3K Full)", t2p_rb1, (int)COUNT(t2p_rb1) },   /* RB1 */
    { "K-D1 ABAB - ODLOZENO (PARK4)", t2p_kd1, (int)COUNT(t2p_kd1) },   /* K-D1 */
    { "Matice nahledu (vsechny Preview x presety, bity 14-8)", t2p_pmx, (int)COUNT(t2p_pmx) },   /* PMX1 */
    { "More hacks ABC - ODLOZENO (PARK4)", t2p_mh, (int)COUNT(t2p_mh) },   /* MH1 */
    { "4K REC + PLAY X0 (4K Full 3/4 14 b zvuk 2x, PLAY 4K + 3K)", t2p_hs, (int)COUNT(t2p_hs) },   /* PX0 (FX647; SND1 rameno pryc) */
    { "PLAY X0 prepnuti (P5: X0 Full z X0 Full / Half / Centre, 3.3K, 1x3)", t2p_px5, (int)COUNT(t2p_px5) },   /* P5X0 (FX649) */
    { "Matice v1.0 (MX2) - ODLOZENO (PARK2, kroky jsou v All)", t2p_mx2, (int)COUNT(t2p_mx2) },   /* MX2 */
    { "3x3 720p HFR", t2p_v720, (int)COUNT(t2p_v720) },   /* MX2; HFRC 02.12. (cista oprava HP1 B) */
    { "40p stres 8 b (K4) - ODLOZENO (PARK1)", t2p_k40, (int)COUNT(t2p_k40) },   /* UK40: 40p stres (K4) */
    { "40p stres HE1 (E40) - ODLOZENO (PARK1)", t2p_e40, (int)COUNT(t2p_e40) },   /* HE1 (FX711; FX709 40p stres E40) */
    { "X0 na HDMI (K-H1x: 3K / UHD / 4K Full; REC 12 b, PLAY, regrese)", t2p_x0h, (int)COUNT(t2p_x0h) },   /* K-H1x */
    { "ZBS0 zoom bounce sonda (rameno A: 100x 3x3 39 + 50x 1x3 24p + 20x Crop mood, ~12 min)", t2p_zb0, (int)COUNT(t2p_zb0) },   /* ZBS beh 0 */
    { "Stress ISO (ST1: ISO 100 - H2, 3.3K 16:9 / 1x3 RAM / 5.8K / 3x3 14 b, REC 120 s pres 4 GiB, REC + kontrola + prehrani; ~25 min)", t2p_st, (int)COUNT(t2p_st) },   /* ST1 (misto ZBS ABAB, archiv_kodu) */
    { "Stress keys 3x3 (MK1: 3x3 mix + MENU / PLAY / Q / REC / INFO / lupa, 1x3, 3.3K; Err70 regrese QREC1; ~15 min)", t2p_mk, (int)COUNT(t2p_mk) },   /* MK1 sekvence (FX1044 / FX1045 / FX1047 / FX1048) */   /* MK1 misto kopie ST1 (cislovani casti beze zmeny) */
    { "Dual ISO (DIS4: 1x3 5.7K + 3x3 39 Clean preview, Recovery ISO testu Canon ± 3 EV, REC + PLAY)", t2p_diso, (int)COUNT(t2p_diso) },   /* DIS4 */
    { "HDMI full (HDF: 5.8K / 5.7K 1.53 nahled z RAM ABAB + REC + PLAY, 1x3 7 pomeru, 3x3, 1x1 sady Full; jen s HDMI)", t2p_hdf, (int)COUNT(t2p_hdf) },   /* HDF */
    { "HDMI 1x3 width (1x3 pomery: pravy okraj, vystredeni, REC, prehrani; jen s HDMI)", t2p_x5f, (int)COUNT(t2p_x5f) },   /* W13 */
    { "Crop mood presets (CMSTYLE1)", t2p_ps, (int)COUNT(t2p_ps) },   /* CMCAT2 */
    { "HDMI 1x1 REC A/B - NAHRAZENO casti 52", t2p_x5r, (int)COUNT(t2p_x5r) },   /* X5R */
    { "Smaller files ABAB - ODLOZENO (PARK3)", t2p_huf, (int)COUNT(t2p_huf) },
    { "Centre 8 b radky za REC (37AD0 = IN-A): 2.8K / 3.3K / 3K / 2.5K / UHD / 4K / 3K 1.60 + 3.5K, LCD radky + KONTROLA; ~8 min, krytka", t2p_c8, (int)COUNT(t2p_c8) },
    { "RAM 2.46 (SV2: Full z RAM, 4 REC + sev za REC (OG5SV), okna LV, na konci Full LL, ~5 min)", t2p_ra, (int)COUNT(t2p_ra) },
    { "Full RAM matrix (FR1 + U7 + U9 + ZR1: 2.46 / 2.20 / 2:1 / UHD Full z RAM, Full LL, bity, Data format, prehravac, menu, zoom, REC po prehrani, REC hned, 60 s, C169, Dual ISO, ~21 min)", t2p_rm, (int)COUNT(t2p_rm) },
    { "Prechody (PR1 / BL2: 8 typu nahledu x rezim, ML menu, lupa, REC, prehravac, Canon MENU, restart LV; ~14 min)", t2p_pr, (int)COUNT(t2p_pr) },
    { "Full LL ABAB (PY2) - ODLOZENO (PARK4)", t2p_py, (int)COUNT(t2p_py) },
    { "Repro 16.12. (RP1) - ODLOZENO (PARK3)", t2p_rp, (int)COUNT(t2p_rp) },   /* HUF */
    { "Preview brightness (PV3: jas nahledu za REC, 1x1 3.3K Full / Half + UHD, 1x3 5.7K, bity; nehybna scena, ~8 min)", t2p_pv, (int)COUNT(t2p_pv) },
    { "Keys check (KC1: lupa 1x ve 2.46 / UHD RAM / Full LL, klikani, REC + PLAY / MENU, 5.8K + 3x3 mix; ~6 min)", t2p_kc, (int)COUNT(t2p_kc) },
    { "5.8K zoom + REC (RZ1 + RG1: lupa 10x + REC, 8x lupa / REC / lupa / REC po 200 ms, 2x mix, REC 3 s; ~4 min)", t2p_k8, (int)COUNT(t2p_k8) },
    { "Grey colour (GC18: 8 b za REC proti LV, 1x1 Centre a 1x3 live, ISO 100-12800; LCD, nehybny sedy gradient, ~10 min)", t2p_cc, (int)COUNT(t2p_cc) },
    { "HDMI 720p hist fix (HB1) - ODLOZENO (PARK5)", t2p_hg, (int)COUNT(t2p_hg) },
    { "Frame margin - ODLOZENO (PARK15)", t2p_fm, (int)COUNT(t2p_fm) },
    { "Preview smoothness (RSK: z RAM 2.46 / 2.20 / 2:1 / UHD 4x restart LV, 4.1K; PL1 brana; svetla scena, ~17 min)", t2p_cr, (int)COUNT(t2p_cr) },
    { "HFR smoothness (3x3 720p 50 / 48 / 59.94 / 45: LV, REC a navrat do LV po kratkem REC, brany PL1 / ST1 / RS1; Canon 1280x720 59.94, svetla scena, ~12 min)", t2p_ho, (int)COUNT(t2p_ho) },
    { "48 fps check (RC6J: 10 klipu 48 fps s kontrolou, radek RAW video po SET, prepnuti klipu v prehravaci, 2 klipy 50 fps; LCD, ~13 min)", t2p_fx, (int)COUNT(t2p_fx) },
    { "HDMI 1x1 REC (T4: vsech 17 sad 1x1 Full na HDMI: LV + REC 20 s, prehrani, menu; jen s HDMI, ~24 min)", t2p_re, (int)COUNT(t2p_re) },
    { "Canon size auto (RC6A: menu / RATE / prehravac si Canon 1080p <-> 720p prepnou samy, klikani, serie 20; LCD, ~20 min)", t2p_vms, (int)COUNT(t2p_vms) } };
/* RC6A (user 31.12.: „do stable dal i zbytek a bude to jeden test, misto 5ti“): „All“ = faze za sebou, kazda s vlastnim logem (T2P12, T2P53, T2SUM = brana, T2P24, T2P39, T2P30) a
 * souhrnem „ALL VERDIKT“ na konci posledni; nove prepinani velikosti hned druhe, at se chyba ukaze za ~35 min, ne za 4 h; Canon velikost si kazda faze nastavi sama (part_size, ST_ARM), usera vrati vms_restore. HDMI a test C zustavaji zvlast. */
static const uint8_t ch_list[] = { T2P_EXT, T2P_VMS, 0, T2P_V720, T2P_RM, T2P_MK };
static const char *const ch_nm[] = { "navic (T2P12)", "Canon size auto (T2P53)", "brana (T2SUM)", "720p HFR (T2P24)", "Full RAM matrix (T2P39)", "Stress keys (T2P30)" };
#define CH_N ((int)COUNT(ch_list))
static int ch_i = -1;   /* bezici faze „All“, -1 = samostatna cast */
static struct { int ok, fail, skip, v; } ch_r[COUNT(ch_list)];   /* v: 0 CHYBY, 1 neuplna, 2 s vyhradou, 3 OK */
static int t2_part = 0;   /* volba v menu, schvalne bez CONFIG (po zapnuti vzdy cele T2) */
static int t2_run = 0;    /* FX594: cast T2 bezici / posledniho behu (zachycena v t_start — jmeno logu nezavisi na menu) */
static const tstep_t t3_steps[] = {   /* T3 SD quick: ma spanning .M00 snimky? zamek ovladace SD? */
    { "REC 5 s + kontrola + prehrani noveho",       { { A_REC, 5 }, { A_CHECK, 0 }, { A_PLAYNEW, 0 } } },
    { "REC znovu 5 s + kontrola + prehrani noveho", { { A_REC, 5 }, { A_CHECK, 0 }, { A_PLAYNEW, 0 } } },
};
static struct { const char *tag; const tstep_t *st; int n; } SC[4] = { { "T0", t0_steps, (int)COUNT(t0_steps) }, { "T1", t1_steps, (int)COUNT(t1_steps) }, { "T2", t2_steps, (int)COUNT(t2_steps) }, { "T3", t3_steps, (int)COUNT(t3_steps) } };
#define SEG_MS   6000u    /* delka useku prehravani od rozjezdu proudu */
#define SEG_HL   3500u    /* T2_V7HL: prepnout, nez klip 5 s dohraje (na konci prehravac pauzuje a pauza pri prepnuti zustava = zamer; RC6I [M] krok 75 dek 0) */
#define SNAP_MS  3000u    /* snimek LCD v useku */
#define START_TO 30000u   /* start / prepnuti (vcetne zmeny rezimu LV) */
#define END_TO   30000u   /* konec sezeni + navrat LV */
#define IDLE_TO  45000u   /* prehravac pripraven (po REC ukladani + obnova FIRE) */
#define IDLE_TO_MAX 3     /* T2D1: tolik kroku po sobe bez pripraveneho prehravace ⇒ STOP (ne kaskada CHYBA) */
static int idle_to_n = 0, idle_to_first = 0;
#define IDLE_MS  2000u    /* prehravac idle tak dlouho pred akci */
#define REC_MS   5000u    /* delka zaznamu */
#define CHK_PER_TICK 12   /* T1c: hlavicek bloku MLV na tick (seek + 32 B z CF) */
#define CHK_FRAMES   48   /* T1c: kolik ruznych velikosti VIDF si pamatovat (pocitaji se vsechny) */
#define CHK_BLOCKS   4000 /* T1c: pojistka proti nekonecnemu retezu (8 s = ~190 VIDF + AUDF/ostatni, CF + SD); T2v16: dlouhy klip 60 s ≈ 1440 VIDF + AUDF */
#define MEAS_GRACE   3    /* T2: prvni sekundy okna LV se nehodnoti (prechod po REC / menu / prehravaci) */
#define FPS_MIN      20u  /* T2: sw / full (FIRE) / lcd za s pod touto hodnotou = vynechane snimky */
#define PYR_MAX      3u   /* T2: opakovana pyramida 0x13 za s nad touto hodnotou = zretelny lag (zdravy 0–1/s) */
#define MODE_TO      45000u /* T2: prepnuti rezimu LV */
#define DARK_MARGIN  300u /* T1c: RAW prum − cerna <= 300 ⇒ tmava scena, „LCD cerne“ neni chyba */
#define LCDF_MS      1000u /* T2v16: LCD bez nove kresby tak dlouho = obraz stoji (zivy obraz meni otisk kazdy snimek, ~42 ms) */
#define REC_GRACE    1500u /* T2v16: zivost nahledu za REC az od teto doby po startu REC (rozjezd zaznamu) */
#define REC_MB_S     110   /* T2v16: odhad datoveho toku 3.3K 2.39 14 b (MB/s) ⇒ volne misto pro dlouhy REC */
#define SNAP_W 360u
#define SNAP_H 240u
#define SNAP_SZ (SNAP_W * SNAP_H * 2u)

static int t2_from = 0, t2_to = 0;   /* RNG1: rozsah kroku T2 (0 = od zacatku / do konce), po 1 (rychle po 10), schvalne bez CONFIG */
static int t2_rng = 0, t2_rs = 0, t2_re = 0, t2_rlog = 0;   /* RNG1: beh s rozsahem, index startu (zacatek bloku) a konce, radek ROZSAH zapsan */
static int t2_zpre[4], t2_zpn = 0, t2_zpi = 0;   /* ZBR1: ZBS cast s rozsahem — pripravne kroky (indexy) pred t2_rs, jejich pocet, pozice; jinde t2_zpn 0 */
static int t0_rounds = 1;   /* RND1: schvalne bez CONFIG — po zapnuti vzdy 1, zmena jen pro dany beh (jako t2_part); driv CONFIG_INT vychozi 2 */

enum { ST_OFF = 0, ST_ARM, ST_SCAN, ST_STEP, ST_IDLE_WAIT, ST_WAIT_STREAM, ST_RUN, ST_WAIT_END, ST_REC_ON, ST_REC_RUN, ST_REC_OFF, ST_CHECK, ST_MODE, ST_MEAS, ST_MENU, ST_FIN, ST_DONE, ST_BITS, ST_HZW, ST_ZBS, ST_R13, ST_ZM, ST_KEYW, ST_MASH, ST_GAL };   /* ZBS: zoom bounce stres (zbs_tick) */   /* T2v16: ST_FIN = cekat na vysledek zaseku lvfix, pak verdikt */
static volatile int st = ST_OFF;
static int sc = 0;                       /* scenar (SC) */
static uint32_t st_t = 0, seg_t = 0, idle_since = 0, rec_t = 0, rec_dt = 0, rec_ms = REC_MS, rec_len = 0;   /* rec_len = zmerena delka posledniho REC (ms) */
static uint32_t rn_on = 0, rn_t = 0, rn_n = 0, rn_neat = 0, rn_neat0 = 0, rrs_logged = 0;   /* RR1: A_RECNOW bezi, posledni stisk, stisku, spolknuto lvfixem pri poslednim / 1. stisku; posledni RRS1 */
static int round_i = 0, step_i = 0, act_i = 0, seg_i = 0, scan_i = 0, scan_n = 0, step_bad = 0;
static int step_bad2 = 0;   /* MZ1/LZ1 (01.12.): druhe slovo priznaku CHYBA (bity step_bad jsou plne, F_N 32) — F2_* u reasons2() */
static char cat_name_clip[NCAT][16];     /* nejnovejsi klip kazdeho typu (jmeno; index se po REC posune ⇒ hledat podle jmena) */
static struct lvplay_tclip cat_info[NCAT];
static char rec_prev[16];                /* nejnovejsi klip pred REC */
static int rec_sbf = 0;   /* BF2 (U9): A_REC skoncil sam — buffer full rozhodne ST_REC_OFF po STOPPED */
static int rec_full = 0, rf_self = 0, rf_str = 0, rf_strd = 0, blk_skip = 0, n_skip_api = 0, cur_w = 0, sd_abort_keep = 0;   /* XT1: REC je A_RECFULL / zastavil se sam / mereni pruhu (hotovo); blok bez API; VYNECHANO bez API; posledni A_MODE; ochrana karty do 2. faze All */
static uint32_t fl_boot = 0;   /* XT1: zapisu logu lvtest od zapnuti */
static int n_ok = 0, n_fail = 0, n_skip = 0, n_warn = 0, step_warn = 0, n_fail_lr = 0;   /* HFR60: n_fail_lr = kroky s CHYBOU bez prehravani (LV / REC) — brana A_GATE */   /* T2v16: n_warn = kroku OK s varovanim */
static char t0_stat[64] = "idle";
static struct lvplay_tstat s0, s1;
static uint8_t *snap[3]; static int snap_have[3]; static uint32_t snap_mf = 0;   /* FX709: snap_mf = porizeni bez bufferu (malloc selhal) */
/* T2v13 (krok 11 „LCD stoji“ 4/5 behu i pri videu [M FX336]): zdroj snimku (get_yuv422_vram) vs buffer, ktery Canon prave zobrazuje (0x24758 → +4)
 * ⇒ meni-li Canon zobrazovany buffer, ale snimky jsou stejne = cteme stary buffer (artefakt testu); nemeni-li ho = displej opravdu stoji. Jen cteni. */
static uint32_t snap_va[3], snap_da[3], ms_dlast = 0, ms_dchg = 0;
extern int hdmi_code;
static uint32_t disp_addr(void) { const uint32_t p = MEM(0x24758u + (hdmi_code >= 5 ? 4u : 0u)); return p ? MEM(p + 4u) : 0u; }
static int seg_px = 0;   /* P5X0: sada 1x1 ocekavana pri rozjezdu proudu (A_PLAYNEW c; 0 = bez kontroly) */
static int seg_n = 0, seg_pfile[3], seg_bad[3], seg_want = -1; static char seg_line[3][320]; static struct lvplay_tclip seg_clip[3];
static const char *const SEG[3] = { "A", "B", "C" };
/* T1c: kontrola klipu ze souboru (bez prehravani): retez bloku MLV, u VIDF velikost dat = blockSize − 32 − frameSpace */
static uint64_t chk_off = 0, chk_rdbase = 0;   /* FX643: 64 b — uint32 pretekl na 4 GiB (FX642: 4 klipy 60 s „vadny blok“ presne na 2^32) */
static uint32_t chk_nnull = 0; static char chk_last[5];   /* FX643: bloku NULL v .MLV (mlv_lite deleni na 4 GiB), posledni typ bloku */
static FILE *chk_f = 0; static uint32_t chk_blocks = 0, chk_n = 0, chk_nA = 0, chk_min = 0, chk_max = 0, chk_fnmin = 0, chk_fnmax = 0, chk_sizes[CHK_FRAMES];
static int chk_distinct = 0, chk_err = 0, chk_fid = 0, chk_berr = 0; static struct lvplay_tclip chk_clip;   /* chk_fid 0 = A .MLV (CF), 1 = B .M00 (SD) */
/* T2v16: opakovany snimek = dalsi cislo se stejnou velikosti A stejnymi 64 B ze stredu komprimovanych dat (velikosti VIDF jsou zarovnane —
 * FX343 [M] 51 snimku jen 3 ruzne velikosti ⇒ samotna velikost nestaci); ruzne snimky (video pred fotakem, sum) se v datech LJ92 lisi */
static uint32_t chk_dup = 0, chk_pfn = 0, chk_psz = 0, chk_ph = 0;
/* KONTROLA parita (FX821, INFO; A_ANALYZA §6 bod 8: FX818 k19 b0 stale 1 875 392 B, b1 vse 448 B ⇒ „opakovanych 0“, sousedni snimky jsou ruzne):
 * na paritu cisla snimku: snimku, velikost = snimek o 2 drive, nejdelsi rada takovych za sebou, posledni velikost; rada >= PQ_RUN = „zmrazena parita“ (jen text) */
#define PQ_RUN 8u
static uint32_t chk_qfn[2], chk_qsz[2], chk_qn[2], chk_qeq[2], chk_qrun[2], chk_qmax[2];
/* T2v21 (FX557, T2 All 08.11. [M] krok 83: 1 opakovany snimek bez cisla a casu v logu): VIDF timestamp (us od startu klipu, dolnich 32 b) — dt sousednich cisel min/max
 * a u prvnich 2 opakovanych cislo snimku + dt k predchozimu (dvojity vsync ⇒ dt << 1/fps; stara data pri pravidelnem vsyncu ⇒ dt ≈ 1/fps) */
static uint32_t chk_pts = 0, chk_dtn = 0, chk_dtmin = 0, chk_dtmax = 0, chk_dfn[2], chk_ddt[2];
static uint32_t chk_fps = 0, chk_rw = 0, chk_rh = 0; static int32_t chk_bpp = 0;
static int hm_cw = 0, hm_ch = 0, hm_ok = 0;   /* HFRM: rozmer posledniho zkontrolovaneho klipu (A_CHECK) a zda kontrola probehla bez chyby cteni */   /* MX2: MLVI fps ×1000, RAWI xRes / yRes / bits_per_pixel */
static int32_t chk_blk = -1;   /* CERNA (FX822): RAWI raw_info.black_level (+48) klipu ze souboru, -1 = RAWI nenalezen */
static int rec_ed = 0, rec_ew = 0, rec_eh = 0;   /* MX2: ocekavane rozmery zaznamu pri startu REC (crop_mood_rec_dims) */
static int ms_fps = 0;   /* MX2: fps rezimu pri startu okna LV (prah sw/s) */
#define BAT_MIN 12   /* MX2: baterie pod 12 % ⇒ cisty konec testu (pravidlo 3: zadne vybiti uprostred zapisu) */
/* T2v22 (FX558, Clip scan [M] 08.11.: krok 83 = FALESNY POPLACH — snimek 6 vs 5 v M08-1744 stejna velikost + stejnych 64 B uprostred, cela data
 * se lisi (0 z 91 bloku, 676 656 z 737 648 slov); ~8 % slov shodnych i u bezneho paru = plocha mista tmave 8 b sceny) ⇒ kandidat ze stredu se potvrdi
 * 8 okny (cs_win8 v cscan_core.c, PC test): CHYBA jen pri >= 2 neplochych shodnych oknech (8 z 8 = opakovany, mene = castecne stara data) */
static uint64_t chk_poff = 0; static uint32_t chk_cand = 0, chk_cpart = 0; static int32_t chk_dw8[2], chk_dinf[2];
static uint32_t chk_h4[2], chk_h4fn[2], chk_h4n = 0; static uint8_t chk_h4b[4096] __attribute__((aligned(64)));   /* FX901: hash prvnich 4 KiB dat 2 snimku (1. a >= 10 dal) — stejne velikosti != prazdny klip, kdyz se data lisi */
static int cs_win8(void *f, int (*rd)(void *, uint32_t, void *, uint32_t), uint32_t oa, uint32_t ob, uint32_t sz, int *inf);   /* cscan_core.c (vlozeno nize) */
static int chk_rdw(void *f, uint32_t off, void *dst, uint32_t n)   /* cteni pro cs_win8 v T2 KONTROLE (bez stavu Clip scanu) */
{
    const int64_t o = (int64_t)(chk_rdbase + off);   /* FX643: cs_win8 (32 b) dostava offsety relativne k chk_rdbase */
    return FIO_SeekSkipFile((FILE *)f, o, SEEK_SET) == o && FIO_ReadFile((FILE *)f, dst, n) == (int)n;
}
/* T2: okno mereni LV (lv_sec) */
static uint32_t ms_k0 = 0, ms_t0 = 0, ms_len = 0; static const char *ms_ctx = "";
/* T2f: ochrana karty */
static int cfg_span = -1;    /* raw.card_spanning z ML/SETTINGS/mlv_lite.cfg (-1 = necteno) */
static int sd_abort = 0;     /* SD cast klipu chybela / REC selhal ⇒ dalsi kroky s REC vynechat */
static int hp1_rec_block = 0;   /* FX833: LCD stal v HP1 B ⇒ REC kroky jen do navratu ramene A (A_HP1 0) vynechat (ERR70 FX808/FX809 = REC v tom stavu + restart) */
static int cf_full = 0; static char cf_full_nm[16];   /* SP1: posledni KONTROLA — CF cast uplna (cisla 0..N bez mezer, mlv_lite <= N + 2 [M FX685 5/5]) ⇒ prazdna .M00 = CF stihl vse */
extern const char * __attribute__((weak)) crop_mood_p11_name(int i);   /* T2v8: crop_rec — jmeno presetu 1x1 (mimo rozsah „1x1“) */
extern int __attribute__((weak)) crop_x5_w;                             /* T2v10: crop_rec — aplikovana sada nahledu 1x1 (jen log) */
extern int __attribute__((weak)) crop_preset_index;                    /* MX2: crop_rec — efektivni preset (log) */
extern volatile uint32_t __attribute__((weak)) mlvl_bits[5];           /* MX2: mlv_lite pri startu REC — [0] BPP, [1] BPP_D, [2] bitdepth crop_rec (analog) */
extern int GetBatteryLevel(void);                                       /* MX2: jadro battery.c (obnova 1× za 10 s) */
extern int fps_get_current_x1000(void);                                  /* MX2: jadro fps.c — fps bezicich casovacu (prah LV, delka REC) */
extern volatile uint32_t __attribute__((weak)) lvfix_pwr_ev;            /* T2v11: lvfix — vypinac ⇒ ani OSD (pravidlo 1) */
extern volatile uint32_t __attribute__((weak)) mlvl_fn[4];   /* NM1: mlv_lite jmena klipu — [0] pismennych, [1] odmitnuto, [2] prob posledniho, [3] pismenne jmeno posledniho (AA = 1) */
extern volatile uint32_t __attribute__((weak)) mlvl_tc[16];             /* T2v12: mlv_lite — [14] chyb komprese za REC klipu (nuluje PREPARING) */
extern volatile int __attribute__((weak)) crop_h1_cur;     /* T2v14: crop_rec F1 — HEAD1 (VD) aktualni posun = rameno ABAB (FX340: po minutach) */
#include "../crop_rec/crop_rec_tapi.h"
extern const struct crop_tapi *crop_get_tapi(int ver) __attribute__((weak));   /* FM1: T2 rozhrani crop_rec (verzovane) */
static const struct crop_tapi *ct_get(void) { static const struct crop_tapi *t = 0; if (!t && &crop_get_tapi) t = crop_get_tapi(CROP_TAPI_VER); return t; }
#define CT ct_get()   /* 0 = crop_rec bez API / jina verze ⇒ dotcene kroky jako drive bez weak exportu */
extern int display_is_on(void);
extern int GetSizeOfMaxRegion(int *max_region);   /* FX594: Canon (stubs.S) — nejvetsi souvisly blok AllocateMemory (index prehravace pv_* chtel 208 kB souvisle) */
static int am_max(void) { int mx = 0; return GetSizeOfMaxRegion(&mx) ? -1 : mx; }
extern void __attribute__((weak)) crop_mood_bitset(int cfg);   /* T2v17: crop_rec — Bit depth jako menu (plati od dalsiho REC) */
extern int __attribute__((weak)) crop_mood_hfr(int cfg);     /* crop_rec: 0 cil fps×1000, 2 A<<16|B */
static int t2_fr = -1;   /* posledni A_FR (radek), log v ST_MODE */
static int t2_prev = -1;   /* T2v19: posledni A_PREV, kontrola sady v ST_MODE */
extern int __attribute__((weak)) crop_mood_bitget(void);
extern volatile uint32_t __attribute__((weak)) crop_ad0_n[3];   /* AD0 (FX938): crop_rec 37AD0 = IN-A (lists / replaced / direct) */
extern volatile uint32_t __attribute__((weak)) lvfix_hf5[6];     /* x5 Hivshd H: seen / replaced / Canon medians even + odd / mode of the last build / builds (lvfix) */
extern volatile uint32_t __attribute__((weak)) crop_pblk_bk[2], crop_pblk_gv, crop_pblk_rv;   /* last G / R black value written by crop_rec during REC (readback) */
static int bd_user = -1;   /* T2v17: Bit depth usera pred testem (vrati se na konci i pri preruseni) */
static const char *const bd_nm[5] = { "14 b", "8 b", "9 b", "10 b", "12 b" };
static void bits_restore(void) { if (bd_user >= 0 && &crop_mood_bitset) { crop_mood_bitset(bd_user); bd_user = -1; } }
static int mh_have = 0, mh_user = 0;   /* MH1: More hacks usera pred 1. A_MHACK (vrati se na konci i pri preruseni) */
static void mh_restore(void) { if (mh_have) { menu_set_value_from_script("RAW video", "More hacks", mh_user); mh_have = 0; } }
extern volatile uint32_t __attribute__((weak)) mlvl_slr[4];   /* SL1: mlv_lite [0] prestaveb jen slotu, [1] celych, [2] max_frame_size B, [3] rezerva14 | raw ISO << 8 */
extern int mlvl_huff __attribute__((weak));   /* HUF: mlv_lite Smaller files (raw.smaller_files) - readback paky */
static int hf_have = 0, hf_user = 0;           /* HUF: Smaller files usera pred 1. A_HUF (vrati se na konci i pri preruseni) */
static uint32_t hf_s[HUF_NS][18];              /* HUF: sloty klipu: volba, tabulka, duvod, odhad promile, snimku, souctu KiB, max B, konec, platny, pixelu klipu, slot b/px x100, raw ISO,
                                                * FX902: rezim, rozhodnuti, zmen, nouzove, tabulka na konci, max us */
static int hf_iso_have = 0, hf_iso_user = 0;   /* HUF: ISO usera pred HUF_ISO (vrati se HUF_ISO(0) / na konci / pri preruseni) */
static int hf_sh_have = 0, hf_sh_user = 0;     /* HUF (FX901): cas usera pred HUF_SHUT (vrati se HUF_SHUT(0) / na konci / pri preruseni) */
static void t0_log(const char *fmt, ...);   /* RD3: hf_restore loguje readback ISO */
extern void EngDrvOutLV(uint32_t reg, uint32_t val);
static void hf_restore(void) { if (hf_have) { menu_set_value_from_script("RAW video", "Smaller files", hf_user); hf_have = 0; }
                               if (hf_iso_have) { lens_set_rawiso(hf_iso_user); hf_iso_have = 0; t0_log("   ISO usera zpet: raw %d, readback %d%s\n", hf_iso_user, (int)lens_info.raw_iso, (int)lens_info.raw_iso == hf_iso_user ? "" : " ⇒ NEVRACENO (readback muze byt o tik pozde)"); }
                               if (hf_sh_have) { lens_set_rawshutter(hf_sh_user); hf_sh_have = 0; } }
static int df_have = 0, df_user = 0;   /* FR1: RAW video > Data format usera pred 1. A_DFMT (vrati se na konci i pri preruseni) */
static void df_restore(void) { if (df_have) { menu_set_value_from_script("RAW video", "Data format", df_user); df_have = 0; } }
static int r13_want = 0;               /* FR1: A_R13 ocekavany stav (1 Full z RAM, 0 Full LL) */
#define R13_TO 4000u                   /* FR1: mez od konce prepnuti do ocekavaneho stavu + 1. snimku z RAM (overlay) */
#define ZM_HOLD 3000u                  /* ZR1: zoom 10x drzen 3 s (jako pulstisk) */
#define ZM_TO 10000u                   /* ZR1: mez od navratu na x1 do 1. snimku z RAM + konce overlaye */
static uint32_t zm_t0 = 0, zm_tr = 0, zm_t1 = 0, zm_cv0 = 0, zm_cv1 = 0, zm_ram = 0, zm_nk = 0, zm_zds = 0;
static int zm_want = 0, zm_ph = 0;
/* T2F S4: Dual ISO jako menu (crop_rec crop_qm_diso: k < 0 cist, −1 = dual_iso.mo nenacten); volba usera pred 1. A_DISO se vrati na konci i pri preruseni */
extern int __attribute__((weak)) crop_qm_diso(int k);
extern volatile int crop_ps_off __attribute__((weak));   /* PSFIX (FX765): radek PowerSave OFF posledniho seznamu rezimu (crop_rec, jen cteni) */
#include "../crop_rec/crop_diag.h"   /* crop_rec: crop_mood_prev (Preview usera), DIS1 crop_diso_seen / n1 / nd = makra nad crop_get_diag() */
static int diso_user = -2, diso_on = 0; static int32_t diso_n1r = 0, diso_ndr = 0;   /* −2 = nemeneno; diso_on = test zapnul Dual ISO (radek za REC); citace pri startu REC */
static int diso_get(void) { return &crop_qm_diso ? crop_qm_diso(-1) : -1; }
/* DIS4 (26.11.): Recovery ISO usera = hodnota menu Expo > Dual ISO > Recovery ISO (−12..−1 relativne, 0..6 = ISO 100..6400) — presny navrat i relativni volby;
 * test pise jen hodnotu menu, dual_iso.mo ji prevezme sam ve svem CBR (podpis isoless_refresh) — zadny refresh z ulohy lvtest */
static int diso_riso_user = 0, diso_riso_have = 0;
static void diso_riso_restore(void) { if (diso_riso_have) { menu_set_value_from_script("Dual ISO", "Recovery ISO", diso_riso_user); diso_riso_have = 0; } }
static void t0_log(const char *fmt, ...);
static void diso_restore(void)   /* UK27 (27.11.): readback navratu do logu (T2P31 fx765 vracel Dual ISO usera bez dukazu, pravidlo 14) */
{
    const int rh = diso_riso_have, rw = diso_riso_user; diso_riso_restore();
    if (rh) { const int r = menu_get_value_from_script("Dual ISO", "Recovery ISO"); t0_log("   Dual ISO Recovery ISO usera %d vraceno, readback %d%s\n", rw, r, r == rw ? "" : " => NEVRACENO"); }
    if (diso_user >= 0 && &crop_qm_diso) { const int w = diso_user; crop_qm_diso(w); const int r = diso_get(); t0_log("   Dual ISO usera %d vraceno, readback %d%s\n", w, r, r == w ? "" : " => NEVRACENO"); }
    diso_user = -2; diso_on = 0;
}
/* T2F S5: HDMI preview usera (pred 1. A_HDMI), vrati se na konci i pri preruseni */
extern int __attribute__((weak)) crop_mood_hdmi2(void);   /* crop_rec: cm_hdmi2 (0 Native, 1 Same as LCD, 2 Fill width) */
static int hd_user = -2;
static int hd_get(void) { const int v = menu_get_value_from_script("External monitor", "HDMI preview"); return (v >= 0 && v <= 2) ? v : -1; }   /* INT_MIN = polozka nenalezena */
static void hd_restore(void) { if (hd_user >= 0) menu_set_value_from_script("External monitor", "HDMI preview", hd_user); hd_user = -2; }
static int n_skip_blk = 0, blk_off = 0;   /* T2F S4/S5: VYNECHANO v bloku s nesplnenou podminkou; bezici vynechany blok (BLK_*) */
static const char *blk_nm(int b) { return b == BLK_DISO ? "Dual ISO" : b == BLK_HDMI ? "HDMI" : "?"; }
static const char *blk_cond(int b)   /* NULL = podminka splnena, jinak duvod VYNECHANO */
{
    static char w[64];
    if (b == BLK_DISO) { if (diso_get() >= 0) return 0; snprintf(w, sizeof(w), "dual_iso.mo nenacten (Modules)"); return w; }
    if (b == BLK_HDMI) { if (hdmi_code >= 5) return 0; snprintf(w, sizeof(w), "HDMI neni pripojene (hdmi_code %d)", hdmi_code); return w; }
    return "neznamy blok";
}
extern volatile uint32_t __attribute__((weak)) crop_zb[6];   /* ZB1 (FX708): crop_rec — vysledek posledniho zoom bounce (pasivne) */
static int t40_arm = -1, t40_n, t40_bad, t40_lag, t40_hv, t40_c4, t40_prev_bad = 0;   /* 40p souhrn (A_ARM zapne); t40_prev_bad pro A_IFOK */
static const char *t40_lbl = "?";   /* 40p souhrn: popis casti */
static uint32_t step_pyr10 = 0;   /* 40p souhrn: nejvyssi prumer pyramidy ×10 z LV mereni v kroku (tezky zasek = >= 50 = 5/s; FX688 mirne max 1,5, brana zasek 11,2 / 41,2) */
/* MH1: tik VD Canonu pro AEWB / lvface (ROM 5D3 1.2.3 [R]): tabulka RegisterVDInterruptCBR FF33FB4C = 0x56734, 5 × { cb, arg }; handle v MEM(0x292B0 + 0x1C) (AEWB)
 * a MEM(0x25F94 + 0x10) (lvface); UnregisterVDInterruptCBR FF33FBE0 nuluje cb ⇒ 1 registrovan, 0 odregistrovan, −1 handle mimo tabulku. Jen cteni RAM. */
#define VDT_BASE 0x56734u
static int vd_reg(uint32_t hp) { const uint32_t h = *(volatile uint32_t *)hp; return (h >= VDT_BASE && h < VDT_BASE + 5u * 8u && !((h - VDT_BASE) & 7u)) ? (*(volatile uint32_t *)h != 0u) : -1; }
#define VD_AEWB 0x292CCu   /* 0x292B0 + 0x1C */
#define VD_FACE 0x25FA4u   /* 0x25F94 + 0x10 */
static int rf_vd[3][2] = { { -2, -2 }, { -2, -2 }, { -2, -2 } }, rf_vdd = 0;   /* MH1: pred REC / za REC (3 s) / po REC; −2 nemereno */
extern int __attribute__((weak)) lvdbg_tk2_clip(int32_t *o, int n);   /* TK2 (lvdbg): CPU po ulohach za REC posledniho klipu */
extern int __attribute__((weak)) lvdbg_tk2_set(int on);
extern volatile uint32_t __attribute__((weak)) lvdbg_con_req;   /* RECF1 (FX813): zadost o snimek konzole ML do CONSOLE.TXT (lvdbg con_step, mimo REC) */   /* FX643: TK2 jen na dobu testu (vychozi VYP) */
static int tk2_prev_en = -1;   /* stav TK2 pred testem (−1 = nemeneno) */
static void tk2_restore(void) { if (tk2_prev_en >= 0 && &lvdbg_tk2_set) lvdbg_tk2_set(tk2_prev_en); tk2_prev_en = -1; }
/* ZBS (24.11.): zoom bounce stres — sonda ZB2 v kitu (souhrn lvdbg_zb2_stat), brana ZB3 a bounce TEST v lvfix (exporty weak), stav casti (popis u zbs_tick) */
#include "../lvfix/lvfix_zb.h"
extern int __attribute__((weak)) lvdbg_zb2_stat(uint32_t *o, int n);    /* ZB2 (lvdbg): souhrn sondy (lvfix_zb.h ZS_*) */
extern int __attribute__((weak)) lvfix_zbs_bounce(uint32_t why);        /* ZBS (lvfix): bounce zdroje TEST pres arbitr lvg_bounce */
extern volatile uint32_t __attribute__((weak)) lvfix_zb[ZB_N];          /* ZB3 (lvfix): citace brany a bounce (lvfix_api.h ZB_*) */
extern volatile int __attribute__((weak)) lvfix_zb_gate, lvfix_lvg_stress;   /* ZB3: od FX884 konstanta (export chybi = 1, rameno A ZBS nejde); test-only stres */
void PauseLiveView(void); int ResumeLiveView(void);   /* ZB4 obnova (jen mereni v teto casti) */
static int zb_used = 0, zb_n = 0, zb_i = 0, zb_arm = 0, zb_sec = 0, zb_blk = 0, zb_cr = 0, zb_ph = 0, zb_refuse = 0, zb_recfail = 0;
static int zb_b6804 = 0, zb_blcd = 0, zb_bds = 0, zb_bh = 0, zb_brok = 0, zb_brf = 0, zb_bfail = 0;   /* blok: 6804 jiny, LCD stoji, ds != 1, hybridu, obnova ok / fail, blok neprobehl */
static uint32_t zb_t0 = 0, zb_tw = 0, zb_ref = 0, zb_x1 = 0, zb_h1 = 0, zb_hs = 0, zb_tr = 0, zb_tblk = 0, zb_k[ZS_NN], zb_l[ZB_N];   /* casy; posledni snimek souhrnu kitu / lvfix */
static int zs_b[4][2], zs_h[4][2], zs_n3[4][2], zs_pre[4][2], zs_rok = 0, zs_rfail = 0, zs_bt = 0, zs_ht = 0, zs_gok = 0, zs_gto = 0, zs_gmax = 0;   /* souhrn casti [sekce][rameno] */
/* ZBL1 (25.11. [M] T2P28 fx740: 9× F_LCDFRZ jen v S3 s cilem 1x3 — okno zivosti +2,8..+3,3 s po bounce padalo do prechodu pod krytem lvfix, kde LCD stoji
 * zamerne): S3 okno zacina az prvnim tikem s LV pripravenym a bez krytu (zb_krdy), nejdriv +2,8 s. Souhrn konce prechodu [0 jiny cil, 1 FIRE 1x3]:
 * pocet, posledni, max ms po bounce; zl_late = kryt / LV nehotovo do 8 s (= CHYBA LCD). */
static uint32_t zb_krdy = 0, zl_n[2], zl_last[2], zl_max[2], zl_late = 0;
static int hp1_orig = 1;   /* FX850: lvfix_hp1_on pred prvni zmenou testem (vychozi produktu 1) */
static int okn_have = 0;   /* OKNO: snapshot of the window counters exists (part 32) */
static void zbs_restore(void); static void zbs_verdict(void); static void ac7_restore(void);  static void r5l_stop(void); static void hp1_restore(void);
static void hfrc_restore(void);   /* HFRC (02.12.) */
/* ES720 (FX831, konstanta od FX835): za REC v Canon 720p HFR zbrojit ch4 na 720p STOP; lvfix_es720[20] = citace klipu (vyznam u definice v lvfix.c) */
extern volatile uint32_t __attribute__((weak)) lvfix_es720[20];
static uint32_t es7_r15 = 0;
/* SLW720 (FX835, konstanta od 02.12.): v LV Canon 720p HFR nikdy neprezbrojit bezici ch4 (tece ⇒ slurp ML vynechat, stoji ⇒ abort); lvfix_s720[8] kumulativne */
/* HFRC (02.12.): diag lvfix_r59_on (cas 720p START listu + cena HP1 rov haku); konstanty HP1F (lvfix) a RS7 (crop_rec) jen citace
 * lvfix_hp1f[16] / crop_rs7[8] (vyznam u definice: lvfix.c HP1F, crop_rec.c RS7). */
extern volatile int __attribute__((weak)) lvfix_r59_on;

/* RA4 (09.12.): casova osa lvfix A3 (2.46 23.976): reset, 16 citacu, ring 64 snimku x 8 u16 (r0 rsl tin trd trde tsl tc fl|nc<<8; vyznam u A3 v lvfix.c) */
extern void __attribute__((weak)) lvfix_a3_reset(void);
extern void __attribute__((weak)) lvfix_a3_stat(uint32_t *o);
extern uint32_t __attribute__((weak)) lvfix_a3_ring(uint16_t *o);
extern void __attribute__((weak)) lvfix_a3_hist(uint32_t *o);   /* RA7: A3H 48 slov */
extern void __attribute__((weak)) lvfix_og2pf_stat(uint32_t *o);
extern void __attribute__((weak)) lvfix_og2pf_reset(void);
extern void __attribute__((weak)) lvfix_og5rs_stat(uint32_t *o);   /* RA15: citace paky og5rs */
extern void __attribute__((weak)) lvfix_og12_stat(uint32_t *o);   /* RA35: 45 slov, RA36: 78 slov */
extern void __attribute__((weak)) lvfix_og14_stat(uint32_t *o);   /* RA37: 10 slov */
static int ra_lvwin = 0;   /* RA35 / RA36: posledni reset A3 = okno LV (0), ne REC (11) => souhrn jen z oken LV */
extern volatile uint32_t __attribute__((weak)) lvfix_a3d;   /* RA31 paka: rozpad startu RD po snimcich */
extern volatile uint32_t __attribute__((weak)) lvfix_og2dbc[12];   /* D2 citace (popis v lvfix.c u lvfix_og2db) */
extern void __attribute__((weak)) lvfix_a3d_ring(uint16_t *o);
extern void __attribute__((weak)) lvfix_a3_rec(uint32_t *o);
extern void __attribute__((weak)) lvfix_a3_recmode(uint32_t on);
extern void __attribute__((weak)) lvfix_og2c_stat(uint32_t *o);
extern void __attribute__((weak)) lvfix_og2c_reset(void);
extern void __attribute__((weak)) lvfix_og5_last(uint32_t *o);
extern void __attribute__((weak)) lvfix_og5_hist(uint32_t *o);   /* RA9: T_c / start komprese za posledni klip (32 slov) */
extern void __attribute__((weak)) lvfix_og5sv(uint32_t *o);      /* SV1: sev nahledu z RAM za REC (2.46 stred) za posledni klip, 12 slov */
extern void __attribute__((weak)) lvfix_og5_x(uint32_t *o);      /* RA9: rozsirene citace OG5 za posledni klip (22 slov od RA10) */
#define A3V(x) ((x) == 0xFFFFu ? -1 : (int)(x))
static uint16_t a3d_rg[64 * 4];   /* RA31: kopie A3D (512 B static) */
static uint16_t a3_rg[64 * 8];   /* kopie ringu (1 kB static, zasobnik rl_task je maly) */
extern volatile uint32_t __attribute__((weak)) lvfix_hp1f[16], crop_rs7[8], display_on_c[2];
extern int __attribute__((weak)) crop_canon_size(int k);   /* RC5Y: crop_rec — Canon Movie rec. size z modulu */
extern volatile uint32_t __attribute__((weak)) crop_cvm[10];
static int vms_user = -1;   /* RC5Y: Canon velikost (kind) usera pred casti 53 */
static int vms_try = 0; static uint32_t vms_t = 0;   /* RC6C: preruseni z otevreneho menu / bez LV = „ted ne“ (-2) => znovu z ticku po testu (vms_late) */
extern volatile int __attribute__((weak)) ui_cfg_hold;   /* ui: 1 = neukladat nastaveni (volby testu), 0 = zase ano */
static void vms_restore(void)   /* preruseni / konec: velikost usera zpet; po vypinaci nic (pravidlo 1) */
{
    if ((&lvfix_pwr_ev && lvfix_pwr_ev) || ml_shutdown_requested) return;
    if (vms_user > 0 && &crop_canon_size && crop_canon_size(-1) != vms_user) {
        const int r = crop_canon_size(vms_user);
        vms_t = (uint32_t)get_ms_clock();
        if (r == -3) return;
        if (r == -2 && vms_try < 20) { if (!vms_try++) t0_log("   VMS navrat Canon velikosti usera (kind %d) ted nejde (menu / bez LV), zkusim po testu\n", vms_user); return; }
        t0_log("   VMS navrat Canon velikosti usera (kind %d): %d ⇒ %s\n", vms_user, r, r == vms_user ? "OK" : "NEVRACENO - nastavit v Canon menu");
        if (r == vms_user && CT && CT->pending()) T->lv_goto(0); }   /* 1x3 Full LL: LV nabehlo nativne, volba ceka */
    vms_user = -1; vms_try = 0;
}
static void cfg_free(void) { if (&ui_cfg_hold && vms_user <= 0) ui_cfg_hold = 0; }   /* az po poslednim navratu voleb usera */
static int t0_flush(void);
static void vms_late(uint32_t now)   /* tik po testu (ST_OFF / ST_DONE): odlozeny navrat, jen v bezicim LV bez menu, REC a prehravace */
{
    if (vms_user <= 0 || !vms_try || !lv || LV_PAUSED || RECORDING || gui_menu_shown() || !is_movie_mode()) { vms_t = now; return; }
    if ((int32_t)(now - vms_t) < 3000) return;
    if (T) { struct lvplay_tstat ps; T->stat(&ps); if (ps.on || ps.req) { vms_t = now; return; } }
    vms_restore(); cfg_free();
    if (vms_user < 0) t0_flush();   /* vysledek do logu (jen kdyz smi na kartu, jinak AB1) */
}
static int hd7_prog = 0; static uint32_t hd7_e0 = 0, hd7_k0 = 0, hd7_f0 = 0;   /* hd7_prog = cast 24 bezi HDMI program (HDMI pri startu) */
static int part_vms = 0; static uint32_t pvm_t0 = 0;   /* 1 = velikost Canonu pro cast uz nastavena; cas 1. neuspesneho pokusu */
static int part_size(int p) { return p == T2P_V720 || p == T2P_HG || p == T2P_HO; }   /* 1 = 720p, 0 = 1080p 23.976 */
static void part_set(int p)
{
    SC[2].st = T2P[p].st; SC[2].n = T2P[p].n; t2_run = p; part_vms = 0; pvm_t0 = 0;
    hd7_prog = p == T2P_V720 && hdmi_code >= 5;   /* HD7: cast 24 s HDMI 1080 = HDMI program (cely, bez rozsahu kroku) */
    if (hd7_prog) { SC[2].st = t2p_v720h; SC[2].n = (int)COUNT(t2p_v720h); t2_rng = 0; }
}
/* ZTR1 (RC6A, INFO): ztraty snimku nahledu z RAM (lvfix A3 tail + lost) po kazdem startu jeho sezeni mimo REC. User RC5Z 7:36: ruzovy snimek ~2 s po navratu z prehravace;
 * ve stejnou chvili vyvojovy kit zapisoval radek „OG2 ON“ na kartu [M RC5Z cas zapisu], souvislost nemerena. lvdbg ho proto u lichych sezeni zapise hned a u sudych
 * az s radkem STOP (lvdbg_og2w). Pasma od startu: < 1 s, 1-1,8 s, 1,8-2,8 s (zapis ve 2 s), 2,8-8 s. */
extern int __attribute__((weak)) lvfix_og_run(int stop);
extern volatile uint32_t __attribute__((weak)) lvdbg_og2w[2];   /* sezeni s radkem ON; 1 = zapsan hned, 2 = odlozen */
static uint32_t ztr_n[3][5];   /* [0 neurceno, 1 hned, 2 odlozen] [sezeni, ztraty v pasmech] */
static void ztr_tick(uint32_t now)
{
    static uint32_t e0 = 0, t = 0, id = 0, ev[4]; static int on = 0;   /* on 1 = sezeni sledovano, 2 = zapocteno */
    if (!&lvfix_og_run || !&lvfix_a3_stat || !&lvdbg_og2w[0]) return;
    uint32_t c[20]; lvfix_a3_stat(c);
    const uint32_t e = c[1] + c[2], dt = now - t; const int run = !RECORDING && lvfix_og_run(0);
    if (on == 1 && (!run || dt >= 8000u)) {
        if (dt >= 3000u) { uint32_t *z = ztr_n[lvdbg_og2w[0] != id ? lvdbg_og2w[1] % 3u : 0u]; z[0]++; for (int k = 0; k < 4; k++) z[1 + k] += ev[k]; }
        on = 2; }
    if (!run) { on = 0; e0 = e; return; }
    if (!on) { on = 1; t = now; id = lvdbg_og2w[0]; e0 = e; for (int k = 0; k < 4; k++) ev[k] = 0; return; }
    if (e > e0 && on == 1) { ev[dt < 1000u ? 0 : dt < 1800u ? 1 : dt < 2800u ? 2 : 3] += e - e0;
        t0_log("   ZTR1 nahled z RAM ztratil %d sn. %d ms po startu (radek OG2 ON: %s)\n", (int)(e - e0), (int)dt, lvdbg_og2w[0] == id ? "jeste nebyl" : lvdbg_og2w[1] == 1u ? "zapsan hned" : "odlozen"); }   /* 3 = 3 */
    e0 = e;
}
static void ztr_sum(void)
{
    static const char *const nm[3] = { "bez radku", "zapis ve 2 s", "zapis odlozen" };
    for (int m = 0; m < 3; m++) if (ztr_n[m][0]) t0_log("   ZTR1 souhrn %s: sezeni %d, ztracenych snimku < 1 s %d, 1-1,8 s %d, 1,8-2,8 s %d, 2,8-8 s %d (INFO)\n", nm[m], (int)ztr_n[m][0], (int)ztr_n[m][1],
        (int)ztr_n[m][2], (int)ztr_n[m][3], (int)ztr_n[m][4]);   /* 6 = 6 */
    memset(ztr_n, 0, sizeof(ztr_n));   /* kazda faze All ma vlastni log */
}
/* HOLD (RC6C): focus box Canonu / jeho cistic v jadre nesmi mazat text overlaye. Jadro drzi zavoru (canon_gui_hold), overlaye samy kontroluji svuj text
 * (canon_gui_hold_c). Tady navic: zavora otevrena pod overlayem lvfix (tik 10x/s) a zavora drzena > 3 s bez overlaye (= Canon GUI by zustalo vypnute). */
extern int __attribute__((weak)) overlay_bl2(void);   /* lvfix: bit 1 overlay lvfix, 2 cizi overlay, 3 cerna a1c / r0 */
static uint32_t hld_c0[12], hld_open = 0, hld_leak = 0, hld_mask = 0, hld_off = 0;   /* off = zavreno bez drzitele i overlaye (INFO: Canon GUI vypnute volajicim, napr. INFO displej) */
static void hold_reset(void) { if (&canon_gui_hold_c[0]) for (int i = 0; i < 12; i++) hld_c0[i] = canon_gui_hold_c[i]; hld_open = hld_leak = hld_mask = hld_off = 0; }   /* start testu: co bylo pred nim, neni jeho chyba */
static void hold_tick(uint32_t now)
{
    static uint32_t t = 0;
    if (!&canon_gui_hold_c[0] || !&overlay_bl2) return;
    const int m = canon_gui_held(), k = overlay_bl2();
    if ((k & 10) && !gui_menu_shown() && m && !MEM(0x32334u + 0x2Cu) && canon_gui_held() == m) hld_open++;   /* znovu drzitele: jina uloha mohla mezi ctenim uvolnit */
    {   static uint32_t to = 0;   /* 1 = uz zapocteno */
        if (m || (k & 14) || !lv || RECORDING || gui_menu_shown() || !canon_gui_front_buffer_disabled()) to = 0;
        else if (!to) to = now | 1u;
        else if (to != 1u && (int32_t)(now - to) > 3000) { to = 1u; hld_off++; } }
    if (!m || (k & 14)) { t = 0; return; }
    if (!t) t = now | 1u;
    else if (t != 1u && (int32_t)(now - t) > 3000) { t = 1u; hld_leak++; hld_mask = (uint32_t)m; t0_log("   HOLD CHYBA: zavora Canon GUI drzena bez overlaye > 3 s (maska %x)\n", m); }
}
static void hold_sum(void)
{
    if (!&canon_gui_hold_c[0]) return;
    uint32_t d[11]; for (int i = 0; i < 11; i++) { d[i] = canon_gui_hold_c[i] - hld_c0[i]; hld_c0[i] = canon_gui_hold_c[i]; }
    t0_log("   HOLD focus box pod overlayi: text kontrolovan %d x, POSKOZEN %d x (posl. %d ms) | zavora: otevrena pod overlayem %d, nalezena otevrena %d, drzena bez overlaye %d (maska %x)\n",
           (int)d[4], (int)d[5], (int)canon_gui_hold_c[6], (int)hld_open, (int)d[7], (int)hld_leak, (unsigned)hld_mask);   /* 7 = 7 */
    t0_log("   HOLD ROM refresh whole (Canon pres overlay) zadrzen %d x, hacek %x | zavrena bez drzitele i overlaye > 3 s: %d x (INFO)\n", (int)d[10], (unsigned)canon_gui_hold_c[11], (int)hld_off);   /* 3 = 3 */
    t0_log("   HOLD odmitnuto pod overlayi: otevreni zavory %d, redraw %d, clrscr %d | focus box vymazan %d x | overlay lvfix kreslen znovu: poskozeni %d, prohozeni bufferu %d => %s\n",
           (int)d[0], (int)d[1], (int)d[2], (int)d[3], (int)d[8], (int)d[9], d[5] || hld_open || d[7] > 5u || hld_leak || canon_gui_hold_c[11] != 1u ? "CHYBA" : "OK");   /* 7 = 7 */
    hld_open = hld_leak = hld_mask = hld_off = 0;
}
static int hfrc_used = 0; static uint32_t hf0[16], rs0[7];   /* diag nastaven v teto casti; snimky citacu okna */
/* PL720 (02.12.2026): prehravac v Canon 720p — maska lvplay_pl720 (lvplay, bit na rezim LVPLAY_PL7_*, FX871; vychozi 45 + 50), citace lvfix_pl7[10] (0 STOP 720p, 1 STOP obsahem, 2 rollback, 3 dec_sup 720p,
 * 4 restart Pause/Resume, 5 ms posledniho restartu, 6 restart selhal, 7 IN-A H, 8 rezerva 0 (brana FX849 pryc ve FX871), 9 konec hlidacem postupu) a lvplay_pl7[4] (0 sezeni 720p, 1 geometrie OK, 2 odmitnute klipy, 3 galerie nakreslena) */
extern volatile int __attribute__((weak)) lvplay_pl720;
extern volatile uint32_t __attribute__((weak)) lvfix_pl7[10];
extern volatile uint32_t __attribute__((weak)) lvplay_pl9;   /* PL9: konec sezeni hlidacem odkryti (8 s) */
extern volatile uint32_t __attribute__((weak)) lvplay_pl7[4];
extern volatile uint32_t __attribute__((weak)) lvplay_pva2[4];   /* PVA2 (FX1089): index prehravace 5 s po 1. LV — [0] stav [1] ms [2] / [3] volno AllocateMemory pred / po */
/* RLY1 (FX873): paka ustoupeni odlozena (FX874, FX873 [M] dekodu −40 %); lvplay_rly[7] pasivne
 * v kazdem proudu (tiku pl_tick, max mezera + faze, ustoupeni, strop, odkryti). Nezavisla noha: lt_tick_ms = vstup t0_tick (rl_task), mezeru meri pls_shown (uloha sezeni). */
extern volatile uint32_t __attribute__((weak)) lvplay_rly[7];
static volatile uint32_t lt_tick_ms = 0;
/* AC720 (FX873 → konstanta FX875): cache ADTG haku crop_rec i v Canon 720p HFR LV; citace crop_rec za krok + duvody plnych
 * vypoctu (crop_rec: mnew novy klic, mfull plna cache 32 slotu bez vyrazovani, mchg zmeneny obsah, mlong dlouhy seznam; fl = flush podpis / mezera > 300 ms / menu).
 * TK2 okno kroku (FX874, lvdbg W4): A_TKW 1 start, 0 stop + radek „TK2 krok“ (busy, volno PowerMgr, ML, Canon, top 10 uloh); v PL720 cele sezeni (A_PL7 1 → 2). */
extern int __attribute__((weak)) lvdbg_tk2_step(int cmd, int32_t *o, int n, char *txt, int tn);
extern volatile int __attribute__((weak)) crop_aclive;
extern volatile uint32_t __attribute__((weak)) lvfix_hfrw[HFRW_N];   /* HW1: hak okna histogramu na LCD v nativnich 3x3 sadach */
extern volatile uint32_t __attribute__((weak)) crop_ac_lhit, crop_ac_lmiss, crop_ac_mism, crop_ac_mnew, crop_ac_mfull, crop_ac_mchg, crop_ac_mlong, crop_ac_fl;
extern volatile uint32_t __attribute__((weak)) crop_ac_evict;   /* LRU (konstanta FX877): vyrazenych slotu */
extern volatile uint32_t __attribute__((weak)) crop_ac_mmv[2];   /* posledni NESHODA: ulozene / prepoctene slovo ADTG */
extern volatile uint32_t __attribute__((weak)) lvplay_ps7[10];   /* PS7 (konstanta FX884): vyznam u definice (lvplay.c) */
extern volatile uint32_t __attribute__((weak)) lvplay_slow3[4];   /* SLOW3 (FX884): [0] prepnuti na zpomaleni [1] z nacteneho snimku [2] preskoceno snimku [3] SLOW4 (FX1098) z cteneho snimku */
static uint32_t ps7_0[10], ps7_r6a = 0;   /* citace pred sezenim; 6804 pred sezenim (59.94 na LCD ⇒ ocekavane prepnuti PS7) */
static int ac7_b = 0; static uint32_t ac7_0[9];   /* ac7_b = zaklad citacu nastaven (1. krok casti) */
static uint32_t pl7_f0[10], pl7_p0[4], pl9_0; static int pl7_used = 0, pl7_g0 = 0;   /* pl7_g0 = maska pred krokem (FX871: stav „odmitnuto: LV stoji“ pryc spolu s branou lvfix) */
/* PL720 lista prehravace (pl7_seg, ze ST_RUN, tapi clip_text -1). Rychlost (FX872) meri pls_shown v uloze sezeni prehravace (viz tam). Vysledky vyhodnoti A_PL7 2. */
static int pl7_bar_ok = 0, pl7_txt_bad = 0; static char pl7_bar[96];
static int pls_ph = -1, pls_sr = -2; static uint32_t pls_f1k = 0, pls_nend = 0, pls_k[4], pls_t[4], pls_gap[2], pls_tl = 0, pls_dn = 0, pls_tgap = 0;   /* FX872 rychlost (pls_shown); FX873 mezera tiku lvtest */
static uint32_t pl7_fps1k = 0; static int pl7_hx = 0;   /* ocekavane fps klipu (x1000) a vyska (720 = nativ Canon 720p) z A_PL7 1; 0 = bez kontroly */
static int pl7_h_exp(uint32_t r6804)   /* IN-A H = 38094 hi = S + 7 [M HP1 DSET, M0]: 45 S 992, 48 / 50 S 896, 59.94 a nativ 720p S 656 */
{
    return r6804 == 0x0456011Bu ? 999 : (r6804 == 0x0438011Bu || r6804 == 0x03DE011Bu) ? 903 : (r6804 == 0x0343011Bu || r6804 == 0x02B6011Bu) ? 663 : -1;
}
static int pl7_h_vin(void)   /* HDMI (FX1093): H = S + 7 podle BEZICI sady (VIN = C0F11590 hi + 1): A1 = nativ 720 ⇒ 663 [M FX1092 3/3], HP1 B 1080 ⇒ 999, 960 ⇒ 903 */
{
    const uint32_t v = ((uint32_t)shamem_read(0xC0F11590u) >> 16) + 1u;
    return v == 1080u ? 999 : v == 960u ? 903 : v == 720u ? 663 : -1;
}
/* PH1 + RH (konstanty od FX1105; ABAB FX1104 v README): kontrola za kazde sezeni PL720 (A_PL7 1 snimek citacu, A_PL7 2 delty).
 * PH1 (lvplay: AEWB + lvface stop v sezeni 720p): seen >= 1, sub = seen, stuck 0, AEWB po sezeni != 9; RH (lvfix: zadrz ch4 pred RAW off): uvolneno strazi 0
 * (zadrz zapomenuta s RAW on = chyba). Nedobehl (ch4 neni idle do 200 ms ⇒ prehravac jede jako pred RH) a jiny Kelvin (restart sezeni) jen INFO. */
extern volatile uint32_t __attribute__((weak)) lvplay_ph1[10], lvfix_rh[6];
extern int __attribute__((weak)) mlvl_aewb_state(void);
static uint32_t ph1_c0[10], rh_c0[6]; static int ph1_snap = 0;
static void ph1_rh_arm(void)
{
    for (int k = 0; k < 10; k++) ph1_c0[k] = &lvplay_ph1[0] ? lvplay_ph1[k] : 0u;
    for (int k = 0; k < 6; k++) rh_c0[k] = &lvfix_rh[0] ? lvfix_rh[k] : 0u;
    ph1_snap = 1;
}
static int ph1_rh_eval(void)   /* A_PL7 2 (LV po sezeni zpet): delty citacu za sezeni + AEWB ted; vraci 1 = CHYBA */
{
    if (!ph1_snap) return 0;
    ph1_snap = 0;
    uint32_t p[10], r[6];
    for (int k = 0; k < 10; k++) p[k] = (&lvplay_ph1[0] ? lvplay_ph1[k] : 0u) - ph1_c0[k];
    for (int k = 0; k < 6; k++) r[k] = (&lvfix_rh[0] ? lvfix_rh[k] : 0u) - rh_c0[k];
    const int aw = mlvl_aewb_state ? mlvl_aewb_state() : -2, ok_p = p[0] >= 1u && p[1] == p[0] && !p[8] && aw != 9, ok_r = !r[5];   /* sezeni PL720 = vzdy lg_720 ⇒ PH1 musi probehnout */
    t0_log("   PL720 PH1 (AEWB + lvface stop): seen %d sub %d face %d straz %d err %d | AEWB pred %d po %d po sezeni %d, stuck %d, restart pro Kelvin %d | AEWB ted %d ⇒ %s\n",
           (int)p[0], (int)p[1], (int)p[2], (int)p[3], (int)p[4], &lvplay_ph1[0] ? (int)lvplay_ph1[5] : -2, &lvplay_ph1[0] ? (int)lvplay_ph1[6] : -2,
           &lvplay_ph1[0] ? (int)lvplay_ph1[7] : -2, (int)p[8], (int)p[9], aw, ok_p ? "OK" : "CHYBA");   /* 12 konverzi = 12 argumentu */
    t0_log("   PL720 RH (zadrz ch4 pred RAW off): zadrzi %d, ML slurpu preskoceno %d, nasich armovani preskoceno %d, ms do idle %d (posl.), nedobehl %d (INFO), uvolneno strazi %d ⇒ %s\n",
           (int)r[0], (int)r[1], (int)r[2], &lvfix_rh[0] ? (int)lvfix_rh[3] : -2, (int)r[4], (int)r[5], ok_r ? "OK" : "CHYBA");   /* 7 konverzi = 7 argumentu */
    return !(ok_p && ok_r);
}
static void pl7_restore(void)   /* konec / preruseni casti ⇒ maska lvplay na hodnotu pred krokem */
{
    ph1_snap = 0;
    if (!pl7_used) return;
    pl7_used = 0; pls_ph = -1;
    const int g0 = &lvplay_pl720 ? lvplay_pl720 : -1;
    if (&lvplay_pl720) lvplay_pl720 = pl7_g0;
    t0_log("   PL720 maska zpet: lvplay_pl720 %x -> %x (pred krokem)\n", (unsigned)g0, &lvplay_pl720 ? (unsigned)lvplay_pl720 : 0xFFFFFFFFu);   /* 2 konverze = 2 argumenty */
}
extern volatile uint32_t __attribute__((weak)) lvfix_s720[8];
typedef struct { int n, stall, frzmax, sl, rl, seen, ab, skip, on1; } s7_arm_t;   /* FX836: on1 = nastupu ST1 */
static void s7_step_log(void);
static s7_arm_t s7a[2]; static int es7_sfrz = 0; static uint32_t s7_w0[8], s7_s0 = 0, s7_r0 = 0;
extern volatile int __attribute__((weak)) lvfix_hp1_on;   /* HP1: paka lvfix (nahled 3x3 50 fps v Canon 720p), vychozi 0 */
extern volatile uint32_t __attribute__((weak)) lvfix_hp1[48], lvfix_hp1_want, lvfix_hp1_te2;   /* HP1: citace / cil / te2 (2,4) pripraven */
/* HD7 (02.12.2026): HDMI 1080 v Canon 720p 3x3 HFR — od FX1103 vzdy zapnute (pomer stran te2 (2,0) + HP1 B i na HDMI = platno 1280 x C·9/20); citace lvfix_hd7[HD7_N] (indexy HD7_* v lvfix_api.h); cil / pripraveno pro handshake crop_rec */
extern volatile uint32_t __attribute__((weak)) lvfix_hd7[HD7_N], lvfix_hd7_want, lvfix_hd7_te2;
static const char *hd7_gnm(uint32_t g) { return g == 0x01C70870u ? "nativ" : (g & 0xFFFFu) == 0x0A00u ? "HD7" : "jina"; }
static int hd7_geo1 = 0;   /* GEO1: stav nasel platno Canonu v HFR na HDMI ⇒ CHYBA kroku (F2_GEO v akci A_HD7) */
static void hd7_stav(void)   /* HD7: stav HDMI 720p */
{
    if (!&lvfix_hd7[0]) { t0_log("   HD7 stav: lvfix bez HD7\n"); return; }
    const volatile uint32_t *d = lvfix_hd7, *r = (const volatile uint32_t *)((0x01E4C52Cu + 2u * 0x488u) | 0x40000000u);   /* te2 (2,0) */
    const uint32_t g = (uint32_t)shamem_read(0xC0F04010u), c = MEM(0x2D30Cu), vd = r[0x54u / 4u] ? r[0x54u / 4u] : 1u, hd = r[0x4Cu / 4u] ? r[0x4Cu / 4u] : 1u;
    const volatile uint32_t *w = (c >= 0x1000u && c < 0x20000000u) ? (const volatile uint32_t *)(c + 0xA0u) : 0;
    t0_log("   HD7 hp1 %d | (2,0) VIN %d/%d LCD %d/%d H %d/%d V %d/%d x %d y %d = %dx%d | 04010 %x %s | mi %x p5 %d | okno %d,%d,%d,%d\n",
           &lvfix_hp1_on ? lvfix_hp1_on : -1, (int)r[0x08u / 4u], (int)r[0x0Cu / 4u], (int)r[0x40u / 4u], (int)r[0x44u / 4u], (int)r[0x48u / 4u], (int)r[0x4Cu / 4u],
           (int)r[0x50u / 4u], (int)r[0x54u / 4u], (int)r[0xDCu / 4u], (int)r[0xE0u / 4u], (int)(1280u * r[0x48u / 4u] / hd), (int)(r[0x0Cu / 4u] * r[0x50u / 4u] / vd), (unsigned)g, hd7_gnm(g),
           (unsigned)d[HD7_MI], (int)d[HD7_P5], w ? (int)w[0] : -1, w ? (int)w[1] : -1, w ? (int)w[2] : -1, w ? (int)w[3] : -1);   /* 21 konverzi = 21 argumentu */
    const uint32_t de = d[HD7_EDCH] - hd7_e0, dk = d[HD7_TK] - hd7_k0, df = d[HD7_BFILL] - hd7_f0; hd7_e0 = d[HD7_EDCH]; hd7_k0 = d[HD7_TK]; hd7_f0 = d[HD7_BFILL];
    t0_log("   HD7 EDMAC0 zmen %d/%d tiku | pasy baze %d/%d vypln +%d (%d; obraz %d cerno %d) %x disp %x | geo %d x %d y %d okno %d | on %d off %d key %d rb %d brana? %d LCDokno %d | tok %x/%x\n",
           (int)de, (int)dk, (int)d[HD7_BN], (int)d[HD7_BVER], (int)df, (int)d[HD7_BFILL], (int)d[HD7_BDIRTY], (int)d[HD7_BCLEAN], (unsigned)d[HD7_BASE0], (unsigned)d[HD7_DISP],
           (int)d[HD7_GEO], (int)d[HD7_XW], (int)d[HD7_YW], (int)d[HD7_HW], (int)d[HD7_ON], (int)d[HD7_OFF], (int)d[HD7_KEYMISS], (int)d[HD7_RB], (int)d[HD7_GODD], (int)d[HD7_HREST],
           &lvfix_hd7_want ? (unsigned)lvfix_hd7_want : 0u, &lvfix_hd7_te2 ? (unsigned)lvfix_hd7_te2 : 0u);   /* 22 konverzi = 22 argumentu */
    t0_log("   HD7 hak okna histogramu (HB1): jobu s (2,0) %d, oprav %d | okno Canonu pred posledni opravou %dx%d\n",
           (int)d[HD7_HBJ], (int)d[HD7_HBF], (int)(d[HD7_HBP] >> 16), (int)(d[HD7_HBP] & 0xFFFFu));   /* 4 konverze = 4 argumenty */
    if (sc == 2 && t2_run == T2P_V720 && g == 0x01C70870u) {   /* GEO1: v HFR presetu na HDMI nativni platno Canonu = roztazeny nahled (v1.0 vada, user 18.12.) */
        hd7_geo1 = 1; t0_log("   GEO1 CHYBA: HDMI ukazuje platno Canonu 1080x456 (16:9) — develop HFR roztazeny x1,67 svisle, spodek zaberu chybi\n"); }
}

/* FH1 (FX819): paka lvfix F-H (vlastni HIV V-tabulka 964 r., FX824 F2 932 r., pro rameno B; ucinna jen s lvfix_hp1_on 1 a stinem 08184 sady 3c3 / F2 3a3) + citace / pasivni rekon;
 * indexy lvfix_fh[] = enum FH_* v lvfix.c (0 V klic, 1 subst, 2 posl Canon regs[1], 3 bez tabulky, 4 08184 jiny, 5 stary zdroj, 6 staveb, 7 vysledek,
 * 8 tabulka, 9 jeji zdroj, 10 rb chyb, 11 kontrola chyb, 12 predano regs[1], 13 predano yb, 14 STOP podle obsahu, 15 stavba odlozena); pasivni rekon
 * (H / Mem1 klic, konec ch 0x18 / ch4 pri STOP, sken Canon tabulky) odstranen 02.12. (tag fx840) */
extern volatile int __attribute__((weak)) lvfix_fh_on;   /* F-H: od FX884 konstanta v lvfix (export chybi = 1) */
extern volatile uint32_t __attribute__((weak)) lvfix_fh[16];
#define FH_I(k) (&lvfix_fh[0] ? (int)lvfix_fh[k] : -1)
#define FH_X(k) (&lvfix_fh[0] ? (unsigned)lvfix_fh[k] : 0u)
static uint32_t hp1_p84x(void) { return (&lvfix_hp1[0] && (lvfix_hp1[43] & 0x100u)) ? lvfix_hp1[43] >> 16 : 0x2B3u; }   /* HP4: 08184 sady zachycene pri hp1_on (45p 0x403, 48/50p 0x3a3, 59.94 0x2b3 = nativ) */
static unsigned fh_endx(void) { return (unsigned)((hp1_p84x() + 1u) * 16u); }   /* konec nasi F-H tabulky v B (964 r. = 3c40, F2 932 r. = 3a40) */
static int fh_ucinna(void) { return &lvfix_hp1_on && &lvfix_fh[0] && (!&lvfix_fh_on || lvfix_fh_on) && lvfix_hp1_on && lvfix_fh[8] && (uint32_t)shamem_read(0xC0F08184u) == hp1_p84x(); }
/* XT1: fakta k REC do samovolneho zastaveni — jen cteni pasivnich exportu (mlv_lite, lvfix, crop_rec) a stavu karet z ML core (vlastnosti Canonu, SD se necte) */
extern volatile uint32_t __attribute__((weak)) crop_raw_late;   /* crop_rec RF1 */
extern int __attribute__((weak)) crop_mood_play(int mode);              /* crop_rec: | 0x800 = dotaz bez zasahu (−1 = rezim / preset T2 prepis neumi) */
#include "../mlv_lite/mlvl_diag.h"   /* mlv_lite: mlvl_bst ([2] klipu od zapnuti, [16] / [17] fronta sn. / KiB pri konci REC), mlvl_wr ([0] KiB, [1] ms ve FIO CF; [4] / [5] SD) */
static void rf_strm(int *o);   /* metrika pruhu LCD (pv_measure, definice nize) */
static int rf_s0[3], rf_s1[3], rf_sub0 = -1;
static int card_mb(int id) { const struct card_info *c = get_card(id); return c && c->cluster_size ? get_free_space_32k(c) / 32 : -1; }   /* volno MB z PROP_FREE_SPACE (−1 = karta neni) */
static int card_cl(int id) { const struct card_info *c = get_card(id); return c ? c->cluster_size : -1; }
static int mib10(uint32_t kib, uint32_t ms) { return ms ? (int)((kib * 100u / ms) * 100u / 1024u) : 0; }   /* MiB/s × 10 (kib < 42 GB) */
/* T2v11 OSD (24.10.): 2 radky nahore —
 * zlute krok N/M + REC k/n + cas, rezim + akce; po konci 60 s zelene HOTOVO / cervene STOP. Jen BMP (mereni LCD cte YUV), kresli se max 1×/s nebo pri zmene. */
#define OSD_Y  40   /* jako X5 autotest lvfix */
#define OSD_LH 26   /* vyska radku FONT_MED (sans 23) + mezera; fontspec_height jadro neexportuje */
static uint32_t osd_n = 0, osd_sk[5], osd_bmpoff = 0;   /* T2v18: kresleni OSD / preskoceno (vypinac, bez LV, menu, displej vyp) */
static uint32_t osd_bmpoff_log = 0;   /* T2v21: osd_bmpoff pri poslednim radku OSD v logu (zmena = anomalie ⇒ radek) */
static int rec_no = 0, rec_tot = 0;      /* REC spustenych / celkem v testu */
static uint32_t osd_t0 = 0, osd_end = 0; static uint32_t osd_col = COLOR_YELLOW; static char osd_msg[80];
static const char *canon_vm(void) { return video_mode_resolution == 0 ? "1920x1080" : video_mode_resolution == 1 ? "1280x720" : video_mode_resolution == 2 ? "640x480" : "?"; }   /* T2F S6: Canon Movie rec. size */
static const char *mode_name(int w)
{
    if ((w & 0xFF) == 4) { static char b[32]; snprintf(b, sizeof(b), "1x1 %s", &crop_mood_p11_name ? crop_mood_p11_name(w >> 16) : "?"); return b; }
    if (w == W_CFG) return "Crop mood (volby T2)";   /* MX2 */
    return w == 1 ? "1x3 5.7K 2.46" : w == 3 ? "1x3 4.1K 16:9" : w == 2 ? "3x3 1080p" : "puvodni (Crop mood)";
}

static const act_t *cur_act(void) { return act_i < 4 ? &SC[sc].st[step_i].act[act_i] : 0; }
static int step_no(void) { return round_i * SC[sc].n + step_i + 1; }

#define TLOG_SZ 131072   /* T2v16: 128 kB (FX343 [M] T2v15 56 kB + radky obrazu / REC); T2v13: FX336 [M] 48 kB plny v kroku 63 (radek VYSLEDEK chybel); T2v10: 63 kroku T2 ≈ 45 kB (FX331 [M] 16 kB ⇒ „LOG PLNY“ v kroku 21) */
#define TLOG_FIN 4096    /* T2v21 (FX557): posledni 4 kB jen pro VYSLEDEK / VERDIKT / PRERUSENO — T2 All 08.11. [M] plny log v kroku 96 ⇒ verdikt v souboru chybel. TLOG_SZ se nezvetsuje: AllocateMemory za REC ~1,2 MB volna (LVR FX76) */
static char *tlog = 0; static int tlog_n = 0, tlog_full = 0, tlog_sz = 0, tlog_fin = 0;   /* T2g: cely log testu v RAM (fio_malloc = necachovany, primo pro FIO), soubor se prepisuje cely; tlog_fin = smi do rezervy */
static void t0_log(const char *fmt, ...)
{
    static char b[512]; va_list ap; va_start(ap, fmt); int n = vsnprintf(b, sizeof(b), fmt, ap); va_end(ap);   /* T2b: staticky (zasobnik rl_task; volano jen z ticku) */
    if (n <= 0) return;
    if (n > (int)sizeof(b) - 1) n = sizeof(b) - 1;
    if (!tlog) { tlog_sz = TLOG_SZ; tlog = fio_malloc(tlog_sz); if (!tlog) { tlog_sz = 65536; tlog = fio_malloc(tlog_sz); } tlog_n = 0; tlog_full = 0; }
    if (!tlog) return;
    if (tlog_n + n >= (tlog_fin ? tlog_sz : tlog_sz - TLOG_FIN)) { if (!tlog_full) { tlog_full = 1; const char *m = "\n(LOG PLNY)\n"; int k = strlen(m); if (tlog_n + k < tlog_sz) { memcpy(tlog + tlog_n, m, k); tlog_n += k; } } }
    else { memcpy(tlog + tlog_n, b, n); tlog_n += n; }
}
/* T2v10: na kartu jen na zacatku a konci kroku a na konci / pri preruseni (drive po KAZDEM radku ⇒ 600+ prepisu 16 kB na SD za T2 — pravidlo 3);
 * pri zamrznuti je v souboru posledni „KROK n“ = kde se zaseklo (jako drive) */
static int tlog_part = 0;   /* HZ1: dil logu dlouhe casti (0 = T2Pnn.TXT, 1 = T2Pnn_2.TXT, …) — viz t0_rotate */
static int tlog_pend = 0;   /* AB1 (FX1083): zapis odmitnut fio_ok (za REC / r0_hold po REC 1x1) => dopsat po konci testu (t0_tick), pred novym behem (t_start);
                             * FX1082 [M]: preruseni hned po REC 1x1 = t0_abort flush odmitnut, novy beh log v RAM smazal => duvod nikde */
static int t0_flush(void)
{
    if (!tlog) return 0;
    if (LF && !LF->fio_ok()) { tlog_pend = 1; return 0; }   /* T2e (FX77): nic na kartu po vypinaci / za REC */
    char fn[32];   /* FX594: cast T2 = vlastni soubor T2Pnn.TXT (nn = poradi v menu „T2 part“), T2SUM.TXT jen „All (STABLE)“ — brana stable_check beze zmeny */
    if (sc == 2 && t2_run) { if (tlog_part) snprintf(fn, sizeof(fn), "ML/LOGS/T2P%02d_%d.TXT", t2_run, tlog_part + 1); else snprintf(fn, sizeof(fn), "ML/LOGS/T2P%02d.TXT", t2_run); }
    else if (sc == 2 && t2_rng) { if (tlog_part) snprintf(fn, sizeof(fn), "ML/LOGS/T2RNG_%d.TXT", tlog_part + 1); else snprintf(fn, sizeof(fn), "ML/LOGS/T2RNG.TXT"); }   /* RNG1: brana s rozsahem — T2SUM nechat */
    else if (tlog_part) snprintf(fn, sizeof(fn), "ML/LOGS/%sSUM_%d.TXT", SC[sc].tag, tlog_part + 1);   /* MX2: brana s PMX + MX2 ~400 kB ⇒ dily T2SUM_2.TXT … */
    else snprintf(fn, sizeof(fn), "ML/LOGS/%sSUM.TXT", SC[sc].tag);
    FILE *f = FIO_CreateFile(fn); if (!f) return 0;   /* T2g: cely soubor znovu (zadne pripojovani) */
    FIO_WriteFile(f, tlog, tlog_n); FIO_CloseFile(f);
    fl_boot++;   /* XT1: zapisy na kartu logu pred 1. REC od zapnuti (radek REC+ pred) */
    tlog_pend = 0;
    return 1;
}
static void t0_log_reset(void) { tlog_n = 0; tlog_full = 0; tlog_fin = 0; tlog_part = 0; }
static void t0_rmparts(void)   /* MX2: dily logu minuleho behu teze casti pryc (PC brana stable_check slepi T2SUM + T2SUM_n) — jen pri startu behu / faze (LV, zadny REC) */
{
    if (LF && !LF->fio_ok()) return;
    static char fn[32];
    if (sc == 2 && t2_run) {   /* OZ1: log minuleho behu teze casti nechat jako T2Pnn.OLD (FX1068: novy beh prepsal jediny zaznam chyby) */
        /* RC2W: every part of the last 9 runs is kept (T2Pnn_k.O1 ... O9, O9 = overwritten); with one .OLD a third run without taking the card out lost the first [M RC2V] */
        static char fo[32]; uint32_t sz = 0; int r = 1;
        for (; r < 9; r++) { snprintf(fo, sizeof(fo), "ML/LOGS/T2P%02d_1.O%d", t2_run, r); if (FIO_GetFileSize(fo, &sz) != 0) break; }
        for (int k = 1; k <= 16; k++) {
            if (k == 1) snprintf(fn, sizeof(fn), "ML/LOGS/T2P%02d.TXT", t2_run); else snprintf(fn, sizeof(fn), "ML/LOGS/T2P%02d_%d.TXT", t2_run, k);
            if (FIO_GetFileSize(fn, &sz) != 0 || !sz) continue;
            snprintf(fo, sizeof(fo), "ML/LOGS/T2P%02d_%d.O%d", t2_run, k, r); FIO_RemoveFile(fo); FIO_RenameFile(fn, fo); } }
    for (int k = 2; k <= 16; k++) {   /* T2F: brana s BMP1 ~0,9–1 MB ⇒ az ~12 dilu po 90 kB; mazat do 16 */
        if (sc == 2 && t2_run) snprintf(fn, sizeof(fn), "ML/LOGS/T2P%02d_%d.TXT", t2_run, k); else if (sc == 2 && t2_rng) snprintf(fn, sizeof(fn), "ML/LOGS/T2RNG_%d.TXT", k); else snprintf(fn, sizeof(fn), "ML/LOGS/%sSUM_%d.TXT", SC[sc].tag, k);
        FIO_RemoveFile(fn); }
}
#define TLOG_ROT (90 * 1024)   /* HZ1: Half ping-pong (100 kroku ~140 kB) — na zacatku kroku (nikdy za REC) po 90 kB ulozit dil a pokracovat v dalsim souboru */
static void go(int s, uint32_t now) { st = s; st_t = now; }
static void bl2_mark(char c);
static void go_end(uint32_t now) { bl2_mark('q'); idle_since = 0; go(ST_WAIT_END, now); }    /* konec sezeni + navrat LV */
static void go_idle(uint32_t now) { idle_since = 0; go(ST_IDLE_WAIT, now); }  /* pockat na pripraveny prehravac, pak dalsi akce */
extern int overlay_keylock(void) __attribute__((weak));   /* lvfix: kryt aktivni, polyka klavesy (jako lvplay tapi_stat) */
/* HFR1: pripraveno pro dalsi akci. Cast 3x3 720p HFR: prehravac se v Canon 720p nespusti (pl_ready) ⇒ jen klidne LV bez prehravace;
 * ostatni casti beze zmeny = s.idle (prehravac by sel spustit). why = duvod, kdyz ne. */
extern int mlvl_rec_state(void) __attribute__((weak));   /* mlv_lite: bity 0-2 stav RAW (1 = PREPARING), 0x80 = REC se rozjizdi */
static int t2_idle(const struct lvplay_tstat *s, const char **why)
{
    const int rs = &mlvl_rec_state ? mlvl_rec_state() : 0;
    if ((rs & 0x80) || (rs & 7) == 1) { *why = "REC starting"; return 0; }   /* KC1: rozjezd 2.46 z RAM trva 2,1–2,9 s [M FX1066 krok 31: „klid“, klip bezel az v kroku 32 a 45 s blokoval] */
    if (!(sc == 2 && (T2P_IS_720(t2_run) || t2_run == T2P_RA))) { *why = s->why; return s->idle; }   /* HFR / RA5: jen LV, bez prehravace */
    const char *w = !lv ? "no LiveView" : LV_PAUSED ? "LiveView paused" : RECORDING ? "recording" : gui_menu_shown() ? "menu open" :
                    lv_dispsize != 1 ? "zoom x5/x10" : (s->on || s->req || s->switching) ? "player busy" : (&overlay_keylock && overlay_keylock()) ? "lvfix cover" : (T2P_IS_720(t2_run) && &crop_canon_size && !s->idle) ? "player returning" : 0;   /* RC6A: prehravac hral v 1080p a vraci 720p */
    *why = w ? w : "";
    return w == 0;
}

/* snimek LCD: kazdy 2. radek, kazda 2. dvojice pixelu (UYVY 4 B, chroma int8) ⇒ 360×240 */
static void snap_take(int k)
{
    if (k < 0 || k > 2) return;
    if (!snap[k]) { snap[k] = malloc(SNAP_SZ); if (!snap[k]) { snap_mf++; return; } }   /* FX709: opakovana alokace (pamet se po startu uvolni) */
    struct vram_info *vi = get_yuv422_vram();
    if (!vi || !vi->vram || vi->width < 720 || vi->height < 480 || vi->pitch < 1440) return;
    const volatile uint32_t *src = (const volatile uint32_t *)((uint32_t)vi->vram | 0x40000000u);
    uint32_t *dst = (uint32_t *)snap[k], pw = (uint32_t)vi->pitch / 4u;
    /* T2v20 (08.11.): krok podle skutecneho platna ⇒ snimek pokryje CELY obraz i na HDMI (1920x1080).
     * Na LCD (720x480) vychazi xs = ys = 2 ⇒ vzorkovani bitove stejne jako dosud. */
    uint32_t xs = (uint32_t)vi->width / SNAP_W, ys = (uint32_t)vi->height / SNAP_H;
    if (!xs) xs = 1u;
    if (!ys) ys = 1u;
    for (uint32_t y = 0; y < SNAP_H; y++) for (uint32_t x = 0; x < SNAP_W / 2u; x++) dst[y * (SNAP_W / 2u) + x] = src[(ys * y) * pw + xs * x];
    snap_have[k] = 1; snap_va[k] = (uint32_t)vi->vram; snap_da[k] = disp_addr();
}
static const char *snap_pfx(void)   /* XT1: snimky fazi All se neprepisuji: navic T2X, brana T2, dalsi Pnn (cislo casti) */
{
    static char b[8];
    if (sc != 2 || !t2_run || (t2_run != T2P_EXT && ch_i < 0)) return SC[sc].tag;
    if (t2_run == T2P_EXT) return "T2X";
    snprintf(b, sizeof(b), "P%02d", t2_run); return b;
}
static void snap_write(int k)
{
    if (!snap_have[k]) return;
    if (LF && !LF->fio_ok()) { snap_have[k] = 0; return; }   /* T2e */
    char fn[32]; snprintf(fn, sizeof(fn), "ML/LOGS/%sR%dS%d%s.YUV", snap_pfx(), round_i + 1, step_i + 1, SEG[k]);
    FILE *f = FIO_CreateFile(fn); if (f) { FIO_WriteFile(f, snap[k], SNAP_SZ); FIO_CloseFile(f); }
    snap_have[k] = 0;
}
/* ── T2v16: cistota obrazu ── */
/* citace lvfix (lvfix_tev, LT_*): snimek pri startu testu / kroku / REC ⇒ rozdil */
static uint32_t tevT[LT_N], tevS[LT_N], tevR[LT_N];
static void tev_snap(uint32_t *d) { for (int i = 0; i < LT_N; i++) d[i] = &lvfix_tev[0] ? lvfix_tev[i] : 0u; }
static uint32_t tev_d(const uint32_t *d, int i) { return &lvfix_tev[0] ? lvfix_tev[i] - d[i] : 0u; }
/* HZ1 (FX609): sonda zamrzleho LCD po Half→Half z lvfix (lvfix_api.h HZ_*; jen s debug kitem) — snimek pri startu kroku (udalosti prepnuti) a okna LV
 * (rozdily za okno). Loguje se v casti „Half ping-pong“ a v kazde jine casti jen u okna se stojicim LCD (log brany 128 kB). */
/* FL2: kruh udalosti HZ1 (driv lvfix_hz[HZ_EV..], lvfix_hz[HZ_EVN]) — lvfix posila udalost tapem diag API v3 hooks.ev2 (jen s debug kitem), cas bere lvtest.
 * Vola se z haku i z uloh lvfix ⇒ jen RAM, kratke cli/sei kvuli indexu. Snimky hzS/hzW nesou pocet udalosti na indexu HZ_EVN_L. */
#define HZ_EVK 64        /* CCQ1b: 64 (+ hrany CC+0x14) | PACE1: 16 → 24; EVF1: 24 → 32 (+ hrany plneho preskoku); AEWB1: 48 (+ hrany stavu AEWB a BadFrame) */
#define HZ_EVN_L HZ_N
static volatile uint32_t hz_evn = 0, hz_evr[2 * HZ_EVK];
static void hz_ev2(uint32_t code, uint32_t arg)
{
    const uint32_t t = (uint32_t)get_ms_clock();
    const int o = cli();
    const uint32_t i = hz_evn % HZ_EVK;
    hz_evr[2u * i] = t; hz_evr[2u * i + 1u] = (code << 16) | (arg & 0xFFFFu); hz_evn++;
    sei(o);
}
static uint32_t hzS[HZ_N + 1], hzW[HZ_N + 1], hz_tS = 0, hz_alW = 0;
/* FL2: vzorky sondy HZ1 K1–K4 (indexy [HZ_NL, HZ_N) jako driv lvfix_hz) — plni hz_tick z lt_diag_tick (hooks.tick lvfix = rl_task 10×/s, jen s debug kitem,
 * jako driv a1a_tick lvfix). Jen cteni RAM Canonu (ukazatele overene rozsahem + magic), zadny zapis, zadne MMIO krome stinu FACE (shamem_read). */
static volatile uint32_t lt_hz[HZ_N];
extern volatile int __attribute__((weak)) lvfix_dbgkit;
static uint32_t hz_ctx_find(void)   /* kontext Evf z tabulky VD CBR 0x5670C (jako lvfix evf_ctx_find): prave 1 registrace FF16AB00, jinak 0 */
{
    uint32_t r = 0u, m = 0u;
    for (uint32_t i = 0; i < 5u; i++) { const uint32_t c = MEM(0x0005670Cu + 8u * i), p = MEM(0x0005670Cu + 8u * i + 4u);
        if (c == 0xFF16AB00u) { m++; if (p >= 0x1000u && p < 0x20000000u && !(p & 3u)) r = p; } }
    return m == 1u ? r : 0u;
}
/* EVF1 (FX611): zamrzly LCD po Half→Half [M FX608–FX610 6/151] ma AllocateWrite PRESNE bez sad
 * 7–0xB, 0xF, 0x10 (bezi jen 0xD) = vetev FF16C240 evfReadOutDone (ctx+0x3C | r7&1 ⇒ preskok prideleni sad) — hypoteza K4.
 * Pasivne jen s kitem (hz_ok), z rl_task 10×/s: cteni RAM ctx jako AB1b (ctx z tabulky VD CBR, CPU-zapsana RAM ⇒ bezny MEM), zadny zapis do ctx, zadny hak, zadne MMIO.
 * popcount(+0x2C) = preskoky v poslednich 32 snimcich; +0x3C v okamziku vzorku (jen HeadError/DeadLine ho nastavuji, C3EC ho nuluje) — pri plnem preskoku s +0x3C
 * vzdy 0 ⇒ vetev r7&1 (dispecer automatu), ne HeadError/DeadLine; +0x30 = stav (x5 [M FX140] 4). */
static void hz_k1_tick(void)   /* FL2: doslova z lvfix (rl_task 10×/s, jen s debug kitem) */
{
    const uint32_t c = hz_ctx_find();
    if (c < 0x1000u || c >= 0x1FFFFF00u) { lt_hz[HZ_K1X]++; return; }
    const uint32_t h = MEM(c + 0x2Cu), f3c = MEM(c + 0x3Cu) ? 1u : 0u, f38 = MEM(c + 0x38u) ? 1u : 0u, s30 = MEM(c + 0x30u);
    uint32_t pc = 0, v = h; while (v) { pc += v & 1u; v >>= 1; }
    const uint32_t a = pc | (f3c << 8) | (f38 << 9) | ((s30 < 15u ? s30 : 15u) << 12);
    lt_hz[HZ_K1N]++; if (pc >= 28u) lt_hz[HZ_K1F]++; else if (pc >= 2u) lt_hz[HZ_K1P]++;
    if (f3c) lt_hz[HZ_K1C]++;
    lt_hz[HZ_K1L] = a;
    static int full = -1; const int fn = (pc >= 28u) ? 1 : 0;
    if (fn != full) { if (full >= 0 || fn) hz_ev2(HZE_K1, a); full = fn; }   /* hrana plneho preskoku (1. vzorek jen kdyz uz plny) */
    /* EVF2 (FX612): zamrz = ctx+0x30 zustane 2 („3rd Frame“ evfVdInterrupt ceka na potvrzeni 1. zobrazeni
     * z LvGraphicController). Pasivne: rozdeleni vzorku podle stavu, hrana stavu do kruhu, posledni snimek poli GC a zadosti LastRamClear (viz lvfix_api.h HZ_K2G). */
    lt_hz[HZ_K2S + (s30 < 4u ? s30 : 4u)]++;
    static uint32_t ps30 = 0xFFu;
    if (s30 != ps30) { if (ps30 != 0xFFu) hz_ev2(HZE_S30, ((ps30 & 0xFu) << 4) | (s30 & 0xFu)); ps30 = s30; }
    {   static const uint8_t go[16] = { 0x24, 0x28, 0x2C, 0x30, 0x34, 0x38, 0x3C, 0x40, 0x44, 0x48, 0x4C, 0x50, 0x54, 0x5C, 0x60, 0x64 };
        const uint32_t g = MEM(0x263A4u);   /* g_LvGraphicController; podpis GC[0] == MEM(0xFF805208) overuje i Canon (FF17F38C) */
        const int gok = g >= 0x1000u && g < 0x1FFFFF00u && !(g & 3u) && MEM(g) == MEM(0xFF805208u);
        lt_hz[HZ_K2G] = gok ? g : 0u;
        for (uint32_t i = 0; i < 16u; i++) lt_hz[HZ_K2G + 1u + i] = gok ? MEM(g + go[i]) : 0u;
        for (uint32_t i = 0; i < 4u; i++) lt_hz[HZ_K2G + 17u + i] = MEM(0x25F20u + 4u * i);
        lt_hz[HZ_K2G + 21u] = MEM(c + 0x34u); lt_hz[HZ_K2G + 22u] = MEM(c + 0x48u); lt_hz[HZ_K2G + 23u] = MEM(c + 0x4Cu); }
    /* AEWB1 (FX617): pole priznaku BadFrame a handshake zmeny rezimu AEWB — jen cteni RAM (ukazatele overene rozsahem + magic) */
#define HZ_PV(p) ((p) >= 0x1000u && (p) < 0x1FFFFF00u && !((p) & 3u))
    {   volatile uint32_t *k = &lt_hz[HZ_K3];
        const uint32_t ed = MEM(c + 0x6Cu), es = MEM(0x25F1Cu), A = MEM(0x24354u);
        const uint32_t bf = HZ_PV(ed) ? MEM(ed + 8u) : 0xEEu;
        uint32_t fl = 0, ast = 0xEu, d80 = 0;
        k[1] = bf; k[2] = HZ_PV(es) ? MEM(es + 0x1Cu) : 0xEEu; k[3] = MEM(c + 0x40u);
        if (HZ_PV(A)) {
            const uint32_t so = MEM(A + 0xCu), D = MEM(A + 0x14u), C = MEM(A + 0x10u), CC = MEM(A + 0x24u);
            fl |= 1u; k[7] = MEM(A + 0x50u);
            if (HZ_PV(so)) { ast = MEM(so + 0x1Cu); k[4] = ast; }
            if (HZ_PV(D)) { if (MEM(D) == MEM(0xFF920F3Cu)) fl |= 2u; d80 = MEM(D + 0x80u); k[5] = d80; k[6] = MEM(D + 0x84u); k[13] = MEM(D + 0xB4u); }
            if (HZ_PV(C)) { if (MEM(C) == MEM(0xFF9514B4u)) fl |= 4u; k[14] = MEM(C + 0xA4u); k[15] = MEM(C + 0xA0u);
                static uint32_t p70 = 0; const uint32_t v70 = MEM(C + 0x70u); if (v70 != p70) { k[26]++; p70 = v70; } k[16] = v70; k[17] = MEM(C + 0x80u); }
            if (HZ_PV(CC)) { if (MEM(CC) == MEM(0xFF921010u)) fl |= 8u; k[8] = MEM(CC + 0x10u); k[9] = MEM(CC + 0x14u); k[10] = MEM(CC + 0x28u); k[11] = MEM(CC + 0x78u); k[12] = MEM(CC + 0xA4u); } }
        k[0] = fl; k[18] = MEM(0x292CCu); k[19] = MEM(0x2D2E0u); k[20] = (MEM(0x318FCu) & 0xFFu) | ((MEM(0x31900u) & 0xFFu) << 8) | ((MEM(0x2934Cu) & 0xFFu) << 16); k[21] = MEM(0x25EF4u);
        k[23]++; if (ast != 4u) k[24]++; if (d80) k[25]++;
        static uint32_t run = 0, pbf = 0xFFu, past = 0xFFu;
        if (bf && bf != 0xEEu) { k[22]++; if (++run > k[27]) k[27] = run; } else run = 0;
        if ((bf ? 1u : 0u) != pbf) { if (pbf != 0xFFu) hz_ev2(HZE_BF, ((bf ? 1u : 0u) << 8) | (d80 & 0xFFu)); pbf = bf ? 1u : 0u; }
        if (ast != past) { if (past != 0xFFu) hz_ev2(HZE_AST, ((past & 0xFu) << 4) | (ast & 0xFu)); past = ast; } }
    /* CCQ1b (FX620, .2): ktery dotaz ColorControlleru je venku a co dela lvface (FaceYuv) — popis poli u HZ_K4 v lvfix_api.h.
     * Jen cteni RAM (ukazatele overene rozsahem + magic); buffer FaceYuv se cte toutez adresou jako Canon ve FF16F3F4 (2 slova). */
#define HZ_PB(p) ((((p) & ~0x40000000u) >= 0x1000u) && (((p) & ~0x40000000u) < 0x1FFFFF00u) && !((p) & 3u))
    {   volatile uint32_t *q = &lt_hz[HZ_K4];
        const uint32_t A = MEM(0x24354u), sc = MEM(0x29350u), sf = MEM(0x25F94u), L = MEM(0x240F4u), now = (uint32_t)get_ms_clock();
        uint32_t fl = 0, c14 = 0, c1c = 0, cst = 0xEu, fst = 0xEu;
        if (HZ_PV(A)) {
            const uint32_t C = MEM(A + 0x10u), CC = MEM(A + 0x24u);
            if (HZ_PV(CC) && MEM(CC) == MEM(0xFF921010u)) { fl |= 1u; c14 = MEM(CC + 0x14u); c1c = MEM(CC + 0x1Cu); q[2] = c1c; q[3] = MEM(CC + 0xBC0u); q[4] = MEM(CC + 0xBC4u);
                q[5] = MEM(CC + 0xB74u); q[6] = MEM(CC + 0x18u); q[7] = MEM(CC + 0x20u); q[8] = MEM(CC + 0x24u); }
            if (HZ_PV(C)) { const uint32_t PS = MEM(C + 0x10u); if (HZ_PV(PS) && MEM(PS) == MEM(0xFF9515CCu)) { fl |= 2u; q[9] = MEM(PS + 0x25Cu); q[10] = MEM(PS + 0x260u); } } }
        if (HZ_PV(sc)) { if (MEM(sc) == MEM(0x22F08u)) fl |= 8u; cst = MEM(sc + 0x1Cu); }
        if (HZ_PV(sf)) { if (MEM(sf) == MEM(0x22F08u)) fl |= 0x10u; fst = MEM(sf + 0x1Cu); }
        q[1] = cst; q[11] = fst; q[12] = MEM(0x25F94u + 0xCu); q[19] = MEM(0x263DCu + 0x24u); q[20] = MEM(0x26408u + 0x24u);
        {   static uint32_t p18 = 0; const uint32_t v18 = MEM(0x25F94u + 0x18u); if (v18 > p18) q[38] += v18 - p18; p18 = v18; q[13] = v18; }
        if (lv && !LV_PAUSED) {   /* FACE1 (FX621): co EEKO skutecne naprogramoval pro FaceYuv — vystup LESRSZ i0 C0F11410 a kanal FACE C0F04610 (nativ 0x011D01AB / 0x011D0282) */
            const uint32_t f10 = (uint32_t)shamem_read(0xC0F11410u), f04 = (uint32_t)shamem_read(0xC0F04610u);
            fl |= 0x20u; q[21] = f10; q[22] = f04;
            if (lv_dispsize == 5) { q[25]++; if (f10 == 0x011D01ABu && f04 == 0x011D0282u) q[24]++; } }
        if (HZ_PV(L) && MEM(L) == MEM(0xFF7A2F90u)) {
            const uint32_t b = MEM(L + 0x2Cu), w = MEM(L + 0x1Cu), h = MEM(L + 0x20u);   /* W / H posledniho lvfaceRequestFace = 428×286 [M FX620] = nativ x1 i x5 [E]; tabulka LVF+0x10 mimo RAM */
            fl |= 4u; q[14] = MEM(L + 0x56Cu); q[15] = MEM(L + 0x5ACu); q[16] = b; q[23] = MEM(L + 0x570u);
            q[17] = (w << 16) | (h & 0xFFFFu);
            const uint32_t len = (w * h * 3u) >> 1;
            if (w && h && w <= 4096u && h <= 4096u && len >= 8u && !(len & 3u) && HZ_PB(b) && HZ_PB(b + len - 4u)) {
                const uint32_t m = (MEM(b) == 0x0BADFACEu ? 1u : 0u) | (MEM(b + len - 4u) == 0x0BADFACEu ? 2u : 0u);
                fl |= 0x40u; q[18] = m; q[41]++; if (m & 1u) q[39]++; if (m & 2u) q[40]++; } }
        q[0] = fl;
        q[30 + (fst < 6u ? fst : 6u)]++;
        static uint32_t pfst = 0xFFu, pc14 = 0xFFu; static int pds = -1;
        if (fst != pfst) { if (pfst != 0xFFu) q[37]++; pfst = fst; }
        if (fl & 1u) { const uint32_t v = c14 ? 1u : 0u;
            if (v != pc14) { if (pc14 != 0xFFu) { if (v) { q[26]++; q[27] = now; } else { q[28]++; q[29] = now; } hz_ev2(HZE_C14, (v << 8) | ((c1c ? 1u : 0u) << 4) | (cst & 0xFu)); } pc14 = v; } }
        {   const int ds = lv_dispsize;
            if (ds != pds) {
                if (ds == 5) { q[42] = cst; q[43] = (c14 & 0xFFu) | ((c1c & 0xFFu) << 8) | ((fst & 0xFFu) << 16); q[44] = q[38]; q[45] = now; }
                else if (ds == 1) { q[46] = q[38]; q[47] = (cst & 0xFFu) | ((c14 & 0xFFu) << 8) | ((c1c & 0xFFu) << 16); }
                pds = ds; } } }
}
static void hz_tick(void)   /* FL2: driv a1a_tick lvfix — hrany ds / LV bezi (vzorek 10×/s) do kruhu udalosti + vzorky K1–K4 */
{
    if (!(&lvfix_dbgkit && lvfix_dbgkit)) return;
    static int hz_ds = -1, hz_lv = -1;
    const int ds = lv_dispsize, lr = (lv && !LV_PAUSED) ? 1 : 0;
    if (ds != hz_ds) { hz_ds = ds; hz_ev2(HZE_DS, (uint32_t)ds); }
    if (lr != hz_lv) { hz_lv = lr; hz_ev2(HZE_LV, (uint32_t)lr); }
    hz_k1_tick();   /* EVF1: K4 preskok prideleni sad v evfReadOutDone */
}

static uint32_t hz_alloc(void) { const uint32_t S = *(volatile uint32_t *)0x25E50u; return (S >= 0x1000u && S < 0x40000000u && !(S & 3u)) ? *(volatile uint32_t *)(S + 0xCCu) : 0u; }   /* MEMNAVI alloc (jako lvfix a1a_alloc) */
static void hz_snap(uint32_t *d) { for (int i = 0; i < HZ_N; i++) d[i] = i >= HZ_NL ? lt_hz[i] : &lvfix_hz[0] ? lvfix_hz[i] : 0u; d[HZ_EVN_L] = hz_evn; }
static void t0_log(const char *fmt, ...);
static void face3_log(void)   /* RC4W: kazde okno LV (drive jen v hz_log = jen stojici LCD => uspesna oprava nebyla v logu videt) */
{
    if (&lvfix_face3[0]) {   /* FACE3 (RC4V): kratky obraz FaceYuv => lvfix uvolni lvface; st5 = detekce ve vzorcich 10x/s, konec = znacka na konci bufferu nepsana */
        static uint32_t p[4]; const uint32_t c[4] = { lvfix_face3[FACE3_SHORT], lvfix_face3[FACE3_REL], lt_hz[HZ_K4 + 35], lt_hz[HZ_K4 + 40] };
        t0_log("   FACE3 (od minuleho radku): 11410 %x%s | tiku s kratkym obrazem %d | uvolneno %d | lvface st5 %d | konec nepsan %d\n", (unsigned)lvfix_face3[FACE3_OUT],
               lvfix_face3[FACE3_OUT] == 0x011D01ABu ? "" : " JINA VELIKOST", (int)(c[0] - p[0]), (int)(c[1] - p[1]), (int)(c[2] - p[2]), (int)(c[3] - p[3]));
        for (int i = 0; i < 4; i++) p[i] = c[i];
    }
}
static void hz_log(uint32_t len_ms)
{
    if (!&lvfix_hz[0] || !len_ms) return;
    static char b[480]; int n = 0; const uint32_t al = hz_alloc() - hz_alW;
    uint32_t gr = 0, aw = 0; for (int s = 0; s <= 16; s++) { gr += lvfix_hz[HZ_GR + s] - hzW[HZ_GR + s]; aw += lvfix_hz[HZ_AW + s] - hzW[HZ_AW + s]; }
    if (!aw && !gr && hz_evn == hzS[HZ_EVN_L]) { t0_log("   HZ1: sonda neaktivni (bez debug kitu / hz1 0)\n"); return; }
    n += snprintf(b + n, sizeof(b) - n, "   HZ1 okno %d ms: alloc %d/s | AW/s", (int)len_ms, (int)(al * 1000u / len_ms));
    for (int s = 0; s <= 16 && n < (int)sizeof(b) - 16; s++) { const uint32_t d = lvfix_hz[HZ_AW + s] - hzW[HZ_AW + s]; if (d) n += snprintf(b + n, sizeof(b) - n, " %x:%d", s, (int)(d * 1000u / len_ms)); }
    n += snprintf(b + n, sizeof(b) - n, " | GR/s 0xD %d (vse %d) | cerny x5 %d x1 %d | vypln posl %d us\n", (int)((lvfix_hz[HZ_GR + 13] - hzW[HZ_GR + 13]) * 1000u / len_ms),
                  (int)(gr * 1000u / len_ms), (int)(lvfix_hz[HZ_BLK5] - hzW[HZ_BLK5]), (int)(lvfix_hz[HZ_BLK1] - hzW[HZ_BLK1]), (int)lvfix_hz[HZ_FILL_US]);
    t0_log("%s", b);
    {   /* EVF1 (FX611): K4 — preskok prideleni sad v evfReadOutDone za okno (popcount ctx+0x2C po vzorcich 10×/s); posl = HZ_K1L (popcount | 3C<<8 | 38<<9 | stav 30<<12) */
        const uint32_t kn = lt_hz[HZ_K1N] - hzW[HZ_K1N], kf = lt_hz[HZ_K1F] - hzW[HZ_K1F], kp = lt_hz[HZ_K1P] - hzW[HZ_K1P], kc = lt_hz[HZ_K1C] - hzW[HZ_K1C],
                       kx = lt_hz[HZ_K1X] - hzW[HZ_K1X], kl = lt_hz[HZ_K1L];
        t0_log("   EVF1 okno: vzorku %d | plny preskok (popc >= 28) %d | castecny %d | +3C nastaven %d | bez ctx %d | posl popc %d 3C %d 38 %d stav30 %d\n", (int)kn, (int)kf, (int)kp, (int)kc,
               (int)kx, (int)(kl & 0xFFu), (int)((kl >> 8) & 1u), (int)((kl >> 9) & 1u), (int)((kl >> 12) & 0xFu)); }
    static const char *const nm[] = { "?", "DS", "LV", "KILL", "FILL0", "FILL1ms", "SSLT", "SSD", "BLK1", "BZ5ack", "BZ5done", "BZ1ack", "BZ1done", "BZLds", "EVF", "S30", "AST", "BF", "C14" };   /* EVF2: S30 = hrana stavu startu Evf (arg = stary << 4 | novy) */   /* PACE1: + bounce crop_rec (done arg = ms, 8xxx = strop); EVF1: EVF = hrana plneho preskoku (arg jako posl.) */
    const uint32_t e1 = hz_evn, e0 = (e1 - hzS[HZ_EVN_L] > HZ_EVK) ? e1 - HZ_EVK : hzS[HZ_EVN_L];
    n = snprintf(b, sizeof(b), "   HZ1 udalosti od startu kroku (%d%s):", (int)(e1 - hzS[HZ_EVN_L]), e1 - hzS[HZ_EVN_L] > HZ_EVK ? ", jen posledni" : "");
    for (uint32_t k = e0; k < e1; k++) {
        if (n > (int)sizeof(b) - 40) { t0_log("%s\n", b); n = snprintf(b, sizeof(b), "   HZ1 udalosti (pokr.):"); }   /* EVF1: radek t0_log max 511 znaku ⇒ zalomit */
        const uint32_t i = k % HZ_EVK, t = hz_evr[2u * i], ca = hz_evr[2u * i + 1u], c = ca >> 16;
        n += snprintf(b + n, sizeof(b) - n, " +%d %s %x", (int)(t - hz_tS), c < 19u ? nm[c] : "?", (unsigned)(ca & 0xFFFFu)); }
    t0_log("%s\n", b);
}
/* HZ2 (FX612): hlidani startu Evf po prepnuti. stav30 = ctx+0x30 evfVdInterrupt (4 = bezi; zamrz [M FX611 3/3] = 2 „3rd Frame“). Paka = runtime .data. */
static int hz2_ccmis = 0;   /* hz2_ccmis: OK prepnuti, po kterych ColorController drzi stary rezim (vypocet barev neodpovedel, ale nic neceka) */
static uint32_t hw_al0 = 0, hw_al_t = 0, hw_rate = 0, hw_kn = 0, hw_ph = 0, hw_okt = 0, hw_dchg = 0, hw_dlast = 0;
static int hz2_n = 0, hz2_frz = 0, hz2_skip = 0, hz2_stuck = 0, hz2_cut = 0;
static volatile int __attribute__((used, section(".data"))) hz2_max = 2;   /* OSD2: tolik zamrzu staci ⇒ zbytek prepnuti a REC vynechat, vratit rezim (0 = bez zkraceni) */
static int step_has(int act) { for (int k = 0; k < 4 && SC[sc].st[step_i].act[k].a != A_END; k++) if (SC[sc].st[step_i].act[k].a == act) return 1; return 0; }
static int step_c(int act) { for (int k = 0; k < 4 && SC[sc].st[step_i].act[k].a != A_END; k++) if (SC[sc].st[step_i].act[k].a == act) return (int)SC[sc].st[step_i].act[k].c; return -1; }   /* LCW1: c akce v kroku, -1 = neni */
static uint32_t hz_s30(void) { return &lvfix_hz[0] ? ((lt_hz[HZ_K1L] >> 12) & 0xFu) : 0xFu; }
/* REG1 (FX616): casovani cteni, ktere crop_rec v x5 prepisuje (reg_override_zoom_fps_33k: 6014 timer B, 6800, 6804 okno, 713C HEAD3 = ReadOutDone, 7150 HEAD4)
 * + 6008 timer A, 7050 HEAD1 — stin EngDrvOut (shamem_read, zadne primy MMIO). Zamrz = evfReadOutDone se nevola [M FX614] ⇒ je HEAD3 / timer B jiny nez u OK tehoz presetu? */
static void hz2_regs(const char *tag)
{
    t0_log("   HZ2 reg %s: 6008 %x 6014 %x 6800 %x 6804 %x 713C %x 7150 %x 7050 %x | ds %d sada %d\n", tag, (unsigned)shamem_read(0xC0F06008u), (unsigned)shamem_read(0xC0F06014u), (unsigned)shamem_read(0xC0F06800u),
           (unsigned)shamem_read(0xC0F06804u), (unsigned)shamem_read(0xC0F0713Cu), (unsigned)shamem_read(0xC0F07150u), (unsigned)shamem_read(0xC0F07050u), (int)lv_dispsize, &crop_x5_w ? crop_x5_w : -1);
}
/* AEWB1 (FX617): pole BadFrame / AEWB ze sondy lt_hz[HZ_K3..] + vlastni citac CBR_VSYNC (evfReadOutDone bezi?) — */
static volatile uint32_t hz_vs = 0;   /* CBR_VSYNC: jen inkrement (uloha Evf, pravidlo 4) */
/* ST1 (FX836, 01.12.): nastup stani LCD v HP1 B po snimcich. FX835 [M]: ve stani alokace MEMNAVI = presne 1 / snimek (normal B ~3, A ~7) ⇒ kruh 64 snimku
 * v CBR_VSYNC (uloha Evf: jen cteni RAM + 1 zapis bajtu, nic neblokuje): delta alokaci + zasah slurpu ML predchoziho snimku (zive prezbrojeni lvfix_slw[2],
 * SLW720 abort lvfix_s720[2] / vynechani [3]). Zmrazi se na 1. prechodu normal (>= 16 sn. s alloc >= 2) → 8 sn. po sobe s alloc <= 1. Jen okna casti 24. */
extern volatile uint32_t __attribute__((weak)) lvfix_slw[6];   /* SLW: [0]/[1] slurpu LV / REC, [2]/[3] zive prearmovani, [4]/[5] abort */
static volatile uint32_t st1_on = 0, st1_al = 0, st1_rl = 0, st1_ab = 0, st1_sk = 0, st1_low = 0, st1_hi = 0, st1_pos = 0, st1_frz = 0, st1_ft = 0, st1_lowt = 0, st1_fr = 0;
static volatile uint8_t st1_r[64];
/* R59 (02.12., FX848): v okne rozdily lvfix_r59 (cas 720p STOP -> START listu, cena HP1 rov haku na casovacich snimcich) — vyznam u definice v lvfix.c. */
extern volatile uint32_t __attribute__((weak)) lvfix_r59[8];   /* lvfix_r59_on = diag (A_R59) */
static uint32_t r9_t0[8];   /* lvfix_r59 na zacatku okna */
/* PL1 (02.12.2026 noc): plynulost nahledu na LCD PO SNIMCICH (HR1 meri jen po sekundach, LZ1 az od 100 ms).
 * V CBR_VSYNC (uloha Evf, 1x za snimek senzoru; jen v okne LV mimo REC, po rozjezdu, ne po vypinaci): cas us + zobrazovany buffer + otisk 12 slov obrazu
 * (radky 180 / 240 / 300 x 4 sloupce, necache) do kruhu PL_N — jen cteni RAM + 3 zapisy do vlastniho kruhu, zadny zapis HW, nic neceka (pravidlo 4).
 * V rl_task na konci okna (pl_log): kolik snimku senzoru prineslo NOVY obraz LCD, kolikrat LCD ukazal tyz obraz znovu (1x / 2x / 3+x po sobe)
 * a nejdelsi doba bez noveho obrazu. Ideal = novy obraz kazdy snimek. Hypotezy: H2/H3 ztrata pred displejem ⇒ opakovani / dlouhe mezery;
 * H1 nesoulad obnovy LCD s fps ⇒ tady 100 % novych (vidi jen oko). Jen INFO (prvni kalibracni beh). */
#define PL_N 512u
static uint32_t pl_t[PL_N], pl_a[PL_N], pl_h[PL_N];
static volatile uint32_t pl_n = 0, pl_on = 0;
static uint32_t pl_n0 = 0; static int pl_wa = 0;
static const uint32_t pl_off[12] = { 180u * 360u + 45u, 180u * 360u + 135u, 180u * 360u + 225u, 180u * 360u + 315u,
                                     240u * 360u + 45u, 240u * 360u + 135u, 240u * 360u + 225u, 240u * 360u + 315u,
                                     300u * 360u + 45u, 300u * 360u + 135u, 300u * 360u + 225u, 300u * 360u + 315u };   /* slova (2 px) LCD 720x480, roztec 360 slov */
/* VSX (03.12.2026, FX872): CBR_VSYNC bezi v uloze Evf TESNE PRED raw_lv_vsync (slurp, lvfix es_gate =
 * rozhodnuti SLW720 abort / vynechat) ⇒ kazda us tady muze stat nahled HFR (FX869 [M]: na 720p STOP −14 promile/us v 59.94). Mereni PL1 samo je prace v tomto
 * callbacku (12 necachovanych cteni obrazu); FX866 pridal 6 cteni RAM a 59.94 B kleslo 491 → 328 — ale jine booty (rozptyl ridi Canon STOP→START, R1) ⇒ jen ABAB.
 * Paka lt_vsx (cekani na zacatku callbacku) ODLOZENA ve FX874: FX873 [M] PL1 B − A 0 / +1 / 0 v 59.94 / 50 / 45 ⇒ misto pred es_gate neni kriticke
 * (patch archiv_kodu/2026_12_03_fx874/odlozeno). Pasivne vzdy v okne: trvani tela callbacku (C0242014 vstup / vystup) ⇒ radek „VSX“ za krok (cena sondy testu). */
static uint32_t vsx_sum = 0, vsx_n = 0, vsx_max = 0;
/* BL2 (13.12.2026, recon prechodu PR1): co uzivatel VIDI pri prechodech mezi LV, overlayi, menu a prehravacem — ve vsech typech nahledu.
 * Vzorek 1x za snimek senzoru v CBR_VSYNC (jen cteni RAM / shamem, nic neceka, pravidlo 4) a 10x/s v ticku T2, kdyz vsync stoji (LV stoji / pauza).
 * Viditelnost LV = displejovane BMP (bmp_vram_real) ve 12 bodech obrazu (y 170 / 240 / 310, x 100 / 250 / 470 / 620 — mimo stred s AF ramem)
 * + efektivni paleta (registr ze shamem, jinak tabulka Canonu; jako screenshot.c): 0x00FF0000 nebo opacity 0 / 1 = LV presvita; BMP vypnuta = LV
 * vidno; >= 6 z 12 bodu = viditelne. Stav (znak v ose): Q REC bezi, D tma (displej VYP / LV stoji / pauza), M ML menu, K overlay lvfix, A cizi
 * overlay (Applying / prehravac / intro), B cerna a1c / r0, Z zoom usera (lupa), R LV viditelne NESLOZENE, V LV viditelne slozene, ? nikdo
 * nevlastni a LV nevidno (GUI Canonu / BMP); k / a / b = overlay vlastni obrazovku, ale LV presvita (unik). Slozene / cil / zoom = lvfix
 * overlay_bl2 (predikat overlaye, 10x/s). Osa kroku = RLE (stav, cas) BL2_N behu; znacky (BL2_MK) = kdy test sahl: c rezim (SET), o / m menu
 * otevrit / Trash, e SET na Crop mood v menu (zmena rezimu jako user), f zaloha gui_stop_menu, z lupa, n Canon MENU, S / s REC start / stop, p / q prehravac start / konec, r restart LV.
 * Okno znacky = do dalsi znacky / konce kroku: R ms, unik ms, PROBLIK = viditelny beh (V / R / Z), ktery ZACAL po znacce, a po nem v temze
 * okne zase zakryti (K / A / B / D / ? / M); cil = od znacky do zacatku posledniho V / Z. Jen INFO, jen v casti Prechody (bl2_on). */
#define BL2_N 64u
#define BL2_MK 8u
enum { B2_NONE = 0, B2_Q, B2_D, B2_M, B2_K, B2_KL, B2_A, B2_AL, B2_B, B2_BL, B2_Z, B2_R, B2_V, B2_X, B2_NS };
static const char bl2_ch[B2_NS + 1] = "-QDMKkAaBbZRV?";
extern int __attribute__((weak)) overlay_bl2(void);

static volatile uint32_t bl2_on = 0, bl2_n = 0, bl2_cur = 0xFFu, bl2_vs = 0, bl2_lvs = 0, bl2_ovf = 0, bl2_mn = 0, bl2_us = 0, bl2_usn = 0, bl2_usmax = 0;
static uint32_t bl2_t[BL2_N], bl2_mt[BL2_MK]; static uint8_t bl2_s[BL2_N]; static char bl2_mc[BL2_MK];
static int bl2_vis(void)   /* LV viditelne v >= 6 z 12 bodu */
{
    if (!bmp_is_on()) return 1;
    if (((uint32_t)LCD_Palette[0] & 0xF0000000u) != 0xC0000000u) return 0;   /* tabulka palety Canonu jeste neni */
    const uint8_t *b = bmp_vram_real(); if (!b) return 0;
    static const short px[4] = { 100, 250, 470, 620 }, py[3] = { 170, 240, 310 };
    int n = 0, li = -1, v1 = 0;
    for (int j = 0; j < 3; j++) for (int i = 0; i < 4; i++) {
        const int c = b[px[i] + py[j] * BMPPITCH];
        if (c != li) { uint32_t p = shamem_read((uint32_t)LCD_Palette[3 * c]); if (!p) p = (uint32_t)LCD_Palette[3 * c + 2]; v1 = p == 0x00FF0000u || (p >> 24) <= 1u; li = c; }
        n += v1; }
    return n >= 6;
}
static int bl2_state(void)
{
    if (RECORDING) return B2_Q;
    if (gui_menu_shown()) return B2_M;
    if (!lv || LV_PAUSED || !display_is_on()) return B2_D;
    const int k = &overlay_bl2 ? overlay_bl2() : 0x11, v = bl2_vis();
    if (k & 2) return v ? B2_KL : B2_K;
    if (k & 4) return v ? B2_AL : B2_A;
    if (k & 8) return v ? B2_BL : B2_B;
    if (!v) return B2_X;
    if (!(k & 16)) return B2_Z;
    return (k & 1) ? B2_V : B2_R;
}
static void bl2_push(int s, uint32_t t)   /* RLE: novy beh jen pri zmene stavu (Evf i rl_task => pod cli) */
{
    const int o = cli();
    if ((uint32_t)s != bl2_cur) { bl2_cur = (uint32_t)s; if (bl2_n < BL2_N) { bl2_s[bl2_n] = (uint8_t)s; bl2_t[bl2_n] = t; bl2_n++; } else bl2_ovf++; }
    sei(o);
}
static void bl2_mark(char c) { if (bl2_on && bl2_mn < BL2_MK) { bl2_mc[bl2_mn] = c; bl2_mt[bl2_mn] = (uint32_t)get_ms_clock(); bl2_mn++; } }
static void bl2_reset(uint32_t now) { const int o = cli(); bl2_n = 0; bl2_cur = 0xFFu; bl2_mn = 0; bl2_ovf = 0; sei(o); if (bl2_on) bl2_push(bl2_state(), now); }
static void bl2_tick(uint32_t now) { if (!bl2_on) return; if (bl2_vs == bl2_lvs) bl2_push(bl2_state(), now); bl2_lvs = bl2_vs; }   /* vsync stoji => vzorek z ticku */
extern int __attribute__((weak)) crop_qm_set(int i);
static volatile int qm_req = 0, qm_ret = 0;   /* A_RATE: radek + 1 */
static unsigned int qm_cbr(unsigned int unused) { if (qm_req) { qm_ret = crop_qm_set(qm_req - 1); qm_req = 0; } return 0; }
/* RS1 (31.12.2026): plynulost nahledu ZA REC po snimcich v 3x3 720p HFR (cast 50). User: „za rec se to v 1050 trochu trha“; PL1 / ST1 / R59 merily jen LV,
 * za REC se LCD vzorkoval po ~100 ms (LZ1) = jednotlive vynechane snimky nebylo videt.
 * Vzorek v CBR_VSYNC (jen RAM, nic neceka): alokace MEMNAVI od minuleho snimku (<= 1 = snimek bez developu, jako ST1), otisk LCD (jako PL1)
 * a doba 720p STOP -> START tehoz snimku (lvfix_r59, rezim 2 = jen razitka). Zavislost vynechani na START je v kosich RS_US: „tentyz“ = START
 * razitkovany pred timto vzorkem, „predchozi“ = o snimek driv (ke kteremu patri, ukaze sklon).
 * RC6G: preruseni VD displeje (IRQ 0x68, VdInterruptHandler ~130 us [M LR6]) uvnitr okna STOP -> START: pocita se v pre_isr_hook DryOS (0x23D08, vzor lossrec)
 * jen po dobu mereni; okno je otevrene, kdyz posledni nove razitko lvfix_r59 je STOP [1], ne START [2]; citace podle cisla STOPu, takze nezalezi na tom,
 * ze vzorek (CBR_VSYNC = evfReadOutDone) muze padnout az za STOP dalsiho snimku. */
#define RS_SKIP 4u      /* prvnich snimku mereni se nepocita */
#define RS_MIN  300u    /* snimku pro branu (kratke REC se nehodnoti) */
#define RS_BN   8
static const uint16_t rs_us[RS_BN - 1] = { 2250, 2300, 2350, 2400, 2450, 2500, 2600 };   /* horni meze kosu (us) */
typedef struct { uint32_t fr, low, rep, ns, sum, max, bf[RS_BN], bl[RS_BN], bp[RS_BN], vn, vs, vl, ir, hs, hm; } rs_arm_t;   /* snimku, bez developu, tyz obraz, START n / sum / max, kose: snimku, bez developu tentyz / predchozi START */
static rs_arm_t rs_a;
static volatile uint32_t rs_on = 0, rs_skip = 0;   /* 0 = vyp, 1 = meri se */
static uint32_t rs_al = 0, rs_h = 0, rs_n = 0, rs_b = 0, rs_pv = 0;   /* minuly snimek: alokace, otisk LCD, pocet START, kos START, VD displeje v okne */
#define RS_ISR_PRE (*(volatile uint32_t *)0x00023D08u)   /* DryOS pre_isr_hook (r0 = cislo preruseni), 5D3 1.2.3 */
static void (*rs_isr_prev)(uint32_t) = 0;
static volatile uint32_t rs_h3t = 0;   /* cas preruseni HEAD3 (IRQ 0xD9), us citac 20 b */
static uint32_t rs_ws = 0, rs_we = 0, rs_wo = 0;   /* naposled videny pocet STOP / START, okno otevrene */
static uint16_t rs_wv[2], rs_wi[2];                /* podle cisla STOPu & 1: VD displeje v okne, vsech preruseni v okne */
static uint32_t rs_win(void)   /* volat jen s vypnutym prerusenim; 1 = okno STOP -> START otevrene */
{
    const uint32_t s1 = lvfix_r59[1], s2 = lvfix_r59[2];
    if (s1 != rs_ws) { rs_ws = s1; rs_wo = 1; rs_wv[s1 & 1u] = rs_wi[s1 & 1u] = 0; }
    if (s2 != rs_we) { rs_we = s2; rs_wo = 0; }   /* STOP i START mezi dvema prerusenimi: START je pozdejsi (dalsi STOP az za ~18 ms, tik DryOS 10 ms) */
    return rs_wo;
}
static void rs_isr(uint32_t id)   /* preruseni vypnuta: jen RAM */
{
    if (rs_isr_prev) rs_isr_prev(id);
    if (!rs_on || (&lvfix_pwr_ev && lvfix_pwr_ev)) return;
    if (id == 0xD9u) rs_h3t = MEM(0xC0242014u) | 0x80000000u;   /* RC6H: HEAD3 -> konec obsluhy; kdyz Evf jeste dela SetParam, je delsi */
    if (!rs_win()) return;
    rs_wi[rs_ws & 1u]++;
    if (id == 0x68u) rs_wv[rs_ws & 1u]++;
}
static void rs_isr_set(int on)   /* po vypinaci nic: hak zustane, rs_on 0 = pruchod */
{
    if (&lvfix_pwr_ev && lvfix_pwr_ev) return;
    const int o = cli();
    if (on && RS_ISR_PRE != (uint32_t)&rs_isr) { rs_isr_prev = (void (*)(uint32_t))RS_ISR_PRE; RS_ISR_PRE = (uint32_t)&rs_isr; }
    else if (!on && RS_ISR_PRE == (uint32_t)&rs_isr) RS_ISR_PRE = (uint32_t)rs_isr_prev;
    sei(o);
}
static uint32_t rs_hash(void)
{
    const uint32_t a = disp_addr(); uint32_t h = 2166136261u;
    if (!a) return 0;
    const volatile uint32_t *p = (const volatile uint32_t *)(a | 0x40000000u);
    for (int k = 0; k < 12; k++) h = (h ^ p[pl_off[k]]) * 16777619u;
    return h;
}
static void __attribute__((noinline)) rs_sample(void)   /* CBR_VSYNC */
{
    const uint32_t al = hz_alloc(), da = al - rs_al, h = rs_hash(), n = lvfix_r59[2], us = lvfix_r59[3], pb = rs_b, pv = rs_pv;
    const int o = cli(); const uint32_t w = rs_win(), k = (rs_ws + w) & 1u; sei(o);
    const uint32_t ht = rs_h3t, hd = ht ? (MEM(0xC0242014u) - ht) & 0xFFFFFu : 0u;
    const uint32_t vd = rs_wv[k], ir = rs_wi[k]; rs_pv = vd;   /* k = okno, ke kteremu patri posledni START (us) */
    const int same = h && h == rs_h, st = n != rs_n;
    uint32_t b = 0; while (b < RS_BN - 1u && us >= rs_us[b]) b++;
    rs_al = al; rs_h = h; rs_n = n; rs_b = b;
    if (rs_skip) { rs_skip--; return; }
    rs_arm_t *const r = &rs_a;
    r->fr++; if (same) r->rep++;
    r->hs += hd; if (hd > r->hm) r->hm = hd;
    if (st) { r->ns++; r->sum += us; if (us > r->max) r->max = us; r->bf[b]++; r->ir += ir; if (vd) { r->vn++; r->vs += us; } }
    if (da <= 1u) { r->low++; if (st) r->bl[b]++; r->bp[pb]++; if (pv) r->vl++; }
}
static unsigned int hz_vsync_cbr(unsigned int unused)
{
    const uint32_t c0 = MEM(0xC0242014u);   /* VSX: surovy us citac (20 b) */
    hz_vs++;
    if (bl2_on && !(&lvfix_pwr_ev && lvfix_pwr_ev) && !(&crop_x5_w && crop_x5_w == 1641 && lv_dispsize == 5)) {   /* BL2: 1 vzorek za snimek + cena (us).
                                     * 2K 1:1 (sada 1641) NE: tam vzorkuje jen tik (bl2_tick, 10x/s) — prace v Evf behem snimku zpozdila zbrojeni ch4
                                     * (blanking 4,4 ms) ⇒ mozaika jen v behu Transitions [M CZ5 FX1011–FX1014: 3/7/0/8 z 16 posun 22 r., bez BL2 0–1/16] */
        bl2_vs++; bl2_push(bl2_state(), (uint32_t)get_ms_clock());
        const uint32_t d = (MEM(0xC0242014u) - c0) & 0xFFFFFu; bl2_us += d; bl2_usn++; if (d > bl2_usmax) bl2_usmax = d; }
    if (rs_on && !(&lvfix_pwr_ev && lvfix_pwr_ev)) rs_sample();   /* RS1: jen za REC v casti 50 */
    if (pl_on && !(&lvfix_pwr_ev && lvfix_pwr_ev)) {   /* PL1: 1 vzorek za snimek */
        const uint32_t i = pl_n & (PL_N - 1u), a = disp_addr(); uint32_t h = 2166136261u;
        if (a) { const volatile uint32_t *p = (const volatile uint32_t *)(a | 0x40000000u); for (int k = 0; k < 12; k++) h = (h ^ p[pl_off[k]]) * 16777619u; }
        pl_t[i] = (uint32_t)get_us_clock(); pl_a[i] = a; pl_h[i] = h; pl_n++;
    }
    if (st1_on && !st1_frz) {
        const uint32_t al = hz_alloc(), rl = &lvfix_slw[0] ? lvfix_slw[2] : 0u, ab = &lvfix_s720[0] ? lvfix_s720[2] : 0u, sk = &lvfix_s720[0] ? lvfix_s720[3] : 0u;
        const uint32_t da = al - st1_al;
        st1_r[st1_pos & 63u] = (uint8_t)((da > 15u ? 15u : da) | (rl != st1_rl ? 0x10u : 0u) | (ab != st1_ab ? 0x20u : 0u) | (sk != st1_sk ? 0x40u : 0u));
        st1_pos++; st1_fr++; st1_al = al; st1_rl = rl; st1_ab = ab; st1_sk = sk;
        if (da <= 1u) { st1_lowt++; if (++st1_low >= 8u && st1_hi >= 16u) { st1_frz = st1_pos; st1_ft = (uint32_t)get_ms_clock(); } }
        else { st1_low = 0; st1_hi++; }
    }
    if (pl_on) { const uint32_t d = (MEM(0xC0242014u) - c0) & 0xFFFFFu; vsx_sum += d; vsx_n++; if (d > vsx_max) vsx_max = d; }   /* VSX: trvani callbacku */
    return CBR_RET_CONTINUE;
}
static void st1_arm(void)   /* lvtest uloha: baseline, pak zapnout (st1_on posledni) */
{
    st1_on = 0; st1_al = hz_alloc(); st1_rl = &lvfix_slw[0] ? lvfix_slw[2] : 0u; st1_ab = &lvfix_s720[0] ? lvfix_s720[2] : 0u; st1_sk = &lvfix_s720[0] ? lvfix_s720[3] : 0u;
    st1_low = st1_hi = st1_pos = st1_frz = st1_ft = st1_lowt = st1_fr = 0;
    if (&lvfix_r59[0]) for (int k = 0; k < 8; k++) r9_t0[k] = lvfix_r59[k];   /* R59: baseline okna */
    if (&lvfix_hp1f[0]) for (int k = 0; k < 16; k++) hf0[k] = lvfix_hp1f[k];
    st1_on = 1;
}
static void __attribute__((noinline)) hw1_log(void)   /* HW1: hak okna histogramu na LCD (lvfix hfr_hb_job), prirustek od minuleho okna */
{
    if (!&lvfix_hfrw[0]) return;
    static uint32_t f0 = 0, o0 = 0;
    const volatile uint32_t *d = lvfix_hfrw;
    const uint32_t c = MEM(0x2D30Cu), fn = d[HFRW_FIX], on = d[HFRW_OVER];
    const volatile uint32_t *w = (c >= 0x1000u && c < 0x20000000u) ? (const volatile uint32_t *)(c + 0xA0u) : 0;
    t0_log("   HW1 okno histogramu LCD: jobu %d, oprav +%d (okno Canonu y0 %d h %d) | smycka by prisla po %d snimcich (max %d), pozde (> 4) +%d | ted %d,%d,%d,%d\n",
           (int)d[HFRW_JOBS], (int)(fn - f0), (int)(d[HFRW_PRE] >> 16), (int)(d[HFRW_PRE] & 0xFFFFu), (int)d[HFRW_LAST], (int)d[HFRW_MAX], (int)(on - o0),
           w ? (int)w[0] : -1, w ? (int)w[1] : -1, w ? (int)w[2] : -1, w ? (int)w[3] : -1);   /* 11 konverzi = 11 argumentu */
    f0 = fn; o0 = on;
}
static void __attribute__((noinline)) r9_win_log(void)   /* R59 / HP1F / RS7: radky okna (v bloku ST1) */
{
    if (!&lvfix_r59[0]) return;
    const int pi = &crop_preset_index ? crop_preset_index : -1, b = &lvfix_hp1_on ? lvfix_hp1_on : -1;
    const uint32_t ns = lvfix_r59[2] - r9_t0[2], ss = lvfix_r59[4] - r9_t0[4], nt = lvfix_r59[5] - r9_t0[5], st = lvfix_r59[6] - r9_t0[6];
    t0_log("   R59 %s HP1 %d: START n %d prum %d us (posl %d) | HP1 rov hak %d us/sn (casovacich sn. %d) | diag %d\n",
           pi == 9 ? "59.94" : pi == 7 ? "48" : pi == 8 ? "50" : pi == 6 ? "45" : "?", b, (int)ns, ns ? (int)(ss / ns) : -1, (int)lvfix_r59[3], nt ? (int)(st / nt) : -1, (int)nt,
           &lvfix_r59_on ? lvfix_r59_on : -1);   /* 1 %s + 7 %d */
    if (&lvfix_hp1f[0]) {
        int q[16]; for (int k = 0; k < 16; k++) { q[k] = (int)(lvfix_hp1f[k] - hf0[k]); hf0[k] = lvfix_hp1f[k]; }
        t0_log("   HP1F: armed %d rychle %d index %d plne %d okna %d kanarek %d miss %d prepis %d | znamych %d plna tab %d | prefiltr sn. %d filtr %d LVF1 %d stav %d klice %d\n",
               q[1], q[2], q[3], q[4], q[5], q[6], q[7], q[8], (int)lvfix_hp1f[9], q[10], q[11], q[12], q[13], q[14], q[15]);   /* 15 %d */
    }
    if (&crop_rs7[0] && crop_rs7[0] != rs0[0]) {
        int q[7]; for (int k = 0; k < 7; k++) { q[k] = (int)(crop_rs7[k] - rs0[k]); rs0[k] = crop_rs7[k]; }
        t0_log("   RS7: restartu %d odlozeno %d | do LV %d ms (max %d) | LV nebezi po 3 s %d, Resume znovu %d, odmitnuto %d\n",
               q[0], q[1], (int)crop_rs7[2], (int)crop_rs7[3], q[4], q[5], q[6]);   /* 7 %d */
    }
}
static int st1_wa = 0;   /* ST1 zapnut v tomto okne */
static uint32_t hw_vs0 = 0, hw_vd0 = 0, hw_vs_rate = 0, hw_vd_rate = 0;
static void hz2_aewb(const char *tag)
{
    if (!&lvfix_hz[0]) return;
    const volatile uint32_t *k = &lt_hz[HZ_K3];
    t0_log("   HZ2 aewb %s: BadFrame %x | vsync %d/s VD %d/s | Evf st %d ca %x | AEWB st %d | D80 %x D84 %d A50 %d | CC 10 %d 14 %d 28 %x rshd %x alo %x | Dmode %x | C a4 %d a0 %d f70 %x z80 %d | vdh %x mask %x en %x | magic %x\n", tag,
           (unsigned)k[1], (int)hw_vs_rate, (int)hw_vd_rate, (int)k[2], (unsigned)k[3], (int)k[4], (unsigned)k[5], (int)k[6], (int)k[7], (int)k[8], (int)k[9], (unsigned)k[10], (unsigned)k[11], (unsigned)k[12],
           (unsigned)k[13], (int)k[14], (int)k[15], (unsigned)k[16], (int)k[17], (unsigned)k[18], (unsigned)k[19], (unsigned)k[20], (unsigned)k[0]);
    t0_log("   HZ2 aewb %s od startu kroku: vzorku %d | s BadFrame %d (nejdelsi rada od zapnuti %d) | AEWB st != 4: %d | D80 != 0: %d | zmen C+70 %d\n", tag, (int)(k[23] - hzS[HZ_K3 + 23]), (int)(k[22] - hzS[HZ_K3 + 22]), (int)k[27],
           (int)(k[24] - hzS[HZ_K3 + 24]), (int)(k[25] - hzS[HZ_K3 + 25]), (int)(k[26] - hzS[HZ_K3 + 26]));
}
/* CCQ1b (FX620): stav ColorCalc, rozpracovany dotaz ColorControlleru a lvface / FaceYuv ze sondy lt_hz[HZ_K4..] — .2 */
static void hz2_ccq(const char *tag)
{
    if (!&lvfix_hz[0]) return;
    const volatile uint32_t *q = &lt_hz[HZ_K4]; const uint32_t *s0 = &hzS[HZ_K4];
    t0_log("   HZ2 ccq %s: ColorCalc st %d | CC 14 %d 1C %d 18 %d 20 %d 24 %d BC0 %d BC4 %d B74 %d | PS 25C %x 260 %x | lvface st %d cbr %d det %d face %d 56C %d 5AC %d | buf %x WH %x zn %x | FACE 11410 %x 04610 %x (nativ 11d01ab / 11d0282), v x5 nativ %d z %d vzorku od startu kroku | job %d %d | magic %x\n", tag,
           (int)q[1], (int)lt_hz[HZ_K3 + 9], (int)q[2], (int)q[6], (int)q[7], (int)q[8], (int)q[3], (int)q[4], (int)q[5], (unsigned)q[9], (unsigned)q[10], (int)q[11], (int)q[12], (int)q[13], (int)q[23], (int)q[14], (int)q[15],
           (unsigned)q[16], (unsigned)q[17], (unsigned)q[18], (unsigned)q[21], (unsigned)q[22], (int)(q[24] - s0[24]), (int)(q[25] - s0[25]), (int)q[19], (int)q[20], (unsigned)q[0]);
    t0_log("   HZ2 ccq %s od startu kroku: CC+14 hran 0>1 %d (posl +%d ms) 1>0 %d (posl +%d ms) | vzorku stavu lvface 0:%d 1:%d 2:%d 3:%d 4:%d 5:%d 6:%d zmen %d | detekci %d | znacka zac %d kon %d ze %d\n", tag,
           (int)(q[26] - s0[26]), (int)(q[27] - hz_tS), (int)(q[28] - s0[28]), (int)(q[29] - hz_tS), (int)(q[30] - s0[30]), (int)(q[31] - s0[31]), (int)(q[32] - s0[32]), (int)(q[33] - s0[33]), (int)(q[34] - s0[34]), (int)(q[35] - s0[35]),
           (int)(q[36] - s0[36]), (int)(q[37] - s0[37]), (int)(q[38] - s0[38]), (int)(q[39] - s0[39]), (int)(q[40] - s0[40]), (int)(q[41] - s0[41]));
    t0_log("   HZ2 ccq %s pri DS 5 (+%d ms): ColorCalc st %d CC 14 %d 1C %d lvface st %d | pri DS 1: ColorCalc st %d CC 14 %d 1C %d | detekci: x5 pred %d, x1 %d, x5 po %d\n", tag,
           (int)(q[45] - hz_tS), (int)q[42], (int)(q[43] & 0xFFu), (int)((q[43] >> 8) & 0xFFu), (int)((q[43] >> 16) & 0xFFu), (int)(q[47] & 0xFFu), (int)((q[47] >> 8) & 0xFFu), (int)((q[47] >> 16) & 0xFFu),
           (int)(q[46] - s0[38]), (int)(q[44] - q[46]), (int)(q[38] - q[44]));
}
static void hz2_dump(const char *tag)
{
    hz2_regs(tag); hz2_aewb(tag); hz2_ccq(tag);
    if (!&lvfix_hz[0]) return;
    const volatile uint32_t *g = &lt_hz[HZ_K2G];
    t0_log("   HZ2 %s: stav30 %d alloc %d/s disp zmen %d | GC %x +24 %x +28 %x +2C %x +30 %x +34 %x +38 %x +3C %x +40 %x +44 %x +48 %x +4C %x +50 %x +54 %x +5C %x +60 %x +64 %x\n", tag, (int)hz_s30(), (int)hw_rate, (int)hw_dchg,
           (unsigned)g[0], (unsigned)g[1], (unsigned)g[2], (unsigned)g[3], (unsigned)g[4], (unsigned)g[5], (unsigned)g[6], (unsigned)g[7], (unsigned)g[8], (unsigned)g[9], (unsigned)g[10], (unsigned)g[11], (unsigned)g[12],
           (unsigned)g[13], (unsigned)g[14], (unsigned)g[15], (unsigned)g[16]);
    t0_log("   HZ2 %s: LastRamClear 25F20 %x 25F24 %x HDMI 25F28 %x 25F2C %x | ctx +34 %x +48 %x +4C %x | vzorku stavu od startu kroku 0:%d 1:%d 2:%d 3:%d 4:%d\n", tag,
           (unsigned)g[17], (unsigned)g[18], (unsigned)g[19], (unsigned)g[20], (unsigned)g[21], (unsigned)g[22], (unsigned)g[23],
           (int)(lt_hz[HZ_K2S] - hzS[HZ_K2S]), (int)(lt_hz[HZ_K2S + 1] - hzS[HZ_K2S + 1]), (int)(lt_hz[HZ_K2S + 2] - hzS[HZ_K2S + 2]), (int)(lt_hz[HZ_K2S + 3] - hzS[HZ_K2S + 3]), (int)(lt_hz[HZ_K2S + 4] - hzS[HZ_K2S + 4]));
}
/* zivost LCD: otisk 192 bodu (16×12) ZOBRAZOVANEHO bufferu 720×480 UYVY po 100 ms; tabulka 4 adres (Canon toci az 4 buffery displeje [M FX27]) —
 * zmena = jiny otisk na TEZE adrese nebo nova adresa; stoji = zadna zmena LCDF_MS (pred fotakem video).
 * Tmava scena (prumer Y < LW_DARK; FX343 [M] krok 44: monitor s textem, Y 6) se NEHODNOTI — cerne body se nemeni ani pri zivem obrazu. Jen cteni VRAM. */
#define LW_NB   4
#define LW_DARK 16u
/* T2v17 (R1, 25.10.): stani i v ROZJEZDU okna (prvni MEAS_GRACE s, nehodnoceno) jako INFO — FX344 [M]: oba zaseky LAD padly do rozjezdu ⇒
 * detektor bez pozitivni kontroly; LAD (ch5 stoji 2 s ⇒ bounce) musi dat >= ~2000 ms, zdravy rozjezd mene. */
/* PSH2 (19.11., user „nas test to nezachycuje“): tma za REC se jako „tmava scena“ nehodnotila ⇒ cerny nahled analog. bitu 0/204 svetlych prosel branou.
 * Ted: jas LCD tesne pred stiskem REC (stejne body jako lw_tick); svetly pred REC (Y >= LW_LIT) a tma >= 90 % hodnoceneho okna za REC ⇒ CHYBA F_RECDARK.
 * Tmava scena (terminal, zhasly notebook) je tmava uz pred REC ⇒ nehodnoti se (FX695 kroky 345/357/1089 [M snimky]).
 * T2E1 (24.11.): F_RECDARK nastaveny pri STOP REC zrusi KONTROLA klipu, kdyz se velikosti RAW snimku v klipu (CF cast) lisi o >= RD_SPREAD_PM promile
 * = scena se za REC menila (video pred fotakem), ne cerny nahled. [M] stala scena max 58 promile (n 86, FX729), tma za REC u stale sceny max 16 (n 15);
 * falesne poplachy 95 (FX729 krok 63) a 107 (FX703 krok 12). Skutecna vada (analog. bity bez pushe) nemeni RAW v klipu ⇒ CHYBA zustava (FX705 krok 36: 4).
 * T2E3 (12.12.): CHYBA jen kdyz je svetly i jas tesne pred startem REC (T2E2, 250–500 ms pred RECORDING; nemereno = jako drive). FX996 All krok 328:
 * stisk Y 48 → start Y 25 → za REC Y 10, push 4 EV proveden, RAW rozptyl 58 (scena ztmavla PRED startem a zustala tmava) ⇒ falesna CHYBA; jinak INFO. */
#define LW_LIT 30u
#define RD_SPREAD_PM 70u
static uint32_t rec_pre_ys = 0, rec_push0 = 0, rec_dark = 0;
static uint32_t pv_hw[2], pv_hi = 0;   /* PV2: nejsvetlejsi ze 192 bodu pred REC (slovo UYVY), tyz bod za REC, jeho poradi */
#define PVH(w) (int)(((w) >> 8) & 0xFFu), (int)(int8_t)((w) & 0xFFu), (int)(int8_t)(((w) >> 16) & 0xFFu)
static int32_t rec_pre_us = 0, rec_pre_vs = 0;   /* BARVA1: soucty U / V tychz 192 bodu tesne pred stiskem REC */
/* BARVA2 (19.12.2026, FX1108): barva za REC po tercilech jasu — 192 bodu rozdelenych podle Y tesne pred REC na tmu / stred / svetlo (64 / 64 / 64).
 * Prumer BARVA1 na gradientu schova nadech jen ve stinech (user FX1107 na sedem gradientu: „trochu cerveny tint“, prumer vyroby dU 0 dV +1). */
static uint32_t bb_w[192];   /* slova UYVY bodu tesne pred REC */
static uint8_t bb_k[192];    /* tercil bodu (0 tma, 1 stred, 2 svetlo) */
static int bb_ok = 0;        /* tercily platne pro tento REC */
static int32_t bb_pu[3], bb_pv[3], bb_py[3], bb_pn[3], bb_zu[3], bb_zv[3], bb_zy[3], bb_zn[3];   /* pred REC / za REC (body x hodnocene vzorky okna): soucty U, V, Y (2 px) a pocet */
#define BB_Y(w) (((w) >> 8 & 0xFFu) + ((w) >> 24))
static void bb_pre(void)   /* poradi podle Y (shoda = poradi bodu) ⇒ presne 64 / 64 / 64; 192 x 192 porovnani jednou za REC */
{
    for (int k = 0; k < 3; k++) bb_pu[k] = bb_pv[k] = bb_py[k] = bb_pn[k] = bb_zu[k] = bb_zv[k] = bb_zy[k] = bb_zn[k] = 0;
    for (int i = 0; i < 192; i++) { const uint32_t yi = BB_Y(bb_w[i]); int r = 0;
        for (int j = 0; j < 192; j++) { const uint32_t yj = BB_Y(bb_w[j]); r += yj < yi || (yj == yi && j < i); }
        const int k = r / 64; bb_k[i] = (uint8_t)k;
        bb_pu[k] += (int8_t)(bb_w[i] & 0xFFu); bb_pv[k] += (int8_t)((bb_w[i] >> 16) & 0xFFu); bb_py[k] += (int32_t)yi; bb_pn[k]++; }
    bb_ok = 1;
}
static int lw_hd(void) { const struct vram_info *vi = t2_run == T2P_CC ? get_yuv422_vram() : 0; return vi && vi->width >= 1920 && vi->pitch >= 3840; }
/* point of the 16 x 12 grid in UYVY words; the LCD grid read only the top 172 lines of the 1920x1080 HDMI canvas [M RC2V: Y 0 against 72 in the snapshot].
 * HDMI grid only in „Grey colour“, the other parts keep their measured limits */
static inline uint32_t lw_ix(int hd, uint32_t y, uint32_t x) { return hd ? (45u + 90u * y) * 960u + 30u + 60u * x : (20u + 40u * y) * 360u + 11u + 22u * x; }
static uint32_t lcd_yuv(int32_t *us, int32_t *vs)   /* soucet Y 192 bodu × 2 (prumer = / 384) zobrazovaneho bufferu; 0 = displej vyp / bez bufferu; BARVA1: + soucty U a V (int8 slova UYVY jako MZ1) */
{
    *us = 0; *vs = 0;
    const uint32_t a = disp_addr();
    if (!a || !display_is_on()) return 0;
    const volatile uint32_t *p = (const volatile uint32_t *)(a | 0x40000000u);
    uint32_t ys = 0; int32_t u = 0, v = 0; const int hd = lw_hd();
    if (us == &rec_pre_us) { pv_hw[0] = pv_hw[1] = 0; bb_ok = 0; }
    for (uint32_t y = 0; y < 12u; y++) for (uint32_t x = 0; x < 16u; x++) {
        const uint32_t w = p[lw_ix(hd, y, x)];
        if (us == &rec_pre_us) bb_w[y * 16u + x] = w;   /* BARVA2 */
        if (us == &rec_pre_us && (w & 0xFF00u) > (pv_hw[0] & 0xFF00u)) { pv_hw[0] = w; pv_hi = y * 16u + x; }
        ys += ((w >> 8) & 0xFFu) + (w >> 24); u += (int8_t)(w & 0xFFu); v += (int8_t)((w >> 16) & 0xFFu); }
    *us = u; *vs = v;
    if (us == &rec_pre_us) bb_pre();   /* BARVA2: tercily tychz bodu */
    return ys;
}
static uint32_t lcd_ys(void) { int32_t u, v; return lcd_yuv(&u, &v); }
static uint32_t rs_y0 = 0, rs_y1 = 0, rs_t = 0, rs_t1 = 0;   /* T2E2 (26.11., INFO): jas LCD po 250 ms mezi stiskem REC a RECORDING (All fx745 krok 260: REC bezi za 2270 ms, scena ztmavla mezitim) */
extern volatile uint32_t __attribute__((weak)) lvdbg_rd[6];   /* RECF2 (FX816): raw detect mlv_lite pri startu REC (lvdbg, RAM) */
extern volatile uint32_t __attribute__((weak)) mlvl_mem[11];   /* RECF2 (FX815): mlv_lite pamet ([0] realokaci [1] bez pameti [3] uvolneno po REC [5] obnova v klidu [6] REC bez bufferu [7] odmitnuto) */
/* MK1 (15.12.): kazdy stisk / opravu MS1 se stavem do kruhu E80 lvdbg (vypis E80Sxx.TXT pri Err; bez lvdbg nic). kv: 0-7 klavesa (E1 REC stop, E2 prehravac quit,
 * E3 ML menu zavrit, E4 Canon PLAY, E5 Canon MENU, E6 lupa x1, F0 zacatek kroku), 8 lv, 9 LV_PAUSED, 10-13 gui_state, 14 REC, 15 PLAY Canonu, 16 ML menu,
 * 17-20 shooting_type, 21 prehravac, 22 mlv_lite drzi pamet. */
extern void e80_prop(int kind, uint32_t v) __attribute__((weak));
extern volatile uint32_t __attribute__((weak)) lvfix_kp1[3];   /* KP1 (lvfix) */
static int ms_memh(void) { return (&mlvl_mem[0] && mlvl_mem[10]) ? 1 : 0; }
static void ms_ev(uint32_t k, int pl)
{
    if (!e80_prop) return;
    e80_prop(6, (k & 0xFFu) | (lv ? 0x100u : 0u) | (LV_PAUSED ? 0x200u : 0u) | (((uint32_t)gui_state & 0xFu) << 10) | (RECORDING ? 0x4000u : 0u)
             | (is_play_mode() ? 0x8000u : 0u) | (gui_menu_shown() ? 0x10000u : 0u) | (((uint32_t)shooting_type & 0xFu) << 17) | (pl ? 0x200000u : 0u)
             | (ms_memh() ? 0x400000u : 0u));
}
extern volatile uint32_t __attribute__((weak)) lvdbg_vq[2];   /* VQ1 (lvdbg E80): [0] stav automatu VramStage, [1] udalosti V */
extern volatile uint32_t __attribute__((weak)) mlvl_qrec[3];   /* QREC1 (mlv_lite): REC blokovan mimo ciste LV ([0] pocet, [1] stav posledniho, [2] cas) */
extern volatile uint32_t __attribute__((weak)) mlvl_cw[5];   /* mlv_lite CW1: cekani konce REC na kompresi */
extern volatile uint32_t __attribute__((weak)) lvfix_dg_ttl;   /* lvfix straz DMA: Add pri bezici kompresi */
static void ms_sum(void)
{
    if (&lvfix_kp1[0]) t0_log("   KP1 klaves blokovano pri rozjezdu REC %d (posledni %d), zamek uvolnen mimo LV %d\n", (int)lvfix_kp1[0], (int)lvfix_kp1[1], (int)lvfix_kp1[2]);   /* 3 = 3 */
    t0_log("   QREC1 REC mimo ciste LV blokovano %d (stav posledniho %x: gui 0-3, displej 10, pauza 20, ML menu 40, pamet 80; t %d)\n",
           &mlvl_qrec[0] ? (int)mlvl_qrec[0] : -1, &mlvl_qrec[0] ? (unsigned)mlvl_qrec[1] : 0u, &mlvl_qrec[0] ? (int)mlvl_qrec[2] : -1);   /* 3 = 3 */
    t0_log("   VQ1 stav VramStage %d | udalosti V %d\n", &lvdbg_vq[0] ? (int)lvdbg_vq[0] : -1, &lvdbg_vq[0] ? (int)lvdbg_vq[1] : -1);   /* 2 = 2 */
    t0_log("   MK1 odchod Canonu z LV (typ 0) %d | LV start / stop pri drzene pameti mlv_lite: %d / %d | realokaci mlv_lite v kroku %d\n",
           (int)ms_t0n, (int)ms_lvs, (int)ms_lvh, &mlvl_mem[0] ? (int)(mlvl_mem[0] - ms_m0) : -1);   /* 4 konverze = 4 argumenty */
    if (&mlvl_cw[0]) t0_log("   CW1 konec REC (od zapnuti): klipu s bezici kompresi %d, cekani max %d ms, limit %d, zahozeno snimku %d, v kompresi pri uvolneni pameti %d\n",
           (int)mlvl_cw[0], (int)mlvl_cw[1], (int)mlvl_cw[2], (int)mlvl_cw[3], (int)mlvl_cw[4]);   /* 5 = 5 */
    if (&lvfix_dg_ttl) t0_log("   DGT straz DMA (od zapnuti): konec LV s bezicim vstupem komprese, kanal 19 nechan bezet %d x\n", (int)lvfix_dg_ttl);   /* 1 = 1 */
}
extern volatile uint32_t __attribute__((weak)) mlvl_rd2[4];   /* RD2 (FX817): mlv_lite raw detect pri kazdem startu REC ([0] startu, [1] OK, [2] pokusu, [3] ms; duvody = kit) */
static uint32_t rd2_s0 = 0; static int rd2_fail_step = 0, rd2_nfail = 0;   /* RD2: start pri stisku; krok selhal na raw detect; pocet takovych selhani v behu */
static uint32_t rf_qr0 = 0; static int rf_dsp = -1, rf_ldi = -1, rf_gs = -1;   /* RECF4 (FX1097): pri stisku REC displej / liveview_display_idle / gui_state + mlvl_qrec[0] (k27 FX1096) */
static uint32_t rf_uil = 0, rf_mem[11];   /* RECF2: icu_uilock a mlvl_mem PRI stisku REC (FX814 K14: klavesa k mlv_lite nedosla; konzole UILock + No memory suites) */
/* C8 (FX930, INFO): row / column stripe metric of the displayed LCD buffer during REC (every 300 ms from 1 s into REC): per row the sum
 * of 24 samples (Y: 48), d2 = |2 m(y-1) - m(y-2) - m(y)| over rows 60..419, mean per measurement; horizontal rows => high row d2 (U/V =
 * colour), vertical stripes => high column d2. Detector of the Centre 8-bit rows (37AD0, 08.12.: fixed V 6-8, broken 104-264
 * with the lens cap) and of the 30.10. column stripes (H Flat). */
static uint32_t c8_t = 0, c8_n = 0, c8_s[3], c8_c[3], c8_h5n0 = 0, c8_h5s0 = 0, c8_ad0 = 0; static int c8_rc = 1;
static void c8_rec_pre(void)
{
    c8_t = 0; c8_n = 0; c8_s[0] = c8_s[1] = c8_s[2] = 0; c8_c[0] = c8_c[1] = c8_c[2] = 0; c8_rc = 1;
    c8_h5n0 = &lvfix_hf5[0] ? lvfix_hf5[0] : 0u; c8_h5s0 = &lvfix_hf5[0] ? lvfix_hf5[1] : 0u;
    c8_ad0 = (uint32_t)shamem_read(0xC0F37AD0u);   /* rule 14: readback of the 37AB8 block width at REC start */
}
static void c8_tick(uint32_t now, const volatile uint32_t *p)
{
    if (!RECORDING) return;
    if (!c8_t) { c8_t = now | 1u; return; }
    if (c8_rc == 1) { if (now - c8_t < 1000u) return; c8_rc = 0; c8_t = now | 1u; return; }   /* 1 s into REC */
    if (now - c8_t < 300u) return;
    c8_t = now | 1u;
    uint32_t acc[3] = { 0, 0, 0 }; int32_t pm[3] = { 0, 0, 0 }, pp[3] = { 0, 0, 0 };
    for (uint32_t y = 60u; y < 420u; y++) {
        int32_t sm[3] = { 0, 0, 0 };
        for (uint32_t x = 0; x < 24u; x++) { const uint32_t w = p[y * 360u + 15u + 14u * x]; sm[0] += (int32_t)(((w >> 8) & 0xFFu) + (w >> 24)); sm[1] += (int8_t)(w & 0xFFu); sm[2] += (int8_t)((w >> 16) & 0xFFu); }
        if (y >= 62u) for (int c = 0; c < 3; c++) { const int32_t d = 2 * pm[c] - pp[c] - sm[c]; acc[c] += (uint32_t)(d < 0 ? -d : d); }
        for (int c = 0; c < 3; c++) { pp[c] = pm[c]; pm[c] = sm[c]; }
    }
    for (int c = 0; c < 3; c++) c8_s[c] += acc[c] / 358u;
    {   /* FX932: svisle pruhy = d2 pres SLOUPCE (slova 20..339, soucet 24 radku 60..405 po 15) */
        uint32_t ac[3] = { 0, 0, 0 }; int32_t qm[3] = { 0, 0, 0 }, qp[3] = { 0, 0, 0 };
        for (uint32_t x = 20u; x < 340u; x++) {
            int32_t sm[3] = { 0, 0, 0 };
            for (uint32_t k = 0; k < 24u; k++) { const uint32_t w = p[(60u + 15u * k) * 360u + x]; sm[0] += (int32_t)(((w >> 8) & 0xFFu) + (w >> 24)); sm[1] += (int8_t)(w & 0xFFu); sm[2] += (int8_t)((w >> 16) & 0xFFu); }
            if (x >= 22u) for (int c = 0; c < 3; c++) { const int32_t d = 2 * qm[c] - qp[c] - sm[c]; ac[c] += (uint32_t)(d < 0 ? -d : d); }
            for (int c = 0; c < 3; c++) { qp[c] = qm[c]; qm[c] = sm[c]; }
        }
        for (int c = 0; c < 3; c++) c8_c[c] += ac[c] / 318u;
    }
    c8_n++;
}
extern volatile uint32_t __attribute__((weak)) crop_pv_n[4];   /* PV3: telemetrie jasu nahledu za REC */
static uint32_t pv_s0[2];   /* PV3: citace [2] [3] pred REC */
static int pv_bad = 0;      /* PV3: REC casti 43 s jinym jasem / barvou nez pred REC */
static void rec_pre(void) { rf_qr0 = &mlvl_qrec[0] ? mlvl_qrec[0] : 0u; rf_dsp = display_is_on(); rf_ldi = liveview_display_idle(); rf_gs = (int)gui_state; c8_rec_pre(); if (&crop_pv_n[0]) { pv_s0[0] = crop_pv_n[2]; pv_s0[1] = crop_pv_n[3]; crop_pv_n[0] = crop_pv_n[1] = 0; } rd2_s0 = &mlvl_rd2[0] ? mlvl_rd2[0] : 0u; rd2_fail_step = 0; rf_uil = (uint32_t)icu_uilock; for (int k = 0; k < 11; k++) rf_mem[k] = &mlvl_mem[0] ? mlvl_mem[k] : 0xFFFFFFFFu; rec_pre_ys = lcd_yuv(&rec_pre_us, &rec_pre_vs); rec_push0 = CT ? *CT->push_n : 0u; rs_y0 = rs_y1 = rs_t = rs_t1 = 0u;   /* PSH2: tesne pred stiskem REC */
    diso_n1r = &crop_diso_n1 ? crop_diso_n1 : 0; diso_ndr = &crop_diso_nd ? crop_diso_nd : 0; }   /* T2F S4: citace Dual ISO pri startu REC */
static uint32_t lw_a[LW_NB], lw_h[LW_NB], lw_n = 0, lw_tchg = 0, lw_max = 0, lw_dark = 0, lw_tl = 0, lw_seen = 0, lw_evms = 0, lw_gmax = 0;
static int32_t lw_usum = 0, lw_vsum = 0;   /* BARVA1: soucty U / V (192 bodu x vzorek) hodnocenych vzorku okna */
static int32_t lw_gm = 0, lw_gu = 0, lw_gv = 0; static uint32_t lw_gy = 0, lw_gt = 0, lw_g0 = 0;   /* BARVA3 (GC1): greenest sample (lowest U + V) since lw_reset, LV start included */
static uint32_t lw_ysum = 0, lw_yn = 0;   /* PSH5: prumer Y hodnocenych vzorku okna (kalibrace pushe za REC proti „LCD pred REC Y“) */
/* LZ1 (01.12., c): z TYCHZ 192 bodu lw_tick (0 novych cteni VRAM):
 *  (a) otisk po radcich mrizky (12) na teze adrese + cas posledni zmeny radku ⇒ CASTECNE stani (pas bez zmeny, zbytek zivy; FX817/FX818 spodek [M] dnesni lw nevidel);
 *      radek s prumerem Y < LW_DARK (letterbox 720p = konstantni 0) se nehodnoti;
 *  (b) navrat na znamou adresu po >= 1,5 periody prepisu (LW_NB bufferu v rotaci / fps) beze zmeny otisku = buffer nebyl prepsan = opakovany snimek
 *      (zdrava pipeline: sum meni kazde slovo, zive okno L/M shodnych slov <= 7 % [M FX820–FX834]);
 *  (c) body s magentou (U >= MZ_MU a V >= MZ_MV) na vzorek ⇒ cetnost „disco“ mozaiky (archiv: mozaika 22/25 snimku >= LW_MG bodu, cista scena max 6 z 3309). */
#define LW_GR 12u
#define LW_MG 8u
static uint32_t lw_rh[LW_NB][LW_GR], lw_rt[LW_GR], lw_tv[LW_NB];   /* LZ1: otisk radku mrizky na adrese, cas posledni zmeny radku, cas posledni navstevy adresy */
static uint32_t lw_rmax = 0, lw_rmr = 0, lw_rmy = 0, lw_rv = 0, lw_rs = 0, lw_mg = 0, lw_mgn = 0, lw_mgmax = 0, lw_mgt = 0, lw_mgs = 0;
/* MZ2 (12.12., recon, INFO): FX996 All kroky 376/378/379 (2K 16:9 1:1) = magenta jen na zacatku okna LV (1. hodnoceny vzorek, pak 5–12 vzorku, snimek M
 * na konci okna cisty) a snimek L = TAZ scena jako M, jen zesilena (tma = barevny sum, svetla = magenta) ⇒ zisk / push na prvnich snimcich?
 * Pasivne: magenta i v rozjezdu (dosud nehodnocena), cas posledniho magenta vzorku a stav registru (jen stin shamem, zadne MMIO) v 1. magenta vzorku
 * a v 1. cistem po nem: push C0F42744 (crop_rec REC / lvplay), bity 0815C, odbocka RAW 37014, oblast prepro 37A70/37B8C/37AD0, HIV 08184, SHAD_GAIN 08030,
 * SSLT zisk 42748; a1 lvfix bezi, push lvplay, pocet REC s pushem (crop_rec). */
#define MZ2_N 10
static const uint32_t mz2_reg[MZ2_N] = { 0xC0F42744u, 0xC0F0815Cu, 0xC0F37014u, 0xC0F37A70u, 0xC0F37B8Cu, 0xC0F37AD0u, 0xC0F08184u, 0xC0F08030u, 0xC0F42748u, 0xC0F38024u };
static uint32_t mz2_t[2], mz2_r[2][MZ2_N], mz2_a1[2], mz2_pp[2], mz2_pn[2], lw_mgr = 0, lw_mgl = 0;   /* [0] 1. magenta vzorek, [1] 1. cisty po nem */
extern int __attribute__((weak)) lvfix_a1_active(void);   /* lvfix: a1 / OG2 develop z RAM bezi */
extern int __attribute__((weak)) lvplay_iso_push(void);   /* lvplay: push C0F42744, ktery prave chce (0 = zadny) */
extern volatile uint32_t __attribute__((weak)) lvfix_es2l[10];   /* ES2L (lvfix): 2K 1:1 v LV zbrojeni ch4 pri x5 STOP: [0] STOP [1] zbrojeno [2] abort [3] bezel i po abortu [4] bez cile [5] ML slurp preskocen [6] nevyuzito [7] duvody OR [8] x5a1_wt [9] STOP bez podminek */
static uint32_t es2l0[10];   /* ES2L: stav citacu na zacatku okna */
extern volatile uint32_t __attribute__((weak)) lvfix_bl1[10], lvfix_mc1[4];   /* BL1 / MC1 (lvfix): nekryte nesložene LV, zavirani ML menu pod cernou */
static int kw_key = 0, kw_ph = 0, kw_n = 0, kw_np = 0, kw_ds0 = 0; static uint32_t kw_ms = 0, kw_t = 0;   /* PR1: A_KEY / A_WAIT; PR2: max stisku, stisknuto, zoom na zacatku */
#define MN_WMAX 1200u   /* nejvys tolik ms smi radek RAW video po SET ukazovat stare rozliseni (menu ho obnovuje po 250 ms) */
static int mn_cm = 0, mn_pd0 = -1, mn_pd1 = -1;   /* PR1: A_MENU 1 = SET na Crop mood (0 vyp, 1 ceka, 2 stisknuto); pending pred SET / pri Trash */
/* PR2 (13.12.): volby Crop mood kroku se zmenou rezimu (A_MENU 1) se zapisi az v OTEVRENEM ML menu tesne pred SET, jako je meni user —
 * zapis pred menu menil cil lvfix pri bezicim starem rezimu ⇒ 1,9 s „R“ v ose, artefakt testu [M FX1010 krok 2]. */
static act_t mn_dq[3]; static int mn_dqn = 0;
static int mn_defer(const act_t *a)
{
    int m = 0; for (int k = 0; k < 4 && SC[sc].st[step_i].act[k].a != A_END; k++) if (SC[sc].st[step_i].act[k].a == A_MENU) m = SC[sc].st[step_i].act[k].c >= 2 ? 2 : 1;
    if (mn_dqn >= 3 || !(m == 2 || (m && bl2_on))) return 0;
    mn_dq[mn_dqn++] = *a; return 1;
}
static int mn_apply(void)   /* 1 = volba odmitnuta */
{
    int bad = 0;
    for (int i = 0; i < mn_dqn; i++) {
        const act_t *q = &mn_dq[i]; const int c = (int)q->c; int r = 0;
        if (q->a == A_CMS) r = CT->t2set(c & 0xFF, (c >> 8) & 0xFF);
        else if (q->a == A_CMO) { r = CT->t2opt((c >> 8) & 0xFF, c & 0xFF); if (r != (c & 0xFF)) r = -1; }
        else { CT->prevset(c); t2_prev = c; }
        t0_log("   v menu: %s %x ⇒ %d\n", q->a == A_CMS ? "rezim" : q->a == A_CMO ? "volba" : "Preview", (unsigned)c, r);
        bad |= r < 0; }
    mn_dqn = 0; return bad;
}
/* RC6B (31.12.2026, user: „hned po kliknuti se neukaze spravny rozliseni v rawvideo … z 1080 na 1050“): A_MENU 3. Radek RAW video pred SET (volba uz zapsana), po navratu menu
 * i pri Trash musi ukazat rozliseni zvoleneho rezimu; menu se samo vrati do podmenu; 0 cekajicich zmen. mn_s: [0] SET [1] menu zavreno [2] menu zpet (ms) */
static uint32_t mn_s[3], mn_w = 0, mn_rr = 0; static char mn_rv[2][24], mn_r1[24];   /* mn_w = ms cekani na spravny radek pri Trash (0 = hned), mn_rr = opakovanych cteni, mn_r1 = 1. precteny text */
/* menu.c vraci ukazatel na SDILENY staticky text a zamek pusti drive, nez ho zkopirujeme ⇒ prave kreslene podmenu ho prepise jinym radkem (RC6I [M] 3x „1.00x“ = radek Crop).
 * RAW video zapnute zacina vzdy „ON, “ ⇒ jiny text = cizi radek, cist znovu (nejvys 6x); trvale jiny text zustane a je CHYBA. */
static void mn_raw(int k)
{
    for (int i = 0; i < 6; i++) {
        struct menu_display_info info; const char *v = menu_get_str_value_from_script("Movie", "RAW video", &info);
        snprintf(mn_rv[k], sizeof(mn_rv[k]), "%s", v ? v : "-");
        if (!strncmp(mn_rv[k], "ON, ", 4)) return;
        mn_rr++; }
}
static int mn_raw_ok(void)   /* pri Trash: ukazuje radek RAW video zvoleny rezim? (nativ = nehodnoceno) */
{
    int w = 0, h = 0; char ex[24]; mn_raw(1);
    if (!mn_w) snprintf(mn_r1, sizeof(mn_r1), "%s", mn_rv[1]);
    if (!CT->rec_dims(&w, &h)) return 1;
    snprintf(ex, sizeof(ex), "ON, %dx%d", w, h);
    return !strcmp(mn_rv[1], ex);
}
static int mn_set_verdict(void)   /* pri Trash; 1 = OK */
{
    int w = 0, h = 0; char ex[24]; const int dm = CT->rec_dims(&w, &h), sub = is_submenu_or_edit_mode_active(), pd = CT->pending();
    snprintf(ex, sizeof(ex), "ON, %dx%d", w, h);
    /* RC6D (31.12.2026, user: „1050 na 1080 jen black screen“): displej zapnuty, podsviceni opravdu sviti (C0238080 bit 6, pise ho BackLightOn FF12D0BC) a hlavicka menu je v zobrazenem bufferu (42, u vysokeho podmenu ramecek 45); jen LCD */
    const int lcd = !hdmi_code, dsp = display_is_on() ? 1 : 0, bl = MEM(0xC0238080u) & 0x40u ? 1 : 0, px = bmp_vram_real()[2 + 10 * BMPPITCH], hd = px != COLOR_EMPTY && px != COLOR_BLACK, vis = !lcd || (dsp && bl && hd);
    const int nat = !dm, ok = vis && !pd && sub && (nat || (!strcmp(mn_rv[0], ex) && !strcmp(mn_rv[1], ex))) && (!mn_s[1] || mn_s[2]);
    t0_log("   MSET displej zapnuty %d, podsviceni %d, menu vykresleno %d (ceka 1 1 1%s) | menu cekalo na displej %d ms | od zapnuti: displej zapnul ML %d, nechan Canonu %d => %s\n", dsp, bl, hd, lcd ? "" : ", HDMI nehodnoceno",
           &crop_rs7[0] ? (int)crop_rs7[7] : -1, &display_on_c[0] ? (int)display_on_c[0] : -1, &display_on_c[0] ? (int)display_on_c[1] : -1, vis ? "OK" : "CHYBA (cerna obrazovka)");   /* 8 = 8 */
    t0_log("   MSET RAW video pred SET „%s“, po „%s“, zvoleny rezim „%s“%s | podmenu %d (ceka 1), cekajici zmena %d (ceka 0)", mn_rv[0], mn_rv[1], ex, nat ? " (nativ, nehodnoceno)" : "", sub, pd);   /* 6 = 6 */
    t0_log(" | menu zavreno +%d ms, zpet +%d ms (-1 = zustalo otevrene) | 6804 %x | preset +%d ms (pozde %d) => %s\n", mn_s[1] ? (int)(mn_s[1] - mn_s[0]) : -1, mn_s[2] ? (int)(mn_s[2] - mn_s[0]) : -1,
           (unsigned)shamem_read(0xC0F06804u), &crop_cvm[0] ? (int)crop_cvm[8] : -1, &crop_cvm[0] ? (int)crop_cvm[9] : -1, ok ? "OK" : "CHYBA");   /* 6 = 6 */
    t0_log("   MSET radek po SET: 1. cteni „%s“, spravny po dalsich %d ms (0 = hned, >= %d = vubec) | cizi radek precten %d x (INFO)\n", mn_r1, (int)mn_w, (int)MN_WMAX, (int)mn_rr);   /* 4 = 4 */
    return ok;
}
static uint32_t mn_tr = 0;   /* MC1: ML menu v kroku zavreno klavesou Trash (1) / zalohou gui_stop_menu (2) */
static void mz2_obs(uint32_t now, int m)
{
    const int k = m ? 0 : 1;
    if (mz2_t[k] || (k == 1 && !mz2_t[0])) return;   /* cisty se bere jen po 1. magente */
    mz2_t[k] = now | 1u;
    for (int i = 0; i < MZ2_N; i++) mz2_r[k][i] = (uint32_t)shamem_read(mz2_reg[i]);
    mz2_a1[k] = &lvfix_a1_active ? (uint32_t)lvfix_a1_active() : 0xFFFFFFFFu;
    mz2_pp[k] = &lvplay_iso_push ? (uint32_t)lvplay_iso_push() : 0xFFFFFFFFu;
    mz2_pn[k] = CT ? *CT->push_n : 0xFFFFFFFFu;
}
static void lw_reset(uint32_t now) { lw_gy = 0; lw_g0 = now; lw_ysum = 0; lw_yn = 0; lw_usum = 0; lw_vsum = 0; for (int k = 0; k < 3; k++) bb_zu[k] = bb_zv[k] = bb_zy[k] = bb_zn[k] = 0; for (int k = 0; k < LW_NB; k++) lw_a[k] = 0; lw_n = 0; lw_tchg = now; lw_max = 0; lw_dark = 0; lw_tl = 0; lw_seen = 0; lw_evms = 0; lw_gmax = 0;
    for (uint32_t r = 0; r < LW_GR; r++) { lw_rt[r] = now; } lw_rmax = lw_rmr = lw_rmy = lw_rv = lw_rs = lw_mg = lw_mgn = lw_mgmax = lw_mgt = lw_mgs = 0;   /* LZ1 */
    mz2_t[0] = mz2_t[1] = 0; lw_mgr = lw_mgl = 0;   /* MZ2 */
    if (&lvfix_es2l[0]) for (int k = 0; k < 10; k++) es2l0[k] = lvfix_es2l[k]; }   /* ES2L */
/* BARVA1 (16.12.2026, FX1056): jas a barva nahledu za REC proti LCD tesne pred REC — tychz 192 bodu (lcd_yuv / lw_tick, 0 novych cteni VRAM).
 * T2 All FX1054 pri ISO 12800 [M]: za REC 12 / 10 / 9 / 8 b median Y za/pred 0,38-0,51 (14 b 0,97) a zeleny nadech pres cely obraz (pozorovano na LCD).
 * Krok sam = INFO (scena = video na monitoru se meni: radky n 3-4 v archivu 450-1290 promile = sum). Verdikt behu: kazdy zaznam normovan
 * 14 b TEZE skupiny (1x3 / 3x3 / 1x1 podle Preview / 5.8K) a ISO (14 b za/pred se mezi skupinami lisi: 1x1 Full ~0,75, Centre ~1,25 [M archiv]),
 * median radku skupina x push (a vsechny skupiny) s n >= 8. Offline simulace nad logy 11 bran (jen Y): ISO 1600 / 6400 brany 0 CHYB
 * (min 711), FX1054 ISO 12800 17 / 17 CHYBA (249-436), FX996 1x1 Full 10 / 9 b 548-568 (Y 123 → 24 za REC = skutecny nalez, T2 ho nemerila).
 * Prah U / V nekalibrovany (stare logy U / V za REC nemaji) — kalibruje cast RP1 (ISO 3200 / 8000 cekat OK, ISO 12800 CHYBA).
 * Zaznamy v malloc pri startu casti (blok modulu je u meze ERR70 ⇒ ne .bss); bez bufferu = MEZERA (brana NEUPLNA). */
#define BV_N    256    /* zaznamu (1 REC = 1 zaznam; brana ~230 REC, RP1 3 x 37) */
#define BV_NMIN 8      /* min. zaznamu radku pro verdikt i 14 b reference (n 3-4 = sum sceny) */
#define BV_YMIN 700    /* median Y za/pred normovany 14 b skupiny < 700 promile = CHYBA (archiv: dobre brany >= 711, FX1054 <= 436) */
#define BV_UV   5      /* |median dU| nebo |median dV| (normovano 14 b skupiny) >= 5 = CHYBA (Flat bez zdvihu cerne byl V -19 [M 30.10.]) */
#define BV_Y14  850    /* PV1: 14 b skupiny sama (n >= 8): median Y za/pred < 850 promile = CHYBA (1x3 / 3x3 v archivu 910–1010, 1x1 bez opravy 730–870) */
#define BV_G    6
#define BV_YLIT 20     /* LCD pred REC Y >= 20 (tmava scena = nezapocteno; ISO 3200 v RP1 je o 2 EV tmavsi nez 12800) */
typedef struct { uint8_t iso, push, grp, rsv; int16_t yr; int8_t du, dv; } bv_t;
static bv_t *bv_r = 0; static int16_t *bv_tm = 0;   /* malloc(BV_N x (8 + 2) B) pri startu casti, free v t0_free */
static int16_t bv_ry[BV_G], bv_ru[BV_G], bv_rv[BV_G], bv_rn[BV_G];   /* ref 14 b skupin pro prave hodnocene ISO (bv_ref); bv_rn < 0 = nahradni */
static int bv_n = 0, bv_drop = 0, bv_fail = 0, bv_cn = 0, bv_fiso[4], rp_n[4], rp_f[4], rp_r0 = 0;   /* rp_*: cast RP1 (kroky podle ISO, kola usera) */
static int iso_bad = 0, iso_last = 0;   /* ISO1: kroky mimo ISO 8000 (raw 123) — podminka brany; FX1054 bezel na 12800 a den brany neplatil */
static const uint8_t rp_iso[3] = { 128, 123, 112 };   /* RP1: ISO kola 1 / 2 / 3 = 12800 (kontrola reprodukce) / 8000 (podminka brany) / 3200 (reference barvy) */
static const char *const bv_gn[BV_G] = { "1x3", "3x3", "OFF", "1x1 Centre", "1x1 Full", "1x1 5.8K" };
static int bv_grp(const char *nm)   /* skupina podle jmena kroku (1x1: Preview ze jmena, MX2 1x1 = Full) */
{
    if (!strncmp(nm, "1x3", 3)) return 0;
    if (!strncmp(nm, "3x3", 3)) return 1;
    if (strncmp(nm, "1x1", 3)) return 2;
    if (strstr(nm, "5.8K")) return 5;
    if (strstr(nm, "Centre")) return 3;
    return 4;
}
static int bv_rdiv(int32_t a, int32_t d) { return a >= 0 ? (int)((a + d / 2) / d) : -(int)((-a + d / 2) / d); }   /* zaokrouhlene deleni se znamenkem */
static int bv_clamp(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }
static int bv_isoi(int r) { return r == 112 ? 0 : r == 123 ? 1 : r == 128 ? 2 : 3; }   /* ISO 3200 / 8000 / 12800 / jine */
static int bv_q(int iso, int grp, int push, int norm, int q)   /* median veliciny q (0 Y za/pred, 1 dU, 2 dV); grp < 0 = vsechny skupiny, push < 0 = vsechny > 0; pocet do bv_cn */
{
    int n = 0;
    for (int i = 0; i < bv_n; i++) {
        const bv_t *r = &bv_r[i]; const int g = r->grp;
        if (r->iso != iso || (grp >= 0 && g != grp) || (push >= 0 ? r->push != push : !r->push)) continue;
        bv_tm[n++] = (int16_t)(q == 0 ? (norm ? bv_clamp(r->yr * 1000 / (bv_ry[g] > 0 ? bv_ry[g] : 1), 0, 30000) : r->yr)
                               : q == 1 ? r->du - (norm ? bv_ru[g] : 0) : r->dv - (norm ? bv_rv[g] : 0));
    }
    for (int i = 1; i < n; i++) { const int16_t x = bv_tm[i]; int j = i - 1; while (j >= 0 && bv_tm[j] > x) { bv_tm[j + 1] = bv_tm[j]; j--; } bv_tm[j + 1] = x; }
    bv_cn = n;
    return n <= 0 ? 0 : (n & 1) ? bv_tm[n / 2] : (bv_tm[n / 2 - 1] + bv_tm[n / 2]) / 2;
}
static void bv_ref(int iso)   /* ref = 14 b skupiny (n >= BV_NMIN), jinak 14 b vsech skupin teze ISO (n >= BV_NMIN), jinak Y 1000 promile, U V 0.
                               * CC1: drive n >= 2 — FX1075 All [M]: Centre 14 b n 4 (839 / 3235 / 1783 / 1008) => ref 1395 => falesna „tma“ 660 (absolutne 921) */
{
    const int ay = bv_q(iso, -1, 0, 0, 0), na = bv_cn, au = bv_q(iso, -1, 0, 0, 1), av = bv_q(iso, -1, 0, 0, 2);
    for (int g = 0; g < BV_G; g++) {
        const int y = bv_q(iso, g, 0, 0, 0), n = bv_cn;
        if (n >= BV_NMIN) { bv_ry[g] = y; bv_ru[g] = bv_q(iso, g, 0, 0, 1); bv_rv[g] = bv_q(iso, g, 0, 0, 2); bv_rn[g] = n; }
        else if (na >= BV_NMIN) { bv_ry[g] = ay; bv_ru[g] = au; bv_rv[g] = av; bv_rn[g] = -na; }
        else { bv_ry[g] = 1000; bv_ru[g] = bv_rv[g] = 0; bv_rn[g] = 0; }
    }
}
static void bv_line(int iso, int g, int p, int *nev)
{
    const int y = bv_q(iso, g, p, 1, 0), n = bv_cn;
    if (n < 1) return;
    const int u = bv_q(iso, g, p, 1, 1), v = bv_q(iso, g, p, 1, 2);
    const int ok = n >= BV_NMIN, tint = u >= BV_UV || u <= -BV_UV || v >= BV_UV || v <= -BV_UV, bad = ok && (y < BV_YMIN || tint);
    if (ok) (*nev)++;
    if (bad) { bv_fail++; bv_fiso[bv_isoi(iso)]++; }
    t0_log("   BARVA1 ISO %d %s push %d: n %d Y %d promile dU %d dV %d ⇒ %s\n", iso, g < 0 ? "vsechny" : bv_gn[g], p, n, y, u, v,
           !ok ? "INFO" : !bad ? "OK" : y < BV_YMIN ? (tint ? "CHYBA tma + nadech" : "CHYBA tma") : "CHYBA nadech");   /* 8 konverzi = 8 argumentu */
}
static int bv_verdict(void)   /* konec behu: ref 14 b, radky ISO x skupina x push (-1 = vsechny > 0), pak vsechny skupiny; vraci pocet CHYB */
{
    int isos[4], ni = 0, pl[8], np = 0, nev = 0;
    bv_fail = 0; for (int k = 0; k < 4; k++) bv_fiso[k] = 0;
    for (int i = 0; i < bv_n; i++) {
        int j = 0; while (j < ni && isos[j] != bv_r[i].iso) j++;
        if (j == ni && ni < 4) isos[ni++] = bv_r[i].iso;
        j = 0; while (j < np && pl[j] != bv_r[i].push) j++;
        if (j == np && np < 8 && bv_r[i].push) pl[np++] = bv_r[i].push;
    }
    for (int a = 0; a < ni; a++) {
        bv_ref(isos[a]);
        for (int g = 0; g < BV_G; g++) {
            bv_q(isos[a], g, -1, 0, 0); const int n1 = bv_cn; bv_q(isos[a], g, 0, 0, 0);
            if (!n1 && !bv_cn) continue;   /* skupina bez zaznamu = bez radku */
            t0_log("   BARVA1 ref ISO %d %s: 14 b n %d Y %d promile dU %d dV %d%s\n", isos[a], bv_gn[g], bv_rn[g] < 0 ? -bv_rn[g] : bv_rn[g], bv_ry[g], bv_ru[g], bv_rv[g],
                   bv_rn[g] > 0 ? "" : bv_rn[g] < 0 ? " (14 b vsech skupin)" : " (bez 14 b)");   /* 7 konverzi = 7 argumentu */
            if (bv_rn[g] >= BV_NMIN) { nev++; if (bv_ry[g] < BV_Y14) { bv_fail++; bv_fiso[bv_isoi(isos[a])]++; t0_log("   BARVA1 ISO %d %s 14 b: Y %d < %d promile ⇒ CHYBA tma za REC\n", isos[a], bv_gn[g], bv_ry[g], BV_Y14); } }   /* PV1: normovani vlastni 14 b skupinou pokles 14 b nevidi; 4 konverze = 4 argumenty */
            for (int k = 0; k < np; k++) bv_line(isos[a], g, pl[k], &nev);
            if (np > 1) bv_line(isos[a], g, -1, &nev); }
        for (int k = 0; k < np; k++) bv_line(isos[a], -1, pl[k], &nev);
        if (np > 1) bv_line(isos[a], -1, -1, &nev);
    }
    t0_log("   BARVA1 VERDIKT: REC %d (nezapocteno %d), radku %d, CHYBA %d (ISO 3200 %d / 8000 %d / 12800 %d / jine %d) ⇒ %s\n", bv_n, bv_drop, nev, bv_fail,
           bv_fiso[0], bv_fiso[1], bv_fiso[2], bv_fiso[3], !bv_r ? "NEHODNOCENO (malloc)" : !bv_n ? "NEHODNOCENO (zadny REC s LCD pred REC Y >= 20)" : bv_fail ? "CHYBA" : "OK");   /* 9 konverzi = 9 argumentu */
    return bv_fail;
}
static void rp_sum(void)   /* RP1: kroky podle ISO (ISO 12800 = kontrola reprodukce FX1054, cekat CHYBY; ISO <= 8000 cekat OK) */
{
    const int dirty = rp_f[0] + rp_f[1] + rp_f[3] + bv_fiso[0] + bv_fiso[1] + bv_fiso[3];
    t0_log("   RP1 kroky podle ISO: 3200 %d (CHYBA %d) | 8000 %d (CHYBA %d) | 12800 %d (CHYBA %d) | jine %d (CHYBA %d) | BARVA1 CHYBA 3200 %d / 8000 %d / 12800 %d ⇒ %s\n",
           rp_n[0], rp_f[0], rp_n[1], rp_f[1], rp_n[2], rp_f[2], rp_n[3], rp_f[3], bv_fiso[0], bv_fiso[1], bv_fiso[2],
           dirty ? "CHYBA pri ISO <= 8000" : (rp_f[2] || bv_fiso[2]) ? "ISO <= 8000 CISTE, 12800 reprodukovano" : "ISO <= 8000 CISTE, 12800 NEREPRODUKOVANO");   /* 12 konverzi = 12 argumentu */
}
static void rp_restore(void) { if (rp_r0) { t0_rounds = rp_r0; rp_r0 = 0; } }   /* RP1: kola usera zpet (konec i preruseni) */
#define PV_LO 900   /* PV3: cast 43, Y za / pred REC v promile, 9–14 b */
#define PV_HI 1100
/* CC1: cast 46 — vyhodnoceni klipu a verdikt (pravidla u tabulky t2p_cc) */
#define CC_YL 32    /* pred REC Y mimo 40..200 = scena na nadech necitliva (tma / preexponovano) */
#define CC_YH 225   /* FX1083: 200 -> 225 — FX1082 [M]: tyz obrazek 3.3K Centre Y 190, 3.5K Centre Y 211 => preruseni CC1 v 3.5K */
#define CC_DY 8     /* pohyb sceny: rozpeti pred REC v jednom rezimu, Y v procentech */
#define CC_DC 3     /* totez U, V */
static const char *cc_nm = 0;   /* rezim, pro ktery plati rozpeti cc_lo / cc_hi */
static int cc_drk = 0;   /* preview black: picture went off => stop, the rest would be worthless */
static int cc_lo[3], cc_hi[3], cc_mvd = 0, cc_mv = 0, cc_lit = 0, cc_n = 0, cc_out = 0, cc_mx[4];   /* [0] max |dU| [1] max |dV| [2] min Y [3] max Y promile */
static int gc_c[4], gc_sn = 0;   /* GC2: REC by result (0 OK, 1 green, 2 red, 3 blue / yellow); snapshots of this REC pending */
static void cc_reset(void) { gc_c[0] = gc_c[1] = gc_c[2] = gc_c[3] = gc_sn = 0; cc_nm = 0; cc_drk = cc_mvd = cc_mv = cc_lit = cc_n = cc_out = 0; cc_mx[0] = cc_mx[1] = cc_mx[3] = 0; cc_mx[2] = 30000; }
static void cc_note(const char *nm, int use, int pb, int py, int pu, int pv, int yr, int du, int dv)   /* 1 REC */
{
    const char *e = strstr(nm, ":"); const int p[3] = { py, pu, pv };
    if (!cc_nm || !e || strncmp(cc_nm, nm, (size_t)(e - nm) + 1u)) { cc_nm = nm; cc_mvd = 0; for (int k = 0; k < 3; k++) cc_lo[k] = cc_hi[k] = p[k]; }
    for (int k = 0; k < 3; k++) { if (p[k] < cc_lo[k]) cc_lo[k] = p[k]; if (p[k] > cc_hi[k]) cc_hi[k] = p[k]; }
    const int ry = cc_hi[0] - cc_lo[0], au = du < 0 ? -du : du, av = dv < 0 ? -dv : dv;
    if (!cc_mvd && ((ry > 3 && ry * 100 > cc_hi[0] * CC_DY) || cc_hi[1] - cc_lo[1] > CC_DC || cc_hi[2] - cc_lo[2] > CC_DC)) { cc_mvd = 1; cc_mv++; t0_log("   CC2: scena se hnula ⇒ NEROZHODNUTO\n"); }
    if (py < 15) cc_drk = 1;
    if (!use || py < CC_YL || py > CC_YH) { cc_lit++; t0_log("   CC2: spatne svetlo ⇒ NEROZHODNUTO\n"); return; }
    cc_n++;
    if (au > cc_mx[0]) cc_mx[0] = au;
    if (av > cc_mx[1]) cc_mx[1] = av;
    if (yr < cc_mx[2]) cc_mx[2] = yr;
    if (yr > cc_mx[3]) cc_mx[3] = yr;
    if (yr < (pb == 7 ? BV_YMIN : PV_LO) || yr > PV_HI || au > BV_UV || av > BV_UV) { cc_out++; t0_log("   CC2 (INFO): jas / barva za REC mimo meze\n"); }   /* cisla = radek BARVA1 za REC */
}
#define GC_LIM 5   /* U / V shift of a brightness third; the measured constants leave up to 3.8 [M RC2T], repeats +-1; the user saw 6 (RC2O) */
static void gc_note(const int *q)   /* q = BARVA2: Y before, Y during, dU, dV per third */
{
    int c = 0; for (int k = 0; k < 3; k++) { const int u = q[4 * k + 2], v = q[4 * k + 3]; if (q[4 * k] < 16) continue;
        const int e = v <= -GC_LIM || (u <= -GC_LIM && v < 0) ? 1 : v >= GC_LIM ? 2 : (u >= GC_LIM || u <= -GC_LIM) ? 3 : 0; if (e && (!c || e < c)) c = e; }
    gc_c[c]++; t0_log("   BARVA4 za REC: %s\n", c == 1 ? "ZELENA" : c == 2 ? "CERVENA" : c == 3 ? "MODRA / ZLUTA" : "OK");
}
static int cc_verdict(int bad, int want)   /* bad = kroky CHYBA, want = REC v casti; 0 zmereno, 2 NEROZHODNUTO (jas hodnoti PC) */
{
    const int r = cc_mv || cc_lit || cc_n != want || iso_bad || bad ? 2 : 0;
    t0_log("=== GC2 BARVA: REC %d | OK %d, ZELENA %d, CERVENA %d, MODRA / ZLUTA %d ===\n", want, gc_c[0], gc_c[1], gc_c[2], gc_c[3]);
    t0_log("=== CC2 VERDIKT: REC %d z %d, mimo meze (INFO) %d | max |dU| %d |dV| %d, Y %d..%d promile | scena se hnula %d, svetlo %d, ISO %d, kroku CHYBA %d ⇒ %s ===\n",
           cc_n, want, cc_out, cc_mx[0], cc_mx[1], cc_mx[2], cc_mx[3], cc_mv, cc_lit, iso_bad, bad, r ? "NEROZHODNUTO" : "ZMERENO");   /* 12 konverzi = 12 argumentu */
    return r;
}
static uint32_t lz_gap(void) { return ms_fps > 1000 ? 1500u * LW_NB * 1000u / (uint32_t)ms_fps : 0u; }   /* LZ1: 1,5 periody prepisu bufferu displeje (ms): 45p 133, 59.94 100 */
/* PIPE1 (FX813, 30.11.): stav LV pipeline v okne LV po 100 ms — pasivne, jen cteni RAM (ROM 30.11.):
 *  SsDevelopStage = MEM(MEM(MEM(0x26408 + 4) + 8) + 0x1C): 0 init, 1 volno, 2 ceka na pamet (MEMNAVI), 3 cesta EEKO bezi, 4 zruseno (matice 0xFF8055BC);
 *  LvJob pool 0x463D4: 5 jobu po 0x8C ([0] 1 = volny, [2] pozice v retezu stages); kontext 0x263DC ([0] pole stages, [1] pocet; pole 0x24108 = SsDevelop, Vram, Deliver…);
 *  DisplayState MEM(MEM(0x24734) + 0x1C) (0 = displej vyp; ze stavu 0 ho zapne jen vstup 1 TurnOnDisplay FF12F674);
 *  podminka TurnOnDisplay v DlgLiveView (REFRESH_LV, tik 50 ms): map(MEM(0x26518 + 0xC)) == MEM(0x4795C + 0x48), map = FF35328C;
 *  stav EEKO developu MEM(0x41E806F0 + 0x38) (necache; 4 kick, 8 bezi). FX811/812 rameno B: AllocateWrite sel 0xD 0/s ⇒ ssdevProcessJob nebezi, DisplayState 0. */
static const uint8_t pp_map[13] = { 0, 1, 2, 3, 4, 5, 3, 4, 6, 3, 0, 0, 0 };   /* FF35328C (>= 13 ⇒ 0) */
static void pe_reset(void); static void pe_tick(uint32_t n);   /* PIPE2/PIPE3 (FX814), definice za pp_tick */
static uint32_t pp_t = 0, pp_n = 0, pp_ssd[6], pp_ssdl = 0, pp_ssd0 = 0, pp_ssdz = 0, pp_jfmin = 0, pp_jfl = 0, pp_jf0 = 0, pp_jm = 0, pp_jpos = 0;
static uint32_t pp_dsp[5], pp_dspl = 0, pp_r4 = 0, pp_r7 = 0, pp_eq = 0, pp_ek = 0, pp_ekm = 0, pp_arr = 0, pp_cnt = 0;
/* SH1 (01.12., R1): dokonceni Shreku za vzorek PIPE1 — MEM(0x2D328) complete 0x13, MEM(0x2D32C) complete 0x14
 * (CBR FF344BA8 / FF344B80; START FF34554C je nuluje), MEM(0x2D330) abort bity 1|2 [R reference_SSLT_Shrek]. Jen cteni RAM.
 * Predikce H-Shrek: okna se stanim LCD podil vzorku s oba = 1 < 0,02, cista okna 0,1–0,5. */
static uint32_t pp_sh[4], pp_shab = 0, pp_shl = 0;   /* vzorku: [0] zadny [1] jen 0x13 [2] jen 0x14 [3] oba; OR 0x2D330; posledni (13 | 14 << 1 | 330 << 8) */
static int pp_okp(uint32_t p) { return p >= 0x1000u && p < 0x40000000u && !(p & 3u); }
/* OSA1 (FX1097): casova osa PIPE1 v okne LV — k26 FX1096 (A1 59.94 po restartu: joby volne 0, DisplayState 0, displej HDMI 3 zmeny / 8 s,
 * BOOTFIX HPD monitoru 0 -> 1 2x): co prislo prvni — stani developu (joby 0), displej (DisplayState), radek EEKO (mi; (2,0) HDMI, (2,4) LCD),
 * ML ext_monitor_hdmi, nebo oprava okna histogramu HB1 (lvfix_hd7 HBF) a hak bez jobu (HBJ stoji)? Udalost = zmena klice nebo nova oprava HB1;
 * kruh POSLEDNICH OSA_N udalosti s absolutnim t (srovnani s BOOTFIX HP1 / HDMI1) + pocet; tiskne se jen pri > 1 udalosti (prvni = stav na zacatku). */
#define OSA_N 8u
static uint32_t osa_t[OSA_N], osa_v[OSA_N], osa_w[OSA_N], osa_n = 0, osa_k = 0, osa_hb = 0;
static void pp_reset(void) { osa_n = 0; osa_k = 0xFFFFFFFFu; osa_hb = &lvfix_hd7[0] ? lvfix_hd7[HD7_HBF] : 0u; pe_reset(); pp_t = 0; pp_n = 0; for (int k = 0; k < 6; k++) pp_ssd[k] = 0; for (int k = 0; k < 5; k++) pp_dsp[k] = 0; pp_ssdz = 0; pp_jfmin = 9; pp_eq = 0; pp_ekm = 0;
    for (int k = 0; k < 4; k++) { pp_sh[k] = 0; } pp_shab = 0; pp_shl = 0; }   /* SH1 */
static void pp_tick(uint32_t now)
{
    if (pp_n && now - pp_t < 100u) return;
    pp_t = now; pp_n++;
    pe_tick(pp_n);   /* PIPE2/PIPE3 (FX814) */
    uint32_t s = 5u; const uint32_t c = MEM(0x26408u + 4u);
    if (pp_okp(c)) { const uint32_t o = MEM(c + 8u); if (pp_okp(o)) { const uint32_t v = MEM(o + 0x1Cu); s = v < 5u ? v : 5u; } }
    pp_ssd[s]++; if (pp_n > 1u && s != pp_ssdl) pp_ssdz++; pp_ssdl = s;
    uint32_t fr = 0, m = 0, pos = 0;
    for (uint32_t i = 0; i < 5u; i++) { const uint32_t b = 0x463D4u + i * 0x8Cu; if (MEM(b)) { fr++; m |= 1u << i; } pos |= (MEM(b + 8u) & 0xFu) << (4u * i); }
    if (fr < pp_jfmin) pp_jfmin = fr;
    pp_jfl = fr; pp_jm = m; pp_jpos = pos;
    if (pp_n == 1u) { pp_ssd0 = s; pp_jf0 = fr; }
    uint32_t d = 4u; const uint32_t ds = MEM(0x24734u);
    if (pp_okp(ds)) { const uint32_t v = MEM(ds + 0x1Cu); d = v < 4u ? v : 4u; }
    pp_dsp[d]++; pp_dspl = d;
    {   /* OSA1: klic = DisplayState | joby volne 0 << 3 | ext_monitor_hdmi << 4 | radek EEKO mi1 << 8 | mi2 << 12 (necache alias, jen cteni) */
        const uint32_t i1 = *(volatile uint32_t *)((0x01E8053Cu + 0x10u) | 0x40000000u) & 0xFu, j1 = *(volatile uint32_t *)((0x01E8053Cu + 0x14u) | 0x40000000u) & 0xFu;
        const uint32_t hb = &lvfix_hd7[0] ? lvfix_hd7[HD7_HBF] : 0u, hj = &lvfix_hd7[0] ? lvfix_hd7[HD7_HBJ] : 0u;
        const uint32_t k = d | (fr ? 0u : 8u) | (ext_monitor_hdmi ? 16u : 0u) | (i1 << 8) | (j1 << 12);
        if (k != osa_k || hb != osa_hb) { const uint32_t i = osa_n % OSA_N; osa_t[i] = now; osa_v[i] = k | (((hb - osa_hb) & 0xFFu) << 16) | (fr << 24); osa_w[i] = hj; osa_n++; osa_k = k; osa_hb = hb; } }
    pp_r4 = MEM(0x26518u + 0xCu); pp_r7 = MEM(0x4795Cu + 0x48u);
    if ((pp_r4 < 13u ? pp_map[pp_r4] : 0u) == pp_r7) pp_eq++;
    pp_ek = *(volatile uint32_t *)(0x41E806F0u + 0x38u); pp_ekm |= pp_ek;
    pp_arr = MEM(0x263DCu); pp_cnt = MEM(0x263DCu + 4u);
    {   const uint32_t c13 = MEM(0x2D328u) ? 1u : 0u, c14 = MEM(0x2D32Cu) ? 1u : 0u, ab = MEM(0x2D330u);   /* SH1 */
        pp_sh[c13 | (c14 << 1)]++; pp_shab |= ab; pp_shl = c13 | (c14 << 1) | ((ab & 0xFFu) << 8); }
}
/* PIPE2/PIPE3 (FX814, 30.11.): FX813 [M 2/2] rameno B = cesta develop (SsDevelop stav 3) se nedokonci, vsech 5 jobu na pozici 1. Ktera instance?
 * PIPE2: EDMAC vsech 48 kanalu po 100 ms (MEM base = ctl, bit 0 bezi; MEM base+8 = aktualni adresa — jako lvfix ecs_scan, EDMAC neni blok pod zamkem;
 *   start a velikost ze stinu base+8 / base+0x10) ⇒ kanal, ktery bezi a neposouva adresu, a kde stoji (+B od startu). Develop: ch 0x0A zapis / 0x13 cteni, LCD 0x05.
 * PIPE3: stavovy blok EEKO 0x41E806F0 (16 slov, +0x38 stav developu 4 kick / 8 bezi) + maska cekani EEKO 0x01E80548 (necache aliasy, jen cteni).
 * Tiskne se jen v oknech ramen HP1 (A i B) a pri CHYBE okna (log casti T2 je plny). */
#define PE_N 48u
static uint32_t pe_run[PE_N], pe_adv[PE_N], pe_cur0[PE_N], pe_cur[PE_N], pe_ctl[PE_N];
static uint32_t ek_w0[16], ek_w[16], ek_chg = 0, ek_mor = 0, ek_mand = 0, pp_hp1 = 0;
static uint32_t pe_base(uint32_t ch) { return (ch < 16u ? 0xC0F04000u : ch < 32u ? 0xC0F26000u : 0xC0F30000u) + (ch & 15u) * 0x100u; }
static uint32_t fh_w0[16];   /* FH1 (FX819): citace lvfix_fh na zacatku okna PIPE2 (rozdily za okno) */
static void pe_reset(void) { for (uint32_t c = 0; c < PE_N; c++) { pe_run[c] = 0; pe_adv[c] = 0; } ek_chg = 0; ek_mor = 0; ek_mand = 0xFFFFFFFFu;
    for (int k = 0; k < 16; k++) fh_w0[k] = &lvfix_fh[0] ? lvfix_fh[k] : 0u; }
static void pe_tick(uint32_t n)   /* z pp_tick, n = cislo vzorku (1 = prvni) */
{
    for (uint32_t c = 0; c < PE_N; c++) {
        const uint32_t b = pe_base(c), ctl = MEM(b), a = MEM(b + 8u);
        if (n == 1u) pe_cur0[c] = a;
        if (ctl & 1u) { pe_run[c]++; if (n > 1u && a != pe_cur[c]) pe_adv[c]++; }
        pe_cur[c] = a; pe_ctl[c] = ctl;
    }
    for (uint32_t k = 0; k < 16u; k++) { const uint32_t w = *(volatile uint32_t *)(0x41E806F0u + 4u * k); if (n == 1u) ek_w0[k] = w; else if (w != ek_w[k]) ek_chg |= 1u << k; ek_w[k] = w; }
    const uint32_t m = *(volatile uint32_t *)0x41E80548u; ek_mor |= m; ek_mand &= m;
}
static void pe_log(void)
{
    if (!pp_n) return;
    uint32_t nr = 0;
    for (uint32_t c = 0; c < PE_N; c++) {
        if (!pe_run[c] && c != 0x05u && c != 0x0Au && c != 0x13u) continue;
        const uint32_t b = pe_base(c), st = (uint32_t)shamem_read(b + 8u), sz = (uint32_t)shamem_read(b + 0x10u);
        const int off = (int)((pe_cur[c] & 0x1FFFFFFFu) - (st & 0x1FFFFFFFu));
        if (pe_run[c]) nr++;
        t0_log("   PIPE2 ch %x: bezi %d/%d vz., posun %d | ctl posl %x | start %x prvni %x posl %x (od startu %d B) | velikost %x\n",
               (int)c, (int)pe_run[c], (int)pp_n, (int)pe_adv[c], (unsigned)pe_ctl[c], (unsigned)st, (unsigned)pe_cur0[c], (unsigned)pe_cur[c], off, (unsigned)sz);   /* 10 konverzi = 10 argumentu */
    }
    t0_log("   PIPE3 EEKO 41E806F0 posl: %x %x %x %x %x %x %x %x %x %x %x %x %x %x %x %x | zmenena slova %x | maska 41E80548 OR %x AND %x | bezicich EDMAC %d\n",
           (unsigned)ek_w[0], (unsigned)ek_w[1], (unsigned)ek_w[2], (unsigned)ek_w[3], (unsigned)ek_w[4], (unsigned)ek_w[5], (unsigned)ek_w[6], (unsigned)ek_w[7],
           (unsigned)ek_w[8], (unsigned)ek_w[9], (unsigned)ek_w[10], (unsigned)ek_w[11], (unsigned)ek_w[12], (unsigned)ek_w[13], (unsigned)ek_w[14], (unsigned)ek_w[15],
           (unsigned)ek_chg, (unsigned)ek_mor, (unsigned)ek_mand, (int)nr);   /* 20 konverzi = 20 argumentu */
    if (!&lvfix_fh[0]) return;
    {   /* FH1 (FX819): F-H za okno (rozdily citacu lvfix_fh; V klic predikce 50/s v 50p, B: subst = V klic, STOP konec tab+3c40) + pasivni sken Canon tabulky 720p */
        static int dd[16]; for (int k = 0; k < 16; k++) dd[k] = (int)(lvfix_fh[k] - fh_w0[k]);   /* static: zasobnik rl_task */
        t0_log("   PIPE2 FH1 (okno %d vz.): paka %d ucinna %d | V klic %d (%d/s) | subst %d bez tab %d 08184 jiny %d stary zdroj %d | STOP obsahem %d | konec nasi tab. %x\n",
               (int)pp_n, &lvfix_fh_on ? lvfix_fh_on : 1, fh_ucinna(), dd[0], dd[0] * 10 / (int)pp_n, dd[1], dd[3], dd[4], dd[5], dd[14], fh_endx());   /* 11 konverzi = 11 argumentu */
        t0_log("   PIPE2 FH1 tabulka: Canon zdroj %x | nase %x (zdroj %x, vysledek %d, rb chyb %d, kontrola chyb %d) | predano %x yb %x\n",
               FH_X(2), FH_X(8), FH_X(9), FH_I(7), FH_I(10), FH_I(11), FH_X(12), FH_X(13));   /* 8 konverzi = 8 argumentu */
    }
}
static void pp_log(void)
{
    if (!pp_n) return;
    t0_log("   PIPE1 (INFO, %d vz. po 100 ms): ssdev 0:%d 1:%d 2:%d 3:%d 4:%d ?:%d prvni %d posl %d zmen %d | joby volne prvni %d min %d posl %d (maska %x poz %x) | DisplayState 0:%d 1:%d 2:%d 3:%d ?:%d posl %d\n",
           (int)pp_n, (int)pp_ssd[0], (int)pp_ssd[1], (int)pp_ssd[2], (int)pp_ssd[3], (int)pp_ssd[4], (int)pp_ssd[5], (int)pp_ssd0, (int)pp_ssdl, (int)pp_ssdz,
           (int)pp_jf0, (int)pp_jfmin, (int)pp_jfl, (unsigned)pp_jm, (unsigned)pp_jpos, (int)pp_dsp[0], (int)pp_dsp[1], (int)pp_dsp[2], (int)pp_dsp[3], (int)pp_dsp[4], (int)pp_dspl);   /* 21 konverzi = 21 argumentu */
    if (osa_n > 1u) {   /* OSA1 (FX1097): poslednich <= OSA_N udalosti, nejstarsi prvni; radek na udalost (bez bufferu: blob rezerva) */
        t0_log("   PIPE1 OSA1: udalosti %d (t ms od bootu ds/joby volne/ext_monitor_hdmi/radek EEKO +oprav HB1 hak jobu)\n", (int)osa_n);
        for (uint32_t q = osa_n > OSA_N ? osa_n - OSA_N : 0u; q < osa_n; q++) {
            const uint32_t v = osa_v[q % OSA_N];
            t0_log("    OSA1 %d %d/%d/%d/%d.%d +%d %d\n", (int)osa_t[q % OSA_N], (int)(v & 7u), (int)(v >> 24), (int)((v >> 4) & 1u), (int)((v >> 8) & 0xFu), (int)((v >> 12) & 0xFu), (int)((v >> 16) & 0xFFu), (int)osa_w[q % OSA_N]);   /* 8 konverzi = 8 argumentu */
        } }
    t0_log("   PIPE1 TurnOn: map(%d) = %d vs %d, shoda %d z %d vz. | EEKO develop posl %x OR %x | stages pole %x n %d\n",
           (int)pp_r4, pp_r4 < 13u ? (int)pp_map[pp_r4] : 0, (int)pp_r7, (int)pp_eq, (int)pp_n, (unsigned)pp_ek, (unsigned)pp_ekm, (unsigned)pp_arr, (int)pp_cnt);   /* 9 konverzi = 9 argumentu */
    t0_log("   PIPE1 Shrek (SH1, %d vz.): dokonceno 0x13+0x14 %d, jen 0x13 %d, jen 0x14 %d, zadny %d (podil oba %d promile) | abort 2D330 OR %x | posl 13 %d 14 %d 330 %x\n",
           (int)pp_n, (int)pp_sh[3], (int)pp_sh[1], (int)pp_sh[2], (int)pp_sh[0], (int)(pp_sh[3] * 1000u / pp_n), (unsigned)pp_shab, (int)(pp_shl & 1u), (int)((pp_shl >> 1) & 1u), (unsigned)(pp_shl >> 8));   /* 10 konverzi = 10 argumentu */
}
/* MZ1 (01.12.): detektor „disco mozaiky“ ve snimku LCD 360×240 UYVY (slovo U | Y0 << 8 | V << 16 | Y1 << 24, chroma int8).
 * Podpis [M FX834 59.94 HP1 B]: magenta dlazdice U +35…+47 V +61…+75 (prirozena scena U 99. percentil <= ~1) + sev pasu dlazdic (jeden vnitrni radek, 64–91 % sirky skokem).
 * MOZAIKA = (>= MZ_BLK bloku 8×8 px s >= 24/32 makropixely magenty a sev >= MZ_SEAM promile sirky) nebo >= MZ_ROWS radku s magentou >= 70 % (pruh dole, FX834 S33M).
 * MAGENTA bez svu = jen INFO (ruzovy obsah TV FX815 S2M/S9M, celoplosny nadech K1 FX707). Archiv 3352 snimku / 95 behu: 0 falesnych MOZAIKA; FX829–FX834 9/9 mozaik;
 * C jadro = tools prototyp mz_detect.c (shoda s Pythonem 3352/3352). Jeden pruchod snimkem v kesovane RAM (malloc), ne VRAM; static buffery (zasobnik rl_task). */
#define MZ_MU    20       /* magenta: U >= 20 a V >= 30 (int8) */
#define MZ_MV    30
#define MZ_BFILL 24u      /* blok 8×8 px = 4×8 makropixelu: >= 24 z 32 magenta */
#define MZ_BLK   10
#define MZ_ROWFR 126u     /* radek magenta >= 70 % (126 ze 180 makropixelu) */
#define MZ_ROWS  3
#define MZ_SM    8        /* sev jen ve vnitrnich radcich (8 od hran aktivni oblasti) */
#define MZ_SD    30       /* max(|dY|, 2|dU|, 2|dV|) mezi radkem r a r + 1 */
#define MZ_SEAM  350      /* promile sirky (prirozena scena max 288 FX815 S9M, mozaika min 383 FX806 S31M [M]) */
typedef struct { int act, blk, rows, seam, srow, a0, a1; } mz_t;   /* RA8: a0 / a1 = 1. / posledni aktivni radek */
static uint16_t mz_sc[SNAP_H];   /* px se skokem mezi radkem r a r + 1 */
static uint8_t mz_bk[45];        /* magenta makropixelu v bloku pasu 8 radku */
static int mz_ab(int a) { return a < 0 ? -a : a; }
static void mz_calc(const uint8_t *b, mz_t *m)
{
    const uint32_t *w = (const uint32_t *)b, ww = SNAP_W / 2u;
    int r0 = -1, r1 = -1, n = 0, bact = 0; m->blk = 0; m->rows = 0;
    for (uint32_t r = 0; r < SNAP_H; r++) {
        const uint32_t *p = w + r * ww, *q = (r + 1u < SNAP_H) ? p + ww : 0;
        uint32_t ys = 0, mc = 0, sc = 0;
        if (!(r & 7u)) { memset(mz_bk, 0, sizeof(mz_bk)); bact = 0; }
        for (uint32_t x = 0; x < ww; x++) {
            const uint32_t a = p[x];
            const int u = (int8_t)(a & 0xFFu), y0 = (int)((a >> 8) & 0xFFu), v = (int8_t)((a >> 16) & 0xFFu), y1 = (int)(a >> 24);
            ys += (uint32_t)(y0 + y1);
            if (u >= MZ_MU && v >= MZ_MV) { mc++; mz_bk[x >> 2]++; }
            if (q) {
                const uint32_t c = q[x];
                const int du = 2 * mz_ab((int8_t)(c & 0xFFu) - u), dv = 2 * mz_ab((int8_t)((c >> 16) & 0xFFu) - v), dc = du > dv ? du : dv;
                sc += (uint32_t)(mz_ab((int)((c >> 8) & 0xFFu) - y0) >= MZ_SD || dc >= MZ_SD) + (uint32_t)(mz_ab((int)(c >> 24) - y1) >= MZ_SD || dc >= MZ_SD);
            }
        }
        mz_sc[r] = (uint16_t)sc;
        if (ys > 6u * SNAP_W) { if (r0 < 0) r0 = (int)r; r1 = (int)r; n++; bact = 1; if (mc >= MZ_ROWFR) m->rows++; }   /* aktivni radek: prumer Y > 6 (letterbox 720p = 0) */
        if ((r & 7u) == 7u && bact) for (int k = 0; k < 45; k++) if (mz_bk[k] >= MZ_BFILL) m->blk++;
    }
    m->act = n; m->seam = 0; m->srow = -1; m->a0 = r0; m->a1 = r1;
    if (n >= 2 * MZ_SM + 4) for (int r = r0 + MZ_SM; r < r1 - MZ_SM; r++) { const int s = (int)mz_sc[r] * 1000 / (int)SNAP_W; if (s > m->seam) { m->seam = s; m->srow = r; } }
}
static int mz_v(const mz_t *m) { return ((m->blk >= MZ_BLK && m->seam >= MZ_SEAM) || m->rows >= MZ_ROWS) ? 2 : m->blk >= MZ_BLK ? 1 : 0; }   /* 2 MOZAIKA, 1 MAGENTA (INFO), 0 */
static void lw_glog(void)   /* BARVA3 */
{
    if (t2_run == T2P_CC && lw_gy) t0_log("   BARVA3 nejzelenejsi vzorek: Y %d U %d V %d v +%d ms\n", (int)lw_gy, bv_rdiv(lw_gu, 192), bv_rdiv(lw_gv, 192), (int)lw_gt);
}
static void lw_tick(uint32_t now, int eval)
{
    const uint32_t a = disp_addr();
    if (!a || !display_is_on()) { lw_tchg = now; lw_tl = 0; for (uint32_t r = 0; r < LW_GR; r++) lw_rt[r] = now; return; }   /* displej vypnuty = nehodnotit */
    const volatile uint32_t *p = (const volatile uint32_t *)(a | 0x40000000u);
    const int hd = lw_hd(); uint32_t h = 2166136261u, ys = 0, mg = 0; int32_t us = 0, vs = 0; static uint32_t rh[LW_GR], ry[LW_GR];   /* LZ1: static (zasobnik rl_task) */
    int32_t tu[3] = { 0, 0, 0 }, tv[3] = { 0, 0, 0 }, ty[3] = { 0, 0, 0 };   /* BARVA2: tento vzorek po tercilech */
    for (uint32_t y = 0; y < 12u; y++) { uint32_t g = 2166136261u, yy = 0;
        for (uint32_t x = 0; x < 16u; x++) {
            const uint32_t w = p[lw_ix(hd, y, x)];
            h = (h ^ w) * 16777619u; g = (g ^ w) * 16777619u; yy += ((w >> 8) & 0xFFu) + (w >> 24); us += (int8_t)(w & 0xFFu); vs += (int8_t)((w >> 16) & 0xFFu);   /* h = celoplosny otisk beze zmeny (T2v16) */
            if ((int8_t)(w & 0xFFu) >= MZ_MU && (int8_t)((w >> 16) & 0xFFu) >= MZ_MV) mg++;   /* MZ1: magenta bod */
            if (eval && y * 16u + x == pv_hi) pv_hw[1] = w;
            if (bb_ok) { const int kk = bb_k[y * 16u + x]; tu[kk] += (int8_t)(w & 0xFFu); tv[kk] += (int8_t)((w >> 16) & 0xFFu); ty[kk] += (int32_t)BB_Y(w); }   /* BARVA2 */
        }
        rh[y] = g; ry[y] = yy; ys += yy; }
    if (ys >= LW_DARK * 384u && (!lw_gy || us + vs < lw_gm)) { lw_gm = us + vs; lw_gu = us; lw_gv = vs; lw_gy = ys / 384u; lw_gt = now - lw_g0; }   /* BARVA3 */
    int k = 0; while (k < LW_NB && lw_a[k] != a) k++;
    if (k == LW_NB) { k = (int)(lw_n++ % LW_NB); lw_a[k] = a; lw_h[k] = h; lw_tchg = now; for (uint32_t r = 0; r < LW_GR; r++) { lw_rh[k][r] = rh[r]; lw_rt[r] = now; } }
    else {
        const uint32_t gap = lz_gap();
        if (eval && gap && now - lw_tv[k] >= gap && ys >= LW_DARK * 384u) { lw_rv++; if (lw_h[k] == h) lw_rs++; }   /* LZ1 (b): navrat na buffer */
        if (lw_h[k] != h) { lw_h[k] = h; lw_tchg = now; }
        for (uint32_t r = 0; r < LW_GR; r++) if (lw_rh[k][r] != rh[r]) { lw_rh[k][r] = rh[r]; lw_rt[r] = now; }   /* LZ1 (a) */
    }
    lw_tv[k] = now;
    if (mg >= LW_MG) { lw_mgl = now; if (!eval) lw_mgr++; }   /* MZ2: posledni magenta vzorek (i v rozjezdu) */
    mz2_obs(now, mg >= LW_MG);   /* MZ2: registry v 1. magenta vzorku a v 1. cistem po nem */
    if (!eval) { if (ys >= LW_DARK * 384u && now - lw_tchg > lw_gmax) lw_gmax = now - lw_tchg; return; }   /* T2v17: rozjezd jen INFO (tma nehodnocena) */
    if (!lw_seen) { lw_seen = 1; lw_tchg = now; for (uint32_t r = 0; r < LW_GR; r++) lw_rt[r] = now; }   /* zacatek hodnoceni: stani pred nim (rozjezd LV) se nepocita */
    const uint32_t dt = lw_tl ? now - lw_tl : 0u; lw_tl = now; lw_evms += dt;
    lw_ysum += ys / 384u; lw_yn++; lw_usum += us; lw_vsum += vs;   /* PSH5; BARVA1 */
    if (bb_ok) for (int kk = 0; kk < 3; kk++) { bb_zu[kk] += tu[kk]; bb_zv[kk] += tv[kk]; bb_zy[kk] += ty[kk]; bb_zn[kk] += bb_pn[kk]; }   /* BARVA2 */
    c8_tick(now, p);   /* C8: LCD row / column stripe metric (during REC only) */
    lw_mgn++; if (mg > lw_mgmax) lw_mgmax = mg; if (mg >= LW_MG) { if (!lw_mg) lw_mgt = now; lw_mg++; }   /* LZ1 (c) */
    if (ys < LW_DARK * 384u) { lw_dark += dt; lw_tchg = now; for (uint32_t r = 0; r < LW_GR; r++) lw_rt[r] = now; return; }   /* tma = nehodnoceno */
    if (now - lw_tchg > lw_max) lw_max = now - lw_tchg;
    for (uint32_t r = 0; r < LW_GR; r++) {   /* LZ1 (a): jen obsahove radky (prumer Y >= LW_DARK; 32 hodnot Y na radek) */
        if (ry[r] < LW_DARK * 32u) { lw_rt[r] = now; continue; }
        if (now - lw_rt[r] > lw_rmax) { lw_rmax = now - lw_rt[r]; lw_rmr = r; lw_rmy = ry[r] / 32u; } }
}
/* HR1 (01.12.): rychlosti LV po sekundach BEZ HAKU (jen cteni RAM v rl_task, tik lvtest 10×/s).
 * V Canon 720p lvfix sw/full/pyr nepocita (vetev x1 STOP 0xFF95C360 v sw_stop_wait; 720p STOP = 0xFF966940, sonda v haku = FX828 ne).
 *  VD      = MEM(0x25EF4) citac VD DataStore (1080p 24/s [M]; 720p NEZMERENO ⇒ jen INFO, dokud prvni beh nepotvrdi = fps);
 *  vsync   = hz_vs (CBR_VSYNC lvtest; ML vsync_func vola CBR_VSYNC tesne pred raw_lv_vsync [R state-object.c] ⇒ = LV slurpy: 44,9–45,1 / 47,7–48,1 / 49,8–50,2 / 59,9–60,4 za s [M FX830–FX834]);
 *  develop = MEMNAVI alloc MEM(MEM(0x25E50) + 0xCC) (AllocateWrite sel 0xD ≈ 1/snimek: [M HZ1] 48–53 / 50–51 / 61–62 za s; zamrz tridy I (FX801–FX814 B) 0/s;
 *            castecne stani 1–2,3 s = develop navic fps + 4…+89).
 * CHYBA F_LVFPS (720p): vsync nebo develop < 90 % cile v > 10 % hodnocenych sekund. INFO: VD pod prahem, vsync < VD − 2, develop > cil + 8. */
static uint32_t hr_ast = 0;   /* FX836: sekund s alloc MEMNAVI <= vsync + 2 (podpis stani vstupu developu, FX835 [M]) */
static uint32_t hr_t = 0, hr_vd = 0, hr_vs = 0, hr_al = 0, hr_n = 0, hr_bvd = 0, hr_bvs = 0, hr_bal = 0, hr_xal = 0, hr_xmax = 0, hr_ev = 0, hr_nal = 0;
static uint32_t hr_mn[3], hr_mx[3];
static uint32_t hr_cil(void) { const int c = &crop_mood_hfr ? crop_mood_hfr(0) : 0; return (uint32_t)(c > 1000 ? c : ms_fps > 1000 ? ms_fps : 0); }   /* cil fps × 1000 */
static void hr_reset(uint32_t now) { hr_t = now; hr_vd = MEM(0x25EF4u); hr_vs = hz_vs; hr_al = hz_alloc(); hr_n = hr_bvd = hr_bvs = hr_bal = hr_xal = hr_xmax = hr_ev = hr_nal = 0; hr_ast = 0;
    for (int k = 0; k < 3; k++) { hr_mn[k] = 0xFFFFu; hr_mx[k] = 0; } }
static void hr_tick(uint32_t now, int eval)
{
    const uint32_t dt = now - hr_t;
    if (dt < 1000u) return;
    const uint32_t vd = MEM(0x25EF4u), vs = hz_vs, al = hz_alloc();
    uint32_t r[3]; r[0] = (vd - hr_vd) * 1000u / dt; r[1] = (vs - hr_vs) * 1000u / dt; r[2] = (al && hr_al) ? (al - hr_al) * 1000u / dt : 0xFFFFFFFFu;   /* bez MEMNAVI = nehodnoceno */
    hr_t = now; hr_vd = vd; hr_vs = vs; hr_al = al;
    if (!eval) return;
    const uint32_t c = hr_cil(), pr = c * 9u / 10000u;   /* prah 90 % cile (sn/s) */
    hr_n++;
    for (int k = 0; k < 3; k++) { if (r[k] == 0xFFFFFFFFu) continue; if (r[k] < hr_mn[k]) hr_mn[k] = r[k]; if (r[k] > hr_mx[k]) hr_mx[k] = r[k]; }
    if (r[1] + 2u < r[0]) hr_ev++;   /* Evf preskocil ReadOutDone (vsync < VD) */
    if (r[2] != 0xFFFFFFFFu && r[2] <= r[1] + 2u) hr_ast++;   /* FX836: alloc = fps ⇒ vstup developu stoji */
    if (!pr) return;
    if (r[0] < pr) hr_bvd++;
    if (r[1] < pr) hr_bvs++;
    if (r[2] != 0xFFFFFFFFu) { hr_nal++; if (r[2] < pr) hr_bal++; if (r[2] > c / 1000u + 8u) { hr_xal++; if (r[2] > hr_xmax) hr_xmax = r[2]; } }
}
/* PL1 (02.12. noc): vyhodnoceni okna z kruhu CBR_VSYNC (popis u hz_vsync_cbr) + souhrn casti po fps (HFR TAB). Jen INFO. */
typedef struct { uint32_t win, fr, nw, r1, r2, r3, gmax, gstep, pmin; } pl_ag_t;   /* oken, snimku, novych, opakovani 1x / 2x / 3+x, nejdelsi mezera us + krok, nejhorsi okno promile */
static pl_ag_t pl_ag[5];
static void pl_ag_reset(void) { memset(pl_ag, 0, sizeof(pl_ag)); for (int k = 0; k < 5; k++) pl_ag[k].pmin = 1000u; }
static int pl_slot(void) { const int h = &crop_mood_hfr ? crop_mood_hfr(0) : 0; const uint32_t c = (uint32_t)h; return h <= 1000 ? 4 : c == 45000u ? 0 : c == 48000u ? 1 : c == 50000u ? 2 : c == 59940u ? 3 : 4; }   /* poradi = hfr_nm; 4 = nativ / jiny (Crop mood bez HFR) */
static int __attribute__((noinline)) pl_log(void)   /* CR1: navrat promile novych snimku, -1 = nehodnoceno */
{
    const uint32_t end = pl_n, n = end - pl_n0 > PL_N - 1u ? PL_N - 1u : end - pl_n0, b = end - n;
    if (n < 10u) { t0_log("   PL1 plynulost LCD (INFO): malo vzorku (%d) - nehodnoceno\n", (int)n); return -1; }
    if (lw_yn && lw_ysum / lw_yn < LW_DARK) { t0_log("   PL1 plynulost LCD (INFO): tma (Y %d) - nehodnoceno\n", (int)(lw_ysum / lw_yn)); return -1; }
    uint32_t nw = 0, run = 0, r1 = 0, r2 = 0, r3 = 0, pa = 0, na = 0, gmax = 0, dmin = 0xFFFFFFFFu, dmax = 0, tn = pl_t[b & (PL_N - 1u)];
    for (uint32_t j = 1; j < n; j++) {
        const uint32_t i = (b + j) & (PL_N - 1u), q = (b + j - 1u) & (PL_N - 1u), dt = pl_t[i] - pl_t[q];
        if (dt < dmin) dmin = dt;
        if (dt > dmax) dmax = dt;
        if (!pl_a[i]) { na++; continue; }
        if (pl_a[i] == pl_a[q]) pa++;
        if (pl_h[i] == pl_h[q]) { run++; continue; }   /* LCD ukazuje tyz obraz jako pri minulem snimku */
        if (run) { if (run == 1u) r1++; else if (run == 2u) r2++; else r3++; run = 0; }
        nw++; if (pl_t[i] - tn > gmax) gmax = pl_t[i] - tn; tn = pl_t[i];
    }
    if (run) { if (run == 1u) r1++; else if (run == 2u) r2++; else r3++; const uint32_t tl = pl_t[(end - 1u) & (PL_N - 1u)]; if (tl - tn > gmax) gmax = tl - tn; }
    const uint32_t m = n - 1u, pm = nw * 1000u / m;
    t0_log("   PL1 plynulost LCD (INFO, %d snimku senzoru, odstup %d..%d us): novy obraz %d (%d promile) | tyz obraz znovu 1x %d 2x %d 3+x %d | nejdelsi bez noveho %d ms | buffer beze zmeny %d, bez bufferu %d\n",
           (int)m, (int)dmin, (int)dmax, (int)nw, (int)pm, (int)r1, (int)r2, (int)r3, (int)(gmax / 1000u), (int)pa, (int)na);   /* 11 %d = 11 argumentu */
    pl_ag_t *g = &pl_ag[pl_slot()];
    g->win++; g->fr += m; g->nw += nw; g->r1 += r1; g->r2 += r2; g->r3 += r3;
    if (gmax > g->gmax) { g->gmax = gmax; g->gstep = (uint32_t)step_no(); }
    if (pm < g->pmin) g->pmin = pm;
    return (int)pm;
}
/* T2F S2 (24.11.2026, audit B G2 / BAR1): DETEKTOR BMP VRSTVY v kazdem okne LV (A_LVMEAS).
 * Snimky a detektory T2 ctou jen YUV displeje — BMP vrstvu (cropmarks BAR1: plna cerna 02 mimo obdelnik zaznamu, drive Dim 03; OSD; overlaye ML) T2 nevidel.
 * Mrizka 8×8 px po BM_MS ze ZOBRAZOVANEHO BMP (bmp_vram_real), pod bmp_lock s timeoutem BM_LOCK_MS (jinak vzorek vynechan — tick bezi v rl_task lvfix):
 *  - uvnitr obdelniku zaznamu (lvfix_gd_rect = nas nahled, jinak get_movie_cropmarks_rect; zmenseny o 4 px; bez pasu list ML [pos, pos + 32) pri GD ON
 *    a bez radku OSD lvtest) pocet 02 + 03 = „overlay pres obraz“;
 *  - mimo obdelnik (zvetseny o 4 px) a mimo listy: pocet 03 = „Dim mimo obraz“ (regrese BAR1); 02 = cerne pruhy BAR1 jen INFO.
 * Verdikt okna: od BM_GRACE ms okna uvnitr > 5 promile mrizky ⇒ CHYBA, Dim mimo > 0 ⇒ CHYBA (F_BMP); v rozjezdu jen INFO. Bez obdelniku = nehodnoceno.
 * Pri 1. CHYBE okna snimek BMP 360×240 (kazdy 2. px oblasti 720×480, 8 b index palety) ML/LOGS/<T>R<r>S<s>B.BM8 (max BM_SNAPMAX za beh) + snimek M (YUV).
 * INFO (LCD): cerna 02 mimo obdelnik nad SVETLYM pixelem zobrazovaneho YUV (Y >= BM_YLIT) — nezavisla noha tam, kde obdelnik neni z lvfix (Centre, X0 Centre,
 * OG2 5.8K / 5.7K 1.53, 3x3, 720p, OFF: obdelnik = geometrie RAW = tytez data, podle kterych cropmarks kresli ⇒ kontrola „uvnitr“ je tam z principu slepa).
 * Nenulove = cerna pres obraz Canonu mimo zaznam (3x3 16:9 39 zamerne) NEBO pres zaznamovany obraz (riziko BAR1) — rozlisi oko + snimek, proto jen INFO.
 * Jen cteni; lvfix_gd_rect pri kazdem volani pricita sve diag citace (gd1_rq / gd1_rok / hf2_src) — rozdil v BOOTFIX GD1 = volani lvtest, ne zmena chovani. */
#define BM_YLIT 40u
#define BM_GRID 8
#define BM_MS 200u
#define BM_GRACE 1500u
#define BM_LOCK_MS 20
#define BM_SNAPMAX 12
#define BM_SW 360u
#define BM_SH 240u
extern int __attribute__((weak)) lvfix_gd_rect(int *x, int *y, int *w, int *h);   /* lvfix: obdelnik zaznamu na displeji (BMP souradnice), 0 = nezna */
extern int get_movie_cropmarks_rect(int *x1, int *x2, int *y1, int *y2);           /* jadro KIB FC3: obdelnik, podle ktereho kresli cropmarks */
extern int get_ml_topbar_pos(void); extern int get_ml_bottombar_pos(void);         /* jadro lens.c: y list ML */
extern int kib_cropmarks_cfg(void);                                                 /* jadro KIB HF1: bit 0 enable, 1 Record frame, 2-3 Outside (0 Black), 4 movie only, 5 obdelnik = nas nahled */
static uint32_t bm_t0 = 0, bm_tl = 0, bm_n = 0, bm_ne = 0, bm_nnr = 0, bm_noff = 0, bm_lockf = 0;   /* okno: start, posledni vzorek, vzorku / po rozjezdu / bez obdelniku / BMP vyp / zamek */
static int bm_src = 0, bm_rx = 0, bm_ry = 0, bm_rw = 0, bm_rh = 0, bm_cok = 0, bm_cx1 = 0, bm_cx2 = 0, bm_cy1 = 0, bm_cy2 = 0, bm_top = -999, bm_bot = -999;
static uint32_t bm_gin = 0, bm_gout = 0, bm_in_max = 0, bm_in_gmax = 1, bm_in_tmax = 0, bm_in_emax = 0, bm_in_egmax = 1, bm_in_last = 0, bm_in_bad = 0;
static uint32_t bm_dim_max = 0, bm_dim_tmax = 0, bm_dim_last = 0, bm_dim_bad = 0, bm_blk_last = 0, bm_lit_last = 0, bm_lit_max = 0;
static int bm_bx0 = 0, bm_by0 = 0, bm_bx1 = 0, bm_by1 = 0, bm_snaps = 0; static uint8_t *bm_snap = 0;
static int bm_lk[8] = { -1 };   /* posledni plne zalogovany obdelnik (src x y w h cfg GD vystup) — ciste okno beze zmeny = 1 kratky radek „BMP1 OK“ */
static uint32_t ag_bmw = 0, ag_bmev = 0, ag_bmin = 0, ag_bmdim = 0, ag_bmpm = 0, ag_bmpms = 0, ag_bmsn = 0;   /* souhrn behu (verdikt) */
/* T2F HFR: tabulka casti 3x3 720p HFR — radek (cm_frt id 3..6) × bity (bitdepth_cfg 0..4), plni KONTROLA REC 5 s; obdelnik nahledu z 1. okna radku (BMP1) */
typedef struct { int16_t w, h, cerr, done, ok; int32_t fps, efps; uint16_t frz; } hfr_cell_t;
static hfr_cell_t hfr_tab[4][5], hfr_tabB[4][5]; static int hp1_used = 0, hp1_arm = 0, hp1_ever = 0, hp1_bn = 0; static int hp1_n[2], hp1_e[2];   /* HP1: klipu / s chybami komprese per rameno (50 fps, obe kola) */   /* HFR7C: hfr_tab = rameno A, hfr_tabB = rameno B */ static int16_t hfr_rect[4][5]; static int hfr_id = -1; static uint32_t rec_rf = 0;   /* hfr_rect: src, x, y, w, h (src 0 = nezname) */
static const char *const hfr_nm[4] = { "45", "48", "50", "59.94" };
/* T2F S3 (x5 hybrid, funkce x5h_tick pred t0_tick): */
#define X5H_MS 2000u
static uint32_t x5h_t0 = 0, x5h_tr = 0, x5h_v[4], x5h_tc[4];   /* zacatek stavu, prechodnych epizod; citace bounce (lvfix LVG / LAD / LAD-OFF, crop_rec ZB) + cas posledni zmeny */
static void bm_reset(uint32_t now)
{
    bm_t0 = now; bm_tl = 0; bm_n = bm_ne = bm_nnr = bm_noff = bm_lockf = 0; bm_src = 0; bm_cok = 0; bm_gin = bm_gout = 0;
    bm_in_max = bm_in_tmax = bm_in_emax = bm_in_last = bm_in_bad = 0; bm_in_gmax = bm_in_egmax = 1; bm_dim_max = bm_dim_tmax = bm_dim_last = bm_dim_bad = bm_blk_last = bm_lit_last = bm_lit_max = 0;
    bm_bx0 = bm_by0 = bm_bx1 = bm_by1 = 0;
    if (bm_snap) { free(bm_snap); bm_snap = 0; }
}
static void bm_tick(uint32_t now)   /* ST_MEAS kazdy tick; vzorek 1× za BM_MS */
{
    if (bm_tl && now - bm_tl < BM_MS) return;
    bm_tl = now | 1u;
    const uint32_t dt = now - bm_t0; const int ev = dt >= BM_GRACE;
    int rx = 0, ry = 0, rw = 0, rh = 0, src = 0;
    if (&lvfix_gd_rect && lvfix_gd_rect(&rx, &ry, &rw, &rh) && rw > 8 && rh > 8) src = 1;
    {   int x1 = 0, x2 = 0, y1 = 0, y2 = 0; bm_cok = get_movie_cropmarks_rect(&x1, &x2, &y1, &y2);
        if (bm_cok) { bm_cx1 = x1; bm_cx2 = x2; bm_cy1 = y1; bm_cy2 = y2; }
        if (!src && bm_cok && x2 - x1 > 8 && y2 - y1 > 8) { rx = x1; ry = y1; rw = x2 - x1; rh = y2 - y1; src = 2; } }
    bm_src = src; bm_rx = rx; bm_ry = ry; bm_rw = rw; bm_rh = rh;
    const int gd = get_global_draw();
    bm_top = gd ? get_ml_topbar_pos() : -999; bm_bot = gd ? get_ml_bottombar_pos() : -999;   /* on HDMI the top bar starts at -27 */
    if (!src) { bm_nnr++; return; }
    if (!bmp_is_on()) { bm_noff++; return; }   /* Clear overlays / powersave: BMP se nezobrazuje ⇒ nic nezakryva */
    const int ext = hdmi_code >= 5, X0 = ext ? BMP_W_MINUS : 0, X1 = ext ? BMP_W_PLUS : 720, Y0 = ext ? BMP_H_MINUS : 0, Y1 = ext ? BMP_H_PLUS : 480;
    const int ix0 = rx + 4, ix1 = rx + rw - 4, iy0 = ry + 4, iy1 = ry + rh - 4, ox0 = rx - 4, ox1 = rx + rw + 4, oy0 = ry - 4, oy1 = ry + rh + 4;
    uint32_t gin = 0, gout = 0, cin = 0, cdim = 0, cblk = 0, clit = 0; int bx0 = 9999, by0 = 9999, bx1 = -9999, by1 = -9999;
    const uint32_t ya = ext ? 0u : disp_addr(); const volatile uint32_t *yp = (ya && display_is_on()) ? (const volatile uint32_t *)(ya | 0x40000000u) : 0;   /* LCD 720x480 UYVY = BMP 1:1 */
    if (!bmp_lock || AcquireRecursiveLock(bmp_lock, BM_LOCK_MS)) { bm_lockf++; return; }
    const uint8_t *b = bmp_vram_real();
    if (b) for (int y = Y0 + BM_GRID / 2; y < Y1; y += BM_GRID) {
        if (bm_top > -999 && y >= bm_top && y < bm_top + 32) continue;   /* lista ML nahore */
        if (bm_bot > -999 && y >= bm_bot && y < bm_bot + 32) continue;   /* lista ML dole */
        if (y >= OSD_Y - 2 && y < OSD_Y + 2 * OSD_LH + 2) continue;    /* OSD lvtest (cerne pozadi FONT_MED) */
        const int yin = y >= iy0 && y < iy1, yout = y < oy0 || y >= oy1;
        for (int x = X0 + BM_GRID / 2; x < X1; x += BM_GRID) {
            const uint8_t c = b[x + y * BMPPITCH];
            if (yin && x >= ix0 && x < ix1) { gin++; if (c == COLOR_BLACK || c == COLOR_TRANSPARENT_BLACK) { cin++; if (x < bx0) bx0 = x; if (x > bx1) bx1 = x; if (y < by0) by0 = y; if (y > by1) by1 = y; } }
            else if (yout || x < ox0 || x >= ox1) { gout++; if (c == COLOR_TRANSPARENT_BLACK) cdim++;
                else if (c == COLOR_BLACK) { cblk++; if (yp) { const uint32_t w = yp[(uint32_t)y * 360u + ((uint32_t)x >> 1)]; if (((x & 1) ? (w >> 24) : ((w >> 8) & 0xFFu)) >= BM_YLIT) clit++; } } }
        }
    }
    const int bad = ev && ((cin * 200u > gin && gin) || cdim);
    if (bad && !bm_snap && bm_snaps < BM_SNAPMAX && b && (bm_snap = malloc(BM_SW * BM_SH)) != 0)   /* snimek BMP pri 1. CHYBE okna (zapis az na konci okna) */
        for (uint32_t j = 0; j < BM_SH; j++) for (uint32_t i = 0; i < BM_SW; i++) bm_snap[j * BM_SW + i] = b[X0 + (int)i * (X1 - X0) / (int)BM_SW + (Y0 + (int)j * (Y1 - Y0) / (int)BM_SH) * BMPPITCH];
    ReleaseRecursiveLock(bmp_lock);
    if (!b) { bm_lockf++; return; }
    bm_n++; bm_gin = gin; bm_gout = gout; bm_in_last = cin; bm_dim_last = cdim; bm_blk_last = cblk; bm_lit_last = clit; if (ev && clit > bm_lit_max) bm_lit_max = clit;
    if (cin * 1000u / (gin ? gin : 1u) >= bm_in_max * 1000u / bm_in_gmax && (cin || !bm_in_max)) { bm_in_max = cin; bm_in_gmax = gin ? gin : 1u; bm_in_tmax = dt; if (cin) { bm_bx0 = bx0; bm_by0 = by0; bm_bx1 = bx1; bm_by1 = by1; } }
    if (cdim > bm_dim_max) { bm_dim_max = cdim; bm_dim_tmax = dt; }
    if (ev) { bm_ne++; if (cin * 1000u / (gin ? gin : 1u) > bm_in_emax * 1000u / bm_in_egmax) { bm_in_emax = cin; bm_in_egmax = gin ? gin : 1u; }
        if (gin && cin * 200u > gin) bm_in_bad++;
        if (cdim) bm_dim_bad++; }
}
static int bm_end(uint32_t len_ms)   /* konec okna: 2 radky BMP1, snimek BMP pri CHYBE; navrat 1 = CHYBA (volajici F_BMP) */
{
    static const char *const sn[3] = { "ZADNY", "lvfix", "cropmarks" };
    /* OZ1: po klikani na INFO, kdyz Canon sam hlasi zapnuty displej (lv_disp_mode 1), je overlay jeho: AF ramecek [M FX1066 k45, FX1067 k21], vodovaha [M FX1068 k21] = INFO */
    const int af = ms_info && lv_disp_mode && (bm_in_bad || bm_dim_bad);   /* i Dim mimo obraz: ikona kamery Canonu pod obdelnikem 2.48 [M RC2B krok 34] */
    const int ext = hdmi_code >= 5, bad = (bm_in_bad || bm_dim_bad) && !af;
    ag_bmw++; if (bm_ne) ag_bmev++; if (bm_in_bad && !af) ag_bmin++; if (bm_dim_bad && !af) ag_bmdim++;
    {   const uint32_t pm = bm_in_emax * 1000u / bm_in_egmax; if (bm_ne && pm >= ag_bmpm) { ag_bmpm = pm; ag_bmpms = (uint32_t)step_no(); } }
    if (sc == 2 && t2_run == T2P_V720 && hfr_id >= 3 && hfr_id <= 6 && !hfr_rect[hfr_id - 3][0] && bm_src) {   /* T2F HFR: obdelnik nahledu radku (pozorovani) */
        int16_t *q = hfr_rect[hfr_id - 3]; q[0] = (int16_t)bm_src; q[1] = (int16_t)bm_rx; q[2] = (int16_t)bm_ry; q[3] = (int16_t)bm_rw; q[4] = (int16_t)bm_rh; }
    {   const int k[8] = { bm_src, bm_rx, bm_ry, bm_rw, bm_rh, kib_cropmarks_cfg(), get_global_draw() ? 1 : 0, hdmi_code };
        int same = 1; for (int j = 0; j < 8; j++) if (k[j] != bm_lk[j]) same = 0;
        if (same && !bad && !bm_in_max && !bm_dim_max && bm_ne && !bm_nnr && !bm_noff && !bm_lockf && !ext) {   /* ciste okno, obdelnik jako minule ⇒ 1 radek (log brany) */
            t0_log("   BMP1 OK: vzorku %d (po rozjezdu %d) | obdelnik %s x %d y %d w %d h %d (beze zmeny) | uvnitr 0 z %d, mimo Dim 0 z %d, cerna 02 %d (pres svetly YUV %d, max %d)\n", (int)bm_n, (int)bm_ne,
                   sn[bm_src < 3 ? bm_src : 0], bm_rx, bm_ry, bm_rw, bm_rh, (int)bm_gin, (int)bm_gout, (int)bm_blk_last, (int)bm_lit_last, (int)bm_lit_max);
            return 0; }
        for (int j = 0; j < 8; j++) bm_lk[j] = k[j]; }
    t0_log("   BMP1 okno %d ms: vzorku %d (po rozjezdu %d ms: %d, bez obdelniku %d, BMP vyp %d, zamek / buffer %d) | obdelnik %s x %d y %d w %d h %d | cropmarks %s %d..%d x %d..%d cfg %x | GD %s listy %d / %d | vystup %s (hdmi_code %d) os %d,%d %dx%d\n",
           (int)len_ms, (int)bm_n, (int)BM_GRACE, (int)bm_ne, (int)bm_nnr, (int)bm_noff, (int)bm_lockf, sn[bm_src < 3 ? bm_src : 0], bm_rx, bm_ry, bm_rw, bm_rh,
           bm_cok ? "ano" : "ne", bm_cx1, bm_cx2, bm_cy1, bm_cy2, (unsigned)kib_cropmarks_cfg(), get_global_draw() ? "ON" : "OFF", bm_top, bm_bot,
           ext ? "HDMI" : "LCD", hdmi_code, os.x0, os.y0, os.x_ex, os.y_ex);
    const char *v = !bm_ne ? (bm_nnr ? "NEHODNOCENO (bez obdelniku zaznamu)" : "NEHODNOCENO (bez vzorku po rozjezdu)")
                  : af ? "INFO: displej Canonu (po klikani na INFO)"
                  : (bm_in_bad && bm_dim_bad) ? "CHYBA: overlay pres obraz + Dim mimo obraz" : bm_in_bad ? "CHYBA: overlay pres obraz" : bm_dim_bad ? "CHYBA: Dim mimo obraz"
                  : (bm_in_max || bm_dim_max) ? "OK (v rozjezdu INFO)" : "OK";
    t0_log("   BMP1 vysledek: uvnitr 02+03 max %d z %d (%d promile) v +%d ms, po rozjezdu max %d promile, posledni %d z %d, vzorku nad 5 promile %d, bbox %d,%d..%d,%d | mimo Dim 03 max %d v +%d ms, posledni %d z %d, vzorku nad 0 %d | mimo cerna 02 posledni %d (pres svetly YUV %d, max %d) ⇒ %s\n",
           (int)bm_in_max, (int)bm_in_gmax, (int)(bm_in_max * 1000u / bm_in_gmax), (int)bm_in_tmax, (int)(bm_in_emax * 1000u / bm_in_egmax), (int)bm_in_last, (int)bm_gin, (int)bm_in_bad,
           bm_bx0, bm_by0, bm_bx1, bm_by1, (int)bm_dim_max, (int)bm_dim_tmax, (int)bm_dim_last, (int)bm_gout, (int)bm_dim_bad, (int)bm_blk_last, (int)bm_lit_last, (int)bm_lit_max, v);
    if (bm_snap) {
        if (!LF || LF->fio_ok()) { char fn[32]; snprintf(fn, sizeof(fn), "ML/LOGS/%sR%dS%dB.BM8", snap_pfx(), round_i + 1, step_i + 1);
            FILE *f = FIO_CreateFile(fn); if (f) { FIO_WriteFile(f, bm_snap, BM_SW * BM_SH); FIO_CloseFile(f); bm_snaps++; ag_bmsn++; t0_log("   BMP1 snimek %s (360x240, index palety; LCD 720x480, HDMI cele platno 810x540 od -45,-30)\n", fn); } }
        free(bm_snap); bm_snap = 0; }
    return bad ? 1 : 0;
}
/* metriky snimku LCD 360×240 (snap): prumer Y, U, V (chroma int8 se znamenkem), dh = prumer |Y0 − Y1| sousednich px ×10
 * (sum / mozaika); reference = 1. okno LV po prepnuti rezimu */
typedef struct { int y, u, v, dh; } im_t;
static im_t im_ref; static int im_have = 0;
static void im_calc(const uint8_t *b, im_t *m)
{
    int32_t sy = 0, su = 0, sv = 0, sd = 0, n = 0;
    for (uint32_t r = 0; r < SNAP_H; r += 4u) for (uint32_t x = 0; x < SNAP_W / 2u; x += 2u) {
        const uint8_t *q = b + (r * (SNAP_W / 2u) + x) * 4u;
        sy += q[1] + q[3]; su += (int8_t)q[0]; sv += (int8_t)q[2]; sd += q[1] > q[3] ? q[1] - q[3] : q[3] - q[1]; n++;
    }
    m->y = sy / (2 * n); m->u = su / n; m->v = sv / n; m->dh = sd * 10 / n;
}
static int im_dev(const im_t *m)   /* odchylka od reference rezimu / ruzovy nadech (U i V vysoko) / cerno; prahy hrube — kalibrovat z cisteho behu */
{
    const int du = m->u - im_ref.u, dv = m->v - im_ref.v;
    return (m->u > 25 && m->v > 25) || (im_have && (du > 20 || du < -20 || dv > 20 || dv < -20 || m->dh > 2 * im_ref.dh + 30 || (im_ref.y > 40 && m->y < 10)));
}
static void snap_write_lv(int k, const char *tag)   /* T2v16: snimky okna LV (L = po rozjezdu, M = konec) */
{
    if (!snap[k] || (LF && !LF->fio_ok())) return;
    char fn[32]; snprintf(fn, sizeof(fn), "ML/LOGS/%sR%dS%d%s.YUV", snap_pfx(), round_i + 1, step_i + 1, tag);
    FILE *f = FIO_CreateFile(fn); if (f) { FIO_WriteFile(f, snap[k], SNAP_SZ); FIO_CloseFile(f); }
}
/* ── HDF (02.12.2026): cast „HDMI full“ — paka lvfix_hdog_on (nahled z RAM 5.8K / 5.7K 1.53 i na HDMI 1080) a radek HDF1 na konci okna LV ── */
extern volatile int __attribute__((weak)) lvfix_hdog_on;          /* lvfix HDOG: 0 = nahled Canonu na HDMI (vychozi), 1 = nahled z RAM na overenem HDMI 1080 */
extern volatile uint32_t __attribute__((weak)) lvfix_hdog_n[4];    /* [0] povoleno [1] odmitnuto [2] sezeni OG2 s ext. vystupem [3] snimku bezici */
extern volatile uint32_t __attribute__((weak)) lvfix_ext;          /* lvfix: bit 0 HDMI, 1 AV, 2 ML ext_monitor_hdmi, 3 Evf cesta, 4 HPD HDMI, 5 HPD AV */
extern volatile int __attribute__((weak)) crop_ram13_lv;           /* FR1: crop_rec — 1x3 Full z RAM aplikovan posledni zmenou LV */
extern volatile uint32_t __attribute__((weak)) crop_ram13_sw[2];   /* FR1: crop_rec — prepnuti do Full z RAM / z Full z RAM */
extern int __attribute__((weak)) crop_mood_ram13(void);            /* FR1: crop_rec — volby Crop mood => Full z RAM (bez prepisu prehravace) */
extern int __attribute__((weak)) overlay_og(void);                    /* FR1: lvfix — 0 bez nahledu z RAM, 1 ceka na 1. snimek, 2 hotovo / FAULT */
extern int __attribute__((weak)) mlvl_bpp(void);                   /* FR1: mlv_lite — bity kontejneru Data format (Full z RAM jen 14) */
static int t2_ram13(void) { return &crop_ram13_lv && crop_ram13_lv && !(&lvfix_ext && lvfix_ext) && video_mode_fps == 24; }   /* FR1: = lvfix RAM13 (na HDMI / AV vzdy Full LL) */
/* U7 (11.12.): Full z RAM mimo 2.46 = vyrez radku LCD te2 (1,4) sadou lvfix c169_t (kind = crop_rec_ratio 1..6 = 2.39 / 2.35 / 4.1K / 2.20 / 2:1 / UHD; 3x3 16:9 = 7); 2.46 bez vyrezu.
 * Podpis C0F11590 po initu = emulace EEKO FUN_01e17834 z nativniho radku (2.46 = mereni T2P39), vystup 720 x out centrovany Canonem. */
extern int __attribute__((weak)) crop_rec_ratio(void);
extern volatile uint32_t __attribute__((weak)) lvfix_c169;   /* lvfix: sada vyrezu LCD pripravena (te2 + patch + okno histogramu), 0 = nativ */
static int t2_r13k(void) { const int r = &crop_rec_ratio ? crop_rec_ratio() : 0; return r > 6 || r <= 0 || (r < 4 && !t2_ram13()) ? 0 : r; }
static uint32_t t2_r13sig(int k) { return k == 4 ? 0x01840357u : k == 5 ? 0x01830307u : k == 6 ? 0x02CF04FFu : k == 1 ? 0x01790387u : k == 2 ? 0x017E0387u : k == 3 ? 0x02FD054Fu : k == 7 ? 0x021B03B7u : 0x027F03BFu; }
static uint32_t t2_r13ro(void) { const int r = &crop_rec_ratio ? crop_rec_ratio() : 0; return (r >= 1 && r <= 3 && !t2_ram13()) ? 0x093A011Bu : 0x0962011Bu; }   /* RC5U: cteni 6804 v 1x3 — vlastni jen Full LL 2.39 / 2.35 / 4.1K */
static int t2_r13out(int k) { return k == 4 ? 327 : k == 5 ? 360 : k == 1 ? 301 : k == 2 ? 305 : (k == 6 || k == 3 || k == 7) ? 405 : 0; }
static int w13_col(uint32_t a, uint32_t x0, uint32_t x1)   /* prumer |Y(r) - Y(r + 1)| x 100 ve sloupcich x0..x1 (krok 8 px), 200 radku kolem stredu */
{
    uint32_t t = 0, n = 0;
    for (uint32_t x = x0; x < x1; x += 8u) {
        int p = -1;
        for (uint32_t r = 440u; r < 640u; r++) {
            const int q = (int)((*(volatile uint32_t *)((a | 0x40000000u) + r * 3840u + x * 2u) >> 8) & 0xFFu);
            if (p >= 0) { t += (uint32_t)(q > p ? q - p : p - q); n++; }
            p = q;
        }
    }
    return n ? (int)(t * 100u / n) : -1;
}
/* HVC (user 31.12.: horni pruh vetsi nez dolni): 1. a posledni radek HDMI s obrazem (ze 24 bodu aspon 3 s Y > 2; cerne radky maji 0) = vyska obou pruhu; svetla scena, jen cteni RAM */
static int hvc_row(uint32_t a, uint32_t r)
{
    int n = 0;
    for (uint32_t i = 0; i < 24u; i++) n += ((*(volatile uint32_t *)((a | 0x40000000u) + r * 3840u + (40u + 80u * i) * 2u) >> 8) & 0xFFu) > 2u;
    return n >= 3;
}
static void hvc_log(uint32_t a)
{
    int t = 0, b = 1079;
    while (t < 540 && !hvc_row(a, (uint32_t)t)) t++;
    while (b > 540 && !hvc_row(a, (uint32_t)b)) b--;
    const int d = t - (1079 - b);
    t0_log("   HVC pruhy: nahore %d, dole %d radku, rozdil %d => %s\n", t, 1079 - b, d, t >= 540 || b <= 540 ? "TMA (nehodnoceno)" : d > 5 || d < -5 ? "NEVYSTREDENO" : "vystredeno");   /* 4 = 4 */
}
static void w13_log(void)   /* jen cteni RAM, mimo REC */
{
    const uint32_t a = disp_addr(), g = (uint32_t)shamem_read(0xC0F04010u);
    if (RECORDING || !lv || hdmi_code < 5 || !a || (a & 3u) || (a & ~0x40000000u) + 4147200u > 0x20000000u) { t0_log("   W13 nemereno (buffer %x)\n", (unsigned)a); return; }
    hvc_log(a);
    const int l = w13_col(a, 64u, 176u), s = w13_col(a, 1664u, 1776u), p = w13_col(a, 1800u, 1912u);
    const int wide = (g & 0xFFFFu) == 3840u, e = w13_col(a, 1888u, 1920u), m = w13_col(a, 1840u, 1872u);   /* roleta 4.1K (784 px z LCD vetve) mela jen sl. 1881..1919 [M RC6K] */
    t0_log("   W13 platno %dx%d | svisly rozdil Y x100: vlevo 64..175 %d, 1664..1775 %d, vpravo 1800..1911 %d | 1840..1871 %d, 1888..1919 %d ⇒ %s\n", (int)((g & 0xFFFFu) / 2u), (int)(g >> 16) + 1,
           l, s, p, m, e, !wide ? "uzke platno" : (e > 5 * m / 2 && e > 150) ? "ROLETA VPRAVO" : (s < 100 && p < 100) ? "MALO DETAILU (nerozhodnuto)" : (p > 5 * s / 2 && p > 300) ? "PRUH VPRAVO" : "bez pruhu");   /* 7 cisel + 1 text = 8 argumentu */
}
/* W13R (jen kit): totez pred REC a za REC + snimek praveho okraje 1:1 (user: vada bezela za REC, W13 meri jen mimo REC) */
static int wr_sn = 0, wr_v[2][4]; static uint32_t wr_g[2];   /* 1 = porizeno pred REC, 2 = i za REC */
static int wr_run(void) { return sc == 2 && (t2_run == T2P_HDF || t2_run == T2P_HDW) && hdmi_code >= 5; }
static int wr_take(int i)   /* i 0 pred REC, 1 za REC; jen cteni RAM */
{
    const uint32_t a = disp_addr(), g = (uint32_t)shamem_read(0xC0F04010u);
    if ((g & 0xFFFFu) != 3840u || !a || (a & 3u) || (a & ~0x40000000u) + 4147200u > 0x20000000u) return 0;
    const int k = i + 1;
    if (!snap[k]) { snap[k] = malloc(SNAP_SZ); if (!snap[k]) { snap_mf++; return 0; } }
    const volatile uint32_t *src = (const volatile uint32_t *)((a | 0x40000000u) + 420u * 3840u + 1560u * 2u);
    uint32_t *dst = (uint32_t *)snap[k];
    for (uint32_t y = 0; y < SNAP_H; y++) for (uint32_t x = 0; x < SNAP_W / 2u; x++) dst[y * (SNAP_W / 2u) + x] = src[y * 960u + x];
    wr_g[i] = g; wr_v[i][0] = w13_col(a, 64u, 176u); wr_v[i][1] = w13_col(a, 1160u, 1272u); wr_v[i][2] = w13_col(a, 1664u, 1776u); wr_v[i][3] = w13_col(a, 1800u, 1912u);
    return 1;
}
static void wr_log(void)
{
    t0_log("   W13R (INFO) svisly rozdil Y x100 ve sloupcich 64 / 1160 / 1664 / 1800 (sirka 112): pred REC %d %d %d %d | za REC %d %d %d %d | brana %x / %x | snimky P / R x 1560..1919 y 420..659 1:1\n",
           wr_v[0][0], wr_v[0][1], wr_v[0][2], wr_v[0][3], wr_v[1][0], wr_v[1][1], wr_v[1][2], wr_v[1][3], (unsigned)wr_g[0], (unsigned)wr_g[1]);   /* 10 = 10 */
}
/* HB2 (jen kit): cerne pruhy 720p HFR na HDMI ve VSECH zobrazenych bufferech (snimek H7 vidi 1 ze 4): v kazdem tiku okna LV 20 x 6 bodu nahore a dole; vypln = Y 0 */
static uint32_t hb_n = 0, hb_d = 0, hb_mx = 0, hb_an = 0, hb_a[6], hb_ad[6];
static void hb_tick(void)
{
    const uint32_t g = (uint32_t)shamem_read(0xC0F04010u), a = disp_addr(), H = (g >> 16) + 1u;
    if (RECORDING || !lv || hdmi_code < 5 || (g & 0xFFFFu) != 0x0A00u || H > 520u || !a || (a & 3u) || (a & ~0x40000000u) + 1382400u > 0x20000000u) return;
    const uint32_t y0 = (540u - H) / 2u, b = a | 0x40000000u; uint32_t m = 0, k = 0;
    for (uint32_t r = 0; r < 6u; r++) for (uint32_t x = 0; x < 20u; x++) {
        const uint32_t y = 1u + r * (y0 - 2u) / 6u, w = 32u + 64u * x;
        const uint32_t t = *(volatile uint8_t *)(b + (y * 1280u + w) * 2u + 1u), d = *(volatile uint8_t *)(b + ((539u - y) * 1280u + w) * 2u + 1u);
        if (t > m) m = t;
        if (d > m) m = d;
    }
    while (k < hb_an && hb_a[k] != a) k++;
    if (k == hb_an && hb_an < 6u) { hb_a[k] = a; hb_ad[k] = 0; hb_an++; }
    hb_n++; if (m > hb_mx) hb_mx = m;
    if (m) { hb_d++; if (k < 6u) hb_ad[k]++; }
}
static void hb_log(void)
{
    uint32_t bd = 0; for (uint32_t k = 0; k < hb_an; k++) if (hb_ad[k]) bd++;
    t0_log("   HB2 pruhy 720p HDMI: vzorku %d, s obrazem v pruhu %d, max Y %d | bufferu %d, z toho spinavych %d => %s\n",
           (int)hb_n, (int)hb_d, (int)hb_mx, (int)hb_an, (int)bd, bd ? "SPINAVE" : "ciste");   /* 6 = 6 */
}
static int hdog_used = 0;
static int hdf_a_step = -1;   /* krok s A_HDOG 0 v casti HDF (rameno A = nahled Canonu: ruzovy sum 5.8K = ocekavana mozaika MZ1 ⇒ jen INFO v tomto kroku) */
static void hdog_restore(void)   /* konec / preruseni casti ⇒ prepinac na vychozi 1 (nahled z RAM i na HDMI; plati hned: og2_tick) */
{
    if (!hdog_used) return;
    hdog_used = 0;
    const int g0 = &lvfix_hdog_on ? lvfix_hdog_on : -1;
    if (&lvfix_hdog_on) lvfix_hdog_on = 1;
    t0_log("   HDOG paka zpet: lvfix_hdog_on %d -> %d (vychozi 1)\n", g0, &lvfix_hdog_on ? lvfix_hdog_on : -1);   /* 2 konverze = 2 argumenty */
}
/* Snimek M = cele HDMI 1920x1080 vzorkovane 360x240 (snap_take: slovo w radku i = HDMI x 10w, 10w+1, y 4i ⇒ vidi y 0..956).
 * Obdelnik obrazu = sloupce / radky, kde aspon 1/20 vzorku neni cerne pozadi (Y0 + Y1 > 32 nebo |U| + |V| > 8; pasy lvfix a okoli platna
 * Canonu = 0). Uvnitr prumer U / V (int8; ruzovy sum Canonu v 5.8K = U i V vysoko) a dH (hrubost). Jen cteni snimku v RAM. */
static void hdf_log(const uint8_t *b)
{
    const uint32_t g = (uint32_t)shamem_read(0xC0F04010u);   /* brana platna HDMI: (H - 1) << 16 | 2W (stin, jako lvfix HDMI2) */
    int c0 = -1, c1 = -1, r0 = -1, r1 = -1, mu = 0, mv = 0, md = 0;
    if (b) {
        static uint16_t cn[SNAP_W / 2u], rn[SNAP_H];   /* 840 B */
        const uint32_t ww = SNAP_W / 2u;
        memset(cn, 0, sizeof(cn)); memset(rn, 0, sizeof(rn));
        for (uint32_t r = 0; r < SNAP_H; r++) for (uint32_t w = 0; w < ww; w++) {
            const uint8_t *q = b + (r * ww + w) * 4u; const int u = (int8_t)q[0], v = (int8_t)q[2];
            if (q[1] + q[3] > 32 || (u < 0 ? -u : u) + (v < 0 ? -v : v) > 8) { cn[w]++; rn[r]++; }
        }
        for (uint32_t w = 0; w < ww; w++) if (cn[w] >= SNAP_H / 20u) { if (c0 < 0) c0 = (int)w; c1 = (int)w; }
        for (uint32_t r = 0; r < SNAP_H; r++) if (rn[r] >= ww / 20u) { if (r0 < 0) r0 = (int)r; r1 = (int)r; }
        if (c0 >= 0 && r0 >= 0) {
            int32_t su = 0, sv = 0, sd = 0, n = 0;
            for (int r = r0; r <= r1; r += 2) for (int w = c0; w <= c1; w++) {
                const uint8_t *q = b + ((uint32_t)r * ww + (uint32_t)w) * 4u;
                su += (int8_t)q[0]; sv += (int8_t)q[2]; sd += q[1] > q[3] ? q[1] - q[3] : q[3] - q[1]; n++;
            }
            if (n) { mu = su / n; mv = sv / n; md = sd * 10 / n; }
        }
    }
    const int x0 = c0 < 0 ? -1 : 10 * c0, x1 = c1 < 0 ? -1 : 10 * c1 + 9, y0 = r0 < 0 ? -1 : 4 * r0, y1 = r1 < 0 ? -1 : 4 * r1 + 3;
    t0_log("   HDF1 HDMI platno: brana C0F04010 %x = %dx%d | obraz snimku M x %d..%d y %d..%d (HDMI px, krok 10 / 4, y vidi do 959) sirka %d vyska %d | uvnitr U %d V %d dH %d.%d"
           " | HDOG paka %d povoleno %d odmitnuto %d sezeni %d snimku %d | ext %x hdmi_code %d%s\n",
           (unsigned)g, (int)(g & 0xFFFFu) / 2, (int)(g >> 16) + 1, x0, x1, y0, y1, x0 < 0 ? 0 : x1 - x0 + 1, y0 < 0 ? 0 : y1 - y0 + 1, mu, mv, md / 10, md % 10,
           &lvfix_hdog_on ? lvfix_hdog_on : -1, &lvfix_hdog_n[0] ? (int)lvfix_hdog_n[0] : -1, &lvfix_hdog_n[0] ? (int)lvfix_hdog_n[1] : -1,
           &lvfix_hdog_n[0] ? (int)lvfix_hdog_n[2] : -1, &lvfix_hdog_n[0] ? (int)lvfix_hdog_n[3] : -1, &lvfix_ext ? (unsigned)lvfix_ext : 0u, hdmi_code,
           b ? "" : " (bez snimku M)");   /* 21 konverzi = 21 argumentu */
}
/* HD7 (02.12.): snimek zobrazovaneho bufferu HDMI v Canon 720p v geometrii EEKO (rozted 1280 px, 540 r.; ML vram tu hlasi 1920x540) — kazde 4. slovo UYVY
 * (px 8x, 8x + 1) a kazdy 2. radek ⇒ 320 x 270 = SNAP_SZ; na PC sirka x1,5 (pixel bufferu 0,75) ⇒ 480 x 270 = 16:9 obrazovky.
 * Jen cteni RAM, mimo REC, zapis jen s fio_ok (do snap[0] — jen v krocich stavu, prehravac PL720 v tu chvili nebezi). */
static void hd7_snap(void)
{
    const uint32_t a = disp_addr();
    if (!hd7_prog || RECORDING || !lv || !a || (a & 3u) || (a & ~0x40000000u) + 1280u * 540u * 2u > 0x20000000u || (LF && !LF->fio_ok())) return;
    if (!snap[0]) { snap[0] = malloc(SNAP_SZ); if (!snap[0]) { snap_mf++; return; } }
    const volatile uint32_t *src = (const volatile uint32_t *)(a | 0x40000000u); uint32_t *dst = (uint32_t *)snap[0];
    for (uint32_t y = 0; y < 270u; y++) for (uint32_t x = 0; x < 160u; x++) dst[y * 160u + x] = src[(2u * y) * 640u + 4u * x];
    char fn[32]; snprintf(fn, sizeof(fn), "ML/LOGS/H7R%dS%d.YUV", round_i + 1, step_i + 1);
    FILE *f = FIO_CreateFile(fn); if (f) { FIO_WriteFile(f, snap[0], SNAP_SZ); FIO_CloseFile(f); }
    snap_have[0] = 0;
    t0_log("   HD7 snimek %s @%x\n", fn, (unsigned)a);
}

/* souhrn testu pro verdikt */
static uint32_t nm1_az0 = 0, nm1_rf0 = 0, nm1_maxp = 0;   /* NM1: mlvl_fn [0] / [1] na zacatku casti, max prob pri startu REC */
static uint32_t ag_pcut = 0, ag_bf = 0, ag_rdscn = 0;   /* C1: klipu s buffer_full / z nich s rezem LV; T2E1: tma za REC zrusena RAW (scena) */
static uint32_t ag_frz = 0, ag_frzs = 0, ag_rfrz = 0, ag_rfrzs = 0, ag_clips = 0, ag_part = 0, ag_dup = 0, ag_miss = 0, ag_cerr = 0, ag_img = 0, ag_pskip = 0, ag_nsnap = 0, ag_win = 0, ag_dark = 0;
static uint32_t ag_mz = 0, ag_mzs = 0, ag_mg = 0, ag_hr = 0, ag_lag = 0, ag_lp = 0, ag_lpm = 0, ag_lps = 0;   /* MZ1 / HR1 / LZ1: oken s mozaikou (posl. krok), s magentou (INFO), LV pod prahem bez haku, LCD opakuje, castecne stani (max ms, krok) */
static char ag_long[96];
static int mlv_r0 = 0, mlv_a0 = 0;   /* T2v16: mlv_lite Resolution / Aspect ratio usera pred testem (crop_rec prepis T2 je meni jako menu a ma je vratit) */
static uint32_t goto_idx = 0; static struct lvplay_tclip goto_clip;   /* T2v16: cil A_GOTO c < 0 (zjisten pred sezenim — tapi clip() za sezeni vraci 0) */
/* NOUZOVY UKLID v souhrnu sezeni (lvfix stream_end pri timeoutu) */
static int pfile_emerg(int p)
{
    char fn[32]; snprintf(fn, sizeof(fn), "ML/LOGS/P%02dSUM.TXT", p);
    FILE *f = FIO_OpenFile(fn, O_RDONLY | O_SYNC); if (!f) return -1;
    static char b[2048 + 16]; int hit = 0, keep = 0, r;
    while (!hit && (r = FIO_ReadFile(f, b + keep, 2048)) > 0) {
        int n = keep + r; b[n] = 0;
        for (int i = 0; i + 7 <= n && !hit; i++) if (!memcmp(b + i, "NOUZOVY", 7)) hit = 1;
        keep = n >= 8 ? 8 : n; for (int i = 0; i < keep; i++) b[i] = b[n - keep + i];   /* presah slova pres hranici bloku */
    }
    FIO_CloseFile(f); return hit;
}

/* ── verdikt useku prehravani z rozdilu stavu (s0 = po rozjezdu, s1 = po SEG_MS) ── */
enum { F_START = 1, F_FEWDEC = 2, F_DECERR = 4, F_RAW0 = 8, F_LCDBLACK = 16, F_NOSAMP = 32, F_EMERG = 64, F_END = 128, F_SAMESZ = 256, F_NOCLIP = 512, F_REC = 1024, F_FILE = 2048,
       F_MODE = 4096, F_LVFPS = 8192, F_LVLAG = 16384, F_LVFZ = 32768, F_LVOFF = 65536, F_LCDSTILL = 131072, F_FRAMES = 262144, F_MENU = 524288,
       F_SDPART = 1048576, F_CERR = 2097152, F_LCDFRZ = 4194304, F_LCDFIX = 8388608, F_PART = 16777216, F_DUP = 33554432, F_RECFRZ = 67108864, F_RES = 134217728, F_RECDARK = 268435456, F_LATE = 536870912, F_BMP = 1073741824 };   /* T2F S2: F_BMP = detektor BMP vrstvy (radky BMP1) */
#define F_BLACK ((int)0x80000000u)   /* CERNA (FX822): cerna v MLV (RAWI) mimo 2047 +- 50 ve 14 b — bit 31 (enum int konci bitem 30); reasons() posouva 1u */
#define F_N 32
#define CRN_REF 2047   /* CERNA (FX822): cerna 5D3 ve 14 b (raw.c BLACK_LEVEL, mlv_lite BLACK14_5D3) */
#define CRN_TOL 50     /* tolerance ve 14 b (FX817–FX820 [M]: ciste starty 2047, spatne 910..12702) */
enum { W_STALL = 1, W_IMG = 2, W_PSKIP = 4, W_BFULL = 8, W_MG = 16 };   /* MG1 (fx1018): magenta bez svu jen v casti vzorku okna = mozaika se svislym svem (2K 1:1 FX1005 / FX1017), ne ruzova scena */   /* BF2 (U9): W_BFULL jen INFO (REC sam pri buffer full = CF nestiha, vykon meri REL) */   /* T2v16: VAROVANI (krok OK, verdikt „S VYHRADOU“); W_IMG jen INFO (prahy metrik se kalibruji z cisteho behu) */
#define W_VERD (W_STALL | W_PSKIP | W_MG)
#define W_N 5
enum { F2_MOSAIC = 1, F2_LCDPART = 2, F2_SEV = 4, F2_GEO = 8, F2_PL1 = 16, F2_RAMSK = 32 };   /* CR1 (22.12.): PL1 brana v castech plynulosti, nahled z RAM preskakuje */   /* GEO1 (18.12.): HDMI 720p HFR nahled Canonu 16:9 (roztazeny) */   /* SV2 (14.12.): F2_SEV = sev za REC (OG5SV) */
/* MZ1 / LZ1 (01.12.): bity step_bad2 (step_bad ma vsech 32 bitu obsazeno) */
#define F2_N 6
/* ── Platno 1x1 na HDMI (lvfix t4_tab / kopie): radek X5F1 na konci okna LV, X5F3 na klip. Jen cteni RAM a C0F04010 (stin). ── */
extern volatile uint32_t __attribute__((weak)) lvfix_x5cv_n[X5F_N];   /* citace, indexy X5F_* (lvfix_api.h) */
extern int __attribute__((weak)) lvfix_t4_ok(uint32_t set, uint32_t rec);
extern int __attribute__((weak)) crop_x5_w_req, __attribute__((weak)) crop_x5_rec_req;
#define X5F_C(i) (&lvfix_x5cv_n[0] ? (int)lvfix_x5cv_n[(i)] : -1)
static uint32_t x5f_zn0 = 0, x5f_zus0 = 0, x5f_dl0 = 0;   /* citace pred REC (kopie, DL) */
static void x5f_log(void)   /* konec okna LV 1x1 na HDMI: platno, ktere ma sada mit, brana te2 = C0F04010 */
{
    if ((cur_w & 0xFFFF) != 4) return;   /* jen W11(preset); po navratu voleb usera ne */
    if (!&lvfix_x5cv_n[0] || !&lvfix_t4_ok || !&crop_x5_w_req || !&crop_x5_rec_req) { t0_log("   X5F1: export chybi ⇒ CHYBA\n"); step_bad |= F_MODE; return; }
    const uint32_t g = (uint32_t)shamem_read(0xC0F04010u), act = lvfix_x5cv_n[X5F_ACT], tg = lvfix_x5cv_n[X5F_GATE], rec = (uint32_t)crop_x5_rec_req;
    const int t4 = lvfix_t4_ok((uint32_t)crop_x5_w_req, rec), ok = (!t4 || act == 8u) && (!act || (tg && g == tg));
    if (!ok) step_bad |= F_MODE;
    t0_log("   X5F1 sada %d %dx%d: platno akt %d (8 T4, 1 kopie, 0 bez zoomu), T4 ma byt %d | brana te2 %x C0F04010 %x | kopii %d max %d us | T4 nastaveno %d snimku %d odmitnuti %d ⇒ %s\n",
           (int)crop_x5_w_req, (int)(rec >> 16), (int)(rec & 0xFFFFu), (int)act, t4, (unsigned)tg, (unsigned)g, X5F_C(X5F_ZN), X5F_C(X5F_ZMX), X5F_C(X5F_T4A), X5F_C(X5F_T4F), X5F_C(X5F_T4R),
           ok ? "OK" : "CHYBA");   /* 13 konverzi = 13 argumentu */
}
static void x5f_rec_pre(void) { if (&lvfix_x5cv_n[0]) { x5f_zn0 = lvfix_x5cv_n[X5F_ZN]; x5f_zus0 = lvfix_x5cv_n[X5F_ZUS]; x5f_dl0 = lvfix_x5cv_n[X5F_DL]; } }
static void x5f_rec_post(int fr, int self, int sig10, int qk)   /* z rf_post (REC do samovolneho zastaveni) */
{
    if (!&lvfix_x5cv_n[0]) return;
    const uint32_t cn = lvfix_x5cv_n[X5F_ZN] - x5f_zn0, cus = lvfix_x5cv_n[X5F_ZUS] - x5f_zus0, dl = lvfix_x5cv_n[X5F_DL] - x5f_dl0;
    const int tn = &mlvl_tc[0] ? (int)mlvl_tc[4] : 0;
    t0_log("   X5F3 REC: snimku %d %s, zapis %d.%d MiB/s, fronta %d KiB | kopie %d sn. prum %d max %d us | Tc prum %d max %d us, nad 41.7 ms %d | DL %d\n",
           fr, self ? "SAM" : "strop", sig10 / 10, sig10 % 10, qk, (int)cn, cn ? (int)(cus / cn) : -1, X5F_C(X5F_ZMX),
           tn > 0 ? (int)(mlvl_tc[5] / (uint32_t)tn) : -1, tn > 0 ? (int)mlvl_tc[7] : -1, tn > 0 ? (int)mlvl_tc[8] : -1, (int)dl);   /* 12 konverzi = 12 argumentu */
}
static uint32_t seg_gate[3]; static int seg_geo[3];   /* PG1: platno HDMI a klic geometrie 1x3 na konci useku za proudu */
static void seg_eval(int k, int fail_start)
{
    seg_gate[k] = (uint32_t)shamem_read(0xC0F04010u); seg_geo[k] = &crop_rec_ratio ? crop_rec_ratio() : -1;
    uint32_t dn = s1.dec_ok - s0.dec_ok, db = s1.dec_bad - s0.dec_bad, pn = s1.pb2_n - s0.pb2_n;
    uint32_t rz = s1.pb2_rzero - s0.pb2_rzero, lb = s1.pb2_lblack - s0.pb2_lblack, d = pn ? pn : 1u;
    const struct lvplay_tclip *c = &seg_clip[k];
    const int sd_cf = cfg_span == 1 && k == 0 && s1.b_frames == 0 && cf_full && !strcmp(cf_full_nm, c->name);   /* SP1: .M00 prazdna, CF cast uplna (KONTROLA tehoz klipu) */
    uint32_t ra = (s1.pb2_ra - s0.pb2_ra) / d, blk = c->black ? c->black : 2048u;   /* T1c: cerna z RAWI (5D3 14 bit ~2048) */
    int dark = ra <= blk + DARK_MARGIN;                                              /* tmava scena ⇒ LCD cerne neni chyba */
    int bad = fail_start ? F_START : 0;
    const int p11 = lv_dispsize > 1;   /* T2v10: prehravac 1x1 (PLAY1 v a1, x5) — vzorkovac PB2 je jen 1x3/nativ (FX331 [M] P03 „PB2 0 vz.“, dekod 43 / 0 chyb) ⇒ PB2 kriteria N/A */
    if (!fail_start) {
        /* DK1 (22.12.2026): kratky klip (3.3K 14 b, svetla scena, buffer full po ~2 s) se hraje 1x ⇒ 30 dekodu nejde splnit [M RC1 k21 / k72: 22 z 45, 24 z 51 sn.];
         * u klipu z posledni KONTROLY staci 40 proc. jeho snimku, nejvys 30 */
        const uint32_t dkf = (chk_n && !strcmp(chk_clip.name, c->name)) ? (chk_fnmax + 1u) * 2u / 5u : 30u;
        if (dn < (c->W >= 5000u ? 4u : dkf < 30u ? dkf : 30u)) bad |= F_FEWDEC;   /* P58: 5.8K = cesta KOMPAKT bez svu (dekod 227 + kopie 438 ms [M FX686 P04–P06]) ⇒ ~1,4 sn/s, za 6 s 5–6 dekodu */
        if (db) bad |= F_DECERR;
        if (!pn && !p11) bad |= F_NOSAMP;
        if (rz) bad |= F_RAW0;
        if (pn && lb * 2u >= pn && !dark) bad |= F_LCDBLACK;
        if (s1.pb4_n >= 5u && s1.pb4_min == s1.pb4_max && !(chk_distinct > 1 && !strcmp(chk_clip.name, c->name))) bad |= F_SAMESZ;   /* B40: velikosti po 512 B ⇒ staticka tmava scena
                                                                                                    * da 7 stejnych vzorku [M FX688 krok 4: KONTROLA tehoz klipu 3 ruzne, 0 chyb] ⇒ plati jen bez KONTROLY s > 1 velikosti */
        if (cfg_span == 1 && k == 0 && s1.b_frames <= 0 && !sd_cf) bad |= F_SDPART;   /* T2f: spanning zapnuty, .M00 chybi (-5) nebo bez snimku a CF cast neuplna (SP1) */
    }
    seg_bad[k] = bad; seg_pfile[k] = s1.pfile;
    snprintf(seg_line[k], sizeof(seg_line[k]), "%s %s %dx%d%s | P%02d | dek %d (%d.%d/s) chyb %d | PB2 %d vz.: RAW prum %d (cerna %d%s) lok %d prazdnych %d | LCD Y %d lok %d cernych %d | W %d/%d | snimky %d..%d B (%d vz.)",
             SEG[k], c->name, (int)c->W, (int)c->H, c->span ? " +SD" : "", s1.pfile,
             (int)dn, (int)(dn * 1000u / SEG_MS), (int)(dn * 10000u / SEG_MS % 10u), (int)db, (int)pn,
             (int)ra, (int)blk, dark ? ", tmava scena" : "", (int)((s1.pb2_rl - s0.pb2_rl) / d), (int)rz,
             (int)((s1.pb2_ya - s0.pb2_ya) / d), (int)((s1.pb2_yl - s0.pb2_yl) / d), (int)lb, (int)s1.wr_rel, (int)s1.wr_exp,
             (int)s1.pb4_min, (int)s1.pb4_max, (int)s1.pb4_n);
    {   int l = strlen(seg_line[k]); snprintf(seg_line[k] + l, sizeof(seg_line[k]) - l, " | SD cast %d sn.%s | SD 50=%x 4c=%x", (int)s1.b_frames, sd_cf ? " (CF uplny = INFO)" : "", (unsigned)s1.sd_f50, (unsigned)s1.sd_f4c); }
    if (p11 && !pn) { int l = strlen(seg_line[k]); snprintf(seg_line[k] + l, sizeof(seg_line[k]) - l, " | PB2 N/A (1x1 a1)"); }   /* T2v10 */
}
static void sd_log(const char *kde)   /* T2f: priznaky ovladace SD (jen RAM) */
{   /* LG1 (FX608 [M]: 99× beze zmeny = 6,7 kB z 128 kB logu, brana „LOG PLNY“ v kroku 93/100) — start / konec / preruseni vzdy, jinak jen pri zmene */
    static uint32_t l50, l4c, lun;
    struct lvplay_tstat s; T->stat(&s);
    const int vzdy = !strcmp(kde, "start") || !strcmp(kde, "konec testu") || !strcmp(kde, "po preruseni");
    if (!vzdy && (uint32_t)s.sd_f50 == l50 && (uint32_t)s.sd_f4c == l4c && (uint32_t)s.sd_unlocks == lun) return;
    l50 = (uint32_t)s.sd_f50; l4c = (uint32_t)s.sd_f4c; lun = (uint32_t)s.sd_unlocks;
    t0_log("   SD %s: dev+50=%x (zamek po chybe) 4c=%x | hlidac odemkl %dx%s\n", kde, (unsigned)s.sd_f50, (unsigned)s.sd_f4c, (int)s.sd_unlocks, vzdy ? "" : " (ZMENA)");
}
static void rd2_log(const char *kde)   /* RD2 (FX817, INFO): raw detect mlv_lite pro tento stisk REC */
{
    if (!&mlvl_rd2[0]) { t0_log("   RD2 (%s): mlv_lite bez mlvl_rd2\n", kde); return; }
    if (mlvl_rd2[0] == rd2_s0) { t0_log("   RD2 (%s): raw detect pro tento stisk neprobehl (startu %d)\n", kde, (int)mlvl_rd2[0]); return; }
    const volatile uint32_t *r = mlvl_rd2;
    t0_log("   RD2 (INFO, %s): start REC #%d raw detect %s, pokusu %d za %d ms (duvody neuspechu: kit lvdbg)\n", kde, (int)r[0], r[1] ? "OK" : "FAIL", (int)r[2], (int)r[3]);   /* 1 %s + 1 %d + 1 %s + 2 %d */
}
/* OBV (FX819, INFO): svisly profil leveho OB pruhu RAW pri kazdem startu REC (vedle RD2) — prumer v 8 stejnych pasech radku active_area.y1+20 .. y2-20
 * (zacatek pasu zarovnan jako raw.c black_level_check_left: (ya & ~3) + (y0 & 3)), x 16 .. active_area.x1-16 krok 3, radky krok 16, 0 = vadny px
 * (= raw.c autodetect_black_level_calc). Cte raw_info.buffer cachovanym aliasem jako raw_get_pixel (14 b baleni), jen cteni RAM; kopie raw_info predem.
 * FX817 [M]: 50p 24 % radku OB >= 728 s ~8200 (ref 3533) ⇒ kontrola cerne FAIL; profil po pasech ukaze, od ktereho radku (rameno A i B). */
static int obv_px(const uint8_t *buf, int pitch, int x, int y)   /* = raw_get_pixel_ex s pevnou roztec */
{
    const struct raw_pixblock *p = (const struct raw_pixblock *)(buf + y * pitch + (x / 8) * 14);
    switch (x % 8) {
        case 0: return p->a;
        case 1: return p->b_lo | (p->b_hi << 12);
        case 2: return p->c_lo | (p->c_hi << 10);
        case 3: return p->d_lo | (p->d_hi << 8);
        case 4: return p->e_lo | (p->e_hi << 6);
        case 5: return p->f_lo | (p->f_hi << 4);
        case 6: return p->g_lo | (p->g_hi << 2);
        default: return p->h;
    }
}
static void obv_log(const char *kde)
{
    static struct raw_info ri; ri = raw_info;   /* static: zasobnik rl_task */
    const uint8_t *buf = (const uint8_t *)ri.buffer;
    const int pitch = ri.pitch, x1 = ri.active_area.x1, y1 = ri.active_area.y1, y2 = ri.active_area.y2;
    if (!buf || (uint32_t)buf < 0x00100000u || (uint32_t)buf >= 0x60000000u || pitch <= 0 || ri.bits_per_pixel != 14 || x1 < 40 || y2 - y1 < 120 || y2 > ri.height) {
        t0_log("   OBV (%s): neni levy OB pruh / buffer (buf %x pitch %d bpp %d x1 %d y1 %d y2 %d vyska %d)\n", kde, (unsigned)(uint32_t)buf, pitch, ri.bits_per_pixel, x1, y1, y2, ri.height);   /* 8 konverzi = 8 argumentu */
        return;
    }
    const int y0 = y1 + 20, ye = y2 - 20, xe = x1 - 16;
    static int ba[8], bb[8], bm[8]; int sa = 0, na = 0;
    for (int i = 0; i < 8; i++) {
        int ya = y0 + i * (ye - y0) / 8; const int yb = y0 + (i + 1) * (ye - y0) / 8;
        ya = (ya & ~3) + (y0 & 3);
        int s = 0, n = 0;
        for (int y = ya; y < yb; y += 16) for (int x = 16; x < xe; x += 3) { const int p = obv_px(buf, pitch, x, y); if (!p) continue; s += p; n++; }
        ba[i] = ya; bb[i] = yb; bm[i] = n ? s / n : -1; sa += s; na += n;
    }
    t0_log("   OBV (INFO, %s): levy OB x 16..%d krok 3, r. %d..%d krok 16 | %d-%d %d | %d-%d %d | %d-%d %d | %d-%d %d | %d-%d %d | %d-%d %d | %d-%d %d | %d-%d %d | celkem %d (n %d) | buf %x pitch %d\n",
           kde, xe, y0, ye, ba[0], bb[0], bm[0], ba[1], bb[1], bm[1], ba[2], bb[2], bm[2], ba[3], bb[3], bm[3], ba[4], bb[4], bm[4], ba[5], bb[5], bm[5], ba[6], bb[6], bm[6], ba[7], bb[7], bm[7],
           na ? sa / na : -1, na, (unsigned)(uint32_t)buf, pitch);   /* 32 konverzi = 32 argumentu */
}
/* Cast 3x3 720p HFR (T2P24): SLW (step_finish) za krok citace slr_hook lvfix (lvfix_slw): slurpu, ch4 jeste bezi (radky), zive prearmovani, abort — mimo REC / za REC.
 * UK863 (02.12.): pasivni rekon FX821 (OBV+ / OBVX / RD2+ / CH4R / SLOTOV, otazky cerne / ch4 uzavrene) odlozen do archivu
 * (v archivu forku). */
static int __attribute__((noinline)) rx_on(void) { return sc == 2 && (t2_run == T2P_V720 || t2_run == T2P_HO); }   /* LR13B: cast 50 meri R59L START / VSX / SLW720 jako cast 24 */
static uint32_t rx_w0[6];   /* SLW: lvfix_slw na zacatku kroku */
static void vsx_step_log(void)   /* step_finish: VSX za krok (jen kdyz se v kroku merilo okno LV); citace od zacatku kroku */
{
    if (vsx_n && rx_on()) t0_log("   VSX (INFO, krok): CBR_VSYNC lvtest %d sn., trvani prum %d.%d max %d us\n",
                                 (int)vsx_n, (int)(vsx_sum / vsx_n), (int)((vsx_sum * 10u / vsx_n) % 10u), (int)vsx_max);   /* 4 %d = 4 argumenty */
    vsx_sum = vsx_n = vsx_max = 0;
}
static void tk2w_act(int on, const char *tag)   /* TK2 okno kroku (lvdbg W4): start / stop + radek do T2 logu; Σ ML / Canon / volno PowerMgr v us/s (10000 = 1 proc.) */
{
    if (!&lvdbg_tk2_step) { if (!on) t0_log("   %s (INFO): bez lvdbg (kit)\n", tag); return; }
    if (on) { lvdbg_tk2_step(1, 0, 0, 0, 0); return; }
    int32_t o[7]; static char tx[220]; const int n = lvdbg_tk2_step(0, o, 7, tx, sizeof(tx));
    if (n < 7 || o[5] <= 0) { t0_log("   %s (INFO): bez odberu (TK2 vypnuty / okno < 1 s)\n", tag); return; }
    t0_log("   %s (INFO, %d s): busy %d promile | volno PowerMgr %d, ML %d, zapis %d, Canon %d us/s | prepnuti %d/s | ulohy:%s\n",
           tag, (int)o[5], (int)o[0], (int)o[1], (int)o[2], (int)o[3], (int)o[4], (int)o[6], tx);   /* 9 konverzi = 9 argumentu */
    {   const int sw = lvdbg_tk2_step(2, 0, 0, tx, sizeof(tx));   /* FX876: podle probuzeni/s (H-CHURN) */
        t0_log("   %s probuzeni (INFO): celkem %d/s | id=jmeno:probuzeni/s/us/s:%s\n", tag, sw, tx); }   /* 3 konverze = 3 argumenty */
}
static void ac7_restore(void) { ac7_b = 0; okn_have = 0; }
extern volatile uint32_t __attribute__((weak)) lvfix_owa[4], lvfix_lfp_c[4], lvfix_lfe_c[2], lvfix_lfp_m[2];   /* window telemetry (lvfix) */
static uint32_t okn_0[5];   /* counters at the end of the previous step: owa 0..2, lfp_c 0, lfe_c 0 */
static void okn_step_log(void)   /* step_finish, part 32 HDMI full: STOP->START window of the step (max/s mean, max), LFP1 mask + lists, LFE1 */
{
    if (!(sc == 2 && t2_run == T2P_HDF) || !&lvfix_owa[0] || !&lvfix_lfp_c[0] || !&lvfix_lfe_c[0] || !&lvfix_lfp_m[0]) return;
    const uint32_t ns = lvfix_owa[1] - okn_0[1];
    if (okn_have && ns)
        t0_log("   OKNO (INFO, krok): okno STOP->START max/s prum %d us, max %d us, prum okna %d us (s %d) | LFP1 maska posl %x OR %x, seznamu hned %d | LFE1 vraceno %d\n",
               (int)((lvfix_owa[0] - okn_0[0]) / ns), (int)lvfix_owa[3], (int)((lvfix_owa[2] - okn_0[2]) / ns), (int)ns,
               (unsigned)lvfix_lfp_m[1], (unsigned)lvfix_lfp_m[0], (int)(lvfix_lfp_c[0] - okn_0[3]), (int)(lvfix_lfe_c[0] - okn_0[4]));   /* 8 konverzi = 8 argumentu */
    okn_0[0] = lvfix_owa[0]; okn_0[1] = lvfix_owa[1]; okn_0[2] = lvfix_owa[2]; okn_0[3] = lvfix_lfp_c[0]; okn_0[4] = lvfix_lfe_c[0];
    lvfix_owa[3] = 0; lvfix_lfp_m[0] = 0; okn_have = 1;
}
static void ac7_snap(uint32_t *c)   /* citace cache crop_rec: zasahy, plne, NESHODA, novy, plna, zmena, dlouhy, flush, vyrazeno (LRU) */
{
    c[0] = crop_ac_lhit; c[1] = crop_ac_lmiss; c[2] = crop_ac_mism;
    c[3] = &crop_ac_mnew ? crop_ac_mnew : 0u; c[4] = &crop_ac_mfull ? crop_ac_mfull : 0u; c[5] = &crop_ac_mchg ? crop_ac_mchg : 0u;
    c[6] = &crop_ac_mlong ? crop_ac_mlong : 0u; c[7] = &crop_ac_fl ? crop_ac_fl : 0u; c[8] = &crop_ac_evict ? crop_ac_evict : 0u;
}
static void ac7_step_log(void)   /* step_finish: citace cache crop_rec za krok (kazdy krok casti 24); NESHODA > 0 = CHYBA (cache vraci jiny vystup) */
{
    if (!rx_on() || !&crop_ac_lhit) return;   /* FX874: kazdy krok casti 24 (AC720 je vychozi produktu) */
    if (!ac7_b) { ac7_b = 1; ac7_snap(ac7_0); return; }   /* 1. krok casti = zaklad */
    uint32_t c[9], d[9]; ac7_snap(c); for (int k = 0; k < 9; k++) { d[k] = c[k] - ac7_0[k]; ac7_0[k] = c[k]; }
    const uint32_t x = d[2];
    t0_log("   AC720 (INFO, krok): crop_aclive %d | zasahu cache %d, plnych vypoctu %d (novy %d plna %d zmena %d dlouhy %d), flush %d, NESHODA %d%s | LRU vyrazeno %d\n",
           &crop_aclive ? crop_aclive : -1, (int)d[0], (int)d[1], (int)d[3], (int)d[4], (int)d[5], (int)d[6], (int)d[7], (int)x, x ? " ⇒ CHYBA" : "", (int)d[8]);   /* 11 konverzi = 11 argumentu */
    if (x && &crop_ac_mmv[0]) t0_log("   AC720 posledni neshoda: ulozeno %x, prepocteno %x (reg << 16 | hodnota)\n", (unsigned)crop_ac_mmv[0], (unsigned)crop_ac_mmv[1]);
    if (x) step_bad |= F_MODE;
}
/* R59-lite (FX872): Canon doba 720p STOP→START predikuje vynechavani nahledu HFR mezi booty (rho 1,0, 6 behu) ⇒ v kazdem okne LV
 * casti 24 prvnich 1,5 s (uvnitr 3 s grace = mimo hodnocenou cast) lvfix_r59_on 2 = jen razitka STOP/START (bez casovani haku); radek „R59L“ za krok. Ne, kdyz diag R59 zapnul nekdo jiny. */
static int r5l_on = 0; static uint32_t r5l_b2 = 0, r5l_b4 = 0, r5l_n = 0, r5l_sum = 0;
static void r5l_start(void)
{
    if (!rx_on() || !&lvfix_r59_on || !&lvfix_r59[0] || (lvfix_r59_on && !r5l_on)) return;
    r5l_on = 1; r5l_b2 = lvfix_r59[2]; r5l_b4 = lvfix_r59[4]; lvfix_r59_on = 2;
}
static void r5l_stop(void)
{
    if (!r5l_on) return;
    r5l_on = 0; lvfix_r59_on = 0; r5l_n += lvfix_r59[2] - r5l_b2; r5l_sum += lvfix_r59[4] - r5l_b4;
}
static void r5l_step_log(void)   /* step_finish */
{
    r5l_stop();
    if (r5l_n && rx_on()) t0_log("   R59L (INFO, okno 1,5 s): Canon 720p STOP->START n %d prum %d us\n", (int)r5l_n, (int)(r5l_sum / r5l_n));   /* 2 konverze = 2 argumenty */
    r5l_n = r5l_sum = 0;
}
static int rs_arm = 0;   /* 1 = za tohoto REC se meri */
static void rs_stop(void)   /* konec mereni za REC: vratit hak preruseni i diag R59 */
{
    if (!rs_arm) return;
    rs_on = 0; rs_arm = 0; lvfix_r59_on = 0; rs_isr_set(0);
}
static void rs_tick(uint32_t ms)   /* ST_REC_RUN: ms od startu REC */
{
    if (t2_run != T2P_HO || ms < REC_GRACE || !&lvfix_r59_on || !&lvfix_r59[0]) return;
    if (rs_arm) return;
    memset(&rs_a, 0, sizeof(rs_a)); rs_al = hz_alloc(); rs_n = rs_we = lvfix_r59[2]; rs_ws = lvfix_r59[1]; rs_wo = rs_pv = 0;
    rs_arm = 1;
    rs_isr_set(1); lvfix_r59_on = 2; rs_skip = RS_SKIP; rs_on = 1;
}
static void rs_log(void)   /* po konci REC */
{
    const rs_arm_t *const r = &rs_a;
    t0_log("   RS1 HEAD3 (713C) %x HEAD4 (7150) %x\n", (unsigned)shamem_read(0xC0F0713Cu), (unsigned)shamem_read(0xC0F07150u));   /* 2 konverze = 2 argumenty */
    if (r->fr) {
        const uint32_t v = r->low * 10000u / r->fr;
        t0_log("   RS1 nahled za REC: snimku %d, bez developu %d (%d.%d promile), tyz obraz LCD %d | 720p STOP->START n %d prum %d max %d us\n",
               (int)r->fr, (int)r->low, (int)(v / 10u), (int)(v % 10u), (int)r->rep, (int)r->ns, r->ns ? (int)(r->sum / r->ns) : -1, (int)r->max);   /* 8 konverzi = 8 argumentu */
        static char b[260]; int m = 0; b[0] = 0;
        for (int i = 0; i < RS_BN; i++) if (r->bf[i] || r->bp[i])
            m += snprintf(b + m, sizeof(b) - (size_t)m, " %s%d: %d / %d / %d |", i < RS_BN - 1 ? "<" : ">=", (int)rs_us[i < RS_BN - 1 ? i : RS_BN - 2], (int)r->bf[i], (int)r->bl[i], (int)r->bp[i]);
        t0_log("   RS1 kose START us (snimku / bez developu tentyz / predchozi START):%s\n", b);
        t0_log("   RS1 HEAD3 -> konec obsluhy ReadOutDone: prum %d max %d us (delsi = STOP cekal na SetParam)\n", (int)(r->hs / r->fr), (int)r->hm);   /* 2 konverze = 2 argumenty */
        const uint32_t nn = r->ns - r->vn;
        t0_log("   RS1 VD displeje (IRQ 68) v okne: snimku %d, START prum %d us, bez developu po nem %d | bez nej: snimku %d, START prum %d us, bez developu %d | vsech preruseni v okne %d / 100 sn.\n",
               (int)r->vn, r->vn ? (int)(r->vs / r->vn) : -1, (int)r->vl, (int)nn, nn ? (int)((r->sum - r->vs) / nn) : -1, (int)(r->low - r->vl), r->ns ? (int)(r->ir * 100u / r->ns) : -1);   /* 7 konverzi = 7 argumentu */
    }
    if (r->fr < RS_MIN) { t0_log("   RS1 BRANA: nehodnoceno (%d snimku < %d)\n", (int)r->fr, (int)RS_MIN); return; }
    const int bad = r->low * 1000u > ST_GATE * r->fr;
    if (bad) step_bad2 |= F2_PL1;
    t0_log("   RS1 BRANA (nahled za REC): %d z %d snimku bez developu, mez %d promile => %s\n", (int)r->low, (int)r->fr, (int)ST_GATE, bad ? "CHYBA" : "OK");   /* 3 %d + 1 %s */
}
static void rx_slw_log(void)   /* step_finish: SLW za krok (rozdily lvfix_slw) */
{
    if (!rx_on() || !&lvfix_slw[0]) return;
    static int d[6]; for (int k = 0; k < 6; k++) { d[k] = (int)(lvfix_slw[k] - rx_w0[k]); rx_w0[k] = lvfix_slw[k]; }
    t0_log("   SLW (INFO, krok): slurpu LV %d REC %d | zive prearm bezici ch4 LV %d REC %d, abort LV %d REC %d\n", d[0], d[1], d[2], d[3], d[4], d[5]);   /* 6 %d */
}
static void rx_reset(void)   /* zacatek behu T2: SLW rozdily od zacatku behu */
{
    es7_r15 = &lvfix_slw[0] ? lvfix_slw[3] : 0u;   /* FX831 ES720 */
    hp1_rec_block = 0;   /* FX833 */
    memset(s7a, 0, sizeof(s7a)); es7_sfrz = 0;   /* FX835 SLW720 (konstanta: jen souhrn s7a[1]) */
    if (&lvfix_s720[0]) for (int k = 0; k < 8; k++) s7_w0[k] = lvfix_s720[k];
    s7_s0 = &lvfix_slw[0] ? lvfix_slw[0] : 0u; s7_r0 = &lvfix_slw[0] ? lvfix_slw[2] : 0u;
    for (int k = 0; k < 6; k++) rx_w0[k] = &lvfix_slw[0] ? lvfix_slw[k] : 0u;
}
static void sd_protect(const char *why)   /* T2f: dal uz nenahravat, odemknout ovladac */
{
    if (!sd_abort) { sd_abort = 1; t0_log("   OCHRANA KARTY: %s ⇒ dalsi kroky s REC vynechany, sd_fix\n", why); }
    if (T->sd_fix) T->sd_fix();
}
static void reasons(int bad, char *o, int n)
{
    static const char *const nm[F_N] = { "nespustilo se", "malo dekodu", "chyby dekodu", "RAW prazdny", "LCD cerne", "zadny vzorek PB2",
                                         "NOUZOVY UKLID", "LV se nevratilo", "vsechny snimky stejne velke (prazdny klip)", "novy klip nevznikl", "REC selhal",
                                         "soubor klipu nejde precist", "rezim LV se neprepnul / zmenil, nebo PL720 lista / rychlost (radek s CHYBA)", "LV vynechava snimky (sw/full/lcd < 20/s)",
                                         "LV opakuje snimky (pyramida)", "LV zamrzle", "LV neni / pauza", "LCD obraz stoji",
                                         "klipu chybi snimky", "ML menu se neotevrelo / nezavrelo", "SD cast klipu (.M00) chybi nebo je prazdna (spanning)",
                                         "chyby komprese za REC (rozbite snimky)", "LCD stal >= 1 s (zivost po 100 ms)", "zasek LCD nevyresen (pojistka lvfix)",
                                         "neuplne (ruzove) snimky v zaznamu", "opakovane / castecne opakovane snimky v zaznamu (8 oken 64 B)", "nahled za REC stal >= 1 s",
                                         "rozliseni zaznamu nesedi s Crop mood (RAWI vs tabulka crop_rec)", "nahled za REC cerny (LCD pred REC svetly)",
                                         "40p: ch4 pozde v > 25 % STOPu (faze ½ / posunute snimky; KONTROLA komprese to nevidi)",
                                         "BMP vrstva: overlay pres obraz / Dim mimo obraz (radek BMP1)", "spatna cerna v MLV (RAWI mimo 2047 +- 50)" };
    int m = 0; o[0] = 0;
    for (int i = 0; i < F_N && m < n - 1; i++) if ((uint32_t)bad & (1u << i)) m += snprintf(o + m, n - m, "%s%s", m ? ", " : "", nm[i]);   /* 1u: F_BLACK = bit 31; m < n - 1: po zkraceni (snprintf vraci plnou delku) uz nic */
}
static void reasons2(int bad, char *o, int n)   /* MZ1 / LZ1: step_bad2 */
{
    static const char *const nm[F2_N] = { "mozaika LCD (magenta + posunute dlazdice, snimek L/M na karte)", "LCD castecne stoji (pas obrazu bez zmeny >= 1 s, radek LZ1)",
                                          "sev za REC: nahled z RAM prepsan jen do zruseni RD ve > 1 % snimku klipu (radek OG5SV kontrola klipu)",
                                          "HDMI 720p HFR: nahled Canonu 16:9 = develop roztazeny x1,67 svisle, spodek zaberu chybi (radek GEO1)",
                                          "plynulost LCD: opakovane snimky (PL1 pod brannou hodnotou, radek PL1 BRANA)", "nahled z RAM preskakuje (tail + lost zachytu nad branou, radek RSK)" };
    int m = 0; o[0] = 0;
    for (int i = 0; i < F2_N && m < n - 1; i++) if (bad & (1 << i)) m += snprintf(o + m, n - m, "%s%s", m ? ", " : "", nm[i]);
}
static void wreasons(int w, char *o, int n)   /* T2v16 */
{
    static const char *const nm[W_N] = { "zasek LCD opraveny bounce (lvfix LAD / LAD-OFF)", "obraz LCD: odchylka metrik (snimky L/M na karte, prahy nekalibrovane)", "nahled za REC vynechal snimky (R5)", "REC sam pri buffer full (CF nestiha)", "magenta obcas bez svu (mozaika se svislym svem?)" };
    int m = 0; o[0] = 0;
    for (int i = 0; i < W_N; i++) if (w & (1 << i)) m += snprintf(o + m, n - m, "%s%s", m ? ", " : "", nm[i]);
}
/* BL2: vyhodnoceni kroku (rl_task, staticke buffery — zasobnik ~2 kB). Osa kroku + okno kazde znacky; souhrn casti po typu znacky (bl2_sum). */
#define BL2_NK 13
static const char bl2_mk[] = "ecomfznSspqrk";   /* typy znacek (poradi souhrnu); posledni k = jina klavesa (i neznama znacka) */
static const char *const bl2_mkn[BL2_NK] = { "rezim SET v menu (Applying)", "rezim cestou T2 (navrat)", "ML menu otevrit", "ML menu Trash", "ML menu zaloha", "lupa", "Canon MENU", "REC start", "REC stop (Saving)", "prehravac start", "prehravac konec", "restart LV", "klavesa" };
static uint32_t bl2_ag[BL2_NK][8];   /* [0] oken [1] cistych [2] R ms celkem [3] R max [4] PROBLIK [5] unik max ms [6] cil max ms [7] oken bez cile V / Z */
static char bl2_bad[240]; static int bl2_badn = 0;   /* necista okna: "krok+znacka" */
static int bl2_vis1(int c) { return c == B2_V || c == B2_R || c == B2_Z; }
static int bl2_cov1(int c) { return c == B2_K || c == B2_A || c == B2_B || c == B2_D || c == B2_X || c == B2_M; }
static void __attribute__((noinline)) bl2_log(uint32_t now)
{
    if (!bl2_on) return;
    static uint8_t S[BL2_N]; static uint32_t T[BL2_N], MT[BL2_MK]; static char MC[BL2_MK]; static char ln[360];
    uint32_t n, mn, ovf; { const int o = cli(); n = bl2_n; mn = bl2_mn; ovf = bl2_ovf; for (uint32_t i = 0; i < n; i++) { S[i] = bl2_s[i]; T[i] = bl2_t[i]; } for (uint32_t i = 0; i < mn; i++) { MT[i] = bl2_mt[i]; MC[i] = bl2_mc[i]; } sei(o); }
    if (!n) { t0_log("   BL2: zadny vzorek\n"); return; }
    const uint32_t t0 = T[0];
    for (uint32_t i0 = 0; i0 < n; i0 += 24u) {   /* osa kroku: stav + ms od 1. vzorku */
        int l = 0; ln[0] = 0;
        for (uint32_t i = i0; i < n && i < i0 + 24u; i++) l += snprintf(ln + l, sizeof(ln) - l, " %s%d", (char[2]){ bl2_ch[S[i] < B2_NS ? S[i] : 0], 0 }, (int)(T[i] - t0));
        t0_log("   BL2 osa%s (stav+ms od 1. vzorku; vsync vzorku %d, cena prum %d max %d us%s):%s\n", i0 ? " (pokr.)" : " kroku", (int)bl2_vs, bl2_usn ? (int)(bl2_us / bl2_usn) : 0, (int)bl2_usmax, ovf ? ", OSA PLNA" : "", ln); }
    for (uint32_t m = 0; m < mn; m++) {   /* okna znacek */
        const uint32_t a = MT[m], b = m + 1u < mn ? MT[m + 1u] : now;
        uint32_t rms = 0, lk = 0, fl = 0, dk = 0, set = 0xFFFFFFFFu; int endc = 0, l = 0; ln[0] = 0;
        for (uint32_t i = 0; i < n; i++) {
            const uint32_t s0 = T[i], s1 = i + 1u < n ? T[i + 1u] : now;
            if (s1 <= a || s0 >= b) continue;
            const uint32_t c0 = s0 > a ? s0 : a, c1 = s1 < b ? s1 : b, d = c1 - c0; const int c = S[i];
            if (c == B2_R) rms += d;
            if (c == B2_KL || c == B2_BL || (c == B2_AL && MC[m] != 'p' && MC[m] != 'q')) lk += d;   /* p / q: obsah klipu (a) neni unik — q zacina dobehem prehravani do overlaye lvplay [M FX1011 8/8 a 102–133 ms] */
            if (c == B2_D && s0 > a) dk++;
            if (bl2_vis1(c) && s0 > a) { for (uint32_t j = i + 1u; j < n && T[j] < b; j++) if (bl2_cov1(S[j])) { fl++; break; } }
            endc = c; set = (c == B2_V || c == B2_Z) ? (s0 > a ? s0 - a : 0u) : 0xFFFFFFFFu;
            if (l < (int)sizeof(ln) - 20) l += snprintf(ln + l, sizeof(ln) - l, " %s%d", (char[2]){ bl2_ch[c < B2_NS ? c : 0], 0 }, (int)d); }
        const int cl = !rms && !lk && !fl;
        const char *pk = strchr(bl2_mk, MC[m]); const int k = pk ? (int)(pk - bl2_mk) : BL2_NK - 1;
        uint32_t *g = bl2_ag[k]; g[0]++; g[1] += cl; g[2] += rms; if (rms > g[3]) g[3] = rms; g[4] += fl; if (lk > g[5]) g[5] = lk;
        if (set != 0xFFFFFFFFu) { if (set > g[6]) g[6] = set; } else g[7]++;
        if (!cl && bl2_badn < (int)sizeof(bl2_bad) - 12) bl2_badn += snprintf(bl2_bad + bl2_badn, sizeof(bl2_bad) - bl2_badn, " %d%s", step_no(), (char[2]){ MC[m], 0 });
        t0_log("   BL2 okno %s %s +%d ms (%d ms): %s | R %d ms, unik %d ms, PROBLIK %d, tma %d, konec %s, cil %d ms |%s\n", (char[2]){ MC[m], 0 }, bl2_mkn[k], (int)(a - t0), (int)(b - a),
               cl ? "CISTE" : "NECISTE", (int)rms, (int)lk, (int)fl, (int)dk, (char[2]){ bl2_ch[endc < B2_NS ? endc : 0], 0 }, set != 0xFFFFFFFFu ? (int)set : -1, ln); }   /* 12 konverzi = 12 argumentu */
}
static void bl2_sum(void)   /* souhrn casti Prechody (t0_final) */
{
    t0_log("=== BL2 SOUHRN PRECHODU (co uzivatel videl; okno = od znacky do dalsi / konce kroku; CISTE = bez R, bez uniku, bez PROBLIKU) ===\n");
    for (int k = 0; k < BL2_NK; k++) { const uint32_t *g = bl2_ag[k]; if (!g[0]) continue;
        t0_log("   %s (%s): oken %d, cistych %d | R celkem %d ms, max %d | PROBLIK %d | unik max %d ms | cil max %d ms, bez cile V / Z %d\n",
               bl2_mkn[k], (char[2]){ bl2_mk[k], 0 }, (int)g[0], (int)g[1], (int)g[2], (int)g[3], (int)g[4], (int)g[5], (int)g[6], (int)g[7]); }   /* 10 konverzi = 10 argumentu */
    t0_log("   necista okna (krok+znacka):%s\n", bl2_badn ? bl2_bad : " zadne");
}
static void step_finish(int end_bad)
{
    if (&lvfix_bl1[0]) {   /* KC1: kryt, ktery skoncil az pojistkou (4 / 9 s cerna) nebo hned po priblizeni lupou; v casti Keys check je pojistka CHYBA */
        static uint32_t c0 = 0, z0 = 0; const uint32_t dc = lvfix_bl1[8] - c0, dz = lvfix_bl1[9] - z0; c0 = lvfix_bl1[8]; z0 = lvfix_bl1[9];
        const int kb = dc && sc == 2 && (t2_run == T2P_KC || t2_run == T2P_K8); if (kb) step_bad |= F_MODE;
        if (dc || dz) t0_log("   KC1 krytu ukoncenych pojistkou %d, priblizenim %d%s\n", (int)dc, (int)dz, kb ? " ⇒ CHYBA" : ""); }   /* 3 = 3 */
    ac7_step_log();   /* AC720: za krok, PRED verdiktem (drive az po nem ⇒ NESHODA krok neshodila) */
    int any = end_bad | step_bad;
    for (int k = 0; k < seg_n; k++) {
        if (pfile_emerg(seg_pfile[k]) > 0) seg_bad[k] |= F_EMERG;
        if ((end_bad & F_END) && k == seg_n - 1) seg_bad[k] |= F_END;   /* nevraceni LV patri poslednimu useku */
        any |= seg_bad[k];
        static char r[200]; reasons(seg_bad[k], r, sizeof(r));
        t0_log("   %s | %s%s\n", seg_line[k], seg_bad[k] ? "CHYBA: " : "OK", r);
        if (hdmi_code >= 5) t0_log("   PG1 (INFO) platno HDMI za prehravani %dx%d, geometrie 1x3 %d\n", (int)((seg_gate[k] & 0xFFFFu) / 2u), (int)((seg_gate[k] >> 16) + 1u), seg_geo[k]);
        snap_write(k);
    }
    {   /* T2v16: zasek LCD hlidany lvfix (LAD po zapnuti patche / LAD-OFF po vypnuti) v tomto kroku; vysledek „vyreseno“ chodi az ~8 s po bounce */
        const uint32_t l = tev_d(tevS, LT_LAD) + tev_d(tevS, LT_OFF), ok = tev_d(tevS, LT_LAD_OK) + tev_d(tevS, LT_OFF_OK), pj = tev_d(tevS, LT_LAD_POJ) + tev_d(tevS, LT_OFF_BAD);
        if (l || ok || pj) t0_log("   zasek LCD (lvfix LAD / LAD-OFF) v kroku: %d, opraveno bounce %d, pojistka / nevyreseno %d\n", (int)l, (int)ok, (int)pj);
        if (pj) step_bad |= F_LCDFIX;
        if (l && !pj) {
            step_warn |= W_STALL;
            if (step_bad & (F_LCDFRZ | F_LCDSTILL)) { step_bad &= ~(F_LCDFRZ | F_LCDSTILL); t0_log("   krok: LCD stal = zasek hlidany lvfix, opraveny bounce ⇒ VAROVANI (ne CHYBA)\n"); }
        }
        any |= step_bad;
    }
    if (step_bad) { static char r[200]; reasons(step_bad, r, sizeof(r)); t0_log("   krok: CHYBA: %s\n", r); }
    const int any2 = step_bad2;   /* MZ1 / LZ1: druhe slovo CHYBY (mozaika, castecne stani) — do verdiktu kroku; ochranu radku HP1 ani karty NESPOUSTI */
    if (any2) { static char r2[160]; reasons2(any2, r2, sizeof(r2)); t0_log("   krok: CHYBA: %s\n", r2); }   /* 1 %s = 1 argument */
    if (any & F_SDPART) sd_protect("SD cast klipu chybi");
    if (step_bad & F_REC) {
        /* RD2 (FX817): raw detect FAIL nastane pred vytvorenim souboru (mlv_lite goto cleanup, SD vlakno od b7b6e3a0 konci bez zapisu)
         * ⇒ ochrana proti chybam zapisu se ho netyka; max 2x za beh a jen pri tabulce uloh <= 101 (CL8: visici uloha po Raw detect error) */
        int ta, tm; tasks_count(&ta, &tm);
        const int rdmax = 2;
        if (rd2_fail_step && rd2_nfail <= rdmax && ta <= 101) t0_log("   OCHRANA KARTY nezapnuta: REC selhal na raw detect (FAIL %d z max %d, soubor nevznikl, uloh %d) ⇒ dalsi REC pokracuji\n", rd2_nfail, rdmax, ta);
        else sd_protect("REC selhal");
    }
    rd2_fail_step = 0;
    if (hp1_arm && hp1_rec_block && !(step_bad & (F_LCDSTILL | F_LCDFRZ)) && step_has(A_LVMEAS) && !step_has(A_RECFULL)) {   /* FX834: LCD v radku zase zive ⇒ REC zase smi */
        hp1_rec_block = 0; t0_log("   OCHRANA RADKU uvolnena: LCD v HP1 B zase zive (krok bez stani)\n");
    }
    else if (hp1_arm && (step_bad & (F_LCDSTILL | F_LCDFRZ)) && !hp1_rec_block) {   /* FX833: ochrana radku (driv sd_protect = REC vynechany az do konce casti, FX831/FX832 bez dat) */
        hp1_rec_block = 1;
        t0_log("   OCHRANA RADKU: HP1 rameno B: LCD stoji (REC v tomto stavu + restart LV = ERR70 MovieRecorder, FX808/FX809) ⇒ REC kroky vynechany do navratu ramene A\n");
    }
    if (any || any2) n_fail++; else n_ok++;
    if (sc == 2 && t2_run == T2P_RP) { const int ri = bv_isoi((int)lens_info.raw_iso); rp_n[ri]++; if (any || any2) rp_f[ri]++; }   /* RP1 */
    if (sc == 2 && lens_info.raw_iso != 123) { iso_bad++; iso_last = (int)lens_info.raw_iso; }   /* ISO1 */
    t40_prev_bad = (any || any2) ? 1 : 0;   /* A_IFOK */
    if (t40_arm >= 0) { t40_n++; if (any || any2) t40_bad++; if (any & (F_LVLAG | F_START)) t40_lag++;
        if (step_pyr10 >= 50u || (any & F_START)) t40_hv++; }   /* tezky zasek: prumer pyramidy >= 5/s nebo prehravac nespustil */
    if (&lvfix_k4[0]) {   /* K4: zasahy strazce ch4 v kroku (radek v casti 40p vzdy, jinde jen pri zasahu / rade >= 40) */
        static uint32_t k0[13], h0[4]; uint32_t dk[13], dh[4];   /* [12] p = prehravac pri RAW off (K4P, FX1097) */
        for (int j = 0; j < 13; j++) { dk[j] = lvfix_k4[j] - k0[j]; k0[j] = lvfix_k4[j]; }
        for (int j = 0; j < 4; j++) { dh[j] = lvfix_k4h[j] - h0[j]; h0[j] = lvfix_k4h[j]; }
        if (t40_arm >= 0) t40_c4 += (int)dk[11];
        if (t40_arm >= 0 || dk[0] || dk[11])
            t0_log("   K4 (strazce ch4): zasahu %d (a %d, b %d, c %d, p prehravac %d), ok %d, fail %d, rad >= 40 %d | rady ch4 mimo FIRE 1-3 %d, 4-7 %d, 8-11 %d\n",
                   (int)dk[0], (int)dk[3], (int)dk[4], (int)dk[10], (int)dk[12], (int)dk[1], (int)dk[2], (int)dk[11], (int)dh[0], (int)dh[1], (int)dh[2]);   /* 11 konverzi = 11 argumentu */
        if (dk[0]) t0_log("   K4 ZASAH: t %d | pre bit0 %d 0x34 %x stav %x ptr-adr %d | post bit0 %d 0x34 %x stav %x | bit0 0 za %d us\n", (int)lvfix_k4[5], (int)(lvfix_k4[6] & 1u),
                          (unsigned)((lvfix_k4[6] >> 8) & 0xFFu), (unsigned)(lvfix_k4[6] >> 16), (int)lvfix_k4[8], (int)(lvfix_k4[7] & 1u), (unsigned)((lvfix_k4[7] >> 8) & 0xFFu), (unsigned)(lvfix_k4[7] >> 16), (int)lvfix_k4[9]); }
    if (&lvfix_bl1[0] && &lvfix_mc1[0]) {   /* BL1 / MC1 (12.12.): nekryte nesložene LV a zavirani ML menu za krok (INFO) */
        static uint32_t b0[2], c0[4], a0 = 0, g0 = 0; const uint32_t d0 = lvfix_bl1[0] - b0[0], d1 = lvfix_bl1[1] - b0[1], da = lvfix_bl1[6] - a0, dg = lvfix_bl1[7] - g0; uint32_t dc[4];
        a0 = lvfix_bl1[6]; g0 = lvfix_bl1[7];
        for (int j = 0; j < 4; j++) { dc[j] = lvfix_mc1[j] - c0[j]; c0[j] = lvfix_mc1[j]; }
        b0[0] = lvfix_bl1[0]; b0[1] = lvfix_bl1[1];
        if (d0 || dc[0] || da)
            t0_log("   BL1 nekryte neslozene LV v kroku: tiku %d (po 100 ms), epizod %d, posl. pricina %d (1 menu 2 LV 3 resume 4 zoom 5 rezim 6 konec ciziho krytu 7 restart nahledu z RAM), max epizoda (od bootu) %d tiku | AUTO kryt %d | MC1 Trash v menu %d: pod cernou %d (z toho cil RAM %d), bez potreby %d, zahozeno %d\n",
                   (int)d0, (int)d1, (int)lvfix_bl1[3], (int)lvfix_bl1[2], (int)da, (int)dc[0], (int)dc[1], (int)dg, (int)dc[2], (int)dc[3]);   /* 10 konverzi = 10 argumentu */
    }
    bl2_log((uint32_t)get_ms_clock());   /* PR1: BL2 osa + okna znacek (jen cast Prechody) */
    rx_slw_log();   /* FX821 RECON: SLW za krok (cast 3x3 720p HFR; od FX1058 i cast 43) */
    vsx_step_log();   /* VSX (FX872): za krok */
    r5l_step_log();   /* R59-lite (FX872): za krok */
    okn_step_log();   /* OKNO (FX1088): cast 32 HDMI full za krok */
    s7_step_log();   /* FX835: SLW720 za krok (bezici ch4 pri LV slurpu, abort / vynechani, zive prearm, stani LCD) */
    {   int pl = 0; for (int j = 0; j < 4; j++) if (SC[sc].st[step_i].act[j].a == A_PLAYNEW) pl = 1;   /* HFR60: brana jen na LV / REC (prehravac 45–60p v real time muze zahazovat) */
        if ((any || any2) && !pl) n_fail_lr++; }
    if (!any && !any2 && (step_warn & W_VERD)) n_warn++;
    static char w[160], wi[160]; wreasons((any || any2) ? 0 : (step_warn & W_VERD), w, sizeof(w)); wreasons(step_warn & ~W_VERD, wi, sizeof(wi));
    t0_log("KROK %d/%d %s ⇒ %s%s%s%s%s\n", step_no(), t0_rounds * SC[sc].n, SC[sc].st[step_i].name, (any || any2) ? "CHYBA" : "OK", w[0] ? " | VAROVANI: " : "", w, wi[0] ? " | INFO: " : "", wi);
    t0_flush();
}

static int m15_t2(int on);   /* FX799: Canon path log z T2 (definice u M15) */
static void m15_t2_log(int start, int done, int dt);
static void hp1_clip_log(const char *w)   /* HP1: w „klip“ = na klip 50 fps, „po restartu“ = konec ramena (FX799); — rameno, paka, stav lvfix (cil / te2 / citace hacku) a MMIO pri INIT OK */
{
    if (!&lvfix_hp1[0]) return;
    const volatile uint32_t *h = lvfix_hp1;
    t0_log("   HP1 %s: rameno %s (paka %d) cil %x te2 %x (idx << 16 | C) | SSLT klic %d stin %d | slot klic %d zapis %d rb %d | listy %d na miste %d ROM kopie %d (dlouhy %d) | EngDrvOut %d | te2 on %d zpet %d miss %d | init OK %d ztracen %d posl 11590 %x | navrat listu %d (plna tab. %d) | FACE2 %d zpet %d odmitnuto %d\n",
           w, hp1_arm ? "B" : "A", &lvfix_hp1_on ? lvfix_hp1_on : -1, &lvfix_hp1_want ? (unsigned)lvfix_hp1_want : 0u, &lvfix_hp1_te2 ? (unsigned)lvfix_hp1_te2 : 0u,
           (int)h[0], (int)h[1], (int)h[2], (int)h[3], (int)h[4], (int)h[5], (int)h[6], (int)h[8], (int)h[7], (int)h[9], (int)h[10], (int)h[11], (int)h[12], (int)h[13], (int)h[14], (unsigned)h[15], (int)h[24], (int)h[25], (int)h[26], (int)h[27], (int)h[28]);
    t0_log("   HP1 %s MMIO pri INIT OK: 1A00C %x 04A10 %x 11590 %x 118B0 %x 04010 %x 08184 %x 37A70 %x 2E03C %x 11410 %x\n",
           w, (unsigned)h[16], (unsigned)h[17], (unsigned)h[18], (unsigned)h[19], (unsigned)h[20], (unsigned)h[21], (unsigned)h[22], (unsigned)h[23], (unsigned)h[29]);
    /* FX812: proc kontrola INIT HP1 ceka (citace ticku lvfix hp1_tick) + MMIO ted */
    t0_log("   HP1 %s INIT ceka: bez LV %d pauza %d ds %d menu %d displej vyp %d prehravac %d 6804 jiny %d (posl %x) | bez slotu %d | sada nesedi %d (posl 11590 %x 08184 %x) | ted 6804 %x 08184 %x 11590 %x 118B0 %x 11314 %x\n",
           w, (int)h[30], (int)h[31], (int)h[32], (int)h[33], (int)h[34], (int)h[35], (int)h[36], (unsigned)h[37], (int)h[38], (int)h[39], (unsigned)h[40], (unsigned)h[41],
           (unsigned)shamem_read(0xC0F06804u), (unsigned)shamem_read(0xC0F08184u), (unsigned)shamem_read(0xC0F11590u), (unsigned)shamem_read(0xC0F118B0u), (unsigned)shamem_read(0xC0F11314u));
    /* FH1 (FX819): F-H citace lvfix kumulativne od zapnuti (rameno A = jen pasivni klic / STOP; B = substituce) */
    t0_log("   HP1 %s FH1: paka %d ucinna %d | V klic %d subst %d bez tab %d 08184 jiny %d stary zdroj %d | STOP podle obsahu %d | konec nasi tab. %x\n",
           w, &lvfix_fh_on ? lvfix_fh_on : 1, fh_ucinna(), FH_I(0), FH_I(1), FH_I(3), FH_I(4), FH_I(5), FH_I(14), fh_endx());   /* 1 %s + 8 %d + 1 %x = 10 argumentu */
    t0_log("   HP1 %s FH1 tabulka: zdroj %x tab %x (zdroj tab %x) predano %x yb %x | stavba %d (odlozeno %d) vysl %d rb chyb %d kontrola chyb %d\n",
           w, FH_X(2), FH_X(8), FH_X(9), FH_X(12), FH_X(13), FH_I(6), FH_I(15), FH_I(7), FH_I(10), FH_I(11));   /* 1 %s + 5 %x + 5 %d = 11 argumentu */
    /* HP4 (FX830): zachycena sada (token idx << 16 | C, 08184 << 16 | 0x100 | idx) + co Canon SAM odvodil ze stinu SSLT pri INIT OK
     * (predikce 45p 38024 4030207 383DC 4040207 38070 3e601e6; 48/50p 3a30207 3a40207 38601e6; 59.94 nativ 2b30207 2b40207 29601e6) */
    t0_log("   HP1 %s sada: token %x zachyceno %x (08184 sady %x) | SSLT stin +1C posl %d | MMIO pri INIT OK 38024 %x 383DC %x 38070 %x | ted 118B0 %x 11308 %x\n",
           w, (unsigned)h[42], (unsigned)h[43], (unsigned)hp1_p84x(), (int)h[47], (unsigned)h[44], (unsigned)h[45], (unsigned)h[46],
           (unsigned)shamem_read(0xC0F118B0u), (unsigned)shamem_read(0xC0F11308u));   /* 10 konverzi = 10 argumentu */
}
static void es7_clip(int cerr, int ok)   /* FX831: klip casti 24 (REC 5 s) — citace ES720 (konstanta; lvfix je nuluje v PREPARING) + zive prearm za REC */
{
    (void)ok;
    const uint32_t r15 = &lvfix_slw[0] ? lvfix_slw[3] : 0u; const int rl = (int)(r15 - es7_r15); es7_r15 = r15;
    if (!&lvfix_es720[0]) return;
    const volatile uint32_t *e = lvfix_es720;
    t0_log("   ES720 klip: konst %d aktivni %d | 720p STOP za REC %d, zbrojeno na STOP %d, slurp ML preskocen %d | pri STOP bezel nas %d / cizi %d (dobehl %d, abort %d, nezabral %d, 0 B %d) max %d us"
           " | bez vsync %d nd0 %d | zbrojeni prum %d max %d us, nad 60 us %d | K4 ve slurpu %d (zastaven %d, rozpocet %d) | zive prearm za REC %d | chyb komprese %d%s\n",
           (int)e[0], (int)e[1], (int)e[2], (int)e[7], (int)e[11], (int)e[4], (int)e[5], (int)e[12], (int)e[13], (int)e[14], (int)e[15], (int)e[19],
           (int)e[3], (int)e[6], e[7] ? (int)(e[9] / e[7]) : 0, (int)e[8], (int)e[10], (int)e[16], (int)e[17], (int)e[18], rl, cerr, cerr >= 50 ? " ⇒ MRTVY KLIP" : "");   /* 22 konverzi = 22 argumentu */
}
static void s7_step_log(void)   /* FX835: za krok — SLW720 citace, LV podil zivych prearmu ML, max stani LCD; do souhrnu (s7a[1] = konstanta) jen LV kroky v HP1 B bez REC */
{
    const int frz = es7_sfrz; es7_sfrz = 0;
    if (!rx_on() || !&lvfix_s720[0] || !&lvfix_slw[0]) return;
    int d[8]; for (int k = 0; k < 8; k++) { d[k] = (int)(lvfix_s720[k] - s7_w0[k]); s7_w0[k] = lvfix_s720[k]; }
    const uint32_t s0 = lvfix_slw[0], r0 = lvfix_slw[2]; const int sl = (int)(s0 - s7_s0), rl = (int)(r0 - s7_r0); s7_s0 = s0; s7_r0 = r0;
    const int w = d[2] + d[3] + d[4] + d[5];
    t0_log("   SLW720 (INFO, krok, konstanta): ch4 bezi pri LV slurpu %d | abort stojiciho %d (nezabral %d), tece ⇒ slurp vynechan %d, dobehl do 20 us %d | v haku max %d us (od zapnuti), prum %d us"
           " | LV slurpu ML %d, zive prearm %d | LCD stal max %d ms\n", d[1], d[2], d[4], d[3], d[5], (int)lvfix_s720[6], w > 0 ? d[7] / w : 0, sl, rl, frz);   /* 10 konverzi = 10 argumentu */
    if (!hp1_arm || step_has(A_RECFULL) || !step_has(A_LVMEAS)) return;
    s7_arm_t *a = &s7a[1];
    a->n++; if (frz >= (int)LCDF_MS) a->stall++; if (frz > a->frzmax) a->frzmax = frz; a->sl += sl; a->rl += rl; a->seen += d[1]; a->ab += d[2]; a->skip += d[3]; if (st1_frz) a->on1++;
}
static void s7_part_log(void)   /* FX835: konec / preruseni casti — SLW720 (konstanta) souhrn LV kroku HP1 B + verdikt regrese */
{
    const s7_arm_t *a = &s7a[1]; if (!a->n) return;
    t0_log("   SLW720 konstanta: LV kroku HP1 B %d | LCD stal >= 1 s v %d (max %d ms), nastup ST1 (alloc = 1/sn.) v %d | LV slurpu ML %d, zive prearm %d (%d promile) | ch4 bezi %d, abort %d, vynechano %d ⇒ %s\n",
           a->n, a->stall, a->frzmax, a->on1, a->sl, a->rl, a->sl > 0 ? a->rl * 1000 / a->sl : 0, a->seen, a->ab, a->skip,
           a->rl * 50 >= a->sl && a->sl > 0 ? "CHYBA SADY: zive prezbrojeni ch4 v LV (predikce 0)" : a->stall ? "INFO: stani i bez ziveho prezbrojeni" : "OK (0 zivych prezbrojeni, 0 stani)");   /* 11 %d + 1 %s = 12 argumentu */
}
static void hfr_tab_log(void)   /* T2F HFR: souhrn casti 3x3 720p HFR (i pri preruseni) — 1 radek na radek nahledu + 1 na bunku */
{
    if (sc != 2 || t2_run != T2P_V720) return;
    static const int bo[5] = { 0, 4, 3, 2, 1 };   /* poradi sloupcu 14 / 12 / 10 / 9 / 8 b */
    t0_log("=== HFR TAB (cast 3x3 720p HFR, lvtest %s, Canon %s %d fps, vystup %s): radek x bity - zaznam, fps MLV, ocekavane fps crop_rec, komprese, KONTROLA, nahled za REC stal ===\n",
           LVTEST_BUILD, canon_vm(), video_mode_fps, hdmi_code >= 5 ? "HDMI" : "LCD");
    for (int r = 0; r < 4; r++) {
        const int16_t *q = hfr_rect[r];
        t0_log("   HFR TAB %s: obdelnik nahledu %s x %d y %d w %d h %d (BMP; pozorovani pro usera, ne CHYBA)\n", hfr_nm[r], q[0] == 1 ? "lvfix" : q[0] == 2 ? "cropmarks" : "nezname", q[1], q[2], q[3], q[4]);
        for (int j = 0; j < 5; j++) { const hfr_cell_t *c = &hfr_tab[r][bo[j]];
            if (!c->done) { t0_log("   HFR TAB %s %s: NEBEZELO\n", hfr_nm[r], bd_nm[bo[j]]); continue; }
            t0_log("   HFR TAB %s %s: %dx%d @ %d.%03d fps (ocekavano %d.%03d), komprese %d, KONTROLA %s, nahled za REC stal %d ms\n", hfr_nm[r], bd_nm[bo[j]], c->w, c->h,
                   (int)(c->fps / 1000), (int)(c->fps % 1000), (int)(c->efps > 0 ? c->efps / 1000 : 0), (int)(c->efps > 0 ? c->efps % 1000 : 0), c->cerr, c->ok ? "OK" : "CHYBA", (int)c->frz); } }
    /* HP1: rameno B (radky „HFR TAB <radek> <b> B:“ — checker cte jen rameno A); UK863: souhrn HFR7C ABAB odlozen (B jen s HP1) */
    for (int r = 0; r < 4; r++) for (int j = 0; j < 5; j++) {
        const hfr_cell_t *b = &hfr_tabB[r][bo[j]];
        if (!b->done) continue;
        t0_log("   HFR TAB %s %s B: %dx%d @ %d.%03d fps, komprese %d, KONTROLA %s, nahled za REC stal %d ms\n", hfr_nm[r], bd_nm[bo[j]], b->w, b->h,
               (int)(b->fps / 1000), (int)(b->fps % 1000), b->cerr, b->ok ? "OK" : "CHYBA", (int)b->frz); }
    for (int k = 0; k < 5; k++) { const pl_ag_t *g = &pl_ag[k]; if (!g->win) continue;   /* PL1: plynulost LCD po fps (vsechna okna LV casti) */
        t0_log("   PL1 souhrn %s: oken %d, snimku %d, novy obraz %d promile (nejhorsi okno %d), tyz obraz znovu 1x %d 2x %d 3+x %d, nejdelsi bez noveho %d ms (krok %d)\n",
               k < 4 ? hfr_nm[k] : "nativ / jiny", (int)g->win, (int)g->fr, g->fr ? (int)(g->nw * 1000u / g->fr) : -1, (int)g->pmin, (int)g->r1, (int)g->r2, (int)g->r3, (int)(g->gmax / 1000u), (int)g->gstep); }   /* 1 %s + 9 %d */
    if (hp1_ever) t0_log("   HP1 (vsechny radky HFR): rameno A (nahled Canon) klipu s chybami komprese %d z %d | rameno B (HP1) %d z %d | init OK %d ztracen %d\n",
                         hp1_e[0], hp1_n[0], hp1_e[1], hp1_n[1], &lvfix_hp1[0] ? (int)lvfix_hp1[13] : -1, &lvfix_hp1[0] ? (int)lvfix_hp1[14] : -1);
    if (hp1_ever) hp1_clip_log("konec casti");
    s7_part_log();   /* FX835: SLW720 ABAB + verdikt (i pri preruseni) */
    /* FX800: citace + posl 11590 + MMIO i pri preruseni (FX799 X5 HYBRID: bez nich) */
}
/* MC1 (FX1089): zive alokace ML z tabulky memcheck jadra (memcheck_entries[256]: ptr, soubor, failed | radek << 16, uloha; hlavicka bloku: alokator | flags << 16,
 * delka; alokator 0 malloc, 1 AllocateMemory, 2 shoot, 3 SRM) — kdo drzi AllocateMemory mezi castmi ([M] FX1088 den 2: 2125 kB po startu → 1164 kB pred B5;
 * v kodu modulu trvala alokace takove velikosti neni). Adresy z magiclantern.elf jadra FX944_V10 (= autoexec karty); jine jadro (jina adresa __mem_malloc) ⇒ vynechano. Jen cteni RAM. */
extern void *__mem_malloc(size_t size, unsigned int flags, const char *file, unsigned int line);
extern int (*menu_open_locked)(void) __attribute__((weak));   /* promenna .bss jadra: hlida i posun dat (RC3B posunul tabulku o 0x100, text ne => falesne „vadnych 6“) */
static void mc_dump(const char *tag)
{
    if ((uint32_t)&__mem_malloc != 0x6D734u || (uint32_t)&menu_open_locked != 0xE8008u) { t0_log("   MC1 %s: jine jadro (__mem_malloc %x) - vynechano\n", tag, (unsigned)(uint32_t)&__mem_malloc); return; }
    const volatile uint32_t *e = (const volatile uint32_t *)0xE6DECu;
    uint32_t gf[24], gl[24], gn[24], gb[24], tn[4] = { 0 }, tb[4] = { 0 }; int ng = 0, live = 0, bad = 0;
    for (int i = 0; i < 256; i++) {
        const uint32_t p = e[4 * i], f = e[4 * i + 1], ln = e[4 * i + 2] >> 16;
        if (!p || p == 0xFFFFFFFFu) continue;
        live++;
        if ((p & ~0x40000000u) >= 0x20000000u || (p & 3u)) { bad++; continue; }
        const uint32_t h = *(const volatile uint32_t *)p, len = *(const volatile uint32_t *)(p + 4u), al = h & 0xFFFFu;
        if (al > 3u || len > 0x4000000u || e[4 * i] != p) { bad++; continue; }
        tn[al]++; tb[al] += len;
        if (al > 1u) continue;   /* skupiny jen malloc + AllocateMemory */
        int k = 0; while (k < ng && (gf[k] != f || gl[k] != (ln | al << 16))) k++;
        if (k == ng) { if (ng == 24) continue; gf[k] = f; gl[k] = ln | al << 16; gn[k] = gb[k] = 0; ng++; }
        gn[k]++; gb[k] += len; }
    t0_log("   MC1 %s: zivych %d (vadnych %d) | malloc %d / %d B, AllocateMemory %d / %d B, shoot %d / %d B, SRM %d / %d B | volno AM %d max %d\n",
           tag, live, bad, (int)tn[0], (int)tb[0], (int)tn[1], (int)tb[1], (int)tn[2], (int)tb[2], (int)tn[3], (int)tb[3], GetFreeMemForAllocateMemory(), am_max());   /* 13 konverzi = 13 argumentu */
    for (int r = 0; r < 12; r++) {   /* nejvetsi skupiny malloc + AllocateMemory */
        int b = 0; for (int k = 1; k < ng; k++) if (gb[k] > gb[b]) b = k;
        if (!ng || !gb[b]) break;
        const uint32_t f = gf[b];
        t0_log("   MC1 %s %s:%d %s n %d %d B\n", tag, f && (f & ~0x40000000u) < 0x20000000u ? (const char *)f : "?", (int)(gl[b] & 0xFFFFu), (gl[b] >> 16) ? "AM" : "ml", (int)gn[b], (int)gb[b]);   /* 6 konverzi = 6 argumentu */
        gb[b] = 0; }
}
static void t0_free(void) { for (int k = 0; k < 3; k++) if (snap[k]) { free(snap[k]); snap[k] = 0; } if (bm_snap) { free(bm_snap); bm_snap = 0; } if (bv_r) { free(bv_r); bv_r = 0; bv_tm = 0; } }   /* BARVA1: + zaznamy */   /* T2F S2: + snimek BMP */
/* RSK (22.12.2026): A_RSK c 0 = zacatek okna, 1..4 = vysledek okna (1 2.20, 2 2:1, 3 UHD, 4 2.46), 0x200 = souhrn + VERDIKT. Zdroj = citace a histogramy A3 lvfix
 * (kumulativni, jen cteni); tail + lost nad CR_GATE100 / 100 za min v okne >= CR_MINFR snimku => CHYBA (F2_RAMSK). */
#define CR_GATE100 30u   /* 0,30 za min */
#define CR_MINFR 600u
static uint32_t cr_s0[3], cr_h0[32], cr_ag[5][5];   /* cr_ag: snimky, tail, lost, okna, okna nad branou */
static const char *const cr_mn[5] = { "?", "2.20", "2:1", "UHD", "2.46" };
static uint32_t cr_rate100(uint32_t ev, uint32_t fr) { return fr ? (ev * 143856u + fr / 2u) / fr : 0u; }   /* udalosti za min x 100 pri 23.976 (ev < 29 000) */
static void cr_snap(uint32_t *s, uint32_t *h) { static uint32_t q[48]; uint32_t c[20]; lvfix_a3_stat(c); for (int k = 0; k < 3; k++) s[k] = c[k]; lvfix_a3_hist(q); for (int k = 0; k < 32; k++) h[k] = q[k]; }
static int cr_mean(const uint32_t *h1, const uint32_t *h0) { uint32_t n = 0, s = 0; for (uint32_t k = 0; k < 16u; k++) { const uint32_t d = h1[k] - h0[k]; n += d; s += d * k; } return n ? (int)(2037u + 75u * s / n) : -1; }   /* stred binu 75 us */
static int cr_alt(void)   /* |prumer sudych - lichych| casu START haku v poslednich 64 snimcich, us */
{
    static uint16_t q[512]; const uint32_t n = lvfix_a3_ring(q); uint32_t s[2] = { 0, 0 }, c[2] = { 0, 0 };
    if (n < 64u) return -1;
    for (uint32_t k = 0; k < 64u; k++) if (q[8u * k + 2u] != 0xFFFFu) { s[k & 1u] += q[8u * k + 2u]; c[k & 1u]++; }
    if (c[0] < 16u || c[1] < 16u) return -1;
    const int d = (int)(s[0] / c[0]) - (int)(s[1] / c[1]); return d < 0 ? -d : d;
}
/* AO1 (22.12.2026): Canon APO zakaz / povoleni POCITA (FF208BC4 PROHIBIT [em+0x178]++, FF208C34 PERMIT jen pri 0 posle MPU 1) ⇒ drive zakaz v kazdem
 * kroku + 1 povoleni = po T2 APO nikdy. Ted 1 zamek na test; povoleni az po vsech zapisech logu (FX345: vypnuti uprostred zapisu = ztraceny crop_rec.cfg).
 * „Power off when done“ ON: v ST_DONE / ST_OFF az >= 3 s po poslednim zapisu, bez REC a bez udalosti vypinace, 1 radek AUTOOFF + povoleni APO; vypne
 * Canon Auto power off (casovac MPU, stejna vypinaci sekvence jako vypinac). Pak lvtest nic. Bez CONFIG: po zapnuti vzdy OFF. */
static int ao_on = 0, apo_hold = 0, apo_pend = 0; static uint32_t apo_t = 0;
static int apo_cnt(void) { const uint32_t em = MEM(0x24240u); return (em > 0x1000u && em < 0x20000000u && !(em & 3u)) ? (int)MEM(em + 0x178u) : -1; }   /* hypoteza: refcount APO Canonu (jen ke cteni do logu) */
volatile int __attribute__((used)) lvtest_on = 0;   /* 1 = test bezi (lvdbg: hlaska o ulozenem LVR nesmi pres mereny obraz) */
static void apo_take(void) { apo_pend = 0; lvtest_on = 1; if (!apo_hold) { powersave_prohibit(); apo_hold = 1; } }   /* novy test zrusi cekajici vypnuti */
static void apo_give(void) { lvtest_on = 0; if (apo_hold) { apo_hold = 0; powersave_permit(); } }
static void apo_end(uint32_t now) { if (ao_on && apo_hold) { apo_pend = 1; apo_t = now | 1u; } else apo_give(); }   /* az po poslednim zapisu logu */
static void part_restore(void);
static void t0_abort(const char *why, uint32_t now)
{
    if (st == ST_OFF || st == ST_DONE) return;
    if (T) T->quit();
    rs_stop();
    if (RECORDING) schedule_movie_end();
    if (chk_f) { FIO_CloseFile(chk_f); chk_f = 0; }
    tlog_fin = 1;   /* T2v21: duvod preruseni smi do rezervy TLOG_FIN */
    if (ch_i >= 0) t0_log("   All prerusen ve fazi %d/%d %s, dalsi faze nebezely\n", ch_i + 1, CH_N, ch_nm[ch_i]);
    ch_i = -1;
    t0_log("PRERUSENO: %s (stav %d, kolo %d, krok %d, akce %d)\n", why, st, round_i + 1, step_i + 1, act_i + 1);
    ztr_sum(); hold_sum();
    hfr_tab_log();   /* T2F HFR: tabulka i pri preruseni */
    if (sc == 2 && T2P_IS_ZBS(t2_run)) zbs_verdict();   /* ZBS: souhrn i pri preruseni */
    snprintf(t0_stat, sizeof(t0_stat), "aborted: %s", why);
    snprintf(osd_msg, sizeof(osd_msg), "%s STOP: %s - power off", SC[sc].tag, why);
    osd_col = COLOR_RED; osd_end = now | 1u;   /* T2v11 OSD */
    if (T->sd_fix) T->sd_fix();
    if (CT) CT->restore();   /* T2v16: volby zaznamu usera zpet i bez navratu rezimu */
    vms_restore();   /* RC5Y */
    bits_restore();   /* T2v17 */
    hf_restore(); part_restore();
    rp_restore(); cfg_free();   /* RP1 */
    sd_log("po preruseni"); t0_free(); mc_dump("preruseni"); t0_flush();
    apo_end(now);   /* AO1: APO az po zapisech (ON: povoleni az v ST_OFF po 3 s) */
    NotifyBox(20000, "Autotest %s ABORTED: %s\nSAFE TO POWER OFF", SC[sc].tag, why); beep_times(3);
    t0_free(); go(ST_OFF, now);
}
static void part_restore(void)   /* paky testu na vychozi stav (konec, preruseni, dalsi faze All); ISO / Smaller files vraci hf_restore, bity bits_restore */
{
    mh_restore(); df_restore(); zbs_restore(); ac7_restore(); r5l_stop(); rs_stop(); hp1_restore(); hdog_restore(); pl7_restore(); hfrc_restore();   /* MH1; ZBS: zb_gate 1 / lvg_stress 0 (vychozi produktu); HP1 paka 0; HDF: HDOG paka 0; PL720 paka 0; LCW1 hlidac 1 / provokace 0 */
    diso_restore(); hd_restore();   /* T2F S4 / S5 */
    tk2_restore();   /* FX643 */
}
static void next_step(uint32_t now)
{
    if (t2_zpi < t2_zpn) { step_i = ++t2_zpi < t2_zpn ? t2_zpre[t2_zpi] : t2_rs; go(ST_STEP, now); return; }   /* ZBR1: ZBS rozsah — pripravne kroky, pak t2_rs (jen 1. kolo) */
    step_i++;
    if (sc == 2 && t2_rng && step_i > t2_re && step_i < SC[sc].n - 1) step_i = SC[sc].n - 1;   /* RNG1: po konci rozsahu jen navrat (posledni krok seznamu = T2_BACK) */
    if (step_i >= SC[sc].n) { step_i = t2_rng && sc == 2 ? t2_rs : 0; round_i++; }
    if (round_i >= t0_rounds) { go(ST_FIN, now); return; }   /* T2v16: verdikt az po vysledku posledniho zaseku lvfix (t0_final) */
    go(ST_STEP, now);
}
static int32_t lad_pending(void)   /* T2v16: zaseky lvfix od startu testu bez vysledku (vyreseno / pojistka) */
{
    const int32_t a = (int32_t)(tev_d(tevT, LT_LAD) - tev_d(tevT, LT_LAD_OK) - tev_d(tevT, LT_LAD_POJ)), b = (int32_t)(tev_d(tevT, LT_OFF) - tev_d(tevT, LT_OFF_OK) - tev_d(tevT, LT_OFF_BAD) - tev_d(tevT, LT_OFF_ON));   /* LT_OFF_ON: patch zase ON pred vysledkem = epizoda uzavrena */
    return (a > 0 ? a : 0) + (b > 0 ? b : 0);
}
static void t0_final(uint32_t now)
{
    const int pend = lad_pending();
    tlog_fin = 1;   /* T2v21: verdikt smi do rezervy TLOG_FIN */
    if (sc == 2 && t2_run == T2P_HZ2) t0_log("=== HZ2 VERDIKT: prepnuti hodnoceno %d, ZAMRZU %d, prepnuti vynechano (cekalo na REC) %d, kroku zkraceno po hz2_max %d: %d | OK prepnuti s neodpovidajicim CC: %d ===\n", hz2_n, hz2_frz, hz2_skip, (int)hz2_max, hz2_cut, hz2_ccmis);
    if (t40_arm >= 0) t0_log("=== 40p %s: kroku %d, CHYBA %d, LV opakuje / prehravac nespustil %d, TEZKY %d, rad ch4 >= 40 %d | K4 zasahu %d (c %d) ok %d fail %d ===\n",
        t40_lbl, t40_n, t40_bad, t40_lag, t40_hv, t40_c4, &lvfix_k4[0] ? (int)lvfix_k4[0] : -1, &lvfix_k4[0] ? (int)lvfix_k4[10] : -1,
        &lvfix_k4[0] ? (int)lvfix_k4[1] : -1, &lvfix_k4[0] ? (int)lvfix_k4[2] : -1);   /* 40p stres */
    hfr_tab_log();   /* T2F HFR */
    if (sc == 2 && t2_run == T2P_PR) { bl2_on = 0; bl2_sum(); }   /* PR1 */
    if (sc == 2 && T2P_IS_ZBS(t2_run)) zbs_verdict();   /* ZBS */
    const int bvr = sc != 2 ? 0 : bv_verdict(), ccr = sc == 2 && t2_run == T2P_CC ? cc_verdict(n_fail, rec_tot) : -1;   /* CC1 */
    const int bvf = sc != 2 ? 0 : ccr >= 0 ? (ccr ? 1 : 0) : bvr + pv_bad;   /* BARVA1: CHYBA behu (ne krok) — do VYSLEDKU, STABLE VERDIKTU i OSD */
    const int sgap = sc == 2 && (snap_mf || !snap[1] || !snap[2] || !bv_r);
    if (sgap) t0_log("   MEZERA pokryti: snimek LCD neporizen %d x (L %s, M %s), BARVA1 buffer %s ⇒ obraz LCD / MZ1 snimky nehodnoceny%s\n",
                     (int)snap_mf, snap[1] ? "ano" : "NE", snap[2] ? "ano" : "NE", bv_r ? "ano" : "NE", t2_run ? "" : " ⇒ brana NEUPLNY");   /* 5 konverzi = 5 argumentu */
    if (sc == 2 && t2_run == T2P_RP) rp_sum();
    t0_log("=== %s VYSLEDEK: OK %d, CHYBA %d, VYNECHANO %d (z %d kroku), s varovanim %d ⇒ %s%s ===\n", SC[sc].tag, n_ok, n_fail, n_skip, t0_rounds * SC[sc].n, n_warn,
           (n_fail || bvf) ? (sc == 2 && !t2_run ? "NESTABILNI" : "CHYBY") : "VSE OK", sc == 2 && t2_run ? " (cast T2, ne STABLE brana)" : "");   /* XT1: t2_run (= t2_part mimo All; v 1. fazi All = T2P_EXT) */
    const char *v = "-", *vo = "";
    if (sc == 2) {   /* T2v16: STABLE VERDIKT — jeden radek pro usera / PC branu, pod nim cisla, ze kterych vznikl */
        const uint32_t l = tev_d(tevT, LT_LAD) + tev_d(tevT, LT_OFF), ok = tev_d(tevT, LT_LAD_OK) + tev_d(tevT, LT_OFF_OK), pj = tev_d(tevT, LT_LAD_POJ) + tev_d(tevT, LT_OFF_BAD);
        const int lit = ag_dark * 3u <= ag_win;   /* zivost LCD hodnocena aspon ve 2/3 oken (pred fotakem svetle video) */
        if (CT) CT->restore();
        const int mr = menu_get_value_from_script("RAW video", "Resolution"), ma = menu_get_value_from_script("RAW video", "Aspect ratio"), mok = mr == mlv_r0 && ma == mlv_a0;
        const int full = !t2_run && n_skip == n_skip_api + n_skip_blk && ag_long[0] && strstr(ag_long, "PLNY") && lit && !sgap && !iso_bad;   /* BARVA1: bez snimku LCD NEUPLNA; ISO1: krok mimo ISO 8000 NEUPLNA */   /* XT1: VYNECHANO pro chybejici API produkce (kroky pred XT1 neexistovaly) neuplnost nedela */
        v = n_fail || bvf || pj || pend || !mok ? "NEVHODNY" : !full ? "NEUPLNY" : n_warn ? "VHODNY S VYHRADOU" : "VHODNY";
        vo = n_fail || bvf || pj || pend || !mok ? "STABLE FAIL" : !full ? "INCOMPLETE" : n_warn ? "OK WITH NOTES" : "STABLE OK";
        if (t2_rng) { v = n_fail || bvf || pj || pend || !mok ? "ROZSAH NEVHODNY" : n_warn ? "ROZSAH OK S VYHRADOU" : "ROZSAH OK"; vo = n_fail || bvf || pj || pend || !mok ? "RANGE FAIL" : n_warn ? "RANGE OK WITH NOTES" : "RANGE OK";   /* RNG1: cast brany — STABLE = vsechny rozsahy dohromady */
            t0_log("   RNG1: kroky %d-%d z %d (+ navrat) — brana STABLE = vsechny kroky 1-%d v behach tehoz buildu (T2SUM / T2RNG)\n", t2_rs + 1, t2_re + 1, SC[sc].n, SC[sc].n); }
        t0_log("=== STABLE VERDIKT (T2v16, lvtest %s): %s ===\n", LVTEST_BUILD, v);
        t0_log("   kroky: OK %d (z toho s varovanim %d), CHYBA %d, VYNECHANO %d z %d | cast %s\n", n_ok, n_warn, n_fail, n_skip, t0_rounds * SC[sc].n, T2P[t2_run].name);
        t0_log("   podminka brany ISO 8000 (raw 123): kroku mimo %d (posledni raw %d)%s\n", iso_bad, iso_last, iso_bad && !t2_run ? " ⇒ NEUPLNY" : "");   /* ISO1: 3 konverze = 3 argumenty */
        if (n_skip_api) t0_log("   z VYNECHANO pro chybejici API produkce (crop_rec; verdikt neovlivni): %d\n", n_skip_api);   /* XT1 */
        if (n_skip_blk) t0_log("   z VYNECHANO v blocich s nesplnenou podminkou (Dual ISO bez dual_iso.mo / HDMI bez HDMI; verdikt neovlivni, MEZERA v pokryti): %d\n", n_skip_blk);   /* T2F S4/S5 */
        if (!t2_run && ch_i > 0) t0_log("   XT1: pred branou bezela cast navic k vydani (T2P12.TXT): OK %d, CHYBA %d, VYNECHANO %d\n", ch_r[0].ok, ch_r[0].fail, ch_r[0].skip);
        t0_log("   LCD: stal max %d ms mimo REC (krok %d), za REC max %d ms (krok %d) | oken LV %d, z toho tmava scena (zivost nehodnocena) %d%s | zasek lvfix LAD / LAD-OFF %d, opraveno bounce %d, pojistka / nevyreseno %d, bez vysledku %d\n",
               (int)ag_frz, (int)ag_frzs, (int)ag_rfrz, (int)ag_rfrzs, (int)ag_win, (int)ag_dark, lit ? "" : " ⇒ NEUPLNY: pustit pred fotak svetle video", (int)l, (int)ok, (int)pj, pend);
        t0_log("   zaznam: klipu %d, neuplnych (ruzovych) snimku %d (1x1, lvfix), opakovanych %d, klipu s chybejicimi snimky %d, s chybami komprese %d | dlouhy klip: %s\n",
               (int)ag_clips, (int)ag_part, (int)ag_dup, (int)ag_miss, (int)ag_cerr, ag_long[0] ? ag_long : "NEBYL");
        if (&mlvl_fn[0]) t0_log("   jmena klipu (NM1): pismennych %d, odmitnuto %d, max prob pri startu REC %d\n", (int)(mlvl_fn[0] - nm1_az0), (int)(mlvl_fn[1] - nm1_rf0), (int)nm1_maxp);
        else t0_log("   jmena klipu (NM1): mlv_lite bez mlvl_fn (stary modul)\n");
        t0_log("   obraz LCD: odchylek metrik %d (jen INFO — prahy z tohoto behu), snimku na karte %d (ML/LOGS/T2R*L/M.YUV), neporizeno pro malloc %d | nahled za REC vynechal snimku %d (R5) | klipu s buffer full %d, z nich s rezem LV (neuplny 1 + vynechal 1) %d (C1: 0) | tma za REC zrusena RAW (scena se menila, T2E1) %d\n", (int)ag_img, (int)ag_nsnap, (int)snap_mf, (int)ag_pskip, (int)ag_bf, (int)ag_pcut, (int)ag_rdscn);
        t0_log("   mozaika / plynulost (MZ1 / HR1 / LZ1): oken s mozaikou %d (posl. krok %d), s magentou bez svu (INFO) %d | 720p: LV pod prahem bez haku %d, LCD opakuje snimky %d, LCD castecne stoji %d (max %d ms, krok %d)\n",
               (int)ag_mz, (int)ag_mzs, (int)ag_mg, (int)ag_hr, (int)ag_lag, (int)ag_lp, (int)ag_lpm, (int)ag_lps);   /* 8 konverzi = 8 argumentu */
        t0_log("   BMP1 (S2 detektor BMP vrstvy): oken %d, hodnoceno %d, CHYBA overlay pres obraz %d, CHYBA Dim mimo obraz %d | max uvnitr po rozjezdu %d promile (krok %d) | snimku BMP %d\n",
               (int)ag_bmw, (int)ag_bmev, (int)ag_bmin, (int)ag_bmdim, (int)ag_bmpm, (int)ag_bmpms, (int)ag_bmsn);   /* T2F S2 */
        t0_log("   X5 HYBRID (S3): nenalezen, prechodnych epizod (< %d ms, uprostred bounce) %d | bounce od zapnuti: lvfix LVG %d, LAD %d, LAD-OFF %d, crop_rec ZB %d\n",
               (int)X5H_MS, (int)x5h_tr, (int)x5h_v[0], (int)x5h_v[1], (int)x5h_v[2], (int)x5h_v[3]);   /* T2F S3 */
        t0_log("   volby zaznamu usera (mlv_lite Resolution / Aspect ratio): pred %d / %d, po %d / %d ⇒ %s\n", mlv_r0, mlv_a0, mr, ma, mok ? "vraceno" : "NEVRACENO (chyba testu)");
        t0_log("   OSD stav na displeji: vykresleno %d x, preskoceno vypinac %d / bez LV %d / menu %d / displej vyp %d / za REC %d, BMP vypnuta %d x (kresli se pres bmp_printf y %d; GD %s)\n", (int)osd_n, (int)osd_sk[0], (int)osd_sk[1], (int)osd_sk[2], (int)osd_sk[3], (int)osd_sk[4], (int)osd_bmpoff, OSD_Y, get_global_draw() ? "ON" : "OFF");
        t0_log("   RC5 focus box: pulka spouste spolknuta v nasem overlayi %d x\n", &lvfix_hs_blk ? (int)lvfix_hs_blk : -1);
        t0_log("   mimo T2 (PC tools/stable_check.py): 5x start bez padu + typ sezeni (BOOTFIX), ERR70 po vypnuti jen okem\n");
    }
    ztr_sum(); hold_sum();
    int so = n_ok, sf = n_fail + bvf, sk = n_skip;
    const int pr = sc != 2 ? 0 : !strcmp(vo, "STABLE FAIL") ? 0 : n_skip != n_skip_api + n_skip_blk || (!t2_run && !strcmp(vo, "INCOMPLETE")) ? 1 : n_warn ? 2 : 3;
    if (sc == 2 && t2_run && !t2_rng) { static const char *const pv[] = { "PART FAIL", "PART INCOMPLETE", "PART OK WITH NOTES", "PART OK" }; vo = pv[pr]; }
    if (sc == 2 && ch_i >= 0) {
        ch_r[ch_i].ok = n_ok; ch_r[ch_i].fail = n_fail + bvf; ch_r[ch_i].skip = n_skip; ch_r[ch_i].v = pr;
        if (ch_i + 1 == CH_N) {   /* posledni faze: vysledek celeho behu */
            static const char *const av[] = { "CHYBY", "NEUPLNY", "VHODNY S VYHRADOU", "VHODNY" }, *const ao[] = { "STABLE FAIL", "INCOMPLETE", "OK WITH NOTES", "STABLE OK" };
            int m = 3; so = sf = sk = 0;
            for (int i = 0; i < CH_N; i++) { so += ch_r[i].ok; sf += ch_r[i].fail; sk += ch_r[i].skip; if (ch_r[i].v < m) m = ch_r[i].v;
                t0_log("   ALL faze %d/%d %s: OK %d, CHYBA %d, VYNECHANO %d => %s\n", i + 1, CH_N, ch_nm[i], ch_r[i].ok, ch_r[i].fail, ch_r[i].skip, av[ch_r[i].v]); }   /* 7 = 7 */
            t0_log("=== ALL VERDIKT (lvtest %s): %s === OK %d, CHYBA %d, VYNECHANO %d\n", LVTEST_BUILD, av[m], so, sf, sk);   /* 5 = 5 */
            vo = ao[m]; ch_i = -1; }
    }
    if (sc == 2 && ch_i >= 0) {   /* dalsi faze tymz behem, vlastni log i verdikt; ISO 8000 a Smaller files z brany plati dal, ostatni paky zpet jako po samostatne casti */
        t0_log("   All: dale faze %d/%d %s bez zasahu usera\n", ch_i + 2, CH_N, ch_nm[ch_i + 1]);
        if (ch_i) part_restore();
        t0_flush();
        sd_abort_keep = sd_abort;   /* ochrana karty plati dal */
        part_set(ch_list[++ch_i]); t2_prev = -1;
        t0_free(); t0_log_reset(); t0_rmparts(); rec_no = 0; rec_tot = 0; round_i = 0; step_i = 0; act_i = 0;   /* snimky LCD znovu v ST_SCAN; bity / Preview usera vraci az konec brany; MX2: stare dily T2SUM_n pryc */
        snprintf(t0_stat, sizeof(t0_stat), "All: part %d of %d starting...", ch_i + 1, CH_N);
        go(ST_ARM, now); return;
    }
    snprintf(t0_stat, sizeof(t0_stat), "%s done: %d OK, %d FAIL, %d skipped%s%s", SC[sc].tag, so, sf, sk, sc == 2 ? " - " : "", sc == 2 ? vo : "");
    if (sc == 2 && t2_run == T2P_RP) snprintf(osd_msg, sizeof(osd_msg), "RP DONE: ISO<=8000 %d FAIL, 12800 %d FAIL (control) - power off, card to PC",
                                                   rp_f[0] + rp_f[1] + rp_f[3] + bv_fiso[0] + bv_fiso[1] + bv_fiso[3], rp_f[2] + bv_fiso[2]);   /* RP1 */
    else if (ccr >= 0) snprintf(osd_msg, sizeof(osd_msg), "GREY COLOUR %s: OK %d, green %d, red %d, other %d - power off, card to PC",
                                ccr ? "UNSURE" : "DONE", gc_c[0], gc_c[1], gc_c[2], gc_c[3]);   /* CC2 */
    else if (sc == 2) snprintf(osd_msg, sizeof(osd_msg), "T2 DONE: %s (%d OK, %d FAIL) - power off, card to PC", vo, so, sf);
    else snprintf(osd_msg, sizeof(osd_msg), "%s DONE: %d OK, %d FAIL, %d skipped - power off, card to PC", SC[sc].tag, n_ok, n_fail, n_skip);
    osd_col = (sf || (sc == 2 && strstr(vo, "FAIL"))) ? COLOR_RED : (sc == 2 && strcmp(vo, "STABLE OK") && strcmp(vo, "PART OK")) ? COLOR_YELLOW : COLOR_GREEN1;
    if (sc == 2 && t2_run == T2P_RP) osd_col = (rp_f[0] + rp_f[1] + rp_f[3] + bv_fiso[0] + bv_fiso[1] + bv_fiso[3]) ? COLOR_RED : COLOR_GREEN1;   /* RP1: CHYBY pri ISO 12800 se cekaji */
    if (ccr >= 0) osd_col = ccr ? COLOR_YELLOW : COLOR_GREEN1;   /* CC2 */
    osd_end = now | 1u;   /* T2v11 OSD */
    if (T->sd_fix) T->sd_fix();   /* T2f: odemknout ovladac SD, pak teprve „muzes vypnout“ */
    if (CT) CT->restore();   /* T2v16: navrat rezimu je uz vratil; pojistka */
    vms_restore();   /* RC5Y */
    bits_restore();   /* T2v17 */
    hf_restore(); part_restore();
    rp_restore(); cfg_free();   /* RP1 */
    sd_log("konec testu"); t0_free(); mc_dump("konec"); t0_flush();   /* MC1: po uvolneni bufferu testu */
    apo_end(now);   /* AO1: APO az po zapisech (ON: povoleni az v ST_DONE po 3 s) */
    NotifyBox(30000, "Autotest %s done: %d OK, %d FAIL, %d skipped%s%s\nSAFE TO POWER OFF (wait for the card LED)", SC[sc].tag, so, sf, sk, sc == 2 ? "\n" : "", sc == 2 ? vo : ""); beep_times(3);
    t0_free(); go(ST_DONE, now);
}
/* dalsi akce kroku (po predchozi), nebo konec kroku */
static int st_has(const tstep_t *p, int a) { for (int k = 0; k < 4 && p->act[k].a != A_END; k++) if (p->act[k].a == a) return 1; return 0; }   /* RNG1 */
/* CMPEND1 (02.12.): A_PSM (predikce u PSM). pm_r: 0 k0, 1 pending pred, 2 / 3 pending po zmene k1 / k2, 4 edit po SET, 5 pending po navratu, 6 edit po 2. SET,
 * 7 pauzy LV, 8 pending 2 s po zavreni, 9 preset po zavreni = k0. Faze 1 / 2 / 3 / verdikt v 800 / 1400 / 2000 / 4400 ms (menu se zavre v 2500, ST_MENU konci v 4500). */
static int pm_ph = 0, pm_c, pm_r[10];
static const int8_t pm_e[2][10] = { { -1, 0, 1, 1, 0, 0, 0, 0, 0, 1 }, { -1, 0, 1, 1, 1, 0, 0, 0, 0, 1 } };   /* ocekavano Canon 1080p / 720p */
static void pm_tick(uint32_t now)
{
    const struct crop_tapi *c = CT; int *r = pm_r, bad = 0;   /* CT = ct_get() */
    const int h = video_mode_resolution == 1;
    if (!lv || LV_PAUSED) r[7]++;
    if (now - st_t < (pm_ph > 3 ? 4400u : 200u + 600u * (uint32_t)pm_ph) || (pm_ph < 4 && !gui_menu_shown())) return;
    if (pm_ph == 1) {
        select_menu_by_name("Movie", "Crop mood");
        r[0] = c->ps(-2); r[1] = c->pending(); c->ps(pm_c & 0xFF); r[2] = c->pending(); c->ps(pm_c >> 8); r[3] = c->pending();
        if (h) c->ps(r[0]);   /* RC6B: SET v 720p volbu hned pouzije => pickbox zkouset na bezicim rezimu */
    } else if (pm_ph < 4) { r[pm_ph * 2] = get_menu_edit_mode(); if (pm_ph == 2) { c->ps(r[0]); r[5] = c->pending(); } }
    else {
        r[8] = c->pending(); r[9] = c->ps(-2) == r[0];
        for (int i = 1; i < 10; i++) {   /* FX872: pending po zmene k1 / k2 = volba != bezici preset k0 (crop_rec cm_change_pending); FX871 k76/k77 k2 = k0 = 38 ⇒ 0 spravne, ne CHYBA 8 */
            const int e = i == 2 ? (pm_c & 0xFF) != r[0] : i == 3 ? (pm_c >> 8) != r[0] : pm_e[h][i];
            if (r[i] != e) bad |= 1 << i; }
        t0_log("   PSM %d: %d %d %d %d %d %d %d %d %d ⇒ %s %x\n", r[0], r[1], r[2], r[3], r[4], r[5], r[6], r[7], r[8], r[9], bad ? "CHYBA" : "OK", bad);   /* 12 konverzi = 12 argumentu */
        if (bad) step_bad |= F_MODE;
        pm_ph = 0; return;
    }
    if (h && pm_ph < 3) { module_send_keypress(MODULE_KEY_PRESS_SET); module_send_keypress(MODULE_KEY_UNPRESS_SET); }   /* 720p (RS7): SET otevre pickbox, 2. SET ho zavre */
    pm_ph++;
}
/* FX871: udaje noveho klipu tak, jak je user uvidi v galerii (tapi v12 clip_text: binning | stitek | rozliseni | radek data / delka / fps / bity).
 * H = ocekavana vyska 3x3 HFR (1080 45 fps 16:9, 1050 48 fps 1.83, 960 50 fps 2:1, 804 59.94 fps 2.39 [M ZAZNAM FX864-FX869]), 720 = nativ Canon 720p (3x5, 720p),
 * 0 = jen zapsat. Ocekavany stitek = jmeno Crop mood + bity klipu (REC radku 14 b). */
static void pl7_text(int H)
{
    char t[160]; struct lvplay_tclip c; const int n = T->clips();
    if (n < 1 || !T->clip(0, &c) || !T->clip_text(0, t, sizeof(t))) { t0_log("   PL720 udaje klipu: nelze precist (klipu %d)\n", n); if (H) { pl7_txt_bad = 1; step_bad |= F_MODE; } return; }
    char *fl[4] = { t, "", "", "" }; for (int i = 0, k = 1; t[i] && k < 4; i++) if (t[i] == '|') { t[i] = 0; fl[k++] = t + i + 1; }
    char eb[8] = "", el[24] = "", er[16] = "", ef[16] = "";
    if (H == 720) { const int f60 = video_mode_fps == 60; snprintf(eb, sizeof(eb), "3x5"); snprintf(el, sizeof(el), "720p "); snprintf(er, sizeof(er), "1920x");
                    snprintf(ef, sizeof(ef), " %s fps", f60 ? "59.94" : "50"); pl7_fps1k = f60 ? 59940u : 50000u; }
    else if (H == 1080 || H == 1050 || H == 960 || H == 804) {
        const char *ar = H == 1080 ? "16:9" : H == 1050 ? "1.83" : H == 960 ? "2:1" : "2.39", *fs = H == 1080 ? "45" : H == 1050 ? "48" : H == 960 ? "50" : "59.94";
        pl7_fps1k = H == 1080 ? 45000u : H == 1050 ? 48000u : H == 960 ? 50000u : 59940u;
        snprintf(eb, sizeof(eb), "3x3"); snprintf(el, sizeof(el), "%dp %s 14b", H, ar); snprintf(er, sizeof(er), "1920x%d", H); snprintf(ef, sizeof(ef), " %s fps", fs); }
    const int chk = eb[0] != 0, ok_b = !strcmp(fl[0], eb), ok_l = H == 720 ? !strncmp(fl[1], el, strlen(el)) : !strcmp(fl[1], el),
              ok_r = H == 720 ? !strncmp(fl[2], er, strlen(er)) : !strcmp(fl[2], er), ok_f = strstr(fl[3], ef) != 0;
    t0_log("   PL720 udaje klipu %s (galerie): %s | %s | %s | %s", c.name, fl[0], fl[1], fl[2], fl[3]);   /* 5 konverzi = 5 argumentu */
    if (!chk) { t0_log(" (bez kontroly)\n"); return; }
    t0_log(" | ocekavano %s | %s%s | %s%s |%s ⇒ %s\n", eb, el, H == 720 ? "..." : "", er, H == 720 ? "..." : "", ef, ok_b && ok_l && ok_r && ok_f ? "OK" : "CHYBA");   /* 7 konverzi = 7 argumentu */
    if (!(ok_b && ok_l && ok_r && ok_f)) { pl7_txt_bad = 1; step_bad |= F_MODE; }
}
/* PL720: v useku prehravani (ze ST_RUN; seg_t = rozjezd proudu) jen lista prehravace po 1 s. Rychlost ne tady: tik lvtest bezi v rl_task (0x1F) a za prehravani hladovi
 * 0,35–4,5 s se zastaralym now [M FX871 R3] ⇒ slow(1) prichazel 0,75–2,35 s pozde a okna mela spatny cas (nativ „23,0 / 0,0“ pri skutecnych 60 / 24 sn/s). */
static void pl7_seg(uint32_t now, const struct lvplay_tstat *st)
{
    (void)st;
    if (!pl7_bar_ok && now - seg_t >= 1000u && T->clip_text(-1, pl7_bar, sizeof(pl7_bar))) pl7_bar_ok = 1;
}
/* FX872 PL720 rychlost: v uloze sezeni prehravace pri kazdem zobrazenem snimku (LVPLAY_TP_SHOWN, lvtest_ext.c), rizeno INDEXEM
 * snimku klipu: realny cas 0,75–2,25 s klipu, pak slow(1) (= klavesa Creative photo), okno zpomaleni od +300 ms do min(2 s, 92 % klipu REC 5 s), slow(0), po 600 ms konec
 * konec. Zamrz pri prepnuti = nejdelsi mezera zobrazenych snimku do konce faze po prepnuti (zap / vyp). Jen porovnani + 2x tapi slow (neblokuje). */
/* PB2D (07.12.2026, v casti 24 FX922 obraz pri prehravani HFR STOJI, 0 FAIL): PB2 LCD Y cte get_yuv422_vram, ktery v HFR (HP1 B) neni zobrazovany
 * buffer (LCD Y konstantni ve vsech HFR prehranich fx838–fx922, i kdyz 04.12. videl obraz vetsinou jet) ⇒ vedle PB2 (lvtest_ext.c pb2_step, kazdych 500 ms
 * v tapu prehravace) otisk ZOBRAZOVANEHO bufferu disp_addr() ze stejnych 192 bodu jako LZ1. Zmena otisku mezi vzorky = LCD zije (sum senzoru / klip);
 * stejny otisk = obraz stal >= interval. INFO (kalibrace), jen cteni. */
static uint32_t pb2d_n = 0, pb2d_iv = 0, pb2d_chg = 0, pb2d_max = 0, pb2d_maxt = 0, pb2d_off = 0, pb2d_ach = 0, pb2d_h = 0, pb2d_tch = 0, pb2d_a = 0, pb2d_have = 0;
static void pls_arm(uint32_t fps1k) { pls_f1k = fps1k; pls_nend = fps1k ? 5u * fps1k / 1000u * 92u / 100u : 0u; pls_ph = fps1k ? 0 : -1; pls_sr = -2; pls_gap[0] = pls_gap[1] = 0; pls_tl = 0; pls_dn = 0; pls_tgap = 0; }
static void pls_shown(const struct lvplay_tframe *f)
{
    if (pls_ph < 0 || !T) return;
    const uint32_t t = (uint32_t)get_ms_clock(), k = f->k, ks = pls_f1k / 1000u;   /* snimku za 1 s klipu */
    {   const uint32_t b = lt_tick_ms && (int32_t)(lt_tick_ms - f->t_start) > 0 ? lt_tick_ms : f->t_start, g = t - b; if (g > pls_tgap) pls_tgap = g; }   /* RLY1: mezera tiku lvtest za proudu */
    if (pls_ph > 4) return;
    if (pls_tl && (pls_ph == 2 || pls_ph == 4) && t - pls_tl > pls_gap[pls_ph / 2 - 1]) pls_gap[pls_ph / 2 - 1] = t - pls_tl;   /* zamrz po prepnuti (pred zmenou faze) */
    pls_tl = t;
    if (pls_ph == 0 && k >= ks * 3u / 4u) { pls_k[0] = k; pls_t[0] = t; pls_ph = 1; }
    else if (pls_ph == 1 && k >= ks * 9u / 4u) { pls_k[1] = k; pls_t[1] = t; pls_sr = T->slow(1); pls_ph = 2; }
    else if (pls_ph == 2 && t - pls_t[1] >= 300u) { pls_k[2] = k; pls_t[2] = t; pls_dn = 0; pls_ph = 3; }
    else if (pls_ph == 3) { pls_dn++; if (t - pls_t[2] >= 2000u || k >= pls_nend) { pls_k[3] = k; pls_t[3] = t; (void)T->slow(0); pls_ph = 4; } }
    else if (pls_ph == 4 && t - pls_t[3] >= 600u) pls_ph = 5;
}
/* P7C (RC5T, 31.12.2026; user: „blikajici sekla cast“ pod klipem v 720p po prepnuti z vyssiho klipu): kazdy zobrazeny snimek PL720 = kazdy 7. radek okna RD nad a pod
 * klipem (posun po snimcich) uprostred sirky (sloupec 1040 = bajt 1820 = 130 x 14), 7 pulslov cerne 2047 v 14 b RAW. Stred: okno displeje zmerene ze snimku LCD
 * proti radkum klipu [M 31.12.] podle H (IN-A). LCD: 1. a posledni svetly radek snimku useku nesmi lezet mimo ocekavany pas klipu (tmava scena smi byt uzsi). */
static uint32_t p7c_n = 0, p7c_rows = 0, p7c_bad = 0; static int p7c_br = 0, p7c_bv = 0, p7c_r0 = 0, p7c_W = 0, p7c_H = 0, p7c_win = 0;
static void p7c_arm(void) { p7c_n = p7c_rows = p7c_bad = 0; p7c_br = p7c_bv = p7c_r0 = p7c_W = p7c_H = p7c_win = 0; }
static void p7c_shown(const struct lvplay_tframe *f)   /* uloha sezeni: ~40 radku x 7 cteni */
{
    static const uint16_t bk[7] = { 0x1FFC, 0x7FF1, 0xFFC7, 0xFF1F, 0xFC7F, 0xF1FF, 0xC7FF };
    if (!pl7_used || !f->show_rows || !f->pitch) return;
    const uint32_t show = (uint32_t)f->show & 0x1FFFFFFFu;
    const int r0 = (int)((((uint32_t)f->img & 0x1FFFFFFFu) + 1024u * f->pitch - show) / f->pitch) - 1024;
    p7c_r0 = r0; p7c_W = (int)f->W; p7c_H = (int)f->H; p7c_win = (int)f->show_rows;
    for (int y = (int)(p7c_n++ % 7u); y < p7c_win; y += 7) {
        if (y >= r0 && y < r0 + p7c_H) continue;
        const volatile uint16_t *q = (const volatile uint16_t *)((show + (uint32_t)y * f->pitch + 1820u) | 0x40000000u);
        p7c_rows++;
        for (int k = 0; k < 7; k++) if (q[k] != bk[k]) { if (!p7c_bad++) { p7c_br = y; p7c_bv = q[k]; } break; } }
}
static int p7c_eval(void)   /* A_PL7 2; 1 = CHYBA */
{
    static const int16_t m[3][5] = { { 663, 43, 642, 38, 404 }, { 903, 54, 856, 78, 324 }, { 999, 50, 963, 58, 364 } };   /* H, 1. radek a pocet radku okna, 1. radek a vyska pasu na LCD */
    const int16_t *w = 0; for (int k = 0; k < 3; k++) if (m[k][0] == p7c_win - 62) w = m[k];
    if (!p7c_n || !w) { t0_log("   P7C: bez snimku / nezname okno (snimku %d, okno %d) ⇒ CHYBA\n", (int)p7c_n, p7c_win); return 1; }
    const int up = p7c_r0 - w[1], dn = w[1] + w[2] - p7c_r0 - p7c_H, d = up - dn, ok_s = d >= -8 && d <= 8, ok_b = !p7c_bad;
    int a = -1, b = -1, ea = 0, eb = 0, ok_l = 1;
    if (hdmi_code < 5 && seg_n > 0 && snap_have[seg_n - 1]) {
        const uint32_t *p = (const uint32_t *)snap[seg_n - 1];
        for (int y = 0; y < (int)SNAP_H; y++) for (uint32_t x = 0; x < SNAP_W / 2u; x += 2u) { const uint32_t v = p[(uint32_t)y * (SNAP_W / 2u) + x];
            if (((v >> 8) & 0xFFu) >= 40u || (v >> 24) >= 40u) { if (a < 0) a = 2 * y; b = 2 * y; break; } }
        ea = w[3] + (up > 0 ? up * w[4] / w[2] : 0); eb = w[3] + w[4] - (dn > 0 ? dn * w[4] / w[2] : 0);
        ok_l = a < 0 || (a >= ea - 5 && b <= eb + 5); }
    t0_log("   P7C: klip %dx%d od radku %d, okno %d + %d ⇒ nad %d pod %d | radku mimo klip %d (snimku %d), spatnych %d (radek %d hodnota %x) | LCD svetle radky %d..%d, pas klipu %d..%d ⇒ %s%s%s%s\n",
           p7c_W, p7c_H, p7c_r0, (int)w[1], (int)w[2], up, dn, (int)p7c_rows, (int)p7c_n, (int)p7c_bad, p7c_br, (unsigned)p7c_bv, a, b, ea, eb,
           ok_b && ok_s && ok_l ? "OK" : "CHYBA", ok_b ? "" : " RADKY", ok_s ? "" : " STRED", ok_l ? "" : " LCD");   /* 20 konverzi = 20 argumentu */
    return !(ok_b && ok_s && ok_l);
}
/* A_GAL (RC5T, RC6A): galerie stejnymi funkcemi jako klavesy usera: lupa, velke i male dlazdice, 1x3 klip prehrat a zpet do galerie, nejnovejsi klip prehrat, zpet do galerie, konec.
 * Z Canon 720p prehravac galerii i 1x3 klip presune do 1080p (nove sezeni, proud chvili nebezi). Snimky displeje G1 / G2 se zapisi az po sezeni. */
static int gl_ph = 0, gl_pg = 0, gl_clip = 0; static uint32_t gl_t = 0, gl_fr = 0; static struct lvplay_tgal gl;
/* GHD (31.12., user: galerie z HFR na HDMI spravne roztazena?): platno HDMI a jeho x (te2 (1,0) +0xDC). Galerie i klip 16:9 / HFR = 1920 px od x 0; RC6J [M] mela
 * 1. galerie z HFR 1620 px na x 0 (popisky na x 150) a HFR klip z galerie 1620 px. 1 = CHYBA */
static int gl_hd(const char *w, int must)
{
    if (hdmi_code < 5) return 0;
    const uint32_t g = (uint32_t)shamem_read(0xC0F04010u); const int W = (int)((g & 0xFFFFu) / 2u), H = (int)(g >> 16) + 1, x = (int)MEM((0x01E4C52Cu + 0x488u + 0xDCu) | 0x40000000u);
    const int bad = must && (W != 1920 || x);
    t0_log("   GHD %s: platno HDMI %dx%d od x %d, %d sloupcu ⇒ %s\n", w, W, H, x, gl.cols, bad ? "NENI NA CELOU SIRKU (CHYBA)" : W == 1920 && !x ? "cela sirka" : "INFO");   /* 6 = 6 */
    return bad;
}
static int gl_rep(const char *w, uint32_t dt)   /* rozlozeni stranky; 1 = CHYBA */
{
    const int sy = gl.win_h < 480 ? gl.y0 - (480 - gl.y1) : 0, ok = gl.n > 0 && gl.gray * 2 <= gl.n && gl.y0 >= gl.win_y && gl.y1 <= gl.win_y + gl.win_h && sy >= -2 && sy <= 2;   /* pas 720p: i svisle na stredu */
    t0_log("   GALERIE %s: %d sloupcu, %d na strance, klipu %d, bez nahledu %d | dlazdice %dx%d, radky %d..%d v pasu %d..%d | kresleni %d ms, hotovo za %d ms, vytvoreno nahledu %d ⇒ %s\n",
           w, gl.cols, gl.per, gl.n, gl.gray, gl.w, gl.h, gl.y0, gl.y1, gl.win_y, gl.win_y + gl.win_h, (int)gl.ms, (int)dt, (int)gl.gen, ok ? "OK" : "CHYBA");   /* 15 konverzi = 15 argumentu */
    return gl_hd("galerie", 1) | !ok;
}
static int gl_tick(uint32_t now, const struct lvplay_tstat *s)   /* 1 = hotovo (sezeni ukoncit) */
{
    const uint32_t dt = now - gl_t; const int p0 = gl_ph;
    if ((!s->streaming && dt > 30000u) || dt > 90000u) { step_bad |= F_MODE; t0_log("   GALERIE: faze %d %s po %d ms (rezim %d, kresleno %d, hlaska \"%s\") ⇒ CHYBA\n", gl_ph, s->streaming ? "nedobehla" : "proud nebezi", (int)dt, gl.mode, gl.busy, gl.msg); return 1; }   /* 6 konverzi = 6 argumentu */
    T->gal(LVPLAY_TG_STAT, 0, &gl);
    if (!s->streaming) return 0;
    const int rdy = gl.mode == 1 && gl.ready && !gl.busy && dt >= 700u;
    switch (gl_ph) {
        case 0: case 5: case 8: if (T->gal(LVPLAY_TG_OPEN, 0, 0)) gl_ph++; break;
        case 1: case 2: if (!rdy) break;   /* velke, male dlazdice */
            if (gl_rep(gl_ph == 1 ? "1" : "2 (Q)", dt)) step_bad |= F_MODE;
            snap_take(gl_ph); T->gal(LVPLAY_TG_GRID, 0, 0); gl_ph++; break;
        case 3: if (!rdy) break;   /* 1x3 klip na teto nebo dalsi strance */
            if (gl.nofit >= 0) { gl_clip = gl.nofit; gl_fr = 0; T->gal(LVPLAY_TG_SEL, gl_clip, 0); T->gal(LVPLAY_TG_PLAY, 0, 0); gl_ph = 4; }
            else if (gl.n == gl.per && gl_pg++ < 12 && T->gal(LVPLAY_TG_SEL, gl.sel / gl.per * gl.per + gl.per, 0)) gl_t = now;
            else { t0_log("   GALERIE: 1x3 klip na %d strankach neni ⇒ prehrani z galerie jen nejnovejsi (INFO)\n", gl_pg + 1); gl_ph = 6; }
            break;
        case 6: if (!rdy) break;
            gl_clip = 0; gl_fr = 0; if (T->gal(LVPLAY_TG_SEL, 0, 0) && T->gal(LVPLAY_TG_PLAY, 0, 0)) gl_ph = 7; break;
        case 4: case 7: if (gl.mode != 0 || s->switching || s->cur_clip != gl_clip || dt < 1000u) break;   /* vybrany klip hraje */
            if (!gl_fr) { gl_fr = s->cur_fr + 1u; break; }
            if (dt < 3500u || s->cur_fr + 1u == gl_fr) break;
            t0_log("   GALERIE → prehravani klipu %d: snimek %d za %d ms, Canon %s ⇒ OK\n", gl_clip, (int)s->cur_fr, (int)dt, canon_vm());   /* 4 = 4 */
            if (gl_hd(gl_ph == 7 ? "nejnovejsi klip z galerie" : "1x3 klip z galerie", gl_ph == 7)) step_bad |= F_MODE;
            gl_ph++; break;
        case 9: if (!rdy) break;
            t0_log("   GALERIE znovu z prehravani: hotovo za %d ms (kresleni %d ms), stranek prohledano %d ⇒ OK\n", (int)dt, (int)gl.ms, gl_pg); if (gl_hd("galerie znovu", 1)) step_bad |= F_MODE; return 1;
    }
    if (gl_ph != p0) gl_t = now;
    return 0;
}
/* FX871: vyhodnoceni po sezeni (A_PL7 2); vraci 1 = CHYBA. Predikce: lista „1920xH 3x3 <fps>p ...“ (nativ „ 3x5 “); realny cas = fps klipu ± 20 %;
 * zpomaleni aktivni a 23,976 ± 20 % sn/s. Galerii v 720p zkousi krok A_GAL (ST_GAL). */
static int pl7_eval2(void)
{
    int bad = 0; char ex[40] = "";   /* lista: „1920xH 3x3 59.94p ...“ (pl_info_bar: fps %d.%02dp), nativ 720p „ 3x5 “ */
    const uint32_t f100 = pl7_fps1k / 10u;
    if (pl7_hx == 720) snprintf(ex, sizeof(ex), " 3x5 %d.%02dp", (int)(f100 / 100u), (int)(f100 % 100u));
    else if (pl7_hx) snprintf(ex, sizeof(ex), "1920x%d 3x3 %d.%02dp", pl7_hx, (int)(f100 / 100u), (int)(f100 % 100u));
    const int ok_bar = pl7_bar_ok && (!ex[0] || (pl7_hx == 720 ? strstr(pl7_bar, ex) != 0 : !strncmp(pl7_bar, ex, strlen(ex))));
    t0_log("   PL720 lista prehravace: %s | ocekavano %s ⇒ %s\n", pl7_bar_ok ? pl7_bar : "(neprectena)", ex[0] ? ex : "- (bez kontroly)", ok_bar ? "OK" : "CHYBA");   /* 3 konverze = 3 argumenty */
    if (!ok_bar && ex[0]) bad = 1;
    const uint32_t d0 = pls_ph >= 2 ? pls_t[1] - pls_t[0] : 0u, d1 = pls_ph >= 4 ? pls_t[3] - pls_t[2] : 0u;
    const int rt10 = d0 ? (int)((pls_k[1] - pls_k[0]) * 10000u / d0) : -1, sl10 = d1 ? (int)((pls_k[3] - pls_k[2]) * 10000u / d1) : -1;   /* snimku klipu za s x10 */
    const int fe10 = (int)(pl7_fps1k / 100u), ok_rt = fe10 > 0 && rt10 >= 0 && (rt10 - fe10 < 0 ? fe10 - rt10 : rt10 - fe10) * 5 <= fe10,
              ok_sl = pls_sr == 1 && sl10 >= 0 && (sl10 - 240 < 0 ? 240 - sl10 : sl10 - 240) * 5 <= 240, ok_gap = pls_gap[0] <= 250u && pls_gap[1] <= 250u,
              hod = pl7_fps1k && pls_ph >= 4 && d1 >= 1000u && pls_dn >= 8u;   /* FX872: < 8 snimku v okne zpomaleni (59.94 3x3 0,4 dek/s) ⇒ NEHODNOCENO, ne CHYBA */
    t0_log("   PL720 rychlost (uloha prehravace): realny cas %d.%d sn/s (klip %d.%d) | zpomaleni %s %d.%d sn/s (cil 24.0, okno %d ms, %d sn.) | zamrz pri prepnuti zap %d vyp %d ms | faze %d ⇒ %s\n",
           rt10 / 10, rt10 < 0 ? 0 : rt10 % 10, fe10 / 10, fe10 % 10,
           pls_sr == 1 ? "ZAP" : pls_sr == -1 ? "N/A (klip / Speed)" : pls_sr == -2 ? "nezkouseno" : "NEZABRALO", sl10 / 10, sl10 < 0 ? 0 : sl10 % 10, (int)d1, (int)pls_dn,
           (int)pls_gap[0], (int)pls_gap[1], pls_ph,
           !pl7_fps1k ? "INFO (bez kontroly)" : !hod ? "NEHODNOCENO (INFO)" : ok_rt && ok_sl && ok_gap ? "OK" : "CHYBA");   /* 13 konverzi = 13 argumentu */
    if (hod && !(ok_rt && ok_sl && ok_gap)) bad = 1;
    t0_log("   PL720 LCD za prehravani (PB2D, zobrazovany buffer disp_addr jako LZ1, INFO): vzorku %d po 500 ms, zmen obrazu %d z %d intervalu, nejdelsi bez zmeny %d ms (od +%d ms), zmen adresy bufferu %d, displej vyp %d ⇒ %s\n",
           (int)pb2d_n, (int)pb2d_chg, (int)pb2d_iv, (int)pb2d_max, (int)pb2d_maxt, (int)pb2d_ach, (int)pb2d_off,
           !pb2d_iv ? "BEZ DAT" : pb2d_max >= 1000u ? "OBRAZ STAL (INFO)" : "OBRAZ ZIVY");   /* 8 konverzi = 8 argumentu */
    if (&lvplay_slow3[0]) t0_log("   PL720 SLOW3 (INFO, od zapnuti): prepnuti na zpomaleni %d, z nacteneho snimku %d, z cteneho (SLOW4) %d, posledni skok o %d sn.\n", (int)lvplay_slow3[0], (int)lvplay_slow3[1], (int)lvplay_slow3[3], (int)lvplay_slow3[2]);   /* 4 konverze = 4 argumenty */
    return bad;
}
static void act_next(uint32_t now)
{
    act_i++;
    const act_t *a = cur_act();
    if (!a || a->a == A_END) { step_finish(0); next_step(now); return; }
    go_idle(now);
}
/* XT1: krok, ktery produkce (crop_rec) pro T2 neumi ⇒ VYNECHANO s duvodem, navazujici kroky bloku (do dalsiho A_MODE) taky; v rozbehnutem kroku s chybou = CHYBA */
static void api_skip(const char *why, int started, uint32_t now)
{
    blk_skip = 1;
    if (started && step_bad) { t0_log("   dalsi akce kroku vynechany (chybi API produkce: %s)\n", why); step_finish(0); next_step(now); return; }
    n_skip++; n_skip_api++;
    t0_log("KROK %d/%d %s ⇒ VYNECHANO (chybi API produkce: %s)\n", step_no(), t0_rounds * SC[sc].n, SC[sc].st[step_i].name, why);
    if (started) t0_flush();
    next_step(now);
}
/* XT1: radek pred REC do samovolneho zastaveni (koordinator 12.11.: 1. klip po zapnuti psal CF 61 MiB/s proti 74–75 u klipu 2–4 [M FX605] — hypotezy
 * FAT / hledani volnych clusteru po mountu vs stav karty ⇒ volno + cluster obou karet, kolikaty klip od zapnuti, zapisy logu na kartu logu predtim) */
static void rf_pre(uint32_t now)
{
    const struct card_info *ml = get_ml_card(), *sh = get_shooting_card();
    const int nb = &mlvl_bst[0] ? (int)mlvl_bst[2] : -1, pv = &crop_mood_prev ? crop_mood_prev() : -1, bd = &crop_mood_bitget ? crop_mood_bitget() : -1;
    t0_log("   REC+ pred (do samovolneho zastaveni, strop %d s): t od bootu %d ms | klip od zapnuti #%d (%s) | volno CF A: %d MB (cluster %d B), SD B: %d MB (cluster %d B) | logy na %s:, zaznam %s: | zapisu logu lvtest od zapnuti %d | %s, %s, Preview %d/%d, vystup %s\n",
           (int)(rec_ms / 1000u), (int)now, nb + 1, nb == 0 ? "PRVNI REC OD ZAPNUTI" : nb > 0 ? "NENI prvni REC od zapnuti" : "mlv_lite bez citace", card_mb(CARD_A), card_cl(CARD_A), card_mb(CARD_B), card_cl(CARD_B),
           ml ? ml->drive_letter : "?", sh ? sh->drive_letter : "?", (int)fl_boot, mode_name(cur_w), (unsigned)bd < 5u ? bd_nm[bd] : "?", pv & 0xFF, (pv >> 8) & 0xFF, hdmi_code >= 5 ? "HDMI" : "LCD");
    rf_sub0 = lvfix_hflat_sub ? lvfix_hflat_sub() : -1;
    rf_vd[0][0] = vd_reg(VD_AEWB); rf_vd[0][1] = vd_reg(VD_FACE);   /* MH1 */
    if (t2_run == T2P_RE) x5f_rec_pre();
    if (rf_str) { rf_strm(rf_s0); t0_log("   REC+ pruhy LCD v LV pred REC (Preview sweep str x100%s): Y %d U %d V %d\n", hdmi_code >= 5 ? ", HDMI: okno 720x480 neplati - nehodnotit" : "", rf_s0[0], rf_s0[1], rf_s0[2]); }
}
/* XT1: po REC do samovolneho zastaveni (3 s po konci; mlvl_tc[11]/[12] mlv_lite nastavi az po RAW_IDLE): samo + buffer_full = OK (fakt), samo bez buffer_full = CHYBA;
 * delka pro KONTROLU = snimky mlv_lite (cas detekce konce zahrnuje dopsani fronty ⇒ casova delka by podhodnotila „malo snimku“) */
/* X0F3: mlv_lite dopsal klip (STOPPED tehoz konce REC: RRS_T0 do 5 s pred detekci konce lvtestem, RRS_STOP >= RRS_T0); bez lvfix = ano (jako drive po 3 s) */
static int rf_stopped(void)
{
    const volatile uint32_t *r = &lvfix_rrs[0] ? lvfix_rrs : 0;
    if (!r) return 1;
    return r[RRS_T0] && r[RRS_STOP] && (int32_t)(r[RRS_STOP] - r[RRS_T0]) >= 0 && (int32_t)(r[RRS_T0] - (rec_dt - 5000u)) >= 0;
}
/* MX2 / BF2: REC zastaveny pri buffer full => delka pro KONTROLU = snimky mlv_lite pri fps rezimu, ne cas do konce REC
 * (ten obsahuje dopis bufferu po zastaveni zaznamu: FX1040 krok 70 4800 ms pro 90 snimku = falesne „malo snimku“). */
static void rec_len_frames(int fr)
{
    const int f1 = fps_get_current_x1000(); const uint32_t fk = f1 > 1000 ? (uint32_t)f1 : 23976u;
    rec_len = (uint32_t)fr * 100000u / (fk / 10u);
}
static void rf_post(uint32_t now)
{
    const int have = &mlvl_tc[0] != 0, bf = have ? (int)mlvl_tc[12] : -1, fr = have ? (int)mlvl_tc[11] : -1;
    const int nb = &mlvl_bst[0] ? (int)mlvl_bst[2] : -1, qn = &mlvl_bst[0] ? (int)mlvl_bst[16] : -1, qk = &mlvl_bst[0] ? (int)mlvl_bst[17] : -1;
    const uint32_t ck = &mlvl_wr[0] ? mlvl_wr[0] : 0u, cm = &mlvl_wr[0] ? mlvl_wr[1] : 0u, sk = &mlvl_wr[0] ? mlvl_wr[4] : 0u, sm = &mlvl_wr[0] ? mlvl_wr[5] : 0u;
    const int c10 = mib10(ck, cm), s10 = mib10(sk, sm), bad = rf_self && bf != 1; const uint32_t ms = rec_len;
    if (bad) step_bad |= F_REC;
    if (rf_self && fr > 0) rec_len_frames(fr);   /* MX2 */
    t0_log("   REC+ vysledek: klip #%d od zapnuti, t od bootu %d ms | %s po %d ms (strop %d s), buffer_full %d, snimku mlv_lite %d%s | fronta pri konci %d sn. / %d KiB | %s, vystup %s ⇒ %s\n",
           nb, (int)now, rf_self ? "ZASTAVIL SE SAM" : "zastaven testem", (int)ms, (int)(rec_ms / 1000u), bf, fr, rf_self ? " (delka pro KONTROLU = snimky mlv_lite)" : "",
           qn, qk, mode_name(cur_w), hdmi_code >= 5 ? "HDMI" : "LCD", bad ? "CHYBA: zastavil se sam BEZ buffer full" : "OK");
    t0_log("   REC+ zapis: CF %d KiB / %d ms ve FIO = %d.%d MiB/s, SD %d KiB / %d ms = %d.%d MiB/s | volno po REC CF A: %d MB, SD B: %d MB\n",
           (int)ck, (int)cm, c10 / 10, c10 % 10, (int)sk, (int)sm, s10 / 10, s10 % 10, card_mb(CARD_A), card_mb(CARD_B));
    {   const uint32_t h = &mlvl_bst[0] ? mlvl_bst[1] : 0u;   /* MH1: readback BUF1 pri stavbe bufferu tohoto REC (KONFIG pri bootu muze byt stary) */
        rf_vd[2][0] = vd_reg(VD_AEWB); rf_vd[2][1] = vd_reg(VD_FACE);
        t0_log("   REC+ hacks klipu (BUF1 readback): Small %d More %d | tik VD AEWB / lvface (1 reg., 0 odreg., -1 bez handle, -2 nemereno): pred REC %d/%d, za REC (3 s) %d/%d, po REC %d/%d\n",
               h ? (int)((h >> 8) & 0xFFu) : -1, h ? (int)((h >> 16) & 0xFFu) : -1, rf_vd[0][0], rf_vd[0][1], rf_vd[1][0], rf_vd[1][1], rf_vd[2][0], rf_vd[2][1]); }
    if (&lvfix_e40[0]) {   /* E40 (FX708): citace klipu lvfix (readback paky pri PREPARING + politika) */
        const volatile uint32_t *e = lvfix_e40;
        t0_log("   REC+ E40 klipu: konst %d, klip E40 %d | ISR %d, zbrojeno %d, pozde %d, bez vsync %d, ch4 bezi %d, nd0 %d | x1 STOP %d: s nasim zbrojenim %d (ch4 stal %d), bez neho s ch4 %d | slurp ML preskocen %d, normalne %d | F-E odmitnuto %d\n",
               (int)e[0], (int)e[1], (int)e[2], (int)e[3], (int)e[4], (int)e[5], (int)e[6], (int)e[7], (int)e[8], (int)e[9], (int)e[10], (int)e[15], (int)e[11], (int)e[12], (int)e[16]); }
    if (&lvfix_k4r[0]) {   /* K4R (FX719): citace klipu (STOP (i), slurp (ii), zasahy) + provokace celkem */
        const volatile uint32_t *e = lvfix_k4r;
        t0_log("   REC+ K4R klipu: paka %d | STOP s (i) %d, slurp s (ii) %d, zasahu %d ok %d fail %d, max %d us, zahozeno %d, pre-stav %x, pri sn %d, znovu do 8 sn %d, rozpocet %d | provokace celkem drzeno %d vyprselo %d, klipu s (i) %d\n",
               (int)e[0], (int)e[1], (int)e[2], (int)e[3], (int)e[4], (int)e[5], (int)e[6], (int)e[7], (unsigned)e[8], (int)e[9], (int)e[10], (int)e[11], (int)e[12], (int)e[13], (int)e[14]); }
    {   int32_t k[16]; const int n = &lvdbg_tk2_clip ? lvdbg_tk2_clip(k, 16) : 0;   /* TK2: W2 = REC od 3 s do konce; us/s, 10000 = 1 proc. CPU */
        if (n >= 16) t0_log("   REC+ ulohy klipu (TK2 klip %d): busy REC %d (LV klid %d) promile | AeWb %d LVFACE %d LVC_FACE %d CLR_CALC %d Evf %d compress %d zapis %d lvfix_x5cp %d CtrlSrv %d ML %d us/s | prepnuti %d/s | FaceYuv zmen %d z %d tiku\n",
                            (int)k[15], (int)k[0], (int)k[1], (int)k[2], (int)k[3], (int)k[4], (int)k[5], (int)k[6], (int)k[7], (int)k[8], (int)k[9], (int)k[10], (int)k[11], (int)k[12], (int)k[13], (int)k[14]);
        else t0_log("   REC+ ulohy klipu (TK2): bez dat (%s)\n", &lvdbg_tk2_clip ? "kit TK2 vypnuty nebo bez klipu" : "bez lvdbg"); }
    if (t2_run == T2P_RE) x5f_rec_post(fr, rf_self, c10 + s10, qk);
    if (rf_str) {   /* koordinator 12.11.: svisle pruhy 4K 12 b ve tme jen za REC? predikce: 12 b za REC >= 2x 14 b a >= 2x vlastni LV pred REC; hflat_sub za klip 0 v X0 */
        const int bd = &crop_mood_bitget ? crop_mood_bitget() : -1, sub = (lvfix_hflat_sub && rf_sub0 >= 0) ? lvfix_hflat_sub() - rf_sub0 : -1;
        t0_log("   REC+ pruhy LCD za REC%s: Y %d U %d V %d (LV pred REC Y %d U %d V %d) | lvfix_hflat_sub za klip %d | %s\n", rf_strd ? "" : " NEMERENO (REC skoncil pred bodem mereni)",
               rf_s1[0], rf_s1[1], rf_s1[2], rf_s0[0], rf_s0[1], rf_s0[2], sub, (unsigned)bd < 5u ? bd_nm[bd] : "?"); }
}
/* provest aktualni akci (prehravac je idle) */
static void zbs_act(const act_t *a, uint32_t now);   /* ZBS (definice u zbs_tick) */
static void act_run(uint32_t now)
{
    const act_t *a = cur_act();
    if (a->a == A_REC || a->a == A_RECFULL) hz2_stuck = 0;   /* HZ2: REC = restart LV = obnova zamrzleho startu Evf [M FX608–FX611] */
    if (t2_run == T2P_HZ2 && hz2_stuck && (a->a == A_MODE || a->a == A_HZW) && step_has(A_HZW)) {   /* jen kroky prepinani, ne navrat rezimu na konci */   /* HZ2: zamrzly stav trva (zoom bounce ho nespravi [M FX611 krok 2]) ⇒ neprepinat, pockat na REC */
        hz2_skip++; t0_log("   HZ2: prepnuti vynechano - zamrzly start Evf trva, obnovi az REC (vynechano %d)\n", hz2_skip); step_finish(0); next_step(now); return; }
    if (a->a == A_HZW) {   /* HZ2: hlidani startu Evf po prepnuti (sonda lvfix_hz, jen s debug kitem) */
        hz_snap(hzW); hz_alW = hw_al0 = hz_alloc(); hw_al_t = now; hw_rate = 0; hw_kn = &lvfix_hz[0] ? lt_hz[HZ_K1N] : 0u; hw_ph = 0; hw_okt = 0; hw_dchg = 0; hw_dlast = disp_addr(); hw_vs0 = hz_vs; hw_vd0 = *(volatile uint32_t *)0x25EF4u;
        go(ST_HZW, now); return; }
    if (a->a == A_REC || a->a == A_RECFULL) {   /* XT1: A_RECFULL = totez + do samovolneho zastaveni (strop c s), radky REC+ */
        const int sec = a->a == A_RECFULL ? (int)(a->c & 0xFFFF) : (int)a->c;
        rec_ms = sec > 0 ? (uint32_t)sec * 1000u : REC_MS;
        rec_no++;   /* T2v11 OSD */
        rn_on = 0;   /* RR1 */
        rec_full = a->a == A_RECFULL; rf_self = 0; rf_str = rec_full && (a->c & RF_STR); rf_strd = 0; rec_sbf = 0;
        rec_ew = rec_eh = 0; rec_ed = CT ? CT->rec_dims(&rec_ew, &rec_eh) : 0;   /* MX2: zaznam podle tabulky rezimu (jako RAW video menu) */
        rf_vdd = 0; for (int q = 0; q < 3; q++) rf_vd[q][0] = rf_vd[q][1] = -2;   /* MH1 */
        T->clips(); struct lvplay_tclip c; snprintf(rec_prev, sizeof(rec_prev), "%s", T->clip(0, &c) ? c.name : "-");
        t0_log("   REC %d s (nejnovejsi pred REC %s, LV 6804 %x, pamet malloc %d alloc %d max %d)\n", (int)(rec_ms / 1000u), rec_prev, (unsigned)shamem_read(0xC0F06804u), GetFreeMemForMalloc(), GetFreeMemForAllocateMemory(), am_max());
        if (rec_full) rf_pre(now);
        sd_log("pred REC");
        if (sc == 2 && t2_run == T2P_CC) { snap_take(1); gc_sn = 1; }   /* GC2 */
        wr_sn = wr_run() ? wr_take(0) : 0;   /* W13R */
        if (sc == 2 && t2_run == T2P_CC) { if (&crop_pblk_bk[0]) crop_pblk_bk[0] = crop_pblk_bk[1] = 0; }   /* production value; log 0 = crop_rec did not write (3x3) */
        tev_snap(tevR); lw_reset(now); rec_pre();   /* T2v16: citace lvfix a zivost nahledu za tento REC; PSH2: jas LCD pred REC */
        bl2_mark('S'); schedule_movie_start(); go(ST_REC_ON, now); return;
    }
    if (a->a == A_RECNOW) {   /* RR1 (FX591): REC HNED po odkryti — bez IDLE_MS a bez cteni karty (zamek po REC musi sam vedet, kdy je kamera pripravena); rec_prev beze zmeny (A_CHECK 2) */
        const volatile uint32_t *r = &lvfix_rrs[0] ? lvfix_rrs : 0;
        rec_ms = a->c > 0 ? (uint32_t)a->c * 1000u : REC_MS;
        rec_no++; rec_full = 0; rf_self = 0; rf_str = 0; rec_sbf = 0;   /* XT1; BF2 */
        t0_log("   REC HNED %d s: stisk +%d ms po uvolneni zamku (epizoda %d, kryt %d ms, konec %d)\n", (int)(rec_ms / 1000u),
               r && r[RRS_REL] ? (int)(now - r[RRS_REL]) : -1, r ? (int)r[RRS_EP] : -1, r ? (int)r[RRS_KMS] : -1, r ? (int)r[RRS_END] : -1);
        tev_snap(tevR); lw_reset(now); rec_pre();
        rn_on = 1; rn_n = 1; rn_t = now; rn_neat = rn_neat0 = r ? r[RRS_NEAT] : 0u;
        bl2_mark('S'); schedule_movie_start(); go(ST_REC_ON, now); return;
    }
    if (a->a == A_CHECK) {   /* T1c: nejnovejsi klip ze souboru, bez prehravani (A .MLV na CF, pak B .M00 na SD, kdyz je spanning) */
        T->clips(); struct lvplay_tclip c;
        if (!T->clip(0, &c) || !strcmp(c.name, rec_prev)) { step_bad |= F_NOCLIP; t0_log("   novy klip nevznikl (nejnovejsi %s)\n", c.name); act_next(now); return; }
        if (a->c == 2) { struct lvplay_tclip c1; const int h1 = T->clip(1, &c1);   /* RR1: par REC + REC HNED — predposledni musi byt taky novy */
            if (!h1 || !strcmp(c1.name, rec_prev)) { step_bad |= F_NOCLIP; t0_log("   1. klip paru nevznikl (predposledni %s, pred parem %s)\n", h1 ? c1.name : "-", rec_prev); }
            else t0_log("   par: 1. klip %s, 2. (REC HNED) %s\n", c1.name, c.name); }
        if (&lvfix_og5sv && t2_ram13() && (uint32_t)shamem_read(0xC0F06804u) == 0x0962011Bu) {   /* SV3: sev za REC (RD stred zrusen v obraze) u KAZDEHO klipu 2.46 z RAM */
            uint32_t q[12]; lvfix_og5sv(q);
            uint32_t g[12] = { 0 }; if (&lvfix_og5_last) lvfix_og5_last(g);   /* T_c max a deadline klipu (dlouhy klip: T_c > 26,2 ms posune deadline drive) */
            if (q[0]) { t0_log("   OG5SV kontrola klipu: RD stred ukonceno %d, zruseno V OBRAZE (sev) %d, max neprectenych %d (z 780), min radku ocasu %d (pod 32: %d), nejpomalejsi RD %d us / 1000 r. | T_c max %d us, deadline %d us\n",
                               (int)q[0], (int)q[3], (int)q[5], q[8] == 0xFFFFFFFFu ? -1 : (int)q[8], (int)q[10], (int)q[11], (int)g[5], (int)g[6]);   /* 8 konverzi = 8 argumentu */
                if (&lvfix_og5_x) { uint32_t x[22]; lvfix_og5_x(x);
                    t0_log("   OG5E prodlouzeno snimku %d, max %d us | min rezerva TTL konec -> STOP %d us | pri STOP komprese bezela %d, cekala %d | timeout %d, HP chyba %d\n",
                           (int)x[16], (int)x[17], (int)x[9], (int)x[1], (int)x[2], (int)x[18], (int)x[20]); }   /* 7 konverzi = 7 argumentu */
                if (q[0] >= 50u && 100u * q[3] > q[0]) step_bad2 |= F2_SEV; } }   /* sev ve > 1 % snimku klipu = CHYBA */
        chk_clip = c; chk_f = FIO_OpenFile(c.path, O_RDONLY | O_SYNC);
        chk_fps = 0; chk_rw = chk_rh = 0; chk_bpp = 0; chk_blk = -1;   /* MX2; CERNA (FX822) */
        chk_off = 0; chk_blocks = 0; chk_n = 0; chk_nA = 0; chk_min = chk_max = 0; chk_fnmin = 0xFFFFFFFFu; chk_fnmax = 0; chk_distinct = 0; chk_fid = 0; chk_berr = 0; chk_err = chk_f ? 0 : 1; chk_dup = 0; chk_pfn = 0; chk_psz = 0; chk_ph = 0; chk_pts = 0; chk_dtn = 0; chk_dtmin = chk_dtmax = 0; chk_poff = 0; chk_cand = 0; chk_cpart = 0; chk_h4n = 0; chk_nnull = 0; chk_last[0] = 0; chk_rdbase = 0; for (int q = 0; q < 2; q++) chk_qfn[q] = chk_qsz[q] = chk_qn[q] = chk_qeq[q] = chk_qrun[q] = chk_qmax[q] = 0;   /* FX821 KONTROLA parita */
        if (!chk_f) t0_log("   kontrola %s ze souboru: NEJDE OTEVRIT\n", c.path);   /* LG1 (FX608: 38× 70 B; jmeno klipu je v radku KONTROLA) — jen chyba */
        go(ST_CHECK, now); return;
    }
    if (a->a == A_MODE) {   /* T2: prepnuti rezimu LV cestou prehravace (docasna uloha v lvplay) */
        struct lvplay_tstat s; T->stat(&s);
        t0_log("   prepnout LV rezim ⇒ %s (ted 6804 %x)\n", mode_name(a->c), (unsigned)shamem_read(0xC0F06804u));
        im_have = 0;   /* T2v16: 1. okno LV v novem rezimu = reference obrazu */
        cur_w = (int)a->c;   /* XT1: rezim do radku REC+ */
        if (a->c == 0 && CT) CT->t2set(-1, 0);   /* MX2: navrat puvodniho rezimu = nejdriv volby Crop mood usera (W_CFG je nevraci) */
        bl2_mark('c');   /* BL2: zmena rezimu cestou T2 (prehravac); jako user = A_MENU 1 (znacka e) */
        if (!T->lv_goto(a->c == W_CFG ? 0 : a->c ? (a->c | 0x1000) : 0)) { step_bad |= F_MODE;   /* T2v9: | 0x1000 = rezim jako vyber v Crop mood (Preview a sady jako user), ne prepis prehravace (FX330 [M] 3.3K 16:9 K5 ⇒ ASSERT) */ t0_log("   prepnuti odmitnuto: %s\n", s.why); act_next(now); return; }
        go(ST_MODE, now); return;
    }
    if (a->a == A_LVMEAS) {   /* T2: okno mereni LV ze sekundoveho zaznamu lvfix + 2 snimky LCD */
        if (!LF || !LSEC) { step_bad |= F_LVOFF; t0_log("   LV mereni: lvfix API %d chybi\n", LVFIX_API_VER); act_next(now); return; }
        {   int sec = (int)a->c;   /* T2v20 (FX549 [M]: A_LVMEAS 4 s ⇒ „0 s hodnoceno“ ⇒ n < 3 ⇒ 4 falesne CHYBY „LV neni / pauza“) */
            /* T2v24 (FX559 [M]: A_LVMEAS 6 s ⇒ „2 s hodnoceno“ ⇒ 24 falesnych CHYB; 8 s ⇒ 4 s) — hodnoti se sec − MEAS_GRACE − 1 (posledni neuplna) ⇒ min. MEAS_GRACE + 4 */
            if (sec < (int)MEAS_GRACE + 4) { t0_log("   LV mereni %d s < rozjezd %d s + 1 neuplna + 3 vzorky ⇒ %d s (chyba zadani kroku, ne kamery)\n", sec, (int)MEAS_GRACE, (int)MEAS_GRACE + 4); sec = (int)MEAS_GRACE + 4; }
            ms_len = (uint32_t)sec * 1000u; }
        ms_k0 = LSEC(0, 0, 0); ms_t0 = now; if (ms_len > 28000u) ms_len = 28000u;   /* kruh = 30 s */
        ms_fps = fps_get_current_x1000();   /* MX2 */
        {   const act_t *pv = act_i ? &SC[sc].st[step_i].act[act_i - 1] : 0;
            ms_ctx = !pv ? "po startu kroku" : pv->a == A_MODE ? "po prepnuti rezimu" : pv->a == A_CHECK || pv->a == A_REC || pv->a == A_RECFULL ? "po REC" : pv->a == A_MENU ? "po ML menu"
                   : pv->a == A_BITS ? "po zmene bitu" : "po prehravaci"; }   /* XT1: + A_RECFULL, A_BITS (X0 12 b; ve starsich tabulkach A_BITS pred A_LVMEAS neni) */
        for (int k = 1; k <= 2; k++) if (gl_ph && snap_have[k]) snap_write_lv(k, k == 1 ? "G1" : "G2");   /* snimky galerie po sezeni (drive je smazal dalsi radek) */
        gl_ph = 0;
        snap_have[1] = snap_have[2] = 0; ms_dlast = disp_addr(); ms_dchg = 0; lw_reset(now); pp_reset(); hr_reset(now); st1_on = 0; st1_wa = 0; pl_on = 0; pl_wa = 0; r5l_start();   /* ST1 (FX836); PIPE1 (FX813); HR1; T2v16: snimek 1 az po MEAS_GRACE (ST_MEAS), ne pri rozjezdu LV */
        hz_snap(hzW); hz_alW = hz_alloc();   /* HZ1: rozdily za okno LV */
        bm_reset(now);   /* T2F S2: detektor BMP vrstvy za okno */
        t0_log("   LV mereni %d s (%s)\n", (int)(ms_len / 1000u), ms_ctx);
        go(ST_MEAS, now); return;
    }
    if (a->a == A_FR) {   /* HFR60: radek 3x3 Frame rate pro dalsi A_MODE 2 (prepis T2 s 0x1000) */
        t2_fr = (int)a->c;
        if (!CT) { step_bad |= F_MODE; t0_log("   A_FR: crop_rec bez crop_mood_t2fr\n"); act_next(now); return; }
        CT->t2fr((int)a->c); t0_log("   3x3 Frame rate radek id %d\n", (int)a->c); act_next(now); return; }
    if (a->a == A_GATE) {   /* HFR60: brana pred dalsim radkem — jakakoli CHYBA v teto casti ⇒ STOP (rychlejsi radek se nespusti) */
        if (n_fail_lr) { t0_abort("HFR: CHYBA LV/REC v predchozim kroku - dalsi radek nespusten", now); return; }
        t0_log("   brana HFR: LV/REC bez chyb (OK %d, CHYBA prehravani %d)\n", n_ok, n_fail); act_next(now); return; }
    if (a->a == A_PREV) {   /* T2v19: Preview jako menu; plati od dalsiho A_MODE (restart LV) */
        t2_prev = (int)a->c;
        if (!CT) { step_bad |= F_MODE; t0_log("   A_PREV: crop_rec bez crop_mood_prevset\n"); act_next(now); return; }
        CT->prevset((int)a->c);
        if (a->c == 0x100 || a->c == 0x103) {   /* X0F1: Preview rodiny CENTER_Z (3.5K / UHD / 3K 1.60) — readback crop_mood_prev bity 8..15 = cm_35p */
            const int rb = &crop_mood_prev ? ((crop_mood_prev() >> 8) & 0xFF) : -1;
            t0_log("   Preview CENTER_Z := %s (readback %d)\n", a->c == 0x103 ? "Full" : "Centre", rb);
            if (rb != (int)(a->c & 0xFF)) api_skip("crop_mood_prevset(0x100/0x103) Preview CENTER_Z", 1, now); else act_next(now);
            return; }
        t0_log("   Preview 3.3K/3K/2.8K/2.5K := %s\n", a->c == 3 ? "Full" : a->c == 4 ? "Centre" : "?"); act_next(now); return; }
    if ((a->a == A_CMS || a->a == A_CMO || a->a == A_PREV) && mn_defer(a)) { act_next(now); return; }   /* PR2: v kroku s A_MENU 1 az v otevrenem menu */
    if (a->a == A_CMS || a->a == A_CMO) {   /* MX2: volby Crop mood jako menu; plati od dalsiho A_MODE W_CFG (restart LV jako SET v menu) */
        if (!CT) { step_bad |= F_MODE; t0_log("   A_CMS / A_CMO: crop_rec bez crop_mood_t2set / t2opt\n"); act_next(now); return; }
        static const char *const mn[8] = { "OFF", "1x3", "3x3", "1x1", "3x3 HFR", "?", "?", "?" }, *const kn[6] = { "?", "3x3 Frame rate id", "5.8K Frame rate", "5.8K Preview", "2K Preview", "1x3 Full z RAM (0 = Full LL)" };
        const int c = (int)a->c, m = c & 0xFF, k = (c >> 8) & 0xFF;
        const int r = a->a == A_CMO ? CT->t2opt(k, m) : c < 0 ? CT->t2set(-1, 0) : CT->t2set(m, k);
        const int bad = r < 0 || (a->a == A_CMO && r != m);
        if (a->a == A_CMO) t0_log("   Crop mood volba %s := %d, readback %d%s\n", kn[(unsigned)k < 6u ? k : 0], m, r, bad ? " ⇒ NEPRESLO (krok CHYBA)" : "");
        else if (c < 0) t0_log("   Crop mood: volby usera zpet (navrat %d)\n", r);
        else t0_log("   Crop mood rezim := %s, radek %d%s%s\n", mn[m & 7], k, (m == 1 && k == 7) ? " (5.7K 1.53)" : (m == 3 && k == 20) ? " (5.8K)" : "", bad ? " ⇒ ODMITNUTO (krok CHYBA)" : " (plati od navratu do Crop mood)");
        if (bad) step_bad |= F_MODE;
        if (a->a == A_CMO && k == 1 && !bad) hfr_id = m;   /* T2F HFR: radek 3x3 Frame rate pro tabulku */
        if (a->a == A_CMS && c >= 0 && m == 4 && !bad) hfr_id = 3 + k;   /* HFRM: 3x3 HFR radek k = cm_frt id 3 + k (45 / 48 / 50 / 59.94) */
        {   const act_t *nx = act_i + 1 < 4 ? &SC[sc].st[step_i].act[act_i + 1] : 0;   /* dalsi volba / navrat do Crop mood HNED (bez IDLE_MS): mezistav „volby ≠ bezici LV“ jen ms jako SET v menu (1x3 pomer za 2 s cekani by rozhodil FIRE) */
            if (nx && (nx->a == A_CMS || nx->a == A_CMO || nx->a == A_MODE || nx->a == A_VMS)) { act_i++; act_run(now); return; } }
        act_next(now); return; }
    if (a->a == A_V720) {   /* MX2: 3x3 45 / 48 / 50 / 59.94 v1.0 = puvodni presety Canon 720p (crop_rec cm_fr_720) — bez Canon 720p 50/60 cast nema smysl */
        if (video_mode_resolution != 1 || (video_mode_fps != 50 && video_mode_fps != 60)) { t0_abort("Canon Movie rec. size neni 1280x720 50/60 fps (3x3 45-59.94 = puvodni 720p presety)", now); return; }
        t0_log("   Canon 720p %d fps: OK\n", video_mode_fps); act_next(now); return; }
    if (a->a == A_VMS) {   /* RC5Y: 1 prepnuti blokuje ~2 s v jednom volani; vyhodnoceni az v dalsich ticich pri bezicim LV */
        static uint32_t tr = 0, ref[2], tmin, tmax, tsum, pmax; static int k0, r, c0, n0, i, bad, key = -1;
        if (!&crop_canon_size || !&crop_cvm[0] || !CT) { step_bad |= F_MODE; t0_log("   A_VMS: crop_rec bez crop_canon_size\n"); act_next(now); return; }
        if ((&lvfix_pwr_ev && lvfix_pwr_ev) || ml_shutdown_requested) return;   /* pravidlo 1 */
        {   const int k = step_no() * 8 + act_i; if (k != key) { key = k; tr = 0; i = 0; } }   /* predchozi krok mohl skoncit bez vyhodnoceni (LV nenabehlo 45 s) */
        const int c = (int)a->c, ser = (c & 3) == 3, n = ser ? ((c >> 4) & 0xFF) * 2 : 1;
        const int want = ser ? !(i & 1) : (c & 3);   /* serie: 720p, 1080p, 720p, ... konci v 1080p */
        if (!tr) {
            if (i == 0) { k0 = crop_canon_size(-1); if (vms_user < 0) vms_user = k0; bad = 0; tmin = 0xFFFFFFFFu; tmax = tsum = pmax = 0; ref[0] = ref[1] = 0; }
            if (ser) { if (want) CT->t2set(4, (c >> 12) & 0xF); else CT->t2set((c >> 16) & 0xF, (c >> 20) & 0xFF); if (want) hfr_id = 3 + ((c >> 12) & 0xF); }
            if (c & VMS_Z && !ser) { set_lv_zoom(5); msleep(1200); t0_log("   VMS pred prepnutim lupa: ds %d\n", lv_dispsize); }
            c0 = video_mode_resolution * 1000 + video_mode_fps; n0 = (int)crop_cvm[0];
            bl2_mark('r'); r = crop_canon_size(want == 2 ? vms_user : want);
            if (r == -3) return;   /* vypinac: nic dalsiho */
            go_idle((uint32_t)get_ms_clock()); tr = st_t | 1u; return;   /* serie trva dele nez IDLE_TO ⇒ limit cekani na klidne LV od posledniho prepnuti; stav i pri volani v retezu z ST_MASH */
        }
        const int up = lv && !LV_PAUSED, x11 = &crop_preset_index && (crop_preset_index == 3 || crop_preset_index == 5);
        const int zn = &overlay_bl2 ? (overlay_bl2() >> 4) & 1 : lv_dispsize == 1;   /* vychozi lupa rezimu (1x1 = 5x, jinak 1x) */
        const int32_t dt = (int32_t)(now - tr);
        if (dt < 2500 || ((!up || !zn) && dt < 8000)) return;
        tr = 0; i++;
        const uint32_t r4 = shamem_read(0xC0F06804u); const int d = video_mode_resolution == 1;
        const int sw = (int)crop_cvm[0] != n0, okv = r > 0 && (want == 2 ? r == vms_user : video_mode_resolution == want), okz = zn && (!d || lv_dispsize == 1);
        if (ser && i <= 2) ref[d] = r4;
        const int okr = !ser || r4 == ref[d], ok = up && okv && okz && okr;
        if (sw) { const uint32_t t = crop_cvm[6]; if (t < tmin) tmin = t; if (t > tmax) tmax = t; tsum += t; if (crop_cvm[4] - crop_cvm[3] > pmax) pmax = crop_cvm[4] - crop_cvm[3]; }
        if (!ok) bad++;
        if (!ser || !ok || i <= 2) {
            t0_log("   VMS %d/%d Canon velikost: kind %d -> %d (chci %d, navrat %d) | %d -> %d (velikost x 1000 + fps) ⇒ %s\n", i, n, k0, crop_canon_size(-1), want, r, c0,
                   video_mode_resolution * 1000 + video_mode_fps, ok ? "OK" : "CHYBA");   /* 8 %d + 1 %s = 9 argumentu */
            t0_log("   VMS stav: LV %d velikost %d lupa %d (ds %d) 6804 %s %x | preset %d 1x1 %d\n", up, okv, okz, lv_dispsize, okr ? "ok" : "JINE", (unsigned)r4, &crop_preset_index ? crop_preset_index : -1, x11);   /* 8 = 8 */
            if (sw) t0_log("   VMS casy od zacatku (ms): LV stoji %d, Canon potvrdil %d, rezim pripraven %d, LV bezi %d | LV az na 2. pokus / vubec (od zapnuti) %d\n", (int)crop_cvm[3], (int)crop_cvm[4],
                   (int)crop_cvm[5], (int)crop_cvm[6], (int)crop_cvm[7]); }   /* 5 = 5 */
        if (i < n) return;   /* serie: dalsi prepnuti v dalsim ticku */
        if (ser) t0_log("   VMS SERIE %d prepnuti: chyb %d | cely cas min %d prumer %d max %d ms, Canon potvrzeni max %d ms ⇒ %s\n", n, bad, (int)tmin, (int)(tsum / (uint32_t)n), (int)tmax, (int)pmax, bad ? "CHYBA" : "OK");   /* 6 %d + 1 %s */
        if (bad) step_bad |= F_MODE;
        i = 0; act_next(now); return; }
    if (a->a == A_CSC) {   /* RC6A: stav po prepnuti, ktere udelal produkt */
        static uint32_t n0 = 0;
        if (!&crop_canon_size || !&crop_cvm[0] || !CT) { step_bad |= F_MODE; t0_log("   A_CSC: crop_rec bez crop_canon_size\n"); act_next(now); return; }
        const int d = (int)a->c & 3, en = ((int)a->c >> 4) & 15, n = (int)(crop_cvm[0] - n0), pd = CT->pending(), okv = video_mode_resolution == d && (d ? video_mode_fps >= 50 : video_mode_fps == 24),
                  ok = okv && !pd && (en == 15 || n == en);
        n0 = crop_cvm[0];
        t0_log("   CSC Canon %s %d fps, kind %d | prepnuti %d (cekam %d, 15 = nehodnoceno), posledni %d ms (Canon potvrdil %d ms po zastaveni LV) | lupa %d, cekajici zmena %d => %s\n", canon_vm(), video_mode_fps,
               crop_canon_size(-1), n, en, (int)crop_cvm[6], (int)(crop_cvm[4] - crop_cvm[3]), lv_dispsize, pd, ok ? "OK" : "CHYBA");   /* 10 = 10 */
        if (!ok) step_bad |= F_MODE;
        act_next(now); return; }
    if (a->a == A_RATE) {   /* RC6A: radek RATE vybrany stejne jako v modulu ui (crop_qm_set v CBR_SHOOT_TASK) */
        static int key = -1; const int k = step_no() * 8 + act_i;
        if (!&crop_qm_set) { step_bad |= F_MODE; t0_log("   A_RATE: crop_rec bez crop_qm_set\n"); act_next(now); return; }
        if (key != k) { key = k; qm_req = (int)a->c + 1; go_idle(now); return; }
        if (qm_req) return;
        key = -1; t0_log("   RATE radek %d: crop_qm_set %d (ceka 1 = restart LV)\n", (int)a->c, qm_ret); if (qm_ret != 1) step_bad |= F_MODE;
        act_next(now); return; }
    if (a->a == A_GAL) { gl_ph = gl_pg = 0; gl_fr = 0; gl_t = now; go(ST_GAL, now); return; }   /* RC5T */
    if (a->a == A_MASH) {   /* MS1 */
        const uint32_t k = (uint32_t)a->c & 0xFFu;
        if (sd_abort && (k == MODULE_KEY_LV || k == 100u || k == MS_RECPLAY || k == MS_RECMENU || (k >= MS_RUNPLAY && k <= MS_ZRUNMENU))) { t0_log("   MS1 klavesa %d vynechana: ochrana karty (REC)\n", (int)k); act_next(now); return; }
        ms_c = (uint32_t)a->c; ms_np = ms_ok = ms_fix = ms_recn = ms_nolv = 0; ms_rec0 = RECORDING; ms_t = ms_t0 = now;
        ms_kp0 = &lvfix_kp1[0] ? lvfix_kp1[0] : 0u; ms_qr0 = &mlvl_qrec[0] ? mlvl_qrec[0] : 0u; ms_hl0 = &mlvl_mem[0] ? mlvl_mem[5] : 0u; ms_ds10 = 0; if (&mlvl_rsg[0]) { ms_rg2 = mlvl_rsg[2]; ms_rg3 = mlvl_rsg[3]; ms_rg4 = mlvl_rsg[4]; } ms_rd0 = &mlvl_rd2[0] ? mlvl_rd2[0] : 0u; ms_lvs = ms_lvh = ms_t0n = 0; ms_st0 = shooting_type; ms_lv0 = lv ? 1u : 0u; ms_m0 = &mlvl_mem[0] ? mlvl_mem[0] : 0u; ms_ev(0xF0u, 0); go(ST_MASH, now); return; }
    if (a->a == A_KEY || a->a == A_WAIT) {   /* PR1: stisk klavesy jako user / cekani; BL2 osa bezi (znacka z / n / k) */
        kw_key = a->a == A_KEY ? (int)(a->c & 0xFF) : 0; kw_ms = (a->a == A_KEY ? (((uint32_t)a->c >> 8) & 0xFFu) : (uint32_t)a->c) * 1000u; kw_ph = 0; kw_t = now;
        kw_n = a->a == A_KEY ? (int)(((uint32_t)a->c >> 16) & 0xFFu) : 0; if (kw_key && kw_n < 1) kw_n = 1; kw_np = 0; kw_ds0 = lv_dispsize;
        go(ST_KEYW, now); return; }
    if (a->a == A_ZM) {   /* ZR1: zoom 10x a zpet jako pulstisk „Zoom 10x“ (set_lv_zoom v rl_task jako hz_step lvfix); c 1 = Full z RAM: overlay do 1. snimku z RAM, 0 = Full LL: bez overlaye */
        zm_want = a->c ? 1 : 0; zm_ph = 0; zm_tr = zm_t1 = zm_cv0 = zm_cv1 = zm_ram = zm_nk = zm_zds = 0;
        set_lv_zoom(10); zm_t0 = (uint32_t)get_ms_clock() | 1u; go(ST_ZM, zm_t0); return;
    }
    if (a->a == A_BITS) {   /* T2v17: Bit depth jako menu; plati od dalsiho REC, cekani 3,5 s na prepocet LV (precedent Bit matrix PVM1) */
        if (!&crop_mood_bitset) { step_bad |= F_MODE; t0_log("   A_BITS: crop_rec bez crop_mood_bitset\n"); act_next(now); return; }
        crop_mood_bitset((int)a->c); t0_log("   bity ⇒ %s (bitdepth_cfg %d)\n", (unsigned)a->c < 5u ? bd_nm[a->c] : "?", (int)a->c); go(ST_BITS, now); return;
    }
    if (a->a == A_MHACK) {   /* MH1: More hacks jako menu (RAW video, cislo 0..2); plati od dalsiho REC (hack_liveview_more pri startu REC), obnova lvface/AEWB = restart LV na konci REC */
        const int u = menu_get_value_from_script("RAW video", "More hacks");
        if (!mh_have && (unsigned)u <= 2u) { mh_user = u; mh_have = 1; }
        const int ok = menu_set_value_from_script("RAW video", "More hacks", (int)a->c) == 1, rb = menu_get_value_from_script("RAW video", "More hacks");
        t0_log("   More hacks := %d (%s), predtim %d, readback %d%s | usera %d (vrati se na konci)\n", (int)a->c, a->c == 2 ? "lvface + aewb" : a->c == 1 ? "lvface" : "OFF", u, rb,
               ok && rb == (int)a->c ? "" : " ⇒ NEPRESLO (krok CHYBA)", mh_have ? mh_user : -1);
        if (!ok || rb != (int)a->c) step_bad |= F_MODE;
        act_next(now); return;
    }
    if (a->a == A_HUF) {   /* HUF: Smaller files (RAW video) - nastaveni / snimek klipu / souhrn */
        const int c = (int)a->c;
        if (c == 0 || c == 1) {   /* plati od dalsiho REC (tabulka se voli pri startu REC) */
            const int want = c ? 1 : 0;
            const int u = menu_get_value_from_script("RAW video", "Smaller files");
            if (!hf_have && (unsigned)u <= 1u) { hf_user = u; hf_have = 1; memset(hf_s, 0, sizeof(hf_s)); }
            const int ok = menu_set_value_from_script("RAW video", "Smaller files", want) == 1, rb = menu_get_value_from_script("RAW video", "Smaller files");
            const int lvr = &mlvl_huff ? mlvl_huff : -1;
            t0_log("   Smaller files := %d, predtim %d, readback menu %d paka %d%s | usera %d (vrati se na konci)\n", want, u, rb, lvr,
                   ok && rb == want && lvr == want ? "" : " ⇒ NEPRESLO (krok CHYBA)", hf_have ? hf_user : -1);
            if (!ok || rb != want || lvr != want) step_bad |= F_MODE;
            act_next(now); return;
        }
        if ((c & 0xF00) == 0x100) {   /* HUF_SLOT(k): telemetrie posledniho klipu (mlv_lite mlvl_huf, plati do dalsiho startu REC) */
            const int k = c & 0xFF;
            if (k < HUF_NS && &mlvl_huf[0] != 0) {
                const volatile uint32_t *u = mlvl_huf; uint32_t *d = hf_s[k];
                d[0] = (uint32_t)(&mlvl_huff ? mlvl_huff : 0); d[1] = u[1]; d[2] = u[2]; d[3] = u[4]; d[4] = u[9]; d[5] = u[10]; d[6] = u[11]; d[7] = u[12]; d[8] = 1;
                d[9] = chk_rw * chk_rh; d[10] = u[6]; d[11] = (uint32_t)lens_info.raw_iso;   /* FX901: pixelu klipu (RAWI posledni KONTROLY), slot b/px x100 (mlv_lite), raw ISO */
                d[12] = u[14]; d[13] = u[17]; d[14] = u[18]; d[15] = u[19]; d[16] = u[23]; d[17] = u[20];   /* FX902: rezim, rozhodnuti, zmen, nouzove, tabulka na konci, max us */
                const uint32_t mb100 = d[9] ? (uint32_t)((uint64_t)d[6] * 800u / d[9]) : 0u;   /* nejvetsi snimek v b/px x100 */
                const uint32_t av100 = d[9] && d[4] ? (uint32_t)((uint64_t)d[5] * 1024u * 800u / d[4] / d[9]) : 0u;   /* prumerny snimek v b/px x100 (skutecnost) */
                t0_log("   HUF slot %d: volba %d rezim %d tabulka %d (0 Canon 1 klip 2 pevna) duvod %d odhad %d promile | snimku %d (~%d s) prum %d KiB = %d b/px x100, max %d B | konec %d | ISO raw %d | max %d b/px x100, slot %d (%d promile slotu)"
                       " | rozhodnuti %d zmen %d nouzove %d na konci %d max %d us\n",
                       k, (int)d[0], (int)d[12], (int)d[1], (int)d[2], (int)d[3], (int)d[4], (int)(d[4] * 1001u / 24000u), d[4] ? (int)(d[5] / d[4]) : 0, (int)av100, (int)d[6], (int)d[7],
                       (int)d[11], (int)mb100, (int)d[10], d[10] ? (int)(mb100 * 1000u / d[10]) : -1, (int)d[13], (int)d[14], (int)d[15], (int)d[16], (int)d[17]);   /* 21 konverzi = 21 argumentu */
            } else { t0_log("   HUF slot %d: bez telemetrie mlv_lite (stara verze / nenacten) ⇒ krok CHYBA\n", k); step_bad |= F_MODE; }
            act_next(now); return;
        }
        if ((c & 0xF00) == 0x300) {   /* HUF_ISO(raw): ISO pro dalsi klipy (lens_set_rawiso); 0 = ISO usera zpet */
            const int v = (c & 0xFF) == 0xFF ? rp_iso[round_i % 3] : (c & 0xFF), pre = (int)lens_info.raw_iso;   /* RP1: 0xFF = ISO kola */
            if (v && !hf_iso_have) { hf_iso_user = pre; hf_iso_have = 1; }
            const int want = v == 0xFE ? 0 : v ? v : hf_iso_user,   /* SL1: 0xFE = Auto ISO */ r = (v || hf_iso_have) ? lens_set_rawiso(want) : -1;
            t0_log("   ISO raw := %d (%s), predtim %d, vysledek %d, readback %d | usera %d\n", want, v ? "test" : "usera zpet", pre, r, (int)lens_info.raw_iso, hf_iso_user);
            if (!v) hf_iso_have = 0;
            act_next(now); return;
        }
        if (c == SL1_STAT) {   /* SL1: stav adaptivni rezervy slotu 14 b (mlv_lite; rozhodnuti v klidu do 250 ms po zmene ISO) */
            if (&mlvl_slr[0] != 0) {
                const uint32_t d3 = mlvl_slr[3];
                t0_log("   SL1: max_frame_size %d B, rezerva14 %d (ISO raw %d pri rozhodnuti), ISO raw ted %d | prestavby po zmene velikosti slotu: jen sloty %d, cele %d\n",
                       (int)mlvl_slr[2], (int)(d3 & 1u), (int)(d3 >> 8), (int)lens_info.raw_iso, (int)mlvl_slr[0], (int)mlvl_slr[1]);   /* 6 konverzi = 6 argumentu */
            } else { t0_log("   SL1: mlv_lite bez mlvl_slr ⇒ krok CHYBA\n"); step_bad |= F_MODE; }
            act_next(now); return;
        }
        if ((c & 0xF00) == 0x400) {   /* HUF_SHUT(d) (FX901): cas o d raw jednotek kratsi (tmava scena); 0 = cas usera zpet */
            const int dd = (int)(int8_t)(c & 0xFF), pre = (int)lens_info.raw_shutter;   /* FM2: se znamenkem (zaporny = delsi cas) */
            if (dd && !hf_sh_have) { hf_sh_user = pre; hf_sh_have = 1; }
            const int want = dd ? hf_sh_user + dd : hf_sh_user, r = (dd || hf_sh_have) ? lens_set_rawshutter(want) : -1;
            t0_log("   cas raw := %d (%s), predtim %d, vysledek %d, readback %d | usera %d%s\n", want, dd ? "test" : "usera zpet", pre, r, (int)lens_info.raw_shutter, hf_sh_user,
                   dd && (int)lens_info.raw_shutter != want ? " ⇒ cas NEPRESEL (Canon Movie exposure = Auto?) - par tma rucne: Canon menu Movie exposure Manual, cas 1/800, ISO 400" : "");
            if (!dd) hf_sh_have = 0;
            act_next(now); return;
        }
        if (c == HUF_SUM) {   /* pary (A OFF, B ON) = sloty HUF_NA * i + 0 / 1 */
            static const char *const pn[HUF_NS / HUF_NA] = { "1x3 5.7K 2.46 12 b", "1x3 5.7K 2.46 10 b", "1x3 5.7K 2.46 8 b", "1x3 5.7K 2.46 14 b", "1x1 3.3K 16:9 12 b", "4K 2.71 12 b",
                                                             "1x3 5.7K 2.46 12 b ISO 6400", "1x3 5.7K 2.46 12 b tma (ISO 400, -4 EV)", "3x3 1080p 12 b", "3x3 1080p 14 b" };
            int npar = 0, nzisk = 0, nvetsi = 0;
            for (int i = 0; i < HUF_NS / HUF_NA; i++) {
                const uint32_t *A = hf_s[HUF_NA * i], *B = hf_s[HUF_NA * i + 1];
                const uint32_t aa = A[8] && A[4] ? A[5] / A[4] : 0, ab = B[8] && B[4] ? B[5] / B[4] : 0;   /* prumer KiB */
                if (!aa || !ab) { t0_log("HUFS %s: neuplny par (A %d sn., B %d sn.)\n", pn[i], (int)A[4], (int)B[4]); continue; }
                const int r = (int)(ab * 1000u / aa);
                npar++; if (r <= 950) nzisk++; if (r > 1005) nvetsi++;
                const uint32_t mbB = B[9] ? (uint32_t)((uint64_t)B[6] * 800u / B[9]) : 0u;
                t0_log("HUFS %s: OFF %d KiB | ON %d KiB = %d promile (%s) | zmen %d nouzove %d tabulka na konci %d | odhad %d promile | max snimek ON %d promile slotu | ISO raw %d\n",
                       pn[i], (int)aa, (int)ab, r, r <= 950 ? "mensi" : r <= 1005 ? "stejne" : "VETSI", (int)B[14], (int)B[15], (int)B[16], (int)B[3],
                       B[10] ? (int)(mbB * 1000u / B[10]) : -1, (int)B[11]);   /* 11 konverzi = 11 argumentu */
            }
            t0_log("HUFS celkem: paru %d, mensi (<= 950 promile) %d, VETSI nez Canon (> 1005) %d | Smaller files usera zpet %d\n", npar, nzisk, nvetsi, hf_have ? hf_user : -1);
            hf_restore();
            act_next(now); return;
        }
        t0_log("   A_HUF: neznamy kod %d\n", c); step_bad |= F_MODE; act_next(now); return;
    }
    if (a->a == A_TKW) {   /* TK2 okno kroku (FX874, lvdbg W4): c 1 start, c 0 stop + radek (INFO); bez kitu jen zminka */
        tk2w_act((int)a->c, "TK2 krok");
        act_next(now); return;
    }
    if (a->a == A_HD7) {   /* HD7: stav HDMI 720p (HD7 v lvfix vzdy zapnute od FX1103; akce s c 0/1/2 = drivejsi paka: git show fx1102) */
        hd7_stav(); hd7_snap(); if (hd7_geo1) { step_bad2 |= F2_GEO; hd7_geo1 = 0; } act_next(now); return;
    }
    if (a->a == A_HDOG) {   /* HDF (02.12.): paka lvfix_hdog_on — rameno A 0 (nahled Canonu na HDMI) / B 1 (nahled z RAM i na HDMI); plati hned (og2_tick, bez restartu LV) */
        const int g0 = &lvfix_hdog_on ? lvfix_hdog_on : -1;
        if (&lvfix_hdog_on) lvfix_hdog_on = (int)a->c;
        const int g1 = &lvfix_hdog_on ? lvfix_hdog_on : -1;
        hdog_used = 1; hdf_a_step = (a->c == 0 && t2_run == T2P_HDF) ? step_i : -1;
        t0_log("   HDOG paka lvfix_hdog_on: %d -> %d (chci %d, rameno %s)%s\n", g0, g1, (int)a->c, a->c ? "B" : "A", g1 == (int)a->c ? "" : " ⇒ NEPRESLO (krok CHYBA)");   /* 5 konverzi = 5 argumentu */
        if (g1 != (int)a->c) step_bad |= F_MODE;
        act_next(now); return;
    }
    if (a->a == A_PL7) {   /* PL720: c & 0xFF 1 = maska lvplay_pl720 VSE (readback) + snimek citacu + udaje noveho klipu (c >> 8 = ocekavana vyska 3x3 HFR, 720 = nativ Canon 720p,
                            * 0 = jen log); 2 = vyhodnoceni sezeni (po navratu LV) + lista / rychlost / radky mimo klip a stred + maska zpet */
        if (!&lvplay_pl720 || !&lvfix_pl7[0] || !&lvplay_pl7[0]) { t0_log("   PL720 export chybi (%s %s %s)\n", &lvplay_pl720 ? "ano" : "NE", &lvfix_pl7[0] ? "ano" : "NE", &lvplay_pl7[0] ? "ano" : "NE"); step_bad |= F_MODE; act_next(now); return; }   /* 3 konverze = 3 argumenty */
        if ((a->c & 0xFF) == 1) {
            const int g0 = lvplay_pl720; pl7_g0 = g0; lvplay_pl720 = LVPLAY_PL7_ALL; pl7_used = 1;
            for (int k = 0; k < 10; k++) pl7_f0[k] = lvfix_pl7[k];
            pl9_0 = &lvplay_pl9 ? lvplay_pl9 : 0u;
            for (int k = 0; k < 4; k++) pl7_p0[k] = lvplay_pl7[k];
            pls_ph = -1; pl7_bar_ok = 0; pl7_bar[0] = 0; pl7_txt_bad = 0; pl7_fps1k = 0; pl7_hx = (int)(a->c >> 8);
            tk2w_act(1, "PL720 TK2 sezeni");   /* FX874: CPU po ulohach za cele sezeni (59.94 hladovi) */
            ph1_rh_arm();   /* PH1 / RH: citace pred sezenim */
            if (&lvplay_ps7[0]) for (int k = 0; k < 10; k++) ps7_0[k] = lvplay_ps7[k];   /* PS7: citace za sezeni */
            ps7_r6a = (uint32_t)shamem_read(0xC0F06804u);
            t0_log("   PL720 maska %x -> %x (vse) | video %d 6804 %x ds %d\n", (unsigned)g0, (unsigned)lvplay_pl720, video_mode_resolution, (unsigned)shamem_read(0xC0F06804u), lv_dispsize);   /* 5 konverzi = 5 argumentu */
            if (lvplay_pl720 != LVPLAY_PL7_ALL) step_bad |= F_MODE;
            pl7_text((int)(a->c >> 8));
            pls_arm(pl7_fps1k);   /* FX872: rychlost v uloze prehravace (pl7_fps1k z udaju klipu) */
            p7c_arm();   /* RC5T: radky mimo klip + stred */
            act_next(now); return;
        }
        tk2w_act(0, "PL720 TK2 sezeni");
        uint32_t f[10], q[4]; for (int k = 0; k < 10; k++) f[k] = lvfix_pl7[k] - pl7_f0[k]; for (int k = 0; k < 4; k++) q[k] = lvplay_pl7[k] - pl7_p0[k];
        const uint32_t dps = &lvplay_ps7[0] ? lvplay_ps7[0] - ps7_0[0] : 0u;   /* PS7: sezeni po prepnuti 59.94 -> 50p */
        const uint32_t r6 = (uint32_t)shamem_read(0xC0F06804u), r6s = (dps && lvplay_ps7[5]) ? lvplay_ps7[5] : r6;   /* ocekavana H podle 6804 SEZENI (PS7: 50p), ne po navratu */
        const int hx = hdmi_code >= 5 ? pl7_h_vin() : pl7_h_exp(r6s), h = (int)lvfix_pl7[7];   /* LCD: HP1 B podle 6804 sezeni (PS7); HDMI: A1 bez HP1 B */
        const uint32_t w9 = &lvplay_pl9 ? lvplay_pl9 - pl9_0 : 0u;
        /* predikce (sezeni 6 s v 45-59.94 fps + start / konec): 1 sezeni 720p s geometrii, H = S + 7, rollback >= 150 (konec snimku HW cesty u 720p STOP), STOP 720p >= rollback,
         * dec_sup na 720p listech >= 20 (dekod v zivem LV prekryva STOP / START), presne 1 restart Pause/Resume <= 4000 ms bez selhani, 0 odmitnutych klipu (novy klip je z 720p), hlidace 0 */
        const int ok_ses = q[0] == 1u && q[1] == 1u, ok_h = hx > 0 && h == hx, ok_rb = f[2] >= 150u && f[0] + f[1] >= f[2], ok_ds = f[3] >= 20u, ok_rs = f[4] == 1u && f[6] == 0u && lvfix_pl7[5] <= 4000u, ok_cl = q[2] == 0u, ok_pg = f[8] == 0u && f[9] == 0u && w9 == 0u;
        t0_log("   PL720 sezeni %d geo %d | H %d (%d) | STOP %d+%d rb %d | dec_sup %d | restart %d %d ms bad %d | odmit %d gal %d | hlidace %d %d %d | %s%s%s%s%s%s%s\n",
               (int)q[0], (int)q[1], h, hx, (int)f[0], (int)f[1], (int)f[2], (int)f[3], (int)f[4], (int)lvfix_pl7[5], (int)f[6], (int)q[2], (int)q[3], (int)f[8], (int)f[9], (int)w9,
               ok_ses ? "" : "SEZENI ", ok_h ? "" : "H ", ok_rb ? "" : "ROLLBACK ", ok_ds ? "" : "DEC_SUP ", ok_rs ? "" : "RESTART ", ok_pg ? "" : "HLIDAC ", ok_cl ? "OK" : "KLIP");   /* 23 konverzi = 23 argumentu */
        if (!(ok_ses && ok_h && ok_rb && ok_ds && ok_rs && ok_cl && ok_pg)) step_bad |= F_MODE;
        if (&lvplay_ps7[0]) {   /* PS7 (konstanta FX884): z LV 59.94 na LCD 1 pozadavek, prepnuti OK, navrat OK, 6804 sezeni 50p, ted 59.94; jinak nic */
            uint32_t d[10]; for (int k = 0; k < 10; k++) d[k] = lvplay_ps7[k] - ps7_0[k];
            const int L = ps7_r6a == 0x0343011Bu && hdmi_code < 5;   /* ocekavane prepnuti */
            const int ok7 = L ? (d[0] == 1u && d[1] == 1u && d[2] == 0u && d[3] == 1u && d[4] == 0u && d[8] == 0u && lvplay_ps7[5] == 0x03DE011Bu && r6 == 0x0343011Bu)
                              : (d[0] == 0u && d[1] == 0u && d[2] == 0u && d[8] == 0u);
            t0_log("   PL720 PS7 (ocekavano %d): pozadavky %d, prepnuti OK %d / selhalo %d (%d ms), navrat OK %d / jinam %d (%d ms), start v 59.94 odmitnut %d | 6804 sezeni %x, ted %x | %s\n",
                   L, (int)d[0], (int)d[1], (int)d[2], (int)lvplay_ps7[6], (int)d[3], (int)d[4], (int)lvplay_ps7[7], (int)d[8], (unsigned)lvplay_ps7[5], (unsigned)r6, ok7 ? "OK" : "CHYBA");   /* 12 konverzi = 12 argumentu */
            ps7_r6a = 0;
            if (!ok7) step_bad |= F_MODE; }
        if (&lvplay_rly[0]) {   /* RLY1 (FX873): pasivne kazde sezeni; predikce v README (paka 0 max mezera >= 700 ms, paka 1 <= 300 ms, odkryti <= 600 ms, strop 0) */
            const uint32_t *r = (const uint32_t *)lvplay_rly;
            t0_log("   PL720 RLY1 (pasivne, INFO): pl_tick za proudu %d za %d ms, max mezera %d ms (faze rl %d pl %d), odkryti %d ms | mezera tiku lvtest %d ms\n",
                   (int)r[0], (int)r[1], (int)r[2], (int)(r[3] >> 4), (int)(r[3] & 15u), (int)r[6], (int)pls_tgap); }   /* 7 konverzi = 7 argumentu */
        for (int k = 1; k <= 2; k++) if (gl_ph && snap_have[k]) { snap_write_lv(k, k == 1 ? "G1" : "G2"); snap_have[k] = 0; }   /* snimky galerie */
        gl_ph = 0;
        if (pl7_eval2()) step_bad |= F_MODE;   /* FX871: lista prehravace, rychlost / zpomaleni, galerie v 720p */
        if (p7c_eval()) step_bad |= F_MODE;   /* RC5T: cerne radky mimo klip, stred, LCD */
        if (ph1_rh_eval()) step_bad |= F_MODE;   /* PH1 / RH (konstanty FX1105) */
        pl7_restore();
        act_next(now); return;
    }
    if (a->a == A_PSALL) {   /* CMCAT2 (02.12.): vsechny presety Crop mood — mapovani preset -> klice -> preset bez zapisu klicu (LV bezi: polling by prepnul lvfix
                              * na polovicni stav) z aktualnich klicu, z nul a po kazdem jinem presetu; pocty kategorii; jedinecna jmena */
        if (!CT || !CT->psmap || !CT->psname) { step_bad |= F_MODE; t0_log("   A_PSALL: crop_rec bez rozhrani presetu (tapi v2)\n"); act_next(now); return; }
        const int c = (int)a->c, en = c & 0xFF, e1 = (c >> 8) & 31, e2 = (c >> 13) & 31, e3 = (c >> 18) & 31, e4 = (c >> 23) & 31;
        const int n = CT->ps(-1);
        int nc[8] = { 0 }, nm = 0, nb = 0, lk = -1, lz = -1, dup = 0;
        for (int k = 0; k < n && k < 64; k++) {
            for (int z = 0; z < n + 2; z++) { const int r = CT->psmap(k, z); nm++; if ((r & 0xFF) != k) { nb++; lk = k; lz = z; } if (!z && r >= 0) nc[(r >> 8) & 7]++; }
            const char *nk = CT->psname(k);
            for (int j = 0; j < k; j++) { const char *nj = CT->psname(j); if (!nk || !nj || !strcmp(nk, nj)) dup++; }
        }
        const int bad = n != en || nc[1] != e1 || nc[2] != e2 || nc[3] != e3 || nc[4] != e4 || nb || nm != en * (en + 2) || dup;
        t0_log("   PSALL %d (%d) | %d (%d) %d (%d) %d (%d) %d (%d) | map %d (%d) chyb %d (k %d z %d) | jmena 2x %d ⇒ %s\n",
               n, en, nc[1], e1, nc[2], e2, nc[3], e3, nc[4], e4, nm, en * (en + 2), nb, lk, lz, dup, bad ? "CHYBA" : "OK");   /* 17 konverzi = 17 argumentu */
        if (bad) step_bad |= F_MODE;
        act_next(now); return;
    }
    if (a->a == A_PSST) {   /* CMSTYLE1 (02.12.): Prefs > Movie menu jako menu (0 Crop mood, 1 Crop presets) — klice beze zmeny; volba usera zpet s volbami Crop mood (t2s) */
        if (!CT || !CT->style) { step_bad |= F_MODE; t0_log("   A_PSST: crop_rec bez rozhrani stylu (tapi v2)\n"); act_next(now); return; }
        const int k0 = CT->ps(-2), r = CT->style((int)a->c), k1 = CT->ps(-2);
        char v[24]; {   struct menu_display_info info; const char *x = menu_get_str_value_from_script("Prefs", "Movie menu", &info); snprintf(v, sizeof(v), "%s", x ? x : "-"); }
        const char *ev = a->c ? "Crop presets" : "Crop mood";
        const int bad = r != (int)a->c || strcmp(v, ev) || k0 != k1;
        t0_log("   Movie menu := %s: %d, Prefs %s (%s), preset %d -> %d ⇒ %s\n", ev, r, v, ev, k0, k1, bad ? "CHYBA" : "OK");   /* 7 konverzi = 7 argumentu */
        if (bad) step_bad |= F_MODE;
        act_next(now); return;
    }
    if (a->a == A_PS || a->a == A_PSC) {   /* CMCAT2 (02.12.): Crop mood > Preset k / SET na radku Crop mood (kategorie) jako menu — readback z klicu + text radku a polozky Preset;
                                            * plati od navratu do Crop mood (A_MODE W_CFG hned za tim: mezistav „volby ≠ bezici LV“ jen ms) */
        static const char *const cn[8] = { "OFF", "Anamorphic", "16:9", "3:2", "HFR", "?", "?", "?" };
        if (!CT || !CT->ps || !CT->cat || !CT->psmap || !CT->psname) { step_bad |= F_MODE; t0_log("   A_PS / A_PSC: crop_rec bez rozhrani presetu (tapi v2)\n"); act_next(now); return; }
        const int c = (int)a->c, ek = a->a == A_PS ? c : (c >> 4) - 1;
        const int r = a->a == A_PS ? CT->ps(c) : CT->cat(c & 7);
        const int ec = ek < 0 ? 0 : (CT->psmap(ek, 1) >> 8) & 7;
        const char *en = ek >= 0 ? CT->psname(ek) : "-";
        char v_m[24], v_p[32];
        {   struct menu_display_info info; const char *v;
            v = menu_get_str_value_from_script("Movie", "Crop mood", &info); snprintf(v_m, sizeof(v_m), "%s", v ? v : "-");
            v = menu_get_str_value_from_script("Crop mood", "Preset", &info); snprintf(v_p, sizeof(v_p), "%s", v ? v : "-"); }
        const int bad = r != ek || strcmp(v_m, cn[ec]) || strcmp(v_p, en ? en : "-");
        t0_log("   %s %s: %d (%d %s) | radek %s (%s) | Preset %s ⇒ %s\n", a->a == A_PS ? "PS" : "PSC", a->a == A_PS ? "" : cn[c & 7],
               r, ek, en ? en : "-", v_m, cn[ec], v_p, bad ? "CHYBA" : "OK");   /* 9 konverzi = 9 argumentu */
        if (bad) step_bad |= F_MODE;
        {   const act_t *nx = act_i + 1 < 4 ? &SC[sc].st[step_i].act[act_i + 1] : 0;   /* dalsi volba / navrat do Crop mood HNED (jako A_CMS) */
            if (nx && (nx->a == A_PS || nx->a == A_PSC || nx->a == A_MODE)) { act_i++; act_run(now); return; } }
        act_next(now); return;
    }
    if (a->a == A_HFRM) {   /* HFRM (02.12.): posledni klip 3x3 HFR = 1920 x c (max cteni jako puvodni ML) + text Crop mood (Resolution „<c>p“, Aspect ratio = 1920 / c, Recorded) */
        const int eh = (int)a->c;
        char ex_r[16], ex_a[16], ex_d[16], v_r[24], v_a[24], v_d[24];
        snprintf(ex_r, sizeof(ex_r), "%dp", eh);
        if (eh * 16 == 1920 * 9) snprintf(ex_a, sizeof(ex_a), "16:9");
        else if (eh * 2 == 1920) snprintf(ex_a, sizeof(ex_a), "2:1");
        else { const int r = (192000 + eh / 2) / eh; snprintf(ex_a, sizeof(ex_a), "%d.%02d", r / 100, r % 100); }   /* 1050 ⇒ 1.83, 804 ⇒ 2.39 (bez „:1“ od fx858):1 (nezavisle na tabulce crop_rec) */
        snprintf(ex_d, sizeof(ex_d), "1920x%d", eh);
        {   struct menu_display_info info; const char *v;
            v = menu_get_str_value_from_script("Crop mood", "Resolution", &info);   snprintf(v_r, sizeof(v_r), "%s", v ? v : "-");
            v = menu_get_str_value_from_script("Crop mood", "Aspect ratio", &info); snprintf(v_a, sizeof(v_a), "%s", v ? v : "-");
            v = menu_get_str_value_from_script("Crop mood", "Recorded", &info);     snprintf(v_d, sizeof(v_d), "%s", v ? v : "-"); }
        const int kbad = !hm_ok || hm_cw != 1920 || hm_ch != eh, mbad = strcmp(v_r, ex_r) || strcmp(v_a, ex_a) || strcmp(v_d, ex_d);
        t0_log("   HFRM klip %dx%d (kontrola %s) ocekavano %s | menu Resolution %s (chci %s) Aspect ratio %s (chci %s) Recorded %s ⇒ %s\n", hm_cw, hm_ch, hm_ok ? "OK" : "CHYBA / zadna", ex_d,
               v_r, ex_r, v_a, ex_a, v_d, kbad ? "CHYBA: klip nesedi" : mbad ? "CHYBA: text menu nesedi" : "OK");
        if (kbad || mbad) step_bad |= F_RES;
        act_next(now); return;
    }
    if (a->a == A_R13) {   /* FR1: 1x3 Full z RAM — c 1 ceka Full z RAM + 1. snimek z RAM (overlay) + vyrez LCD pomeru (U7), 0 ceka Full LL (zivy develop),
                            * 2 = podminky casti (jinak STOP), 3 = C169 3x3 16:9 (sada 1, regrese U7) */
        if (a->c == 2) {
            const int rv = menu_get_value_from_script("Movie", "RAW video"), fc = LF ? LF->fire_cfg() : -1;
            t0_log("   FR1 podminky: RAW video %d (ceka 1), 1x3 LV fix %d (ceka 1 = Full LL), ext %x (ceka 0 = LCD), video %d, Canon %d fps (ceka 24)\n",
                   rv, fc, &lvfix_ext ? (unsigned)lvfix_ext : 0u, (int)video_mode_resolution, video_mode_fps);
            if (rv <= 0) { t0_abort("RAW video OFF", now); return; }   /* kratke texty: na displeji je jen ~20 znaku (FX987) */
            if (fc != 1) { t0_abort("1x3 LV fix is OFF", now); return; }
            if (&lvfix_ext && lvfix_ext) { t0_abort("HDMI/AV connected", now); return; }
            if (video_mode_resolution != 0 || video_mode_fps != 24) { t0_abort("Need 1080p 23.976", now); return; }
            act_next(now); return; }
        r13_want = a->c == 3 ? 3 : a->c ? 1 : 0; go(ST_R13, now); return; }
    if (a->a == A_DFMT) {   /* FR1: RAW video > Data format jako menu (0 14-bit, 1 12-bit, 2 10-bit, 3 14-bit lossless ...); plati od dalsiho startu LV / REC */
        const int u = menu_get_value_from_script("RAW video", "Data format");
        if (a->c < 0) { df_restore(); t0_log("   Data format usera zpet: readback %d (mlvl_bpp %d)\n", menu_get_value_from_script("RAW video", "Data format"), &mlvl_bpp ? mlvl_bpp() : -1); act_next(now); return; }
        if (!df_have && u >= 0 && u <= 9) { df_user = u; df_have = 1; }
        const int ok = menu_set_value_from_script("RAW video", "Data format", (int)a->c) == 1, rb = menu_get_value_from_script("RAW video", "Data format");
        t0_log("   Data format := %d, predtim %d, readback %d, mlvl_bpp %d%s | usera %d (vrati se na konci)\n", (int)a->c, u, rb, &mlvl_bpp ? mlvl_bpp() : -1,
               ok && rb == (int)a->c ? "" : " ⇒ NEPRESLO (krok CHYBA)", df_have ? df_user : -1);
        if (!ok || rb != (int)a->c) step_bad |= F_MODE;
        act_next(now); return; }
    if (a->a == A_RSK) {   /* RSK: ztraty zachytu nahledu z RAM po oknech */
        const uint32_t c = (uint32_t)a->c;
        if (!&lvfix_a3_stat || !&lvfix_a3_hist || !&lvfix_a3_ring) { t0_log("   RSK: lvfix bez A3 exportu => CHYBA\n"); step_bad |= F_MODE; act_next(now); return; }
        if (!c) { cr_snap(cr_s0, cr_h0); act_next(now); return; }
        if (c < 5u) {
            static uint32_t h1[32]; uint32_t s1[3]; cr_snap(s1, h1);
            const uint32_t fr = s1[0] - cr_s0[0], tl = s1[1] - cr_s0[1], ls = s1[2] - cr_s0[2], r100 = cr_rate100(tl + ls, fr);
            const int few = fr < CR_MINFR, bad = !few && r100 > CR_GATE100;
            cr_ag[c][0] += fr; cr_ag[c][1] += tl; cr_ag[c][2] += ls; cr_ag[c][3]++; cr_ag[c][4] += (uint32_t)bad;
            if (few) step_bad |= F_MODE; else if (bad) step_bad2 |= F2_RAMSK;
            t0_log("   RSK %s: snimku %d, tail %d lost %d = %d.%02d za min | START hak prum %d us, RD prum %d us po STOP, strida %d us => %s\n", cr_mn[c], (int)fr, (int)tl, (int)ls,
                   (int)(r100 / 100u), (int)(r100 % 100u), cr_mean(h1, cr_h0), cr_mean(h1 + 16, cr_h0 + 16), cr_alt(), few ? "MALO SNIMKU" : bad ? "CHYBA: nahled z RAM preskakuje" : "OK");   /* 10 konverzi = 10 argumentu */
            for (int g = 0; g < 2; g++) { uint32_t v[16]; for (int k = 0; k < 16; k++) v[k] = h1[16 * g + k] - cr_h0[16 * g + k];
                t0_log("   RSK %s: %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d\n", g ? "rd" : "in",
                       (int)v[0], (int)v[1], (int)v[2], (int)v[3], (int)v[4], (int)v[5], (int)v[6], (int)v[7], (int)v[8], (int)v[9], (int)v[10], (int)v[11], (int)v[12], (int)v[13], (int)v[14], (int)v[15]); }
            act_next(now); return; }
        uint32_t nb = 0, nw = 0;
        for (int m = 1; m < 5; m++) { const uint32_t *g = cr_ag[m], r = cr_rate100(g[1] + g[2], g[0]); nb += g[4]; nw += g[3];
            t0_log("   RSKS %s: %d.%02d za min (%d z %d sn.), oken %d, nad branou %d\n", cr_mn[m], (int)(r / 100u), (int)(r % 100u), (int)(g[1] + g[2]), (int)g[0], (int)g[3], (int)g[4]); }   /* 7 = 7 */
        t0_log("   VERDIKT RSK: oken %d, nad branou %d => %s\n", (int)nw, (int)nb, nw < 16u ? "MALO DAT" : nb ? "CHYBA: nahled z RAM preskakuje" : "OK");
        memset(cr_ag, 0, sizeof(cr_ag)); act_next(now); return;
    }
    if (a->a == A_A3) {   /* RA4: casova osa lvfix A3 (2.46) - c 0 vynulovat, 1 souhrn + poslednich 64 snimku */
        if (!&lvfix_a3_reset || !&lvfix_a3_stat || !&lvfix_a3_ring) { t0_log("   A3: lvfix bez A3 exportu => CHYBA\n"); step_bad |= F_MODE; act_next(now); return; }
        if (!a->c || a->c == 11) {   /* reset (11 = jen snimky za REC, po klipu zmrazeno) */
            lvfix_a3_reset(); if (&lvfix_og2pf_reset) lvfix_og2pf_reset(); if (&lvfix_og2c_reset) lvfix_og2c_reset();
            if (&lvfix_og2dbc[0]) for (int k = 0; k < 12; k++) lvfix_og2dbc[k] = 0;   /* D2 citace okna */
            if (a->c == 11 && &lvfix_a3_recmode) lvfix_a3_recmode(1);
            if (a->c == 11) sv_pend = 1;   /* SV1: dalsi souhrn = klip k pricteni */
            ra_lvwin = (a->c == 0);
            if (a->c == 0 && &lvfix_a3_recmode) lvfix_a3_recmode(0);   /* RA28: reset 0 = vsechny snimky (i LV) */
            t0_log("   A3 reset%s t=%d\n", a->c == 11 ? " (jen za REC)" : "", (int)now); act_next(now); return; }
        if (a->c == 42 || a->c == 43) {   /* RA31: paka lvfix_a3d */
            if (!&lvfix_a3d) { t0_log("   A3: lvfix bez paky lvfix_a3d => CHYBA\n"); step_bad |= F_MODE; act_next(now); return; }
            lvfix_a3d = (uint32_t)(a->c - 42); t0_log("   A3D paka rozpad startu RD po snimcich := %d, readback %d\n", (int)(a->c - 42), (int)lvfix_a3d); act_next(now); return; }
        if (a->c == 4) {   /* RA6 / FR1: podminky - 2.46 23.976 a bezi 1x3 Full z RAM (RAW video ON, 14 b kontejner, LCD) */
            const uint32_t r6 = (uint32_t)shamem_read(0xC0F06804u);
            const int rv = menu_get_value_from_script("Movie", "RAW video");   /* FX977: RAW video OFF po prehravaci => nahled z RAM ani REC nebezi */
            t0_log("   RA6 podminky: 6804 %x (ceka 962011b = 2.46 23.976), video %d, RAW video %d (ceka 1), Full z RAM %d (ceka 1; crop_ram13_lv %d, ext %x, mlvl_bpp %d)\n",
                   (unsigned)r6, (int)video_mode_resolution, rv, t2_ram13(), &crop_ram13_lv ? crop_ram13_lv : -1, &lvfix_ext ? (unsigned)lvfix_ext : 0u, &mlvl_bpp ? mlvl_bpp() : -1);
            if (rv <= 0) { t0_abort("RAW video OFF", now); return; }
            if (r6 != 0x0962011Bu || video_mode_resolution != 0) { t0_abort("Need 1080p 23.976", now); return; }
            if (!t2_ram13()) { t0_abort("Full RAM not running", now); return; }
            act_next(now); return; }
        if (&lvfix_og2dbc[0]) { const volatile uint32_t *q = lvfix_og2dbc;   /* D2: kolik RD cetlo buffer, do ktereho ch4 uz psal dalsi snimek (sev nahore) */
            const uint32_t n = q[8] + q[9];
            t0_log("   D2 | zbroj fs0 %d LV %d | RD fs0 %d LV %d | fs0 ok %d zneplat %d | slurp skip %d nepouzit %d | RD konec ch4 v ctenem %d/%d (%d proc) radek max %d posl %d\n",
                   (int)q[0], (int)q[1], (int)q[2], (int)q[3], (int)q[4], (int)q[5], (int)q[6], (int)q[7], (int)q[8], (int)n, n ? (int)(100u * q[8] / n) : -1, (int)q[10], (int)q[11]); }   /* 13 konverzi = 13 argumentu (paka D2 = konstanta v lvfix od fx1017) */
        uint32_t s[20]; lvfix_a3_stat(s);
        t0_log("   A3SUM STOP %d: ok %d, mene radku %d, ch4 stoji %d, neplatne %d, radky %d-%d | slurp %d: %d-%d us, ch4 bezi %d, SLW abort %d | dokonceni %d, do 1,5 ms %d, pred slurpem %d | zbrojeni pri STOP %d (po abortu %d), nelze %d, slurp ML vynechan %d\n",
               (int)s[0], (int)s[1], (int)s[2], (int)s[3], (int)s[4], (int)s[14], (int)s[15], (int)s[5], (int)s[6], (int)s[7], (int)s[8], (int)s[11], (int)s[9], (int)s[10], (int)s[12],
               (int)s[16], (int)s[17], (int)s[18], (int)s[19]);
        if (&lvfix_a3_hist) {   /* RA7: histogramy pres vsechny snimky od resetu */
            static uint32_t hh[48]; lvfix_a3_hist(hh);
            for (int g = 0; g < 3; g++) { const uint32_t *v = hh + 16 * g;
                t0_log("   A3H %s: %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d\n", g == 0 ? "in" : g == 1 ? "rd" : "rd_vypadek",
                       (int)v[0], (int)v[1], (int)v[2], (int)v[3], (int)v[4], (int)v[5], (int)v[6], (int)v[7], (int)v[8], (int)v[9], (int)v[10], (int)v[11], (int)v[12], (int)v[13], (int)v[14], (int)v[15]); }
            t0_log("   A3H biny 75 us od 2000 us po STOP (0 = pod 2075, 15 = od 3125); rd_vypadek = RD start snimku, jehoz zachyt (nase zbrojeni) pri dalsim STOP jeste bezel\n");
        }
        if (&lvfix_og12_stat) { static uint32_t q12[78], s13[2]; lvfix_og12_stat(q12);   /* START list x ztrata; souhrn ztraty pres okna LV (RA38) */
            for (int g = 0; g < 2; g++) { const uint32_t *v = q12 + 45 + 16 * g;   /* RA36: cas START listu po x1 STOP x ztrata */
                t0_log("   OG12S %s: %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d\n", g == 0 ? "start list" : "ztrata",
                       (int)v[0], (int)v[1], (int)v[2], (int)v[3], (int)v[4], (int)v[5], (int)v[6], (int)v[7], (int)v[8], (int)v[9], (int)v[10], (int)v[11], (int)v[12], (int)v[13], (int)v[14], (int)v[15]); }
            t0_log("   OG12S biny 50 us od 2400 us po STOP (0 = pod 2450, 15 = od 3150); start list = Canon START list FF95C2F8, ztrata = zachyt pri dalsim STOP jeste bezel\n");
            if (&lvfix_og14_stat) { uint32_t q14[10]; lvfix_og14_stat(q14);   /* PACK32 v nasem START haku */
                t0_log("   OG14PK PACK32 drive %d, START list nahrazen %d, nenahrazen %d, bez START listu %d, chyba kopie %d | zapis po STOP prum %d max %d us | stin 08090 pred %x, tap C0F37014 %x\n",
                       (int)q14[0], (int)q14[1], (int)q14[2], (int)q14[7], (int)q14[8], q14[0] ? (int)(q14[3] / q14[0]) : -1, (int)q14[4], (int)q14[6], (int)q14[5]); }   /* 9 konverzi = 9 argumentu */
            if (ra_lvwin) { s13[0] += q12[8] + q12[10]; s13[1] += q12[9] + q12[11]; }   /* RA38: okna LV (A_A3 0), vcas + pozdni */
            {   const uint32_t T = s13[0], Lz = s13[1];
                const char *v14 = T < 600u ? "MALO DAT (< 600 snimku)" : (500u * Lz <= T) ? "CISTY (<= 0,2 proc)" : (100u * Lz <= 3u * T) ? "ZTRATA 0,2-3 proc" : "ZTRATA > 3 proc";
                t0_log("   OG14 SOUHRN okna LV: ztrata %d z %d | VERDIKT %s\n", (int)Lz, (int)T, v14); }   /* 3 konverze = 3 argumenty */
            t0_log("   OG12D rozhodnuti RD %d, pozdnich (>= 2750 us) %d | ztrata: vcas %d z %d, pozdni %d z %d\n",
                   (int)q12[0], (int)q12[1], (int)q12[9], (int)q12[8], (int)q12[11], (int)q12[10]);   /* 6 konverzi = 6 argumentu */
        }
        if (&lvfix_og2pf_stat) { uint32_t pf[10]; lvfix_og2pf_stat(pf);
            t0_log("   OG2PF STOPu %d, okno aktivni %d (za REC %d) | engio filtrovano %d (za REC %d) propusteno %d | edo filtrovano %d | rov listu filtrovano %d | konec okna C0F42000=1 %d, stavem %d\n",
                   (int)pf[7], (int)pf[0], (int)pf[8], (int)pf[1], (int)pf[9], (int)pf[2], (int)pf[3], (int)pf[4], (int)pf[5], (int)pf[6]); }
        if (&lvfix_a3_rec) { uint32_t q[12]; lvfix_a3_rec(q);   /* RA8: za REC */
            t0_log("   A3R STOPu za REC %d (ch4 bezi %d) | ES246 STOPu %d: zbrojeno %d, roztrzeny zaznam %d, dobehl ve wait %d, abort selhal %d, bez vsync %d, nd 0 %d, 0 B %d | max zbrojeni %d us\n",
                   (int)q[9], (int)q[10], (int)q[0], (int)q[1], (int)q[2], (int)q[3], (int)q[4], (int)q[5], (int)q[6], (int)q[7], (int)q[8]); }
        if (&lvfix_og5_last) { uint32_t q[12]; lvfix_og5_last(q);   /* RA8: nahled z RAM za posledni klip */
            t0_log("   OG5 posledni klip: STOPu za REC %d, RD dokonceno %d, zruseno deadline %d, bez RD %d | RD max %d us, T_c max %d us, deadline %d us | konec relace za klipu %x | og2_st %d\n",
                   (int)q[0], (int)q[1], (int)q[2], (int)q[3], (int)q[4], (int)q[5], (int)q[6], (unsigned)q[7], (int)q[11]); }
        if (&lvfix_og5sv) { uint32_t q[12]; lvfix_og5sv(q);   /* SV2: sev za REC = RD stred zrusen uvnitr obrazu (rezerva 1,5 ms = konstanta od FX1022) */
            t0_log("   OG5SV klip: RD stred ukonceno %d, dobehlo %d, zruseno v cernem ocasu %d, zruseno V OBRAZE (sev) %d, pred obrazem %d | neprectenych radku obrazu max %d prum %d posl %d (z 780) | min radku ocasu pri zruseni %d (pod 32: %d) | nejpomalejsi RD %d us / 1000 r. | slurp do cteneho %d\n",
                   (int)q[0], (int)q[1], (int)q[2], (int)q[3], (int)q[4], (int)q[5], q[3] ? (int)(q[6] / q[3]) : 0, (int)q[7], q[8] == 0xFFFFFFFFu ? -1 : (int)q[8], (int)q[10], (int)q[11], (int)q[9]);   /* 12 konverzi = 12 argumentu */
            if (sv_pend) { sv_pend = 0; sv_s[0] += q[0]; sv_s[1] += q[3]; if (q[5] > sv_s[2]) sv_s[2] = q[5]; sv_s[3]++; }   /* SV3: CHYBA F2_SEV az v A_CHECK (kazdy klip 2.46 z RAM) */
            {   const char *v = sv_s[0] < 150u ? "MALO DAT (< 150 snimku)" : sv_s[1] == 0u ? "BEZ SEVU" : (100u * sv_s[1] <= sv_s[0]) ? "SEV <= 1 proc" : "SEV TRVA";
                t0_log("   OG5SV SOUHRN: klipu %d, sev %d z %d snimku (max %d r.) | VERDIKT %s\n", (int)sv_s[3], (int)sv_s[1], (int)sv_s[0], (int)sv_s[2], v); } }   /* 5 konverzi = 5 argumentu */
        if (&lvfix_og5rs_stat) { static uint32_t q[71]; lvfix_og5rs_stat(q);   /* RA15 */
            t0_log("   OG5RS paka %d: cekani na START list %d, casovac pri START listu %d, zahozeno (STOP / stary) %d, chyba casovace %d | OG5RV paka %d: start RD u VD listu %d\n", (int)q[4], (int)q[0], (int)q[1], (int)q[2], (int)q[3], (int)q[9], (int)q[8]);
            t0_log("   OG6RW paka %d: rewind ch13/14 u deadline %d (selhal %d, max %d us), rewind pri SSLT stop za REC %d\n", (int)q[14], (int)q[10], (int)q[11], (int)q[12], (int)q[13]);
            t0_log("   OG7ED paka %d: SetEDmac RD odlozen v START haku %d, nastaven pri startu RD %d, prepsan nepouzit %d\n", (int)q[18], (int)q[15], (int)q[16], (int)q[17]);
            t0_log("   OG8C4 paka %d: ch4 nastaveno kopii %d, z toho s prepisem registru %d (maska %d), max %d us\n", (int)q[23], (int)q[19], (int)q[20], (int)q[21], (int)q[22]);
            t0_log("   OG8C4 prepisy registru ch4: 0C %d 10 %d 14 %d 18 %d 1C %d 20 %d 24 %d 28 %d | 04 flags %d | 5010 conn %d\n", (int)q[24], (int)q[25], (int)q[26], (int)q[27], (int)q[28], (int)q[29], (int)q[30], (int)q[31], (int)q[32], (int)q[33]);
            t0_log("   OG9PF paka %d: engio za REC hned zpet %d, propusteno %d\n", (int)q[36], (int)q[34], (int)q[35]);
            t0_log("   OG11LR paka %d: prehrano %d snimku, spocteno %d, spocteno != tabulka %d, preteceni %d, nova tabulka %d, zapisu v tabulce %d\n", (int)q[61], (int)q[62], (int)q[63], (int)q[64], (int)q[65], (int)q[66], (int)q[67]);
        }
        if (&lvfix_og5_x) { uint32_t q[22]; lvfix_og5_x(q);   /* RA9: rezervace RD -> komprese za posledni klip */
            t0_log("   OG5X rezervaci %d | pri STOP komprese bezela %d, cekala %d | uvolneno koncem RD %d, deadline %d | bez cekani %d, cekani %d (sum %d us, max %d us) | min rezerva TTL konec -> STOP %d us (komprese %d) | ch4 bezi pri STOP %d | RD vynechan e11 %d, latch bez a1 %d, KDEF %d, RD startu %d\n",
                   (int)q[0], (int)q[1], (int)q[2], (int)q[3], (int)q[4], (int)q[5], (int)q[6], (int)q[7], (int)q[8], (int)q[9], (int)q[10], (int)q[11], (int)q[12], (int)q[13], (int)q[14], (int)q[15]);   /* 16 konverzi = 16 argumentu */
            t0_log("   OG5T paka cekani do deadline %d: konec cekani timeoutem semaforu %d (z toho pred deadline %d) | HP deadline nenastaven %d\n", (int)q[21], (int)q[18], (int)q[19], (int)q[20]); }   /* 4 konverze = 4 argumenty */
        if (&lvfix_og5_hist) { static uint32_t hq[32]; lvfix_og5_hist(hq);
            for (int g = 0; g < 2; g++) { const uint32_t *v = hq + 16 * g;
                t0_log("   OG5H %s: %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d\n", g == 0 ? "tc" : "ts",
                       (int)v[0], (int)v[1], (int)v[2], (int)v[3], (int)v[4], (int)v[5], (int)v[6], (int)v[7], (int)v[8], (int)v[9], (int)v[10], (int)v[11], (int)v[12], (int)v[13], (int)v[14], (int)v[15]); }
            t0_log("   OG5H biny 1 ms: tc = T_c komprese od 18 ms (0 = pod 19, 15 = od 33); ts = start komprese po STOP jejiho snimku (0 = pod 1 ms, 15 = od 15 ms)\n"); }
        if (&lvfix_og2c_stat) { uint32_t q[8]; lvfix_og2c_stat(q);   /* RA8: stred obrazu */
            t0_log("   OG2C RD stred start %d, dokonceno %d, bez dokonceni %d | pojistka %d, ocas cerny %d | readback 0C %x 10 %x 14 %x 24 %x\n",
                   (int)q[0], (int)q[1], (int)q[2], (int)(q[3] & 1u), (int)(q[3] >> 1), (unsigned)q[4], (unsigned)q[5], (unsigned)q[6], (unsigned)q[7]); }
        const uint32_t n = lvfix_a3_ring(a3_rg), m = n < 64u ? n : 64u;
        t0_log("   A3 legenda: r0 radky ch4 pri STOP (-1 = stoji) | in nas START hak, rd RD start-konec | sl slurp ML, r radky pri nem | c 1. dokonceni ch4, n pocet | fl 1 bezi STOP, 2 bezi slurp, 4 SLW abort, 8 RAM, 16 FIRE, 32 nase zbrojeni pri STOP, 64 abort pri STOP, 128 za REC; casy us po STOP, -1 = nebylo\n");
        for (uint32_t j = n - m; j < n; j++) {
            const uint16_t *q = &a3_rg[(j % 64u) * 8u];
            t0_log("   A3 %d: r0 %d | in %d rd %d-%d | sl %d r %d | c %d n %d | fl %d\n", (int)j, A3V(q[0]), A3V(q[2]), A3V(q[3]), A3V(q[4]), A3V(q[5]), A3V(q[1]), A3V(q[6]), (int)(q[7] >> 8), (int)(q[7] & 0xFFu));
        }
        if (&lvfix_a3d_ring && &lvfix_a3d && lvfix_a3d) {   /* RA31: rozpad startu RD (us po x1 STOP; -1 = nebylo) */
            lvfix_a3d_ring(a3d_rg);
            t0_log("   A3D legenda: e11 = retez RD nazbrojen (START hak), t1 = 1. tik e11, r13 = tik, ktery videl Canon ch13 (pak start RD), gap = nejdelsi mezera mezi tiky (nominal 50)\n");
            for (uint32_t j = n - m; j < n; j++) { const uint16_t *q = &a3d_rg[(j % 64u) * 4u];
                t0_log("   A3D %d: e11 %d t1 %d r13 %d gap %d\n", (int)j, A3V(q[0]), A3V(q[1]), A3V(q[2]), A3V(q[3])); }
        }
        act_next(now); return;
    }
    if (a->a == A_R59) {   /* HFRC: diag lvfix_r59_on (readback); RS7 radek okna = rozdil od zacatku casti / posledniho vypisu */
        const int g0 = &lvfix_r59_on ? lvfix_r59_on : -1;
        if (&lvfix_r59_on) { lvfix_r59_on = (int)a->c; hfrc_used = 1; }
        if (&crop_rs7[0]) for (int k = 0; k < 7; k++) rs0[k] = crop_rs7[k];
        const int g1 = &lvfix_r59_on ? lvfix_r59_on : -1;
        t0_log("   HFRC lvfix_r59_on: %d -> %d (chci %d)%s\n", g0, g1, (int)a->c, g1 == (int)a->c ? "" : " ⇒ NEPRESLO (krok CHYBA)");   /* 3 %d + 1 %s */
        if (g1 != (int)a->c) step_bad |= F_MODE;
        act_next(now); return;
    }
    if (a->a == A_HP1 || a->a == A_LVRS) pp_hp1 = 1;   /* HP4: + LV krok se sondami (FH1 rozdily v okne PIPE2) */   /* PIPE2 (FX814): okno tohoto kroku je rameno HP1; RS0 (FX827): i restarty LV bez paky (A_LVRS jen v casti 24) */
    if (a->a == A_HP1) {   /* HP1 (28.11.): paka lvfix_hp1_on — rameno ABAB 50 fps (A 0 = nahled Canon, B 1 = HP1); plati od dalsiho initu LV (dalsi akce kroku = restart)
                            * — pred restartem cekat, az lvfix spocita cil a pripravi te2 (2,4) (lvfix_hp1_want == lvfix_hp1_te2; >= 150 ms, strop 1,5 s), jinak by crop_rec necekal */
        static uint32_t t1 = 0; static int g0 = -1;
        if (!t1) {
            g0 = &lvfix_hp1_on ? lvfix_hp1_on : -1;
            if (!hp1_used && g0 >= 0) hp1_orig = g0;   /* FX850: vychozi produktu 1 ⇒ na konci vratit puvodni hodnotu (ne 0) */
            if (a->c) hp1_bn++;
            if (&lvfix_hp1_on) { lvfix_hp1_on = (int)a->c; hp1_used = 1; hp1_ever = 1; }
            hp1_arm = (int)a->c; t1 = now | 1u;
            if (!a->c && hp1_rec_block) { hp1_rec_block = 0; t0_log("   OCHRANA RADKU uvolnena: navrat ramene A (restart LV nasleduje)\n"); }
            return;
        }
        const int rdy = &lvfix_hp1_want && &lvfix_hp1_te2 && lvfix_hp1_want == lvfix_hp1_te2;
        const int32_t dt = (int32_t)(now - t1);
        if (!(rdy && dt >= 150) && dt < 1500) return;
        t1 = 0;
        const int g1 = &lvfix_hp1_on ? lvfix_hp1_on : -1;
        t0_log("   HP1 paka lvfix_hp1_on: %d -> %d (chci %d, rameno %s)%s | cil %x te2 %x po %d ms%s\n", g0, g1, (int)a->c, a->c ? "B" : "A", g1 == (int)a->c ? "" : " ⇒ NEPRESLO (krok CHYBA)",
               &lvfix_hp1_want ? (unsigned)lvfix_hp1_want : 0u, &lvfix_hp1_te2 ? (unsigned)lvfix_hp1_te2 : 0u, (int)dt, rdy ? "" : " (te2 NEPRIPRAVEN — rameno bez sady)");
        t0_log("   HP1 sada (HP4): token %x, 08184 sady %x (blok B c. %d; F2 + R-B konstanty)\n", &lvfix_hp1[0] ? (unsigned)lvfix_hp1[42] : 0u, (unsigned)hp1_p84x(), hp1_bn);   /* 3 konverze = 3 argumenty */
        if (g1 != (int)a->c) step_bad |= F_MODE;
        act_next(now); return;
    }
    if (a->a == A_HP1S) {   /* A_HP1S = stav HP1 po restartu ramena (stin / slot / init OK) + konec path logu ⇒ LVMnn.TXT (zapis v rl_task lvfix, mimo REC) */
        static uint32_t t1 = 0; static int pl_no = 0;   /* RS0 (FX827): pl_no = A_HP1S bez beziciho path logu (B2 zapnuti BEZ path logu) */
        if (!t1) { hp1_clip_log("po restartu"); pl_no = m15_t2(-1) == 0; m15_t2(0); t1 = now | 1u; return; }   /* UK863: start path logu (A_CPL, bez kroku) odlozen */
        const int done = m15_t2(-1) <= 0;
        const int32_t dt = (int32_t)(now - t1);
        if (!done && dt < 3000) return;
        t1 = 0;
        m15_t2_log(0, done, (int)dt);
        if (pl_no) t0_log("   Canon path log v tomto kroku NEBEZEL (RS0: restart bez path logu) - zapisu / soubor vyse jsou z predchoziho path logu\n");
        act_next(now); return;
    }
    if (a->a == A_LVRS) {   /* FX803/FX804: plny restart LV jako zavreni menu Crop mood (crop_rec cm_lv_apply: uilock, PauseLiveView, ResumeLiveView); EEKO znovu
                            * nacte te2 (gmtStop / gmtStart) — zoom bounce ne. FX804 [M FX803 2x]: pri pauze se akce v dalsich ticich
                            * nevola ⇒ Resume ani odemceni neprislo (tlacitka mrtva, „neni LiveView 20 s“) ⇒ Pause, 600 ms, Resume a odemceni v JEDNOM volani
                            * (rl_task blokovan ~1-2 s jako ZB4); dalsi ticky jen cekaji na bezici LV. Po vypinaci nic (pravidlo 1). */
        static uint32_t ph = 0, tr = 0;
        const int pwr = (&lvfix_pwr_ev && lvfix_pwr_ev) || ml_shutdown_requested;
        if (ph == 0) {
            if (pwr || !lv || RECORDING) { t0_log("   restart LV (Pause/Resume): NELZE (lv %d, REC %d, vypinac %d)\n", lv ? 1 : 0, RECORDING ? 1 : 0, pwr ? 1 : 0); step_bad |= F_MODE; act_next(now); return; }
            bl2_mark('r'); gui_uilock(UILOCK_EVERYTHING); PauseLiveView();
            msleep(600);
            if ((&lvfix_pwr_ev && lvfix_pwr_ev) || ml_shutdown_requested) return;   /* vypinac behem pauzy: nic dalsiho */
            ResumeLiveView(); gui_uilock(UILOCK_NONE);
            tr = (uint32_t)get_ms_clock() | 1u; ph = 1; return;
        }
        const int up = lv && !LV_PAUSED;
        if (!pwr && (!up || (int32_t)(now - tr) < 700) && (int32_t)(now - tr) < 4000) return;
        t0_log("   restart LV (Pause/Resume jako zavreni menu): LV %s za %d ms, 6804 %x, ds %d\n", up ? "bezi" : "NEBEZI", (int)(now - tr), (unsigned)shamem_read(0xC0F06804u), lv_dispsize);
        if (!up) step_bad |= F_MODE;
        ph = 0; act_next(now); return;
    }
    if (a->a == A_DISO) {   /* T2F S4: Dual ISO jako menu (plati hned — dual_iso.mo, bez restartu LV); readback ⇒ jinak CHYBA kroku */
        const int u = diso_get();
        if (u >= 0 && diso_user == -2) diso_user = u;
        const int r = u < 0 ? -1 : crop_qm_diso((int)a->c);
        diso_on = r > 0;
        static const char *const dn[3] = { "OFF", "Clean preview", "Always dual" };
        t0_log("   Dual ISO := %d (%s), predtim %d, readback %d%s | usera %d (vrati se na konci) | crop_rec dual seen %d, listu jedno ISO %d, dual %d\n", (int)a->c, (unsigned)a->c < 3u ? dn[a->c] : "?", u, r,
               r == (int)a->c ? "" : " ⇒ NEPRESLO (krok CHYBA)", diso_user, &crop_diso_seen ? crop_diso_seen : -1, &crop_diso_n1 ? crop_diso_n1 : -1, &crop_diso_nd ? crop_diso_nd : -1);
        if (r != (int)a->c) step_bad |= F_MODE;
        act_next(now); return; }
    if (a->a == A_DRISO) {   /* DIS4 (26.11., All fx745 [M]): Recovery ISO usera 1600 = Canon ISO 1600 ⇒ CMOS[0] 0x443 (iso1 = iso2), dual +0 za REC, MLV DISO 1 4 ⇒ blok prosel naprazdno.
                              * Test si nastavi vlastni Recovery ISO 3 EV od analogoveho Canon ISO (index 0..6 = ISO 100..6400; <= 800 nahoru, jinak dolu); c 0 = volba usera zpet. */
        if (!a->c) { const int had = diso_riso_have, u = diso_riso_user; diso_riso_restore();
            t0_log("   Dual ISO Recovery ISO: volba usera zpet %d%s (menu ted %d)\n", had ? u : -99, had ? "" : " (test nemenil)", menu_get_value_from_script("Dual ISO", "Recovery ISO"));
            act_next(now); return; }
        const int cur = menu_get_value_from_script("Dual ISO", "Recovery ISO"), ar = (int)lens_info.iso_analog_raw, ci = (ar - 72) / 8;
        const int t = (ar < 72 || ci > 8) ? -99 : ci <= 3 ? ci + 3 : ci - 3;   /* -99 = Canon ISO Auto / mimo rozsah (dual ISO potrebuje rucni ISO); RD3: ci 7–8 (12800 / 25600) ⇒ 1600 / 3200 (FX1056 [M] -99 pri 12800) */
        int ok = 0;
        if (t != -99 && cur >= -12 && cur <= 6) { if (!diso_riso_have) { diso_riso_user = cur; diso_riso_have = 1; } ok = menu_set_value_from_script("Dual ISO", "Recovery ISO", t) == 1; }
        const int rb = menu_get_value_from_script("Dual ISO", "Recovery ISO");
        t0_log("   Dual ISO Recovery ISO (test) := %d (ISO %d), Canon ISO analog raw %d (ISO %d), predtim %d, readback %d | usera %d (vrati se na konci)%s\n", t, t >= 0 ? 100 << t : -1,
               ar, ci >= 0 && ci <= 8 ? 100 << ci : -1, cur, rb, diso_riso_have ? diso_riso_user : -99, ok && rb == t ? "" : " ⇒ NEPRESLO (krok CHYBA: Canon ISO Auto / Recovery ISO nenalezeno)");
        if (!ok || rb != t) step_bad |= F_MODE;
        act_next(now); return; }
    if (a->a == A_HDMI) {   /* T2F S5: HDMI preview jako menu (Display > External monitor); plati od dalsiho startu LV (lvfix h2_tick) — proto vzdy pred zmenou rezimu */
        static const char *const hn[3] = { "Native", "Same as LCD", "Fill width" };
        const int u = hd_get(); int want = (int)a->c, ok;
        if (u >= 0 && hd_user == -2) hd_user = u;
        if (a->c < 0) { want = hd_user >= 0 ? hd_user : u; hd_restore(); ok = want >= 0; }
        else ok = menu_set_value_from_script("External monitor", "HDMI preview", want) == 1;
        const int rb = hd_get(), rc = &crop_mood_hdmi2 ? crop_mood_hdmi2() : -1, good = ok && rb == want && (rc < 0 || rc == want);
        t0_log("   HDMI preview := %d (%s)%s, predtim %d, readback menu %d crop_rec %d%s | usera %d | hdmi_code %d\n", want, (unsigned)want < 3u ? hn[want] : "?", a->c < 0 ? " = volba usera zpet" : "",
               u, rb, rc, good ? "" : " ⇒ NEPRESLO (krok CHYBA)", hd_user, hdmi_code);
        if (!good) step_bad |= F_MODE;
        act_next(now); return; }
    if (a->a == A_BLK) { t0_log("   blok %s: %s\n", blk_nm((int)a->c & ~1), (a->c & 1) ? "zacatek (podminka splnena)" : "konec"); act_next(now); return; }   /* T2F S4/S5 */
    if (a->a == A_IFOK) { act_next(now); return; }   /* A_IFOK: jen podminka pri startu kroku */
    if (a->a == A_ZBP || a->a == A_ZBG || a->a == A_ZBS) { zbs_act(a, now); return; }   /* ZBS (zbs_act u zbs_tick) */
    if (a->a == A_ARM) { t40_arm = 0; t40_lbl = "stres 8 b (K4)"; act_next(now); return; }   /* 40p stres: zapne souhrn casti */
    if (a->a == A_MENU || a->a == A_PSM) {   /* CMPEND1: A_PSM = totez menu + pm_tick (bez crop_rec tapi CHYBA) */
        pm_ph = a->a == A_PSM; pm_c = (int)a->c; memset(pm_r, 0, sizeof(pm_r));
        if (pm_ph && !CT) { step_bad |= F_MODE; pm_ph = 0; }
        mn_cm = a->a == A_MENU && CT ? (a->c == 1 ? 1 : a->c == 2 ? 3 : a->c == 3 ? 5 : 0) : 0; mn_pd0 = mn_pd1 = -1; mn_s[0] = mn_s[1] = mn_s[2] = mn_w = mn_rr = 0;   /* PR1: c 1 = zmena rezimu jako user (SET na Crop mood v otevrenem menu); RC6A: 2 = volba a zavrit */
        t0_log(mn_cm == 5 ? "   ML menu otevrit + volba + SET v podmenu Crop mood (0,8 s) + Trash 8 s\n" : mn_cm == 1 ? "   ML menu otevrit + SET na Crop mood (0,8 s) + Trash po 5 s\n" : mn_cm ? "   ML menu otevrit + volba (0,8 s) + Trash po 2,5 s\n" : "   ML menu otevrit (2,5 s) + zavrit\n"); mn_tr = 0; bl2_mark('o'); gui_open_menu(); go(ST_MENU, now); return; }
    if (seg_n >= 3) { t0_log("   (vic nez 3 useky v kroku — konec kroku)\n"); step_finish(0); next_step(now); return; }
    int k = seg_n, idx = -1;
    if (a->a == A_PLAYNEW) {
        T->clips(); struct lvplay_tclip c;
        if (!T->clip(0, &c) || !strcmp(c.name, rec_prev)) { step_bad |= F_NOCLIP; t0_log("   novy klip nevznikl (nejnovejsi %s)\n", c.name); act_next(now); return; }
        seg_clip[k] = c; idx = 0;
        {   const act_t *nx = act_i < 3 ? &SC[sc].st[step_i].act[act_i + 1] : 0;   /* T2v16: cil skoku za proudu (relativni index) ted — za sezeni tapi clip() vraci 0 */
            goto_idx = 0; if (nx && nx->a == A_GOTO && nx->c < 0 && T->clip(-(int)nx->c, &goto_clip)) goto_idx = (uint32_t)(-(int)nx->c); }
    } else if (a->a == A_GOTO && a->c < 0) {
        if (!goto_idx || goto_idx != (uint32_t)(-(int)a->c)) { step_bad |= F_NOCLIP; t0_log("   skok: klip %d v seznamu neni\n", -(int)a->c); act_next(now); return; }
        idx = (int)goto_idx; seg_clip[k] = goto_clip;
    } else {
        idx = T->find(cat_name_clip[(int)a->c]); seg_clip[k] = cat_info[(int)a->c];
        if (idx < 0) { step_bad |= F_NOCLIP; t0_log("   klip %s uz neni na karte\n", cat_name_clip[(int)a->c]); act_next(now); return; }
    }
    seg_i = k; seg_n = k + 1; seg_bad[k] = 0; seg_want = idx; seg_line[k][0] = 0; seg_px = a->a == A_PLAYNEW ? (int)a->c : 0;   /* P5X0 */
    t0_log("   %s %s %s\n", a->a == A_GOTO ? "prepnout na" : "prehrat", SEG[k], seg_clip[k].name);
    if (a->a == A_GOTO) T->goto_clip(idx);
    else if (bl2_mark('p'), !T->play(idx)) { struct lvplay_tstat s; T->stat(&s); t0_log("   play(%d) odmitnuto: %s\n", idx, s.why); }
    go(ST_WAIT_STREAM, now);
}

static void osd_draw(uint32_t now)   /* T2v11 */
{
    if (!osd_t0 || (osd_end && now - osd_end > 60000u)) return;
    if ((&lvfix_pwr_ev && lvfix_pwr_ev) || !lv || gui_menu_shown() || !display_is_on()) {   /* T2v18: citace proc se nekreslilo (30.10.) */
        if (&lvfix_pwr_ev && lvfix_pwr_ev) osd_sk[0]++; else if (!lv) osd_sk[1]++; else if (gui_menu_shown()) osd_sk[2]++; else osd_sk[3]++;
        return; }
    if (RECORDING) { osd_sk[4]++; return; }   /* T2v19: za REC se nekresli (kresleni BMP za REC = ASSERT PL61 u x5at_osd) */
    static char l1[80], l2[80], p1[80], p2[80]; static uint32_t t_last = 0;
    if (osd_end) { snprintf(l1, sizeof(l1), "%s", osd_msg); l2[0] = 0; }
    else if (st == ST_FIN) { snprintf(l1, sizeof(l1), "%s finishing: waiting for the LCD check result", SC[sc].tag); l2[0] = 0; }   /* T2v16 */
    else {
        const uint32_t s = (now - osd_t0) / 1000u;
        static char rs[24], md[32];
        const int recording = (st == ST_REC_ON || st == ST_REC_RUN || st == ST_REC_OFF);
        if (!rec_tot) rs[0] = 0;
        else if (recording) snprintf(rs, sizeof(rs), "REC %d/%d now", rec_no, rec_tot);
        else if (rec_no < rec_tot) snprintf(rs, sizeof(rs), "next REC %d/%d", rec_no + 1, rec_tot);
        else snprintf(rs, sizeof(rs), "REC %d/%d done", rec_no, rec_tot);
        static char ph[16]; ph[0] = 0; if (sc == 2 && ch_i >= 0) snprintf(ph, sizeof(ph), " All %d/%d", ch_i + 1, CH_N);   /* OSD1 (12.11.) — faze behu All */
        static char fl[24];   /* OSD2 (13.11.): pocet CHYB za behu; Half switch fast i pocet zamrzu */
        if (sc == 2 && t2_run == T2P_HZ2) snprintf(fl, sizeof(fl), "  frz %d cc %d fail %d", hz2_frz, hz2_ccmis, n_fail); else if (sc == 2 && T2P_IS_ZBS(t2_run)) snprintf(fl, sizeof(fl), "  b %d hyb %d fail %d", zs_bt, zs_ht, n_fail); else snprintf(fl, sizeof(fl), "  fail %d", n_fail);
        snprintf(l1, sizeof(l1), "%s%s step %d/%d  %s  %d:%02d%s", SC[sc].tag, ph, step_no(), t0_rounds * SC[sc].n, rs, (int)(s / 60u), (int)(s % 60u), fl);
        const char *nm = SC[sc].st[step_i].name; int i = 0;
        if (!strchr(nm, ':')) snprintf(md, sizeof(md), "%s", sc == 2 ? "back to start mode" : "");   /* T2v15b: dlouhy nazev se zkrati (FX341: 3x3 > 31 zn. ukazoval „back to start mode“) */
        else { for (; nm[i] && nm[i] != ':' && i < (int)sizeof(md) - 1; i++) md[i] = nm[i]; md[i] = 0; }
        const act_t *a = cur_act(); const char *an = "";
        if (st == ST_ARM || st == ST_SCAN) an = "starting";
        else if (a) an = recording ? "RECORDING" : a->a == A_REC ? "REC next" : a->a == A_RECFULL ? "REC next (until buffer full)" : a->a == A_MODE ? "switching mode" : a->a == A_LVMEAS ? "LV check"
                       : a->a == A_CHECK ? "checking clip" : a->a == A_MENU ? "ML menu" : a->a == A_BITS ? "bit depth" : a->a == A_PREV ? "preview" : a->a == A_HZW ? "watching LV start" : a->a == A_MHACK ? "more hacks" : a->a == A_DISO ? "dual ISO" : a->a == A_HDMI ? "HDMI preview" : a->a == A_BLK ? "block" : a->a == A_ZBS ? (zb_cr ? "bounce window" : "zoom bounce") : a->a == A_ZBG ? "ZBS arm" : a->a == A_ZBP ? "ZBS checks" : a->a == A_R59 ? "timing probe" : a->a == A_TKW ? "TK2 window" : a->a == A_HDOG ? "RAM preview arm" : a->a == A_PL7 ? "720p player" : a->a == A_GAL ? "gallery" : a->a == A_HP1 ? "HP1 preview arm" : a->a == A_HP1S ? "HP1 check" : a->a == A_LVRS ? "LV restart" : a->a == A_VMS ? "Canon size" : a->a == A_HD7 ? "HDMI 720p" : a->a == A_X5F ? "HDMI width arm" : a->a == A_PSM ? "Crop mood menu" : a->a == A_R13 ? "Full RAM check" : a->a == A_DFMT ? "data format" : a->a == A_ZM ? "zoom 10x and back" : a->a == A_MASH ? "button mash" : a->a == A_KEY ? "key press" : a->a == A_WAIT ? "watching transition" : "playback";
        snprintf(l2, sizeof(l2), "%s%s%s", md, md[0] ? " - " : "", an);
    }
    if (!strcmp(l1, p1) && !strcmp(l2, p2) && now - t_last < 1000u) return;
    const uint32_t f = FONT(FONT_MED, osd_col, COLOR_BLACK);
    static int w1 = 0, w2 = 0;   /* sirka minuleho textu ⇒ kratsi novy text: smazat jen zbytek vpravo (bez blikani) */
    const int n1 = bmp_string_width(f, l1), n2 = l2[0] ? bmp_string_width(f, l2) : 0;
    if (w1 > n1) bmp_fill(COLOR_BLACK, 10 + n1, OSD_Y, w1 - n1, OSD_LH);
    if (w2 > n2) bmp_fill(COLOR_BLACK, 10 + n2, OSD_Y + OSD_LH, w2 - n2, OSD_LH);
    if (!bmp_is_on()) { osd_bmpoff++; bmp_on(); }   /* T2v19: ML „Clear overlays“ (Overlay) / powersave vypne BMP vrstvu ⇒ OSD testu je neviditelny; behem testu ji zapnout */
    osd_n++; bmp_printf(f, 10, OSD_Y, "%s", l1);
    if (l2[0]) bmp_printf(f, 10, OSD_Y + OSD_LH, "%s", l2);
    w1 = n1; w2 = n2;
    snprintf(p1, sizeof(p1), "%s", l1); snprintf(p2, sizeof(p2), "%s", l2); t_last = now;
}

/* RR1 (FX591): zamek po REC — 1 radek RRS1 za epizodu do logu testu (RAM; na kartu jen t0_flush pres LF->fio_ok). Casy od konce REC (RRS_T0) v ms, −1 = nenastalo.
 * „kdyby r1 / r2“ = kdy by zamek uvolnil rezim 1 / 2 z clenu teze epizody (pasivne v kazdem rameni; bez krytu LV_SLOZENO). Kryt: od zacatku krytu. */
static int rrs_dt(const volatile uint32_t *r, int k) { return r[k] ? (int)(r[k] - r[RRS_T0]) : -1; }
static void rrs_log(uint32_t now)
{
    if (!&lvfix_rrs[0] || sc != 2) return;
    const volatile uint32_t *r = lvfix_rrs;
    if (!r[RRS_EP] || r[RRS_EP] == rrs_logged || !r[RRS_END]) return;
    if (!r[RRS_KMS] && r[RRS_END] != 3u && now - r[RRS_REL] < 21000u) return;   /* pockat na konec krytu po REC (strop 4–5 s po uvolneni) */
    rrs_logged = r[RRS_EP];
    const int st = rrs_dt(r, RRS_STOP), me = rrs_dt(r, RRS_MEM), l1 = rrs_dt(r, RRS_LV), ff = rrs_dt(r, RRS_FFAST), p0 = rrs_dt(r, RRS_PR0);
    const uint32_t ke = r[RRS_KEND];
    t0_log("   RRS1 ep %d raw %d | STOPPED +%d pamet +%d LV +%d FIRE rychle +%d PL68 hotovo +%d | uvolneno +%d konec %d duvod posl %x mlv %x | kryt od +%d %d ms, zive +%d, vlastnik +%d, konec %s, klaves %d | stropu %d spolknuto %d\n",
           (int)r[RRS_EP], (int)r[RRS_RAW], st, me, l1, ff, p0, rrs_dt(r, RRS_REL), (int)r[RRS_END], (unsigned)r[RRS_WHY], (unsigned)r[RRS_MST],
           rrs_dt(r, RRS_KT0), (int)r[RRS_KMS], r[RRS_KZIV] ? (int)r[RRS_KZIV] : -1, r[RRS_KTOK] ? (int)r[RRS_KTOK] : -1,
           ke == 'L' ? "LV" : ke == 'C' ? "CAP" : ke == 'R' ? "REC" : ke == 'M' ? "MENU" : ke ? "jiny" : "-", (int)r[RRS_KKEYS], (int)r[RRS_NCAP], (int)r[RRS_NEAT]);
}
/* T2F S3 (24.11.2026, audit B G6): x5 HYBRID po zoom bounce — property x1 (lv_dispsize 1), senzor nativ x5
 * (6804 0x0566xxxx); dalsi bounce ho neopravi [M FX721 krok 233, FX707 krok 168]. Hlidani v klidovych stavech testu (okno LV, cekani na pripraveny prehravac,
 * pauza po zmene bitu, konec sezeni prehravace) = po kazdem A_MODE / A_PLAYNEW / REC (restart LV); prechodne vzorky uprostred bounce (FX714 / FX717 / FX719,
 * krok OK) ⇒ jen trvale >= X5H_MS. Pak radek X5 HYBRID (6804, ds, zdroj posledniho bounce) a STOP casti s vlastnim verdiktem „ZNAMY PROBLEM“ (oddelene od CHYB —
 * brana / check_t2_final.py vi, ze nejde o regresi). Zadny automaticky zasah (pravidlo: nejdriv prirozena osa jevu). Jen cteni (shamem_read, citace lvfix / crop_rec). */
/* stav S3: deklarace u S2 (t0_final je pred t0_tick) */
static const char *const x5h_nm[4] = { "lvfix LVG (arbitr reinitu: start / po REC / prehravac / test)", "lvfix LAD", "lvfix LAD-OFF", "crop_rec ZB (zoom bounce Crop mood)" };
static void x5h_cnt(uint32_t *v)
{
    v[0] = &lvfix_tev[0] ? lvfix_tev[LT_LVG] : 0u; v[1] = &lvfix_tev[0] ? lvfix_tev[LT_LAD] : 0u; v[2] = &lvfix_tev[0] ? lvfix_tev[LT_OFF] : 0u; v[3] = &crop_zb[0] ? crop_zb[0] : 0u;
}
static void x5h_init(void) { x5h_t0 = 0; x5h_tr = 0; x5h_cnt(x5h_v); for (int k = 0; k < 4; k++) x5h_tc[k] = 0; }
static int x5h_tick(uint32_t now)   /* 1 = x5 hybrid nalezen, cast zastavena */
{
    {   uint32_t v[4]; x5h_cnt(v); for (int k = 0; k < 4; k++) if (v[k] != x5h_v[k]) { x5h_v[k] = v[k]; x5h_tc[k] = now | 1u; } }
    const int calm = st == ST_MEAS || st == ST_IDLE_WAIT || st == ST_BITS || st == ST_WAIT_END;
    const uint32_t r = lv ? (uint32_t)shamem_read(0xC0F06804u) : 0u;
    if (!(calm && lv && !RECORDING && lv_dispsize == 1 && (r >> 16) == 0x566u)) { if (x5h_t0) x5h_tr++; x5h_t0 = 0; return 0; }
    if (!x5h_t0) { x5h_t0 = now | 1u; return 0; }
    if (now - x5h_t0 < X5H_MS) return 0;
    int k = -1; for (int j = 0; j < 4; j++) if (x5h_tc[j] && (k < 0 || (int32_t)(x5h_tc[j] - x5h_tc[k]) > 0)) k = j;
    tlog_fin = 1;   /* radky verdiktu smi do rezervy TLOG_FIN */
    t0_log("X5 HYBRID (znamy problem v1.0): lv_dispsize %d, 6804 %x trvale %d ms (stav %d, krok %d, akce %d) | posledni bounce: %s pred %d ms | lvfix LVG %d (LAD %d, LAD-OFF %d), crop_rec ZB %d (timeoutu %d; posledni x5 ack %d za %d ms, x1 ack %d za %d ms) | prechodnych epizod v behu %d\n",
           (int)lv_dispsize, (unsigned)r, (int)(now - x5h_t0), st, step_no(), act_i + 1, k >= 0 ? x5h_nm[k] : "zadny od startu testu", k >= 0 ? (int)(now - x5h_tc[k]) : -1,
           (int)x5h_v[0], (int)x5h_v[1], (int)x5h_v[2], (int)x5h_v[3], &crop_zb[0] ? (int)crop_zb[5] : -1, &crop_zb[0] ? (int)crop_zb[1] : -1, &crop_zb[0] ? (int)crop_zb[2] : -1,
           &crop_zb[0] ? (int)crop_zb[3] : -1, &crop_zb[0] ? (int)crop_zb[4] : -1, (int)x5h_tr);
    t0_log("=== X5 HYBRID VERDIKT (lvtest %s): ZNAMY PROBLEM x5 hybrid - restart fotaku, spustit znovu | cast %s, krok %d/%d, do ted OK %d, CHYBA %d, VYNECHANO %d (oddelene od CHYB, ne regrese) ===\n",
           LVTEST_BUILD, T2P[t2_run].name, step_no(), t0_rounds * SC[sc].n, n_ok, n_fail, n_skip);
    t0_abort("KNOWN ISSUE x5 hybrid - restart camera, run again", now);
    osd_col = COLOR_YELLOW;   /* znamy problem, ne CHYBA */
    return 1;
}
/* ═══ ZBS (24.11.2026, 24.11.: x5 hybrid VYRESIT do v1.0) — ZOOM BOUNCE STRES ═══
 * Rameno se armuje samo (A = lvfix_zb_gate 0 = dnesnich 100 ms, B = 1 = brana ZB3; readback pre → post v logu), test-only lvfix_lvg_stress 1 zrusi strop
 * 6 bounce / min pro zdroj TEST; na konci i pri preruseni zb_gate 1 (vychozi produktu) a stres 0 (zbs_restore). Bounce = lvfix_zbs_bounce (arbitr lvg_bounce,
 * zdroj TEST, why = 0x5A0000 | blok << 8 | i) z ticku testu (rl_task) po 3,5 s (sonda ZB2 bere +600 / +3000 ms). Okno po bounce: ds 1, 6804 = readout x1 bloku,
 * LCD zive (otisk zobrazovaneho bufferu +2,8 / +3,3 s). S3: bounce dela crop_rec (A_MODE = cm_lv_apply_menu), A_ZBS | ZB_CR jen hlida okno po nem.
 * Trvaly hybrid (ds 1 && 6804 >> 16 == 0x566 >= 2 s, mimo pauzu / REC) ⇒ ZB4 OBNOVA JEN V TESTU (mereni, v produktu neni): uilock, PauseLiveView, 600 ms,
 * ResumeLiveView, 5 s, kontrola (LV, ds 1, ne 0x566, LCD zive, GMTState 6); 2 neuspechy po sobe ⇒ cerveny STOP. Pause / Resume blokuje rl_task <= ~2 s
 * (jako lvg_bounce). Predpoklady (A_ZBP, jinak STOP): 0 = debug kit lvdbg (sonda ZB2) + lvfix se ZB3, Movie, Global Draw OFF, baterie >= 70 %
 * (nebo DR-E6); 1 (v LV 3x3) = samokontrola adres lvfix_zb.h 0, AF Live (WAKU 6/7/8). Hybrid neni CHYBA kroku (meri se); CHYBA = obnova selhala, bounce
 * neprobehl 30 s, 6804 / ds / LCD spatne bez hybridu. Souhrny: radek ZBS BLOK po bloku, ZBS VERDIKT na konci; data po bounce = ML/LOGS/ZB2.TXT (kit). */
static const char *const zb_secn[4] = { "-", "S1 3x3 16:9 39", "S2 1x3 5.7K 24p", "S3 Crop mood 3x3 39 / 1x3" };
static uint32_t zb_lcdh(void)   /* otisk zobrazovaneho bufferu (64 vzorku, necache; vzor lvfix LVG2) — zmena = zivy obraz */
{
    const uint32_t a = disp_addr(); if (!a || (a & 3u)) return 0u;
    const volatile uint32_t *q = (const volatile uint32_t *)((a & 0x1FFFFFFFu) | 0x40000000u);
    uint32_t h = 2166136261u;
    for (uint32_t i = 0; i < 64u; i++) h = (h ^ q[i * 977u]) * 16777619u;
    return (h ^ a) | 1u;
}
static void zbs_kit(uint32_t *o) { for (int k = 0; k < (int)ZS_NN; k++) o[k] = 0; if (&lvdbg_zb2_stat) lvdbg_zb2_stat(o, (int)ZS_NN); }
static uint32_t zbs_lz(int k) { return &lvfix_zb[0] ? lvfix_zb[k] : 0u; }
static void zbs_set(int arm, int stres)   /* paky lvfix: zapis + readback (pre → post) */
{
    const int g0 = &lvfix_zb_gate ? lvfix_zb_gate : -1, s0 = &lvfix_lvg_stress ? lvfix_lvg_stress : -1;
    if (&lvfix_zb_gate) lvfix_zb_gate = arm;
    if (&lvfix_lvg_stress) lvfix_lvg_stress = stres;
    const int g1 = &lvfix_zb_gate ? lvfix_zb_gate : 1, s1 = &lvfix_lvg_stress ? lvfix_lvg_stress : -1, ok = g1 == arm && s1 == stres;
    if (g0 != g1 || s0 != s1 || !ok) t0_log("   ZBS paky: zb_gate %d -> %d (chci %d), lvg_stress %d -> %d (chci %d)%s\n", g0, g1, arm, s0, s1, stres, ok ? "" : " ⇒ NEPRESLO (krok CHYBA)");
    if (!ok) step_bad |= F_MODE;
}
static void hp1_restore(void)   /* HP1: konec / preruseni casti ⇒ paka lvfix na hodnotu pred castí (FX850: vychozi produktu 1; sada plati do dalsiho initu LV; T2_BACK restartuje) */
{
    if (!hp1_used) return;
    hp1_used = 0; hp1_arm = 0;
    const int g0 = &lvfix_hp1_on ? lvfix_hp1_on : -1;
    if (&lvfix_hp1_on) lvfix_hp1_on = hp1_orig;
    m15_t2(0);   /* FX799: bezici Canon path log ramena ukoncit (zapis LVMnn v rl_task lvfix) */
    t0_log("   HP1 paka zpet: lvfix_hp1_on %d -> %d (pred casti %d)\n", g0, &lvfix_hp1_on ? lvfix_hp1_on : -1, hp1_orig);
}
static void hfrc_restore(void)   /* HFRC: konec / preruseni casti ⇒ diag R59 na vychozi 0 */
{
    if (!hfrc_used) return;
    hfrc_used = 0;
    if (&lvfix_r59_on) lvfix_r59_on = 0;
    t0_log("   HFRC diag zpet: lvfix_r59_on %d\n", &lvfix_r59_on ? lvfix_r59_on : -1);
}

static void zbs_restore(void)   /* konec / preruseni: paky na vychozi produktu; preruseno v pauze obnovy ⇒ LV zpet (ne po vypinaci) */
{
    if (zb_ph == 3 && !(&lvfix_pwr_ev && lvfix_pwr_ev) && !ml_shutdown_requested) { ResumeLiveView(); gui_uilock(UILOCK_NONE); t0_log("   ZBS: preruseno v pauze obnovy ⇒ ResumeLiveView\n"); }
    zb_ph = 0;
    if (!zb_used) return;
    zb_used = 0;
    const int g0 = &lvfix_zb_gate ? lvfix_zb_gate : -1, s0 = &lvfix_lvg_stress ? lvfix_lvg_stress : -1;
    if (&lvfix_zb_gate) lvfix_zb_gate = 1;
    if (&lvfix_lvg_stress) lvfix_lvg_stress = 0;
    t0_log("   ZBS paky zpet: zb_gate %d -> %d, lvg_stress %d -> %d (vychozi produktu 1 / 0)\n", g0, &lvfix_zb_gate ? lvfix_zb_gate : -1, s0, &lvfix_lvg_stress ? lvfix_lvg_stress : -1);
}
static const char *zbs_pre(int lvk)   /* A_ZBP: NULL = OK, jinak duvod STOP (anglicky, OSD) */
{
    if (!lvk) {
        const struct card_info *ml = get_ml_card();
        const int bat = GetBatteryLevel(), gd = get_global_draw() ? 1 : 0;   /* ZBC1 (25.11. [M] T2P28 fx736 „karta ML B“): predpoklad „ML na CF“ zrusen — ML usera bezi ze SD, logy vsech casti T2 (i ZB2) jdou na kartu ML pres fio_ok; pismeno jen v logu */
        const int kit = &lvdbg_zb2_stat != 0, lf = &lvfix_zbs_bounce && &lvfix_zb_gate && &lvfix_lvg_stress && &lvfix_zb[0];
        const int v24 = video_mode_resolution == 0 && video_mode_fps == 24;   /* Crop mood 1x3 / 3x3 39 jen pri Canon 1080p 23.976 (jinak cm_fps_off ⇒ nativ) */
        t0_log("   ZBS PREDPOKLADY: debug kit (sonda ZB2) %d, lvfix ZB3 %d, karta ML %s, Movie %d, Canon 1080p 23.976 %d, Global Draw %d, baterie %d pct | zb_gate %d lvg_stress %d\n",
               kit, lf, ml && ml->drive_letter ? ml->drive_letter : "?", is_movie_mode() ? 1 : 0, v24, gd, bat, &lvfix_zb_gate ? lvfix_zb_gate : -1, &lvfix_lvg_stress ? lvfix_lvg_stress : -1);
        if (!kit) return "ZBS needs the debug kit (lvdbg)";
        if (!lf) return "lvfix without ZB3 (other build) - deploy the whole set";
        if (!is_movie_mode()) return "ZBS needs Movie mode";
        if (!v24) return "set Canon movie size 1920x1080 23.976";
        if (gd) return "set Global Draw OFF for ZBS";
        if (bat > 0 && bat < 70) return "battery below 70 pct - charge or use DR-E6";
        return 0; }
    struct zb_st s; zb_read(&s, 0); const uint32_t adr = zb_adr();
    t0_log("   ZBS PREDPOKLADY LV: samokontrola adres %x (0 = OK), Gmt %x stav %d, WAKU %d (AF Live = 6/7/8), EVF %d, ds %d, 6804 %x\n",
           (unsigned)adr, (unsigned)s.g, (int)s.gs, (int)s.ws, (int)s.es, lv_dispsize, lv ? (unsigned)shamem_read(0xC0F06804u) : 0u);
    if (adr) return "ZB address self-check failed - no ABAB (Ghidra)";
    if (s.ws < 6u || s.ws > 8u) return "AF method must be Live (not Face / tracking)";
    return 0;
}
static void zbs_act(const act_t *a, uint32_t now)   /* act_run: A_ZBP / A_ZBG / A_ZBS */
{
    const int c = (int)a->c;
    if (a->a == A_ZBP) {
        if (!c) { memset(zs_b, 0, sizeof(zs_b)); memset(zs_h, 0, sizeof(zs_h)); memset(zs_n3, 0, sizeof(zs_n3)); memset(zs_pre, 0, sizeof(zs_pre));
                  zs_rok = zs_rfail = zs_bt = zs_ht = zs_gok = zs_gto = zs_gmax = 0; zb_recfail = 0; memset(zl_n, 0, sizeof(zl_n)); memset(zl_last, 0, sizeof(zl_last)); memset(zl_max, 0, sizeof(zl_max)); zl_late = 0; zbs_kit(zb_k); for (int k = 0; k < (int)ZB_N; k++) zb_l[k] = zbs_lz(k); }
        zb_used = 1;
        const char *why = zbs_pre(c);
        if (why) { t0_abort(why, now); return; }
        act_next(now); return; }
    zb_used = 1; zb_arm = (c >> 8) & 1; zb_sec = (c >> 12) & 3; zb_blk = (c >> 16) & 0xFF; zb_cr = (c & ZB_CR) ? 1 : 0; zb_n = c & 0xFF;
    zbs_set(zb_arm, 1);
    if (a->a == A_ZBG) { t0_log("   ZBS %s blok %d rameno %s: prepnuti Crop mood s bounce crop_rec (paka plati od dalsiho prepnuti)\n", zb_secn[zb_sec], zb_blk, zb_arm ? "B" : "A"); act_next(now); return; }
    zb_i = 0; zb_ph = 1; zb_tw = 0; zb_ref = 0; zb_refuse = 0; zb_hs = 0; zb_h1 = 0; zb_tblk = now; zb_krdy = 0;
    zb_b6804 = zb_blcd = zb_bds = zb_bh = zb_brok = zb_brf = zb_bfail = 0;
    const uint32_t r6 = lv ? (uint32_t)shamem_read(0xC0F06804u) : 0u;
    zb_x1 = (r6 >> 16) == 0x566u ? 0u : r6;   /* readout x1 bloku (hybrid na zacatku ⇒ nejdriv okno + obnova, x1 az po ni) */
    if (zb_cr) {   /* okno po bounce crop_rec z A_MODE tohoto kroku: cas faze 0 posledniho bounce ze sondy */
        uint32_t k[ZS_NN]; zbs_kit(k);
        const int fresh = k[ZS_LT0] && now - k[ZS_LT0] < 15000u;
        zb_t0 = fresh ? k[ZS_LT0] : now;
        if (fresh) { zs_b[3][zb_arm]++; zs_bt++; } else t0_log("   ZBS S3: prepnuti bez bounce (rezim uz bezel / sonda bez faze 0) — okno jen kontrola\n");
    } else {
        t0_log("   ZBS %s blok %d rameno %s: %d bounce po 3,5 s, readout x1 %x, ds %d\n", zb_secn[zb_sec], zb_blk, zb_arm ? "B" : "A", zb_n, (unsigned)r6, lv_dispsize);
        zb_t0 = now; if (zb_x1) zb_ph = 0;   /* bez hybridu rovnou 1. bounce */
    }
    go(ST_ZBS, now);
}
static void zbs_end(uint32_t now)   /* konec bloku (A_ZBS) / okna kroku S3: souhrn, prirazeni sekce × rameno, verdikt kroku */
{
    uint32_t k[ZS_NN]; zbs_kit(k);
    const int a = zb_arm, s = zb_sec;
    for (int r = 0; r < 2; r++) { zs_n3[s][r] += (int)(k[r ? ZS_B3 : ZS_A3] - zb_k[r ? ZS_B3 : ZS_A3]); zs_pre[s][r] += (int)(k[r ? ZS_BPRE : ZS_APRE] - zb_k[r ? ZS_BPRE : ZS_APRE]); }
    const int d[8] = { (int)(k[ZS_A3] + k[ZS_B3] - zb_k[ZS_A3] - zb_k[ZS_B3]), (int)(k[ZS_APRE] + k[ZS_BPRE] - zb_k[ZS_APRE] - zb_k[ZS_BPRE]), (int)(k[ZS_HYB] - zb_k[ZS_HYB]),
                       (int)(k[ZS_TOUT] - zb_k[ZS_TOUT]), (int)(k[ZS_ADR] - zb_k[ZS_ADR]), (int)(k[ZS_CUT] - zb_k[ZS_CUT]), (int)(k[ZS_LOST] - zb_k[ZS_LOST]), (int)(k[ZS_DROP] - zb_k[ZS_DROP]) };
    const int g[6] = { (int)(zbs_lz(ZB_GOK) - zb_l[ZB_GOK]), (int)(zbs_lz(ZB_GTO) - zb_l[ZB_GTO]), (int)(zbs_lz(ZB_GAB) - zb_l[ZB_GAB]), (int)(zbs_lz(ZB_GADR) - zb_l[ZB_GADR]),
                       (int)zbs_lz(ZB_GMAX), (int)(zbs_lz(ZB_SSUB) - zb_l[ZB_SSUB]) };
    zs_gok += g[0]; zs_gto += g[1]; if (g[4] > zs_gmax) zs_gmax = g[4];
    const int bad = zb_bfail || zb_b6804 || zb_blcd || zb_bds || zb_brf;
    if (!zb_cr || bad || zb_bh || d[2] || d[3] || d[4])
        t0_log("   ZBS BLOK %s %d %s: bounce %d/%d (odmitnuto %d), hybridu %d (obnova ok %d fail %d), 6804 jiny %d, LCD stoji %d, ds != 1 %d | sonda: faze 3 %d PRE %d HYB %d TOUT %d ADR %d CUT %d ztraceno %d zahozeno %d, posl gw %d tx1 %d | lvfix brana: ok %d strop %d preruseno %d adresy %d max %d ms | stres zruseno %d | %d s\n",
               zb_secn[s], zb_blk, a ? "B" : "A", zb_cr ? 1 : zb_i, zb_cr ? 1 : zb_n, zb_refuse, zb_bh, zb_brok, zb_brf, zb_b6804, zb_blcd, zb_bds,
               d[0], d[1], d[2], d[3], d[4], d[5], d[6], d[7], (int)k[ZS_LGW], (int)k[ZS_LTX1], g[0], g[1], g[2], g[3], g[4], g[5], (int)((now - zb_tblk) / 1000u));   /* 29 konverzi = 29 argumentu */
    for (int j = 0; j < (int)ZS_NN; j++) zb_k[j] = k[j];
    for (int j = 0; j < (int)ZB_N; j++) zb_l[j] = zbs_lz(j);
    if (zb_bfail || zb_b6804 || zb_bds || zb_brf) step_bad |= F_MODE;
    if (zb_blcd) step_bad |= F_LCDFRZ;
    zb_ph = 0; act_next(now);
}
static void zbs_tick(uint32_t now)   /* ST_ZBS (t0_tick, rl_task 10×/s) */
{
    const uint32_t r6 = lv ? (uint32_t)shamem_read(0xC0F06804u) : 0u;
    const int hyb = lv && !LV_PAUSED && !RECORDING && lv_dispsize == 1 && (r6 >> 16) == 0x566u;
    switch (zb_ph) {
    case 0:   /* pred bounce: po 3,5 s od minuleho, v zivem LV x1 */
        if (zb_i >= zb_n) { zbs_end(now); return; }
        if (zb_tw && now - zb_tw < 3500u) return;
        {   const int ok = lv && !LV_PAUSED && lv_dispsize == 1 && !RECORDING && &lvfix_zbs_bounce;
            const uint32_t tb = (uint32_t)get_ms_clock();
            if (!ok || !lvfix_zbs_bounce(0x5A0000u | ((uint32_t)zb_blk << 8) | ((uint32_t)zb_i & 0xFFu))) {   /* odmitnuto (rozpocet arbitru / jiny reinit / stav LV) ⇒ zkusit pristi tik */
                zb_refuse++; if (!zb_ref) zb_ref = now | 1u;
                else if (now - zb_ref > 30000u) { zb_bfail = 1; t0_log("   ZBS: bounce 30 s odmitan (odmitnuti %d, lv %d pauza %d ds %d) ⇒ konec bloku (CHYBA)\n", zb_refuse, lv, LV_PAUSED ? 1 : 0, lv_dispsize); zbs_end(now); }
                return; }
            zb_ref = 0; zb_i++; zb_tw = tb; zb_t0 = tb; zb_h1 = 0; zb_hs = 0; zb_ph = 1; zs_b[zb_sec][zb_arm]++; zs_bt++; }
        return;
    case 1: {   /* okno po bounce */
        if (hyb) { if (!zb_hs) zb_hs = now | 1u; }
        else zb_hs = 0;
        if (zb_hs && (int32_t)(now - zb_hs) >= 2000) {   /* trvaly hybrid ⇒ obnova (mereni ZB4) */
            struct zb_st s; zb_read(&s, 1);
            zb_bh++; zs_h[zb_sec][zb_arm]++; zs_ht++;
            t0_log("   ZBS HYBRID %d (%s blok %d rameno %s, bounce %d): ds %d 6804 %x %d ms | gs %d m %x pm %x sv %x cd %d zr %d ze %d zd %d | ws %d es %d ea %x e30 %d aw %d as %d ⇒ obnova Pause/Resume\n",
                   zs_ht, zb_secn[zb_sec], zb_blk, zb_arm ? "B" : "A", zb_cr ? 1 : zb_i, lv_dispsize, (unsigned)r6, (int)(now - zb_hs), (int)s.gs, (unsigned)s.m, (unsigned)s.pm, (unsigned)s.sv,
                   (int)s.cd, (int)s.zr, (int)s.ze, (int)s.zd, (int)s.ws, (int)s.es, (unsigned)s.ea, (int)s.e30, (int)s.aw, (int)s.as);   /* 22 konverzi = 22 argumentu */
            zb_ph = 2; return; }
        const uint32_t dt = now - zb_t0;
        if (zb_cr) {   /* ZBL1: S3 — zivost LCD az po konci prechodu (kryt lvfix + LV pripraveno), hybrid vyse beze zmeny */
            if (!zb_krdy) {
                const int kl = &overlay_keylock ? overlay_keylock() : 0, rdy = lv && !LV_PAUSED && lv_dispsize == 1 && !kl;
                if (rdy) {
                    const int f = LF && LF->fire_mode(r6) ? 1 : 0;
                    zb_krdy = now | 1u; zl_n[f]++; zl_last[f] = dt; if (dt > zl_max[f]) zl_max[f] = dt;
                    if (dt > 4000u) t0_log("   ZBS S3: konec prechodu az +%d ms po bounce (FIRE %d, 6804 %x)\n", (int)dt, f, (unsigned)r6);
                } else if (dt >= 8000u) {
                    zb_krdy = now | 1u; zb_h1 = 0xFFFFFFFFu; zb_blcd++; zl_late++;   /* zb_h1 sentinel: porovnani LCD niz uz nepocita podruhe */
                    t0_log("   ZBS S3: LCD/kryt nezmizel do 8 s po bounce (kryt %d, lv %d pauza %d ds %d, 6804 %x)\n", kl, lv ? 1 : 0, LV_PAUSED ? 1 : 0, lv_dispsize, (unsigned)r6);
                }
            }
            const uint32_t t1 = !zb_krdy ? 0xFFFFFFFFu : zb_krdy - zb_t0 > 2800u ? zb_krdy - zb_t0 : 2800u;   /* zacatek okna: max(+2,8 s, konec prechodu) */
            if (zb_krdy && dt >= t1 && !zb_h1) zb_h1 = zb_lcdh();
            if (!zb_krdy || dt < t1 + 500u || (zb_hs && dt < 8000u)) return;
        } else {
            if (dt >= 2800u && !zb_h1) zb_h1 = zb_lcdh();
            if (dt < 3300u || (zb_hs && dt < 8000u)) return;   /* kandidat hybridu ⇒ dockat 2 s */
        }
        if (lv_dispsize != 1) { zb_bds++; if (zb_bds <= 3) t0_log("   ZBS: po bounce ds %d (6804 %x)\n", lv_dispsize, (unsigned)r6); }
        else if (!zb_x1) zb_x1 = r6;
        else if (!zb_cr && r6 != zb_x1) { zb_b6804++; if (zb_b6804 <= 3) t0_log("   ZBS: po bounce 6804 %x != readout bloku %x (bounce %d)\n", (unsigned)r6, (unsigned)zb_x1, zb_i); }
        {   const uint32_t h = zb_lcdh(); if (h && h == zb_h1) { zb_blcd++; if (zb_blcd <= 3) t0_log("   ZBS: LCD stoji %s po bounce %d (otisk %x)\n", zb_cr ? "500 ms po konci prechodu" : "+2,8..+3,3 s", zb_cr ? 1 : zb_i, (unsigned)h); } }
        if (zb_cr) { zbs_end(now); return; }
        zb_ph = 0; return; }
    case 2:   /* ZB4 obnova (jen test): pauza LV */
        gui_uilock(UILOCK_EVERYTHING); PauseLiveView(); zb_tr = (uint32_t)get_ms_clock(); zb_ph = 3; return;
    case 3:   /* 600 ms pauza, pak Resume */
        if (now - zb_tr < 600u) return;
        ResumeLiveView(); gui_uilock(UILOCK_NONE); zb_tr = (uint32_t)get_ms_clock(); zb_h1 = 0; zb_ph = 4; return;
    case 4: {   /* 5 s po Resume: kontrola */
        const uint32_t dt = now - zb_tr;
        if (dt >= 4600u && !zb_h1) zb_h1 = zb_lcdh();
        if (dt < 5000u) return;
        struct zb_st s; zb_read(&s, 0); const uint32_t h = zb_lcdh();
        const int ok = lv && !LV_PAUSED && lv_dispsize == 1 && (r6 >> 16) != 0x566u && h && h != zb_h1 && s.gs == 6u;
        t0_log("   ZBS OBNOVA %s (%d. pokus po sobe): lv %d pauza %d ds %d 6804 %x LCD %s gs %d m %x sv %x es %d ea %x\n", ok ? "OK" : "SELHALA", zb_recfail + 1, lv, LV_PAUSED ? 1 : 0, lv_dispsize,
               (unsigned)r6, h && h != zb_h1 ? "zive" : "stoji", (int)s.gs, (unsigned)s.m, (unsigned)s.sv, (int)s.es, (unsigned)s.ea);   /* 11 konverzi = 11 argumentu */
        if (ok) { zs_rok++; zb_brok++; zb_recfail = 0; if (!zb_x1) zb_x1 = r6; zb_tw = now; zb_hs = 0; if (zb_cr) { zbs_end(now); return; } zb_ph = 0; return; }
        zs_rfail++; zb_brf++; zb_recfail++;
        if (zb_recfail >= 2) { zb_ph = 0; t0_abort("x5 hybrid: Pause/Resume recovery failed 2x - restart camera", now); return; }
        zb_ph = 2; return; }   /* 1. neuspech ⇒ obnova jeste jednou */
    }
}
static void zbs_verdict(void)   /* t0_final / t0_abort: souhrn casti (sekce × rameno) */
{
    const int nA = zs_n3[1][0] + zs_n3[2][0] + zs_n3[3][0], pA = zs_pre[1][0] + zs_pre[2][0] + zs_pre[3][0], nB = zs_n3[1][1] + zs_n3[2][1] + zs_n3[3][1], pB = zs_pre[1][1] + zs_pre[2][1] + zs_pre[3][1];
    const int hA = zs_h[1][0] + zs_h[2][0] + zs_h[3][0], hB = zs_h[1][1] + zs_h[2][1] + zs_h[3][1];
    const char *m = !nA ? "sonda bez dat (kit / faze 3 chybi)" : !nB ? (pA * 10 >= nA * 9 ? "beh 0: PRE A >= 90 proc = model casovani sedi" : "beh 0: PRE A < 90 proc ⇒ model casovani NEPLATI (NAVRH §5.5)")
                  : pB ? "PRE v B > 0 ⇒ ZB3 mechanicky NEFUNGUJE (NAVRH §5.5)" : pA * 10 < nA * 9 ? "PRE A < 90 proc ⇒ model casovani NEPLATI" : hB && hB * 2 >= hA ? "hybridy B ~ A ⇒ okno ML/Canon NENI pricina (ZB4)"
                  : "PRE A >= 90 proc, B 0 = mechanismus ZB3 sedi (hybridy viz cisla)";
    t0_log("=== ZBS VERDIKT (lvtest %s, cast %d): hybridu/bounce S1 A %d/%d B %d/%d | S2 A %d/%d B %d/%d | S3 A %d/%d B %d/%d | PRE (sonda, faze 3) A %d/%d B %d/%d | obnova ZB4 ok %d fail %d | brana ok %d strop %d max %d ms | %s ===\n",
           LVTEST_BUILD, t2_run, zs_h[1][0], zs_b[1][0], zs_h[1][1], zs_b[1][1], zs_h[2][0], zs_b[2][0], zs_h[2][1], zs_b[2][1], zs_h[3][0], zs_b[3][0], zs_h[3][1], zs_b[3][1],
           pA, nA, pB, nB, zs_rok, zs_rfail, zs_gok, zs_gto, zs_gmax, m);   /* 24 konverzi = 24 argumentu */
    if (zl_n[0] || zl_n[1] || zl_late)
        t0_log("   ZBS S3 konec prechodu (kryt lvfix + LV, ms po bounce): FIRE 1x3 n %d posl %d max %d | jiny cil n %d posl %d max %d | nehotovo do 8 s %d\n",
               (int)zl_n[1], (int)zl_last[1], (int)zl_max[1], (int)zl_n[0], (int)zl_last[0], (int)zl_max[0], (int)zl_late);   /* 7 konverzi = 7 argumentu */
}
static void t0_tick(uint32_t now)
{
    lt_tick_ms = (uint32_t)get_ms_clock() | 1u;   /* RLY1 (FX873): vstup ticku (rl_task) — mezeru meri pls_shown v uloze sezeni */
    osd_draw(now);   /* T2v22: zpet z ticku lvplay jako ve v1zo (STABLE_10/11); FX426–432 nekreslily kvuli neuzavrenemu komentari u osd_t0 ve t_start */
    if (st == ST_OFF || st == ST_DONE) { bl2_on = 0; vms_late(now);
        if (tlog_pend && LF && LF->fio_ok()) { t0_log("AB1: log ulozen odlozene t=%d (konec / preruseni testu za REC nebo hned po REC 1x1)\n", (int)now); t0_flush(); }   /* 1 konverze = 1 argument */
        if (apo_pend && now - apo_t >= 3000u && !tlog_pend && !RECORDING && !ml_shutdown_requested && !(&lvfix_pwr_ev && lvfix_pwr_ev)) {   /* AO1: posledni akce lvtest */
            apo_pend = 0;
            if (LF && LF->fio_ok()) { t0_log("AUTOOFF: give, citac APO %d, Canon APO %d s\n", apo_cnt(), (int)auto_power_off_time); t0_flush(); }
            apo_give(); }
        return; }
    bl2_tick(now);   /* PR1: vzorek BL2, kdyz vsync stoji (LV stoji / pauza) */
    ztr_tick(now); hold_tick(now);
    if (st != ST_ARM && st != ST_MENU && st != ST_MASH && gui_menu_shown()) { t0_abort("menu otevreno", now); return; }   /* MS1 menu otevira samo a zavira opravou [M FX1042 krok 30] */
    {   static uint32_t nolv = 0;   /* T1b: po REC lvfix obnovi visici Shrek restartem LV (lv kratce 0) — T1 tim skoncil; prerusit az po 20 s bez LV */
        if (lv || st == ST_ARM) nolv = 0;
        else if (!nolv) nolv = now | 1u;
        else if (now - nolv > 20000u) { nolv = 0; t0_abort("neni LiveView 20 s", now); return; } }
    struct lvplay_tstat s; T->stat(&s);
    rrs_log(now);   /* RR1 */
    if (sc == 2 && !T2P_IS_ZBS(t2_run) && x5h_tick(now)) return;   /* T2F S3: x5 hybrid ⇒ ZNAMY PROBLEM, STOP casti; ZBS: hybrid meri cast sama (ZB4 obnova) */
    switch (st) {
    case ST_ARM:   /* po zavreni menu 3 s klid */
        if (gui_menu_shown()) { st_t = now; return; }
        if ((int32_t)(now - st_t) >= 3000 && sc == 2 && !part_vms) {   /* RC6A: velikost Canonu pro cast nastavi test (blokuje ~2 s), pak znovu 3 s klid */
            part_vms = 1; const int w = part_size(t2_run), k = &crop_canon_size ? crop_canon_size(-1) : -1;
            if (t2_run == T2P_VMS) set_config_var("crop.cm_cs_our", 0);   /* crop_rec: „velikost usera“ pro krok Crop mood OFF = 1080p testu, ne z minula */
            if (k > 0 && vms_user < 0) vms_user = k;
            if (k > 0 && (w ? video_mode_resolution != 1 || video_mode_fps < 50 : video_mode_resolution != 0 || video_mode_fps != 24)) {
                const int r = crop_canon_size(w); if (r == -3) return;
                t0_log("   Canon velikost pro cast: kind %d => %d (chci %s), %s %d fps\n", k, r, w ? "720p" : "1080p 23.976", canon_vm(), video_mode_fps);   /* 5 = 5 */
                st_t = (uint32_t)get_ms_clock();
                if (r < 0) {   /* RC6C: LV se prave startuje apod. => znovu po 3 s, nejvys 30 s; v jine velikosti by cela cast merila neco jineho */
                    if (!pvm_t0) pvm_t0 = now | 1u;
                    if ((int32_t)(now - pvm_t0) > 30000) { t0_abort("Canon velikost pro cast nejde nastavit", now); return; }
                    part_vms = 0; }
                return; } }
        if ((int32_t)(now - st_t) < 3000) return;   /* se znamenkem: st_t pise t_start z ulohy menu, tik s casem vzatym pred nim by 3 s klidu preskocil (podteceni) [M FX1074: krok 1 po 439 ms, jinak >= 3249 ms] */
        scan_n = T->clips(); scan_i = 0;
        for (int c = 0; c < NCAT; c++) cat_name_clip[c][0] = 0;
        NotifyBoxHide();   /* NB1 (22.12.2026): hlaska „ABORTED“ (20 s) z predchoziho behu = falesna CHYBA BMP1 v 1. okne LV [M RC2G All k2] */
        go(ST_SCAN, now); return;
    case ST_SCAN: {   /* 1 hlavicka na tick (cteni karty v rl_task kratce) */
        if (scan_i < scan_n && scan_i < 60) {
            struct lvplay_tclip c;
            if (T->clip(scan_i, &c)) {
                int cat = c.kind == TK_57 ? (c.span ? C57SD : C57) : c.kind == TK_41 ? C41 : c.kind == TK_NAT ? CNAT : -1;
                if (cat >= 0 && !cat_name_clip[cat][0]) { snprintf(cat_name_clip[cat], sizeof(cat_name_clip[cat]), "%s", c.name); cat_info[cat] = c; }
            }
            scan_i++; return;
        }
        t0_log("\n=== %s AUTOTEST (lvtest %s, tapi v%d) | bity usera %s ⇒ zaklad 14 b | cast %s | kol %d x %d kroku | Canon video %s %d fps | LV 6804 %x | klipu na karte %d | usek %d ms, REC %d ms | vystup %s (hdmi_code %d, platno %dx%d) | pamet malloc %d alloc %d max %d | FH1 lvfix_fh_on %d (jen HP1 B) ===\n",
               SC[sc].tag, LVTEST_BUILD, T->ver, bd_user >= 0 && bd_user < 5 ? bd_nm[bd_user] : "-", sc == 2 ? T2P[t2_run].name : "-", t0_rounds, SC[sc].n, canon_vm(), video_mode_fps,
               (unsigned)shamem_read(0xC0F06804u), scan_n, (int)SEG_MS, (int)REC_MS,
               hdmi_code >= 5 ? "HDMI" : "LCD", hdmi_code, get_yuv422_vram() ? get_yuv422_vram()->width : -1, get_yuv422_vram() ? get_yuv422_vram()->height : -1,
               GetFreeMemForMalloc(), GetFreeMemForAllocateMemory(), am_max(), &lvfix_fh_on ? lvfix_fh_on : 1);   /* T2F S6: + Canon Movie rec. size */   /* FH1 (FX819, pravidlo 13): + paka F-H; 21 konverzi = 21 argumentu */
        t0_log("   ADR2 poloha modulu (boot, R1 HB): lvtest %x | lvfix s720 %x | lvplay %x | crop_rec %x | mlv_lite %x\n", (unsigned)(uint32_t)&hz_vsync_cbr,
               &lvfix_s720[0] ? (unsigned)(uint32_t)lvfix_s720 : 0u, &lvplay_pl720 ? (unsigned)(uint32_t)&lvplay_pl720 : 0u, &crop_preset_index ? (unsigned)(uint32_t)&crop_preset_index : 0u,
               &mlvl_tc[0] ? (unsigned)(uint32_t)mlvl_tc : 0u);   /* 5 konverzi = 5 argumentu */
        t0_log("   PVA2 index prehravace 5 s po 1. LV (lvplay): stav %d (1 OK, 2 selhal, 0 jeste ne, -1 bez exportu) t %d ms | AllocateMemory %d -> %d B\n", &lvplay_pva2[0] ? (int)lvplay_pva2[0] : -1,
               &lvplay_pva2[0] ? (int)lvplay_pva2[1] : -1, &lvplay_pva2[0] ? (int)lvplay_pva2[2] : -1, &lvplay_pva2[0] ? (int)lvplay_pva2[3] : -1);   /* 4 konverze = 4 argumenty */
        mc_dump("start");
        t0_log("   FR1 1x3 Preview: volby => Full z RAM %d, bezi Full z RAM %d (crop_ram13_lv %d, ext %x), prepnuti do RAM %d / z RAM %d | Data format %d (mlvl_bpp %d), 1x3 LV fix %d\n",
               &crop_mood_ram13 ? crop_mood_ram13() : -1, t2_ram13(), &crop_ram13_lv ? crop_ram13_lv : -1, &lvfix_ext ? (unsigned)lvfix_ext : 0u,
               &crop_ram13_sw[0] ? (int)crop_ram13_sw[0] : -1, &crop_ram13_sw[0] ? (int)crop_ram13_sw[1] : -1,
               menu_get_value_from_script("RAW video", "Data format"), &mlvl_bpp ? mlvl_bpp() : -1, LF ? LF->fire_cfg() : -1);   /* 9 konverzi = 9 argumentu */
        if (sc == 2) {   /* T2F S6 (zadani D_T2_final_spec.md „All vyzaduje 1080p 30“): Crop mood 1x1 / 1x3 bezi JEN pri Canon 1920x1080 23.976 (crop_rec cm_fps_off:
                          * video_mode_fps != 24 ⇒ nativ) a brany FX706 / STABLE_13 bezely tak ⇒ All a Release extras vyzaduji 1080p 23.976 (ne 29.97), jinak STOP;
                          * cast 3x3 720p HFR ma vlastni branu A_V720 (1280x720 50/60); ostatni casti jen radek. */
            const int ok24 = video_mode_resolution == 0 && video_mode_fps == 24, need = t2_run == 0 || t2_run == T2P_EXT || t2_run == T2P_VMS || t2_run == T2P_FX;
            /* T2G (25.11. [M] T2P28 fx738: Canon zustal 1280x720 60 po HFR => 3x 45 s „prehravac neni pripraven“ => PRERUSENO, hlaska A_ZBP se nezobrazila):
             * Canon 720p jen pro cast HFR a cast HFR jen v 720p - jinak STOP hned na zacatku s jasnou hlaskou (pred 1. ST_IDLE_WAIT) */
            const int is720 = video_mode_resolution == 1, hfr = T2P_IS_720(t2_run), bad720 = hfr ? !is720 : is720;
            t0_log("   Canon rezim videa: %s %d fps (video_mode_resolution %d, movie mode %d) ⇒ %s\n", canon_vm(), video_mode_fps, video_mode_resolution, is_movie_mode() ? 1 : 0,
                   hfr ? (is720 ? "cast 3x3 720p HFR: brana 1280x720 50/60 v 1. kroku" : "NENI 1280x720 ⇒ STOP (cast 3x3 720p HFR)") : is720 ? "Canon 720p ⇒ STOP (720p jen cast 3x3 720p HFR)"
                   : ok24 ? "1080p 23.976 = OK (Crop mood 1x1 / 1x3)" : need ? "NENI 1080p 23.976 ⇒ STOP (All / Release extras)" : "NENI 1080p 23.976 ⇒ Crop mood 1x1 / 1x3 pobezi nativne (cm_fps_off)");
            if (bad720) { t0_abort(hfr ? "set Canon movie size 1280x720 50/60" : "set Canon movie size 1920x1080 23.976", now); return; }
            if (need && !ok24) { t0_abort("set Canon movie size 1920x1080 23.976", now); return; } }
        if (sc == 2) t0_log("   HZ1 sonda lvfix: %s | EVF2 stav30 + GC + AEWB1 BadFrame + CCQ1b (FACE1) v HZ1 | zamrz Half: bez paky, dalsi prepnuti az po REC\n", &lvfix_hz[0] ? "ano (data jen s debug kitem)" : "NE");   /* pravidlo 13 */
        if (sc == 2) t0_log("   FH1 lvfix (vlastni HIV V-tabulka 964 r. jen v HP1 B): paka lvfix_fh_on %d, ucinna ted %d (lvfix_hp1_on %d, 08184 %x) | V klic 720p %d, Canon tabulka %x, nase %x\n",
                     &lvfix_fh_on ? lvfix_fh_on : 1, fh_ucinna(), &lvfix_hp1_on ? lvfix_hp1_on : -1, (unsigned)shamem_read(0xC0F08184u), FH_I(0), FH_X(2), FH_X(8));   /* FH1 (FX819, pravidlo 13): 7 konverzi = 7 argumentu */
        if (sc == 2 && t2_run == T2P_HDF) t0_log("   HDF HDMI full: paka lvfix_hdog_on %d (%s; 1 = nahled z RAM na overenem HDMI 1080 = vychozi, 0 = TEST rameno A nahled Canonu) | HDMI preview usera %d | radek HDF1 + snimek M v kazdem okne LV\n",
                     &lvfix_hdog_on ? lvfix_hdog_on : -1, &lvfix_hdog_on ? "export ano" : "export NE", hd_get());   /* pravidlo 13: 3 konverze = 3 argumenty */
        if (sc == 2) t0_log("   SLW720 lvfix: KONSTANTA (v LV Canon 720p HFR bezici ch4 nikdy neprezbrojit: tece ⇒ slurp ML vynechat, stoji ⇒ abort; bezel %d) | ES720 za REC konstanta (lvfix_es720[0] %d)"
                            " | cast 24 (HFRC2): 59.94 / 48 / 50 / 45 HP1 B 3 okna, REC 14 b (+59.94 20 s), PL720 50 / 59.94, RS7 x8; ST1 kruh nastupu stani\n",
                     &lvfix_s720[0] ? (int)lvfix_s720[0] : -1, &lvfix_es720[0] ? (int)lvfix_es720[0] : -1);   /* pravidlo 13: 2 konverze = 2 argumenty */
   /* pravidlo 13: 2 %s + 5 %d = 7 argumentu */
        if (sc == 2) t0_log("   HP1 lvfix (HP4, FX830): sady po presetu: 45 S 992 C 1080 LCD 364 | 48 = 50 S 896 C 960 LCD 324 | 59.94 jen te2 C 720 LCD 243 (QW ❌ FX831)"
                            " | F2 + R-B konstanty | paka lvfix_hp1_on %d, F-H lvfix_fh_on %d | cast 24: vsechny 4 radky rameno B (HP1), 3 okna + REC\n",
                     &lvfix_hp1_on ? lvfix_hp1_on : -1, &lvfix_fh_on ? lvfix_fh_on : 1);   /* pravidlo 13: 2 konverze = 2 argumenty */
        if (sc == 2) t0_log("   PL720 prehravac v 720p: maska lvplay_pl720 %x (1 nativ, 2 45, 4 48, 8 50, 10 59.94; export %s; cast 24: krok prehrani kazdeho presetu + nativ s maskou 1f), lvfix_pl7 %s, lvplay_pl7 %s, pl9 %s, tapi v%d\n",
                     &lvplay_pl720 ? (unsigned)lvplay_pl720 : 0xFFFFFFFFu, &lvplay_pl720 ? "ano" : "NE", &lvfix_pl7[0] ? "ano" : "NE", &lvplay_pl7[0] ? "ano" : "NE", &lvplay_pl9 ? "ano" : "NE", LVPLAY_TAPI_VER);   /* pravidlo 13: 6 konverzi = 6 argumentu */
        if (sc == 2) t0_log("   HFRC (FX848): HP1F a RS7 konstanty (citace lvfix_hp1f %s, crop_rs7 %s), diag lvfix_r59_on %d (%s) | cast 24 = overeni bez ABAB, diag zapne sama\n",
                     &lvfix_hp1f[0] ? "export" : "export NE", &crop_rs7[0] ? "export" : "export NE", &lvfix_r59_on ? lvfix_r59_on : -1, &lvfix_r59_on ? "export" : "export NE");   /* pravidlo 13: 4 konverze = 4 argumenty */
        if (sc == 2) t0_log("   HD7 lvfix: vzdy zapnute (paka zrusena FX1103, %s), hak okna histogramu konstanta (HB1) | cast 24 %s\n", &lvfix_hd7[0] ? "export" : "export NE",
                     hd7_prog ? "HDMI program (rezim + stav GEO1 + REC + PL720, ML menu, presety)" : "LCD program");   /* pravidlo 13: 2 konverze = 2 argumenty */
        if (sc == 2) t0_log("   CERNA (FX822): cerna v MLV (RAWI) mimo 2047 +- 50 ve 14 b (skalovano na bpp klipu) = CHYBA spatna cerna v MLV (vsechny casti, krok s kontrolou klipu)\n");
        static char cfgp[96]; snprintf(cfgp, sizeof(cfgp), "%smlv_lite.cfg", get_config_dir());   /* T2g: config AKTIVNIHO presetu (FX328 [M]: ML/SETTINGS/ = vyp, preset 5.7K2.46 = spanning ZAP) */
        {   static char cb[1024]; cfg_span = 0; FILE *f = FIO_OpenFile(cfgp, O_RDONLY | O_SYNC);   /* T2f: spanning z configu (SD se nesaha) */
            if (f) { int n = FIO_ReadFile(f, cb, sizeof(cb) - 1); FIO_CloseFile(f); if (n > 0) { cb[n] = 0; for (int i = 0; i + 22 < n; i++) if (!memcmp(cb + i, "raw.card_spanning = 1", 21)) cfg_span = 1; } } else cfg_span = -1; }
        sd_abort = sd_abort_keep; sd_abort_keep = 0;   /* XT1: v 2. fazi All plati ochrana karty z 1. faze */
        n_skip_api = 0; blk_skip = 0; cur_w = 0;   /* XT1 */
        n_skip_blk = 0; blk_off = 0;   /* T2F S4/S5 */
        if (sd_abort) t0_log("   OCHRANA KARTY z casti navic (1. faze All) ⇒ kroky s REC vynechany\n");
        if (t2_run == T2P_EXT) t0_log("   T2F S5 HDMI matice (Native / Same as LCD / Fill width x 3x3 16:9 39, 1x3 5.7K, 1x3 4.1K, 4K 2.71 Centre, 3.3K Full + Half): %s | HDMI preview usera %d (0 Native 1 Same 2 Fill, -1 polozka nenalezena)\n",
                                     hdmi_code >= 5 ? "POBEZI (HDMI pripojene)" : "VYNECHANA (HDMI neni pripojene)", hd_get());
        if (t2_run == T2P_X0H) t0_log("   K-H1x X0 na HDMI: %s | tridy I (3K / UHD / 4K Half, 3K Full) -> II (3K Full half) -> III (UHD / 4K Full, Full half), REC 12 b; pojistka x5h_trip plati do vypnuti\n",
                                      hdmi_code >= 5 ? "POBEZI (HDMI pripojene)" : "VYNECHANA (HDMI neni pripojene)");   /* pravidlo 13 */
        if (t2_run == T2P_EXT) t0_log("   XT1 navic k vydani (%s): 1. REC od zapnuti, FS7, X0 Centre 14/12 b, 1x3 60 s | rucne (crop_rec bez T2 API): 3.5K 2.20 Preview Centre, Full-res 5.8K 3:2 / 5.7K 1.53, HDMI <-> LCD, vypnuti | odhad zaznamu ~40 GB\n",
                                     ch_i >= 0 ? "1. faze All" : "samostatne");
        t0_log("   zamek po REC: REC_READY ze stavu (konstanta od FX594)%s\n", &lvfix_rrs[0] ? "" : " | lvfix bez RRS (stary lvfix)");   /* RR1 */
        {   int nd = 0; for (int i = 0; i < SC[sc].n; i++) for (int k = 0; k < 4 && SC[sc].st[i].act[k].a != A_END; k++) if (SC[sc].st[i].act[k].a == A_DISO) nd++;   /* T2F S4 */
            if (sc == 2) t0_log("   Dual ISO usera %d (0 OFF, 1 Clean preview, 2 Always dual, -1 dual_iso.mo nenacten), 3x3 fix %d (Prefs) | akci Dual ISO v casti %d%s\n", diso_get(),
                                &crop_diso_3x3 ? crop_diso_3x3 : -1, nd,
                                nd && diso_get() < 0 ? " ⇒ blok Dual ISO bude VYNECHAN (MEZERA v pokryti)" : "");
            /* T2G (25.11. [M] T2P24 fx738 „Dual ISO usera 1“ - cast HFR bezela s Clean preview usera => zkreslene vysledky): kazda cast T2 bezi s Dual ISO OFF;
             * volba usera se ulozi do diso_user (A_DISO ji pak neprepise) a vrati diso_restore na konci i pri preruseni; bloky T2_DISO si Dual ISO zapinaji samy (A_DISO 1 / 0) */
            const int du = sc == 2 ? diso_get() : -1;
            if (du > 0) { diso_user = du; const int r = crop_qm_diso(0); diso_on = 0;
                t0_log("   Dual ISO usera %d ⇒ po dobu testu OFF (vraceno na konci), readback %d%s\n", du, r, r == 0 ? "" : " ⇒ NEPRESLO"); } }
        t0_log("   spanning (%s): %s | ochrana karty: po chybejici SD casti / selhani REC se dalsi REC vynechaji\n", cfgp, cfg_span == 1 ? "ZAP" : cfg_span == 0 ? "vyp" : "cfg nejde cist");
        sd_log("start");
        for (int c = 0; c < NCAT; c++) t0_log("   %s: %s\n", cat_name[c], cat_name_clip[c][0] ? cat_name_clip[c] : "NENI ⇒ kroky s nim VYNECHANY");
        t0_log("   kriteria useku: dek >= 30 (kratky klip 40 proc. snimku), 0 chyb, RAW ne prazdny, LCD Y >= 8 v >= 1/2 vzorku (jen svetla scena: RAW prum − cerna > %d), velikosti snimku ruzne (>= 5 vz.), bez NOUZOVY UKLID, LV zpet do %d s\n", (int)DARK_MARGIN, (int)(END_TO / 1000u));
        if (sc >= 1) t0_log("   kriteria REC: klip ze souboru (jen CF .MLV; SD .M00 se necte — zamek ovladace SD na 160 MHz) bez prehravani: >= 5 VIDF, velikosti ruzne, >= 80 proc. snimku za delku REC (23,976/s; +SD odhad z max cisla), cisla bez mezer (jen bez spanningu)\n");
        if (sc == 2) t0_log("   kriteria LV (T2, bez prvnich %d s okna): sw/lcd (a full ve FIRE) >= %d/s v >= 90 proc. sekund; pyramida 0x13 opakovana prum <= 1/s a > %d/s v <= 10 proc. sekund; fz 0; LV bezi; 6804 stejny; 2 snimky LCD ruzne\n",
                            (int)MEAS_GRACE, (int)FPS_MIN, (int)PYR_MAX);
        if (sc == 2) t0_log("   kriteria T2v16: LCD (otisk zobrazovaneho bufferu po 100 ms) nestoji >= %d ms v okne LV ani za REC (od %d ms); zasek lvfix LAD / LAD-OFF opraveny bounce = VAROVANI, pojistka = CHYBA; "
                            "zaznam 1x1 bez neuplnych snimku (lvfix); bez opakovanych snimku (velikost + 64 B dat po sobe); obraz LCD Y/U/V/dH proti 1. oknu rezimu = INFO | lvfix_tev %s | volno na karte zaznamu %d MB\n",
                            (int)LCDF_MS, (int)REC_GRACE, &lvfix_tev[0] ? "ano" : "CHYBI (lvfix bez T2v16)", get_free_space_32k(get_shooting_card()) / 32);
        if (sc == 2) t0_log("   kriteria MZ1 / HR1 / LZ1 (bez haku, jen cteni): mozaika LCD (snimek L/M: >= %d bloku 8x8 magenta a sev >= %d promile sirky, nebo >= %d radku magenta) = CHYBA vsude, magenta bez svu = INFO; "
                            "v casti 720p HFR: vsync ML a develop (MEMNAVI) >= 90 proc. cile fps v >= 90 proc. sekund (VD jen INFO), navraty na buffer LCD beze zmeny <= 1/s, obsahovy radek mrizky LCD bez zmeny < %d ms\n",
                            MZ_BLK, MZ_SEAM, MZ_ROWS, (int)LCDF_MS);   /* 4 konverze = 4 argumenty */
        t0_log("   kriteria BARVA1: LCD za REC / pred REC (192 b., pred Y >= %d, bez Dual ISO), normovano 14 b skupiny a ISO (reference i radek n >= 8); median radku n >= %d: Y < %d promile nebo |dU| |dV| >= %d = CHYBA behu (U V nekalibrovane)\n",
               (int)BV_YLIT, (int)BV_NMIN, (int)BV_YMIN, (int)BV_UV);   /* 4 konverze = 4 argumenty */
        {   /* APO1 (25.10., FX346 [M]: crop_rec.cfg ztracen pri Canon Auto power off ⇒ Preview Fast / 3.5K Centre ⇒ prehravac ceka na „Full“ 45 s × 10 kroku):
             * 1x1 kroky T2 potrebuji Preview Full (3.3K… i 3.5K) ⇒ jinak test hned zastavit s duvodem. Auto power off po dobu testu zakazan (FX345/FX346 vypnuti
             * uprostred / po T2), obnova na zacatku kazdeho kroku (mlv_lite ho po kazdem REC povoli). */
            int n11 = 0; for (int i = 0; i < SC[sc].n; i++) for (int k = 0; k < 4 && SC[sc].st[i].act[k].a != A_END; k++) if (SC[sc].st[i].act[k].a == A_MODE && (SC[sc].st[i].act[k].c & 0xFF) == 4) n11++;
            const int pv = &crop_mood_prev ? crop_mood_prev() : -1, fr = pv & 0xFF, p35 = (pv >> 8) & 0xFF;
            t0_log("   Crop mood Preview usera: 3.3K/3K/2.8K/2.5K %d, 3.5K %d (3 = Full) | kroku 1x1 %d | Auto power off po dobu testu ZAKAZAN\n", pv < 0 ? -1 : fr, pv < 0 ? -1 : p35, n11);
            apo_take();   /* AO1: 1 zamek na test */
            t0_log("   AUTOOFF: %s, Canon Auto power off %d s, zamek %d, citac APO %d\n", ao_on ? "ON" : "off", (int)auto_power_off_time, apo_hold, apo_cnt());
            if (ao_on && !auto_power_off_time) NotifyBox(5000, "Power off when done: set Canon Auto power off (e.g. 1 min)");
            if (sc == 2 && n11 && pv >= 0 && (fr != 3 || p35 != 3) && !t2_rng) { t0_abort("Crop mood Preview not Full (3.3K / 3.5K) - set Full", now); return; } }
        for (int k = 2; k >= 0; k--) { snap[k] = malloc(SNAP_SZ); snap_have[k] = 0; }   /* BARVA1: M a L drive nez A (FX1054 [M]: malo pameti ⇒ A + L, M chybel 301 / 301 oken); FX709: kontrola VSECH tri (FX708: 3. buffer potichu chybel ⇒ 74/74 oken bez snimku) */
        snap_mf = 0; bv_n = bv_drop = 0; cc_reset(); iso_bad = iso_last = 0; for (int k = 0; k < 4; k++) rp_n[k] = rp_f[k] = 0;
        if (!bv_r) { bv_r = malloc(BV_N * (sizeof(bv_t) + sizeof(int16_t))); bv_tm = bv_r ? (int16_t *)(bv_r + BV_N) : 0; }   /* BARVA1 */
        if (!snap[0] || !snap[1] || !snap[2]) t0_log("   (snimek LCD: malloc %d B selhal pro buffer %s%s%s — zkusi se znovu pri porizeni)\n", (int)SNAP_SZ, snap[0] ? "" : "A ", snap[1] ? "" : "L ", snap[2] ? "" : "M");
        round_i = 0; step_i = (sc == 2 && t2_rng) ? (t2_zpn ? t2_zpre[0] : t2_rs) : 0; t2_zpi = 0; n_ok = n_fail = n_skip = 0; n_warn = 0; n_fail_lr = 0; idle_to_n = 0;   /* RNG1: rozsah od zacatku bloku; T2D1 */
        mlv_r0 = menu_get_value_from_script("RAW video", "Resolution"); mlv_a0 = menu_get_value_from_script("RAW video", "Aspect ratio");
        if (sc == 2 && &lvdbg_tk2_set && tk2_prev_en < 0) tk2_prev_en = lvdbg_tk2_set(1);   /* FX643: TK2 jen na dobu T2 (vrati tk2_restore) */
        t0_log("   mlv_lite pred testem: Resolution %d, Aspect ratio %d (T2 je meni jako vyber v Crop mood, na konci se musi vratit) | Small hacks %d, More hacks %d (MH1: cast More hacks ABC je meni, na konci se vrati) | RF1 nedokoncene menu pri startu %d\n",
               mlv_r0, mlv_a0, menu_get_value_from_script("RAW video", "Small hacks"), menu_get_value_from_script("RAW video", "More hacks"), &crop_raw_late ? (int)crop_raw_late : -1);
        tev_snap(tevT); ag_frz = ag_frzs = ag_rfrz = ag_rfrzs = ag_clips = ag_part = ag_dup = ag_miss = ag_cerr = ag_img = ag_pskip = ag_nsnap = ag_win = ag_dark = 0; nm1_az0 = &mlvl_fn[0] ? mlvl_fn[0] : 0u; nm1_rf0 = &mlvl_fn[0] ? mlvl_fn[1] : 0u; nm1_maxp = 0; ag_pcut = ag_bf = ag_rdscn = 0; ag_long[0] = 0; im_have = 0; ag_mz = ag_mzs = ag_mg = ag_hr = ag_lag = ag_lp = ag_lpm = ag_lps = 0; ag_bmw = ag_bmev = ag_bmin = ag_bmdim = ag_bmpm = ag_bmpms = ag_bmsn = 0; bm_snaps = 0; bm_lk[0] = -1; x5h_init(); memset(hfr_tab, 0, sizeof(hfr_tab)); memset(hfr_tabB, 0, sizeof(hfr_tabB)); pl_ag_reset(); hp1_arm = 0; hp1_ever = 0; hp1_bn = 0; hp1_n[0] = hp1_n[1] = hp1_e[0] = hp1_e[1] = 0; memset(hfr_rect, 0, sizeof(hfr_rect)); hfr_id = -1; rec_rf = 0; hz2_n = hz2_frz = hz2_skip = hz2_stuck = hz2_cut = hz2_ccmis = 0;   /* T2v16 */
        rec_tot = 0; for (int i = 0; i < SC[sc].n; i++) for (int k = 0; k < 4 && SC[sc].st[i].act[k].a != A_END; k++) if (SC[sc].st[i].act[k].a == A_REC || SC[sc].st[i].act[k].a == A_RECNOW || SC[sc].st[i].act[k].a == A_RECFULL) rec_tot++;
        rec_tot *= t0_rounds;   /* T2v11 OSD */
        rx_reset();   /* FX821 RECON: SLW od zacatku behu */
        go(ST_STEP, now); return; }
    case ST_STEP: {
        const tstep_t *p = &SC[sc].st[step_i]; int miss = 0;
        for (int k = 0; k < 4 && p->act[k].a != A_END; k++) if ((p->act[k].a == A_PLAY || p->act[k].a == A_GOTO) && p->act[k].c >= 0 && !cat_name_clip[(int)p->act[k].c][0]) miss = 1;
        if (miss) { n_skip++; t0_log("KROK %d/%d %s ⇒ VYNECHANO (chybi klip)\n", step_no(), t0_rounds * SC[sc].n, p->name); next_step(now); return; }
        {   int bk = -1; for (int k = 0; k < 4 && p->act[k].a != A_END; k++) if (p->act[k].a == A_BLK) bk = (int)p->act[k].c;   /* T2F S4/S5: blok s podminkou */
            if (bk >= 0 && (bk & 1) && !blk_off) { const char *why = blk_cond(bk & ~1); if (why) { blk_off = bk & ~1; t0_log("BLOK %s VYNECHAN: %s\n", blk_nm(blk_off), why); } }
            if (blk_off) { const char *why = blk_cond(blk_off); n_skip++; n_skip_blk++;   /* why NULL = podminka mezitim splnena (napr. HDMI zapojeno uprostred) — blok se presto vynecha do konce */
                t0_log("KROK %d/%d %s ⇒ VYNECHANO (blok %s: %s)\n", step_no(), t0_rounds * SC[sc].n, p->name, blk_nm(blk_off), why ? why : "podminka na zacatku bloku nesplnena");
                if (bk >= 0 && !(bk & 1) && (bk & ~1) == blk_off) blk_off = 0;
                next_step(now); return; } }
        if (sc == 2 && t2_run == T2P_HZ2 && hz2_max > 0 && hz2_frz >= hz2_max && (step_has(A_HZW) || (p->act[0].a == A_REC && !hz2_stuck))) {   /* OSD2: dost zamrzu; REC jeste probehne, kdyz zamrzly stav trva (obnova pred navratem rezimu) */
            if (!hz2_cut++) t0_log("HZ2: %d zamrzy staci (hz2_max %d) - zbyvajici prepnuti a REC VYNECHANY, nasleduje navrat rezimu\n", hz2_frz, (int)hz2_max);
            n_skip++; next_step(now); return; }
        {   int hm = 0, napi = 0;   /* XT1: rezim, ktery crop_rec pro T2 neumi (dotaz crop_mood_play | 0x800 bez vedlejsich ucinku = −1) ⇒ VYNECHANO i navazujici kroky bloku */
            for (int k = 0; k < 4 && p->act[k].a != A_END; k++) if (p->act[k].a == A_MODE) { hm = 1; if ((p->act[k].c & 0xFF) == 4 && &crop_mood_play && crop_mood_play(p->act[k].c | 0x1800) < 0) napi = 1; }
            if (hm) blk_skip = 0;
            if (napi || blk_skip) { api_skip(napi ? "crop_mood_play neprepne 1x1 preset bez sady nahledu (X0 Centre only)" : "navazuje na nedostupny rezim / Preview bloku", 0, now); return; } }
        if (p->act[0].a == A_IFOK && t40_prev_bad) { n_skip++; t0_log("KROK %d/%d %s ⇒ VYNECHANO (predchozi krok CHYBA - v zaseknutem LV se netoci)\n", step_no(), t0_rounds * SC[sc].n, p->name); next_step(now); return; }   /* A_IFOK */
        {   int has_rec = 0, rec_s = 0; for (int k = 0; k < 4 && p->act[k].a != A_END; k++) if (p->act[k].a == A_REC || p->act[k].a == A_RECFULL) { has_rec = 1; rec_s = p->act[k].c & 0xFFFF; }   /* XT1: + A_RECFULL (strop s) */
            if ((sd_abort || hp1_rec_block) && has_rec) { n_skip++; t0_log("KROK %d/%d %s ⇒ VYNECHANO (ochrana %s)\n", step_no(), t0_rounds * SC[sc].n, p->name, sd_abort ? "karty" : "radku: LCD stal v HP1 B"); next_step(now); return; }
            if (has_rec) {   /* T2v8: 18 rezimu ≈ 9–12 GB ⇒ REC jen s >= 2 GB volna na karte zaznamu (jinak „Card full“ uprostred testu) */
                const int fmb = get_free_space_32k(get_shooting_card()) / 32, need = 2000 + (rec_s >= 30 ? rec_s * REC_MB_S : 0);   /* T2v16: dlouhy REC ~110 MB/s */
                if (fmb < need) { n_skip++; t0_log("KROK %d/%d %s ⇒ VYNECHANO (na karte jen %d MB, treba %d MB)\n", step_no(), t0_rounds * SC[sc].n, p->name, fmb, need); next_step(now); return; } } }
        snprintf(t0_stat, sizeof(t0_stat), "%s round %d step %d/%d: %s", SC[sc].tag, round_i + 1, step_i + 1, SC[sc].n, p->name);
        if (sc == 2 && tlog_n > TLOG_ROT && t0_flush()) {   /* HZ1: dil logu ulozen (zacatek kroku = nikdy za REC) ⇒ dalsi soubor; MX2: cele T2 (brana s PMX + MX2 > 128 kB) */
            tlog_part++; tlog_n = 0; tlog_full = 0;
            t0_log("=== T2 cast %s (lvtest %s): pokracovani logu, dil %d (predchozi dil ulozen) ===\n", T2P[t2_run].name, LVTEST_BUILD, tlog_part + 1); }
        if (sc == 2) {   /* MX2: All ~2,5 h — baterie pod BAT_MIN ⇒ cisty konec (ne vybiti za REC, pravidlo 3); podminky behu kazdych 10 kroku */
            const int bat = GetBatteryLevel();
            if (bat > 0 && bat < BAT_MIN) { static char ab[96]; snprintf(ab, sizeof(ab), "baterie %d pct pod %d - vymenit baterii, zbytek: T2 from step = cislo kroku", bat, BAT_MIN); t0_abort(ab, now); return; }
            if (step_no() % 10 == 1) t0_log("   PODMINKY: baterie %d pct, teplota EFIC %d, volno CF %d MB\n", bat, efic_temp, get_free_space_32k(get_shooting_card()) / 32); }
        if (sc == 2 && t2_rng && !t2_rlog) { t2_rlog = 1; t0_log("=== ROZSAH (RNG1): kroky %d-%d z %d (volba od %d do %d; jen cele bloky v rozsahu), cast %s | stav pred startem: Preview %d / CENTER_Z %d, bity %d ===\n",
            t2_rs + 1, t2_re + 1, SC[sc].n, t2_from ? t2_from : 1, t2_to ? t2_to : SC[sc].n, T2P[t2_run].name, &crop_mood_prev ? (crop_mood_prev() & 0xFF) : -1, &crop_mood_prev ? ((crop_mood_prev() >> 8) & 0xFF) : -1, &crop_mood_bitget ? crop_mood_bitget() : -1);
            if (t2_zpn > 3) t0_log("   ZBS rozsah: priprava kroky 1,2,3,%d + kroky %d-%d z %d (pak navrat)\n", t2_zpre[3] + 1, t2_rs + 1, t2_re + 1, SC[sc].n);
            else if (t2_zpn) t0_log("   ZBS rozsah: priprava kroky 1,2,3 + kroky %d-%d z %d (pak navrat)\n", t2_rs + 1, t2_re + 1, SC[sc].n); }
        t0_log("KROK %d/%d %s (t=%d)\n", step_no(), t0_rounds * SC[sc].n, p->name, (int)now);
        bl2_on = sc == 2 && t2_run == T2P_PR; bl2_reset(now); mn_dqn = 0;   /* PR1: BL2 osa od startu kroku (jen cast Prechody) */
        /* T2v21 (FX557): radek OSD jen v 1. kroku a pri anomalii (BMP vypnuta, GD / BMP OFF) — za krok ~170 B = 16 kB z 128 kB logu ⇒ T2 All 08.11. [M] „LOG PLNY“ v kroku 96; souhrn OSD je ve verdiktu */
        if (sc == 2 && (step_no() == 1 || osd_bmpoff != osd_bmpoff_log || !get_global_draw() || !bmp_is_on())) { osd_bmpoff_log = osd_bmpoff; t0_log("   OSD: osd_t0 %d, vykresleno %d x, preskoceno vypinac %d / bez LV %d / menu %d / displej vyp %d / za REC %d, BMP vypnuta (clear overlays) %d x, GD %s, BMP ted %s\n", (int)osd_t0, (int)osd_n, (int)osd_sk[0], (int)osd_sk[1], (int)osd_sk[2], (int)osd_sk[3], (int)osd_sk[4], (int)osd_bmpoff, get_global_draw() ? "ON" : "OFF", bmp_is_on() ? "ON" : "OFF"); }
        t0_flush();   /* T2v13: cas pro parovani s BOOTFIX t= */
        apo_take();   /* AO1: zamek drzi cely test (mlv_lite ma zakaz / povoleni vyrovnane; refcount Canonu) */
        act_i = 0; seg_n = 0; step_bad = 0; step_bad2 = 0; step_warn = 0; step_pyr10 = 0; pp_hp1 = 0; tev_snap(tevS); hz_snap(hzS); hz_tS = now; go_idle(now); return; }   /* HZ1: udalosti prepnuti od startu kroku */
    case ST_IDLE_WAIT: {   /* prehravac pripraven IDLE_MS v kuse, pak akce (HFR1: cast HFR = LV bez prehravace, t2_idle) */
        const char *why; const int rdy = t2_idle(&s, &why);
        if (!rdy) { idle_since = 0;
            if (now - st_t > IDLE_TO) { t0_log("   %s neni pripraven %d s: %s\n", sc == 2 && T2P_IS_720(t2_run) ? "LV (HFR, bez prehravace)" : sc == 2 && t2_run == T2P_RA ? "LV (2.46, bez prehravace)" : "prehravac", (int)(IDLE_TO / 1000u), why); step_bad |= F_END; step_finish(0);
                if (!idle_to_n++) idle_to_first = step_no();
                if (idle_to_n >= IDLE_TO_MAX) {   /* T2D1: krok ceka na pripraveny prehravac PRED svou akci (i A_MODE) ⇒ stav, ktery se sam nezmeni, by shodil vsechny dalsi kroky (T2 All FX728: 109× za sebou) */
                    static char ab[80]; snprintf(ab, sizeof(ab), "LV not ready %d steps - T2 from step %d", idle_to_n, idle_to_first); t0_abort(ab, now); return; }
                next_step(now); }
            return; }
        idle_to_n = 0;
        if (!idle_since) { idle_since = now | 1u; if (!(cur_act() && cur_act()->a == A_RECNOW)) return; }   /* RR1: A_RECNOW hned v 1. tiku bez krytu */
        if (now - idle_since < (cur_act() && cur_act()->a == A_RECNOW ? 0u : IDLE_MS)) return;
        act_run(now); return; }
    case ST_WAIT_STREAM:
        if (s.streaming && !s.switching && s.cur_clip == seg_want) {
            if (seg_px) {   /* P5X0: prehravac prepnul LV do X0 Full presetu klipu? (sada aplikovana crop_rec); K-H1x (24.11.): i na HDMI 1080 (X0 X5HC) ⇒ hodnoti se na obou vystupech */
                const int x = &crop_x5_w ? crop_x5_w : -1, ext = hdmi_code >= 5;
                t0_log("   P5X0 proud: sada %d (ocekavano %d, vystup %s), 6804 %x\n", x, seg_px, ext ? "HDMI X5HC" : "LCD", (unsigned)shamem_read(0xC0F06804u));
                if (x != seg_px) seg_bad[seg_i] |= F_MODE;
                seg_px = 0; }
            s0 = s; seg_t = now; go(ST_RUN, now); return; }
        if (now - st_t > START_TO) {
            s0 = s1 = s; seg_eval(seg_i, 1);
            t0_log("   usek %s nespustil do %d s: %s (on %d req %d stream %d prep %d klip %d)\n", SEG[seg_i], (int)(START_TO / 1000u), s.why, s.on, s.req, s.streaming, s.switching, s.cur_clip);
            T->quit(); go_end(now); }
        return;
    case ST_RUN:
        if (!s.streaming || s.cur_clip != seg_want) {   /* proud skoncil sam */
            s1 = s; seg_eval(seg_i, 0); seg_bad[seg_i] |= F_FEWDEC;
            t0_log("   usek %s: proud skoncil sam po %d ms\n", SEG[seg_i], (int)(now - seg_t)); go_end(now); return; }
        if (!snap_have[seg_i] && now - seg_t >= SNAP_MS) snap_take(seg_i);
        if (pl7_used) pl7_seg(now, &s);   /* FX871: PL720 lista + rychlost / zpomaleni */
        {   const act_t *nx = act_i < 3 ? &SC[sc].st[step_i].act[act_i + 1] : 0;
            if (now - seg_t < (pl7_used && nx && nx->a == A_GOTO ? SEG_HL : SEG_MS)) return;
            s1 = s; seg_eval(seg_i, 0);
            if (nx && (nx->a == A_GOTO || nx->a == A_GAL)) { act_i++; act_run(now); return; } }   /* prepnuti / galerie za proudu */
        T->quit(); go_end(now); return;
    case ST_GAL: if (gl_tick(now, &s)) { T->quit(); go_end(now); } return;
    case ST_WAIT_END: {   /* idle souvisle 500 ms = sezeni skoncilo a rezim LV je vracen (HFR1: t2_idle) */
        const char *why; const int rdy = t2_idle(&s, &why);
        if (!rdy) idle_since = 0; else if (!idle_since) idle_since = now | 1u;
        if (idle_since && (int32_t)(now - idle_since) >= 500) { sd_log("po sezeni prehravace"); act_next(now); return; }
        if (now - st_t > END_TO) { t0_log("   konec: LV se nevratilo do %d s: %s (on %d req %d)\n", (int)(END_TO / 1000u), why, s.on, s.req); step_finish(F_END); next_step(now); }
        return; }
    case ST_REC_ON:   /* REC se rozbehl? */
        if (!RECORDING && now - rs_t >= 250u) { rs_y1 = rs_y0; rs_t1 = rs_t; rs_y0 = lcd_ys(); rs_t = now; }   /* T2E2 (INFO): predposledni vzorek = 250–500 ms pred RECORDING */
        if (RECORDING) { rec_t = now; t0_log("   REC bezi za %d ms | stisku %d, spolknuto zamkem lvfix %d | T2E2 LCD Y pred startem REC %d (%d ms pred RECORDING, -1 nemereno)\n", (int)(now - st_t), rn_on ? (int)rn_n : 1,
                                             rn_on && &lvfix_rrs[0] ? (int)(lvfix_rrs[RRS_NEAT] - rn_neat0) : 0, rs_y1 ? (int)(rs_y1 / 384u) : -1, rs_y1 ? (int)(now - rs_t1) : -1);
                         if (&mlvl_fn[0]) {   /* NM1: jmeno klipu po vycerpani minutovych jmen hodiny = pismena (driv prepis M..-HH99) */
                             if (mlvl_fn[2] > nm1_maxp) nm1_maxp = mlvl_fn[2];
                             if (mlvl_fn[3] || mlvl_fn[2] >= 50u)
                                 t0_log("   JMENO KLIPU (NM1): %s (pismenne jmeno %d, AA = 1), prob %d | od zacatku casti pismennych %d, odmitnuto %d\n",
                                        mlvl_fn[3] ? "minutova jmena hodiny vycerpana => pismena" : "mnoho prob", (int)mlvl_fn[3], (int)mlvl_fn[2],
                                        (int)(mlvl_fn[0] - nm1_az0), (int)(mlvl_fn[1] - nm1_rf0)); }   /* 5 konverzi = 5 argumentu */
                         rd2_log("REC bezi"); obv_log("REC bezi"); go(ST_REC_RUN, now); return; }
        if (rn_on && &lvfix_rrs[0] && lvfix_rrs[RRS_NEAT] != rn_neat && now - rn_t >= 300u && rn_n < 20u) { rn_neat = lvfix_rrs[RRS_NEAT]; rn_n++; rn_t = now; schedule_movie_start(); }   /* RR1 */
        if (now - st_t > 15000u) { step_bad |= F_REC; t0_log("   REC se nerozbehl do 15 s\n");
            if (&mlvl_fn[0] && mlvl_fn[1] != nm1_rf0) t0_log("   JMENO KLIPU (NM1): REC odmitnut - zadne volne jmeno v teto hodine (odmitnuto %d, prob %d)\n", (int)(mlvl_fn[1] - nm1_rf0), (int)mlvl_fn[2]);
            {   /* RECF1 (FX813): REC start selhava od FX801 11/11 na klipu #10-17 (unik pameti / karta / A_LVRS vyvraceno) — stav v okamziku selhani, pasivne;
                 * mlv_lite raw_start_stop nekontroluje task_create vlakna 0 (tabulka uloh 101/104) ⇒ uloh + REC startu se spanningem + snimek konzole ML (printf mlv_lite) */
                int ta, tm; tasks_count(&ta, &tm);
                const int s0 = &mlvl_sdw[0] != 0 ? (int)mlvl_sdw[0] : -1, s1 = &mlvl_sdw[0] != 0 ? (int)mlvl_sdw[1] : -1;
                if (&lvdbg_con_req) lvdbg_con_req++;
                t0_log("   RECF1 (INFO): uloh %d/%d (ML %d) | mlv_lite REC startu se spanningem %d, SD writer nevytvoren %d | RECORDING h264 %d custom %d | job_state ready %d | menu %d lv %d pauza %d | stisku %d | snimek konzole %s\n",
                       ta, (int)task_max, tm, s0, s1, (int)__recording, (int)__recording_custom, job_state_ready_to_take_pic(), gui_menu_shown(), lv, LV_PAUSED, rn_on ? (int)rn_n : 1, &lvdbg_con_req ? "CONSOLE.TXT" : "bez lvdbg");   /* 13 konverzi = 13 argumentu */
                t0_log("   RECF2 (INFO): icu_uilock pri stisku %x ted %x | mlvl_mem pri stisku realok %d bez pam %d uvoln %d obnova %d bez buf %d odmit %d drzi %d | ted realok %d bez pam %d obnova %d drzi %d\n",
                       (unsigned)rf_uil, (unsigned)icu_uilock, (int)rf_mem[0], (int)rf_mem[1], (int)rf_mem[3], (int)rf_mem[5], (int)rf_mem[6], (int)rf_mem[7], (int)rf_mem[10],
                       &mlvl_mem[0] ? (int)mlvl_mem[0] : -1, &mlvl_mem[0] ? (int)mlvl_mem[1] : -1, &mlvl_mem[0] ? (int)mlvl_mem[5] : -1, &mlvl_mem[0] ? (int)mlvl_mem[10] : -1);   /* 13 konverzi = 13 argumentu */
                t0_log("   RECF3 (INFO): raw detect mlv_lite (opakovani pri startu REC) volani %d FAIL %d | posledni ok %d pokusu %d za %d ms v t=%d (ted %d)\n",
                       &lvdbg_rd[0] ? (int)lvdbg_rd[0] : -1, &lvdbg_rd[0] ? (int)lvdbg_rd[1] : -1, &lvdbg_rd[0] ? (int)lvdbg_rd[2] : -1, &lvdbg_rd[0] ? (int)lvdbg_rd[3] : -1,
                       &lvdbg_rd[0] ? (int)lvdbg_rd[4] : -1, &lvdbg_rd[0] ? (int)lvdbg_rd[5] : -1, (int)now);   /* 7 konverzi = 7 argumentu */
                t0_log("   RECF4 (INFO): stisk displej %d ciste LV %d gui %d | mlv_lite blokoval REC %d x (stav %x: 10 displej, 20 pauza, 40 menu) | ted displej %d ciste LV %d\n",
                       rf_dsp, rf_ldi, rf_gs, &mlvl_qrec[0] ? (int)(mlvl_qrec[0] - rf_qr0) : -1, &mlvl_qrec[0] ? (unsigned)mlvl_qrec[1] : 0u, display_is_on(), liveview_display_idle());   /* 7 konverzi = 7 argumentu */
                t0_log("   RECF5 (INFO): dialog %x mirror_down %d GUI mode %x\n", (unsigned)get_current_dialog_handler(), mirror_down, (unsigned)MEM(0x26574u));   /* why liveview_display_idle is 0 [M RC2V step 3]; 3 konverze = 3 argumenty */
                rd2_log("REC selhal"); obv_log("REC selhal");
                if (&mlvl_rd2[0] && mlvl_rd2[0] != rd2_s0 && !mlvl_rd2[1]) { rd2_fail_step = 1; rd2_nfail++; } }
            act_next(now); }
        return;
    case ST_REC_RUN:
        if (!RECORDING) {
            rs_stop();
            if (rec_full) { rf_self = 1; t0_log("   REC se zastavil SAM po %d ms (strop %d s) - buffer full overi radek REC+\n", (int)(now - rec_t), (int)(rec_ms / 1000u)); }   /* XT1: ocekavane, ne F_REC */
            else { rec_sbf = 1; t0_log("   REC skoncil sam po %d ms (buffer full overi konec REC)\n", (int)(now - rec_t)); }   /* BF2: F_REC az po STOPPED podle buffer_full */
            bl2_mark('s'); rec_dt = 0; go(ST_REC_OFF, now); return; }
        lw_tick(now, now - rec_t >= REC_GRACE);   /* T2v16: nahled za REC zije? */
        rs_tick(now - rec_t);   /* RS1 */
        if (gc_sn == 1 && now - rec_t >= 2700u) { snap_take(2); gc_sn = 2; }   /* GC2: after the measured samples */
        if (wr_sn == 1 && now - rec_t >= 2000u) wr_sn = wr_take(1) ? 2 : 0;   /* W13R */
        if (rf_str && !rf_strd && now - rec_t >= (rec_ms / 2u < 4000u ? rec_ms / 2u : 4000u)) { rf_strd = 1; rf_strm(rf_s1); }
        if (rec_full && !rf_vdd && now - rec_t >= 3000u) { rf_vdd = 1; rf_vd[1][0] = vd_reg(VD_AEWB); rf_vd[1][1] = vd_reg(VD_FACE); }   /* MH1: tik VD za REC (hack_liveview_more probehl pri startu) */   /* XT1: pruhy za REC (pulka klipu, max 4 s — 4K 14 b buffer_full od 6 s) */
        if (now - rec_t < rec_ms) return;
        rs_stop();
        bl2_mark('s'); schedule_movie_end(); go(ST_REC_OFF, now); return;
    case ST_CHECK: {   /* T1c/T2: CHK_PER_TICK hlavicek bloku na tick; A .MLV (CF) cely, pak B .M00 (SD) pri spanningu; konec = konec souboru / chyba */
        static uint8_t h[64] __attribute__((aligned(64))); int done = chk_err || !chk_f;   /* staticky buffer jako pfile_emerg (ne zasobnik) */
        for (int i = 0; i < CHK_PER_TICK && !done; i++) {
            if (FIO_SeekSkipFile(chk_f, (int64_t)chk_off, SEEK_SET) != (int64_t)chk_off || FIO_ReadFile(chk_f, h, 32) != 32) { done = 1; break; }   /* konec souboru */
            uint32_t bs = *(uint32_t *)(h + 4);
            memcpy(chk_last, h, 4); chk_last[4] = 0; if (!memcmp(h, "NULL", 4)) chk_nnull++;   /* FX643 */
            if (bs < 16u || (bs > 0x4000000u && memcmp(h, "NULL", 4))) { chk_err = 2; done = 1; break; }   /* FX643: NULL na konci chunku muze byt velky (do 4 GiB) */
            if ((!memcmp(h, "MLVI", 4) || !memcmp(h, "RAWI", 4)) && bs >= 52u) {   /* MX2: MLVI sourceFps +44/+48, RAWI xRes +16 yRes +18, raw_info.bits_per_pixel +44 */
                const int mi = h[0] == 'M';
                if (FIO_SeekSkipFile(chk_f, (int64_t)chk_off, SEEK_SET) == (int64_t)chk_off && FIO_ReadFile(chk_f, h, 64) == 64) {
                    if (mi) { const uint32_t fn = *(uint32_t *)(h + 44), fd = *(uint32_t *)(h + 48); if (fd && fn < 4000000u) chk_fps = fn * 1000u / fd; }
                    else { chk_rw = *(uint16_t *)(h + 16); chk_rh = *(uint16_t *)(h + 18); chk_bpp = *(int32_t *)(h + 44); chk_blk = *(int32_t *)(h + 48); } } }   /* CERNA (FX822): RAWI black_level +48 */
            if (!memcmp(h, "VIDF", 4)) {
                uint32_t fs = *(uint32_t *)(h + 28), sz = bs >= 32u + fs ? bs - 32u - fs : 0u, fn = *(uint32_t *)(h + 16);
                if (!chk_n || sz < chk_min) chk_min = sz;
                if (sz > chk_max) chk_max = sz;
                if (fn < chk_fnmin) chk_fnmin = fn;
                if (fn > chk_fnmax) chk_fnmax = fn;
                {   uint32_t hh = 0;   /* T2v16: 64 B ze stredu dat snimku (2. cteni jen u VIDF) */
                    const uint32_t ts = *(uint32_t *)(h + 8);   /* T2v21: pred 2. ctenim (prepise h) */
                    const uint64_t mo = chk_off + 32u + fs + ((sz / 2u) & ~63u);
                    if (sz >= 4096u && FIO_SeekSkipFile(chk_f, (int64_t)mo, SEEK_SET) == (int64_t)mo && FIO_ReadFile(chk_f, h, 64) == 64) {
                        hh = 2166136261u; for (int q = 0; q < 16; q++) hh = (hh ^ ((uint32_t *)h)[q]) * 16777619u; }
                    if (chk_n && fn == chk_pfn + 1u) {   /* T2v21: dt jen u sousednich cisel (spanning: v A chybi useky SD) */
                        const uint32_t dt = ts - chk_pts;
                        if (!chk_dtn || dt < chk_dtmin) chk_dtmin = dt;
                        if (dt > chk_dtmax) chk_dtmax = dt;
                        chk_dtn++; }
                    const uint64_t doff = chk_off + 32u + fs;   /* T2v22: zacatek dat snimku */
                    if (chk_n && hh && fn == chk_pfn + 1u && sz == chk_psz && hh == chk_ph) {   /* T2v22: kandidat ⇒ potvrdit 8 okny */
                        int inf = 0; chk_rdbase = chk_poff; const int w8 = cs_win8(chk_f, chk_rdw, 0u, (uint32_t)(doff - chk_poff), sz, &inf); chk_rdbase = 0;   /* FX643: relativne (32 b okna) */
                        if (w8 >= 0 && inf >= 2) { if (w8 == 8) chk_dup++; else chk_cpart++; }
                        if (chk_cand < 2u) { chk_dfn[chk_cand] = fn; chk_ddt[chk_cand] = ts - chk_pts; chk_dw8[chk_cand] = w8; chk_dinf[chk_cand] = inf; }
                        chk_cand++; }
                    chk_pfn = fn; chk_psz = sz; chk_ph = hh; chk_pts = ts; chk_poff = doff; }
                if (chk_h4n < 2u && sz >= 4096u && (!chk_h4n || fn >= chk_h4fn[0] + 10u)) {   /* FX901: 4 KiB od zacatku dat snimku */
                    const uint64_t d0 = chk_off + 32u + fs;
                    if (FIO_SeekSkipFile(chk_f, (int64_t)d0, SEEK_SET) == (int64_t)d0 && FIO_ReadFile(chk_f, chk_h4b, 4096) == 4096) {
                        uint32_t x = 2166136261u; for (int q = 0; q < 1024; q++) x = (x ^ ((uint32_t *)chk_h4b)[q]) * 16777619u;
                        chk_h4[chk_h4n] = x; chk_h4fn[chk_h4n] = fn; chk_h4n++; } }
                {   const uint32_t q = fn & 1u;   /* FX821 KONTROLA parita (INFO) */
                    if (chk_qn[q] && fn == chk_qfn[q] + 2u && sz == chk_qsz[q]) { chk_qeq[q]++; if (++chk_qrun[q] > chk_qmax[q]) chk_qmax[q] = chk_qrun[q]; } else chk_qrun[q] = 0;
                    chk_qfn[q] = fn; chk_qsz[q] = sz; chk_qn[q]++; }
                int seen = 0; for (int q = 0; q < chk_distinct; q++) if (chk_sizes[q] == sz) seen = 1;
                if (!seen && chk_distinct < CHK_FRAMES) chk_sizes[chk_distinct++] = sz;
                chk_n++; if (!chk_fid) chk_nA++;
            }
            chk_off += bs; if (++chk_blocks >= CHK_BLOCKS) done = 1;
        }
        if (!done) return;
        if (chk_f) { FIO_CloseFile(chk_f); chk_f = 0; }
        /* T2c (10.10.): SD .M00 (B:) se NECTE — cteni SD na 160 MHz mimo sezeni prehravace po 1 chybe prenosu zamkne ovladac
         * (dev+0x50, lvplay.c pl_sd_fix) ⇒ vsechna dalsi SD cteni i zapisy selzou az do restartu: FX75 T2 ⇒ mlv_lite „Write error /
         * Card full?“, logy na SD s prazdnymi bloky, prehravac bez .M00. U spanningu se pocet snimku odhadne z nejvyssiho cisla v A. */
        const int h4diff = chk_h4n == 2u && chk_h4[0] != chk_h4[1];   /* FX901: data 2 snimku se lisi ⇒ shodne velikosti = silna komprese, ne prazdny klip */
        int empty = chk_n >= 5u && chk_min == chk_max && !h4diff;
        const uint32_t fps1k = chk_fps > 1000u ? chk_fps : 23976u;   /* MX2: fps klipu z MLVI (5.8K 5–7,4, 3x3 25 / 40, 5.7K 1.53 15) */
        uint32_t expf = rec_len ? rec_len * (fps1k / 10u) / 100000u : 0u;   /* snimku za zmerenou delku REC */
        int spn = cfg_span == 1;   /* T2f: spanning z configu (lvplay uz .M00 mimo sezeni nezjistuje) */
        const uint32_t mf = &mlvl_tc[0] ? mlvl_tc[11] : 0u;   /* T2v16: frame_count mlv_lite pri STOP (i SD cast) */
        uint32_t total = spn ? (mf ? mf : chk_n ? chk_fnmax + 1u : 0u) : chk_n;   /* +SD: mlv_lite, jinak odhad = nejvyssi cislo snimku v A + 1 */
        uint32_t span_n = chk_n ? chk_fnmax - chk_fnmin + 1u : 0u, gaps = (spn || span_n < chk_n) ? 0u : span_n - chk_n;   /* mezery jen bez spanningu */
        cf_full = !chk_err && chk_n >= 5u && chk_fnmin == 0u && chk_n == chk_fnmax + 1u && (!mf || mf <= chk_fnmax + 2u);   /* SP1: vsechny snimky v A (CF) */
        snprintf(cf_full_nm, sizeof(cf_full_nm), "%s", chk_clip.name);
        int few = expf && total * 100u < expf * 80u;
        if (chk_err || chk_n < 5u) step_bad |= F_FILE;
        if (empty) step_bad |= F_SAMESZ;
        if (!chk_err && chk_n >= 5u && (few || gaps)) step_bad |= F_FRAMES;
        const int cerr = &mlvl_tc[0] ? (int)mlvl_tc[14] : -1;   /* T2v12 (FX335 [M] krok 34: klip s 52× Compression -3 = ASSERT, KONTROLA ho vzala jako PLNY) */
        if (cerr > 0) step_bad |= F_CERR;
        if (&lvfix_e40[0] && lvfix_e40[1] && lvfix_e40[8] > 20u && lvfix_e40[15] * 4u > lvfix_e40[8]) step_bad |= F_LATE;   /* FX709: faze ½ ve 40p [M FX708: 2 klipy PLNY, 0 chyb komprese] */
        /* T2v16: neuplne (ruzove) snimky zaznamu 1x1 z lvfix (STOPPED pred koncem cteni hlavicek), opakovane snimky, nahled za REC vynechal (R5) */
        const uint32_t c11 = tev_d(tevR, LT_CLIP11), part = tev_d(tevR, LT_PART), psk = tev_d(tevR, LT_PSKIP);
        const int bfk = &mlvl_tc[0] ? (int)mlvl_tc[12] : -1;   /* BF1 (FX608 [M] extras krok 4: buffer full prave ve 20. s = stop testem ⇒ falesna CHYBA; neuplny 1 ⇔ buffer_full 1 ve 4/4, 0/13 bez) */
        const int pbad = c11 && part && !(bfk == 1 && part == 1u);   /* XT1 → BF1: klip s buffer full (kdokoli ho zastavil) — 1 neuplny = posledni snimek (predikce FX607 Q7 <= 1) ⇒ INFO */
        if (pbad) step_bad |= F_PART;
        else if (c11 && part) t0_log("   neuplny 1 snimek u klipu s buffer full (%s) = posledni snimek (predikce README FX607 <= 1) ⇒ INFO, ne CHYBA\n", rf_self ? "zastavil se sam" : "zastaven testem");
        if (chk_dup || chk_cpart) step_bad |= F_DUP;
        const int pcut = bfk == 1 && part == 1u && psk == 1u;   /* W_PSKIP: podpis rezu LV pri buffer_full = vzdy par neuplny 1 + vynechal 1 (18/18 [M]); C1 (mlv_lite fx639) ho ma odstranit ⇒ predikce 0 */
        if (psk && !pcut) step_warn |= W_PSKIP;
        if (pcut) { ag_pcut++; t0_log("   rez LV pri buffer full (neuplny 1 + nahled vynechal 1 = posledni snimek, do MLV se nedostane) ⇒ INFO, ne VAROVANI | C1: ocekavano 0\n"); }
        if (bfk == 1) ag_bf++;
        ag_clips++; ag_part += part; ag_dup += chk_dup + chk_cpart; ag_pskip += psk; if (cerr > 0) ag_cerr++; if (!chk_err && chk_n >= 5u && (few || gaps)) ag_miss++;
        t0_log("   KONTROLA+ %s: snimku mlv_lite %d, opakovanych %d, castecne %d (kandidatu vzorku %d), neuplnych (lvfix 1x1) %s%d, nahled za REC vynechal %d | dt sousednich %d..%d us (%d paru)\n", chk_clip.name, (int)mf, (int)chk_dup, (int)chk_cpart, (int)chk_cand, c11 ? "" : "N/A 1x3/3x3 ", (int)part, (int)psk, (int)chk_dtmin, (int)chk_dtmax, (int)chk_dtn);
        t0_log("   KONTROLA soubor A (CF .MLV): precteno %d MiB, bloku NULL %d, posledni blok %s%s\n", (int)(chk_off >> 20), (int)chk_nnull, chk_last[0] ? chk_last : "-",
               chk_off > 0xFFFFFFFFull ? " | soubor > 4 GiB (jeden soubor)" : (chk_nnull && !strcmp(chk_last, "NULL") && chk_off >= 0xF0000000ull) ? " | konci NULL = deleni 4 GiB, pokracovani v dalsim chunku (.M01 na CF)" : "");   /* FX643 */
        for (uint32_t q = 0; q < chk_cand && q < 2u; q++)   /* T2v22: kazdy kandidat s vysledkem 8 oken */
            t0_log("   KANDIDAT snimek %d (dt %d us k predchozimu): okna 8x64 B shodnych %d, neplochych %d ⇒ %s%s | cela data: Debug > LV autotest > Clip scan (CF)\n", (int)chk_dfn[q], (int)chk_ddt[q], (int)chk_dw8[q], (int)chk_dinf[q],
                   chk_dw8[q] < 0 ? "CHYBA CTENI (nehodnoceno)" : chk_dinf[q] >= 2 ? (chk_dw8[q] == 8 ? "OPAKOVANY" : "CASTECNE OPAKOVANY") : "vyvracen (jen plocha mista)", (q == 1u && chk_cand > 2u) ? " + dalsi" : "");
        t0_log("   KONTROLA %s %dx%d%s cerna %d: bloku %d, VIDF A %d%s (ocekavano ~%d za %d ms), cisla %d..%d (mezer %d), velikosti %d..%d B, ruznych %d%s, chyb komprese %d ⇒ %s\n",
               chk_clip.name, (int)chk_clip.W, (int)chk_clip.H, spn ? " +SD(cfg)" : "", (int)chk_clip.black, (int)chk_blocks, (int)chk_nA, spn ? " (SD necteno, odhad celkem = max cislo + 1)" : "",
               (int)expf, (int)rec_len, chk_n ? (int)chk_fnmin : 0, (int)chk_fnmax, (int)gaps, (int)chk_min, (int)chk_max, chk_distinct,
               chk_err == 1 ? ", soubor nejde otevrit" : chk_err == 2 ? ", vadny blok" : "", cerr,
               chk_err || chk_n < 5u ? "CHYBA (nejde precist)" : empty ? "PRAZDNY (5 b/px)" : cerr > 0 ? "ROZBITY (chyby komprese)" : few ? "CHYBI SNIMKY (malo)" : gaps ? "CHYBI SNIMKY (mezery)"
               : pbad ? "ROZBITY (neuplne snimky)" : chk_dup ? "ROZBITY (opakovane snimky)" : chk_cpart ? "ROZBITY (castecne opakovane snimky)" : "PLNY");
        if (chk_min == chk_max || SC[sc].st == t2p_huf)   /* FX901: platnost dat pri shodnych velikostech (8 b + Smaller files) */
            t0_log("   KONTROLA data: 4 KiB snimku #%d / #%d hash %x / %x ⇒ %s | rozptyl velikosti %d B\n", chk_h4n > 0u ? (int)chk_h4fn[0] : -1, chk_h4n > 1u ? (int)chk_h4fn[1] : -1,
                   chk_h4n > 0u ? (unsigned)chk_h4[0] : 0u, chk_h4n > 1u ? (unsigned)chk_h4[1] : 0u, chk_h4n < 2u ? "nehodnoceno" : h4diff ? "data ruzna (platny klip)" : "data SHODNA",
                   (int)(chk_max - chk_min));   /* 6 konverzi = 6 argumentu */
        if (rx_on() || chk_qmax[0] >= PQ_RUN || chk_qmax[1] >= PQ_RUN)   /* FX821: jen INFO, verdikt klipu beze zmeny */
            t0_log("   KONTROLA parita (INFO): sude snimku %d, velikost = snimek -2: %d, max rada %d (posl %d B) | liche %d, %d, max rada %d (posl %d B) ⇒ %s\n",
                   (int)chk_qn[0], (int)chk_qeq[0], (int)chk_qmax[0], (int)chk_qsz[0], (int)chk_qn[1], (int)chk_qeq[1], (int)chk_qmax[1], (int)chk_qsz[1],
                   chk_qmax[0] >= PQ_RUN && chk_qmax[1] >= PQ_RUN ? "ZMRAZENE OBE PARITY" : chk_qmax[0] >= PQ_RUN ? "ZMRAZENA SUDA PARITA" : chk_qmax[1] >= PQ_RUN ? "ZMRAZENA LICHA PARITA" : "bez zmrazene parity");   /* 9 konverzi = 9 argumentu */
        {   /* CERNA (FX822): cerna v MLV = RAWI raw_info.black_level ze souboru (mlv_lite: raw_info po raw detect pri startu REC = RD2 cerna, jen v 1x3 a 40p radku 1
             * pevna 2047 — lvfix_raw_partial) proti 5D3 2047 ve 14 b, skalovano na bpp klipu jako mlv_lite (12 b 512 +- 13, 10 b 128 +- 4, 9 b 64 +- 2, 8 b 32 +- 1).
             * FX820 [M]: k11 12702 / k12 8324 (rameno A 48p) pri „raw detect OK“ a cistem OBV ⇒ KONTROLA PLNY, krok OK — klip ma v MLV spatnou cernou ⇒ CHYBA. */
            const int bpp = (int)chk_bpp;
            if (!chk_err && chk_blk >= 0 && bpp >= 8 && bpp <= 14) {
                const int s = 1 << (14 - bpp), ref = (CRN_REF + s / 2) / s, tol = (CRN_TOL + s - 1) / s, dd = (int)chk_blk - ref, bad = dd < -tol || dd > tol;
                if (bad) step_bad |= F_BLACK;
                if (bad || rx_on()) t0_log("   CERNA %s: v MLV (RAWI) %d pri %d b, ocekavano %d +- %d | raw_info nyni %d ⇒ %s\n", chk_clip.name, (int)chk_blk, bpp, ref, tol,
                                         (int)raw_info.black_level, bad ? "CHYBA spatna cerna v MLV" : "OK");   /* 7 konverzi = 7 argumentu */
            } else if (rx_on() || chk_blk >= 0) t0_log("   CERNA %s: nehodnoceno (RAWI %s, bpp %d, chyba souboru %d)\n", chk_clip.name, chk_blk >= 0 ? "ano" : "nenalezen", bpp, chk_err);   /* 4 konverze = 4 argumenty */
        }
        if (rec_dark && (step_bad & F_RECDARK) && !chk_err && chk_n >= 10u && chk_min >= 1000u) {   /* T2E1: tma za REC proti RAW klipu */
            const uint32_t spm = (chk_max - chk_min) / (chk_min / 1000u);   /* promile; 32 b (jadro neexportuje __aeabi_uldivmod) */
            const int scn = spm >= RD_SPREAD_PM;
            if (scn) { step_bad &= ~F_RECDARK; ag_rdscn++; }
            t0_log("   T2E1 tma za REC proti RAW: snimky %d..%d B, rozptyl %d promile (prah %d) ⇒ %s\n", (int)chk_min, (int)chk_max, (int)spm, (int)RD_SPREAD_PM,
                   scn ? "scena se za REC menila, CHYBA nahled za REC cerny zrusena (INFO)" : "RAW stabilni, CHYBA nahled za REC cerny plati");
        }
        rec_dark = 0;
        {   /* MX2: rozliseni zaznamu = tabulka Crop mood (RAW video menu ukazuje totez) + fps + bity mlv_lite pri startu REC */
            const int cw = chk_rw ? (int)chk_rw : (int)chk_clip.W, ch = chk_rh ? (int)chk_rh : (int)chk_clip.H;
            const int rbad = rec_ed && !chk_err && chk_n >= 5u && (cw != rec_ew || ch != rec_eh);
            if (rbad) step_bad |= F_RES;
            hm_cw = cw; hm_ch = ch; hm_ok = !chk_err && chk_n >= 5u;   /* HFRM */
            const int bd = &crop_mood_bitget ? crop_mood_bitget() : -1;
            t0_log("   ZAZNAM %s: %dx%d (RAWI bpp %d) @ %d.%03d fps%s | ocekavano %dx%d%s | bity mlv_lite BPP %d BPP_D %d analog %d, volba %s ⇒ %s\n", chk_clip.name, cw, ch, (int)chk_bpp,
                   (int)(fps1k / 1000u), (int)(fps1k % 1000u), chk_fps ? "" : " (MLVI chybi, 23.976)", rec_ew, rec_eh, rec_ed ? "" : " (neznamy - nehodnoceno)",
                   &mlvl_bits[0] ? (int)mlvl_bits[0] : -1, &mlvl_bits[0] ? (int)mlvl_bits[1] : -1, &mlvl_bits[0] ? (int)mlvl_bits[2] : -1, (unsigned)bd < 5u ? bd_nm[bd] : "?",
                   rbad ? "CHYBA: rozliseni nesedi" : "OK");
            if (sc == 2 && t2_run == T2P_V720 && hfr_id >= 3 && hfr_id <= 6 && rec_ms == 5000u && (unsigned)bd < 5u) {   /* T2F HFR: bunka radek × bity (jen REC 5 s bitu) */
                hfr_cell_t *q = hp1_arm ? &hfr_tabB[hfr_id - 3][bd] : &hfr_tab[hfr_id - 3][bd];   /* HFR7C / HP1: rameno */ q->done = 1; q->w = (int16_t)cw; q->h = (int16_t)ch; q->fps = (int32_t)chk_fps; q->cerr = (int16_t)cerr;
                q->efps = &crop_mood_hfr ? crop_mood_hfr(0) : -1; q->frz = (uint16_t)(rec_rf < 65535u ? rec_rf : 65535u);
                q->ok = !(chk_err || chk_n < 5u || empty || cerr > 0 || few || gaps || pbad || chk_dup || chk_cpart || rbad || (step_bad & (F_REC | F_BLACK)));   /* CERNA (FX822): spatna cerna = bunka ne OK */
                if (hp1_used) { hp1_n[hp1_arm ? 1 : 0]++; if (cerr > 0 || !q->ok) hp1_e[hp1_arm ? 1 : 0]++; hp1_clip_log("klip"); }
                es7_clip(cerr, q->ok); }   /* HP4: kazdy radek HFR (sada po presetu); FX831: ES720 rameno */
            else if (sc == 2 && (t2_run == T2P_HO || (t2_run == T2P_FX && video_mode_resolution == 1))) es7_clip(cerr, 1); }   /* RS1; RC6J: ch4 pri STOP */
        if (rec_ms >= 30000u && !rec_full)   /* T2v16: dlouhy klip do verdiktu; XT1: REC do samovolneho zastaveni ne (rucni bod brany = 3.3K 2.39 60 s) */
            snprintf(ag_long, sizeof(ag_long), "%s %d s, %d snimku (ocekavano ~%d) %s", chk_clip.name, (int)(rec_len / 1000u), (int)total, (int)expf,
                     (chk_err || chk_n < 5u || empty || cerr > 0 || few || gaps || pbad || chk_dup || chk_cpart || (step_bad & F_REC)) ? "CHYBA" : "PLNY");
        act_next(now); return; }
    case ST_MODE: {   /* T2: prepnuti rezimu bezi v uloze lvplay */
        int busy, r, hz; uint32_t ms; T->lv_goto_stat(&busy, &r, &hz, &ms);
        if (busy) { if (now - st_t > MODE_TO) { step_bad |= F_MODE; t0_log("   prepnuti rezimu nedobehlo do %d s\n", (int)(MODE_TO / 1000u)); act_next(now); } return; }
        t0_log("   REZIM %s: navrat %d (%s), FIRE %s, %d ms, 6804 %x, lv %d | PowerSave OFF crop_rec %d (PSFIX: 1x3 pravidlo Canonu, jinde B - 5; INFO)\n", mode_name(cur_act()->c), r, r == 1 ? "prepnuto" : r == 0 ? "nebylo treba" : r == -2 ? "1x3 nezdravy" : "NELZE",
               hz < 0 ? "-" : hz == 1 ? "zdravy" : hz == 2 ? "zdravy po bounce" : "NEZDRAVY", (int)ms, (unsigned)shamem_read(0xC0F06804u), lv ? 1 : 0, &crop_ps_off ? crop_ps_off : -9);
        if (r == -2 && sc == 2 && t2_run == T2P_RA && LF && !LF->fire_cfg()) t0_log("   RA5: Full LL s 1x3 LV fix OFF = nahled Canonu, FIRE nebezi ⇒ INFO, ne CHYBA\n");
        else if (r < 0) step_bad |= F_MODE;
        if (&crop_zb[0]) t0_log("   ZB1 zoom bounce crop_rec: celkem %d (timeoutu %d) | posledni: x5 ack %d za %d ms, x1 ack %d za %d ms\n",
                                (int)crop_zb[0], (int)crop_zb[5], (int)crop_zb[1], (int)crop_zb[2], (int)crop_zb[3], (int)crop_zb[4]);   /* ZB1 (FX708, krok 168 FX707) */
        if (cur_act()->c == W_CFG) {   /* MX2: rezim z voleb Crop mood — bezi to, co je zvolene? (cm_change_pending po restartu LV a vstupu do x5) */
            const int pend = CT ? CT->pending() : -1; int ew = 0, eh = 0; const int ed = CT ? CT->rec_dims(&ew, &eh) : 0;
            t0_log("   Crop mood (volby T2): aplikovano %s | zaznam dle tabulky %dx%d%s | preset %d, sada %d, zoom %d, fps %d\n", pend == 0 ? "ano" : pend > 0 ? "NE (rezim ceka na restart LV)" : "?",
                   ew, eh, ed ? "" : " (neznamy: volby mlv_lite usera)", &crop_preset_index ? crop_preset_index : -1, &crop_x5_w ? crop_x5_w : -1, lv_dispsize, fps_get_current_x1000());
            if (pend > 0) step_bad |= F_MODE; }
        {   const int w = cur_act()->c;   /* T2v8: 1x1 — dosazeny preset = pozadovany a jmeno kroku = jmeno presetu v crop_rec (tabulka T2 nesmi ujet) */
            if ((w & 0xFF) == 4) {
                const int p = w >> 16, a = CT ? CT->p11_eff() : -2;
                char e[32]; snprintf(e, sizeof(e), "1x1 %s:", &crop_mood_p11_name ? crop_mood_p11_name(p) : "?");
                const int nm = !strncmp(SC[sc].st[step_i].name, e, strlen(e));
                t0_log("   1x1 preset %d (%s) aktivni %d, sada %d, jmeno kroku %s\n", p, e, a, &crop_x5_w ? crop_x5_w : -1, nm ? "sedi" : "NESEDI s crop_rec");
                if (a != p || !nm) step_bad |= F_MODE;
                if (t2_prev == 0x100 && (p == 15 || p == 16 || p == 17)) {   /* X0F2: Preview Centre = sada 0; X0F5: + 4K */
                    const int s = &crop_x5_w ? crop_x5_w : -1;
                    t0_log("   X0 Centre: sada %d (ocekavano 0)\n", s);
                    if (s != 0) step_bad |= F_MODE; }
                if (t2_prev == 0x103 && (p == 15 || p == 16 || p == 17)) {   /* X0 Full = sada 1905 (UHD) / 1545 (3K 1.60) / 2031 (4K 2.71); na HDMI 1080 tataz sada */
                    const int s = &crop_x5_w ? crop_x5_w : -1, ext = hdmi_code >= 5, e = p == 15 ? 2031 : p == 16 ? 1905 : 1545;
                    t0_log("   X0 Full: sada %d (ocekavano %d, vystup %s)\n", s, e, ext ? "HDMI X5HC" : "LCD");
                    if (s != e) step_bad |= F_MODE; }
                }
            if ((w & 0xFF) == 2 && t2_fr >= 0 && &crop_mood_hfr) {   /* radek Frame rate T2 (log) */
                const int ab = crop_mood_hfr(2);
                t0_log("   3x3 Frame rate radek %d: cil fps x1000 %d, A %d B %d\n", t2_fr, crop_mood_hfr(0), ab >> 16, ab & 0xFFFF); } }
        act_next(now); return; }
    case ST_MEAS: {   /* T2: konec okna ⇒ vyhodnotit sekundy ms_k0.. (bez prvnich MEAS_GRACE s) */
        {   const uint32_t da = disp_addr(); if (da != ms_dlast) { ms_dchg++; ms_dlast = da; } }   /* T2v13: Canon prepina zobrazovany buffer? (10×/s) */
        lw_tick(now, now - ms_t0 >= MEAS_GRACE * 1000u);   /* T2v16 */
        hr_tick(now, now - ms_t0 >= MEAS_GRACE * 1000u);   /* HR1: VD / vsync / develop po s (jen cteni RAM) */
        if (now - ms_t0 < 2000u) hb_n = hb_d = hb_mx = hb_an = 0; else if (t2_run == T2P_V720) hb_tick();   /* HB2 */
        if (!st1_wa && T2P_IS_720(t2_run) && now - ms_t0 >= 1000u) { st1_wa = 1; st1_arm(); }   /* ST1 (FX836): od 1 s okna (po restartu LV) */
        if (r5l_on && now - ms_t0 >= 1500u) r5l_stop();   /* R59-lite: jen prvnich 1,5 s okna */
        if (!pl_wa && now - ms_t0 >= MEAS_GRACE * 1000u) { pl_wa = 1; pl_n0 = pl_n; pl_on = 1; }   /* PL1: jako hodnocene sekundy okna (po rozjezdu) */
        pp_tick(now);   /* PIPE1 (FX813): stav LV pipeline po 100 ms (pasivne) */
        bm_tick(now);   /* T2F S2 */
        if (!snap_have[1] && now - ms_t0 >= MEAS_GRACE * 1000u) snap_take(1);   /* T2v16: L = po rozjezdu (pravidlo: dump ne behem rozjezdu LV) */
        if (lw_mg && !lw_mgs && snap_have[1]) { lw_mgs = 1; snap_take(1); }   /* MZ1: 1. vzorek s magentou v okne LV (ne za REC) ⇒ L = dukazni snimek (mozaika muze blikat) */
        if (now - st_t < ms_len) return;
        st1_on = 0; pl_on = 0;   /* ST1: konec okna; PL1 */
        snap_take(2);
        static uint32_t o[12]; static char r[200];   /* T2b: mimo zasobnik rl_task (FX74: stack overflow) */
        static uint32_t pq_t[14], pq_v[14]; uint32_t pq_n = 0, pq_any = 0;   /* PY1: pyramida po sekundach vcetne rozjezdu */
        uint32_t hn = LSEC(0, 0, 0), first6804 = 0, ep0 = 0, ep1 = 0, ssw = 0, sfull = 0, slcd = 0, spyr = 0, mpyr = 0;
        int n = 0, bfps = 0, bpyr = 0, nfz = 0, nlv = 0, nmode = 0, fire = -1, lcdm = 0;
        /* T2v7 (FX328 [M]: 13 CHYB hlavne z kriterii mimo rezim): lcd jen kdyz ho lvfix meri (DIAG, o[8] bit 3); full + fz = develop FIRE ⇒ jen FIRE;
         * 1x1 (Crop mood x5) lvfix sw/full/fz nepocita ⇒ jen LV bezi, 6804 a stojici LCD */
        const int x11 = lv_dispsize > 1;
        const int x720 = sc == 2 && T2P_IS_720(t2_run);   /* HFR1: sw (lvfix STOP x1 0xFF95C360) v Canon 720p nemeren ⇒ hodnotit jen pri ssw > 0 */
        int bsw720 = 0;
        const uint32_t fmin = (ms_fps > 1000 && (uint32_t)ms_fps * 8u / 10000u < FPS_MIN) ? (uint32_t)ms_fps * 8u / 10000u : FPS_MIN;   /* MX2: rezim pod 25 sn/s (5.8K 5–7,4, 5.7K 1.53 15) ⇒ prah 80 % fps */
        for (uint32_t k = ms_k0; k + 1u < hn; k++) {
            memset(o, 0, sizeof(o)); LSEC(k, o, 12);
            if (pq_n < 14u) { pq_t[pq_n] = o[0]; pq_v[pq_n] = o[4]; pq_n++; } if (o[4]) pq_any = 1u;   /* PY1 */
            if (k == ms_k0) ep0 = o[10];
            ep1 = o[10];
            if ((int32_t)(o[0] - ms_t0) < MEAS_GRACE * 1000) continue;
            if (fire < 0) { fire = (LF->fire_mode(o[9]) && !t2_ram13() && !(sc == 2 && t2_run == T2P_RA && !LF->fire_cfg())) ? 1 : 0; first6804 = o[9]; }   /* FR1: 1x3 Full z RAM = bez FIRE (full / fz nemeri); cast 38 s LV fix OFF = Full LL nahledem Canonu */
            if (o[8] & 8u) lcdm = 1;
            n++; ssw += o[1]; sfull += o[2]; slcd += o[3]; spyr += o[4];
            if (o[4] > mpyr) mpyr = o[4];
            if ((!x11 && !x720 && o[1] < fmin) || ((o[8] & 8u) && o[3] < fmin) || (fire && !x11 && o[2] < fmin)) bfps++;
            if (x720 && !x11 && o[1] < fmin) bsw720++;
            if (o[4] > PYR_MAX) bpyr++;
            if (o[7] && fire && !x11) nfz++;
            if (!(o[8] & 1u) || (o[8] & 2u)) nlv++;
            if (o[9] != first6804) nmode++;
        }
        if (fmin != FPS_MIN) t0_log("   prah snimku LV %d/s (rezim %d.%03d sn/s, jinak %d)\n", (int)fmin, ms_fps / 1000, ms_fps % 1000, (int)FPS_MIN);   /* MX2 */
        int still = snap_have[1] && snap_have[2] && !memcmp(snap[1], snap[2], SNAP_SZ);   /* T2v16: snimky L/M se zapisuji nize (reference / odchylka) */
        int bad = 0;
        if (n < 3) bad |= F_LVOFF;
        if (n && bfps * 10 > n) bad |= F_LVFPS;
        if (n && x720 && ssw && bsw720 * 10 > n) bad |= F_LVFPS;   /* HFR1: lvfix sw v rezimu pocita ⇒ plati prah jako jinde */
        if (n && (spyr > (uint32_t)n || bpyr * 10 > n)) bad |= F_LVLAG;
        if (n && spyr * 10u / (uint32_t)n > step_pyr10) step_pyr10 = spyr * 10u / (uint32_t)n;   /* 40p souhrn */
        if (nfz) bad |= F_LVFZ;
        if (nlv) bad |= F_LVOFF;
        if (nmode) bad |= F_MODE;
        if (still) bad |= F_LCDSTILL;
        const int bmb = bm_end(now - ms_t0); if (bmb) bad |= F_BMP;   /* T2F S2: BMP vrstva (radky BMP1) */
        /* T2v16: zivost LCD po 100 ms a metriky obrazu (M = konec okna) proti 1. oknu rezimu */
        const uint32_t frz = lw_seen ? lw_max : 0u;
        if (frz >= LCDF_MS) bad |= F_LCDFRZ;
        if (frz > ag_frz) { ag_frz = frz; ag_frzs = (uint32_t)step_no(); }
        {   im_t m = { 0, 0, 0, 0 }; const int have = snap_have[2], ref = have && !im_have; int dev = 0;
            if (have) { im_calc(snap[2], &m); dev = im_dev(&m); if (ref) { im_ref = m; im_have = 1; } }
            if (dev) { step_warn |= W_IMG; ag_img++; }
            const int dk = lw_evms && lw_dark * 2u > lw_evms; if (dk) ag_dark++; ag_win++;
            t0_log("   obraz LCD: stal max %d ms (rozjezd %d s: %d ms, INFO), tma (nehodnoceno) %d z %d ms%s | Y %d U %d V %d dH %d.%d%s (ref Y %d U %d V %d dH %d.%d) ⇒ %s\n", (int)frz, (int)MEAS_GRACE, (int)lw_gmax, (int)lw_dark, (int)lw_evms, dk ? " = ZIVOST NEHODNOCENA (tmava scena)" : "",
                   m.y, m.u, m.v, m.dh / 10, m.dh % 10, have ? (ref ? " = reference rezimu" : "") : " (bez snimku)", im_ref.y, im_ref.u, im_ref.v, im_ref.dh / 10, im_ref.dh % 10,
                   frz >= LCDF_MS ? "CHYBA: LCD stal" : dev ? "INFO: odchylka obrazu" : "OK");
            if (lw_yn) t0_log("   BARVA1 LV: Y %d U %d V %d (n %d) %s ISO %d\n", (int)(lw_ysum / lw_yn), bv_rdiv(lw_usum, 192 * (int32_t)lw_yn),
                              bv_rdiv(lw_vsum, 192 * (int32_t)lw_yn), (int)lw_yn, bv_gn[bv_grp(SC[sc].st[step_i].name)], (int)lens_info.raw_iso);   /* 6 konverzi = 6 argumentu */
            lw_glog();
            if ((int)frz > es7_sfrz) es7_sfrz = (int)frz;   /* FX834: max stani LCD v kroku (ES720-LV rameno) */
            if (hb_n) hb_log();
            if (sc == 2 && (t2_run == T2P_HDF || t2_run == T2P_HDW)) hdf_log(have ? snap[2] : 0);   /* HDF: platno HDMI, obdelnik obrazu, HDOG citace */
            if (sc == 2 && t2_run == T2P_RE) hdf_log(have ? snap[2] : 0);
            if (sc == 2 && (t2_run == T2P_HDF || t2_run == T2P_HDW)) w13_log();
            if (sc == 2 && (t2_run == T2P_RE || t2_run == T2P_X0H || t2_run == T2P_HDF)) x5f_log();
            mz_t mz = { 0, 0, 0, 0, -1 }; int mv = 0; const char *mzs = "M";   /* MZ1: mozaika na snimku M (konec okna) a L (po rozjezdu / 1. magenta vzorek) */
            if (have) { mz_calc(snap[2], &mz); mv = mz_v(&mz); }
            if (snap_have[1]) { static mz_t z1; mz_calc(snap[1], &z1); const int v1 = mz_v(&z1); if (v1 > mv || (!have && v1 >= mv)) { mv = v1; mz = z1; mzs = "L"; } }
            if (mv == 2 && hd7_prog) mv = 1;   /* HD7: snimek z bufferu HDMI 720p podle ML vram (1920x540) neni geometrie EEKO (rozted 1280) ⇒ MZ1 jen INFO */
            if (mv == 2 && sc == 2 && t2_run == T2P_HDF && hdf_a_step == step_i) { mv = 1; ag_mg++; }   /* HDF rameno A: mozaika = nahled Canonu (dnesni stav) ⇒ INFO */
            else if (mv == 2) { step_bad2 |= F2_MOSAIC; ag_mz++; ag_mzs = (uint32_t)step_no(); } else if (mv == 1) { ag_mg++; if (!hd7_prog && lw_mg && lw_mg * 2u < lw_mgn) step_warn |= W_MG; }   /* MG1: ruzova scena = magenta ve vetsine vzorku (INFO) */
            if (x720 || mv || lw_mg)
                t0_log("   mozaika LCD (MZ1, snimek %s): magenta bloku %d, radku %d, sev %d promile (r %d), aktivni radku %d | vzorku LCD s magentou %d z %d (max bodu %d, 1. za %d ms) ⇒ %s\n",
                       mzs, mz.blk, mz.rows, mz.seam, mz.srow, mz.act, (int)lw_mg, (int)lw_mgn, (int)lw_mgmax, lw_mg ? (int)(lw_mgt - ms_t0) : -1,
                       mv == 2 ? "CHYBA: mozaika (magenta + posunute dlazdice)" : (mv == 1 && (step_warn & W_MG)) ? "VAROVANI: magenta obcas bez svu (mozaika se svislym svem?)" : mv == 1 ? "INFO: magenta bez svu (scena / celoplosny nadech?)" : "OK");   /* 1 %s + 9 %d + 1 %s = 11 argumentu */
            if (&lvfix_es2l[0] && lvfix_es2l[1] != es2l0[1])   /* ES2L (dukaz ucinku): zbrojeni ch4 pri x5 STOP v tomto okne */
                t0_log("   ES2L (2K 1:1, ch4 pri x5 STOP) v okne: STOP %d, zbrojeno %d, ch4 bezel po v1 (abort) %d, bezel i po abortu %d, bez cile %d | ML slurp preskocen %d, nase zbrojeni nevyuzito %d, STOP bez podminek %d, duvody OR %x, x5a1_wt %d\n",
                       (int)(lvfix_es2l[0] - es2l0[0]), (int)(lvfix_es2l[1] - es2l0[1]), (int)(lvfix_es2l[2] - es2l0[2]), (int)(lvfix_es2l[3] - es2l0[3]),
                       (int)(lvfix_es2l[4] - es2l0[4]), (int)(lvfix_es2l[5] - es2l0[5]), (int)(lvfix_es2l[6] - es2l0[6]), (int)(lvfix_es2l[9] - es2l0[9]),
                       (unsigned)lvfix_es2l[7], (int)lvfix_es2l[8]);   /* 10 konverzi = 10 argumentu */
            if (mz2_t[0]) {   /* MZ2 (recon, INFO): kdy a s jakymi registry */
                t0_log("   MZ2 (INFO): magenta vzorku v rozjezdu %d, hodnocenych %d | 1. +%d ms, posledni +%d ms, cisty po ni +%d ms (-1 = nebyl) | okno od %d ms\n",
                       (int)lw_mgr, (int)lw_mg, (int)(mz2_t[0] - ms_t0), (int)(lw_mgl - ms_t0), mz2_t[1] ? (int)(mz2_t[1] - ms_t0) : -1, (int)(MEAS_GRACE * 1000u));   /* 6 konverzi = 6 argumentu */
                for (int k = 0; k < 2; k++) if (mz2_t[k])
                    t0_log("   MZ2 %s: 42744 %x | 0815C %x | 37014 %x | 37A70 %x 37B8C %x 37AD0 %x | 08184 %x | 08030 %x | 42748 %x | 38024 %x | a1 %d | push lvplay %x, REC s pushem %d\n",
                           k ? "cisty" : "magenta", (unsigned)mz2_r[k][0], (unsigned)mz2_r[k][1], (unsigned)mz2_r[k][2], (unsigned)mz2_r[k][3], (unsigned)mz2_r[k][4],
                           (unsigned)mz2_r[k][5], (unsigned)mz2_r[k][6], (unsigned)mz2_r[k][7], (unsigned)mz2_r[k][8], (unsigned)mz2_r[k][9],
                           (int)mz2_a1[k], (unsigned)mz2_pp[k], (int)mz2_pn[k]); }   /* 1 %s + 10 %x + %d + %x + %d = 14 konverzi = 14 argumentu */
            if (have && sc == 2 && (t2_run == T2P_RA || t2_run == T2P_RM) && t2_ram13()) { static mz_t zc; mz_calc(snap[2], &zc);   /* RA8: poloha obrazu (stred) na snimku M */
                const int ko = t2_r13out(t2_r13k()), p0 = ko ? (480 - ko) / 4 : 46, p1 = ko ? p0 + ko / 2 - 1 : 192;   /* U7: vystup 720 x ko centrovany (snimek = LCD / 2); 2.46 = pas 46..192 [M] */
                const int sok = zc.a0 >= p0 - 3 && zc.a0 <= p0 + 3 && zc.a1 >= p1 - 3 && zc.a1 <= p1 + 3;
                t0_log("   STRED snimek M: aktivni radky %d..%d z %d (stred %d, aktivnich %d) | predikce %d..%d ⇒ %s\n", zc.a0, zc.a1, (int)SNAP_H, (zc.a0 + zc.a1) / 2, zc.act, p0, p1,
                       sok ? "OK" : "INFO: mimo predikci (tma u okraje sceny?)"); }   /* 8 konverzi = 8 argumentu */
            if (have && (ref || dev || mv || frz >= LCDF_MS || still || bmb || t2_run == T2P_KDS || t2_run == T2P_HDF || t2_run == T2P_HDW || t2_run == T2P_RA || t2_run == T2P_RM || t2_run == T2P_RE || t2_run == T2P_X0H || (hp1_arm && t2_run == T2P_V720))) {   /* FX820: rameno B vzdy (R-B / F-H offline) */   /* T2F S2: + CHYBA BMP (snimek M k BMP snimku) */   /* snimky na kartu: reference rezimu (M), pri odchylce / stani oba; K-D (FX719): v casti schody VZDY M (detektor svisleho rozmazani) */   /* MZ1: + mozaika / magenta */
                if (dev || mv || frz >= LCDF_MS || still) { snap_write_lv(1, "L"); ag_nsnap++; }
                snap_write_lv(2, "M"); ag_nsnap++; }
        }
        if (x720 || (lw_seen && lw_rmax >= LCDF_MS && frz < LCDF_MS)) {   /* LZ1: zivost LCD po radcich mrizky a navraty na buffer (CHYBA jen v casti 720p HFR, kde je kalibrovano; jinde INFO) */
            const uint32_t evs = lw_evms / 1000u, lim = evs > 1u ? evs : 1u;   /* opakovani: prumer <= 1/s (jako pyramida) */
            const int part = lw_seen && frz < LCDF_MS && lw_rmax >= LCDF_MS, lag = lw_seen && frz < LCDF_MS && lw_rv >= 10u && lw_rs > lim;
            const int x72l = x720 && !hd7_prog;   /* HD7: LZ1 kalibrovano na LCD 720x480; na HDMI 720p (rozted 1280, cerne pasy) jen INFO */
            if (x72l && !x11 && part) { step_bad2 |= F2_LCDPART; ag_lp++; if (lw_rmax > ag_lpm) { ag_lpm = lw_rmax; ag_lps = (uint32_t)step_no(); } }
            if (x72l && !x11 && lag) { bad |= F_LVLAG; ag_lag++; }
            t0_log("   LCD zivost 720p (LZ1): navratu na buffer beze zmeny %d z %d (prah %d ms, limit %d) | radek mrizky bez zmeny max %d ms (r %d, Y %d) ⇒ %s\n",
                   (int)lw_rs, (int)lw_rv, (int)lz_gap(), (int)lim, (int)lw_rmax, (int)lw_rmr, (int)lw_rmy,
                   frz >= LCDF_MS ? "LCD stoji cely (radek obraz LCD)" : part ? (x72l ? "CHYBA: LCD castecne stoji" : "INFO: LCD castecne stoji") : lag ? (x72l ? "CHYBA: LCD opakuje snimky" : "INFO: LCD opakuje snimky")
                   : lw_rs ? "INFO: opakovany buffer" : "OK");   /* 7 %d + 1 %s = 8 argumentu */
        }
        if (x720 && !x11) {   /* HR1: vrstva 1 (VD / vsync / develop po s, bez haku) misto „sw nehodnoceno“ */
            const uint32_t c = hr_cil(), pr = c * 9u / 10000u;
            const int hb = hr_n >= 3u && pr && (hr_bvs * 10u > hr_n || (hr_nal >= 3u && hr_bal * 10u > hr_nal));
            if (hb) { bad |= F_LVFPS; ag_hr++; }
            t0_log("   LV 720p bez haku (HR1, %d s): VD %d..%d vsync %d..%d alloc MEMNAVI %d..%d /s, cil %d.%03d (prah %d) | pod prahem VD %d (INFO) vsync %d alloc %d z %d s | vsync < VD %d s | alloc = fps (vstup developu stoji) %d s ⇒ %s\n",
                   (int)hr_n, hr_mn[0] == 0xFFFFu ? -1 : (int)hr_mn[0], (int)hr_mx[0], hr_mn[1] == 0xFFFFu ? -1 : (int)hr_mn[1], (int)hr_mx[1], hr_mn[2] == 0xFFFFu ? -1 : (int)hr_mn[2], (int)hr_mx[2],
                   (int)(c / 1000u), (int)(c % 1000u), (int)pr, (int)hr_bvd, (int)hr_bvs, (int)hr_bal, (int)hr_nal, (int)hr_ev, (int)hr_ast,
                   hr_n < 3u || !pr ? "nehodnoceno (malo sekund / cil fps neznamy)" : hb ? "CHYBA: LV vynechava snimky" : hr_ast ? "INFO: vstup developu stoji (alloc = fps)" : "OK");   /* 16 %d + 1 %s = 17 argumentu */
        }
        if (pl_wa) { const int pm = pl_log();   /* PL1: plynulost LCD po snimcich (vsechna okna LV, i 1080p = reference) */
            const int prod = !T2P_IS_720(t2_run) || !&lvfix_hp1_on || lvfix_hp1_on;   /* 720p: rameno A (HP1 0) = nahled Canonu, ne produkt => jen INFO */
            if (pm >= 0 && pm < PL_GATE && prod && (t2_run == T2P_CR || t2_run == T2P_V720 || t2_run == T2P_HO)) { step_bad2 |= F2_PL1; t0_log("   PL1 BRANA (cast plynulosti): %d promile < %d => CHYBA\n", pm, PL_GATE); } }   /* CR1: user 22.12. plynulost nezhorsit */
        if (st1_wa) {   /* ST1 (FX836): kruh 64 snimku (alloc delta + zasah slurpu predchoziho snimku: R zive prezbrojeni, A abort SLW720, S vynechano) */
            static char sb[132]; int on = -1, nr = 0, na = 0, ns = 0, lr = -1;
            const uint32_t end = st1_frz ? st1_frz : st1_pos, n = end < 64u ? end : 64u;
            for (uint32_t i = 0; i < n; i++) { const uint8_t e = st1_r[(end - n + i) & 63u]; const uint32_t d = e & 15u;
                sb[2u * i] = (char)(d < 10u ? '0' + d : 'a' + d - 10u); sb[2u * i + 1u] = (e & 0x10u) ? 'R' : (e & 0x20u) ? 'A' : (e & 0x40u) ? 'S' : '.'; }
            sb[2u * n] = 0;
            if (st1_frz && n >= 8u) { on = (int)n - 8; for (int i = 0; i < on; i++) { const uint8_t e = st1_r[(end - n + (uint32_t)i) & 63u]; if (e & 0x10u) { nr++; lr = i; } if (e & 0x20u) na++; if (e & 0x40u) ns++; } }
            t0_log("   ST1 (FX836): snimku %d, s alloc <= 1 %d | nastup stani %s (v %d ms okna) | pred nastupem %d sn.: zive prezbrojeni R %d (posledni %d sn. pred), abort A %d, vynechano S %d | kruh: %s\n",
                   (int)st1_fr, (int)st1_lowt, st1_frz ? "ANO" : (st1_lowt >= 8u && st1_hi < 16u) ? "od zacatku okna" : "ne", st1_frz ? (int)(st1_ft - ms_t0) : -1,
                   on, nr, lr >= 0 ? on - lr : -1, na, ns, sb);   /* 2 %d + 1 %s + 6 %d + 1 %s = 10 argumentu */
            if (t2_run == T2P_HO && st1_fr >= 1000u && (!&lvfix_hp1_on || lvfix_hp1_on)) {
                const uint32_t v10 = st1_lowt * 10000u / st1_fr; const int vb = st1_lowt * 1000u > ST_GATE * st1_fr;
                if (vb) step_bad2 |= F2_PL1;
                t0_log("   ST1 BRANA: vynechano %d.%d promile snimku (mez %d) => %s\n", (int)(v10 / 10u), (int)(v10 % 10u), (int)ST_GATE, vb ? "CHYBA" : "OK"); }   /* 3 %d + 1 %s = 4 argumenty */
            r9_win_log();   /* R5994 */
            hw1_log();
        }
        uint32_t d = n ? (uint32_t)n : 1u; reasons(bad, r, sizeof(r));
        t0_log("   LV %s %d s (%d s hodnoceno, %s 6804 %x%s%s): sw %d.%d full %d.%d lcd %d.%d /s | pyr prum %d.%d max %d (s>%d: %d) | fz %d s | bez LV %d s | SSLT epizod +%d | LCD %s (zobrazovany buffer zmen %d, vram %x %x, disp %x %x) | HEAD1 %d (shadow %d, seznamu 1x3 %d) ⇒ %s%s\n",
               ms_ctx, (int)(ms_len / 1000u), n, x11 ? "1x1" : fire > 0 ? "FIRE" : fire == 0 ? "nativ" : "?", (unsigned)first6804,
               x11 ? ", sw/full/fz lvfix nepocita" : (x720 && !ssw) ? ", sw lvfix v 720p nepocita - hodnoti HR1 (radek LV 720p bez haku)" : fire > 0 ? "" : ", full/fz jen FIRE", lcdm ? "" : ", lcd nemereno (DIAG 0)",
               (int)(ssw / d), (int)(ssw * 10u / d % 10u), (int)(sfull / d), (int)(sfull * 10u / d % 10u), (int)(slcd / d), (int)(slcd * 10u / d % 10u),
               (int)(spyr / d), (int)(spyr * 10u / d % 10u), (int)mpyr, (int)PYR_MAX, bpyr,
               nfz, nlv, (int)(ep1 - ep0), still ? "STOJI" : "bezi", (int)ms_dchg, (unsigned)snap_va[1], (unsigned)snap_va[2], (unsigned)snap_da[1], (unsigned)snap_da[2],
               &crop_h1_cur ? crop_h1_cur : -1, (int)shamem_read(0xC0F07050u), CT ? *CT->h1n : -1, bad ? "CHYBA: " : "OK", r);
        if (pq_any || (sc == 2 && t2_run == T2P_PY)) {   /* PY1: kdy po startu okna LV develop opakoval vystup (C0F26308 beze zmeny mezi STOPy) */
            static char pq_s[180]; int m = 0; pq_s[0] = 0;
            for (uint32_t i = 0; i < pq_n && m < 160; i++) m += snprintf(pq_s + m, sizeof(pq_s) - m, " %d:%d", (int)((int32_t)(pq_t[i] - ms_t0)), (int)pq_v[i]);
            t0_log("   PY1 pyr/s (ms:n):%s\n", pq_s); }   /* 1 konverze = 1 argument; ms od startu okna, prvni 3 s = rozjezd (nehodnoceno) */
        if (!T2P_IS_HZ(t2_run) || bad)   /* HZ1: v ping-pongu (100 kroku, 2 presety) jen pri chybe */
        t0_log("   LCD podpis (EEKO, INFO): 11590 %x 112C8 %x 11308 %x | EEKO radek mi %d/%d p5 %d | 11588 %x 118B0 %x 11314 %x 04010 %x 11410 %x maska %x\n", (unsigned)shamem_read(0xC0F11590u), (unsigned)shamem_read(0xC0F112C8u), (unsigned)shamem_read(0xC0F11308u),
               (int)*(volatile uint32_t *)0x41E8054Cu, (int)*(volatile uint32_t *)0x41E80550u, (int)*(volatile uint32_t *)0x41E805CCu,
               (unsigned)shamem_read(0xC0F11588u), (unsigned)shamem_read(0xC0F118B0u), (unsigned)shamem_read(0xC0F11314u), (unsigned)shamem_read(0xC0F04010u), (unsigned)shamem_read(0xC0F11410u), (unsigned)*(volatile uint32_t *)0x41E80548u);   /* FX812: vystup LCD + FACE + maska EEKO (0x01E80548, ceka na IRQ histogramu bit 0x80) */   /* FX811: stav EEKO 0x01E8053C +0x10 mi1, +0x14 mi2, +0x90 p5 (FUN_01e17834: vstup W = row[p5], H = row[p5 + 2]) — necache alias, jen cteni */   /* T2v17 (R1): nativ 720x480 027F03BF/00550304/00550304, 1x3 16:9 08D9054F/001C0911/00550311; zastaraly te2 = 112C8 z druheho rezimu */
        if (sc == 2) face3_log();   /* FACE3: citace opravy kratkeho obrazu FaceYuv */
        if (!T2P_IS_HZ(t2_run) || bad) pp_log();   /* PIPE1 (FX813) */
        if (pp_hp1 || bad) pe_log();   /* PIPE2/PIPE3 (FX814): jen ramena HP1 a CHYBA */
        if (sc == 2 && (T2P_IS_HZ(t2_run) || (bad & (F_LCDSTILL | F_LCDFRZ)))) hz_log(now - ms_t0);   /* HZ1: sonda za okno (brana jen u stojiciho LCD) */
        step_bad |= bad; snap_have[1] = snap_have[2] = 0;
        act_next(now); return; }
    case ST_HZW: {   /* HZ2: 1× za s: dobra sekunda = stav30 4 a MEMNAVI alloc >= 100/s (OK 191–195, zamrz 24 [M]); faze 0 hlidani, 9 drzeni po OK */
        {   const uint32_t da = disp_addr(); if (da != hw_dlast) { hw_dchg++; hw_dlast = da; } }
        if (now - hw_al_t < 1000u) return;
        {   const uint32_t al = hz_alloc(), dt = now - hw_al_t, vd = *(volatile uint32_t *)0x25EF4u, vs = hz_vs;
            hw_rate = (al - hw_al0) * 1000u / dt; hw_vs_rate = (vs - hw_vs0) * 1000u / dt; hw_vd_rate = (vd - hw_vd0) * 1000u / dt; hw_vs0 = vs; hw_vd0 = vd; hw_al0 = al; hw_al_t = now; }
        const uint32_t kn = &lvfix_hz[0] ? lt_hz[HZ_K1N] : 0u; const int live = kn != hw_kn, good = live && hz_s30() == 4u && hw_rate >= 100u; hw_kn = kn;
        if (!live && now - st_t >= 3000u && hw_ph == 0) { step_bad |= F_MODE; t0_log("   HZ2: sonda lvfix_hz nezije (bez debug kitu / hz1 0) - start Evf nelze hodnotit\n"); act_next(now); return; }
        if (hw_ph == 9) {   /* drzeni po OK (a1 se rozjede ~3,4-3,9 s po prepnuti [M]) */
            if (now - hw_okt < (uint32_t)cur_act()->c * 1000u) return;
            t0_log("   HZ2 OK (%d. prepnuti): dobra sekunda %d ms po zacatku hlidani | na konci stav30 %d alloc %d/s disp zmen %d | GC +2C %x +34 %x +38 %x +28 %x | LastRamClear %x %x | vzorku stavu 0:%d 1:%d 2:%d 3:%d 4:%d\n", hz2_n, (int)(hw_okt - st_t),
                   (int)hz_s30(), (int)hw_rate, (int)hw_dchg, (unsigned)lt_hz[HZ_K2G + 3], (unsigned)lt_hz[HZ_K2G + 5], (unsigned)lt_hz[HZ_K2G + 6], (unsigned)lt_hz[HZ_K2G + 2], (unsigned)lt_hz[HZ_K2G + 17], (unsigned)lt_hz[HZ_K2G + 18],
                   (int)(lt_hz[HZ_K2S] - hzS[HZ_K2S]), (int)(lt_hz[HZ_K2S + 1] - hzS[HZ_K2S + 1]), (int)(lt_hz[HZ_K2S + 2] - hzS[HZ_K2S + 2]), (int)(lt_hz[HZ_K2S + 3] - hzS[HZ_K2S + 3]), (int)(lt_hz[HZ_K2S + 4] - hzS[HZ_K2S + 4]));
            if (&lvfix_hz[0] && (lt_hz[HZ_K3] & 0xAu) == 0xAu && lt_hz[HZ_K3 + 11] != lt_hz[HZ_K3 + 13]) {   /* WF2: CC rezim RSHD != rezim DSTOCK na konci OK prepnuti */
                hz2_ccmis++; t0_log("   HZ2 CC NEODPOVEDEL (%d): rezim ColorController %x != DSTOCK %x, CC+14 %d — LV presto bezi (waitflag %d)\n", hz2_ccmis, (unsigned)lt_hz[HZ_K3 + 11], (unsigned)lt_hz[HZ_K3 + 13],
                                        (int)lt_hz[HZ_K3 + 9], (int)((lt_hz[HZ_K3 + 20] >> 16) & 0xFFu)); }
            hz2_regs("OK"); hz2_aewb("OK"); hz2_ccq("OK"); hz_log(now - st_t); act_next(now); return; }
        if (hw_ph == 0) {
            if (good) { hz2_n++; hw_okt = now; hw_ph = 9; return; }
            if (now - st_t < 5000u) return;
            hz2_n++; hz2_frz++; step_bad |= F_LCDFRZ;   /* 5 s bez dobre sekundy (7 s po konci prepnuti) = zamrzly start */
            t0_log("   HZ2 ZAMRZ %d (z %d prepnuti): 5 s bez dobre sekundy\n", hz2_frz, hz2_n);
            hz2_dump("pasivne"); hz_log(now - st_t);
            snap_take(1); snap_write_lv(1, "L"); ag_nsnap++; snap_have[1] = 0;
            hz2_stuck = 1; act_next(now); return; }
        return; }
    case ST_ZBS: zbs_tick(now); return;   /* ZBS */
    case ST_FIN:   /* T2v16: vysledek posledniho zaseku lvfix chodi ~8 s po bounce ⇒ max 12 s pockat, pak verdikt */
        if (lad_pending() && now - st_t < 12000u) return;
        t0_final(now); return;
    case ST_R13: {   /* FR1: ceka na ocekavany stav nejdele R13_TO od konce prepnuti; Full z RAM = az s 1. snimkem z RAM (overlay_og 2) */
        const int on = t2_ram13(), k = &overlay_og ? overlay_og() : -1, c169 = r13_want == 3, rk = c169 ? 7 : t2_r13k();
        const uint32_t sg = (uint32_t)shamem_read(0xC0F11590u), ck = &lvfix_c169 ? lvfix_c169 : 0xFFu;
        const int lcd = sg == t2_r13sig(rk) && ck == (uint32_t)rk;   /* U7: sada vyrezu LCD (2.46 / Full LL v 3x3 = 0) a podpis po initu */
        const uint32_t ro = (uint32_t)shamem_read(0xC0F06804u);
        const int rok = c169 || ro == t2_r13ro(), ok = c169 ? (!on && lcd) : (on == r13_want && rok && (!r13_want || (k == 2 && lcd)));
        if (!ok && now - st_t < R13_TO) return;
        t0_log("   FULL RAM: ceka %s, bezi %s za %d ms (mez %d) | crop_ram13_lv %d, volby => RAM %d, ext %x, overlay_og %d | prepnuti do RAM %d, z RAM %d | Data format %d, mlvl_bpp %d ⇒ %s\n",
               c169 ? "3x3 16:9 C169" : r13_want ? "Full z RAM" : "Full LL", on ? "Full z RAM" : "Full LL", (int)(now - st_t), (int)R13_TO, &crop_ram13_lv ? crop_ram13_lv : -1,
               &crop_mood_ram13 ? crop_mood_ram13() : -1, &lvfix_ext ? (unsigned)lvfix_ext : 0u, k, &crop_ram13_sw[0] ? (int)crop_ram13_sw[0] : -1,
               &crop_ram13_sw[0] ? (int)crop_ram13_sw[1] : -1, menu_get_value_from_script("RAW video", "Data format"), &mlvl_bpp ? mlvl_bpp() : -1, ok ? "OK" : "CHYBA");   /* 13 konverzi = 13 argumentu */
        if (r13_want) t0_log("   FULL RAM LCD (U7): sada vyrezu %d (ceka %d), 11590 %x (ceka %x), vystup 720 x %d ⇒ %s\n", (int)ck, rk, (unsigned)sg, (unsigned)t2_r13sig(rk),
                             rk ? t2_r13out(rk) : 480, lcd ? "OK" : "CHYBA");   /* 6 konverzi = 6 argumentu */
        if (!c169) t0_log("   FULL RAM CTENI (RC5U): pomer %d, 6804 %x (ceka %x), RAW %d x %d ⇒ %s\n", &crop_rec_ratio ? crop_rec_ratio() : -1, (unsigned)ro, (unsigned)t2_r13ro(),
                          raw_info.width, raw_info.height, rok ? "OK" : "CHYBA");   /* 6 konverzi = 6 argumentu */
        if (!ok) step_bad |= F_MODE;
        act_next(now); return; }
    case ST_MASH: {   /* MS1: stisky, pak usazeni + oprava jako user */
        const uint32_t k = ms_c & 0xFFu, n = (ms_c >> 8) & 0xFFu, g = ((ms_c >> 16) & 0xFFu) * 10u;
        if (RECORDING != ms_rec0) { if (RECORDING) ms_recn++; ms_rec0 = RECORDING; }
        if (lv_dispsize == 10) ms_ds10 = 1;
        { const uint32_t l = lv ? 1u : 0u; if (l != ms_lv0) { if (ms_memh()) { if (l) ms_lvs++; else ms_lvh++; } ms_lv0 = l; } }
        if (shooting_type != ms_st0) { if (!shooting_type) ms_t0n++; ms_st0 = shooting_type; }
        if (ms_np < n) {
            if (ms_np && now - ms_t < g) return;
            { const int kk = k >= 100u ? ms_mix[k - 100u][ms_np % 8u] : (int)k; module_send_keypress(kk); if (kk == MODULE_KEY_INFO) { if (!ms_info) { ms_dm0 = lv_disp_mode; ms_inf = 0; } ms_info = 1; } ms_ev((uint32_t)kk, s.on || s.req); }
            ms_np++; ms_t = ms_t0 = now; return; }
        if (ms_c >> 24) { t0_log("   MS1 klavesa %d: %d stisku po %d ms, bez usazeni | REC %d\n", (int)k, (int)n, (int)g, RECORDING ? 1 : 0); ms_sum();
            /* MS2 (FX1053 [M] Stress ISO krok 34): navazujici A_MASH hned, bez cekani na klidne LV — REC z 1. stisku bezi (start +0,8 s) a idle cekani
             * („recording“) by „mix pri REC“ nikdy nespustilo (45 s, CHYBA); FX1043 prosel jen proto, ze 1. stisk spolkl zamek Saving */
            act_i++; { const act_t *na = cur_act(); if (na && (na->a == A_MASH || na->a == A_CMS)) { act_run(now); return; } } act_i--;
            act_next(now); return; }
        const char *why; int rdy = t2_idle(&s, &why);
        const int zn = (&overlay_bl2 ? (overlay_bl2() >> 4) & 1 : lv_dispsize == 1) && !(&crop_zm && crop_zm);   /* KC2: vychozi zoom rezimu (1x1 = 5x, jinak 1x); bez toho dalsi kroky jely v 5x [M FX1067: REC 3744x1380 misto 2.46] */
        if (rdy && !zn) { rdy = 0; why = "zoom"; }
        if (!lv) { if (!ms_nolv) ms_nolv = now | 1u; } else ms_nolv = 0;
        if (rdy) { if (!ms_ok) ms_ok = now | 1u;
            if ((int32_t)(now - ms_ok) < 2000) return;   /* KC1: se znamenkem — now | 1 muze byt now + 1 ⇒ bez nej byl klid pri sudem now preskocen [M FX1066: 10 z 12 kroku] */
            if (ms_info && lv_disp_mode != ms_dm0 && ms_inf < 4) { module_send_keypress(MODULE_KEY_INFO); ms_inf++; ms_ok = 0; return; }   /* OZ1: displej Canonu zpet jako pred klikanim (vodovaha / AF ramecek) */
            if (ms_info) { t0_log("   OZ1 INFO displej Canonu: pred klikanim %d, ted %d, navratovych stisku %d\n", ms_dm0, lv_disp_mode, ms_inf); if (lv_disp_mode == ms_dm0 && !ms_dm0) ms_info = 0; }   /* 3 = 3 */
            { const uint32_t r4 = shamem_read(0xC0F06804u); const int og = &crop_preset_index && crop_preset_index == 12;
              if (og && r4 != 0x0F5C02FEu) step_bad |= F_MODE;
              t0_log("   OZ1 geometrie po klikani: 6804 %x | seznamu x1 pri zpozdene lupe (od zapnuti) %d%s\n", (unsigned)r4, &crop_lz_n ? (int)crop_lz_n : -1, og && r4 != 0x0F5C02FEu ? " ⇒ CHYBA: 5.8K ma mit f5c02fe" : ""); }   /* 3 = 3 */
            t0_log("   MS1 klavesa %d: %d stisku po %d ms | REC startu %d | klidne LV za %d ms, oprav %d ⇒ OK\n", (int)k, (int)n, (int)g, (int)ms_recn, (int)(ms_ok - ms_t0), (int)ms_fix);
            if (&crop_preset_index && crop_preset_index == 12) {   /* RZ1: start REC v 10x nemohl uspet, uvolnil pamet a nahled prisel az po pojistce krytu [M FX1069 krok 17] */
                const int nq = &mlvl_qrec[0] ? (int)(mlvl_qrec[0] - ms_qr0) : -1, nh = &mlvl_mem[0] ? (int)(mlvl_mem[5] - ms_hl0) : -1, ns = &mlvl_rd2[0] ? (int)(mlvl_rd2[0] - ms_rd0) : 0,
                    fr = &mlvl_tc[0] ? (int)mlvl_tc[11] : -1, bf = &mlvl_tc[0] ? (int)mlvl_tc[12] : -1, empty = ns > 0 && mlvl_rd2[1] && bf == 1 && fr >= 0 && fr <= 2,   /* RL1: start bez slotu */
                    bad = (ns > 0 && !mlvl_rd2[1]) || empty || (k == MS_Z10REC && (ms_recn || nq != 1 || !ms_ds10));
                if (bad) step_bad |= F_MODE;
                t0_log("   RZ1 5.8K: 10x videno %d, REC odmitnuto %d, obnova pameti v klidu %d (INFO) | raw detect startu %d, posl. ok %d za %d ms | RAW buffer pokusu %d ok %d, posl. t %d (konec klikani t %d) ⇒ %s\n",
                       (int)ms_ds10, nq, nh, &mlvl_rd2[0] ? (int)mlvl_rd2[0] : -1, &mlvl_rd2[0] ? (int)mlvl_rd2[1] : -1, &mlvl_rd2[0] ? (int)mlvl_rd2[3] : -1,
                       &mlvl_og1[0] ? (int)mlvl_og1[0] : -1, &mlvl_og1[0] ? (int)mlvl_og1[1] : -1, &mlvl_og1[0] ? (int)mlvl_og1[6] : -1, (int)ms_t0, bad ? "CHYBA" : "OK");   /* 11 = 11 */
                if (ns > 0) t0_log("   RL1 klip: startu %d, snimku posledniho %d, buffer full %d | prealokaci odlozeno za start REC v kroku %d%s\n", ns, fr, bf,
                       &mlvl_rsg[0] ? (int)(mlvl_rsg[4] - ms_rg4) : -1, empty ? " ⇒ CHYBA: prazdny klip" : "");   /* 5 = 5 */
                if (&mlvl_rsg[0]) t0_log("   RG1 mezera REC -> PREPARING: posledni %d ms, max od zapnuti %d ms | spolknuto v mezere v kroku: lupa %d, druhy REC %d\n",
                       (int)mlvl_rsg[0], (int)mlvl_rsg[1], (int)(mlvl_rsg[3] - ms_rg3), (int)(mlvl_rsg[2] - ms_rg2)); }   /* 4 = 4 */
            if (k == MS_RECPLAY || k == MS_RECMENU) {   /* KC1: klip se ma nahrat a PLAY / MENU pri rozjezdu spolknout */
                const int nb = &lvfix_kp1[0] ? (int)(lvfix_kp1[0] - ms_kp0) : -1, fr = &mlvl_tc[0] ? (int)mlvl_tc[11] : -1, ok = ms_recn == 1 && nb >= 1 && fr > 0;
                if (!ok) step_bad |= F_MODE;
                t0_log("   KC1 REC + PLAY / MENU: REC startu %d (ceka 1), klaves blokovano %d (ceka >= 1), snimku klipu %d (ceka > 0) ⇒ %s\n", (int)ms_recn, nb, fr, ok ? "OK" : "CHYBA"); }   /* 4 = 4 */
            if (k == MS_RUNPLAY || k == MS_RUNMENU) {   /* CW1: REC opravdu bezel, kdyz prislo PLAY / MENU */
                const int fr = &mlvl_tc[0] ? (int)mlvl_tc[11] : -1, ok = ms_recn == 1 && fr > 0;
                if (!ok) step_bad |= F_MODE;   /* jen z x1 */
                t0_log("   CW1 REC startu %d (ceka 1), snimku klipu %d (ceka > 0), LV stop pri drzene pameti %d ⇒ %s\n", (int)ms_recn, fr, (int)ms_lvh, ok ? "OK" : "CHYBA"); }   /* 4 = 4 */
            if (&mlvl_cw[0] && (mlvl_cw[2] || mlvl_cw[4])) step_bad |= F_MODE;   /* CW1: komprese nedobehla pred uvolnenim pameti */
            ms_sum(); act_next(now); return; }
        ms_ok = 0;
        if (now - ms_t0 > 45000u) { step_bad |= F_MODE;
            t0_log("   MS1 klavesa %d: %d stisku | po 45 s neni klidne LV: %s (oprav %d, REC startu %d) ⇒ CHYBA\n", (int)k, (int)n, why, (int)ms_fix, (int)ms_recn);
            ms_sum(); act_next(now); return; }
        if (now - ms_t < 4000u || ms_fix >= 6u || s.switching) return;
        const char *f = 0; uint32_t fc = 0;
        if (RECORDING) { schedule_movie_end(); f = "REC stop"; fc = 1; }
        else if (s.on || s.req) { T->quit(); f = "prehravac quit"; fc = 2; }
        else if (gui_menu_shown()) { gui_stop_menu(); f = "ML menu zavrit"; fc = 3; }
        else if (is_play_mode()) { module_send_keypress(MODULE_KEY_PLAY); f = "Canon PLAY"; fc = 4; }
        else if (!lv && ms_nolv && now - ms_nolv > 6000u) { module_send_keypress(MODULE_KEY_MENU); f = "Canon MENU"; fc = 5; }
        else if (lv && lv_dispsize != 1 && !zn) { set_lv_zoom(1); f = "lupa x1"; fc = 6; }
        if (f) { ms_ev(0xE0u | fc, s.on || s.req); ms_fix++; ms_t = now; t0_log("   MS1 oprava %d: %s (%s)\n", (int)ms_fix, f, why); }
        return; }
    case ST_KEYW: {   /* PR1 / PR2: A_KEY = pockat na volnou klavesnici (zamek overlaye, max 8 s), stisk, cekat; dalsi stisk, dokud lupa neni zpet na vychozim
                       * zoomu (>= 2 stisky) / Canon MENU neni zpet v LV (>= 2 stisky), max kw_n; A_WAIT = jen cekat */
        if (kw_key && !kw_ph) {
            const int kl = &overlay_keylock ? overlay_keylock() : 0;
            if (kl && now - kw_t < 8000u) return;
            bl2_mark(kw_key == MODULE_KEY_PRESS_ZOOMIN ? 'z' : kw_key == MODULE_KEY_MENU ? 'n' : 'k');
            module_send_keypress(kw_key); kw_ph = 1; kw_np++;
            t0_log("   klavesa %s %d/%d (zamek overlaye %d, cekal %d ms) | lv %d ds %d 6804 %x\n", kw_key == MODULE_KEY_PRESS_ZOOMIN ? "lupa" : kw_key == MODULE_KEY_MENU ? "MENU" : "?",
                   kw_np, kw_n, kl, (int)(now - kw_t), lv ? 1 : 0, lv_dispsize, (unsigned)shamem_read(0xC0F06804u));   /* 8 konverzi = 8 argumentu */
            kw_t = now; return; }
        if (now - kw_t < kw_ms) return;
        if (kw_key) {
            const int zm = kw_key == MODULE_KEY_PRESS_ZOOMIN, mn = kw_key == MODULE_KEY_MENU, done = zm ? (kw_np >= 2 && lv_dispsize == kw_ds0) : mn ? (kw_np >= 2 && lv) : 1;
            if (!done && kw_np < kw_n) { kw_ph = 0; kw_t = now; return; }
            if (!done) { step_bad |= F_MODE; t0_log("   klavesa %s: po %d stiscich %s ⇒ CHYBA\n", zm ? "lupa" : "MENU", kw_np, zm ? "zoom neni zpet" : "LV nebezi"); } }
        act_next(now); return; }
    case ST_ZM: {   /* ZR1: faze 0 drzi zoom ZM_HOLD, pak zpet na x1; faze 1 sleduje navrat (overlay lvfix, 1. snimek z RAM) */
        const int kl = &overlay_keylock ? overlay_keylock() : -1, k = &overlay_og ? overlay_og() : -1, ds = lv_dispsize;
        if (zm_ph == 0) {
            if (ds > (int)zm_zds) zm_zds = (uint32_t)ds;
            if (now - st_t < ZM_HOLD) return;
            zm_tr = (uint32_t)get_ms_clock() | 1u; set_lv_zoom(1); zm_ph = 1; return; }
        if (ds == 1 && !zm_t1) zm_t1 = now | 1u;
        if (kl == 1 && !zm_cv0) zm_cv0 = now | 1u;
        if (zm_cv0 && kl != 1 && !zm_cv1) zm_cv1 = now | 1u;
        if (ds == 1 && k == 1 && kl != 1) zm_nk++;   /* nahled z RAM ma bezet, jeste nebezi a overlay neni => na LCD nativni obraz Canonu */
        if (ds == 1 && k == 2 && !zm_ram) zm_ram = now | 1u;
        const int done = zm_want ? (zm_ram && (zm_cv1 || (!zm_cv0 && (int32_t)(now - zm_ram) > 1000))) : (zm_t1 && (int32_t)(now - zm_t1) >= 3000);   /* znamenkove: zm_t1 = now | 1 je v sude ms o 1 vetsi nez now (RC5B krok 22: konec hned, falesna CHYBA) */
        if (!done && now - zm_tr < ZM_TO) return;
        const int bad = zm_want ? (!zm_ram || !zm_cv0 || !zm_cv1 || zm_nk > 2u) : ((zm_cv0 && (!zm_cv1 || zm_cv1 - zm_cv0 > 1500u)) || !zm_t1);   /* PY1: Full LL — AUTO overlay BL1 (hrana 4 zoom zpet, FX1011+) do 1,5 s je zamer */
        t0_log("   ZOOM (ZR1): 10x (ds max %d) %d ms, zpet na x1 za %d ms | overlay od +%d do +%d ms, 1. snimek z RAM +%d ms, tiku bez overlaye i bez RAM %d | ceka %s ⇒ %s\n",
               (int)zm_zds, (int)(zm_tr - zm_t0), zm_t1 ? (int)(zm_t1 - zm_tr) : -1, zm_cv0 ? (int)(zm_cv0 - zm_tr) : -1, zm_cv1 ? (int)(zm_cv1 - zm_tr) : -1,
               zm_ram ? (int)(zm_ram - zm_tr) : -1, (int)zm_nk, zm_want ? "overlay do 1. snimku z RAM" : "bez overlaye nebo AUTO BL1 <= 1,5 s (Full LL)", bad ? "CHYBA" : "OK");   /* 9 konverzi = 9 argumentu */
        if (bad) step_bad |= F_MODE;
        act_next(now); return; }
    case ST_BITS:   /* T2v17: po zmene Bit depth 3,5 s pauza (bez REC) */
        if (now - st_t < 3500u) return;
        act_next(now); return;
    case ST_MENU:   /* T2: ML menu otevrene 2,5 s, pak zavrit; verdikt po 4,5 s */
        if (pm_ph) pm_tick(now);   /* CMPEND1: A_PSM */
        if (mn_cm == 3 && now - st_t >= 800u && gui_menu_shown()) { mn_cm = 4; if (mn_apply()) step_bad |= F_MODE; }   /* RC6A: dal uz jen crop_rec (volba se pouzije po zavreni menu) */
        if (mn_cm == 5 && now - st_t >= 800u && gui_menu_shown()) {   /* RC6B: volba, radek RAW video, o tik pozdeji SET */
            if (!mn_s[0]) { if (mn_apply()) step_bad |= F_MODE; select_menu_by_name("Movie", "Crop mood"); menu_open_submenu(0); mn_s[0] = 1u; return; }
            mn_cm = 6; mn_raw(0); mn_s[0] = now | 1u; module_send_keypress(MODULE_KEY_PRESS_SET); module_send_keypress(MODULE_KEY_UNPRESS_SET); }
        if (mn_cm == 6 && !mn_tr) { if (!mn_s[1]) { if (!gui_menu_shown()) mn_s[1] = now | 1u; } else if (!mn_s[2] && gui_menu_shown()) mn_s[2] = now | 1u; }
        if (mn_cm == 6 && !mn_tr && mn_w < MN_WMAX && now - st_t >= 8800u && gui_menu_shown() && !mn_raw_ok()) { mn_w = now - st_t - 8800u + 1u; return; }   /* radek jeste stary ⇒ cekat, nejvys MN_WMAX */
        {   const uint32_t tt = mn_cm == 5 || mn_cm == 6 ? 8800u + mn_w : mn_cm == 1 || mn_cm == 2 ? 5800u : 2500u;   /* PR1: s SET (A_MENU 1) Trash az 5 s po SET (Applying = zoom bounce pod overlayem, zamek klaves) */
        if (mn_cm == 1 && now - st_t >= 800u && gui_menu_shown()) {   /* PR1: SET na radku Crop mood jako user (crop_rec: cm_confirm ⇒ cm_lv_apply_menu) */
            mn_cm = 2; if (mn_apply()) step_bad |= F_MODE; select_menu_by_name("Movie", "Crop mood"); mn_pd0 = CT->pending(); bl2_mark('e');
            module_send_keypress(MODULE_KEY_PRESS_SET); module_send_keypress(MODULE_KEY_UNPRESS_SET); }
        if (now - st_t >= tt && gui_menu_shown()) {   /* MC1: zavrit jako user (Trash pres modulovy hak lvfix), zaloha gui_stop_menu po 1 s */
            if (!mn_tr) { mn_tr = 1; if (mn_cm == 6 && !mn_set_verdict()) step_bad |= F_MODE; if (mn_cm) mn_pd1 = CT->pending(); bl2_mark('m'); module_send_keypress(MODULE_KEY_TRASH); }
            else if (mn_tr == 1 && now - st_t >= tt + 1000u) { mn_tr = 2; bl2_mark('f'); gui_stop_menu(); } }
        if (now - st_t < tt + 2000u) return; }
        if (mn_cm == 6 && !mn_tr) { step_bad |= F_MODE; t0_log("   MSET menu se po SET nevratilo (zavreno +%d ms) => CHYBA\n", mn_s[1] ? (int)(mn_s[1] - mn_s[0]) : -1); }
        if (mn_cm == 3 || mn_cm == 5) { step_bad |= F_MODE; t0_log("   volba v menu se nezapsala (menu se neotevrelo) => CHYBA\n"); }
        else if (mn_cm && mn_cm < 3) t0_log("   Crop mood SET v menu: pending pred SET %d (ceka 1), pri Trash %d (ceka 0 = pouzito v menu)\n", mn_pd0, mn_pd1);
        if (gui_menu_shown()) { step_bad |= F_MENU; t0_log("   ML menu se nezavrelo\n"); gui_stop_menu(); }
        else t0_log("   ML menu otevreno + zavreno (lv %d, 6804 %x) | zavreno %s\n", lv ? 1 : 0, (unsigned)shamem_read(0xC0F06804u), mn_tr == 2 ? "ZALOHOU gui_stop_menu (Trash nezavrel)" : mn_tr == 1 ? "klavesou Trash" : "bez Trash (menu zavrel jiny / neotevrelo se)");
        if (pm_ph) { step_bad |= F_MODE; t0_log("   PSM nedokonceno (faze %d)\n", pm_ph); pm_ph = 0; }   /* CMPEND1: menu se neotevrelo => CHYBA, ne prazdno */
        act_next(now); return;
    case ST_REC_OFF:   /* REC dobehl + 3 s na dopsani; pak pripraveny prehravac (ST_IDLE_WAIT) */
        if (RECORDING) { rec_dt = 0; if (now - st_t > 20000u) { step_bad |= F_REC; t0_log("   REC se nezastavil do 20 s\n"); t0_abort("REC nejde zastavit", now); } return; }
        if (!rec_dt) { rec_dt = now | 1u; rec_len = st_t - rec_t; t0_log("   REC zastaven za %d ms (delka %d ms)\n", (int)(now - st_t), (int)rec_len); sd_log("po REC");
            if (sc == 2 && t2_run == T2P_HO) rs_log();   /* RS1 */
            const uint32_t np = tev_d(tevR, LT_NOPRV), rf = lw_seen ? lw_max : 0u;   /* T2v16: nahled za REC — stal / cerno (REC bez nahledu z Crop mood = N/A) */
            const int py = (int)(rec_pre_ys / 384u), e2y = rs_y1 ? (int)(rs_y1 / 384u) : -1,
                      rdk0 = !np && lw_evms >= 1000u && lw_dark * 10u >= lw_evms * 9u && py >= (int)LW_LIT, rdk = rdk0 && (e2y < 0 || e2y >= (int)LW_LIT);   /* PSH2; T2E3: i tesne pred startem REC svetly */
            t0_log("   nahled za REC: LCD stal max %d ms, tma %d z %d ms, LCD pred REC Y %d za REC Y %d%s | push bitu %d EV: REC s pushem %d ⇒ %s\n",
                   (int)rf, (int)lw_dark, (int)lw_evms, py, lw_yn ? (int)(lw_ysum / lw_yn) : -1, np ? " (REC bez nahledu — Crop mood)" : "",
                   CT ? CT->push_bits() : -1, CT ? (int)(*CT->push_n - rec_push0) : -1,
                   np ? "N/A" : rf >= LCDF_MS ? "CHYBA: nahled za REC stal" : rdk ? "CHYBA: nahled za REC cerny (pred REC svetly)"
                   : rdk0 ? "INFO: tma za REC, scena ztmavla uz pred startem REC (T2E2 < 30)" : lw_seen ? "OK" : "nemereno (REC < 1,5 s / displej vyp)");
            if (lw_yn && rec_pre_ys && !np) {   /* BARVA1: krok = INFO + zaznam pro verdikt behu (bv_verdict) */
                const int pyv = (int)(rec_pre_ys / 384u), pu = bv_rdiv(rec_pre_us, 192), pvv = bv_rdiv(rec_pre_vs, 192);
                const int zy = (int)(lw_ysum / lw_yn), zu = bv_rdiv(lw_usum, 192 * (int32_t)lw_yn), zv = bv_rdiv(lw_vsum, 192 * (int32_t)lw_yn);
                const int pb = CT ? CT->push_bits() : -1, iso = (int)lens_info.raw_iso, g = bv_grp(SC[sc].st[step_i].name);
                const int yr = pyv > 0 ? zy * 1000 / pyv : 0, use = pyv >= BV_YLIT && pb >= 0 && lw_yn >= 5u && !strstr(SC[sc].st[step_i].name, "Dual ISO");   /* Dual ISO = jiny nahled za REC, ne reference */
                if (use && bv_r && bv_n < BV_N) { bv_t *r = &bv_r[bv_n++]; r->iso = (uint8_t)iso; r->push = (uint8_t)pb; r->grp = (uint8_t)g; r->rsv = 0;
                    r->yr = (int16_t)bv_clamp(yr, 0, 30000); r->du = (int8_t)bv_clamp(zu - pu, -127, 127); r->dv = (int8_t)bv_clamp(zv - pvv, -127, 127); }
                else if (use) bv_drop++;
                t0_log("   BARVA1 za REC: pred Y %d U %d V %d | za Y %d U %d V %d (n %d) | Y %d promile dU %d dV %d | push %d ISO %d %s%s\n",
                       pyv, pu, pvv, zy, zu, zv, (int)lw_yn, yr, zu - pu, zv - pvv, pb, iso, bv_gn[g], use ? "" : " (nezapocteno)");   /* 14 konverzi = 14 argumentu */
                lw_glog(); if (t2_run == T2P_CC) cc_nm = 0;   /* GC4: one REC per preview => no movement check across previews (rows 0 and 11 of the calibration show movement) */
                if (t2_run == T2P_CC && bb_ok && bb_zn[0] && bb_zn[1] && bb_zn[2]) {   /* BARVA2 (FX1108): tychz 192 bodu po tercilech jasu pred REC */
                    int q[12]; for (int k = 0; k < 3; k++) { q[4 * k] = bv_rdiv(bb_py[k], 2 * bb_pn[k]); q[4 * k + 1] = bv_rdiv(bb_zy[k], 2 * bb_zn[k]);
                        q[4 * k + 2] = bv_rdiv(bb_zu[k], bb_zn[k]) - bv_rdiv(bb_pu[k], bb_pn[k]); q[4 * k + 3] = bv_rdiv(bb_zv[k], bb_zn[k]) - bv_rdiv(bb_pv[k], bb_pn[k]); }
                    t0_log("   BARVA2 tercily jasu (INFO): tma Y %d->%d dU %d dV %d | stred Y %d->%d dU %d dV %d | svetlo Y %d->%d dU %d dV %d\n",
                           q[0], q[1], q[2], q[3], q[4], q[5], q[6], q[7], q[8], q[9], q[10], q[11]);   /* 12 konverzi = 12 argumentu */
                    gc_note(q); }
                if (sc == 2 && t2_run == T2P_CC && &crop_pblk_gv)   /* readback zdvihu zapsaneho za REC (pravidlo 14; Centre 8 b vyroba = G 7809) */
                    t0_log("   ZDVIH: za REC zapsano G %x R %x | cerna 42734 %x 38 %x\n", (int)crop_pblk_gv, (int)crop_pblk_rv, &crop_pblk_bk[0] ? (unsigned)crop_pblk_bk[0] : 0u, &crop_pblk_bk[0] ? (unsigned)crop_pblk_bk[1] : 0u);   /* 4 konverze = 4 argumenty */
                if (sc == 2 && t2_run == T2P_CC) t0_log("   CERNA po REC: 42734 %x 38 %x\n", (unsigned)shamem_read(0xC0F42734u), (unsigned)shamem_read(0xC0F42738u));   /* 2 konverze = 2 argumenty */
                if (sc == 2 && t2_run == T2P_CC) { cc_note(SC[sc].st[step_i].name, use, pb, pyv, pu, pvv, yr, zu - pu, zv - pvv);   /* CC1 */
                    if (cc_mv && cc_n <= 4) { t0_abort("Scene moves - use a still picture", now); return; }   /* dark picture = only a log line (low ISO), the run goes on */ }
                if (sc == 2 && t2_run == T2P_PV && use && pb != 7 && (yr < PV_LO || yr > PV_HI || zu - pu > BV_UV || pu - zu > BV_UV || zv - pvv > BV_UV || pvv - zv > BV_UV)) {
                    pv_bad++; t0_log("   PV3: jas / barva za REC jina nez pred REC (%d promile, OK %d–%d) ⇒ CHYBA\n", yr, PV_LO, PV_HI); }   /* 3 konverze = 3 argumenty */
            }
            if (&crop_pv_n[0]) t0_log("   PV3: zisk %d promile, push navic %d EV, zapisu %d, omezeno %d | nejsvetlejsi bod pred Y %d U %d V %d za Y %d U %d V %d\n", (int)(crop_pv_n[0] * 1000u / 1024u), (int)crop_pv_n[1],
                   (int)(crop_pv_n[2] - pv_s0[0]), (int)(crop_pv_n[3] - pv_s0[1]), PVH(pv_hw[0]), PVH(pv_hw[1]));   /* 10 konverzi = 10 argumentu */
            if (sc == 2 && (T2P_IS_720(t2_run) || t2_run == T2P_RA || t2_run == T2P_RM) && !np && lw_seen)   /* LZ1 / MZ1 za REC: jen INFO z existujicich 192 bodu (za REC zadny snimek — 172 kB cteni VRAM by soutezilo s EDMAC v casovani -3) */
                t0_log("   nahled za REC zivost 720p (LZ1, INFO): navratu na buffer beze zmeny %d z %d | radek mrizky bez zmeny max %d ms (r %d) | vzorku s magentou %d z %d (max bodu %d)\n",
                       (int)lw_rs, (int)lw_rv, (int)lw_rmax, (int)lw_rmr, (int)lw_mg, (int)lw_mgn, (int)lw_mgmax);   /* 7 konverzi = 7 argumentu */
            if (c8_n) {   /* C8 (INFO): LCD row / column stripes during REC + 37AD0 readback + x5 H Flat counters */
                const uint32_t n = c8_n;
                t0_log("   pruhy za REC (C8, INFO): LCD radky d2 Y %d U %d V %d, sloupce d2 Y %d U %d V %d (n %d) | 37AD0 %x (AD0 nahrad %d primo %d) | x5 H Flat seen %d sub %d\n",
                       (int)(c8_s[0] / n), (int)(c8_s[1] / n), (int)(c8_s[2] / n), (int)(c8_c[0] / n), (int)(c8_c[1] / n), (int)(c8_c[2] / n), (int)c8_n,
                       (unsigned)c8_ad0, &crop_ad0_n[0] ? (int)crop_ad0_n[1] : -1, &crop_ad0_n[0] ? (int)crop_ad0_n[2] : -1,
                       &lvfix_hf5[0] ? (int)(lvfix_hf5[0] - c8_h5n0) : -1, &lvfix_hf5[0] ? (int)(lvfix_hf5[1] - c8_h5s0) : -1); }   /* 12 konverzi = 12 argumentu */
            if (!np && rf >= LCDF_MS) step_bad |= F_RECFRZ;
            if (rdk) step_bad |= F_RECDARK;
            rec_dark = rdk ? 1u : 0u;   /* T2E1: KONTROLA klipu ji proveri proti RAW */
            if (diso_on) t0_log("   Dual ISO za REC: listu dual +%d, jedno ISO +%d (Clean preview: dual jen za REC), dual seen %d, volba %d\n", &crop_diso_nd ? (int)(crop_diso_nd - diso_ndr) : -1,
                                &crop_diso_n1 ? (int)(crop_diso_n1 - diso_n1r) : -1, &crop_diso_seen ? crop_diso_seen : -1, diso_get());   /* T2F S4 (INFO) */
            if (diso_on && &crop_diso_nd && crop_diso_nd == diso_ndr) {   /* DIS4: dual +0 za REC = blok netestoval dual ISO (fx745: Recovery ISO = Canon ISO) */
                step_bad |= F_MODE;
                t0_log("   Dual ISO za REC neaktivni: listu dual +0 (dual seen %d, CMOS[0] %x, Recovery ISO menu %d, Canon ISO analog raw %d) ⇒ CHYBA: Dual ISO bez ucinku (DIS4)\n",
                       &crop_diso_seen ? crop_diso_seen : -1, &crop_diso_c0 ? (unsigned)crop_diso_c0 : 0u, menu_get_value_from_script("Dual ISO", "Recovery ISO"), (int)lens_info.iso_analog_raw); }
            if (!np && rf > ag_rfrz) { ag_rfrz = rf; ag_rfrzs = (uint32_t)step_no(); }
            rec_rf = np ? 0u : rf;   /* T2F HFR: do tabulky */
            return; }
        if (gc_sn && now - rec_dt >= 3000u) { snap_write_lv(1, "P"); snap_write_lv(2, "R"); gc_sn = 0; }   /* GC2 */
        if (wr_sn && now - rec_dt >= 3000u) { if (wr_sn == 2) { snap_write_lv(1, "P"); snap_write_lv(2, "R"); wr_log(); } wr_sn = 0; }   /* W13R */
        if (now - rec_dt < (act_i < 3 && SC[sc].st[step_i].act[act_i + 1].a == A_RECNOW ? 0u : 3000u)) return;   /* RR1: pred REC HNED bez 3 s */
        if ((rec_full || rec_sbf) && !rf_stopped() && now - rec_dt < 15000u) return;   /* BF2: i A_REC, ktery skoncil sam; X0F3 [M FX630 3K 14 b: STOPPED +3350 ms ⇒ cteni po 3 s = 0 snimku / buffer_full 0 = falesna CHYBA]: pockat na STOPPED */
        if (rec_full) rf_post(now);   /* XT1 */
        if (rec_sbf) {   /* BF2 (U9, FX988 1x3 only krok 5: 5,97 MB/sn. = 143 MB/s > CF ~116 MB/s): buffer full = fakt mlv_lite (klip plny bez mezer), ne chyba zapisu
                          * => INFO bez ochrany karty (ta by v All vynechala vsechny dalsi REC). Bez buffer full = CHYBA jako driv. */
            const int bf = &mlvl_tc[0] ? (int)mlvl_tc[12] : -1, sp = rf_stopped();
            rec_sbf = 0;
            if (bf == 1) { const int fr = &mlvl_tc[0] ? (int)mlvl_tc[11] : 0; if (fr > 0) rec_len_frames(fr);   /* BF2: KONTROLA podle snimku mlv_lite (jako MX2) */
                step_warn |= W_BFULL; t0_log("   REC se zastavil sam pri buffer full (STOPPED %d, snimku mlv_lite %d = delka %d ms pro KONTROLU) ⇒ INFO (CF nestiha datovy tok), ne CHYBA, ochrana karty NE\n", sp, fr, (int)rec_len); }
            else { step_bad |= F_REC; t0_log("   REC se zastavil sam BEZ buffer full (buffer_full %d, STOPPED %d) ⇒ CHYBA\n", bf, sp); } }
        act_next(now); return;
    }
}

/* ── T4 FIO test (10.10.): pripojovani vs jednorazovy zapis na obou kartach, cteni zpet ── */
static char fio_res[512];
static int fio_one(const char *path, int mode, char *o, int on)   /* mode 0 = create+1 zapis; 1 = create + 3x append (staticky buf); 2 = 3x append z fio_malloc; vrati pocet spatnych bajtu (-1 = chyba) */
{
    static char sbuf[64]; char *ubuf = fio_malloc(64); if (!ubuf) return -9;
    for (int i = 0; i < 64; i++) { sbuf[i] = (char)('A' + (i % 26)); ubuf[i] = sbuf[i]; }
    FIO_RemoveFile(path);
    FILE *f = FIO_CreateFile(path); if (!f) { fio_free(ubuf); snprintf(o, on, "%s: create FAIL", path); return -1; }
    int w = FIO_WriteFile(f, mode == 2 ? ubuf : sbuf, 64); FIO_CloseFile(f);
    int reps = mode ? 3 : 0;
    for (int r = 0; r < reps; r++) { f = FIO_CreateFileOrAppend(path); if (!f) { fio_free(ubuf); snprintf(o, on, "%s: append FAIL", path); return -2; } w += FIO_WriteFile(f, mode == 2 ? ubuf : sbuf, 64); FIO_CloseFile(f); }
    int exp = 64 * (1 + reps), bad = -3; uint32_t sz = 0;
    f = FIO_OpenFile(path, O_RDONLY | O_SYNC);
    if (f) { char *rb = fio_malloc(exp); if (rb) { int n = FIO_ReadFile(f, rb, exp); bad = 0; for (int i = 0; i < exp; i++) if (i >= n || rb[i] != (char)('A' + ((i % 64) % 26))) bad++; fio_free(rb); } FIO_CloseFile(f); }
    FIO_GetFileSize(path, &sz);
    snprintf(o, on, "%s: zapsano %d/%d vel %d spatnych %d%s", path, w, exp, (int)sz, bad, bad == 0 ? " OK" : bad > 0 ? " NULY/ZMET" : " cteni FAIL");
    FIO_RemoveFile(path); fio_free(ubuf);
    return bad;
}
static void fio_test(void)
{
    int n = 0, bad = 0; char line[96];
    n += snprintf(fio_res + n, sizeof(fio_res) - n, "T4 FIO (lvtest %s) t=%d\n", LVTEST_BUILD, (int)get_ms_clock());
    const char *cards[2] = { "A:/", "B:/" }; const char *fn[3] = { "ML_FIO0.TXT", "ML_FIO1.TXT", "ML_FIO2.TXT" };
    for (int c = 0; c < 2; c++) {
        if (!is_dir(cards[c])) { n += snprintf(fio_res + n, sizeof(fio_res) - n, "%s neni\n", cards[c]); continue; }
        for (int m = 0; m < 3; m++) { char p[32]; snprintf(p, sizeof(p), "%s%s", cards[c], fn[m]); int r = fio_one(p, m, line, sizeof(line)); if (r) bad++;
            n += snprintf(fio_res + n, sizeof(fio_res) - n, "  %s %s\n", m == 0 ? "create 1x " : m == 1 ? "append 3x " : "append unc", line); }
    }
    if (bad && T && T->sd_fix) {   /* T4b: zamceny ovladac SD? odemknout a zkusit B: jeste jednou */
        struct lvplay_tstat st; T->stat(&st); T->sd_fix(); msleep(200);
        int bad2 = 0; for (int m = 0; m < 3; m++) { char p[32]; snprintf(p, sizeof(p), "B:/%s", fn[m]); int r = fio_one(p, m, line, sizeof(line)); if (r) bad2++;
            n += snprintf(fio_res + n, sizeof(fio_res) - n, "  po sd_fix (50 bylo %x): %s %s\n", (unsigned)st.sd_f50, m == 0 ? "create 1x " : m == 1 ? "append 3x " : "append unc", line); }
        n += snprintf(fio_res + n, sizeof(fio_res) - n, "VYSLEDEK: %s\n", bad2 ? "CHYBA i po odemknuti (karta / souborovy system ⇒ format ve fotaku)" : "OK po odemknuti ovladace SD (zamek dev+0x50 — sd_uhs 160 MHz)");
        NotifyBox(15000, "T4 FIO: %s", bad2 ? "STILL BROKEN after unlock - format the card" : "OK after SD unlock (driver lock, 160 MHz)"); beep_times(bad2 ? 3 : 2);
        FILE *f = FIO_CreateFile("ML/LOGS/FIOTEST.TXT"); if (f) { FIO_WriteFile(f, fio_res, n); FIO_CloseFile(f); }
        return;
    }
    n += snprintf(fio_res + n, sizeof(fio_res) - n, "VYSLEDEK: %s\n", bad ? "CHYBA (pripojovani na karte selhava ⇒ format karty ve fotaku)" : "OK");
    FILE *f = FIO_CreateFile("ML/LOGS/FIOTEST.TXT"); if (f) { FIO_WriteFile(f, fio_res, n); FIO_CloseFile(f); }
    NotifyBox(15000, "T4 FIO: %s\nsee ML/LOGS/FIOTEST.TXT", bad ? "APPEND BROKEN - format the card in camera" : "OK (create + append on A: and B:)");
    beep_times(bad ? 3 : 1);
}
static MENU_SELECT_FUNC(t4_run_sel) { if (!RECORDING) fio_test(); }

/* ── Mereni pruhu LCD pro T2 (rf_strm): zobrazovany buffer 720x480 UYVY, jen cteni. Vyvojove nastroje Preview sweep / Bit matrix / Black calibration
 * (rozhodnuto: nahled 10/12 b za REC = konstanty crop_rec) jsou jen v archivnim tagu. pv_run = bezi dlouhy nastroj (Clip scan) — vzajemne vylouceni s T2/OSD. */
static volatile int pv_run = 0;
#define PV_X0 30u
#define PV_XN 290u
typedef struct { int y, u, v, uL, vL, uR, vR, sy, su, sv; } pvm_t;
static void pv_measure(pvm_t *m)   /* zobrazovany buffer 720x480 UYVY, pasmo nahledu ~ radky 130..340, sloupce 60..640; jen cteni */
{
    static int32_t cy[PV_XN], cu[PV_XN], cv[PV_XN];
    memset(m, 0, sizeof(*m)); memset(cy, 0, sizeof(cy)); memset(cu, 0, sizeof(cu)); memset(cv, 0, sizeof(cv));
    const uint32_t a = disp_addr(); if (!a) return;
    const volatile uint32_t *p = (const volatile uint32_t *)(a | 0x40000000u);
    int32_t sy = 0, su = 0, sv = 0, n = 0, suL = 0, svL = 0, nL = 0, suR = 0, svR = 0, nR = 0, rows = 0;
    for (uint32_t r = 130; r < 340u; r += 2u) { rows++;
        for (uint32_t x = PV_X0; x < PV_X0 + PV_XN; x++) {
            const uint32_t w = p[r * 360u + x]; const int y = (int)((w >> 8) & 0xFFu) + (int)(w >> 24), u = (int8_t)(w & 0xFFu), v = (int8_t)((w >> 16) & 0xFFu);
            sy += y; su += u; sv += v; n++; cy[x - PV_X0] += y; cu[x - PV_X0] += u; cv[x - PV_X0] += v;
            if (x < PV_X0 + PV_XN / 3u) { suL += u; svL += v; nL++; } else if (x >= PV_X0 + 2u * PV_XN / 3u) { suR += u; svR += v; nR++; }
        } }
    if (!n || !nL || !nR) return;
    m->y = sy / (2 * n); m->u = su / n; m->v = sv / n; m->uL = suL / nL; m->vL = svL / nL; m->uR = suR / nR; m->vR = svR / nR;
    int32_t hy = 0, hu = 0, hv = 0, k = 0;   /* sloupcovy HP: |sloupec − prumer okoli ±3| (jednotky ×100 / radek) ⇒ pruhy */
    for (uint32_t i = 3; i < PV_XN - 3u; i++) {
        const int32_t dy = cy[i] * 2 - cy[i - 3] - cy[i + 3], du = cu[i] * 2 - cu[i - 3] - cu[i + 3], dv = cv[i] * 2 - cv[i - 3] - cv[i + 3];
        hy += dy < 0 ? -dy : dy; hu += du < 0 ? -du : du; hv += dv < 0 ? -dv : dv; k++; }
    m->sy = hy * 50 / (rows * k); m->su = hu * 50 / (rows * k); m->sv = hv * 50 / (rows * k);
}
static void rf_strm(int *o)   /* XT1: 1 mereni pv_measure (zobrazovany buffer, jen cteni ~30k slov) bez cekani — tick T2 bezi v rl_task lvfix (msleep ne) */
{
    pvm_t m; pv_measure(&m);
    o[0] = m.sy; o[1] = m.su; o[2] = m.sv;
}

/* ── OSD1 (30.10.2026): OSD test — 30.10.. 4 zpusoby kresleni po 6 s, kazdy s popisem; user rekne, ktere videl.
 * A bmp_printf FONT_MED (10,40) = jako osd_draw T2; B totez po bmp_on(); C velke pismo FONT_LARGE uprostred; D NotifyBox. Log OSDTEST.TXT: stav GD/BMP/LV/menu/displej. */
static volatile int os_run = 0;
static void os_task(void *unused)
{
    static char b[640]; int n = 0;
    n += snprintf(b + n, sizeof(b) - n, "OSD test %s: lv %d GD %d BMP %d display %d menu %d recording %d\n", LVTEST_BUILD, (int)lv, get_global_draw() ? 1 : 0, bmp_is_on() ? 1 : 0, display_is_on() ? 1 : 0, gui_menu_shown() ? 1 : 0, RECORDING ? 1 : 0);
    static const char *const nm[4] = { "A bmp_printf y40 (jako T2)", "B po bmp_on() + y40", "C velke pismo uprostred", "D NotifyBox" };
    for (int ph = 0; ph < 4 && os_run; ph++) {
        if (ph == 1) bmp_on();
        for (int k = 0; k < 12 && os_run; k++) {
            if (ph == 3) { if (k == 0) NotifyBox(5500, "OSD test D: NotifyBox"); }
            else if (ph == 2) bmp_printf(FONT_LARGE, 120, 180, "OSD test C %d/4  ", ph + 1);
            else bmp_printf(FONT(FONT_MED, COLOR_YELLOW, COLOR_BLACK), 10, 40, "OSD test %s %d s  ", nm[ph], 6 - k / 2);
            msleep(500);
        }
        n += snprintf(b + n, sizeof(b) - n, "faze %s: lv %d GD %d BMP %d display %d\n", nm[ph], (int)lv, get_global_draw() ? 1 : 0, bmp_is_on() ? 1 : 0, display_is_on() ? 1 : 0);
    }
    bmp_fill(COLOR_BLACK, 0, 30, 720, 80); bmp_fill(COLOR_BLACK, 100, 170, 520, 60);
    FILE *f = FIO_CreateFile("ML/LOGS/OSDTEST.TXT"); if (f) { FIO_WriteFile(f, b, n); FIO_CloseFile(f); }
    NotifyBox(4000, "OSD test done"); os_run = 0;
}
static MENU_SELECT_FUNC(os_run_sel)
{
    if (RECORDING || os_run || pv_run) return;
    os_run = 1; gui_stop_menu();
    task_create("os_test", 0x1c, 0x1000, os_task, 0);
}

/* ── CS1 (08.11.2026): Clip scan (CF) — popis a jadro v cscan_core.c (stejny kod bezi v PC testu tools/cscan_host_test.c).
 * Tady jen kamera: seznam .MLV na CF (A:/DCIM/<slozka>/ jako lvplay ser_mlv_scan; SD .M00 se NECTE — pravidlo 3), docasna uloha (konci sama, jako Bit matrix),
 * pamet ~340 kB fio_malloc jen behem behu (nic velkeho do .bss — blob modulu), log ML/LOGS/CSCAN.TXT cely po 20 klipech a na konci (pres fio_ok).
 * Stop: znovu vybrat polozku / REC / blokovany zapis (fio_ok) ⇒ souhrn „PRERUSENO“; vypinac ⇒ NIC (ani cteni, ani zapis — pravidlo 1). Na CF se nic nezapisuje.
 * CS2 (FX558, 08.11.): polozka „Clip to scan“ — All (rychle, vsechny klipy) nebo jeden z CS_RMAX
 * nejnovejsich (hloubkove: cela data vsech sousednich paru). Seznam nejnovejsich cte docasna uloha, kdyz je polozka v menu videt (ne GUI uloha — pravidlo 4). */
#define CS_NMAX 400        /* klipu na karte */
#define CS_LOG  49152      /* log (~170 B / klip + kandidati) */
#define CS_RMAX 40         /* nejnovejsich klipu k vyberu */
typedef struct { uint8_t d; char name[13]; } cs_nm_t;   /* slozka (index cs_dir) + jmeno 8.3 */
static volatile int cs_run = 0;
static char cs_stat[48] = "idle";
static char *cs_log = 0; static int cs_ln = 0, cs_lfull = 0, cs_lfin = 0;
static cs_nm_t *cs_nm = 0; static char cs_dir[4][16]; static int cs_ndir = 0;
static struct { uint32_t ts; char path[32]; } cs_rc[CS_RMAX];   /* CS2: nejnovejsi klipy (nejnovejsi prvni) */
static int cs_sel = 0, cs_rn = -1; static uint32_t cs_rt = 0; static volatile int cs_rl = 0;   /* volba (0 = vse), pocet v cs_rc (−1 = necteno), cas cteni, uloha cte */
static uint32_t cs_t0 = 0; static const char *cs_pname = "";   /* CS2: pro prubeh hloubkoveho porovnani */
static char cs_fn[40] = "ML/LOGS/CSCAN.TXT";   /* CS2: vse = CSCAN.TXT, jeden klip = CS_<klip>.TXT (beh vse ho neprepise) */
static int cs_pwr(void) { return &lvfix_pwr_ev && lvfix_pwr_ev; }   /* po 1. udalosti vypinace uz nic */
static const char *cs_base(const char *p) { const char *b = p; for (; *p; p++) if (*p == '/') b = p + 1; return b; }   /* jmeno za posledni „/“ (ML nema strrchr) */
static int cs_ok(void) { return cs_run && !cs_pwr() && LF && LF->fio_ok(); }   /* fio_ok: ne za REC, ne 6 s po klavese REC, ne pri vypinani */
static int cs_rd(void *f, uint64_t off, void *dst, uint32_t n)   /* UK16: 64 b offset (klip > 4 GiB) */
{
    if (!cs_ok()) return 0;
    if (FIO_SeekSkipFile((FILE *)f, (int64_t)off, SEEK_SET) != (int64_t)off) return 0;
    return FIO_ReadFile((FILE *)f, dst, n) == (int)n;
}
static void cs_yield(void) { msleep(10); }
static void cs_app(const char *fmt, ...)
{
    static char l[360]; va_list ap; va_start(ap, fmt); int n = vsnprintf(l, sizeof(l), fmt, ap); va_end(ap);
    if (n <= 0 || !cs_log) return;
    if (n > (int)sizeof(l) - 1) n = sizeof(l) - 1;
    if (cs_ln + n >= (cs_lfin ? CS_LOG : CS_LOG - 1024)) {   /* posledni 1 kB jen pro souhrn */
        if (!cs_lfull) { cs_lfull = 1; const char *m = "(LOG PLNY)\n"; const int k = strlen(m); if (cs_ln + k < CS_LOG) { memcpy(cs_log + cs_ln, m, k); cs_ln += k; } }
        return;
    }
    memcpy(cs_log + cs_ln, l, n); cs_ln += n;
}
static void cs_osd(int col, const char *s)   /* stav na displeji jako T2 (y 40), ne pres menu / za REC / bez LV */
{
    if (cs_pwr() || gui_menu_shown() || RECORDING || !lv) return;
    bmp_printf(FONT(FONT_MED, col, COLOR_BLACK), 10, 40, "%s", s);
}
static void cs_prog(int k, int n)   /* CS2: hloubkove porovnani — par k z n */
{
    char s[72]; const uint32_t e = ((uint32_t)get_ms_clock() - cs_t0) / 1000u;
    snprintf(cs_stat, sizeof(cs_stat), "%s pair %d/%d", cs_pname, k, n);
    snprintf(s, sizeof(s), "Clip scan %s pair %d/%d  %d:%02d   ", cs_pname, k, n, (int)(e / 60u), (int)(e % 60u));
    cs_osd(COLOR_YELLOW, s);
}
#include "cscan_core.c"
#include "lvtest_ext.c"   /* UK9: testovaci orchestrace ostatnich modulu (crop_rec/lvplay/mlv_lite/ui) */
static void cs_flush(void)
{
    if (!cs_log || cs_pwr() || !LF || !LF->fio_ok()) return;   /* nic na kartu za REC / po vypinaci */
    FILE *f = FIO_CreateFile(cs_fn); if (!f) return;   /* cely soubor znovu (T2g: zadne pripojovani) */
    FIO_WriteFile(f, cs_log, cs_ln); FIO_CloseFile(f);
}
/* .MLV na CF: A:/DCIM/<max 4 slozky>/ ⇒ cb(index slozky, jmeno slozky, soubor); vraci pocet, −1 = DCIM nejde cist. Volaji jen cs_task / cs_rl_task (nikdy soucasne). */
static int cs_walk(void (*cb)(int di, const char *dn, const struct fio_file *ff))
{
    static struct fio_file fd, ff;
    int n = 0; cs_ndir = 0;
    struct fio_dirent *d = FIO_FindFirstEx("A:/DCIM/", &fd);
    if (IS_ERROR(d)) return -1;
    do {
        if (!(fd.mode & 0x10) || fd.name[0] == '.' || cs_ndir >= 4) continue;
        snprintf(cs_dir[cs_ndir], sizeof(cs_dir[0]), "%s", fd.name);
        char dir[32]; snprintf(dir, sizeof(dir), "A:/DCIM/%s/", fd.name);
        struct fio_dirent *e = FIO_FindFirstEx(dir, &ff);
        if (!IS_ERROR(e)) {
            do {
                const int l = strlen(ff.name);
                if (l < 5 || l > 12 || strcmp(ff.name + l - 4, ".MLV")) continue;
                cb(cs_ndir, cs_dir[cs_ndir], &ff); n++;
            } while (FIO_FindNextEx(e, &ff) == 0);
            FIO_FindClose(e);
        }
        cs_ndir++;
    } while (FIO_FindNextEx(d, &fd) == 0);
    FIO_FindClose(d);
    return n;
}
static int cs_nall = 0;
static void cs_list_cb(int di, const char *dn, const struct fio_file *ff)   /* vse: jmena do cs_nm */
{
    (void)dn;
    if (cs_nall < CS_NMAX) { cs_nm[cs_nall].d = (uint8_t)di; snprintf(cs_nm[cs_nall].name, sizeof(cs_nm[0].name), "%s", ff->name); }
    cs_nall++;
}
static int cs_rc_n = 0;
static void cs_rc_cb(int di, const char *dn, const struct fio_file *ff)   /* CS2: nejnovejsi CS_RMAX podle casu (pri shode jmeno) do cs_rc, nejnovejsi prvni */
{
    (void)di;
    char p[32]; if (snprintf(p, sizeof(p), "A:/DCIM/%s/%s", dn, ff->name) >= (int)sizeof(p)) return;
    int k = cs_rc_n;
    while (k > 0 && (cs_rc[k - 1].ts < ff->timestamp || (cs_rc[k - 1].ts == ff->timestamp && strcmp(cs_rc[k - 1].path, p) < 0))) k--;
    if (k >= CS_RMAX) return;
    const int last = cs_rc_n < CS_RMAX ? cs_rc_n : CS_RMAX - 1;
    for (int j = last; j > k; j--) cs_rc[j] = cs_rc[j - 1];
    cs_rc[k].ts = ff->timestamp; snprintf(cs_rc[k].path, sizeof(cs_rc[k].path), "%s", p);
    if (cs_rc_n < CS_RMAX) cs_rc_n++;
}
static void cs_rl_task(void *unused)   /* CS2: docasna uloha — seznam nejnovejsich klipu pro „Clip to scan“ */
{
    if (!cs_pwr() && !cs_run && LF && LF->fio_ok()) { cs_rc_n = 0; if (cs_walk(cs_rc_cb) >= 0) cs_rn = cs_rc_n; }
    cs_rt = (uint32_t)get_ms_clock() | 1u; cs_rl = 0;
}
static void cs_task(void *unused)
{
    cs_t0 = (uint32_t)get_ms_clock();
    const uint32_t need = 2u * CS_BUF + CS_FMAX * sizeof(cs_fr_t) + CS_NMAX * sizeof(cs_nm_t) + CS_LOG;
    uint8_t *m = fio_malloc(need);   /* necachovane (DMA cteni do cs_a / cs_b, zapis logu) — jen behem behu */
    if (!m) { snprintf(cs_stat, sizeof(cs_stat), "not enough memory"); NotifyBox(5000, "Clip scan: not enough memory"); cs_run = 0; pv_run = 0; return; }
    cs_a = m; cs_b = m + CS_BUF; cs_fr = (cs_fr_t *)(m + 2u * CS_BUF);
    cs_nm = (cs_nm_t *)((uint8_t *)cs_fr + CS_FMAX * sizeof(cs_fr_t)); cs_log = (char *)cs_nm + CS_NMAX * sizeof(cs_nm_t);
    cs_ln = 0; cs_lfull = 0; cs_lfin = 0; memset(&cs_t, 0, sizeof(cs_t)); cs_bad[0] = 0;
    /* CS2: vybrany klip (cs_sel 1..cs_rn = nejnovejsi #k) ⇒ jen on, hloubkove; 0 = vsechny rychle */
    char one[32] = ""; const int sel = cs_sel;
    if (sel > 0 && sel <= cs_rn) snprintf(one, sizeof(one), "%s", cs_rc[sel - 1].path);
    const int deep = one[0] != 0;
    snprintf(cs_fn, sizeof(cs_fn), "ML/LOGS/CSCAN.TXT");
    if (deep) { const char *b = cs_base(one); const int l = strlen(b); snprintf(cs_fn, sizeof(cs_fn), "ML/LOGS/CS_%s", b); if (l > 4) snprintf(cs_fn + strlen(cs_fn) - 4, 5, ".TXT"); }
    int n;
    if (sel > 0 && !deep) n = -3;   /* volba bez seznamu (zmenil se) */
    else if (deep) n = 1;
    else { cs_nall = 0; n = cs_ok() ? cs_walk(cs_list_cb) : -2; }
    cs_app("CSCAN lvtest %s | Clip scan CF: %s %s | vzorek = velikost + FNV 64 B ze stredu dat (jako T2 KONTROLA); kandidat d1 (cislo +1) / d2 (cislo +2) ⇒ cela data po %d kB + T2 okna 8x64 B + kontrola metody%s | dt = VIDF timestamp | SD .M00 necteno, na CF se nepise\n",
           LVTEST_BUILD, deep ? "vybrany klip" : "vsechny klipy", deep ? one : "(pocet na dalsim radku)", (int)(CS_BUF / 1024u), deep ? " | HLOUBKOVE: cela data vsech sousednich paru" : "");
    if (!deep) cs_app("   klipu %d (slozek %d)%s\n", n, cs_ndir, n > CS_NMAX ? ", jen prvnich 400" : "");
    else cs_app("   volba #%d z %d nejnovejsich\n", sel, cs_rn);
    char s[72];
    const int nscan = deep ? 1 : n < CS_NMAX ? n : CS_NMAX;
    int i = 0, stop = 0;
    for (; i < nscan && !stop && cs_ok(); i++) {
        char path[48];
        if (deep) snprintf(path, sizeof(path), "%s", one);
        else snprintf(path, sizeof(path), "A:/DCIM/%s/%s", cs_dir[cs_nm[i].d], cs_nm[i].name);
        const char *nm = cs_base(path);
        const uint32_t e = ((uint32_t)get_ms_clock() - cs_t0) / 1000u;
        snprintf(cs_stat, sizeof(cs_stat), "%d/%d %s", i + 1, nscan, nm);
        snprintf(s, sizeof(s), "Clip scan %d/%d %s  %d:%02d   ", i + 1, nscan, nm, (int)(e / 60u), (int)(e % 60u));
        cs_osd(COLOR_YELLOW, s);
        FILE *f = FIO_OpenFile(path, O_RDONLY | O_SYNC);
        if (!f) { cs_app("%s NEJDE OTEVRIT\n", nm); cs_t.err++; continue; }
        cs_pname = nm;
        if (cs_clip(f, nm, deep) == 1) stop = 1;   /* klip prerusen (cs_ok) */
        cs_pname = "";
        if (cs_pwr()) { cs_run = 0; return; }   /* pravidlo 1: po vypinaci nic (ani close, ani zapis) */
        FIO_CloseFile(f);
        if (!((i + 1) % 20)) cs_flush();
    }
    if (cs_pwr()) { cs_run = 0; return; }
    const int user_stop = !cs_run;
    const int done = n >= 0 && i >= nscan && !stop && !user_stop;
    const int rep = (int)(cs_t.d1 + cs_t.d2 + cs_t.psame), part = (int)(cs_t.part + (cs_t.psim - cs_t.psame));
    const uint32_t secs = ((uint32_t)get_ms_clock() - cs_t0) / 1000u;
    cs_lfin = 1;
    cs_app("=== CSCAN VYSLEDEK: klipu %d z %d, snimku %d (CF), kandidatu %d: bitove opakovane d1 %d / d2 %d, castecne %d, vyvraceno %d | hloubkove paru %d, bitove shodnych %d, podobnych %d | klipu s dt mimo %d, chyb %d, %d s ⇒ %s ===\n",
           (int)cs_t.clips, nscan, (int)cs_t.frames, (int)cs_t.cand, (int)cs_t.d1, (int)cs_t.d2, (int)cs_t.part, (int)cs_t.refut, (int)cs_t.pairs, (int)cs_t.psame, (int)cs_t.psim,
           (int)cs_t.dtclips, (int)cs_t.err, (int)secs,
           !done ? (user_stop ? "PRERUSENO (user)" : n == -3 ? "CHYBA (vybrany klip neni v seznamu)" : n < 0 ? "CHYBA (A:/DCIM nejde cist)" : "PRERUSENO (REC / zapis blokovan)")
                 : rep ? "OPAKOVANE SNIMKY" : part ? "CASTECNE OPAKOVANE / PODOBNE PARY" : "BEZ OPAKOVANI");
    if (cs_t.dclips) cs_app("   klipy s opakovanim: %s\n", cs_bad);
    for (int w = 0; w < 120 && !cs_pwr() && !LF->fio_ok(); w++) msleep(500);   /* REC / klavesa REC: zapis az po nem (max 60 s) */
    if (cs_pwr()) { cs_run = 0; return; }
    cs_flush();
    snprintf(cs_stat, sizeof(cs_stat), "%s: %d clips, %d repeated, %d partial", done ? "done" : "stopped", (int)cs_t.clips, rep, part);
    snprintf(s, sizeof(s), "Clip scan %s: %d repeated, %d partial - %s   ", done ? "DONE" : "STOP", rep, part, cs_fn + 8);
    cs_osd(done && !rep && !part ? COLOR_GREEN1 : done ? COLOR_YELLOW : COLOR_RED, s);
    NotifyBox(8000, "Clip scan %s\n%d clips: %d repeated, %d partial\n%s", done ? "done" : "STOPPED", (int)cs_t.clips, rep, part, cs_fn);
    beep_times(done ? 1 : 3);
    cs_a = cs_b = 0; cs_fr = 0; cs_nm = 0; cs_log = 0; fio_free(m);
    cs_run = 0; pv_run = 0;
}
static MENU_SELECT_FUNC(cs_run_sel)
{
    if (cs_run) { cs_run = 0; return; }   /* znovu = stop (uloha dopise souhrn) */
    if (RECORDING || pv_run || os_run || cs_rl || (st != ST_OFF && st != ST_DONE)) return;
    if (!LF) LF = &lvfix_get_api ? lvfix_get_api(LVFIX_API_VER) : 0;
    if (!LF) { snprintf(cs_stat, sizeof(cs_stat), "needs lvfix (API v%d)", LVFIX_API_VER); return; }
    if (T) { struct lvplay_tstat ps; T->stat(&ps); if (ps.on || ps.req) { snprintf(cs_stat, sizeof(cs_stat), "player running"); return; } }
    if (cs_sel > 0 && cs_sel > cs_rn) { snprintf(cs_stat, sizeof(cs_stat), "clip #%d not in list", cs_sel); return; }
    cs_run = 1; pv_run = 1; snprintf(cs_stat, sizeof(cs_stat), "starting..."); gui_stop_menu();
    task_create("clip_scan", 0x1c, 0x1400, cs_task, 0);
}
static MENU_UPDATE_FUNC(cs_upd) { MENU_SET_RINFO("%s", cs_stat); }
static MENU_UPDATE_FUNC(cs_sel_upd)   /* CS2: „Clip to scan“ — jmeno klipu; seznam nejnovejsich nacte docasna uloha (max 1x za 10 s, jen kdyz je polozka videt) */
{
    const uint32_t now = (uint32_t)get_ms_clock();
    if (!cs_rl && !cs_run && !RECORDING && !cs_pwr() && LF && LF->fio_ok() && (cs_rn < 0 || now - cs_rt > 10000u)) {
        cs_rl = 1; cs_rt = now | 1u;
        task_create("clip_list", 0x1d, 0x800, cs_rl_task, 0);
    }
    if (cs_sel <= 0) { MENU_SET_VALUE("All clips"); MENU_SET_RINFO("quick"); return; }
    if (cs_rn < 0) { MENU_SET_VALUE("#%d", cs_sel); MENU_SET_RINFO("reading CF..."); return; }
    if (cs_sel > cs_rn) { MENU_SET_VALUE("#%d", cs_sel); MENU_SET_WARNING(MENU_WARN_NOT_WORKING, "Only %d clips on the CF card.", cs_rn); return; }
    MENU_SET_VALUE("%s", cs_base(cs_rc[cs_sel - 1].path)); MENU_SET_RINFO("#%d newest, full", cs_sel);
}

/* ── M15 „Canon path log“ (PLAY15; UK1 11.11. presunuto z lvfix — pres diag API v1, lvfix sam nic nezaznamenava) ──
 * Vicenasobna expozice (foto) pouziva EekoRshdShrekPathForMulExp. Mereni > disasm: zaznamenat KAZDY ARM zapis do C0F05/08/37/38/42
 * (engio, EngDrvOuts, par-listy) behem snimku mimo LV + stin bloku C0F08/37/38 v LV (pred) a po zaznamu ⇒ pracovni sada Canonu.
 * Postup: polozka ON v LV ⇒ LV vypnout (foto + hledacek), vicenasobna expozice, 2 snimky ⇒ zaznam konci 15 s po poslednim zapisu ⇒ LVMnn.TXT.
 * Tapy lvfix jsou pripojene JEN behem zaznamu (mimo nej lvfix v hacich nevola nic). Pamet (240 kB + 24 kB) malloc pri startu, free po zapisu. */
extern const struct lvfix_diag *lvfix_get_diag(int ver) __attribute__((weak));
static const struct lvfix_diag *LD = 0;
static int m15_menu = 0;
static volatile uint32_t m15_st = 0, m15_n = 0, m15_last = 0, m15_t0 = 0, m15_lvsnap = 0;
#define M15_CAP 20000u
#define M15_T2CAP 6000u   /* FX799: T2 krok ~20 s (per snimek 2 reg. x 50/s + prechody) ⇒ 72 kB misto 240 kB (malloc za LV ~200 kB volno) */
static volatile uint32_t m15_quiet = 0, m15_cap = M15_CAP;   /* FX799: quiet = spusteno z T2 (bez NotifyBox / pipnuti) */
static char m15_fn[24] = "-";
static uint32_t *m15_buf = 0;
static uint32_t (*m15_s0)[1024] = 0, (*m15_s1)[1024] = 0;
static const uint32_t m15_blk[3] = { 0xC0F08000u, 0xC0F37000u, 0xC0F38000u };
/* HP1W (28.11.2026): rezim 2 = zaznam V LV (Canon 1280x720) jen registru koherentni sady HP1 (nahled HFR L2) —
 * KUDY a KDY je Canon pise (engio / pair list kazdy snimek / EngDrvOuts) pri startu LV, re-initu zoomem a v klidu; FIRE (1x3) zmeril, ze 08B64/37AD0/08B6C/2E03C
 * Canon pise jen pri 1. startu LV (x4_force), pro 720p to zmerene neni. Start hned v LV 720p mimo REC a menu, konec po 40 s / strop; pak LVMnn.TXT. */
static volatile uint32_t m15_lvset = 0;   /* 1 = rezim 2 (filtr na sadu HP1) */
static const uint32_t m15_hp1[17] = { 0xC0F08184u, 0xC0F2E02Cu, 0xC0F37A70u, 0xC0F37AD0u, 0xC0F37B8Cu, 0xC0F38024u, 0xC0F2E03Cu, 0xC0F383DCu, 0xC0F383D4u,
                                      0xC0F38070u, 0xC0F38080u, 0xC0F38094u, 0xC0F42014u, 0xC0F4204Cu, 0xC0F08B64u, 0xC0F08B6Cu, 0xC0F06804u };
static inline int m15_want(uint32_t r)
{
    if (m15_lvset) { for (int k = 0; k < 17; k++) if (m15_hp1[k] == r) return 1; return 0; }
    const uint32_t b = r & 0xFFFFF000u;
    return b == 0xC0F05000u || b == 0xC0F08000u || b == 0xC0F37000u || b == 0xC0F38000u || b == 0xC0F42000u;
}
static void m15_note(uint32_t src, uint32_t r, uint32_t v)   /* z haku lvfix: jen zapis do RAM */
{
    if (m15_st != 2u || !m15_want(r)) return;
    uint32_t i = m15_n; if (i >= m15_cap) return; m15_n = i + 1;
    uint32_t ms = (uint32_t)get_ms_clock(); m15_last = ms;
    m15_buf[3*i] = (ms - m15_t0) | (src << 28); m15_buf[3*i+1] = r; m15_buf[3*i+2] = v;
}
static void m15_engio(const uint32_t *regs) { m15_note(1, regs[0], regs[1]); }
static void m15_edo(const uint32_t *regs)
{
    if (!regs[1] || (regs[1] & 3u)) return;
    const uint32_t *bb = (const uint32_t *)regs[1]; const uint32_t c = regs[2] > 64u ? 64u : regs[2];
    for (uint32_t k = 0; k < c; k++) m15_note(3, regs[0] + 4u * k, bb[k]);
}
static void m15_rov(const uint32_t *regs)
{
    if (!regs[0] || (regs[0] & 3u)) return;
    const uint32_t *bb = (const uint32_t *)regs[0];
    for (uint32_t q = 0; q < 512u && bb[2*q] != 0xFFFFFFFFu; q++) m15_note(2, bb[2*q], bb[2*q+1]);
}
static void lt_diag_tick(uint32_t now);
static const struct lvfix_diag_hooks lt_hk_idle = { .tick = lt_diag_tick, .ev2 = hz_ev2 };   /* FL2: HZ1 kruh udalosti */
static const struct lvfix_diag_hooks lt_hk_m15  = { .tick = lt_diag_tick, .engio = m15_engio, .edo = m15_edo, .rov = m15_rov, .ev2 = hz_ev2 };
static void m15_snap(uint32_t (*d)[1024]) { for (int b = 0; b < 3; b++) for (int k = 0; k < 1024; k++) d[b][k] = (uint32_t)shamem_read(m15_blk[b] + 4u * k); }
static void m15_free(void) { if (m15_buf) { free(m15_buf); m15_buf = 0; } if (m15_s0) { free(m15_s0); m15_s0 = 0; m15_s1 = 0; } }
static void m15_write(void)
{
    char fn[32]; uint32_t sz; int i;
    if (!LD || !LD->fio_ok()) return;
    for (i = 0; i < 100; i++) { snprintf(fn, sizeof(fn), "ML/LOGS/LVM%02d.TXT", i); if (FIO_GetFileSize(fn, &sz) != 0) break; }
    if (i >= 100) return;
    FILE *f = FIO_CreateFile(fn); if (!f) return;
    snprintf(m15_fn, sizeof(m15_fn), "%s", fn + 8);   /* FX799: jmeno pro log T2 (bez ML/LOGS/) */
    static char b[4096]; int m = 0;
    m += snprintf(b + m, sizeof(b) - m, "PLAY15 zaznam Canon cesty (lvtest, lvfix %s): zapisu %d (strop %d), LV snimek stinu %d, rezim %s | M src(1 engio,2 list,3 edo) ms reg val\n", LD->build_id, (int)m15_n, (int)m15_cap, (int)m15_lvsnap,
                  m15_lvset ? (m15_quiet ? "HP1W LV 720p sada (T2 krok, pasivne)" : "HP1W LV 720p sada 40 s") : "foto bez LV");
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
    if (!m15_quiet) { beep(); NotifyBox(4000, "Canon path log %s (%d)", fn, (int)m15_n); }
}
static void lt_diag_tick(uint32_t now)   /* rl_task lvfix ~10×/s (nikdy po vypinaci) */
{
    hz_tick();   /* FL2: HZ1 (driv a1a_tick lvfix) */
    if (!m15_menu) { if (m15_st == 2u) m15_st = 3; else if (m15_st != 3u) m15_st = 0; }
    if (m15_menu == 2 && m15_st == 0u && !(lv && !RECORDING && !gui_menu_shown() && video_mode_resolution == 1)) return;   /* HP1W: jen v LV Canon 720p */
    if (m15_menu && m15_st == 0u) {
        m15_lvset = m15_menu == 2 ? 1u : 0u;
        m15_cap = m15_quiet ? M15_T2CAP : M15_CAP;
        m15_free();   /* FX799: buffer vzdy podle stropu tohoto zaznamu (st 1 -> 0 bez free nechal stary) */
        m15_buf = malloc(m15_cap * 12u);
        m15_s0 = malloc(2u * 3u * 1024u * 4u); m15_s1 = m15_s0 ? m15_s0 + 3 : 0;
        if (!m15_buf || !m15_s0) { m15_free(); if (!m15_quiet) NotifyBox(3000, "PLAY15: malloc fail"); m15_menu = 0; return; }
        memset(m15_s0, 0, 2u * 3u * 1024u * 4u);
        m15_lvsnap = lv ? 1 : 0; if (lv) m15_snap(m15_s0);
        m15_n = 0; m15_st = 1;
    }
    if (m15_st == 1u && m15_lvset) {   /* HP1W: tapy hned (v LV); start LV / zoom / Canon menu dela user behem 40 s */
        m15_t0 = now; m15_last = now;
        if (LD->attach(LVFIX_DIAG_SLOT_TEST, &lt_hk_m15) == 0) { m15_st = 2; if (!m15_quiet) NotifyBox(3000, "Canon path log: 40 s - zoom x5, x10, x1, then MENU and back"); }
        else { if (!m15_quiet) NotifyBox(3000, "PLAY15: lvfix tap busy"); m15_menu = 0; m15_st = 0; m15_free(); return; }
    }
    if (m15_st == 1u && !m15_lvset && !lv && !gui_menu_shown()) {
        m15_t0 = now; m15_last = now;
        if (LD->attach(LVFIX_DIAG_SLOT_TEST, &lt_hk_m15) == 0) m15_st = 2;   /* tapy jen behem zaznamu */
        else { NotifyBox(3000, "PLAY15: lvfix tap busy"); m15_menu = 0; m15_st = 0; m15_free(); return; }
    }
    if (m15_st == 2u && (m15_n >= m15_cap || (!m15_lvset && m15_n > 0 && now - m15_last > 15000u) || now - m15_t0 > (m15_lvset ? 40000u : 180000u))) m15_st = 3;
    if (m15_st == 3u) { LD->attach(LVFIX_DIAG_SLOT_TEST, &lt_hk_idle); m15_snap(m15_s1); m15_write(); m15_free(); m15_st = 4; m15_menu = 0; m15_quiet = 0; }
    if (m15_st == 4u && !m15_menu) m15_st = 0;
}
static int m15_t2(int on)   /* FX799: T2 — on 1 start rezimu 2 (sada HP1) tise, 0 konec (zapis v ticku), -1 jen stav; vraci m15_st (-1 bez lvfix diag) */
{
    if (!LD) return -1;
    if (on == 1 && m15_st == 0u && !m15_menu) { m15_quiet = 1; m15_fn[0] = '-'; m15_fn[1] = 0; m15_menu = 2; }
    else if (on == 0 && m15_quiet) { m15_menu = 0; if (m15_st != 2u && m15_st != 3u) m15_quiet = 0; }
    return (int)m15_st;
}
static void m15_t2_log(int start, int done, int dt)
{
    if (start) t0_log("   Canon path log (sada HP1, tap pred substituci HP1): start %s za %d ms (stav %d)\n", done ? "ano" : "NE", dt, LD ? (int)m15_st : -1);
    else t0_log("   Canon path log: konec %s za %d ms | zapisu %d (strop %d) | soubor %s\n", done ? "ano" : "NE", dt, (int)m15_n, (int)m15_cap, m15_fn);
}
static MENU_UPDATE_FUNC(m15_upd)
{
    if (!LD) { MENU_SET_WARNING(MENU_WARN_NOT_WORKING, "Needs lvfix with diag API v%d.", LVFIX_DIAG_VER); return; }
    if (m15_menu == 2 && m15_st == 0u && video_mode_resolution != 1) MENU_SET_WARNING(MENU_WARN_NOT_WORKING, "LV 720p: set Canon movie size 1280x720 50/60 first.");
    MENU_SET_RINFO("%s", m15_st == 1u ? (m15_lvset ? "starting" : "turn LV off") : m15_st == 2u ? "recording" : "");
}

/* ── menu ── */
static int t0_attach(void)   /* poradi initu modulu neni dane ⇒ pripojit i pozdeji (pri spusteni testu) */
{
    if (!T) { T = &lvplay_get_tapi ? lvplay_get_tapi(LVPLAY_TAPI_VER) : 0; if (T) { T->set_tick(t0_tick); ext_attach(); } }   /* UK9: + vzorkovac obrazu PB2/PB4 (lvtest_ext.c) */
    if (!LF) LF = &lvfix_get_api ? lvfix_get_api(LVFIX_API_VER) : 0;
    if (!TL && &lvfix_get_diag) { const struct lvfix_diag *d = lvfix_get_diag(LVFIX_DIAG_VER); if (d) { TL = d->tel; LTEV = d->tev; LSEC = d->lv_sec; } }   /* FL2: citace (driv weak exporty) i bez attach */
    if (!LD && &lvfix_get_diag && (LD = lvfix_get_diag(LVFIX_DIAG_VER)) != 0 && LD->attach(LVFIX_DIAG_SLOT_TEST, &lt_hk_idle) != 0) LD = 0;   /* UK1 */
    return T != 0;
}
/* RNG2: blok = kroky od A_MODE do dalsiho A_MODE. Start = 1. blok zacinajici na kroku >= from; konec = posledni blok koncici na kroku <= to (zadny cely ⇒ 1 blok). */
static int rng_first(const tstep_t *L, int n, int v) { if (v <= 1) return 0; int a = v - 1; while (a < n - 1 && !st_has(&L[a], A_MODE)) a++; return a; }
static int rng_last(const tstep_t *L, int n, int w, int a)
{
    if (w <= 0 || w >= n) return n - 1;
    int j = w - 1; while (j >= a && j + 1 < n && !st_has(&L[j + 1], A_MODE)) j--;   /* j = konec bloku (dalsi krok zacina blok) */
    if (j < a) { j = a; while (j + 1 < n && !st_has(&L[j + 1], A_MODE)) j++; }
    return j;
}
/* ZBR1 (25.11.): ZBS casti (28–30) — rozsah po 1 kroku, start presne (uvnitr bloku S3 zpet na hlavicku A_ZBG), konec presne; pred startem vzdy pripravne
 * kroky 1–3 (ZBP0 nuluje souhrn + baseline sondy, ZBM3, ZBP1) a posledni setup krok sekce (ZBM1 pro S2, ZB3S pro S3). Jine casti: rng_first / rng_last beze zmeny. */
static int zbr_cr(const tstep_t *p) { for (int k = 0; k < 4 && p->act[k].a != A_END; k++) if (p->act[k].a == A_ZBS && (p->act[k].c & ZB_CR)) return 1; return 0; }
static int zbr_first(const tstep_t *L, int n, int v) { if (v <= 3) return 0; int a = v - 1 < n - 1 ? v - 1 : n - 1; while (a > 3 && zbr_cr(&L[a])) a--; return a; }
static int rng_a(int p, int v) { return T2P_IS_ZBS(p) ? zbr_first(T2P[p].st, T2P[p].n, v) : rng_first(T2P[p].st, T2P[p].n, v); }
static int rng_z(int p, int w, int a) { const int n = T2P[p].n; if (!T2P_IS_ZBS(p)) return rng_last(T2P[p].st, n, w, a); return w <= 0 || w >= n ? n - 1 : w - 1 < a ? a : w - 1; }
static void t_start(int which)
{
    if (!t0_attach()) { snprintf(t0_stat, sizeof(t0_stat), "needs lvplay (tapi v%d)", LVPLAY_TAPI_VER); return; }
    if (st != ST_OFF && st != ST_DONE) { t0_abort("zastaveno z menu", (uint32_t)get_ms_clock()); return; }
    if (tlog_pend && !t0_flush()) { snprintf(t0_stat, sizeof(t0_stat), "saving the previous log - try again in a few s"); return; }   /* AB1: minuly log nejdriv na kartu */
    if (cs_run) { snprintf(t0_stat, sizeof(t0_stat), "clip scan running"); return; }   /* CS1: CF cte Clip scan */
    if (which == 2 && !LF) { snprintf(t0_stat, sizeof(t0_stat), "needs lvfix (API v%d)", LVFIX_API_VER); return; }
    if (which == 2) { if (t2_part < 0 || t2_part >= T2P_N) t2_part = 0;   /* T2v15: cast T2; FX594 jmeno logu */
        {   const int n = T2P[t2_part].n;   /* RNG1: rozsah kroku (All = brana bez extras) */
            t2_rng = (t2_from > 1 && t2_from <= n) || (t2_to > 0 && t2_to < n); }
        ch_i = !t2_part && !t2_rng ? 0 : -1; memset(ch_r, 0, sizeof(ch_r)); memset(ztr_n, 0, sizeof(ztr_n)); hold_reset(); sd_abort_keep = 0; vms_try = 0; if (&ui_cfg_hold) ui_cfg_hold = 1;
        const int p = ch_i >= 0 ? ch_list[0] : t2_part; part_set(p);
        if (p == T2P_PY && t0_rounds < 6) t0_rounds = 6;   /* PY3: part 41 = at least 6 rounds (12 Full LL windows) without the menu */
        if (p == T2P_RP && t0_rounds < 3) { rp_r0 = t0_rounds; t0_rounds = 3; }   /* RP1: 3 kola = ISO 12800 / 8000 / 3200; kola usera vrati rp_restore */
    }
    sc = which; snprintf(t0_stat, sizeof(t0_stat), "%s starting...", SC[sc].tag);
    t2_prev = -1; t2_zpn = 0; t2_zpi = 0;   /* T2v19; ZBR1: pripravne kroky nastavi jen ZBS rozsah */
    t40_arm = -1; t40_prev_bad = 0; t40_lbl = "?"; step_pyr10 = 0; t40_n = t40_bad = t40_lag = t40_hv = t40_c4 = 0;   /* 40p souhrn */
    bd_user = -1; if (which == 2 && &crop_mood_bitget && &crop_mood_bitset) { bd_user = crop_mood_bitget(); if (bd_user != 0) crop_mood_bitset(0); }   /* T2v17: zaklad T2 vzdy 14 b (urcity stav), Bit depth usera se vrati */
    osd_t0 = (uint32_t)get_ms_clock() | 1u; osd_end = 0; osd_col = COLOR_YELLOW; rec_no = 0; rec_tot = 0; round_i = 0; step_i = 0; act_i = 0;   /* T2v11 OSD (krok z minuleho behu by ukazal 64/63) */
    t0_log_reset();   /* T2g: novy beh = novy soubor TnSUM (predchozi uz watcher odnesl, jinak se prepise) */
    bl2_on = 0; memset(bl2_ag, 0, sizeof(bl2_ag)); bl2_badn = 0; bl2_bad[0] = 0; bl2_vs = bl2_lvs = 0; bl2_us = bl2_usn = bl2_usmax = 0;   /* PR1: BL2 souhrn behu */
    t0_rmparts();   /* MX2: dily minuleho behu */
    if (which == 2 && t2_rng) {   /* RNG2: start = 1. blok od kroku >= from + stav Preview / bity / HFR z kroku pred nim */
        const tstep_t *L = SC[2].st;
        const int a = rng_a(t2_run, t2_from);   /* RNG2: jen cele bloky uvnitr from..to; ZBR1: ZBS presne */
        t2_rs = a; t2_re = rng_z(t2_run, t2_to, a); t2_rlog = 0;
        if (T2P_IS_ZBS(t2_run) && a > 0) { t2_zpre[0] = 0; t2_zpre[1] = 1; t2_zpre[2] = 2; t2_zpn = 3;   /* ZBR1: pripravne kroky 1–3 + setup sekce */
            for (int i = a - 1; i >= 3; i--) if (!st_has(&L[i], A_ZBS) && !st_has(&L[i], A_ZBG)) { t2_zpre[t2_zpn++] = i; break; } }
        int p3 = -1, pz = -1, bd = -1, fr = -2;
        for (int i = 0; i < a; i++) for (int k = 0; k < 4 && L[i].act[k].a != A_END; k++) {
            const act_t *q = &L[i].act[k];
            if (q->a == A_PREV) { if (q->c >= 0x100) pz = (int)q->c; else p3 = (int)q->c; }
            else if (q->a == A_BITS) bd = (int)q->c; else if (q->a == A_FR) fr = (int)q->c; }
        if (p3 >= 0 && CT) CT->prevset(p3);
        if (pz >= 0 && CT) CT->prevset(pz);
        if (bd >= 0 && &crop_mood_bitset) crop_mood_bitset(bd);
        if (fr > -2 && CT) CT->t2fr(fr);
        t2_prev = pz >= 0 ? pz : p3;   /* kontrola sady ST_MODE jako v celem behu */
        step_i = t2_zpn ? t2_zpre[0] : a;
        snprintf(t0_stat, sizeof(t0_stat), "T2 steps %d-%d starting...", a + 1, t2_re + 1); }
    go(ST_ARM, (uint32_t)get_ms_clock());
    gui_stop_menu();
}
static int rng_step(int v, int delta, int n)   /* RNG3: 0 (start / end), 1 .. n - 1, dokola; od 3. rychleho cvaknuti stejnym smerem (< 400 ms, i drzeni) po celych desitkach */
{
    static uint32_t t = 0; static int run = 0, dir = 0;
    const uint32_t now = (uint32_t)get_ms_clock(); const int d = delta < 0 ? -1 : 1;
    run = (d == dir && now - t < 400u) ? run + 1 : 0; dir = d; t = now;
    if (run < 2) v += d;
    else v = d > 0 ? (v / 10 + 1) * 10 : v > 0 ? (v - 1) / 10 * 10 : -1;
    return v < 0 ? n - 1 : v > n - 1 ? 0 : v;
}
static MENU_SELECT_FUNC(t2_from_sel) { t2_from = rng_step(t2_from, delta, T2P[t2_part].n); }
static MENU_SELECT_FUNC(t2_to_sel) { t2_to = rng_step(t2_to, delta, T2P[t2_part].n); }
static int rng_ok(void) { return t2_part >= 0 && t2_part < T2P_N; }
static MENU_UPDATE_FUNC(t2_from_upd) { if (t2_from) MENU_SET_VALUE("%d", t2_from); else MENU_SET_VALUE("start");
    if (rng_ok()) MENU_SET_RINFO("-> %d of %d", rng_a(t2_part, t2_from) + 1, T2P[t2_part].n); }   /* RNG2: skutecny 1. krok */
static MENU_UPDATE_FUNC(t2_to_upd) { if (t2_to) MENU_SET_VALUE("%d", t2_to); else MENU_SET_VALUE("end");
    if (rng_ok()) MENU_SET_RINFO("-> %d of %d", rng_z(t2_part, t2_to, rng_a(t2_part, t2_from)) + 1, T2P[t2_part].n); }   /* RNG2: skutecny posledni krok */
static MENU_SELECT_FUNC(t0_run_sel) { t_start(0); }
static MENU_SELECT_FUNC(t1_run_sel) { t_start(1); }
static MENU_SELECT_FUNC(t2_run_sel) { t_start(2); }
static MENU_SELECT_FUNC(t3_run_sel) { t_start(3); }
static MENU_UPDATE_FUNC(t0_upd)
{
    if (!t0_attach()) MENU_SET_WARNING(MENU_WARN_NOT_WORKING, "Needs lvplay + lvfix modules.");
    MENU_SET_RINFO("%s", t0_stat);
}
static struct menu_entry lvtest_menu[] = {
    { .name = "LV autotest", .select = menu_open_submenu, .update = t0_upd,
      .help = "Automatic tests: T0 player, T1 REC + playback, T2 STABLE (all LV modes), T3 SD quick. Log: ML/LOGS/TnSUM.TXT (T2 parts: T2Pnn.TXT). Ends with SAFE TO POWER OFF.",
      .children = (struct menu_entry[]) {
        { .name = "Run T0 (player)", .select = t0_run_sel, .update = t0_upd,
          .help = "Plays every clip type on the card (5.7K CF, 5.7K+SD, 4.1K, 1080p), twice, with clip switches.",
          .help2 = "Point the camera at a detailed scene. ~4 min per round. Opening the menu aborts the test." },
        { .name = "Run T1 (REC)", .select = t1_run_sel, .update = t0_upd,
          .help = "Records 5 s clips (before/after playback), checks each clip from the file (no playback), then plays some back. Needs 5.7K CF + 1080p clips.",
          .help2 = "Run right after power on. Point the camera at a detailed scene. The test clips stay on the card." },
        { .name = "Power off when done", .priv = &ao_on, .max = 1,
          .help = "When a test ends (done or stopped): logs saved, then Canon Auto power off turns the camera off.",
          .help2 = "Needs Canon Auto power off (e.g. 1 min); with Disable the camera stays on. Resets to OFF at power on." },
        { .name = "Run T2 (STABLE)", .select = t2_run_sel, .update = t0_upd,
          .help = "All: 6 parts in a row - extras, Canon size auto, all Crop mood modes, 720p HFR, Full RAM matrix, Stress keys. Step shown on top.",
          .help2 = "All: ~4.5 h, ~100 GB on CF. Start right after power on, no HDMI. Play a video in front of the camera. Canon Movie rec. size is set by the test. STABLE verdict on screen." },
        { .name = "T2 part", .priv = &t2_part, .max = T2P_N - 1, .choices = CHOICES("All (STABLE)", "1x3 only", "1x1 only", "1x3 -> 3x3 6x", "bits matrix", "variance ABAB (player)", "REC right after REC", "3x3 frame rate", "1x1 Half", "1x3 + Half + bits", "1x1 REC stop x24", "REC after player", "Release extras", "Half ping-pong (off)", "Half switch fast (off)", "X0 Full", "4K 2.71", "Budget RB1", "K-D1 ABAB (parked)", "Preview matrix", "More hacks ABC (parked)", "4K REC + PLAY X0", "PLAY X0 switch", "Full matrix v1.0 (off)", "3x3 720p HFR", "40p stress 8b (off)", "40p HE1 stress (off)", "X0 on HDMI", "Zoom bounce probe", "Stress ISO", "Stress keys 3x3", "Dual ISO", "HDMI full", "HDMI 1x3 width", "Crop mood presets", "HDMI 1x1 REC (off)", "Smaller files ABAB (off)", "Centre 8b rows", "RAM 2.46 (off)", "Full RAM matrix", "Transitions", "Full LL switch ABAB", "Repro 16.12 (off)", "Preview brightness", "Keys check", "5.8K zoom + REC", "Grey colour", "HDMI 720p hist fix (parked)", "Frame margin", "Preview smoothness", "HFR smoothness", "48 fps check", "HDMI 1x1 REC", "Canon size auto"),
          .help = "Which T2 steps run. Only All counts as the STABLE gate. Resets to All at power on.",
          .help2 = "Release extras ~20 min, ~40 GB: 1st REC after power on until buffer full 2x, preview modes, Centre 4K/UHD/3K 14+12 bit, 1x3 60 s 2x. 1x1 only ~18 min. X0 Full ~22 min: UHD + 4K + 3K 1.60, Preview Full, REC with live preview. 4K 2.71 ~10 min: 4K only." },
        { .name = "Run T3 (SD quick)", .select = t3_run_sel, .update = t0_upd,
          .help = "~1.5 min: 2x REC 5 s + clip check + playback of the new clip; logs SD driver flags and whether the SD part (.M00) has frames.",
          .help2 = "Stops recording after the first SD failure (card protection). Ends with SAFE TO POWER OFF." },
        { .name = "Run T4 (FIO test)", .select = t4_run_sel,
          .help = "3 s: creates and appends small files on A: and B:, reads them back. Appends broken = exFAT state, format the card in camera.",
          .help2 = "Writes ML/LOGS/FIOTEST.TXT in one write (survives the broken-append state)." },
        { .name = "Clip scan (CF)", .select = cs_run_sel, .update = cs_upd,
          .help = "Re-reads MLV clips on the CF card (no playback): frame numbers, times, sizes; repeated frames are compared in full. Which clip: Clip to scan.",
          .help2 = "Only reads CF (not the SD part). All clips: ~1 s per clip. Select again to stop. Log ML/LOGS/CSCAN.TXT (one clip: CS_<clip>.TXT)." },
        { .name = "Clip to scan", .priv = &cs_sel, .min = 0, .max = CS_RMAX, .update = cs_sel_upd,
          .help = "All clips: quick check of every clip. Or one of the newest clips: every pair of neighbouring frames is compared in full.",
          .help2 = "One clip: ~0.3-1 s per frame (4 s clip ~1 min, 60 s clip ~15 min). Newest first; the list is read from the CF card." },
        { .name = "OSD test", .select = os_run_sel,
          .help = "30 s: shows a status text 4 ways (small yellow top-left, after bmp_on, big centre, NotifyBox), 6 s each. Tell which ones you can see.",
          .help2 = "Run it in the mode you test in (1x3 / 1x1 Crop mood). Log ML/LOGS/OSDTEST.TXT." },
        { .name = "Canon path log", .priv = &m15_menu, .max = 2, .choices = CHOICES("OFF", "Photo (LV off)", "LV 720p HFR set"), .update = m15_upd,
          .help = "Photo: ON in LV, turn LV off, multiple exposure, 2 photos. LV 720p: 40 s in LV (zoom x5, x10, x1, MENU and back).",
          .help2 = "Log ML/LOGS/LVMnn.TXT. Read only. LV 720p records only the preview register set of the 3x3 45-59.94 fps presets." },
        { .name = "T2 from step", .priv = &t2_from, .select = t2_from_sel, .update = t2_from_upd,
          .help = "Run part of T2, whole blocks. One click = 1 step, fast turning or holding = by 10.",
          .help2 = "First block starting at/after it (see ->). Resets at power on." },
        { .name = "T2 to step", .priv = &t2_to, .select = t2_to_sel, .update = t2_to_upd,
          .help = "Ends with the last whole block up to this step (see ->).",
          .help2 = "Log: ML/LOGS/T2RNG.TXT for All, T2Pnn.TXT for parts. Resets at power on." },
        { .name = "Rounds", .priv = &t0_rounds, .min = 1, .max = 9, .help = "How many times the whole sequence runs. Resets to 1 at power on." },
        MENU_EOL } },
};

static unsigned int lvtest_init(void)
{
    if (!is_camera("5D3", "1.2.3")) { printf("lvtest: only for 5D3 1.2.3 => disabled\n"); return 1; }   /* U0 */
    if (!t0_attach()) printf("lvtest: lvplay chybi (nebo jina verze tapi) => test neaktivni\n");
    menu_add("Debug", lvtest_menu, COUNT(lvtest_menu));
    return 0;
}
static unsigned int lvtest_deinit(void)
{
    if (T) { ext_detach(); T->set_tick(0); }   /* UK9 */
    if (LD) { LD->attach(LVFIX_DIAG_SLOT_TEST, 0); LD = 0; }   /* UK1 */
    m15_free();
    t0_free();
    if (tlog) { fio_free(tlog); tlog = 0; }
    return 0;
}

MODULE_INFO_START()
    MODULE_INIT(lvtest_init)
    MODULE_DEINIT(lvtest_deinit)
MODULE_INFO_END()


MODULE_CBRS_START()
    MODULE_CBR(CBR_SHOOT_TASK, qm_cbr, 100)   /* A_RATE */
    MODULE_CBR(CBR_VSYNC, hz_vsync_cbr, 0)   /* AEWB1: citac snimku (vstup 5 automatu Evf = evfReadOutDone) */
MODULE_CBRS_END()
