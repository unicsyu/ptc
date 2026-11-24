/*
 * enginetest.c -- run the bench rig through the show engine, programmed
 * entirely with command-line strings (CMD.md). It is an end-to-end test of the
 * parser, the engine and the DMX path on the Pi.
 *
 *   make -C pos enginetest        (separate target; main.bin is untouched)
 *
 * The rig: two 8-channel heads at DMX 1 and 12, and a 19-channel head at DMX 30.
 *
 * 8-channel head:  1 pan, 2 pan fine, 3 tilt, 4 tilt fine, 5 color wheel,
 *                  6 gobo, 7 shutter, 8 dimmer. Fine channels stay at 0.
 *
 * 19-channel head: 1 pan, 2 tilt, 3 pan fine, 4 tilt fine, 5 pan/tilt speed,
 *                  6 frost, 7 strobe, 8 dimmer, 9 color, 10 color fine,
 *                  11 gobo, 12 gobo shake, 13 zoom, 14 prism, 15 prism rot,
 *                  16 lamp control, 17-19 LED halo.
 *   The head stays dark unless channel 7 (strobe) is 255; at 0 the shutter is
 *   closed (found with findchan). Channel 16 carries lamp-off/reset commands
 *   in its upper range and is deliberately left at 0. Zoom stands in for Focus.
 *
 * Color wheels and gobos have no engine property yet, so they are type
 * defaults here: fixed values, always output, never in cues.
 *
 * The show loops: each cue is a GO (Next) after the previous fade plus a hold.
 * Engine ticks come from timer_get_msec(), which is usec >> 10, so a "ms" is
 * 1.024 real ms.
 */

#include "types.h"

#include <stdint.h>
#include "regs.h"
#include "cstr.h"
#include "pictl.h"
#include "mem.h"
#include "pcm.h"
#include "dmx.h"
#include "engine.h"
#include "cmd.h"

#define HOLD_MS 3000
#define RENDER_PERIOD_US 20000
#define DUMP_PERIOD_MS 1000

static show_engine_t engine;

/* Patch, then each cue as the live state to set up before recording it. Every
 * cue is absolute, so later cues only change what moves; the rest carries over
 * from the live state left by the previous lines. */
static const char *program[] = {
    /* types */
    "p1c8a8l1 3D5 0D6 10D7 0",
    "p2c19a8l1 2k13D7 255",
    /* patch: chan 1, 2 = 8ch heads, chan 3 = 19ch head */
    "pc1 1a1",
    "pc2 1a12",
    "pc3 2a30",

    /* 1 preset */
    "c1t3af",
    "c1l0 0",
    "c2l540 0",
    "c3l270 135k50",
    "rq1T0",
    /* 2 open sweep */
    "c1l540 212",
    "c2l0 212",
    "c3l127 212",
    "rq2T6",
    /* 3 slow cross */
    "c1l0 64",
    "c2l540 64",
    "c3l424 64",
    "rq3T8",
    /* 4 A solo */
    "c1l270 135",
    "rq4T3",
    /* 5 B answers */
    "c2l270 135",
    "rq5T3",
    /* 6 C zooms out */
    "c3k100l270 106",
    "rq6T4",
    /* 7 dip */
    "c1t3a16",
    "rq7T2",
    /* 8 snap restore */
    "c1t3af",
    "rq8T0",
    /* 9 drift home */
    "c1l0 0",
    "c2l540 0",
    "c3l270 135k50",
    "rq9T10",
    /* 10 out */
    "c1t3ao",
    "rq10T5",
    "!",
};

#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))

static int run(const char *line)
{
    cmd_result_t r;
    cmd_eval(&engine, line, CMD_EXEC | CMD_CONFIRMED, &r);
    if (r.status != CR_OK && r.status != CR_WARN)
    {
        printk("CMD '%s' failed: %s: %s\n", line, cmd_status_name(r.status), r.msg);
        return -1;
    }
    if (r.status == CR_WARN)
        printk("CMD '%s': warning: %s\n", line, r.msg);
    return 0;
}

static void dump_dmx(void)
{
    static const struct
    {
        const char *label;
        uint32_t address, count;
    } rig[] = {{"A", 1, 8}, {"B", 12, 8}, {"C", 30, 19}};
    char cue[16];

    cue_format(engine.current_cue, cue);
    printk("  cue %s\n", cue);
    for (uint32_t i = 0; i < ARRAY_SIZE(rig); i++)
    {
        printk("    %s@%u", rig[i].label, rig[i].address);
        for (uint32_t c = 0; c < rig[i].count; c++)
            printk(" %u", engine.dmx[rig[i].address + c]);
        printk("\n");
    }
}

static uint32_t current_time_ms(void)
{
    cue_t *c = engine_find_cue(&engine, engine.current_cue);
    return c ? c->time_ms : 0;
}

void notmain(void)
{
    kalloc_init();
    dmx_gpio_init();
    pcm_clock_init();
    delay_us(1000);

    printk("\n=== engine cue test (command strings) ===\n");

    engine_init(&engine);
    engine_tick(&engine, timer_get_msec());
    for (uint32_t i = 0; i < ARRAY_SIZE(program); i++)
        if (run(program[i]) < 0)
            rpi_reboot();
    printk("programmed %u cues\n", engine_cue_count(&engine));

    /* Open dark, then GO cue 1. */
    run("c1t3ao");
    engine_tick(&engine, timer_get_msec());
    uint32_t bytes = dmx_render_frame(engine.dmx) / 8;
    printk("DMX frame %u bytes, starting DMA\n", bytes);
    pcm_dma_start(dmx_frame_buffer, bytes);

    run("g1");
    uint32_t next_go = timer_get_msec() + current_time_ms() + HOLD_MS;
    uint32_t next_dump = timer_get_msec() + DUMP_PERIOD_MS;

    while (1)
    {
        delay_us(RENDER_PERIOD_US);
        uint32_t now = timer_get_msec();
        engine_tick(&engine, now);
        /* Re-render in place under the running DMA, as main.c does (P3). */
        dmx_render_frame(engine.dmx);

        if ((int32_t)(now - next_go) >= 0)
        {
            if (!engine_next_cue(&engine, engine.current_cue))
                run("g1");
            else
                run(">");
            next_go = now + current_time_ms() + HOLD_MS;
        }
        if ((int32_t)(now - next_dump) >= 0)
        {
            next_dump = now + DUMP_PERIOD_MS;
            dump_dmx();
        }
    }
}

/* gui_renderers.c calls this and is linked in via COMMON_PIOBJS. */
void render_put_pixel(int x, int y, uint32_t color)
{
    (void)x;
    (void)y;
    (void)color;
}
