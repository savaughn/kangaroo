/*
 * Booting the disc in the Saturn's own drive, region-free.
 *
 * The stock BIOS boots a disc only if the IP lists the console's area letter
 * (IP+0x40) and carries its area symbol (32-byte entries at IP+0xe00), and
 * only if the CD block authenticated the disc. For a foreign disc or a CD-R
 * we do what the BIOS's loadcd_init/loadcd_read would do, rewrite the area
 * in the IP sectors, put them back into the CD block's buffer and call the
 * BIOS's own loadcd_boot through its vector at 0x06000288, which checks and
 * boots the disc the normal way. This is the jhl loader from Pseudo Saturn
 * (CyberWarriorX), with SAROO's variable for BIOS 1.00.
 *
 * CD-Rs fail the CD block's authentication; the JHL auth hack (as in SAROO's
 * Firm_Saturn/cdblock.c) gets them to report a data disc that the BIOS
 * accepts.
 */
#include "main.h"
#include "smpc.h"

#define CDB_DATA REG32(0x25818000)

static int cd_cmd(int wait, int cr1, int cr2, int cr3, int cr4, CDCMD *resp)
{
	CDCMD r;
	if(!resp) resp = &r;

	HIRQ = ~(wait|HIRQ_CMOK);
	CR1 = cr1;
	CR2 = cr2;
	CR3 = cr3;
	CR4 = cr4;
	int i;
	for(i=0; i<0x240000 && !(HIRQ&HIRQ_CMOK); i++);
	if(i==0x240000)
		return -3;
	resp->cr1 = CR1;
	resp->cr2 = CR2;
	resp->cr3 = CR3;
	resp->cr4 = CR4;
	if((resp->cr1>>8)==0xff)
		return -5;
	if(wait){
		for(i=0; i<0x240000 && !(HIRQ&wait); i++);
		if(i==0x240000)
			return -4;
	}
	return 0;
}

static int cd_status(void)
{
	CDCMD r;
	if(cd_cmd(0, 0x0000, 0, 0, 0, &r))
		return STATUS_REJECT;
	return (r.cr1>>8)&0x0f;
}

static void cd_end_trans(void)
{
	cd_cmd(0, 0x0600, 0, 0, 0, NULL);
	HIRQ = ~HIRQ_DRDY;
}

static int cd_set_size(int size)
{
	return cd_cmd(HIRQ_ESEL, 0x6000|size, size<<8, 0, 0, NULL);
}

static int cd_auth_status(void)
{
	CDCMD r;
	if(cd_cmd(0, 0xe100, 0, 0, 0, &r))
		return -1;
	return r.cr2;
}

/******************************************************************************/
/* Real CD block on or off */

void cdboot_drive_on(void)
{
	SS_CTRL = CS0_RAM4M | led_bits();
	smpc_cmd(CDON);
}

void cdboot_drive_off(void)
{
	smpc_cmd(CDOFF);
	SS_CTRL = SAROO_EN | CS0_RAM4M | led_bits();
}

/* The drive's status, or STATUS_BUSY while it starts up. */
int cdboot_drive_status(void)
{
	int s = (CR1>>8)&0x0f;
	if(s==STATUS_BUSY){
		/* After CDON the registers hold "CDBLOCK" (CR1 0043, which reads as BUSY),
		 * and with a disc in the drive they stay that way until the host sends a
		 * command (seen on a console: 20 s of it, the disc spinning). Give the
		 * block a moment, then ask; no answer yet still counts as busy. */
		if(CR2==0x4442 && CR3==0x4c4f && CR4==0x434b){
			for(int i=0; i<500000; i++)
				__asm volatile("":::"memory");
			s = cd_status();
			if(s==STATUS_REJECT)
				s = STATUS_BUSY;
		}
		return s;
	}
	return cd_status();
}

/* The statuses of the last wait and of the last IP read, for the boot log
 * (menu.c, disc_fail). */
CDWAIT cdboot_wait_log[CDBOOT_WAIT_MAX];
int cdboot_wait_n;
CDWAIT cdboot_read_log[CDBOOT_WAIT_MAX];
int cdboot_read_n;

/* A status and its time, if it differs from the last one noted in that log. */
static void note(CDWAIT *log, int *n, int s)
{
	if(*n && log[*n-1].st==s)
		return;
	if(*n<CDBOOT_WAIT_MAX){
		log[*n].ms = TICK2MS(get_timer());
		log[*n].st = s;
		*n += 1;
	}
}

/* Waits up to ms for the drive to settle; returns its status. stop, if given,
 * is polled and ends the wait with -1. */
int cdboot_drive_wait(int ms, int (*stop)(void))
{
	int s;

	cdboot_wait_n = 0;
	reset_timer();
	while(1){
		if(stop && stop())
			return -1;
		s = cdboot_drive_status();
		note(cdboot_wait_log, &cdboot_wait_n, s);
		/* Only a real answer ends the wait. Just after CDON the block is still in
		 * reset: its registers read as junk and a command gets no reply (0xff),
		 * which used to end this at once as "not ready". */
		if(s==STATUS_PAUSE || s==STATUS_STANDBY || s==STATUS_PLAY || s==STATUS_OPEN || s==STATUS_NODISC)
			return s;
		if(TICK2MS(get_timer())>ms)
			return s;
	}
}

/******************************************************************************/
/* JHL auth hack
 *
 * Runs from work RAM: copied to 0x06080000 first, so it calls nothing and
 * keeps to register accesses. 150 sectors of 0x00020002 go into the buffer,
 * then Move Sector Data and Authenticate, which makes a CD-R pass. */

static void auth_hram(int delay)
{
	HIRQ = ~(HIRQ_CMOK|HIRQ_EHST);
	CR1 = 0x6400; CR2 = 0; CR3 = 0; CR4 = 150;      /* put sector data */
	while(!(HIRQ&HIRQ_CMOK));
	for(int i=0; i<2352*150; i+=4)
		CDB_DATA = 0x00020002;

	HIRQ = ~(HIRQ_CMOK|HIRQ_EHST);
	CR1 = 0x0600; CR2 = 0; CR3 = 0; CR4 = 0;        /* end transfer */
	while(!(HIRQ&HIRQ_CMOK));
	while(!(HIRQ&HIRQ_EHST));
	HIRQ = ~HIRQ_DRDY;

	for(int i=0; i<delay; i++)
		__asm volatile("":::"memory");

	HIRQ = ~HIRQ_CMOK;
	CR1 = 0x6600; CR2 = 0; CR3 = 0; CR4 = 50;       /* move sector data */
	while(!(HIRQ&HIRQ_CMOK));

	HIRQ = ~(HIRQ_CMOK|HIRQ_DCHG|HIRQ_EFLS);
	CR1 = 0xe000; CR2 = 0; CR3 = 0; CR4 = 0;        /* authenticate */
	while(!(HIRQ&HIRQ_CMOK));
	while(!(HIRQ&HIRQ_EFLS));
}

/* The CD block's auth result after the hack: 1 audio CD, 2 data disc (a
 * CD-R the hack got through), 3 unauthenticated CD-R, 4 Saturn disc, or a
 * negative error. */
static int auth_hack(int delay)
{
	void (*go)(int) = (void *)0x06080000;
	memcpy((void *)0x06080000, auth_hram, 0x400);

	for(int i=0; i<0x1000000; i++){
		int s = cdboot_drive_status();
		if(s>=STATUS_OPEN)
			return -1;
		if(s==STATUS_PAUSE)
			break;
	}

	cd_set_size(3);
	go(delay);

	for(int n=0; n<0x10000; n++){
		for(int i=0; i<100000; i++)
			__asm volatile("":::"memory");
		int s = cd_status();
		if(s==STATUS_OPEN || s==STATUS_NODISC)
			return -1;
		if(s==STATUS_PAUSE || s==STATUS_FATAL)
			break;
	}

	int a = cd_auth_status();
	cd_set_size(0);
	return a;
}

/* Plain authentication, as the BIOS does it. */
static int auth_plain(void)
{
	HIRQ = ~HIRQ_EFLS;
	if(cd_cmd(0, 0xe000, 0, 0, 0, NULL))
		return -1;
	for(int n=0; n<0x1000; n++){
		if(HIRQ&HIRQ_EFLS){
			int a = cd_auth_status();
			if(a>=0 && a!=0xffff)
				return a;
		}
		for(int i=0; i<20000; i++)
			__asm volatile("":::"memory");
		int s = (CR1>>8)&0x0f;
		if(s==STATUS_OPEN || s==STATUS_NODISC)
			return -1;
	}
	return -1;
}

int cdboot_auth(void)
{
	int a = auth_plain();
	if(a==1 || a==4)
		return a;
	/* A CD-R: the hack, retried once as SAROO does. */
	a = auth_hack(100000);
	if(a==3)
		a = auth_hack(100000);
	return a;
}

/******************************************************************************/
/* Area patch */

static const struct { u8 code; char letter; const char *text; } areas[] = {
	{0x1, 'J', "For JAPAN."},
	{0x2, 'T', "For TAIWAN and PHILIPINES."},
	{0x4, 'U', "For USA and CANADA."},
	{0x5, 'B', "For BRAZIL."},
	{0x6, 'K', "For KOREA."},
	{0xa, 'A', "For ASIA PAL area."},
	{0xc, 'E', "For EUROPE."},
	{0xd, 'L', "For LATIN AMERICA."},
};

static int area_index(int area)
{
	for(int i=0; i<(int)(sizeof(areas)/sizeof(areas[0])); i++)
		if(areas[i].code==area)
			return i;
	return -1;
}

/* 1 if the IP at ip lists the console's area, 0 if not, -1 if unknown. */
int cdboot_area_ok(u8 *ip, int area)
{
	int a = area_index(area);
	if(a<0)
		return -1;
	for(int i=0; i<16; i++)
		if(ip[0x40+i]==areas[a].letter)
			return 1;
	return 0;
}

static void area_patch(u8 *ip, int area)
{
	int a = area_index(area);
	if(a<0 || cdboot_area_ok(ip, area))
		return;
	/* The first letter and the first entry; the entries are code (a bra
	 * over the text), so their number has to stay the same. */
	ip[0x40] = areas[a].letter;
	u8 *p = ip+0xe00;
	const char *t = areas[a].text;
	p[0] = 0xa0; p[1] = 0x0e; p[2] = 0x00; p[3] = 0x09;  /* bra +32; nop */
	for(int i=4; i<32; i++)
		p[i] = *t? *t++ : ' ';
}

/******************************************************************************/
/* Loader */

#define IP_BUF CDBOOT_IP

/* Play FAD 150, 16 sectors. */
static int play_ip(void)
{
	return cd_cmd(0, 0x1080, 150, 0x0080, 16, NULL);
}

/* Reads the 16 IP sectors from FAD 150 into IP_BUF. 0, or: -1 the play was not
 * taken, -2 the tray opened or the disc went, -3 no 16 sectors in 8 s, -4 no data
 * transfer, -5 not a Saturn header, -6 a fatal drive error, -7 read errors. The
 * statuses seen while waiting are left in cdboot_read_log. */
int cdboot_read_ip(void)
{
	int n = 0, replays = 0;

	cdboot_read_n = 0;

	*(u32 *)0x06000278 = 0;
	*(u32 *)0x0600027c = 0;
	HIRQ = ~HIRQ_DCHG;      /* loadcd_boot fails (-1) if the disc "changed" */
	cd_cmd(0, 0x7500, 0, 0, 0, NULL);              /* abort file */
	cd_end_trans();
	cd_cmd(HIRQ_ESEL, 0x48fc, 0, 0, 0, NULL);      /* reset all selectors */
	cd_set_size(0);
	/* Initialize CD system as the BIOS does before its own read: ECC 5 times, 15
	 * read retries, the rest as it is. CDON leaves the block at its defaults, and
	 * without this a sector that does not read cleanly the first time ends the
	 * play. On a console (2026-11-30) Sakura Taisen 2 and Grandia, which the
	 * console boots on its own, failed here with -2: a status of 6 or more
	 * while waiting, when RETRY (8) and ERROR (9) were counted as "no disc". */
	cd_cmd(0, 0x0400, 0, 0, 0x050f, NULL);
	cd_cmd(HIRQ_ESEL, 0x3000, 0, 0, 0, NULL);      /* CD device -> filter 0 */
	if(play_ip())
		return -1;

	/* By the clock: the count this used ran out in well under a second on a
	 * console, before a paused drive had found the sector (-3 every time). */
	reset_timer();
	while(n<16 && TICK2MS(get_timer())<8000){
		CDCMD r;
		if(cd_cmd(0, 0x5100, 0, 0, 0, &r))          /* sectors in selector 0 */
			continue;
		n = r.cr4;
		int s = (r.cr1>>8)&0x0f;
		note(cdboot_read_log, &cdboot_read_n, s);
		if(s==STATUS_OPEN || s==STATUS_NODISC)
			return -2;
		if(s==STATUS_FATAL)
			return -6;
		/* RETRY is the drive trying again: wait. ERROR stopped the play: start
		 * it again, a few times. */
		if(s==STATUS_ERROR && n<16){
			if(++replays>4)
				return -7;
			cd_cmd(HIRQ_ESEL, 0x48fc, 0, 0, 0, NULL);
			cd_cmd(HIRQ_ESEL, 0x3000, 0, 0, 0, NULL);
			if(play_ip())
				return -1;
			n = 0;
		}
		for(int d=0; d<3000; d++)
			__asm volatile("":::"memory");
	}
	if(n<16)
		return -3;

	if(cd_cmd(HIRQ_DRDY, 0x6300, 0, 0, 16, NULL))  /* get then delete */
		return -4;
	for(int i=0; i<2048*16; i+=4)
		*(u32 *)(IP_BUF+i) = CDB_DATA;
	cd_end_trans();

	if(memcmp(IP_BUF, "SEGA SEGASATURN ", 16))
		return -5;
	return 0;
}

/* After cdboot_read_ip: rewrites the area if needed, puts the sectors back
 * into selector 0 and calls the BIOS's loadcd_boot. Returns only on error
 * (the BIOS's code: -1 header, -4 security code, -8 area). */
int cdboot_boot(int area)
{
	area_patch(IP_BUF, area);

	if(cd_cmd(0, 0x6400, 0, 0, 16, NULL))          /* put sector data */
		return -10;
	for(int i=0; i<0x400000 && !(HIRQ&HIRQ_DRDY); i++);
	for(int i=0; i<2048*16; i+=4)
		CDB_DATA = *(u32 *)(IP_BUF+i);
	HIRQ = ~HIRQ_EHST;
	cd_cmd(0, 0x0600, 0, 0, 0, NULL);
	for(int i=0; i<0x400000 && !(HIRQ&HIRQ_EHST); i++);

	/* "IP read" flag: BIOS 1.00 (and V-Saturn 1.00) keep it at 0x380. */
	if(!memcmp((void *)0x0807, "0D1", 3) || !memcmp((void *)0x0807, "0DJ", 3))
		*(u16 *)0x06000380 = 1;
	else
		*(u16 *)0x060003a0 = 1;

	/* crt0 masks interrupts; the BIOS's boot needs its VBlank handler. */
	int (*boot)(void) = *(int (**)(void))0x06000288;
	__asm volatile("ldc %0, sr" :: "r"(0));
	int r = boot();
	__asm volatile("ldc %0, sr" :: "r"(0xf0));
	return r;
}
