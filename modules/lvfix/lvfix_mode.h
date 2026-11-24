/* lvfix_mode.h - preview mode descriptor of lvfix.
 *
 * Everything in which FIRE (the LV preview fix) differs per mode is in ONE place: a new mode = a new table row,
 * not new constants spread over the file. Measurement provides only a few fields (dev_v, h3_off, REC thresholds); the rest is
 * DERIVED with the same relations as Canon's native list (verified by measurement).
 *
 * The descriptors are `static const` and read through the constant pointer LM => gcc folds everything into constants,
 * so the machine code of the REC path hooks is the same as with plain constants.
 * The fields are uint32_t on purpose: expressions stay unsigned like the former constants with the u suffix.
 * SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef LVFIX_MODE_H
#define LVFIX_MODE_H

/* Canon's native list that FIRE starts from (substitution keys = native values). Shared by all x1 modes. */
struct lvfix_native {
    uint32_t p84;          /* 08184 = prepro height - 1 (0x525 = 1317) */
    uint32_t sslt;         /* SSLT descriptor +0x1C (1280) */
    uint32_t prev_v;       /* develop Preview_V (1278) */
    uint32_t h4;           /* HEAD4 C0F07150 (0x527 = 08184 + 2) */
    uint32_t dset_lo, dset_hi;   /* hi16 band of the develop output registers (0x500..0x510) */
    uint32_t hivt;         /* address of Canon's Hiv-V table, ch 0x18 */
    uint32_t hivt_rows;    /* its row count (1318) */
};

struct lvfix_mode {
    const char *name;
    uint32_t r6804[2];     /* live C0F06804 of the mode (2 readouts with the same set: 2.46 and the ratios) */
    uint32_t h3_nat[2];    /* HEAD3 C0F0713C as written by crop_rec (substitution key) */
    const struct lvfix_native *nat;
    /* FIRE - measured */
    uint32_t dev_v;        /* develop height = DeadLine ceiling (measured) */
    uint32_t h3_off;       /* HEAD3 = 08184 + h3_off (measured) */
    uint32_t hivt_rows;    /* own Hiv-V table = RAW_V rows */
    /* LCD: output = dev_v / dsq_div * dsq_num / dsq_den (te2 +0x34 decimation, +0x40/+0x44 fraction) */
    uint32_t dsq_decim, dsq_div, dsq_num, dsq_den;
    /* health / REC window (ch4 rows at STOP) */
    uint32_t rows_full;    /* develop produced a whole frame (~ dev_v - 66) */
    uint32_t ch4_max;      /* r >= ch4_max => nonsense / foreign frame */
    uint32_t ch4_early;    /* r < ch4_early => the frame will not complete => abort immediately */
    uint32_t ch4_low;      /* r < ch4_low => RAW too early */
    uint32_t dev_buf;      /* develop buffer A/B (>= (dev_v + 1) * 3808) */
    uint32_t p84_fix;      /* 0 = derive 08184 (SSLT + 37); otherwise fixed 08184 => HEAD3/HEAD4/STOP and the REC window unchanged, Shrek shorter */
    /* 16:9 (crop_rec ratios 3, fit169): develop crop x0..x0+w (= recorded RAW x - 154), H fraction hn/hd (w -> 720 px),
     * V vn/vd (desqueeze 3:1) => LCD 720 x dev_v*vn/vd */
    uint32_t c169_x0, c169_w, c169_hn, c169_hd, c169_vn, c169_vd;
    /* 25c 2.46 with crop (recording narrower than develop): develop crop x0..x0+w, H /2 * hn/hd (w/2 -> 720 px), V /2 * vn/vd
     * => LCD 720 x dev_v/2*vn/vd; w 0 = no crop (whole input, desqueeze) */
    uint32_t c246_x0, c246_w, c246_hn, c246_hd, c246_vn, c246_vd;
};

/* -- derived quantities (same relations as native: 1280 -> 1317 -> 1319) -- */
static inline uint32_t lm_sslt(const struct lvfix_mode *m)  { return (m->dev_v + 6u + 31u) / 32u * 32u; }   /* ceil32(DEV+6): pyramid level L4 even */
static inline uint32_t lm_p84(const struct lvfix_mode *m)   { return m->p84_fix ? m->p84_fix : lm_sslt(m) + 37u; }   /* 08184 = SSLT + 37 (or fixed p84_fix) */
static inline uint32_t lm_h4(const struct lvfix_mode *m)    { return lm_p84(m) + 2u; }                      /* HEAD4 = 08184 + 2 */
static inline uint32_t lm_h3(const struct lvfix_mode *m)    { return lm_p84(m) + m->h3_off; }
static inline uint32_t lm_dset_delta(const struct lvfix_mode *m) { return m->dev_v + 4u - m->nat->prev_v; } /* Preview_V = DEV + 4 */
static inline uint32_t lm_hw_out(const struct lvfix_mode *m) { return (m->dev_v / m->dsq_div) * m->dsq_num / m->dsq_den; }
static inline int lm_is(const struct lvfix_mode *m, uint32_t r6804) { return r6804 == m->r6804[0] || r6804 == m->r6804[1]; }
static inline int lm_h3_key(const struct lvfix_mode *m, uint32_t v) { return v == m->h3_nat[0] || v == m->h3_nat[1]; }
/* PSET key: hi16 from native prepro height - 1 up to RAW_V - 1 (every step of the staircase) */
static inline int lm_pset_key(const struct lvfix_mode *m, uint32_t v) { uint32_t hi = v >> 16; return hi >= m->nat->p84 - 1u && hi <= m->hivt_rows - 1u; }

static const struct lvfix_native lm_nat_x1 = {
    .p84 = 0x525u, .sslt = 1280u, .prev_v = 1278u, .h4 = 0x527u, .dset_lo = 0x500u, .dset_hi = 0x510u,
    .hivt = 0x01BD2C78u, .hivt_rows = 1318u,
};

/* 1x3 5.7K 24p: 2.46 (0x0962011B, 2402 rows) and 2.39/2.35/16:9 (0x093A011B, 2362 rows) - the same set serves both readouts */
static const struct lvfix_mode lm_1x3_24 = {
    .name = "1x3 24p", .r6804 = { 0x0962011Bu, 0x093A011Bu }, .h3_nat = { 0x94Au, 0x93Au }, .nat = &lm_nat_x1,
    /* Do not shorten the develop with a fixed 08184 here: develop 2234 (SSLT 2240, -32 rows) with 08184 fixed at 2309 (so that
     * HEAD3/HEAD4/STOP, the REC window and the ch4 thresholds stay put and Shrek 0x13/0x14 ends 32 rows earlier before STOP)
     * gave tearing and froze LV after 22.9 s. Hence dev_v 2266, p84_fix 0. */
    .dev_v = 2266u, .h3_off = 43u, .hivt_rows = 2402u,
    .dsq_decim = 1u, .dsq_div = 2u, .dsq_num = 16u, .dsq_den = 64u,
    .rows_full = 2200u, .ch4_max = 2400u, .ch4_early = 2375u, .ch4_low = 1500u,   /* rows_full = dev_v - 66 */
    .dev_buf = 0x880000u, .p84_fix = 0u,
    .c169_x0 = 278u, .c169_w = 1360u, .c169_hn = 9u, .c169_hd = 17u, .c169_vn = 3u, .c169_vd = 17u,   /* measured: 720x399 */
};

/* 1x3 at exactly 25.000 fps = crop_rec crop_p25 1 - readout 0x08F8011B (2296 rows, like the old crop_rec set_25fps;
 * 0x08D6011B = the old set_25fps with a ratio, only from the old menu), timers A 384 / B 2500. The set = FIRE shifted by
 * -106 readout rows with the same relations:
 *   DEV 2138 => SSLT 2144 (67*32, L4 134 even) => 08184 2181 => HEAD4 2183; HEAD3 = RAW end - 50 = 2246 (0x8C6) as in 24p
 *   (2402 - 50 = 0x930) => h3_off 65 (STOP falls on the same place of the stream => ch4 thresholds = 24p - 106: max 2294 =
 *   RAW 2294 rows, early 2269, low 1394); HEAD3 > SSLT/HEAD4 (HEAD3 below the end of SSLT = freeze).
 *   Windows at A 384: H3->VD 254 rows = 4.064 ms (24p 3.978 measured), RAW end->VD 3.264 (24p 3.176), SSLT->VD 5.696
 *   (24p 5.262; 5.26 = DeadLine ~4 % measured).
 *   Hiv-V table = the same 2402 rows as 24p (Hiv ch 0x18 reads 08184 + 1 = 2182 rows => superset). LCD (emulated):
 *   2.46 720x267, 16:9 crop 294/1320 6/11 2/11 720x388; 25c: 2.46 = crop 38/1832 (recording 1832 x 2234) => 720x280 (emulated). */
static const struct lvfix_mode lm_1x3_25 = {
    .name = "1x3 25p", .r6804 = { 0x08F8011Bu, 0x08D6011Bu }, .h3_nat = { 0x8F8u, 0x8D6u }, .nat = &lm_nat_x1,
    .dev_v = 2138u, .h3_off = 65u, .hivt_rows = 2402u,
    .dsq_decim = 1u, .dsq_div = 2u, .dsq_num = 16u, .dsq_den = 64u,
    .rows_full = 2072u, .ch4_max = 2294u, .ch4_early = 2269u, .ch4_low = 1394u,   /* rows_full = dev_v - 66; ch4 = 24p - 106 */
    .dev_buf = 0x880000u, .p84_fix = 0u,
    .c169_x0 = 294u, .c169_w = 1320u, .c169_hn = 6u, .c169_hd = 11u, .c169_vn = 2u, .c169_vd = 11u,   /* recording 16:9 25p 1320 x 2228 @ RAW x 448 */
    /* 25c (the 2.58:1 strip is cropped to 2.46): recording 1832 x 2234 @ RAW x 192 (centre 1108 = 16:9) => develop x0 38;
     * 916*180/229 = 720, 1069*60/229 = 280 (emulated: 0 asserts, LCD 720x280, 11590 0x042C0393, 11308 0x00043CE5,
     * 112C8 0x0001B4E5; structure /2 /2 = native 2.46) */
    .c246_x0 = 38u, .c246_w = 1832u, .c246_hn = 180u, .c246_hd = 229u, .c246_vn = 60u, .c246_vd = 229u,
};

#endif
