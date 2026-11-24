#ifndef GUI_RENDERERS_H
#define GUI_RENDERERS_H
#include <stdint.h>

/* Provided by each platform. */
void render_put_pixel(int x, int y, uint32_t color);

#define GUI_FONT_W 8
#define GUI_FONT_H 16

/* Glyph 0x7F of the font: the "executed" marker on the command line. */
#define GUI_GLYPH_DIAMOND '\x7f'

/*
 * Strings may carry a small subset of ANSI SGR color codes (F27):
 *   "\x1b[<n>m" with n = 0 or 39 (back to the color passed in),
 *   30-37 and 90-97 (the 16-color palette in gui_renderers.c).
 * Several parameters may be joined with ';'. Anything else is skipped.
 * GUI_SGR(n) builds one: GUI_SGR("91") "text" GUI_SGR("0").
 */
#define GUI_SGR(n) "\x1b[" n "m"

void gui_draw_char(char c, int x, int y, uint32_t color_code);
void gui_draw_rect(int x, int y, int width, int height, uint32_t color_code);
void gui_draw_frame(int x, int y, int width, int height, uint32_t color_code); /* 1 px outline */
void gui_cls(uint32_t color_code);
void gui_draw_string(const char *str, int x, int y, uint32_t color_code);
void gui_draw_string_align_right(const char *str, int x, int y, uint32_t color_code);
int gui_text_width(const char *str); /* in pixels, color codes excluded */
uint32_t gui_palette(int sgr);       /* SGR color number -> RGB */
#endif
