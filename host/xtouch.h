#ifndef XTOUCH_H
#define XTOUCH_H
#include <stdint.h>

typedef struct
{
    int fd;            /* -1 = not open */
    uint8_t connected; /* set on each (re)open; the caller clears it after resyncing */
    uint32_t retry_ms;
    char path[64];
} xtouch_t;

/* Opens the device when it appears (checks every 2 s). */
void xtouch_poll(xtouch_t *x, uint32_t now_ms);
/* Bytes available now (0 if none or not open; closes it if it went away). */
int xtouch_read(xtouch_t *x, uint8_t *buf, int cap);
void xtouch_write(xtouch_t *x, const uint8_t *buf, uint32_t len);

#endif
