/*
 * surftest.c -- the control surface (engine/src/surface.c) and what it drives
 * in the engine: live operations (liveop.c), blackout, the manual crossfade,
 * and their trip through the wire format. MIDI bytes in, engine state and
 * MIDI bytes out; no device needed.
 *
 * Rig: type 1 = dimmer (1 slot), channels 1..12 at 1..12.
 *      type 2 = RGB + pan/tilt, no dimmer (5 slots), channel 20 at 20.
 *      type 3 = dimmer + RGB (4 slots), channel 21 at 30.
 *      cue 1: channel 1 at 0, cue 2: channel 1 at full, channel 21 red.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "engine.h"
#include "surface.h"
#include "wire.h"
#include "keys.h"

static int checks_run, checks_failed;

#define CHECK(cond, ...)                                    \
    do                                                      \
    {                                                       \
        checks_run++;                                       \
        if (!(cond))                                        \
        {                                                   \
            checks_failed++;                                \
            printf("  [FAIL] %s:%d: ", __FILE__, __LINE__); \
            printf(__VA_ARGS__);                            \
            printf("\n");                                   \
        }                                                   \
    } while (0)

static show_engine_t eng;
static show_engine_t *e = &eng;
static surface_t surf;
static uint32_t now = 1000;

static char last_line[64];
static uint8_t out[1 << 16];
static uint32_t out_n;

static void io_op(void *ctx, const uint8_t *op, uint32_t len)
{
    (void)ctx;
    engine_op(e, op, len);
}
static void io_line(void *ctx, const char *line)
{
    (void)ctx;
    snprintf(last_line, sizeof(last_line), "%s", line);
}
static void io_midi(void *ctx, const uint8_t *b, uint32_t n)
{
    (void)ctx;
    if (out_n + n <= sizeof(out))
        memcpy(out + out_n, b, n), out_n += n;
}

static void midi(const uint8_t *b, uint32_t n) { surface_midi_in(&surf, e, b, n); }
static void note(uint8_t n, int down) { midi((uint8_t[]){0x90, n, down ? 0x7f : 0}, 3); }
static void press(uint8_t n) { note(n, 1), note(n, 0); }
static void bend(uint8_t ch, uint32_t v) { midi((uint8_t[]){(uint8_t)(0xe0 | ch), v & 0x7f, v >> 7}, 3); }

static void run(uint32_t ms)
{
    uint32_t end = now + ms;
    while (now < end)
    {
        now += 5;
        engine_tick(e, now);
    }
}

/* the last value sent in a 3-byte message status/d1, -1 if none */
static int32_t last_msg(uint8_t status, int d1)
{
    int32_t v = -1;
    for (uint32_t i = 0; i + 2 < out_n; i++)
        if (out[i] == status && (d1 < 0 || out[i + 1] == d1))
            v = d1 < 0 ? (int32_t)(out[i + 1] | (out[i + 2] << 7)) : out[i + 2];
    return v;
}

static int out_has(const char *text)
{
    uint32_t n = strlen(text);
    for (uint32_t i = 0; i + n <= out_n; i++)
        if (!memcmp(out + i, text, n))
            return 1;
    return 0;
}

static void setup(void)
{
    engine_reset(e);
    fixture_type_t *t = &e->types[1];
    t->defined = 1, t->chan_count = 1, t->offset[P_DIM] = 1;
    t = &e->types[2];
    t->defined = 1, t->chan_count = 5;
    t->offset[P_RED] = 1, t->offset[P_GREEN] = 2, t->offset[P_BLUE] = 3, t->offset[P_PAN] = 4, t->offset[P_TILT] = 5;
    t->pan_range = 540, t->tilt_range = 270;
    t = &e->types[3];
    t->defined = 1, t->chan_count = 4;
    t->offset[P_DIM] = 1, t->offset[P_RED] = 2, t->offset[P_GREEN] = 3, t->offset[P_BLUE] = 4;
    for (uint32_t c = 1; c <= 12; c++)
        engine_patch(e, c, 1, c);
    engine_patch(e, 20, 2, 20);
    engine_patch(e, 21, 3, 30);
    engine_tick(e, now);
    engine_record(e, CUE_MAKE(1, 0, 0), 3000);
    engine_set_prop(e, 1, P_DIM, 255, 0, 1);
    engine_set_prop(e, 21, P_DIM, 255, 0, 1);
    engine_set_prop(e, 21, P_RED, 255, 0, 1);
    engine_record(e, CUE_MAKE(2, 0, 0), 3000);
    engine_goto(e, engine_find_cue(e, CUE_MAKE(1, 0, 0)), 0);
    run(10);
    surface_init(&surf, (surface_io_t){io_op, io_line, io_midi, 0});
    out_n = 0;
}

static void test_faders(void)
{
    printf("faders, touch, motors\n");
    setup();
    bend(1, 8192);
    CHECK(e->chan[2]->val[P_DIM] == 0, "an untouched fader moves nothing (got %u)", e->chan[2]->val[P_DIM]);
    note(MC_TOUCH + 1, 1);
    bend(1, 8190);
    CHECK(e->chan[2]->val[P_DIM] == 128, "touched: half = 128 (got %u)", e->chan[2]->val[P_DIM]);
    CHECK(e->chan[2]->manual & 1, "a fader is a manual value");
    bend(1, 16380);
    CHECK(e->chan[2]->val[P_DIM] == 255, "top = 255 (got %u)", e->chan[2]->val[P_DIM]);
    /* running status: two values in one go */
    midi((uint8_t[]){0xe1, 0x00, 0x00, 0x00, 0x20}, 5);
    CHECK(e->chan[2]->val[P_DIM] == 64, "running status (got %u)", e->chan[2]->val[P_DIM]);

    engine_set_prop(e, 3, P_DIM, 255, 0, 1); /* someone else moves channel 3 */
    surface_poll(&surf, e, now);
    CHECK(last_msg(0xe2, -1) == 16380, "motor 3 follows the channel (got %d)", last_msg(0xe2, -1));
    CHECK(last_msg(0xe1, -1) == -1, "a held fader gets no motor");
    note(MC_TOUCH + 1, 0);
    run(40);
    surface_poll(&surf, e, now);
    CHECK(last_msg(0xe1, -1) == 64 * 16380 / 255, "released: placed again (got %d)", last_msg(0xe1, -1));

    out_n = 0;
    run(40);
    surface_poll(&surf, e, now);
    CHECK(last_msg(0xe2, -1) == -1, "nothing changed, nothing sent");

    /* a channel without a dimmer: the fader does nothing */
    surf.bank = 19;
    note(MC_TOUCH, 1);
    bend(0, 16380);
    CHECK(e->chan[20]->val[P_DIM] == 0 && !(e->chan[20]->manual & 1), "no dimmer, no level");
    note(MC_TOUCH, 0);
}

static void test_buttons(void)
{
    printf("select, mute, banks, selection mode\n");
    setup();
    press(MC_SELECT + 2);
    CHECK(e->sel_n == 1 && e->sel[0] == 3, "Select 3 selects channel 3");
    note(MC_SHIFT, 1);
    press(MC_SELECT + 4);
    press(MC_SELECT + 0);
    note(MC_SHIFT, 0);
    CHECK(e->sel_n == 3 && e->sel[1] == 5 && e->sel[2] == 1, "Shift+Select adds, in order (n %u)", e->sel_n);
    note(MC_SHIFT, 1);
    press(MC_SELECT + 4);
    note(MC_SHIFT, 0);
    CHECK(e->sel_n == 2 && e->sel[0] == 3 && e->sel[1] == 1, "Shift+Select again removes");
    surface_poll(&surf, e, now);
    CHECK(last_msg(0x90, MC_SELECT + 2) == 0x7f && last_msg(0x90, MC_SELECT + 1) == 0, "Select LEDs");

    engine_set_prop(e, 2, P_DIM, 200, 0, 1);
    press(MC_MUTE + 1);
    CHECK(e->chan[2]->val[P_DIM] == 0, "Mute: 0");
    surface_poll(&surf, e, now + 100);
    CHECK(out_has("MUTE"), "the strip says MUTE");
    press(MC_MUTE + 1);
    CHECK(e->chan[2]->val[P_DIM] == 200, "Mute again: back to 200 (got %u)", e->chan[2]->val[P_DIM]);

    press(MC_BANK_RIGHT);
    CHECK(surface_strip_chan(&surf, e, 0) == 9, "Bank right: strip 1 is channel 9");
    press(MC_CHAN_RIGHT);
    CHECK(surface_strip_chan(&surf, e, 0) == 10, "Channel right: by one");
    press(MC_BANK_LEFT);
    press(MC_BANK_LEFT);
    CHECK(surface_strip_chan(&surf, e, 0) == 1, "never before channel 1");

    press(MC_GLOBAL);
    CHECK(surface_strip_chan(&surf, e, 0) == 3 && surface_strip_chan(&surf, e, 1) == 1 &&
              surface_strip_chan(&surf, e, 2) == 0,
          "Global View: the faders are the selection, in order");
    note(MC_TOUCH + 1, 1);
    bend(1, 16380);
    note(MC_TOUCH + 1, 0);
    CHECK(e->chan[1]->val[P_DIM] == 255, "fader 2 = second selected = channel 1");
    press(MC_GLOBAL);
    CHECK(surface_strip_chan(&surf, e, 0) == 1, "and back to banks");
}

static void test_transport(void)
{
    printf("transport, jog, blackout\n");
    setup();
    press(MC_FFWD);
    CHECK(!strcmp(last_line, ">"), "Fast forward = Next (%s)", last_line);
    press(MC_REWIND);
    CHECK(!strcmp(last_line, "<"), "Rewind = Prev");
    press(MC_PLAY);
    CHECK(!strcmp(last_line, "b"), "Play = Bump");
    press(MC_F1);
    CHECK(!strcmp(last_line, "bq99"), "F1 = the hit, Bump Cue 99 (%s)", last_line);
    press(MC_RECORD);
    CHECK(!strcmp(last_line, "uq1"), "Record = Update the current cue (%s)", last_line);

    uint16_t sel[2] = {20, 1};
    engine_set_selection(e, sel, 2);
    midi((uint8_t[]){0xb0, MC_JOG_CC, 0x03}, 3);
    CHECK(e->chan[20]->val[P_PAN] == 3, "jog: pan +3 (got %u)", e->chan[20]->val[P_PAN]);
    midi((uint8_t[]){0xb0, MC_JOG_CC, 0x45}, 3);
    CHECK(e->chan[20]->val[P_PAN] == 0, "jog back: -5, stops at 0 (got %u)", e->chan[20]->val[P_PAN]);
    press(MC_SCRUB);
    midi((uint8_t[]){0xb0, MC_JOG_CC, 0x02}, 3);
    CHECK(e->chan[20]->val[P_TILT] == 2 && e->chan[20]->val[P_PAN] == 0, "Scrub: tilt");
    CHECK(e->chan[1]->val[P_PAN] == 0, "a dimmer has no pan");

    engine_set_prop(e, 2, P_DIM, 200, 0, 1);
    engine_set_prop(e, 20, P_RED, 255, 0, 1);
    run(10);
    press(MC_STOP);
    run(10);
    CHECK(e->blackout, "Stop = blackout");
    CHECK(e->dmx[2] == 0 && e->chan[2]->val[P_DIM] == 200, "blackout: output 0, value kept");
    CHECK(e->dmx[20] == 0, "blackout: color off on a fixture without a dimmer");
    surface_poll(&surf, e, now);
    CHECK(last_msg(0x90, MC_STOP) == 1, "Stop blinks");
    press(MC_STOP);
    run(10);
    CHECK(!e->blackout && e->dmx[2] == 200 && e->dmx[20] == 255, "Stop again: back");
}

static void test_xfade(void)
{
    printf("manual crossfade (master fader)\n");
    setup();
    uint32_t c1 = CUE_MAKE(1, 0, 0), c2 = CUE_MAKE(2, 0, 0);
    bend(8, 8190);
    CHECK(!e->xf_active, "the master needs a hand");
    note(MC_TOUCH + 8, 1);
    bend(8, 8190);
    run(10);
    CHECK(e->xf_active && e->current_cue == c2, "half way: the crossfade to cue 2 runs");
    CHECK(e->chan[1]->val[P_DIM] == 127, "channel 1 is half way (got %u)", e->chan[1]->val[P_DIM]);
    run(5000);
    CHECK(e->chan[1]->val[P_DIM] == 127, "the clock doesn't move it (got %u)", e->chan[1]->val[P_DIM]);
    bend(8, 4095);
    run(10);
    CHECK(e->chan[1]->val[P_DIM] == 63, "back down a quarter (got %u)", e->chan[1]->val[P_DIM]);

    /* the mirror: through the wire, on another clock */
    static uint8_t buf[1 << 16];
    static show_engine_t m;
    engine_init(&m);
    int len = engine_serialize(e, buf, sizeof(buf));
    m.now_ms = now + 777777;
    CHECK(len > 0 && engine_deserialize(&m, buf, (uint32_t)len) == 0, "serialize mid-crossfade");
    engine_tick(&m, m.now_ms + 3000);
    CHECK(m.xf_active && m.xf_pos == 250 && m.chan[1]->val[P_DIM] == 63, "the mirror holds it too (got %u)",
          m.chan[1]->val[P_DIM]);
    engine_op(&m, (uint8_t[]){LO_XFADE, 0, 0xe8, 0x03}, 4);
    engine_tick(&m, m.now_ms + 5);
    CHECK(!m.xf_active && m.chan[1]->val[P_DIM] == 255, "and completes the same way");
    engine_reset(&m);
    engine_fx_free(&m);

    bend(8, 16380);
    run(10);
    CHECK(!e->xf_active && e->chan[1]->val[P_DIM] == 255 && e->chan[21]->val[P_RED] == 255,
          "top: cue 2 reached");
    CHECK(e->current_cue == c2 && !engine_is_modified(e), "cue 2 is current, not modified");
    bend(8, 8190);
    run(10);
    CHECK(!e->xf_active, "after the end, the master waits for a new touch");
    note(MC_TOUCH + 8, 0);
    out_n = 0;
    surface_poll(&surf, e, now + 100);
    CHECK(last_msg(0xe8, -1) == 0, "released: the motor brings it back to 0 (got %d)", last_msg(0xe8, -1));

    /* Flip: backwards */
    press(MC_FLIP);
    note(MC_TOUCH + 8, 1);
    bend(8, 8190);
    run(10);
    CHECK(e->xf_active && e->current_cue == c1 && e->chan[1]->val[P_DIM] == 128,
          "Flip: half way back to cue 1 (got %u)", e->chan[1]->val[P_DIM]);
    note(MC_TOUCH + 8, 0);
    surface_poll(&surf, e, now + 200);
    CHECK(last_msg(0xe8, -1) == 500 * 16380 / 1000, "let go half way: the master stays there");

    /* a Goto takes over where it is */
    engine_goto(e, engine_find_cue(e, c2), 1000);
    CHECK(!e->xf_active, "Goto ends the crossfade");
    run(500);
    CHECK(e->chan[1]->val[P_DIM] > 128 && e->chan[1]->val[P_DIM] < 255, "and fades on from there (%u)",
          e->chan[1]->val[P_DIM]);
    run(600);
    CHECK(e->chan[1]->val[P_DIM] == 255, "to cue 2");

    /* no cue that way: nothing */
    press(MC_FLIP);
    note(MC_TOUCH + 8, 1);
    bend(8, 8190);
    CHECK(!e->xf_active, "no next cue: the master does nothing");
    note(MC_TOUCH + 8, 0);
}

static void test_display(void)
{
    printf("strips, colors, cue display\n");
    setup();
    engine_set_prop(e, 1, P_DIM, 128, 0, 1);
    run(10);
    surface_poll(&surf, e, now);
    CHECK(out_has("   1   ") && out_has("  50%  "), "strip 1: channel 1, 50%%");
    CHECK(last_msg(0xb0, 0x40) == '1', "cue display: 1 (got %d)", last_msg(0xb0, 0x40));
    CHECK(last_msg(0xb0, 0x4a) == '1', "bank display: 1");

    surf.bank = 20; /* strip 1 = channel 21 (red at cue 2), strip 2 = 22 (not patched) */
    engine_goto(e, engine_find_cue(e, CUE_MAKE(2, 0, 0)), 0);
    run(10);
    out_n = 0;
    surface_poll(&surf, e, now + 100);
    int found = 0;
    for (uint32_t i = 0; i + 14 < out_n; i++)
        if (out[i] == 0xf0 && out[i + 5] == 0x72)
            found = out[i + 6] == 1 && out[i + 7] == 0, i = out_n;
    CHECK(found, "colors: channel 21 red, channel 22 off");
    CHECK(last_msg(0xb0, 0x40) == '2', "cue display: 2");
    CHECK(last_msg(0xb0, 0x4a) == '3', "bank display: 3");
}

static void test_tempo(void)
{
    printf("tap tempo (Click), Shift + jog, BPM display, beat LED\n");
    setup();
    for (int k = 0; k < 4; k++)
    {
        press(MC_CLICK);
        run(500);
    }
    CHECK(e->bpm_milli > 118000 && e->bpm_milli < 122000, "Click taps the tempo: %u", e->bpm_milli);
    note(MC_SHIFT, 1);
    midi((uint8_t[]){0xb0, MC_JOG_CC, 0x05}, 3);
    note(MC_SHIFT, 0);
    uint32_t b = e->bpm_milli;
    CHECK(b > 118500 && b < 122500, "Shift + jog: +0.5 BPM (%u)", b);
    engine_set_bpm(e, 128000, now);
    uint16_t sel[1] = {20};
    engine_set_selection(e, sel, 1);
    midi((uint8_t[]){0xb0, MC_JOG_CC, 0x03}, 3);
    CHECK(e->bpm_milli == 128000, "the jog alone leaves the tempo");
    surface_poll(&surf, e, now + 1000);
    CHECK(last_msg(0xb0, 0x49) == '1' && last_msg(0xb0, 0x48) == '2' && last_msg(0xb0, 0x47) == '8',
          "BPM display: 128");
    e->beat_origin = e->now_ms; /* on a beat now: the Click LED is lit */
    out_n = 0;
    surface_poll(&surf, e, now + 2000);
    CHECK(last_msg(0x90, MC_CLICK) == 0x7f, "Click lit on the beat");
    e->beat_origin = e->now_ms - 300; /* past the first quarter at 128 BPM (469 ms) */
    surface_poll(&surf, e, now + 3000);
    CHECK(last_msg(0x90, MC_CLICK) == 0, "Click off between beats");
}

int main(void)
{
    engine_init(e);
    test_faders();
    test_buttons();
    test_transport();
    test_xfade();
    test_display();
    test_tempo();
    engine_reset(e);
    engine_fx_free(e);
    printf("surftest: %d checks, %d failed\n", checks_run, checks_failed);
    return checks_failed != 0;
}

void render_put_pixel(int x, int y, uint32_t c)
{
    (void)x, (void)y, (void)c;
}
