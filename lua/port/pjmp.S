/*
 * pjmp.S: setjmp/longjmp for Lua's error handling on the Pi (luaconf.h
 * LUAI_THROW / LUAI_TRY). Saves the callee-saved registers r4-r11, sp and lr.
 * Floating point is soft-float, so there are no VFP registers to save.
 * Buffer: pjmp_buf, 12 words (10 used).
 */
.text
.globl pjmp_set
pjmp_set:
    stmia r0, {r4-r11, r13, r14}
    mov r0, #0
    bx lr

.globl pjmp_long
pjmp_long:
    ldmia r0, {r4-r11, r13, r14}
    movs r0, r1
    moveq r0, #1
    bx lr
