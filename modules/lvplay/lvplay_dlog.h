/* lvplay_dlog.h - log sink of the debug kit (lvdbg) for lvplay. The kit sets lvplay_dl at its init; 0 in release = no
 * formatting, no buffer, no file. The line formats of the session log (ML/LOGS/PnnSUM.TXT) and of PLWAIT.TXT live in the
 * kit (format tables by id).
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef _lvplay_dlog_h_
#define _lvplay_dlog_h_

struct lvplay_dlog {
    char *(*alloc)(int size, int *len);  /* first playback: session buffer (also used by lvfix client.log and lvtest), len = its fill */
    void  (*log)(int id, ...);           /* append session line #id with these values (caller checks room) */
    int   (*next_idx)(void);             /* new session: number nn of the next free PnnSUM.TXT */
    void  (*flush)(int idx);             /* write the session buffer to ML/LOGS/PnnSUM.TXT (card-write gate inside) */
    int   (*wready)(void);               /* 1 = PLWAIT may be written now (card-write gate of lvfix) */
    void  (*wlog)(const char *t);        /* PLWAIT line with a ready text */
    void  (*wlogf)(int id, ...);         /* PLWAIT line #id with these values */
};

extern const struct lvplay_dlog *lvplay_dl;

#endif
