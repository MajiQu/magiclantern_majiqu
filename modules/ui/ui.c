/*
 * ui — UPRAVY UI v LV pro 5D3.123 (samostatny modul od 07.10.2026; nezavisly na lvfix/lvplay).
 *
 * UI1: CANON 16:9 PRUHY VYP. Canon je kresli dialogem LiveViewBackground (handle MEM(0x3789C)): ramy 0x19–0x1C (cerna
 * idx 02) + linky 4 px 0x1D–0x20 (seda idx 2D). Jediny, kdo je ZOBRAZUJE, je SubMovieAspect 0xFF65AC38 (jediny volajici
 * bl na 0xFF65B738 v masteru 0xFF65B300; ve fn jen DlgItem visible 1/0 + move/resize + flush, nic jineho).
 * ⇒ vstup 0xFF65AC38 = `bx lr` (1 cache slot, index 0x420) ⇒ polozky zustanou skryte (pri vzniku dialogu skryte jsou:
 * CBAR00 — prvni ~4 s LV pruhy nejsou). Plati pro Global Draw ON i OFF, nulova cena za snimek, zadna uloha.
 * Kdyz uz Canon pruhy rozvrhl pred nactenim modulu (cache masteru 0x37898+0x14 ≠ 0), skryjeme 8 polozek jednou
 * stejne jako Canon ve vetvi HDMI (0xFF359328(dlg,item,0) + flush 0xFF453EF8).
 * Zdroj: research_canon_169_listy_kdo_kresli_2026_10_03 + ddecomp 0xFF65AC38 / 0xFF65B300 (07.10.).
 *
 * HS1 (01.11., user: „dole vyjizdi pri halfshutter nejake dalsi menu, to tam nechci, focus box chci“; nahrazuje UI2b 08.10.): CANON SPODNI LISTA
 * v cistem displeji (LvInfoType 3/5, INFO tlacitko). Vsech 11 setteru spodni listy a OLC blikani jde pres branu viditelnosti FUN_ff633970;
 * pro typ 3/5 vola na 0xFF633AF0 `bl 0xFF4BCE54` = vidno, kdyz OLC stav (0x2E6E4+0x3F) ∈ {2,4,7,8} (pulka spouste / `*` / AF-ON = stav 2,
 * hypoteza 3 nohy ROM + 1 [M]) NEBO bezi 3s casovac po kolecku (+0x60 ≠ 0, Judge 0xFF4B7584). Polozka „Canon bottom bar“:
 *   Canon     = bez patche;
 *   On change = `bl 0xFF4B7584` (EBFA0EA3): Judge(typ) vrati 2 jen pri casovaci a OLC stavu ≠ 2 ⇒ kolecko 3 s ano, pulka/`*`/AF-ON nic
 *               (omezeni: behem metering timeru po pulce ani kolecko — Judge stav 2 vylucuje);
 *   Never     = `mov r0,#0` (E3A00000) ⇒ v typu 3/5 nikdy.
 * Tataz adresa ⇒ 1 slot jen kdyz neni Canon; cache index 0x2E0 (volny; uvnitr FUN_ff4bce54 kolize 0x640 mlv_lite a 0x660 sd_uhs).
 * Ostatni typy INFO, Q, horni dialogy, AF ramecek, vodovaha beze zmeny. Zadny hak, nic za snimek, ucinek od dalsiho prekresleni (refresh 50 ms;
 * za REC mlv_lite 8192 ms). Zdroj: research_2026_11_01_canon_gui/SYNTEZA.md §1 [R], slova overena v ROM1.BIN.
 * (UI2b 08.10. = Judge vzdy 0 na 0xFF4B759C ⇒ kolecko bez listy — user to nechtel; UI2 = cele okno DlgLiveView — Q/INFO neviditelne.)
 *
 * QM1/QM2 (02.11.): RATE v movie LV = rychle menu (qmenu.c — Mode / Resolution / Aspect / Aperture / Shutter / ISO / WB / Dual ISO / Bit depth, „L“); Prefs → Button shortcuts →
 * RATE in LiveView = Quick menu (vychozi) / Canon. Hak key_raw jen preda kod ui_qm_key (fronta), prace v rb_tick (ui_qm_tick). KEY5 akce pro RATE pryc.
 *
 * UI anglicky, logy a komentare cesky. ⚠️ ML snprintf umi jen %d %x %08x %s.
 */

#include <module.h>
#include <dryos.h>
#include <menu.h>
#include <config.h>
#include <patch.h>
#include <mem.h>
#include <bmp.h>                 /* lvfix_api.h: inline pomucky ld_dots */
#include <property.h>
#include <propvalues.h>
#include <tasks.h>
#include <lens.h>                /* WHL1: lens_info (otisk expozice) */
#include "../lvfix/lvfix_api.h"   /* CL2 brana zapisu na kartu (fio_ok) */
extern const struct lvfix_api *lvfix_get_api(int ver) __attribute__((weak));
extern volatile int __attribute__((weak)) lvfix_dbgkit;   /* RC1: UI.TXT je diagnostika ⇒ jen s debug kitem (lvdbg) */
#define UI_DBGKIT (&lvfix_dbgkit && lvfix_dbgkit)

#ifndef UI_BUILD
#define UI_BUILD "dev"
#endif

#define CB_FN       0xFF65AC38u   /* SubMovieAspect: rozmisti a zobrazi ramy/linky */
#define CB_FN_ORIG  0xE92D4FFFu   /* push {r0-r11,lr} */
#define CB_BXLR     0xE12FFF1Eu
#define CB_DLG      0x0003789Cu   /* MEM = handle dialogu LiveViewBackground (0 = neni) */
#define CB_LAID     0x000378ACu   /* 0x37898+0x14: cache masteru (≠ 0 = rozvrzeno) */
#define CB_SHOW     0xFF359328u   /* (dlg, item, on) = DlgItem prop 1 */
#define CB_FLUSH    0xFF453EF8u   /* (dlg) = flush dirty obdelniku */

static CONFIG_INT("ui.cbars", cb_hide, 1);   /* 1 = Canon 16:9 pruhy skryte, 0 = Canon */
/* HF3 (user 05.11. FX490–FX493 na HDMI: svetle fialovy tenky obdelnik, „neni z cropmarks“, kotveny vlevo nahore / svisle cary na HDMI 150 a 1770):
 * = linky LiveViewBackground 0x1D–0x20 (4 px, paleta 0x2D). Master 0xFF65B300 vola bud SubMovieAspect 0xFF65AC38 (patch UI1), NEBO podle
 * 0xFF65C9EC vetev 0xFF65A3A0 (multi-aspect), ktera linky ukaze taky [R ROM sken volani SHOW/MOVE/RESIZE] — na HDMI je dialog 960x540 od
 * pocatku BMP (0xFF659F04), takze prava/spodni linka plochy 720x480 = HDMI x 1440 / y 960, plochy 1620x1080 @150 = svisle HDMI 142..150 a
 * 1770..1778 [M foto IMG_5675 / IMG_5676]. Na externim vystupu proto patch master (1 slot misto SubMovieAspect; cache 0x37898+0x14.. cte jen
 * kod dialogu [R research_canon_169_listy]); na LCD beze zmeny (bit-identicke). Externi vystup = lvfix_ext (HPD) nebo hdmi_code >= 5,
 * jednou za zapnuti (kabel se meni jen pri vypnutem fotaku). */
#define CB_MASTER      0xFF65B300u   /* master ram/linek: VramArea + VisibleArea ⇒ 0xFF65AC38 nebo 0xFF65A3A0 */
#define CB_MASTER_ORIG 0xE92D4FF0u   /* push {r4-r11,lr} */
extern volatile uint32_t __attribute__((weak)) lvfix_ext;   /* lvfix HP1: != 0 = externi vystup (HPD HDMI / AV) */
extern volatile uint32_t lvfix_ui_hb[8] __attribute__((weak));   /* FX499: citace ui pro log lvfix (BOOTFIX GD1) — UI.TXT ve FX497/498 jen init [M], pricina neznama:
                                                                 * 0 rb_tick, 1 vzorek uif, 2 pokus o radek uif, 3 zapsano, 4 nalez linek, 5 skryto, 6 bez ucinku, 7 cb_hid */
#define UI_HB(i, v) do { if (lvfix_ui_hb) lvfix_ui_hb[i] = (uint32_t)(v); } while (0)
static uint32_t cb_at = CB_FN;                /* HF3: kde je patch (CB_FN na LCD, CB_MASTER na externim vystupu) */
static int cb_ext = 0, cb_mfail = 0;         /* HF3: externi vystup viden (do vypnuti) / patch master selhal (zaloha SubMovieAspect) */

#define HS_ADDR     0xFF633AF0u   /* brana FUN_ff633970, typ 3/5: bl 0xFF4BCE54 */
#define HS_ORIG     0xEBFA24D7u   /* bl 0xFF4BCE54 (OLC stav ∈ {2,4,7,8} || +0x60) */
static const uint32_t hs_new[3] = { 0, 0xEBFA0EA3u /* bl Judge 0xFF4B7584 */, 0xE3A00000u /* mov r0,#0 */ };
#define LI_DLG      0x0003326Cu   /* MEM = handle dialogu DlgLiveView (0 = neni) — jen log */
#define LI_DISP     (0x00033268u + 0x74u)   /* stav Disp (1) / Undisp (0) — jen log */
static CONFIG_INT("ui.bbar", hs_mode, 0);    /* HS1: 0 Canon, 1 On change, 2 Never (stary klic ui.lvinfo3 = UI2b se uz necte) */
static int hs_ret = -99, hs_cur = 0;         /* navrat patch_instruction (0 = aktivni) + prave aplikovany rezim */
static uint32_t li_win_vis(void) { uint32_t d = MEM(LI_DLG); return d ? MEM(MEM(d + 4u) + 4u) : 0xFFu; }
/* HS1 pasivni sonda (§1c, jen s debug kitem, mimo REC): prechody OLC stavu 0x2E6E4+0x3F a casovace listy 0x33268+0x60 — cetnost hodnot + posledni */
static int hs_n3f[16], hs_n60 = 0, hs_last3f = -1, hs_last60 = -1, hs_tr = 0;
static int cb_ret = -99;                     /* navrat patch_instruction (0 = aktivni) */

static int cb_hid = 0;
static int ui_free = -1;                    /* FX177: volne sloty patchu pri initu ui (sonda) */                       /* kolikrat jsme skryli uz zobrazene polozky */

/* RB1 (user 28.10.: „pri REC se obrazovka zesvetli“): podsviceni LCD = PROP_LCD_BRIGHTNESS 1..7 (totez jako Canon menu „LCD brightness“; jadro
 * set_backlight_level / backlight_level, jako ML powersave „dim“). Tick CBR_SHOOT_TASK: 0,7 s po startu REC zvysit (+1 / +2 / 7), 1 s po konci REC
 * vratit; zadny zapis v GUI/prop haku (pravidlo 4), po vypinaci nic (pravidlo 1). Jen pri rucnim jasu (PROP_LCD_BRIGHTNESS_MODE 1; v Auto ho ML neumi
 * vratit, powersave.c). Nastaveni je trvale v Canonu ⇒ vypnuti za REC (navrat nesmi bezet) by nechalo zvyseny jas ⇒ uzivatelska uroven v cfg
 * (ui.rb_user, uklada ML pri zavreni menu) a ≥ 8 s po startu mimo REC navrat, kdyz backlight_level == zvysena hodnota z rb_user a != rb_user. */
static CONFIG_INT("ui.recbright", rb_mode, 0);   /* 0 OFF, 1 +1, 2 +2, 3 Max (7) */
static CONFIG_INT("ui.rb_user", rb_user, 0);     /* posledni uzivatelska uroven mimo REC (0 = nevime) */
extern int backlight_level;
extern void set_backlight_level(int level);
extern volatile uint32_t __attribute__((weak)) lvfix_pwr_ev;   /* lvfix: 1. udalost vypinace / Auto power off */
static int rb_lcdmode = -1;                      /* 0 auto, 1 manual, -1 nevime */
static int rb_on = 0, rb_lvl = 0, rb_boot = 0;   /* zvyseno nami / uroven pred zvysenim / kontrola po startu hotova */
static int rb_up = 0, rb_down = 0, rb_fix = 0;   /* citace: zvyseni, navraty po REC, navrat po startu */
static int rb_tgt(int lvl) { return rb_mode >= 3 ? 7 : (lvl + rb_mode > 7 ? 7 : lvl + rb_mode); }
PROP_HANDLER(PROP_LCD_BRIGHTNESS_MODE) { rb_lcdmode = (int)buf[0]; }   /* jen ulozit */
static void key_step(uint32_t now);
static void hs_probe(void);
static CONFIG_INT("ui.rateqm", qm_btn, 0);       /* QM1: 0 = Quick menu (vychozi), 1 = Canon (RATE jako drive: jadro arrow shortcuts) */
extern int ui_qm_key(int p, int on);             /* qmenu.c */
extern void ui_qm_tick(uint32_t now, int on);
extern int ui_qm_items(void);
extern int ui_qm_presets(void);
extern int ui_qm_busy(uint32_t now);             /* QM3: QM bezi nebo zavreno < 500 ms ⇒ KEY5 nic */
extern int crop_qm_info(int cfg) __attribute__((weak));
static void cb_apply(void); static int cb_ext_now(void); static void ui_log(const char *what);   /* HF3: z rb_tick */
static void cb_relaid_tick(uint32_t now);   /* HF5 */
static int cb_det_n, cb_det_hide, cb_det_miss;   /* HV9 (definice u cb_relaid_tick) */
static void uf_tick(uint32_t now);   /* HF4 sonda (jen debug kit) */
static unsigned int rb_tick(unsigned int ctx)
{
    if (ml_shutdown_requested || (&lvfix_pwr_ev && lvfix_pwr_ev)) return CBR_RET_CONTINUE;
    {   static uint32_t hb = 0; UI_HB(0, ++hb); UI_HB(4, cb_det_n); UI_HB(5, cb_det_hide); UI_HB(6, cb_det_miss); UI_HB(7, cb_hid); }   /* FX499 jen RAM */
    if (!cb_ext && cb_ext_now()) { cb_ext = 1; cb_apply(); ui_log("ext"); }   /* HF3: Canon linky pozadi i z vetve multi-aspect pryc (jednou za zapnuti) */
    cb_relaid_tick((uint32_t)get_ms_clock());   /* HF5: linky LiveViewBackground pryc i v kazde NOVE instanci dialogu (externi vystup) */
    uf_tick((uint32_t)get_ms_clock());   /* HF4: sonda vrstvy fialoveho obdelniku */
    key_step((uint32_t)get_ms_clock());   /* KEY4 */
    ui_qm_tick((uint32_t)get_ms_clock(), !qm_btn);   /* QM1 */
    hs_probe();                           /* HS1 sonda */
    const uint32_t now = (uint32_t)get_ms_clock();
    const int rec = RECORDING ? 1 : 0, lvl = backlight_level;
    static int prev = -1; static uint32_t edge = 0;
    if (rec != prev) { prev = rec; edge = now; }
    if (lvl < 1 || lvl > 7) return CBR_RET_CONTINUE;
    if (rb_on) {
        if (!rec && (int32_t)(now - edge) >= 1000) { set_backlight_level(rb_lvl); rb_on = 0; rb_down++; }
        return CBR_RET_CONTINUE;
    }
    if (!rb_boot) {
        if (rec || now < 8000u) return CBR_RET_CONTINUE;
        rb_boot = 1;
        if (rb_mode && rb_user >= 1 && rb_user <= 7 && lvl != rb_user && lvl == rb_tgt(rb_user)) { set_backlight_level(rb_user); rb_fix++; return CBR_RET_CONTINUE; }
    }
    if (!rec) { rb_user = lvl; return CBR_RET_CONTINUE; }
    if (rb_mode && rb_lcdmode == 1 && (int32_t)(now - edge) >= 700 && rb_tgt(lvl) > lvl) { rb_lvl = lvl; set_backlight_level(rb_tgt(lvl)); rb_on = 1; rb_up++; }
    return CBR_RET_CONTINUE;
}

/* KEY4 (user 01.11.: „dej tam na vyber vsechny polozky z live view — false color, cropmarks atd., dual iso, global draw; Creative dnes
 * default“; nahrazuje KEY2 28.10. = jen Q → False color). 4 tlacitka v LV = volitelna akce (Prefs → Button shortcuts), vychozi Canon.
 * Akce: prepnout LV polozku (jadro kib_lv_toggle = stejne promenne jako ML menu Overlay), Global Draw (prohlednout obraz bez overlayu),
 * Dual ISO (dual_iso.mo; nahled dal podle Crop mood > Dual ISO). Crop mood preset zamerne ne (user: patri do RATE menu).
 * Histogram a Magic Zoom ne (GD ON: histogram zastavi obraz, MZ nejede — project_TODO_GD_ON_histogram_zamrzne_MZ_2026_10_27).
 * Surove kody (CBR_KEYPRESS_RAW typ 0, research_2026_10_28_vecer R8 §5 [R]): Q 0x1D; M-Fn 0x18 (MPU ho posle jen mimo mereni);
 * LIGHT 0x20 (jen stisk; MPU horni LCD rozsviti sam); Creative photo 0x23 pri stisku I pusteni ⇒ akce na 1., 2. do 1,5 s jen spolknout
 * (jinak Canon otevre Picture Style; lvplay AU3 [M]). `*` / AF-ON nejdou (MPU je posila jako „metering start“ 0x4E = pulka spouste, R8).
 * V LV bez Canon dialogu (liveview_display_idle — v prehravaci lvplay GUI rezim 86 ⇒ neplati), mimo ML menu a REC: v haku jen priznak
 * a spolknout (pravidlo 4), prace v rb_tick (CBR_SHOOT_TASK). Overlay zapnuty s GD VYP zapne GD v LV; jeho vypnuti tlacitkem GD vrati.
 * Zpetna vazba: kratka hlaska nahore uprostred kreslena opakovane 1,2 s (NotifyBox v 1x1 Full neni videt — feedback_notifybox). */
/* KEY5 (02.11., FX471 [M]: M-Fn 0x18 a LIGHT 0x20 v LV 0× — research_2026_11_01_noc_tlacitka [R]: MPU je v GUI stavu IDLE neposle, hlasi jen
 * „nejake tlacitko“ 0x52 bez parametru, spolecne pro M-Fn / LIGHT / vyber AF bodu ⇒ samostatne nejdou): tlacitka Q 0x1D, RATE 0x21 (jen stisk,
 * [M] KEY1 3× 0x52+0x21, v LV Canon nic), Creative 0x23 a virtualni „M-Fn / LIGHT ×2“ = dve OSAMOCENE 0x52 (zadna jina udalost typu 0 krome OLC 0x67
 * v ±200 ms) do 500 ms (princip upstream zoom tricku tweaks.c, „not reliable“ ⇒ dvojklik). `*` / AF-ON = pulka spouste (DEAD END pres udalosti). */
#define KEY_N 4
enum { K_Q, K_RATE, K_CRE, K_DBL };
static const int key_code[KEY_N] = { 0x1D, 0x21, 0x23, -1 };   /* K_DBL nema kod (rozhoduje tick) */
static CONFIG_INT("ui.qbtn", qb_mode, 0);       /* 0 Canon, 1 False color (= KEY2), 2.. viz act_name */
static int rtb_mode = 0;                         /* QM1: RATE uz bez akce KEY5 (stary klic ui.ratebtn se necte) — jen pasivni citac key_seen */
static CONFIG_INT("ui.crebtn", crb_mode, 0);
static CONFIG_INT("ui.dblbtn", dbb_mode, 0);
static int * const key_mode[KEY_N] = { &qb_mode, &rtb_mode, &crb_mode, &dbb_mode };
static volatile uint32_t kd_t1 = 0, kd_t2 = 0, kd_oth = 0;   /* KEY5: casy poslednich dvou 0x52 a posledni jine udalosti typu 0 */
static volatile int kd_b1 = 0, kd_b2 = 0;                     /* KEY5: 0x52 neosamocene (jina udalost v ±200 ms) */
static int kd_hit = 0, kd_miss = 0;                           /* KEY5: dvojklik rozpoznan / zahozen (pasivne i v rezimu Canon) */
/* WHL1 (02.11., agent QM3 [M]: kolecka v movie LV posila MPU jen jako osamocene 0x52 ⇒ toceni = falesny dvojklik M-Fn / LIGHT ⇒ Global Draw):
 * kolecko meni expozici Canonu (cas / clona / ISO), M-Fn ani LIGHT ne ⇒ otisk expozice pri 1. 0x52 paru vs pri rozhodnuti; zmena = kolecko, ne dvojklik. */
static volatile uint32_t kd_s1 = 0, kd_s2 = 0; static int kd_whl = 0;
static uint32_t kd_sig(void) { return ((uint32_t)lens_info.raw_shutter << 16) ^ ((uint32_t)lens_info.raw_aperture << 8) ^ (uint32_t)lens_info.raw_iso; }   /* jen cteni RAM */
static volatile int kd_qm = 0;                                /* QM3: 0x52 / akce KEY5 ignorovany, protoze bezelo QM (kolecko = 0x52, FX479) */
enum { A_CANON, A_FC, A_GD, A_ZEB, A_PEAK, A_CROP, A_SPOT, A_WAVE, A_VECT, A_LEVEL, A_GHOST, A_DISO, A_N };
static const char * const act_name[A_N] = { "Canon", "False color", "Global Draw", "Zebras", "Focus peaking", "Cropmarks", "Spotmeter",
                                            "Waveform", "Vectorscope", "Level", "Ghost image", "Dual ISO" };
static const int act_kib[A_N] = { 0, 3, 0, 1, 2, 4, 5, 6, 7, 8, 9, 0 };   /* id pro kib_lv_toggle (zebra.c) */
extern int kib_global_draw_lv(int on);
extern int kib_lv_toggle(int id);
extern int liveview_display_idle(void);
extern void redraw(void);
extern WEAK_FUNC(ret_0) int dual_iso_set_enabled(bool enabled);
extern WEAK_FUNC(ret_0) int dual_iso_is_enabled(void);
static volatile int key_req = -1;                 /* index tlacitka k provedeni (rb_tick) */
/* KEY6 (user 08.11. pri brane: „behem REC zadne jine tlacitko krome REC a vypinace nesmi vyfungovat; chci to potvrzene vsude“).
 * Dira [K]: hak key_raw sice akci za REC nepripusti, ale VYKONAVATEL v rb_tick kontrolu RECORDING nemel ⇒ stisk tesne pred startem REC
 * (key_req uz nastaveno, REC zacne driv nez tik) se provedl za REC — presne cesta k „Q zaplo dual ISO“ (A_DISO nize).
 * Oprava: druha brana ve vykonavateli (zahodit a spocitat). Dukaz: ui_k6_n = surove udalosti za REC po kodech, ui_k6_act = kolikrat
 * byla akce zahozena (musi byt > 0 jen kdyz user opravdu mackal) — lvfix je tiskne do BOOTFIX/LVR.
 * Tvrde spolknuti VSECH klaves za REC zatim NE: neznam surovy kod tlacitka REC (KEY1 ring v logu k nemu nesaha) a spolknout ho
 * by znamenalo nejde zastavit nahravka. Allowlist az z dat, ktera tahle vrstva prinese. */
#define K6_N 6
volatile uint32_t ui_k6_n = 0, ui_k6_act = 0, ui_k6_eat = 0, ui_k6_code[K6_N], ui_k6_cnt[K6_N];
static void k6_note(uint32_t code)
{
    ui_k6_n++;
    for (int i = 0; i < K6_N; i++) {
        if (ui_k6_cnt[i] && ui_k6_code[i] == code) { ui_k6_cnt[i]++; return; }
        if (!ui_k6_cnt[i]) { ui_k6_code[i] = code; ui_k6_cnt[i] = 1; return; }
    }
}
static volatile uint32_t key_cre_t = 0;           /* cas 1. udalosti Creative (0 = zadna) */
static volatile int key_seen[KEY_N], key_act[KEY_N];   /* citace: surova udalost videna / provedena akce */
static int key_gd_btn = 0;                        /* GD v LV zapnulo tlacitko (pri vypnuti overlaye ho vratit) */
static int key_last = -1, key_last_on = -1;       /* posledni akce + vysledek (log) */
static char toast_s[40]; static uint32_t toast_t = 0; static int toast_up = 0;
static void ui_log(const char *what);
/* UI2 sonda KEY5 (FX471 [M]: M-Fn 0x18 a LIGHT 0x20 videno 0×, Q 22×, Creative 4×; jadro KEY1 v jinem startu 3× „0x52 + 0x21“ bez 0x22):
 * kruh poslednich 32 udalosti typu 0, ktere DOSLY do ui (krome OLC 0x67) — v haku jen zapis do RAM (pravidlo 4), vypis v ticku 3 s po utichnuti. */
#define KR_N 32
static volatile uint32_t kr_ms[KR_N], kr_pa[KR_N], kr_n = 0;
static void kr_log(const char *what);
static unsigned int key_raw(unsigned int ctx)
{
    const struct event *e = (const struct event *)ctx;
    if (!e || e->type != 0) return 1;
    if (RECORDING && e->param != 0x67) {   /* KEY6: dukaz, co za REC prislo (0x67 = OLC, interni) */
        k6_note((uint32_t)e->param);
        /* KEY6b (08.11. po FX552 [M]: `KEY6 za REC udalosti 7 ... 1d x1` = Q doslo za REC, nase akce 0, a PRESTO se klip zastavil ⇒ stopuje ho Canon,
         * kteremu jsme klavesu poslali dal). Spolknout proto za REC klavesy, u kterych VIME, co jsou, a ktere za nahravani nemaji co delat:
         * Q 0x1D, RATE 0x21, Creative 0x23. Vsechno ostatni jde dal — tlacitko REC (jeho surovy kod zatim neznam) se nesmi spolknout, jinak
         * by nesla zastavit nahravka. Dalsi kody pridam, az je KEY6 ukaze. */
        if (e->param == 0x1D || e->param == 0x21 || e->param == 0x23) { ui_k6_eat++; return 0; }
    }
    if (e->param != 0x67) {
        const uint32_t i = kr_n & (KR_N - 1), tn = (uint32_t)get_ms_clock(); kr_ms[i] = tn; kr_pa[i] = ((uint32_t)(e->param & 0xFFFF) << 8) | ((uint32_t)e->arg & 0xFF); kr_n = kr_n + 1;   /* UI2 KEY5 */
        if (e->param == 0x52 && ui_qm_busy(tn)) { kd_qm++; return 1; }   /* QM3: kolecko pri QM ≠ dvojklik M-Fn / LIGHT (0x52 jde dal Canonu) */
        if (e->param == 0x52) { kd_t1 = kd_t2; kd_b1 = kd_b2; kd_s1 = kd_s2; kd_t2 = tn ? tn : 1; kd_s2 = kd_sig(); kd_b2 = kd_oth && tn - kd_oth < 200u; return 1; }   /* KEY5: 0x52 nikdy nespolknout; WHL1 otisk */
        kd_oth = tn ? tn : 1; if (kd_t2 && tn - kd_t2 < 200u) kd_b2 = 1;
    }
    if (!ml_shutdown_requested && !(&lvfix_pwr_ev && lvfix_pwr_ev) && !ui_qm_key((int)e->param, !qm_btn)) return 0;   /* QM1: jen fronta (pravidlo 4) */
    int k = 0;
    while (k < KEY_N && key_code[k] != (int)e->param) k++;
    if (k >= KEY_N) return 1;
    key_seen[k]++;
    if (!*key_mode[k] || *key_mode[k] >= A_N) return 1;
    if (ml_shutdown_requested || (&lvfix_pwr_ev && lvfix_pwr_ev)) return 1;
    const uint32_t now = (uint32_t)get_ms_clock();
    if (k == K_CRE && key_cre_t) { const int dup = now - key_cre_t < 1500u; key_cre_t = 0; if (dup) return 0; }   /* pusteni Creative */
    if (ui_qm_busy(now)) { kd_qm++; return 1; }   /* QM3: pri QM zadna akce KEY5 (klavesa Canonu / QM ji zavrel) */
    if (!lv || gui_menu_shown() || RECORDING || !liveview_display_idle()) return 1;
    if (k == K_CRE) key_cre_t = now ? now : 1;
    key_req = k;
    return 0;
}
static void key_step(uint32_t now)   /* rb_tick (CBR_SHOOT_TASK) */
{
    if (kd_t2 && now - kd_t2 >= 300u) {   /* KEY5: po 0x52 300 ms ticha ⇒ rozhodnout dvojklik (vzdy pocitat, akce jen kdyz neni Canon) */
        const uint32_t t1 = kd_t1, t2 = kd_t2; const int whl = t1 && kd_sig() != kd_s1;   /* WHL1: expozice se od 1. 0x52 zmenila ⇒ kolecko */
        const int ok = t1 && !kd_b1 && !kd_b2 && !whl && t2 - t1 >= 60u && t2 - t1 <= 500u;
        if (whl) kd_whl++;
        kd_t1 = kd_t2 = 0; kd_b1 = kd_b2 = 0;
        if (ok) { kd_hit++; key_seen[K_DBL]++;
                  if (dbb_mode && dbb_mode < A_N && lv && !gui_menu_shown() && !RECORDING && liveview_display_idle() && key_req < 0 && !ui_qm_busy(now)) key_req = K_DBL; }
        else if (t1) kd_miss++;
    }
    const int k = key_req;
    if (k >= 0) {
        key_req = -1;
        if (RECORDING) { ui_k6_act++; return; }   /* KEY6: za REC zadna akce tlacitka (i kdyz pozadavek vznikl tesne pred startem) */
        const int a = *key_mode[k];
        int on = -1;
        if (a == A_GD) { const int p = kib_global_draw_lv(1); if (p & 1) kib_global_draw_lv(0); on = !(p & 1); key_gd_btn = 0; }
        else if (a == A_DISO) { if (dual_iso_set_enabled(dual_iso_is_enabled() ? 1 : 0)) { on = !dual_iso_is_enabled(); dual_iso_set_enabled(on); } }
        else if (a > A_CANON && a < A_N) {
            on = kib_lv_toggle(act_kib[a]);
            if (on == 1) { if (!(kib_global_draw_lv(1) & 1)) key_gd_btn = 1; }
            else if (on == 0 && key_gd_btn) { kib_global_draw_lv(0); key_gd_btn = 0; }
        }
        key_act[k]++; key_last = a; key_last_on = on;
        if (a == A_DISO && on < 0) snprintf(toast_s, sizeof(toast_s), "Dual ISO: no module");
        else snprintf(toast_s, sizeof(toast_s), "%s %s", act_name[a], on ? "ON" : "OFF");
        toast_t = now; toast_up = 1;
        redraw();
        ui_log("key");
    }
    static uint32_t kr_seen = 0, kr_t = 0, kr_logged = 0;   /* UI2 KEY5: kruh udalosti vypsat 3 s po posledni (mimo REC) */
    { const uint32_t kn = kr_n;
      if (kn != kr_seen) { kr_seen = kn; kr_t = now ? now : 1; }
      else if (kn != kr_logged && kr_t && now - kr_t >= 3000u && !RECORDING) { kr_logged = kn; kr_log("keyring"); } }
    static int seen_prev = 0; static uint32_t seen_t = 0;   /* pasivne: dorazi M-Fn / LIGHT / Creative v LV? (i v rezimu Canon) */
    const int seen = key_seen[0] + key_seen[1] + key_seen[2] + key_seen[3];
    if (seen != seen_prev) { seen_prev = seen; seen_t = now ? now : 1; }
    else if (seen_t && now - seen_t >= 3000u && !RECORDING) { seen_t = 0; ui_log("keys"); }
    if (!toast_up) return;
    if (now - toast_t >= 1200u || !lv || gui_menu_shown() || RECORDING) { toast_up = 0; redraw(); return; }
    const int f = FONT(FONT_LARGE, COLOR_WHITE, COLOR_TRANSPARENT_BLACK);
    bmp_printf(f, 360 - bmp_string_width(f, toast_s) / 2, 56, "%s", toast_s);   /* y 56: v hornim pruhu 2.46; mimo testovaci body krytu lvfix */
}

static void ui_log(const char *what)
{
    /* Pravidlo 2 (R1 27.10.: driv primo FIO): zapis jen pres branu lvfix — fio_ok = ne za REC, ne 6 s po klavese zaznamu, ne po vypinaci.
     * Bez lvfix (nebo jina verze API) nic: UI.TXT je jen diagnostika. UK6: brana PRED formatovanim (bez kitu zadna prace). */
    const struct lvfix_api *lf = &lvfix_get_api ? lvfix_get_api(LVFIX_API_VER) : 0;
    if (!UI_DBGKIT || !lf || !lf->fio_ok()) return;
    char b[640];
    int n = snprintf(b, sizeof(b), "ui %s | %s | KONFIG cbars %d | patch 0x%08x ret %d (ROM 0x%08x) | dlg 0x%08x laid %d | hid %d ext %d mfail %d"
                     " | HS1 bbar %d (aplik %d) patch ret %d (0x%08x) dlg 0x%08x disp %d win_vis %d infotype %d | OLC3f %d n2 %d n4 %d n7 %d n8 %d jine %d tim %d n60 %d prechodu %d | FX177 sloty volne %d"
                     " | RB1 rec jas %d user %d lcdmode %d lvl %d zvyseni %d navratu %d po startu %d"
                     " | KEY5 mody Q/RATE/Cre/x2 %d/%d/%d/%d videno %d/%d/%d/%d akci %d/%d/%d/%d posl akce %d stav %d gd_btn %d"
                     " | QM1 quick %d polozek %d presetu %d test %d | t %d ms\n",
                     UI_BUILD, what, cb_hide, cb_at, cb_ret, MEM(cb_at), MEM(CB_DLG), MEM(CB_LAID), cb_hid, cb_ext, cb_mfail,
                     hs_mode, hs_cur, hs_ret, MEM(HS_ADDR), MEM(LI_DLG), (int)MEM(LI_DISP), (int)li_win_vis(), (int)MEM(0x46B54u),
                     hs_last3f, hs_n3f[2], hs_n3f[4], hs_n3f[7], hs_n3f[8], hs_n3f[0] + hs_n3f[1] + hs_n3f[3] + hs_n3f[5] + hs_n3f[6] + hs_n3f[9] + hs_n3f[10] + hs_n3f[11] + hs_n3f[12] + hs_n3f[13] + hs_n3f[14] + hs_n3f[15],
                     hs_last60, hs_n60, hs_tr, ui_free,
                     rb_mode, rb_user, rb_lcdmode, backlight_level, rb_up, rb_down, rb_fix,
                     qb_mode, rtb_mode, crb_mode, dbb_mode, key_seen[0], key_seen[1], key_seen[2], key_seen[3],
                     key_act[0], key_act[1], key_act[2], key_act[3], key_last, key_last_on, key_gd_btn,
                     !qm_btn, ui_qm_items(), ui_qm_presets(), &crop_qm_info ? crop_qm_info(2) : -1, (int)get_ms_clock());
    if (n > (int)sizeof(b) - 1) n = sizeof(b) - 1;
    FILE *f = FIO_CreateFileOrAppend("ML/LOGS/UI.TXT");
    if (f) { FIO_WriteFile(f, b, n); FIO_CloseFile(f); }
}

/* UI2: radek „ui2“ = kruh KEY5 (ms pred vypisem:param:arg, nejstarsi vlevo) + stav Canon pruhu 3x3 16:9; jen s debug kitem, pres fio_ok */
static void kr_log(const char *what)
{
    const struct lvfix_api *lf = &lvfix_get_api ? lvfix_get_api(LVFIX_API_VER) : 0;
    if (!UI_DBGKIT || !lf || !lf->fio_ok()) return;   /* pravidlo 2: jen pres branu lvfix, jen s debug kitem; UK6: pred formatovanim */
    static uint32_t done = 0;
    char b[640];
    const uint32_t kn = kr_n, now = (uint32_t)get_ms_clock();
    uint32_t i0 = (kn - done > KR_N) ? kn - KR_N : done;
    int n = snprintf(b, sizeof(b), "ui2 %s | %s | cbars %d patch ret %d dlg 0x%08x laid %d | x2 hit %d miss %d qm %d whl %d | udalosti %d..%d (ms pred:param:arg)",
                     UI_BUILD, what, cb_hide, cb_ret, MEM(CB_DLG), MEM(CB_LAID),
                     kd_hit, kd_miss, (int)kd_qm, kd_whl, (int)i0, (int)kn - 1);
    for (uint32_t i = i0; i < kn && n < (int)sizeof(b) - 24; i++) {
        const uint32_t k = i & (KR_N - 1);
        n += snprintf(b + n, sizeof(b) - n, " %d:%x:%x", (int)(now - kr_ms[k]), (int)(kr_pa[k] >> 8), (int)(kr_pa[k] & 0xFF));
    }
    done = kn;
    if (n > (int)sizeof(b) - 2) n = sizeof(b) - 2;
    b[n++] = '\n'; b[n] = 0;
    FILE *f = FIO_CreateFileOrAppend("ML/LOGS/UI.TXT");
    if (f) { FIO_WriteFile(f, b, n); FIO_CloseFile(f); }
}

/* skryt 8 polozek jako Canon ve vetvi HDMI (0xFF65AC38: par ram+linka, flush) */
static void cb_hide_now(void)
{
    uint32_t dlg = MEM(CB_DLG);
    if (!dlg || !MEM(CB_LAID)) return;
    for (int it = 0x19; it <= 0x1C; it++) {
        ((void (*)(uint32_t, int, int))CB_SHOW)(dlg, it, 0);
        ((void (*)(uint32_t, int, int))CB_SHOW)(dlg, it + 4, 0);
        ((int (*)(uint32_t))CB_FLUSH)(dlg);
    }
    cb_hid++;
}

static void cb_apply(void)
{
    const uint32_t fn = cb_ext ? CB_MASTER : CB_FN;   /* HF3 */
    if (cb_ret == 0 && cb_at != fn) { unpatch_memory(cb_at); cb_ret = -99; }   /* HF3: LCD → externi vystup: slot uvolnit, pak master */
    if (cb_hide && cb_ret != 0) {
        cb_ret = patch_instruction(fn, fn == CB_MASTER ? CB_MASTER_ORIG : CB_FN_ORIG, CB_BXLR, "ui: Canon 16:9 bars off");
        if (cb_ret != 0 && fn == CB_MASTER) {   /* HF3: master nejde (slot / cache index) ⇒ zpet SubMovieAspect jako drive */
            cb_mfail++;
            cb_ret = patch_instruction(CB_FN, CB_FN_ORIG, CB_BXLR, "ui: Canon 16:9 bars off");
            if (cb_ret == 0) cb_at = CB_FN;
        } else if (cb_ret == 0) cb_at = fn;
        if (cb_ret == 0) cb_hide_now();   /* uz zobrazene ramy/linky skryt jednou (HDMI: i linky z vetve 0xFF65A3A0) */
    } else if (!cb_hide && cb_ret == 0) {
        unpatch_memory(cb_at);   /* pruhy se vrati pri dalsim rozvrzeni Canonu (start LV, DISP, zoom) */
        cb_ret = -99;
    }
}
static int cb_ext_now(void) { return (&lvfix_ext && lvfix_ext) || hdmi_code >= 5; }   /* HF3: jen cteni RAM */
/* HF5 (FX495 [M] sonda uif: fialovy obdelnik = 4px linky palety 0x2D v BMP real i idle na BMP x 600..603 / y 450..453 = HDMI 1440 / 960 =
 * linky LiveViewBackground 0x1D–0x20 ve VYCHOZIM rozvrzeni 720x480 od pocatku BMP; objevi se az po nove instanci dialogu (0x3789C 0x008828c4 →
 * 0x008b6dd0 pri prepnuti rezimu, t 193–197 s) — patch masteru (HF3) zabrani jen prepoctu, cb_hide_now probehl jen jednou pri startu).
 * Na externim vystupu proto po kazde zmene handle dialogu (a rozvrzeni) linky skryt znovu: 300 ms a 1,5 s po zmene. LCD beze zmeny (cb_ext 0). */
static uint32_t cb_dlg_seen = 0, cb_dlg_t = 0, cb_rh_step = 0;
/* HV9 (FX497 [M user]: fialovy ramecek po PREPNUTI ROZLISENI zpet — FX496 prepinani netestoval; re-hide jen pri zmene handle nestaci): linky jsou
 * v BMP paleta 0x2D, 4 px [M FX495 uif: real y150 x 600..603, real x100 y 450..453] ⇒ kazdych 500 ms levny sken radku y150 a sloupcu x100/x700
 * (jako sonda uif) na tenky beh 0x2D (1..8 px) ⇒ cb_hide_now. Pojistka proti falesnemu nalezu (ML seda ~GRAY(18) = 0x2D): 3× po sobe bez ucinku
 * ⇒ dal jen 1× za 10 s. Jen RAM cteni BMP (jako uf_tick), Canon GUI volani jen tamtez co dosud (cb_hide_now z rb_tick). */
static int cb_det_n = 0, cb_det_hide = 0, cb_det_miss = 0;   /* nalezy linek / skryti po nalezu / skryti bez ucinku po sobe */
static int cb_thin(const uint8_t *v, int fixed, int horiz)   /* 1 = tenky beh palety 0x2D (1..8 px) napric radkem/sloupcem BMP */
{
    if (!v) return 0;
    const int n0 = horiz ? BMP_W_MINUS : BMP_H_MINUS, n1 = horiz ? BMP_W_PLUS : BMP_H_PLUS;
    int run = 0;
    for (int i = n0; i < n1; i++) {
        const int p = horiz ? v[i + fixed * BMPPITCH] : v[fixed + i * BMPPITCH];
        if (p == 0x2D) run++;
        else { if (run >= 1 && run <= 8) return 1; run = 0; }
    }
    return 0;
}
static void cb_relaid_tick(uint32_t now)   /* rb_tick */
{
    static uint32_t tchk = 0, thide = 0;
    if (!cb_ext || !cb_hide || cb_ret != 0) return;
    const uint32_t d = MEM(CB_DLG);
    if (!d || !MEM(CB_LAID)) return;
    if (d != cb_dlg_seen) { cb_dlg_seen = d; cb_dlg_t = now; cb_rh_step = 0; cb_det_miss = 0; return; }
    if (cb_rh_step == 0 && now - cb_dlg_t >= 300u)  { cb_hide_now(); cb_rh_step = 1; return; }
    else if (cb_rh_step == 1 && now - cb_dlg_t >= 1500u) { cb_hide_now(); cb_rh_step = 2; return; }
    if (!lv || RECORDING || gui_menu_shown() || now - tchk < 500u) return;
    tchk = now;
    const uint8_t *v = bmp_vram_real();
    if (!(cb_thin(v, 150, 1) || cb_thin(v, 100, 0) || cb_thin(v, 700, 0))) { cb_det_miss = 0; return; }
    cb_det_n++;
    if (now - thide < (cb_det_miss >= 3 ? 10000u : 500u)) return;
    if (thide && now - thide < 1500u) cb_det_miss++;   /* nalez hned po predchozim skryti ⇒ skryti nezabralo (nebo neni Canon) */
    thide = now; cb_hide_now(); cb_det_hide++;
}

/* ═══ HF4 (user 05.11. noc, FX494 [M]: svetle fialovy obdelnik na HDMI) — (A) skryti AF ramecku Canonu ODSTRANENO v FX499 (uklid HDMI):
 * AF ramecek NENI zdroj [M FX495 uif: AF skryto, linky palety 0x2D dal] ⇒ skutecny zdroj = linky LiveViewBackground (HF5/HV9 cb_relaid_tick).
 * (B) PASIVNI SONDA (jen s debug kitem): 1×/s sken BMP real i idle (radek BMP y 150 = HDMI 360, sloupce x 100 / 700 = HDMI 440 / 1640) ⇒ behy
 *     nenulovych indexu palety, YUV HDMI bufferu na svetlych carach (radek HDMI 360, sloupec HDMI 440); radek „uif“ 1× za 10 s do UI.TXT. */
/* sonda */
#define UF_RN 8
static int16_t uf_ra[4][UF_RN][2]; static uint8_t uf_rc[4][UF_RN]; static int uf_rn[4], uf_rt[4];   /* 4 skeny: real radek, idle radek, real sloupec x100, real sloupec x700 */
static int uf_yx[4], uf_yv[4][3], uf_yn = 0, uf_cy[4], uf_cv[4][3], uf_cn = 0, uf_n = 0, uf_same = 0;
static uint32_t uf_sig = 0;
static void uf_scan(int k, const uint8_t *v, int fixed, int horiz)
{
    uf_rn[k] = 0; uf_rt[k] = 0;
    if (!v) return;
    const int n0 = horiz ? BMP_W_MINUS : BMP_H_MINUS, n1 = horiz ? BMP_W_PLUS : BMP_H_PLUS;
    int a = 0, c = 0;
    for (int i = n0; i <= n1; i++) {
        const int p = (i < n1) ? (horiz ? v[i + fixed * BMPPITCH] : v[fixed + i * BMPPITCH]) : -1;
        if (i > n0 && p == c) continue;
        if (i > n0 && c > 0) { uf_rt[k]++; if (uf_rn[k] < UF_RN) { uf_ra[k][uf_rn[k]][0] = (int16_t)a; uf_ra[k][uf_rn[k]][1] = (int16_t)(i - 1); uf_rc[k][uf_rn[k]] = (uint8_t)c; uf_rn[k]++; } }
        a = i; c = p;
    }
}
static uint32_t uf_hdmi_buf(void)   /* zobrazovany HDMI buffer (jako lvfix ho1_disp(0x24758+4)); 0 = neplatny */
{
    const uint32_t p = MEM(0x24758u + 4u);
    if (p < 0x1000u || p >= 0x20000000u || (p & 3u)) return 0;
    const uint32_t b = MEM(p + 4u) & ~0x40000000u;
    return (b >= 0x1000u && !(b & 3u) && b + 1920u * 1080u * 2u <= 0x20000000u) ? b : 0;
}
static void uf_yuv(uint32_t b, int x, int y, int *o)   /* UYVY: U Y0 V Y1 */
{
    const volatile uint8_t *q = (const volatile uint8_t *)((b + (uint32_t)(y * 1920 + (x & ~1)) * 2u) | 0x40000000u);
    o[0] = q[1 + 2 * (x & 1)]; o[1] = q[0]; o[2] = q[2];
}
static void uf_peaks(uint32_t b, int fixed, int horiz, int lo, int hi, int *pos, int (*val)[3], int *cnt)   /* tenka svetla cara: Y(k) − max(Y(k±6)) > 30 */
{
    *cnt = 0;
    if (!b) return;
    for (int i = lo + 6; i < hi - 6 && *cnt < 4; i += 2) {
        int c[3], l[3], r[3];
        if (horiz) { uf_yuv(b, i, fixed, c); uf_yuv(b, i - 6, fixed, l); uf_yuv(b, i + 6, fixed, r); }
        else { uf_yuv(b, fixed, i, c); uf_yuv(b, fixed, i - 6, l); uf_yuv(b, fixed, i + 6, r); }
        if (c[0] - (l[0] > r[0] ? l[0] : r[0]) > 30) { pos[*cnt] = i; val[*cnt][0] = c[0]; val[*cnt][1] = c[1]; val[*cnt][2] = c[2]; (*cnt)++; i += 6; }
    }
}
static void uf_tick(uint32_t now)   /* rb_tick: 1×/s vzorek, 1× za 10 s radek (max 40), jen externi vystup, LV, mimo REC a menu */
{
    static uint32_t ts = 0, tl = 0;
    if (!cb_ext || !lv || RECORDING || gui_menu_shown()) return;
    if (!UI_DBGKIT) return;   /* FX499: sonda jen s debug kitem (prod: zadny sken BMP) */
    if (now - ts < 1000u) return;
    ts = now;
    {   static uint32_t ns = 0; UI_HB(1, ++ns); }
    uf_scan(0, bmp_vram_real(), 150, 1); uf_scan(1, bmp_vram_idle(), 150, 1);
    uf_scan(2, bmp_vram_real(), 100, 0); uf_scan(3, bmp_vram_real(), 700, 0);
    const uint32_t b = uf_hdmi_buf();
    uf_peaks(b, 360, 1, 1300, 1600, uf_yx, uf_yv, &uf_yn);
    uf_peaks(b, 440, 0, 860, 1000, uf_cy, uf_cv, &uf_cn);
    uint32_t sig = 0; for (int k = 0; k < 4; k++) for (int j = 0; j < uf_rn[k]; j++) sig = sig * 31u + (uint32_t)uf_ra[k][j][0] * 7u + (uint32_t)uf_ra[k][j][1] + uf_rc[k][j];
    if (sig == uf_sig) uf_same++; else { uf_sig = sig; uf_same = 0; }
    if (uf_n >= 40 || now - tl < 10000u) return;
    {   static uint32_t na = 0; UI_HB(2, ++na); }
    const struct lvfix_api *lf = &lvfix_get_api ? lvfix_get_api(LVFIX_API_VER) : 0;
    if (!lf || !lf->fio_ok() || !UI_DBGKIT) return;   /* pravidlo 2 */
    tl = now; uf_n++; UI_HB(3, uf_n);
    static char t[1100];
    int n = snprintf(t, sizeof(t), "uif %s t %d |", UI_BUILD, (int)now);
    static const char *const kn[4] = { "real y150", "idle y150", "real x100", "real x700" };
    for (int k = 0; k < 4 && n < (int)sizeof(t) - 120; k++) {
        n += snprintf(t + n, sizeof(t) - n, " | %s behu %d:", kn[k], uf_rt[k]);
        for (int j = 0; j < uf_rn[k] && n < (int)sizeof(t) - 40; j++) n += snprintf(t + n, sizeof(t) - n, " %d..%d=%x", uf_ra[k][j][0], uf_ra[k][j][1], uf_rc[k][j]);
    }
    n += snprintf(t + n, sizeof(t) - n, " | HV9 linky nalez %d skryto %d bez ucinku %d | stejne %d s | HDMI buf %x car y360:", cb_det_n, cb_det_hide, cb_det_miss, uf_same, (unsigned)b);
    for (int j = 0; j < uf_yn && n < (int)sizeof(t) - 40; j++) n += snprintf(t + n, sizeof(t) - n, " x%d %d/%d/%d", uf_yx[j], uf_yv[j][0], uf_yv[j][1], uf_yv[j][2]);
    n += snprintf(t + n, sizeof(t) - n, " | car x440:");
    for (int j = 0; j < uf_cn && n < (int)sizeof(t) - 40; j++) n += snprintf(t + n, sizeof(t) - n, " y%d %d/%d/%d", uf_cy[j], uf_cv[j][0], uf_cv[j][1], uf_cv[j][2]);
    if (n > (int)sizeof(t) - 2) n = (int)sizeof(t) - 2;
    t[n++] = '\n'; t[n] = 0;
    FILE *f = FIO_CreateFileOrAppend("ML/LOGS/UI.TXT");
    if (f) { FIO_WriteFile(f, t, n); FIO_CloseFile(f); }
}

/* RC13 (03.11.): test „Hide BUSY (test)“ (BZ1, B1 StroboBusy / B2 LV memory busy) odstranen — na kamere bez ucinku (FX473 cast I, memory
 * project_test_FX473_cast_I_2026_11_02); ROM podklady v research_2026_11_01_noc_tlacitka §4 (v1.1: BUSY pri pulce). */
/* HS1: 1 instrukce na 0xFF633AF0; prepnuti = unpatch + patch; ucinek od dalsiho prekresleni spodni listy */
static void hs_apply(void)
{
    const int m = (hs_mode >= 0 && hs_mode <= 2) ? hs_mode : 0;
    if (hs_ret == 0 && hs_cur == m) return;
    if (hs_ret == 0) { unpatch_memory(HS_ADDR); hs_ret = -99; hs_cur = 0; }
    if (m) { hs_ret = patch_instruction(HS_ADDR, HS_ORIG, hs_new[m], m == 1 ? "ui: Canon bottom bar on change" : "ui: Canon bottom bar never"); if (hs_ret == 0) hs_cur = m; }
}

static MENU_SELECT_FUNC(hs_select)
{
    hs_mode += (delta < 0 ? -1 : 1);
    if (hs_mode < 0) hs_mode = 2;
    if (hs_mode > 2) hs_mode = 0;
    hs_apply();
    ui_log("menu bbar");
}

static MENU_UPDATE_FUNC(hs_update)
{
    if (hs_mode && hs_ret != 0) MENU_SET_WARNING(MENU_WARN_NOT_WORKING, UI_DBGKIT ? "Patch failed (%d), see ML/LOGS/UI.TXT." : "Patch failed (code %d).", hs_ret);   /* UK6: UI.TXT vznika jen s kitem */
    else if ((int)MEM(0x46B54u) != 3 && (int)MEM(0x46B54u) != 5) MENU_SET_WARNING(MENU_WARN_ADVICE, "Works in Canon clean display: press INFO until the info bars are gone.");
}

static void hs_probe(void)   /* rb_tick: HS1 sonda (jen debug kit, LV, mimo REC; cteni RAM, zadny zapis) */
{
    if (!UI_DBGKIT || !lv || RECORDING) return;
    const int v3f = *(volatile uint8_t *)(0x2E6E4u + 0x3Fu), v60 = (int)MEM(0x33268u + 0x60u);
    if (v3f != hs_last3f) { if (hs_last3f >= 0) hs_tr++; hs_last3f = v3f; hs_n3f[v3f & 15]++; }
    if (v60 != hs_last60) { if (hs_last60 >= 0) hs_tr++; if (v60) hs_n60++; hs_last60 = v60; }
    static int tr_seen = 0, tr_logged = 0; static uint32_t t_chg = 0;   /* zapis 1× po utichnuti (3 s), ne pri kazde zmene */
    const uint32_t now = (uint32_t)get_ms_clock();
    if (hs_tr != tr_seen) { tr_seen = hs_tr; t_chg = now; }
    else if (hs_tr != tr_logged && now - t_chg >= 3000u) { tr_logged = hs_tr; ui_log("hs"); }
}

static MENU_SELECT_FUNC(cb_select)
{
    cb_hide = !cb_hide;
    cb_apply();
    ui_log("menu");
}

static MENU_UPDATE_FUNC(cb_update)
{
    if (cb_hide && cb_ret != 0) MENU_SET_WARNING(MENU_WARN_NOT_WORKING, UI_DBGKIT ? "Patch failed (%d), see ML/LOGS/UI.TXT." : "Patch failed (code %d).", cb_ret);
    else if (!cb_hide) MENU_SET_HELP("Canon bars come back at the next LV layout change (LV start, DISP, zoom).");
}

static MENU_UPDATE_FUNC(rb_update)
{
    if (rb_mode && rb_lcdmode != 1) MENU_SET_WARNING(MENU_WARN_NOT_WORKING, "Set Canon LCD brightness to Manual (Auto cannot be restored).");
}

static struct menu_entry rb_menu[] = {
    {
        .name    = "REC brightness",
        .priv    = &rb_mode,
        .update  = rb_update,
        .max     = 3,
        .choices = CHOICES("OFF", "+1", "+2", "Max"),
        .help    = "Brighter LCD backlight while recording; your level comes back 1 s after REC stops.",
        .help2   = "Same setting as Canon LCD brightness (Manual only).",
    },
};

#define KEY_CHOICES CHOICES("Canon", "False color", "Global Draw", "Zebras", "Focus peaking", "Cropmarks", "Spotmeter", "Waveform", "Vectorscope", "Level", "Ghost image", "Dual ISO")
#define KEY_HELP     "Canon: as usual. Other: the button turns that LiveView item on/off (Global Draw comes on with it)."
static struct menu_entry qb_menu[] = {
    {
        .name     = "Button shortcuts",
        .select   = menu_open_submenu,
        .help     = "Extra functions for camera buttons in LiveView.",
        .children = (struct menu_entry[]) {
            { .name = "Q in LiveView",        .priv = &qb_mode,  .max = A_N - 1, .choices = KEY_CHOICES, .help = KEY_HELP,
              .help2 = "Canon = Quick Control screen. Not in menus and not during REC." },
            { .name = "RATE in LiveView",     .priv = &qm_btn,   .max = 1, .choices = CHOICES("Quick menu", "Canon"), .icon_type = IT_DICE,   /* QM1: dice = 0 neni „OFF“ */
              .help = "Quick menu: RATE opens Mode, Resolution, Aspect, Aperture, Shutter, ISO, WB, Dual ISO, Bit depth, overlays (movie LV).",
              .help2 = "Joystick up/down: item. Left/right: value. SET: apply Mode/Resolution/Aspect. RATE, MENU, Q, INFO, PLAY: close." },
            { .name = "Creative photo in LV", .priv = &crb_mode, .max = A_N - 1, .choices = KEY_CHOICES, .help = KEY_HELP,
              .help2 = "Canon = Picture Style screen. Dual ISO preview follows Crop mood > Dual ISO." },
            { .name = "M-Fn / LIGHT x2",      .priv = &dbb_mode, .max = A_N - 1, .choices = KEY_CHOICES, .help = KEY_HELP,
              .help2 = "Press M-Fn, LIGHT or the AF-point button twice quickly. In LiveView Canon sends them as one anonymous key." },
            MENU_EOL
        },
    },
};

static struct menu_entry ui_menu[] = {
    {
        .name    = "Canon 16:9 bars",
        .priv    = &cb_hide,
        .select  = cb_select,
        .update  = cb_update,
        .max     = 1,
        .choices = CHOICES("Show", "Hide"),
        .help    = "Hide Canon black 16:9 frames and grey lines in LiveView (GD ON and OFF).",
    },
    {
        .name    = "Canon bottom bar",
        .priv    = &hs_mode,
        .select  = hs_select,
        .update  = hs_update,
        .max     = 2,
        .choices = CHOICES("Canon", "On change", "Never"),
        .help    = "Canon clean display (INFO): On change = bar only after a wheel/setting change, not on half-press, * or AF-ON.",
        .help2   = "Never = no bottom bar at all. Focus box, Q and INFO stay as usual.",
    },
};

/* FX177 (zoom_ux PLAN §2): ui se nacita posledni ⇒ v initu zmerit volne sloty tabulky patchu (MAX_PATCHES 32) sondou patch_memory na vlastni RAM promenne
 * (bez cache lock), hned vratit (unpatch_memory) ⇒ log „sloty volne N“. Rozhodnuti pro dalsi trvale patche: N ≥ 5 (4 prechodne Crop mood „Applying“ + 1). */
static uint32_t ui_probe[32];
static void ui_slots(void)
{
    int n = 0;
    for (; n < 32; n++) if (patch_memory((uintptr_t)&ui_probe[n], 0, 1, "ui: slot probe") != 0) break;
    for (int i = 0; i < n; i++) unpatch_memory((uintptr_t)&ui_probe[i]);
    ui_free = n;
}
static unsigned int ui_init(void)
{
    if (!is_camera("5D3", "1.2.3")) { printf("ui: only for 5D3 1.2.3 => disabled\n"); return 1; }   /* U0: ROM patche (0xFF65AC38, 0xFF633AF0) jen pro 5D3 1.2.3 */
    cb_ext = cb_ext_now();   /* HF3: HDMI uz pri nacteni ⇒ rovnou patch master */
    cb_apply();
    hs_apply();   /* HS1 */
    if (UI_DBGKIT) ui_slots();   /* FX177; UK6: sonda tabulky patchu jen pro log kitu (bez kitu zadny patch/unpatch navic) */
    ui_log("init");
    menu_add("Overlay", ui_menu, COUNT(ui_menu));
    menu_add("Display", rb_menu, COUNT(rb_menu));   /* RB1; MNU1: z Movie do Display (jas LCD) */
    menu_add("Prefs", qb_menu, COUNT(qb_menu));     /* KEY2 */
    return 0;
}

MODULE_INFO_START()
    MODULE_INIT(ui_init)
MODULE_INFO_END()

MODULE_CBRS_START()
    MODULE_CBR(CBR_KEYPRESS_RAW, key_raw, 0)  /* KEY4: Q / M-Fn / LIGHT / Creative = volitelna akce */
    MODULE_CBR(CBR_SHOOT_TASK, rb_tick, 0)   /* RB1 + KEY4 */
MODULE_CBRS_END()

MODULE_PROPHANDLERS_START()
    MODULE_PROPHANDLER(PROP_LCD_BRIGHTNESS_MODE)   /* RB1 */
MODULE_PROPHANDLERS_END()

MODULE_CONFIGS_START()
    MODULE_CONFIG(cb_hide)
    MODULE_CONFIG(hs_mode)
    MODULE_CONFIG(rb_mode)
    MODULE_CONFIG(rb_user)
    MODULE_CONFIG(qb_mode)
    MODULE_CONFIG(qm_btn)
    MODULE_CONFIG(crb_mode)
    MODULE_CONFIG(dbb_mode)
MODULE_CONFIGS_END()
