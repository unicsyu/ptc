#ifndef WIRE_H
#define WIRE_H
/*
 * Explicit little-endian serialization of the persistent show state (F30).
 * Used for save files and the STATE message. Running fades are carried
 * relative to the sender's clock (elapsed / remaining ms) and rebuilt against
 * the receiver's e->now_ms, so the host mirror animates them without any
 * clock sync.
 *
 * Layout (all integers little-endian):
 *   "PTCS" u16 format  u32 version  u32 current_cue
 *   u16 n_types   { u16 id u8 n_defaults u16 chan_count u16 offset[PROP_COUNT]
 *                   u16 pan_range u16 tilt_range { u16 off u8 val }*n_defaults
 *                   u16 wheel_offset u8 n_wheel { u8 dmx u8 r u8 g u8 b }*n_wheel }
 *   u16 n_chans   { u16 chan u16 type u16 address u8 val[PROP_COUNT] u8 manual u8 fading
 *                   { u8 start u8 target u32 elapsed_ms u32 remaining_ms } per fading prop }
 *   u16 n_sel     { u16 chan }
 *   u32 n_cues    { u32 number u32 time_ms u32 n_vals { u16 chan u8 prop u8 value }
 *                   u16 n_fx { u8 slot u16 n u16 chan[n] f64 params[8] } }      (format 4)
 * format 4 (effects, FX.md):
 *   u8 fx_manual
 *   u8 n_defs     { u8 slot u8 file_len file[file_len] u16 src_len src[src_len] }
 *   u16 n_inst    { u8 slot u8 flags(1 stopping, 2 failed) u16 n u16 chan[n]
 *                   f64 params[8] f64 p_from[8] u32 p_elapsed u32 p_remaining
 *                   u32 start_elapsed u16 lvl_from u16 lvl_to u32 lvl_elapsed u32 lvl_remaining }
 *   u8 msg_len msg[msg_len]   (the last effect error, for the screen)
 * format 5 (control surfaces):
 *   u8 blackout  u8 xf_active  u8 xf_dir  u16 xf_pos  u32 xf_elapsed  u32 xf_from_cue
 *   (the crossfade's fades are ordinary fades of XF_SPAN_MS that start xf_elapsed ago)
 *   f64 = the IEEE-754 bits as two u32, low word first. Times are relative to
 *   the sender's clock, like fades. Scripts are compiled again on receive.
 */
#include "engine.h"

#define WIRE_FORMAT 6 /* 2 (no wheel table), 3 (no effects), 4 (no blackout) and 5 (no tempo) are still read */

typedef struct
{
    uint8_t *buf; // NULL = only count bytes
    uint32_t cap;
    uint32_t len;
    int err;
} wbuf_t;

typedef struct
{
    const uint8_t *buf;
    uint32_t len;
    uint32_t pos;
    int err;
} rbuf_t;

void w_u8(wbuf_t *w, uint8_t v);
void w_u16(wbuf_t *w, uint16_t v);
void w_u32(wbuf_t *w, uint32_t v);
void w_bytes(wbuf_t *w, const void *p, uint32_t n);
uint8_t r_u8(rbuf_t *r);
uint16_t r_u16(rbuf_t *r);
uint32_t r_u32(rbuf_t *r);
void r_bytes(rbuf_t *r, void *p, uint32_t n);

/* Returns bytes written, or -1 if cap is too small. buf == NULL returns the size needed. */
int engine_serialize(const show_engine_t *e, uint8_t *buf, uint32_t cap);
/* Replaces e's contents (keeps e->now_ms, the base for fades). Returns 0, or -1
 * on malformed input (e is then reset). */
int engine_deserialize(show_engine_t *e, const uint8_t *buf, uint32_t len);

#endif
