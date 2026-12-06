/*
 * luatest.c -- Lua on the Pi: speed and correctness (lua/port/bench.c).
 *
 * Runs the same bench as the host (tests/luatest.c) twice: first with the
 * caches as the bootloader left them, then with the instruction cache and
 * branch prediction turned on (one CP15 bit each), then with the MMU and the
 * data cache on as well (identity-mapped 1 MB sections: peripherals as
 * device memory, everything else write-back cacheable). Nothing here uses
 * DMA, so no cache maintenance is needed. Output on the mini UART at the
 * bootloader baud.
 *
 *   make -C pos luatest && pi --reboot pos/luatest.bin < /dev/null
 *   tools/readtty.py 60      (or watch the pi tool's output)
 */
#include "types.h"
#include "cstr.h"
#include "pictl.h"
#include "mem.h"
#include "ptclua.h"
#include "engine.h"
#include "emmc.h"
uint32_t mailbox_clock_rate(clock_type ct); /* emmc.c */

#define CTRL_MMU (1u << 0)
#define CTRL_DCACHE (1u << 2)
#define CTRL_XP (1u << 23) /* ARMv6 page table format */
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

/* first-level table: 4096 entries, one per 1 MB section, 16 KB aligned */
static uint32_t ttb[4096] __attribute__((aligned(16384)));

#define SECTION (2u << 0)
#define AP_RW (3u << 10)
#define NORMAL_WB ((1u << 12) | (1u << 3) | (1u << 2)) /* TEX 001, C, B: write-back, write-allocate */
#define DEVICE (1u << 2)                               /* TEX 000, B: shared device */

static void mmu_on(void)
{
    for (uint32_t i = 0; i < 4096; i++)
    {
        uint32_t mb = i & 0x3ff; /* the bus ignores the top two address bits (heap is at 0xC1...) */
        int periph = mb >= 0x200 && mb < 0x220;
        ttb[i] = (i << 20) | SECTION | AP_RW | (periph ? DEVICE : NORMAL_WB);
    }
    dsb();
    asm volatile("mcr p15, 0, %0, c2, c0, 2" ::"r"(0));            /* TTBCR: TTBR0 only */
    asm volatile("mcr p15, 0, %0, c2, c0, 0" ::"r"((uint32_t)ttb)); /* TTBR0, walks uncached */
    asm volatile("mcr p15, 0, %0, c3, c0, 0" ::"r"(1));            /* domain 0: client */
    invalidate_dcache();
    invalidate_icache();
    flush_tlb();
    flush_branch_predictor();
    dsb();
    cp15_set_ctrl(cp15_ctrl() | CTRL_XP | CTRL_MMU | CTRL_DCACHE | CTRL_ICACHE | CTRL_BRANCH);
}

/* engine_tick with a 24-fixture wave effect, as main.bin would run it */
static show_engine_t eng;
static const char *wave_src =
    "fx { name = 'wave', writes = { dim = 'add' },\n"
    "     params = { { 'rate', 0.5, 'Hz', 0, 10 }, { 'size', 50, '%', 0, 100 }, { 'spread', 360, 'deg', 0, 3600 } } }\n"
    "function render(t, fix, p)\n"
    "  local n = #fix\n"
    "  for i, f in ipairs(fix) do\n"
    "    f.dim = p.size / 2 * wave('sine', t * p.rate + (i - 1) / n * p.spread / 360)\n"
    "  end\n"
    "end\n";

static int fx_engine_bench(void)
{
    engine_init(&eng);
    eng.types[1].defined = 1;
    eng.types[1].chan_count = 1;
    eng.types[1].offset[P_DIM] = 1;
    uint16_t chans[24];
    for (uint32_t c = 0; c < 24; c++)
    {
        engine_patch(&eng, c + 1, 1, c + 1);
        chans[c] = (uint16_t)(c + 1);
    }
    uint32_t now = 0, t0 = timer_get_usec();
    for (int k = 0; k < 100; k++)
        engine_tick(&eng, now += FX_PERIOD_MS);
    uint32_t base_us = (timer_get_usec() - t0) / 100;

    char err[FX_ERR_LEN];
    t0 = timer_get_usec();
    if (engine_fx_define(&eng, 1, "01-wave.lua", wave_src, strlen(wave_src), err, sizeof(err)))
    {
        printk("  FAIL fx define: %s\n", err);
        return 1;
    }
    printk("  fx: Lua state + define: %u us\n", timer_get_usec() - t0);
    engine_fx_start(&eng, 1, chans, 24, 0, 0, 0);
    engine_tick(&eng, now += FX_PERIOD_MS);
    t0 = timer_get_usec();
    for (int k = 0; k < 100; k++)
        engine_tick(&eng, now += FX_PERIOD_MS);
    uint32_t fx_us = (timer_get_usec() - t0) / 100;
    printk("  engine_tick: %u us without effects, %u us with a 24-fixture wave (every %u ms)\n", base_us, fx_us,
           FX_PERIOD_MS);
    printk("  dmx 1..4: %u %u %u %u, Lua memory %u bytes\n", eng.dmx[1], eng.dmx[2], eng.dmx[3], eng.dmx[4],
           fxvm_mem_used(eng.vm));
    int bad = eng.fx_msg_seq != 0;
    if (bad)
        printk("  FAIL fx: %s\n", eng.fx_msg);
    engine_fx_free(&eng);
    engine_reset(&eng);
    return bad;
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
    delay_ms(1500); /* time for tools/readtty.py to start listening */
    printk("luatest: start, ARM clock %u MHz\n", mailbox_clock_rate(CT_ARM) / 1000000);

    report_caches();
    int fail = ptclua_bench(timer_get_usec);

    printk("\nluatest: turning on the instruction cache and branch prediction\n");
    icache_enable();
    report_caches();
    fail += ptclua_bench(timer_get_usec);
    fail += fx_engine_bench();

    printk("\nluatest: turning on the MMU and the data cache\n");
    mmu_on();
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
