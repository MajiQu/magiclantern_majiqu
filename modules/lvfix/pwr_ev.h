#ifndef _pwr_ev_h_
#define _pwr_ev_h_
/* pwr_ev.h - one test for "the camera is being switched off", shared by crop_rec, mlv_lite and ui.
 * After the first power event (switch, card door, Auto power off) nothing may touch the card, the engines or the properties.
 * lvfix_pwr_ev is set by lvfix at that first event, earlier than ml_shutdown_requested. Weak: without lvfix only the core flag counts.
 * SPDX-License-Identifier: GPL-2.0-or-later */
extern volatile uint32_t __attribute__((weak)) lvfix_pwr_ev;
static inline int power_off_started(void) { return ml_shutdown_requested || (&lvfix_pwr_ev && lvfix_pwr_ev); }
#endif
