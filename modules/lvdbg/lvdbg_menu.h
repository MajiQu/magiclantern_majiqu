/* lvdbg_menu.h — polozky menu Debug → „1x3 debug“ (modul lvdbg). 08.10.2026, od FL2 (24.11.2026) cele v kitu.
 *
 * Bez lvdbg = RELEASE: vsechny prepinace DBG v lvfix jsou 0 ⇒ zadne logy na kartu, vypisy, hlidace ani OSD.
 * S lvdbg = DEBUG: lvdbg nastavi hodnoty ze sve konfigurace (prvni spusteni = def) a ukaze je v menu; vypnuti modulu
 * lvdbg (Modules) ⇒ menu zmizi a lvfix po restartu bezi jako release.
 * Tabulku polozek drzi kit (lvdbg_lvfix.c); hodnoty lvfix cte a pise pres tabulku stavu lvfix_dst (diag API), lvfix o menu nic nevi.
 * Testove polozky a volby lvfix (persist 0) maji vlastni promenne lvfix (neukladaji se) nebo konfiguraci lvdbg. */
#ifndef LVDBG_MENU_H
#define LVDBG_MENU_H

enum { DBG_GRP_CHECK = 0, DBG_GRP_SCREEN = 1, DBG_GRP_TEST = 2, DBG_GRP_SET = 3, DBG_GRP_N };   /* SET = MNU1: prepinace lvfix drive v menu Movie */

struct lvdbg_item {
    const char *name;
    const char *help, *help2;
    int *val;                       /* 0 = jen akce */
    int max;                        /* 1 = OFF/ON */
    int def;                        /* hodnota v debug modu, dokud ji uzivatel nezmeni (jen persist) */
    const char * const *choices;    /* 0 = OFF/ON */
    int group;                      /* DBG_GRP_* */
    int persist;                    /* 1 = hodnotu uklada lvdbg (prepinace DBG); 0 = vlastni promenna lvfix / konfigurace lvdbg */
    void (*action)(void);           /* SET u polozky bez val */
    void (*info)(char *b, int n);   /* text vpravo v menu (RINFO), 0 = nic */
};

struct lvdbg_menu {
    int n;
    const struct lvdbg_item *items;
};

/* lvdbg_lvfix.c: tabulka polozek s ukazateli do lvfix (jen po uspesnem lvdbg_lvfix_attach — tabulka stavu sedi), jinak 0 */
const struct lvdbg_menu *lvdbg_lvfix_menu(void);

#endif
