/*
 * GCC replacement for the armcc Reset_Handler + __main pair.
 *
 * SAROO's flash bootloader copies mcuapp.bin to ITCM at 0x00000000, loads
 * MSP from word 0 and jumps to word 1, so .data is copied from its load
 * address in ITCM to DTCM here.
 */
#include <stdint.h>

extern uint32_t _sidata, _sdata, _edata, _sbss, _ebss;

void SystemInit(void);
int main(void);

void Reset_Handler(void)
{
	uint32_t *src, *dst;

	SystemInit();

	for (src = &_sidata, dst = &_sdata; dst < &_edata;)
		*dst++ = *src++;
	for (dst = &_sbss; dst < &_ebss;)
		*dst++ = 0;

	main();
	for (;;)
		;
}
