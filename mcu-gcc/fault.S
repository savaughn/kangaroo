/*
 * HardFault entry, ported from SAROO's armcc startup_stm32h750xx.s.
 * Calls do_hardfault(r4_r11, exception_frame) in Main/main.c, which prints
 * the fault registers on UART4.
 */
	.syntax unified
	.thumb

	.global HardFault_Handler
	.type HardFault_Handler, %function
	.thumb_func
HardFault_Handler:
	mrs	r1, msp
	mov	r0, lr
	and	r0, r0, #4		/* EXC_RETURN bit 2: fault on PSP? */
	cbz	r0, 1f
	mrs	r1, psp
1:
	push	{r4-r11}
	mov	r0, sp
	ldr	r2, =do_hardfault
	bx	r2
	.size HardFault_Handler, . - HardFault_Handler
