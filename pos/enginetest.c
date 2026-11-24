/*
 * enginetest.c -- run the rig from main.c as engine cues.
 *
 * main.c's dmx_build_frame() pokes a free-running counter straight into the
 * DMX slots of the two fixtures patched at DMX 1 and DMX 12. That proves the
 * DMX/PCM/DMA path but never goes through the show engine.
 *
 * The rig here is those two plus a 19-channel head at DMX 30.
 *
 * This entry point keeps that output path unchanged -- dmx_render_frame() into
 * dmx_frame_buffer, PCM DMA looping it -- and replaces the hand-poked frame
 * with a patch plus a cue stack driven through engine_tick(), so the engine's
 * own transition interpolation is what moves the lights.
 *
 *   make enginetest        (separate target; main.bin is untouched)
 *
 * ---------------------------------------------------------------------------
 * THE PROGRAMMING INTERFACE, as read out of engine.c.
 * ---------------------------------------------------------------------------
 *  - transition_t.device_id is the device's POSITION in device_list_head, not
 *    a stored id: find_device_by_index() walks the list and counts. The first
 *    device you list_add_tail() is device 0.
 *
 *  - device_t.dmx_chan[prop] is 1-based and RELATIVE to the fixture, and
 *    device_t.dmx_offset is added on top -- engine_tick() writes
 *        dmx_val[dmx_chan[prop] + dmx_offset]
 *    so a fixture patched at DMX address N wants dmx_offset = N - 1 and
 *    dmx_chan[] holding 1..chan_count. A property left at channel 0 is
 *    skipped, which is how the unmapped channels below stay at 0.
 *
 *  - dmx_val[0] is the DMX start code and must stay 0. The `dmx_chan > 0`
 *    guard in the device loop is what keeps the engine off it.
 *
 *  - engine_tick() only ever consumes active_transitions_head. Nothing in the
 *    tree turns a cue into live transitions yet, so cue_go() below does it:
 *    one live_transition_t per transition in the cue, with start_dmx_value
 *    latched from the device's current value so a fade starts where the light
 *    actually is rather than from 0.
 *
 *  - live_transition_t.transition is a POINTER into the cue, so a cue has to
 *    outlive its own fade. That is why the transition pool here is static.
 *
 *  - a cue carries only what it changes. device_t.dmx_val persists across
 *    cues, so cue 1 below sets everything and the later cues only move what
 *    they need to.
 *
 *  - engine ticks come from timer_get_msec(), which is usec >> 10. A "ms"
 *    here is 1.024 real ms, so every duration below runs ~2.4% long.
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

/* Defined in engine.c, but not declared in engine.h. */
device_t *find_device_by_index(device_list_t *device_list, uint32_t index);

#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))

/* --------------------------------------------------------------------------
 * Fixture profiles.
 *
 * A profile is the property -> channel map on its own, indexed by
 * device_property_t. Channels are 1-based and relative to the fixture;
 * patch_device() copies the map in and derives dmx_offset from the DMX
 * address, which is what engine_tick() adds back on.
 *
 * A property left at 0 is unmapped, the engine skips it, and that slot keeps
 * whatever it had -- 0, out of init_show_engine().
 * ----------------------------------------------------------------------- */

/* The 8-channel head main.c drove by hand. Channels 2 and 4 are pan fine and
 * tilt fine; no matching property, so they stay 0, which is what the stub
 * wrote there. */
static const uint8_t profile_head_8ch[PROPERTY_COUNT] = {
    [PAN] = 1,
    [TILT] = 3,
    [COLOR] = 5,
    [GOBOS] = 6,
    [SHUTTER] = 7,
    [DIMMER] = 8,
};

/*
 * The 19-channel head at DMX 30.
 *
 *    1 pan             8 dimmer           15 prism rotation
 *    2 tilt            9 colour           16 lamp control
 *    3 pan fine       10 colour fine      17 LED halo dimmer/strobe
 *    4 tilt fine      11 gobo             18 LED halo fx
 *    5 pan/tilt speed 12 gobo shake       19 LED halo fx speed
 *    6 frost/rainbow  13 zoom
 *    7 strobe         14 prism
 *
 * Nineteen named, nineteen channels, so the count closes and the frost channel
 * at 6 is what was making it not close before.
 *
 * The head moved but would not light because channel 7, the strobe, was
 * unmapped and therefore sitting at 0, which is closed on this fixture. Pan
 * and tilt were never involved -- they are 1 and 2 in every version of this
 * map, which is why movement kept working throughout and made the fault look
 * like it had to be somewhere else.
 *
 * FOCUS is standing in for ZOOM at channel 13, and it is a stand-in, not a
 * match: zoom sets beam angle, focus sets edge and gobo sharpness. This head
 * has a zoom and no focus so nothing is lost, but the label lies.
 * device_property_t has no ZOOM; adding one is a one-line change to
 * engine/include/device.h that this test deliberately does not make.
 *
 * Left unmapped on purpose: the fine channels and pan/tilt speed (3, 4, 5),
 * frost (6), colour fine (10), gobo shake (12), prism (14, 15) and the LED
 * halo block (17, 18, 19). None of them gates the main output and 0 is the
 * quiet value for all of them. Channel 16, lamp control, is deliberately left
 * at 0 as well -- those channels carry lamp-off and reset commands in their
 * upper ranges, and there is nothing in this show worth risking that for.
 */
static const uint8_t profile_head_19ch[PROPERTY_COUNT] = {
    [PAN] = 1,
    [TILT] = 2,
    [SHUTTER] = 7, /* strobe */
    [DIMMER] = 8,
    [COLOR] = 9,
    [GOBOS] = 11,
    [FOCUS] = 13, /* actually zoom -- see above */
};

/*
 * Open, on the strobe channel. Measured, not guessed, from the two runs that
 * bracket it: channel 7 at 0 left the head dark, channel 7 at 255 lit it. So
 * 0 is closed here and 255 is open, and the show drives it explicitly rather
 * than relying on a channel it never writes.
 */
#define C_STROBE_OPEN 255

typedef struct
{
    const char *name;
    const uint8_t *chan;
    uint32_t chan_count;
} profile_t;

static const profile_t head_8ch = {"8ch head", profile_head_8ch, 8};
static const profile_t head_19ch = {"19ch head", profile_head_19ch, 19};

/* device_id in a transition is the device's position in the list, so these
 * have to match the order of the patch_device() calls in notmain(). */
#define DEV_A 0 /* 8ch  @ DMX 1  */
#define DEV_B 1 /* 8ch  @ DMX 12 */
#define DEV_C 2 /* 19ch @ DMX 30 */
#define DEV_COUNT 3

static show_engine_t engine;
static device_node_t device_nodes[DEV_COUNT];

/* Kept beside the devices so the dump and the patch check can talk about a
 * fixture without walking the engine's list. */
static struct
{
    const char *label;
    uint32_t address;
    uint32_t chan_count;
} patched[DEV_COUNT];
static uint32_t patch_count;

static void patch_device(show_engine_t *e, const profile_t *profile,
                         const char *label, uint32_t address)
{
    device_node_t *node;
    device_t *d;
    uint32_t last = address + profile->chan_count - 1;

    if (patch_count >= DEV_COUNT)
    {
        printk("PATCH ERROR: raise DEV_COUNT, %s does not fit\n", label);
        return;
    }

    /* engine_tick() bounds-checks dmx_chan but writes dmx_chan + dmx_offset
     * into a 513-byte array, so a fixture patched near the top of the universe
     * walks off the end of it. Catch that here instead. */
    if (address < 1 || last > 512)
        printk("PATCH ERROR: %s at %u runs to %u, outside 1..512\n",
               label, address, last);

    for (uint32_t i = 0; i < patch_count; i++)
        if (address <= patched[i].address + patched[i].chan_count - 1 &&
            patched[i].address <= last)
            printk("PATCH ERROR: %s at %u..%u overlaps %s at %u\n",
                   label, address, last, patched[i].label, patched[i].address);

    node = &device_nodes[patch_count];
    d = &node->device;
    memset(d, 0, sizeof(*d));
    d->dmx_offset = address - 1; /* dmx_chan[] is 1-based within the fixture */
    d->dmx_chan_count = profile->chan_count;
    for (uint32_t prop = 0; prop < PROPERTY_COUNT; prop++)
        d->dmx_chan[prop] = profile->chan[prop];

    patched[patch_count].label = label;
    patched[patch_count].address = address;
    patched[patch_count].chan_count = profile->chan_count;

    list_add_tail(&node->list, &e->device_list_head.head);
    printk("patched device %u \"%s\": %s at DMX %u..%u\n",
           patch_count, label, profile->name, address, last);
    patch_count++;
}

/* --------------------------------------------------------------------------
 * The show.
 *
 * main.c swept pan and tilt together off one counter and mirrored fixture B's
 * pan against fixture A's. Same character here, but as cues with fade times,
 * so what moves the lights is engine_tick()'s interpolation.
 *
 * Shape: preset, open, colour, a long cross, the three heads answering each
 * other in turn, gobo change, dip, snap back, a slow drift home, blackout,
 * repeat. One pass is about 86 s. Cues 1, 8 and 11 have a zero duration and
 * take the snap branch of engine_tick(); everything else fades.
 *
 * A cue carries only what it changes -- device_t.dmx_val persists -- so cue 1
 * sets the whole rig and the rest only move what they need to. Cues 5, 6 and 7
 * each touch one fixture, which is where that shows up most clearly.
 * ----------------------------------------------------------------------- */
typedef struct
{
    uint32_t device_id;
    uint32_t property;
    uint32_t value;
} step_t;

typedef struct
{
    uint32_t cue_number;
    const char *name;
    uint32_t fade_ms; /* becomes cue_t.duration */
    uint32_t hold_ms; /* dwell after the fade lands, before the next GO */
    const step_t *steps;
    uint32_t step_count;
} cue_spec_t;

/* Everything the rig can do, so the rest of the show only has to move. C has
 * no shutter to open and starts centred with its zoom at mid. */
static const step_t cue1_steps[] = {
    {DEV_A, DIMMER, 255}, {DEV_A, SHUTTER, 0}, {DEV_A, GOBOS, 10},
    {DEV_A, COLOR, 0},    {DEV_A, PAN, 0},     {DEV_A, TILT, 0},
    {DEV_B, DIMMER, 255}, {DEV_B, SHUTTER, 0}, {DEV_B, GOBOS, 10},
    {DEV_B, COLOR, 0},    {DEV_B, PAN, 255},   {DEV_B, TILT, 0},
    {DEV_C, DIMMER, 255}, {DEV_C, FOCUS, 128}, {DEV_C, GOBOS, 0},
    {DEV_C, COLOR, 0},    {DEV_C, PAN, 128},   {DEV_C, TILT, 128},
    {DEV_C, SHUTTER, C_STROBE_OPEN},
};

/* Long open, heads sweeping apart and up. */
static const step_t cue2_steps[] = {
    {DEV_A, PAN, 255}, {DEV_A, TILT, 200},
    {DEV_B, PAN, 0},   {DEV_B, TILT, 200},
    {DEV_C, PAN, 60},  {DEV_C, TILT, 200},
};

/* Colour only -- positions hold, which is the cheapest proof that a cue
 * touching one property leaves the rest of the device alone. */
static const step_t cue3_steps[] = {
    {DEV_A, COLOR, 40}, {DEV_B, COLOR, 40}, {DEV_C, COLOR, 40},
};

/* The slow cross back. Longest move in the show. */
static const step_t cue4_steps[] = {
    {DEV_A, PAN, 0},   {DEV_A, TILT, 60},
    {DEV_B, PAN, 255}, {DEV_B, TILT, 60},
    {DEV_C, PAN, 200}, {DEV_C, TILT, 60},
};

/* A alone. B and C hold wherever cue 4 left them. */
static const step_t cue5_steps[] = {
    {DEV_A, PAN, 128}, {DEV_A, TILT, 128}, {DEV_A, COLOR, 90},
};

/* B answers. */
static const step_t cue6_steps[] = {
    {DEV_B, PAN, 128}, {DEV_B, TILT, 128}, {DEV_B, COLOR, 90},
};

/* C answers, and opens its zoom right out -- the one cue that drives the new
 * fixture's 13th channel, so it is the one to watch if the mapping is wrong. */
static const step_t cue7_steps[] = {
    {DEV_C, FOCUS, 255}, {DEV_C, PAN, 128}, {DEV_C, TILT, 100},
};

/* Gobo snap -- a wheel has no meaningful in-between, so this one is a hard
 * cut on purpose. */
static const step_t cue8_steps[] = {
    {DEV_A, GOBOS, 60}, {DEV_B, GOBOS, 60}, {DEV_C, GOBOS, 30},
};

/* Back out to a tight group, picking up a new colour. A and B mirror around
 * centre and C splits them. */
static const step_t cue9_steps[] = {
    {DEV_A, PAN, 100}, {DEV_A, TILT, 180}, {DEV_A, COLOR, 20},
    {DEV_B, PAN, 156}, {DEV_B, TILT, 180}, {DEV_B, COLOR, 20},
    {DEV_C, PAN, 128}, {DEV_C, TILT, 180}, {DEV_C, COLOR, 20},
};

/* Slow dip, then a hard snap back up. Same property, both branches. */
static const step_t cue10_steps[] = {
    {DEV_A, DIMMER, 40}, {DEV_B, DIMMER, 40}, {DEV_C, DIMMER, 40},
};

static const step_t cue11_steps[] = {
    {DEV_A, DIMMER, 255}, {DEV_B, DIMMER, 255}, {DEV_C, DIMMER, 255},
};

/* The long drift home: everything back to the cue 1 look, over 10 s. */
static const step_t cue12_steps[] = {
    {DEV_A, PAN, 0},   {DEV_A, TILT, 0},   {DEV_A, COLOR, 0}, {DEV_A, GOBOS, 10},
    {DEV_B, PAN, 255}, {DEV_B, TILT, 0},   {DEV_B, COLOR, 0}, {DEV_B, GOBOS, 10},
    {DEV_C, PAN, 128}, {DEV_C, TILT, 128}, {DEV_C, COLOR, 0}, {DEV_C, GOBOS, 0},
    {DEV_C, FOCUS, 128},
};

/* Out. Cue 1 snaps the dimmers back, so the loop point is obvious. */
static const step_t cue13_steps[] = {
    {DEV_A, DIMMER, 0}, {DEV_B, DIMMER, 0}, {DEV_C, DIMMER, 0},
};

#define CUE(n, label, fade, hold, steps) \
    {n, label, fade, hold, steps, ARRAY_SIZE(steps)}

static const cue_spec_t show[] = {
    CUE(1, "preset", 0, 3000, cue1_steps),
    CUE(2, "open sweep", 6000, 3000, cue2_steps),
    CUE(3, "colour wash", 4000, 3000, cue3_steps),
    CUE(4, "slow cross", 8000, 3000, cue4_steps),
    CUE(5, "A solo", 3000, 2500, cue5_steps),
    CUE(6, "B answers", 3000, 2500, cue6_steps),
    CUE(7, "C zoom", 4000, 2500, cue7_steps),
    CUE(8, "gobo snap", 0, 2500, cue8_steps),
    CUE(9, "tight group", 5000, 3000, cue9_steps),
    CUE(10, "dip", 2000, 2000, cue10_steps),
    CUE(11, "snap restore", 0, 3000, cue11_steps),
    CUE(12, "drift home", 10000, 3000, cue12_steps),
    CUE(13, "out", 5000, 3000, cue13_steps),
};

static const char *cue_name(uint32_t cue_number)
{
    for (uint32_t i = 0; i < ARRAY_SIZE(show); i++)
        if (show[i].cue_number == cue_number)
            return show[i].name;
    return "?";
}

#define MAX_TRANSITIONS 96

static cue_node_t cue_nodes[ARRAY_SIZE(show)];
static transition_node_t transition_nodes[MAX_TRANSITIONS];
static uint32_t transition_used;

static void build_show(show_engine_t *e)
{
    init_cue_list(&e->cue_list_head, "enginetest");

    for (uint32_t i = 0; i < ARRAY_SIZE(show); i++)
    {
        const cue_spec_t *spec = &show[i];
        cue_node_t *cn = &cue_nodes[i];

        cn->cue.cue_number = spec->cue_number;
        cn->cue.duration = spec->fade_ms;
        INIT_LIST_HEAD(&cn->cue.head);

        for (uint32_t s = 0; s < spec->step_count; s++)
        {
            transition_node_t *tn;

            if (transition_used >= MAX_TRANSITIONS)
            {
                printk("BUG: raise MAX_TRANSITIONS, need > %u\n", MAX_TRANSITIONS);
                return;
            }
            tn = &transition_nodes[transition_used++];
            tn->transition.device_id = spec->steps[s].device_id;
            tn->transition.dmx_property = spec->steps[s].property;
            tn->transition.dmx_value = spec->steps[s].value;
            list_add_tail(&tn->list, &cn->cue.head);
        }

        list_add_tail(&cn->list, &e->cue_list_head.head);
        printk("cue %u \"%s\": %u steps, %u ms fade, %u ms hold\n",
               spec->cue_number, spec->name, spec->step_count,
               spec->fade_ms, spec->hold_ms);
    }
}

/* --------------------------------------------------------------------------
 * Live transition pool.
 *
 * engine_tick() kfree()s a live node once its fade lands, so by the engine's
 * contract these should come from kalloc(). They come from a static pool
 * instead: mem.c starts its arenas at 0xC1010000 and nothing in this tree ever
 * turns the MMU on, so on a 512MB Pi that address is not backed by RAM.
 * Staying off the heap is what lets this test run at all.
 *
 * Reclaim works because list_del() nulls both pointers of the entry it
 * removes, so a slot that is marked used but whose list.next has gone NULL is
 * one the engine has finished with. kfree() on a pool pointer is harmless --
 * it falls off the end of the size-class scan and prints "Aligned allocator
 * free error", one line per completed transition. That noise is expected.
 * ----------------------------------------------------------------------- */
#define MAX_LIVE 48

static live_transition_node_t live_pool[MAX_LIVE];
static uint8_t live_used[MAX_LIVE];

static live_transition_node_t *live_alloc(void)
{
    for (uint32_t i = 0; i < MAX_LIVE; i++)
    {
        if (!live_used[i])
        {
            live_used[i] = 1;
            return &live_pool[i];
        }
    }
    printk("BUG: live transition pool exhausted (%u slots)\n", MAX_LIVE);
    return NULL;
}

static void live_reclaim(void)
{
    for (uint32_t i = 0; i < MAX_LIVE; i++)
        if (live_used[i] && live_pool[i].list.next == NULL)
            live_used[i] = 0;
}

/* --------------------------------------------------------------------------
 * GO.
 * ----------------------------------------------------------------------- */
static cue_t *find_cue(cue_list_t *list, uint32_t number)
{
    for (struct list_head *pos = list->head.next; pos != &list->head; pos = pos->next)
    {
        cue_node_t *node = container_of(pos, cue_node_t, list);
        if (node->cue.cue_number == number)
            return &node->cue;
    }
    return NULL;
}

static int cue_go(show_engine_t *e, uint32_t cue_number)
{
    cue_t *cue = find_cue(&e->cue_list_head, cue_number);
    uint32_t now = timer_get_msec();
    uint32_t fired = 0;

    if (!cue)
    {
        printk("GO: no cue %u\n", cue_number);
        return -1;
    }

    for (struct list_head *pos = cue->head.next; pos != &cue->head; pos = pos->next)
    {
        transition_node_t *tn = container_of(pos, transition_node_t, list);
        device_t *dev = find_device_by_index(&e->device_list_head, tn->transition.device_id);
        live_transition_node_t *ln;

        /* engine_tick() leaks a completed transition whose device is missing:
         * it `continue`s past its own list_del/kfree. Never hand it one. */
        if (!dev)
        {
            printk("GO: cue %u step skipped, no device %u\n",
                   cue_number, tn->transition.device_id);
            continue;
        }

        ln = live_alloc();
        if (!ln)
            break;

        ln->live_transition.transition = &tn->transition;
        ln->live_transition.start_tick = now;
        ln->live_transition.end_tick = now + cue->duration;
        ln->live_transition.start_dmx_value = dev->dmx_val[tn->transition.dmx_property];
        list_add_tail(&ln->list, &e->active_transitions_head.head);
        fired++;
    }

    e->current_cue_number = cue_number;
    printk("GO cue %u \"%s\": %u transitions over %u ms\n",
           cue_number, cue_name(cue_number), fired, cue->duration);
    return 0;
}

/* --------------------------------------------------------------------------
 * Main loop.
 * ----------------------------------------------------------------------- */
static uint32_t cue_index;
static uint32_t next_go_tick;
static uint32_t next_dump_tick;

#define RENDER_PERIOD_US 20000
#define DUMP_PERIOD_MS 1000

static void dump_dmx(show_engine_t *e)
{
    printk("  cue %u \"%s\"\n", e->current_cue_number, cue_name(e->current_cue_number));
    for (uint32_t i = 0; i < patch_count; i++)
    {
        char line[192];
        uint32_t n = 0;

        for (uint32_t c = 0; c < patched[i].chan_count; c++)
            n += snprintf(line + n, sizeof(line) - n, " %u",
                          e->dmx_val[patched[i].address + c]);
        printk("    %s@%u%s\n", patched[i].label, patched[i].address, line);
    }
}

static void arm_next_go(void)
{
    next_go_tick = timer_get_msec() + show[cue_index].fade_ms + show[cue_index].hold_ms;
}

void notmain(void)
{
    uint32_t bytes;

    kalloc_init();

    dmx_gpio_init();
    pcm_clock_init();
    delay_us(1000);

    printk("\n=== engine cue test ===\n");

    init_show_engine(&engine);
    patch_device(&engine, &head_8ch, "A", 1);
    patch_device(&engine, &head_8ch, "B", 12);
    patch_device(&engine, &head_19ch, "C", 30);
    build_show(&engine);

    /* Open dark. dmx_val is all zeros until the first cue fires, so the rig
     * starts from a known state instead of whatever the last run left. */
    bytes = dmx_render_frame(engine.dmx_val) / 8;
    printk("DMX frame %u bytes, starting DMA\n", bytes);
    pcm_dma_start(dmx_frame_buffer, bytes);

    engine_tick(&engine); /* latch current_tick before the first GO */
    cue_index = 0;
    cue_go(&engine, show[cue_index].cue_number);
    arm_next_go();
    next_dump_tick = timer_get_msec() + DUMP_PERIOD_MS;

    while (1)
    {
        uint32_t now;

        delay_us(RENDER_PERIOD_US);

        engine_tick(&engine);
        live_reclaim();

        /* Re-render in place under the running DMA, same as main.c does. The
         * DMA never stops, so a frame caught mid-render carries a mix of old
         * and new slot values for one 22.8 ms frame. Harmless for DMX. */
        dmx_render_frame(engine.dmx_val);

        now = timer_get_msec();

        if ((int32_t)(now - next_go_tick) >= 0)
        {
            cue_index = (cue_index + 1) % ARRAY_SIZE(show);
            cue_go(&engine, show[cue_index].cue_number);
            arm_next_go();
        }

        if ((int32_t)(now - next_dump_tick) >= 0)
        {
            next_dump_tick = now + DUMP_PERIOD_MS;
            dump_dmx(&engine);
        }
    }
}

/* gui_renderers.c calls this and is linked in via COMMON_PIOBJS. */
void render_put_pixel(int x, int y, uint32_t color)
{
}
