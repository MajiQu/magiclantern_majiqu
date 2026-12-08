#ifndef _falsecolor_h_
#define _falsecolor_h_

int falsecolor_value(int i);

int falsecolor_value_ex(int palette, int i);

int falsecolor_fordraw(int i);

void draw_false_downsampled( void );

char* falsecolor_palette_name();

void falsecolor_palette_preview(int x, int y);

extern uint8_t *false_colour[256];
extern int falsecolor_draw;
extern int falsecolor_palette;
#ifdef CONFIG_5D3_123
extern int falsecolor_rate;        /* refresh 0 = 1/4, 1 = 1/2, 2 = every loop (outside REC) */
int falsecolor_div(void);          /* draw every N-th zebra loop */
#endif

MENU_UPDATE_FUNC(falsecolor_display);

MENU_UPDATE_FUNC(falsecolor_display_palette);

#endif /* _falsecolor_h_ */