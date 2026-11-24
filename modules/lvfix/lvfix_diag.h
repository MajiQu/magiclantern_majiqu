/* lvfix_diag.h — DIAG API lvfix (v1 UK1 11.11.2026, v2 UK8, v3 FL2 24.11.2026).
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
 *   ev     — (v2) udalosti logu z rl_task / a1 (LVFIX_EV_*; nizsi bajt = druh, LVFIX_EV_F_REC = bezi REC, u O4EV bity 16+ = index).
 *            Kontext rl_task (jako dosud zapis logu v lvfix): smi psat pres d->fio_ok (makra lvfix), po vypinaci se nevola.
 *   stop   — (v2) STOP list (sw_stop_wait, HORKA cesta okna STOP→START): fl/r/w jako LVR „po snimcich“; jen RAM, zadne cekani.
 *   win    — (v2) otevreni okna STOP→START (MOD61); start — (v2) START list (MOD60), t_us = get_us_clock.
 *   Tapy ev/stop/win/start smi mit jen jeden slot (lvdbg).
 *   ev2    — (v3) udalost s argumentem (kod << 16 nese klient; HZ1 kody HZE_* lvfix_api.h) z haku i z uloh lvfix: jen zapis do RAM klienta
 *            (kratke cli/sei), zadne cekani, zadne MMIO; cas si bere klient. Vola se jen s debug kitem (jako driv hz_ev).
 *   log    — (v3) radek logu z produktove funkce: kind + 3 argumenty, text formatuje klient (lvfix nic neformatuje). Kontext volajiciho.
 *   Tapy ev2/log smi mit jen jeden slot.
 * lv_sec   — FX74 / T2 (STABLE test, lvtest): sekundovy zaznam LV z kruhu ht (hm_lv_step v ctl_task 1×/s, 30 s zpet, bezi vzdy — i mimo 1x3).
 *            Vraci pocet zaznamu od zapnuti (ht_n); pro k + 1 < ht_n a ht_n − k <= 30 vyplni o[]: [0] t ms, [1] sw (STOPy senzoru/s),
 *            [2] full (cele snimky FIRE/s; v nativu 0), [3] lcd (vzdy 0), [4] pyramida 0x13 opakovana/s (lag), [5]/[6] 0 (rezerva),
 *            [7] fz (1 zamrzle, 2 pul; jen FIRE), [8] lv | paused<<1 | REC<<2 (bit 3 vzdy 0), [9] C0F06804, [10] 0 (rezerva), [11] 0x14 stoji/s. n <= 12.
 *            Posledni zaznam (ht_n − 1) se prave plni ⇒ cist jen starsi.
 * tel      — (v3) citace lvfix jen pro kit (driv volne exporty lvfix_*; lvdbg je cte pres dst): jen cteni.
 * inject   — (v3) testovaci zasah, jen z hooks.tick (rl_task): LVFIX_INJ_D1 = hlidac nahledu vidi „develop < 1/2 celych“ po ms (max 10 s);
 *            0 = provedeno, -1 = odmitnuto (neznamy druh, hlidac jeste neni naucen, lvfix neaktivni, po vypinaci). Bez kitu se nevola nikdy.
 * Kazdy tap (engio/edo/rov) smi mit pripojen jen JEDEN slot (attach vrati -2). */
#ifndef LVFIX_DIAG_H
#define LVFIX_DIAG_H

#define LVFIX_DIAG_VER 3   /* v2 (UK8, 11.11.): hooks.init/ev/stop/win/start, mem (diag pool jen s kitem), dst (tabulka stavu pro presunutou diagnostiku); v3 (FL2 24.11.): hooks.ev2/log, inject */

enum { LVFIX_DIAG_SLOT_DBG = 0, LVFIX_DIAG_SLOT_TEST = 1, LVFIX_DIAG_NSLOT = 2 };

struct lvfix_diag_hooks {
    void (*tick)(uint32_t now);
    void (*engio)(const uint32_t *regs);
    void (*edo)(const uint32_t *regs);
    void (*rov)(const uint32_t *regs);
    void (*init)(void);                     /* v2 */
    void (*ev)(int ev, uint32_t now);       /* v2 */
    void (*stop)(uint32_t fl, uint32_t r, uint32_t w);   /* v2 */
    void (*win)(void);                      /* v2 */
    void (*start)(uint32_t t_us);           /* v2 */
    void (*ev2)(uint32_t code, uint32_t arg);                          /* v3 */
    void (*log)(int kind, uint32_t a0, uint32_t a1, uint32_t a2);      /* v3: tap s argumenty z produktovych funkci (LVFIX_LOG_*); kontext volajiciho, jen RAM / fio_ok */
};
enum {   /* druhy hooks.log (v3) */
    LVFIX_LOG_TTLM = 1,   /* FX446: a0 0 = pred kompresi (compress_task), 1 = po ni (a1 = konec TTL us, a2 = vysledek komprese) */
    LVFIX_LOG_CZ8,        /* CZ8/CZ9: STOP list x5 (sw_stop_wait, horka cesta) — kit cte ch4 pri STOP a cas STOPu (jen RAM / MMIO EDMAC ch4) */
    LVFIX_LOG_SSD,        /* ssd_hook (init LV): a0 = regs haku — kit jen cte deskriptor SSDEV (HFRR) */
    LVFIX_LOG_OG2,        /* OG2 radky (bity 8..15: 0 STOP a1 = kill, 1 NELZE a1 cpi a2 raw, 2 START NELZE a1 k a2 kod, 3 ON) */
    LVFIX_LOG_KRYT,       /* KRYT2 (bity 8..15: 0 radek epizody a0 = duvod, a1 = cas — formatuje i z ulohy lvplay pri ustupu, 1 zapis z tiku, 2 konfig KR1) */
    LVFIX_LOG_MISC,       /* jednotlive radky (bity 8..15: 0 R1 te2 kopie, 1 LCK1, 2 FX8 EEKO orez, 3 CM53, 4 A1 START NELZE a1 r a2 H); a0 = cas */
    LVFIX_LOG_LVG, LVFIX_LOG_C169, LVFIX_LOG_C169H, LVFIX_LOG_LADOFF, LVFIX_LOG_FX8LAD, LVFIX_LOG_O4L, LVFIX_LOG_A1ALON, LVFIX_LOG_BSREGS, LVFIX_LOG_BSREF,
                          /* D6: radky z produktovych funkci (LVG, C169, C169-H, LAD-OFF, FX8 LAD, O4L, a1 ON, BOOTFIX BE): a0..a2 = argumenty puvodni funkce,
                           * text (const char *) = retezec v .rodata lvfix (plati, dokud je lvfix nacten); u LVG bity 8..15 druhu = zdroj LVG_* */
    LVFIX_LOG_SP,         /* souhrn sezeni prehravace (radky SP do cl->log): bity 8..15 = misto v lvfix (0 NEPROVEDENO a0 = varianta, 1 CRC pri zbrojeni,
                           * 2 NATIV nenabehl, 3 cas konce, 4 snimek verdiktu, 5 radky verdiktu, 6 po reinitu a0 nb a1 b1, 7 2. reinit a0 b2 a1 h, 8 vysledek a0 h,
                           * 9 DC2 a0 krok a1 row0, 10/11 NATIV vstup, 12 NATIV denik, 13 DC2 sezeni, 14 a1 zastaveno a0 t, 15 odpojeno, 16 rezervace, 17 pripojeno a0 g) */
};
enum {   /* udalosti hooks.ev (v2) */
    LVFIX_EV_LVR_START = 1, LVFIX_EV_LVR_RUN, LVFIX_EV_LVR_RECEND, LVFIX_EV_LVR_END, LVFIX_EV_LVR_WRITE,   /* REC log LVR (rl_task, automat rl_state v lvfix) */
    LVFIX_EV_R0LOG, LVFIX_EV_R0MENU, LVFIX_EV_A1STOP, LVFIX_EV_O4LOG, LVFIX_EV_O4EV,                    /* R0 souhrn klipu 1x1, R0A, FX170, FX188, FX190 */
    LVFIX_EV_BOOTEND = 0x20,   /* C3: konec uvodu — BOOTFIX CL6 / KIB / KONFIG / BE (bs_end) */
    LVFIX_EV_OSD, LVFIX_EV_CON, LVFIX_EV_PLY, LVFIX_EV_E2DUMP, LVFIX_EV_E7V, LVFIX_EV_E2W, LVFIX_EV_DG1,   /* On-screen stats, CON1, PLAY1, E2/PLAY7 dumpy, DG1 */
    LVFIX_EV_HDLOG, LVFIX_EV_P25, LVFIX_EV_C13X, LVFIX_EV_TSR, LVFIX_EV_GD1, LVFIX_EV_KIBOV,             /* CL3/FX40, P25, 13X, TS1, GD1, KIB FC0/HG1/KEY1 */
    LVFIX_EV_M0,                                                                                       /* M0 zaznamnik rezimu (m0_tick) */
    LVFIX_EV_DGSNAP,                                                                                   /* RC70 (FX701): snimek ch6/develop v dg_hook (uloha RscMgr — kit jen cte) */
    LVFIX_EV_ZB,                                                                                       /* ZB2: faze zoom bounce (bity 16–19 faze 0–3, 20–23 zdroj LVG_* / ZB_SRC_CR); uloha volajiciho bounce (rl_task / lvplay / shoot_task) — kit jen cte RAM, nepise */
    LVFIX_EV_X5SESS, LVFIX_EV_F10, LVFIX_EV_APO, LVFIX_EV_HEAPW, LVFIX_EV_HM, LVFIX_EV_LVG2,               /* FL1 D3: FX168, FX171, APO2, PL37 haldy, CL2 HANG/HM2, LVG2 (ctl_task) */
    LVFIX_EV_X5D, LVFIX_EV_X5R, LVFIX_EV_CZ0, LVFIX_EV_OG0, LVFIX_EV_CZ5,                                 /* FL1 D3: recon m0_tick X5T16 osa, X5T2b, CZ0, OG0, CZ5 */
    LVFIX_EV_RLS,                                                                                      /* FL1 D3: konec kazdeho tiku rl_task (F_REC = bezi REC) — automat rl_state REC logu LVR v kitu */
    LVFIX_EV_X0, LVFIX_EV_OB, LVFIX_EV_FX297, LVFIX_EV_ZB1,                                            /* FL1 D7: recon X0 (UHD/4K/3K), FX302 R4 OB, FX297 E2, ZB1 (m0_tick / a1_ticks) */
    LVFIX_EV_HP1, LVFIX_EV_HD1,                                                                        /* FL1 D7: ho1_tick — radek HP1, recon HDMI1/HDMI2 */
    LVFIX_EV_X5H, LVFIX_EV_X5HZ,                                                                       /* FL1 D7: radky X5H / X5HZ + vypis X5HC (x5h_tick), vysledek Z-testu (x5z_ztest) */
    LVFIX_EV_AB1,                                                                                      /* FL3: AB1 recon pomaleho sezeni (rl_task, za lvg_tick) */
    LVFIX_EV_HF2,                                                                                      /* FL3: HF2 kruh obdelniku cropmarks (ho1_tick, po skryti cropmarks) */
    LVFIX_EV_F_REC = 0x100,
};
enum { LVFIX_INJ_D1 = 1 };   /* druhy inject (v3) */
struct lvfix_tel {                          /* v3: citace lvfix pro lvtest (rozmery: lvfix_api.h / komentare u definic v lvfix.c) */
    const volatile uint32_t *rrs;           /* RRS_N: epizoda zamku po REC (RR1) */
    const volatile uint32_t *hz;            /* HZ_N: sonda HZ1 */
    const volatile uint32_t *k4, *k4h;      /* 12, 4: strazce ch4 (K4) */
    const volatile uint32_t *k4r;           /* 16: K4R */
    const volatile uint32_t *e40;           /* 20: citace klipu E40 */
    const volatile uint32_t *hs_blk;        /* 1: pulka spouste spolknuta v overlayi (RC5) */
    int  (*hflat_sub)(void);                /* PVS2: pocet nahrazeni H tabulky (Flat) */
};
struct lvfix_dst;   /* lvfix_dst.h (generovano) */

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
    uint32_t (*lv_sec)(uint32_t k, uint32_t *o, int n);               /* sekundovy zaznam LV pro T2 (popis nize; od FL2 jen zde, ne v lvfix_api) */
    const struct lvfix_cfg_item *cfg; int cfg_n;                      /* volby a paky (KONFIG generovany z tabulky) */
    uint32_t (*mem)(void *p, uint32_t n);                             /* v2: diag pool — p = 0 ⇒ potrebna velikost; jinak 0 = prijato (kit pamet neuvolni) */
    const struct lvfix_dst *dst; uint32_t dst_hash; int dst_n;        /* v2: tabulka stavu (jen cteni) pro diagnostiku presunutou do kitu; hash = tyz zdroj */
    int  (*inject)(int kind, uint32_t ms);                            /* v3: testovaci zasah (LVFIX_INJ_*), jen z hooks.tick */
    const struct lvfix_tel *tel;                                      /* v3: citace jen pro kit (driv exporty) */
};

const struct lvfix_diag *lvfix_get_diag(int ver);

#endif
