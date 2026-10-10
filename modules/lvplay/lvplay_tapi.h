/* lvplay_tapi.h — TESTOVACI ROZHRANI prehravace pro modul lvtest (autotest, 09.10.2026).
 *
 * User 09.10.: „tester modul, ktery vsechny moznosti proklika, hlidac to behem toho sleduje ⇒ otestujes kameru sam“.
 * Smer zavislosti: lvtest -> lvplay (-> lvfix), nikdy naopak. lvplay exportuje JEDINY symbol lvplay_get_tapi(); lvtest ho ma
 * jako weak (bez lvplay = 0 ⇒ test se nespusti). Akce jsou presne to, co dela menu / klavesy uzivatele (Play s vybranym klipem,
 * ▲▼ / horni kolecko = jiny klip, MENU = konec) ⇒ test jde stejnou cestou jako user. Stav je jen ke cteni.
 * Bez lvtest se v lvplay nic nevola (tick NULL). */
#ifndef LVPLAY_TAPI_H
#define LVPLAY_TAPI_H

#define LVPLAY_TAPI_VER 3   /* T02→T1: + find, + pb4 velikosti snimku klipu; T1c (PB7, 10.10.): + path, black v tclip (kontrola klipu ze souboru bez prehravani, LCD kriterium pro tmavou scenu) */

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
    uint32_t pb2_n, pb2_rzero, pb2_lblack;   /* PB2 vzorku v sezeni, z toho RAW prazdny (max 0) / LCD cerne (Y prum < 8) */
    uint32_t pb2_ra, pb2_rl, pb2_ya, pb2_yl; /* SOUCTY za sezeni (prumer = soucet / pb2_n; tester pocita rozdily po usecich) */
    int32_t wr_rel, wr_exp;              /* FX67: ukazatel WR dekoderu po poslednim vzorkovanem dekodu − cil; ocekavany konec */
    uint32_t pb4_n, pb4_min, pb4_max;    /* PB4: velikost snimku (B) u vzorku PB2 PRAVE HRANEHO klipu — min == max u >= 5 vzorku ⇒ klip prazdny */
    char why[64];                        /* proc nejde spustit / stav */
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
};

const struct lvplay_tapi *lvplay_get_tapi(int ver);

#endif
