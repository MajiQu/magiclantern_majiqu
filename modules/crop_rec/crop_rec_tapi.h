/* crop_rec_tapi.h - test interface of crop_rec for the lvtest module (T2 autotest: "variant set like the menu", RAM only).
 *
 * Dependency direction: lvtest -> crop_rec, never the other way. crop_rec exports a SINGLE symbol for testing,
 * crop_get_tapi(); lvtest declares it weak (without crop_rec or with another version it is 0 and the affected steps are
 * skipped). Options are set through the same path as the Crop mood menu (cm_sync / LV restart); nothing is saved to the
 * config; the user's options are restored by restore(). Without lvtest none of this is called.
 * Versioning: append only to the end of the structure and increment CROP_TAPI_VER.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef CROP_REC_TAPI_H
#define CROP_REC_TAPI_H

#define CROP_TAPI_VER 2   /* 2 (26.11. DSW3): + dsw_arm / dsw */

/* DSW3 (26.11.): watcher of C0Fxxxxx values written through Canon's engio lists (hunt for the Always dual preview jump); filled only while armed */
#define CROP_DSW_N 2048   /* FX761: 1024 overflowed with ADTG / CMOS (FX760 [M] 937 used, 414-621 did not fit); FX753: 256 overflowed */
struct crop_dsw { uint32_t reg[CROP_DSW_N], val[CROP_DSW_N], nchg[CROP_DSW_N]; uint32_t n, full, lists; uint32_t adtg_l, cmos_l; };   /* FX762: + ADTG / CMOS list calls */

struct crop_tapi {
    int ver;
    int  (*t2set)(int mode, int pi);       /* mode (0 OFF / 1 1x3 / 2 3x3 / 3 1x1) + table row, like the menu; mode -1 = restore user options */
    int  (*t2opt)(int key, int val);       /* option like the menu (1 3x3 Frame rate id, 2 5.8K Frame rate, 3 5.8K Preview, 4 2K Preview); readback, -1 = invalid */
    void (*t2fr)(int id);                  /* 3x3 Frame rate row (23.976 / 25 / 39) for the next 3x3 override crop_mood_play 2 | 0x1000; -1 = default */
    void (*prevset)(int fr);               /* Preview 3.3K/3K/2.8K/2.5K like the menu (2 Half, 3 Full, 4 Centre; 0x100.. CENTER_Z family); applied from the next LV restart */
    void (*restore)(void);                 /* restore user options (Resolution / Aspect ratio of mlv_lite, Preview, T2 row) - at the end or abort of a test */
    int  (*pending)(void);                 /* selected mode not applied yet (running LV differs from the options) */
    int  (*rec_dims)(int *w, int *h);      /* recording size of the effective mode from the tables (0 = unknown) */
    int  (*p11_eff)(void);                 /* effective 1x1 preset (config / override), -1 = LV is not 1x1 */
    int  (*push_bits)(void);               /* preview push during REC in EV, from the analog bit depth (0 = 14 bit) */
    const volatile uint32_t *push_n;       /* number of REC starts with the C0F42744 push (since power on) */
    const volatile int *h1n;               /* number of 1x3 HEAD1 mode lists applied since power on (info) */
    /* v2 (26.11. DSW3) */
    void (*dsw_arm)(int on);               /* 1 = clear the table and watch the engio lists, 0 = stop (default off) */
    const struct crop_dsw *dsw;            /* the table (read only for lvtest) */
};

const struct crop_tapi *crop_get_tapi(int ver);

#endif
