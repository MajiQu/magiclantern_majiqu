/** \file
 * KIB: uvodni obrazovka od startu jadra (popis v boot_screen.h).
 */
#include "dryos.h"
#include "bmp.h"
#include "gui-common.h"
#include "boot_screen.h"
#include "propvalues.h"   /* KIB HF3: hdmi_code, ext_monitor_hdmi */
#include "boot_logo.h"    /* LOGO1: ikona ML (tools/gen_ml_logo.py) */

static volatile int bs_act = 0, bs_own = 0;
volatile uint32_t boot_screen_t0 = 0, boot_screen_reiso = 0;

/* Barvy obrazovky (jadro + intro lvfix) zustanou, vse ostatni vcetne indexu 0 (pruhledna) = kryci cerna
 * ⇒ zivy obraz Canonu ani jeho pozdni ikony nejsou videt, at do BMP vrstvy kresli kdokoli. */
static int bs_keep(int c)
{
    return c == COLOR_BLACK || c == COLOR_WHITE || c == COLOR_YELLOW || c == COLOR_GRAY(60) || c == COLOR_GRAY(80) || c == COLOR_RED || c == COLOR_GRAY(40);   /* LOGO1: + dioda loga; LD2: + ocas ikony nacitani */
}

static void bs_palette(int isolate)
{
    /* tabulka Canonu (registr, -, hodnota) musi uz byt naplnena, jinak by EngDrvOut psal na adresu 0 */
    if ((LCD_Palette[0] & 0xF0000000) != 0xC0000000) return;
    const uint32_t black = LCD_Palette[3 * COLOR_BLACK + 2];
    for (int c = 0; c < 0x100; c++)
    {
        if (isolate && bs_keep(c)) continue;
        const uint32_t v = isolate ? black : LCD_Palette[3 * c + 2];
        EngDrvOut(LCD_Palette[3 * c], v);
        EngDrvOut(LCD_Palette[3 * c + 0x300], v);
    }
}

/* KIB HF3 (user 05.11. FX493: „pri startu jsou na HDMI po stranach videt pozadi“): na HDMI 1080 je cela BMP 960x540 videt (×2) a izolace palety
 * (bs_palette) kryje jen LCD ⇒ cerna jen 720x480 nechala okraje pruhledne (HDMI 0..240 / 1680..1920, 0..60 / 1020..1080). Na externim vystupu
 * cela BMP; texty uz jsou na stredu BMP (x 360). LCD beze zmeny. */
int boot_screen_hdmi(void) { return hdmi_code >= 5 || ext_monitor_hdmi; }
void boot_screen_fill(int c)
{
    if (boot_screen_hdmi()) bmp_fill(c, BMP_W_MINUS, BMP_H_MINUS, BMP_TOTAL_WIDTH, BMP_TOTAL_HEIGHT);
    else bmp_fill(c, 0, 0, 720, 480);
}

static void bs_center(int fnt, int y, const char *s)
{
    bmp_printf(fnt, 360 - bmp_string_width(fnt, s) / 2, y, "%s", s);
}

/* tucne pismo (vetsi RBF font nez 32 px jadro nema): kazdy bod barvy fg se rozsiri o b px doprava; zprava doleva,
 * takze se ctou jen puvodni body (user 27.10.: „Magic Lantern“ tucne, 2 px) */
static void bs_center_bold(int fnt, int y, const char *s, uint8_t fg, int b)
{
    const int w = bmp_string_width(fnt, s) + b, x0 = 360 - w / 2, h = fontspec_height(fnt);
    bmp_printf(fnt, x0, y, "%s", s);
    uint8_t *const v = bmp_vram();
    if (!v) return;
    for (int yy = y; yy < y + h; yy++)
    {
        uint8_t *const r = v + yy * BMPPITCH;
        for (int x = x0 + w - 1; x > x0; x--)
            for (int k = 1; k <= b && x - k >= x0; k++)
                if (r[x - k] == fg) { r[x] = fg; break; }
    }
}

/* LOGO1 (10.11.2026, user): ikona ML z logo.png (bez textu, puvodni barvy: bily okraj na cernem) nad titulem, od startu jadra;
 * dioda (cervena / cerna = zhasnuta) — blikani ridi lvfix (boot_screen_led), dokud drzi obrazovku. Mimo kontrolni body hlidace lvfix (y 40 / 240 / 440). */
static void bs_logo(int led_only, int led)
{
    const int x0 = 360 - ML_LOGO_W / 2;
    for (int i = 0; i < ML_LOGO_N; i++)
    {
        const uint8_t *r = ml_logo_rle[i];
        if (r[3] == 2) bmp_fill(led ? COLOR_RED : COLOR_BLACK, x0 + r[1], BOOT_SCREEN_LOGO_Y + r[0], r[2], 1);
        else if (!led_only) bmp_fill(r[3] == 1 ? COLOR_WHITE : r[3] == 3 ? COLOR_GRAY(80) : COLOR_GRAY(60), x0 + r[1], BOOT_SCREEN_LOGO_Y + r[0], r[2], 1);   /* LOGO2: sede = vyhlazeni */
    }
}
void boot_screen_led(int on) { bs_logo(1, on); }

void boot_screen_title(void)
{
    bs_logo(0, 1);
    bs_center_bold(FONT(FONT_LARGE, COLOR_WHITE, COLOR_BLACK), 191, "Magic Lantern", COLOR_WHITE, 2);   /* LOGO3 (user 10.11. „text pod logem vic na stred“): texty +19 px ⇒ stred bloku 191..~289 = y 240; LOGO2 172 */
    bs_center(FONT(FONT_MED, COLOR_YELLOW, COLOR_BLACK), 238, "THE KING IS BACK");
    bs_center(FONT(FONT_SMALL, COLOR_GRAY(60), COLOR_BLACK), 274, "v1.0 (5D3 1.2.3)");
}

int boot_screen_show(void)
{
    if (bs_act) return 1;
    if (!bmp_vram_raw()) return 0;
    bs_act = 1;
    boot_screen_t0 = get_ms_clock() | 1;
    canon_gui_disable_front_buffer();
    bs_palette(1);
    BMP_LOCK(
        bmp_draw_to_idle(1);
        boot_screen_fill(COLOR_BLACK);   /* HF3 */
        boot_screen_title();   /* LOGO1: bez „Loading...“ (ikonu nacitani kresli lvfix po prevzeti) */
        bmp_idle_copy(1, boot_screen_hdmi());   /* HF3: na HDMI cela BMP */
        bmp_draw_to_idle(0);
    )
    return 1;
}

int boot_screen_active(void) { return bs_act; }
void boot_screen_claim(void) { bs_own = 1; }
int boot_screen_claimed(void) { return bs_own; }

void boot_screen_keep(void)
{
    if (!bs_act) return;
    const uint32_t v = (uint32_t)shamem_read(LCD_Palette[0]);
    if (!v || v == LCD_Palette[3 * COLOR_BLACK + 2]) return;   /* 0 = stin registru necitelny ⇒ nic nedelat */
    bs_palette(1);
    boot_screen_reiso++;
}

void boot_screen_end(void)
{
    if (!bs_act) return;
    bs_palette(0);
    bs_act = 0;
}

void boot_screen_release(void)
{
    if (!bs_act) return;
    BMP_LOCK( boot_screen_fill(COLOR_EMPTY); )   /* HF3 */
    boot_screen_end();
    canon_gui_enable_front_buffer(1);
}
