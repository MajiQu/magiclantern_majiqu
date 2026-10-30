#ifndef _boot_screen_h_
#define _boot_screen_h_

/* KIB (THE KING IS BACK, 27.10.2026): uvodni obrazovka od startu jadra — kresli se hned po init funkcich, pred config_load
 * a pred moduly ⇒ zadny problik ziveho obrazu Canonu ani hlaska „Config: <preset>“ (driv ~1 s pred nactenim lvfix).
 * Vzor: EOS M slim boot_logo_show (paleta = kryci cerna krome barev obrazovky). Obrazovku prevezme lvfix (boot_screen_claim,
 * konec boot_screen_end); kdyz ji zadny modul neprevezme, ukonci ji jadro samo. */

#define BOOT_SCREEN_LD_Y 410   /* „Loading...“ — stejne misto pouziva lvfix (spinner) */

int  boot_screen_show(void);        /* jadro (ml_init): 1 = obrazovka zobrazena */
int  boot_screen_active(void);
void boot_screen_claim(void);       /* modul prebira obrazovku a konec si ridi sam */
int  boot_screen_claimed(void);
/* FX441: RAM znacku PROP_REBOOT NEPREZIJE (FX440 [M]: preziti 0) ⇒ priznak „restart z fatalni hlasky“ = prazdny soubor na karte, zapise debug.c pred PROP_REBOOT,
 * smaze boot_screen_end() po konci obrazovky (ostry start nikdy nezustane „warm“). */
#define ML_RESTART_FLAG "ML/SETTINGS/RESTART.FLG"
int  boot_warm_restart(void);       /* start po soft restartu z fatalni hlasky (soubor existuje) ⇒ misto intra jen „Restarting...“ */
void boot_screen_title(void);       /* nazev vydani + verze (jadro i 1. faze intra v lvfix) */
void boot_screen_keep(void);        /* paleta znovu izolovat, kdyz ji Canon prepsal (z hlidace lvfix) */
void boot_screen_end(void);         /* paleta zpet; BMP vrstvu a front buffer Canonu vraci volajici */
void boot_screen_release(void);     /* konec bez modulu: BMP pruhledna, paleta, front buffer Canonu */

extern volatile uint32_t boot_screen_t0;     /* cas zobrazeni (ms od zapnuti), 0 = nezobrazeno */
extern volatile uint32_t boot_screen_reiso;  /* kolikrat byla paleta znovu izolovana (Canon ji prepsal) */

#endif
