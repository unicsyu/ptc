#ifndef PL011_H
#define PL011_H
/*
 * PL011 (UART0) with DMA, for the host link (DESIGN_QA F1 = c, R3).
 *
 * The bootloader runs on the mini UART. pl011_switch() takes the pins over:
 * it waits for the mini UART to drain, sets the UART clock through the
 * mailbox, brings the PL011 up at the same baud and moves GPIO 14/15 from
 * ALT5 (mini UART) to ALT0 (PL011). The same USB adapter keeps working.
 *
 * RX: the UART interrupt (FIFO half full, or receive timeout) moves bytes
 * into a ring; pl011_read() drains it.
 * TX: one-shot DMA of a word-expanded copy of the bytes (the DMA engine has
 * no byte width; DR sends bits 7:0 of each word).
 */
#include <stdint.h>

#define PL011_TX_DMA_CHAN 5

#define PL011_RX_RING 4096 /* bytes */
#define PL011_TX_MAX 8192  /* bytes per DMA transfer */

/* Returns the UART clock actually used, in Hz. */
uint32_t pl011_switch(uint32_t baud);

/* Move up to `max` received bytes into buf. Returns the count. */
uint32_t pl011_read(uint8_t *buf, uint32_t max);

/* Received bytes that carried an error flag (overrun, framing, ...). */
uint32_t pl011_rx_overruns(void);

int pl011_tx_busy(void);

/* Start sending len bytes (copied; buf may be reused at once).
 * Returns 0, or -1 if a transfer is running or len > PL011_TX_MAX. */
int pl011_tx_start(const uint8_t *buf, uint32_t len);

/* Wait for any running transfer, then send synchronously (panics, reboot). */
void pl011_tx_blocking(const uint8_t *buf, uint32_t len);

/* Debug: the raw state. */
uint32_t pl011_flags(void);
uint32_t pl011_dma_mask(void); /* channels the firmware leaves free */
uint32_t pl011_debug(void);

#endif
