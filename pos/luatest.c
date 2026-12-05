/*
 * luatest.c -- Lua on the Pi: speed and correctness (lua/port/bench.c).
 *
 * Runs the same bench as the host (tests/luatest.c) twice: first with the
 * caches as the bootloader left them, then with the instruction cache and
 * branch prediction turned on (one CP15 bit each; the data cache needs page
 * tables, so it stays off). Output on the mini UART at the bootloader baud.
 *
 *   make -C pos luatest && pi --reboot pos/luatest.bin < /dev/null
 *   tools/readtty.py 60      (or watch the pi tool's output)
 */
#include "types.h"
#include "cstr.h"
#include "pictl.h"
#include "mem.h"
#include "ptclua.h"

#define CTRL_DCACHE (1u << 2)
#define CTRL_BRANCH (1u << 11)
#define CTRL_ICACHE (1u << 12)

static uint32_t cp15_ctrl(void)
{
    uint32_t v;
    asm volatile("mrc p15, 0, %0, c1, c0, 0" : "=r"(v));
    return v;
}

static void cp15_set_ctrl(uint32_t v)
{
    asm volatile("mcr p15, 0, %0, c1, c0, 0" ::"r"(v) : "memory");
    isb();
}

static void report_caches(void)
{
    uint32_t c = cp15_ctrl();
    printk("luatest: control register %x: icache %s, dcache %s, branch prediction %s\n", c,
           c & CTRL_ICACHE ? "on" : "off", c & CTRL_DCACHE ? "on" : "off", c & CTRL_BRANCH ? "on" : "off");
}

void notmain(void)
{
    kalloc_init();
    printk("luatest: start\n");

    report_caches();
    int fail = ptclua_bench(timer_get_usec);

    printk("\nluatest: turning on the instruction cache and branch prediction\n");
    invalidate_icache();
    flush_branch_predictor();
    cp15_set_ctrl(cp15_ctrl() | CTRL_ICACHE | CTRL_BRANCH);
    report_caches();
    fail += ptclua_bench(timer_get_usec);

    printk("luatest: done, %d failed\n", fail);
    delay_ms(300);
    rpi_reboot();
}

void render_put_pixel(int x, int y, uint32_t color)
{
    (void)x, (void)y, (void)color;
}
