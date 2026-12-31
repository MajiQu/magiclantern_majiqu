/** \file
 * Dialog test code
 * Based on http://code.google.com/p/400plus/source/browse/trunk/menu_developer.c
 */
#include "dryos.h"
#include "bmp.h"
#include "tasks.h"
#include "debug.h"
#include "menu.h"
#include "property.h"
#include "config.h"
#include "gui.h"
#include "lens.h"

void* get_current_dialog_handler()
{
    struct gui_task * current = gui_task_list.current;
    if (current)
    {
        struct dialog * dialog = current->priv;
        if (dialog)
        {
            return dialog->handler;
        }
    }
    return 0;
}

static void print_dialog_handler_stack()
{
    int x = 50;
    int y = 50;
    struct gui_task * current = gui_task_list.current;
    while (current)
    {
        struct dialog * dialog = current->priv;
        bmp_printf(FONT_MED, x, y, "%8x", dialog->handler);
        y += font_med.height;
        if (y > 450) break;
        current = current->next;
    }
}

#ifdef CONFIG_5D3_123
/* Hold for our overlays (see gui-common.h). Canon's compositor copies nothing into the shown BMP while WINSYS_BMP_DIRTY_BIT_NEG is set; only
 * canon_gui_enable_front_buffer clears it - and the ROM in FF475F70 "refresh whole" (end of most dialog handlers, e.g. when the LV dialog starts): it copies
 * everything without looking at the flag and clears it => lvfix hooks it (rw_hook) and it returns while an overlay holds. An overlay used to set it once at its
 * start, but the ML menu close, _redraw_do, the end of a RAW clip or powersave enabled it again underneath => Canon's focus box / LV dialog painted over the
 * overlay text. Now the flag = "a caller disabled it" OR "an overlay holds it"; an enable during a hold takes effect when the hold ends. One byte per owner (no
 * read-modify-write between tasks), the flag is written with interrupts off. No waiting: usable from any context. */
static volatile uint8_t cg_level[CANON_GUI_HOLD_N];
static volatile int cg_off = 0;     /* what the callers of disable / enable asked for */
volatile uint32_t canon_gui_hold_c[12] = { 0 };

int canon_gui_held(void)
{
    int m = 0;
    for (int i = 0; i < CANON_GUI_HOLD_N; i++)
        if (cg_level[i]) m |= (cg_level[i] >= 2 ? 0x101 : 1) << i;
    return m;
}

static void cg_apply(void)
{
    int old = cli();
    WINSYS_BMP_DIRTY_BIT_NEG = (cg_off || canon_gui_held()) ? 1 : 0;
    sei(old);
}

void canon_gui_hold(int owner, int level)
{
    if (owner < 0 || owner >= CANON_GUI_HOLD_N) return;
    int old = cli();
    /* nothing to release (called from ticks): never touch the flag, the ROM itself holds it at 1 while a dialog draws */
    if (!level && !cg_level[owner]) { sei(old); return; }
    /* The first hold: the ROM may have opened the gate since the last disable (refresh whole). Only 1 -> 0: a 1 may be the ROM's own, for the time
     * a Canon dialog draws (FF476168), and taking it over would leave Canon's GUI off after the overlay. */
    if (level && !canon_gui_held()) { if (!WINSYS_BMP_DIRTY_BIT_NEG) cg_off = 0; }
    else if (level && !WINSYS_BMP_DIRTY_BIT_NEG) canon_gui_hold_c[7]++;
    cg_level[owner] = level;
    cg_apply();
    sei(old);
}

/* A ROM "refresh whole" that was already running when the hold began still opens the gate at its end => the overlay tasks close it again.
 * Never adds an owner, so it cannot outlive the overlay. */
void canon_gui_hold_keep(void)
{
    int old = cli();
    if (canon_gui_held() && !WINSYS_BMP_DIRTY_BIT_NEG) { canon_gui_hold_c[7]++; cg_apply(); }
    sei(old);
}

void canon_gui_disable_front_buffer()
{
BMP_LOCK(
    int old = cli();
    cg_off = 1;
    cg_apply();
    sei(old);
)
}

void canon_gui_enable_front_buffer(int also_redraw)
{
BMP_LOCK(
    int old = cli();
    const int was = WINSYS_BMP_DIRTY_BIT_NEG;
    cg_off = 0;
    cg_apply();
    sei(old);
    if (canon_gui_held()) canon_gui_hold_c[0]++;    /* the overlay redraws when it ends */
    else if (was && also_redraw) redraw();
)
}

/* what the callers of disable / enable left (they use it to restore what they found): not a hold and not the ROM's own 1 while a dialog draws */
int canon_gui_front_buffer_disabled() { return cg_off && (canon_gui_held() || WINSYS_BMP_DIRTY_BIT_NEG); }
#else
void canon_gui_disable_front_buffer()
{
#ifndef CONFIG_5DC
BMP_LOCK(
    if (WINSYS_BMP_DIRTY_BIT_NEG == 0)
    {
        WINSYS_BMP_DIRTY_BIT_NEG = 1;
    }
)
#endif
}

void canon_gui_enable_front_buffer(int also_redraw)
{
#ifndef CONFIG_5DC
BMP_LOCK(
    if (WINSYS_BMP_DIRTY_BIT_NEG)
    {
        WINSYS_BMP_DIRTY_BIT_NEG = 0;
        if (also_redraw) redraw();
    }
)
#endif
}

int canon_gui_front_buffer_disabled() { return WINSYS_BMP_DIRTY_BIT_NEG; }
#endif
