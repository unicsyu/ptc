/*
 * Art-Net + patch output for the stage preview (viz/ptcviz, viz/vizproto.h).
 */
#include <arpa/inet.h>
#include <netdb.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "vizout.h"
#include "../viz/vizproto.h"

#define MAX_DST 4
static int sock = -2; /* -2 = not set up yet, -1 = off */
static struct sockaddr_in dst[MAX_DST];
static int n_dst;
static uint8_t last_dmx[DMX_UNIVERSE];
static uint32_t dmx_ms, patch_ms, gen, last_hash;
static uint8_t seq;

static void add_dst(char *spec)
{
    char *colon = strchr(spec, ':');
    int port = VIZ_PORT;
    if (colon)
    {
        *colon = 0;
        port = atoi(colon + 1);
    }
    if (n_dst == MAX_DST)
        return;
    struct sockaddr_in *d = &dst[n_dst];
    memset(d, 0, sizeof(*d));
    d->sin_family = AF_INET;
    d->sin_port = htons((uint16_t)port);
    if (inet_pton(AF_INET, spec, &d->sin_addr) != 1)
    {
        struct hostent *h = gethostbyname(spec);
        if (!h)
        {
            printf("[host] art-net: unknown host %s\n", spec);
            return;
        }
        memcpy(&d->sin_addr, h->h_addr_list[0], 4);
    }
    printf("[host] art-net output to %s:%d\n", spec, port);
    n_dst++;
}

/* $PTC_ARTNET: "off", or targets separated by commas. The default feeds both
 * previews: viz/ptcviz (6454) and the Blender one (6455). */
static void setup(void)
{
    sock = -1;
    const char *env = getenv("PTC_ARTNET");
    char list[256];
    snprintf(list, sizeof(list), "%s", env && *env ? env : "127.0.0.1:6454,127.0.0.1:6455");
    if (!strcmp(list, "off"))
        return;
    for (char *t = strtok(list, ", "); t; t = strtok(0, ", "))
        add_dst(t);
    if (!n_dst)
        return;
    sock = socket(AF_INET, SOCK_DGRAM, 0);
    if (sock < 0)
        return;
    int one = 1;
    setsockopt(sock, SOL_SOCKET, SO_BROADCAST, &one, sizeof(one)); /* x.x.x.255 targets */
}

static void send_buf(const uint8_t *b, uint32_t n)
{
    for (int i = 0; i < n_dst; i++) /* nobody listening is fine */
        sendto(sock, b, n, 0, (struct sockaddr *)&dst[i], sizeof(dst[i]));
}

static void send_dmx(const show_engine_t *e)
{
    uint8_t p[18 + DMX_UNIVERSE];
    memcpy(p, "Art-Net", 8);
    p[8] = 0x00, p[9] = 0x50; /* OpDmx, little endian */
    p[10] = 0, p[11] = 14;    /* protocol version */
    p[12] = ++seq ? seq : ++seq;
    p[13] = 0;                /* physical */
    p[14] = 0, p[15] = 0;     /* universe 0 */
    p[16] = DMX_UNIVERSE >> 8, p[17] = DMX_UNIVERSE & 0xff;
    memcpy(p + 18, e->dmx + 1, DMX_UNIVERSE);
    send_buf(p, sizeof(p));
}

static uint32_t put16(uint8_t *p, uint32_t n, uint16_t v)
{
    p[n] = (uint8_t)v, p[n + 1] = (uint8_t)(v >> 8);
    return n + 2;
}

/* One fixture's record; returns its length. */
static uint32_t record(const show_engine_t *e, uint16_t c, uint8_t *p)
{
    const device_t *d = e->chan[c];
    const fixture_type_t *t = engine_dev_type(e, d);
    uint32_t n = 0;
    n = put16(p, n, c);
    n = put16(p, n, d->address);
    n = put16(p, n, t ? t->chan_count : 0);
    for (int i = 0; i < VIZ_PROPS; i++)
        n = put16(p, n, t && i < PROP_COUNT ? t->offset[i] : 0);
    n = put16(p, n, t ? t->pan_range : 0);
    n = put16(p, n, t ? t->tilt_range : 0);
    n = put16(p, n, t ? t->wheel_offset : 0);
    uint8_t nw = t && t->wheel_offset ? t->n_wheel : 0;
    p[n++] = nw;
    for (int i = 0; i < nw; i++)
    {
        p[n++] = t->wheel[i].dmx;
        p[n++] = t->wheel[i].r;
        p[n++] = t->wheel[i].g;
        p[n++] = t->wheel[i].b;
    }
    return n;
}

static uint32_t fnv(uint32_t h, const uint8_t *p, uint32_t n)
{
    while (n--)
        h = (h ^ *p++) * 16777619u;
    return h;
}

static void send_patch(const show_engine_t *e, int force)
{
    /* the whole patch, then the parts it splits into */
    static uint8_t all[(MAX_CHAN + 1) * VIZ_REC_MAX];
    static uint32_t start[MAX_CHAN + 2];
    uint32_t len = 0, count = 0;
    for (uint16_t c = 1; c <= MAX_CHAN; c++)
        if (e->chan[c])
        {
            start[count++] = len;
            len += record(e, c, all + len);
        }
    start[count] = len;
    uint32_t h = fnv(2166136261u, all, len);
    if (h != last_hash)
        gen++, last_hash = h;
    else if (!force)
        return;

    uint32_t parts = 1, used = 0;
    for (uint32_t i = 0; i < count; i++)
    {
        uint32_t rl = start[i + 1] - start[i];
        if (used + rl > VIZ_PART_MAX - VIZ_HDR)
            parts++, used = 0;
        used += rl;
    }
    uint8_t p[VIZ_PART_MAX];
    uint32_t i = 0;
    for (uint32_t part = 0; part < parts; part++)
    {
        uint32_t n = 0, first = i;
        memcpy(p, VIZ_MAGIC, 8);
        p[8] = VIZ_VERSION;
        p[9] = (uint8_t)gen, p[10] = (uint8_t)(gen >> 8), p[11] = (uint8_t)(gen >> 16), p[12] = (uint8_t)(gen >> 24);
        p[13] = (uint8_t)part, p[14] = (uint8_t)parts;
        n = VIZ_HDR;
        while (i < count && n + (start[i + 1] - start[i]) <= VIZ_PART_MAX)
        {
            memcpy(p + n, all + start[i], start[i + 1] - start[i]);
            n += start[i + 1] - start[i];
            i++;
        }
        put16(p, 15, (uint16_t)(i - first));
        send_buf(p, n);
    }
}

void vizout_poll(const show_engine_t *e, uint32_t now_ms)
{
    if (sock == -2)
        setup();
    if (sock < 0)
        return;
    int changed = memcmp(last_dmx, e->dmx + 1, DMX_UNIVERSE) != 0;
    if (changed || (int32_t)(now_ms - dmx_ms) >= 1000)
    {
        memcpy(last_dmx, e->dmx + 1, DMX_UNIVERSE);
        dmx_ms = now_ms;
        send_dmx(e);
    }
    int force = (int32_t)(now_ms - patch_ms) >= 1000;
    if (force)
        patch_ms = now_ms;
    send_patch(e, force);
}
