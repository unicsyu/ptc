/*
 * findchan.c -- find out which DMX channel gates a fixture's output.
 *
 * For when a head moves but will not light, and you do not have the manual.
 * Movement landing means the address, the offsets and the DMX path are all
 * fine, so what is left is a channel sitting at a value that gates the light:
 * a closed shutter, an unstruck lamp, a dimmer-mode channel.
 *
 * This parks the fixture at the values already known to work, then walks the
 * channels you have not mapped, one at a time, holding each at a test value
 * for a few seconds and printing what it is doing. Watch the light. When it
 * does something, the line on screen names the channel and the value.
 *
 * Point it at a new fixture by editing PROBE_ADDRESS, PROBE_CHANNELS, known[]
 * and probe_channels[] below. Nothing else in the file is fixture-specific.
 * Getting known[] right first matters: a channel that gates output, left at a
 * value that closes it, makes every probe below it look like it does nothing.
 *
 *   make findchan
 *
 * This talks to raw DMX slots, not the engine -- it is a hardware probe, so
 * there is no point putting the engine between you and the wire.
 *
 * ---------------------------------------------------------------------------
 * BEFORE YOU RUN IT
 * ---------------------------------------------------------------------------
 * This writes values to channels whose function is unknown. On many moving
 * heads one channel is a control or reset channel, and a high value there can
 * trigger a reset, douse the lamp, or in a few cases write factory settings.
 * The sweep goes low to high for that reason, and prints every value before
 * driving it, so you can stop it if the head starts doing something you did
 * not ask for. If you have the manual, read it instead of running this.
 */

#include "types.h"

#include <stdint.h>
#include "regs.h"
#include "cstr.h"
#include "pictl.h"
#include "mem.h"
#include "pcm.h"
#include "dmx.h"

/* --------------------------------------------------------------------------
 * The fixture under test.
 * ----------------------------------------------------------------------- */
#define PROBE_ADDRESS 30
#define PROBE_CHANNELS 19

/* What is already known to work, 1-based within the fixture. Held steady for
 * the whole sweep so the only thing changing is the channel being probed. */
static const uint8_t known[PROBE_CHANNELS + 1] = {
    [1] = 128,  /* pan, centre          */
    [2] = 128,  /* tilt, centre         */
    [7] = 255,  /* strobe, open at 255  */
    [8] = 255,  /* dimmer, full         */
    [9] = 0,    /* colour, open white   */
    [11] = 0,   /* gobo, open           */
    [13] = 128, /* zoom, mid            */
};

/*
 * The channels still worth a look. Every one of the 19 is named now, so this
 * is no longer a hunt for a missing channel -- it is for seeing what the
 * effects channels actually do, and for confirming the map holds where the
 * show never drives it.
 *
 * 16 is lamp control and is deliberately NOT probed. Those channels carry
 * lamp-off and reset in their upper ranges, which is the one thing here that
 * can do more than look wrong. Add it only with the manual open.
 */
static const uint8_t probe_channels[] = {6, 14, 15, 17, 18, 19};

/* Low to high: the common "open" band at 32-63 comes up before anything that
 * might be a reset at the top of a control channel. 64-95 is often a strobe
 * rate, so flashing counts as a hit too. */
static const uint8_t probe_values[] = {48, 96, 160, 255};

#define STEP_MS 2500
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))

static uint8_t frame[DMX_SLOTS];

/* Load the known-good values, leaving every unmapped channel at 0. */
static void park(void)
{
    memset(frame, 0, sizeof(frame)); /* slot 0 is the start code, keep it 0 */
    for (uint32_t c = 1; c <= PROBE_CHANNELS; c++)
        frame[PROBE_ADDRESS + c - 1] = known[c];
}

/* The DMA loops dmx_frame_buffer forever, so pushing a new frame is just a
 * re-render over the top of it. */
static void hold(uint32_t ms)
{
    dmx_render_frame(frame);
    for (uint32_t i = 0; i < ms; i += 20)
        delay_us(20000);
}

void notmain(void)
{
    uint32_t bytes;

    dmx_gpio_init();
    pcm_clock_init();
    delay_us(1000);

    printk("\n=== findchan: probing fixture at DMX %u..%u ===\n",
           PROBE_ADDRESS, PROBE_ADDRESS + PROBE_CHANNELS - 1);
    printk("watch the light; the line on screen is what is driving it\n");

    park();
    bytes = dmx_render_frame(frame) / 8;
    pcm_dma_start(dmx_frame_buffer, bytes);

    while (1)
    {
        /* Reference step: everything known, nothing probed. If the head lights
         * here then it was never the unmapped channels. */
        printk("\n-- baseline: known channels only, all others 0 --\n");
        park();
        hold(STEP_MS);

        for (uint32_t i = 0; i < ARRAY_SIZE(probe_channels); i++)
        {
            uint32_t ch = probe_channels[i];

            for (uint32_t v = 0; v < ARRAY_SIZE(probe_values); v++)
            {
                park();
                frame[PROBE_ADDRESS + ch - 1] = probe_values[v];
                printk("  channel %u (DMX %u) = %u\n",
                       ch, PROBE_ADDRESS + ch - 1, probe_values[v]);
                hold(STEP_MS);
            }
        }

        printk("\n-- sweep complete, repeating --\n");
    }
}

/* gui_renderers.c calls this and is linked in via COMMON_PIOBJS. */
void render_put_pixel(int x, int y, uint32_t color)
{
}
