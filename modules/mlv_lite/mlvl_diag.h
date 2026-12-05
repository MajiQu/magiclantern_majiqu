/* mlv_lite -- read-only recording telemetry for the development kit (lvdbg / lvtest).
 * mlv_lite exports only the function mlvl_get_diag(ver); the counters themselves stay static. The client asks for the
 * version it knows; NULL = mlv_lite does not provide it (or is not loaded). The structure only grows (new fields are
 * appended at the end, MLVL_DIAG_VER + 1).
 * A client (without MLVL_DIAG_IMPL) gets the names mlvl_xxx as macros over the table: without mlv_lite an empty table
 * returns null pointers, so existing checks like "&mlvl_xxx[0] != 0" / "&mlvl_xxx ? ... : -1" keep working unchanged.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef _mlvl_diag_h_
#define _mlvl_diag_h_

#define MLVL_DIAG_VER 2   /* 2: + huf (Smaller files) */
#define MLVL_DIAG_SL_W 19   /* words per slot snapshot (SL1_N + 3) */

struct mlvl_diag {
    uint32_t ver;                          /* = MLVL_DIAG_VER of the implementation */
    uint32_t size;                         /* sizeof(struct mlvl_diag) of the implementation */
    volatile uint32_t *srm;                /* [37] SRM block ring */
    volatile uint32_t *og1b;               /* [2]  attempts, SRM blocks after */
    volatile uint32_t (*sl)[MLVL_DIAG_SL_W];   /* [2][19] slot snapshot */
    volatile uint32_t *vs;                 /* [8]  vsync / clip slots */
    volatile uint32_t *fb1x;               /* free_buffers saw a different RAW buffer */
    volatile uint32_t *blk;                /* [3]  clip black level */
    volatile uint32_t *gd;                 /* [6]  Global Draw in our preview */
    volatile uint32_t *a38;                /* [16] first VIDF frameNumber mismatch */
    volatile uint32_t *wg;                 /* [32] writes by group size (2 writer threads x 16) */
    volatile uint32_t *sdw;                /* [7]  SD writer during card spanning */
    volatile uint32_t *wr;                 /* [8]  per writer thread: kB, ms writing, ms outside writes, write count */
    volatile uint32_t *bst;                /* [25] slot layout + clip buffer state */
    volatile uint32_t *lvf;                /* [3]  lvface termination at REC start */
    volatile uint32_t *aws_c;              /* [7]  AEWB suspend through the Canon path */
    volatile uint32_t *linkcap_n;          /* CAPTURING slots moved per clip */
    const int *linkcap;                    /* 1 = moving CAPTURING slots enabled (constant) */
    volatile uint32_t *cpb;                /* [6]  compress_task priority: raises, restores, errors, last code, run_prio before / after */
    const int *cprio;                      /* compress_task priority at creation (constant) */
    volatile uint32_t *huf;                /* [26] Smaller files: Huffman table per clip (ver 2; [14..16] mode + LiveView statistics, [17..25] mode 2 adaptation, FX902) */
};

#ifndef MLVL_DIAG_IMPL
extern const struct mlvl_diag *mlvl_get_diag(int ver) __attribute__((weak));
static inline const struct mlvl_diag *mlvl_dg(void)
{
    static const struct mlvl_diag none;   /* without mlv_lite: all pointers 0 */
    const struct mlvl_diag *d = &mlvl_get_diag ? mlvl_get_diag(MLVL_DIAG_VER) : 0;
    return d ? d : &none;
}
#define mlvl_srm       (mlvl_dg()->srm)
#define mlvl_og1b      (mlvl_dg()->og1b)
#define mlvl_sl        (mlvl_dg()->sl)
#define mlvl_vs        (mlvl_dg()->vs)
#define mlvl_fb1x      (*mlvl_dg()->fb1x)
#define mlvl_blk       (mlvl_dg()->blk)
#define mlvl_gd        (mlvl_dg()->gd)
#define mlvl_a38       (mlvl_dg()->a38)
#define mlvl_wg        (mlvl_dg()->wg)
#define mlvl_sdw       (mlvl_dg()->sdw)
#define mlvl_wr        (mlvl_dg()->wr)
#define mlvl_bst       (mlvl_dg()->bst)
#define mlvl_lvf       (mlvl_dg()->lvf)
#define mlvl_aws_c     (mlvl_dg()->aws_c)
#define mlvl_linkcap_n (*mlvl_dg()->linkcap_n)
#define mlvl_linkcap   (*mlvl_dg()->linkcap)
#define mlvl_cpb       (mlvl_dg()->cpb)
#define mlvl_cprio     (*mlvl_dg()->cprio)
#define mlvl_huf       (mlvl_dg()->huf)
#endif

#endif
