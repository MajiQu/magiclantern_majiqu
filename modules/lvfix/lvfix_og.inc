/* ═══ OG2 (29.10.2026, dev/og2 — memory research_2026_10_29_open_gate/OG2_PLAN_NAHLED_ZA_REC.md, SYNTEZA §3) — NAHLED OPEN GATE / ANAM. FULLRES Z RAM ═══
 * Paka og2_en (Debug → „Open gate preview (test)“: OG3 0 Auto = volba Crop mood 5.8K / 5.7K 1.53 (stare Presets 12/13 ⇒ nic = chovani FX395_OG1), 1 Full = cely zaber ⅓,
 * 2 Centre = stred open gate 1:1 plochym RD (anam. fullres 2 = 1), 3 OFF = vynutit vypnuto; efektivne og2_req(), na sezeni og2_pv). Mechanismus = HW cesta prehravace v nativu (LVM_NAT [M PL87/DC2]: TB port 2 → IN-A,
 * nativni 1080p sada Canonu — crop_rec FULLRES / anamorph_fullres meni jen 6800/6804/casovace/HEAD3/4, ne 38xxx [K crop_rec.c]) se ZIVYM zdrojem raw_info.buffer
 * (SRM, OG1) jako a1 v x5 [M FX165–FX170: SV_LIVE | SV_NO_CH4AB, nekonecny proud, uklid bez reinit LV H_NOREINIT]. Radek j vstupu IN-A = RAW r0 + 3j (r0 −24: nativ
 * aktivni r. 28 ↔ RAW 60; sude ⇒ parita CFA). Open gate: 260 dlazdic po 14 B (8 px) se skokem 28 B (16 px) = ⅓ vodorovne (G8 tvar [M FX160]), posun −518 B (−296 px:
 * nativ sl. 146 ↔ RAW 138). Anam. fullres: plne radky 3640 B (= nativ 2080 px, binning 3 sloupcu), krok 3 (DC2 [M]). Shrek nativ = H + 62 = 1350 radku.
 * Jen MIMO REC (za REC RD a komprese sdileji read conn 1 ⇒ OG4); PREPARING ⇒ dobehnout snimek a STOP. Automat z rl_task (m0_tick) 10×/s; po vypinaci nic
 * (fx_pwr_hook dela api_hw_fast_stop). BOOTFIX: radek ON (~2 s po startu), STOP (duvod, citace); max OG2_NLOG na zapnuti. */
enum { OG2_OFF = 0, OG2_ON = 1, OG2_STOP = 2, OG2_FAULT = 3 };
#define OG2_NLOG 24u
static uint32_t og2_st = OG2_OFF, og2_tc = 0, og2_t0 = 0, og2_tsr = 0, og2_why = 0, og2_nses = 0, og2_nfail = 0, og2_nlog = 0, og2_logon = 0;
static uint32_t og2_rdab0 = 0, og2_h0 = 0, og2_hn = 0, og2_hchg = 0, og2_clr = 0;
static volatile uint32_t og2_c4s = 0;   /* FX668: STOPu sezeni s bezicim ch4 (snimek nedopsan pri STOP = slurp ho prezbroji zivy) — BOOTFIX OG2; FX679 brana 7.4 za REC */
static volatile uint32_t og2_c4k = 0, og2_pvs = 0;   /* FX679: pojistka 7.4 Centre za REC (2× ch4 pri STOP ⇒ nahled dolu do konce klipu); pozadavek sezeni pred REC (7.4 ⇒ za REC Centre) */
static volatile uint32_t og2_prep = 0;   /* PREPARING..STOPPED klipu (r0_rec_cbr) */
/* FX682 (user FX681 krok 7–8: po zavreni menu v 5.8K ~2 s ruzovy sum, nez OG2 znovu nabehne): sezeni skoncilo JEN kvuli ML menu (duvod 1, pripadne + 2 hold crop_rec)
 * a od te doby LV nestalo / nezoomovalo (og2_lvg), RAW buffer i 6804 stejne ⇒ LV se neprestavovalo ⇒ klid pred startem OG2_CALM_MENU misto 1,5 s (ten ceka na ustaleni
 * po startu LV / OG1). Hold crop_rec (cm_lv_apply po menu) dal blokuje start (duvod 2). Kryt MENU (lvfix_kryt.inc) prekryje zbytek do 1. snimku. */
#define OG2_CALM_MENU 300
static uint32_t og2_fast = 0, og2_fbuf = 0, og2_f6804 = 0, og2_lvg = 0, og2_flvg = 0, og2_lastfast = 0, og2_nfast = 0;
static char og2_b[512];
static void og2_put(const char *b)   /* 1 radek do BOOTFIX (fio_ok); ne za REC, ne po vypinaci */
{
    if (og2_nlog >= OG2_NLOG || RECORDING || fx_pwr_ev || !fio_ok()) return;
    if (og2_rec || og2_prep) return;   /* OG5: klip s nahledem za REC (PREPARING..STOPPED) — mlv_lite zaklada / dopisuje soubory, citace nese LVR kitu */
    FILE *f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT"); if (!f) return;
    og2_nlog++; FIO_WriteFile(f, (void *)b, strlen(b)); FIO_CloseFile(f);
}
static uint32_t og2_mode(void)   /* 1 = open gate, 2 = anam. fullres, 0 = jiny rezim (geometrie RAW + stin 6804 musi sedet presne) */
{
    const int cpi = &crop_preset_index ? crop_preset_index : -1;
    const uint32_t r6804 = (uint32_t)shamem_read(0xC0F06804u), w = (uint32_t)raw_info.width, h = (uint32_t)raw_info.height, p = (uint32_t)raw_info.pitch;
    if (cpi == 12 && r6804 == 0x0F5C02FEu && w == 5936u && h == 3930u && p == 10388u) return 1u;
    if (cpi == 13 && r6804 == 0x0EEE011Bu && w == 2080u && h == 3820u && p == 3640u) return 2u;
    return 0u;
}
static uint32_t og2_why_now(const uint8_t *src)   /* proc nahled nesmi bezet (bity jako a1a_why: 1 menu, 2 crop_rec hold, 4 klavesa, 8 rezim, 16 tester, 32 prehravac, 64 LV, 128 REC, 8192 PREPARING,
                                                       * 0x4000 FX679 pojistka 7.4 Centre za REC) */
{
    uint32_t w = 0;
    if (gui_menu_shown()) w |= 1u;
    if (&crop_a1_hold && crop_a1_hold) w |= 2u;
    if (og2_kreq) w |= 4u;
    if (!og2_req() || !is_movie_mode() || og2_mode() != og2_k || !raw_info.buffer || (!og2_rec && (const uint8_t *)raw_info.buffer != src)) w |= 8u;   /* OG3: paka nebo Crop mood; OG5: za REC zdroj = double-buffer mlv_lite */
    if (a1e_on) w |= 16u;
    if (ps.on) w |= 32u;
    if (!lv || LV_PAUSED || lv_dispsize != 1) w |= 64u;
    if (RECORDING && !og2_rec) w |= 128u;   /* OG5: bezici sezeni drzene pres REC (og2_rec jen po og2_rec_prep) — start za REC nikdy */
    if ((og2_prep || r0_hold) && !og2_rec) w |= 8192u;
    if (og2_c4k) w |= 0x4000u;   /* FX679: za REC 7.4 Centre ch4 pri STOP 2× ⇒ nahled dolu do konce klipu (zaznam ma prednost) */
    return w;
}
/* FX682 (user FX681 krok 5: „5.7K 1.53 za REC dole ~3 % blika bily sum“): za REC mlv_lite strida fullsize_buffers[0] (shoot / SRM) a raw_info.buffer; hned za [0] lezi
 * sloty klipu [M LVR00 FX681: „56d44874: 19MB after full-res buffer“] ⇒ RD ANAM cte spodnich ~34 r. IN-A kazdeho druheho snimku z dat slotu (raw_info.buffer ma tail
 * nulovany og2_clear_tail ⇒ cerna). Export pro mlv_lite setup_buffers: kolik bajtu od zacatku RAW bufferu RD ANAM cte (radek IN-A j = RAW og2_r0 + 3j, j < H + 62 = 1350
 * [M BOOTFIX OG2 ON „H 1288 (RD 1350 r.)“] ⇒ posledni r. 4024 ⇒ 4025 × roztec); mlv_lite za fullres bufferem necha vynulovanou rezervu do teto delky.
 * 0 = neni potreba: jiny rezim, nahled z RAM nevyzadan; open gate cte za koncem snimku jen radky mimo aktivni obraz [K: aktivni IN-A 28..1315 ⇒ RAW <= 3922 < 3930]. Jen cteni. */
#define OG2_RDROWS 1350
uint32_t lvfix_og_rdspan(void)
{
    if (!og2_req() || og2_mode() != 2u) return 0;
    const int32_t last = og2_r0 + 3 * (OG2_RDROWS - 1);
    return last > 0 ? (uint32_t)(last + 1) * (uint32_t)raw_info.pitch : 0u;
}
static void og2_clear_tail(void)   /* AF: radky RAW za koncem snimku (3822..4024), ktere RD cte pro spodnich ~36 r. okna ⇒ nuly (= cerna) misto stareho obsahu SRM */
{
    const uint32_t b = (uint32_t)raw_info.buffer & 0x1FFFFFFFu;
    if (!b || (b - 0x0D31A000u) < 0x00CE6000u) return;   /* jen vlastni SRM alokace raw.c (0x2727000 B), nikdy vychozi buffer Canonu */
    memset((void *)(0x40000000u | (b + 3820u * 3640u)), 0, (4025u - 3820u) * 3640u);   /* 746 K z 41 MB alokace; FX683: od r. 3820 (= raw_info.height; ch4 pise r. 0..3819) —
                                     * r. 3820/3821 driv nenulovane (stary obsah SRM, napr. z 5.8K) ⇒ za REC strida s nulovou rezervou fullsize_buffers[0] = slabe blikani dole [user FX682] */
    og2_clr++;
}
static int og2_begin(uint32_t now, uint32_t k)   /* 1 = zbrojeno; −2 IN-A neni nativ 1080p, −3 bez RAW */
{
    pn_80 = (uint32_t)shamem_read(0xC0F38080u); pn_88 = (uint32_t)shamem_read(0xC0F38088u); pn_90 = (uint32_t)shamem_read(0xC0F38090u); pn_94 = (uint32_t)shamem_read(0xC0F38094u);
    const uint32_t H = PN_H();
    if (H < 1000u || H > 1400u || (pn_80 >> 16) + 3u != H || (pn_80 & 0xFFFFu) != 2u || pn_90 != 0u) return -2;   /* jiny vztah nez nativ (api_nat_enter) ⇒ nesahat na LV */
    pn_nL = 0; pn_span = 0; pn_prev = pn_same = pn_chg = pn_eq = 0; pn_dn = 0; pn_learn = 0;   /* bez substituce sad pyramidy (nativ sady strida, PL88 [M]) */
    uint8_t *src = (uint8_t *)raw_info.buffer;
    if (!src) return -3;
    og2_k = k; og2_pitch = (uint32_t)raw_info.pitch; og2_pv = og2_req();   /* OG3: Full / Centre na cele sezeni */
    if (k == 2u) og2_clear_tail();
    sp_cl = 0; ser_xreg = 0; ser_xl = 0; e13_saved = 0; e21_saved = 0; e3_p_saved = 0;
    e2_kick = 0; e12_sub = 0; e12_n = 0; e6_rw = 0; e6_rw_fail = 0; e42_msg = 0; e38_tk = 0; a1f_e12skip = 0;
    hg = &hg_nat; hr_step = 1; og2_on = 1; ser_on = 1;   /* A1F() = x5a1_on || og2_on ⇒ F1–F4 (bez e38, e7/e32 diagnostiky, e12 od 4. snimku, bez kopie A→B a padu B v TB) */
    memset(jr_a, 0, sizeof(jr_a)); jr_n = 0; jr_full = 0;
    ser_fl = SV_NO_870 | SV_TB | SV_LIVE | SV_NO_CH4AB; ser_r38870 = 0; ser_r3887C = 0; ser_xreg = 0; ser_xval = 0; ser_xl = 0;
    ser_alt_sub = 0; ser_ch4_seen = 0; e38_ab = 0; e42_sub = 0; e42_msg = 0; e11_ok = 0; e11_to = 0; e12_sub = 0; e12_n = 0; e32_n = 0; cap_have = 0;
    e7_idx = -1; e38_cont = 0; e38_on = 0;
    e39_buf = src;
    dc_off1b = 0; dc_ya = 0; dc_yn = 0; dc_yb = 0; dc_off3 = 0; dc_skip = 0; dc_span = 0; dc_src = 0;
    og2_rdok = 0; og2_rdbad = 0; og2_rdab0 = e2_rdab; og2_hn = 0; og2_hchg = 0; og2_c4s = 0; og2_c4k = 0; og2_pvs = 0;
    og2_h0 = cz0_hash(0x40000000u | ((uint32_t)src & 0x1FFFFFFFu), (uint32_t)raw_info.pitch * (uint32_t)raw_info.height);
    RegisterEDmacCompleteCBR(E18_CH, e2_rd_done, 0);
    e2_rows_i = 0; e3_done = 0; d4_n = 0; d4_ply0 = ply_calls; e3_rdmin = 0xFFFFFFFFu; e3_rdmax = 0; hd_max = 0;
    if (&crop_a1_live) crop_a1_live = 1;   /* crop_rec pred restartem LV / zoomem ceka (cm_a1_off <= 400 ms) */
    og2_t0 = now; og2_logon = 0; og2_nses++;
    og2_tst = 0; og2_per = 0;   /* OG5: perioda jen z tohoto sezeni (jiny fps ⇒ jiny termin); PREPARING pred 2. STOP ⇒ bez nahledu za REC */
    e3_left = 0x7FFFFFFFu; e2_arm = 1;   /* nekonecny proud; e6_sslt_stop: 1. snimek e6_rewind (cisty zacatek) */
    return 1;
}
static void og2_end(uint32_t now, uint32_t kill)   /* uklid z ulohy po dobehnuti (e2_finish v haku STOP) nebo po KILL — BEZ reinit LV (jako a1e_end, H_NOREINIT) */
{
    UnregisterEDmacCompleteCBR(E18_CH); e38_cont = 0;
    e2_state = 0; e2_arm = 0; e39_buf = 0; e6_bounce_req = 0; pf_have = 0; ser_fl = 0; ser_xreg = 0; ser_xl = 0; e12_n = 0; e12_sub = 0; cap_have = 0;
    og2_on = 0; hg = &hg_13; ser_on = 0;
    if (og2_rec) {   /* OG5: proc sezeni skoncilo za klipu (BOOTFIX za klipu nepise); rezervace pryc, cekajici komprese hned */
        og2_rc[OG5_WHY] = og2_why | (kill ? 0x80000000u : 0u) | (RECORDING ? 0x40000000u : 0u);
        uint32_t g = 0; { const int o = cli(); r4b_pend = 0; if (r4b_wait) { r4b_wait = 0; g = 1u; } sei(o); } if (g) { give_semaphore(r4b_sem); r4b_give++; } }
    og2_rec = 0; og2_skipn = 0; og2_rdrun = 0; og2_cpend = 0; og2_fpend = 0;   /* OG5: sezeni skoncilo ⇒ dalsi start az mimo REC (og2_prep do STOPPED) */
    og2_c4k = 0; if (og2_pvs) { og2_pv = og2_pvs; og2_pvs = 0; }   /* FX679: pojistka jen do konce sezeni; pozadavek Full / Centre zpet (7.4 za REC Centre) */
    if (&crop_a1_live) crop_a1_live = 0;
    const uint32_t dt = now - og2_t0 ? now - og2_t0 : 1u;
    snprintf(og2_b, sizeof(og2_b), "t=%d OG2 STOP #%d (%s) %s duvod %x%s | %d ms, snimku %d = %d sn/s x100 | RD %d..%d us, RD mimo RAM %d, RD bezel pri STOP %d | ch13 timeout %d/%d | ch4 bezel pri RD %d, pri STOP %d | rewind %d (selhalo %d) | zivost RAW %d/%d vzorku | e12 sub %d skip %d | og2_en %d r0 %d c0 %d | FX59 abort ziveho ch4 %d\n",
             (int)now, (int)og2_nses, LVFIX_BUILD, og2_k == 1u ? "OPEN-GATE" : "ANAM-FULLRES", (unsigned)og2_why, kill ? " KILL" : "", (int)dt, (int)e3_done, (int)((uint64_t)e3_done * 100000u / dt),
             e3_rdmin == 0xFFFFFFFFu ? -1 : (int)e3_rdmin, (int)e3_rdmax, (int)og2_rdbad, (int)(e2_rdab - og2_rdab0), (int)e11_to, (int)(e11_ok + e11_to), (int)ser_ch4_seen, (int)og2_c4s,
             (int)e6_rw, (int)e6_rw_fail, (int)og2_hchg, (int)og2_hn, (int)e12_sub, (int)a1f_e12skip, (int)og2_pv, (int)og2_r0, (int)og2_c0, (int)og2_slwab);   /* OG3: og2_en ⇒ efektivni pozadavek sezeni; FX679: aborty od zapnuti */
    og2_put(og2_b);
    og2_kreq = 0;
    og2_fast = (!kill && (og2_why & 1u) && !(og2_why & ~3u)) ? 1u : 0u;   /* FX682: konec jen kvuli menu (+ hold crop_rec) ⇒ po zavreni rychly start, pokud LV stoji beze zmeny */
    if (og2_fast) { og2_fbuf = (uint32_t)raw_info.buffer; og2_f6804 = (uint32_t)shamem_read(0xC0F06804u); og2_flvg = og2_lvg; }
}
/* KRYT2 (FX668): stav nahledu z RAM pro kryt prechodu do LV — 0 = nebude, 1 = bude, 1. snimek jeste ne, 2 = 1. snimek OG2 hotov (e3_done = snimky dokoncene
 * ve STOP haku, e2_rollback) nebo FAULT (neblokovat). FX670: cil podle POZADAVKU (Crop mood 5.8K na LCD = crop_mood_og(1), paka og2_en ne OFF, volba RAW video ON),
 * ne podle og2_mode() — raw_info je po prepnuti z jineho rezimu do OG1 / raw_update nekonzistentni [M FX668: 5936x3930 roztec 3640 jeste 4 s po startu krytu,
 * OG1 +3 s, OG2 start +5,8 s ⇒ kryt s cilem C33 odkryl ve 3,2 s ⇒ ~2 s ruzovy sum]. Jen cteni (rl_task). */
static int og2_kryt(void)
{
    if (og2_st == OG2_FAULT) return og2_req() ? 2 : 0;
    if (!og2_req() || !(&crop_mood_og && crop_mood_og(1)) || !h3_raw()) return 0;
    return (og2_on && e3_done >= 1u) ? 2 : 1;
}
/* FX673 uvodni obrazovka: 1 = drzet (nahled z RAM bude, OG2 jeste nema 1. snimek + 3 dalsi), 0 = nebude / hotovo / FAULT. Jen cteni (rl_task). */
static int og2_boot_hold(void)
{
    if (!og2_kryt() || og2_st == OG2_FAULT) return 0;
    return (og2_on && e3_done >= 4u) ? 0 : 1;
}
static uint32_t og2_ng_t = 0, og2_ng_done = 0, og2_ng_sig = 0, og2_ng_tr = 0;
/* OG3: Crop mood 5.8K / 5.7K 1.53 chce nahled, ale RAW neni (RAW video OFF) nebo ma jinou geometrii ⇒ 1× na start LV hlaska + radek BOOTFIX.
 * FX670: jen TRVALY stav — RAW video VYP (volba mlv_lite), nebo RAW buffer s KONZISTENTNI raw_info (roztec = sirka × bpp / 8), oboji beze zmeny >= 4 s.
 * Prechodny stav po prepnuti z jineho rezimu (FX668 [M]: 5936x3930 roztec 3640 do OG1 / raw_update, ~4–6 s po startu LV) nebo chybejici buffer pri RAW ON
 * (OG1 mlv_lite jeste nedobehl) nic nehlasi (og2_ng_tr = tiku v prechodnem stavu, do radku NELZE). */
static void og2_nogeo(uint32_t now, uint32_t k)
{
    const int cpi = &crop_preset_index ? crop_preset_index : -1;
    if (!lv || LV_PAUSED) { og2_ng_t = 0; og2_ng_done = 0; og2_ng_tr = 0; return; }
    if (k || og2_ng_done || !og2_req() || (cpi != 12 && cpi != 13) || lv_dispsize != 1 || RECORDING || gui_menu_shown() || !is_movie_mode()) { og2_ng_t = 0; return; }
    const int raw = h3_raw();
    const uint32_t rb = (uint32_t)raw_info.buffer, rw = (uint32_t)raw_info.width, rh = (uint32_t)raw_info.height, rp = (uint32_t)raw_info.pitch, bpp = (uint32_t)raw_info.bits_per_pixel;
    if (raw && (!rb || !rw || !bpp || rp != rw * bpp / 8u)) { og2_ng_t = 0; og2_ng_tr++; return; }   /* prechodne: OG1 / raw_update mlv_lite jeste nedobehl */
    const uint32_t sig = raw ? (rb ^ (rw << 16) ^ rh ^ (rp << 4) ^ (bpp << 28)) | 1u : 2u;
    if (!og2_ng_t || sig != og2_ng_sig) { og2_ng_t = now | 1u; og2_ng_sig = sig; return; }
    if ((int32_t)(now - og2_ng_t) < 4000) return;   /* 4 s beze zmeny */
    og2_ng_done = 1;
    NotifyBox(5000, "%s", !raw ? "Full-res preview needs Movie > RAW video ON - Canon preview" : "Full-res preview: unexpected RAW size - Canon preview (log)");
    snprintf(og2_b, sizeof(og2_b), "t=%d OG2 NELZE (%s) cpi %d pozadavek %d RAW video %d | 6804 %x | raw buf %x %dx%d pitch %d bpp %d (ocekavano 5936x3930/10388 nebo 2080x3820/3640) | prechodnych tiku %d\n",
             (int)now, LVFIX_BUILD, cpi, (int)og2_req(), raw, (unsigned)shamem_read(0xC0F06804u), (unsigned)rb, (int)rw, (int)rh, (int)rp, (int)bpp, (int)og2_ng_tr);   /* 12 konverzi = 12 argumentu */
    og2_put(og2_b);
}
static void og2_tick(uint32_t now)   /* rl_task (m0_tick) 10×/s */
{
    if (fx_pwr_ev) return;   /* pravidlo 1 */
    if (!lv || LV_PAUSED || lv_dispsize != 1) og2_lvg++;   /* FX682: LV stoji / zoom ⇒ rychly start po menu neplati */
    og2_slw = (lv && !LV_PAUSED && !ps.on && og2_mode()) ? 1u : 0u;   /* FX679: FX59 cisty re-arm ch4 v 5.8K / 5.7K 1.53 (slr_hook) */
    if (og2_st == OG2_OFF || og2_st == OG2_FAULT) {
        if (og2_st == OG2_FAULT && (!lv || LV_PAUSED)) og2_st = OG2_OFF;   /* FAULT do dalsiho startu LV */
        const uint32_t k = og2_req() ? og2_mode() : 0u;   /* OG3: paka (Debug) nebo volba Crop mood 5.8K / 5.7K 1.53 */
        og2_nogeo(now, k);   /* OG3: jasna hlaska, kdyz nahled z RAM nemuze nabehnout */
        if (og2_st == OG2_FAULT || !k || ser_on || og2_on) { og2_tc = 0; return; }
        og2_k = k;   /* og2_why_now porovnava rezim s og2_k */
        if (!raw_info.buffer) { og2_tc = 0; return; }
        if (og2_why_now((const uint8_t *)raw_info.buffer)) { og2_tc = 0; return; }
        if (!og2_tc) { og2_tc = now | 1u; return; }
        const uint32_t fast = og2_fast && og2_flvg == og2_lvg && (uint32_t)raw_info.buffer == og2_fbuf && (uint32_t)shamem_read(0xC0F06804u) == og2_f6804;   /* FX682 */
        if ((int32_t)(now - og2_tc) < (fast ? OG2_CALM_MENU : 1500)) return;   /* 1,5 s klidu (LV ustalene, OG1 hotovo); po samotnem menu OG2_CALM_MENU */
        og2_tc = 0; og2_why = 0; og2_lastfast = fast; og2_fast = 0; if (fast) og2_nfast++;
        const int r = og2_begin(now, k);
        if (r <= 0) {
            snprintf(og2_b, sizeof(og2_b), "t=%d OG2 START NELZE (%s) rezim %d kod %d | IN-A stin 38080 %x 38088 %x 38090 %x 38094 %x | raw %x %dx%d pitch %d\n", (int)now, LVFIX_BUILD, (int)k, r,
                     (unsigned)pn_80, (unsigned)pn_88, (unsigned)pn_90, (unsigned)pn_94, (unsigned)raw_info.buffer, (int)raw_info.width, (int)raw_info.height, (int)raw_info.pitch);
            og2_put(og2_b);
            if (++og2_nfail >= 3u) { og2_st = OG2_FAULT; if (!RECORDING && !gui_menu_shown()) NotifyBox(4000, "Full-res preview failed - Canon preview (log: BOOTFIX)"); }   /* OG3: jasna hlaska */
            return;
        }
        og2_st = OG2_ON;
        return;
    }
    /* ON / STOP */
    if (e2_state == 3u && !e3_left) { og2_end(now, 0u); og2_st = OG2_OFF; return; }   /* hak dobehl (e2_finish: smerovani zpet) */
    const uint32_t lvok = (lv && !LV_PAUSED && lv_dispsize == 1 && (!RECORDING || og2_rec)) ? 1u : 0u;   /* OG5: za REC jen sezeni drzene od PREPARING */
    uint32_t kill = !lvok ? (RECORDING ? 128u : 64u) : (og2_st == OG2_STOP && now - og2_tsr > 1000u) ? 256u : (og2_st == OG2_ON && !e3_done && now - og2_t0 > 4000u) ? 512u : 0u;
    if (kill && lvok && og2_rec && RECORDING && r5_ttl_on()) { og2_rc[OG5_KDEF]++; return; }   /* OG5 H_LATCH: ser_emergency pise C0F37/C0F08 ⇒ az v ticku bez TTL */
    if (kill) {
        og2_why |= kill;
        if (!lvok) api_hw_fast_stop(); else ser_emergency();   /* LV mizi ⇒ jen zapisy registru (PL31); LV bezi ⇒ ser_emergency (+ abort RD) */
        og2_end(now, 1u); if (kill & 0x300u) og2_nfail++;
        og2_st = (og2_nfail >= 3u) ? OG2_FAULT : OG2_OFF;
        if (og2_st == OG2_FAULT && !RECORDING && !gui_menu_shown()) NotifyBox(4000, "Full-res preview stopped - Canon preview (log: BOOTFIX)");   /* OG3 */
        return;
    }
    if (og2_st == OG2_ON) {
        const uint32_t w = og2_why_now(e39_buf);
        if (w) { og2_why = w; og2_tsr = now; if (e3_left > 1u) e3_left = 1u; og2_st = OG2_STOP; return; }   /* dobehnout: hak STOP udela e2_finish */
        if (!og2_rec || !RECORDING) {   const uint32_t h = cz0_hash(0x40000000u | ((uint32_t)e39_buf & 0x1FFFFFFFu), og2_pitch * (uint32_t)raw_info.height);   /* zivost RAW (ch4 pise dal); OG5: za REC ne (slurp jde do double-bufferu) */
            og2_hn++; if (h != og2_h0) og2_hchg++; og2_h0 = h; }
        if (!og2_logon && e3_done && now - og2_t0 > 2000u) {
            og2_logon = 1;
            snprintf(og2_b, sizeof(og2_b), "t=%d OG2 ON #%d (%s) %s | snimku %d za %d ms | RD %d..%d us | zdroj %x pitch %d r0 %d c0 %d | H %d (RD %d r.) | RD 30A0C %x 10 %x 14 %x 18 %x 1C %x 24 %x 28 %x | ch13 to %d/%d | ch4 pri RD %d | tail %d | start po menu %d (celkem %d)\n",
                     (int)now, (int)og2_nses, LVFIX_BUILD, og2_k == 1u ? "OPEN-GATE" : "ANAM-FULLRES", (int)e3_done, (int)(now - og2_t0), e3_rdmin == 0xFFFFFFFFu ? -1 : (int)e3_rdmin, (int)e3_rdmax,
                     (unsigned)e2_src, (int)og2_pitch, (int)og2_r0, (int)og2_c0, (int)PN_H(), (int)(PN_H() + 62u),
                     (unsigned)shamem_read(E18_BASE + 0x0Cu), (unsigned)shamem_read(E18_BASE + 0x10u), (unsigned)shamem_read(E18_BASE + 0x14u), (unsigned)shamem_read(E18_BASE + 0x18u),
                     (unsigned)shamem_read(E18_BASE + 0x1Cu), (unsigned)shamem_read(E18_BASE + 0x24u), (unsigned)shamem_read(E18_BASE + 0x28u), (int)e11_to, (int)(e11_ok + e11_to), (int)ser_ch4_seen, (int)og2_clr, (int)og2_lastfast, (int)og2_nfast);
            og2_put(og2_b);
        }
    }
}
/* ═══ OG5 (17.11.2026) — OG2 ZA REC, protokol RD → TTL na read conn 1 (prehled u og2_rec v lvfix.c) ═══
 * Rozpocet [M FX662: T_c 5.8K 14 b 114,3–115,6 ms (tc0 → konec SW), TTL start ~2 ms po STOP, nikdy pres dalsi STOP; M BOOTFIX OG2 Full RD 29,5–30,5 ms (max 45,6),
 * Centre 6,9–8,1]: TTL start = konec RD (~STOP + 33 Full / + 11 Centre) ⇒ konec ~STOP + 150 / + 128; perioda 166,8 (6 fps) / 200,2 (5 fps). Termin startu TTL
 * og2_dl = perioda − max(OG5_TC, T_c klipu) − OG5_REZ (6 fps 47,8 ms, 5 fps 81,2 ms) ⇒ i pri zruseni RD v terminu TTL skonci ~3 ms pred dalsim STOP.
 * 7.4 fps (135 ms): za REC jen Centre (FX679, OG5_PMINC nize); Full se nevejde. */
#define OG5_PMIN  160000u   /* us: nejkratsi perioda STOP→STOP s nahledem za REC (6 fps 166 800) */
#define OG5_PMAX  260000u   /* us: nejdelsi (5 fps 200 200; jinak mereni periody neplatne) */
#define OG5_TC    116000u   /* us: T_c 5.8K [M FX662 max 115 600] */
/* FX677 5.7K 1.53 (anam. fullres, og2_k 2, 15 fps, perioda 66,65 ms): T_c [M FX676 LVR, 165 kompresi] 38,9–39,7 ms (TTL start STOP + 2,2), RD ANAM [M 02.11. / 04.11.]
 * 10,0–13,8 ms, ch4 pri RD 0, zivost RAW 100 % ⇒ RD konec ~STOP + 12,5–16,3, konec TTL ~STOP + 52–57, rezerva 9,6–14,6 ms; termin 66,65 − 40 − 3 = 23,6 ms. */
#define OG5_TC_AF  40000u   /* us: T_c 5.7K 1.53 */
#define OG5_PMIN_AF 60000u  /* us: perioda 5.7K 1.53 (15 fps 66 650) */
#define OG5_PMAX_AF 75000u
#define OG5_REZ     3000u   /* us: konec TTL pred dalsim STOP (probuzeni compress_task + abort RD + kriterium STOP − 0,8 ms) */
#define OG5_DLMIN  12000u   /* us: termin nikdy pred koncem RD Centre (~STOP + 11 ms) */
/* FX679 7.4 fps za REC (perioda 135,1 ms; HEAD3 hi + 1 z crop_rec): user „REC bez nahledu NE, ruzovy Canon za REC spatne“ ⇒ za REC Centre z RAM (RD souvisle radky
 * 1323..2672, 4,9 MB). Rozpocet [M]: RD start STOP + 2,63–2,99 ms (FX676 OGT1), RD Centre 6,9–8,1 ms bez soubehu (6 fps) / 9,4–14,8 ms se soubehem ch4 (FX668 7.4),
 * T_c 7.4 14 b 114,3–116,6 ms (FX666 / FX676 TTL5) ⇒ termin og2_dl = 135,1 − 116,6 − 3 = 15,5 ms; RD konec STOP + 9,5–17,8 ⇒ TTL start = konec RD (nebo termin,
 * RD pak zrusen = snimek bez nahledu) ⇒ konec TTL <= STOP + 132,1 ⇒ >= 3 ms pred dalsim STOP. Full RD 45,6–54,0 ms [M FX676 OGT1] se do terminu nevejde ⇒
 * og2_rec_prep pri 7.4 prepne og2_pv na Centre jen pro sezeni drzene pres REC (RD deskriptor se sklada kazdy snimek), po klipu zpet (og2_end / STOPPED).
 * Brana jako FX668: sezeni >= OG5_C4N snimku a 0× ch4 pri STOP; pojistka: za REC 2× ch4 pri STOP ⇒ og2_c4k ⇒ nahled dolu do konce klipu (zaznam ma prednost;
 * zaseknuty ch4 navic resi FX59 abort v slr_hook, og2_slw). */
#define OG5_PMINC 130000u   /* us: nejkratsi perioda s nahledem za REC (7.4 fps 135 100) — jen Centre */
#define OG5_C4N       10u   /* snimku sezeni bez ch4 pri STOP pred povolenim 7.4 Centre za REC */
/* og2_rc (klip = PREPARING .. dalsi PREPARING, LVR kitu): [ACT] 1 = klip s nahledem za REC | pozadavek pv << 4, 0x100 OG2 pri PREPARING nebezel, 0x200 + duvod (2 ne 5.8K,
 * 4 ne ON, 8 perioda mimo 130..260 ms, 0x10 7.4: ch4 pri STOP v sezeni / < OG5_C4N snimku), 0x1000 FX679 7.4 za REC vynucene Centre; [STOPS] STOPu za REC; [RES] rezervaci RD → komprese; [SKTTL] / [SKWAIT] dalsi snimek bez a1: TTL pri STOP bezela / komprese cekala;
 * [RDS] / [RDD] RD start / konec za REC, [RDSUM] / [RDMAX] doba RD us; [WN] / [WSUM] / [WMAX] cekani komprese us, [NW] bez cekani; [GRD] / [GDL] kompresi pustil konec RD /
 * termin; [ABORT] RD zrusen po terminu (pred TTL); [RBSKIP] rollback bez C0F37/C0F08 (TTL bezela); [LSKIP] latch bez a1; [E11SK] RD vynechan v e11 (TTL / termin);
 * [TRMIN] min. (STOP − konec posledni komprese) us, [TRN] pocet; [TEAR] slurp do cteneho bufferu behem RD; [SRC] RD z double-bufferu; [DL] posl. termin us; [FPEND] konec
 * sezeni odlozen (TTL); [KDEF] ser_emergency odlozen (TTL); [HPBAD] termin HP nenastaven; [PER] perioda us; [TCMAX] max T_c klipu us; [WHY] duvod konce sezeni za klipu;
 * [C4STOP] FX668 STOPu za REC s bezicim ch4; [C4SES] STOPu sezeni s bezicim ch4 pri PREPARING (pasivne). */
static void og2_rclip(void)
{
    for (uint32_t i = 0; i < OG5_N; i++) og2_rc[i] = 0;
    og2_rc[OG5_TRMIN] = 0x7FFFFFFFu;
    og2_ttid = (&mlvl_ttl[0] != 0) ? mlvl_ttl[3] : 0u;
}
static void og2_dltick(int last_expiry, void *priv)   /* HP casovac ze STOP: termin startu komprese */
{
    (void)last_expiry;
    if (fx_pwr_ev || (uint32_t)priv != og2_dlgen) return;   /* pravidlo 1; termin jineho snimku */
    uint32_t g = 0; const int o = cli();
    if (r4b_pend) { r4b_pend = 0; og2_rc[OG5_GDL]++; }
    if (r4b_wait) { r4b_wait = 0; g = 1u; }
    sei(o);
    if (g) { give_semaphore(r4b_sem); r4b_give++; }
}
static void og2_nstop(void)   /* nativni STOP list (sw_stop_wait, hned po e2_rollback); jen RAM — MMIO jen v odlozenem e2_finish */
{
    const uint32_t t = (uint32_t)get_us_clock();
    if (og2_tst) { const uint32_t p = t - og2_tst; if (p >= 60000u && p <= 400000u) og2_per = p; }
    og2_tst = t;
    if (og2_fpend && !r5_ttl_on()) { og2_fpend = 0; e2_finish(); e2_state = 3; }   /* konec sezeni odlozeny v e2_rollback (TTL bezela) — ted bez TTL */
    if (MEM(0xC0F04400u) & 1u) {   /* FX668: ch4 snimek do STOP nedopsal (1 cteni stavu EDMAC, ne zamceny blok) */
        og2_c4s++;
        if (og2_rec && RECORDING) { og2_rc[OG5_C4STOP]++; if (og2_per < OG5_PMIN && og2_rc[OG5_C4STOP] >= 2u) og2_c4k = 1u; }   /* LVR OG5; FX679 pojistka 7.4 Centre za REC */
    }
    if (!og2_rec || !RECORDING) return;
    og2_rc[OG5_STOPS]++; og2_rc[OG5_PER] = og2_per;
    og2_done = og2_slr;   /* snimek tohoto STOP = v cili posledniho slurpu (ML ho prezbroji az ve vsync PO STOP) */
    if (&mlvl_ttl[0] != 0 && !mlvl_ttl[0] && mlvl_ttl[3] != og2_ttid) {   /* komprese dokoncena od minuleho STOP: rezerva jejiho konce, T_c */
        og2_ttid = mlvl_ttl[3];
        const int32_t r = (int32_t)(t - mlvl_ttl[2]), tc = (int32_t)(mlvl_ttl[2] - mlvl_ttl[1]);
        og2_rc[OG5_TRN]++; if (r < (int32_t)og2_rc[OG5_TRMIN]) og2_rc[OG5_TRMIN] = (uint32_t)r;
        if (tc > 0 && tc < 400000 && (uint32_t)tc > og2_rc[OG5_TCMAX]) og2_rc[OG5_TCMAX] = (uint32_t)tc;
    }
    const uint32_t ttl = r5_ttl_on();
    if (ttl || r4b_wait) {   /* komprese jeste bezi / ceka ⇒ dalsi snimek bez a1 (latch nic do C0F37/C0F08), cekajici komprese hned */
        og2_skipn = 1u; og2_rc[ttl ? OG5_SKTTL : OG5_SKWAIT]++;
        uint32_t g = 0; { const int o = cli(); r4b_pend = 0; if (r4b_wait) { r4b_wait = 0; g = 1u; } sei(o); }
        if (g) { give_semaphore(r4b_sem); r4b_give++; }
        return;
    }
    if (e3_left <= 1u || og2_fpend || !r4b_sem) return;   /* sezeni konci ⇒ bez rezervace */
    const uint32_t tc0 = og2_k == 2u ? OG5_TC_AF : OG5_TC, tc = og2_rc[OG5_TCMAX] > tc0 ? og2_rc[OG5_TCMAX] : tc0;   /* FX677: 5.7K 1.53 T_c 40 ms */
    const uint32_t dl = (og2_per > tc + OG5_REZ + OG5_DLMIN) ? og2_per - tc - OG5_REZ : OG5_DLMIN;
    og2_dl = dl; og2_rc[OG5_DL] = dl;
    { const int o = cli(); r4b_pend = 1u; sei(o); }   /* stav PRED armovanim (HPTimer 0x15 = ROM zavola cb hned) */
    og2_rc[OG5_RES]++;
    const uint32_t gen = ++og2_dlgen;
    const uint32_t hr = (uint32_t)SetHPTimerAfterNow((int)dl, og2_dltick, og2_dltick, (void *)gen);
    if ((hr & 1u) && hr != 0x15u) og2_rc[OG5_HPBAD]++;   /* bez HP terminu: pojistka = timeout semaforu v og2_ttl_wait (tentyz termin po ms) */
}
static void og2_rddone(void)   /* e2_rd_done (CBR konce RD): za REC 08060/37270 stop HNED (jinak cast proudu komprese z read conn 1 odteka do nasi cesty [M FX239 → R5 FX240]) */
{
    const uint32_t was = og2_rdrun; og2_rdrun = 0u;
    if (!was || !RECORDING || fx_pwr_ev) return;   /* jen RD spusteny za REC (e11 og2_cpend); CBR po abortu v og2_ttl_wait uz nic (zapisy udelal abort) */
    *(volatile uint32_t *)0xC0F08060u = 0x80000000u; *(volatile uint32_t *)0xC0F37270u = 0x80000000u;
    const uint32_t d = e2_rd_t - e2_t0; og2_rc[OG5_RDD]++; og2_rc[OG5_RDSUM] += d; if (d > og2_rc[OG5_RDMAX]) og2_rc[OG5_RDMAX] = d;
    if (og2_sln != og2_sln0 && og2_slr == og2_done) og2_rc[OG5_TEAR]++;   /* slurp do bufferu, ze ktereho RD cetl (bez presmerovani, buffer_full) */
    uint32_t g = 0; { const int o = cli(); if (r4b_pend) { r4b_pend = 0; og2_rc[OG5_GRD]++; } if (r4b_wait) { r4b_wait = 0; g = 1u; } sei(o); }
    if (g) { give_semaphore(r4b_sem); r4b_give++; }
}
static int og2_ttl_wait(void)   /* lvfix_ttl_wait (compress_task pred lossless): ceka na konec RD snimku nebo termin; RD jeste bezi ⇒ abort PRED TTL. 0 = bez cekani / RD hotov, 1 = termin */
{
    if (!r4b_sem || !RECORDING || fx_pwr_ev) return 0;
    const uint32_t t0 = (uint32_t)get_us_clock();
    int o = cli();
    if (!r4b_pend && !og2_rdrun) { sei(o); og2_rc[OG5_NW]++; return 0; }
    r4b_wait = 1u; sei(o);
    const uint32_t ds = t0 - og2_tst, dl = og2_dl;
    const int ms = (dl > ds + 1000u) ? (int)((dl - ds) / 1000u) : 1;   /* pojistka = tentyz termin (presne ho da og2_dltick) */
    const int r = take_semaphore(r4b_sem, ms);
    if (r) { o = cli(); const uint32_t late = r4b_wait ? 0u : 1u; r4b_wait = 0; sei(o); if (late) take_semaphore(r4b_sem, 10); }   /* give mezi timeoutem a cli ⇒ vybrat */
    if (fx_pwr_ev) return r ? 1 : 0;   /* pravidlo 1: po vypinaci zadny zapis */
    o = cli();
    r4b_pend = 0u;
    if (og2_rdrun || (MEM(E18_BASE) & 1u)) {   /* RD po terminu jeste bezi ⇒ zrusit a zastavit nasi cestu, az pak TTL (sdileny read conn 1) */
        AbortEDmac(E18_CH);
        const uint32_t ta = (uint32_t)get_us_clock(); while ((MEM(E18_BASE) & 1u) && ((uint32_t)get_us_clock() - ta) < 200u) { }
        *(volatile uint32_t *)0xC0F08060u = 0x80000000u; *(volatile uint32_t *)0xC0F37270u = 0x80000000u;
        og2_rdrun = 0u; og2_rc[OG5_ABORT]++;
    }
    sei(o);
    const uint32_t d = (uint32_t)get_us_clock() - t0; og2_rc[OG5_WN]++; og2_rc[OG5_WSUM] += d; if (d > og2_rc[OG5_WMAX]) og2_rc[OG5_WMAX] = d;
    return r ? 1 : 0;
}
/* MLV_REC_EVENT_PREPARING (z r0_rec_cbr, uloha raw_rec_task): nahled dolu PRED raw_update_params / startem komprese (RD a TTL sdileji read conn 1);
 * OG5: v 5.8K 5 / 6 fps sezeni bezi dal (og2_rec) — RD a komprese pak seriove (og2_nstop / og2_ttl_wait) */
static void og2_rec_prep(uint32_t ev)
{
    if (ev & (1u << 3)) {   /* STOPPED */
        og2_prep = 0;
        if (og2_rec) { og2_rec = 0; uint32_t g = 0; { const int o = cli(); r4b_pend = 0; if (r4b_wait) { r4b_wait = 0; g = 1u; } sei(o); } if (g) give_semaphore(r4b_sem); }
        if (og2_pvs) { og2_pv = og2_pvs; og2_pvs = 0; }   /* FX679: po klipu zase volba usera (7.4 Full) */
        return; }
    if (!(ev & (1u << 7))) return;
    og2_prep = 1;
    og2_rclip();   /* citace klipu (jen RAM) */
    if (!og2_on) { og2_rc[OG5_ACT] |= 0x100u; return; }
    {   const uint32_t p = og2_per;
        og2_rc[OG5_C4SES] = og2_c4s;
        const uint32_t p74 = (og2_k == 1u && p >= OG5_PMINC && p < OG5_PMIN) ? 1u : 0u, c74 = (p74 && og2_c4s == 0u && e3_done >= OG5_C4N) ? 1u : 0u;   /* FX679: 7.4 za REC jen Centre */
        const uint32_t pok = (og2_k == 1u && ((p >= OG5_PMIN && p <= OG5_PMAX) || c74)) || (og2_k == 2u && p >= OG5_PMIN_AF && p <= OG5_PMAX_AF);   /* FX677: + 5.7K 1.53 15 fps */
        if (pok && og2_st == OG2_ON && r4b_sem) {   /* OG5: sezeni drzet pres REC */
            const int o = cli(); r4b_pend = 0; r4b_wait = 0; og2_skipn = 0; og2_cpend = 0; og2_fpend = 0; og2_done = 0; og2_slr = 0; og2_rdrun = 0; og2_c4k = 0;
            if (c74) { og2_pvs = og2_pv; og2_pv = 2u; }   /* FX679: za REC 7.4 Centre (RD deskriptor z og2_pv kazdy snimek); po klipu zpet */
            sei(o);
            og2_rc[OG5_ACT] = 1u | ((og2_pv & 0xFu) << 4) | (c74 ? 0x1000u : 0u); og2_rc[OG5_PER] = p;
            og2_rec = 1u;
            return;
        }
        og2_rc[OG5_ACT] = 0x200u | ((og2_k != 1u && og2_k != 2u) ? 2u : 0u) | (og2_st != OG2_ON ? 4u : 0u) | (!pok && !p74 ? 8u : 0u) | (p74 && !c74 ? 0x10u : 0u);   /* FX679: 0x10 7.4 bez nahledu (ch4 pri STOP / malo snimku) */
    }
    og2_why |= 8192u; og2_tsr = (uint32_t)get_ms_clock(); if (e3_left > 1u) e3_left = 1u; og2_st = OG2_STOP;
    const uint32_t t0 = (uint32_t)get_ms_clock();
    while (og2_on && !(e2_state == 3u && !e3_left) && (uint32_t)get_ms_clock() - t0 < 500u && !fx_pwr_ev) msleep(20);   /* hak STOP dobehne snimek (OG 135 ms, AF 67 ms) */
}
/* ═══ OGT1 (FX672, 17.11.2026, memory research_2026_11_17_74fps/SYNTEZA.md) — 5.8K 7.4 fps: PASIVNI OSA SNIMKU STOP → slurp → RD → ISR ch4 → STOP ═══
 * [M FX668] 7.4 s OG2: ch4 pri STOP bezi 81/89, zivost RAW 47/115, mozaika (5 / 6 fps 0); [M FX666] REC 7.4 bez OG2: ch4 pri STOP stoji 90/90.
 * Hypoteza H1 (vzor 3.5K FX209/FX212, UHD U1, 3.3K 16:9 FX241): okno HEAD3 → dalsi proud jen 109 r. × 33 us = 3,6 ms; slurp ML (vsync az PO Canon ReadOutDone,
 * s haky OG2 pozdeji) prijde po startu proudu ⇒ ch4 prijde o zacatek ⇒ snimek nedopsany / posunuty + ML prezbroji ZIVY ch4 (typ B FX59; v OG zadny abort).
 * Zaznam snimku = interval STOP k → STOP k+1 (= snimek, ktery ch4 zacne psat po STOP k): slurp (cas, ch4 zivy?), RD start / konec (radky noveho snimku v ch4),
 * ISR dokonceni ch4 (nas complete CBR misto prazdneho edmac_slurp_complete_cbr ML; jen pres ES branu slurpu, es_ok), stav ch4 v STOP k+1.
 * Odvozeno: start proudu = ISR − H · t_r (t_r = (A + 1) / 24 MHz z 6008), rezerva slurpu = start proudu − slurp. RAW kontrola (rl_task 5×/s): 1. svetly radek nad
 * aktivni oblasti (r. 60) v poslednim dopsanem bufferu (posun nahoru o k r. = chybi zacatek snimku; OB mimo cernou = bajtovy posun).
 * Jen RAM + cteni ch4 C0F04400/08 (mimo zamcene bloky) + necachovane cteni RAW. Hradlo FX679: debug kit (lvfix_dbgkit) a 5.8K (og2_mode 1, LV ds 1); PROD nic.
 * Vysledek FX676 [M]: 7.4 HEAD3 0xF92 slurp 3,1–3,7 ms vs proud 3,0–3,4 ms ⇒ ch4 bez zacatku / zaseknuty (i pres restart LV a zmenu fps, jen vypnuti);
 * HEAD3 0xF5D proud 4,46–4,83 ms, rezerva min +1,24 ms, dopsano 256/256 (OG2 Full) a 45/45 (REC).
 * Po vypinaci nic. Radky „OGT1“ do BOOTFIX po oknech (zmena kontextu / OGT_WN snimku / konec klipu), max OGT_NLOG; za REC a klipu nic nepise (jako og2_put). */
#define OGT_NLOG 100u   /* radku OGT1 na zapnuti */
#define OGT_WN   150u   /* snimku na okno (7.4 fps 20 s, 6 fps 25 s, 5 fps 30 s); za REC okno az do konce klipu */
#define OGT_WMIN 8u     /* kratsi okno (prechod) se zahodi */
#define OGT_RN   12u    /* posledni snimky okna do radku „kruh“ (jen okno s vadnym snimkem) */
#define OGT_PQ   4u     /* fronta uzavrenych oken k zapisu (okno pred REC se zapise az po STOPPED ⇒ okno klipu nesmi propadnout) */
typedef struct { uint16_t sl, slr, rd, rdr, re, rer, is, c4, fl; } ogt_f;   /* casy 10 us od STOP (0 = nebylo); radky ch4 (0xFFFF ch4 stoji, 0xFFFE mimo cil);
                                                                           * slr 0 = ch4 pri slurpu stal, 1 + radky = zivy; fl 1 2. slurp, 2 2. ISR, 4 RD pred slurpem */
typedef struct {
    uint32_t ctx, t0, dur, n, fps, b, h3, og, rec, menu;
    uint32_t okn, oks, okmin, okmax, okni;           /* dopsane (ch4 v dalsim STOP stoji): slurp po STOP soucet / min / max us; dopsane bez ISR v intervalu */
    uint32_t bdn, bds, bdmin, bdmax;                 /* nedopsane s cistym startem (ch4 pri slurpu stal) */
    uint32_t bln, live, c4out, nsl0, nsl2, mmin, mmax;   /* nedopsane po zivem prezbrojeni; ch4 zivy pri slurpu; ch4 mimo cil; bez slurpu; 2 slurpy; chybejicich radku */
    uint32_t slh[8];
    uint32_t nis, nisl, rimin, rimax; int32_t tsmin, tsmax, mgmin; uint32_t mgneg;
    uint32_t nrd, rdmin, rdmax, rdidle, rdwait, rdflow, rdbef, remin, remax, rermax;
    uint32_t chk, chkd, chko, bh[8];
    ogt_f r[OGT_RN]; uint32_t rn;
} ogt_w;
static ogt_w ogt_W, ogt_P[OGT_PQ];
static volatile ogt_f ogt_cur;
static volatile uint32_t ogt_ts = 0, ogt_dst = 0, ogt_dprev = 0, ogt_pqw = 0, ogt_pqr = 0, ogt_drop = 0, ogt_nlog = 0, ogt_nw = 0, ogt_tk = 0;
static uint32_t ogt_pitch = 10388u, ogt_h = 3930u, ogt_tl = 3300u, ogt_tfr = 129690u;   /* roztec B, radku RAW, radek senzoru 0,01 us, H · t_r us */
static char ogt_b[800];
static inline uint16_t ogt_t10(uint32_t d) { d /= 10u; return (uint16_t)(d > 65535u ? 65535u : d ? d : 1u); }
static inline uint32_t ogt_rows(uint32_t p, uint32_t d) { if (!d || p < d) return 0xFFFEu; const uint32_t r = (p - d) / ogt_pitch; return r > 0xFFFDu ? 0xFFFEu : r; }
static void ogt_fin(const volatile ogt_f *f, uint32_t per)   /* STOP (pod cli): snimek intervalu do okna */
{
    ogt_w *w = &ogt_W;
    const uint32_t sl = f->sl ? 10u * f->sl : 0u, inc = (f->c4 != 0xFFFFu) ? 1u : 0u;   /* ch4 v tomto STOP jeste bezi = snimek nedopsany */
    w->n++;
    if (!sl) w->nsl0++;
    if (f->fl & 1u) w->nsl2++;
    if (f->slr) w->live++;
    if (!inc) { w->okn++; if (sl) { w->oks += sl; if (sl < w->okmin) w->okmin = sl; if (sl > w->okmax) w->okmax = sl; } }
    else if (!f->slr) { w->bdn++; if (sl) { w->bds += sl; if (sl < w->bdmin) w->bdmin = sl; if (sl > w->bdmax) w->bdmax = sl; } }
    else w->bln++;
    if (inc) { if (f->c4 >= 0xFFFEu) w->c4out++; else { const uint32_t m = (f->c4 < ogt_h) ? ogt_h - f->c4 : 0u; if (m < w->mmin) w->mmin = m; if (m > w->mmax) w->mmax = m; } }
    if (sl) w->slh[sl < 2000u ? 0u : sl >= 5000u ? 7u : 1u + (sl - 2000u) / 500u]++;
    uint32_t isok = 0;
    if (f->is) {
        const uint32_t is = 10u * f->is;
        if (is < ogt_tfr / 2u) w->nisl++;   /* ISR brzy po STOP = dokonceni predchoziho (pozdniho / zivym prezbrojenim zkraceneho) prenosu */
        else {
            isok = 1u; w->nis++;
            const int32_t ts = (int32_t)is - (int32_t)ogt_tfr;   /* start proudu po STOP (us), plati pro snimek zbrojeny pred proudem */
            if (ts < w->tsmin) w->tsmin = ts;
            if (ts > w->tsmax) w->tsmax = ts;
            const uint32_t ri = per > is ? per - is : 0u; if (ri < w->rimin) w->rimin = ri; if (ri > w->rimax) w->rimax = ri;
            if (sl) { const int32_t mg = ts - (int32_t)sl; if (mg < w->mgmin) w->mgmin = mg; if (mg < 0) w->mgneg++; }
        }
    }
    if (!inc && !isok) w->okni++;
    if (f->rd) { const uint32_t rd = 10u * f->rd; w->nrd++; if (rd < w->rdmin) w->rdmin = rd; if (rd > w->rdmax) w->rdmax = rd;
        if (f->rdr == 0xFFFFu) w->rdidle++; else if (!f->rdr) w->rdwait++; else w->rdflow++;
        if (f->fl & 4u) w->rdbef++; }
    if (f->re) { const uint32_t re = 10u * f->re; if (re < w->remin) w->remin = re; if (re > w->remax) w->remax = re; if (f->rer < 0xFFFEu && f->rer > w->rermax) w->rermax = f->rer; }
    w->r[w->rn % OGT_RN] = *(const ogt_f *)f; w->rn++;
}
static void ogt_stop(void)   /* nativni STOP list x1 (sw_stop_wait, 1. akce): uzavrit snimek intervalu, zalozit dalsi */
{
    if (fx_pwr_ev) return;   /* pravidlo 1 */
    const uint32_t t = (uint32_t)get_us_clock(), run = MEM(0xC0F04400u) & 1u, p = MEM(0xC0F04408u) & 0x1FFFFFFFu;
    const int o = cli();
    if (ogt_ts) { ogt_cur.c4 = run ? (uint16_t)ogt_rows(p, ogt_dst) : 0xFFFFu; ogt_fin(&ogt_cur, t - ogt_ts); }
    memset((void *)&ogt_cur, 0, sizeof(ogt_cur));
    ogt_ts = t;
    sei(o);
}
static void ogt_slurp(uint32_t dst)   /* slr_hook (uloha vsync, PRED prezbrojenim ch4 ML): cas + ch4 zivy? (= predchozi snimek nedopsany) */
{
    if (fx_pwr_ev || !ogt_ts) return;
    const uint32_t t = (uint32_t)get_us_clock(), run = MEM(0xC0F04400u) & 1u, p = MEM(0xC0F04408u) & 0x1FFFFFFFu;
    if (!ogt_cur.sl) {
        ogt_cur.sl = ogt_t10(t - ogt_ts);
        if (run) { const uint32_t r = ogt_rows(p, ogt_dst); ogt_cur.slr = (uint16_t)(r >= 0xFFFDu ? 0xFFFFu : r + 1u); }
    } else ogt_cur.fl |= 1u;
    ogt_dprev = ogt_dst; ogt_dst = dst & 0x1FFFFFFFu;
}
static void ogt_rd(uint32_t end)   /* e11_go (start RD) / e2_rd_done (konec RD, ISR): jen sezeni OG2 — kolik radku noveho snimku uz ch4 ma */
{
    if (!og2_on || fx_pwr_ev || !ogt_ts) return;
    const uint32_t t = (uint32_t)get_us_clock(), run = MEM(0xC0F04400u) & 1u, p = MEM(0xC0F04408u) & 0x1FFFFFFFu;
    const uint16_t r = run ? (uint16_t)ogt_rows(p, ogt_dst) : 0xFFFFu;
    if (!end) { if (!ogt_cur.rd) { ogt_cur.rd = ogt_t10(t - ogt_ts); ogt_cur.rdr = r; if (!ogt_cur.sl) ogt_cur.fl |= 4u; } }
    else if (!ogt_cur.re) { ogt_cur.re = ogt_t10(t - ogt_ts); ogt_cur.rer = r; }
}
static void ogt_cbr(void *ctx)   /* ISR dokonceni ch4 (WriteDMACInterrupt) — misto prazdneho edmac_slurp_complete_cbr ML; jen cas */
{
    (void)ctx;
    if (!ogt_on || fx_pwr_ev || !ogt_ts) return;
    const uint32_t d = (uint32_t)get_us_clock() - ogt_ts;
    if (!ogt_cur.is) ogt_cur.is = ogt_t10(d); else ogt_cur.fl |= 2u;
}
static void ogt_regcbr(void) { if (!es2_act && !fx_pwr_ev) RegisterEDmacCompleteCBR(4u, ogt_cbr, 0); }   /* es_gate po slurpu ML (ML registruje svuj prazdny CBR pri kazdem slurpu) */
static void ogt_wopen(uint32_t now, uint32_t ctx, uint32_t b, uint32_t h3)   /* rl_task: nove okno */
{
    const uint32_t fps = (uint32_t)fps_get_current_x1000(), og = (og2_on ? 1u : 0u) | ((og2_pv & 0xFu) << 4), rec = RECORDING ? 1u : 0u, menu = gui_menu_shown() ? 1u : 0u;
    const int o = cli();
    memset(&ogt_W, 0, sizeof(ogt_W));
    ogt_W.ctx = ctx; ogt_W.t0 = now | 1u; ogt_W.fps = fps; ogt_W.b = b; ogt_W.h3 = h3; ogt_W.og = og; ogt_W.rec = rec; ogt_W.menu = menu;
    ogt_W.okmin = ogt_W.bdmin = ogt_W.mmin = ogt_W.rimin = ogt_W.rdmin = ogt_W.remin = 0xFFFFFFFFu;
    ogt_W.tsmin = ogt_W.mgmin = 0x7FFFFFFF; ogt_W.tsmax = -0x7FFFFFFF;
    sei(o);
}
static void ogt_wclose(uint32_t now)   /* rl_task: okno do fronty zapisu (OGT_PQ; plna ⇒ zahodit + citac) */
{
    const int o = cli();
    if (ogt_W.n >= OGT_WMIN) {
        if (ogt_pqw - ogt_pqr < OGT_PQ) { ogt_w *q = &ogt_P[ogt_pqw % OGT_PQ]; memcpy(q, &ogt_W, sizeof(*q)); q->dur = now - ogt_W.t0; ogt_pqw++; }
        else ogt_drop++;
    }
    ogt_W.n = 0;
    sei(o);
}
static int ogt_rmean(void *p, int y, int x0, int x1, int dx) { int s = 0, n = 0; for (int x = x0; x < x1; x += dx) { s += raw_get_pixel_ex(p, x, y); n++; } return n ? s / n : 0; }
static void ogt_chk(void)   /* rl_task: RAW posledniho dopsaneho snimku — 1. svetly radek nad aktivni oblasti (aktivni od r. 60 [K crop_rec skip_top]) */
{
    uint32_t a; { const int o = cli(); a = ogt_cur.sl ? ogt_dprev : ogt_dst; sei(o); }
    if (!a || raw_info.width != 5936 || raw_info.height != 3930 || raw_info.pitch != 10388) return;
    void *p = (void *)((a & 0x1FFFFFFFu) | 0x40000000u);   /* necachovany alias (psal DMA) */
    ogt_W.chk++;
    int ob = 0; for (int y = 1000; y <= 3000; y += 1000) ob += ogt_rmean(p, y, 24, 121, 16);
    ob /= 3;   /* levy OB (sl. 0..137) */
    if (ob < 1500 || ob > 2700) { ogt_W.chko++; return; }   /* OB neni cerna ⇒ bajtovy posun / smeti */
    const int img = ogt_rmean(p, 66, 400, 5601, 400);
    if (img - ob < 96) { ogt_W.chkd++; return; }   /* tma nahore ⇒ nerozhodne */
    const int thr = ob + (img - ob) / 2;
    int y0 = -1;
    for (int y = 0; y < 40 && y0 < 0; y += 4) if (ogt_rmean(p, y, 400, 5601, 400) > thr) y0 = y;
    for (int y = 40; y < 79 && y0 < 0; y++) if (ogt_rmean(p, y, 400, 5601, 400) > thr) y0 = y;
    ogt_W.bh[y0 < 0 ? 7 : y0 == 0 ? 0 : y0 < 40 ? 1 : y0 < 56 ? 2 : y0 < 59 ? 3 : y0 < 62 ? 4 : y0 < 65 ? 5 : 6]++;
}
static void ogt_flush(uint32_t now)   /* rl_task: nejstarsi okno z fronty → BOOTFIX (1 okno na tik; jako og2_put: ne za REC / klipu, ne po vypinaci) */
{
    if (ogt_pqr == ogt_pqw || ogt_nlog >= OGT_NLOG || RECORDING || og2_rec || og2_prep || fx_pwr_ev || !fio_ok()) return;
    const ogt_w *w = &ogt_P[ogt_pqr % OGT_PQ];
    FILE *f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT"); if (!f) return;
    const int id = (int)ogt_nw;
    snprintf(ogt_b, sizeof(ogt_b), "t=%d OGT1 #%d (%s) | fps %d B %x HEAD3 %x | es %d radek %d (us x100) H %d H*t %d us | OG2 %d pv %d REC %d menu %d | snimku %d za %d ms\n",
             (int)now, id, LVFIX_BUILD, (int)w->fps, (unsigned)w->b, (unsigned)w->h3, (int)es_ok, (int)ogt_tl, (int)ogt_h, (int)ogt_tfr,
             (int)(w->og & 1u), (int)(w->og >> 4), (int)w->rec, (int)w->menu, (int)w->n, (int)w->dur);   /* 16 konverzi */
    FIO_WriteFile(f, ogt_b, strlen(ogt_b)); ogt_nlog++;
    snprintf(ogt_b, sizeof(ogt_b), "t=%d OGT1 #%d ch4: dopsanych %d (slurp po STOP %d..%d prum %d us, bez ISR %d) | nedopsanych: cisty start %d (slurp %d..%d prum %d us) + po zivem prezbrojeni %d | ch4 zivy pri slurpu %d, mimo cil %d | bez slurpu %d, 2 slurpy %d | chybi radku %d..%d\n",
             (int)now, id, (int)w->okn, w->okmin == 0xFFFFFFFFu ? -1 : (int)w->okmin, (int)w->okmax, w->okn ? (int)(w->oks / w->okn) : -1, (int)w->okni,
             (int)w->bdn, w->bdmin == 0xFFFFFFFFu ? -1 : (int)w->bdmin, (int)w->bdmax, w->bdn ? (int)(w->bds / w->bdn) : -1, (int)w->bln,
             (int)w->live, (int)w->c4out, (int)w->nsl0, (int)w->nsl2, w->mmin == 0xFFFFFFFFu ? -1 : (int)w->mmin, (int)w->mmax);   /* 18 konverzi */
    FIO_WriteFile(f, ogt_b, strlen(ogt_b)); ogt_nlog++;
    snprintf(ogt_b, sizeof(ogt_b), "t=%d OGT1 #%d osa: slurp po STOP <2 %d <2,5 %d <3 %d <3,5 %d <4 %d <4,5 %d <5 %d >=5 %d ms | ISR ch4 %d (brzy po STOP %d), ISR->STOP %d..%d us | start proudu po STOP %d..%d us, rezerva slurpu min %d us, zapornych %d\n",
             (int)now, id, (int)w->slh[0], (int)w->slh[1], (int)w->slh[2], (int)w->slh[3], (int)w->slh[4], (int)w->slh[5], (int)w->slh[6], (int)w->slh[7],
             (int)w->nis, (int)w->nisl, w->rimin == 0xFFFFFFFFu ? -1 : (int)w->rimin, (int)w->rimax, w->nis ? (int)w->tsmin : -1, w->nis ? (int)w->tsmax : -1,
             w->mgmin == 0x7FFFFFFF ? -1 : (int)w->mgmin, (int)w->mgneg);   /* 18 konverzi */
    FIO_WriteFile(f, ogt_b, strlen(ogt_b)); ogt_nlog++;
    snprintf(ogt_b, sizeof(ogt_b), "t=%d OGT1 #%d RD %d: start po STOP %d..%d us (ch4 stoji %d, zbrojen bez dat %d, tece %d; RD pred slurpem %d), konec %d..%d us, radku ch4 pri konci RD max %d\n",
             (int)now, id, (int)w->nrd, w->rdmin == 0xFFFFFFFFu ? -1 : (int)w->rdmin, (int)w->rdmax, (int)w->rdidle, (int)w->rdwait, (int)w->rdflow, (int)w->rdbef,
             w->remin == 0xFFFFFFFFu ? -1 : (int)w->remin, (int)w->remax, (int)w->rermax);   /* 12 konverzi */
    FIO_WriteFile(f, ogt_b, strlen(ogt_b)); ogt_nlog++;
    snprintf(ogt_b, sizeof(ogt_b), "t=%d OGT1 #%d RAW: vzorku %d tma %d OB mimo %d | 1. svetly r. (aktivni od 60): 0: %d, 1-39: %d, 40-55: %d, 56-58: %d, 59-61: %d, 62-64: %d, 65-78: %d, zadny: %d | zahozeno oken %d\n",
             (int)now, id, (int)w->chk, (int)w->chkd, (int)w->chko, (int)w->bh[0], (int)w->bh[1], (int)w->bh[2], (int)w->bh[3], (int)w->bh[4], (int)w->bh[5], (int)w->bh[6], (int)w->bh[7],
             (int)ogt_drop);   /* 14 konverzi */
    FIO_WriteFile(f, ogt_b, strlen(ogt_b)); ogt_nlog++;
    if (w->bdn || w->bln || w->c4out || w->live || w->nsl0 > 1u || w->nisl) {   /* kruh jen pro okno s vadnym snimkem */
        const uint32_t k = w->rn < OGT_RN ? w->rn : OGT_RN;
        int n = snprintf(ogt_b, sizeof(ogt_b), "t=%d OGT1 #%d kruh %d sn. [sl slr rd rdr re rer is c4 fl; cas 10 us od STOP, radky 65535 = ch4 stoji, 65534 mimo cil]:", (int)now, id, (int)k);
        for (uint32_t i = 0; i < k && n < (int)sizeof(ogt_b) - 64; i++) {
            const ogt_f *q = &w->r[(w->rn - k + i) % OGT_RN];
            n += snprintf(ogt_b + n, sizeof(ogt_b) - n, " %d/%d/%d/%d/%d/%d/%d/%d/%x", (int)q->sl, (int)q->slr, (int)q->rd, (int)q->rdr, (int)q->re, (int)q->rer, (int)q->is, (int)q->c4, (unsigned)q->fl);
        }
        if (n < (int)sizeof(ogt_b) - 1) { ogt_b[n++] = '\n'; ogt_b[n] = 0; }
        FIO_WriteFile(f, ogt_b, strlen(ogt_b)); ogt_nlog++;
    }
    FIO_CloseFile(f);
    ogt_pqr++;
}
static void ogt_tick(uint32_t now)   /* rl_task 10×/s (m0_tick): hradlo, okna, RAW kontrola, zapis */
{
    if (fx_pwr_ev) return;   /* pravidlo 1 */
    const uint32_t on = (lvfix_dbgkit && lv && !LV_PAUSED && lv_dispsize == 1 && og2_mode() == 1u) ? 1u : 0u;   /* FX679: jen debug kit */
    if (!on) { if (ogt_on) { ogt_on = 0; ogt_wclose(now); } ogt_flush(now); return; }
    const uint32_t b = (uint32_t)shamem_read(0xC0F06014u), h3 = (uint32_t)shamem_read(0xC0F0713Cu);
    const uint32_t ctx = (b & 0xFFFFu) ^ ((h3 & 0xFFFu) << 16) ^ (og2_on ? 1u << 28 : 0u) ^ ((og2_pv & 3u) << 29) ^ (RECORDING ? 1u << 31 : 0u)
                       ^ (gui_menu_shown() ? 1u << 27 : 0u);
    if (!ogt_on) {   /* zapnuti: geometrie a radek senzoru, novy zaznam */
        ogt_pitch = raw_info.pitch > 0 ? (uint32_t)raw_info.pitch : 10388u; ogt_h = raw_info.height > 0 ? (uint32_t)raw_info.height : 3930u;
        ogt_tl = ((((uint32_t)shamem_read(0xC0F06008u) & 0xFFFFu) + 1u) * 100u) / 24u;   /* 0,01 us: (A + 1) / 24 MHz [K crop_rec 0x317 ⇒ 3300] */
        ogt_tfr = ogt_h * ogt_tl / 100u;
        { const int o = cli(); ogt_ts = 0; memset((void *)&ogt_cur, 0, sizeof(ogt_cur)); ogt_dst = ogt_dprev = (uint32_t)raw_info.buffer & 0x1FFFFFFFu; sei(o); }
        ogt_nw++; ogt_wopen(now, ctx, b, h3); ogt_on = 1u;
    } else if (ctx != ogt_W.ctx || (ogt_W.n >= OGT_WN && !RECORDING)) { ogt_wclose(now); ogt_nw++; ogt_wopen(now, ctx, b, h3); }
    if (!(ogt_tk++ & 1u)) ogt_chk();   /* 5×/s */
    ogt_flush(now);
}
