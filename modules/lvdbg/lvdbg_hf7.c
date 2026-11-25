/* lvdbg_hf7.c — HF7P0: PASIVNI recon pro HFR L2 (25.11.2026; jen debug kit lvdbg — produkt beze zmeny, zadna paka, zadny hak).
 * Zadani: memory research_2026_11_25_hfr_l2/SYNTEZA.md §5 P0 — PRED armovanim L2 (develop 720p na vsechny radky zaznamu) zmerit v Canon 720p
 * (nativ + 3x3 720p presety 45 / 48 / 50 / 59.94 v T2 casti 24) a pro srovnani v 1080p:
 *   (a) zivy slot SSDEV: objekt *(0x26408) + 0xC ⇒ data + 8 (stejna cesta jako lvfix ssd_handle fallback): word0, +0x13C, +0x144, +0x150, +0x164,
 *       +0x178, +0x188, pyramida L0 +0x40; shoda 124 slov s ROM k1 0xFF93FAA0 (1080p) a k2 0xFF93FC90 (720p) [R overeno 25.11.: k2 w0 2, 144/164 720, 188 650],
 *   (b) zivy SSLT S v RAM 0x567C8 (tataz adresa jako M0 „SSLT S+0x1C H“): +0x00 / +0x14 / +0x1C / +0x28 / +0x2C / +0x3C; shoda 71 slov s ROM 720p 0xFF967D5C
 *       (w0 6, +0x1C 656) a 1080p 0xFF95C740 (w0 5, +0x1C 1280); ROM mezi sebou 68/71,
 *   (c) HD / YUV platno: C0F04A08 (EDMAC ch 0x0A, zapisuje EEKO; MEM primo jako M0) kazdy tik ⇒ histogram po 256 kB kosich (max 24) + min / max / posledni / pocet;
 *       souvisle useky kosu = buffery, ve kterych Canon v rezimu pise (zakladna, rozteč) ⇒ kapacita pro L2 se hodnoti na PC (srovnani zakladen 720p s 1080p),
 *   (d) engio stin (shamem_read jako M0): 08184 prepro, 3844C pyramida L0, 1A00C develop, 04A10 hdsz, 11394.
 * Kategorie = rezim (C0F06804 + Canon video_mode_resolution / fps) v klidnem LV (lv, ne pauza, ds 1, bez menu, rezim stabilni >= 2 s; za REC se jen pocita):
 * POSLEDNI vzorek slotu / SSLT / stinu + pocet vzorku + pocet zmen slotu, histogram ze VSECH vzorku (ne „prvnich N“). Blok se vypise pri zmene rezimu nebo konci LV
 * (min 30 vzorku), max 24 bloku za zapnuti, soubor ML/LOGS/HF7P0.TXT; 1. radek = HF7P0 START + BUILD_ID + konfigurace (pravidlo 13).
 * Pravidla: po vypinaci / SHUT_REQ tik hned return (1); zapis jen pres fio_ok lvfix a jen z ticku rl_task (2, 4); do Canonu se nic nepise (7), bez paky (12);
 * zadny zamceny blok MMIO (C0F13 / C0E2 / C0E0) se necte (5). ML snprintf: jen %d %x %s, pocet konverzi = pocet argumentu.
 * Cena: tik 10 Hz v LV ~ 20 cteni RAM / MMIO + hledani kose (<= 24); shoda slov (195 cteni) jen 1× pri vypisu bloku. Mimo LV nic. */
#include <module.h>
#include <dryos.h>
#include <tasks.h>
#include <property.h>
#include <propvalues.h>
#include <bmp.h>
#include <mem.h>
#include <menu.h>

#ifndef LVDBG_BUILD
#define LVDBG_BUILD "dev"
#endif
extern uint32_t shamem_read(uint32_t addr);

#define HF7_NB   24u          /* kosu 256 kB na rezim */
#define HF7_MINN 30u          /* min. vzorku na blok */
#define HF7_MAXB 24u          /* max. bloku za zapnuti */
#define HF7_BUF  3072
#define HF7_SSD_OBJP 0x00026408u   /* lvfix SSD_OBJP (literal [0xFF183B44]) */
#define HF7_SSLT_RAM 0x000567C8u   /* M0 „SSLT S“ */
#define HF7_ROM_K1 0xFF93FAA0u
#define HF7_ROM_K2 0xFF93FC90u
#define HF7_ROM_S720  0xFF967D5Cu
#define HF7_ROM_S1080 0xFF95C740u

typedef struct {
    uint32_t k6804, vres, fps;
    uint32_t n, nrec, nchg, t0, t1;
    uint32_t sl[9];      /* slot posledni: obj, h, w0, +13C, +144, +150, +164, +178, +188 */
    uint32_t pyr0;
    uint32_t ss[6];      /* SSLT RAM +00 +14 +1C +28 +2C +3C */
    uint32_t sh[5];      /* stin 08184 3844C 1A00C 04A10 11394 */
    uint32_t amin, amax, alast;
    uint32_t bk[HF7_NB], bn[HF7_NB], nbk, bov;
} hf7_cat_t;

static int (*hf7_fio)(void) = 0; static const volatile uint32_t *hf7_pwr = 0;
void hf7_bind(int (*fio_ok)(void), const volatile uint32_t *pwr) { hf7_fio = fio_ok; hf7_pwr = pwr; }
static inline int hf7_off(void) { return !hf7_pwr || *hf7_pwr || ml_shutdown_requested; }   /* pravidlo 1 (a bez attach nic) */

static hf7_cat_t hf7_c;
static uint32_t hf7_k = 0xFFFFFFFFu, hf7_vr = 0xFFFFFFFFu, hf7_ks = 0, hf7_nblk = 0, hf7_hdr = 0, hf7_drop = 0;
static char hf7_b[HF7_BUF]; static int hf7_bl = 0; static uint32_t hf7_tfl = 0;
static char hf7_l[320];   /* radek (jen tik rl_task — static, zasobnik ulohy maly) */

static inline int hf7_okr(uint32_t a) { return a >= 0x1000u && a < 0x20000000u && !(a & 3u); }   /* RAM ARM */
static inline uint32_t hf7_rd(uint32_t a) { return *(const volatile uint32_t *)a; }

static void hf7_out(int n)
{
    if (n <= 0) return;
    if (n > (int)sizeof(hf7_l) - 1) { n = (int)sizeof(hf7_l) - 1; hf7_l[n - 1] = '\n'; }
    if (hf7_bl + n > HF7_BUF) { hf7_drop++; return; }
    memcpy(hf7_b + hf7_bl, hf7_l, (size_t)n); hf7_bl += n;
}
static void hf7_flush(uint32_t now)
{
    hf7_tfl = now | 1u;
    if (!hf7_bl || !hf7_fio || !hf7_fio()) return;   /* pravidlo 2: za REC / po vypinaci ne — zustava v RAM */
    FILE *f = FIO_CreateFileOrAppend("ML/LOGS/HF7P0.TXT"); if (!f) return;
    FIO_WriteFile(f, hf7_b, (size_t)hf7_bl); FIO_CloseFile(f); hf7_bl = 0;
}
static uint32_t hf7_slot(void)   /* data slotu (h + 8) nebo 0 */
{
    const uint32_t b = hf7_rd(HF7_SSD_OBJP); if (!hf7_okr(b)) return 0u;
    const uint32_t h = hf7_rd(b + 0xCu); if (!hf7_okr(h)) return 0u;
    return h + 8u;
}
static int hf7_same(uint32_t ram, uint32_t rom, int nw)   /* shoda slov RAM vs ROM */
{
    if (!hf7_okr(ram)) return -1;
    int s = 0; for (int k = 0; k < nw; k++) if (hf7_rd(ram + 4u * (uint32_t)k) == hf7_rd(rom + 4u * (uint32_t)k)) s++;
    return s;
}
static void hf7_start_line(void)
{
    if (hf7_hdr) return;
    hf7_hdr = 1;
    int n = snprintf(hf7_l, sizeof(hf7_l), "HF7P0 START %s | pasivni recon HFR L2 (zadna paka, zadny hak, jen cteni) | kose 256 kB max %d, min %d vz./rezim, max %d bloku, tik 10 Hz | ROM SSLT 720p %x w0 %d +1C %d, 1080p %x w0 %d +1C %d | slot ROM k1 %x +144 %d, k2 %x +144 %d\n",
                     LVDBG_BUILD, (int)HF7_NB, (int)HF7_MINN, (int)HF7_MAXB, (unsigned)HF7_ROM_S720, (int)hf7_rd(HF7_ROM_S720), (int)hf7_rd(HF7_ROM_S720 + 0x1Cu),
                     (unsigned)HF7_ROM_S1080, (int)hf7_rd(HF7_ROM_S1080), (int)hf7_rd(HF7_ROM_S1080 + 0x1Cu), (unsigned)HF7_ROM_K1, (int)hf7_rd(HF7_ROM_K1 + 0x144u),
                     (unsigned)HF7_ROM_K2, (int)hf7_rd(HF7_ROM_K2 + 0x144u));
    hf7_out(n);
}
static void hf7_close(void)   /* blok rezimu do bufferu (tik) */
{
    hf7_cat_t *c = &hf7_c;
    if (c->n < HF7_MINN || hf7_nblk >= HF7_MAXB) { memset(c, 0, sizeof(*c)); return; }
    hf7_nblk++;
    hf7_start_line();
    const uint32_t d = hf7_slot();
    const int sk1 = d ? hf7_same(d, HF7_ROM_K1, 124) : -1, sk2 = d ? hf7_same(d, HF7_ROM_K2, 124) : -1;
    const int s720 = hf7_same(HF7_SSLT_RAM, HF7_ROM_S720, 71), s1080 = hf7_same(HF7_SSLT_RAM, HF7_ROM_S1080, 71);
    int n = snprintf(hf7_l, sizeof(hf7_l), "HF7 REZIM %d/%d | 6804 %x | Canon video %s fps %d | vzorku %d (za REC jen pocitano %d) | t %d..%d ms | ztraceno radku %d\n",
                     (int)hf7_nblk, (int)HF7_MAXB, (unsigned)c->k6804, c->vres == 1u ? "720p" : c->vres == 0u ? "1080p" : "jine", (int)c->fps, (int)c->n, (int)c->nrec, (int)c->t0, (int)c->t1, (int)hf7_drop);
    hf7_out(n);
    n = snprintf(hf7_l, sizeof(hf7_l), "HF7 SLOT obj %x data %x | w0 %d | 13C %d 144 %d 150 %d 164 %d 178 %x 188 %d pyr0 %x | shoda ROM k1 %d/124 k2 %d/124 | zmen za rezim %d\n",
                 (unsigned)c->sl[0], (unsigned)c->sl[1], (int)c->sl[2], (int)c->sl[3], (int)c->sl[4], (int)c->sl[5], (int)c->sl[6], (unsigned)c->sl[7], (int)c->sl[8], (unsigned)c->pyr0, sk1, sk2, (int)c->nchg);
    hf7_out(n);
    n = snprintf(hf7_l, sizeof(hf7_l), "HF7 SSLT RAM %x | +00 %d +14 %d +1C %d +28 %d +2C %d +3C %d | shoda ROM 720p %d/71 1080p %d/71\n",
                 (unsigned)HF7_SSLT_RAM, (int)c->ss[0], (int)c->ss[1], (int)c->ss[2], (int)c->ss[3], (int)c->ss[4], (int)c->ss[5], s720, s1080);
    hf7_out(n);
    n = snprintf(hf7_l, sizeof(hf7_l), "HF7 STIN 08184 %x 3844C %x 1A00C %x 04A10 %x 11394 %x\n",
                 (unsigned)c->sh[0], (unsigned)c->sh[1], (unsigned)c->sh[2], (unsigned)c->sh[3], (unsigned)c->sh[4]);
    hf7_out(n);
    n = snprintf(hf7_l, sizeof(hf7_l), "HF7 04A08 n %d min %x max %x posl %x | kosu %d (pres limit %d)\n",
                 (int)c->n, (unsigned)c->amin, (unsigned)c->amax, (unsigned)c->alast, (int)c->nbk, (int)c->bov);
    hf7_out(n);
    /* kose vzestupne (insertion sort, <= 24) a souvisle useky (sousedni kose) = buffery */
    for (uint32_t i = 1; i < c->nbk; i++) {
        uint32_t k = c->bk[i], v = c->bn[i]; int j = (int)i - 1;
        while (j >= 0 && c->bk[j] > k) { c->bk[j + 1] = c->bk[j]; c->bn[j + 1] = c->bn[j]; j--; }
        c->bk[j + 1] = k; c->bn[j + 1] = v;
    }
    n = snprintf(hf7_l, sizeof(hf7_l), "HF7 KOSE (adresa 256 kB : vzorku)");
    for (uint32_t i = 0; i < c->nbk && n < (int)sizeof(hf7_l) - 24; i++) n += snprintf(hf7_l + n, sizeof(hf7_l) - n, " %x:%d", (unsigned)(c->bk[i] << 18), (int)c->bn[i]);
    n += snprintf(hf7_l + n, sizeof(hf7_l) - n, "\n");
    hf7_out(n);
    n = snprintf(hf7_l, sizeof(hf7_l), "HF7 USEKY (zacatek : delka kB : vzorku)");
    for (uint32_t i = 0; i < c->nbk && n < (int)sizeof(hf7_l) - 32; ) {
        uint32_t j = i, hits = c->bn[i];
        while (j + 1u < c->nbk && c->bk[j + 1u] == c->bk[j] + 1u) { j++; hits += c->bn[j]; }
        n += snprintf(hf7_l + n, sizeof(hf7_l) - n, " %x:%d:%d", (unsigned)(c->bk[i] << 18), (int)((j - i + 1u) * 256u), (int)hits);
        i = j + 1u;
    }
    n += snprintf(hf7_l + n, sizeof(hf7_l) - n, "\n");
    hf7_out(n);
    if (c->vres == 1u) {   /* predikce SYNTEZA §1 / §5 P0 pro 720p (nativ i presety: slot a SSLT Canon 720p beze zmeny) */
        const int sok = c->sl[2] == 2u && c->sl[4] == 720u && c->sl[6] == 720u && c->sl[8] == 650u;
        const int tok = c->ss[0] == 6u && c->ss[2] == 656u && s720 >= 68;
        n = snprintf(hf7_l, sizeof(hf7_l), "HF7 P0 VERDIKT 720p: slot %s (cekano w0 2, 144 = 164 = 720, 188 650), SSLT %s (cekano +00 6, +1C 656, shoda 720p >= 68/71) | kapacita platna = PC (useky 720p vs 1080p)\n",
                     sok ? "OK" : "LISI", tok ? "OK" : "LISI");
        hf7_out(n);
    }
    memset(c, 0, sizeof(*c));
}
static void hf7_sample(uint32_t now)
{
    hf7_cat_t *c = &hf7_c;
    if (!c->n) { c->k6804 = hf7_k; c->vres = hf7_vr; c->fps = (uint32_t)video_mode_fps; c->t0 = now; c->amin = 0xFFFFFFFFu; }
    c->t1 = now;
    const uint32_t d = hf7_slot();
    uint32_t s[9] = { hf7_rd(HF7_SSD_OBJP), d ? d - 8u : 0u, 0, 0, 0, 0, 0, 0, 0 };
    if (d) { s[2] = hf7_rd(d); s[3] = hf7_rd(d + 0x13Cu); s[4] = hf7_rd(d + 0x144u); s[5] = hf7_rd(d + 0x150u); s[6] = hf7_rd(d + 0x164u);
             s[7] = hf7_rd(d + 0x178u); s[8] = hf7_rd(d + 0x188u); c->pyr0 = hf7_rd(d + 0x40u); }
    if (c->n && memcmp(s, c->sl, sizeof(s))) c->nchg++;
    memcpy(c->sl, s, sizeof(s));
    static const uint16_t so[6] = { 0x00, 0x14, 0x1C, 0x28, 0x2C, 0x3C };
    for (int k = 0; k < 6; k++) c->ss[k] = hf7_rd(HF7_SSLT_RAM + so[k]);
    c->sh[0] = shamem_read(0xC0F08184u); c->sh[1] = shamem_read(0xC0F3844Cu); c->sh[2] = shamem_read(0xC0F1A00Cu);
    c->sh[3] = shamem_read(0xC0F04A10u); c->sh[4] = shamem_read(0xC0F11394u);
    const uint32_t a = *(const volatile uint32_t *)0xC0F04A08u;   /* EDMAC ch 0x0A, MEM primo jako M0 */
    if (a < c->amin) c->amin = a;
    if (a > c->amax) c->amax = a;
    c->alast = a;
    const uint32_t b = (a & 0x0FFFFFFFu) >> 18;   /* kos 256 kB (bez cache bitu 0x40000000) */
    uint32_t i = 0; while (i < c->nbk && c->bk[i] != b) i++;
    if (i < c->nbk) c->bn[i]++;
    else if (c->nbk < HF7_NB) { c->bk[c->nbk] = b; c->bn[c->nbk] = 1u; c->nbk++; }
    else c->bov++;
    c->n++;
}
void hf7_tick(uint32_t now)   /* rl_task 10×/s (po vypinaci se nevola; i tak kontrola) */
{
    if (hf7_off()) return;
    const int lvok = lv && !LV_PAUSED && lv_dispsize == 1 && !gui_menu_shown();
    if (!lvok) { if (hf7_c.n) hf7_close(); hf7_ks = 0; hf7_k = 0xFFFFFFFFu; if (hf7_bl) hf7_flush(now); return; }
    const uint32_t k = shamem_read(0xC0F06804u), vr = (uint32_t)video_mode_resolution;
    if (k != hf7_k || vr != hf7_vr || !hf7_ks) { if (hf7_c.n) hf7_close(); hf7_k = k; hf7_vr = vr; hf7_ks = now | 1u; return; }
    if (now - hf7_ks < 2000u) return;
    if (RECORDING) { if (hf7_c.n) hf7_c.nrec++; return; }
    hf7_sample(now);
    if (hf7_bl && (now - hf7_tfl >= 10000u || hf7_bl > 3 * HF7_BUF / 4)) hf7_flush(now);
}
