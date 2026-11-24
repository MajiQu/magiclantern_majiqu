/* ui — read-only telemetrie pro vyvojovy kit (lvdbg). ui exportuje jen funkci ui_get_diag(ver); citace jsou static.
 * Klient zada verzi, kterou zna; NULL = ui ji neumi (nebo neni nacten). Struktura se jen prodluzuje (nove polozky na konec, UI_DIAG_VER + 1).
 * Klient (bez UI_DIAG_IMPL) dostane jmena ui_k6_xxx jako makra nad tabulkou: bez ui maji nulove ukazatele
 * ⇒ kontroly „&ui_k6_xxx ? … : -1“ / „&ui_k6_cnt[0]“ plati beze zmeny. */
#ifndef _ui_diag_h_
#define _ui_diag_h_

#define UI_DIAG_VER 1

struct ui_diag {
    uint32_t ver;                     /* = UI_DIAG_VER implementace */
    uint32_t size;                    /* sizeof(struct ui_diag) implementace */
    volatile uint32_t *k6_n;          /* KEY6: surovych udalosti klaves za REC */
    volatile uint32_t *k6_act;        /* KEY6: akci tlacitka zahozenych za REC */
    volatile uint32_t *k6_eat;        /* KEY6: spolknutych udalosti za REC */
    volatile uint32_t *k6_code;       /* [k6_len] KEY6: kody udalosti za REC */
    volatile uint32_t *k6_cnt;        /* [k6_len] KEY6: pocty ke kodum (0 = volno) */
    uint32_t k6_len;
};

#ifndef UI_DIAG_IMPL
extern const struct ui_diag *ui_get_diag(int ver) __attribute__((weak));
static inline const struct ui_diag *ui_dg(void)
{
    static const struct ui_diag none;   /* bez ui: vsechny ukazatele 0 */
    const struct ui_diag *d = &ui_get_diag ? ui_get_diag(UI_DIAG_VER) : 0;
    return d ? d : &none;
}
#define ui_k6_n    (*ui_dg()->k6_n)
#define ui_k6_act  (*ui_dg()->k6_act)
#define ui_k6_eat  (*ui_dg()->k6_eat)
#define ui_k6_code (ui_dg()->k6_code)
#define ui_k6_cnt  (ui_dg()->k6_cnt)
#endif

#endif
