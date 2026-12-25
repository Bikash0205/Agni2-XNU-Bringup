/*
 * Lava Agni 2 5G (LXX504, MT6877) — 3-second LK jump & display truth test.
 * Matches stock ARM64 Image header (code0=0xfa405a4d, res5=0x40),
 * paints 0x7ba10000 (pitch 4352) bright neon green (#00E676), kicks
 * DISP_MUTEX0 + DSI0_START, waits ~3s, then calls PSCI_SYSTEM_RESET.
 */
	.section .text.head, "ax"
	.globl _head
_head:
	.long	0xfa405a4d		/* code0: MZ stub matching stock kernels */
	b	_start			/* code1: jump to _start */
	.quad	0			/* text_offset */
	.quad	0x10000			/* image_size */
	.quad	0xa			/* flags: LE, 4K pages, place anywhere */
	.quad	0			/* res2 */
	.quad	0			/* res3 */
	.quad	0			/* res4 */
	.ascii	"ARM\x64"		/* magic */
	.long	0x40			/* res5: PE offset matching stock */

	.text
	.globl _start
_start:
	msr	daifset, #0xf

	/* Disable MT6877 watchdog */
	ldr	x0, =0x10007000
	ldr	w1, =0x22000000
	str	w1, [x0]
	dsb	sy

	/* Paint 0x7ba10000, 1080x2400, pitch 4352 bright NEON GREEN (#00E676) */
	ldr	x0, =0x7ba10000
	ldr	w1, =0xff00e676
	mov	w2, #2400		/* height */
row_loop:
	mov	x3, x0
	mov	w4, #1080		/* width */
col_loop:
	str	w1, [x3], #4
	subs	w4, w4, #1
	b.ne	col_loop
	add	x0, x0, #4096		/* stride = 4352 */
	add	x0, x0, #256
	subs	w2, w2, #1
	b.ne	row_loop
	dsb	sy

	/* Kick DISP_MUTEX0 (0x14001020) and DSI0_START (0x14013000) */
	ldr	x0, =0x14001020
	mov	w1, #1
	str	w1, [x0]
	ldr	x0, =0x14013000
	ldr	w1, [x0]
	bic	w1, w1, #1
	str	w1, [x0]
	dsb	sy
	orr	w1, w1, #1
	str	w1, [x0]
	dsb	sy

	/* Wait ~3 seconds */
	ldr	x2, =0x18000000
delay_loop:
	subs	x2, x2, #1
	b.ne	delay_loop

	/* PSCI_SYSTEM_RESET (0x84000009) via SMC */
	ldr	x0, =0x84000009
	mov	x1, #0
	mov	x2, #0
	mov	x3, #0
	smc	#0

	/* Fallback: trigger MTK WDT software reset */
	ldr	x0, =0x10007014
	ldr	w1, =0x1209
	str	w1, [x0]
hang:
	b	hang
