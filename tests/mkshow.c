/*
 * mkshow.c -- build a show file from setup scripts, without a console.
 *
 *   mkshow.host.elf [--bpm N] OUT.PTC FILE.cmd [FILE.cmd ...]
 *
 * Runs each script's lines (setups/NAME.cmd: one command line per line, '#'
 * comments) through cmd_eval on a fresh offline engine, exactly as typing
 * them would, and writes the engine as a show file (wire.h format), ready for
 * Load (S n) from <repo>/shows/SHOWn.PTC. Confirmations are answered yes.
 * Load Effect reads <repo>/fx (found from this binary's path; $PTC_FX
 * overrides). Stops at the first error; warnings are printed. --bpm saves
 * the show with that tempo (otherwise the engine's default), so effects that
 * follow the tempo are right before anyone taps.
 */
#include <libgen.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cmd.h"
#include "engine.h"
#include "fxdir.h"
#include "wire.h"

void render_put_pixel(int x, int y, uint32_t c)
{
    (void)x;
    (void)y;
    (void)c;
}

static char fx_dir[1024];

static int read_fx(uint32_t slot, char *file, uint32_t filesz, uint8_t **buf, uint32_t *len)
{
    return fx_read_dir(fx_dir, slot, file, filesz, buf, len);
}

static show_engine_t eng;
static uint32_t now = 1000;

static int run_file(const char *path)
{
    FILE *f = fopen(path, "r");
    if (!f)
    {
        perror(path);
        return -1;
    }
    char line[512];
    int n = 0, warns = 0;
    while (fgets(line, sizeof line, f))
    {
        n++;
        line[strcspn(line, "\r\n")] = 0;
        char *s = line;
        while (*s == ' ' || *s == '\t')
            s++;
        if (!*s || *s == '#')
            continue;
        cmd_result_t r;
        cmd_eval(&eng, s, CMD_EXEC, &r);
        if (r.status == CR_CONFIRM)
            cmd_eval(&eng, s, CMD_EXEC | CMD_CONFIRMED, &r);
        now += 50;
        engine_tick(&eng, now);
        if (r.status == CR_WARN)
        {
            printf("%s:%d: %s: warning: %s\n", path, n, s, r.msg);
            warns++;
        }
        else if (r.status != CR_OK)
        {
            fprintf(stderr, "%s:%d: %s: %s: %s\n", path, n, s, cmd_status_name(r.status), r.msg);
            fclose(f);
            return -1;
        }
    }
    fclose(f);
    return warns;
}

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
    if (argc < 3)
    {
        fprintf(stderr, "usage: %s [--bpm N] OUT.PTC FILE.cmd [FILE.cmd ...]\n", argv[0]);
        return 2;
    }
    if (getenv("PTC_FX"))
        snprintf(fx_dir, sizeof fx_dir, "%s", getenv("PTC_FX"));
    else
    {
        char self[1024];
        snprintf(self, sizeof self, "%s", argv[0]);
        snprintf(fx_dir, sizeof fx_dir, "%s/../fx", dirname(self));
    }

    engine_init(&eng);
    cmd_io.fx_read = read_fx;
    engine_tick(&eng, now);
    for (int i = 2; i < argc; i++)
        if (run_file(argv[i]) < 0)
            return 1;

    if (bpm > 0)
        engine_set_bpm(&eng, (uint32_t)(bpm * 1000.0 + 0.5), now);
    int len = engine_serialize(&eng, 0, 0);
    uint8_t *buf = len > 0 ? malloc((size_t)len) : 0;
    if (!buf || engine_serialize(&eng, buf, (uint32_t)len) != len)
    {
        fprintf(stderr, "serialize failed\n");
        return 1;
    }
    char tmp[1100];
    snprintf(tmp, sizeof tmp, "%s.tmp", argv[1]);
    FILE *f = fopen(tmp, "wb");
    if (!f || fwrite(buf, 1, (size_t)len, f) != (size_t)len || fclose(f) != 0 || rename(tmp, argv[1]) != 0)
    {
        perror(argv[1]);
        return 1;
    }
    /* read it back the way Load does, and check it plays: same bytes again,
     * and the first cue's effects start */
    static show_engine_t back;
    engine_init(&back);
    back.now_ms = now;
    uint8_t *again = malloc((size_t)len);
    if (engine_deserialize(&back, buf, (uint32_t)len) < 0 || !again ||
        engine_serialize(&back, again, (uint32_t)len) != len || memcmp(buf, again, (size_t)len))
    {
        fprintf(stderr, "%s: does not read back the same\n", argv[1]);
        return 1;
    }
    cue_t *first = engine_next_cue(&back, 0);
    if (first && first->n_fx)
    {
        char go[32];
        cmd_result_t r;
        snprintf(go, sizeof go, "g%u.%u", (unsigned)(first->number / 1000000), (unsigned)(first->number / 1000 % 1000));
        cmd_eval(&back, go, CMD_EXEC, &r);
        engine_tick(&back, now + 100);
        if (r.status != CR_OK || back.n_fxi != first->n_fx)
        {
            fprintf(stderr, "%s: %s does not start its effects (%s)\n", argv[1], go, r.msg);
            return 1;
        }
    }
    uint32_t nfx = 0;
    for (uint32_t s = 1; s <= MAX_FX; s++)
        nfx += eng.fx[s].ok;
    printf("%s: %d bytes, %u cues, %u effects, %u.%u BPM\n", argv[1], len, (unsigned)engine_cue_count(&eng),
           (unsigned)nfx, (unsigned)(eng.bpm_milli / 1000), (unsigned)(eng.bpm_milli % 1000 / 100));
    return 0;
}
