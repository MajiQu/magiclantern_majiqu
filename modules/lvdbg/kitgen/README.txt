kitgen — presun diagnostiky z lvfix do debug kitu lvdbg (UK8, 11.11.2026)
=========================================================================
Produkt (lvfix) obsahuje jen produkt + read-only stav pro kit. Diagnostika (logy BOOTFIX/LVR/R0/O4/M0/E2,
On-screen stats, rekony) je v lvdbg/lvdbg_lvfix.c — DOSLOVA presunuty kod lvfix (stejne formatovaci retezce).

Soubory (GENEROVANE — needitovat rucne):
  lvfix/lvfix_dst.names      seznam jmen lvfix, ktera kit cte (zdroj pravdy pro tabulku)
  lvfix/lvfix_dst.inline     static inline funkce lvfix kopirovane do kitu (ML: inline = always_inline)
  lvfix/lvfix_dst.subst      jmena kolidujici se cleny struktur (v kitu textova nahrada misto makra)
  lvfix/lvfix_dst.h          struct lvfix_dst (ukazatele; rozmery poli ciselne) + LVFIX_DST_HASH / _N
  lvfix/lvfix_dst_init.inc   inicializace tabulky (lvfix strana, include na konci lvfix.c)
  lvdbg/lvfix_decl.h         makra / typy / extern lvfix v poradi zdroje (kit strana)
  lvdbg/lvfix_dst_kit.h      #define x (*lvdbg_lvd->x) — jmena lvfix v kitu pres tabulku
  lvdbg/lvfix_inl.h          kopie inline funkci

Pouziti (python3, prekladac arm-none-eabi-gcc 8.3.1 v /usr/bin):
  python3 modules/lvdbg/kitgen/kitgen.py gen            po KAZDE zmene lvfix.c / *.inc, ktera meni deklarace (typy, makra)
  python3 modules/lvdbg/kitgen/kitgen.py prune          po uprave kitu: odebrat z tabulky jmena, ktera kit uz necte
  python3 modules/lvdbg/kitgen/kitgen.py move F1,F2     presun: koreny + uzaver (funkce volane jen z nich, data jen jejich);
        --dry  jen vypis (M, data, sdilene, ZAPISUJE SDILENE = kontrola, ze produkt nezavisi na zapisech diagnostiky)
Postup noveho presunu: (1) v lvfix nahradit volani diag funkce udalosti DIAG_EV(LVFIX_EV_x, now) (lvfix_diag.h enum),
(2) kitgen.py move <funkce>, (3) v lvdbg_lvfix.c (rucni cast na konci, kit_ev) pridat dispatch udalosti,
(4) dukaz: semcmp s REFPATCH (REF + tabulka adres stejnych jmen — jinak address-taken statiky meni jen alokaci registru),
    retezce .mo (co zmizelo z lvfix, je bajtove v lvdbg), nm (lvfix exporty, kit vaze lvfix jen weak).
Exportovane (ne static) symboly lvfix se nikdy nepresouvaji (ctou je jine moduly). Kontrola hash pri attach: lvdbg a lvfix
musi byt z tehoz zdroje (deploy vzdy cela sada).
