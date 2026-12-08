#ifndef VIZOUT_H
#define VIZOUT_H
#include <stdint.h>
#include "engine.h"

/* Sends the output to the stage previews as Art-Net, plus the patch
 * (viz/vizproto.h). Targets: 127.0.0.1:6454 (viz/ptcviz) and 127.0.0.1:6455
 * (viz/blender), or $PTC_ARTNET=host[:port][,host[:port]...] ("off" disables).
 * Call every frame: it sends only on change, and once a second anyway. */
void vizout_poll(const show_engine_t *e, uint32_t now_ms);

#endif
