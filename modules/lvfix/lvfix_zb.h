/* lvfix_zb.h - zoom bounce state of Canon's LiveView manager (Gmt, WAKU, EVF, AEWB), READ FROM RAM ONLY.
 * Shared by the lvfix x1 request gate (ZB3, always on), the ZB2 probe (lvdbg, debug kit) and the ZBS harness (lvtest):
 * one place for the addresses and predicates. Source: ROM 5D3 1.2.3 (key points verified by disassembly):
 *   FF0DDCA8 / FF0DDD58  gmt = *(0x240F8) (malloc 0xBA0, 0 outside LV); FF0DDD18-40 GMTState +0xC, WAKU +0x14
 *   FF170660-68          gmtCheckModeChangeStatus: +0x504 == 0x13 (done mask EVF 0x01 | AEWB 0x02 | OICU 0x10) => FF17068C +0xAD8 = 4
 *   FF17042C-40          gmtModeChange applies the change only when +0x500 == 0x11 && +0xAD8 <= 0, otherwise
 *                        gmtSaveModeChangeEvent (+0xAD4 |= 1)
 *   FF171700-28          every VD: +0xAD8 >= 0 => -1; at 0 in state 6 gmtIssueSavedEvent, then -1
 *   FF16C5C0 / FF16D7D4-E8  evf +0x40 = pending action (0x14 = none), +0x30 = frame state 0..4: 0 after a mode change
 *                        (FF16D2F4 / FF16D7E4), 1 = 1st frame (one VD), then 4 (FF16D8A0) or 2, 3, 4 via PBSync (LV handler
 *                        evfVdInterrupt FF16B588: FF16BDD8 / FF16BDF4-BF38); 4 stays from the previous mode;
 *                        FF2402BC aewb +0x50 = 1 (action 4 in progress)
 *   FF17B548             COM_ACT: context of member i = *(0x46380 + 4i), handler = *(0x463B0 + 4i) (EVF i 1, AEWB i 3)
 * State objects = ML struct state_object (matrix +0x10, inputs +0x14, states +0x18, state +0x1C). A pointer is valid only in RAM
 * 0x1000..0x1FFFFFFF and aligned, otherwise state 0xFF / fields 0. Nothing is written: no hook, no MMIO. Reads without a lock
 * (words, benign race - a value may be one transition old).
 * SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef LVFIX_ZB_H
#define LVFIX_ZB_H

#define ZB_A_GMT     0x000240F8u   /* gmt object (LiveView manager) */
#define ZB_A_EVFST   0x00025F1Cu   /* EvfState (= ML EVF_STATE) */
#define ZB_A_EVF     0x00046384u   /* EVF object (COM_ACT ctx[1]) */
#define ZB_A_AEWB    0x00024354u   /* AEWB object (= ctx[3] 0x4638C) */
#define ZB_M_GMT     0xFF802DD8u   /* GMTState matrix, 26 inputs x 13 states */
#define ZB_M_WAKU    0xFF804A1Cu   /* WAKU matrix 20 x 12 */
#define ZB_M_EVF     0xFF801E70u   /* EvfState matrix 15 x 10 */

struct zb_st {
    uint32_t g;            /* Gmt object (0 = LV not running / invalid) */
    uint32_t gs, ws;       /* GMTState, WAKU state (0xFF = invalid pointer) */
    uint32_t m, pm, sv;    /* +0x504 done mask (target 0x13), +0x500 enable (0x11), +0xAD4 saved events (bit 0 = zoom) */
    int32_t  cd;           /* +0xAD8 VD countdown after a change (-1 idle, 4..1 deferred) */
    uint32_t zr, ze, zd;   /* zoom requested +0x66C, applied +0xB80, delivered by property +0xA44 (zd only with full) */
    uint32_t tix;          /* +0x110 mode table index (only with full) */
    uint32_t es, ea, e30;  /* EvfState, evf +0x40 pending action (0x14 none), evf +0x30 frame state 0..4 (0 after a change, 1 = 1st frame for one VD, 2/3 PBSync, 4 = settled, also left over) */
    uint32_t aw, as;       /* aewb +0x50 (1 = action 4 in progress), AEWBState (only with full) */
};

static inline uint32_t zb_rd(uint32_t a) { return *(const volatile uint32_t *)a; }
static inline int zb_okp(uint32_t p) { return p >= 0x1000u && p < 0x20000000u && !(p & 3u); }
static inline uint32_t zb_sst(uint32_t so) { return zb_okp(so) ? zb_rd(so + 0x1Cu) : 0xFFu; }
static inline int zb_so_ok(uint32_t so, uint32_t mat, uint32_t ni, uint32_t ns)
{
    return zb_okp(so) && zb_rd(so + 0x10u) == mat && zb_rd(so + 0x14u) == ni && zb_rd(so + 0x18u) == ns;
}
/* Self-check of the addresses against ROM (0 = all match). Bits: 1 gmt invalid (LV not running), 2 ctx 0x26280 != gmt,
 * 4 ctx 0x46388 != gmt, 8 GMTState, 0x10 WAKU, 0x20 EvfState (matrix / dimensions), 0x40 EVF object, 0x80 AEWB object / ctx 0x4638C,
 * 0x100 COM_ACT handlers EVF / OICU / AEWB. */
static inline uint32_t zb_adr(void)
{
    const uint32_t g = zb_rd(ZB_A_GMT);
    if (!zb_okp(g)) return 1u;
    uint32_t b = 0;
    if (zb_rd(0x00026280u) != g) b |= 2u;
    if (zb_rd(0x00046388u) != g) b |= 4u;
    if (!zb_so_ok(zb_rd(g + 0xCu), ZB_M_GMT, 26u, 13u)) b |= 8u;
    if (!zb_so_ok(zb_rd(g + 0x14u), ZB_M_WAKU, 20u, 12u)) b |= 0x10u;
    if (!zb_so_ok(zb_rd(ZB_A_EVFST), ZB_M_EVF, 15u, 10u)) b |= 0x20u;
    if (!zb_okp(zb_rd(ZB_A_EVF))) b |= 0x40u;
    {   const uint32_t aw = zb_rd(ZB_A_AEWB); if (!zb_okp(aw) || zb_rd(0x0004638Cu) != aw) b |= 0x80u; }
    if (zb_rd(0x000463B4u) != 0xFF16A638u || zb_rd(0x000463B8u) != 0xFF17B53Cu || zb_rd(0x000463BCu) != 0xFF0FFBF0u) b |= 0x100u;
    return b;
}
/* State snapshot; full = 0 only the predicate fields (product), 1 also zd / tix / as (probe). */
static inline void zb_read(struct zb_st *s, int full)
{
    const uint32_t g = zb_rd(ZB_A_GMT), ok = zb_okp(g);
    s->g = ok ? g : 0u;
    s->gs = ok ? zb_sst(zb_rd(g + 0xCu)) : 0xFFu;   s->ws = ok ? zb_sst(zb_rd(g + 0x14u)) : 0xFFu;
    s->m = ok ? zb_rd(g + 0x504u) : 0u;            s->pm = ok ? zb_rd(g + 0x500u) : 0u;           s->sv = ok ? zb_rd(g + 0xAD4u) : 0u;
    s->cd = ok ? (int32_t)zb_rd(g + 0xAD8u) : 0;    s->zr = ok ? zb_rd(g + 0x66Cu) : 0u;          s->ze = ok ? zb_rd(g + 0xB80u) : 0u;
    s->es = zb_sst(zb_rd(ZB_A_EVFST));
    {   const uint32_t ev = zb_rd(ZB_A_EVF); s->ea = zb_okp(ev) ? zb_rd(ev + 0x40u) : 0xFFu; s->e30 = zb_okp(ev) ? zb_rd(ev + 0x30u) : 0xFFu; }
    {   const uint32_t aw = zb_rd(ZB_A_AEWB); s->aw = zb_okp(aw) ? zb_rd(aw + 0x50u) : 0xFFu;
        s->as = (full && zb_okp(aw)) ? zb_sst(zb_rd(aw + 0xCu)) : 0xFFu; }
    s->zd = (full && ok) ? zb_rd(g + 0xA44u) : 0u; s->tix = (full && ok) ? zb_rd(g + 0x110u) : 0u;
}
/* lvdbg_zb2_stat (debug kit lvdbg -> lvtest ZBS, weak): ZB2 probe summary since it was enabled (cumulative; lvtest takes the
 * difference per block). */
enum { ZS_N = 0,   /* bounce (phase 0) */
       ZS_S,       /* records completed (ZB2S line) */
       ZS_A3, ZS_APRE, ZS_B3, ZS_BPRE,   /* arm A (zb_gate 0) / B (1): bounce with phase 3, of which precursor PRE (ds 1 before Canon finished x5 / started x1: phase 3 sv & 1 || ze != 1 || cd > 0) */
       ZS_HYB, ZS_TOUT, ZS_ADR, ZS_CUT,  /* verdict HYB (hybrid at +3 s or ZB2H), TOUT (wait / gate timeout), ADR (address self-check), CUT (phase missing) */
       ZS_H,       /* ZB2H lines (persistent hybrid) */
       ZS_DROP,    /* lines dropped (buffer full, card writes not allowed) */
       ZS_LOST,    /* records overwritten before they were printed */
       ZS_DMV,     /* bounce with a growing DM ring seq (the ring is alive) */
       ZS_DMF,     /* DMRnn.TXT files */
       ZS_LVD,     /* last verdict: 0 OK 1 PRE 2 HYB 3 TOUT 4 ADR 5 CUT */
       ZS_LGW,     /* last gate wait, ms */
       ZS_LTX1,    /* last tx1 ms (readout back to x1; 0 = not measured) */
       ZS_LT0,     /* phase 0 time of the last bounce (get_ms_clock) - window after a crop_rec bounce in lvtest */
       ZS_NN };
/* P_x1: Canon finished x5 - Gmt idle (state 6, mask 0x13, enable 0x11, countdown done, nothing saved), WAKU accepts zoom (6/7/8),
 * zoom requested = applied = 5, EVF s5 with no pending action and settled (e30 4; 1 lasts one VD only, polling never saw it -
 * fx728 with e30 == 1: every wait hit the 1000 ms cap). e30 4 alone is no proof of x5 (it stays from x1); the proof is ze 5 +
 * mask 0x13 + countdown done (gmtModeChange clears the mask FF17045C before it writes ze FF1704E0), AEWB with no action in progress
 * => Canon applies an x1 request immediately (gmtModeChange). */
static inline int zb_px1(const struct zb_st *s)
{
    return s->g && s->gs == 6u && s->m == 0x13u && s->pm == 0x11u && s->cd <= 0 && !(s->sv & 1u) && s->ws >= 6u && s->ws <= 8u
        && s->zr == 5u && s->ze == 5u && s->es == 5u && s->ea == 0x14u && s->e30 == 4u && s->aw == 0u;
}
#endif
