#ifndef SB_H
#define SB_H
/* Bounded string builder. Platform independent: the Pi's printf has no
 * width/precision, so formatting the engine needs is done here. */
#include "libshim.h"

typedef struct
{
    char *buf;
    uint32_t cap; // including the terminating NUL
    uint32_t len;
} sb_t;

void sb_init(sb_t *s, char *buf, uint32_t cap);
void sb_putc(sb_t *s, char c);
void sb_puts(sb_t *s, const char *str);
void sb_putu(sb_t *s, uint32_t v);
void sb_cue(sb_t *s, uint32_t cue_number);     // "1.5"
void sb_secs(sb_t *s, uint32_t ms);            // "2.5"
#endif
