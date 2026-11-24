#ifndef IRQ_H
#define IRQ_H
/*
 * Minimal IRQ support (lib/src/irq.S, irq_c.c). Only the PL011 uses it.
 * Interrupt numbers are the BCM2835 GPU IRQ numbers (0..63).
 */
#include <stdint.h>

#define IRQ_UART0 57

typedef void (*irq_fn_t)(void);

void irq_vectors_install(void);
void irq_enable(void);  /* cpsie i */
void irq_disable(void); /* cpsid i */

/* Route IRQ `n` to `fn` and unmask it in the interrupt controller.
 * Installs the vector table on first use. */
void irq_attach(uint32_t n, irq_fn_t fn);

#endif
