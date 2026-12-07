/*
 * The X-Touch on Linux: finds it in /proc/asound/cards, opens its raw MIDI
 * device (/dev/snd/midiC<card>D0, the X-TOUCH_INT port) and retries every
 * 2 s while it is missing or after it is unplugged. $PTC_MIDI names a device
 * instead (e.g. another Mackie Control unit). No ALSA library needed.
 */
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "/usr/include/errno.h"

#include "xtouch.h"

static int find_device(char *path, size_t n)
{
    const char *env = getenv("PTC_MIDI");
    if (env && *env)
    {
        snprintf(path, n, "%s", env);
        return 0;
    }
    FILE *f = fopen("/proc/asound/cards", "r");
    if (!f)
        return -1;
    char line[256];
    int card = -1;
    while (fgets(line, sizeof(line), f))
        if (strstr(line, "X-Touch") || strstr(line, "XTouch"))
        {
            card = atoi(line);
            break;
        }
    fclose(f);
    if (card < 0)
        return -1;
    snprintf(path, n, "/dev/snd/midiC%dD0", card);
    return 0;
}

void xtouch_poll(xtouch_t *x, uint32_t now_ms)
{
    if (x->fd >= 0 || (int32_t)(now_ms - x->retry_ms) < 0)
        return;
    x->retry_ms = now_ms + 2000;
    if (find_device(x->path, sizeof(x->path)) < 0)
        return;
    x->fd = open(x->path, O_RDWR | O_NONBLOCK);
    if (x->fd >= 0)
    {
        printf("[host] control surface: %s\n", x->path);
        x->connected = 1;
    }
}

int xtouch_read(xtouch_t *x, uint8_t *buf, int cap)
{
    if (x->fd < 0)
        return 0;
    int n = (int)read(x->fd, buf, (size_t)cap);
    if (n > 0)
        return n;
    if (n == 0 || (errno != EAGAIN && errno != EWOULDBLOCK))
    {
        printf("[host] control surface gone (%s)\n", x->path);
        close(x->fd);
        x->fd = -1;
    }
    return 0;
}

void xtouch_write(xtouch_t *x, const uint8_t *buf, uint32_t len)
{
    while (x->fd >= 0 && len)
    {
        ssize_t n = write(x->fd, buf, len);
        if (n < 0)
        {
            if (errno == EAGAIN)
            {
                usleep(1000); /* the device's buffer is full: it drains at USB speed */
                continue;
            }
            close(x->fd);
            x->fd = -1;
            return;
        }
        buf += n;
        len -= (uint32_t)n;
    }
}
