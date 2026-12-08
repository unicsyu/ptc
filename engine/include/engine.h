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
 *  - Effects (FX.md, engine/src/fx.c) never change val[]: they compute
 *    fx_val[] on top of it, and the tick sends fx_val where fx_mask is set.
 */
#include "libshim.h"
#include "linkedlist.h"
#include "fxvm.h"

#define MAX_CHAN 999
#define MAX_TYPE 32
#define DMX_UNIVERSE 512
#define MAX_DEFAULTS 16
#define MAX_WHEEL 16 /* color wheel entries per type */

#define DEFAULT_CUE_TIME_MS 3000

#define MAX_FX 32           /* definition slots 1..32 */
#define MAX_FX_INST 64      /* running instances */
#define FX_SRC_MAX 4096     /* bytes of script per definition */
#define FX_FILE_LEN 32
#define FX_PERIOD_MS 30     /* effects are computed every 30 ms (about one DMX frame) */
#define FX_BUDGET 10000     /* Lua instructions per render call */
#define FX_ARENA (256u * 1024u)
#define XF_SPAN_MS 600000u  /* a manual crossfade is a Goto this long, pinned to the fader (engine_xfade) */
#define DEFAULT_BPM_MILLI 120000u /* tempo before any tap: 120 BPM */
#define BPM_MIN_MILLI 30000u
#define BPM_MAX_MILLI 300000u
#define TAP_MAX 8          /* taps averaged for the tempo */
#define TAP_RESET_MS 2000  /* a longer gap starts a new tap sequence */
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
    uint8_t fx_mask;            // props an effect drives (output = fx_val)
    uint8_t fx_val[PROP_COUNT]; // output with effects applied, 0..255
} device_t;

/* An effect definition: slot 1..32 of the show (FX.md §2). */
typedef struct
{
    char *src; // NULL = empty slot
    uint32_t len;
    char file[FX_FILE_LEN]; // e.g. "01-wave.lua", names the chunk in errors
    uint8_t ok;             // compiled on this side; info is valid
    fx_info_t info;
} fx_def_t;

/* A running effect: a definition on channels (FX.md §4). Kept in start
 * order, which is the stacking order (Q4). */
typedef struct
{
    uint8_t slot;     // definition; 0 = unused
    uint8_t stopping; // fading out; removed when the fade ends
    uint8_t failed;   // render errored; output off until the definition is reloaded
    uint16_t n;
    uint16_t *chans;  // in selection order
    fx_fix_t *fix;    // scratch for render, n entries
    double params[FX_MAX_PARAMS]; // target values
    double p_from[FX_MAX_PARAMS]; // values when the parameter fade began
    uint32_t p_start_ms, p_end_ms; // parameter fade (Goto, Time on a running effect)
    uint32_t start_ms; // t = 0
    uint16_t lvl_from, lvl_to; // fade-in/out level, 0..1000
    uint32_t lvl_start_ms, lvl_end_ms;
} fx_inst_t;

typedef struct
{
    uint16_t chan;
    uint8_t prop;
    uint8_t value;
} cue_val_t;

/* An effect recorded in a cue (FX.md §6): which definition, on which
 * channels (in order), with which parameters. */
typedef struct
{
    uint8_t slot;
    uint16_t n;
    uint16_t *chans;
    double params[FX_MAX_PARAMS];
} cue_fx_t;

typedef struct
{
    uint32_t number;
    uint32_t time_ms;
    uint32_t n_vals;
    cue_val_t *vals; // sorted by (chan, prop)
    uint32_t n_fx;
    cue_fx_t *fx; // effects running when recorded, in start order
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

    fx_def_t fx[MAX_FX + 1];      // index 0 unused
    fx_inst_t fxi[MAX_FX_INST];   // running effects, in start order
    uint32_t n_fxi;
    struct fxvm *vm;              // created on the first definition
    uint32_t fx_last_ms;
    uint8_t fx_ran;               // fx_last_ms is valid
    uint8_t fx_manual;            // effects started/stopped by hand since the last cue
    char fx_msg[FX_ERR_LEN];      // last effect error, for the status line
    uint32_t fx_msg_seq;          // bumped with each new message

    uint8_t blackout;             // output: intensity 0 (dim, or R/G/B/W without a dimmer); values untouched
    /* Manual crossfade (master fader): a Goto with XF_SPAN_MS fades whose
     * progress is xf_pos/1000 instead of the clock. Its fades start at xf_start. */
    uint8_t xf_active;
    uint8_t xf_dir;               // 0 = forward (next cue), 1 = back (previous cue)
    uint16_t xf_pos;              // 0..1000
    uint32_t xf_start;
    uint32_t xf_from_cue;         // the current cue before it began

    /* Tempo (tap): beat = (now - beat_origin) * bpm / 60000, read by effects
     * as `beat` and `bpm` (FX.md 3.2). Live state, like blackout. */
    uint32_t bpm_milli;           // beats per minute x 1000
    uint32_t beat_origin;         // engine time of beat 0
    uint8_t n_taps;               // recent taps (this side only, not on the wire)
    uint32_t taps[TAP_MAX];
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

/* Manual crossfade, `pos` 0..1000. The first call with pos > 0 starts a Goto
 * to the next cue (dir 0) or the previous one (dir 1); later calls move it;
 * reaching 1000 completes it. Returns -1 if there is no cue that way. */
int engine_xfade(show_engine_t *e, uint32_t dir, uint32_t pos);
/* Pin the crossfade's fades to xf_pos at now (the tick calls it; so does
 * deserialize). */
void engine_xf_anchor(show_engine_t *e);
/* Stop a crossfade where it is (a Goto interrupts it). */
void engine_xf_freeze(show_engine_t *e);

/* Live operations (control surfaces, engine/src/liveop.c): small binary
 * records applied to the engine on the Pi (LM_OP) and to the host's mirror.
 * Returns 0, or -1 if malformed. */
enum
{
    LO_LEVEL = 1, /* u16 chan, u8 value: intensity by hand (manual, like c n a v) */
    LO_SELECT,    /* u16 chan, u8 mode: 0 = only this one, 1 = toggle it in the selection */
    LO_XFADE,     /* u8 dir, u16 pos: engine_xfade */
    LO_BLACKOUT,  /* u8 on */
    LO_NUDGE,     /* u8 prop, i16 delta: add to prop on every selected channel (manual) */
    LO_TAP,       /* (nothing): a tap of the tempo, at the receiver's clock (engine_tap) */
    LO_BPM,       /* u32 bpm x 1000: set the tempo, keeping the beat count (engine_set_bpm) */
};
int engine_op(show_engine_t *e, const uint8_t *op, uint32_t len);

/* Tempo (engine/src/engine.c). Beats since beat_origin, fractional. */
double engine_beat(const show_engine_t *e, uint32_t now_ms);
/* A tap at now: a beat lands here. Two or more taps within TAP_RESET_MS of
 * each other set the tempo from their average; the first tap of a sequence
 * is a downbeat (the beat count snaps to a multiple of 4), later ones snap to
 * the nearest beat, so running effects keep their place. */
void engine_tap(show_engine_t *e, uint32_t now_ms);
/* Set the tempo (clamped), keeping the beat count at now. */
void engine_set_bpm(show_engine_t *e, uint32_t bpm_milli, uint32_t now_ms);

/* effects (engine/src/fx.c, FX.md) */
/* Define slot from source text; on error the slot keeps its old script and
 * -1 is returned with the message in err. */
int engine_fx_define(show_engine_t *e, uint32_t slot, const char *file, const char *src, uint32_t len, char *err,
                     uint32_t errsz);
void engine_fx_clear(show_engine_t *e, uint32_t slot); // empty the slot, stop its effects
/* Like engine_fx_define, but a script that fails to compile is still kept
 * (ok = 0), as when loading a show file. -1 if it didn't compile. */
int engine_fx_store(show_engine_t *e, uint32_t slot, const char *file, const char *src, uint32_t len);
/* An empty instance of slot on n channels at the end of the stack, for
 * wire.c to fill. NULL if full. */
fx_inst_t *engine_fx_append(show_engine_t *e, uint32_t slot, uint32_t n);
/* Start slot on chans (in order). params[k] is used where bit k of `given` is
 * set; the others keep the running instance's value, or the default. -1 if
 * the slot isn't defined. */
int engine_fx_start(show_engine_t *e, uint32_t slot, const uint16_t *chans, uint32_t n, const double *params,
                    uint32_t given, uint32_t fade_ms);
/* Stop slot (0 = every effect) on chans, fading out over fade_ms. */
void engine_fx_stop(show_engine_t *e, uint32_t slot, const uint16_t *chans, uint32_t n, uint32_t fade_ms);
void engine_fx_tick(show_engine_t *e); // called by engine_tick
/* cues: snapshot the running effects into c / play c's effects over time_ms */
int engine_fx_snapshot(show_engine_t *e, cue_t *c);
void engine_fx_goto(show_engine_t *e, const cue_t *c, uint32_t time_ms);
/* Bump: fire c's effects again now, on top of what runs, without touching
 * values or the current cue. Running ones (same definition and channels)
 * restart at t = 0 with the cue's parameters; the others start at once.
 * Returns how many it fired; *added = how many weren't running. */
uint32_t engine_fx_bump(show_engine_t *e, const cue_t *c, uint32_t *added);
void engine_cue_fx_free(cue_t *c);
int engine_cue_fx_copy(cue_t *dst, const cue_t *src); // -1 on OOM, dst unchanged
/* parameters of x at now (mid-fade values) */
void engine_fx_params(const fx_inst_t *x, uint32_t now, double *out);
/* crossfade: move fades that start at `from` (span XF_SPAN_MS) to start at `to` / stop them where they are */
void engine_fx_xf_anchor(show_engine_t *e, uint32_t from, uint32_t to);
void engine_fx_xf_freeze(show_engine_t *e, uint32_t start);
void engine_fx_clear_all(show_engine_t *e); // drop definitions and instances, keep the Lua state
void engine_fx_free(show_engine_t *e); // drop definitions, instances and the Lua state
uint8_t engine_out(const device_t *d, prop_t p); // what goes to DMX: fx value or val

/* cue number formatting: "1", "1.5", "1.5.3" */
void cue_format(uint32_t number, char *out); // out >= 12 bytes

#endif
