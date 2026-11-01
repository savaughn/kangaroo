! Entry point for a binary loaded by the SAROO menu at 0x06004000.

.section .text.start
.global start
.align 2
start:
	! Interrupts off: we poll everything.
	mov	#0xf, r0
	shll2	r0
	shll2	r0
	ldc	r0, sr

	mov.l	stack_top, r15

	! Clear .bss (word aligned by the linker script).
	mov.l	bss_start, r0
	mov.l	bss_end, r1
	mov	#0, r2
1:
	cmp/hs	r1, r0
	bt	2f
	mov.l	r2, @r0
	bra	1b
	add	#4, r0
2:
	mov.l	main_ptr, r0
	jsr	@r0
	nop
3:
	bra	3b
	nop

.align 2
stack_top:	.long 0x06100000
bss_start:	.long __bss_start
bss_end:	.long __bss_end
main_ptr:	.long _main
