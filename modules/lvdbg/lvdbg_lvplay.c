/*
 * lvdbg_lvplay.c — prijemce logu prehravace lvplay (FW1, 24.11.2026; F plan D5): souhrn sezeni PnnSUM.TXT a denik PLWAIT.TXT.
 *
 * Driv formatoval a zapisoval lvplay sam (makra SP / pl_wlog). Ted lvplay vola jen lvplay_dl (modules/lvplay/lvplay_dlog.h) s id radku
 * a hodnotami; formaty jsou DOSLOVA v lvdbg_lvplay_fmt.h (generovano z lvplay.c), buffer souhrnu (48 kB) alokuje kit ve stejnou chvili
 * jako driv lvplay (1. prehravani, pl_mem_once) a do tehoz bufferu dal pisou lvfix (client.log) a lvtest (tframe.log).
 * Vysledny text je bajtove stejny: ML snprintf(b, n, …) = vsnprintf(b, n - 1, …) (src/stdio.c), stejne orezy (PL_LOG_SZ - 2, t[N], b[256]).
 * Zapis na kartu jen pres branu lvfix fio_ok (pravidlo 2); lvplay po vypinaci nic nevola (pl_shut / pl_pwr_ev kontroluje on).
 * UI anglicky, komentare cesky. ⚠️ ML snprintf umi jen %d %x %08x %s.
 */

#include <module.h>
#include <dryos.h>
#include <bmp.h>
#include "../lvfix/lvfix_api.h"
#include "../lvplay/lvplay_dlog.h"
#include "lvdbg_lvplay_fmt.h"

extern const struct lvfix_api *lvfix_get_api(int ver) __attribute__((weak));
static const struct lvfix_api *lp_lf(void) { return &lvfix_get_api ? lvfix_get_api(LVFIX_API_VER) : 0; }

static char *lp_buf = 0; static int lp_cap = 0; static int *lp_len = 0;   /* buffer souhrnu (delka zije v lvplay: ser_sn) */

static char *lp_alloc(int size, int *len)
{
    if (!lp_buf) { lp_buf = malloc(size); lp_cap = lp_buf ? size : 0; }
    lp_len = len;
    return lp_buf;
}
static void lp_log(int id, ...)   /* = driv SP: ser_sn += snprintf(pl_log + ser_sn, PL_LOG_SZ - ser_sn, …); strop PL_LOG_SZ - 2 */
{
    if (!lp_buf || !lp_len || id < 0 || id >= PLD_N) return;
    int n = *lp_len;
    va_list ap;
    va_start(ap, id);
    n += vsnprintf(lp_buf + n, lp_cap - n - 1, pld_fmt[id], ap);
    va_end(ap);
    if (n > lp_cap - 2) n = lp_cap - 2;
    *lp_len = n;
}
static int lp_next_idx(void)   /* = driv pl_session: prvni volne cislo PnnSUM */
{
    uint32_t sz; int i; char fn[32];
    for (i = 0; i < 99; i++) { snprintf(fn, sizeof(fn), "ML/LOGS/P%02dSUM.TXT", i); if (FIO_GetFileSize(fn, &sz) != 0) break; }
    return i;
}
static void lp_flush(int idx)   /* = driv ser_flush (FIO_CreateFile pres branu lvfix pl_fcreate) */
{
    if (!lp_buf || !lp_len) return;
    const struct lvfix_api *lf = lp_lf();
    if (lf && !lf->fio_ok()) return;
    char fn[32]; snprintf(fn, sizeof(fn), "ML/LOGS/P%02dSUM.TXT", idx);
    FILE *f = FIO_CreateFile(fn); if (!f) return;
    FIO_WriteFile(f, lp_buf, *lp_len); FIO_CloseFile(f);
}
static int lp_wready(void) { const struct lvfix_api *lf = lp_lf(); return lf && lf->fio_ok(); }
static void lp_wlog(const char *t)   /* = driv pl_wlog po brane (lvplay kontroluje kit / lf / vypinac / wready) */
{
    FILE *f = FIO_CreateFileOrAppend("ML/LOGS/PLWAIT.TXT"); if (!f) return;
    char b[256]; int n = snprintf(b, sizeof(b), "t=%d %s\n", (int)get_ms_clock(), t); if (n > (int)sizeof(b) - 1) { n = (int)sizeof(b) - 1; b[n - 1] = '\n'; }   /* FX565 [M]: 128 B uriznul radek PH3 i s koncem radku */
    FIO_WriteFile(f, b, n); FIO_CloseFile(f);
}
static void lp_wlogf(int id, ...)   /* = driv { char t[N]; snprintf(t, sizeof(t), …); pl_wlog(t); } v lvplay */
{
    if (id < 0 || id >= PWD_N) return;
    char t[256];
    va_list ap;
    va_start(ap, id);
    vsnprintf(t, pwd_fmt[id].sz - 1, pwd_fmt[id].fmt, ap);
    va_end(ap);
    lp_wlog(t);
}

static const struct lvplay_dlog lp_dl = { .alloc = lp_alloc, .log = lp_log, .next_idx = lp_next_idx, .flush = lp_flush, .wready = lp_wready, .wlog = lp_wlog, .wlogf = lp_wlogf };
extern const struct lvplay_dlog *lvplay_dl __attribute__((weak));

void lvdbg_lvplay_init(void)   /* volano z lvdbg_mods_init */
{
    if (&lvplay_dl) lvplay_dl = &lp_dl;
}
