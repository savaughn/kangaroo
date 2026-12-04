/*
 * Test cartridge for cdboot.c in Mednafen (ssrun --cart ar4mp --cart-rom).
 * Boots the disc through the loader; on failure the back screen's colour
 * (RGB555) gives the stage in red (8 auth, 16 IP read, 24 loadcd_boot
 * returned) and minus the error code in green.
 * The codes are also left at 0x002ffff0 (auth, read, boot) and sent as a
 * Get Status command with CR2-CR4 = auth, read, boot, which cdb.log shows.
 */
#include "../main.h"
#include "../smpc.h"

int cdboot_auth(void);
int cdboot_read_ip(void);
int cdboot_boot(int area);
int cdboot_drive_status(void);

static void fail(u16 rgb)
{
	/* Get Status with the results in CR2-CR4, for cdb.log. */
	volatile int *res = (volatile int *)0x002ffff0;
	HIRQ = ~HIRQ_CMOK;
	CR1 = 0x0000; CR2 = res[0]; CR3 = res[1]; CR4 = res[2];
	while(!(HIRQ&HIRQ_CMOK));

	*(volatile u16 *)0x25e7fffe = rgb;              /* back colour in VRAM */
	*(volatile u16 *)0x25f800ac = 0x0003;           /* BKTAU */
	*(volatile u16 *)0x25f800ae = 0xffff;           /* BKTAL */
	*(volatile u16 *)0x25f80000 = 0x8000;           /* TVMD: display on */
	while(1);
}

int _main(void)
{
	volatile int *res = (volatile int *)0x002ffff0;
	res[0] = res[1] = res[2] = 0x7777;
	int area = smpc_area();
	res[3] = area;
	smpc_cmd(CDON);
	for(int i=0; i<0x1000000 && cdboot_drive_status()==STATUS_BUSY; i++);

	res[0] = cdboot_auth();
	if(res[0]!=4 && res[0]!=2)
		fail(0x8000 | 8 | (((-res[0])&31)<<5));
	res[1] = cdboot_read_ip();
	if(res[1])
		fail(0x8000 | 16 | (((-res[1])&31)<<5));
	res[2] = cdboot_boot(area);
	fail(0x8000 | 24 | (((-res[2])&31)<<5));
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
