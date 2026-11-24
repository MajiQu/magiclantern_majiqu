/* lvfix_inl.h — GENEROVANO kitgen.py (needitovat). Kopie static inline funkci lvfix, ktere pouziva presunuta diagnostika
 * a zustavaji i v lvfix (ML: inline = always_inline). Jmena stavu jdou pres lvfix_dst_kit.h. */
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
static inline const x5w_t *x5w_find(uint32_t w) { for (int i = 0; i < X5WT_N; i++) if (x5wt[i].w == w) return &x5wt[i]; return 0; }
static inline uint32_t x5_o4(uint32_t w) { return (w == 1639u || w == 1799u || w == 1643u || w == 1803u || w == 1649u || X5_X0(w)) ? 1u : 0u; }
static inline uint32_t x5_act(void)
{
    if (!&crop_preset_index || (crop_preset_index != 3 && crop_preset_index != 5) || !&crop_x5_w) return 0;
    uint32_t w = (uint32_t)crop_x5_w;
    if ((crop_preset_index == 5) != X5_35(w)) return 0;   /* CZ1/CZ3: sady 1795/1799 (FX244: + 1803) jen v CENTER_Z (3.5K), sady 33K jen v 3.3K */
    return (x5w_find(w) && w == x5t_w) ? w : 0u;
}
static inline uint32_t og2_req(void) { return og2_en == 3 ? 0u : og2_en ? (uint32_t)og2_en : (&crop_mood_og ? (uint32_t)crop_mood_og(1) : 0u); }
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
static inline int x0_r0(uint32_t w)   /* X0F5: zaklad a1 r0 sad X0 (DEV r. 0 <-> RAW r. bez OB posunu; a1a_begin odecte crop_x0_top_ap) */
{
    return (w == 2025u) ? -157 : (w == 2029u) ? -329 : (w == 2027u) ? 105   /* 4K (OB 58 ⇒ DEV 0 <-> buffer 10 / 18 / 182: soused d2 v obrazu; k4/ROWS_4K.md §2) */
         : (w == 2031u) ? -243                                          /* FX633 4K Full ¾ krok 7 (DEV 0 <-> buffer 14, d2 = r. 0 OB; k4c/ROWS_4KC.md §2) */
         : (w == 1907u) ? 117 : (w == 1547u) ? 237                       /* X0F4 Half krok 3 (DEV 0 <-> senzor 252 / 372; half/HALF.md) */
         : (o4p_of(w)->st == 9u) ? -335 : -159;                         /* X0F3 Full half krok 9 (= K9) / X0F1 Full krok 5 (DEV 0 <-> RAW 66 = K5) */
}
static inline uint32_t x5_out_eff(void)   /* FX193: vyska vystupu LCD pro okno histogramu / pruhy; behem cekani na restart LV (volba v menu) mensi z bezici a nove — okno nesmi presahnout vystup (B1525 zasek LCD) */
{
    uint32_t o = x5t_out;
    int pend = (&crop_x5_w && &crop_x5_w_req && crop_x5_w != crop_x5_w_req) || (&crop_x5_rec && &crop_x5_rec_req && crop_x5_rec != crop_x5_rec_req);
    if (!pend) { x5t_out_run = o; return o; }   /* volaji ho tiky 10×/s ⇒ bezici geometrie = posledni bez cekani */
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
        && pyr_bad_s < PYR_BAD_SEC;   /* FX56; FX64: jen TRVALE opakovani (>= 3 s v kuse) — kratke vypadky pri zatezi (ukladani po REC, vypis na kartu) ne */
}
static inline int lvg_eff(void) { const int m = lvg_mode; return m == 1 ? 0 : m == 2 ? 1 : m == 3 ? 2 : (lvfix_dbgkit ? 1 : 2); }
static inline uint32_t c169_rw(void) { return (TE2R_BASE + TE2_LCD_I * 0x488u + TE2_LCD_J * 0xE8u) | 0x40000000u; }
static inline uint32_t c169h_rw(void) { return (TE2R_BASE + TE2_LCD_I * 0x488u) | 0x40000000u; }
static inline uint32_t tb_80(void)   { return hg->pad(LGP_80); }
static inline uint32_t tb_88(void)   { return hg->pad(LGP_88); }
static inline uint32_t tb_94hi(void) { return hg->pad(LGP_94HI); }
