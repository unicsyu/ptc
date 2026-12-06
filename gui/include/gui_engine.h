#ifndef GUI_ENGINE_H
#define GUI_ENGINE_H
/*
 * The console UI (CMD.md section 6): a tab strip, a status bar, the tab
 * content and the command area, drawn from a show_engine_t and a cmdline_t.
 * Platform independent; the platform feeds it the keys that cmdline_key()
 * returns as CLA_KEY and fills in the link status.
 */
#include <stdint.h>
#include "engine.h"
#include "cmdline.h"
#include "gui_renderers.h"

typedef enum
{
    TAB_LIVE,
    TAB_CUES,
    TAB_PATCH,
    TAB_DMX,
    TAB_COUNT
} gui_tab_t;

typedef enum
{
    PV_CHANNELS,
    PV_TYPES,
    PV_EFFECTS,
    PV_COUNT
} gui_patch_view_t;

typedef enum
{
    LINK_OFFLINE,   /* no Pi: commands run on the local engine (F20) */
    LINK_BOOTING,   /* F12 pressed, bootloader running */
    LINK_SYNCING,   /* connected, waiting for the first full state */
    LINK_ONLINE,
} gui_link_state_t;

typedef struct
{
    gui_link_state_t state;
    uint32_t pi_uptime_ms; /* 0 = unknown */
    uint32_t dmx_hz;       /* 0 = unknown */
    const char *detail;    /* e.g. the tty name; may be NULL */
} gui_link_t;

typedef struct
{
    gui_tab_t tab;
    uint8_t patch_view;   /* Patch tab sub-view: PV_CHANNELS, PV_TYPES, PV_EFFECTS */
    uint8_t debug_keys;   /* F10: show the raw key bytes under the command line */
    int32_t scroll[TAB_COUNT + PV_COUNT - 1]; /* first visible row; patch sub-views after TAB_COUNT */
    int32_t page_rows;    /* rows visible in the current tab at the last render */
    gui_link_t link;
    const char *modal; /* when set, a centered prompt box ('\n' separates lines) */
} gui_t;

void gui_init(gui_t *g);

/* Handle a non-command-line key (tabs, scrolling, debug toggle).
 * Returns 1 if used, 0 if the platform should handle it (e.g. F12). */
int gui_key(gui_t *g, int key);

void gui_render(gui_t *g, show_engine_t *e, cmdline_t *cl);

#endif
