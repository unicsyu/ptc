/*
 * fxrun.c -- render one effect script offline, for previews and checks.
 *
 *   fxrun.host.elf FILE.lua N FPS SECONDS [param ...] > out.rgb
 *
 * Runs render() through the real fxvm (the same Lua and helpers as the
 * console) on N RGB+dimmer channels with base dim 100 and base color white,
 * from t = 0 at FPS frames per second, with `beat`/`bpm` at 120 BPM from
 * t = 0 (effects with their own bpm parameter ignore it). Writes N x RGB
 * bytes per frame: the color as a par would show it (color x dim, blended
 * per the script's writes). Errors go to stderr, exit status 1.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "fxvm.h"

void render_put_pixel(int x, int y, uint32_t c)
{
    (void)x;
    (void)y;
    (void)c;
}

static double blend(int mode, double base, double fx, double max)
{
    double v = base;
    if (mode == FXB_ADD)
        v = base + fx;
    else if (mode == FXB_REPLACE)
        v = fx;
    else if (mode == FXB_SCALE)
        v = base * fx / 100.0;
    return v < 0 ? 0 : (v > max ? max : v);
}

int main(int argc, char **argv)
{
    if (argc < 5)
    {
        fprintf(stderr, "usage: %s FILE.lua N FPS SECONDS [param ...]\n", argv[0]);
        return 2;
    }
    FILE *f = fopen(argv[1], "rb");
    if (!f)
    {
        perror(argv[1]);
        return 1;
    }
    static char src[65536];
    uint32_t len = (uint32_t)fread(src, 1, sizeof src, f);
    fclose(f);

    int n = atoi(argv[2]);
    double fps = atof(argv[3]), secs = atof(argv[4]);
    if (n < 1 || n > 64 || fps <= 0)
        return 2;

    fxvm_t *vm = fxvm_new(256u * 1024u);
    fx_info_t info;
    char err[FX_ERR_LEN];
    const char *base = strrchr(argv[1], '/');
    if (!vm || fxvm_load(vm, 1, base ? base + 1 : argv[1], src, len, &info, err, sizeof err) != 0)
    {
        fprintf(stderr, "%s\n", vm ? err : "no memory");
        return 1;
    }
    double params[FX_MAX_PARAMS];
    for (int i = 0; i < info.n_params; i++)
        params[i] = (5 + i < argc) ? atof(argv[5 + i]) : info.param[i].def;
    for (int i = 0; i < info.n_params; i++)
    {
        if (params[i] < info.param[i].min)
            params[i] = info.param[i].min;
        if (params[i] > info.param[i].max)
            params[i] = info.param[i].max;
    }

    fx_fix_t fix[64];
    unsigned char *row = malloc((size_t)n * 3);
    long frames = (long)(secs * fps + 0.5);
    for (long fr = 0; fr < frames; fr++)
    {
        double t = fr / fps;
        memset(fix, 0, sizeof fix);
        for (int i = 0; i < n; i++)
        {
            fix[i].chan = (uint16_t)(i + 1);
            fix[i].has = 0x0f; /* dim red green blue */
            for (int p = 0; p < 4; p++)
                fix[i].base[p] = 100;
        }
        fxvm_set_clock(vm, t * 2.0, 120.0);
        if (fxvm_render(vm, 1, t, fix, (uint32_t)n, params, 10000, err, sizeof err) != 0)
        {
            fprintf(stderr, "t=%.3f: %s\n", t, err);
            return 1;
        }
        for (int i = 0; i < n; i++)
        {
            double v[4];
            for (int p = 0; p < 4; p++)
                v[p] = (fix[i].outmask & (1u << p)) ? blend(info.mode[p], fix[i].base[p], fix[i].out[p], 100)
                                                    : fix[i].base[p];
            for (int c = 0; c < 3; c++)
                row[i * 3 + c] = (unsigned char)(v[1 + c] * v[0] / 10000.0 * 255.0 + 0.5);
        }
        fwrite(row, 1, (size_t)n * 3, stdout);
    }
    fxvm_close(vm);
    return 0;
}
