#ifndef SURFACE_H
#define SURFACE_H
/*
 * Control surface: a Behringer X-Touch (or any Mackie Control unit) in MC
 * mode, mapped onto the show (CMD.md section 8). Platform independent: the
 * platform feeds the MIDI bytes it reads and sends the bytes this produces
 * (host: /dev/snd/midiC*D0; Pi: USB-MIDI packets, later).
 *
 * The surface never changes the engine itself. It asks through io:
 *   op()   a live operation (engine.h LO_*): applied to the local engine
 *          offline, or sent as LM_OP (and applied to the mirror) connected;
 *   line() a command line to run as an immediate one (Next, Prev, Bump, Update).
 * It reads the engine (the mirror, when connected) for feedback: motor
 * faders, button LEDs, the scribble strips, the cue number display.
 */
#include "engine.h"

#define SURF_STRIPS 8
#define SURF_PERIOD_MS 30 /* feedback rate */
#define SURF_MUTES 32

typedef struct
{
    void (*op)(void *ctx, const uint8_t *op, uint32_t len);
    void (*line)(void *ctx, const char *line);
    void (*midi)(void *ctx, const uint8_t *bytes, uint32_t len);
    void *ctx;
} surface_io_t;

typedef struct
{
    surface_io_t io;

    /* MIDI input parser */
    uint8_t status, n_data, data[2], in_sysex;

    /* mapping */
    uint8_t sel_mode;  /* faders follow the selection (Global View) instead of banks */
    uint16_t bank;     /* bank mode: strip i is channel bank + i + 1 */
    uint16_t sel_off;  /* selection mode: strip i is the (sel_off + i)-th selected channel */
    uint8_t flip;      /* the master crossfades backwards */
    uint8_t scrub;     /* the jog wheel moves tilt instead of pan */
    uint8_t shift;
    uint16_t touch;    /* bit i: fader i is held (8 = master) */
    uint8_t xf_done;   /* the crossfade completed under the hand: ignore the master until released */
    struct
    {
        uint16_t chan;
        uint8_t level;
    } mute[SURF_MUTES]; /* muted channels and their level before */

    /* what the device shows now, to send only changes */
    uint8_t synced; /* 0: send everything */
    int32_t fader_sent[SURF_STRIPS + 1];
    uint8_t led_sent[128];
    char lcd_sent[SURF_STRIPS * 14];
    uint8_t color_sent[SURF_STRIPS];
    char seg_sent[12];
    uint32_t next_ms;
} surface_t;

void surface_init(surface_t *s, surface_io_t io);
/* Bytes read from the device. `e` is the engine the surface looks at. */
void surface_midi_in(surface_t *s, show_engine_t *e, const uint8_t *bytes, uint32_t n);
/* Call often: sends feedback every SURF_PERIOD_MS. */
void surface_poll(surface_t *s, show_engine_t *e, uint32_t now_ms);
/* The device (re)connected: send everything again. */
void surface_resync(surface_t *s);
/* The channel strip i shows, 0 = none. */
uint32_t surface_strip_chan(const surface_t *s, const show_engine_t *e, uint32_t i);

/* Mackie Control note numbers used (X-Touch labels) */
#define MC_REC 0x00
#define MC_SOLO 0x08
#define MC_MUTE 0x10
#define MC_SELECT 0x18
#define MC_BANK_LEFT 0x2e
#define MC_BANK_RIGHT 0x2f
#define MC_CHAN_LEFT 0x30
#define MC_CHAN_RIGHT 0x31
#define MC_FLIP 0x32
#define MC_GLOBAL 0x33
#define MC_SHIFT 0x46
#define MC_REWIND 0x5b
#define MC_FFWD 0x5c
#define MC_STOP 0x5d
#define MC_PLAY 0x5e
#define MC_RECORD 0x5f
#define MC_CLICK 0x59 /* tap tempo */
#define MC_F1 0x36    /* the hit (HIT_LINE) */
#define MC_SCRUB 0x65
#define MC_TOUCH 0x68 /* 0x68 + fader, 0x70 = master */
#define MC_JOG_CC 0x3c

#endif
