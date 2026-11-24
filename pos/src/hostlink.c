#include "hostlink.h"
#include "link.h"
#include "pl011.h"
#include "cstr.h"
#include "pictl.h"

#define STATE_BUF (128 * 1024)

static uint8_t txq[PL011_TX_MAX];
static uint32_t txq_len;
static uint8_t state_buf[STATE_BUF], upload_buf[STATE_BUF];
static link_pi_t lp;
static int up;

/* Hand the queue to DMA when it is idle (pl011_tx_start copies it). */
static void kick(void)
{
    if (txq_len && pl011_tx_start(txq, txq_len) == 0)
        txq_len = 0;
}

static uint32_t q_room(void *ctx)
{
    (void)ctx;
    if (txq_len)
        kick();
    return sizeof(txq) - txq_len;
}

static void q_send(void *ctx, const uint8_t *b, uint32_t n)
{
    (void)ctx;
    memcpy(txq + txq_len, b, n);
    txq_len += n;
}

static void log_hook(const char *text)
{
    if (up)
        linkpi_log(&lp, text);
}

/* Real milliseconds since boot (timer_get_msec counts 1.024 ms units). */
static uint32_t uptime_ms(void)
{
    uint32_t t = timer_get_msec();
    return t / 125 * 128 + t % 125 * 128 / 125;
}

void hostlink_init(show_engine_t *e, uint32_t dmx_hz)
{
    printk("hostlink: switching the console to the PL011 at %u baud\n", HOSTLINK_BAUD);
    pl011_switch(HOSTLINK_BAUD);
    linkpi_init(&lp, e, (link_io_t){q_room, q_send, 0}, state_buf, upload_buf, sizeof(state_buf));
    lp.dmx_hz = dmx_hz;
    up = 1;
    printk_hook = log_hook;
    printk("hostlink: up\n");
}

void hostlink_poll(uint32_t now_ms)
{
    uint8_t buf[256];
    uint32_t n;
    while ((n = pl011_read(buf, sizeof(buf))) > 0)
        linkpi_rx(&lp, buf, n);
    if (pl011_rx_overruns())
    {
        static uint32_t reported;
        if (pl011_rx_overruns() != reported)
        {
            reported = pl011_rx_overruns();
            printk("hostlink: %u received bytes lost or damaged so far\n", reported);
        }
    }
    lp.uptime_ms = uptime_ms();
    linkpi_poll(&lp, now_ms);
    kick();
}
