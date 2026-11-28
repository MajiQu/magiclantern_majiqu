/* lvdbg_hfr8.h -- HFR8 (28.11.2026): passive watcher of the compression section in Canon 720p during REC (kit only).
 * Shared between lvdbg_mods.c (lossless stage taps) and lvdbg_lvfix.c (LVR line). SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef LVDBG_HFR8_H
#define LVDBG_HFR8_H
struct hfr8_cls {   /* one class = buffer b (0/1) x result (OK / -3); counts per clip */
    uint32_t n, dsum, dmin, dmax;   /* compressions, HW time start -> completion CBR (us) */
    uint32_t nocbr, cbrpre;         /* woke without a CBR after the start / a CBR arrived between Prepare and Start */
    uint32_t amis, wneg;            /* write ch 0x11 start != WR1 of the suite / ch 0x11 wrote <= 0 bytes */
    uint32_t r375, r130, c1, c11;   /* C0F375B4 / C0F13068 / read conn 1 route C0F05024 / ch 0x11 write conn changed Start -> completion */
    uint32_t run11;                 /* ch 0x11 still running at completion */
    uint32_t la11, lp11, lout, lwr1, lc1, lc11, l375, l130, ld;   /* last record of the class */
    /* HFR9: input buffer address (last, OR of the low 12 bits), odd frame numbers, written bytes sum (ch 0x11), RD1 (ch 0x19) read short of
     * the expected bytes + last read bytes, input samples unchanged since the previous frame in the same buffer (any / all 8 points, OR mask),
     * EDMAC channels 0..47 running at the start / at the completion CBR (OR / AND, 2 words each) */
    uint32_t lin, inlo, fodd, wsum, wn, rdinc, lrd, lexp, stany, stall, stmask;
    uint32_t sor[2], sand[2], wor[2], wand[2];
    /* HFR10: RAW slurp = EDMAC ch 4 on write conn 0 (sensor stream of the NEXT frame): its target == the compressed input, running and progress
     * (permille of raw_info.frame_size) at the compression start and at the completion CBR (sum / min / max), last target */
    uint32_t s4same, s4rs, s4rw, s4ps, s4pw, s4mins, s4maxs, s4minw, s4maxw, s4n, ls4a;
};
extern volatile struct hfr8_cls hfr8_c[4];   /* [2 * b + bad] */
#endif
