/*
 * Lava Agni 2 5G (LXX504, MT6877) — Minimal XNU Boot Shim Entry
 * ARM64 Linux Image header so MediaTek LK boots us cleanly.
 */
	.section .text.head, "ax"
	.globl _head
_head:
	.long	0xfa405a4d		/* code0: MZ stub REQUIRED by MT6877 LK/GenieZone */
	b	_start			/* code1: branch to _start */
	.quad	0			/* text_offset */
	.quad	_end			/* image_size (linked at 0) */
	.quad	0xa			/* flags: LE, 4K pages, place anywhere */
	.quad	0			/* res2 */
	.quad	0			/* res3 */
	.quad	0			/* res4 */
	.ascii	"ARM\x64"		/* magic */
	.long	0x40			/* res5: PE offset matching stock kernels */

	.text
	.globl _start
_start:
	msr	daifset, #0xf
	mov	x19, x0			/* DTB pointer from MTK LK (expected 0x47c80000) */

	/* Disable MT6877 TOPRGU watchdog FIRST (matches verified truth_test.S) */
	ldr	x0, =0x10007000
	ldr	w1, =0x22000000
	str	w1, [x0]
	dsb	sy

	/* Instant asm Stage 1: paint 0x7ba10000 (pitch 4352) NEON GREEN (#00E676)
	 * BEFORE touching sctlr, sp, .bss, or dtb! */
	ldr	x0, =0x7ba10000
	ldr	w1, =0xff00e676
	mov	w2, #2400
10:	mov	x3, x0
	mov	w4, #1080
11:	str	w1, [x3], #4
	subs	w4, w4, #1
	b.ne	11b
	add	x0, x0, #4096
	add	x0, x0, #256
	subs	w2, w2, #1
	b.ne	10b
	dsb	sy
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

	/* Drop MMU and D-cache if left enabled at EL2/EL1 */
	mrs	x0, CurrentEL
	and	x0, x0, #0xC
	cmp	x0, #0x8
	b.eq	1f
	cmp	x0, #0x4
	b.eq	2f
	b	3f
1:
	mrs	x0, sctlr_el2
	bic	x0, x0, #1
	bic	x0, x0, #4
	msr	sctlr_el2, x0
	isb
	b	3f
2:
	mrs	x0, sctlr_el1
	bic	x0, x0, #1
	bic	x0, x0, #4
	msr	sctlr_el1, x0
	isb
3:
	dsb	sy

	/* Disable MT6877 TOPRGU watchdog already done at top of _start */

	/* Set up stack right after .bss */
	adr	x1, _stack_top
	mov	sp, x1

	/* Zero .bss */
	adr	x1, _bss_start
	adr	x2, _bss_end
4:	cmp	x1, x2
	b.hs	5f
	str	xzr, [x1], #8
	b	4b
5:
	mov	x0, x19
	bl	xnu_loader_main

6:	/* Fallback spin with watchdog pet */
	ldr	x0, =0x10007008
	mov	w1, #1
	str	w1, [x0]
	wfe
	b	6b
