/* lvplay_tapi.h — TESTOVACI ROZHRANI prehravace pro modul lvtest (autotest, 09.10.2026).
 *
 * User 09.10.: „tester modul, ktery vsechny moznosti proklika, hlidac to behem toho sleduje ⇒ otestujes kameru sam“.
 * Smer zavislosti: lvtest -> lvplay (-> lvfix), nikdy naopak. lvplay exportuje JEDINY symbol lvplay_get_tapi(); lvtest ho ma
 * jako weak (bez lvplay = 0 ⇒ test se nespusti). Akce jsou presne to, co dela menu / klavesy uzivatele (Play s vybranym klipem,
 * ▲▼ / horni kolecko = jiny klip, MENU = konec) ⇒ test jde stejnou cestou jako user. Stav je jen ke cteni.
 * Bez lvtest se v lvplay nic nevola (tick NULL). */
#ifndef LVPLAY_TAPI_H
#define LVPLAY_TAPI_H

#define LVPLAY_TAPI_VER 11   /* v11: + tframe PB1/PB7 (udalosti READ / FRAME, pole DECODED / CLIP_END — sber v lvtest); + menu — vyvojove menu prehravace (Debug → 1x3 MLV player) je v debug kitu lvdbg, produkt menu nema; + c2_take (drive export pl_c2_take); v10 (FX678, uklid): recon R58 / R58B (v8: udalost FULLRES + pole path/v0off/cx/cy, v9: dotaz FULLRES_Q) odstranen — dekoder 5.8K zmeren (R5800 [M]: HW 224 / 231 ms), 5.8K hraje prehravac; rozlozeni = v7; v7 (UK9, 11.11.2026): + set_probe — vzorkovac obrazu PB2/PB4 je v lvtest (lvtest_ext.c), lvplay jen hlasi snimky; v6 (PB11): + sd_unlocks (hlidac zamku ovladace SD v pl_tick); v5 (PB10, 10.10.): + b_frames, sd_f50/sd_f4c v tstat, + sd_fix (zamek ovladace SD po chybe na 160 MHz); T02→T1: + find, + pb4 velikosti snimku klipu; T1c (PB7, 10.10.): + path, black v tclip; T2 (PB8, 10.10.): + lv_goto / lv_goto_stat (prepnuti rezimu LV jako prehravac, pro STABLE test vsech rezimu) */

enum { TK_NONE = 0, TK_57 = 1, TK_41 = 2, TK_NAT = 3 };   /* typ klipu: 1x3 2.46 (5.7K), 1x3 16:9 (4.1K), nativ 1080p */

struct lvplay_tclip {
    char name[16];      /* M09-1706.MLV */
    char path[48];      /* v3: A:/DCIM/100EOS5D/M09-1706.MLV (lvtest cte VIDF velikosti sam, bez prehravani) */
    uint32_t W, H;
    uint32_t span;      /* velikost .M00 na SD (0 = jen CF) */
    int kind;           /* TK_* */
    uint32_t black;     /* v3: cerna z RAWI (0 = hlavicka nenactena) */
};

struct lvplay_tstat {
    int on, req, streaming, switching;   /* sezeni bezi / pozadavek na start / proud bezi / prepina se klip */
    int idle;                            /* nic nebezi, rezim LV vracen, prehravac by sel spustit (jinak duvod ve why) */
    int cur_clip, pfile;                 /* klip sezeni; cislo souboru PnnSUM posledniho sezeni */
    uint32_t dec_ok, dec_bad;            /* dekody v sezeni */
    /* pb2_* / wr_* / pb4_* plni vzorkovac lvtest (set_probe, v7) pres lvplay_tprobe.stat; bez vzorkovace 0 */
    uint32_t pb2_n, pb2_rzero, pb2_lblack;   /* PB2 vzorku v sezeni, z toho RAW prazdny (max 0) / LCD cerne (Y prum < 8) */
    uint32_t pb2_ra, pb2_rl, pb2_ya, pb2_yl; /* SOUCTY za sezeni (prumer = soucet / pb2_n; tester pocita rozdily po usecich) */
    int32_t wr_rel, wr_exp;              /* FX67: ukazatel WR dekoderu po poslednim vzorkovanem dekodu − cil; ocekavany konec */
    uint32_t pb4_n, pb4_min, pb4_max;    /* PB4: velikost snimku (B) u vzorku PB2 PRAVE HRANEHO klipu — min == max u >= 5 vzorku ⇒ klip prazdny */
    int32_t b_frames;                    /* v5: VIDF v SD casti (.M00) posledniho sezeni: > 0 OK, 0 = prazdna, -5 = .M00 neni / necitelna (sken v sezeni pri 96 MHz) */
    uint32_t sd_f50, sd_f4c;             /* v5: priznaky Canon ovladace SD (dev+0x50 = zamek po chybe prenosu, dev+0x4C = rekonfigurovat); jen RAM */
    uint32_t sd_unlocks;                 /* v6: kolikrat hlidac v pl_tick zamek odemkl (mimo sezeni a mimo REC) */
    char why[64];                        /* proc nejde spustit / stav */
};

/* v7 (UK9): udalosti snimku pro vzorkovac lvtest (PB2/PB4 = hlidac obrazu T0/T1/T2). Vola uloha sezeni prehravace (dekod) —
 * vzorkovac nic neblokuje, ukazatele plati jen behem volani. Bez pripojeneho vzorkovace lvplay nic nevola a nic nemeri. */
enum { LVPLAY_TP_DECODED = 1,   /* po dec_live: src/src_sz (zdroj LJ92 jeste drzi dekoder, nekesovany alias); v11 + PB1: k, slot (buffer), t0, hw_us, ck, fl, ok, late, early, dcw, t_start */
       LVPLAY_TP_SHOWN = 2,     /* po zobrazeni snimku (ne v 1x1 a1): img, k, slot, W, H, pitch, t_start, nkeys */
       LVPLAY_TP_CLIP_N = 3,    /* dotaz: vzorku v klipu (bez zmeny stavu) */
       LVPLAY_TP_CLIP_END = 4,  /* prepnuti klipu / konec sezeni: W, H, pitch + log — vypis do souhrnu PnnSUM (jen s debug kitem) + nulovani klipu; v11 + ok, tag, clip */
       LVPLAY_TP_SESS = 5,      /* zacatek sezeni: nulovani souctu sezeni */
       LVPLAY_TP_READ = 6,      /* v11 (PB1): ctecka dokoncila buffer — k, slot (buffer), fi (0 CF / 1 SD), t0, dt, ck, fl, ok, t_start; vola ULOHA CTECKY */
       LVPLAY_TP_FRAME = 7 };   /* v11 (PB7): novy dekodovany snimek ke zobrazeni (i 1x1) — k, img = necache pixel (0,0) slotu, t_start */
struct lvplay_tframe {
    const uint8_t *src; uint32_t src_sz;   /* DECODED */
    const uint8_t *img; uint32_t k, slot;  /* SHOWN: RAW pixel (0,0) zobrazeneho slotu kruhu, cislo snimku, slot */
    uint32_t W, H, pitch;                  /* SHOWN, CLIP_END: RAW sezeni, roztec radku (D_PITCH) */
    uint32_t t_start, nkeys;               /* SHOWN: start proudu (ms), klaves v sezeni */
    char *log; int *log_n; int log_sz;     /* CLIP_END: souhrn sezeni (log 0 = bez debug kitu ⇒ jen nulovani) */
    /* v11: PB1 casova osa (DECODED, READ) — t0 = zacatek dekodu / cteni (ms), dt = trvani cteni, hw_us = HW dekod, ck = hodiny prehravace (snimek),
     * fl = bit0 realny cas, bit1 pauza, bit2 ceka na 1. snimek; ok = dekodu v sezeni; late / early / dcw = citace zahozenych / predcasnych / cekani dekoderu */
    uint32_t t0, dt, hw_us, ck, fl, ok, late, early, dcw, fi;
    const char *tag, *clip;                /* CLIP_END: duvod vypisu, jmeno klipu */
};
struct lvplay_tprobe {
    int  (*ev)(int ev, const struct lvplay_tframe *f);   /* LVPLAY_TP_*; CLIP_N vrati pocet vzorku klipu, ostatni 0 */
    void (*stat)(struct lvplay_tstat *s);                /* doplni pb2_*, wr_*, pb4_* (vola tapi stat) */
};

/* v11: vyvojove menu prehravace (lvdbg). Promenne patri lvplay (CONFIG lvplay.playbtn / hdmi / mute se ukladaji beze zmeny),
 * menu je meni pres ukazatele; akce = drivejsi handlery menu lvplay (vola je uloha menu ML jako drive). */
struct lvplay_tmenu {
    int *playbtn, *hdmi, *rt, *mute, *snd, *loop, *osd;
    int  (*avail)(void);                                  /* 0 = lze hrat, 1 = chybi lvfix, 2 = neni 1x3 / 1080p LV */
    const char *(*state)(void);                           /* running / starting... / posledni stav */
    int  (*clip)(const char **name, int *mb, int *span);  /* vybrany klip: 1 = plati, 0 = zadny MLV na CF, -1 = index mimo seznam */
    void (*clip_sel)(int delta);
    void (*play)(void);                                   /* Play (za sezeni = konec) */
    void (*gallery)(void);
};

struct lvplay_tapi {
    int ver;
    void (*set_tick)(void (*tick)(uint32_t now));   /* volano z ticku prehravace (rl_task lvfix, 10×/s), i mimo sezeni; NULL = vypnout */
    int  (*clips)(void);                     /* znovu nacist seznam klipu (nejnovejsi prvni); vrati pocet. Jen mimo sezeni. */
    int  (*clip)(int i, struct lvplay_tclip *c);   /* hlavicka klipu i (cte kartu) ⇒ typ; 0 = nejde. Jen mimo sezeni. */
    int  (*play)(int i);                     /* jako menu Play s vybranym klipem i (prepne rezim LV, kdyz je treba); 0 = nejde */
    void (*goto_clip)(int i);                /* za proudu: jako ▲▼ na klip i (jiny typ klipu ⇒ restart sezeni v jinem rezimu) */
    void (*quit)(void);                      /* za sezeni: jako MENU */
    void (*stat)(struct lvplay_tstat *s);
    int  (*find)(const char *name);          /* v2: index klipu podle jmena (M09-1706.MLV), -1 = neni; bez cteni karty */
    /* v4 (T2): prepnuti rezimu LV TOUTEZ cestou jako prehravac u klipu jineho typu (pl_lv_goto: crop_rec crop_mood_play, prekryv „Applying“
     * + zoom bounce, v 1x3 cekani na zdravy FIRE). w: 1 = 1x3 5.7K 2.46, 3 = 1x3 4.1K 16:9, 2 = 3x3 1080p, 0 = puvodni (Crop mood z configu).
     * Bezi v docasne uloze (~1–5 s); 0 = nejde (sezeni / REC / menu / jine prepinani / rezim bez LV fix). Stav: busy, navrat crop_mood_play
     * (1 prepnuto, 0 nebylo treba, -1 nelze, -2 1x3 nezdravy), zdravi FIRE (1 zdravy, 2 po bounce, 0 nezdravy, -1 bez FIRE), trvani ms. */
    int  (*lv_goto)(int w);
    void (*lv_goto_stat)(int *busy, int *ret, int *health, uint32_t *ms);
    void (*sd_fix)(void);                    /* v5: odemknout ovladac SD (dev+0x50 = 0, 0x4C = 1 ⇒ Canon rekonfiguruje pri dalsim pristupu) — po chybe / na konci testu */
    void (*set_probe)(const struct lvplay_tprobe *p);   /* v7: pripojit vzorkovac snimku (NULL = odpojit); bez nej lvplay nic nemeri */
    const struct lvplay_tmenu *menu;                    /* v11 */
    const volatile uint32_t *c2_take;                   /* v11: kolikrat PLAY v 1x1 prevzato bez beziciho nahledu (PL-C2), jen cteni */
};

const struct lvplay_tapi *lvplay_get_tapi(int ver);

#endif
