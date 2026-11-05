/*
 * Phases 0 and 1 of ../../REAL_DISC_PACKS.md in Mednafen: the same steps as drive_boot's
 * probe path in menu.c, against Mednafen's own CD block, the nearest thing here to a real
 * one. The test stub, record and data go in the Action Replay's RAM.
 *
 * ssrun --backend stock --cart ar4mp --cart-rom probe_test0.bin --cue <a game> --region jp
 *   --dump 0x02410000:32:file    the BOOTPROBE record (main.h), big-endian words
 */
#include "../main.h"
#include "../smpc.h"

int cdboot_auth(void);
int cdboot_read_ip(void);
int cdboot_drive_status(void);

#ifndef PROBE_STUB_ADDR
#define PROBE_STUB_ADDR 0x02800000   /* BLOB's load address; the jump goes here */
#endif
#ifndef PROBE_BAD
#define PROBE_BAD 0                  /* a test cartridge's damaged job: 1 file CRC, 2 entry bytes */
#endif
extern char packstub[], packstub_end[];

/* Sega Rally's values and packstub.S in the place of a pack. NULL for any other disc, or if the memory won't hold the stub. */
const PACKJOB *probe_pack(const u8 *ip)
{
	static PACKJOB job;
	static const u8 orig[12] = { 0xe0,0xf0, 0x40,0x0e, 0xd0,0x31, 0x6f,0x03, 0xd8,0x31, 0x60,0x82 };
	u8 *stub = (u8 *)(PROBE_STUB_ADDR|0x20000000);
	int len = packstub_end-packstub;

	if(memcmp((void *)(ip+0x20), "GS-9047   V1.000", 16) || boot_crc(ip, 16*2048)!=0x3e145450)
		return NULL;
	job.size = PROBE_SIZE;
	job.crc = 0x087e094f;
	job.entry = 0x06004000;
	memcpy(job.orig, (void *)orig, 12);
	job.stub = PROBE_STUB_ADDR;
#if PROBE_BAD==1
	job.crc ^= 1;
#elif PROBE_BAD==2
	job.orig[0] ^= 1;
#endif
	memcpy(stub, packstub, len);
	/* The stub's tail: entry, marker address, original bytes (packstub.S). */
	memcpy(stub+len-20, &job.entry, 4);
	{
		u32 mark = (u32)&PROBE->stub;
		memcpy(stub+len-16, &mark, 4);
	}
	memcpy(stub+len-12, (void *)orig, 12);
	if(memcmp(stub, packstub, len-20))
		return NULL;
	return &job;
}

int _main(void)
{
	PROBE->magic = 0;
	smpc_cmd(CDON);
	for(int i=0; i<0x1000000 && cdboot_drive_status()==STATUS_BUSY; i++);
	PROBE->ret = cdboot_auth();
	cdboot_read_ip();
	if(savemem_supported())
		hook_boot(0, probe_pack((u8 *)0x06002000));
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
