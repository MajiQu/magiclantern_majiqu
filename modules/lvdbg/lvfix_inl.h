/* lvfix_inl.h — GENEROVANO kitgen.py (needitovat). Kopie static inline funkci lvfix, ktere pouziva presunuta diagnostika
 * a zustavaji i v lvfix (ML: inline = always_inline). Jmena stavu jdou pres lvfix_dst_kit.h. */
static inline int lvfix_tgt13(void)   /* active only for 1x3; target = applied mode (it switches while the display is blanked) */
{
    /* Active when 1x3 RUNS (crop_lv_target) OR is SELECTED (crop_preset_index). Switch on right at selection: the preparation
     * (Hiv-V table 1x/s, arming, te2) is safe in live native and needs time; switching on only with crop_lv_target
     * (300 ms before the restart) came up half-ready after boot in 3x3 FIRE => scrambled image, MENU => ERR70 Memory.c:568.
     * Switch off only when applied (crop_lv_target) => 1x3 -> 3x3 without noise under the menu. */
    /* The FIRE set is for 1080p only. crop_rec applies 1x3 also in Canon 720p (is_supported_mode: 1080p || 720p)
     * => preset 1x3 + video 1280x720 + lvfix => LV freezes at every start (battery pull only). Outside 1080p video lvfix does NOTHING. */
    if (video_mode_resolution != 0) return 0;   /* load+cmp only: tgt13 is inlined in the REC hooks (rov/engio) */
    if (RAM13) return 0;   /* 1x3 Full from RAM: native set (= target change), applied with the LV restart */
    if (!&crop_preset_index) return 1;
    if (crop_preset_index == 1) return 1;
    return &crop_lv_target && crop_lv_target == 1;
}
static inline const x5w_t *x5w_find(uint32_t w) { for (int i = 0; i < X5WT_N; i++) if (x5wt[i].w == w) return &x5wt[i]; return 0; }
static inline uint32_t x5_o4(uint32_t w) { return (w == 1639u || w == 1799u || w == 1643u || w == 1803u || w == 1649u || X5_X0(w)) ? 1u : 0u; }
static inline uint32_t x5_act(void)
{
    if (!&crop_preset_index || (crop_preset_index != 3 && crop_preset_index != 5) || !&crop_x5_w) return 0;
    uint32_t w = (uint32_t)crop_x5_w;
    if ((crop_preset_index == 5) != X5_35(w)) return 0;   /* sets 1795/1799/1803 only in CENTER_Z (3.5K), 33K sets only in 3.3K */
    return (x5w_find(w) && w == x5t_w) ? w : 0u;
}
static inline uint32_t og2_req(void) { return og2_en == 3 ? 0u : og2_en ? (uint32_t)og2_en : RAM13 ? 1u : (&crop_mood_og ? (uint32_t)crop_mood_og(1) : 0u); }
static inline const x5rc_t *x5rc_find(uint32_t set, uint32_t rec) { if (!rec) return 0; for (int i = 0; i < X5RC_N; i++) if (x5rc_tab[i].set == set && x5rc_tab[i].w == (rec >> 16) && x5rc_tab[i].h == (rec & 0xFFFFu)) return &x5rc_tab[i]; return 0; }
static inline const o4p_t *o4p_of(uint32_t w) { for (uint32_t i = 1; i < sizeof(o4p_tab) / sizeof(o4p_tab[0]); i++) if (o4p_tab[i].set == w) return &o4p_tab[i]; return &o4p_tab[0]; }
static inline uint32_t p25_dt(void) { return (&crop_p25 && crop_p25 == 3) ? P25_X5_DT : 0u; }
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
static inline uint32_t x5_ph(void) { return 0u; }
static inline int init_gate(void)
{
    return lv && IS13V((uint32_t)shamem_read(0xC0F06804u));
}
static inline uint32_t hl_c(uint32_t w) { return (w == 1907u) ? 1680u : (w == 1547u) ? 1008u : (w == 2027u) ? HL_C4K : HL_C; }
static inline int x0_r0(uint32_t w)   /* a1 r0 base of the X0 sets (DEV row 0 <-> RAW row without the OB shift; a1a_begin subtracts crop_x0_top_ap) */
{
    return (w == 2025u) ? -157 : (w == 2029u) ? -329 : (w == 2027u) ? 105   /* 4K (OB 58 => DEV 0 <-> buffer 10 / 18 / 182: neighbour d2 in the image) */
         : (w == 2031u) ? -243                                          /* 4K Full 3/4, step 7 (DEV 0 <-> buffer 14, d2 = OB row 0) */
         : (w == 1907u) ? 117 : (w == 1547u) ? 237                       /* X0 Half, step 3 (DEV 0 <-> sensor 252 / 372) */
         : (o4p_of(w)->st == 9u) ? -335 : -159;                         /* X0 Full half step 9 (= K9) / X0 Full step 5 (DEV 0 <-> RAW 66 = K5) */
}
static inline uint32_t x5_out_eff(void)   /* LCD output height for the histogram window / bars; while waiting for the LV restart (menu choice) the smaller of running and new - the window must not exceed the output (LCD hang) */
{
    uint32_t o = x5t_out;
    int pend = (&crop_x5_w && &crop_x5_w_req && crop_x5_w != crop_x5_w_req) || (&crop_x5_rec && &crop_x5_rec_req && crop_x5_rec != crop_x5_rec_req);
    if (!pend) { x5t_out_run = o; return o; }   /* called by ticks 10x/s => running geometry = the last one without a pending change */
    if (x5t_out_run && x5t_out_run < o) o = x5t_out_run;
    return o;
}
static inline uint32_t x5_full(uint32_t a) { return (a == 1635u || a == 1636u || a == 1637u || a == 1639u || a == 1641u || a == 1643u || a == 1649u || a == 1795u || a == 1799u || a == 1803u || X5_X0(a) || X5_X0H(a)) ? 1u : 0u; }
static inline int decl_gate(void)
{
    return lv && lv_dispsize == 1 && IS13V((uint32_t)shamem_read(0xC0F06804u));
}
static inline int fire_healthy(void)
{
    return pset_armed && decl_gate() && dv_s_full >= FIRE_FULL_MIN && dv_lastrows >= LM->rows_full && dv_lastrows != 0xFFFFu && !wd_frozen
        && pyr_bad_s < PYR_BAD_SEC;   /* only PERSISTENT repetition (>= 3 s in a row) - short dropouts under load (saving after REC, writing to card) do not count */
}
static inline int lvg_eff(void) { const int m = lvg_mode; return m == 1 ? 0 : m == 2 ? 1 : m == 3 ? 2 : (lvfix_dbgkit ? 1 : 2); }
static inline uint32_t c169_rw(void) { return (TE2R_BASE + TE2_LCD_I * 0x488u + TE2_LCD_J * 0xE8u) | 0x40000000u; }
static inline uint32_t c169h_rw(void) { return (TE2R_BASE + TE2_LCD_I * 0x488u) | 0x40000000u; }
static inline uint32_t tb_80(void)   { return hg->pad(LGP_80); }
static inline uint32_t tb_88(void)   { return hg->pad(LGP_88); }
static inline uint32_t tb_94hi(void) { return hg->pad(LGP_94HI); }
