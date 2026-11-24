/* ui_diag.h -- read-only telemetry of the ui module for the debug kit (lvdbg).
 * ui exports only the function ui_get_diag(ver); the counters themselves are static.
 * The client asks for the version it knows; NULL = ui does not provide it (or is not loaded). The struct only grows
 * (new fields at the end, UI_DIAG_VER + 1).
 * A client (built without UI_DIAG_IMPL) gets the names ui_k6_xxx as macros over the table: without ui all pointers are 0,
 * so checks like "&ui_k6_xxx ? ... : -1" / "&ui_k6_cnt[0]" keep working unchanged.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef _ui_diag_h_
#define _ui_diag_h_

#define UI_DIAG_VER 1

struct ui_diag {
    uint32_t ver;                     /* = UI_DIAG_VER of the implementation */
    uint32_t size;                    /* sizeof(struct ui_diag) of the implementation */
    volatile uint32_t *k6_n;          /* REC key lock: raw key events received during REC */
    volatile uint32_t *k6_act;        /* REC key lock: button actions dropped during REC */
    volatile uint32_t *k6_eat;        /* REC key lock: events swallowed during REC */
    volatile uint32_t *k6_code;       /* [k6_len] REC key lock: event codes seen during REC */
    volatile uint32_t *k6_cnt;        /* [k6_len] REC key lock: count per code (0 = free slot) */
    uint32_t k6_len;
};

#ifndef UI_DIAG_IMPL
extern const struct ui_diag *ui_get_diag(int ver) __attribute__((weak));
static inline const struct ui_diag *ui_dg(void)
{
    static const struct ui_diag none;   /* without ui: all pointers 0 */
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
