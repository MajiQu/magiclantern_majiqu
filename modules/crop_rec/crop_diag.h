/* crop_diag.h — read-only stav a telemetrie crop_rec pro vyvojovy kit (lvdbg) a lvtest.
 * crop_rec exportuje jen funkci crop_get_diag(ver); promenne samotne jsou static. Klient zada verzi, kterou zna; NULL = crop_rec ji neumi
 * (nebo neni nacten). Struktura se jen prodluzuje (nove polozky na konec, CROP_DIAG_VER + 1).
 * Klient (bez CROP_DIAG_IMPL) dostane puvodni jmena crop_xxx jako makra nad tabulkou: bez crop_rec vraci prazdna tabulka nulove ukazatele
 * ⇒ stavajici kontroly „&crop_xxx ? crop_xxx : -1“ / „&crop_f ? crop_f() : -1“ plati beze zmeny. */
#ifndef CROP_DIAG_H
#define CROP_DIAG_H

#define CROP_DIAG_VER 1

struct crop_diag {
    uint32_t ver;                          /* = CROP_DIAG_VER implementace */
    uint32_t size;                         /* sizeof(struct crop_diag) implementace */
    /* DIS1/DIS2 dual ISO (check_fx196 cte radky kitu) */
    int *diso_lv, *diso_tb;                /* volby crop.diso_lv / crop.diso_tb */
    const int *diso_3x3;                   /* konstanta 1 */
    volatile int *diso_seen, *diso_c0, *diso_prep;
    volatile int *diso_n1, *diso_nd, *diso_nk, *diso_tbn, *diso_tbv;
    volatile int *diso_hkn, *diso_tbnat;
    /* konstanty orezu cteni (jen log) */
    const int *cut_35k, *cut_33k, *h1_13, *cut3k_169, *cut28_169, *cut25_169;
    volatile int *pblk_n, *pblk_rst;       /* Preview black: zapisu za REC / navratu 0x7800 */
    int *zi_ret;                           /* posledni navrat zi patche */
    int (*mood_prev)(void);                /* Preview usera (bity 0–7 cm_fr, 8–15 cm_35p) */
    int (*mood_legacy)(void);              /* stare menu Presets/Ratio/Bitdepth viditelne */
};

#ifndef CROP_DIAG_IMPL
extern const struct crop_diag *crop_get_diag(int ver) __attribute__((weak));
static inline const struct crop_diag *crop_dg(void)
{
    static const struct crop_diag none;   /* bez crop_rec: vsechny ukazatele 0 */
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
#define crop_zi_ret      (*crop_dg()->zi_ret)
#define crop_mood_prev   (*crop_dg()->mood_prev)
#define crop_mood_legacy (*crop_dg()->mood_legacy)
#endif

#endif
