! Phase 1 of ../REAL_DISC_PACKS.md: stands in for a pack's entry stub in test builds, as
! roo.lang's entry.S does on an image. Leaves a marker, restores the 12 entry bytes,
! purges the master cache and resumes the game. Position independent: copied to BLOB's
! address. probe_pack in savemem.c fills the last 20 bytes.

.section .text
.global _packstub
.global _packstub_end
.align 2
_packstub:
	mov.l	r0,@-r15
	mov.l	r1,@-r15
	mov.l	r2,@-r15
	mov.l	r3,@-r15
	mov.l	mark,r1
	mov.l	stubword,r2
	mov.l	r2,@r1
	mov.l	entry,r1
	mova	orig,r0
	mov.l	@r0+,r2
	mov.l	r2,@r1
	add	#4,r1
	mov.l	@r0+,r2
	mov.l	r2,@r1
	add	#4,r1
	mov.l	@r0+,r2
	mov.l	r2,@r1
	mov.l	ccr,r0
	mov.b	@r0,r1
	mov	#16,r2
	or	r2,r1
	mov.b	r1,@r0
	mov.l	@r15+,r3
	mov.l	@r15+,r2
	mov.l	@r15+,r1
	mov.l	entry,r0
	jmp	@r0
	mov.l	@r15+,r0
.align 2
ccr:
	.long	0xfffffe92
stubword:
	.long	0x53545542
entry:
	.long	0
mark:
	.long	0
orig:
	.long	0,0,0
_packstub_end:
