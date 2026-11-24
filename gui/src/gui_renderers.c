#include "gui_renderers.h"
#include "font.h"
#include <stdint.h>
#include "gui_config.h"

/* EOS-like 16-color palette: SGR 30-37, then 90-97. */
static const uint32_t palette[16] = {
    0x000000, 0xE03030, 0x30C030, 0xD0B000, 0x3070E0, 0xC040C0, 0x30B0C0, 0xC0C0C0,
    0x606060, 0xFF5050, 0x60FF60, 0xFFE040, 0x60A0FF, 0xFF70FF, 0x60E8FF, 0xFFFFFF,
};

uint32_t gui_palette(int sgr)
{
    if (sgr >= 30 && sgr <= 37)
        return palette[sgr - 30];
    if (sgr >= 90 && sgr <= 97)
        return palette[8 + sgr - 90];
    return palette[15];
}

void gui_draw_char(char c, int x, int y, uint32_t color_code)
{
    unsigned char uc = (unsigned char)c;
    if (uc < 0x20 || uc > 0x7f)
        uc = '?';
    const char *map = gui_font + (uc - 0x20) * GUI_FONT_H + 2; /* skip metadata */
    for (int i = 0; i < GUI_FONT_H; i++)
    {
        unsigned bits = (unsigned char)map[i];
        if (!bits)
            continue;
        for (int j = 0; j < GUI_FONT_W; j++)
            if ((bits >> ((GUI_FONT_W - 1) - j)) & 1u)
                render_put_pixel(x + j, y + i, color_code);
    }
}

void gui_draw_rect(int x, int y, int width, int height, uint32_t color_code)
{
    for (int i = 0; i < height; i++)
        for (int j = 0; j < width; j++)
            render_put_pixel(x + j, y + i, color_code);
}

void gui_draw_frame(int x, int y, int width, int height, uint32_t color_code)
{
    gui_draw_rect(x, y, width, 1, color_code);
    gui_draw_rect(x, y + height - 1, width, 1, color_code);
    gui_draw_rect(x, y, 1, height, color_code);
    gui_draw_rect(x + width - 1, y, 1, height, color_code);
}

void gui_cls(uint32_t color_code)
{
    gui_draw_rect(0, 0, RAW_FB_W, RAW_FB_H, color_code);
}

/* If s starts a color code, apply it to *color and return its length; else 0. */
static int parse_sgr(const char *s, uint32_t base, uint32_t *color)
{
    if (s[0] != '\x1b' || s[1] != '[')
        return 0;
    int i = 2, n = 0;
    for (;; i++)
    {
        char c = s[i];
        if (c >= '0' && c <= '9')
            n = n * 10 + (c - '0');
        else if (c == ';' || c == 'm')
        {
            if (n == 0 || n == 39)
                *color = base;
            else if ((n >= 30 && n <= 37) || (n >= 90 && n <= 97))
                *color = gui_palette(n);
            n = 0;
            if (c == 'm')
                return i + 1;
        }
        else
            return c ? i + 1 : i; /* malformed: skip what was read */
    }
}

int gui_text_width(const char *str)
{
    int w = 0;
    uint32_t dummy;
    while (*str)
    {
        int k = parse_sgr(str, 0, &dummy);
        if (k)
        {
            str += k;
            continue;
        }
        w += GUI_FONT_W;
        str++;
    }
    return w;
}

void gui_draw_string(const char *str, int x, int y, uint32_t color_code)
{
    uint32_t color = color_code;
    while (*str)
    {
        int k = parse_sgr(str, color_code, &color);
        if (k)
        {
            str += k;
            continue;
        }
        gui_draw_char(*str, x, y, color);
        x += GUI_FONT_W;
        str++;
    }
}

void gui_draw_string_align_right(const char *str, int x, int y, uint32_t color_code)
{
    gui_draw_string(str, x - gui_text_width(str), y, color_code);
}
