#include "pl011.h"
#include "dma.h"
#include "mailbox.h"
#include "regs.h"
#include "serial.h"
#include "irq.h"

/* ---- PL011 registers (BCM2835 ARM Peripherals, ch. 13) ---- */
#define UART0_BASE 0x20201000u
#define UART0_BUS 0x7E201000u
#define UART_DR (UART0_BASE + 0x00)
#define UART_FR (UART0_BASE + 0x18)
#define UART_IBRD (UART0_BASE + 0x24)
#define UART_FBRD (UART0_BASE + 0x28)
#define UART_LCRH (UART0_BASE + 0x2C)
#define UART_CR (UART0_BASE + 0x30)
#define UART_IFLS (UART0_BASE + 0x34)
#define UART_IMSC (UART0_BASE + 0x38)
#define UART_ICR (UART0_BASE + 0x44)
#define UART_DMACR (UART0_BASE + 0x48)

#define FR_BUSY (1u << 3)
#define FR_RXFE (1u << 4)
#define FR_TXFF (1u << 5)
#define LCRH_FEN (1u << 4)
#define LCRH_WLEN8 (3u << 5)
#define CR_UARTEN (1u << 0)
#define CR_TXE (1u << 8)
#define CR_RXE (1u << 9)
#define IMSC_RXIM (1u << 4)
#define IMSC_RTIM (1u << 6)
#define IFLS_RX_HALF (2u << 3)
#define DMACR_TXDMAE (1u << 1)

/* ---- DMA ---- */
#define DMA_ENABLE_REG (DMA_BASE_ARM + 0xFF0)
#define DMA_CS_WAIT_WRITES (1u << 28)
#define DMA_PERMAP_UART_TX 12

#define GPIO_ALT0 4
#define CLOCK_ID_UART 2
#define UART_CLOCK_HZ 48000000u

void gpio_pin_set_func(uint32_t pin, uint32_t func);
int mailbox_process(mailbox_tag *tag, uint32_t tag_size); /* emmc.c */
void delay_us(uint32_t us);

/* RX ring, filled by the interrupt handler, drained by pl011_read(). */
static volatile uint8_t rx_ring[PL011_RX_RING];
static volatile uint32_t rx_head; /* written only by the handler */
static volatile uint32_t rx_lost;
static volatile uint32_t tx_words[PL011_TX_MAX] __attribute__((aligned(32)));
static dma_cb_t tx_cb __attribute__((aligned(32)));
static uint32_t rx_tail; /* next ring index to read */
static uint32_t tx_started;

static inline void barrier(void)
{
    asm volatile("mcr p15, 0, %0, c7, c10, 4" ::"r"(0) : "memory"); /* DSB */
}

static uint32_t clock_rate(uint32_t tag, uint32_t rate)
{
    struct
    {
        mailbox_tag tag;
        uint32_t id;
        uint32_t rate;
        uint32_t skip_turbo;
    } m;
    m.tag.id = tag;
    m.tag.buffer_size = 12;
    m.tag.value_length = 0;
    m.id = CLOCK_ID_UART;
    m.rate = rate;
    m.skip_turbo = 0;
    mailbox_process((mailbox_tag *)&m, sizeof(m));
    return m.rate;
}

uint32_t pl011_dma_mask(void)
{
    struct
    {
        mailbox_tag tag;
        uint32_t mask;
    } m;
    m.tag.id = RPI_FIRMWARE_GET_DMA_CHANNELS;
    m.tag.buffer_size = 4;
    m.tag.value_length = 0;
    m.mask = 0;
    mailbox_process((mailbox_tag *)&m, sizeof(m));
    return m.mask;
}

static void dma_reset(uint32_t ch)
{
    PUT32(DMA_ENABLE_REG, GET32(DMA_ENABLE_REG) | (1u << ch));
    PUT32(DMA_CS_REG(ch), DMA_CS_RESET);
    delay_us(10);
    PUT32(DMA_CS_REG(ch), DMA_CS_END); /* clear a stale END flag */
}

static void dma_run(uint32_t ch, dma_cb_t *cb)
{
    barrier();
    PUT32(DMA_CONBLK_AD_REG(ch), ARM_TO_DMA_BUS(cb));
    PUT32(DMA_CS_REG(ch), DMA_CS_ACTIVE | DMA_CS_WAIT_WRITES);
}

/* IRQ mode: move the FIFO into the ring. */
static void pl011_irq(void)
{
    while (!(GET32(UART_FR) & FR_RXFE))
    {
        uint32_t w = GET32(UART_DR);
        uint32_t next = (rx_head + 1) % PL011_RX_RING;
        if (next == rx_tail || (w & 0xF00))
            rx_lost++; /* ring full, or overrun/framing/parity/break on this byte */
        if (next != rx_tail)
        {
            rx_ring[rx_head] = (uint8_t)w;
            rx_head = next;
        }
    }
    PUT32(UART_ICR, IMSC_RXIM | IMSC_RTIM);
}

uint32_t pl011_switch(uint32_t baud)
{
    libc_uart_wait_tx(); /* let the last mini-UART bytes out */

    uint32_t clk = clock_rate(RPI_FIRMWARE_GET_CLOCK_RATE, 0);
    if (clk < 16 * baud)
    {
        clock_rate(RPI_FIRMWARE_SET_CLOCK_RATE, UART_CLOCK_HZ);
        clk = clock_rate(RPI_FIRMWARE_GET_CLOCK_RATE, 0);
    }

    PUT32(UART_CR, 0);
    while (GET32(UART_FR) & FR_BUSY)
        ;
    PUT32(UART_LCRH, 0); /* flush the FIFOs */
    PUT32(UART_IMSC, 0);
    PUT32(UART_ICR, 0x7FF);

    /* divisor = clk / (16 * baud), with 6 fraction bits, rounded */
    uint32_t div64 = (clk * 8u / baud + 1u) / 2u;
    PUT32(UART_IBRD, div64 >> 6);
    PUT32(UART_FBRD, div64 & 63u);
    PUT32(UART_LCRH, LCRH_WLEN8 | LCRH_FEN);
    PUT32(UART_IFLS, IFLS_RX_HALF);
    PUT32(UART_DMACR, DMACR_TXDMAE);
    PUT32(UART_CR, CR_UARTEN | CR_TXE | CR_RXE);

    gpio_pin_set_func(14, GPIO_ALT0);
    gpio_pin_set_func(15, GPIO_ALT0);

    /* RX: interrupt on half-full FIFO, and on receive timeout (a FIFO that
     * has data but has been idle for 32 bit times), so the tail of a message
     * never waits. (RX DMA was tried first: the PL011 only requests DMA near
     * a full FIFO, and the DMA engine held bytes back; see CLAUDE.md.) */
    rx_head = rx_tail = 0;
    irq_attach(IRQ_UART0, pl011_irq);
    PUT32(UART_ICR, 0x7FF);
    PUT32(UART_IMSC, IMSC_RXIM | IMSC_RTIM);
    irq_enable();

    dma_reset(PL011_TX_DMA_CHAN);
    tx_started = 0;
    return clk;
}

uint32_t pl011_read(uint8_t *buf, uint32_t max)
{
    uint32_t head = rx_head, n = 0;
    while (n < max && rx_tail != head)
    {
        buf[n++] = rx_ring[rx_tail];
        rx_tail = (rx_tail + 1) % PL011_RX_RING;
    }
    return n;
}

uint32_t pl011_rx_overruns(void) { return rx_lost; }

int pl011_tx_busy(void)
{
    if (!tx_started)
        return 0;
    return (GET32(DMA_CS_REG(PL011_TX_DMA_CHAN)) & DMA_CS_ACTIVE) != 0;
}

int pl011_tx_start(const uint8_t *buf, uint32_t len)
{
    if (pl011_tx_busy() || len > PL011_TX_MAX)
        return -1;
    if (!len)
        return 0;
    for (uint32_t i = 0; i < len; i++)
        tx_words[i] = buf[i];
    PUT32(DMA_CS_REG(PL011_TX_DMA_CHAN), DMA_CS_END);
    tx_cb.ti = DMA_TI_SRC_INC | DMA_TI_DEST_DREQ | DMA_TI_WAIT_RESP | DMA_TI_PERMAP(DMA_PERMAP_UART_TX);
    tx_cb.source_ad = ARM_TO_DMA_BUS(tx_words);
    tx_cb.dest_ad = UART0_BUS;
    tx_cb.txfr_len = len * 4u;
    tx_cb.stride = 0;
    tx_cb.nextconbk = 0;
    tx_cb.reserved1 = tx_cb.reserved2 = 0;
    dma_run(PL011_TX_DMA_CHAN, &tx_cb);
    tx_started = 1;
    return 0;
}

void pl011_tx_blocking(const uint8_t *buf, uint32_t len)
{
    while (pl011_tx_busy())
        ;
    for (uint32_t i = 0; i < len; i++)
    {
        while (GET32(UART_FR) & FR_TXFF)
            ;
        PUT32(UART_DR, buf[i]);
    }
}

uint32_t pl011_flags(void) { return GET32(UART_FR); }

uint32_t pl011_debug(void)
{
    return GET32(UART0_BASE + 0x04) & 0xF; /* RSR: OE BE PE FE */
}
