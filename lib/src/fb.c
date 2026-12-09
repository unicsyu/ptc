#include <stdint.h>

#include "fb.h"
#include <stdarg.h>
#include "serial.h"
#include "mem.h"

#define PERIPH_BASE 0x20000000
#define MBOX_BASE (PERIPH_BASE + 0xB880)

#define MBOX_READ (*(volatile uint32_t *)(MBOX_BASE + 0x00))
#define MBOX_STATUS (*(volatile uint32_t *)(MBOX_BASE + 0x18))
#define MBOX_WRITE (*(volatile uint32_t *)(MBOX_BASE + 0x20))

#define MBOX_EMPTY 0x40000000
#define MBOX_FULL 0x80000000
#define MBOX_CH_PROP 8
#define ARM_TO_GPU_BUS(addr) ((addr) | 0x40000000)

__attribute__((aligned(16))) volatile uint32_t mbox[40];

static int mailbox_call(uint8_t channel)
{
    uint32_t addr = (uint32_t)(uintptr_t)mbox;

    // must be 16-byte aligned
    if (addr & 0xF)
    {
        return 0;
    }

    uint32_t msg = (ARM_TO_GPU_BUS(addr) & ~0xF) | (channel & 0xF);

    while (MBOX_STATUS & MBOX_FULL)
        ;
    MBOX_WRITE = msg;

    while (1)
    {
        while (MBOX_STATUS & MBOX_EMPTY)
            ;
        uint32_t r = MBOX_READ;
        if (r == msg)
            return 1;
    }
}

volatile uint32_t *fb;
uint32_t pitch;

volatile uint32_t *framebuffer_init()
{
    /* one property request; each tag: id, value size, request code, values */
    static const uint32_t req[] = {
        0x48003, 8, 8, 1280, 720,    /* set physical size */
        0x48004, 8, 8, 1280, 720,    /* set virtual size */
        0x48005, 4, 4, 32,           /* set depth */
        0x48006, 4, 4, 1,            /* set pixel order: RGB */
        0x4800a, 16, 16, 0, 0, 0, 0, /* set overscan (top, bottom, left, right): none, so no black frame */
        0x40001, 8, 4, 16, 0,        /* allocate the framebuffer (alignment in, address out) */
        0x40008, 4, 0, 0,            /* get pitch */
        0,                           /* end tag */
    };
    const uint32_t n = sizeof(req) / sizeof(req[0]);
    mbox[0] = (n + 2) * 4;
    mbox[1] = 0;
    for (uint32_t i = 0; i < n; i++)
        mbox[2 + i] = req[i];

    mailbox_call(MBOX_CH_PROP);

    /* the allocate tag's address and the pitch tag's value */
    uint32_t alloc = 2 + 5 + 5 + 4 + 4 + 7, pch = alloc + 5;
    fb = (volatile uint32_t *)(mbox[alloc + 3] & 0x3FFFFFFF);
    pitch = mbox[pch + 3];
    return fb;
}

void framebuffer_free(void)
{
    mbox[0] = 8 * 4;
    mbox[1] = 0;

    mbox[2] = 0x48001; // release framebuffer
    mbox[3] = 0;
    mbox[4] = 0;

    mbox[5] = 0; // end tag

    // padding to 16-byte align (already fine at 8 words but just in case)
    mbox[6] = 0;
    mbox[7] = 0;

    mailbox_call(MBOX_CH_PROP);

    fb = NULL;
    pitch = 0;
}
