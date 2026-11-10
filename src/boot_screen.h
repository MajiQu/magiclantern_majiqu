#ifndef _boot_screen_h_
#define _boot_screen_h_

/* KIB (THE KING IS BACK, 27.10.2026): uvodni obrazovka od startu jadra — kresli se hned po init funkcich, pred config_load
 * a pred moduly ⇒ zadny problik ziveho obrazu Canonu ani hlaska „Config: <preset>“ (driv ~1 s pred nactenim lvfix).
 * Vzor: EOS M slim boot_logo_show (paleta = kryci cerna krome barev obrazovky). Obrazovku prevezme lvfix (boot_screen_claim,
 * konec boot_screen_end); kdyz ji zadny modul neprevezme, ukonci ji jadro samo. */

#define BOOT_SCREEN_LD_Y 410   /* (drive „Loading...“ jadra; LOGO1 10.11.: jadro uz nekresli, lvfix ma ikonu nacitani dole uprostred) */
#define BOOT_SCREEN_LOGO_Y 96  /* LOGO4 (user 10.11. „logo vic odsadit od textu“): kresba y 98..163, 28 px nad titulem (191; driv 13 px, LOGO3 111). Ikona −8 % (94×70, meritko 0.92); LOGO1/2: 86 */

int  boot_screen_show(void);        /* jadro (ml_init): 1 = obrazovka zobrazena */
int  boot_screen_active(void);
void boot_screen_claim(void);       /* modul prebira obrazovku a konec si ridi sam */
int  boot_screen_claimed(void);
void boot_screen_title(void);       /* ikona ML + nazev vydani + verze (jadro i 1. faze intra v lvfix) */
void boot_screen_led(int on);       /* LOGO1: dioda ikony ML (1 cervena, 0 zhasnuta) — blikani z lvfix */
void boot_screen_keep(void);        /* paleta znovu izolovat, kdyz ji Canon prepsal (z hlidace lvfix) */
void boot_screen_end(void);         /* paleta zpet; BMP vrstvu a front buffer Canonu vraci volajici */
void boot_screen_release(void);     /* konec bez modulu: BMP pruhledna, paleta, front buffer Canonu */
int  boot_screen_hdmi(void);        /* KIB HF3: externi vystup HDMI ⇒ obrazovka pres celou BMP 960x540 */
void boot_screen_fill(int c);       /* KIB HF3: vypln obrazovky (LCD 720x480, HDMI cela BMP) */

extern volatile uint32_t boot_screen_t0;     /* cas zobrazeni (ms od zapnuti), 0 = nezobrazeno */
extern volatile uint32_t boot_screen_reiso;  /* kolikrat byla paleta znovu izolovana (Canon ji prepsal) */

#endif
