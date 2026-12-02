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

#define CROP_TAPI_VER 2   /* 2: + Crop presets style; a version 1 caller gets the same structure */

struct crop_tapi {
    int ver;
    int  (*t2set)(int mode, int pi);       /* mode (0 OFF / 1 1x3 / 2 3x3 / 3 1x1 / 4 3x3 HFR) + table row, like the menu; mode -1 = restore user options */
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
    int  (*style)(int st);                 /* v2: Prefs > Movie menu 0 Crop mood / 1 Crop presets (user options saved first) => readback */
    int  (*ps)(int k);                     /* v2: Crop presets > Preset k like the menu => preset read back from the keys; -1 = count, -2 = read back only */
    int  (*cat)(int c);                    /* v2: category c (0 OFF, 1 Anamorphic, 2 16:9, 3 3:2, 4 HFR) like SET on the Crop mood line => preset applied (-1 OFF) */
    int  (*psmap)(int k, int z);           /* v2: mapping only (no key written): preset k from start state z (0 current, 1 zero, 2 + j after preset j) => read back | category << 8 */
    const char * (*psname)(int k);         /* v2: name of preset k as in the menu ("1x3 5.4K 2.39 24"), 0 = invalid */
};

const struct crop_tapi *crop_get_tapi(int ver);

#endif
