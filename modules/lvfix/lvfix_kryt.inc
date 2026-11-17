/* KRYT2 (09.11.2026) — JEDEN DYNAMICKY KRYT PRECHODU DO LV (lvfix.c, za rr_busy; tik z rl_task).
 * User 09.11. 18:45: „overlay ma hlidat, jestli je obraz nakonfigurovany a slozeny dobre, a kdyz bude, odhali se a zastavi — vsude, kde se vracime do LV“;
 * 19:15 (memory project_KRYT2_rozhodnuti_usera_2026_11_09): kryt i po REC — po tu dobu nic nejde kliknout (PLAY …) a ceka se; Loading ukazovat HNED
 * (blik ~1 s pri falesne epizode OK); kryt i nad stavem Waiting prehravace (lvplay). Navrh: research_2026_11_09_kryt_audit/KRYT2_DYNAMICKY.md.
 *
 * Princip: odkryje PREDIKAT LV_SLOZENO (ne vlastnik) = BASE ∧ STAB ∧ REZIM(cil) ∧ ZIVE:
 *   BASE  lv, ne pauza, displej zapnuty, ne ML menu, ne lv_bounce (lb_ph), ne REC
 *   STAB  6804 a lv_dispsize beze zmeny 2 tiky po sobe (jinak pripravenost i citac zivosti od nuly)
 *   REZIM cil = co ma Crop mood bezet (ne okamzity stav ⇒ mezistav x1 pri vstupu do 1x1 neodkryje):
 *         C13 1x3 FIRE: lvfix_fire_run_ok(6) (6 plnych snimku developu v rade, 333 ms od epochy [M FX569]); C13N 1x3 bez FIRE: readout 1x3;
 *         C11A 1x1 a1: a1 ON ∧ ≥ 3 snimky (= a1c), FAULT ⇒ jen LV; C11N 1x1 Centre: x5; C33 3x3: x1 ∧ readout ne 1x3; LIVE (foto apod.): jen BASE
 *         OG (FX668) 5.8K s nahledem z RAM (og2_kryt: pozadavek Crop mood na LCD ∧ RAW video ON ∧ ne FAULT): jako C33 ∧ 1. hotovy snimek OG2 (FAULT ⇒ jen LV).
 *         User FX667: po odkryti ~1 s nativni ruzovy sum Canonu [M BOOTFIX ep 1/4/5: C33 pripraven 1,3–1,4 s / ziv 2,2–3,2 s, start OG2 az +3,30–3,36 s po zacatku krytu
 *         (settle 1,5 s)]. FX670 strop OG 9 s: start 1x3 → 5.8K ceka na OG1 mlv_lite [M FX668: OG1 +3,0 s, OG2 start +5,8 s, 1. snimek ~+6,0 s + ZIVE 0,4–0,6 s
 *         ≈ 6,6 s]; zmena fps / po REC 1. snimek 3,4–4,1 s [M FX668 ep 2–7].
 *   ZIVE  ≥ 3 zmeny (adresa | otisk 64 necache vzorku) zobrazeneho bufferu od chvile, kdy plati BASE ∧ STAB ∧ REZIM (= PC2 lvplay / LVG2)
 * KR1 (tento krok) = sluzba + AUTOMATICKE vstupy: REC (konec klipu: drzi, dokud zamek „Saving“ rr_busy = !REC_READY (RR1 FX591), pak LV_SLOZENO), LV (hrana lv 0→1 = navrat
 * z Canon MENU / PLAY), RESUME (konec pauzy LV mimo REC: powersave, CM40 odchod z ML menu se zmenou). Prehravac (lvplay PC1), Applying
 * (crop_rec cm_ov) a boot screen kryji v KR1 dal samy (migrace K2–K4): sluzba pri jejich krytu NEZACNE a pri jejich startu hned USTOUPI —
 * lvplay vola kryt_yield() pred svou izolaci palety (jinak by si ulozil nase cerne hodnoty jako originaly Canonu).
 *
 * Mechanika = PC1 lvplay (FX565–FX570 [M]): izolace palety (registry + tabulka Canonu LCD_Palette[3c+2], kterou Canon i jadro bmp_on nahravaji
 * pri zapnuti displeje) ⇒ kazdy index krome naseho textu KY_W/KY_G (0x1C/0x1D, Canon nepouziva) je kryci cerna — nic, co do BMP nakresli
 * ML / Canon / kdokoli, neni videt a zive LV neprosvita. Canon zmeni tabulku za krytu ⇒ prevzit jako original, znovu izolovat. Text primo do
 * zobrazene BMP (real); cela cerna jen na zacatku, po flipu (zmena real) nebo poskozeni (8 kontrolnich bodu). HDMI (izolace nekryje, jadro HF3):
 * cela BMP cerna (bs_fill) + kontrolni body. Po dobu krytu Canon gate zavreny a Global Draw VYP (jako boot screen GDI1), na konci zpet + redraw.
 * Konec: nejdriv BMP (nas text pryc), pak paleta Canonu, gate, GD, redraw.
 *
 * Bezpecnost: tik jen z rl_task ZA guardem vypinace (rl_task po fx_pwr_ev jen spi) a sam konci na ml_shutdown_requested ⇒ po vypinaci NIC
 * (pravidla 1, 2); zadna nova uloha, zadny patch (sloty 32/32), v hacich GUI nic — klavesy jen „return 0“ (lvfix_keypress). Vypinac neni
 * klavesa (gui-common.c ho pusti Canonu pred moduly). Log 1 radek za epizodu pres fio_ok (ne za REC, ne po vypinaci).
 * Uklid pred STABLE_14 (FX587): paka kryt_auto (.data, 1 od FX571, T2 All 97/97 FX576) ⇒ konstanta, vetev 0 (chovani FX570) pryc. */
#define KY_W 0x1C   /* bily text krytu (index Canonem nepouzity, 03604d61) */
#define KY_G 0x1D   /* sedy podtitul */
enum { KE_REC = 0, KE_LV, KE_RESUME, KE_MENU, KE_N };
static const char *const ky_ken[KE_N] = { "REC", "LV", "RESUME", "MENU" };   /* FX682 MENU: zavreni ML menu v 5.8K / 5.7K 1.53, nahled z RAM jeste nebezi (OG2 pod menu stoji) */
enum { KT_LIVE = 0, KT_C13, KT_C13N, KT_C11A, KT_C11N, KT_C33, KT_OG };
static const char *const ky_ktn[7] = { "LIVE", "C13", "C13N", "C11A", "C11N", "C33", "OG" };
extern int lvplay_busy(void) __attribute__((weak));   /* lvplay: sezeni / Loading / prepinani rezimu prehravacem */
static struct semaphore *ky_sem = 0;   /* paleta: tik (rl_task) vs kryt_yield (uloha lvplay) */
static volatile int ky_st = 0, ky_iso = 0, ky_ke = 0, ky_hd = 0, ky_gd = 0, ky_fb = 0, ky_drawn = 0, ky_tgt = 0;
static volatile uint32_t ky_t0 = 0, ky_tp = 0, ky_tok = 0, ky_real = 0, ky_ls = 0, ky_recseen = 0;
static volatile uint32_t ky_rdy_t = 0, ky_ziv_t = 0, ky_ziv = 0, ky_la = 0, ky_lh = 0, ky_r6 = 0, ky_ds = 0, ky_stab = 0;
static volatile uint32_t ky_rd = 0, ky_tab = 0, ky_dsp = 0, ky_re = 0, ky_bmpon = 0, ky_keys = 0, ky_ep = 0, ky_yield = 0, ky_cfg = 0;
static volatile uint32_t ky_n[KE_N], ky_cap[KE_N], ky_tmax[KE_N];
static volatile uint32_t ky_og_t = 0, ky_ogn = 0, ky_ogcap = 0;   /* FX668 cil OG: cas 1. snimku OG2 v epizode (od ky_t0), epizod s cilem OG, z toho konec stropem (kumulativne) */
static uint32_t ky_orig[256];   /* paleta Canonu pred izolaci (1 kB .bss) */
int kryt_active(void) { return ky_st; }   /* export: kreslici ML / lvplay / lvtest (K3); v KR1 jen informace */
/* KL1 (10.11.2026, user: „pri kazdem nasem overlayi zamek, aby se nedalo ovladat a tim padem mene zabugovat“): klavesy spolknout za KAZDEHO krytu
 * lvfix — KRYT2 (ky_st, beze zmeny), uvodni obrazovka (bs_active, strop 15 s) a cerny kryt 1x1 a1 (lvfix_a1cover, strop 5 s). Applying (crop_rec
 * CM31) a Loading / Opening player (lvplay) zamykaji samy. Mimo zamek: uvolneni tlacitek (Canon jinak „drzi“ pulstisk), za REC nic (R0: zastaveni
 * klipu nikdy neblokovat), ML menu (kryty pred nim ustupuji). Vypinac neni klavesa (gui-common.c ho pusti pred moduly). Kryty maji vlastni stropy
 * ⇒ zamek nikdy natrvalo. Export pro lvplay: tapi idle (T2 ceka na odkryti — REC testu je klavesa, jinak by ji zamek spolkl). */
static volatile uint32_t kl_eat[3];   /* spolknuto: KRYT2 / uvodni obrazovka / a1c */
int kryt_keylock(void) { return ky_st ? 1 : (RECORDING || gui_menu_shown()) ? 0 : bs_active ? 2 : lvfix_a1cover ? 3 : 0; }   /* 0 = volno, jinak ktery kryt */
static int kl_unpress(unsigned int k)
{
    return k == MODULE_KEY_UNPRESS_HALFSHUTTER || k == MODULE_KEY_UNPRESS_FULLSHUTTER || k == MODULE_KEY_UNPRESS_SET || k == MODULE_KEY_UNPRESS_UDLR
        || k == MODULE_KEY_UNPRESS_FLASH_MOVIE || k == MODULE_KEY_UNPRESS_DP;
}

static uint32_t ky_val(int c) { return c == KY_W ? 0x03EB0000u : c == KY_G ? 0x03930000u : 0x03000000u; }   /* 0xAAYYUUVV: bila Y 235, seda Y 147, kryci cerna (jako PC1) */
static int ky_tab_ok(void) { return ((uint32_t)LCD_Palette[0] & 0xF0000000u) == 0xC0000000u; }   /* tabulka Canonu (registr, -, hodnota) naplnena */
static void ky_pal(int iso)   /* volat jen pod ky_sem; iso 1 = izolovat (prvni: ulozit originaly), 0 = originaly Canonu zpet */
{
    if (!ky_tab_ok()) return;
    for (int c = 0; c < 0x100; c++) {
        if (iso && !ky_iso) ky_orig[c] = (uint32_t)LCD_Palette[3 * c + 2];
        const uint32_t v = iso ? ky_val(c) : ky_orig[c];
        LCD_Palette[3 * c + 2] = (int)v;   /* i tabulka Canonu: znovunacteni po zapnuti displeje / jadro bmp_on nahraje totez */
        EngDrvOut(LCD_Palette[3 * c], v); EngDrvOut(LCD_Palette[3 * c + 0x300], v);
    }
    ky_iso = iso;
}
static void ky_keep(void)   /* izolaci drzet (z tiku): menu / HDMI ⇒ paleta Canonu; Canon zmenil tabulku / displej / pauza / prepsany stin ⇒ znovu */
{
    static int ld = -1, lp = -1;
    if (!ky_sem || take_semaphore(ky_sem, 100) != 0) return;
    if (!ky_st) { give_semaphore(ky_sem); return; }   /* epizodu prave ukoncil ustup (jina uloha) ⇒ uz nikdy neizolovat */
    if (ky_hd || gui_menu_shown() || !ky_tab_ok()) { if (ky_iso) ky_pal(0); give_semaphore(ky_sem); return; }
    if (!ky_iso) { ky_pal(1); ld = display_is_on() ? 1 : 0; lp = LV_PAUSED ? 1 : 0; give_semaphore(ky_sem); return; }
    int chg = 0;
    for (int c = 0; c < 0x100; c++) { const uint32_t t = (uint32_t)LCD_Palette[3 * c + 2]; if (t != ky_val(c)) { ky_orig[c] = t; chg = 1; } }
    if (chg) { ky_pal(1); ky_tab++; }
    else {
        const int d = display_is_on() ? 1 : 0, pz = LV_PAUSED ? 1 : 0;
        if ((ld >= 0 && d != ld) || (lp >= 0 && pz != lp)) { ky_pal(1); ky_dsp++; }
        else {
            const uint32_t v = (uint32_t)shamem_read(LCD_Palette[0]), vw = (uint32_t)shamem_read(LCD_Palette[3 * KY_W]);
            if ((v && v != ky_val(0)) || (vw && vw != ky_val(KY_W))) { ky_pal(1); ky_re++; }
        }
        ld = d; lp = pz;
    }
    give_semaphore(ky_sem);
}
static int ky_fg(int g) { return ky_iso ? (g ? KY_G : KY_W) : (g ? COLOR_GRAY(60) : COLOR_WHITE); }
static int ky_bad(void)   /* flip (na displeji druhy buffer bez textu) nebo poskozeni kontrolnich bodu ⇒ cele znovu */
{
    if ((uint32_t)bmp_vram_real() != ky_real) return 1;
    static const short px[8][2] = { { 4, 4 }, { 715, 4 }, { 4, 475 }, { 715, 475 }, { 360, 40 }, { 360, 440 }, { 100, 240 }, { 620, 240 } };
    for (int k = 0; k < 8; k++) if (bmp_getpixel(px[k][0], px[k][1]) != COLOR_BLACK) return 1;
    return 0;
}
static void ky_draw(int full, uint32_t now)   /* full 1 = cela cerna + podtitul, 0 = jen tecky; primo do zobrazene BMP */
{
    static const char *const tx[KE_N] = { "Saving clip", "Loading live view", "Loading live view", "Loading live view" };   /* LD3 (user 10.11.): vstup do LV obecne; LD4: „Saving clip“ */
    const int f2 = FONT(FONT_MED, ky_fg(1), COLOR_BLACK); const char *t = tx[ky_ke < KE_N ? ky_ke : 0];
    if (full) {   /* LD2 (user 10.11.): uprostred mensi sedy text, co se deje; ikona nacitani dole uprostred */
        BMP_LOCK( bmp_draw_to_idle(0); bs_fill(COLOR_BLACK); )
        ky_real = (uint32_t)bmp_vram_real(); ky_rd++;
    }
    BMP_LOCK( ld_text(f2, 360, LD_TXT_Y, t, now, full); )   /* LD4: text + animovane tecky (bez full jen pri zmene faze) */
    BMP_LOCK( ld_spin(LD_SPIN_X, LD_SPIN_Y, ky_fg(1), ky_iso ? KY_G : COLOR_GRAY(40), now); )   /* sede (izolovana paleta ma jen KY_W/KY_G) */
    ky_ls = now;
}
static int ky_target(void)   /* cil = aplikovany rezim Crop mood (lvfix_tgt13 / x5_act), ne okamzity stav LV */
{
    if (!is_movie_mode()) return KT_LIVE;
    if (lvfix_tgt13()) return lvfix_on ? KT_C13 : KT_C13N;
    const uint32_t w = x5_act();
    if (w) return x5_full(w) ? KT_C11A : KT_C11N;
    if (&crop_preset_index && (crop_preset_index == 3 || crop_preset_index == 5)) return KT_C11N;   /* 1x1 s nahledem Centre: sada x5 neni (x5_act 0) — FX571 [M]
                                     * „cil C33 … ds 5 … konec CAP“ 4,3 s (P25: rezim 1x1 crop_preset 3 x5 0) */
    if (og2_kryt()) return KT_OG;   /* FX668: 5.8K s nahledem z RAM ⇒ odkryt az s obrazem OG2 */
    return KT_C33;
}
static int ky_mode_ok(int t, uint32_t r6)
{
    switch (t) {
        case KT_C13:  return lv_dispsize == 1 && IS13V(r6) && lvfix_fire_run_ok(6);
        case KT_C13N: return lv_dispsize == 1 && IS13V(r6);
        case KT_C11A: return lv_dispsize == 5 && ((a1a_st == A1A_ON && e3_done >= 3u) || a1a_st == A1A_FAULT);   /* FAULT: a1 nenabehne ⇒ neblokovat do stropu */
        case KT_C11N: return lv_dispsize == 5;
        case KT_C33:  return lv_dispsize == 1 && !IS13V(r6);
        case KT_OG:   return lv_dispsize == 1 && !IS13V(r6) && og2_kryt() == 2;   /* FX668: 1. snimek OG2 hotov (FAULT ⇒ neblokovat do stropu) */
        default:      return 1;
    }
}
int kryt_a1_tgt(void) { return ky_target() == KT_C11A; }   /* export (lvplay weak): cil 1x1 s a1 (Full / Half …) — v 1x1 Centre a1 nebezi (FX571 [M] PC2 POJISTKA) */
int kryt_og(void) { return is_movie_mode() ? og2_kryt() : 0; }   /* export (lvplay weak) FX682: 0 = nahled z RAM nebude, 1 = bude a 1. snimek jeste ne, 2 = hotov / FAULT
                                                                     * (navrat z prehravace do 5.8K: driv odkryti ~3,5 s pred OG2 [M FX681 PLWAIT 709 324 / OG2 start ~712 900]) */
static uint32_t ky_disp(void) { const uint32_t p = MEM(0x24758u + (ho_ext ? 4u : 0u)); return (p >= 0x1000u && p < 0x20000000u && !(p & 3u)) ? MEM(p + 4u) : 0u; }   /* zobrazovany buffer (LVG2) */
static int ky_ready(uint32_t now)   /* LV_SLOZENO; zaroven vede casy pripravenosti a zivosti (jen cteni RAM / shamem) */
{
    const uint32_t r6 = (uint32_t)shamem_read(0xC0F06804u), ds = (uint32_t)lv_dispsize;
    const int base = lv && !LV_PAUSED && display_is_on() && !gui_menu_shown() && !lb_ph && !RECORDING;
    if (!base || r6 != ky_r6 || ds != ky_ds) { ky_stab = 0; ky_rdy_t = 0; ky_ziv = 0; ky_la = 0; }
    else if (ky_stab < 1000u) ky_stab++;
    ky_r6 = r6; ky_ds = ds;
    ky_tgt = ky_target();
    if (!base || ky_stab < 2u || !ky_mode_ok(ky_tgt, r6)) { ky_rdy_t = 0; ky_ziv = 0; ky_la = 0; return 0; }
    if (ky_tgt == KT_OG && !ky_og_t) ky_og_t = now | 1u;   /* FX668: 1. snimek OG2 v teto epizode */
    if (!ky_rdy_t) ky_rdy_t = now | 1u;
    const uint32_t a = ky_disp(); if (!a) return 0;
    const volatile uint32_t *q = (const volatile uint32_t *)((a & 0x1FFFFFFFu) | 0x40000000u);
    uint32_t h = 2166136261u; for (uint32_t i = 0; i < 64u; i++) h = (h ^ q[i * 977u]) * 16777619u;
    if (ky_la && (a != ky_la || h != ky_lh) && ky_ziv < 1000u) { ky_ziv++; if (ky_ziv == 3u) ky_ziv_t = now | 1u; }
    ky_la = a; ky_lh = h;
    return ky_ziv >= 3u;
}
static int ky_foreign(void)   /* jiny kryt / vlastnik obrazovky (KR1: kryji samy) */
{
    return bs_active || ps.on || ps.ui_lock || (&lvplay_busy && lvplay_busy()) || MEM((uint32_t)&clrscr) == 0xE12FFF1Eu || FATAL_UP;   /* clrscr = bx lr: Applying crop_rec / Loading lvplay;
                                     * lv_bounce (PL42 fb_by_bounce, lb_ph) NE — nekresli, jen zavira gate; obnova po REC (PL68) bezi pod krytem */
}
static char ky_lb[400]; static volatile int ky_ln = 0; static volatile uint32_t ky_llost = 0;   /* radek posledni epizody ceka na zapis z tiku (ustup bezi v uloze lvplay) */
static void ky_flush(void)
{
    if (!ky_ln || !fio_ok() || fx_pwr_ev || ml_shutdown_requested) return;
    FILE *f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT"); if (f) { FIO_WriteFile(f, ky_lb, (size_t)ky_ln); FIO_CloseFile(f); }
    ky_ln = 0;
}
static void ky_log(const char *why, uint32_t now)   /* jen naformatovat (bez FIO); zapise ky_flush z tiku */
{
    if (ky_ln) ky_llost++;
    char *b = ky_lb;
    const int n = snprintf(b, sizeof(ky_lb), "t=%d KRYT2 ep %d %s: kryt %d ms (vlastnik hotov +%d ms) | cil %s pripraven %d ms, ziv %d ms | konec %s | 6804 %x ds %d | prekr %d paleta %d tab %d displej %d bmp_on %d | klaves %d (KL1 uvod %d a1c %d) | hdmi %d gd %d | OG2 1. snimek %d ms (epizod OG %d, strop %d)\n",
                           (int)now, (int)ky_ep, ky_ken[ky_ke], (int)(now - ky_t0), ky_tok ? (int)(ky_tok - ky_t0) : -1, ky_ktn[ky_tgt], ky_rdy_t ? (int)(ky_rdy_t - ky_t0) : -1,
                           ky_ziv_t ? (int)(ky_ziv_t - ky_t0) : -1, why, (unsigned)ky_r6, (int)ky_ds, (int)ky_rd, (int)ky_re, (int)ky_tab, (int)ky_dsp, (int)ky_bmpon, (int)ky_keys, (int)kl_eat[1], (int)kl_eat[2], ky_hd, ky_gd,
                           ky_og_t ? (int)(ky_og_t - ky_t0) : -1, (int)ky_ogn, (int)ky_ogcap);   /* 24 konverzi = 24 argumentu */
    ky_ln = n > (int)sizeof(ky_lb) - 1 ? (int)sizeof(ky_lb) - 1 : n;
}
static void ky_begin(int ke, uint32_t now)
{
    ky_ke = ke; ky_t0 = ky_tp = now | 1u; ky_tok = 0; ky_ep++; ky_n[ke]++;
    ky_rdy_t = ky_ziv_t = ky_ziv = ky_la = ky_lh = ky_stab = ky_r6 = ky_ds = 0; ky_og_t = 0;
    ky_rd = ky_tab = ky_dsp = ky_re = ky_bmpon = ky_keys = 0; ky_drawn = 0; ky_tgt = ky_target();
    ky_hd = bs_hd(); ky_gd = 0;
    if (&kib_global_draw_lv) ky_gd = kib_global_draw_lv(0) & 1;   /* GD VYP (jako boot screen GDI1): overlaye ML nekresli pres kryt (na HDMI by byly videt) */
    canon_gui_disable_front_buffer(0); ky_fb = 1;   /* Canon nesklada GUI do BMP (jako PC1 / cm_ov) */
    ky_st = 1;
    ky_keep();   /* izolace PRED prvnim kreslenim ⇒ cela obrazovka okamzite kryci cerna */
    if (display_is_on() && !gui_menu_shown()) { ky_draw(1, now); ky_drawn = 1; }
}
static void ky_end(const char *why, uint32_t now, int cap)   /* why „USTUP“ = predani jinemu vlastnikovi: BMP, gate ani redraw nesahat (kresli on) */
{
    if (!ky_st || !ky_sem) return;
    const int yield = why[0] == 'U';
    if (!yield && !gui_menu_shown()) { BMP_LOCK( bmp_draw_to_idle(0); bs_fill(lvfix_a1cover ? COLOR_BLACK : COLOR_EMPTY); ) }   /* nejdriv nas text pryc (a1c v 1x1 drzi cernou dal) */
    if (take_semaphore(ky_sem, 200) != 0) return;   /* (nenastane: drzitel jen ky_keep / ky_end, kratce) */
    if (!ky_st) { give_semaphore(ky_sem); return; }  /* konec uz provedl druhy (tik vs ustup) */
    ky_st = 0;                                        /* stav i paleta atomicky vuci ky_keep */
    if (ky_iso) ky_pal(0);
    give_semaphore(ky_sem);
    if (ky_fb) { if (!yield && !fb_by_bounce && !bs_active) canon_gui_enable_front_buffer(0); ky_fb = 0; }   /* ustup: gate drzi novy vlastnik (lvplay / cm_ov ho zaviraji sami) */
    if (ky_gd && &kib_global_draw_lv) kib_global_draw_lv(1);
    const uint32_t d = now - ky_t0;
    if (d > ky_tmax[ky_ke]) ky_tmax[ky_ke] = d;
    if (cap) ky_cap[ky_ke]++;
    if (ky_tgt == KT_OG) { ky_ogn++; if (cap) ky_ogcap++; }   /* FX668 */
    if (ky_ke == KE_REC) { volatile uint32_t *r = lvfix_rrs;   /* RR1: kryt po REC pro lvtest (jen RAM) */
        r[RRS_KT0] = ky_t0; r[RRS_KMS] = d ? d : 1u; r[RRS_KZIV] = ky_ziv_t ? ky_ziv_t - ky_t0 : 0u; r[RRS_KTOK] = ky_tok ? ky_tok - ky_t0 : 0u;
        r[RRS_KEND] = (uint32_t)(uint8_t)why[0]; r[RRS_KKEYS] = ky_keys; }
    ky_log(why, now); ky_gd = 0;
    if (!yield && !gui_menu_shown() && !lvfix_a1cover) redraw();   /* overlaye ML + GUI Canonu znovu (gate otevren); a1c drzi cernou ⇒ ne (clrscr by ji smazal) */
}
/* export (lvplay weak): jiny vlastnik obrazovky zacina — paletu Canonu vratit HNED (synchronne, pod ky_sem), epizodu ukoncit bez kresleni */
void kryt_yield(void)
{
    if (!ky_st || fx_pwr_ev || ml_shutdown_requested) return;
    ky_yield++;
    ky_end("USTUP", (uint32_t)get_ms_clock(), 0);   /* paleta Canonu pod ky_sem ⇒ volajici si hned potom ulozi SPRAVNE originaly */
}
static void kryt_tick(uint32_t now)   /* rl_task, za guardem fx_pwr_ev (10×/s) */
{
    if (fx_pwr_ev || ml_shutdown_requested) return;   /* pravidlo 1: po vypinaci NIC (ani paleta, ani kresleni, ani log) */
    ky_flush();
    if (!ky_cfg && fio_ok()) { ky_cfg = 1;
        char b[280]; const int n = snprintf(b, sizeof(b), "t=%d KRYT2 konfig (KR1): vstupy REC LV RESUME MENU(OG) | tlacitka za krytu spolknuta (KL1: i uvodni obrazovka + a1c; lvplay Loading + priprava sezeni) | sem %x | strop 4 s (C11A 5 s, OG 9 s, REC Saving + 4 s)\n",   /* FX668: 160 B usekalo konec radku [M FX667: dalsi zaznam na temze radku] */
                                            (int)now, (unsigned)(uint32_t)ky_sem);
        FILE *f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT"); if (f) { FIO_WriteFile(f, b, (size_t)n); FIO_CloseFile(f); } }
    static int lv_prev = -1, pz_prev = -1;
    const int lvn = lv ? 1 : 0, pzn = LV_PAUSED ? 1 : 0;
    const int e_lv = lv_prev == 0 && lvn, e_pz = pz_prev == 1 && !pzn;
    lv_prev = lvn; pz_prev = pzn;
    static int mn_prev = 0; const int mnn = gui_menu_shown() ? 1 : 0, e_mn = mn_prev && !mnn; mn_prev = mnn;   /* FX682: hrana zavreni ML menu */
    const int e_rec = rr_recend && rr_recend != ky_recseen; if (e_rec) ky_recseen = rr_recend;
    if (!ky_st) {
        if (!is_movie_mode() || RECORDING || gui_menu_shown() || ky_foreign()) return;
        if (e_rec) ky_begin(KE_REC, now);
        else if (e_lv) ky_begin(KE_LV, now);
        else if (e_pz) ky_begin(KE_RESUME, now);
        else if (e_mn && lvn && !pzn && og2_kryt() == 1) ky_begin(KE_MENU, now);   /* FX682 (user FX681 krok 7–8: po menu v 5.8K ~2 s ruzovy sum Canonu, nez OG2 znovu nabehne
                                     * [M BOOTFIX: menu 0 ~472,5 s, OG2 start 474,1 s]): pod menu OG2 stoji ⇒ kryt do 1. snimku z RAM (cil OG, strop 9 s); FAULT / bez nahledu ⇒ nic */
        return;
    }
    /* epizoda bezi */
    if (RECORDING) { ky_end("REC", now, 0); return; }   /* novy klip (nahled za REC nekryt; BMP za REC = riziko ASSERT PL61) */
    if (ky_foreign()) { kryt_yield(); return; }          /* jiny kryt prevzal obrazovku */
    if (gui_menu_shown()) { ky_end("MENU", now, 0); return; }   /* ML menu se musi videt */
    if (bs_hd() != ky_hd) { ky_end("VYSTUP", now, 0); return; }   /* HDMI pripojeno / odpojeno */
    if (e_lv || e_pz || lb_ph) ky_tp = now | 1u;      /* novy rekonfiguracni podnet ⇒ strop od nej */
    ky_keep();
    if (display_is_on()) {
        if (!bmp_is_on()) { bmp_on(); ky_bmpon++; ky_keep(); }   /* jadro bmp_on vraci paletu Canonu ⇒ hned znovu izolovat (ky_keep pozna stin) */
        if (!ky_drawn || ky_bad()) { ky_draw(1, now); ky_drawn = 1; }
        else if (now - ky_ls >= 175u) ky_draw(0, now);
    }
    const int rdy = ky_ready(now);
    const int own = ky_ke == KE_REC ? !rr_busy(now) : 1;   /* REC: kamera neni pripravena, dokud bezi zamek „Saving“ (PL83) */
    if (own && !ky_tok) { ky_tok = now | 1u; if ((int32_t)(ky_tok - ky_tp) > 0) ky_tp = ky_tok; }
    if (own && rdy) { ky_end("LV", now, 0); return; }
    const int32_t cap = ky_tgt == KT_C11A ? 5000 : ky_tgt == KT_OG ? 9000 : 4000;   /* FX670: OG 9 s (viz KT_OG nahore) */
    if (own && (int32_t)(now - ky_tp) > cap) { ky_end("CAP", now, 1); return; }
    if ((int32_t)(now - ky_t0) > (ky_ke == KE_REC ? 40000 : 20000)) ky_end("CAP20", now, 1);   /* sirotek: nikdy natrvalo (RR1: REC az RR_CAP_FIN_MS 35 s + 4 s LV) */
}
