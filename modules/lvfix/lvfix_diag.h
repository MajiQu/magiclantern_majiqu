/* lvfix_diag.h — DIAG API lvfix v1 (UK1, 11.11.2026; memory research_2026_11_11_test_do_modulu/SYNTEZA.md §4).
 *
 * User 11.11.: „test a diagnostika do separe modulu, at nespinime kod modulu“ ⇒ produkt (lvfix) meri jen to, co sam potrebuje,
 * a pro kit (lvdbg = slot 0, lvtest = slot 1) vystavi uzke VERZOVANE okno: cteni stavu + odber udalosti z existujicich haku.
 * Diag modul sam nic neinstaluje do HW ani ROM (zadny novy patch slot, zadna nova uloha). Bez kitu jsou vsechny ukazatele 0
 * a lvfix nedela nic navic (v hacich 1 load + skok jen kdyz je tap pripojen).
 *
 * Smer zavislosti: kit -> lvfix (weak lvfix_get_diag), nikdy naopak. Pridavat jen na KONEC struktur (size/ver).
 *
 * Pravidla pro callbacky (volaji se z kontextu lvfix):
 *   tick   — rl_task ~10×/s, i bez LV a mimo 1x3; NIKDY po udalosti vypinace (rl_task od fx_pwr_ev jen spi — pravidla 1 a 4).
 *            Smi kreslit/logovat jako dnes lvfix (zapis jen pres d->fio_ok()), nesmi blokovat dlouho (msleep max par 10 ms).
 *   engio  — hak engio (ARM zapis registru HW) MIMO REC; regs[0] = registr, regs[1] = hodnota. ~tisice volani/s:
 *            jen zapis do RAM klienta, zadne MMIO, zadne cekani (feedback_engio_hak_crop_rec_nic_necist).
 *   edo    — EngDrvOuts MIMO REC: regs[0] = prvni registr, regs[1] = ukazatel na hodnoty (RAM), regs[2] = pocet.
 *   rov    — par-list registru MIMO REC: regs[0] = ukazatel na pary {reg, val}, konec reg = 0xFFFFFFFF.
 *   Haky po vypinaci koncí hned na zacatku (fx_pwr_ev) ⇒ tapy se po vypinaci nevolaji.
 *   init   — (v2) z initu lvfix (cam_dump_init, pred instalaci haku), jen slot 0 (lvdbg, attach v lvdbg_init — init modulu abecedne):
 *            kit si alokuje diag pool (n = d->mem(0, 0); p = malloc(n); d->mem(p, n) == 0 ⇒ prijato). Bez kitu lvfix zadny pool nema.
 * Kazdy tap (engio/edo/rov) smi mit pripojen jen JEDEN slot (attach vrati -2). */
#ifndef LVFIX_DIAG_H
#define LVFIX_DIAG_H

#define LVFIX_DIAG_VER 2   /* v2 (UK8, 11.11.): hooks.init + mem (diag pool jen s kitem) */

enum { LVFIX_DIAG_SLOT_DBG = 0, LVFIX_DIAG_SLOT_TEST = 1, LVFIX_DIAG_NSLOT = 2 };

struct lvfix_diag_hooks {
    void (*tick)(uint32_t now);
    void (*engio)(const uint32_t *regs);
    void (*edo)(const uint32_t *regs);
    void (*rov)(const uint32_t *regs);
    void (*init)(void);                     /* v2 */
};

struct lvfix_cfg_item {             /* volba / paka lvfix pro KONFIG a menu kitu (jen cteni) */
    const char *key;                /* kratke jmeno (= text v KONFIG) */
    const volatile int *v;
    uint8_t persist;                /* 1 = CONFIG (ML/SETTINGS/LVFIX.CFG, uzivatel ji muze mit jinak), 0 = runtime paka */
};

struct lvfix_diag {
    int ver, size;                                                    /* size = sizeof(struct lvfix_diag) lvfix */
    int  (*attach)(int slot, const struct lvfix_diag_hooks *h);       /* 0 OK; -1 spatny slot / lvfix neaktivni; -2 tap obsazen; h = 0 odpojit */
    int  (*fio_ok)(void);                                             /* jedina brana zapisu na kartu (pravidlo 2) */
    const char *build_id;                                             /* LVFIX_BUILD (git describe) */
    const volatile uint32_t *tev; int tev_n;                          /* citace udalosti LT_* (lvfix_api.h) */
    const volatile uint32_t *hk; int hk_n;                            /* pocty volani haku (MOD63) */
    uint32_t (*lv_sec)(uint32_t k, uint32_t *o, int n);               /* sekundovy zaznam LV (jako lvfix_api lv_sec) */
    const struct lvfix_cfg_item *cfg; int cfg_n;                      /* volby a paky (KONFIG generovany z tabulky) */
    uint32_t (*mem)(void *p, uint32_t n);                             /* v2: diag pool — p = 0 ⇒ potrebna velikost; jinak 0 = prijato (kit pamet neuvolni) */
};

const struct lvfix_diag *lvfix_get_diag(int ver);

#endif
