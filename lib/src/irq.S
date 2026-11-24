@ Minimal IRQ support: a vector table copied to 0x0, an IRQ-mode stack, and a
@ stub that calls the C dispatcher irq_handler() (lib/src/irq_c.c).
@ Only IRQ is used; every other exception spins in place.

#define IRQ_STACK_TOP 0x9000000

.section .text
.align 5
vector_table:
    ldr pc, v_reset
    ldr pc, v_undef
    ldr pc, v_swi
    ldr pc, v_pabt
    ldr pc, v_dabt
    ldr pc, v_reset
    ldr pc, v_irq
    ldr pc, v_fiq
v_reset: .word exc_hang
v_undef: .word exc_hang
v_swi:   .word exc_hang
v_pabt:  .word exc_hang
v_dabt:  .word exc_hang
v_irq:   .word irq_entry
v_fiq:   .word exc_hang
vector_table_end:

exc_hang:
    b exc_hang

irq_entry:
    sub   lr, lr, #4
    push  {r0-r3, r12, lr}      @ caller-saved only: the C handler keeps the rest
    bl    irq_handler
    pop   {r0-r3, r12, lr}
    movs  pc, lr                @ return, restoring cpsr from spsr

@ void irq_vectors_install(void): copy the table to 0x0 and give IRQ mode a stack.
.globl irq_vectors_install
irq_vectors_install:
    ldr   r0, =vector_table
    ldr   r1, =vector_table_end
    mov   r2, #0
1:  ldr   r3, [r0], #4
    str   r3, [r2], #4
    cmp   r0, r1
    blo   1b
    mrs   r0, cpsr
    bic   r1, r0, #0x1f
    orr   r1, r1, #0x92         @ IRQ mode, IRQs masked
    msr   cpsr_c, r1
    ldr   sp, =IRQ_STACK_TOP
    msr   cpsr_c, r0
    mov   r0, #0
    mcr   p15, 0, r0, c7, c5, 0 @ invalidate the I-cache (the table is new code)
    bx    lr

.globl irq_enable
irq_enable:
    cpsie i
    bx    lr

.globl irq_disable
irq_disable:
    cpsid i
    bx    lr
