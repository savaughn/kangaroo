! Start-up for the cart loader, loaded by the BIOS at 0x06004000 as the
! disc's first-read file. Checks the RAM cart, copies the program's cart part
! there (ldscript), clears its bss and runs it on a stack at the cart's top.
.section .text
.global start
.align 4
start:
	mov.l   sr_val, r0
	ldc     r0, sr              ! interrupts off
	mov.l   stack_low, r15
	mov.l   cart_ok_p, r0
	jsr     @r0
	nop
	mov     r0, r4
	cmp/eq  #4, r0
	bt      have_cart
	mov.l   nocart_p, r0
	jsr     @r0
	nop
1:	bra     1b
	nop

have_cart:
	mov.l   cart_lma, r1
	mov.l   cart_start, r2
	mov.l   cart_end, r3
2:	cmp/hs  r3, r2
	bt      3f
	mov.l   @r1+, r0
	mov.l   r0, @r2
	bra     2b
	add     #4, r2
3:	mov.l   bss_start, r2
	mov.l   bss_end, r3
	mov     #0, r0
4:	cmp/hs  r3, r2
	bt      5f
	mov.l   r0, @r2
	bra     4b
	add     #4, r2
5:	mov.l   ccr, r1             ! purge the cache before running the copy
	mov.b   @r1, r0
	or      #0x10, r0
	mov.b   r0, @r1
	mov.l   stack_cart, r15
	mov.l   main_p, r0
	jsr     @r0
	nop
6:	bra     6b
	nop

.align 4
sr_val:     .long 0xf0
stack_low:  .long 0x060f0000
stack_cart: .long 0x02800000
cart_ok_p:  .long _cart_ok
nocart_p:   .long _nocart_main
main_p:     .long _cart_main
cart_lma:   .long __cart_lma
cart_start: .long __cart_start
cart_end:   .long __cart_end
bss_start:  .long __bss_start
bss_end:    .long __bss_end
ccr:        .long 0xfffffe92
