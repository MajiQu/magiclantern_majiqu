/* ui_dlog.h -- log sink interface between the ui module and the debug kit (lvdbg).
 * The kit sets ui_dl in its init; in a release build ui_dl stays 0: no formatting, no buffer, no file.
 * The line formats of ML/LOGS/UI.TXT ("ui", "qm1") live in the kit; ui passes the values in the format order.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef _ui_dlog_h_
#define _ui_dlog_h_

enum { UI_DL_UI = 1, UI_DL_QM1 = 2, UI_DL_BZ1 = 3 };   /* line id for ui_dlog.log */

struct ui_dlog {
    int  (*ready)(void);         /* 1 = the kit may write now (card-write gate of lvfix) */
    void (*log)(int id, ...);    /* append line #id to UI.TXT; arguments as the kit's format */
    void (*init_done)(void);     /* ui init applied its patches: the kit measures free patch slots */
    int  slots_free;             /* result of init_done, -1 = not measured */
};

extern struct ui_dlog *ui_dl;

#endif
