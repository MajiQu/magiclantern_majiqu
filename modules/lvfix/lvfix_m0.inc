/* lvfix_m0.inc - included by lvfix.c; m0_tick() runs in rl_task 10x per second.
 * 3.3K / 3.5K x5 helpers: SSDEV slot hook (x5_ssd_hook: develop/pyramid fields, EEKO ratio table row 5, FACE row), te2 x5 rows and the
 * histogram window, black bars above/below the LCD band, Black_Bar, HDMI canvas (X5H / X5HC) and the x5 copy (X5HZ).
 * M0 (passive recorder of preview modes) lives in the debug kit: every settled LV mode (new C0F06804, LV running >= 3 s, not REC,
 * not menu) is written once per power-on to ML/LOGS/M0_<6804>.TXT: the registers of the FIRE set (prepro/PSET/DSET/HEAD/develop/
 * EEKO/LESRSZ/Hiv), live copies of the SSLT descriptors and master cfg, histogram window and te2 rows x1/720p/x5, with the expected
 * value next to known modes ("OK" / "!!"). The recorder writes nothing to HW or RAM; card writes only via fio_create (not during REC
 * or REC start).
 * SPDX-License-Identifier: GPL-2.0-or-later */



 
/* x5t0_on: passive record for 3.3K full width. Before a wider develop (W 1904/2560/3264), measure what cannot be derived: the live
 * SSDEV k5 block (fields +0x38..+0x18C: buffer addresses or float constants? 0x42440000 = 49.0 = pyramid L4 V, 0x48364000 = 186624
 * = 432^2 and +0x184 = 432), every SetEDmac in 3.3K (channel, address, 11 descriptor words: off1a off1b off2a off2b off3 xa xb ya yb
 * xn yn) and the whole te2 x5 row dbd4. Writes nothing. Gate: crop_rec preset 3.3K (crop_preset_index 3). The sed hook is a hot path
 * => only one flag read outside 3.3K. */
static volatile uint32_t x5t0_on = 0;
static uint32_t x5_ssd[124], x5_ssd_d = 0, x5_ssd_n = 0, x5_ssd_t = 0;
#define X5_SED_N 32
static uint32_t x5_sed_n[X5_SED_N], x5_sed_a[X5_SED_N], x5_sed_fl[X5_SED_N], x5_sed_p[X5_SED_N], x5_sed_w[X5_SED_N][11];
static volatile uint32_t x5_ssd_sub = 0, x5_ssd_miss = 0, x5_ssd_pre150 = 0, x5_ssd_off1b = 0;
/* EEKO develop ratio table 0x01E4C284, row 5 (x5 slot k5; idx = slot word0 = MEM 0x01E81A80), [0]/[1] = H n/d. Read ONLY by EEKO cmd2
 * FUN_01e15178 (sole caller FUN_01e1b938 case 2 = SetPathParam with slot 0x1F0) right after the slot memcpy => the table is switched
 * ONLY in the ssd hook together with the slot (T-A slot => 160/80, any other => back to 1/1), so native x5 never gets 160/80.
 * Shared with the native x5 zoom; row 6 (x10) is not touched. Uncached alias. */
#define X5TA_TAB (0x41E4C284u + 5u * 0x38u)
static volatile uint32_t x5ta_on = 0, x5ta_sv[2], x5ta_set = 0, x5ta_rest = 0, x5ta_bad = 0;
static void x5ta_restore(void) { if (!x5ta_on) return; MEM(X5TA_TAB) = x5ta_sv[0]; MEM(X5TA_TAB + 4u) = x5ta_sv[1]; x5ta_on = 0; x5ta_rest++; }
/* FACE1 (see face1_set in lvfix.c): row 5 +0x20..+0x34 of the same EEKO row (uncached alias); read by FUN_01e149ce in cmd2 and cmd3
 * (every job with FaceYuv) => switch it only in the ssd hook together with the slot (as X5TA) and hold it while our set is active;
 * row 5 is read only by the mode-5 slot (x1 row 1 and x10 row 6 are not touched). */
#define FACE1_ROW (X5TA_TAB + 0x20u)
static const uint16_t face1_tab[][8] = {   /* develop output W (+0x15C), H (+0x164) -> fractions H large, small, V large, small, decim H, decim V
                                            * (emulated: C0F11410 = 0x011D01AB 428x286, C0F04610 = 0x011D0282 642 B x 286) */
    { 1632u,  608u, 136u, 107u, 152u, 143u, 2u, 1u },   /* 1635 Fast */
    { 2032u,  384u, 127u, 107u, 192u, 143u, 3u, 0u },   /* 1637 Half (ROM 754x143); also 1907 UHD Half (same output 2032x384) and 2027 4K Half (emulated) */
    { 1632u, 1264u, 136u, 107u, 158u, 143u, 2u, 3u },   /* 1639 O4 */
    { 2032u, 1168u, 127u, 107u, 146u, 143u, 3u, 3u },   /* 1641 2K 1:1 */
    { 1632u,  784u, 136u, 107u, 196u, 143u, 2u, 1u },   /* 1643 K5 Full */
    { 1632u,  464u, 136u, 107u, 232u, 143u, 2u, 0u },   /* 1649 K9 (ROM 606x172) */
    { 1792u,  576u, 112u, 107u, 144u, 143u, 3u, 1u },   /* 1795 3.5K Fast */
    { 1792u, 1200u, 112u, 107u, 150u, 143u, 3u, 3u },   /* 1799 3.5K Full */
    { 1792u,  688u, 112u, 107u, 172u, 143u, 3u, 1u },   /* 1803 3.5K Full REC */
    { 1952u,  688u, 122u, 107u, 172u, 143u, 3u, 1u },   /* 1905 UHD Full (decim = 1803, emulated) */
    { 1568u,  816u, 196u, 107u, 204u, 143u, 1u, 1u },   /* 1545 3K 1.60 Full (decim = ROM native, emulated) */
    { 1952u,  400u, 122u, 107u, 200u, 143u, 3u, 0u },   /* 1909 UHD Full half (emulated) */
    { 1568u,  496u, 196u, 107u, 248u, 143u, 1u, 0u },   /* 1549 3K 1.60 Full half (emulated) */
    { 2032u,  432u, 127u, 107u, 216u, 143u, 3u, 0u },   /* 1547 3K 1.60 Half (decim = 1637 measured; emulated) */
    { 1984u,  656u, 124u, 107u, 164u, 143u, 3u, 1u },   /* 2025 4K Full (decim = 1803/1905 measured; ROM would give 737x244; emulated) */
    { 1984u,  400u, 124u, 107u, 200u, 143u, 3u, 0u },   /* 2029 4K Full half (decim = 1909 measured; ROM 737x148; emulated) */
    { 1984u,  496u, 124u, 107u, 248u, 143u, 3u, 0u },   /* 2031 4K Full 3/4 (H decim = 2025, V 248/143 = 1549, both measured; ROM would give 737x184; emulated) */
};
static const uint32_t face1_rom[6] = { 144u, 107u, 192u, 143u, 1u, 1u };   /* ROM row 5 +0x20..+0x34 (eeko_main.bin 0x01E4C3BC = 0x01E4C284 + 5*0x38 + 0x20) */
static uint32_t face1_live = 0;
static void face1_rbk(void)
{
    face1_rb = MEM(FACE1_ROW) | (MEM(FACE1_ROW + 4u) << 8) | (MEM(FACE1_ROW + 8u) << 16) | (MEM(FACE1_ROW + 0xCu) << 24);
    face1_rb2 = MEM(FACE1_ROW + 0x10u) | (MEM(FACE1_ROW + 0x14u) << 8);
}
static void face1_restore(void)
{
    if (!face1_live) return;
    for (uint32_t k = 0; k < 6u; k++) MEM(FACE1_ROW + 4u * k) = face1_rom[k];
    face1_live = 0; face1_cur = 0; face1_rest++; face1_rbk();
}
static void face1_apply(uint32_t d)   /* d = mode-5 slot of our set AFTER x5_ssd_hook modified it */
{
    const uint32_t W = MEM(d + 0x15Cu), H = MEM(d + 0x164u);
    if (x5ta_on) { face1_restore(); return; }   /* T-A changes the FACE input (row 5 [0]/[1]) => the table does not apply */
    const uint16_t *t = 0;
    for (uint32_t i = 0; i < sizeof(face1_tab) / sizeof(face1_tab[0]); i++) if (face1_tab[i][0] == W && face1_tab[i][1] == H) { t = face1_tab[i]; break; }
    if (!t) { face1_miss++; face1_restore(); return; }
    if (!face1_live) for (uint32_t k = 0; k < 6u; k++) if (MEM(FACE1_ROW + 4u * k) != face1_rom[k]) { face1_bad++; face1_rbk(); return; }   /* unexpected content => do not touch */
    for (uint32_t k = 0; k < 6u; k++) MEM(FACE1_ROW + 4u * k) = t[2u + k];
    face1_live = 1; face1_cur = (W << 16) | H; face1_set++; face1_rbk();
}
static void x5ta_apply(void)   /* only from native 1/1 (otherwise do not touch, just count) */
{
    if (x5ta_on) return;
    uint32_t n0 = MEM(X5TA_TAB), d0 = MEM(X5TA_TAB + 4u);
    if (n0 != 1u || d0 != 1u) { x5ta_bad++; return; }
    x5ta_sv[0] = n0; x5ta_sv[1] = d0; MEM(X5TA_TAB) = 160u; MEM(X5TA_TAB + 4u) = 80u; x5ta_on = 1; x5ta_set++;
}
/* SUSAN-0 "next level" of the L1 slot (declared at x5_sslt in lvfix.c); only from x5_ssd_hook (init), as before
 * (+0x178 = 196x824, +0x17C = ROM value captured from the fresh slot) => no change without the switch, also for a re-passed
 * (already converted) slot. */
static void x5_vnx_apply(uint32_t d)
{
    MEM(d + 0x178u) = (196u << 16) | 824u; MEM(d + 0x17Cu) = x5_vnx_o17c;
}
static void x5_ssd_hook(uint32_t *regs)   /* ssd hook (LV init, rare). ssd_chk passes only modes 1..3 => search the x5 slot (word0 5) directly */
{
    hz_ev(HZE_SSD, &crop_preset_index ? (uint32_t)crop_preset_index : 0xFFu);   /* SSDEV init event (pair of HZE_SSLT) */
    if (!x5t0_on && !(&crop_preset_index && (crop_preset_index == 3 || crop_preset_index == 5))) { x5ta_restore(); face1_restore(); x5l1_live = 0; return; }   /* neither 3.3K nor 3.5K: native table, native FACE row, L1 off */
    uint32_t hs[2] = { 0u, 0u }, b = MEM(SSD_OBJP);
    if (regs[4] >= 0x1000u && regs[4] < 0x20000000u && !(regs[4] & 3u)) hs[0] = MEM(regs[4] + 0xCu);
    if (b >= 0x1000u && b < 0x20000000u && !(b & 3u)) hs[1] = MEM(b + 0xCu);
    for (int i = 0; i < 2; i++) {
        uint32_t h = hs[i];
        if (h < 0x1000u || h >= 0x20000000u || (h & 3u)) continue;
        uint32_t d = h + 8u;
        uint32_t v144 = MEM(d + 0x144u);
        { const x5w_t *ev = x5w_find(x5_act());   /* + slot already converted by the height set (output V h - 16) */
          if (MEM(d) != 5u || (v144 != 768u && v144 != 376u && !(ev && ev->h && v144 == ev->h - 16u))) continue; }   /* x5 slot (k5): mode 5, output V 768 (376 = already converted to L1) */
        uint32_t w = x5_act(), h150 = MEM(d + 0x150u);
        const x5w_t *e = x5w_find(w);
        if (h150 != 1152u && !(e && h150 == e->wp)) continue;
        x5_ssd_pre150 = h150;
        x5l1_live = (v144 == 376u && e && e->l1b) ? 1u : 0u;   /* re-passed converted slot (L1) */
        if (w && e && e->rz) x5ta_apply(); else x5ta_restore();   /* table follows the slot EEKO is about to receive */
        if (w && e && e->l1b == 1u && h150 == e->wp && v144 == 376u && x5_vnx_have) x5_vnx_apply(d);   /* re-passed converted L1 slot */
        if (w && e && h150 == 1152u) {   /* H fields (for 1904 = x1 slot k1); pass width wd != pitch wp (as k7) */
            if (e->l1b == 1u) { x5_vnx_o17c = MEM(d + 0x17Cu); x5_vnx_have = 1; }   /* +0x17C from Canon's fresh slot (restore value) */
            MEM(d + 0x13Cu) = e->wd; MEM(d + 0x150u) = e->wp; MEM(d + 0x15Cu) = e->wd; MEM(d + 0x170u) = e->wp; MEM(d + 0x1E4u) = e->wd;
            { uint32_t pw = (e->rz || e->l1b) ? e->sw : e->wd;   /* T-A: pyramid = develop INPUT (3264), output field = 1632 (Canon k2: pyramid as k1, output 1280) */
              for (uint32_t l = 0; l < 5u; l++) MEM(d + 0x40u + l * 0x34u) = (pw >> l) << 16; }   /* 1904/952/476/238/119, lo16 0 */
            MEM(d + 0x178u) = (MEM(d + 0x178u) & 0xFFFF0000u) | e->l1;                        /* lo = lvlW1 - 12 (k5 584 = 596 - 12; 1904 -> 960) */
            /* Pyramid level PADS (word +0x28 of the level block, blocks of 0x34 from +0x38) = (pad + {0,0,12,8,4}) << 16 | {24,12,12,8,4};
             * pad = level width alignment (FUN_0050c464; reproduced by emulation for k1..k6). With the x5 pads left (88/44/0/2/3)
             * the read is 2032 px = 1778 B (not a multiple of 16) vs a 2048 px write => develop did not start (04A08 = start - 1 row).
             * SSLT W 1920 => pads 104/52/0/0/0 = x1 slot k1. */
            for (uint32_t l = 0; l < 5u; l++) MEM(d + 0x060u + l * 0x34u) = e->pad[l];   /* pads by width (emulated) */
            if (e->h) {   /* Vertical fields = INPUTS of the derivation (emulated EEKO cmd2..cmd3, 0 asserts): levels L0..L4 V hi16 = h >> l (lo16 unchanged),
                           * output V +0x144/+0x164/+0x1E8 = h - 16, +0x178 hi = L1 V; Ohyear +0x188/+0x19C unchanged
                           * (V step 20587 <= 0x8000). Only the whole set (otherwise assert :1140). */
                for (uint32_t l = 0; l < 5u; l++) MEM(d + 0x44u + l * 0x34u) = ((e->h >> l) << 16) | (MEM(d + 0x44u + l * 0x34u) & 0xFFFFu);
                MEM(d + 0x144u) = e->h - 16u; MEM(d + 0x164u) = e->h - 16u; MEM(d + 0x1E8u) = e->h - 16u;
                MEM(d + 0x178u) = ((e->h >> 1) << 16) | (MEM(d + 0x178u) & 0xFFFFu);
                x5hh_sd++; x5hh_rb[0] = MEM(d + 0x44u); x5hh_rb[1] = MEM(d + 0x114u); x5hh_rb[2] = MEM(d + 0x144u); x5hh_rb[3] = MEM(d + 0x178u);   /* readback */
            }
            if (e->tile >= 10u && e->sw > e->wd) {   /* off1b of the level reader (block l +0x1C) += row length difference between the full pyramid and the crop */
                static const uint8_t bpp[5] = { 7u, 14u, 32u, 32u, 32u };   /* bits/px: L0 14b/2, L1 2x14b/2, L2..L4 2x16b (FUN_01e11760) */
                for (uint32_t l = 0; l < 5u; l++) MEM(d + 0x04Cu + l * 0x34u) += (((e->sw >> l) - (e->wd >> l)) * bpp[l]) / 8u;   /* 1120/1120/1280/640/320 */
                x5_ssd_off1b++;
            }
            if (e->l1b) {   /* develop from L1: block 0 <- block 1, level count 0, pads 8/8, output 1632x376 */
                for (uint32_t k = 0; k < 13u; k++) MEM(d + 0x30u + 4u * k) = MEM(d + 0x64u + 4u * k);
                /* Block 0 xb = pass width wd; pads = reader margin so that a row stays a row of SSLT L1 ((sw >> 1) + 32 px = 2912 B):
                 * pad = ((sw >> 1) + 16 - wd) / 2 => 3285/3286 (1632) 8/8 unchanged, 3287 (1620) 14/14 = Canon margin 14
                 * => L0 reader crop 0 (not 0x7FFD) */
                { uint32_t p0 = ((e->sw >> 1) + 16u - e->wd) / 2u;
                  MEM(d + 0x40u) = (e->wd << 16) | (MEM(d + 0x40u) & 0xFFFFu); MEM(d + 0x5Cu) = 0u; MEM(d + 0x60u) = (p0 << 16) | p0; }
                MEM(d + 0x28u) = 0u;
                if (e->l1b == 1u) x5_vnx_apply(d);   /* SUSAN-0: dimensions of the "next" level = L2 */
                MEM(d + 0x144u) = 376u; MEM(d + 0x164u) = 376u; MEM(d + 0x1E8u) = 376u;
                /* Vertical step of the "Ohyear" map (assert EekoOhyearKiPrm.c line 167 in FUN_01e04300 <- FUN_01e14e92 <- cmd2):
                 * ((+0x188 << 16) / V_in) / [+0x1A2] <= 0x8000; 1146/376/6 = 33290 fails (native 1146/768 = 16298)
                 * => +0x188 * 376/768 (561 => 16296 = native step) */
                MEM(d + 0x188u) = (MEM(d + 0x188u) * 376u) / 768u;
                x5l1_live = 1; x5l1_sub++;
                x5l1_rb[0] = MEM(d + 0x40u); x5l1_rb[1] = MEM(d + 0x60u); x5l1_rb[2] = MEM(d + 0x13Cu); x5l1_rb[3] = MEM(d + 0x150u);   /* readback */
            }
            x5_ssd_sub++;
        }
        if (w && e) face1_apply(d); else face1_restore();   /* FACE: lvface image from our set's develop output = native 428x286 (native x5 => ROM) */
        for (uint32_t k = 0; k < 124u; k++) x5_ssd[k] = MEM(d + 4u * k);   /* after modification = what develop received */
        x5_ssd_d = d; x5_ssd_n++; x5_ssd_t = (uint32_t)get_ms_clock();
        return;
    }
    x5_ssd_miss++;
    x5ta_restore();   /* slot not recognized => native */
    face1_restore();   /* row 5 is read only by the mode-5 slot => harmless for x1; unrecognized x5 => ROM */
    x5l1_live = 0;
}
/* te2 x5 rows + histogram window: written AS SOON AS selected in the menu (the EEKO row is taken over only at init);
 * restored for native / outside 3.3K. */
#define X5T_N 6
#define X5T_NO 20   /* + V input/crop +0x08/+0x0C/+0x2C (L1 out 376 rows), crop x0/y0 +0x20/+0x24, canvas y/x +0xE0/+0xDC first (restored to y 0, x 150 before the ratios) */
static const uint8_t x5t_off[X5T_NO] = { 0xE0, 0xDC, 0x00, 0x04, 0x08, 0x0C, 0x28, 0x2C, 0x30, 0x34, 0x38, 0x3C, 0x40, 0x44, 0x48, 0x4C, 0x50, 0x54, 0x20, 0x24 };
static uint32_t x5t_rw[X5T_N], x5t_sv[X5T_N][X5T_NO];
static volatile uint32_t x5t_n = 0, x5t_set = 0, x5t_rest = 0, x5h_have = 0, x5h_orig[4], x5h_set = 0;
static volatile uint32_t x5h_ctx = 0, x5h_fix = 0;
/* Refresh the histogram window EVERY tick (as FIRE hist_win_tick in ctl_task); writing it once before the LV restart is not enough:
 * on restart Canon creates a NEW ctx (MEM(0x2D30C) 0x6a9e4c -> 0x6a9d70) with window 0,0,720,480 > output 288 rows => the histogram
 * IRQ (bit 0x80) never comes => LCD freezes => ResumeLiveView in crop_rec does not finish => display off + uilock. */
static void x5_hist_tick(void)
{
    uint32_t c = MEM(0x2D30Cu);
    if (c < 0x1000u || c >= 0x20000000u || (c & 3u)) return;
    volatile uint32_t *hw = (volatile uint32_t *)(c + 0xA0u);
    const x5w_t *e = x5w_find(x5t_w);
    uint32_t y1 = (e && x5_out_eff()) ? x5_out_eff() - 1u : e ? e->out - 1u : 287u;   /* output height from the recording crop */
    if (x5t_w && e) {
        if (c != x5h_ctx) { x5h_ctx = c; x5h_have = 0; }
        if (hw[0] == 0u && hw[1] == 0u && hw[2] == 720u && hw[3] == y1) return;
        if (!x5h_have && hw_canon_lcd(hw)) { for (int i = 0; i < 4; i++) x5h_orig[i] = hw[i]; x5h_have = 1; }   /* only Canon's window (HWO1) */
        hw[0] = 0u; hw[1] = 0u; hw[2] = 720u; hw[3] = y1; x5h_fix++;
    } else if (x5h_have && c == x5h_ctx && hw[0] == 0u && hw[1] == 0u && hw[2] == 720u && hw[3] < 480u) {
        for (int i = 0; i < 4; i++) hw[i] = x5h_orig[i];
        x5h_have = 0;
    }
}
/* OUT1 of the slot (+0x154, fixed 0x48440000; 1152x768x2 ends at 0x485F0000, 1904x768x2 at 0x4870B000): who uses the memory BEYOND
 * the native end? Hash of 16 blocks of 0x11B00 B (= 0x485F0000..0x4870B000), 2 samples (at the M0 write and 1 s earlier) => a change
 * means someone uses it. */
 
/* Black bars above/below the LCD band (as FIRE bars_fill): Canon centres the output and nobody rewrites the rows outside it
 * => a frozen old image stays there. 4 display buffers on 5D3 (platform consts YUV422_LV_BUFFER_1..4, independent of mode).
 * Schedule: +0.3 / +1 / +3 s after activation, then every 2 s; again after the menu closes. */
static volatile uint32_t x5b_since = 0, x5b_step = 0, x5b_n = 0;
/* Recon of a thin line at the bottom (3.3K 16:9; neither crop 364 nor bars +-1 row helped): once per session ~5 s after start, mean
 * Y/U/V of 32 samples in rows bot-4..bot+3 of VRAM buffers 0 and 1 (bot = bottom edge of the image by out) => which row is "foreign"
 * and what colour it has. Read only. */
static void x5_vram_probe(uint32_t out)
{
    static const uint32_t db2[2] = { 0x47000000u, 0x470AF000u };
    const uint32_t bot = (480u - out) / 2u + out;
    for (int b = 0; b < 2; b++) for (int i = 0; i < 8; i++) {   /* b = 0 left / 1 right half of buffer 0 */
        const int r = (int)bot - 6 + i; uint32_t sy = 0, su = 0, sv = 0;
        if (r >= 0 && r < 480) for (uint32_t k = 0; k < 16u; k++) { const volatile uint8_t *q = (const volatile uint8_t *)(db2[0] + (uint32_t)r * 1440u + ((uint32_t)b * 180u + 4u + k * 11u) * 4u); su += q[0]; sy += q[1]; sv += q[2]; }
        vr_y[b][i] = (uint8_t)(sy / 16u); vr_u[b][i] = (uint8_t)(su / 16u); vr_v[b][i] = (uint8_t)(sv / 16u);
    }
    vr_out = out; vr_bot = bot; vr_n++;
}
static void x5_bars_fill(uint32_t out)
{
    if (ho_ext) { ho_bars++; return; }   /* fixed LCD buffers: nothing on external output (as bars_fill) */
    if (out >= 480u) return;   /* image covers the whole LCD height (2K 3:2 720x480) => no bars (otherwise the edge rows become a black line) */
    static const uint32_t db[4] = { 0x47000000u, 0x470AF000u, 0x4715E000u, 0x4B546800u };
    uint32_t top = (480u - out) / 2u + 1u, bot = top + out - 2u;   /* also the edge image row on both sides: presumably the row between image and bar is never rewritten (LCD rewrites its own rows every frame) */
    for (int k = 0; k < 4; k++) {
        volatile uint32_t *p = (volatile uint32_t *)db[k];
        for (uint32_t y = 0; y < 480u; y++) { if (y >= top && y < bot) continue; for (uint32_t x = 0; x < 360u; x++) p[y * 360u + x] = 0u; }
    }
    x5b_n++;
}
static void x5_bars_tick(uint32_t now)
{
    const x5w_t *e = x5w_find(x5_act());
    static int pm = 0; int ms = gui_menu_shown();
    if (!e || !lv || LV_PAUSED || RECORDING || ms) { if (!e || !lv) x5b_since = 0; if (pm && !ms) {} pm = ms; if (ms) x5b_since = 0; return; }
    pm = ms;
    if (!x5b_since) { x5b_since = now ? now : 1u; x5b_step = 0; return; }
    uint32_t dt = now - x5b_since;
    if ((x5b_step == 0 && dt > 300u) || (x5b_step == 1 && dt > 1000u) || (x5b_step == 2 && dt > 3000u) || (x5b_step >= 3 && dt > 3000u + 2000u * (x5b_step - 2u)))
        { const uint32_t o = (x5_act() == x5t_w && x5_out_eff()) ? x5_out_eff() : e->out; x5_bars_fill(o); x5b_step++; if (x5b_step == 4u) x5_vram_probe(o); }   /* letterbox by recording crop; VRAM probe once */
}
/* Transition axis: on every width change (applied/te2/act) and for 6 s after it, one row every 500 ms into a RAM ring buffer; M0
 * dumps it (to catch the freeze / "3D effect" at 2560/3264). Read only. */
#define X5R_N 48
typedef struct { uint32_t t, req, apl, te2, act, a08, r1a, r94, r10c0, r1192c, rhist, dmv, ssd, sl; } x5r_t;
static x5r_t x5r[X5R_N]; static volatile uint32_t x5r_n = 0;
/* Bilal's Black_Bar: a develop dump showed data only in columns 0..2047 at width 3264. Bilal (EOSM) sets C0F3B038 = C0F3B088 = 2
 * ("Exceed black bar width limit") for all presets with Preview_H > ~2048, 0 at ~1916. On 5D3 these registers are neither in the ARM
 * ROM lists nor a literal in EEKO (base + offset) => write MMIO + shadow (as x4_force) 1 s after activating 3264 and again after a
 * change back (max 50x, counted). Only with the menu option. */
static volatile uint32_t x5bb_n = 0, x5bb_re = 0, x5bb_t = 0, x5bb_pre38 = 0, x5bb_pre88 = 0;
static void x5bb_write(void)
{
    uint32_t sb = *(volatile uint32_t *)(0x00029B7Cu + 8u);
    static const uint32_t rr[2] = { 0xC0F3B038u, 0xC0F3B088u };
    for (int k = 0; k < 2; k++) { *(volatile uint32_t *)rr[k] = 2u; if (sb) *(volatile uint32_t *)((rr[k] & 0x3FFFFu) | sb) = 2u; }
}
static void x5bb_tick(uint32_t now)
{
    /* Black_Bar 2 automatically for 2048 (EEKO clears it only at LV path start FUN_01e08b5c => a write after start holds);
     * 3264 only with the option (test) */
    uint32_t aw = x5_act();
    if (aw != 2048u || !lv || LV_PAUSED || RECORDING) { x5bb_t = 0; x5bb_n = 0; return; }
    if (!x5bb_t) { x5bb_t = now ? now : 1u; return; }
    if (now - x5bb_t < 1000u) return;
    if (!x5bb_n) { x5bb_pre38 = (uint32_t)shamem_read(0xC0F3B038u); x5bb_pre88 = (uint32_t)shamem_read(0xC0F3B088u); x5bb_write(); x5bb_n = 1; return; }
    if (x5bb_re < 50u && ((uint32_t)shamem_read(0xC0F3B038u) != 2u || (uint32_t)shamem_read(0xC0F3B088u) != 2u)) { x5bb_write(); x5bb_re++; }
}
/* X5H: 1x1 Full (a1) also on HDMI 1080.
 * te2 row (5,0) in x5 is shared by LCD and HDMI 1080 (ROM FF343F98 + measured "mi 5/0", end of EDMAC0 buf+4 146900). The base te2
 * setup gives canvas (5,0) only rows 118..357 => Canon's histogram window {0,84,1620,911} and lvfix's {0,0,720,out-1} lie OUTSIDE the
 * canvas (19/20 sets, emulated) = likely cause of the freeze (hypothesis; the mechanism is measured). X5H-A: only the inst2 canvas
 * ratios (+0x48..+0x54), topology 0 unchanged => canvas 1620 x out*9/4 (= LCD image x2.25), LCD branch bit-identical, 79 per-frame
 * writes at identical addresses, histogram window inside, EDMAC0 within bounds (emulated 20/20, emulator calibrated byte-exact
 * against the camera).
 * Only sets with V magnification <= 45/16 (Canon max, x10): K9 1649 on HDMI => K5 1643 (crop_rec); X5HC: 2.5K / 2K Full / 2K 3:2
 * with a smaller canvas (W 1280 / V cap 45/16).
 * Switches (Debug -> 1x3 debug, not saved => OFF after camera restart): x5h_cv = STEP 1 on LCD (canvas into HD buffer 0x0B152000,
 * LCD display unchanged), x5h_hdmi = STEPS 2..4 on HDMI 1080 (crop_rec lvfix_x5h_ok => set instead of Centre; lvplay lvfix_x5h =>
 * player 1x1). X5HC: centring after the gate (x5h_ptick, switch x5hc_pos). */
/* X5HC: photo + 2 dumps (measured): the X5H-A canvas of 1620 px is DARK from column 1280 (HDMI x 1430, Y ~1.6, exactly 1279/1280)
 * in steady a1 and in the transition. Cause (measured + emulated + ROM): topology 0 in x5 => inst2 takes the 3264 px crop, SHRINKS H
 * (H before V, var 0) and MAGNIFIES V on rows of canvas width; when magnifying, the V stage of inst2 processes only 1280 px of a row
 * (Canon itself magnifies V only on rows <= 1152 (emulated native (5,0)) and shrinks up to ~1792 (measured)).
 * The L/R composition (O4 copy x5cp) runs on HDMI and the canvas reads the SAME composed buffer as the LCD (1 read channel,
 * emulated); the "shutter 810..1279" in the dumps was the live phase BEFORE a1 ON (dump 4 s before a1, buffer not composed yet),
 * so "HDMI sees only 1 tile" is wrong. Fix: canvas = LCD image x 16/9 with W <= 1280 (V <= 45/16 => smaller W); sets with V shrink
 * (2K 1:1) stay at 1620. Placement = centre (x5h_ptick: te2 +0xDC/+0xE0 only when EEKO runs with the X5HC canvas, gate C0F04010,
 * as h2y_tick). Emulated 19/19. */
typedef struct { uint16_t set, w, h, hn, hd, vn, vd, W, H, x, y; } x5h_t;   /* X5HC: + target canvas position x/y (centre; written only after the gate, x5h_ptick) */
static const x5h_t x5h_tab[] = {
    /* X5HC (generated by the te2 canvas emulation, do not edit by hand): V magnification only on rows <= 1280 px (measured),
     * V <= 45/16; x/y = centre, written only after gate C0F04010 */
    { 1643, 3264, 1836,  20,  51,  49,  25, 1280,  713, 320, 183 },   /* 3.3K 16:9 K5 (Full on HDMI, player) (W 1280, V x1.96, end +3440000) */
    { 1643, 3264, 1366,  20,  51,  49,  25, 1280,  537, 320, 271 },   /* 3.3K 2.39 (W 1280, V x1.96, end +3102080) */
    { 1643, 3264, 1388,  20,  51,  47,  24, 1280,  544, 320, 268 },   /* 3.3K 2.35 (W 1280, V x1.96, end +3117440) */
    { 1643, 3072, 1728,   5,  12,  25,  12, 1280,  720, 320, 180 },   /* 3K 16:9 (W 1280, V x2.08, end +3455360) */
    { 1643, 3072, 1286,   5,  12,  25,  12, 1280,  537, 320, 271 },   /* 3K 2.39 (W 1280, V x2.08, end +3102080) */
    { 1643, 3072, 1308,   5,  12,  48,  23, 1280,  546, 320, 267 },   /* 3K 2.35 (W 1280, V x2.09, end +3121280) */
    { 1643, 2880, 1620,   4,   9,  20,   9, 1280,  724, 320, 178 },   /* 2.8K 16:9 (W 1280, V x2.22, end +3463040) */
    { 1643, 2880, 1206,   4,   9,  20,   9, 1280,  537, 320, 271 },   /* 2.8K 2.39 (W 1280, V x2.22, end +3102080) */
    { 1643, 2880, 1226,   4,   9,  20,   9, 1280,  546, 320, 267 },   /* 2.8K 2.35 (W 1280, V x2.22, end +3121280) */
    { 1643, 2560, 1440, 214, 427,   5,   2, 1280,  725, 320, 177 },   /* 2.5K 16:9 (W 1280, V x2.50, end +3463040) */
    { 1643, 2560, 1072, 214, 427,   5,   2, 1280,  540, 320, 270 },   /* 2.5K 2.39 (W 1280, V x2.50, end +3109760) */
    { 1643, 2560, 1090, 214, 427, 138,  55, 1280,  546, 320, 267 },   /* 2.5K 2.35 (W 1280, V x2.51, end +3121280) */
    { 1643, 1920, 1080,   9,  16,  45,  16, 1080,  613, 420, 233 },   /* 2K 16:9 Full (V 45/16 cap, V x2.81, end +3247800) */
    { 1643, 1920, 1280,   9,  16,  45,  16, 1080,  720, 420, 180 },   /* 2K 3:2 (V 45/16 cap, V x2.81, end +3455160) */
    { 1641, 1920, 1080,  27,  32,  27,  32, 1620,  911, 150,  84 },   /* 2K 16:9 1:1 (V<=1 (1620), V x0.84, end +3820500) */
    { 1803, 3520, 1472,   4,  11,  16,   9, 1280,  526, 320, 277 },   /* 3.5K 2.39 Full (W 1280, V x1.78, end +3082880) */
    { 1803, 3520, 1498,   4,  11,  16,   9, 1280,  533, 320, 273 },   /* 3.5K 2.35 Full (W 1280, V x1.78, end +3094400) */
    { 1639, 3264, 1366,  20,  51,  32,  27, 1280,  540, 320, 270 },   /* 3.3K 2.39 Full(old) O4 (W 1280, V x1.19, end +3109760) */
    { 1799, 3520, 1472,   4,  11,  37,  34, 1280,  533, 320, 273 },   /* 3.5K 2.39 Full(old) (W 1280, V x1.09, end +3094400) */
    /* X5HC Half (same emulation, input x5rc Half set; generated, do not edit by hand): one block without copy => X5HC only (W <= 1280) */
    { 1637, 3264, 1836,  20,  31,  60,  31, 1280,  743, 320, 168 },   /* 3.3K 16:9 Half (W 1280, V x1.94, end +3497600) */
    { 1637, 3264, 1366,  20,  31,  60,  31, 1280,  743, 320, 168 },   /* 3.3K 2.39 Half (W 1280, V x1.94, end +3497600) */
    { 1637, 3264, 1388,  20,  31,  60,  31, 1280,  743, 320, 168 },   /* 3.3K 2.35 Half (W 1280, V x1.94, end +3497600) */
    { 1637, 3072, 1728,  20,  31,  60,  31, 1280,  743, 320, 168 },   /* 3K 16:9 Half (W 1280, V x1.94, end +3497600) */
    { 1637, 3072, 1286,  20,  31,  60,  31, 1280,  743, 320, 168 },   /* 3K 2.39 Half (W 1280, V x1.94, end +3497600) */
    { 1637, 3072, 1308,  20,  31,  60,  31, 1280,  743, 320, 168 },   /* 3K 2.35 Half (W 1280, V x1.94, end +3497600) */
    { 1637, 2880, 1620,  20,  31,  60,  31, 1280,  743, 320, 168 },   /* 2.8K 16:9 Half (W 1280, V x1.94, end +3497600) */
    { 1637, 2880, 1206,  20,  31,  60,  31, 1280,  743, 320, 168 },   /* 2.8K 2.39 Half (W 1280, V x1.94, end +3497600) */
    { 1637, 2880, 1226,  20,  31,  60,  31, 1280,  743, 320, 168 },   /* 2.8K 2.35 Half (W 1280, V x1.94, end +3497600) */
    { 1637, 2560, 1440,  20,  31,  60,  31, 1280,  743, 320, 168 },   /* 2.5K 16:9 Half (W 1280, V x1.94, end +3497600) */
    { 1637, 2560, 1072,  20,  31,  29,  15, 1280,  688, 320, 196 },   /* 2.5K 2.39 Half (W 1280, V x1.93, end +3393920) */
    { 1637, 2560, 1090,  20,  31,  60,  31, 1280,  700, 320, 190 },   /* 2.5K 2.35 Half (W 1280, V x1.94, end +3416960) */
    { 1803, 3520, 1600,   4,  11,  73,  41, 1280,  569, 320, 255 },   /* 3.5K 2.20 Full (W 1280, V x1.78, end +3163520); emulated 3/3 OK, 2.39/2.35 = table; at the end of the table (kit) */
    /* X0 sets (emulated): X5HC W <= 1280, V <= 45/16, H numerator 20 (coefficient = measured 20/51);
     * x/y = centre, written only after gate C0F04010 (R3);
     * at the end of the table (indices of the first 32 rows unchanged; the kit = header [41] from kitgen gen, a kit with a different
     * LVFIX_DST_HASH does not attach) - generated, do not edit by hand */
    { 2031, 4096, 1510,  20,  62,  61,  27, 1280,  478, 320, 301 },   /* 4K 2.71 Full (W 1280, n 20, H x0.323 input 3968, V x2.26, end +2990720) */
    { 2029, 4096, 1510,  20,  64,  45,  16, 1240,  461, 340, 309 },   /* 4K 2.71 Full half (V 45/16 cap, n 20, H x0.312 input 3968, V x2.81, end +2956120) */
    { 2027, 4096, 1510,  20,  31,  29,  15, 1280,  471, 320, 304 },   /* 4K 2.71 Half (W 1280, n 20, H x0.645 input 1984, V x1.93, end +2975360) */
    { 1905, 3840, 1536,  20,  60, 132,  79, 1280,  507, 320, 286 },   /* UHD 2.50 Full (W 1280, n 20, H x0.333 input 3840, V x1.67, end +3044480) */
    { 1909, 3840, 1536,  20,  64,  45,  16, 1200,  472, 360, 304 },   /* UHD 2.50 Full half (V 45/16 cap, n 20, H x0.312 input 3840, V x2.81, end +2979120) */
    { 1907, 3840, 1536,  20,  31,  29,  15, 1280,  510, 320, 285 },   /* UHD 2.50 Half (W 1280, n 20, H x0.645 input 1984, V x1.93, end +3052160) */
    { 1545, 3072, 1920,  20,  48,  25,  12, 1280,  793, 320, 143 },   /* 3K 1.60 Full (W 1280, n 20, H x0.417 input 3072, V x2.08, end +3593600) */
    { 1549, 3072, 1920,  20,  64,  45,  16,  960,  593, 480, 243 },   /* 3K 1.60 Full half (V 45/16 cap, n 20 (W +4), H x0.312 input 3072, V x2.81, end +3209280) */
    { 1547, 3072, 1920,  20,  31,  29,  15, 1280,  800, 320, 140 },   /* 3K 1.60 Half (W 1280, n 20, H x0.645 input 1984, V x1.93, end +3608960) */
};
#define X5H_N ((int)(sizeof(x5h_tab) / sizeof(x5h_tab[0])))
/* X5HZ: HDMI canvas 1620 px. Measured: the V filter inst2 works only up to column 1280 (also when downscaling) => V stage 1:1 and the
 * vertical upscale p -> q by repeating rows in the x5cp copy (lvfix.c x5z_copy). te2 (5,0): crop y0'/H (ch' = multiple of p), read y0' + H,
 * LCD V fraction => LCD out. Armed only after the EDMAC Z-test (x5z_ztest) and only for the sets in the table, otherwise X5HC (1280).
 * During REC / in an already running mode the state does not change.
 * Table generated by an emulator script (emulated 17/17: 0 asserts, V bypass 0x80000000, LCD out, window inside, capacity;
 * EDMAC simulation 17/17) - do not edit by hand.
 * K9 1649 (3.3K 16:9 Full) included; with K5 (crop_rec) on HDMI, REC with preview did not fit
 * (measured: RD 11-16 ms, compression 1 s, ASSERT). */
typedef struct { x5h_t g; uint16_t p, q, rows, y0, ch, la, lb, out; } x5z_t;   /* g = 1st member (x5h_find_z returns &g); H = g.H = ch*q/p */
static const x5z_t x5z_tab[] = {
    /* { set, rec w, h, inst2 hn, hd, vn, vd, W, H, x, y }, p, q, read rows (y0' + H), y0', ch', LCD V n, d, LCD out */
    { { 1649, 3264, 1836,  68, 137,   1,   1, 1620,  900, 150,  90 }, 2,  9,  900,   0, 200,  15,  34, 397 },   /* 3.3K 16:9 Full K9: gate 03830CA8 end +3801300, error 0.8 %, copy 6.23 MB */
    { { 1643, 3264, 1836,  68, 137,   1,   1, 1620,  910, 150,  85 }, 2,  5,  910,   0, 364,  15,  34, 401 },   /* 3.3K 16:9 K5: gate 038D0CA8 end +3820500, error 0.9 %, copy 6.80 MB */
    { { 1643, 3264, 1366,  68, 137,   1,   1, 1620,  685, 150, 197 }, 2,  5,  730,  45, 274,  15,  34, 302 },   /* 3.3K 2.39: gate 02AC0CA8 end +3386580, error 0.8 %, copy 5.12 MB */
    { { 1643, 3264, 1388,  68, 137,   1,   1, 1620,  695, 150, 192 }, 2,  5,  738,  43, 278,  15,  34, 306 },   /* 3.3K 2.35: gate 02B60CA8 end +3405780, error 0.9 %, copy 5.19 MB */
    { { 1643, 3072, 1728,  48,  91,   1,   1, 1620,  920, 150,  80 }, 3,  8,  929,   9, 345,  11,  25, 404 },   /* 3K 16:9: gate 03970CA8 end +3839700, error 1.3 %, copy 6.80 MB */
    { { 1643, 3072, 1286,  48,  91,   1,   1, 1620,  688, 150, 196 }, 3,  8,  741,  53, 258,  11,  25, 302 },   /* 3K 2.39: gate 02AF0CA8 end +3394260, error 1.3 %, copy 5.09 MB */
    { { 1643, 3072, 1308,  48,  91,   1,   1, 1620,  696, 150, 192 }, 3,  8,  747,  51, 261,  18,  41, 305 },   /* 3K 2.35: gate 02B70CA8 end +3409620, error 1.1 %, copy 5.15 MB */
    { { 1643, 2880, 1620,   9,  16,   1,   1, 1620,  910, 150,  85 }, 5, 14,  930,  20, 325,  25,  56, 406 },   /* 2.8K 16:9: gate 038D0CA8 end +3820500, error 0.3 %, copy 6.68 MB */
    { { 1643, 2880, 1206,   9,  16,   1,   1, 1620,  672, 150, 204 }, 5, 14,  734,  62, 240,  25,  56, 300 },   /* 2.8K 2.39: gate 029F0CA8 end +3363540, error 0.3 %, copy 4.93 MB */
    { { 1643, 2880, 1226,   9,  16,   1,   1, 1620,  686, 150, 197 }, 5, 14,  745,  59, 245,  25,  56, 306 },   /* 2.8K 2.35: gate 02AD0CA8 end +3390420, error 0.3 %, copy 5.03 MB */
    { { 1643, 2560, 1440,  26,  41,   1,   1, 1620,  928, 150,  76 }, 5, 16,  966,  38, 290,  11,  25, 408 },   /* 2.5K 16:9: gate 039F0CA8 end +3855060, error 1.1 %, copy 6.68 MB */
    { { 1643, 2560, 1072,  26,  41,   1,   1, 1620,  688, 150, 196 }, 5, 16,  763,  75, 215,  11,  25, 302 },   /* 2.5K 2.39: gate 02AF0CA8 end +3394260, error 1.1 %, copy 4.95 MB */
    { { 1643, 2560, 1090,  26,  41,   1,   1, 1620,  688, 150, 196 }, 5, 16,  762,  74, 215,  11,  25, 302 },   /* 2.5K 2.35: gate 02AF0CA8 end +3394260, error 1.0 %, copy 4.95 MB */
    { { 1643, 1920, 1080,  27,  32,   1,   1, 1620,  918, 150,  81 }, 4, 17,  993,  75, 216,  15,  34, 405 },   /* 2K 16:9 Full: gate 03950CA8 end +3835860, error 0.9 %, copy 6.39 MB */
    { { 1643, 1920, 1280,  27,  32,   1,   1, 1620, 1050, 150,  15 }, 6, 25, 1106,  56, 252,   9,  20, 472 },   /* 2K 3:2: gate 04190CA8 end +4089300, error 1.2 %, copy 7.32 MB */
    { { 1803, 3520, 1472,  29,  63,   1,   1, 1620,  666, 150, 207 }, 4,  9,  685,  19, 296,   4,   9, 296 },   /* 3.5K 2.39 Full: gate 02990CA8 end +3352020, error 0.0 %, copy 5.56 MB */
    { { 1803, 3520, 1498,  29,  63,   1,   1, 1620,  675, 150, 202 }, 4,  9,  692,  17, 300,   4,   9, 300 },   /* 3.5K 2.35 Full: gate 02A20CA8 end +3367380, error 0.0 %, copy 5.64 MB */
    /* 3.5K 2.20 Full (appended; generator gen_x5hz.py reproduces the 17 rows above byte for byte, emulated, x5hf_check 18/18) */
    { { 1803, 3520, 1600,  29,  63,   1,   1, 1620,  720, 150, 180 }, 4,  9,  720,   0, 320,   4,   9, 320 },   /* 3.5K 2.20 Full: gate 02CF0CA8 end +3455700, error 0.0 %, copy 6.02 MB */
};
#define X5Z_N ((int)(sizeof(x5z_tab) / sizeof(x5z_tab[0])))
/* X5HF (02.12.2026): the X5HZ path (V stage 1:1, rows repeated p -> q in the x5cp copy) with a canvas
 * up to 1920 px (on HDMI = the whole screen; 1620 px = "a small rectangle"). Same struct and the same 18 sets as x5z_tab.
 * Generated by x5hf_emu.py (largest width <= 1920, multiple of 4, crop <= 4 rows, aspect error <= 1.6 %; emulated 17/17:
 * 0 asserts cmd2 + per frame, V bypass 0x80000000, LCD out, histogram window inside, EDMAC0 within the buffer, DEV capacity) and checked by
 * x5hf_check.py (EDMAC copy simulation byte-exact with the O4 geometry of the set, no read/write overlap inside a transfer, highest write
 * < X5Z_DEV_USABLE, per-frame asserts 0 also in the transition placements (150,0) / (150,y) / (x,0)) - do not edit by hand.
 * Not measured on the camera: the inst2 V stage at 1:1 above 1620 px (X5HZ 1620 clean [M FX519/520], 1x3 2.46 topology 0 at 1920 clean [M])
 * and the REC cost of the larger copy (+6..+17 % bytes) => a row is used by default only when verified on the camera (x5f_ver below);
 * the other rows only with the test switch lvfix_x5hf_on (lvfix.c): bit 0 = all rows of the 1x1 Full sets, bit 1 = the X0 Full / Full half
 * rows at the end (O4 sets, the same copy; generated by x0hf_emu.py, emulated 6/6;
 * predicted REC cost much larger => separate bit). */
static const x5z_t x5f_tab[] = {
    /* { set, rec w, h, inst2 hn, hd, vn, vd, W, H, x, y }, p, q, read rows (y0' + H), y0', ch', LCD V n, d, LCD out */
    { { 1649, 3264, 1836,  10,  17,   1,   1, 1920, 1072,   0,   4 }, 3, 16, 1072,   0, 201,  19,  51, 399 },   /* 3.3K 16:9 Full K9: gate 042F0F00 end +4131840, error 0.8 %, copy 7.30 MB */
    { { 1643, 3264, 1836,  19,  34,   1,   1, 1824,  990,  48,  45 }, 8, 22,  992,   2, 360,  75, 187, 397 },   /* 3.3K 16:9 K5: gate 03DD0E40 end +3974304, error 1.5 %, copy 7.28 MB */
    { { 1643, 3264, 1366,  38,  65,   1,   1, 1908,  782,   6, 149 }, 8, 23,  828,  46, 272,   5,  13, 300 },   /* 3.3K 2.39: gate 030D0EE8 end +3575028, error 1.6 %, copy 5.72 MB */
    { { 1643, 3264, 1388,  34,  59,   1,   1, 1880,  782,  20, 149 }, 6, 17,  826,  44, 276,   7,  18, 304 },   /* 3.3K 2.35: gate 030D0EB0 end +3575000, error 1.4 %, copy 5.73 MB */
    { { 1643, 3072, 1728,  31,  53,   1,   1, 1796,  989,  62,  45 }, 8, 23,  999,  10, 344,  75, 184, 403 },   /* 3K 16:9: gate 03DC0E08 end +3970436, error 1.5 %, copy 7.23 MB */
    { { 1643, 3072, 1286,   5,   8,   1,   1, 1920,  817,   0, 131 }, 6, 19,  870,  53, 258,  10,  27, 302 },   /* 3K 2.39: gate 03300F00 end +3640320, error 1.4 %, copy 5.89 MB */
    { { 1643, 3072, 1308,   5,   8,   1,   1, 1920,  817,   0, 131 }, 6, 19,  870,  53, 258,  10,  27, 302 },   /* 3K 2.35: gate 03300F00 end +3640320, error 1.3 %, copy 5.89 MB */
    { { 1643, 2880, 1620,  23,  36,   1,   1, 1840, 1012,  40,  34 }, 7, 22, 1034,  22, 322,  35,  88, 402 },   /* 2.8K 16:9: gate 03F30E60 end +4016560, error 1.5 %, copy 7.30 MB */
    { { 1643, 2880, 1206,   2,   3,   1,   1, 1920,  800,   0, 140 }, 3, 10,  862,  62, 240,   3,   8, 300 },   /* 2.8K 2.39: gate 031F0F00 end +3609600, error 0.2 %, copy 5.73 MB */
    { { 1643, 2880, 1226,   2,   3,   1,   1, 1920,  820,   0, 130 }, 3, 10,  879,  59, 246,   3,   8, 307 },   /* 2.8K 2.35: gate 03330F00 end +3648000, error 0.2 %, copy 5.87 MB */
    { { 1643, 2560, 1440,  61,  84,   1,   1, 1856, 1025,  32,  27 }, 7, 25, 1064,  39, 287,  28,  71, 404 },   /* 2.5K 16:9: gate 04000E80 end +4039616, error 1.5 %, copy 7.27 MB */
    { { 1643, 2560, 1072, 121, 161,   1,   1, 1920,  810,   0, 135 }, 4, 15,  885,  75, 216,  80, 213, 304 },   /* 2.5K 2.39: gate 03290F00 end +3628800, error 0.1 %, copy 5.72 MB */
    { { 1643, 2560, 1090, 121, 161,   1,   1, 1920,  810,   0, 135 }, 4, 15,  884,  74, 216,  80, 213, 304 },   /* 2.5K 2.35: gate 03290F00 end +3628800, error 0.1 %, copy 5.72 MB */
    { { 1643, 1920, 1080,  79,  80,   1,   1, 1896, 1054,  12,  13 }, 7, 34, 1128,  74, 217,  22,  57, 406 },   /* 2K 16:9 Full: gate 041D0ED0 end +4097256, error 1.4 %, copy 7.24 MB */
    { { 1643, 1920, 1280,  11,  13,   1,   1, 1624, 1050, 148,  15 }, 6, 25, 1106,  56, 252,   9,  20, 472 },   /* 2K 3:2: gate 04190CB0 end +4089304, error 1.5 %, copy 7.32 MB */
    { { 1803, 3520, 1472,   6,  11,   1,   1, 1920,  784,   0, 148 }, 3,  8,  804,  20, 294,   3,   8, 294 },   /* 3.5K 2.39 Full: gate 030F0F00 end +3578880, error 0.0 %, copy 6.36 MB */
    { { 1803, 3520, 1498,   6,  11,   1,   1, 1920,  800,   0, 140 }, 3,  8,  817,  17, 300,   3,   8, 300 },   /* 3.5K 2.35 Full: gate 031F0F00 end +3609600, error 0.0 %, copy 6.49 MB */
    { { 1803, 3520, 1600,   6,  11,   1,   1, 1920,  848,   0, 116 }, 3,  8,  849,   1, 318,   3,   8, 318 },   /* 3.5K 2.20 Full: gate 034F0F00 end +3701760, error 0.0 %, copy 6.88 MB (gen_x5hf.py, x5hf_check 23/23) */
    /* X0 Full / Full half (lever bit 1; X0HF, x0hf_tab.inc - generated, do not edit by hand). 3K 1.60 Full half 1549 (1780x1080 @70,0)
     * left out: in the transition placement x 150 (entry before x5h_ptick, restore of x5t_off) its last row would end 20 B past the 1080-row
     * HDMI buffer (x5hf_check.py, R3 invariant) => 1549 stays X5HC. */
    { { 2031, 4096, 1510,  15,  31,   1,   1, 1920,  700,   0, 190 }, 3, 10,  701,   1, 210,   8,  21, 266 },   /* 4K 2.71 Full: gate 02BB0F00 end +3417600, error 1.5 %, copy 6.39 MB */
    { { 2029, 4096, 1510,  15,  31,   1,   1, 1920,  702,   0, 189 }, 3, 13,  703,   1, 162,  49, 130, 264 },   /* 4K 2.71 Full half: gate 02BD0F00 end +3421440, error 0.2 %, copy 6.21 MB */
    { { 1905, 3840, 1536,   2,   4,   1,   1, 1920,  760,   0, 160 }, 2,  5,  760,   0, 304,   3,   8, 285 },   /* UHD 2.50 Full: gate 02F70F00 end +3532800, error 0.0 %, copy 7.12 MB */
    { { 1909, 3840, 1536,   2,   4,   1,   1, 1920,  756,   0, 162 }, 2,  9,  756,   0, 168,   3,   8, 283 },   /* UHD 2.50 Full half: gate 02F30F00 end +3525120, error 0.2 %, copy 6.56 MB */
    { { 1545, 3072, 1920,  37,  67,   1,   1, 1696, 1026, 112,  27 }, 7, 19, 1027,   1, 378,  22,  51, 442 },   /* 3K 1.60 Full: gate 04010D40 end +4043296, error 1.6 %, copy 7.62 MB */
};
#define X5F_TN ((int)(sizeof(x5f_tab) / sizeof(x5f_tab[0])))
/* X5HF rows verified on the camera (lvtest part "HDMI 1x1 width", REC A/B twice per set): canvas as predicted AND recording not shortened
 * (both arms reached the 40 s limit) => X5HF by default on HDMI. 3.3K 16:9 Full K9 is NOT here: recording 25 % shorter with X5HF
 * (783 -> 592 frames) => it keeps X5HZ 1620. Rows not listed keep X5HZ / X5HC until measured the same way. { set, recording w, h } */
static const uint16_t x5f_ver[][3] = { { 1643, 3264, 1366 } /* 3.3K 2.39 */, { 1803, 3520, 1472 } /* 3.5K 2.39 Full */,
    /* REC A/B on HDMI (lvtest part "HDMI 1x1 REC", 12 bit): 99-100 % of the frames of X5HZ, both arms at the 40 s limit */
    { 1643, 3264, 1388 } /* 3.3K 2.35 */, { 1803, 3520, 1498 } /* 3.5K 2.35 */, { 1803, 3520, 1600 } /* 3.5K 2.20 */,
    { 1643, 3072, 1728 }, { 1643, 3072, 1286 }, { 1643, 3072, 1308 } /* 3K 16:9 / 2.39 / 2.35 */,
    { 1643, 2880, 1620 }, { 1643, 2880, 1206 }, { 1643, 2880, 1226 } /* 2.8K */,
    { 1643, 2560, 1440 }, { 1643, 2560, 1072 }, { 1643, 2560, 1090 } /* 2.5K */, { 1643, 1920, 1080 } /* 2K 16:9 */ };
static uint32_t x5f_allow(uint32_t set, uint32_t rec)   /* X5HF classes allowed for this set: bit 1 = 1x1 Full row, bit 2 = X0 row (x5h_find_z selector bits) */
{
    const uint32_t l = (uint32_t)lvfix_x5hf_on;
    if (l & 4u) return 0u;   /* test arm A: X5HZ / X5HC only */
    uint32_t v = (l & 1u) ? 2u : 0u;
    for (int i = 0; !v && i < (int)(sizeof(x5f_ver) / sizeof(x5f_ver[0])); i++)
        if (x5f_ver[i][0] == set && x5f_ver[i][1] == (rec >> 16) && x5f_ver[i][2] == (rec & 0xFFFFu)) v = 2u;
    return v | ((l & 2u) << 1);
}
static const int x5hz_on = 1;   /* X5HZ arming (by design ON; never arms without a passing Z-test) */
static volatile uint32_t x5z_zok = 0, x5z_zres = 0, x5z_zt = 0, x5z_act = 0, x5z_zbad[3];   /* Z-test: 0 not run, 1 = OK, 3 = failed => X5HC; act = te2 with zoom */
static volatile uint32_t x5z_zml = 0;   /* Z-test also on the ML channels 0x19/0x11 (copy during 1x1 playback = pml): 0 not run, 1 OK, 3 failed (then the player uses X5HC) */
/* The 1x1 player on HDMI copies through the ML channels 0x19/0x11 (pml); zoom had not run on them, hence the separate Z-test.
 * x5hz_pl: 0 = player sets (crop_rec override 4) without zoom = X5HC 1280 (copy R = path verified on LCD, measured);
 * 1 = zoom in the player too, only when the ML channel Z-test passed (x5z_zml 1). Applies when te2 is written before an LV restart
 * (switching through the player always restarts); playback in the SAME set as the live preview has no restart => the live preview
 * zoom stays (hold). */
static const int x5hz_pl = 1;   /* by design the player on HDMI also uses 1620 */
extern int __attribute__((weak)) crop_mood_play_now(void);   /* crop_rec: 4 = 1x1 player override */
static volatile uint32_t x5z_plb = 0, x5z_plbn = 0;   /* last te2 choice for the player blocked the zoom / number of such te2 writes */
static inline int x5z_plblk(void) { return &crop_mood_play_now && crop_mood_play_now() == 4 && (!x5hz_pl || x5z_zml != 1u); }
/* The copy geometry switches only at the restart boundary (a1 not running - cm_a1_off before every crop_rec re-init), not when te2 is
 * written (EEKO reads te2 only in cmd2 = path init); the copy also triples only when gate C0F04010 = canvas of the set (lvfix.c
 * x5cp_task, x5z_gate). Measured: writing te2 without a restart => EEKO ran 70 s with the old canvas. */
static volatile uint32_t x5z_pend = 0, x5z_pp = 0, x5z_pq = 0, x5z_py0 = 0, x5z_pch = 0, x5z_pgate = 0, x5z_apn = 0, x5z_hold = 0, x5z_pf = 0;   /* pf = pending geometry is X5HF */
static const int x5h_cv = 0, x5h_hdmi = 1;   /* decided switches: X5H on HDMI on by default (fallback => Centre) */
static const int x5hc_pos = 1;   /* X5HC: 1 = centre the canvas after the gate (x5h_ptick), 0 = 150,0 */
static volatile uint32_t x5h_wr = 0, x5h_wn = 0, x5h_trip = 0, x5h_set_t = 0, x5h_logq = 0, x5h_trip_dt = 0;   /* trip_dt = ms since entering x5 */
volatile uint32_t lvfix_x5h = 0;   /* export (lvplay weak): 1 = HDMI switch on, no fallback trip, HDMI 1080 verified => the 1x1 player may use HDMI */
static const x5h_t * __attribute__((noinline)) x5h_find_z(uint32_t set, uint32_t rec, uint32_t z)   /* z: 0 X5HC; bit 0 X5HZ rows; bit 1 / bit 2 X5HF rows of a 1x1 Full / X0 set first */
{
    if (!rec) return 0;
    if (z & (X5_X0(set) ? 4u : 2u)) for (int i = 0; i < X5F_TN; i++) if (x5f_tab[i].g.set == set && x5f_tab[i].g.w == (rec >> 16) && x5f_tab[i].g.h == (rec & 0xFFFFu)) return &x5f_tab[i].g;
    if (z) for (int i = 0; i < X5Z_N; i++) if (x5z_tab[i].g.set == set && x5z_tab[i].g.w == (rec >> 16) && x5z_tab[i].g.h == (rec & 0xFFFFu)) return &x5z_tab[i].g;
    for (int i = 0; i < X5H_N; i++) if (x5h_tab[i].set == set && x5h_tab[i].w == (rec >> 16) && x5h_tab[i].h == (rec & 0xFFFFu)) return &x5h_tab[i];
    return 0;
}
static const x5z_t *x5z_of(const x5h_t *xh) { return (xh && ((xh >= &x5z_tab[0].g && xh <= &x5z_tab[X5Z_N - 1].g) || (xh >= &x5f_tab[0].g && xh <= &x5f_tab[X5F_TN - 1].g))) ? (const x5z_t *)xh : 0; }   /* X5HZ or X5HF row */
static uint32_t x5z_kind(const x5z_t *zz) { return !zz ? 0u : (zz >= &x5f_tab[0] && zz <= &x5f_tab[X5F_TN - 1]) ? (X5_X0(zz->g.set) ? 4u : 2u) : 1u; }   /* x5z_act: 0 none, 1 X5HZ, 2 X5HF 1x1 Full, 4 X5HF X0 */
static int t4_has(uint32_t set, uint32_t rec);   /* T4 row exists and T4 is allowed => no zoom copy */
static int x5z_want(uint32_t set, uint32_t rec) { return (!t4_has(set, rec) && x5hz_on && x5z_zok == 1u && lvfix_out_lcd() != 1 && r5cp_lk && !x5z_plblk()) ? (int)(1u | x5f_allow(set, rec)) : 0; }   /* HDMI + Z-test OK + own channels; the player only with the switch and the ML Z-test; selector for x5h_find_z (X5HF only where allowed: verified row or test switch) */
/* T4: wide X0 canvas on HDMI without any extra EDMAC copy. The canvas is made from the LCD branch output (te2 +0xCC 1, +0xD0 4): LCD fraction
 * -> TFT buffer -> window -> inst2 magnifying both H and V. When both magnify, EEKO runs V before H (var 1), so the V stage works on the narrow
 * rows (<= 1152 px = Canon native x5) and the 1280 px limit of X5HC does not apply. On HDMI nobody shows the TFT buffer, so the LCD output may be
 * wider than 720 px: the limit is its 720x480x2 B (start (480 - h) / 2 rows * 2W, ROM EEKO FUN_01e1827e). V <= 3.4 (Canon max 45/16).
 * Generated and checked by analysis_t4w/gen_t4.py (emulated 24/24, exact ratios only - a fractional LCD width shears the image: 0 asserts, TFT and HDMI buffers in range in every transition placement). */
typedef struct { x5h_t g; uint16_t rw, rh, fn, fd, wx, wy, ww, wh; } t4_t;   /* canvas; LCD read w x h, LCD fraction, window in the LCD output */
static const t4_t t4_tab[] = {
    { { 2031, 4096, 1510,   2,   1, 179,  53, 1920,  716,   0, 182 }, 3968, 224,  15,  62,   0,   0,  960, 212 },   /* 4K 2.71 Full: V x3.38, LCD 960x224 */
    { { 2029, 4096, 1510,  93,  64, 139,  41, 1488,  556, 216, 262 }, 3968, 176,   8,  31,   0,   0, 1024, 164 },   /* 4K 2.71 Full half: V x3.39, LCD 1024x176 */
    { { 2027, 4096, 1510,  32,  13, 176,  61, 1920,  704,   0, 188 }, 2032, 384,  50, 127,  10,  70,  780, 244 },   /* 4K 2.71 Half: V x2.89, LCD 800x384 */
    { { 1905, 3840, 1536,  77,  34,   5,   2, 1920,  760,   0, 160 }, 3904, 320,  27, 122,   4,   0,  848, 304 },   /* UHD 2.50 Full: V x2.50, LCD 864x320 */
    { { 1909, 3840, 1536, 181, 125,  95,  28, 1448,  570, 236, 255 }, 3904, 176,  16,  61,   4,   0, 1000, 168 },   /* UHD 2.50 Full half: V x3.39, LCD 1024x176 */
    { { 1907, 3840, 1536,  32,  13, 255,  88, 1920,  765,   0, 157 }, 2032, 384,  50, 127,  10,  60,  780, 264 },   /* UHD 2.50 Half: V x2.90, LCD 800x384 */
    { { 1545, 3072, 1920,  29,  13,  54,  19, 1740, 1080,  90,   0 }, 3136, 384,  25,  98,   4,   0,  780, 380 },   /* 3K 1.60 Full: V x2.84, LCD 800x384 */
    { { 1549, 3072, 1920, 145, 117,  17,   5, 1160,  714, 380, 183 }, 3136, 224,  15,  49,   6,   0,  936, 210 },   /* 3K 1.60 Full half: V x3.40, LCD 960x224 */
    { { 1547, 3072, 1920, 144,  61,  60,  23, 1728, 1080,  96,   0 }, 2032, 432,  47, 127,  10,   9,  732, 414 },   /* 3K 1.60 Half: V x2.61, LCD 752x432 */
    /* 1x1 Full (sets that otherwise run the X5HZ / X5HF zoom copy of 5-7 MB per frame); 3.3K 16:9 Full = 1643 (crop_rec cm_fs_sharp); Full half 1649 has too few rows (201) and keeps the copy */
    { { 1643, 3264, 1836,  12,   5,  41,  14, 1920, 1066,   0,   7 }, 3264, 368,  25, 102,   0,   0,  800, 364 },   /* 3.3K 16:9 K5: V x2.93, LCD 800x368 */
    { { 1643, 3264, 1366,  12,   5, 115,  39, 1920,  805,   0, 137 }, 3264, 368,  25, 102,   0,  45,  800, 273 },   /* 3.3K 2.39: V x2.95, LCD 800x368 */
    { { 1643, 3264, 1388,  12,   5,  68,  23, 1920,  816,   0, 132 }, 3264, 368,  25, 102,   0,  43,  800, 276 },   /* 3.3K 2.35: V x2.96, LCD 800x368 */
    { { 1643, 3072, 1728, 120,  47,  72,  23, 1920, 1080,   0,   0 }, 3264, 368,  25, 102,  26,   9,  752, 345 },   /* 3K 16:9: V x3.13, LCD 800x368 */
    { { 1643, 3072, 1286, 120,  47, 134,  43, 1920,  804,   0, 138 }, 3264, 368,  25, 102,  26,  53,  752, 258 },   /* 3K 2.39: V x3.12, LCD 800x368 */
    { { 1643, 3072, 1308, 120,  47,  91,  29, 1920,  819,   0, 130 }, 3264, 368,  25, 102,  26,  51,  752, 261 },   /* 3K 2.35: V x3.14, LCD 800x368 */
    { { 1643, 2880, 1620, 119,  44, 216,  65, 1904, 1080,   8,   0 }, 3264, 368,  25, 102,  50,  20,  704, 325 },   /* 2.8K 16:9: V x3.32, LCD 800x368 */
    { { 1643, 2880, 1206,  30,  11,  73,  22, 1920,  803,   0, 138 }, 3264, 368,  25, 102,  50,  61,  704, 242 },   /* 2.8K 2.39: V x3.32, LCD 800x368 */
    { { 1643, 2880, 1226,  30,  11, 136,  41, 1920,  816,   0, 132 }, 3264, 368,  25, 102,  50,  59,  704, 246 },   /* 2.8K 2.35: V x3.32, LCD 800x368 */
    { { 1643, 2560, 1440, 145,  52,  17,   5, 1740,  986,  90,  47 }, 3264, 368,  25, 102,  90,  38,  624, 290 },   /* 2.5K 16:9: V x3.40, LCD 800x368 */
    { { 1643, 2560, 1072, 217,  78,  61,  18, 1736,  732,  92, 174 }, 3264, 368,  25, 102,  90,  75,  624, 216 },   /* 2.5K 2.39: V x3.39, LCD 800x368 */
    { { 1643, 2560, 1090, 217,  78, 105,  31, 1736,  735,  92, 172 }, 3264, 368,  25, 102,  90,  73,  624, 217 },   /* 2.5K 2.35: V x3.39, LCD 800x368 */
    { { 1803, 3520, 1472, 106,  47, 197,  74, 1908,  788,   6, 146 }, 3584, 320,  27, 112,  12,  19,  846, 296 },   /* 3.5K 2.39: V x2.66, LCD 864x320 */
    { { 1803, 3520, 1498, 106,  47,   8,   3, 1908,  800,   6, 140 }, 3584, 320,  27, 112,  12,  17,  846, 300 },   /* 3.5K 2.35: V x2.67, LCD 864x320 */
    { { 1803, 3520, 1600, 106,  47, 213,  80, 1908,  852,   6, 114 }, 3584, 320,  27, 112,  12,   0,  846, 320 },   /* 3.5K 2.20: V x2.66, LCD 864x320 */
};
static const t4_t *t4_row(uint32_t set, uint32_t rec) { for (int i = 0; i < (int)(sizeof(t4_tab) / sizeof(t4_tab[0])); i++) if (t4_tab[i].g.set == set && t4_tab[i].g.w == (rec >> 16) && t4_tab[i].g.h == (rec & 0xFFFFu)) return &t4_tab[i]; return 0; }
static int t4_allow(void) { return (lvfix_x5hf_on & 8) || !(lvfix_x5hf_on & 7); }   /* default; the old canvases (X5HC / X5HZ / X5HF) only with test bits 0-2 alone */
static int t4_has(uint32_t set, uint32_t rec) { return t4_allow() && !hv8_ret && !x5h_trip && t4_row(set, rec) != 0; }
int lvfix_t4_ok(uint32_t set, uint32_t rec) { return t4_allow() && (!hv8_ret || hv8_ret == -99) && !x5h_trip && t4_row(set, rec) != 0; }   /* export (crop_rec weak): the set runs on HDMI without the zoom copy (-99 = the frame hook comes with the first tick) */
static const t4_t *t4_cur = 0;   /* row set up at the last LV init */
static const x5h_t * __attribute__((noinline)) x5h_find(uint32_t set, uint32_t rec) { if (t4_on && t4_cur && t4_cur->g.set == set && t4_cur->g.w == (rec >> 16) && t4_cur->g.h == (rec & 0xFFFFu)) return &t4_cur->g; return x5h_find_z(set, rec, x5t_w ? x5z_act : (uint32_t)x5z_want(set, rec)); }   /* canvas geometry of the ACTIVE te2 write */
static int x5h_hdmi_ver(void)   /* HDMI 1080 verified: HPD HDMI 1, AV 0, Evf path 3, last confirmed te2 row = x1 (1,0) or x5 (5,0) (not INFO / mirroring) */
{
    if (hdmi_code < 5 || MEM(HP_HPD_HDMI) != 1u || MEM(HP_HPD_AV) != 0u || hp_pdm() != 3u) return 0;
    const uint32_t mi = hp_mi, i = (mi >> 16) & 0xFFu;
    return mi != 0xFFFFFFFFu && (mi & 0xFFFFu) == 0u && (mi >> 24) == 3u && (i == TE2_LCD_I || i == 5u);
}
int lvfix_x5h_ok(uint32_t set, uint32_t rec) { return x5h_hdmi && !x5h_trip && x5h_hdmi_ver() && x5h_find(set, rec) != 0; }   /* export (crop_rec weak): the set may use HDMI */
static void x5_te2_tick(void)
{
    uint32_t want = x5t_w, wrec = x5t_rec;
    if (!RECORDING) want = (&crop_preset_index && (crop_preset_index == 3 || crop_preset_index == 5) && &crop_x5_w_req && x5w_find((uint32_t)crop_x5_w_req)
                            && (lvfix_out_lcd() == 1 || lvfix_x5h_ok((uint32_t)crop_x5_w_req, &crop_x5_rec_req ? (uint32_t)crop_x5_rec_req : 0u))) ? (uint32_t)crop_x5_w_req : 0u;   /* + 3.5K (set 1795); only on a verified LCD (otherwise native rows = Centre); X5H: + verified HDMI 1080 with an X5H set */
    if (!RECORDING) wrec = (want && &crop_x5_rec_req) ? (uint32_t)crop_x5_rec_req : 0u;   /* recording geometry (te2 crop) */
    /* X5HZ: a zoom-only change (same set and recording) in an already running mode => applied at the next set / recording change (that one
     * restarts LV); while EEKO has not taken over the active te2 (gate != its canvas, a1 not running - e.g. LV start in Centre)
     * or outside LV it may apply at once (the next path init reads the new te2). Never during REC. */
    const x5h_t *cur = (x5t_w && x5t_rec) ? x5h_find(x5t_w, x5t_rec) : 0;   /* geometry of the active te2 - hold it only when EEKO has already taken it over (gate = its canvas) */
    const uint32_t adopted = (cur && (uint32_t)shamem_read(0xC0F04010u) == ((((uint32_t)cur->H - 1u) << 16) | (2u * cur->W))) ? 1u : 0u;
    const uint32_t hold = (RECORDING || (want == x5t_w && wrec == x5t_rec && x5t_w && lv && (a1a_st == A1A_ON || adopted))) ? 1u : 0u;
    if (hold && want) { const uint32_t zs = (uint32_t)x5z_want(want, wrec), zk = (zs & 6u) ? x5z_kind(x5z_of(x5h_find_z(want, wrec, zs))) : zs; if (zk != x5z_act) x5z_hold++; }   /* zoom choice differs from the held one (X5HF: kind of the row it would pick) */
    const x5h_t *xh = want ? x5h_find_z(want, wrec, hold ? x5z_act : (uint32_t)x5z_want(want, wrec)) : 0;
    uint32_t xw = (xh && (lvfix_out_lcd() != 1 || x5h_cv)) ? 1u : 0u;   /* X5H: on HDMI ALWAYS (lvfix_x5h_ok guaranteed the row), on LCD only with the step 1 switch (x5h_cv) */
    if (RECORDING) xw = x5h_wr;   /* during REC the set of the clip stays unchanged */
    const x5rc_t *zq = want ? x5rc_find(want, wrec) : 0;
    const x5z_t *zz = (xw && lvfix_out_lcd() != 1) ? x5z_of(xh) : 0;   /* X5HZ set (HDMI only) */
    if (zz && (!zq || zz->y0 < zq->y0 || zz->y0 + zz->ch > zq->y0 + zq->ch || !zz->p || zz->ch % zz->p || (uint32_t)zz->ch * zz->q / zz->p != zz->g.H
               || zz->rows != zz->y0 + zz->g.H || !x5_o4(want))) { x5z_bad++; zz = 0; xh = x5h_find_z(want, wrec, 0u); }   /* mismatch with x5rc => X5HC */
    if (!zz && x5z_of(xh)) xh = x5h_find_z(want, wrec, 0u);   /* LCD step 1 with an X5HZ set => X5HC */
    const uint32_t zw = x5z_kind(zz);   /* 0 / 1 X5HZ / 2 X5HF 1x1 Full / 4 X5HF X0 */
    if (want == x5t_w && wrec == x5t_rec && xw == x5h_wr && zw == x5z_act) return;
    if (x5t_w) {   /* restore (the histogram window is restored by x5_hist_tick) */
        x5z_act = 0; x5z_pq = 0; x5z_pend = 1;   /* X5HZ: the copy continues per the last path init (gate), switched off at the restart boundary (x5z_tick) */
        lvfix_x5hf_n[X5F_ACT] = 0u; lvfix_x5hf_n[X5F_GATE] = 0u;
        x5hb_H = 0;   /* X5H-B: disarm the develop job hook BEFORE restoring te2 */
        for (uint32_t i = 0; i < x5t_n; i++) for (int k = 0; k < X5T_NO; k++) te2_w(x5t_rw[i] + x5t_off[k], x5t_sv[i][k]);
        x5t_n = 0; x5t_w = 0; x5t_rest++; x5h_wr = 0;   /* X5H: the restore also restored the canvas ratios (+0x48..+0x54 in x5t_off) */
        x5t_out = 0; x5t_rec = 0;
        x5ta_restore();   /* leave T-A (EEKO reads the table only in cmd2 = path setup via the ssd hook => harmless at runtime) */
    }
    if (!want) return;
    for (uint32_t ii = 0; ii < 7u; ii++) {   /* only the te2 table (i < 7, j < 5); ii 7 = neighbouring table (no key match there, eeko_main.bin) */
            const uint32_t jj = TE2_ZOOM_LCD_J;   /* only the LCD magnifier column; the HDMI/AV rows (5,1..3) also have key 1152/768 - the LCD canvas there = write outside the buffer (emulated) */
            uint32_t rw = (TE2R_BASE + ii * 0x488u + jj * 0xE8u) | 0x40000000u;   /* uncached alias */
            if (MEM(rw) != 1152u || MEM(rw + 0x08u) != 768u || MEM(rw + 0x28u) != 1152u || MEM(rw + 0x2Cu) != 768u
                || MEM(rw + 0x38u) != 5u || MEM(rw + 0x3Cu) != 8u || MEM(rw + 0x40u) != 5u || MEM(rw + 0x44u) != 8u || x5t_n >= X5T_N) continue;
            for (int k = 0; k < X5T_NO; k++) x5t_sv[x5t_n][k] = MEM(rw + x5t_off[k]);
            { const x5w_t *ee = x5w_find(want); uint32_t sw = ee ? (ee->lw ? ee->lw : ee->sw) : want;   /* the LCD reads the whole X row */
              te2_w(rw + 0x00u, sw); te2_w(rw + 0x04u, sw); te2_w(rw + 0x28u, sw);    /* input + crop width */
              if (ee && ee->cx) { te2_w(rw + 0x20u, ee->cx); te2_w(rw + 0x28u, sw - 2u * ee->cx); } }   /* LCD column crop without chroma (1637); +0x20 is in x5t_off => restoring native restores it */
            const x5w_t *e = x5w_find(want);   /* H decimation (0 /1, 1 /2, 3 /4) + fraction => 720; V the same scale (V decimation only when the width after H decimation <= 1024) */
            te2_w(rw + 0x30u, e->hd); te2_w(rw + 0x38u, e->hn); te2_w(rw + 0x3Cu, e->hdn);
            te2_w(rw + 0x34u, e->vd); te2_w(rw + 0x40u, e->vn); te2_w(rw + 0x44u, e->vdn);
            te2_w(rw + 0x48u, e->i2n); te2_w(rw + 0x4Cu, e->i2d); te2_w(rw + 0x50u, e->i2n); te2_w(rw + 0x54u, e->i2d);   /* canvas <= 1920x1080 */
            if (xw) { te2_w(rw + 0x48u, xh->hn); te2_w(rw + 0x4Cu, xh->hd); te2_w(rw + 0x50u, xh->vn); te2_w(rw + 0x54u, xh->vd); }   /* X5HC: canvas W x H (H downscale => per-frame order unchanged, emulated); placement later in x5h_ptick */
            if (e->l1b) { te2_w(rw + 0x08u, 376u); te2_w(rw + 0x0Cu, 376u); te2_w(rw + 0x2Cu, 376u); }   /* the LCD read 768 rows from a 376-row output => foreign memory at the bottom (measured): V input = L1 output */
            if (e->h) { uint32_t v = (e->at == 2u) ? (uint32_t)o4p_of(want)->h : e->h - 16u;   /* O4 block of the selected set (1639 608 / 1799 576) */ te2_w(rw + 0x08u, v); te2_w(rw + 0x0Cu, v); te2_w(rw + 0x2Cu, v); x5hh_te2++; }
            {   const x5rc_t *q = x5rc_find(want, wrec);   /* crop to the recording (input +0x00/+0x08 unchanged = full develop output) */
                if (q) { te2_w(rw + 0x20u, q->x0); te2_w(rw + 0x24u, q->y0); te2_w(rw + 0x28u, q->cw); te2_w(rw + 0x2Cu, q->ch);
                         te2_w(rw + 0x30u, q->hd); te2_w(rw + 0x38u, q->hn); te2_w(rw + 0x3Cu, q->hdn); te2_w(rw + 0x34u, q->vd); te2_w(rw + 0x40u, q->vn); te2_w(rw + 0x44u, q->vdn); } }
            if (K5_LCD(want) && k5_lcdv && MEM(rw + 0x34u) == 9u) {   /* + K9 */   /* K5 fallback: 1 = same scale without code 9 (fraction x2*vn/vdn = upscale), 2/3 = no V scaling (default 3) */
                uint32_t vn = 0, vd = 0;
                if (k5_lcdv == 1u) { te2_w(rw + 0x34u, 0u); te2_w(rw + 0x40u, 2u * MEM(rw + 0x40u)); }
                else if (k5_lcdv == 4u && k5_vfrac(MEM(rw + 0x28u), o4p_of(want)->st, &vn, &vd)) { te2_w(rw + 0x34u, 0u); te2_w(rw + 0x40u, vn); te2_w(rw + 0x44u, vd); k5_vup_n++; k5_vup_nd = vn << 16 | vd; }
                else { te2_w(rw + 0x34u, 0u); te2_w(rw + 0x40u, 1u); te2_w(rw + 0x44u, 1u); }
                }   /* O4: the LCD reads only the upper block (608 rows) - decoupled from the develop height 1264 (measured + emulated cmd2/LCD) */   /* V input = develop output (emu_lcd: 720x405 / 720x394) */
            if (zz) { te2_w(rw + 0x24u, zz->y0); te2_w(rw + 0x08u, zz->rows); te2_w(rw + 0x0Cu, zz->rows); te2_w(rw + 0x2Cu, zz->g.H);   /* X5HZ: crop y0'/H, read y0' + H */
                      te2_w(rw + 0x34u, 0u); te2_w(rw + 0x40u, zz->la); te2_w(rw + 0x44u, zz->lb); }   /* LCD V fraction => LCD out (emulated); inst2 = xh (zz->g, V 1/1) above */
            x5t_rw[x5t_n++] = rw;
        }
    if (!x5t_n) return;
    {   const x5rc_t *q = x5rc_find(want, wrec); const x5w_t *e0 = x5w_find(want);
        if (wrec && !q) x5rc_miss++; else if (q) x5rc_n++;
        x5t_out = q ? q->out : e0 ? e0->out : 0u;
        if (K5_LCD(want) && k5_lcdv >= 2u) { uint32_t vn = 0, vd = 0; const uint32_t ch = q ? q->ch : (uint32_t)o4p_of(want)->h, cw = q ? q->cw : 3264u;   /* + K9 */
            x5t_out = (k5_lcdv == 4u && k5_vfrac(cw, o4p_of(want)->st, &vn, &vd)) ? ch * vn / vd : ch; } }   /* V 1:1 => LCD height = crop; V upscale => floor(ch*n/d) (emulated) */   /* V 1:1 => LCD height = crop (bars and histogram window) */
    x5t_w = want; x5t_rec = wrec; x5t_set++;
    x5z_act = zw;   /* X5HZ: te2 canvas geometry (x5h_find, placement, histogram window); the copy only at the restart boundary (x5z_tick) */
    x5z_plb = (xw && lvfix_out_lcd() != 1 && x5z_plblk()) ? 1u : 0u; if (x5z_plb) x5z_plbn++;   /* player blocked the zoom (x5z_plblk) */
    if (zz) { x5z_py0 = zz->y0; x5z_pch = zz->ch; x5z_pp = zz->p; x5z_pgate = (((uint32_t)xh->H - 1u) << 16) | (2u * xh->W); x5z_pq = zz->q; x5t_out = zz->out; } else x5z_pq = 0;   /* x5t_out: LCD rows from ch' */
    x5z_pf = (zw & 6u) ? 1u : 0u;
    lvfix_x5hf_n[X5F_ACT] = zw; lvfix_x5hf_n[X5F_GATE] = zz ? x5z_pgate : 0u;   /* X5HF: which canvas the te2 write carries (lvtest checks it against C0F04010) */
    if (xw && lvfix_out_lcd() != 1) { if (zw & 6u) lvfix_x5hf_n[X5F_ARM]++; else if ((x5f_allow(want, wrec) & (X5_X0(want) ? 4u : 2u)) && (x5z_kind(x5z_of(x5h_find_z(want, wrec, 6u))) & 6u)) lvfix_x5hf_n[X5F_REF]++; }   /* X5HF allowed for the set, X5HF row exists, not armed */
    x5z_pend = 1;
    x5h_set++;   /* the histogram window is set by x5_hist_tick (at once and on every following tick) */
    x5h_wr = xw; if (xw) { x5h_wn++; x5h_set_t = (uint32_t)get_ms_clock() | 1u; } x5h_logq = 1;   /* X5H */
    if (xw && xh && lvfix_out_lcd() != 1 && x5t_out) { x5hb_W = xh->W; x5hb_y1 = x5t_out - 1u; x5hb_H = xh->H; }   /* X5H-B: HDMI only; H last = arming */
    else x5hb_H = 0;
}
/* T4 setup / restore: only here, in the ssd hook (LV init; LV is stopped and vramInit sends cmd2 right after), because EEKO reads the selectors
 * +0xCC / +0xD0 at every frame start too. Base = the X5HC te2 row written by x5_te2_tick; without T4 it stays as it is. */
static const uint8_t t4_off[] = { 0x0C, 0x20, 0x24, 0x28, 0x2C, 0x30, 0x34, 0x38, 0x3C, 0x40, 0x44, 0x48, 0x4C, 0x50, 0x54 };
#define T4_NO ((int)sizeof(t4_off))
static uint32_t t4_sv[sizeof(t4_off)], t4_seq = 0;   /* base values / x5t_set they belong to */
static void t4_ssd(void)
{
    const uint32_t rw = (TE2R_BASE + 5u * 0x488u) | 0x40000000u, rec = x5t_rec;
    if (t4_on) {
        t4_on = 0;
        for (uint32_t o = 0x58u; o <= 0x64u; o += 4u) te2_w(rw + o, 0u);
        te2_w(rw + 0xCCu, 0u); te2_w(rw + 0xD0u, 0u);
        if (t4_seq == x5t_set && x5t_w) {   /* x5_te2_tick has not rewritten the row since => put the X5HC values back */
            te2_w(rw + 0xE0u, 0u); te2_w(rw + 0xDCu, 150u);
            for (int k = 0; k < T4_NO; k++) te2_w(rw + t4_off[k], t4_sv[k]);
            const x5h_t *xh = x5h_find(x5t_w, rec);
            if (xh && x5hb_H) { x5hb_W = xh->W; x5hb_H = xh->H; }
            lvfix_x5hf_n[X5F_ACT] = 0u; lvfix_x5hf_n[X5F_GATE] = 0u;
        }
        t4_cur = 0;
    }
    if (!t4_allow()) return;
    const t4_t *t = t4_row(x5t_w, rec);
    const uint32_t no = hv8_ret != 0 ? 1u : x5h_trip ? 2u : (!x5t_w || !x5h_wr || !x5hb_H || x5t_n != 1u || x5t_rw[0] != rw || lvfix_out_lcd() == 1) ? 3u : x5z_act ? 4u : !t ? 5u : 0u;
    lvfix_x5hf_n[X5F_T4R] = no;
    if (no) return;
    const uint32_t v[sizeof(t4_off)] = { t->rh, 0u, 0u, t->rw, t->rh, 0u, 0u, t->fn, t->fd, 1u, 1u, t->g.hn, t->g.hd, t->g.vn, t->g.vd };
    for (int k = 0; k < T4_NO; k++) { t4_sv[k] = MEM(rw + t4_off[k]); te2_w(rw + t4_off[k], v[k]); }
    t4_seq = x5t_set;
    te2_w(rw + 0xE0u, 0u); te2_w(rw + 0xDCu, 0u);   /* centred by x5h_ptick after the gate */
    te2_w(rw + 0x58u, t->wx); te2_w(rw + 0x5Cu, t->wy); te2_w(rw + 0x60u, t->ww); te2_w(rw + 0x64u, t->wh);
    te2_w(rw + 0xCCu, 1u); te2_w(rw + 0xD0u, 4u);
    x5hb_W = t->g.W; x5hb_H = t->g.H; t4_hh = t->wh; t4_cur = t;
    lvfix_x5hf_n[X5F_ACT] = 8u; lvfix_x5hf_n[X5F_GATE] = (((uint32_t)t->g.H - 1u) << 16) | (2u * t->g.W); lvfix_x5hf_n[X5F_T4A]++;
    t4_on = 1u;   /* last: the frame hook acts from now on */
}
/* X5HC canvas placement (rl_task after x5_te2_tick, 10x/s): te2 (5,0) +0xE0/+0xDC = centre (x5h_tab) ONLY WHEN EEKO runs with the X5HC
 * canvas - gate C0F04010 = (H-1)<<16 | 2W from the last cmd2 (emulated). R3 invariant (as in h2y_tick, measured): an old canvas in flight
 * (native 1620x1080, up to 1920 wide) + new x/y would write past the row / past the buffer. Restore y 0 / x 150 = first field of x5t_off
 * (restored in x5_te2_tick BEFORE the ratios). Writing from the tick is allowed: 1 word = atomic, EEKO reads it at frame start and the gate
 * guarantees that every combination (old/new x, y) with the running canvas stays within 1920x1080. x5hc_pos 0 = 150,0.
 * Nothing after the power switch. */
static volatile uint32_t x5hp_n = 0, x5hp_wait = 0, x5hp_back = 0;
static void x5h_ptick(void)
{
    if (fx_pwr_ev || !x5h_wr || !x5t_n) return;
    const x5h_t *xh = x5h_find(x5t_w, x5t_rec);
    if (!xh) return;
    const uint32_t rw = x5t_rw[0], tx = x5hc_pos ? xh->x : 150u, ty = x5hc_pos ? xh->y : 0u;
    if (MEM(rw + 0xDCu) == tx && MEM(rw + 0xE0u) == ty) return;
    if (tx == 150u && ty == 0u) { te2_w(rw + 0xE0u, 0u); te2_w(rw + 0xDCu, 150u); x5hp_back++; return; }   /* like the restore: always in range */
    if ((uint32_t)shamem_read(0xC0F04010u) != ((((uint32_t)xh->H - 1u) << 16) | (2u * xh->W)) || tx + xh->W > 1920u || ty + xh->H > 1080u) { x5hp_wait++; return; }
    te2_w(rw + 0xE0u, ty); te2_w(rw + 0xDCu, tx); x5hp_n++;
}
static void r5cp_lock_get(void)   /* lock of channels 0x21/0x1D + connection 6; also created by the Z-test (measured: lock only with the O4 start => Z-test after 1st te2 write) */
{
    if (!r5cp_lk) { uint32_t ids[4] = { 0x00000000u + edmac_channel_to_index(R5_WCH), 0x00010000u + edmac_channel_to_index(R5_RCH), 0x00020006u, 0x00030006u }; r5cp_lk = CreateResLockEntry(ids, 4); }
}
static void x5z_fill(uint32_t b, uint32_t nr, uint32_t P)
{
    for (uint32_t y = 0; y < nr; y++) { volatile uint32_t *v = (volatile uint32_t *)((b + y * P) | 0x40000000u); for (uint32_t i = 0; i < P / 4u; i++) v[i] = 0xA5000000u ^ (y << 12) ^ i; }
}
static uint32_t x5z_check(uint32_t b, uint32_t P, uint32_t W, uint32_t rb0, uint32_t y0, uint32_t ch, uint32_t p, uint32_t q)   /* number of wrong output words y0..y0+H-1 */
{
    const uint32_t cB = q / p, nA = q - p * cB, H = ch * q / p;
    uint32_t bad = 0;
    for (uint32_t t = 0; t < H; t++) {
        const uint32_t m = t / q, r = t % q, k = m * p + (r < nA * (cB + 1u) ? r / (cB + 1u) : nA + (r - nA * (cB + 1u)) / cB);   /* source row of the crop (nearest neighbour) */
        const volatile uint32_t *v = (const volatile uint32_t *)((b + (y0 + t) * P) | 0x40000000u);
        const uint32_t sl = y0 + k, sr = rb0 + y0 + k;
        for (uint32_t i = 0; i < W / 4u; i++) { bad += v[i] != (0xA5000000u ^ (sl << 12) ^ i); bad += v[W / 4u + i] != (0xA5000000u ^ (sr << 12) ^ i); }
    }
    return bad;
}
static void x5z_ztest(void)
{
    if (x5z_zok || !x5hz_on || fx_pwr_ev || !lv || LV_PAUSED || RECORDING || gui_menu_shown() || lvfix_out_lcd() == 1
        || x5cp_busy || pa_x5 || ps.on) return;   /* + the whole player session */
    r5cp_lock_get();
    if (!r5cp_lk) return;   /* right after LV start (before the 1st te2 write of the set); also during O4: lock r5cp_lk serializes with the frame copy (< 1 ms) */
    uint32_t res = 0, tz = 0;
    for (uint32_t g = 0; g < 3u; g++) {   /* g 2 = pattern 2 -> 5 on the ML channels 0x19/0x11 */
        if (g == 2u && (!&edmac_memcpy_res_lock || !&edmac_memcpy_res_unlock)) { res |= 0x400u; break; }
        const uint32_t W = g == 1u ? 3584u : 3264u, P = 2u * W, p = g == 1u ? 4u : 2u, q = g == 1u ? 9u : 5u, Y0 = 2u, CH = 4u, RB0 = 6u;   /* R source rows 8..11, output rows 2..2+H-1, move L below it */
        const uint32_t NR = Y0 + CH * q / p + CH;   /* 16 / 15 rows (<= 108 kB) */
        uint8_t *m = fio_malloc(NR * P + 64u);
        if (!m) { res |= g == 2u ? 0x800u : 0x100u; continue; }   /* missing memory for the ML pattern does not change zok */
        const uint32_t b = ((uint32_t)m + 31u) & ~31u;
        x5z_fill(b, NR, P);
        if (g < 2u && (LockEngineResources(r5cp_lk) & 1u)) { res |= 0x200u; fio_free(m); break; }
        if (g == 2u) edmac_memcpy_res_lock();   /* lock as in x5cp_task pml (0x19/0x11 + connection 6) */
        const uint32_t t0 = (uint32_t)get_us_clock();
        const int e = g < 2u ? x5z_copy_buf(R5_RCH, R5_WCH, b, W, P, RB0, Y0, CH, p, q) : x5z_copy_buf(0x19u, 0x11u, b, W, P, RB0, Y0, CH, p, q);
        tz += (uint32_t)get_us_clock() - t0;
        if (g < 2u) UnLockEngineResources(r5cp_lk); else edmac_memcpy_res_unlock();
        const uint32_t bad = e ? 0x10000u + (uint32_t)e : x5z_check(b, P, W, RB0, Y0, CH, p, q);
        x5z_zbad[g] = bad;
        if (bad) res |= 1u << g;
        fio_free(m);
    }
    x5z_zres = res; x5z_zt = tz;
    x5z_zok = (res & 0x303u) ? 3u : 1u;   /* the live zoom depends only on the own channels (behaviour unchanged) */
    x5z_zml = (res & 0xC04u) ? 3u : 1u;
    DIAG_EV(LVFIX_EV_X5HZ, (uint32_t)get_ms_clock());   /* X5HZ Z-test log line (kit) */
}
static void x5z_tick(void)   /* rl_task (m0_tick): take over the pending copy geometry once a1 is not running (crop_rec re-init always goes via cm_a1_off) or outside LV */
{
    if (!x5z_pend || (lv && a1a_st == A1A_ON)) return;
    x5z_q = 0; x5z_y0 = x5z_py0; x5z_ch = x5z_pch; x5z_p = x5z_pp; x5z_H = x5z_pp ? x5z_pch * x5z_pq / x5z_pp : 0u; x5z_gate = x5z_pgate; x5z_f = x5z_pf; x5z_q = x5z_pq;   /* q last = arming */
    x5z_pend = 0; x5z_apn++; lvfix_x5hf_n[X5F_TAKE]++; lvfix_x5hf_n[X5F_ZMX] = 0u;
}
static void x5t0_sed(uint32_t *regs)   /* sed_hook */
{
    if (!x5t0_on) return;
    uint32_t ch = regs[0];
    if (ch >= X5_SED_N) return;
    x5_sed_n[ch]++; x5_sed_a[ch] = regs[1]; x5_sed_fl[ch] = regs[3];
    uint32_t p = regs[2];
    if (p >= 0x1000u && p < 0x20000000u && !(p & 3u)) { x5_sed_p[ch] = p; for (int k = 0; k < 11; k++) x5_sed_w[ch][k] = MEM(p + 4u * (uint32_t)k); }
}
static uint32_t cz0_hash(uint32_t a, uint32_t sz)
{
    uint32_t h = 2166136261u;
    if (a < 0x40000000u || a >= 0x60000000u || sz < 4096u) return 0u;
    for (uint32_t i = 0; i < 64u; i++) h = (h ^ MEM(((a & 0x1FFFFFFFu) | 0x40000000u) + (((sz / 64u) * i) & ~3u))) * 16777619u;
    return h;
}
int get_movie_cropmarks_rect(int *x1, int *x2, int *y1, int *y2); int kib_cropmarks_cfg(void); uint8_t *get_bvram_mirror(void);   /* core (KIB, cropmarks.c / bmp.c) */
static uint32_t cz5_m(uint32_t base, uint32_t pitch)
{
    if (!base || !pitch || pitch > 8000u) return 0xFFFFFFFFu;
    const uint32_t a = ((base & 0x1FFFFFFFu) + 900u * pitch + 2450u);   /* 2450 = 175 x 14 B (aligned to an 8 px block) */
    if (a < 0x00100000u || a + 64u > 0x1F000000u) return 0xFFFFFFFFu;
    const volatile uint16_t *w = (const volatile uint16_t *)(a | 0x40000000u);
    uint32_t px[32];
    for (uint32_t k = 0; k < 4u; k++) {
        const volatile uint16_t *q = w + 7u * k; uint32_t w0 = q[0], w1 = q[1], w2 = q[2], w3 = q[3], w4 = q[4], w5 = q[5], w6 = q[6];
        px[8u * k + 0u] = w0 >> 2; px[8u * k + 1u] = ((w0 & 3u) << 12) | (w1 >> 4); px[8u * k + 2u] = ((w1 & 0xFu) << 10) | (w2 >> 6); px[8u * k + 3u] = ((w2 & 0x3Fu) << 8) | (w3 >> 8);
        px[8u * k + 4u] = ((w3 & 0xFFu) << 6) | (w4 >> 10); px[8u * k + 5u] = ((w4 & 0x3FFu) << 4) | (w5 >> 12); px[8u * k + 6u] = ((w5 & 0xFFFu) << 2) | (w6 >> 14); px[8u * k + 7u] = w6 & 0x3FFFu;
    }
    uint32_t sm = 0; for (uint32_t i = 0; i < 30u; i++) sm += (px[i] > px[i + 2u]) ? px[i] - px[i + 2u] : px[i + 2u] - px[i];
    return sm / 30u;
}
static uint32_t x0_blk(uint32_t a)   /* sum of an 8 px 14-bit block (14 B, raw_pixblock as in cz5_m) from an uncached address */
{
    const volatile uint16_t *q = (const volatile uint16_t *)(a | 0x40000000u);
    const uint32_t w0 = q[0], w1 = q[1], w2 = q[2], w3 = q[3], w4 = q[4], w5 = q[5], w6 = q[6];
    return (w0 >> 2) + (((w0 & 3u) << 12) | (w1 >> 4)) + (((w1 & 0xFu) << 10) | (w2 >> 6)) + (((w2 & 0x3Fu) << 8) | (w3 >> 8))
         + (((w3 & 0xFFu) << 6) | (w4 >> 10)) + (((w4 & 0x3FFu) << 4) | (w5 >> 12)) + (((w5 & 0xFFFu) << 2) | (w6 >> 14)) + (w6 & 0x3FFFu);
}
static void x5h_tick(uint32_t now)
{
    if (fx_pwr_ev) return;   /* nothing after the power switch */
    lvfix_x5h = (x5h_hdmi && !x5h_trip && x5h_hdmi_ver()) ? 1u : 0u;
    const uint32_t e0r = MEM(0xC0F04008u);
    {   /* HDMI fallback: canvas (5,0) not rewritten for 3 ticks (EDMAC0 end stalls; live preview changes it ~every tick) => X5H off, x1 (Centre) */
        /* Measured: the fallback tripped 5 s after the set (mask 0, fixes 2, C0F04008 = end of the NATIVE canvas) when the set was written with the
         * menu open and x5 started only after closing it => arming at x5 entry tripped during the transition (a1/X5H not running yet).
         * Hence: delay 3 s from ENTERING x5 (not from the set write), threshold 10 ticks (~1 s). */
        static uint32_t last = 0, same = 0, in_t = 0;
        const int in5 = x5h_wr && lvfix_out_lcd() != 1 && lv && !LV_PAUSED && !RECORDING && !gui_menu_shown() && lv_dispsize == 5;
        if (!in5) in_t = 0; else if (!in_t) in_t = now | 1u;
        const int arm = in5 && x5h_set_t && now - x5h_set_t > 3000u && now - in_t > 3000u;
        if (!arm) { same = 0; last = 0; }
        else { if (e0r == last) same++; else same = 0; last = e0r;
               if (same >= 10u && !x5h_trip) { x5h_trip = 1; x5h_logq = 2; x5h_trip_dt = now - in_t; int z = 1; prop_request_change(PROP_LV_DISPSIZE, &z, 4); } }
    }
    DIAG_EV(LVFIX_EV_X5H, now);   /* X5H / X5HZ lines + X5HC dump (kit) */
}
static void m0_tick(uint32_t now)   /* rl_task 10x/s */
{
    x5t0_on = (&crop_preset_index && (crop_preset_index == 3 || crop_preset_index == 5)) ? 1u : 0u;   /* x5t0_on: 3.3K selected; + 3.5K (passive record) */
    if (x5t0_on && t4_allow()) hv8_ensure();   /* T4 needs the frame hook (installed once, HDMI only) BEFORE te2 picks the canvas, otherwise the first LV after power-on runs the zoom copy */
    x5_te2_tick();   /* before the M0 gates: runs even without debug recording */
    x5h_ptick();     /* X5HC: HDMI canvas placement after the gate */
    x5z_ztest();     /* X5HZ: one-shot EDMAC Z-test (before arming the tripling) */
    x5z_tick();      /* X5HZ: copy geometry at the restart boundary */
    x5h_tick(now);   /* X5H: HDMI fallback, log, canvas dump (step 1) */
    lvfix_te2w = x5t_w;
    lvfix_ld_ok = (ld_fire_on && lvfix_on && pset_armed && lv_dispsize == 1 && !LV_PAUSED) ? 1 : 0;   /* full FIRE prepro set; switch ld_fire_on */
    lvfix_te2rec = x5t_rec;
    x5_wm = x5_act();   /* mode for the engio hook and the copy (10x/s) */
    x5d_watch();        /* one-shot watchdog */
    DIAG_EV(LVFIX_EV_X5D, now);   /* timeline to X5D1SHOT.TXT (kit) */
    a1_ticks();         /* a1 state machine, a1c cover, GD1, KIB, R4 */
    if (!x5k_sem && (x5_wm == 3283u || x5_wm == 3284u)) x5k_need();   /* deferred kick also on manual selection */
    if ((x5_wm == 3273u || x5_wm == 1636u || x5_o4(x5_wm)) && !x5cp_alive) {   /* + 1799 */   /* + O4 */   /* task created only on use (3273 / a1T 1636) */
        if (!x5cp_sem) { x5cp_done = create_named_semaphore("lvfix_x5cd", 0); x5cp_sem = create_named_semaphore("lvfix_x5cp", 0); }
        r5cp_lock_get();   /* lock of channels 0x21/0x1D + connection 6 (like the ML memcpy, other channels) */
        if (x5cp_sem && x5cp_done && (!x5cp_tf_t || now - x5cp_tf_t >= 2000u)) { x5cp_quit = 0; x5cp_busy = 0; x5cp_alive = 1; kp_cur = kp_want;
            if ((uint32_t)task_create("lvfix_x5cp", (int)kp_cur, 0x1000, x5cp_task, 0) < 0x10000u) { x5cp_alive = 0; lvfix_x5cp_tfail++; x5cp_tf_t = now | 1u; } }   /* task not created (table full) => not "alive" (a kick would set busy forever), retry in 2 s */   /* priority from the session arm (kp_cur) */
    }
    if (x5cp_alive && x5_wm != 3273u && x5_wm != 1636u && !x5_o4(x5_wm)) {   /* outside the mode >= 2 s and no copy in progress => the task exits (slot freed); rl_task does not get here after the power switch */
        if (!x5cp_off_t) x5cp_off_t = now | 1u;
        else if (now - x5cp_off_t >= 2000u && !x5cp_busy && !x5cp_quit) { x5cp_quit = 1; x5cp_nq++; give_semaphore(x5cp_sem); }
    } else x5cp_off_t = 0;   /* task only on 1st use */
    x5_hist_tick();  /* histogram window every tick (new ctx after an LV restart) */
    x5_bars_tick(now);   /* black bars */
    DIAG_EV(LVFIX_EV_X5R, now);   /* transition timeline (kit) */
    x5bb_tick(now);      /* Bilal Black_Bar (only with the option) */
    DIAG_EV(LVFIX_EV_CZ0, now);   /* CZ0: passive 3.5K recon (CENTER_Z, kit) */
    og2_tick(now);       /* open gate / anamorphic full-res preview (switch og2_en, lvfix_og.inc) */
    DIAG_EV(LVFIX_EV_OG0, now);   /* OG0: passive open gate / anamorphic full-res recon (kit) */
    DIAG_EV(LVFIX_EV_ZB1, now);   /* ZB1: passive recon log on zoom change (kit) */
    DIAG_EV(LVFIX_EV_CZ5, now);   /* CZ5: RAW noise sampler (3.3K and 3.5K, native and a1; kit) */
    DIAG_EV(LVFIX_EV_X0, now);   /* X0: passive recon UHD / 4K / 3K tall (crop_czw; kit - with the kit also a1o_stopset => CZ8 in STOP x5) */
    DIAG_EV(LVFIX_EV_M0, now);   /* M0 mode recorder (DBG_M0) = kit */
}
