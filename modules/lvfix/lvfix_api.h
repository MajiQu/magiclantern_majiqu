/* lvfix_api.h — ROZHRANI lvfix (LV pipeline 1x3 FIRE + HW cesta prehravani) pro modul lvplay (prehravac MLV).
 * 05.10. krok 1 rozdeleni na moduly ([[project-rozdeleni-na-moduly-2026-10-05]]).
 *
 * Smer zavislosti: lvplay -> lvfix, nikdy naopak. lvfix exportuje JEDINY symbol lvfix_get_api(); lvplay ho ma jako weak
 * (bez lvfix = 0 ⇒ prehravac se nespusti, ML nic nerozbije). Zpetna volani (tick z rl_task, uvolneni GUI, log sezeni)
 * lvplay registruje pres set_client(). Vsechny moduly ML se linkuji v jednom stavu TCC (src/module.c) ⇒ jine symboly
 * nez lvfix_get_api nesmi byt v obou modulech globalni.
 *
 * Co je kde:
 *   lvfix  — HW cesta (zdroj z pameti ⇒ Shrek IN-A ⇒ SSLT ⇒ develop ⇒ LCD, hooky engio/STOP listu/zpravy developu),
 *            geometrie HW cesty podle rezimu (pad IN-A, radku RD, uceni sad pyramidy v nativu), HW dekoder LJ92,
 *            nouzovy uklid, stav FIRE.
 *   lvplay — MLV soubory (seznam, index, cteni CF/SD), planovani dekodu, galerie, OSD, klavesy, menu, prepinani rezimu. */
#ifndef LVFIX_API_H
#define LVFIX_API_H

#define LVFIX_API_VER 8   /* PLAY1 (FX271): + x5_geo/x5_attach/x5_poll (prehravac 1x1 v a1); DC2: + hw_rd; MD2: + fire_mode; FX11: + client shutdown; FX35: + client power (hacek vypinace vlastni lvfix); FX67: + dec_diag; FX74 (T2 STABLE test): + lv_sec */

/* T2v16 (25.10., user: „at se na stable muzeme stoprocentne spolehnout a ty z neho mas jasna data“): citace udalosti pro lvtest —
 * globalni pole lvfix_tev[LT_N] (jako mlvl_tc v mlv_lite, lvtest ho cte weak symbolem), kumulativne od zapnuti. lvfix jen pricita na mistech,
 * kde udalost uz zapisuje do BOOTFIX (pasivni, chovani beze zmeny); lvtest bere rozdil za krok / klip. */
enum { LT_LAD = 0,   /* FX8 LAD: ch5 v 1x3 stoji 2 s (po reaplikaci patche) ⇒ lv_bounce s patchem */
       LT_LAD_OK,    /* … vyreseno (FX8_OK2_MS po bounce bez noveho zaseku) */
       LT_LAD_POJ,   /* … stara pojistka (patch pryc ⇒ „mixer“) */
       LT_OFF,       /* LAD-OFF: ch5 v nativu po vypnuti patche stoji ⇒ lv_bounce_x(1) */
       LT_OFF_OK,    /* … ch5 po bounce bezi */
       LT_OFF_BAD,   /* … stoji dal / bez vysledku / bounce neproveden */
       LT_CLIP11,    /* klipu 1x1 (R0) ukonceno */
       LT_PART,      /* neuplnych snimku v zaznamu 1x1 (= ruzove): ES2 abort ch4 pri STOP (16:9 Full, FX326) / jinak radku pri STOP < vyska − 2 */
       LT_PSKIP,     /* nahled za REC vynechal snimek (R5: bez a1, RD vynechan TTL / buffer) — informace */
       LT_NOPRV,     /* klipu 1x1 bez nahledu za REC (cerna BMP / 2K 1:1) */
       LT_LVG,       /* LVG1: reinit LV proveden arbitrem lvg_bounce (vsechny zdroje: uvodni obrazovka, po REC/startu LV, LAD, LAD-OFF, hlidac, prehravac, testy) */
       LT_LVG_OK,    /* … kontrola 3 s po reinitu: FIRE zdravy (fire_healthy) */
       LT_LVG_DENY,  /* … reinit odlozen / odmitnut rozpoctem LVG (jiny zdroj < 5 s, strop za minutu) — 1× za epizodu zdroje */
       LT_LVG_DET,   /* … hlidac (wd_step) zjistil poruchu ustaleneho 1x3 (incident; i v Log-only) */
       LT_LVG_GIVEUP,/* … hlidac: strop reinitu na LV sezeni ⇒ dal nic */
       LT_N };       /* nove polozky jen PRED LT_N (lvtest cte prefix) */
/* HZ1 (12.11.2026, FX609): LOG-ONLY sonda zamrzleho LCD po prepnuti Half→Half (FX550 / FX608 [M] 2/52; memory research_2026_11_12_half_zamrz).
 * lvfix jen pricita do lvfix_hz[HZ_N] (kumulativne od zapnuti, jen s debug kitem; UK17: paka hz_on pryc), lvtest cte weak symbolem a loguje rozdily za okno LV
 * + udalosti z kruhu. Zadne MMIO, zadne cekani; v hacich jen inkrement / zapis do RAM. */
enum { HZ_AW = 0,        /* [0..16]  MEMNAVI AllocateWrite po sel 0..0x10 (sel > 0x10 ⇒ 0x10) */
       HZ_GR = 17,       /* [17..33] MEMNAVI GetRead po sel 0..0x10 (sel 0xD = vrmProcessJob, LCD) */
       HZ_BLK5 = 34,     /* FX175 cerny start: presmerovani GetRead sel 0xD pri radku EEKO LCD (5,0) */
       HZ_BLK1,          /* … pri jinem radku EEKO (LCD jeste neni x5) — kandidat K1 */
       HZ_FILL_US,       /* trvani posledni vyplne A1T_BLK (us) */
       HZ_EVN,           /* pocet udalosti (posledni = (EVN − 1) % HZ_EVK) */
       /* EVF1 (FX611): K4 — preskakuje evfReadOutDone FF16C240 prideleni sad 7–0xB, 0xF, 0x10? Vzorky rl_task 10×/s, jen cteni RAM ctx (jako AB1b): */
       HZ_K1F,           /* … vzorku s popcount(ctx+0x2C) >= 28 (preskok skoro v kazdem z 32 snimku) */
       HZ_K1P,           /* … vzorku s popcount 2..27 (castecne) */
       HZ_K1N,           /* … platnych vzorku (ctx nalezen, prave 1 registrace VD CBR FF16AB00) */
       HZ_K1C,           /* … vzorku s ctx+0x3C != 0 (priznak HeadError/DeadLine jeste nevyhodnocen; 0 pri plnem preskoku ⇒ vetev r7&1) */
       HZ_K1X,           /* … vzorku bez ctx (0 nebo vic registraci) */
       HZ_K1L,           /* posledni vzorek (ne rozdil): popcount | +3C << 8 | +38 << 9 | min(+0x30, 15) << 12 */
       /* EVF2 (FX612): zamrz = start Evf uvizne ve „3rd Frame“ (ctx+0x30 == 2 [M FX611 3/3 vs 4 ve 197/197]) — evfVdInterrupt FF16BE38 ceka na r8 =
        * LvGraphicController (GC = MEM(0x263A4)) +0x28 | +0x38; +0x38 nastavi DisplayForPanel/LineCompleteCBR (FF17F488 / F4E0) az +0x34 == 3 a jen pri +0x2C == 0;
        * restart Evf (FF17FDA4) nuluje +0x34/+0x38/+0x60/+0x64/+0x24 a da +0x2C = 1 [K ROM]. Jen cteni RAM, vzorek rl_task 10×/s: */
       HZ_K2S = 44,      /* [44..48] vzorku se stavem ctx+0x30 = 0, 1, 2, 3, >= 4 */
       HZ_K2G = 49,      /* [49..72] posledni vzorek (ne rozdil): GC ukazatel (0 = neplatny podpis), GC+0x24,28,2C,30,34,38,3C,40,44,48,4C,50,54,5C,60,64,
                          * MEM(0x25F20),24,28,2C (LastRamClear adr 1/2, HDMI, +0x10), ctx+0x34,+0x48,+0x4C */
       /* AEWB1 (FX617, memory research_2026_11_13_x5_start_readoutdone/SYNTEZA.md §3): podpis zamrzu = vetev BadFrame FF16C25C v evfReadOutDone (ExactData+8 != 0 ⇒ bez
        * AllocateWrite sad 7–0xB, 0xF, 0x10, historie +0x2C beze zmeny) a EvfSetJobParam bez zadani zobrazeni; priznak pise AeWbController. Jen cteni RAM, 10×/s.
        * A = MEM(0x24354) objekt AEWB, D = MEM(A+0x14) DSTOCK, C = MEM(A+0x10) AeWbController, CC = MEM(A+0x24) ColorController: */
       HZ_K3 = 73,       /* [73..100] posledni vzorek: 0 platnost (bit 0 A, 1 D magic, 2 C magic, 3 CC magic), 1 ExactData+8 (BadFrame), 2 stav automatu Evf, 3 ctx+0x40,
                          * 4 stav automatu AEWB, 5 D+0x80 (bity BadFrameStatus), 6 D+0x84, 7 A+0x50, 8 CC+0x10, 9 CC+0x14, 10 CC+0x28, 11 CC+0x78:7A, 12 CC+0xA4:A6,
                          * 13 D+0xB4:B6, 14 C+0xA4, 15 C+0xA0, 16 C+0x70, 17 C+0x80, 18 MEM(0x292CC), 19 MEM(0x2D2E0), 20 MEM(0x318FC) | 31900 << 8 | 2934C << 16,
                          * 21 MEM(0x25EF4) citac VD; kumulativne: 22 vzorku s BadFrame, 23 vzorku platnych, 24 vzorku se stavem AEWB != 4, 25 vzorku s D+0x80 != 0,
                          * 26 zmen C+0x70, 27 nejdelsi souvisla rada vzorku s BadFrame */
       /* CCQ1b (FX620, memory research_2026_11_14_cc_pricina/SYNTEZA.md §5.2): proc ColorController nedostane odpoved — stav ColorCalc, rozpracovany dotaz, lvface
        * (FaceYuv). Jen cteni RAM, 10×/s. CC = MEM(A+0x24), PS = MEM(C+0x10) PsCalc, CCALC = MEM(0x29350) stavovy objekt ColorCalc, FS = 0x25F94 (MEM(FS) stavovy objekt
        * lvface, +0xC priznak lvfaceImageCompleteCBR, +0x18 citac lvfaceCompleteFace od startu lvface), LVF = MEM(0x240F4) objekt lvface (+0x2C buffer FaceYuv, +0x10 tabulka
        * W / H, +0x5AC VD posledni zadosti), RD = MEM(0x25EC0+0x10) (FF169F60). Znacky 0x0BADFACE na buf[0] a buf + W·H·3/2 − 4 pise lvfaceRequestImage FF16E444 a
        * FF16F37C zada OBE prepsane [K vlastni disasm 14.11.]; pole CC / PS / CCALC jsou [K agent] — plati jen s bitem magic: */
       HZ_K4 = 101,      /* [101..148] posledni vzorek: 0 platnost (1 CC magic, 2 PS magic, 4 LVF magic, 8 CCALC magic, 0x10 lvface objekt magic, 0x20 FACE MMIO precten (FX621), 0x40 znacky
                          * vyhodnoceny), 1 stav ColorCalc, 2 CC+0x1C, 3 CC+0xBC0, 4 CC+0xBC4, 5 CC+0xB74, 6 CC+0x18, 7 CC+0x20, 8 CC+0x24, 9 PS+0x25C, 10 PS+0x260,
                          * 11 stav lvface, 12 FS+0xC, 13 FS+0x18, 14 LVF+0x56C, 15 LVF+0x5AC, 16 buffer FaceYuv, 17 W << 16 | H pro znacky, 18 znacky (bit 0 zacatek
                          * neprepsan, bit 1 konec neprepsan), 19 MEM(0x263DC+0x24), 20 MEM(0x26408+0x24), 21 C0F11410 (vystup FACE), 22 C0F04610 (kanal FACE),
                          * 23 LVF+0x570 (FaceNum), 24 vzorku x5 s FACE = nativ 428×286 (kumulativne), 25 vzorku x5 s ctenim FACE (kumulativne); kumulativne: 26 hran CC+0x14 0→1, 27 cas posledni (ms),
                          * 28 hran 1→0, 29 cas posledni, 30..36 vzorku se stavem lvface 0..6+, 37 zmen stavu lvface, 38 prirustku FS+0x18 (dokoncene detekce),
                          * 39 vzorku se znackou na zacatku, 40 na konci, 41 vzorku s vyhodnocenymi znackami; snimek pri hrane lv_dispsize → 5: 42 stav ColorCalc,
                          * 43 CC+0x14 | CC+0x1C << 8 | stav lvface << 16, 44 pole 38, 45 cas (ms); pri hrane → 1: 46 pole 38, 47 stav ColorCalc | CC+0x14 << 8 | CC+0x1C << 16 */
       HZ_EV = 149,      /* kruh HZ_EVK udalosti po 2 slovech: t (ms od zapnuti), (kod << 16) | arg */
       HZ_N = 149 + 2 * 64 };
#define HZ_K4N 48
#define HZ_K2GN 24
#define HZ_K3N 28
#define HZ_EVK 64        /* CCQ1b: 64 (+ hrany CC+0x14) | PACE1: 16 → 24; EVF1: 24 → 32 (+ hrany plneho preskoku); AEWB1: 48 (+ hrany stavu AEWB a BadFrame) */
enum { HZE_DS = 1,       /* hrana lv_dispsize (arg = nova hodnota; vzorek rl_task 10×/s) */
       HZE_LV,           /* hrana „LV bezi“ = lv && !LV_PAUSED (arg 0/1; vzorek rl_task) */
       HZE_KILL,         /* a1 ukonceno KILL (arg = a1a_why) */
       HZE_FILL0,        /* zacatek vyplne A1T_BLK (arg = lv_dispsize) */
       HZE_FILL1,        /* konec vyplne (arg = trvani ms) */
       HZE_SSLT,         /* x5_sslt: deskriptor S x5 (arg = x5_act() != 0) */
       HZE_SSD,          /* x5_ssd_hook (arg = crop_preset_index) */
       HZE_BLK1,         /* 1. presmerovani cerneho pri radku EEKO != (5,0) od posledniho (5,0) (arg = r0 << 8 | r1) */
       HZE_BZ5,          /* 9..13 rezervovano (PACE1 bounce crop_rec, odstraneno UK15 — kody udalosti beze zmeny kvuli parserum logu) */
       HZE_BZ5D,         /* … init x5 dokoncen (SSLT x5 + SSD) + 2 VD (arg = cekano ms, | 0x8000 = strop) */
       HZE_BZ1,          /* … set_zoom(1) vratil (arg = ACK) */
       HZE_BZ1D,         /* … LCD radek EEKO x1 + 2 VD (arg = ms, | 0x8000 = strop) */
       HZE_BZL,          /* … set_lv_zoom(5) vratil (arg = lv_dispsize) */
       HZE_K1,           /* EVF1: hrana plneho preskoku (popcount >= 28 zacal / skoncil; arg = jako HZ_K1L) */
       HZE_S30,          /* EVF2: hrana stavu startu Evf ctx+0x30 (arg = stary << 4 | novy; vzorek 10×/s — kratke stavy nevidi) */
       HZE_AST,          /* AEWB1: hrana stavu automatu AEWB (arg = stary << 4 | novy) */
       HZE_BF,           /* AEWB1: hrana BadFrame ExactData+8 (arg = novy << 8 | D+0x80 & 0xFF) */
       HZE_C14 };        /* CCQ1b: hrana CC+0x14 (dotaz ColorCalc venku; arg = novy << 8 | (CC+0x1C != 0) << 4 | stav ColorCalc) */

enum { LVM_NONE = 0, LVM_13 = 1, LVM_NAT = 2, LVM_X5 = 3 };   /* rezim LV = typ klipu; PLAY1: LVM_X5 = 1x1 v x5 (a1/O4 nahled Full) */
#define LVFIX_R6804_13  0x0962011Bu                /* 1x3 5.7K 2.46 (crop_rec); FIRE rezimy obecne = api fire_mode() */
#define LVFIX_R6804_NAT 0x0528011Bu                /* nativ 1080p (crop OFF) */

/* slot zdroje HW cesty: RAW 14 bit, rozteč D_PITCH, D_ROWS + 64 radku; 1x3 obraz od radku 61, x pr_xoff */
#define D_PITCH 3640u
#define D_ROWS  2342u

/* Stav sezeni prehravace — vlastni lvfix (cte ho v hookach a rl_task), pise hlavne lvplay. */
struct lvfix_play_state {
    volatile int on;          /* sezeni bezi (od startu ulohy prehravace do konce) */
    volatile int quit;        /* ukoncit sezeni */
    volatile int shut;        /* vypinani fotaku za prehravani ⇒ zadny uklid LV/FIO/GUI */
    volatile int gui_grab;    /* prehravac drzi GUI rezim 86 (kolecka jako klavesy, Canon fb vypnut) */
    volatile int ui_lock;     /* obrazovka „Loading“ prehravace ⇒ klavesy patri prehravaci */
    volatile uint32_t show;       /* zdroj displeje = posledni hotovy dekod (nekesovana adresa slotu); 0 = nic */
    volatile uint32_t show_last;  /* posledni pouzity zdroj (e2_hook) */
    volatile uint32_t show_new;   /* pocet zmen zdroje (= novych snimku na displeji) */
    volatile uint32_t shown_n;    /* pocet snimku HW cesty se zdrojem */
};

/* Zpetna volani z lvfix do prehravace (registruje lvplay pri initu). */
struct lvfix_client {
    void (*tick)(uint32_t now);        /* rl_task lvfix, 10×/s */
    void (*release)(void);             /* konec proudu, pred reinitem LV: vratit GUI rezim */
    char *log; int log_cap; int *log_len;   /* souhrn sezeni: logy HW cesty (SP v lvfix) jdou sem, kdyz sezeni bezi */
    void (*log_flush)(void);           /* zapsat souhrn na kartu */
    void (*shutdown)(void);            /* FX11 (#13): ukonceni prehravace pri vypnuti — vola deinit lvfix (jako PS2/STABLE_7) */
    void (*power)(int ev);             /* FX35: GUI udalost vypinace (95/91/89) za ziveho LV — hacek vlastni lvfix, prehravac jen zastavi proud */
};

struct lvfix_api {
    int ver;
    struct lvfix_play_state *ps;
    void (*set_client)(const struct lvfix_client *c);

    /* stav FIRE / LV */
    int  (*fire_on)(void);             /* lvfix aktivni (1x3 cil, prepinac ON, po odkladu) */
    int  (*fire_cfg)(void);            /* prepinac „1x3 LV fix“ v menu */
    int  (*tgt13)(void);               /* crop_rec cili na 1x3 (bezi nebo je vybrane) */
    int  (*armed)(void);               /* FIRE sada nabita */
    int  (*healthy)(void);             /* FIRE zdravy (kriterium obnovy po REC / startu LV) */
    int  (*hivt_ready)(void);
    void (*fire_stats)(uint32_t *full, uint32_t *rows, uint32_t *armed);
    int  (*fb_bounce)(void);           /* Canon fb docasne vypnut kvuli reinitu LV */
    int  (*lv_bounce)(void);           /* reinit LV (zoom tam a zpet) */
    void (*bars_burst)(uint32_t now);  /* hned mazat pruhy 16:9 */
    int  (*fio_ok)(void);              /* CL2 pojistka: smi se ted zapisovat na kartu (ne za REC / 6 s po klavese zaznamu) */

    /* HW cesta prehravani */
    void (*hw_mode)(int kind);         /* LVM_13 / LVM_NAT: geometrie HW cesty sezeni (mimo sezeni LVM_13) */
    int  (*nat_enter)(char *msg, int n);   /* nativ: stin IN-A + uceni sad pyramidy; 0 = nejde (duvod v msg) */
    uint32_t (*nat_H)(void);           /* nativ: vyska IN-A (po nat_enter) */
    void (*nat_report)(void);          /* nativ: denik sad pyramidy do logu sezeni */
    void (*session)(int on);           /* zacatek / konec sezeni (smerovani logu, stav HW cesty) */
    int  (*stream_begin)(const char *name, uint32_t frames);   /* zbrojeni HW cesty se zdrojem ps->show; 0 = LV neni pripraveno */
    int  (*stream_poll)(uint32_t now); /* volat ~po 20 ms; 1 = proud skoncil (quit / vypinani / timeout) */
    void (*stream_end)(void);          /* verdikt do logu, release klienta, reinit LV */
    void (*hw_status)(uint32_t *arm, uint32_t *state, uint32_t *left, uint32_t *bounce_req);
    void (*hw_finish_soon)(void);      /* dobehnout jen posledni snimek (smerovani se vrati Canonu) */
    void (*hw_emergency)(void);        /* nouzovy uklid z ulohy */
    void (*hw_fast_stop)(void);        /* okamzite vratit smerovani (GUI udalost vypinace, bez cekani/FIO) */
    int  (*lv_check)(void);            /* LV zdrave (fps developu, obraz bezi) */
    int  (*lv_reinit)(void);           /* reinit LV, az bude LV pripraveno */

    /* HW dekoder LJ92 (Canon lossless) */
    int  (*dec_live)(uint8_t *src_unc, uint32_t sz, uint8_t *dst_unc, uint32_t W, uint32_t H, uint32_t pitch, uint32_t *tus);   /* v zivem LV, 1 = OK */
    int  (*dec_paused)(uint8_t *src_unc, uint32_t sz, uint8_t *dst_unc, uint32_t W, uint32_t H, uint32_t *tus, uint32_t *mask);  /* za pauzy LV (kalibrace), 0 = OK */

    /* DC2: svisla decimace cteni RD 0x2A (jen nativni geometrie): kazdy step-ty radek, start = ps->show + row0 radku (row0 muze byt < 0);
     * step 1 = vypnuto. Pouziti: 1x3 klip (2340 r.) v nativu 1080p ⇒ step 3 = 780 r. ctvercovych px. Cteni mimo RAM ⇒ snimek bez decimace. */
    void (*hw_rd)(uint32_t step, int32_t row0);

    /* MD2: zivy C0F06804 patri rezimu s opravou nahledu FIRE (radek tabulky lvfix_mode.h) — misto porovnani natvrdo */
    int  (*fire_mode)(uint32_t r6804);

    /* FX67: diagnostika posledniho dekodu (dec_live / dec_paused): o[0] cil (dst_unc), [1] WR kanal, [2] ukazatel WR pred START,
     * [3] ukazatel WR po dokonceni, [4] stav WR po, [5] ukazatel RD po, [6] stav RD po, [7] maska chyb, [8] pokusu TryLock, [9] cas TryLock us. n <= 10. */
    void (*dec_diag)(uint32_t *o, int n);

    /* FX74 / T2 (STABLE test, lvtest): sekundovy zaznam LV z kruhu ht (hm_lv_step v rl_task 1×/s, 30 s zpet, bezi vzdy — i mimo 1x3).
     * Vraci pocet zaznamu od zapnuti (ht_n); pro k + 1 < ht_n a ht_n − k <= 30 vyplni o[]: [0] t ms, [1] sw (STOPy senzoru/s),
     * [2] full (cele snimky FIRE/s; v nativu 0), [3] lcd (vzdy 0; mereni LCD odstraneno UK4), [4] pyramida 0x13 opakovana/s (lag = opakovane snimky),
     * [5]/[6] 0 (HeadError/DeadLine — mereni FX65 odstraneno UK4, rezerva), [7] fz (1 zamrzle, 2 pul; jen FIRE — otisk develop bufferu FIRE), [8] lv | paused<<1 | REC<<2 (bit 3 vzdy 0), [9] C0F06804, [10] epizod zviseni SSLT
     * (FX44, kumulativne), [11] 0x14 stoji/s. n <= 12. Posledni zaznam (ht_n − 1) se prave plni ⇒ cist jen starsi. */
    uint32_t (*lv_sec)(uint32_t k, uint32_t *o, int n);

    /* PLAY1 (FX271): prehravac 1x1 klipu v BEZICIM 1x1 nahledu Full (automat a1 lvfix, sada O4/K5/2K). Zdroj RD a1 = ps->show misto ziveho RAW;
     * slot = replika RAW bufferu (rozteč o[0], obraz klipu na cropPos), ps->show = adresa „radku 0“ RAW (o[3] radku nad nim cte RD taky).
     * x5_geo: sada a1 (1643, 1639, 1803 …), 0 = a1 nebezi / paka vypnuta; o[0] rozteč B, [1] vyska RAW, [2] sirka RAW px, [3] radku nad radkem 0, [4] radku od radku 0 dolu. n <= 5.
     * x5_attach(2): rezervace na start sezeni (a1 se kvuli ps->on nezastavi), 1: zdroj a1 = ps->show (jen kdyz a1 bezi), 0 = zpet zivy RAW + konec rezervace, −1 = odpojit + zastavit a1 a pockat (pred Pause/Resume LV; z ulohy).
     * x5_poll: 1 = konec (quit / vypinani / a1 nebezi 4 s). */
    uint32_t (*x5_geo)(uint32_t *o, int n);
    int  (*x5_attach)(int on);
    int  (*x5_poll)(uint32_t now);
};

/* RR1 (11.11.2026, FX591 — memory research_2026_11_11_rec_ready): ZAMEK REC PO KLIPU = predikat REC_READY (lvfix rr_why / rr_busy). Stav posledni
 * epizody (konec klipu → uvolneni) JEN PRO CTENI: globalni pole lvfix_rrs[RRS_N] (vzor lvfix_tev; lvtest ho cte weak symbolem). Casy = get_ms_clock() | 1
 * (0 = jeste ne). Cleny se zaznamenavaji az po STOPPED klipu (u ne-RAW klipu hned); mimo 1x3 je FIRE hotovo = STOPPED. Nove polozky jen PRED RRS_N. */
enum { RRS_EP = 0,   /* poradi epizody (konec REC) od zapnuti */
       RRS_T0,       /* konec REC (RECORDING 1 → 0 = rr_recend) */
       RRS_RAW,      /* klip byl RAW (mlv_lite PREPARING od minuleho konce REC) */
       RRS_STOP,     /* mlv_lite cbr STOPPED (flush, SD zapisovac, free_buffers, bity, Resume LV, RAW_IDLE) */
       RRS_MEM,      /* pamet mlv_lite po REC zpet (realokace ShootTask dobehla) */
       RRS_LV,       /* LV bezi, ne pauza, ne lv_bounce */
       RRS_FFAST,    /* FIRE prokazane zdravy snimky epochy (12 plnych v rade, >= 20 sn/s) */
       RRS_PR0,      /* PL68 obnova FIRE skoncila (pr_state 0) */
       RRS_REL,      /* zamek uvolnen */
       RRS_WHY,      /* posledni nenulova maska RRW_* pred uvolnenim */
       RRS_END,      /* 1 REC_READY, 2 uvolneno bez REC_READY (strop), 3 novy REC driv nez uvolneni (Movie Restart) */
       RRS_MST,      /* mlvl_rec_state() pri uvolneni (0xFFFFFFFF = mlv_lite bez exportu) */
       RRS_KT0,      /* KRYT2 epizoda REC (Saving clip): zacatek krytu */
       RRS_KMS,      /* … delka krytu ms (0 = kryt nebezel / jeste bezi) */
       RRS_KZIV,     /* … LV_SLOZENO (zive) ms od zacatku krytu, 0 = nedosazeno */
       RRS_KTOK,     /* … vlastnik hotov (= zamek uvolnen) ms od zacatku krytu */
       RRS_KEND,     /* … konec krytu: znak 'L' LV_SLOZENO, 'C' strop, 'R' REC, 'M' menu, 'U' ustup, 'V' vystup */
       RRS_KKEYS,    /* … klaves spolknuto za krytu (KL1) */
       RRS_NCAP,     /* kumulativne od zapnuti: uvolneni stropem */
       RRS_NEAT,     /* kumulativne: klaves REC / LV spolknutych zamkem MIMO kryt (lvfix_keypress) */
       RRS_N };
enum { RRW_MLV = 2, RRW_MEM = 4, RRW_LV = 8, RRW_FIRE = 16 };   /* duvody, proc REC_READY neplati (RRS_WHY); bit 1 = byvala podlaha (FX591 rezim 1), volny */

/* ZB2 / ZB3 (24.11.2026, memory research_2026_11_24_x5_hybrid/NAVRH_SONDA_OPRAVA.md): zoom bounce x1 → x5 → x1. Globalni pole lvfix_zb[ZB_N]
 * (vzor lvfix_rrs; lvdbg sonda ZB2 a lvtest ZBS ho ctou weak symbolem), kumulativne od zapnuti, jen RAM. Nove polozky jen PRED ZB_N. */
enum { ZB_N0 = 0,    /* lvg_bounce dokonceno (pocet) */
       ZB_A5,        /* posledni lvg_bounce: ack x5 (1 = ack, 0 = timeout 1000 ms) */
       ZB_M5,        /* … doba waitu x5 (ms) */
       ZB_A1,        /* … ack x1 */
       ZB_M1,        /* … doba waitu x1 (ms) */
       ZB_TO,        /* lvg_bounce: timeoutu waitu celkem */
       ZB_SRC,       /* posledni lvg_bounce: zdroj (LVG_* lvfix; ZB_SRC_CR = crop_rec jen ve fazich sondy) */
       ZB_WHY,       /* … duvod (argument lvg_bounce; ZBS: 0x5A0000 | blok << 8 | i) */
       ZB_GSEEN,     /* brana ZB3 (lvfix_zb_wait_x1): volani (lvfix i crop_rec) */
       ZB_GSUB,      /* … pouzita (paka 1, adresy sedi, LV, ne PropMgr / GuiMainTask) */
       ZB_GOK,       /* … predikat P_x1 splnen */
       ZB_GTO,       /* … strop (x1 presto = dnesni chovani) */
       ZB_GAB,       /* … preruseno / nepouzito (vypinac, SHUT_REQ, konec LV, REC, uloha) */
       ZB_GADR,      /* … samokontrola adres nesedi ⇒ pevnych 100 ms */
       ZB_GW,        /* posledni volani brany: cekano ms (0 = nepouzita) */
       ZB_GR,        /* … vysledek ZBG_* */
       ZB_GMAX,      /* … nejdelsi cekani ms */
       ZB_ADR,       /* posledni samokontrola (lvfix_zb.h zb_adr): maska nesedicich polozek, 0 = OK */
       ZB_SSEEN,     /* paka lvg_stress: bounce TEST posouzeno se zapnutou pakou */
       ZB_SSUB,      /* … strop LVG_MAX_MIN / 60 s zrusen (bounce by jinak byl odlozen) */
       ZB_N };
enum { ZBG_NONE = 0, ZBG_OK, ZBG_TO, ZBG_AB, ZBG_ADR, ZBG_OFF, ZBG_TASK };   /* ZB_GR: 1 predikat, 2 strop, 3 preruseno, 4 adresy, 5 paka 0, 6 uloha PropMgr / GuiMainTask */
#define ZB_SRC_CR 7   /* zdroj fazi sondy: crop_rec cm_lv_apply_menu (LVG_* lvfix 0..6) */

const struct lvfix_api *lvfix_get_api(int ver);

/* ── sdilene pomucky (obe moduly) ── */

/* CL6: pocet uloh DryOS (tabulka uloh je plna od startu: 101/104) — jen cteni, struct = task_attr_str (src/tasks.h) */
extern unsigned int task_max;
extern int is_taskid_valid(int unk, int task_id, void *task_attr);
typedef struct { unsigned int entry, args, stack, size, used; char *name; unsigned int off_18, flags; unsigned char wait_id, pri, state, fpu; unsigned int id; } tattr_t;
static inline int task_is_ml(const char *nm) { return nm[0] >= 'a' && nm[0] <= 'z' && strcmp(nm, "idle") && strcmp(nm, "systemtask"); }
static inline void tasks_count(int *all, int *ml)
{
    tattr_t a; *all = 0; *ml = 0;
    for (int id = 1; id <= (int)task_max; id++) {
        if (is_taskid_valid(1, id, &a) != 0) continue;
        (*all)++; if (task_is_ml(a.name ? a.name : "?")) (*ml)++;
    }
}

/* PX5: nabihajici tecky „Loading“ → „Loading.“ → „..“ → „...“; x = levy okraj (centrovano podle sirky s „...“),
 * pod textem nejdriv cerny obdelnik (tecky ruzne siroke nez mezery) */
static inline void ld_dots(int f, int x, int y, const char *w, uint32_t now)
{
    static const char *const d[4] = { "", ".", "..", "..." }; char t[32]; snprintf(t, sizeof(t), "%s%s", w, d[(now / 350u) & 3u]);
    char full[32]; snprintf(full, sizeof(full), "%s...", w);
    bmp_fill(COLOR_BLACK, x, y, bmp_string_width(f, full) + 4, fontspec_height(f));
    bmp_printf(f, x, y, "%s", t);
}
#define LD_X(f, w) (360 - (bmp_string_width((f), w "...")) / 2)
#include "ld_spin.h"   /* LD2: ikona nacitani (spolecne s crop_rec) */

#endif
