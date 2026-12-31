/* lvplay_tapi.h - TEST INTERFACE of the player for the lvtest module (autotest).
 *
 * The tester module clicks through all player options while a watcher monitors the result, so the camera can be
 * tested without manual clicking.
 * Dependency direction: lvtest -> lvplay (-> lvfix), never the other way. lvplay exports a SINGLE symbol,
 * lvplay_get_tapi(); lvtest declares it weak (without lvplay it is 0 and the test does not start). The actions are exactly
 * what the menu / user keys do (Play with the selected clip, Up/Down / top wheel = another clip, MENU = quit), so the
 * test takes the same path as the user. The state is read-only.
 * Without lvtest nothing in lvplay calls into it (tick NULL).
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef LVPLAY_TAPI_H
#define LVPLAY_TAPI_H

#define LVPLAY_TAPI_VER 13   /* interface version: append fields only at the end and bump it (v11: tframe READ/FRAME events, menu, c2_take; v12: clip_text, slow, tstat cur_fr / slow / rt;
                              * v13: tframe show / show_rows, gal) */
/* PL720 enable mask lvplay_pl720 (lvplay .data, FX871): one bit per Canon 720p LV mode the player plays in (6804 native 720p, 3x3 45 / 48 / 50 / 59.94) */
enum { LVPLAY_PL7_NAT = 1, LVPLAY_PL7_45 = 2, LVPLAY_PL7_48 = 4, LVPLAY_PL7_50 = 8, LVPLAY_PL7_5994 = 16, LVPLAY_PL7_ALL = 31 };

enum { TK_NONE = 0, TK_57 = 1, TK_41 = 2, TK_NAT = 3 };   /* clip type: 1x3 2.46 (5.7K), 1x3 16:9 (4.1K), native 1080p */

struct lvplay_tclip {
    char name[16];      /* M09-1706.MLV */
    char path[48];      /* A:/DCIM/100EOS5D/M09-1706.MLV (lvtest reads the VIDF sizes itself, without playback) */
    uint32_t W, H;
    uint32_t span;      /* size of the .M00 on SD (0 = CF only) */
    int kind;           /* TK_* */
    uint32_t black;     /* black level from RAWI (0 = header not loaded) */
};

struct lvplay_tstat {
    int on, req, streaming, switching;   /* session running / start requested / stream running / clip switch in progress */
    int idle;                            /* nothing running, LV mode restored, the player could be started (otherwise the reason is in why) */
    int cur_clip, pfile;                 /* clip of the session; number of the PnnSUM file of the last session */
    uint32_t dec_ok, dec_bad;            /* decodes in the session */
    /* pb2_* / wr_* / pb4_* are filled by the lvtest sampler (set_probe) through lvplay_tprobe.stat; 0 without a sampler */
    uint32_t pb2_n, pb2_rzero, pb2_lblack;   /* PB2 samples in the session, of them RAW empty (max 0) / LCD black (Y mean < 8) */
    uint32_t pb2_ra, pb2_rl, pb2_ya, pb2_yl; /* SUMS over the session (mean = sum / pb2_n; the tester computes differences per interval) */
    int32_t wr_rel, wr_exp;              /* decoder WR pointer after the last sampled decode minus target; expected end */
    uint32_t pb4_n, pb4_min, pb4_max;    /* PB4: frame size (bytes) of the PB2 samples of the clip PLAYING NOW - min == max over >= 5 samples => clip is empty */
    int32_t b_frames;                    /* VIDF blocks in the SD part (.M00) of the last session: > 0 OK, 0 = empty, -5 = .M00 missing / unreadable (scanned at 96 MHz) */
    uint32_t sd_f50, sd_f4c;             /* flags of the Canon SD driver (dev+0x50 = locked after a transfer error, dev+0x4C = reconfigure); RAM only */
    uint32_t sd_unlocks;                 /* how many times the watcher in pl_tick released the lock (outside a session and outside REC) */
    char why[64];                        /* why it cannot start / state */
    uint32_t cur_fr;                     /* v12: clip frame number shown now (advances with the player clock: clip fps in real time, 23.976 in slow motion) */
    int slow, rt;                        /* v12: slow motion active (high frame rate clip in real time), real-time playback */
};

/* Frame events for the lvtest sampler (PB2/PB4 image watcher). Called by the player session task (decode); the sampler
 * must not block anything and the pointers are valid only during the call. Without an attached sampler lvplay calls
 * nothing and measures nothing. */
enum { LVPLAY_TP_DECODED = 1,   /* after dec_live: src/src_sz (LJ92 source still held by the decoder, uncached alias); k, slot, t0, hw_us, ck, fl, ok, late, early, dcw, t_start */
       LVPLAY_TP_SHOWN = 2,     /* after a frame is shown (not in 1x1 a1): img, k, slot, W, H, pitch, t_start, nkeys */
       LVPLAY_TP_CLIP_N = 3,    /* query: samples in the clip (no state change) */
       LVPLAY_TP_CLIP_END = 4,  /* clip switch / end of session: W, H, pitch, ok, tag, clip + log - PnnSUM summary (debug kit only), clip counters reset */
       LVPLAY_TP_SESS = 5,      /* start of session: session sums reset */
       LVPLAY_TP_READ = 6,      /* the reader finished a buffer - k, slot (buffer), fi (0 CF / 1 SD), t0, dt, ck, fl, ok, t_start; called by the READER TASK */
       LVPLAY_TP_FRAME = 7 };   /* new decoded frame to show (also 1x1) - k, img = uncached pixel (0,0) of the slot, t_start */
struct lvplay_tframe {
    const uint8_t *src; uint32_t src_sz;   /* DECODED */
    const uint8_t *img; uint32_t k, slot;  /* SHOWN: RAW pixel (0,0) of the shown ring slot, frame number, slot */
    uint32_t W, H, pitch;                  /* SHOWN, CLIP_END: RAW size of the session, line pitch (D_PITCH) */
    uint32_t t_start, nkeys;               /* SHOWN: stream start (ms), keys pressed in the session */
    char *log; int *log_n; int log_sz;     /* CLIP_END: session summary (log 0 = no debug kit => counters reset only) */
    /* timeline (DECODED, READ): t0 = start of decode / read (ms), dt = read duration, hw_us = HW decode, ck = player clock (frame),
     * fl = bit0 real time, bit1 pause, bit2 waiting for the 1st frame; ok = decodes in the session; late / early / dcw = counters of dropped / early frames / decoder waits */
    uint32_t t0, dt, hw_us, ck, fl, ok, late, early, dcw, fi;
    const char *tag, *clip;                /* CLIP_END: reason of the summary, clip name */
    const uint8_t *show; uint32_t show_rows;   /* SHOWN, v13: first row the display path reads and their number (Canon 720p, otherwise 0 rows) */
};
struct lvplay_tprobe {
    int  (*ev)(int ev, const struct lvplay_tframe *f);   /* LVPLAY_TP_*; CLIP_N returns the number of clip samples, the others 0 */
    void (*stat)(struct lvplay_tstat *s);                /* fills pb2_*, wr_*, pb4_* (called by tapi stat) */
};

/* Developer menu of the player (lvdbg). The variables belong to lvplay (CONFIG lvplay.playbtn / hdmi / mute are saved as
 * before); the menu changes them through the pointers; the actions are the player menu handlers (called by the ML menu task). */
struct lvplay_tmenu {
    int *playbtn, *hdmi, *rt, *mute, *snd, *loop, *osd;
    int  (*avail)(void);                                  /* 0 = can play, 1 = lvfix missing, 2 = LV is not 1x3 / 1080p */
    const char *(*state)(void);                           /* running / starting... / last state */
    int  (*clip)(const char **name, int *mb, int *span);  /* selected clip: 1 = valid, 0 = no MLV on CF, -1 = index out of the list */
    void (*clip_sel)(int delta);
    void (*play)(void);                                   /* Play (during a session = quit) */
    void (*gallery)(void);
};

/* Gallery (v13): op = what the user does, state = what is drawn. Coordinates are LCD coordinates 0..720 x 0..480. */
enum { LVPLAY_TG_STAT = 0, LVPLAY_TG_OPEN, LVPLAY_TG_SEL, LVPLAY_TG_GRID, LVPLAY_TG_PLAY };   /* state only; zoom key while a clip plays; select clip arg; Q; SET */
struct lvplay_tgal {
    int mode;                  /* 0 player, 1 gallery, -1 no stream */
    int ready, busy;           /* first page drawn; page being drawn / waiting to be drawn */
    int sel, per, cols, grid;  /* selected clip, tiles per page, columns, small grid */
    int n, gray;               /* tiles on this page, of them without a preview */
    int nofit;                 /* first 1x3 clip on this page (cannot play in Canon 720p), -1 = none */
    int x0, y0, w, h, y1;      /* first tile; y1 = end of the last tile row */
    int win_y, win_h;          /* Canon 720p: band of the picture */
    uint32_t ms, gen;          /* last page: drawing time; previews generated since power-on */
    char msg[64];              /* message on the display */
};
struct lvplay_tapi {
    int ver;
    void (*set_tick)(void (*tick)(uint32_t now));   /* called from the player tick (lvfix rl_task, 10x/s), also outside a session; NULL = off */
    int  (*clips)(void);                     /* reload the clip list (newest first); returns the count. Only outside a session. */
    int  (*clip)(int i, struct lvplay_tclip *c);   /* header of clip i (reads the card) => type; 0 = not possible. Only outside a session. */
    int  (*play)(int i);                     /* like menu Play with the selected clip i (switches the LV mode when needed); 0 = not possible */
    void (*goto_clip)(int i);                /* during the stream: like Up/Down to clip i (another clip type => session restart in another mode) */
    void (*quit)(void);                      /* during a session: like MENU */
    void (*stat)(struct lvplay_tstat *s);
    int  (*find)(const char *name);          /* clip index by name (M09-1706.MLV), -1 = not found; no card access */
    /* Switch the LV mode by THE SAME path as the player for a clip of another type (pl_lv_goto: crop_rec crop_mood_play, "Applying"
     * cover + zoom bounce, in 1x3 wait for a healthy FIRE preview). w: 1 = 1x3 5.7K 2.46, 3 = 1x3 4.1K 16:9, 2 = 3x3 1080p, 0 = original (Crop mood from config).
     * Runs in a temporary task (~1-5 s); 0 = not possible (session / REC / menu / another switch / mode without LV fix). State: busy, return of crop_mood_play
     * (1 switched, 0 not needed, -1 not possible, -2 1x3 unhealthy), FIRE health (1 healthy, 2 after bounce, 0 unhealthy, -1 no FIRE), duration ms. */
    int  (*lv_goto)(int w);
    void (*lv_goto_stat)(int *busy, int *ret, int *health, uint32_t *ms);
    void (*sd_fix)(void);                    /* unlock the SD driver (dev+0x50 = 0, 0x4C = 1 => Canon reconfigures on the next access) - after an error / at the end of a test */
    void (*set_probe)(const struct lvplay_tprobe *p);   /* attach the frame sampler (NULL = detach); without it lvplay measures nothing */
    const struct lvplay_tmenu *menu;                    /* developer menu of the player (debug kit) */
    const volatile uint32_t *c2_take;                   /* how many times PLAY in 1x1 was taken over without our preview running; read-only */
    /* v12: texts the user sees. i >= 0: clip i after clip() (header loaded): "binning|gallery label|resolution|gallery info line"
     * (tile centre / top / bottom and the bottom bar); i = -1: the player info bar of the running stream. 0 = not available. Read only. */
    int  (*clip_text)(int i, char *o, int n);
    int  (*slow)(int on);                    /* during the stream: like the Creative photo key on a high frame rate clip (1 slow motion, 0 real time); returns slow motion active, -1 = not applicable */
    int  (*gal)(int op, int arg, struct lvplay_tgal *g);   /* v13: gallery during a session (LVPLAY_TG_*); 1 = done, 0 = not possible now; g may be NULL */
};

const struct lvplay_tapi *lvplay_get_tapi(int ver);

#endif
