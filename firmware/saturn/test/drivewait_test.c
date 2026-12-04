/*
 * Test cartridge for cdboot_drive_wait in Mednafen:
 *   ssrun --backend stock --cart ar4mp --cart-rom drivewait_test.bin --cue <a game>
 *     --dump 0x02410000:64:file
 * It switches the drive on and waits as the menu does, then leaves big-endian
 * 16-bit words in the Action Replay's RAM: 0xd0d0, the wait's result, the ms it
 * took, the number of status changes, then ms and status for each change.
 * With --swap T:0 the tray is open from T for 1 s: a wait started inside that
 * second ends at once with OPEN (6), as it does on an open tray.
 */
#include "../main.h"

#define OUT ((volatile u16 *)0x22410000)

int _main(void)
{
	/* No CDON: the drive is on, and Mednafen's CD block stops for good at CDB_ResetCD. */
	reset_timer();
	int r = cdboot_drive_wait(15000, NULL);
	int ms = TICK2MS(get_timer());

	OUT[1] = r;
	OUT[2] = ms;
	OUT[3] = cdboot_wait_n;
	for(int i=0; i<cdboot_wait_n; i++){
		OUT[4+i*2] = cdboot_wait_log[i].ms;
		OUT[5+i*2] = cdboot_wait_log[i].st;
	}
	OUT[0] = 0xd0d0;
	while(1);
	return 0;
}

int printk(char *fmt, ...)
{
	return 0;
}

u16 led_bits(void)
{
	return 0;
}
