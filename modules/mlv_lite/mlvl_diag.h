/* mlv_lite — read-only telemetrie zaznamu pro vyvojovy kit (lvdbg / lvtest).
 * mlv_lite exportuje jen funkci mlvl_get_diag(ver); citace samotne jsou static. Klient zada verzi, kterou zna;
 * NULL = mlv_lite ji neumi (nebo neni nacten). Struktura se jen prodluzuje (nove polozky na konec, MLVL_DIAG_VER + 1).
 * Klient (bez MLVL_DIAG_IMPL) dostane jmena mlvl_xxx jako makra nad tabulkou: bez mlv_lite vraci prazdna tabulka
 * nulove ukazatele ⇒ stavajici kontroly „&mlvl_xxx[0] != 0“ / „&mlvl_xxx ? … : -1“ plati beze zmeny. */
#ifndef _mlvl_diag_h_
#define _mlvl_diag_h_

#define MLVL_DIAG_VER 1
#define MLVL_DIAG_SL_W 19   /* slov na snimek slotu (SL1_N + 3) */

struct mlvl_diag {
    uint32_t ver;                          /* = MLVL_DIAG_VER implementace */
    uint32_t size;                         /* sizeof(struct mlvl_diag) implementace */
    volatile uint32_t *srm;                /* [37] SRM1 kruh bloku SRM */
    volatile uint32_t *og1b;               /* [2]  SRM2 pokusu, bloku SRM po */
    volatile uint32_t (*sl)[MLVL_DIAG_SL_W];   /* [2][19] SLOT1 snimek slotu */
    volatile uint32_t *vs;                 /* [8]  SLOT1 vsync / sloty klipu */
    volatile uint32_t *fb1x;               /* FB1X free_buffers s jinym RAW bufferem */
    volatile uint32_t *blk;                /* [3]  BLK1 cerna klipu */
    volatile uint32_t *gd;                 /* [6]  GD1 Global Draw v nasem nahledu */
    volatile uint32_t *a38;                /* [16] 1. neshoda VIDF frameNumber */
    volatile uint32_t *wg;                 /* [32] zapisy podle velikosti skupiny (2 vlakna × 16) */
    volatile uint32_t *sdw;                /* [7]  SDW1 SD zapisovac pri spanning */
    volatile uint32_t *wr;                 /* [8]  zapis per vlakno: kB, ms zapis, ms mimo zapis, zapisu */
    volatile uint32_t *bst;                /* [25] BUF1 rozvrzeni slotu + stav bufferu klipu */
    volatile uint32_t *lvf;                /* [3]  MHC2 ukonceni lvface pri startu REC */
    volatile uint32_t *aws_c;              /* [7]  AWS2 suspend AEWB Canonovou cestou */
    volatile uint32_t *linkcap_n;          /* presunutych slotu CAPTURING (FX308) za klip */
    const int *linkcap;                    /* 1 = presun slotu CAPTURING zapnut (konstanta) */
    volatile uint32_t *cpb;                /* [6]  FX321 priorita compress_task: zvyseni, navraty, chyby, kod, run_prio pred / po */
    const int *cprio;                      /* priorita compress_task pri vzniku (konstanta) */
};

#ifndef MLVL_DIAG_IMPL
extern const struct mlvl_diag *mlvl_get_diag(int ver) __attribute__((weak));
static inline const struct mlvl_diag *mlvl_dg(void)
{
    static const struct mlvl_diag none;   /* bez mlv_lite: vsechny ukazatele 0 */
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
#endif

#endif
