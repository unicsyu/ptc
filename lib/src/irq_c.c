#include "irq.h"
#include "regs.h"
#include "mem.h"

#define IRQ_PENDING1 0x2000B204u
#define IRQ_PENDING2 0x2000B208u
#define IRQ_ENABLE1 0x2000B210u
#define IRQ_ENABLE2 0x2000B214u

static irq_fn_t handlers[64];
static int installed;

void irq_attach(uint32_t n, irq_fn_t fn)
{
    if (n >= 64)
        return;
    if (!installed)
    {
        irq_vectors_install();
        invalidate_icache(); /* the vectors are new code at 0x0 */
        installed = 1;
    }
    handlers[n] = fn;
    PUT32(n < 32 ? IRQ_ENABLE1 : IRQ_ENABLE2, 1u << (n % 32));
}

/* Called from irq_entry in irq.S, in IRQ mode. */
void irq_handler(void)
{
    uint32_t p[2] = {GET32(IRQ_PENDING1), GET32(IRQ_PENDING2)};
    for (uint32_t w = 0; w < 2; w++)
        while (p[w])
        {
            uint32_t bit = __builtin_ctz(p[w]);
            p[w] &= p[w] - 1;
            irq_fn_t fn = handlers[w * 32 + bit];
            if (fn)
                fn();
        }
}
