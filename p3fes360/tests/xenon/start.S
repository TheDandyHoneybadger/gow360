/* Where qemu's pseries machine starts firmware: 64-bit, big-endian, no address translation. The title runs as on the
 * console, in 32-bit mode with 64-bit registers. */
	.section .text.start, "ax"
	.org	0x100
	.globl	_start
_start:
	lis	1, 0x0200
	mfmsr	3
	ori	3, 3, 0x2000		/* floating point */
	oris	3, 3, 0x0200		/* VMX */
	rldicl	3, 3, 0, 1		/* SF off: 32-bit mode */
	mtmsrd	3, 0
	isync
	li	3, 0
	mtspr	256, 3
	bl	k_main
1:	b	1b

/* Every exception says which it was: the vectors leave their number and join. */
	.macro	vector at
	.org	\at
	mfspr	4, 26			/* SRR0 */
	mfspr	5, 19			/* DAR */
	li	3, \at
	b	fault
	.endm
	vector	0x200
	vector	0x300
	vector	0x380
	vector	0x400
	vector	0x480
	vector	0x600
	vector	0x700
	vector	0x800
	vector	0xf20
	vector	0xf40
	.org	0x1000
fault:
	mflr	6
	lis	1, 0x0200
	mfmsr	7
	ori	7, 7, 0x2000
	oris	7, 7, 0x0200
	rldicl	7, 7, 0, 1
	mtmsrd	7, 0
	isync
	bl	k_fault
1:	b	1b

	.globl	k_hcall			/* (number, a, b, c, d) */
k_hcall:
	sc	1
	blr
	.globl	k_run			/* (entry, stack) */
k_run:
	mtctr	3
	mr	1, 4
	lis	13, k_region@ha		/* where the console's processor control region is */
	addi	13, 13, k_region@l
	bctrl
1:	b	1b
	.globl	k_swap			/* (where to keep this stack, the other): what a call keeps, as the console's do */
k_swap:
	stwu	1, -592(1)
	mflr	0
	stw	0, 4(1)
	mfcr	0
	stw	0, 8(1)
	.irp	n, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31
	std	\n, (16 + (\n - 14) * 8)(1)
	stfd	\n, (160 + (\n - 14) * 8)(1)
	li	0, 304 + (\n - 14) * 16
	stvx	\n, 1, 0
	.endr
	stw	1, 0(3)
	mr	1, 4
	.irp	n, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31
	ld	\n, (16 + (\n - 14) * 8)(1)
	lfd	\n, (160 + (\n - 14) * 8)(1)
	li	0, 304 + (\n - 14) * 16
	lvx	\n, 1, 0
	.endr
	lwz	0, 8(1)
	mtcr	0
	lwz	0, 4(1)
	mtlr	0
	addi	1, 1, 592
	blr
	.globl	k_missing		/* r11: the import's place in the runner's table */
k_missing:
	mr	3, 11
	mflr	4
	b	k_no_import
