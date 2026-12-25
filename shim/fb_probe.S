    .section .text.entry,"ax"
    .global _start
_start:
    /* Save LK-supplied FDT pointer (expected 0x47c80000 on LXX504) */
    mov x19, x0
    ldr x0, =0x42000000
    mov sp, x0

    mrs x0, CurrentEL
    and x0, x0, #0xC
    cmp x0, #0x8
    b.eq el2_path
    cmp x0, #0x4
    b.eq el1_path
    cmp x0, #0xC
    b.eq el3_path
    b after_mmu

el2_path:
    ldr x0, =vectors
    msr vbar_el2, x0
    mrs x0, sctlr_el2
    bic x0, x0, #1
    bic x0, x0, #4
    msr sctlr_el2, x0
    isb
    b after_mmu

el1_path:
    ldr x0, =vectors
    msr vbar_el1, x0
    mrs x0, sctlr_el1
    bic x0, x0, #1
    bic x0, x0, #4
    msr sctlr_el1, x0
    isb
    b after_mmu

el3_path:
    ldr x0, =vectors
    msr vbar_el3, x0
    mrs x0, sctlr_el3
    bic x0, x0, #1
    bic x0, x0, #4
    msr sctlr_el3, x0
    isb

after_mmu:
    dsb sy

    /* Disable MT6877 watchdog before C probe */
    ldr x0, =0x10007000
    ldr w1, =0x22000000
    str w1, [x0]
    dsb sy

    mov x0, x19
    bl shim_main

spin_loop:
    ldr x0, =0x10007008
    mov w1, #1
    str w1, [x0]
    mov x2, #0x200000
pet_delay:
    subs x2, x2, #1
    b.ne pet_delay
    b spin_loop

    .section .text.vectors,"ax"
    .align 11
    .global vectors
vectors:
    .rept 16
    b exc_handler
    .space 0x7c, 0
    .endr

    .section .text.handler,"ax"
    .global exc_handler
exc_handler:
    /* Write '!' to UART0 (0x11002000) and spin safely */
    ldr x0, =0x11002000
    mov w1, #0x21
    str w1, [x0]
    dsb sy
exc_spin:
    b exc_spin
