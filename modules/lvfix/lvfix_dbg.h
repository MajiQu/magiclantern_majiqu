/* lvfix_dbg.h — ROZHRANI LADENI lvfix pro modul lvdbg (menu Debug → „1x3 debug“). 08.10.2026.
 *
 * Bez lvdbg = RELEASE: vsechny prepinace DBG v lvfix jsou 0 ⇒ zadne logy na kartu, vypisy, hlidace ani OSD.
 * S lvdbg = DEBUG: lvdbg nastavi hodnoty ze sve konfigurace (prvni spusteni = def) a ukaze je v menu; vypnuti modulu
 * lvdbg (Modules) ⇒ menu zmizi a lvfix po restartu bezi jako release.
 * Testove polozky (serie testu, watchdog, heap test…) maji vlastni promenne/konfiguraci lvfix (persist 0), lvdbg je jen zobrazuje.
 * Smer zavislosti: lvdbg -> lvfix (weak lvfix_get_dbg), nikdy naopak. Jediny globalni symbol lvfix navic: lvfix_get_dbg. */
#ifndef LVFIX_DBG_H
#define LVFIX_DBG_H

#define LVFIX_DBG_VER 1

enum { DBG_GRP_CHECK = 0, DBG_GRP_SCREEN = 1, DBG_GRP_TEST = 2, DBG_GRP_SET = 3, DBG_GRP_N };   /* SET = MNU1: prepinace lvfix z menu Movie */

struct lvfix_dbg_item {
    const char *name;
    const char *help, *help2;
    int *val;                       /* 0 = jen akce */
    int max;                        /* 1 = OFF/ON */
    int def;                        /* hodnota v debug modu, dokud ji uzivatel nezmeni (jen persist) */
    const char * const *choices;    /* 0 = OFF/ON */
    int group;                      /* DBG_GRP_* */
    int persist;                    /* 1 = hodnotu uklada lvdbg (prepinace DBG); 0 = vlastni promenna lvfix */
    void (*action)(void);           /* SET u polozky bez val */
    void (*info)(char *b, int n);   /* text vpravo v menu (RINFO), 0 = nic */
};

struct lvfix_dbg {
    int ver;
    int n;
    const struct lvfix_dbg_item *items;
    void (*changed)(void);          /* zavolat po zmene hodnot (lvfix doinstaluje hlidace, ktere jsou nove zapnute) */
};

const struct lvfix_dbg *lvfix_get_dbg(int ver);

#endif
