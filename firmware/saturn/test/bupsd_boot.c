/*
 * Test cartridge for the real boot path (ssrun --backend saroo --cart ar4mp
 * --cart-rom bupsd_boot.bin --cue <a game>): what menu.c's game_boot does, in
 * the same order. A formatted card goes into the SAROO RAM window (the MCU's
 * part), the hook goes in, and the BIOS boots the disc. ssrun --dump of the
 * vector (0x06000358) at several times shows when the BIOS takes the hook out
 * again (it does, when its disc boot restarts it: SD_SAVES.md, Findings).
 * Card byte +6 counts how many times the BIOS started this cartridge.
 */
#include "../main.h"
#include "../smpc.h"

int bupsd_install(void);
int cdboot_auth(void);
int cdboot_read_ip(void);
int cdboot_boot(int area);
int cdboot_drive_status(void);

#define CARD ((volatile u8 *)0x22800000)

int _main(void)
{
	int i, s;

	CARD[6]++;                    /* how many times the BIOS has started this cartridge */
	for(i=0; i<0x200; i++)
		CARD[2*i+1] = "BackUpRam Format"[i&15];
	bupsd_install();
	smpc_cmd(CDON);
	for(i=0; i<0x1000000 && cdboot_drive_status()==STATUS_BUSY; i++);
	s = cdboot_auth();
	if(s==4 || s==2){
		cdboot_read_ip();
		cdboot_boot(smpc_area());
	}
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
