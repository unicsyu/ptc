/*
 * linktest: both ends of the host <-> Pi protocol (engine/src/link.c) joined
 * by in-memory pipes. The Pi side's pipe is small, like the real DMA queue,
 * so state transfers are chunked across polls.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "engine.h"
#include "cmd.h"
#include "link.h"
#include "wire.h"

static int checks, failures;
#define CHECK(cond, ...)                                    \
    do                                                      \
    {                                                       \
        checks++;                                           \
        if (!(cond))                                        \
        {                                                   \
            failures++;                                     \
            printf("  [FAIL] %s:%d: ", __FILE__, __LINE__); \
            printf(__VA_ARGS__);                            \
            printf("\n");                                   \
        }                                                   \
    } while (0)

/* ---- pipes ---- */

typedef struct
{
    uint8_t buf[1 << 17];
    uint32_t len, cap;
    int corrupt_at; /* flip the byte at this absolute offset (-1 = never) */
    uint32_t total;
} pipe_t;

static uint32_t pipe_room(void *ctx)
{
    pipe_t *p = ctx;
    return p->cap - p->len;
}

static void pipe_send(void *ctx, const uint8_t *b, uint32_t n)
{
    pipe_t *p = ctx;
    for (uint32_t i = 0; i < n; i++, p->total++)
        p->buf[p->len++] = (int)p->total == p->corrupt_at ? b[i] ^ 0x55 : b[i];
}

static pipe_t to_pi, to_host;

/* ---- endpoints ---- */

static show_engine_t pi_eng, mirror;
static link_pi_t lp;
static link_host_t lh;
static uint8_t pi_state[1 << 17], pi_upload[1 << 17], host_state[1 << 17];
static uint32_t now = 1000;

static struct
{
    int results, states, lives, logs, pongs;
    uint8_t seq;
    cmd_status_t status;
    char msg[CMD_MSG_LEN];
    uint32_t state_version;
    int state_before_result; /* a state arrived after the last command and before its result */
    uint32_t live_cue;
    uint8_t live_dmx[DMX_UNIVERSE];
} got;

static void on_result(link_host_t *h, uint8_t seq, cmd_status_t st, uint32_t version, const char *msg)
{
    (void)h, (void)version;
    got.results++;
    got.seq = seq;
    got.status = st;
    snprintf(got.msg, sizeof(got.msg), "%s", msg);
}

static void on_state(link_host_t *h, uint32_t version, const uint8_t *buf, uint32_t len)
{
    (void)h;
    got.states++;
    got.state_version = version;
    got.state_before_result = 1;
    mirror.now_ms = now;
    CHECK(engine_deserialize(&mirror, buf, len) == 0, "mirror deserialize");
}

static void on_live(link_host_t *h, uint32_t version, uint32_t cue, const uint8_t *dmx, uint32_t n)
{
    (void)h, (void)version;
    got.lives++;
    got.live_cue = cue;
    memcpy(got.live_dmx, dmx, n > DMX_UNIVERSE ? DMX_UNIVERSE : n);
}

static void on_log(link_host_t *h, const char *t, uint32_t n)
{
    (void)h, (void)t, (void)n;
    got.logs++;
}

static void on_pong(link_host_t *h, uint32_t up, uint32_t hz, uint32_t version)
{
    (void)h, (void)up, (void)hz, (void)version;
    got.pongs++;
}

/* Run both sides for `ms`, in 10 ms steps. */
static void run(uint32_t ms)
{
    for (uint32_t t = 0; t <= ms; t += 10)
    {
        engine_tick(&pi_eng, now);
        linkpi_rx(&lp, to_pi.buf, to_pi.len);
        to_pi.len = 0;
        linkpi_poll(&lp, now);
        linkhost_rx(&lh, to_host.buf, to_host.len, now);
        to_host.len = 0;
        engine_tick(&mirror, now);
        now += 10;
    }
}

static cmd_status_t send(const char *line, uint8_t flags)
{
    got.results = 0;
    got.state_before_result = 0;
    int seq = linkhost_cmd(&lh, line, flags);
    run(200);
    CHECK(got.results == 1 && got.seq == (uint8_t)seq, "'%s': %d results, seq %u want %d", line, got.results,
          got.seq, seq);
    return got.status;
}

/* Load Effect files for the test: 01 is a valid script longer than one
 * link chunk, 02 doesn't compile, the rest don't exist */
static int test_fx_read(uint32_t slot, char *file, uint32_t filesz, uint8_t **buf, uint32_t *len)
{
    static char src[2048];
    if (slot == 1)
    {
        int n = snprintf(src, sizeof(src),
                         "fx { name = 'level', writes = { dim = 'replace' }, params = { { 'level', 50, '%%', 0, 100 } } }\n"
                         "function render(t, fix, p) for i, f in ipairs(fix) do f.dim = p.level end end\n");
        while (n < 1500)
            n += snprintf(src + n, sizeof(src) - n, "-- padding, so the script needs two LM_FXDEF chunks\n");
        snprintf(file, filesz, "01-level.lua");
    }
    else if (slot == 2)
    {
        snprintf(src, sizeof(src), "fx { name = = 'x' }");
        snprintf(file, filesz, "02-bad.lua");
    }
    else
        return -1;
    *len = strlen(src);
    *buf = malloc(*len);
    memcpy(*buf, src, *len);
    return 0;
}

static int same_show(show_engine_t *a, show_engine_t *b)
{
    static uint8_t x[1 << 17], y[1 << 17];
    uint32_t na = a->now_ms, nb = b->now_ms, oa = a->beat_origin, ob = b->beat_origin;
    a->now_ms = b->now_ms = 0; /* compare content, not clocks (the beat phase is checked apart) */
    a->beat_origin = b->beat_origin = 0;
    int la = engine_serialize(a, x, sizeof(x)), lb = engine_serialize(b, y, sizeof(y));
    a->now_ms = na;
    b->now_ms = nb;
    a->beat_origin = oa;
    b->beat_origin = ob;
    return la > 0 && la == lb && !memcmp(x, y, la);
}

int main(void)
{
    to_pi.cap = sizeof(to_pi.buf);
    to_host.cap = 8192; /* like the Pi's DMA queue */
    to_pi.corrupt_at = to_host.corrupt_at = -1;
    engine_init(&pi_eng);
    engine_init(&mirror);
    linkpi_init(&lp, &pi_eng, (link_io_t){pipe_room, pipe_send, &to_host}, pi_state, pi_upload, sizeof(pi_state));
    linkhost_init(&lh, (link_io_t){pipe_room, pipe_send, &to_pi},
                  (link_host_cb_t){on_result, on_state, on_live, on_log, on_pong}, 0, host_state,
                  sizeof(host_state));

    /* ping, live, periodic state */
    linkhost_ping(&lh);
    run(300);
    CHECK(got.pongs == 1, "pong %d", got.pongs);
    CHECK(got.lives >= 2, "live frames %d", got.lives);
    CHECK(got.states >= 1, "initial state %d", got.states);

    /* commands: the state lands before the result (F19) */
    CHECK(send("p1c4a1i2 3 4", 0) == CR_OK, "patch type: %s", got.msg);
    CHECK(got.state_before_result, "state before result");
    CHECK(send("pc1t20 1a1", 0) == CR_OK, "patch chans: %s", got.msg);
    CHECK(mirror.chan[20] && mirror.chan[20]->address == 77, "mirror patch");
    CHECK(send("c1t20a50", 0) == CR_OK, "levels");
    CHECK(send("rq1", 0) == CR_OK, "record");
    CHECK(send("rq1", 0) == CR_CONFIRM, "confirm asked: %s", got.msg);
    CHECK(send("rq1", LINK_CMD_CONFIRMED) == CR_OK, "confirmed");
    CHECK(send("c1t3a10o", 0) == CR_SYNTAX || got.status == CR_ERROR, "syntax error comes back");
    CHECK(send("!", LINK_CMD_IMMEDIATE) == CR_OK && pi_eng.sel_n == 0, "clear selection");
    CHECK(same_show(&pi_eng, &mirror), "mirror equals the Pi after commands");

    /* fades are mirrored: same values while fading */
    CHECK(send("c1af T4", 0) == CR_OK || got.status == CR_WARN, "fade up: %s", got.msg);
    run(1500);
    int pv = pi_eng.chan[1]->val[P_DIM], mv = mirror.chan[1]->val[P_DIM];
    CHECK(pv > 128 && pv < 255 && abs(pv - mv) <= 6, "mid-fade pi %d mirror %d", pv, mv);
    CHECK(mirror.chan[1]->fading & 1, "mirror knows it is fading");
    run(3000);
    CHECK(mirror.chan[1]->val[P_DIM] == 255 && !mirror.chan[1]->fading, "fade done on the mirror");

    /* a large show goes over in many chunks */
    char line[64];
    for (int q = 2; q <= 60; q++)
    {
        snprintf(line, sizeof(line), "rq%d", q);
        send(line, 0);
    }
    CHECK(engine_cue_count(&mirror) == 60, "mirror cues %u", engine_cue_count(&mirror));
    int len = engine_serialize(&pi_eng, 0, 0);
    CHECK(len > 4 * LINK_STATE_CHUNK, "state spans chunks (%d bytes)", len);
    CHECK(same_show(&pi_eng, &mirror), "mirror equals the Pi after a big transfer");

    /* corruption: one flipped byte drops that transfer; the next one heals */
    int before = got.states, bad = lh.rx.bad;
    to_host.corrupt_at = (int)to_host.total + 2000;
    send("c5a77", 0);
    CHECK(lh.rx.bad == bad + 1, "bad frame counted");
    CHECK(got.states == before, "broken transfer not delivered");
    CHECK(mirror.chan[5]->val[P_DIM] != pi_eng.chan[5]->val[P_DIM], "mirror stale until the next state");
    run(LINK_STATE_PERIOD_MS + 500);
    CHECK(same_show(&pi_eng, &mirror), "periodic state heals the mirror");

    /* LIVE carries the DMX */
    run(200);
    CHECK(!memcmp(got.live_dmx, pi_eng.dmx + 1, 64), "live dmx");
    CHECK(got.live_cue == pi_eng.current_cue, "live cue");

    /* upload replaces the Pi's show; a broken upload keeps it */
    static show_engine_t local;
    static uint8_t ubuf[1 << 17];
    engine_init(&local);
    cmd_result_t r;
    cmd_eval(&local, "p3c2a1", CMD_EXEC, &r);
    cmd_eval(&local, "pc7 3a300", CMD_EXEC, &r);
    int ulen = engine_serialize(&local, ubuf, sizeof(ubuf));
    got.results = 0;
    to_pi.corrupt_at = (int)to_pi.total + 30;
    linkhost_upload(&lh, ubuf, ulen);
    run(300);
    CHECK(engine_cue_count(&pi_eng) == 60 && pi_eng.chan[7]->address != 300, "broken upload keeps the show");
    got.results = 0;
    int useq = linkhost_upload(&lh, ubuf, ulen);
    run(300);
    CHECK(got.results == 1 && got.seq == useq && got.status == CR_OK, "upload result: %s", got.msg);
    CHECK(pi_eng.chan[7] && pi_eng.chan[7]->address == 300 && engine_cue_count(&pi_eng) == 0, "show replaced");
    CHECK(same_show(&pi_eng, &mirror), "mirror follows the upload");

    /* LOG */
    int logs = got.logs;
    linkpi_log(&lp, "hello from the Pi\n");
    run(20);
    CHECK(got.logs == logs + 1, "log frame");

    /* effects: Load Effect sends the host's file; the mirror runs the same
     * script from STATE and computes the same output */
    cmd_io.fx_read = test_fx_read;
    char err[CMD_MSG_LEN];
    got.results = 0;
    int fseq = linkhost_line(&lh, "E1", 0, err, sizeof(err));
    run(300);
    CHECK(fseq >= 0 && got.results == 1 && got.seq == fseq && got.status == CR_OK, "Load Effect: %s", got.msg);
    CHECK(strstr(got.msg, "Effect 1 (level) loaded from 01-level.lua"), "Load Effect message: %s", got.msg);
    CHECK(pi_eng.fx[1].ok && pi_eng.fx[1].len > LINK_STATE_CHUNK, "the Pi has the script (%u bytes, chunked)",
          pi_eng.fx[1].len);
    CHECK(mirror.fx[1].ok && mirror.fx[1].len == pi_eng.fx[1].len, "the mirror has it too");
    CHECK(linkhost_line(&lh, "E9", 0, err, sizeof(err)) == -2 && strstr(err, "no fx/09-*.lua"),
          "missing file is a local error: %s", err);
    got.results = 0;
    fseq = linkhost_line(&lh, "E2", 0, err, sizeof(err));
    run(300);
    CHECK(got.results == 1 && got.status == CR_ERROR && strstr(got.msg, "02-bad.lua:1:"), "compile error: %s",
          got.msg);
    CHECK(!pi_eng.fx[2].src, "a bad script is not loaded");

    CHECK(send("c7e1 40", 0) == CR_OK, "start effect: %s", got.msg);
    run(300);
    CHECK(pi_eng.n_fxi == 1 && mirror.n_fxi == 1, "running on both: %u %u", pi_eng.n_fxi, mirror.n_fxi);
    CHECK(pi_eng.dmx[300] == 102 && mirror.dmx[300] == 102, "same output: Pi %u, mirror %u", pi_eng.dmx[300],
          mirror.dmx[300]);
    CHECK(mirror.fxi[0].start_ms + 50 > pi_eng.fxi[0].start_ms && mirror.fxi[0].start_ms < pi_eng.fxi[0].start_ms + 50,
          "same phase within the link delay: %u vs %u", mirror.fxi[0].start_ms, pi_eng.fxi[0].start_ms);
    CHECK(send("c7eo", 0) == CR_OK, "stop effect");
    run(300);
    CHECK(pi_eng.dmx[300] == 0 && mirror.dmx[300] == 0 && mirror.n_fxi == 0, "stopped on both");
    cmd_io.fx_read = 0;

    printf("live operations (OP, control surfaces)\n");
    got.results = 0;
    CHECK(linkhost_op(&lh, (uint8_t[]){LO_LEVEL, 7, 0, 200}, 4) >= 0, "send a level");
    run(300);
    CHECK(pi_eng.chan[7]->val[P_DIM] == 200 && pi_eng.dmx[300] == 200, "the Pi applies it (%u)",
          pi_eng.chan[7]->val[P_DIM]);
    CHECK(mirror.chan[7]->val[P_DIM] == 200 && (mirror.chan[7]->manual & 1), "the next STATE brings it back");
    CHECK(got.results == 0, "no RESULT for an OP");
    linkhost_op(&lh, (uint8_t[]){LO_BLACKOUT, 1}, 2);
    run(300);
    CHECK(pi_eng.blackout && mirror.blackout && pi_eng.dmx[300] == 0 && pi_eng.chan[7]->val[P_DIM] == 200,
          "blackout on both, the value kept");
    uint32_t v = pi_eng.version;
    linkhost_op(&lh, (uint8_t[]){LO_LEVEL, 0xff, 0x03, 9}, 4); /* channel 1023 */
    linkhost_op(&lh, (uint8_t[]){0x7f}, 1);
    run(300);
    CHECK(pi_eng.version == v, "bad OPs are ignored");

    /* the tempo travels in STATE, its phase rebuilt against the mirror's clock */
    linkhost_op(&lh, (uint8_t[]){LO_BPM, 0x00, 0xf4, 0x01, 0x00}, 5); /* 128000 = 128 BPM */
    run(300);
    CHECK(pi_eng.bpm_milli == 128000 && mirror.bpm_milli == 128000, "tempo on both (%u %u)", pi_eng.bpm_milli,
          mirror.bpm_milli);
    for (int k = 0; k < 4; k++)
    {
        linkhost_op(&lh, (uint8_t[]){LO_TAP}, 1);
        run(500); /* 120 BPM */
    }
    double bp = engine_beat(&pi_eng, pi_eng.now_ms), bm = engine_beat(&mirror, mirror.now_ms);
    CHECK(pi_eng.bpm_milli > 114000 && pi_eng.bpm_milli < 126000, "taps every 500 ms (as the Pi polls): %u", pi_eng.bpm_milli);
    CHECK(mirror.bpm_milli == pi_eng.bpm_milli && fabs(bp - bm) < 0.05, "same beat on both: %.3f %.3f", bp, bm);

    engine_fx_free(&pi_eng);
    engine_fx_free(&mirror);
    engine_reset(&pi_eng);
    engine_reset(&mirror);
    engine_reset(&local);
    printf("%d checks, %d failed\n%s\n", checks, failures, failures ? "FAIL" : "PASS");
    return failures ? 1 : 0;
}

void render_put_pixel(int x, int y, uint32_t c)
{
    (void)x, (void)y, (void)c;
}
