/*
 * guishot: drive the console UI headless and write screenshots (PPM).
 * Keys go through cmdline_key() and gui_key() exactly as in host/xfb.c, with
 * commands executed on a local engine (offline mode).
 *
 *   ./guishot.host.elf scripts/demo.shot [outdir]
 *
 * Script lines:
 *   # comment
 *   > keys          execute directly (confirmed), bypassing the command line
 *   type keys       type each byte as a key
 *   key NAME        ENTER ESC BKSP PGUP PGDN UP DOWN LEFT RIGHT PAGEF PAGEB PAUSE F1..F12
 *   ~ MS            advance the clock and tick
 *   op HEX...       a live operation (engine.h LO_*, as a control surface sends it)
 *   link STATE [uptime_ms dmx_hz]   offline booting syncing online
 *   shot NAME       write OUTDIR/NAME.ppm (OUTDIR defaults to ".")
 * Load Effect reads <script dir>/fx/NN-*.lua.
 *
 * After every line (and every typed key) it also checks the damage renderer
 * (gui_damage.h) against a full render: the screen kept by redrawing only
 * dirty tiles must match pixel for pixel. Every other check flushes only a
 * few tiles first, so tiles left dirty across frames are covered too.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "engine.h"
#include "cmd.h"
#include "cmdline.h"
#include "keys.h"
#include "gui_config.h"
#include "gui_engine.h"
#include "gui_damage.h"
#include "fxdir.h"

static uint32_t fb[RAW_FB_W * RAW_FB_H];
static show_engine_t eng;
static cmdline_t cl;
static gui_t gui;
static uint32_t now = 1000;
static const char *outdir = ".";
static int failures;
static char fx_dir[1024] = "fx"; /* <script dir>/fx */

static int shot_fx_read(uint32_t slot, char *file, uint32_t filesz, uint8_t **buf, uint32_t *len)
{
    return fx_read_dir(fx_dir, slot, file, filesz, buf, len);
}

void render_put_pixel(int x, int y, uint32_t color)
{
    if ((unsigned)x < RAW_FB_W && (unsigned)y < RAW_FB_H)
        fb[y * RAW_FB_W + x] = color;
}

static uint32_t screen[RAW_FB_W * RAW_FB_H]; /* kept by the damage renderer */
static gui_damage_t dmg;
static int checks, partial;
static uint64_t tiles_drawn;

static void damage_check(const char *where)
{
    gui_render(&gui, &eng, &cl); /* the reference, into fb */
    gui_damage_begin(&dmg);
    gui_render(&gui, &eng, &cl);
    gui_damage_end(&dmg);
    if (dmg.overflow)
    {
        printf("%s: damage: too many ops (%u)\n", where, dmg.n_ops);
        failures++;
        return;
    }
    if (++partial % 2) /* leave most of it dirty for the next frame */
    {
        tiles_drawn += gui_damage_flush(&dmg, 7);
        return;
    }
    tiles_drawn += gui_damage_flush(&dmg, GD_TILES);
    checks++;
    for (int i = 0; i < RAW_FB_W * RAW_FB_H; i++)
        if (screen[i] != fb[i])
        {
            printf("%s: damage: pixel (%d, %d) is %06x, a full render gives %06x\n", where, i % RAW_FB_W,
                   i / RAW_FB_W, screen[i], fb[i]);
            failures++;
            return;
        }
}

static void shot(const char *name)
{
    char path[512];
    snprintf(path, sizeof(path), "%s/%s.ppm", outdir, name);
    engine_tick(&eng, now);
    gui_render(&gui, &eng, &cl);
    FILE *f = fopen(path, "wb");
    if (!f)
    {
        printf("cannot write %s\n", path);
        failures++;
        return;
    }
    fprintf(f, "P6\n%d %d\n255\n", RAW_FB_W, RAW_FB_H);
    for (int i = 0; i < RAW_FB_W * RAW_FB_H; i++)
    {
        unsigned char px[3] = {fb[i] >> 16, fb[i] >> 8, fb[i]};
        fwrite(px, 1, 3, f);
    }
    fclose(f);
    printf("wrote %s\n", path);
}

static void execute(const char *line, uint32_t flags, int immediate)
{
    cmd_result_t r;
    cmd_eval(&eng, line, CMD_EXEC | flags, &r);
    if (immediate)
        cmdline_immediate_reply(&cl, r.status, r.msg);
    else
        cmdline_reply(&cl, &eng, r.status, r.msg);
    cmdline_refresh(&cl, &eng);
}

static void press(int key)
{
    char out[CMD_MAX_LINE];
    switch (cmdline_key(&cl, &eng, key, now, out))
    {
    case CLA_SUBMIT: execute(out, 0, 0); break;
    case CLA_CONFIRM: execute(out, CMD_CONFIRMED, 0); break;
    case CLA_IMMEDIATE: execute(out, 0, 1); break;
    case CLA_KEY: gui_key(&gui, key); break;
    default: break;
    }
}

static int key_from(const char *s)
{
    static const struct
    {
        const char *name;
        int key;
    } names[] = {{"ENTER", KEY_ENTER}, {"ESC", KEY_ESC},       {"BKSP", KEY_BKSP},       {"PGUP", KEY_PGUP},
                 {"PGDN", KEY_PGDN}, {"PAUSE", KEY_PAUSE},   {"UP", KEY_UP},         {"DOWN", KEY_DOWN},       {"LEFT", KEY_LEFT},
                 {"RIGHT", KEY_RIGHT}, {"PAGEF", KEY_PAGE_FWD}, {"PAGEB", KEY_PAGE_BACK}};
    for (unsigned i = 0; i < sizeof(names) / sizeof(names[0]); i++)
        if (!strcmp(s, names[i].name))
            return names[i].key;
    if (s[0] == 'F' && atoi(s + 1) >= 1 && atoi(s + 1) <= 12)
        return KEY_F(atoi(s + 1));
    return -1;
}

int main(int argc, char **argv)
{
    if (argc < 2)
    {
        printf("usage: %s script [outdir]\n", argv[0]);
        return 2;
    }
    if (argc > 2)
        outdir = argv[2];
    FILE *f = fopen(argv[1], "r");
    if (!f)
    {
        printf("cannot open %s\n", argv[1]);
        return 1;
    }
    const char *slash = strrchr(argv[1], '/');
    if (slash)
        snprintf(fx_dir, sizeof(fx_dir), "%.*s/fx", (int)(slash - argv[1]), argv[1]);
    cmd_io.fx_read = shot_fx_read; /* Load Effect reads <script dir>/fx/ */
    engine_init(&eng);
    cmdline_init(&cl);
    gui_init(&gui);
    engine_tick(&eng, now);
    gui_damage_init(&dmg, screen, RAW_FB_W);

    char line[1024];
    int ln = 0;
    while (fgets(line, sizeof(line), f))
    {
        ln++;
        size_t L = strlen(line);
        while (L && (line[L - 1] == '\n' || line[L - 1] == '\r'))
            line[--L] = 0;
        if (!L || line[0] == '#')
            continue;
        if (!strncmp(line, "> ", 2))
        {
            cmd_result_t r;
            cmd_eval(&eng, line + 2, CMD_EXEC | CMD_CONFIRMED, &r);
            if (r.status != CR_OK && r.status != CR_WARN)
            {
                printf("%s:%d: '%s' -> %s: %s\n", argv[1], ln, line + 2, cmd_status_name(r.status), r.msg);
                failures++;
            }
            engine_tick(&eng, now);
            cmdline_refresh(&cl, &eng);
        }
        else if (!strncmp(line, "type ", 5))
        {
            for (const char *p = line + 5; *p; p++)
            {
                press((unsigned char)*p);
                char where[1100];
                snprintf(where, sizeof where, "%s:%d '%c'", argv[1], ln, *p);
                damage_check(where);
            }
        }
        else if (!strncmp(line, "key ", 4))
        {
            int k = key_from(line + 4);
            if (k < 0)
            {
                printf("%s:%d: unknown key '%s'\n", argv[1], ln, line + 4);
                failures++;
            }
            else
                press(k);
        }
        else if (!strncmp(line, "op ", 3))
        {
            uint8_t op[16];
            uint32_t n = 0;
            char *p = line + 3, *q;
            for (unsigned long v; n < sizeof(op) && (v = strtoul(p, &q, 16), q != p); p = q)
                op[n++] = (uint8_t)v;
            eng.now_ms = now;
            if (engine_op(&eng, op, n) < 0)
            {
                printf("op failed: %s\n", line);
                failures++;
            }
        }
        else if (!strncmp(line, "~ ", 2))
        {
            now += (uint32_t)atoi(line + 2);
            engine_tick(&eng, now);
            cmdline_poll(&cl, now);
        }
        else if (!strncmp(line, "link ", 5))
        {
            char st[16];
            unsigned up = 0, hz = 0;
            sscanf(line + 5, "%15s %u %u", st, &up, &hz);
            gui.link.state = !strcmp(st, "online")    ? LINK_ONLINE
                             : !strcmp(st, "syncing") ? LINK_SYNCING
                             : !strcmp(st, "booting") ? LINK_BOOTING
                                                      : LINK_OFFLINE;
            gui.link.pi_uptime_ms = up;
            gui.link.dmx_hz = hz;
            gui.link.detail = gui.link.state == LINK_OFFLINE ? 0 : "/dev/ttyUSB0";
        }
        else if (!strncmp(line, "shot ", 5))
            shot(line + 5);
        else
        {
            printf("%s:%d: unknown line '%s'\n", argv[1], ln, line);
            failures++;
        }
        char where[1100];
        snprintf(where, sizeof where, "%s:%d", argv[1], ln);
        damage_check(where);
    }
    fclose(f);
    printf("damage: %d frames matched a full render (%llu tiles drawn, %d per frame on average, of %d)\n",
           checks, (unsigned long long)tiles_drawn, partial ? (int)(tiles_drawn / (uint64_t)partial) : 0, GD_TILES);
    engine_reset(&eng);
    return failures ? 1 : 0;
}
