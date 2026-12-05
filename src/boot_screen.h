/*
 * Boot screen from core start-up: drawn right after the init functions, before config_load and before the modules,
 * so neither Canon's live image nor the "Config: <preset>" message flashes up (previously ~1 s before lvfix loaded).
 * Modelled on the EOS M "slim" boot_logo_show (palette = opaque black except the screen's own colours). lvfix takes
 * the screen over (boot_screen_claim, ends it with boot_screen_end); if no module claims it, the core ends it itself.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef _boot_screen_h_
#define _boot_screen_h_

#define BOOT_SCREEN_LD_Y 410   /* former y of the core "Loading..." text (the core no longer draws it; lvfix draws its loading icon at the bottom centre) */
#define BOOT_SCREEN_LOGO_Y 90  /* logo drawn at y 92..154, 37 px above the title (y 191); logo 90x67 (scale 0.874) */

int  boot_screen_show(void);        /* core (ml_init): 1 = screen shown */
int  boot_screen_active(void);
void boot_screen_claim(void);       /* a module takes over the screen and ends it itself */
int  boot_screen_claimed(void);
void boot_screen_title(void);       /* ML logo + release name + version (core, and the first phase of the lvfix intro) */
void boot_screen_led(int on);       /* LED of the ML logo (1 red, 0 off), blinked by lvfix */
void boot_screen_keep(void);        /* re-isolate the palette if Canon overwrote it (called from the lvfix watchdog) */
void boot_screen_end(void);         /* restore the palette; the caller restores the BMP layer and Canon's front buffer */
void boot_screen_release(void);     /* end without a module: BMP transparent, palette and Canon's front buffer restored */
int  boot_screen_hdmi(void);        /* external HDMI output: the screen covers the whole 960x540 BMP */
void boot_screen_fill(int c);       /* fill the screen (LCD 720x480, HDMI the whole BMP) */

extern volatile uint32_t boot_screen_t0;     /* time shown (ms since power-on), 0 = not shown */
extern volatile uint32_t boot_screen_reiso;  /* how many times the palette was re-isolated (Canon overwrote it) */
int  boot_screen_hold_redraw(void);  /* ML redraw while the screen is up: 1 = Canon composes off-screen only (front buffer stays off, BMP not cleared) */
/* BS1: ML redraws held while the screen was up (total, before a module took the screen over), time of the 1st one (ms), palette[0] at that time */
extern volatile uint32_t boot_screen_rd_n, boot_screen_rd_pre, boot_screen_rd_t, boot_screen_rd_pal;

#endif
