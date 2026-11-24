#ifndef HOSTLINK_H
#define HOSTLINK_H
/*
 * Pi glue for the host link: the PL011 driver (lib/src/pl011.c) underneath,
 * the protocol (engine/src/link.c) on top, and printk redirected into LOG
 * frames. Call hostlink_init() once, then hostlink_poll() every loop.
 */
#include "engine.h"

#define HOSTLINK_BAUD 1152000

void hostlink_init(show_engine_t *e, uint32_t dmx_hz);
void hostlink_poll(uint32_t now_ms);

#endif
