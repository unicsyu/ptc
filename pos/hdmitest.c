/*
 * hdmitest.c -- can main.bin afford to draw the GUI on HDMI?
 *
 * Measures, with the caches as main.bin has them (instruction cache and
 * branch prediction on, data cache off):
 *   1. the engine's own load: the show (shows/SHOW20.PTC, built in) played
 *      cue by cue, 2 simulated seconds each, timing every 5 ms engine_tick;
 *   2. the GUI through the damage renderer (gui_damage.h): recording a frame
 *      (the GUI's logic, no pixels) and hashing its tiles, redrawing the
 *      whole screen, and a typical frame's dirty tiles;
 *   3. a 15 s live loop as main.bin would run it: ticks every 5 ms, a frame
 *      recorded every RENDER_MS, dirty tiles drawn between ticks in slices of
 *      at most SLICE_US, cues changing every 2 s; it reports how late the
 *      ticks were.
 * Then all of it again with the data cache on (the framebuffer uncached).
 * Output on the mini UART at the bootloader baud; the GUI shows on HDMI.
 *
 *   make -C pos hdmitest && pi --reboot pos/hdmitest.bin < /dev/null
 *   tools/readtty.py 60
 */
#include "types.h"
#include "cstr.h"
#include "pictl.h"
#include "mem.h"
#include "fb.h"
#include "engine.h"
#include "wire.h"
#include "gui_engine.h"
#include "gui_config.h"
#include "gui_damage.h"
#include "keys.h"

#ifndef HDMITEST_SHOW
#define HDMITEST_SHOW "../shows/SHOW20.PTC"
#endif
asm(".section .rodata\n"
    ".balign 4\n"
    ".global hdmitest_show\n"
    "hdmitest_show:\n"
    ".incbin \"" HDMITEST_SHOW "\"\n"
    ".global hdmitest_show_end\n"
    "hdmitest_show_end:\n"
    ".text\n");
extern const uint8_t hdmitest_show[], hdmitest_show_end[];

extern uint32_t pitch; /* lib/src/fb.c, bytes per framebuffer row */

#define W RAW_FB_W
#define H RAW_FB_H
#define RENDER_MS 100
#define SLICE_US 1000

static show_engine_t eng;
static gui_t gui;
static gui_damage_t dmg;
static volatile uint32_t *fbp;

void render_put_pixel(int x, int y, uint32_t color) /* unused: everything goes through dmg */
{
    (void)x, (void)y, (void)color;
}

static uint32_t record(void)
{
    gui_damage_begin(&dmg);
    gui_render(&gui, &eng, 0);
    return gui_damage_end(&dmg);
}

static void pct(const char *what, uint32_t part, uint32_t whole)
{
    uint32_t p = whole ? (uint32_t)((uint64_t)part * 1000 / whole) : 0;
    printk("%s%u.%u%%", what, p / 10, p % 10);
}

#define CTRL_MMU (1u << 0)
#define CTRL_DCACHE (1u << 2)
#define CTRL_XP (1u << 23)
#define CTRL_BRANCH (1u << 11)
#define CTRL_ICACHE (1u << 12)
static uint32_t ttb[4096] __attribute__((aligned(16384)));
#define SECTION (2u << 0)
#define AP_RW (3u << 10)
#define NORMAL_WB ((1u << 12) | (1u << 3) | (1u << 2)) /* write-back, write-allocate */
#define NORMAL_NC (1u << 12)                           /* normal, not cached (writes still buffered) */
#define DEVICE (1u << 2)

/* As luatest's mmu_on, but the framebuffer's sections stay uncached so the
 * GPU sees every write without cache maintenance. */
static void mmu_on(uint32_t fb_lo, uint32_t fb_hi)
{
    for (uint32_t i = 0; i < 4096; i++)
    {
        uint32_t mb = i & 0x3ff;
        int periph = mb >= 0x200 && mb < 0x220;
        int fbmem = mb >= (fb_lo >> 20) && mb <= ((fb_hi - 1) >> 20);
        ttb[i] = (i << 20) | SECTION | AP_RW | (periph ? DEVICE : fbmem ? NORMAL_NC : NORMAL_WB);
    }
    dsb();
    asm volatile("mcr p15, 0, %0, c2, c0, 2" ::"r"(0));
    asm volatile("mcr p15, 0, %0, c2, c0, 0" ::"r"((uint32_t)ttb));
    asm volatile("mcr p15, 0, %0, c3, c0, 0" ::"r"(1));
    invalidate_dcache();
    invalidate_icache();
    flush_tlb();
    flush_branch_predictor();
    dsb();
    uint32_t v;
    asm volatile("mrc p15, 0, %0, c1, c0, 0" : "=r"(v));
    v |= CTRL_XP | CTRL_MMU | CTRL_DCACHE | CTRL_ICACHE | CTRL_BRANCH;
    asm volatile("mcr p15, 0, %0, c1, c0, 0" ::"r"(v) : "memory");
    isb();
}

static uint32_t now = 1000;
static void live(uint32_t scroll_ms);
static void run(const char *label);

void notmain(void)
{
    kalloc_init();
    icache_enable(); /* as main.bin (no IRQs used here) */
    delay_ms(1500);  /* time for tools/readtty.py to start listening */
    printk("hdmitest: start\n");

    uint32_t len = (uint32_t)(hdmitest_show_end - hdmitest_show);
    engine_init(&eng);
    eng.now_ms = 1000;
    if (engine_deserialize(&eng, hdmitest_show, len) < 0)
    {
        printk("hdmitest: FAIL the built-in show does not load\n");
        goto out;
    }
    uint32_t ncues = 0;
    for (struct list_head *p = eng.cues.next; p != &eng.cues; p = p->next)
        ncues++;
    printk("hdmitest: show %u bytes, %u cues, %u BPM\n", len, ncues, eng.bpm_milli / 1000);
    gui_init(&gui);
    gui.link.state = LINK_ONLINE;
    fbp = framebuffer_init();
    printk("hdmi: framebuffer %x, pitch %u\n", (uint32_t)(uintptr_t)fbp, pitch);
    if (!fbp || pitch < W * 4)
    {
        printk("hdmitest: FAIL no framebuffer\n");
        goto out;
    }
    gui_damage_init(&dmg, (uint32_t *)fbp, (int)(pitch / 4));
    run("data cache off (as main.bin)");
    uint32_t lo = (uint32_t)(uintptr_t)fbp;
    mmu_on(lo, lo + pitch * H);
    run("data cache on, framebuffer uncached");
out:
    printk("hdmitest: done\n");
    delay_ms(300);
    rpi_reboot();
}

static void run(const char *label)
{
    printk("\n== %s\n", label);

    /* 1. engine load per cue: 2 simulated seconds of 5 ms ticks each */
    uint32_t worst_load = 0, worst_tick = 0, worst_cue = 0, sum_all = 0, ticks_all = 0;
    for (struct list_head *p = eng.cues.next; p != &eng.cues; p = p->next)
    {
        cue_t *c = container_of(p, cue_t, list);
        engine_goto(&eng, c, 0);
        uint32_t sum = 0, mx = 0;
        for (int k = 0; k < 400; k++)
        {
            uint32_t t0 = timer_get_usec();
            engine_tick(&eng, now += 5);
            uint32_t dt = timer_get_usec() - t0;
            sum += dt;
            if (dt > mx)
                mx = dt;
        }
        sum_all += sum;
        ticks_all += 400;
        if (sum > worst_load)
            worst_load = sum, worst_cue = c->number;
        if (mx > worst_tick)
            worst_tick = mx;
    }
    char cn[16];
    cue_format(worst_cue, cn);
    printk("engine: average tick %u us; ", sum_all / ticks_all);
    pct("CPU over the whole show ", sum_all, ticks_all * 5000);
    pct(", busiest cue ", worst_load, 2000000);
    printk(" (cue %s); longest tick %u us\n", cn, worst_tick);
    if (eng.fx_msg_seq)
        printk("engine: effect message: %s\n", eng.fx_msg);

    /* 2. the GUI, on the busiest cue */
    engine_goto(&eng, engine_find_cue(&eng, worst_cue), 0);
    engine_tick(&eng, now += 5);
    uint32_t t0 = timer_get_usec();
    gui_damage_begin(&dmg);
    gui_render(&gui, &eng, 0);
    uint32_t t_logic = timer_get_usec() - t0;
    t0 = timer_get_usec();
    gui_damage_end(&dmg);
    uint32_t t_hash = timer_get_usec() - t0;
    printk("gui: recording a frame %u us (GUI logic) + %u us (hashing %u ops into %u tile links)\n", t_logic, t_hash,
           dmg.n_ops, dmg.n_links);
    gui_damage_invalidate(&dmg);
    t0 = timer_get_usec();
    uint32_t n = gui_damage_flush(&dmg, GD_TILES);
    uint32_t t_full = timer_get_usec() - t0;
    printk("gui: redrawing the whole screen (%u tiles) %u us, %u us a tile\n", n, t_full, n ? t_full / n : 0);
    t0 = timer_get_usec();
    uint32_t same = record();
    printk("gui: an unchanged frame: %u dirty tiles, %u us to record\n", same, timer_get_usec() - t0);
    for (int k = 0; k < 20; k++) /* 100 ms of show */
        engine_tick(&eng, now += 5);
    gui.link.pi_uptime_ms += 1000;
    t0 = timer_get_usec();
    uint32_t dirty = record();
    uint32_t t_rec = timer_get_usec() - t0;
    t0 = timer_get_usec();
    n = gui_damage_flush(&dmg, GD_TILES);
    printk("gui: 100 ms later: %u dirty tiles, record %u us, redraw %u us\n", dirty, t_rec, timer_get_usec() - t0);

    /* 3. live: what main.bin would do; then on the cue list, scrolling */
    live(0);
    gui_key(&gui, KEY_F(2));
    live(250);
    gui_key(&gui, KEY_F(1));
}

static void live(uint32_t scroll_ms)
{
    if (scroll_ms)
        printk("live, cue list: scrolling a page every %u ms (Ctrl+F 3 times, Ctrl+B 3 times)\n", scroll_ms);
    else
        printk("live: 15 s, tick every 5 ms, frame recorded every %u ms, tiles drawn in slices of %u us, cues "
               "changing every 2 s\n",
               RENDER_MS, SLICE_US);
    uint32_t next_scroll = timer_get_msec() + scroll_ms, nscroll = 0, scroll_at = 0, settle_max = 0, settle_sum = 0,
             nsettle = 0;
    struct list_head *cur = &eng.cues;
    uint32_t base = now; /* engine time continues from the bench */
    uint32_t start = timer_get_msec(), next_tick = start, next_render = start, next_cue = start;
    uint32_t late_max = 0, late_over5 = 0, nticks = 0, nframes = 0, tiles = 0, dirty_sum = 0;
    uint32_t r_max = 0, r_sum = 0, busy_us = 0, slice_max = 0;
    uint32_t us0 = timer_get_usec();
    while ((int32_t)(timer_get_msec() - start) < 15000)
    {
        uint32_t ms = timer_get_msec();
        if ((int32_t)(ms - next_cue) >= 0)
        {
            next_cue += 2000;
            cur = cur->next == &eng.cues ? eng.cues.next : cur->next;
            engine_goto(&eng, container_of(cur, cue_t, list), 0);
        }
        if (scroll_ms && (int32_t)(ms - next_scroll) >= 0)
        {
            next_scroll = ms + scroll_ms;
            gui_key(&gui, nscroll++ % 6 < 3 ? KEY_PAGE_FWD : KEY_PAGE_BACK); /* Ctrl+F / Ctrl+B */
            next_render = ms; /* show it now */
            scroll_at = ms;
        }
        if ((int32_t)(ms - next_tick) >= 0)
        {
            uint32_t late = ms - next_tick;
            if (late > late_max)
                late_max = late;
            if (late > 5)
                late_over5++;
            next_tick += 5;
            if ((int32_t)(ms - next_tick) > 50) /* resync after a long stall */
                next_tick = ms + 5;
            uint32_t a = timer_get_usec();
            engine_tick(&eng, now = base + (ms - start));
            busy_us += timer_get_usec() - a;
            nticks++;
        }
        else if ((int32_t)(ms - next_render) >= 0)
        {
            next_render = ms + RENDER_MS;
            uint32_t a = timer_get_usec();
            gui.link.pi_uptime_ms = ms;
            dirty_sum += record();
            uint32_t dt = timer_get_usec() - a;
            busy_us += dt;
            r_sum += dt;
            if (dt > r_max)
                r_max = dt;
            nframes++;
        }
        else if (gui_damage_pending(&dmg))
        {
            uint32_t a = timer_get_usec(), dt;
            do
                tiles += gui_damage_flush(&dmg, 1);
            while ((dt = timer_get_usec() - a) < SLICE_US && gui_damage_pending(&dmg));
            if (scroll_at && !gui_damage_pending(&dmg) && (int32_t)(next_render - ms) > 0)
            {
                uint32_t settle = timer_get_msec() - scroll_at; /* the scroll is fully on screen */
                settle_sum += settle, nsettle++;
                if (settle > settle_max)
                    settle_max = settle;
                scroll_at = 0;
            }
            busy_us += dt;
            if (dt > slice_max)
                slice_max = dt;
        }
    }
    uint32_t total_us = timer_get_usec() - us0;
    printk("live: %u ticks, latest %u ms, %u more than 5 ms late\n", nticks, late_max, late_over5);
    printk("live: %u frames recorded, %u us average, %u us longest; %u dirty tiles a frame, %u tiles drawn a "
           "frame, longest slice %u us\n",
           nframes, nframes ? r_sum / nframes : 0, r_max, nframes ? dirty_sum / nframes : 0,
           nframes ? tiles / nframes : 0, slice_max);
    if (scroll_ms)
        printk("live, cue list: %u scrolls, %u ops a frame, fully on screen %u ms after the key on average, %u ms "
               "at most\n",
               nscroll, dmg.n_ops, nsettle ? settle_sum / nsettle : 0, settle_max);
    pct("live: busy ", busy_us, total_us);
    printk(" of the time (engine + GUI)\n");
}
