#ifndef LINK_H
#define LINK_H
/*
 * Host <-> Pi protocol (CMD.md section 7, DESIGN_QA C3-C11, F19, F20).
 * Platform independent: both endpoints live here so the whole exchange can be
 * tested on the host (tests/linktest.c). The platforms only move bytes.
 *
 * Frame:  'P' 'T' | u8 type | u8 seq | u16 len | payload[len] | u32 crc32
 *         crc32 covers type..payload. Little-endian. Bad frames are dropped
 *         and counted (C9: no retransmission).
 */
#include "engine.h"
#include "cmd.h"

#define LINK_MAX_PAYLOAD 1100
#define LINK_FRAME_OVERHEAD 10
#define LINK_MAX_FRAME (LINK_MAX_PAYLOAD + LINK_FRAME_OVERHEAD)
#define LINK_STATE_CHUNK 1024

#define LINK_LIVE_PERIOD_MS 100   /* C8: ~10 Hz */
#define LINK_STATE_PERIOD_MS 5000 /* C7: full state on an interval */

typedef enum
{
    /* host -> Pi */
    LM_CMD = 0x01,       /* u8 flags, key bytes */
    LM_PING = 0x02,      /* (empty) */
    LM_STATE_REQ = 0x03, /* (empty) */
    LM_UPLOAD = 0x04,    /* u32 total, u32 offset, bytes: replaces the Pi's show (F20) */
    LM_FXDEF = 0x05,     /* u32 total, u32 offset, bytes of { u8 slot u8 file_len file script }:
                            Load Effect (the host reads fx/, the Pi compiles); one RESULT */
    LM_OP = 0x06,        /* a live operation (engine.h LO_*), from a control surface; no RESULT */
    /* Pi -> host */
    LM_RESULT = 0x81, /* u8 status, u32 version, msg */
    LM_STATE = 0x82,  /* u32 version, u32 total, u32 offset, bytes (wire.h format) */
    LM_LIVE = 0x83,   /* u32 version, u32 current_cue, u16 n, dmx[1..n] */
    LM_LOG = 0x84,    /* text */
    LM_PONG = 0x85,   /* u32 uptime_ms, u32 dmx_hz, u32 version */
} link_msg_t;

#define LINK_CMD_CONFIRMED 0x01
#define LINK_CMD_IMMEDIATE 0x02

/* ---- framing ---- */

typedef struct
{
    uint8_t type, seq;
    uint16_t len;
    const uint8_t *payload; /* valid until the next byte is fed */
} link_frame_t;

typedef struct
{
    uint32_t state, got, need;
    uint8_t buf[LINK_MAX_FRAME];
    uint32_t bad;     /* CRC errors and oversized frames */
    uint32_t skipped; /* bytes dropped while hunting for the magic */
} link_rx_t;

/* Encode a frame into out (>= len + LINK_FRAME_OVERHEAD). Returns its size. */
uint32_t link_encode(uint8_t *out, uint8_t type, uint8_t seq, const void *payload, uint32_t len);

/* Feed one byte. Returns 1 and fills *f when a good frame completes, -1 when
 * a bad one was dropped, 0 otherwise. */
int link_rx_byte(link_rx_t *rx, uint8_t b, link_frame_t *f);

/* ---- byte transport ----
 * room(): bytes that can be sent now without blocking.
 * send(): queue bytes (only called with len <= room()). */
typedef struct
{
    uint32_t (*room)(void *ctx);
    void (*send)(void *ctx, const uint8_t *buf, uint32_t len);
    void *ctx;
} link_io_t;

/* ---- Pi endpoint ---- */

typedef struct
{
    show_engine_t *e;
    link_io_t io;
    link_rx_t rx;
    uint8_t *state_buf, *upload_buf; /* caller-provided, buf_cap bytes each */
    uint32_t buf_cap;

    /* full state being sent */
    uint8_t state_dirty, state_active;
    uint32_t state_len, state_off, state_version;
    uint32_t next_state_ms, next_live_ms;

    /* result held back until the state it depends on is queued (F19) */
    uint8_t has_result, result_seq, result_status;
    uint32_t result_version;
    char result_msg[CMD_MSG_LEN];

    uint32_t upload_total, upload_got;
    uint32_t fxdef_total, fxdef_got; /* LM_FXDEF being assembled */
    uint32_t dmx_hz, uptime_ms; /* filled by the platform, reported in PONG */
} link_pi_t;

void linkpi_init(link_pi_t *lp, show_engine_t *e, link_io_t io, uint8_t *state_buf, uint8_t *upload_buf,
                 uint32_t buf_cap);
void linkpi_rx(link_pi_t *lp, const uint8_t *bytes, uint32_t n);
void linkpi_poll(link_pi_t *lp, uint32_t now_ms); /* timers, state chunks, held results */
/* Wrap text in LOG frames (C3). Dropped if there is no room. */
void linkpi_log(link_pi_t *lp, const char *text);

/* ---- host endpoint ---- */

typedef struct link_host link_host_t;

typedef struct
{
    void (*result)(link_host_t *lh, uint8_t seq, cmd_status_t status, uint32_t version, const char *msg);
    void (*state)(link_host_t *lh, uint32_t version, const uint8_t *buf, uint32_t len);
    void (*live)(link_host_t *lh, uint32_t version, uint32_t current_cue, const uint8_t *dmx, uint32_t n);
    void (*log)(link_host_t *lh, const char *text, uint32_t len);
    void (*pong)(link_host_t *lh, uint32_t uptime_ms, uint32_t dmx_hz, uint32_t version);
} link_host_cb_t;

struct link_host
{
    link_io_t io;
    link_host_cb_t cb;
    void *user;
    link_rx_t rx;
    uint8_t seq;
    uint8_t *state_buf;
    uint32_t buf_cap, state_total, state_got, state_version;
    uint32_t last_rx_ms;
};

void linkhost_init(link_host_t *lh, link_io_t io, link_host_cb_t cb, void *user, uint8_t *state_buf,
                   uint32_t buf_cap);
void linkhost_rx(link_host_t *lh, const uint8_t *bytes, uint32_t n, uint32_t now_ms);
/* Each returns the frame's seq, or -1 if the transport had no room. */
int linkhost_cmd(link_host_t *lh, const char *line, uint8_t flags);
int linkhost_ping(link_host_t *lh);
int linkhost_state_req(link_host_t *lh);
int linkhost_op(link_host_t *lh, const uint8_t *op, uint32_t len); /* engine_op() on the Pi */
/* Sends the whole show in chunks; the Pi answers with one RESULT for the last
 * chunk's seq (returned). */
int linkhost_upload(link_host_t *lh, const uint8_t *buf, uint32_t len);
/* Sends a command line. Load Effect (E n) is special: the host reads the file
 * through cmd_io.fx_read and sends its text (LM_FXDEF), since the Pi has no
 * fx/ folder. Returns the seq to wait for, -1 if the transport had no room,
 * or -2 with a message in err if the file couldn't be read. */
int linkhost_line(link_host_t *lh, const char *line, uint8_t flags, char *err, uint32_t errsz);

#endif
