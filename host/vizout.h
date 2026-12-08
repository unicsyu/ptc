#ifndef VIZOUT_H
#define VIZOUT_H
#include <stdint.h>
#include "engine.h"

/* Sends the output to the stage preview (viz/ptcviz) as Art-Net, plus the
 * patch (viz/vizproto.h). Target: 127.0.0.1:6454, or $PTC_ARTNET=host[:port]
 * ("off" disables). Call every frame: it sends only on change, and once a
 * second anyway. */
void vizout_poll(const show_engine_t *e, uint32_t now_ms);

#endif
