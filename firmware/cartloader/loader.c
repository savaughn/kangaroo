/*
 * Kangaroo cart loader: translation packs on a stock Saturn with Sega's 4 MB RAM
 * cartridge, no SAROO. Boots from its own disc, copies a pack's BLOB from
 * PACKS.BIN into the cart, asks for the game disc, checks it is the disc the
 * pack was built for and boots it with hook_boot (../saturn/savemem.c), the same
 * boot the SAROO menu uses for physical discs (REAL_DISC_PACKS.md).
 *
 * Runs from the cart (ldscript); crt0.S put it there.
 */
#include "cartloader.h"
#include "ui.h"
#include <stdarg.h>

#define CDB_DATA REG32(0x25818000)

int vsnprintf(char *buf, int size, char *fmt, va_list args);
void pad_init(void);

u16 led_bits(void) { return 0; }    /* cdboot.c's SS_CTRL helpers are not used */

static void say(int row, int color, char *fmt, ...)
{
	char buf[96];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(buf, sizeof(buf), fmt, ap);
	va_end(ap);
	text(row, color, buf);
}

static void rows_clear(int a, int b)
{
	for(int r=a; r<=b; r++)
		row_clear(r);
}

static void delay(int n)
{
	for(int i=0; i<n; i++)
		__asm volatile("":::"memory");
}

/******************************************************************************/
/* Pad */

static int pad_prev;

static int pad_edge(void)
{
	int s = pad_read();
	if(s<0)
		return 0;
	int e = s & ~pad_prev;
	pad_prev = s;
	return e;
}

static void wait_button(int mask)
{
	while(!(pad_edge()&mask));
}

/******************************************************************************/
/* The CD block (as in ../ripper and cdboot.c) */

static int cd_cmd(int wait, int cr1, int cr2, int cr3, int cr4, CDCMD *resp)
{
	CDCMD r;
	if(!resp) resp = &r;

	HIRQ = ~(wait|HIRQ_CMOK);
	CR1 = cr1; CR2 = cr2; CR3 = cr3; CR4 = cr4;
	int i;
	for(i=0; i<0x240000 && !(HIRQ&HIRQ_CMOK); i++);
	if(i==0x240000)
		return -3;
	resp->cr1 = CR1; resp->cr2 = CR2; resp->cr3 = CR3; resp->cr4 = CR4;
	if((resp->cr1>>8)==0xff)
		return -5;
	if(wait){
		for(i=0; i<0x240000 && !(HIRQ&wait); i++);
		if(i==0x240000)
			return -4;
	}
	return 0;
}

static void cd_end_trans(void)
{
	cd_cmd(0, 0x0600, 0, 0, 0, NULL);
	HIRQ = ~HIRQ_DRDY;
}

static int cd_start(u32 fad, u32 count)
{
	cd_cmd(0, 0x7500, 0, 0, 0, NULL);               /* abort file */
	cd_end_trans();
	cd_cmd(HIRQ_ESEL, 0x48fc, 0, 0, 0, NULL);       /* reset all selectors */
	cd_cmd(HIRQ_ESEL, 0x6000, 0, 0, 0, NULL);       /* sector length 2048 */
	cd_cmd(HIRQ_ESEL, 0x3000, 0, 0, 0, NULL);       /* CD device -> filter 0 */
	return cd_cmd(0, 0x1080|((fad>>16)&0x7f), fad&0xffff,
	              0x0080|((count>>16)&0x7f), count&0xffff, NULL);
}

static int cd_avail(int *status)
{
	CDCMD r;
	if(cd_cmd(0, 0x5100, 0, 0, 0, &r))
		return -1;
	*status = (r.cr1>>8)&0x0f;
	return r.cr4;
}

#define CHUNK 32

/* n sectors of 2048 bytes from fad into dst (word aligned). 0, or negative. */
static int read_sectors(u32 fad, u32 n, u32 *dst)
{
	while(n){
		u32 c = n>CHUNK? CHUNK : n;
		int got = 0, st = 0, tries;
		if(cd_start(fad, c))
			return -1;
		for(tries=0; tries<20000 && got<(int)c; tries++){
			got = cd_avail(&st);
			if(got<0) got = 0;
			if(st==STATUS_OPEN || st==STATUS_NODISC)
				return -2;
			delay(3000);
		}
		if(got<(int)c)
			return -3;
		if(cd_cmd(HIRQ_DRDY, 0x6300, 0, 0, c, NULL))   /* get then delete */
			return -4;
		for(u32 i=0; i<c*512; i++)
			*dst++ = CDB_DATA;
		cd_end_trans();
		fad += c;
		n -= c;
	}
	return 0;
}

/* The drive's status once it has settled: PAUSE/STANDBY/PLAY, OPEN/NODISC, or
 * -1 after about 20 s of anything else. */
static int drive_settle(void)
{
	for(int i=0; i<4000; i++){
		int s = cdboot_drive_status();
		if(s==STATUS_PAUSE || s==STATUS_STANDBY || s==STATUS_PLAY ||
		   s==STATUS_OPEN || s==STATUS_NODISC)
			return s;
		delay(20000);
	}
	return -1;
}

/******************************************************************************/

static union { CPHEADER h; u32 raw[PACK_HDR_SECTORS*512]; } hdrbuf;
#define hdr hdrbuf.h
static PACKJOB job;

static void show_id(char *out, const u8 *id)
{
	int n = 0;
	for(int i=0; i<16; i++){
		int c = id[i];
		out[n++] = (c>=0x20 && c<0x7f)? c : '.';
	}
	while(n>0 && out[n-1]==' ')
		n--;
	out[n] = 0;
}

static int load_header(void)
{
	int r = read_sectors(150+PACK_LBA, PACK_HDR_SECTORS, hdrbuf.raw);
	if(r)
		return r;
	if(hdr.magic!=PACK_MAGIC || hdr.count==0 || hdr.count>MAX_PACKS)
		return -10;
	return 0;
}

static int choose(void)
{
	int n = hdr.count, sel = 0;
	if(n==1)
		return 0;
	while(1){
		say(2, COL_W, "Choose the game:");
		for(int i=0; i<n && i<10; i++)
			say(4+i, i==sel? COL_HI : COL_DIM, "%c %s", i==sel? '>' : ' ', hdr.pack[i].title);
		say(14, COL_DIM, "Up/Down, then A");
		int b = 0;
		while(!(b&(PAD_UP|PAD_DOWN|PAD_A)))
			b = pad_edge();
		if(b&PAD_A)
			return sel;
		if(b&PAD_UP)   sel = sel>0? sel-1 : n-1;
		if(b&PAD_DOWN) sel = sel<n-1? sel+1 : 0;
	}
}

static int load_blob(const CPACK *p)
{
	/* Whole sectors are read, so the last one's padding has to fit too. */
	if(p->base<CART_BASE || p->len==0 || p->len>BLOB_LIMIT ||
	   p->base+((p->len+2047)&~2047u)>CODE_BASE)
		return -20;
	u32 *dst = (u32 *)(p->base|0x20000000);
	int r = read_sectors(150+PACK_LBA+p->sector, (p->len+2047)/2048, dst);
	if(r)
		return r;
	if(boot_crc((u8 *)(p->base|0x20000000), p->len)!=p->blob_crc)
		return -21;
	if(p->mode_off!=0xffffffff && p->mode_off+4<=p->len)
		*(volatile u32 *)((p->base+p->mode_off)|0x20000000) = 1;   /* a disc boot */
	return 0;
}

/* Wait for the lid to open and close on another disc. A also continues, for a
 * drive whose lid switch is held down. */
static void wait_swap(void)
{
	int seen_open = 0;
	pad_prev = pad_read();
	while(1){
		int s = cdboot_drive_status();
		if(s==STATUS_OPEN || s==STATUS_NODISC)
			seen_open = 1;
		else if(seen_open && s!=STATUS_BUSY)
			return;
		if(pad_edge()&PAD_A)
			return;
		delay(20000);
	}
}

/* The disc in the drive, against p. 0 matches; otherwise negative. */
static int check_disc(const CPACK *p, int *auth)
{
	int s = drive_settle();
	if(s<0)
		return -30;
	if(s==STATUS_OPEN || s==STATUS_NODISC)
		return -31;
	*auth = cdboot_auth();
	if(*auth!=4 && *auth!=2)
		return -32;
	if(cdboot_read_ip())
		return -33;
	if(memcmp(CDBOOT_IP+0x20, (void *)p->identity, 16))
		return -34;
	if(boot_crc(CDBOOT_IP, 16*2048)!=p->ip_crc)
		return -35;
	return 0;
}

void cart_main(void)
{
	char id[20], want[20];
	int r, auth = 0;

	video_init();
	pad_init();
	say(0, COL_HI, "KANGAROO CART LOADER v%s", LOADER_VERSION);

	say(2, COL_W, "Reading the translations...");
	r = load_header();
	if(r){
		say(2, COL_ERR, "Can't read PACKS.BIN (%d).", r);
		say(4, COL_W, "Reset to try again.");
		return;
	}
	if(!savemem_supported()){
		say(2, COL_ERR, "This console's BIOS isn't supported.");
		say(3, COL_W, "BIOS 1.00 to 1.02 only (not 1.03).");
		return;
	}

	int sel = choose();
	const CPACK *p = &hdr.pack[sel];
	show_id(want, p->identity);
	rows_clear(2, 14);
	say(2, COL_W, "%s", p->title);
	say(3, COL_DIM, "%s", want);
	say(5, COL_W, "Copying to the RAM cart (%u KB)...", p->len>>10);
	r = load_blob(p);
	if(r){
		say(5, COL_ERR, r==-21? "The RAM cart didn't keep the data." :
		                r==-20? "This pack doesn't fit the cart." :
		                        "Can't read the pack (%d).", r);
		say(7, COL_W, "Reset to try again.");
		return;
	}
	say(5, COL_OK, "Copied to the RAM cart.");

	while(1){
		rows_clear(7, 14);
		say(7, COL_HI, "Now swap in the game disc:");
		say(8, COL_W, "open the lid, take this disc out,");
		say(9, COL_W, "put in the game and close the lid.");
		say(11, COL_DIM, "If the lid switch is held down,");
		say(12, COL_DIM, "swap the disc, then press A.");
		wait_swap();

		rows_clear(7, 14);
		say(7, COL_W, "Checking the disc...");
		r = check_disc(p, &auth);
		if(r==0)
			break;
		show_id(id, CDBOOT_IP+0x20);
		say(7, COL_ERR, r==-31? "No disc in the drive." :
		                r==-30? "The drive isn't ready." :
		                r==-32? "Not a Saturn disc (auth %d)." :
		                r==-33? "Can't read the disc's header." :
		                r==-34? "That's a different game." :
		                        "That's a different pressing.", auth);
		if(r==-34 || r==-35){
			say(8, COL_DIM, "In the drive: %s", id);
			say(9, COL_DIM, "Needed:       %s", want);
		}
		say(11, COL_W, "Press A to try again.");
		wait_button(PAD_A);
	}

	job.size = p->size;
	job.crc = p->crc;
	job.entry = p->entry;
	memcpy(job.orig, (void *)p->orig, 12);
	job.stub = p->base;

	say(7, COL_OK, "Starting the game...");
	delay(200000);
	TVMD = 0;
	r = hook_boot(0, &job);

	/* Only on error. Our work-RAM part may be gone; this code is in the cart. */
	video_init();
	say(0, COL_HI, "KANGAROO CART LOADER v%s", LOADER_VERSION);
	say(2, COL_ERR, "The BIOS refused the disc (%d).", r);
	say(4, COL_W, "Reset to try again.");
}
