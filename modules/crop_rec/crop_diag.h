/* crop_diag.h - read-only state and telemetry of crop_rec for the debug kit (lvdbg) and lvtest.
 * crop_rec exports only the function crop_get_diag(ver); the variables themselves stay static. The client asks for the
 * version it knows; NULL = crop_rec does not provide it (or is not loaded). The structure only grows (new fields at the
 * end, CROP_DIAG_VER + 1).
 * A client (without CROP_DIAG_IMPL) gets the original crop_xxx names as macros over the table: without crop_rec an empty
 * table returns null pointers, so existing checks "&crop_xxx ? crop_xxx : -1" / "&crop_f ? crop_f() : -1" keep working.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef CROP_DIAG_H
#define CROP_DIAG_H

#define CROP_DIAG_VER 2   /* 2 (26.11. DSW2): + psh_nat / psh_chg */

struct crop_diag {
    uint32_t ver;                          /* = CROP_DIAG_VER of the implementation */
    uint32_t size;                         /* sizeof(struct crop_diag) of the implementation */
    /* dual ISO line fix state (logged by the debug kit) */
    int *diso_lv;                          /* menu option crop.diso_lv (Clean preview 0 / Always dual 1) */
    const int *diso_tb;                    /* line fix: constant 1 (26.11.) */
    const int *diso_3x3;                   /* Prefs > Dual ISO 3x3 fix (crop.diso_3x3) */
    volatile int *diso_seen, *diso_c0, *diso_prep;
    volatile int *diso_n1, *diso_nd, *diso_nk, *diso_tbn, *diso_tbv;
    volatile int *diso_hkn, *diso_tbnat;
    /* readout crop constants (log only) */
    const int *cut_35k, *cut_33k, *h1_13, *cut3k_169, *cut28_169, *cut25_169;
    volatile int *pblk_n, *pblk_rst;       /* Preview black: writes during REC / restores of 0x7800 */
    int *zi_ret;                           /* last return value of the zoom indicator patch */
    int (*mood_prev)(void);                /* user Preview setting (bits 0-7 cm_fr, 8-15 cm_35p) */
    int (*mood_legacy)(void);              /* legacy menu Presets/Ratio/Bitdepth visible */
    /* v2 (26.11. DSW2): Canon's C0F42744 (AeWb preview push per channel) as seen in the engio list outside REC, and how often it changed */
    const volatile uint32_t *psh_nat;
    const volatile uint32_t *psh_chg;
};

#ifndef CROP_DIAG_IMPL
extern const struct crop_diag *crop_get_diag(int ver) __attribute__((weak));
static inline const struct crop_diag *crop_dg(void)
{
    static const struct crop_diag none;   /* without crop_rec: all pointers 0 */
    const struct crop_diag *d = &crop_get_diag ? crop_get_diag(CROP_DIAG_VER) : 0;
    return d ? d : &none;
}
#define crop_diso_lv     (*crop_dg()->diso_lv)
#define crop_diso_tb     (*crop_dg()->diso_tb)
#define crop_diso_3x3    (*crop_dg()->diso_3x3)
#define crop_diso_seen   (*crop_dg()->diso_seen)
#define crop_diso_c0     (*crop_dg()->diso_c0)
#define crop_diso_prep   (*crop_dg()->diso_prep)
#define crop_diso_n1     (*crop_dg()->diso_n1)
#define crop_diso_nd     (*crop_dg()->diso_nd)
#define crop_diso_nk     (*crop_dg()->diso_nk)
#define crop_diso_tbn    (*crop_dg()->diso_tbn)
#define crop_diso_tbv    (*crop_dg()->diso_tbv)
#define crop_diso_hkn    (*crop_dg()->diso_hkn)
#define crop_diso_tbnat  (*crop_dg()->diso_tbnat)
#define crop_35k_cut     (*crop_dg()->cut_35k)
#define crop_33k_cut     (*crop_dg()->cut_33k)
#define crop_13_h1       (*crop_dg()->h1_13)
#define crop_169_cut3k   (*crop_dg()->cut3k_169)
#define crop_169_cut28   (*crop_dg()->cut28_169)
#define crop_169_cut25   (*crop_dg()->cut25_169)
#define crop_pblk_n      (*crop_dg()->pblk_n)
#define crop_pblk_rst    (*crop_dg()->pblk_rst)
#define crop_psh_nat     (*crop_dg()->psh_nat)
#define crop_psh_chg     (*crop_dg()->psh_chg)
#define crop_zi_ret      (*crop_dg()->zi_ret)
#define crop_mood_prev   (*crop_dg()->mood_prev)
#define crop_mood_legacy (*crop_dg()->mood_legacy)
#endif

#endif
