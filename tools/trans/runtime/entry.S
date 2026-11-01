	.section .text
	.global _start
_start:
	mov.l	r4,@-r15
	mov.l	r5,@-r15
	mov.l	r6,@-r15
	mov.l	r7,@-r15
	mov.l	r0,@-r15
	mov.l	r1,@-r15
	mov.l	r2,@-r15
	mov.l	r3,@-r15
	sts.l	pr,@-r15
	mova	stub_marker,r0
	mov.l	marker_value,r1
	mov.l	r1,@r0

	mov.l	entry_address,r1
	mova	original_bytes,r0
	mov	r0,r2
	mov.l	@r2+,r3
	mov.l	r3,@r1
	add	#4,r1
	mov.l	@r2+,r3
	mov.l	r3,@r1
	add	#4,r1
	mov.l	@r2+,r3
	mov.l	r3,@r1
	mov.l	patch_apply_address,r0
	jsr	@r0
	nop
	mov.l	vblank_install_address,r0
	jsr	@r0
	nop

	/* Purge the master SH-2 cache after writing the game's entry. */
	mov.l	ccr_address,r0
	mov.b	@r0,r1
	mov	r1,r2
	mov	#16,r3
	or	r3,r2
	mov.b	r2,@r0

	lds.l	@r15+,pr
	mov.l	@r15+,r3
	mov.l	@r15+,r2
	mov.l	@r15+,r1
	mov.l	@r15+,r0
	mov.l	@r15+,r7
	mov.l	@r15+,r6
	mov.l	@r15+,r5
	mov.l	entry_address,r4
	jmp	@r4
	mov.l	@r15+,r4

	.global _vblank_handler
_vblank_handler:
	mov.l	r14,@-r15
	mov.l	r0,@-r15
	mov.l	r1,@-r15
	mov.l	r2,@-r15
	mov.l	r3,@-r15
	mov.l	r4,@-r15
	mov.l	r5,@-r15
	mov.l	r6,@-r15
	mov.l	r7,@-r15
	sts.l	pr,@-r15
	sts.l	mach,@-r15
	sts.l	macl,@-r15
	mov.l	vblank_tick_address,r0
	jsr	@r0
	nop
	lds.l	@r15+,macl
	lds.l	@r15+,mach
	lds.l	@r15+,pr
	mov.l	@r15+,r7
	mov.l	@r15+,r6
	mov.l	@r15+,r5
	mov.l	@r15+,r4
	mov.l	@r15+,r3
	mov.l	@r15+,r2
	mov.l	@r15+,r1
	mov.l	@r15+,r0
	mov.l	_old_vblank,r14
	jmp	@r14
	mov.l	@r15+,r14

	.align 2
ccr_address:
	.long 0xfffffe92
patch_apply_address:
	.long _patch_apply
vblank_install_address:
	.long _vblank_install
vblank_tick_address:
	.long _vblank_tick
marker_value:
	.long 0x53545254
	.global stub_marker
stub_marker:
	.long 0
	.global entry_address
entry_address:
	.long 0
	.global original_bytes
original_bytes:
	.space 12
	.global _patch_table_address
_patch_table_address:
	.long 0
	.global _patch_applied
_patch_applied:
	.long 0
	.global _patch_skipped
_patch_skipped:
	.long 0
	.global _old_vblank
_old_vblank:
	.long 0
	.global _vblank_count
_vblank_count:
	.long 0
	.global _cue_word_address
_cue_word_address:
	.long 0
	.global _vdp2_bgon
_vdp2_bgon:
	.long 0
	.global _overlay_enable
_overlay_enable:
	.long 0
	.global _overlay_status
_overlay_status:
	.long 0
	.global _subtitle_table_address
_subtitle_table_address:
	.long 0
	.global _cue_seen_id
_cue_seen_id:
	.long 0
	.global _cue_seen_frame
_cue_seen_frame:
	.long 0
