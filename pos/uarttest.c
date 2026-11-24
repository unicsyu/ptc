/*
 * uarttest.c -- hardware probe for the PL011 + DMA host link (lib/src/pl011.c).
 *
 *   make -C pos uarttest && pi pos/uarttest.bin < /dev/null
 *   python3 tools/uarttest.py
 *
 * Switches the console from the mini UART to the PL011 at the bootloader baud,
 * then echoes every received byte (RX interrupt) back through TX DMA and prints a status
 * line once a second. The loop sleeps 5 ms between polls on purpose: far
 * longer than the 16-byte FIFO lasts, so lost bytes would mean the RX
 * interrupt is not doing its job. Reboots on 0x04 or after 30 s.
 */
#include "types.h"
#include <stdint.h>
#include "regs.h"
#include "cstr.h"
#include "pictl.h"
#include "pl011.h"

#define BAUD 1152000

static uint8_t pending[PL011_TX_MAX];
static uint32_t npending;

static void queue(const uint8_t *b, uint32_t n)
{
    for (uint32_t i = 0; i < n && npending < sizeof(pending); i++)
        pending[npending++] = b[i];
}

static void flush(void)
{
    if (npending && pl011_tx_start(pending, npending) == 0)
        npending = 0;
}

void notmain(void)
{
    printk("uarttest: switching to PL011\n");
    uint32_t mask = pl011_dma_mask();
    uint32_t clk = pl011_switch(BAUD);

    char line[128];
    snprintf(line, sizeof(line), "PL011 up: uart clk %u Hz, free DMA mask %x\n", clk, mask);
    queue((uint8_t *)line, strlen(line));
    flush();

    uint32_t start = timer_get_msec(), next_status = start + 1000, total = 0;
    while ((int32_t)(timer_get_msec() - start) < 30000)
    {
        uint8_t buf[256];
        uint32_t n;
        while ((n = pl011_read(buf, sizeof(buf))) > 0)
        {
            total += n;
            for (uint32_t i = 0; i < n; i++)
                if (buf[i] == 0x04)
                    goto out;
            queue(buf, n);
        }
        uint32_t now = timer_get_msec();
        if ((int32_t)(now - next_status) >= 0 && !npending)
        {
            next_status = now + 1000;
            snprintf(line, sizeof(line), "\nSTATUS t=%u rx=%u fr=%x err=%u rsr=%x\n", now - start, total, pl011_flags(),
                     pl011_rx_overruns(), pl011_debug());
            queue((uint8_t *)line, strlen(line));
        }
        flush();
        delay_us(5000);
    }
out:
    snprintf(line, sizeof(line), "\nBYE rx=%u errflags=%u dbg=%x\n", total, pl011_rx_overruns(), pl011_debug());
    pl011_tx_blocking((uint8_t *)line, strlen(line));
    pl011_tx_blocking((uint8_t *)"", 0);
    delay_us(20000);
    rpi_reboot();
}

void render_put_pixel(int x, int y, uint32_t color)
{
    (void)x, (void)y, (void)color;
}
