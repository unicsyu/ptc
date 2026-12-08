/*
 * showrun.c -- play a show file through the engine, offline, for previews.
 *
 *   showrun.host.elf [--bpm N] SHOW.PTC FPS SECONDS < cues > out.bin
 *
 * Loads the show (as Load does), then for each frame at FPS fires the cues
 * whose time has come (stdin: lines "SECONDS CUE", e.g. "90.03 1.4.9", in
 * time order; each is a Goto) and ticks the engine, as the console would.
 * Writes, per frame, 7 bytes for every patched channel in channel order:
 * the color as it looks (R G B; a wheel fixture's current wheel entry), the
 * dimmer (255 without one), pan and tilt (0-255 over the type's range) and
 * focus. The channel list goes to stderr first: "chans 1 2 ... 103".
 * --bpm sets the tempo first (as a tap would), e.g. a track's own tempo when
 * its video plays at its own speed.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cmd.h"
#include "engine.h"
#include "wire.h"

void render_put_pixel(int x, int y, uint32_t c)
{
    (void)x;
    (void)y;
    (void)c;
}

static show_engine_t eng;

int main(int argc, char **argv)
{
    double bpm = 0;
    if (argc > 2 && !strcmp(argv[1], "--bpm"))
    {
        bpm = atof(argv[2]);
        argv[2] = argv[0]; /* keep the program's name (and path) first */
        argv += 2;
        argc -= 2;
    }
    if (argc < 4)
    {
        fprintf(stderr, "usage: %s [--bpm N] SHOW.PTC FPS SECONDS < cues\n", argv[0]);
        return 2;
    }
    FILE *f = fopen(argv[1], "rb");
    if (!f)
    {
        perror(argv[1]);
        return 1;
    }
    static uint8_t buf[1 << 20];
    uint32_t len = (uint32_t)fread(buf, 1, sizeof buf, f);
    fclose(f);
    double fps = atof(argv[2]), secs = atof(argv[3]);

    uint32_t now = 1000;
    engine_init(&eng);
    eng.now_ms = now;
    if (engine_deserialize(&eng, buf, len) < 0)
    {
        fprintf(stderr, "%s: not a show file\n", argv[1]);
        return 1;
    }
    if (bpm > 0)
        engine_set_bpm(&eng, (uint32_t)(bpm * 1000.0 + 0.5), now);
    engine_tick(&eng, now);

    uint16_t chans[MAX_CHAN];
    uint32_t n = 0;
    fprintf(stderr, "chans");
    for (uint32_t c = 1; c <= MAX_CHAN; c++)
        if (eng.chan[c])
        {
            chans[n++] = (uint16_t)c;
            fprintf(stderr, " %u", c);
        }
    fprintf(stderr, "\n");

    double next_t = -1;
    char next_cue[32] = "";
    char line[128];
    if (fgets(line, sizeof line, stdin) && sscanf(line, "%lf %31s", &next_t, next_cue) != 2)
        next_t = -1;

    long frames = (long)(secs * fps + 0.5);
    uint8_t *row = malloc((size_t)n * 7);
    for (long fr = 0; fr < frames; fr++)
    {
        double t = fr / fps;
        uint32_t at = 1000 + (uint32_t)(t * 1000.0 + 0.5);
        /* advance in small steps, firing cues on time */
        while (now < at)
        {
            now += 5;
            while (next_t >= 0 && 1000 + next_t * 1000.0 <= now)
            {
                char go[40];
                cmd_result_t r;
                snprintf(go, sizeof go, "g%s", next_cue);
                cmd_eval(&eng, go, CMD_EXEC, &r);
                if (r.status != CR_OK && r.status != CR_WARN)
                    fprintf(stderr, "%.2f %s: %s\n", next_t, go, r.msg);
                next_t = -1;
                if (fgets(line, sizeof line, stdin) && sscanf(line, "%lf %31s", &next_t, next_cue) != 2)
                    next_t = -1;
            }
            engine_tick(&eng, now);
        }
        for (uint32_t i = 0; i < n; i++)
        {
            const device_t *d = eng.chan[chans[i]];
            const fixture_type_t *ty = &eng.types[d->type];
            uint8_t *o = row + i * 7;
            int w = engine_wheel_pick(ty, d);
            if (w >= 0)
            {
                o[0] = ty->wheel[w].r;
                o[1] = ty->wheel[w].g;
                o[2] = ty->wheel[w].b;
            }
            else if (ty->offset[P_RED] || ty->offset[P_GREEN] || ty->offset[P_BLUE])
            {
                o[0] = engine_out(d, P_RED);
                o[1] = engine_out(d, P_GREEN);
                o[2] = engine_out(d, P_BLUE);
            }
            else
                o[0] = o[1] = o[2] = 255;
            o[3] = ty->offset[P_DIM] ? engine_out(d, P_DIM) : 255;
            o[4] = engine_out(d, P_PAN);
            o[5] = engine_out(d, P_TILT);
            o[6] = engine_out(d, P_FOCUS);
        }
        fwrite(row, 1, (size_t)n * 7, stdout);
    }
    return 0;
}
