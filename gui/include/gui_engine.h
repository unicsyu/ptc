#ifndef GUI_ENGINE_H
#define GUI_ENGINE_H
#include <stdint.h>
#include "engine.h"
#include "cmdline.h"
#include "gui_renderers.h"
/* Minimal state view. The full EOS-style tabs (Live / Cue List / Patch /
 * DMX Output) replace this in the UI step. */
void gui_render_engine_state(show_engine_t *engine, cmdline_t *cl);
#endif
