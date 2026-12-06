/*
 * PTC console firmware: DMX out on GPIO 21, the show engine, and the host
 * link on the PL011 (pos/src/hostlink.c).
 *
 * Boot (P5): DMX all zero, empty show; wait for commands from the host.
 * Save / Load use SHOWn.PTC on the SD card (pos/src/showfs.c).
 * Each loop: link RX/TX, engine tick, DMX re-render in place under the
 * running DMA (tearing accepted, P3).
 */
#include "types.h"

#include <stdint.h>
#include "regs.h"
#include "cstr.h"
#include "pictl.h"
#include "pcm.h"
#include "dmx.h"
#include "engine.h"
#include "hostlink.h"
#include "showfs.h"

#define DMX_BIT_RATE 250000 /* 4 us per bit */
#define TICK_PERIOD_MS 5

static show_engine_t engine;

void notmain(void)
{
    kalloc_init();
    dmx_gpio_init();
    pcm_clock_init();
    delay_us(1000);

    engine_init(&engine);
    engine_tick(&engine, timer_get_msec());
    uint32_t bits = dmx_render_frame(engine.dmx);
    pcm_dma_start(dmx_frame_buffer, bits / 8);

    hostlink_init(&engine, DMX_BIT_RATE / bits);
    icache_enable(); /* after hostlink_init has copied the IRQ vectors */
    if (showfs_init() == 0) /* Save / Load slots on the SD card */
        showfs_install();
    printk("PTC ready: DMX frame %u bits\n", bits);

    uint32_t next_tick = 0;
    while (1)
    {
        uint32_t now = timer_get_msec();
        hostlink_poll(now);
        if ((int32_t)(now - next_tick) >= 0)
        {
            next_tick = now + TICK_PERIOD_MS;
            engine_tick(&engine, now);
            dmx_render_frame(engine.dmx);
        }
    }
}

void render_put_pixel(int x, int y, uint32_t color)
{
    (void)x, (void)y, (void)color;
}
