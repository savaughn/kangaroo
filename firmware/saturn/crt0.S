!
! Start-up for the custom SAROO menu (runs from cartridge CS0).
! Based on Bart Trzynadlowski's public-domain Saturn start-up code, as used
! by SAROO's Firm_Saturn; the exception stubs are dropped.
!

.section .text

.global start
.align	4
start:
	bra		_next_start
	nop

_next_start:
	! Disable interrupts
	mov     #0xf,r0
	shll2   r0
	shll2   r0
	ldc     r0,sr

	! Cartridge bus timing for running the menu from CS0
	mov.l   asr0_ptr, r0
	mov.l	asr0_val, r1
	mov.l	r1, @r0
	mov		#0x13, r1
	mov.l	r1, @(8,r0)

	! Clear BSS
	mov.l   bss_start,r0
	mov.l   bss_end,r1
	mov     #0,r2
1:
	mov.b   r2,@r0
	add     #1,r0
	cmp/hs  r1,r0
	bf		1b

	mov.l   stack_ptr,r15
	mov.l   main_ptr,r0
	jsr		@r0
	nop

	mov     #0xf,r0
	shll2   r0
	shll2   r0
	ldc     r0,sr
end:
	bra     end
	nop

.align	4
main_ptr:   .long __main
stack_ptr:  .long __stack_end
bss_start:  .long __bss_start
bss_end:    .long __bss_end
asr0_ptr:   .long 0x25fe00b0
asr0_val:   .long 0x38803880


!
! Boot handover, copied to work RAM before it runs: the MCU may overwrite
! CS0 (ROM-cartridge games) while this waits.
!
!   r4 = MC_BOOT argument, r5 = final SS_CTRL value
!
! Asks the MCU to hand over, waits for the ack, sets the cartridge mode and
! resets the Saturn with SMPC SYSRES. The stock BIOS takes it from there.
!
.global _boot_stub
.global _boot_stub_end
.align 4
_boot_stub:
	mov.l   L_ctrl, r1
	mov.l   L_arg, r2
	mov.l   L_cmd, r3
	mov.w   r4, @r2
	mov.l   L_boot, r0
	mov.w   r0, @r3
1:
	mov.w   @r3, r0
	extu.w  r0, r0
	tst     r0, r0
	bf      1b
	mov.w   r5, @r1

	mov.l   L_sf, r1
2:
	mov.b   @r1, r0
	tst     #1, r0
	bf      2b
	mov     #1, r0
	mov.b   r0, @r1
	mov.l   L_comreg, r2
	mov     #0x0d, r0
	mov.b   r0, @r2
3:
	bra     3b
	nop

.align 4
L_ctrl:   .long 0x25897004
L_arg:    .long 0x25897014
L_cmd:    .long 0x25897010
L_boot:   .long 0x00000105
L_sf:     .long 0x20100063
L_comreg: .long 0x2010001f
_boot_stub_end:
