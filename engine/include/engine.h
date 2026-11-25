#ifndef ENGINE_H
#define ENGINE_H
/*
 * Show engine: the whole show state, compiled for both host and Pi.
 * See CMD.md for the user-facing model and DESIGN_QA.md for the reasoning.
 *
 *  - Channels are logical numbers 1..MAX_CHAN, looked up through chan[].
 *  - A fixture stores only {type, address} plus its live values; its DMX map
 *    comes from types[type] (the type is the source of truth, E9).
 *  - Cues are absolute snapshots of (chan, prop, value) triples, kept in a list
 *    sorted by cue number. They reference channels, never DMX addresses.
 *  - Fades live in per-device, per-property slots (no allocation in the tick).
 *  - Values are stored 0..255 for every property.
 */
#include "libshim.h"
#include "linkedlist.h"

#define MAX_CHAN 999
#define MAX_TYPE 32
#define DMX_UNIVERSE 512
#define MAX_DEFAULTS 16
#define MAX_WHEEL 16 /* color wheel entries per type */

#define DEFAULT_CUE_TIME_MS 3000
#define DEFAULT_PAN_RANGE 540
#define DEFAULT_TILT_RANGE 270

#define CUE_NONE 0u
#define CUE_MAKE(x, y, z) ((uint32_t)(x) * 1000000u + (uint32_t)(y) * 1000u + (uint32_t)(z))

typedef enum
{
    P_DIM = 0,
    P_RED,
    P_GREEN,
    P_BLUE,
    P_WHITE,
    P_PAN,
    P_TILT,
    P_FOCUS,
    PROP_COUNT
} prop_t;

typedef struct
{
    uint16_t offset; // 1-based within the fixture
    uint8_t value;   // raw DMX
} type_default_t;

/* One color-wheel position: the DMX value that selects it and roughly what it
 * looks like (0-255 per component). */
typedef struct
{
    uint8_t dmx;
    uint8_t r, g, b;
} wheel_slot_t;

typedef struct
{
    uint8_t defined;
    uint16_t chan_count;         // 0 = not set yet; required before patching
    uint16_t offset[PROP_COUNT]; // 1-based within the fixture, 0 = unmapped
    uint16_t pan_range;          // degrees
    uint16_t tilt_range;         // degrees
    uint8_t n_defaults;
    type_default_t defaults[MAX_DEFAULTS];
    /* Color wheel: a fixture without RGB channels still takes Color. Its
     * R/G/B/W values pick the nearest wheel entry at output time. */
    uint16_t wheel_offset; // 1-based slot of the wheel channel, 0 = none
    uint8_t n_wheel;
    wheel_slot_t wheel[MAX_WHEEL];
} fixture_type_t;

typedef struct
{
    uint8_t start;
    uint8_t target;
    uint32_t start_ms;
    uint32_t end_ms;
} fade_t;

typedef struct
{
    uint16_t type;
    uint16_t address; // DMX start address, 1-based
    uint8_t val[PROP_COUNT];
    uint8_t manual; // bitmask of props set by hand since the last cue
    uint8_t fading; // bitmask of props with an active fade
    fade_t fade[PROP_COUNT];
} device_t;

typedef struct
{
    uint16_t chan;
    uint8_t prop;
    uint8_t value;
} cue_val_t;

typedef struct
{
    uint32_t number;
    uint32_t time_ms;
    uint32_t n_vals;
    cue_val_t *vals; // sorted by (chan, prop)
    struct list_head list;
} cue_t;

typedef struct show_engine
{
    fixture_type_t types[MAX_TYPE + 1]; // index 0 unused
    device_t *chan[MAX_CHAN + 1];       // index 0 unused, NULL = unpatched
    struct list_head cues;              // cue_t, sorted by number
    uint32_t current_cue;               // CUE_NONE = none
    uint16_t sel[MAX_CHAN];             // selection, in the order written
    uint16_t sel_n;
    uint32_t now_ms;  // time of the last tick
    uint32_t version; // bumped on every executed command
    uint8_t dmx[DMX_UNIVERSE + 1]; // [0] is the start code, always 0
} show_engine_t;

/* lifecycle */
void engine_init(show_engine_t *e);
void engine_reset(show_engine_t *e); // free everything, back to engine_init state
void engine_tick(show_engine_t *e, uint32_t now_ms);

/* queries */
const fixture_type_t *engine_dev_type(const show_engine_t *e, const device_t *d); // NULL if type undefined
int engine_has_prop(const fixture_type_t *t, prop_t p);
cue_t *engine_find_cue(show_engine_t *e, uint32_t number);
cue_t *engine_next_cue(show_engine_t *e, uint32_t number); // first cue > number
cue_t *engine_prev_cue(show_engine_t *e, uint32_t number); // last cue < number
uint32_t engine_cue_count(show_engine_t *e);
int engine_is_modified(const show_engine_t *e); // any manual value set
int engine_is_selected(const show_engine_t *e, uint32_t chan);
uint8_t engine_target(const device_t *d, prop_t p); // fade target if fading, else value
int engine_has_wheel(const fixture_type_t *t);
/* Wheel entry for the device's color (fade targets, so the wheel moves once
 * at the start of a fade instead of passing through colors). -1 if none. */
int engine_wheel_pick(const fixture_type_t *t, const device_t *d);

/* mutators (validation is done by cmd.c; these assume valid input) */
void engine_set_selection(show_engine_t *e, const uint16_t *chans, uint32_t n);
void engine_set_prop(show_engine_t *e, uint32_t chan, prop_t p, uint8_t value, uint32_t time_ms, int manual);
int engine_record(show_engine_t *e, uint32_t number, uint32_t time_ms);
int engine_update(show_engine_t *e, uint32_t number); // re-snapshot, keep time
void engine_goto(show_engine_t *e, cue_t *cue, uint32_t time_ms);
void engine_move_cue(show_engine_t *e, uint32_t from, uint32_t to); // `to` is overwritten
void engine_delete_cue(show_engine_t *e, uint32_t number);
int engine_copy_cue(show_engine_t *e, uint32_t from, uint32_t to); // `to` is overwritten; -1 on OOM
int engine_patch(show_engine_t *e, uint32_t chan, uint32_t type, uint32_t address);
void engine_unpatch(show_engine_t *e, uint32_t chan);

/* cue number formatting: "1", "1.5", "1.5.3" */
void cue_format(uint32_t number, char *out); // out >= 12 bytes

#endif
