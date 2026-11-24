#include "sb.h"
#include "engine.h"

void sb_init(sb_t *s, char *buf, uint32_t cap)
{
    s->buf = buf;
    s->cap = cap;
    s->len = 0;
    if (cap)
        buf[0] = 0;
}

void sb_putc(sb_t *s, char c)
{
    if (s->len + 1 >= s->cap)
        return;
    s->buf[s->len++] = c;
    s->buf[s->len] = 0;
}

void sb_puts(sb_t *s, const char *str)
{
    while (*str)
        sb_putc(s, *str++);
}

void sb_putu(sb_t *s, uint32_t v)
{
    char tmp[11];
    int n = 0;
    do
    {
        tmp[n++] = '0' + v % 10;
        v /= 10;
    } while (v);
    while (n)
        sb_putc(s, tmp[--n]);
}

void sb_cue(sb_t *s, uint32_t cue_number)
{
    char tmp[16];
    cue_format(cue_number, tmp);
    sb_puts(s, tmp);
}

void sb_secs(sb_t *s, uint32_t ms)
{
    sb_putu(s, ms / 1000);
    uint32_t frac = ms % 1000;
    if (!frac)
        return;
    sb_putc(s, '.');
    char d[3] = {'0' + frac / 100, '0' + (frac / 10) % 10, '0' + frac % 10};
    int n = 3;
    while (n > 1 && d[n - 1] == '0')
        n--;
    for (int i = 0; i < n; i++)
        sb_putc(s, d[i]);
}
