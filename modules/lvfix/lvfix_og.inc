/* lvfix_og.inc - full-resolution preview from RAM for the open gate (Crop mood 5.8K) and anamorphic full-res (5.7K 1.53) modes.
 * Included by lvfix.c; the og2_tick state machine runs from rl_task (m0_tick) 10x/s.
 * Request og2_req() = the Crop mood selection via crop_mood_og(1) (1 Full = whole frame at 1/3,
 * 2 Centre = open gate centre 1:1 with a flat RD (anamorphic full-res: 2 = 1), 3 = forced off), latched per session in og2_pv.
 * Mechanism: the player HW path in native mode (LVM_NAT: TB port 2 -> IN-A, Canon native 1080p set; crop_rec FULLRES /
 * anamorph_fullres change only 6800/6804/timers/HEAD3/4, not 38xxx) with the live source raw_info.buffer (SRM), like a1 in x5
 * (SV_LIVE | SV_NO_CH4AB, endless stream, cleanup without LV reinit, H_NOREINIT). Row j of the IN-A input = RAW og2_r0 + 3j.
 * Open gate: 260 tiles of 14 B (8 px) with a 28 B (16 px) step = 1/3 horizontally, offset -518 B
 * (-296 px: native column 146 <-> RAW 138). Anamorphic full-res: full rows of 3640 B (= native 2080 px, 3-column binning), step 3.
 * Shrek native = H + 62 = 1350 rows.
 * Outside REC by default (during REC the RD and the compressor share read connection 1; the serialized REC mode is OG5 below);
 * PREPARING => finish the frame and STOP. Nothing after the power switch (fx_pwr_hook does api_hw_fast_stop).
 * Kit log lines OG2 ON (~2 s after start) and OG2 STOP (reason, counters), at most OG2_NLOG per power-on.
 * SPDX-License-Identifier: GPL-2.0-or-later */
enum { OG2_OFF = 0, OG2_ON = 1, OG2_STOP = 2, OG2_FAULT = 3 };
static uint32_t og2_st = OG2_OFF, og2_tc = 0, og2_t0 = 0, og2_tsr = 0, og2_why = 0, og2_nses = 0, og2_nfail = 0, og2_logon = 0;
static uint32_t og2_rdab0 = 0, og2_h0 = 0, og2_hn = 0, og2_hchg = 0, og2_clr = 0;
static volatile uint32_t og2_c4s = 0;   /* session STOPs with ch4 still running (frame unfinished at STOP, the slurp re-arms it live); also gates 7.4 fps in REC */
static volatile uint32_t og2_c4k = 0, og2_pvs = 0;   /* c4k: 7.4 fps guard (2x ch4 running at STOP in REC => no preview to clip end); pvs: request saved before REC */
static volatile uint32_t og2_prep = 0;   /* PREPARING..STOPPED of a clip (r0_rec_cbr) */
/* Fast restart after the ML menu: when the session ended only because of the ML menu (reason 1, possibly + 2 crop_rec hold) and
 * LV has not stopped or zoomed since (og2_lvg), with the same RAW buffer and 6804 (LV was not reconfigured), wait OG2_CALM_MENU
 * before the start instead of 1.5 s (which waits for LV and the RAW buffer to settle after LV start). Without it 5.8K showed
 * ~2 s of pink noise after closing the menu. A crop_rec hold (cm_lv_apply after the menu) still blocks the start (reason 2).
 * The MENU cover (lvfix_overlay.inc) hides the rest until the first frame. */
#define OG2_CALM_MENU 300
static uint32_t og2_fast = 0, og2_fbuf = 0, og2_f6804 = 0, og2_lvg = 0, og2_flvg = 0, og2_lastfast = 0, og2_nfast = 0;
static uint32_t og2_mode(void)   /* 1 = open gate, 2 = anamorphic full-res, 3 = 5.7K 2.46 test, 0 = other mode (RAW geometry and the 6804 shadow must match exactly) */
{
    const int cpi = &crop_preset_index ? crop_preset_index : -1;
    const uint32_t r6804 = (uint32_t)shamem_read(0xC0F06804u), w = (uint32_t)raw_info.width, h = (uint32_t)raw_info.height, p = (uint32_t)raw_info.pitch;
    if (cpi == 12 && r6804 == 0x0F5C02FEu && w == 5936u && h == 3930u && p == 10388u) return 1u;
    if (cpi == 13 && r6804 == 0x0EEE011Bu && w == 2080u && h == 3820u && p == 3640u) return 2u;
    if (cpi == 1 && RAM13 && r6804 == 0x0962011Bu && w == 2080u && h == 2400u && p == 3640u) return 3u;   /* 1x3 readout 2.46 23.976, Preview Full from RAM (live preview off) */
    return 0u;
}
/* MO1 (12.12.): the ML menu stopped the preview from RAM at once (next tick), while the menu draws a moment later => Canon's native
 * squeezed 1x3 / pink 5.8K image could show between the last RAM frame and the menu. The menu counts as a reason only after MO1_MS of
 * being shown (the menu is on the screen by then); a1 (1x1) does not stop under the ML menu at all. rl_task only (og2_tick). */
#define MO1_MS 400u
static uint32_t mo1_t = 0;
static int mo1_menu(void) { if (!gui_menu_shown()) { mo1_t = 0; return 0; } const uint32_t n = (uint32_t)get_ms_clock(); if (!mo1_t) mo1_t = n | 1u; return n - mo1_t >= MO1_MS; }
static uint32_t og2_why_now(const uint8_t *src)   /* why the preview must not run (bits as in a1a_why: 1 menu, 2 crop_rec hold, 4 key, 8 mode, 16 tester, 32 player,
                                                       * 64 LV, 128 REC, 8192 PREPARING, 0x4000 7.4 fps Centre guard during REC) */
{
    uint32_t w = 0;
    if (mo1_menu()) w |= 1u;   /* MO1 */
    if (&crop_a1_hold && crop_a1_hold) w |= 2u;
    if (og2_kreq) w |= 4u;
    if (!og2_req() || !is_movie_mode() || og2_mode() != og2_k || !raw_info.buffer || (!og2_rec && (const uint8_t *)raw_info.buffer != src)) w |= 8u;   /* request (og2_req) or Crop mood; during REC the source is the mlv_lite double buffer */
    if (a1e_on) w |= 16u;
    if (ps.on) w |= 32u;
    if (!lv || LV_PAUSED || lv_dispsize != 1) w |= 64u;
    if (RECORDING && !og2_rec) w |= 128u;   /* a running session is kept over REC (og2_rec only after og2_rec_prep); never start during REC */
    if ((og2_prep || r0_hold) && !og2_rec) w |= 8192u;
    if (og2_c4k) w |= 0x4000u;   /* during REC at 7.4 fps Centre: ch4 running at STOP twice => preview off until the end of the clip (recording has priority) */
    return w;
}
/* During REC mlv_lite alternates fullsize_buffers[0] (shoot / SRM) and raw_info.buffer; right after [0] lie the clip slots
 * (measured: "19MB after full-res buffer"), so the RD ANAM read the bottom ~34 IN-A rows of every other frame from slot data
 * (raw_info.buffer has its tail zeroed by og2_clear_tail => black), seen as ~3% white noise flicker at the bottom in 5.7K 1.53.
 * Export for mlv_lite setup_buffers: how many bytes from the start of the RAW buffer the RD ANAM reads (IN-A row j = RAW og2_r0 + 3j,
 * j < H + 62 = 1350, measured H 1288 / RD 1350 rows => last row 4024 => 4025 x pitch); mlv_lite keeps a zeroed reserve of this
 * length after the full-res buffer. 0 = not needed: other mode or preview from RAM not requested; open gate reads past the frame
 * end only rows outside the active image (active IN-A 28..1315 => RAW <= 3922 < 3930). Read-only. */
#define OG2_RDROWS 1350
uint32_t lvfix_og_rdspan(void)
{
    if (!og2_req()) return 0;
    if (og2_mode() == 3u) return (OG2_A3_LAST + 1u) * (uint32_t)raw_info.pitch;
    if (og2_mode() != 2u) return 0;
    const int32_t last = og2_r0 + 3 * (OG2_RDROWS - 1);
    return last > 0 ? (uint32_t)(last + 1) * (uint32_t)raw_info.pitch : 0u;
}
static void og_fill_black(uint8_t *p, uint32_t n)   /* n bytes from a RAW row start (pitch % 14 == 0) => packed 14-bit black 2047 (8 px = 14 B) */
{
    static const uint8_t pat[14] = { 0xFC, 0x1F, 0xF1, 0x7F, 0xC7, 0xFF, 0x1F, 0xFF, 0x7F, 0xFC, 0xFF, 0xF1, 0xFF, 0xC7 };   /* = lvplay raw_pack8(2047 x 8) */
    static uint8_t blk[1400]; static int ok = 0;
    if (!ok) { for (uint32_t o = 0; o < sizeof(blk); o += 14u) memcpy(blk + o, pat, 14); ok = 1; }
    for (uint32_t o = 0; o < n; o += sizeof(blk)) memcpy(p + o, blk, n - o < sizeof(blk) ? n - o : sizeof(blk));
}
static void og2_clear_tail(void)   /* anamorphic full-res: RAW rows past the frame end (up to 4024) read by RD for the bottom window rows => black 2047 */
{
    og2_t3ok = 0;
    const uint32_t b = (uint32_t)raw_info.buffer & 0x1FFFFFFFu;
    if (!b || (b - 0x0D31A000u) < 0x00CE6000u) return;   /* only our own SRM allocation from raw.c (0x2727000 B), never Canon's default buffer */
    og_fill_black((uint8_t *)(0x40000000u | (b + 3820u * 3640u)), (4025u - 3820u) * 3640u);   /* 746 kB of the 41 MB allocation; from row 3820 (= raw_info.height; ch4 writes rows 0..3819).
                                     * Black 2047, not 0: 0 is below black and the develop drew the bottom LCD rows (~470..479) sometimes black, sometimes
                                     * pink / grey (FX919 T2 263M: 5 snapshot rows Y 77 V +21; 05.12. / 07.12.); same class as lvplay PH4 / .THM staging */
    og2_clr++; og2_t3ok = 1u;   /* the centred shape reads its top band from here */
}
static void og2_clear_tail3(void)   /* 5.7K 2.46 test: RAW rows 2400..OG2_A3_LAST (read by the RD tail / the centred top band) => black 2047; only inside the
                                     * Canon default RAW buffer 0x0D31A000 + 13.5 MB (= raw.c DEFAULT_RAW_BUFFER_SIZE, the whole area belongs to the ML LV RAW buffer) */
{
    og2_t3ok = 0;
    const uint32_t b = (uint32_t)raw_info.buffer & 0x1FFFFFFFu, p = (uint32_t)raw_info.pitch, h = (uint32_t)raw_info.height, e = (OG2_A3_LAST + 1u) * p;
    if (b < 0x0D31A000u || b + e > 0x0E000000u || h >= OG2_A3_LAST) return;
    og_fill_black((uint8_t *)(0x40000000u | (b + h * p)), e - h * p);   /* 3.14 MB (rows 2400..3262) */
    og2_clr++; og2_t3ok = 1u;
}
static int og2_begin(uint32_t now, uint32_t k)   /* 1 = armed; -2 IN-A is not native 1080p, -3 no RAW */
{
    pn_80 = (uint32_t)shamem_read(0xC0F38080u); pn_88 = (uint32_t)shamem_read(0xC0F38088u); pn_90 = (uint32_t)shamem_read(0xC0F38090u); pn_94 = (uint32_t)shamem_read(0xC0F38094u);
    const uint32_t H = PN_H();
    if (H < 1000u || H > 1400u || (pn_80 >> 16) + 3u != H || (pn_80 & 0xFFFFu) != 2u || pn_90 != 0u) return -2;   /* relation differs from native (api_nat_enter) => do not touch LV */
    pn_nL = 0; pn_span = 0; pn_prev = pn_same = pn_chg = pn_eq = 0; pn_dn = 0; pn_learn = 0; pn_stuck = 0; pn_lo = 0;   /* no pyramid set substitution (native alternates the sets) */
    uint8_t *src = (uint8_t *)raw_info.buffer;
    if (!src) return -3;
    og2_k = k; og2_pitch = (uint32_t)raw_info.pitch; og2_pv = og2_req();   /* Full / Centre for the whole session */
    if (k == 2u) og2_clear_tail();
    if (k == 3u) og2_clear_tail3();
    og2_dbf = 0; og2_dbl = 0; og2_dbd = 0; og2_rdb = 0;   /* D2: the first frames into the LV buffer, fs0 validated by og2_db_tick */
    sp_cl = 0; ser_xreg = 0; ser_xl = 0; e13_saved = 0; e21_saved = 0; e3_p_saved = 0;
    e2_kick = 0; e12_sub = 0; e12_n = 0; e6_rw = 0; e6_rw_fail = 0; e42_msg = 0; a1f_e12skip = 0;
    hg = &hg_nat; hr_step = 1; og2_on = 1; ser_on = 1;   /* A1F() = x5a1_on || og2_on => no e38, no e7/e32 diagnostics, e12 from the 4th frame, no A->B copy, no B fall-through in TB */
    memset(jr_a, 0, sizeof(jr_a)); jr_n = 0; jr_full = 0;
    ser_fl = SV_NO_870 | SV_TB | SV_LIVE | SV_NO_CH4AB; ser_r38870 = 0; ser_r3887C = 0; ser_xreg = 0; ser_xval = 0; ser_xl = 0;
    ser_alt_sub = 0; ser_ch4_seen = 0; e38_ab = 0; e42_sub = 0; e42_msg = 0; e11_ok = 0; e11_to = 0; e12_sub = 0; e12_n = 0; e32_n = 0; cap_have = 0;
    e7_idx = -1; e38_cont = 0; e38_on = 0;
    e39_buf = src;
    og2_rdbad = 0; og2_rdab0 = e2_rdab; og2_hn = 0; og2_hchg = 0; og2_c4s = 0; og2_c4k = 0; og2_pvs = 0;
    og2_h0 = cz0_hash(0x40000000u | ((uint32_t)src & 0x1FFFFFFFu), (uint32_t)raw_info.pitch * (uint32_t)raw_info.height);
    RegisterEDmacCompleteCBR(E18_CH, e2_rd_done, 0);
    e2_rows_i = 0; e3_done = 0; d4_n = 0; d4_ply0 = ply_calls; e3_rdmin = 0xFFFFFFFFu; e3_rdmax = 0; hd_max = 0;
    if (&crop_a1_live) crop_a1_live = 1;   /* crop_rec waits before an LV restart / zoom (cm_a1_off <= 400 ms) */
    og2_t0 = now; og2_logon = 0; og2_nses++;
    og2_tst = 0; og2_per = 0;   /* period only from this session (other fps => other deadline); PREPARING before the 2nd STOP => no preview during REC */
    e3_left = 0x7FFFFFFFu; e2_arm = 1;   /* endless stream; e6_sslt_stop: 1st frame e6_rewind (clean start) */
    eh_off();
    return 1;
}
#define og2_log_stop(now, kill) DIAG_LOG(LVFIX_LOG_OG2 | (0 << 8), (now), (kill), 0)
static void og2_end(uint32_t now, uint32_t kill)   /* cleanup from the task after completion (e2_finish in the STOP hook) or after KILL, WITHOUT LV reinit (like a1e_end, H_NOREINIT) */
{
    UnregisterEDmacCompleteCBR(E18_CH); e38_cont = 0;
    e2_state = 0; e2_arm = 0; e39_buf = 0; e6_bounce_req = 0; pf_have = 0; ser_fl = 0; ser_xreg = 0; ser_xl = 0; e12_n = 0; e12_sub = 0; cap_have = 0;
    og2_on = 0; hg = &hg_13; ser_on = 0; og2_dbf = 0; og2_dbl = 0; og2_dbd = 0;   /* D2 off */
    if (og2_rec) {   /* why the session ended during the clip (BOOTFIX is not written during a clip); drop the reservation, release a waiting compression */
        og2_rc[OG5_WHY] = og2_why | (kill ? 0x80000000u : 0u) | (RECORDING ? 0x40000000u : 0u);
        uint32_t g = 0; { const int o = cli(); r4b_pend = 0; if (r4b_wait) { r4b_wait = 0; g = 1u; } sei(o); } if (g) { give_semaphore(r4b_sem); r4b_give++; } }
    og2_rec = 0; og2_skipn = 0; og2_rdrun = 0; og2_cpend = 0; og2_fpend = 0;   /* session ended => next start only outside REC (og2_prep until STOPPED) */
    og2_c4k = 0; if (og2_pvs) { og2_pv = og2_pvs; og2_pvs = 0; }   /* guard only until the session end; restore the Full / Centre request (7.4 fps during REC = Centre) */
    if (&crop_a1_live) crop_a1_live = 0;
    og2_log_stop(now, kill);   /* kit line OG2 STOP */
    og2_kreq = 0;
    og2_fast = (!kill && (og2_why & 1u) && !(og2_why & ~3u)) ? 1u : 0u;   /* ended only because of the menu (+ crop_rec hold) => fast start after closing, if LV stays unchanged */
    if (og2_fast) { og2_fbuf = (uint32_t)raw_info.buffer; og2_f6804 = (uint32_t)shamem_read(0xC0F06804u); og2_flvg = og2_lvg; }
}
/* Export (lvplay weak): 1 = the preview from RAM runs; stop = 1 ends it like a key (flags only, the STOP hook finishes the frame). */
int lvfix_og_run(int stop)
{
    if (stop && og2_on) { og2_kreq = 1; if (e3_left > 1u) e3_left = 1u; }
    return og2_on ? 1 : 0;
}
/* Preview-from-RAM state for the LV transition cover: 0 = will not run, 1 = will run, first frame not yet, 2 = first OG2 frame done
 * (e3_done = frames completed in the STOP hook, e2_rollback) or FAULT (do not block). The target follows the REQUEST (Crop mood 5.8K
 * on LCD = crop_mood_og(1), RAW video ON), not og2_mode(): after switching from another mode raw_info stays
 * inconsistent until the RAW buffer setup / raw_update finish (measured: 5936x3930 pitch 3640 still 4 s after the cover started,
 * RAW buffer +3 s, OG2 start +5.8 s; a cover with the wrong target uncovered at 3.2 s => ~2 s of pink noise). Read-only (rl_task). */
static int og2_overlay(void)
{
    if (og2_st == OG2_FAULT) return og2_req() ? 2 : 0;
    if (!og2_req() || !(RAM13_RUN || (&crop_mood_og && crop_mood_og(1))) || !h3_raw()) return 0;   /* + 1x3 Full from RAM */
    return (og2_on && e3_done >= 1u) ? 2 : 1;
}
/* Covers (intro, LV transitions, return from the player): 1 = hold (preview from RAM will run, OG2 has not completed OG2_BOOT_N frames yet),
 * 0 = will not / done / FAULT. Read-only (rl_task).
 * OG2_BOOT_N: the capture protection of the STOP->START window (OG13_LV, OG14PK) starts at the 4th frame, so after a cold start the first
 * frames can lose their capture (late Canon START list) and reach the LCD a few frames later as mosaic. Measured in the release set
 * (LCD, 5.7K 2.46, 3 starts): with the end at the 4th frame (+164..+170 ms after the 1st frame) the LCD showed the previous image and then
 * 1-3 magenta frames until +248..+297 ms after the 1st frame. 12 frames (~0.5 s at 23 fps) end the cover on the clean preview.
 * The return from the player uncovered +147..+166 ms after the 1st frame (3 of 3 measured) and showed the same mosaic. */
/* 5.8K (5 - 7.4 fps): 6 frames (0.8 - 1.2 s; 12 would keep the cover up to 2.4 s); the late capture protection does not exist there.
 * All ratios but 2.46: also until the LCD crop of the set is applied (c169_pend) - otherwise the uncropped 2.46 image shows first. */
#define OG2_BOOT_N (og2_k == 1u ? 6u : 12u)
static int og2_boot_hold(void)
{
    if (!og2_overlay() || og2_st == OG2_FAULT) return 0;
    return (og2_on && e3_done >= OG2_BOOT_N && !c169_pend()) ? 0 : 1;
}
static uint32_t og2_ng_t = 0, og2_ng_done = 0, og2_ng_sig = 0, og2_ng_tr = 0;
#define og2_log_nelze(now, cpi, raw) DIAG_LOG(LVFIX_LOG_OG2 | (1 << 8), (now), (uint32_t)(cpi), (uint32_t)(raw))
static void og2_nogeo(uint32_t now, uint32_t k)
{
    const int cpi = &crop_preset_index ? crop_preset_index : -1;
    if (!lv || LV_PAUSED) { og2_ng_t = 0; og2_ng_done = 0; og2_ng_tr = 0; return; }
    if (k || og2_ng_done || !og2_req() || (cpi != 12 && cpi != 13 && cpi != 1) || lv_dispsize != 1 || RECORDING || gui_menu_shown() || !is_movie_mode()) { og2_ng_t = 0; return; }
    const int raw = h3_raw();
    const uint32_t rb = (uint32_t)raw_info.buffer, rw = (uint32_t)raw_info.width, rh = (uint32_t)raw_info.height, rp = (uint32_t)raw_info.pitch, bpp = (uint32_t)raw_info.bits_per_pixel;
    if (raw && (!rb || !rw || !bpp || rp != rw * bpp / 8u)) { og2_ng_t = 0; og2_ng_tr++; return; }   /* transient: RAW buffer setup / mlv_lite raw_update not finished yet */
    const uint32_t sig = raw ? (rb ^ (rw << 16) ^ rh ^ (rp << 4) ^ (bpp << 28)) | 1u : 2u;
    if (!og2_ng_t || sig != og2_ng_sig) { og2_ng_t = now | 1u; og2_ng_sig = sig; return; }
    if ((int32_t)(now - og2_ng_t) < 4000) return;   /* 4 s unchanged */
    og2_ng_done = 1;
    NotifyBox(5000, "%s", !raw ? "Full-res preview needs Movie > RAW video ON - Canon preview" : "Full-res preview: unexpected RAW size - Canon preview");
    og2_log_nelze(now, cpi, raw);   /* kit line OG2 NELZE */
}
#define og2_log_snelze(now, k, r) DIAG_LOG(LVFIX_LOG_OG2 | (2 << 8), (now), (k), (uint32_t)(r))
#define og2_log_on(now) DIAG_LOG(LVFIX_LOG_OG2 | (3 << 8), (now), 0, 0)
static void og2_db_tick(void)   /* D2 (rl_task): mlv_lite fullsize_buffers[0] as the 2nd RAW buffer of the 2.46 preview from RAM, outside REC only */
{
    const uint32_t f = &mlvl_fs0 ? mlvl_fs0 & 0x1FFFFFFFu : 0u, g = &mlvl_fs0_gen ? mlvl_fs0_gen : 0u, sz = &mlvl_fs0_sz ? mlvl_fs0_sz : 0u;
    const uint32_t p = (uint32_t)raw_info.pitch, e = (OG2_A3_LAST + 1u) * p, lb = (uint32_t)raw_info.buffer & 0x1FFFFFFFu;
    const uint32_t ok = lvfix_og2db && og2_on && og2_k == 3u && !RECORDING && !og2_prep && !og2_rec && !r5_rm && f && lb && f != lb
                        && p == 3640u && sz >= e && sz - e < 64u;   /* sized by lvfix_og_rdspan for 2.46 => mlv_lite filled the tail past the frame with black 2047 */
    if (!ok) { if (og2_dbf) { og2_dbf = 0; lvfix_og2dbc[5]++; } return; }
    if (og2_dbf != f || og2_dbg != g) { og2_dbf = 0; og2_dbg = g; og2_dbf = f; lvfix_og2dbc[4]++; }
}
static void og2_tick(uint32_t now)   /* rl_task (m0_tick) 10x/s */
{
    if (fx_pwr_ev) return;   /* nothing after the power switch */
    if (!lv || LV_PAUSED || lv_dispsize != 1) og2_lvg++;   /* LV stopped / zoom => fast start after the menu does not apply */
    {   const uint32_t m = og2_mode(); og2_slw = (lv && !LV_PAUSED && !ps.on && m) ? (m == 3u ? 2u : 1u) : 0u; }   /* clean ch4 re-arm (abort of the live ch4) in slr_hook:
                                     * 5.8K / 5.7K 1.53 always, 5.7K 2.46 test outside REC only = as the 1x3 live preview (slr_hook lvfix_on); in 2.46 it does not remove
                                     * the mosaic of the preview from RAM (see A3 in lvfix.c) */
    {   const int cpi = &crop_preset_index ? crop_preset_index : -1;   /* A3 timeline: 2.46 23.976 with the Canon preview, the 1x3 live preview or the preview from RAM */
        a3_on = (cpi == 1 && lv && !LV_PAUSED && lv_dispsize == 1 && !ps.on && (uint32_t)shamem_read(0xC0F06804u) == 0x0962011Bu
                 && raw_info.width == 2080 && raw_info.height == 2400 && raw_info.pitch == 3640) ? 1u : 0u;
        if (!a3_on) a3_dst = 0; }   /* LV stopped / other mode: the next ML slurp gives the target again */
    og2_db_tick();
    if (og2_st == OG2_OFF || og2_st == OG2_FAULT) {
        if (og2_st == OG2_FAULT && (!lv || LV_PAUSED)) og2_st = OG2_OFF;   /* FAULT until the next LV start */
        const uint32_t k = og2_req() ? og2_mode() : 0u;   /* the Crop mood 5.8K / 5.7K 1.53 selection */
        og2_nogeo(now, k);   /* clear message when the preview from RAM cannot start */
        if (og2_st == OG2_FAULT || !k || ser_on || og2_on) { og2_tc = 0; return; }
        og2_k = k;   /* og2_why_now compares the mode with og2_k */
        if (!raw_info.buffer) { og2_tc = 0; return; }
        if (gui_menu_shown() || og2_why_now((const uint8_t *)raw_info.buffer)) { og2_tc = 0; return; }   /* start: the menu counts at once (MO1 delays only the stop) */
        if (!og2_tc) { og2_tc = now | 1u; return; }
        const uint32_t fast = og2_fast && og2_flvg == og2_lvg && (uint32_t)raw_info.buffer == og2_fbuf && (uint32_t)shamem_read(0xC0F06804u) == og2_f6804;   /* fast start after the menu */
        if ((int32_t)(now - og2_tc) < (fast ? OG2_CALM_MENU : 1500)) return;   /* 1.5 s of calm (LV settled, RAW buffer ready); after a menu-only stop OG2_CALM_MENU */
        og2_tc = 0; og2_why = 0; og2_lastfast = fast; og2_fast = 0; if (fast) og2_nfast++;
        const int r = og2_begin(now, k);
        if (r <= 0) {
            og2_log_snelze(now, k, r);   /* kit line OG2 START NELZE */
            if (++og2_nfail >= 3u) { og2_st = OG2_FAULT; if (!RECORDING && !gui_menu_shown()) NotifyBox(4000, "Full-res preview failed - Canon preview"); }   /* clear message */
            return;
        }
        og2_st = OG2_ON;
        if (lvfix_ext) lvfix_hdog_n[2]++;   /* HDOG: session started with an external output (only with the lever, crop_mood_og) */
        return;
    }
    /* ON / STOP */
    if (!og2_on) { og2_why |= 64u; og2_end(now, 1u); og2_st = OG2_OFF; return; }   /* engine already stopped by the LV-end hook (dg_hook, e.g. VIDEO -> FOTO) => cleanup only */
    if (e2_state == 3u && !e3_left) { og2_end(now, 0u); og2_st = OG2_OFF; return; }   /* hook finished (e2_finish: routing restored) */
    const uint32_t lvok = (lv && !LV_PAUSED && lv_dispsize == 1 && (!RECORDING || og2_rec)) ? 1u : 0u;   /* during REC only a session held since PREPARING */
    uint32_t kill = !lvok ? (RECORDING ? 128u : 64u) : (og2_st == OG2_STOP && now - og2_tsr > 1000u) ? 256u : (og2_st == OG2_ON && !e3_done && now - og2_t0 > 4000u) ? 512u : 0u;
    if (kill && lvok && og2_rec && RECORDING && r5_ttl_on()) { og2_rc[OG5_KDEF]++; return; }   /* H_LATCH: ser_emergency writes C0F37/C0F08 => only in a tick without TTL */
    if (kill) {
        og2_why |= kill;
        if (!lvok) api_hw_fast_stop(); else ser_emergency();   /* LV going away => register writes only; LV running => ser_emergency (+ RD abort) */
        og2_end(now, 1u); if (kill & 0x300u) og2_nfail++;
        og2_st = (og2_nfail >= 3u) ? OG2_FAULT : OG2_OFF;
        if (og2_st == OG2_FAULT && !RECORDING && !gui_menu_shown()) NotifyBox(4000, "Full-res preview stopped - Canon preview");
        return;
    }
    if (og2_st == OG2_ON) {
        if (lvfix_ext) lvfix_hdog_n[3] = e3_done;   /* HDOG: frames of the running session on the external output */
        const uint32_t w = og2_why_now(e39_buf);
        if (w) { og2_why = w; og2_tsr = now; if (e3_left > 1u) e3_left = 1u; og2_st = OG2_STOP; return; }   /* let it finish: the STOP hook does e2_finish */
        if (!og2_rec || !RECORDING) {   const uint32_t h = cz0_hash(0x40000000u | ((uint32_t)e39_buf & 0x1FFFFFFFu), og2_pitch * (uint32_t)raw_info.height);   /* RAW liveness (ch4 keeps writing); not during REC (the slurp goes to the double buffer) */
            og2_hn++; if (h != og2_h0) og2_hchg++; og2_h0 = h; }
        if (!og2_logon && e3_done && now - og2_t0 > 2000u) {
            og2_logon = 1;
            og2_log_on(now);   /* kit line OG2 ON */
        }
    }
}
/* OG5: preview from RAM during REC, RD -> TTL protocol on read connection 1 (overview at og2_rec in lvfix.c).
 * Budget (measured): T_c 5.8K 14-bit 114.3..115.6 ms (tc0 -> end of SW), TTL starts ~2 ms after STOP, never across the next STOP;
 * RD Full 29.5..30.5 ms (max 45.6), Centre 6.9..8.1 ms. TTL start = end of RD (~STOP + 33 Full / + 11 Centre) => end ~STOP + 150 / + 128;
 * period 166.8 ms (6 fps) / 200.2 ms (5 fps). TTL start deadline og2_dl = period - max(OG5_TC, clip T_c) - OG5_REZ (6 fps 47.8 ms,
 * 5 fps 81.2 ms) => even if the RD is cancelled at the deadline, TTL ends ~3 ms before the next STOP.
 * 7.4 fps (135 ms): during REC only Centre (OG5_PMINC below); Full does not fit. */
#define OG5_PMIN  160000u   /* us: shortest STOP->STOP period with preview during REC (6 fps 166 800) */
#define OG5_PMAX  260000u   /* us: longest (5 fps 200 200; otherwise the period measurement is invalid) */
#define OG5_TC    116000u   /* us: T_c 5.8K (measured max 115 600) */
/* 5.7K 1.53 (anamorphic full-res, og2_k 2, 15 fps, period 66.65 ms): measured T_c 38.9..39.7 ms (165 compressions, TTL start
 * STOP + 2.2), RD ANAM 10.0..13.8 ms, ch4 during RD 0, RAW liveness 100% => RD end ~STOP + 12.5..16.3, TTL end ~STOP + 52..57,
 * margin 9.6..14.6 ms; deadline 66.65 - 40 - 3 = 23.6 ms. */
#define OG5_TC_AF  40000u   /* us: T_c 5.7K 1.53 */
#define OG5_PMIN_AF 60000u  /* us: period 5.7K 1.53 (15 fps 66 650) */
#define OG5_PMAX_AF 75000u
/* 5.7K 2.46 (og2_k 3, 23.976, period 41.7 ms): T_c measured 24.0..26.8 ms (FX953..FX1016, also ISO 8000); the deadline uses
 * max(OG5_TC_A3, max T_c of the clip) - OG5_REZ_A3 => ~14.2 ms after STOP (OG5RZ in lvfix.c).
 * RD 1350 rows as 1.53 (10.0..13.8 ms there, from ~STOP + 2.6) => some frames without preview during REC (RD cancelled / skipped). */
#define OG5_TC_A3   26000u
#define OG5_PMIN_A3 38000u
#define OG5_PMAX_A3 46000u
#define OG5_REZ_A3  1500u   /* us: 2.46 (OG5RZ; measured min. compression end -> STOP 1.69..1.81 ms, FX957 + FX1021) */
#define OG5_REZ     3000u   /* us: TTL end before the next STOP (compress_task wakeup + RD abort + STOP criterion - 0.8 ms) */
#define OG5_DLMIN  12000u   /* us: deadline never before the end of RD Centre (~STOP + 11 ms) */
/* 7.4 fps during REC (period 135.1 ms; HEAD3 hi + 1 from crop_rec): by design REC keeps a preview (no REC without preview, and the
 * pink Canon preview during REC is not acceptable) => during REC Centre from RAM (RD contiguous rows 1323..2672, 4.9 MB).
 * Budget (measured): RD start STOP + 2.63..2.99 ms, RD Centre 6.9..8.1 ms without concurrency (6 fps) / 9.4..14.8 ms with concurrent
 * ch4 (7.4 fps), T_c 7.4 fps 14-bit 114.3..116.6 ms => deadline og2_dl = 135.1 - 116.6 - 3 = 15.5 ms; RD end STOP + 9.5..17.8
 * => TTL start = end of RD (or the deadline; RD then cancelled = frame without preview) => TTL end <= STOP + 132.1 => >= 3 ms before
 * the next STOP. Full RD 45.6..54.0 ms (measured) does not fit the deadline => og2_rec_prep at 7.4 fps switches og2_pv to Centre only
 * for the session held over REC (the RD descriptor is built every frame), back after the clip (og2_end / STOPPED).
 * Gate: session >= OG5_C4N frames and ch4 never running at STOP; guard: during REC ch4 running at STOP twice => og2_c4k => preview
 * off until the end of the clip (recording has priority; a stuck ch4 is also handled by the ch4 abort in slr_hook, og2_slw). */
#define OG5_PMINC 130000u   /* us: shortest period with preview during REC (7.4 fps 135 100), Centre only */
#define OG5_C4N       10u   /* session frames without ch4 running at STOP before 7.4 fps Centre during REC is allowed */
/* og2_rc (clip = PREPARING .. next PREPARING, kit LVR line): [ACT] 1 = clip with preview during REC | request pv << 4, 0x100 OG2 not
 * running at PREPARING, 0x200 + reason (2 not 5.8K, 4 not ON, 8 period outside 130..260 ms, 0x10 7.4 fps: ch4 running at STOP in the
 * session / < OG5_C4N frames), 0x1000 7.4 fps during REC forced Centre; [STOPS] STOPs during REC; [RES] RD -> compression reservations;
 * [SKTTL] / [SKWAIT] next frame without a1: TTL was running at STOP / compression was waiting;
 * [RDS] / [RDD] RD start / end during REC, [RDSUM] / [RDMAX] RD time us; [WN] / [WSUM] / [WMAX] compression wait us, [NW] no wait;
 * [GRD] / [GDL] compression released by RD end / by deadline; [ABORT] RD cancelled after the deadline (before TTL); [RBSKIP] rollback
 * without C0F37/C0F08 (TTL running); [LSKIP] latch without a1; [E11SK] RD skipped in e11 (TTL / deadline);
 * [TRMIN] min (STOP - end of last compression) us, [TRN] count; [TEAR] slurp into the buffer being read during RD; [SRC] RD from the
 * double buffer; [DL] last deadline us; [FPEND] session end deferred (TTL); [KDEF] ser_emergency deferred (TTL); [HPBAD] HP deadline
 * not set; [PER] period us; [TCMAX] max clip T_c us; [WHY] reason of the session end during the clip;
 * [C4STOP] STOPs during REC with ch4 running; [C4SES] session STOPs with ch4 running at PREPARING (passive). */
/* export (crop_rec "Test RAM prev", read only): last clip [0] STOPs during REC, [1] RD finished (= frames with a preview), [2] RD cancelled at
 * the deadline, [3] frames without RD (latch skip + RD skipped in e11), [4] max RD us, [5] max T_c us, [6] last deadline us,
 * [7] reason of the session end during the clip (og2_rc WHY, 0 = ran to the clip end); [8] / [9] RAW liveness of the session outside REC
 * (hash ticks / ticks with a changed frame), [10] clean ch4 aborts before the ML slurp (og2_slw), [11] og2_st. o[] has 12 entries. */
void lvfix_og5_last(uint32_t *o)
{
    o[0] = og2_rc[OG5_STOPS]; o[1] = og2_rc[OG5_RDD]; o[2] = og2_rc[OG5_ABORT]; o[3] = og2_rc[OG5_LSKIP] + og2_rc[OG5_E11SK];
    o[4] = og2_rc[OG5_RDMAX]; o[5] = og2_rc[OG5_TCMAX]; o[6] = og2_rc[OG5_DL]; o[7] = og2_rc[OG5_WHY];
    o[8] = og2_hn; o[9] = og2_hchg; o[10] = og2_slwab; o[11] = og2_st;   /* session outside REC: RAW hash ticks / changed, ch4 clean aborts, state */
}
/* A3 for lvtest (2.46 timeline, see lvfix.c): reset, 20 counters, ring of A3_RN entries x 8 u16 (r0 rsl tin trd trde tsl tc fl | nc << 8)
 * in ring order; lvfix_a3_ring returns the number of x1 STOPs since the reset (entry k = STOP k % A3_RN). */
void lvfix_og5sv(uint32_t *o) { for (int k = 0; k < 12; k++) o[k] = og5_sv[k]; o[9] = og2_rc[OG5_TEAR]; }   /* last clip, 12 words: OG5SV (og5_sv_note), [9] slurp into the buffer the RD read */
void lvfix_og5_hist(uint32_t *o) { for (int k = 0; k < 16; k++) { o[k] = og5_htc[k]; o[16 + k] = og5_hts[k]; } }   /* last clip: T_c / compression start histograms (32 words) */
void lvfix_og5_x(uint32_t *o)   /* last clip, 22 words: [0] reservations [1] TTL running at STOP [2] compression waiting at STOP [3] released by RD end [4] by deadline
                                 * [5] no wait [6] waits [7] wait sum us [8] wait max us [9] min margin TTL end -> STOP us [10] finished compressions [11] ch4 running at STOP
                                 * [12] RD skipped in e11 [13] latch without a1 [14] ser_emergency deferred [15] RD starts [16] frames with a postponed deadline (OG5E) [17] longest postponement us
                                 * [18] waits ended by the timeout [19] of them before the deadline [20] HP deadline not armed [21] lever og5to */
{
    o[0] = og2_rc[OG5_RES]; o[1] = og2_rc[OG5_SKTTL]; o[2] = og2_rc[OG5_SKWAIT]; o[3] = og2_rc[OG5_GRD]; o[4] = og2_rc[OG5_GDL]; o[5] = og2_rc[OG5_NW];
    o[6] = og2_rc[OG5_WN]; o[7] = og2_rc[OG5_WSUM]; o[8] = og2_rc[OG5_WMAX]; o[9] = og2_rc[OG5_TRMIN]; o[10] = og2_rc[OG5_TRN]; o[11] = og2_rc[OG5_C4STOP];
    o[12] = og2_rc[OG5_E11SK]; o[13] = og2_rc[OG5_LSKIP]; o[14] = og2_rc[OG5_KDEF]; o[15] = og2_rc[OG5_RDS]; o[16] = og5e_n; o[17] = og5e_max;
    o[18] = og5_tmo; o[19] = og5_tme; o[20] = og2_rc[OG5_HPBAD]; o[21] = lvfix_og5to;
}
void lvfix_a3_reset(void) { a3_reset(); }
void lvfix_a3_stat(uint32_t *o) { for (int k = 0; k < 20; k++) o[k] = a3_c[k]; }
void lvfix_a3_rec(uint32_t *o) { for (int k = 0; k < 12; k++) o[k] = a3_cr[k]; }   /* ES246 / REC counters: 12 words */
void lvfix_a3_recmode(uint32_t on) { a3_reconly = on ? 1u : 0u; a3_sawrec = 0; a3_hold = 0; }   /* lvtest: after lvfix_a3_reset, log REC frames only */
void lvfix_og2c_stat(uint32_t *o) { for (int k = 0; k < 8; k++) o[k] = og2c_c[k]; o[3] = og2c_off | (og2_t3ok << 1); }   /* 8 words */
void lvfix_og2c_reset(void) { for (int k = 0; k < 8; k++) og2c_c[k] = 0; og2c_pend = 0; og2c_miss = 0; og2c_off = 0; }
void lvfix_a3_hist(uint32_t *o) { for (int k = 0; k < 16; k++) { o[k] = a3_hin[k]; o[16 + k] = a3_hrd[k]; o[32 + k] = a3_hrl[k]; } }   /* A3H: 48 words */
uint32_t lvfix_a3_ring(uint16_t *o)
{
    const int s = cli();
    for (uint32_t k = 0; k < A3_RN; k++) {
        const volatile a3e_t *e = &a3_r[k]; uint16_t *q = o + 8u * k;
        q[0] = e->r0; q[1] = e->rsl; q[2] = e->tin; q[3] = e->trd; q[4] = e->trde; q[5] = e->tsl; q[6] = e->tc; q[7] = (uint16_t)(e->fl | (e->nc << 8));
    }
    const uint32_t n = a3_ri;
    sei(s);
    return n;
}
uint32_t lvfix_a3x(uint16_t *o, uint32_t *la)   /* A3X: per ring entry 2 * A3X_N + 5 u16 = n | k << 8, A3X_N times, A3X_N list ids, w bits, engio calls STOP -> START hook / START list, e11 ticks; la = 32 list addresses; returns their count */
{
    const int s = cli();
    for (uint32_t k = 0; k < A3_RN; k++) { uint16_t *q = o + (2u * A3X_N + 5u) * k;
        q[0] = (uint16_t)(a3x_n[k] | (a3x_k[k] << 8));
        for (uint32_t j = 0; j < A3X_N; j++) { q[1u + j] = a3x_t[k][j]; q[1u + A3X_N + j] = a3x_id[k][j]; }
        q[1u + 2u * A3X_N] = a3x_w[k]; q[2u + 2u * A3X_N] = a3x_ein[k]; q[3u + 2u * A3X_N] = a3x_est[k]; q[4u + 2u * A3X_N] = a3x_tk[k]; }
    const uint32_t n = a3x_lan;
    for (uint32_t j = 0; j < A3X_LN; j++) la[j] = a3x_la[j];
    sei(s);
    return n;
}
static void og2_rclip(void)
{
    for (uint32_t i = 0; i < OG5_N; i++) og2_rc[i] = 0;
    for (uint32_t i = 0; i < 16u; i++) { og5_htc[i] = 0; og5_hts[i] = 0; } og5_tmo = 0; og5_tme = 0;
    og2_rc[OG5_TRMIN] = 0x7FFFFFFFu;
    og2_ttid = (&mlvl_ttl[0] != 0) ? mlvl_ttl[3] : 0u;
    for (uint32_t i = 0; i < 12u; i++) { og5_sv[i] = 0; }
    og5_sv[8] = 0xFFFFFFFFu; og5_i0 = 0; og5e_n = 0; og5e_max = 0;
}
/* OG5E: the deadline is postponed only for a frame whose RD would be cancelled inside the image (= seam in the preview). It uses T_c_max = 26 ms, the
 * clip's measured maximum is 25.1..25.4 ms (UHD 16.4 ms), and the reserve is 1.5 ms => there is time to read the missing rows. Measured [RC4Y
 * 27.12.2026, REC right after REC]: 7 of 101 frames up to 87 rows short (~1 ms), RD 11.3 us per row instead of 9.7. The hard limit is
 * STOP + period - (T_c_max of this clip + OG5E_TC) - OG5E_REZ; before the first compression of the clip T_c is OG5_TC_A3. Returns the us to wait, 0 = release. */
#define OG5E_TC     200u   /* us: added to the measured T_c_max */
#define OG5E_REZ    900u   /* us: + OG5E_TC = 1.1 ms from the computed compression end to the next STOP; the wakeup + RD cancel take 0.2..0.65 ms of it
                            * (225 clips, once 1.05). A compression still running at the STOP = the next frame without preview (og2_skipn; not seen in 2.46 so far) */
#define OG5E_TAIL    32u   /* black tail rows after the image (the develop outputs the last image rows later than the RD reads them) */
static uint32_t og5e_more(void)
{
    const uint32_t i0 = og5_i0, p = og5_pp;
    if (og2_k != 3u || !i0 || !p || !og2_rdrun || og5e_k >= 4u) return 0u;
    const uint32_t us = (uint32_t)get_us_clock(), t = us - og2_tst, el = us - e2_t0;
    const uint32_t tc = og2_rc[OG5_TCMAX] ? og2_rc[OG5_TCMAX] + OG5E_TC : OG5_TC_A3, hard = og2_per > tc + OG5E_REZ ? og2_per - tc - OG5E_REZ : 0u;
    if (t + 100u >= hard) return 0u;
    const uint32_t a = MEM(E18_BASE + 8u) & 0x1FFFFFFFu;
    if (a < i0) return 0u;
    const uint32_t k = (a - i0) / (3u * p);
    if (k >= OG2_A3_IMG + OG5E_TAIL) return 0u;   /* image done, or still in the black top band (it reads the RAW rows of the tail) */
    uint32_t w = (OG2_A3_IMG + OG5E_TAIL - k) * (el / (OG2_A3_T + k + 1u) + 1u);   /* at this frame's own speed */
    if (w < 100u) w = 100u;
    return w < hard - t ? w : hard - t;
}
static void og2_dltick(int last_expiry, void *priv)   /* HP timer from STOP: deadline for the compression start */
{
    (void)last_expiry;
    if (fx_pwr_ev || (uint32_t)priv != og2_dlgen) return;   /* nothing after the power switch; deadline of another frame */
    if (r4b_pend || r4b_wait) {
        const uint32_t w = og5e_more();
        if (w) {
            if (!og5e_k++) og5e_n++;
            og5e_us += w; if (og5e_us > og5e_max) og5e_max = og5e_us;
            const uint32_t hr = (uint32_t)SetHPTimerAfterNow((int)w, og2_dltick, og2_dltick, priv);
            if (!(hr & 1u) || hr == 0x15u) return;   /* 0x15: the ROM has already called og2_dltick */
        }
    }
    uint32_t g = 0; const int o = cli();
    if (r4b_pend) { r4b_pend = 0; og2_rc[OG5_GDL]++; }
    if (r4b_wait) { r4b_wait = 0; g = 1u; }
    sei(o);
    if (g) { give_semaphore(r4b_sem); r4b_give++; }
}
static void og2_nstop(void)   /* native STOP list (sw_stop_wait, right after e2_rollback); RAM only, MMIO only in the deferred e2_finish */
{
    const uint32_t t = (uint32_t)get_us_clock(), tp = og2_tst;   /* tp = previous STOP (start of the frame whose compression finishes now) */
    if (og2_tst) { const uint32_t p = t - og2_tst; if (p >= (og2_k == 3u ? 30000u : 60000u) && p <= 400000u) og2_per = p; }   /* 2.46 test: 23.976 = 41.7 ms */
    og2_tst = t;
    if (og2_fpend && !r5_ttl_on()) { og2_fpend = 0; e2_finish(); e2_state = 3; }   /* session end deferred in e2_rollback (TTL was running), now without TTL */
    if (MEM(0xC0F04400u) & 1u) {   /* ch4 did not finish its frame by STOP (one EDMAC status read, not a locked block); ES246P waiting = not counted */
        og2_c4s++;
        if (og2_rec && RECORDING) { og2_rc[OG5_C4STOP]++; if (og2_k == 1u && og2_per < OG5_PMIN && og2_rc[OG5_C4STOP] >= 2u) og2_c4k = 1u; }   /* kit LVR OG5 line; 7.4 fps Centre guard
                                     * during REC (5.8K only: in 2.46, period 41.7 ms, ch4 running at a REC STOP is handled by ES246 abort; the guard ended the preview after 10-15 frames) */
    }
    if (!og2_rec || !RECORDING) return;
    og2_rc[OG5_STOPS]++; og2_rc[OG5_PER] = og2_per;
    og2_done = og2_slr;   /* frame of this STOP = in the target of the last slurp (ML re-arms it only in the vsync AFTER STOP) */
    if (&mlvl_ttl[0] != 0 && !mlvl_ttl[0] && mlvl_ttl[3] != og2_ttid) {   /* compression finished since the last STOP: margin of its end, T_c */
        og2_ttid = mlvl_ttl[3];
        const int32_t r = (int32_t)(t - mlvl_ttl[2]), tc = (int32_t)(mlvl_ttl[2] - mlvl_ttl[1]);
        og2_rc[OG5_TRN]++; if (r < (int32_t)og2_rc[OG5_TRMIN]) og2_rc[OG5_TRMIN] = (uint32_t)r;
        if (tc > 0 && tc < 400000 && (uint32_t)tc > og2_rc[OG5_TCMAX]) og2_rc[OG5_TCMAX] = (uint32_t)tc;
        if (tc > 0 && tc < 400000) og5_htc[tc < 19000 ? 0 : tc >= 33000 ? 15 : (tc - 18000) / 1000]++;
        if (tp) { const int32_t ts = (int32_t)(mlvl_ttl[1] - tp); og5_hts[ts < 1000 ? 0 : ts >= 15000 ? 15 : ts / 1000]++; }
    }
    const uint32_t ttl = r5_ttl_on();
    if (ttl || r4b_wait) {   /* compression still running / waiting => next frame without a1 (latch writes nothing to C0F37/C0F08), release a waiting compression */
        og2_skipn = 1u; og2_rc[ttl ? OG5_SKTTL : OG5_SKWAIT]++;
        uint32_t g = 0; { const int o = cli(); r4b_pend = 0; if (r4b_wait) { r4b_wait = 0; g = 1u; } sei(o); }
        if (g) { give_semaphore(r4b_sem); r4b_give++; }
        return;
    }
    if (e3_left <= 1u || og2_fpend || !r4b_sem) return;   /* session ending => no reservation */
    const uint32_t tc0 = og2_k == 2u ? OG5_TC_AF : og2_k == 3u ? OG5_TC_A3 : OG5_TC, tc = og2_rc[OG5_TCMAX] > tc0 ? og2_rc[OG5_TCMAX] : tc0;   /* 5.7K 1.53 T_c 40 ms */
    const uint32_t dmin = og2_k == 3u ? 1000u : OG5_DLMIN;   /* 2.46 test: no minimum RD window - a deadline before the RD start = frame without preview, compression on time */
    const uint32_t rez = og2_k == 3u ? OG5_REZ_A3 : OG5_REZ;   /* OG5RZ (lvfix.c): the centred RD reaches the image end */
    const uint32_t dl = (og2_per > tc + rez + dmin) ? og2_per - tc - rez : dmin;
    og2_dl = dl; og2_rc[OG5_DL] = dl;
    og2_dlok = 0u;
    { const int o = cli(); r4b_pend = 1u; sei(o); }   /* state BEFORE arming (HPTimer 0x15 = ROM calls the cb immediately) */
    og2_rc[OG5_RES]++;
    og5e_k = 0u; og5e_us = 0u;
    const uint32_t gen = ++og2_dlgen;
    const uint32_t hr = (uint32_t)SetHPTimerAfterNow((int)dl, og2_dltick, og2_dltick, (void *)gen);
    if ((hr & 1u) && hr != 0x15u) og2_rc[OG5_HPBAD]++; else og2_dlok = 1u;   /* no HP deadline: fallback = semaphore timeout in og2_ttl_wait (same deadline in ms) */
}
/* OG5SV: where the centred REC RD ended (done = finished; a = RD pointer & 0x1FFFFFFF at the cancel, el = us since the RD start). Clip counters:
 * [0] centred REC RDs ended [1] finished [2] cancelled in the black tail (image complete) [3] cancelled inside the image = SEAM
 * [4] cancelled before the image [5] max image rows not read (of 780) [6] their sum [7] last [8] min tail rows read at [2] (slack)
 * [9] (export: slurp into the read buffer) [10] of [2] with < 32 tail rows (the develop may not have output the last image rows yet)
 * [11] slowest RD at a cancel, us per 1000 IN-A rows */
static void og5_sv_note(uint32_t done, uint32_t a, uint32_t el)
{
    const uint32_t i0 = og5_i0, p = og5_pp; og5_i0 = 0u;
    if (!i0 || !p) return;
    og5_sv[0]++;
    if (done) { og5_sv[1]++; return; }
    if (a < i0) { og5_sv[4]++; return; }
    const uint32_t k = (a - i0) / (3u * p), r = el * 1000u / (OG2_A3_T + k + 1u);
    if (k >= OG2_A3_IMG && el < 5000u) { og5_sv[4]++; return; }   /* the black top band reads the RAW rows of the tail (Z = R0 + 3 * 780) => by time */
    if (r > og5_sv[11]) og5_sv[11] = r;
    if (k >= OG2_A3_IMG) { og5_sv[2]++; if (k - OG2_A3_IMG < og5_sv[8]) og5_sv[8] = k - OG2_A3_IMG; if (k - OG2_A3_IMG < 32u) og5_sv[10]++; return; }
    const uint32_t u = OG2_A3_IMG - k; og5_sv[3]++; og5_sv[6] += u; og5_sv[7] = u; if (u > og5_sv[5]) og5_sv[5] = u;
}
static void og2_rddone(void)   /* e2_rd_done (RD end CBR): during REC stop 08060/37270 at once, else part of the compressor stream on read conn 1 leaks into our path */
{
    const uint32_t was = og2_rdrun; og2_rdrun = 0u;
    if (!was || !RECORDING || fx_pwr_ev) return;   /* only an RD started during REC (e11 og2_cpend); the CBR after an abort in og2_ttl_wait does nothing (the abort did the writes) */
    og5_sv_note(1u, 0u, 0u);   /* OG5SV: whole frame read */
    *(volatile uint32_t *)0xC0F08060u = 0x80000000u; *(volatile uint32_t *)0xC0F37270u = 0x80000000u;
    const uint32_t d = e2_rd_t - e2_t0; og2_rc[OG5_RDD]++; og2_rc[OG5_RDSUM] += d; if (d > og2_rc[OG5_RDMAX]) og2_rc[OG5_RDMAX] = d;
    if (og2_sln != og2_sln0 && og2_slr == og2_done) og2_rc[OG5_TEAR]++;   /* slurp into the buffer RD was reading (no redirect, buffer_full) */
    uint32_t g = 0; { const int o = cli(); if (r4b_pend) { r4b_pend = 0; og2_rc[OG5_GRD]++; } if (r4b_wait) { r4b_wait = 0; g = 1u; } sei(o); }
    if (g) { give_semaphore(r4b_sem); r4b_give++; }
}
static int og2_ttl_wait(void)   /* lvfix_ttl_wait (compress_task before lossless): wait for RD end or the deadline; RD still running => abort before TTL. 0 = no wait / RD done, 1 = deadline */
{
    if (!r4b_sem || !RECORDING || fx_pwr_ev) return 0;
    const uint32_t t0 = (uint32_t)get_us_clock();
    int o = cli();
    if (!r4b_pend && !og2_rdrun) { sei(o); og2_rc[OG5_NW]++; return 0; }
    r4b_wait = 1u; sei(o);
    const uint32_t ds = t0 - og2_tst, dl = og2_dl;
    const int ms = ((dl > ds + 1000u) ? (int)((dl - ds) / 1000u) : 1) + ((lvfix_og5to && og2_dlok) ? (og2_k == 3u ? 21 : 11) : 0);   /* DryOS counts the timeout in 10 ms ticks and ends it at a tick edge (up to
                                     * 10 ms early); lever og5to: + 1 tick (2.46: + 2, OG5E may postpone the deadline) => the HP deadline (og2_dltick) decides; without the HP timer the exact-ms fallback */
    const int r = take_semaphore(r4b_sem, ms);
    if (r) { og5_tmo++; if ((uint32_t)get_us_clock() - og2_tst < dl) og5_tme++; }   /* ended by the timeout / before the deadline (RD then cut early) */
    if (r) { o = cli(); const uint32_t late = r4b_wait ? 0u : 1u; r4b_wait = 0; sei(o); if (late) take_semaphore(r4b_sem, 10); }   /* give between the timeout and cli => consume it */
    if (fx_pwr_ev) return r ? 1 : 0;   /* no write after the power switch */
    o = cli();
    r4b_pend = 0u;
    uint32_t ab = 0;
    if (og2_rdrun || (MEM(E18_BASE) & 1u)) {   /* RD still running after the deadline => cancel it and stop our path, only then TTL (shared read conn 1) */
        const uint32_t ap = MEM(E18_BASE + 8u) & 0x1FFFFFFFu, ael = (uint32_t)get_us_clock() - e2_t0;   /* OG5SV: how far the RD got */
        AbortEDmac(E18_CH);
        og5_sv_note(0u, ap, ael);
        const uint32_t ta = (uint32_t)get_us_clock(); while ((MEM(E18_BASE) & 1u) && ((uint32_t)get_us_clock() - ta) < 200u) { }
        *(volatile uint32_t *)0xC0F08060u = 0x80000000u; *(volatile uint32_t *)0xC0F37270u = 0x80000000u;
        og2_rdrun = 0u; og2_rc[OG5_ABORT]++; ab = 1u;
    }
    sei(o);
    if (ab && lvfix_og6rw && og2_k == 3u && e6_first && ((MEM(0xC0F26300u) | MEM(0xC0F26400u)) & 1u)) {   /* OG6RW: ch13/14 wait for the cut frame => rewind now, not in the window */
        const uint32_t tr = (uint32_t)get_us_clock(), f0 = e6_rw_fail; e6_rewind();
        const uint32_t dr = (uint32_t)get_us_clock() - tr; og6rw_c[0]++; if (e6_rw_fail != f0) og6rw_c[1]++; if (dr > og6rw_c[2]) og6rw_c[2] = dr; }
    const uint32_t d = (uint32_t)get_us_clock() - t0; og2_rc[OG5_WN]++; og2_rc[OG5_WSUM] += d; if (d > og2_rc[OG5_WMAX]) og2_rc[OG5_WMAX] = d;
    return r ? 1 : 0;
}
/* MLV_REC_EVENT_PREPARING (from r0_rec_cbr, task raw_rec_task): preview off BEFORE raw_update_params / compression start
 * (RD and TTL share read conn 1); in 5.8K at 5 / 6 fps the session keeps running (og2_rec), RD and compression then run
 * serially (og2_nstop / og2_ttl_wait) */
static void og2_rec_prep(uint32_t ev)
{
    if (ev & (1u << 3)) {   /* STOPPED */
        og2_prep = 0;
        if (og2_rec) { og2_rec = 0; uint32_t g = 0; { const int o = cli(); r4b_pend = 0; if (r4b_wait) { r4b_wait = 0; g = 1u; } sei(o); } if (g) give_semaphore(r4b_sem); }
        if (og2_pvs) { og2_pv = og2_pvs; og2_pvs = 0; }   /* after the clip back to the selected mode (7.4 fps Full) */
        return; }
    if (!(ev & (1u << 7))) return;
    og2_prep = 1; og2_dbf = 0;   /* D2: from the next x1 STOP into the LV buffer only (REC = the mlv_lite double buffer) */
    og2_rclip();   /* clip counters (RAM only) */
    if (!og2_on) { og2_rc[OG5_ACT] |= 0x100u; return; }
    {   const uint32_t p = og2_per;
        og2_rc[OG5_C4SES] = og2_c4s;
        const uint32_t p74 = (og2_k == 1u && p >= OG5_PMINC && p < OG5_PMIN) ? 1u : 0u, c74 = (p74 && og2_c4s == 0u && e3_done >= OG5_C4N) ? 1u : 0u;   /* 7.4 fps during REC only Centre */
        const uint32_t pok = (og2_k == 1u && ((p >= OG5_PMIN && p <= OG5_PMAX) || c74)) || (og2_k == 2u && p >= OG5_PMIN_AF && p <= OG5_PMAX_AF)
                           || (og2_k == 3u && p >= OG5_PMIN_A3 && p <= OG5_PMAX_A3);   /* + 5.7K 1.53 15 fps, 2.46 test 23.976 */
        if (pok && og2_st == OG2_ON && r4b_sem) {   /* keep the session over REC */
            const int o = cli(); r4b_pend = 0; r4b_wait = 0; og2_skipn = 0; og2_cpend = 0; og2_fpend = 0; og2_done = 0; og2_slr = 0; og2_rdrun = 0; og2_c4k = 0;
            if (c74) { og2_pvs = og2_pv; og2_pv = 2u; }   /* during REC 7.4 fps Centre (RD descriptor from og2_pv every frame); back after the clip */
            sei(o);
            og2_rc[OG5_ACT] = 1u | ((og2_pv & 0xFu) << 4) | (c74 ? 0x1000u : 0u); og2_rc[OG5_PER] = p;
            og2_rec = 1u;
            return;
        }
        og2_rc[OG5_ACT] = 0x200u | ((og2_k != 1u && og2_k != 2u && og2_k != 3u) ? 2u : 0u) | (og2_st != OG2_ON ? 4u : 0u) | (!pok && !p74 ? 8u : 0u) | (p74 && !c74 ? 0x10u : 0u);   /* 0x10 = 7.4 fps without preview (ch4 running at STOP / too few frames) */
    }
    og2_why |= 8192u; og2_tsr = (uint32_t)get_ms_clock(); if (e3_left > 1u) e3_left = 1u; og2_st = OG2_STOP;
    const uint32_t t0 = (uint32_t)get_ms_clock();
    while (og2_on && !(e2_state == 3u && !e3_left) && (uint32_t)get_ms_clock() - t0 < 500u && !fx_pwr_ev) msleep(20);   /* the STOP hook finishes the frame (OG 135 ms, AF 67 ms) */
}
