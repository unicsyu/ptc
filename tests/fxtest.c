/*
 * fxtest.c -- effects in the engine (engine/src/fx.c, lua/port/fxvm.c,
 * FX.md): definitions and their errors, blending, stacking, splitting,
 * parameters, fades, script errors and the instruction budget, helpers.
 *
 * Rig: type 1 = dimmer (1 slot), channels 1..4 at 1..4.
 *      type 2 = RGB + pan/tilt (5 slots: R G B pan tilt, pan 540, tilt 270),
 *      channel 10 at 20.
 */
#include <dirent.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "engine.h"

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
static char err[FX_ERR_LEN];
static uint32_t now = 1000;

static int define(uint32_t slot, const char *file, const char *src)
{
    err[0] = 0;
    return engine_fx_define(e, slot, file, src, (uint32_t)strlen(src), err, sizeof(err));
}

/* advance the clock by ms and tick (effects run every FX_PERIOD_MS) */
static void run(uint32_t ms)
{
    uint32_t end = now + ms;
    while (now < end)
    {
        now += 5;
        engine_tick(e, now);
    }
}

static void setup(void)
{
    engine_reset(e);
    fixture_type_t *t = &e->types[1];
    t->defined = 1;
    t->chan_count = 1;
    t->offset[P_DIM] = 1;
    t = &e->types[2];
    t->defined = 1;
    t->chan_count = 5;
    t->offset[P_RED] = 1;
    t->offset[P_GREEN] = 2;
    t->offset[P_BLUE] = 3;
    t->offset[P_PAN] = 4;
    t->offset[P_TILT] = 5;
    t->pan_range = 540;
    t->tilt_range = 270;
    for (uint32_t c = 1; c <= 4; c++)
        engine_patch(e, c, 1, c);
    engine_patch(e, 10, 2, 20);
    engine_tick(e, now);
}

static const uint16_t ch1to4[] = {1, 2, 3, 4};

/* ------------------------------------------------------------------ */

static void test_define_errors(void)
{
    printf("definitions\n");
    setup();
    CHECK(define(1, "01-bad.lua", "fx { name = 'x', writes = { dim = 'add' } }\nfunction render( end") == -1 &&
              strstr(err, "01-bad.lua:2:"),
          "syntax error with file and line: %s", err);
    CHECK(define(1, "01-x.lua", "function render() end") == -1 && strstr(err, "no fx"), "no header: %s", err);
    CHECK(define(1, "01-x.lua", "fx { writes = { dim = 'add' } } function render() end") == -1 &&
              strstr(err, "name"),
          "no name: %s", err);
    CHECK(define(1, "01-x.lua", "fx { name = 'x', writes = { dimm = 'add' } } function render() end") == -1 &&
              strstr(err, "dimm"),
          "unknown property: %s", err);
    CHECK(define(1, "01-x.lua", "fx { name = 'x', writes = { dim = 'mix' } } function render() end") == -1 &&
              strstr(err, "mode"),
          "unknown mode: %s", err);
    CHECK(define(1, "01-x.lua", "fx { name = 'x', writes = { dim = 'add' } }") == -1 && strstr(err, "render"),
          "no render: %s", err);
    CHECK(define(1, "01-x.lua", "fx { name = 'x', writes = { dim = 'add' } } while true do end") == -1 &&
              strstr(err, "too long"),
          "endless load stopped: %s", err);
    CHECK(!e->fx[1].src, "failed loads leave the slot empty");

    CHECK(define(1, "01-wave.lua",
                 "fx { name = 'wave', writes = { dim = 'add' },\n"
                 "     params = { { 'rate', 0.5, 'Hz', 0, 10 }, { 'size', 50, '%', 0, 100 } } }\n"
                 "function render(t, fix, p) for i, f in ipairs(fix) do f.dim = 0 end end\n") == 0,
          "good definition: %s", err);
    CHECK(e->fx[1].ok && !strcmp(e->fx[1].info.name, "wave") && e->fx[1].info.n_params == 2 &&
              e->fx[1].info.mode[P_DIM] == FXB_ADD && !strcmp(e->fx[1].info.param[1].unit, "%"),
          "header read");
    CHECK(define(1, "01-x.lua", "syntax error here") == -1 && e->fx[1].ok &&
              !strcmp(e->fx[1].info.name, "wave"),
          "a bad reload keeps the old script");
}

/* dim = t * 10 (%), so the effect value is known at every t */
static const char *ramp_src = "fx { name = 'ramp', writes = { dim = '%s' } }\n"
                              "function render(t, fix, p) for i, f in ipairs(fix) do f.dim = %s end end\n";

static void define_ramp(uint32_t slot, const char *mode, const char *expr)
{
    char src[300];
    snprintf(src, sizeof(src), ramp_src, mode, expr);
    CHECK(define(slot, "ramp.lua", src) == 0, "define %s: %s", mode, err);
}

static void test_blend(void)
{
    printf("blending\n");
    setup();
    engine_set_prop(e, 1, P_DIM, 128, 0, 1); /* 50.2 % */
    engine_set_prop(e, 2, P_DIM, 128, 0, 1);
    define_ramp(1, "add", "20");
    define_ramp(2, "replace", "20");
    define_ramp(3, "scale", "50");
    uint16_t c1 = 1, c2 = 2, c3 = 3;
    engine_set_prop(e, 3, P_DIM, 200, 0, 1);

    engine_fx_start(e, 1, &c1, 1, 0, 0, 0);
    engine_fx_start(e, 2, &c2, 1, 0, 0, 0);
    engine_fx_start(e, 3, &c3, 1, 0, 0, 0);
    run(40);
    CHECK(e->dmx[1] == 179, "add: 128 + 20%% = 179, got %u", e->dmx[1]);
    CHECK(e->dmx[2] == 51, "replace: 20%% = 51, got %u", e->dmx[2]);
    CHECK(e->dmx[3] == 100, "scale: 200 * 50%% = 100, got %u", e->dmx[3]);
    CHECK(e->chan[1]->val[P_DIM] == 128, "val untouched by the effect");
    CHECK(e->dmx[4] == 0, "channel 4 has no effect");

    /* base changes show through add */
    engine_set_prop(e, 1, P_DIM, 0, 0, 1);
    run(40);
    CHECK(e->dmx[1] == 51, "add on 0: 51, got %u", e->dmx[1]);

    /* clamping */
    define_ramp(1, "add", "500");
    run(40);
    CHECK(e->dmx[1] == 255, "clamped high, got %u", e->dmx[1]);
    define_ramp(1, "add", "-500");
    run(40);
    CHECK(e->dmx[1] == 0, "clamped low, got %u", e->dmx[1]);

    /* stop: the base comes back */
    engine_fx_stop(e, 0, ch1to4, 4, 0);
    run(40);
    CHECK(e->n_fxi == 0, "all stopped");
    CHECK(e->dmx[1] == 0 && e->dmx[2] == 128 && e->dmx[3] == 200, "base back: %u %u %u", e->dmx[1], e->dmx[2],
          e->dmx[3]);
}

static void test_units(void)
{
    printf("units (pan/tilt in degrees, colors in %%)\n");
    setup();
    /* base pan 0; f.dim is not in writes, so it would be ignored */
    CHECK(define(4, "04-move.lua",
                 "fx { name = 'move', writes = { pan = 'add', tilt = 'replace', red = 'replace' } }\n"
                 "function render(t, fix, p)\n"
                 "  local f = fix[1]\n"
                 "  assert(f.has.pan and f.has.red and not f.has.dim, 'has')\n"
                 "  assert(f.base.pan == 0 and f.base.dim == nil, 'base')\n"
                 "  f.pan, f.tilt, f.red = 54, 135, 100\n"
                 "  f.dim = 50\n"
                 "end\n") == 0,
          "define: %s", err);
    uint16_t c = 10;
    engine_fx_start(e, 4, &c, 1, 0, 0, 0);
    run(40);
    CHECK(e->fxi[0].failed == 0, "render ran: %s", e->fx_msg);
    CHECK(e->dmx[23] == 26, "pan 0 + 54 deg of 540 = 25.5 -> 26, got %u", e->dmx[23]);
    CHECK(e->dmx[24] == 128, "tilt 135 deg of 270 = 127.5 -> 128, got %u", e->dmx[24]);
    CHECK(e->dmx[20] == 255, "red 100%% = 255, got %u", e->dmx[20]);
    CHECK(engine_out(e->chan[10], P_RED) == 255 && e->chan[10]->val[P_RED] == 0, "engine_out vs val");
}

static void test_stack_and_params(void)
{
    printf("stacking, parameters, splitting\n");
    setup();
    engine_set_prop(e, 1, P_DIM, 100, 0, 1);
    define_ramp(1, "add", "10");
    define_ramp(2, "scale", "50");
    uint16_t c1 = 1;
    engine_fx_start(e, 1, &c1, 1, 0, 0, 0);
    engine_fx_start(e, 2, &c1, 1, 0, 0, 0);
    run(40);
    /* (100 + 25.5) * 0.5 = 62.75 -> 63 (each blend is on the output so far) */
    CHECK(e->dmx[1] == 63 || e->dmx[1] == 64, "add then scale: about 63, got %u", e->dmx[1]);

    /* parameters */
    CHECK(define(5, "05-p.lua",
                 "fx { name = 'p', writes = { dim = 'replace' },\n"
                 "     params = { { 'a', 10, '%', 0, 100 }, { 'b', 20, '%', 0, 100 } } }\n"
                 "function render(t, fix, p) for i, f in ipairs(fix) do f.dim = p.a + p.b end end\n") == 0,
          "define p: %s", err);
    setup();
    CHECK(define(5, "05-p.lua",
                 "fx { name = 'p', writes = { dim = 'replace' },\n"
                 "     params = { { 'a', 10, '%', 0, 100 }, { 'b', 20, '%', 0, 100 } } }\n"
                 "function render(t, fix, p) for i, f in ipairs(fix) do f.dim = p.a + p.b end end\n") == 0,
          "define p: %s", err);
    engine_fx_start(e, 5, ch1to4, 4, 0, 0, 0);
    run(40);
    CHECK(e->dmx[1] == 77 && e->dmx[4] == 77, "defaults 10 + 20 = 30%% = 77, got %u", e->dmx[1]);
    CHECK(e->fxi[0].start_ms != 0, "started");
    uint32_t start = e->fxi[0].start_ms;

    double pv[2] = {0, 60};
    run(100);
    engine_fx_start(e, 5, ch1to4, 4, pv, 1u << 1, 0); /* e5 . 60 */
    run(40);
    CHECK(e->n_fxi == 1 && e->fxi[0].start_ms == start, "same channels: same instance, phase kept");
    CHECK(e->dmx[1] == 179, "a kept 10, b = 60: 70%% = 179, got %u", e->dmx[1]);

    pv[0] = 500; /* clamped to 100 */
    engine_fx_start(e, 5, ch1to4, 4, pv, 1u << 0, 0);
    run(40);
    CHECK(e->fxi[0].params[0] == 100, "param clamped to max");

    /* split: channels 3,4 get their own instance, inheriting parameters */
    uint16_t c34[] = {3, 4};
    pv[1] = 0;
    engine_fx_start(e, 5, c34, 2, pv, 1u << 1, 0); /* a inherited (100), b = 0 */
    run(40);
    CHECK(e->n_fxi == 2, "split into two instances, got %u", e->n_fxi);
    CHECK(e->fxi[0].n == 2 && e->fxi[0].chans[0] == 1 && e->fxi[0].chans[1] == 2, "first keeps 1, 2");
    CHECK(e->dmx[1] == 255 && e->dmx[3] == 255, "1: 100+60 clamped; 3: 100+0 = 255: %u %u", e->dmx[1],
          e->dmx[3]);

    /* stop one channel of the first */
    uint16_t c2 = 2;
    engine_fx_stop(e, 5, &c2, 1, 0);
    run(40);
    CHECK(e->n_fxi == 2 && e->fxi[0].n == 1 && e->dmx[2] == 0, "channel 2 stopped, 1 still runs");

    CHECK(engine_fx_start(e, 9, &c2, 1, 0, 0, 0) == -1, "undefined slot refused");
}

/* A Goto puts the running effects back in the cue's recorded order, so a
 * layer recorded on top of a look stays on top, even when it was already
 * running (kept, phase and all) from a cue that had it underneath. */
static void test_cue_order(void)
{
    printf("a Goto restores the cue's stacking order\n");
    setup();
    CHECK(define(1, "01-low.lua", "fx { name = 'low', writes = { dim = 'replace' } }\n"
                                  "function render(t, fix, p) for i, f in ipairs(fix) do f.dim = 10 end end\n") == 0,
          "define low: %s", err);
    CHECK(define(2, "02-high.lua", "fx { name = 'high', writes = { dim = 'replace' } }\n"
                                   "function render(t, fix, p) for i, f in ipairs(fix) do f.dim = 90 end end\n") == 0,
          "define high: %s", err);
    uint16_t c1 = 1;
    engine_fx_start(e, 2, &c1, 1, 0, 0, 0);
    engine_fx_start(e, 1, &c1, 1, 0, 0, 0);
    run(40);
    CHECK(e->dmx[1] == 26, "high, then low on top: 10%% = 26, got %u", e->dmx[1]);
    engine_record(e, 2000000, 0);
    engine_fx_stop(e, 1, &c1, 1, 0);
    engine_fx_stop(e, 2, &c1, 1, 0);
    run(40);
    engine_fx_start(e, 1, &c1, 1, 0, 0, 0);
    engine_fx_start(e, 2, &c1, 1, 0, 0, 0);
    run(40);
    CHECK(e->dmx[1] == 230, "low, then high on top: 90%% = 230, got %u", e->dmx[1]);
    engine_record(e, 3000000, 0);

    engine_goto(e, engine_find_cue(e, 2000000), 0);
    run(40);
    CHECK(e->n_fxi == 2 && e->fxi[0].slot == 2 && e->fxi[1].slot == 1, "cue 2's order: high, low");
    CHECK(e->dmx[1] == 26, "both kept, low back on top: got %u", e->dmx[1]);
    engine_goto(e, engine_find_cue(e, 3000000), 0);
    run(40);
    CHECK(e->dmx[1] == 230, "and cue 3's again: got %u", e->dmx[1]);
}

static void test_fades(void)
{
    printf("fade in / out\n");
    setup();
    define_ramp(1, "replace", "100");
    uint16_t c1 = 1;
    engine_fx_start(e, 1, &c1, 1, 0, 0, 1000);
    run(500);
    CHECK(e->dmx[1] > 100 && e->dmx[1] < 155, "half way in: about 128, got %u", e->dmx[1]);
    run(600);
    CHECK(e->dmx[1] == 255, "fully in, got %u", e->dmx[1]);
    engine_fx_stop(e, 0, &c1, 1, 1000);
    run(500);
    CHECK(e->dmx[1] > 100 && e->dmx[1] < 155, "half way out, got %u", e->dmx[1]);
    run(600);
    CHECK(e->dmx[1] == 0 && e->n_fxi == 0, "out and removed: %u, %u left", e->dmx[1], e->n_fxi);

    /* stopping part of an instance with a fade splits off the fading part */
    engine_fx_start(e, 1, ch1to4, 4, 0, 0, 0);
    uint16_t c4 = 4;
    engine_fx_stop(e, 1, &c4, 1, 1000);
    CHECK(e->n_fxi == 2 && e->fxi[1].stopping && e->fxi[1].n == 1 && e->fxi[0].n == 3, "split for fade out");
    run(1100);
    CHECK(e->n_fxi == 1 && e->dmx[4] == 0 && e->dmx[1] == 255, "fade-out part gone, the rest runs");
}

static void test_errors(void)
{
    printf("script errors and the budget\n");
    setup();
    engine_set_prop(e, 2, P_DIM, 77, 0, 1);
    CHECK(define(6, "06-boom.lua",
                 "fx { name = 'boom', writes = { dim = 'replace' } }\n"
                 "function render(t, fix, p)\n"
                 "  if t > 0.1 then local x = nil; return x.y end\n"
                 "  for i, f in ipairs(fix) do f.dim = 100 end\n"
                 "end\n") == 0,
          "define: %s", err);
    define_ramp(1, "replace", "100");
    uint16_t c1 = 1, c2 = 2;
    engine_fx_start(e, 6, &c2, 1, 0, 0, 0);
    engine_fx_start(e, 1, &c1, 1, 0, 0, 0);
    uint32_t seq = e->fx_msg_seq;
    run(40);
    CHECK(e->dmx[2] == 255, "boom runs at first");
    run(200);
    CHECK(e->fx_msg_seq != seq && strstr(e->fx_msg, "Effect 6 (boom) stopped: 06-boom.lua:3:"),
          "error message: %s", e->fx_msg);
    CHECK(e->dmx[2] == 77, "failed effect: base back, got %u", e->dmx[2]);
    CHECK(e->dmx[1] == 255, "other effects keep running");

    CHECK(define(7, "07-loop.lua",
                 "fx { name = 'loop', writes = { dim = 'replace' } }\n"
                 "function render(t, fix, p) while true do end end\n") == 0,
          "define: %s", err);
    uint16_t c3 = 3;
    engine_fx_start(e, 7, &c3, 1, 0, 0, 0);
    run(40);
    CHECK(strstr(e->fx_msg, "Effect 7 (loop) stopped") && strstr(e->fx_msg, "too long"), "budget: %s",
          e->fx_msg);

    CHECK(define(8, "08-type.lua",
                 "fx { name = 'type', writes = { dim = 'replace' } }\n"
                 "function render(t, fix, p) fix[1].dim = 'loud' end\n") == 0,
          "define: %s", err);
    uint16_t c4 = 4;
    engine_fx_start(e, 8, &c4, 1, 0, 0, 0);
    run(40);
    CHECK(strstr(e->fx_msg, "must be a number"), "non-number output: %s", e->fx_msg);

    /* reloading a failed definition runs it again */
    define_ramp(8, "replace", "50");
    run(40);
    CHECK(e->dmx[4] == 128, "reloaded effect runs, got %u", e->dmx[4]);

    CHECK(define(9, "09-rand.lua",
                 "fx { name = 'r', writes = { dim = 'replace' } }\n"
                 "function render(t, fix, p) fix[1].dim = math.random() end\n") == 0,
          "define: %s", err);
    engine_fx_start(e, 9, &c1, 1, 0, 0, 0);
    run(40);
    CHECK(strstr(e->fx_msg, "random"), "math.random is not there: %s", e->fx_msg);
}

static void test_helpers(void)
{
    printf("helpers\n");
    setup();
    CHECK(define(10, "10-h.lua",
                 "fx { name = 'h', writes = { dim = 'replace' } }\n"
                 "local bad = {}\n"
                 "local function eq(a, b, w) if math.abs(a - b) > 1e-9 then bad[#bad+1] = w .. '=' .. tostring(a) end end\n"
                 "eq(wave('sine', 0.25), 1, 'sine'); eq(wave('sine', 1.75), -1, 'sine wraps')\n"
                 "eq(wave('triangle', 0.25), 1, 'tri'); eq(wave('triangle', 0.5), 0, 'tri0'); eq(wave('triangle', 0.75), -1, 'tri-')\n"
                 "eq(wave('square', 0.1), 1, 'sq'); eq(wave('square', 0.6), -1, 'sq-')\n"
                 "eq(wave('ramp', 0), -1, 'ramp'); eq(wave('saw', 0), 1, 'saw')\n"
                 "eq(pulse(0.1, 0.25), 1, 'pulse'); eq(pulse(1.3, 0.25), 0, 'pulse off')\n"
                 "local r, g, b = hsv(0, 100, 100); eq(r, 100, 'hsv r'); eq(g, 0, 'hsv g')\n"
                 "r, g, b = hsv(240, 100, 50); eq(b, 50, 'hsv b'); eq(r, 0, 'hsv r2')\n"
                 "r, g, b = hsv(120, 0, 80); eq(r, 80, 'hsv grey'); eq(g, 80, 'hsv grey g')\n"
                 "eq(step(4, 0, 2), 1, 'step0'); eq(step(4, 1.6, 2), 4, 'step3'); eq(step(4, 2.0, 2), 1, 'step wraps')\n"
                 "eq(lerp(10, 20, 0.5), 15, 'lerp'); eq(clamp(5, 0, 3), 3, 'clamp')\n"
                 "eq(hash(3, 7), hash(3, 7), 'hash repeat')\n"
                 "if hash(3, 7) == hash(3, 8) then bad[#bad+1] = 'hash differs' end\n"
                 "for k = 0, 50 do local n = noise(2, k * 0.13) if n < 0 or n > 1 then bad[#bad+1] = 'noise range' end end\n"
                 "eq(noise(5, 3), hash(5, 3), 'noise at integers')\n"
                 "if not pcall(wave, 'wobble', 0) then else bad[#bad+1] = 'unknown shape accepted' end\n"
                 "nbad = #bad\n"
                 "first = bad[1] or ''\n"
                 "function render(t, fix, p) assert(nbad == 0, first) end\n") == 0,
          "define: %s", err);
    uint16_t c1 = 1;
    engine_fx_start(e, 10, &c1, 1, 0, 0, 0);
    run(40);
    CHECK(e->fx_msg_seq == 0 || !strstr(e->fx_msg, "Effect 10"), "helper checks: %s", e->fx_msg);
}

static void test_speed(void)
{
    printf("speed (host)\n");
    setup();
    for (uint32_t c = 1; c <= 24; c++)
        engine_patch(e, 100 + c, 1, 100 + c);
    CHECK(define(11, "11-wave.lua",
                 "fx { name = 'wave', writes = { dim = 'add' },\n"
                 "     params = { { 'rate', 0.5, 'Hz', 0, 10 }, { 'size', 50, '%', 0, 100 }, { 'spread', 360, 'deg', 0, 3600 } } }\n"
                 "function render(t, fix, p)\n"
                 "  local n = #fix\n"
                 "  for i, f in ipairs(fix) do\n"
                 "    f.dim = p.size / 2 * wave('sine', t * p.rate + (i - 1) / n * p.spread / 360)\n"
                 "  end\n"
                 "end\n") == 0,
          "define: %s", err);
    uint16_t chans[24];
    for (uint32_t c = 0; c < 24; c++)
        chans[c] = (uint16_t)(101 + c);
    engine_fx_start(e, 11, chans, 24, 0, 0, 0);
    run(40);
    struct timespec a, b;
    clock_gettime(CLOCK_MONOTONIC, &a);
    for (int k = 0; k < 1000; k++)
    {
        now += FX_PERIOD_MS;
        engine_tick(e, now);
    }
    clock_gettime(CLOCK_MONOTONIC, &b);
    double us = ((b.tv_sec - a.tv_sec) * 1e9 + (b.tv_nsec - a.tv_nsec)) / 1000.0 / 1000;
    printf("  24-fixture wave: %.1f us per engine tick with effects, Lua memory %u bytes\n", us,
           fxvm_mem_used(e->vm));
    CHECK(e->fx_msg_seq == 0 || !strstr(e->fx_msg, "Effect 11"), "wave ran: %s", e->fx_msg);
    uint32_t mem = fxvm_mem_used(e->vm);
    run(3000);
    CHECK(fxvm_mem_used(e->vm) <= mem + 4096, "no growth per frame: %u -> %u", mem, fxvm_mem_used(e->vm));
}

static void test_tempo(void)
{
    printf("tempo (tap, beat in Lua)\n");
    setup();
    CHECK(e->bpm_milli == DEFAULT_BPM_MILLI, "default tempo %u", e->bpm_milli);
    /* four taps 468 ms apart: 128.2 BPM, and a beat on the last tap */
    uint32_t t0 = now + 1234;
    for (int k = 0; k < 4; k++)
        engine_tap(e, t0 + 468u * (uint32_t)k);
    uint32_t last = t0 + 468 * 3;
    CHECK(e->bpm_milli > 128000 && e->bpm_milli < 128400, "tapped tempo %u", e->bpm_milli);
    double b = engine_beat(e, last);
    CHECK(fabs(b - floor(b + 0.5)) < 0.01, "a beat on the tap: %.4f", b);
    /* the first tap of a sequence is a downbeat */
    engine_tap(e, last + 5000);
    b = engine_beat(e, last + 5000);
    CHECK(fabs(b / 4 - floor(b / 4 + 0.5)) < 0.003, "first tap lands on a bar: %.4f", b);
    CHECK(e->bpm_milli > 128000 && e->bpm_milli < 128400, "one tap keeps the tempo %u", e->bpm_milli);
    /* a new tempo keeps the count */
    b = engine_beat(e, last + 6000);
    engine_set_bpm(e, 140000, last + 6000);
    CHECK(e->bpm_milli == 140000 && fabs(engine_beat(e, last + 6000) - b) < 0.002, "set bpm keeps the beat");
    engine_set_bpm(e, 1000, last + 6000);
    CHECK(e->bpm_milli == BPM_MIN_MILLI, "clamped %u", e->bpm_milli);
    CHECK(engine_op(e, (uint8_t[]){LO_BPM, 0x00, 0xf4, 0x01, 0x00}, 5) == 0 && e->bpm_milli == 128000, "LO_BPM");
    CHECK(engine_op(e, (uint8_t[]){LO_BPM, 1}, 2) == -1, "short LO_BPM refused");

    /* Lua sees beat and bpm: dim = 100 * fraction of the beat, red = bpm */
    CHECK(define(1, "beat.lua", "fx { name = 'b', writes = { dim = 'replace' } }\n"
                                "function render(t, fix, p) for i, f in ipairs(fix) do f.dim = (beat % 1) * 100 end end\n") == 0,
          "define: %s", err);
    engine_set_bpm(e, 120000, now); /* a beat every 500 ms */
    uint16_t c1 = 1;
    engine_fx_start(e, 1, &c1, 1, 0, 0, 0);
    e->beat_origin = now + 5; /* beat 0 at the next tick */
    run(5 + 250 + 5);
    double frac = engine_beat(e, e->fx_last_ms);
    frac -= floor(frac);
    CHECK(abs((int)e->dmx[1] - (int)(frac * 255 + 0.5)) <= 2, "dim follows the beat: dmx %u, beat frac %.3f", e->dmx[1],
          frac);
    engine_fx_stop(e, 0, 0, 0, 0);
}

/* every effect shipped in fx/ loads and runs without an error */
static void test_repo_effects(void)
{
    printf("the effects in fx/\n");
    DIR *d = opendir("../fx");
    CHECK(d != 0, "open ../fx");
    if (!d)
        return;
    struct dirent *de;
    int n = 0;
    static const uint16_t all[] = {1, 2, 3, 4, 10};
    while ((de = readdir(d)))
    {
        size_t l = strlen(de->d_name);
        if (l < 5 || strcmp(de->d_name + l - 4, ".lua"))
            continue;
        char path[300];
        snprintf(path, sizeof(path), "../fx/%s", de->d_name);
        FILE *f = fopen(path, "r");
        static char src[FX_SRC_MAX + 1];
        size_t len = f ? fread(src, 1, FX_SRC_MAX, f) : 0;
        if (f)
            fclose(f);
        src[len] = 0;
        setup();
        for (uint32_t c = 1; c <= 4; c++)
            engine_set_prop(e, c, P_DIM, 255, 0, 1);
        CHECK(define(1, de->d_name, src) == 0, "%s loads: %s", de->d_name, err);
        engine_fx_start(e, 1, all, 5, 0, 0, 0);
        run(3000);
        CHECK(e->n_fxi == 1 && !e->fxi[0].failed && !e->fx_msg[0], "%s runs: %s", de->d_name, e->fx_msg);
        engine_fx_stop(e, 0, 0, 0, 0);
        run(10);
        n++;
    }
    closedir(d);
    CHECK(n >= 11, "%d effects found", n);
}

int main(void)
{
    engine_init(e);
    test_define_errors();
    test_blend();
    test_units();
    test_stack_and_params();
    test_cue_order();
    test_fades();
    test_errors();
    test_helpers();
    test_tempo();
    test_repo_effects();
    test_speed();
    engine_fx_free(e);
    engine_reset(e);
    printf("fxtest: %d checks, %d failed\n", checks_run, checks_failed);
    return checks_failed ? 1 : 0;
}

void render_put_pixel(int x, int y, uint32_t c)
{
    (void)x, (void)y, (void)c;
}
