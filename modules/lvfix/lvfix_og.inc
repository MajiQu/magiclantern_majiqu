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
static volatile uint32_t og2_prep = 0;   /* PREPARING..STOPPED klipu (r0_rec_cbr) */
static char og2_b[512];
/* OGC1 (17.11., user „5.8K zkus jeste rozjet — ruzovy tint“): pasivni recon barvy nahledu OG2 [TEST_V10 C 04.11. M: kazdy nahled OG2 ruzovy, RAW klipu bez ruzove].
 * Hypoteza [O]: v 5.8K / 5.7K 1.53 Canon (mysli si 1080p 3x3) odvodi vstupy Shreku / SSLT (OBWB cerna + WB, kanalove zisky) z rozbiteho proudu ⇒ nase
 * cesta z RAM (nativni develop) je zdedi ⇒ nadech. Zadny zapis: jen stin (shamem_read) 8 registru v nativu 1080p (reference, 1× za s) a pri OG2 ON. */
static const uint32_t og2_creg[8] = { 0xC0F3803Cu, 0xC0F38040u, 0xC0F38048u, 0xC0F3804Cu, 0xC0F4273Cu, 0xC0F42740u, 0xC0F42744u, 0xC0F42748u };
static uint32_t og2_ref[8], og2_ref_t = 0, og2_ref_n = 0;
static void og2_cread(uint32_t *v) { for (int i = 0; i < 8; i++) v[i] = (uint32_t)shamem_read(og2_creg[i]); }
static void og2_put(const char *b)   /* 1 radek do BOOTFIX (fio_ok); ne za REC, ne po vypinaci */
{
    if (og2_nlog >= OG2_NLOG || RECORDING || fx_pwr_ev || !fio_ok()) return;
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
static uint32_t og2_why_now(const uint8_t *src)   /* proc nahled nesmi bezet (bity jako a1a_why: 1 menu, 2 crop_rec hold, 4 klavesa, 8 rezim, 16 tester, 32 prehravac, 64 LV, 128 REC, 8192 PREPARING) */
{
    uint32_t w = 0;
    if (gui_menu_shown()) w |= 1u;
    if (&crop_a1_hold && crop_a1_hold) w |= 2u;
    if (og2_kreq) w |= 4u;
    if (!og2_req() || !is_movie_mode() || og2_mode() != og2_k || !raw_info.buffer || (const uint8_t *)raw_info.buffer != src) w |= 8u;   /* OG3: paka nebo Crop mood */
    if (a1e_on) w |= 16u;
    if (ps.on) w |= 32u;
    if (!lv || LV_PAUSED || lv_dispsize != 1) w |= 64u;
    if (RECORDING) w |= 128u;
    if (og2_prep || r0_hold) w |= 8192u;
    return w;
}
static void og2_clear_tail(void)   /* AF: radky RAW za koncem snimku (3822..4024), ktere RD cte pro spodnich ~36 r. okna ⇒ nuly (= cerna) misto stareho obsahu SRM */
{
    const uint32_t b = (uint32_t)raw_info.buffer & 0x1FFFFFFFu;
    if (!b || (b - 0x0D31A000u) < 0x00CE6000u) return;   /* jen vlastni SRM alokace raw.c (0x2727000 B), nikdy vychozi buffer Canonu */
    memset((void *)(0x40000000u | (b + 3822u * 3640u)), 0, (4025u - 3822u) * 3640u);   /* 739 K z 41 MB alokace */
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
    og2_rdok = 0; og2_rdbad = 0; og2_rdab0 = e2_rdab; og2_hn = 0; og2_hchg = 0;
    og2_h0 = cz0_hash(0x40000000u | ((uint32_t)src & 0x1FFFFFFFu), (uint32_t)raw_info.pitch * (uint32_t)raw_info.height);
    RegisterEDmacCompleteCBR(E18_CH, e2_rd_done, 0);
    e2_rows_i = 0; e3_done = 0; d4_n = 0; d4_ply0 = ply_calls; e3_rdmin = 0xFFFFFFFFu; e3_rdmax = 0; hd_max = 0;
    if (&crop_a1_live) crop_a1_live = 1;   /* crop_rec pred restartem LV / zoomem ceka (cm_a1_off <= 400 ms) */
    og2_t0 = now; og2_logon = 0; og2_nses++;
    e3_left = 0x7FFFFFFFu; e2_arm = 1;   /* nekonecny proud; e6_sslt_stop: 1. snimek e6_rewind (cisty zacatek) */
    return 1;
}
static void og2_end(uint32_t now, uint32_t kill)   /* uklid z ulohy po dobehnuti (e2_finish v haku STOP) nebo po KILL — BEZ reinit LV (jako a1e_end, H_NOREINIT) */
{
    UnregisterEDmacCompleteCBR(E18_CH); e38_cont = 0;
    e2_state = 0; e2_arm = 0; e39_buf = 0; e6_bounce_req = 0; pf_have = 0; ser_fl = 0; ser_xreg = 0; ser_xl = 0; e12_n = 0; e12_sub = 0; cap_have = 0;
    og2_on = 0; hg = &hg_13; ser_on = 0;
    if (&crop_a1_live) crop_a1_live = 0;
    const uint32_t dt = now - og2_t0 ? now - og2_t0 : 1u;
    snprintf(og2_b, sizeof(og2_b), "t=%d OG2 STOP #%d (%s) %s duvod %x%s | %d ms, snimku %d = %d sn/s x100 | RD %d..%d us, RD mimo RAM %d, RD bezel pri STOP %d | ch13 timeout %d/%d | ch4 bezel pri RD %d | rewind %d (selhalo %d) | zivost RAW %d/%d vzorku | e12 sub %d skip %d | og2_en %d r0 %d c0 %d | CFA1 radek +%d snimku s posunem %d\n",
             (int)now, (int)og2_nses, LVFIX_BUILD, og2_k == 1u ? "OPEN-GATE" : "ANAM-FULLRES", (unsigned)og2_why, kill ? " KILL" : "", (int)dt, (int)e3_done, (int)((uint64_t)e3_done * 100000u / dt),
             e3_rdmin == 0xFFFFFFFFu ? -1 : (int)e3_rdmin, (int)e3_rdmax, (int)og2_rdbad, (int)(e2_rdab - og2_rdab0), (int)e11_to, (int)(e11_ok + e11_to), (int)ser_ch4_seen,
             (int)e6_rw, (int)e6_rw_fail, (int)og2_hchg, (int)og2_hn, (int)e12_sub, (int)a1f_e12skip, (int)og2_pv, (int)og2_r0, (int)og2_c0, (int)og2_dr, (int)og2_drn);   /* OG3: og2_en ⇒ efektivni pozadavek sezeni; CFA1 */
    og2_put(og2_b);
    og2_kreq = 0;
}
static uint32_t og2_ng_t = 0, og2_ng_done = 0;
static void og2_nogeo(uint32_t now, uint32_t k)   /* OG3: Crop mood 5.8K / 5.7K 1.53 chce nahled, ale RAW neni (RAW video OFF) nebo ma jinou geometrii ⇒ po 4 s 1× na start LV hlaska + radek BOOTFIX */
{
    const int cpi = &crop_preset_index ? crop_preset_index : -1;
    if (!lv || LV_PAUSED) { og2_ng_t = 0; og2_ng_done = 0; return; }
    if (k || og2_ng_done || !og2_req() || (cpi != 12 && cpi != 13) || lv_dispsize != 1 || RECORDING || gui_menu_shown() || !is_movie_mode()) { og2_ng_t = 0; return; }
    if (!og2_ng_t) { og2_ng_t = now | 1u; return; }
    if ((int32_t)(now - og2_ng_t) < 4000) return;
    og2_ng_done = 1;
    NotifyBox(5000, "%s", !raw_info.buffer ? "Full-res preview needs Movie > RAW video ON - Canon preview" : "Full-res preview: unexpected RAW size - Canon preview (log)");
    snprintf(og2_b, sizeof(og2_b), "t=%d OG2 NELZE (%s) cpi %d pozadavek %d | 6804 %x | raw buf %x %dx%d pitch %d (ocekavano 5936x3930/10388 nebo 2080x3820/3640)\n",
             (int)now, LVFIX_BUILD, cpi, (int)og2_req(), (unsigned)shamem_read(0xC0F06804u), (unsigned)raw_info.buffer, (int)raw_info.width, (int)raw_info.height, (int)raw_info.pitch);
    og2_put(og2_b);
}
static void og2_tick(uint32_t now)   /* rl_task (m0_tick) 10×/s */
{
    if (fx_pwr_ev) return;   /* pravidlo 1 */
    if (og2_st == OG2_OFF || og2_st == OG2_FAULT) {
        if (og2_st == OG2_FAULT && (!lv || LV_PAUSED)) og2_st = OG2_OFF;   /* FAULT do dalsiho startu LV */
        const uint32_t k = og2_req() ? og2_mode() : 0u;   /* OG3: paka (Debug) nebo volba Crop mood 5.8K / 5.7K 1.53 */
        og2_nogeo(now, k);   /* OG3: jasna hlaska, kdyz nahled z RAM nemuze nabehnout */
        if (!k && lv && !LV_PAUSED && lv_dispsize == 1 && !RECORDING && (uint32_t)shamem_read(0xC0F06804u) == 0x0528011Bu && now - og2_ref_t >= 1000u) {   /* OGC1: reference nativ 1080p */
            og2_cread(og2_ref); og2_ref_t = now | 1u; og2_ref_n++; }
        if (og2_st == OG2_FAULT || !k || ser_on || og2_on) { og2_tc = 0; return; }
        og2_k = k;   /* og2_why_now porovnava rezim s og2_k */
        if (!raw_info.buffer) { og2_tc = 0; return; }
        if (og2_why_now((const uint8_t *)raw_info.buffer)) { og2_tc = 0; return; }
        if (!og2_tc) { og2_tc = now | 1u; return; }
        if ((int32_t)(now - og2_tc) < 1500) return;   /* 1,5 s klidu (LV ustalene, OG1 hotovo) */
        og2_tc = 0; og2_why = 0;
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
    const uint32_t lvok = (lv && !LV_PAUSED && lv_dispsize == 1 && !RECORDING) ? 1u : 0u;
    uint32_t kill = !lvok ? (RECORDING ? 128u : 64u) : (og2_st == OG2_STOP && now - og2_tsr > 1000u) ? 256u : (og2_st == OG2_ON && !e3_done && now - og2_t0 > 4000u) ? 512u : 0u;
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
        {   const uint32_t h = cz0_hash(0x40000000u | ((uint32_t)e39_buf & 0x1FFFFFFFu), og2_pitch * (uint32_t)raw_info.height);   /* zivost RAW (ch4 pise dal) */
            og2_hn++; if (h != og2_h0) og2_hchg++; og2_h0 = h; }
        if (!og2_logon && e3_done && now - og2_t0 > 2000u) {
            og2_logon = 1;
            snprintf(og2_b, sizeof(og2_b), "t=%d OG2 ON #%d (%s) %s | snimku %d za %d ms | RD %d..%d us | zdroj %x pitch %d r0 %d c0 %d | H %d (RD %d r.) | RD 30A0C %x 10 %x 14 %x 18 %x 1C %x 24 %x 28 %x | ch13 to %d/%d | ch4 pri RD %d | tail %d\n",
                     (int)now, (int)og2_nses, LVFIX_BUILD, og2_k == 1u ? "OPEN-GATE" : "ANAM-FULLRES", (int)e3_done, (int)(now - og2_t0), e3_rdmin == 0xFFFFFFFFu ? -1 : (int)e3_rdmin, (int)e3_rdmax,
                     (unsigned)e2_src, (int)og2_pitch, (int)og2_r0, (int)og2_c0, (int)PN_H(), (int)(PN_H() + 62u),
                     (unsigned)shamem_read(E18_BASE + 0x0Cu), (unsigned)shamem_read(E18_BASE + 0x10u), (unsigned)shamem_read(E18_BASE + 0x14u), (unsigned)shamem_read(E18_BASE + 0x18u),
                     (unsigned)shamem_read(E18_BASE + 0x1Cu), (unsigned)shamem_read(E18_BASE + 0x24u), (unsigned)shamem_read(E18_BASE + 0x28u), (int)e11_to, (int)(e11_ok + e11_to), (int)ser_ch4_seen, (int)og2_clr);
            og2_put(og2_b);
            {   uint32_t v[8]; og2_cread(v);   /* OGC1: barva (Shrek OBWB 3803C/40/48/4C, SSLT 4273C/40/44/48) — OG2 vs nativ 1080p */
                snprintf(og2_b, sizeof(og2_b), "t=%d OGC1 barva OG2 #%d %s | OBWB %x %x %x %x | SSLT %x %x %x %x | nativ ref (vzorku %d, pred %d ms) OBWB %x %x %x %x | SSLT %x %x %x %x | CFA1 radek +%d (snimku s posunem %d)\n",
                         (int)now, (int)og2_nses, og2_k == 1u ? "OPEN-GATE" : "ANAM-FULLRES", (unsigned)v[0], (unsigned)v[1], (unsigned)v[2], (unsigned)v[3], (unsigned)v[4], (unsigned)v[5], (unsigned)v[6], (unsigned)v[7],
                         (int)og2_ref_n, og2_ref_t ? (int)(now - og2_ref_t) : -1, (unsigned)og2_ref[0], (unsigned)og2_ref[1], (unsigned)og2_ref[2], (unsigned)og2_ref[3],
                         (unsigned)og2_ref[4], (unsigned)og2_ref[5], (unsigned)og2_ref[6], (unsigned)og2_ref[7], (int)og2_dr, (int)og2_drn);
                og2_put(og2_b); }
        }
    }
}
/* MLV_REC_EVENT_PREPARING (z r0_rec_cbr, uloha raw_rec_task): nahled dolu PRED raw_update_params / startem komprese (RD a TTL sdileji read conn 1) */
static void og2_rec_prep(uint32_t ev)
{
    if (ev & (1u << 3)) { og2_prep = 0; return; }   /* STOPPED */
    if (!(ev & (1u << 7))) return;
    og2_prep = 1;
    if (!og2_on) return;
    og2_why |= 8192u; og2_tsr = (uint32_t)get_ms_clock(); if (e3_left > 1u) e3_left = 1u; og2_st = OG2_STOP;
    const uint32_t t0 = (uint32_t)get_ms_clock();
    while (og2_on && !(e2_state == 3u && !e3_left) && (uint32_t)get_ms_clock() - t0 < 500u && !fx_pwr_ev) msleep(20);   /* hak STOP dobehne snimek (OG 135 ms, AF 67 ms) */
}
