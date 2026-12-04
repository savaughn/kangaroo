/*
 * Emulated system memory: a game's device 0 is a 64 KB image in cart SDRAM, kept
 * in a slot of /SAROO/SS_SAVE.BIN (mcu/savemem.c), and the console's own memory is
 * left alone. The code for it is SAROO's (Firm_Saturn/game_save.c, device 0 only), with
 * the same image, so its save files work unchanged. Other devices and the date
 * functions stay with the BIOS's library, so a game also sees a backup cart if the
 * MCU gave it one.
 *
 * It takes a boot the BIOS can't undo. loadcd_boot restarts the BIOS, which rewrites
 * the BUP_Init vector, and none of our code runs after that (SD_SAVES.md). So the
 * boot is SAROO's bios_cd_cmd and read_1st without patch_game: read the IP, do what
 * the BIOS does between the IP and the first read, and enter its boot past the
 * checks. The IP's security code is the same on every disc: its literal at 0x06002270
 * is the call that loads the main program, which becomes read_1st here. No part of
 * this depends on the game.
 */
#include "main.h"
#include "smpc.h"

#define BUP_INIT_VEC  0x06000358
#ifndef MEM_ADDR
#define MEM_ADDR      0x22200000    /* SV_ADDR in mcu/fw.h */
#endif
#define BLOCK         128
#define NBLOCK        512

#define BUP_NOT_ENOUGH_MEMORY 4
#define BUP_NOT_FOUND         5
#define BUP_FOUND             6
#define BUP_NO_MATCH          7

typedef struct { u16 unit_id, partition; } BUPCFG;

typedef struct {
	u32 total_size, total_block, block_size, free_size, free_block, data_num;
} BUPSTAT;

typedef struct {
	char file_name[12];
	char comment[11];
	char language;
	u32  date;
	u32  data_size;
	u16  block_size;
} BUPDIR;

typedef struct {
	u32 magic0, magic1;
	u32 total_size;
	u16 block_size;
	u16 free_block;
	u8  unuse_10[16];
	u8  gameid[16];
	u8  unuse_30[14];
	u16 first_save;
	u8  bitmap[64];
} BUPHEADER;

#define MEM ((volatile BUPHEADER *)MEM_ADDR)

static u32 bios_init;      /* the BIOS's BUP_Init */
static u32 lib_fn[8];      /* the library's SelPart, Format, Stat, Write, Read, Delete, Dir, Verify */

static void flush(void)
{
#ifndef SAVEMEM_NO_MCU
	SS_CMD = 0x0114;       /* MC_SV_FLUSH: back when the slot is on the SD card */
	while(SS_CMD);
#endif
}

static void set_bitmap(u8 *bmp, int index, int val)
{
	if(val)
		bmp[index/8] |= 1<<(index&7);
	else
		bmp[index/8] &= ~(1<<(index&7));
}

static int get_free_block(int pos)
{
	u8 *bmp = (u8 *)MEM->bitmap;

	for(int i=pos; i<NBLOCK; i++){
		if(!(bmp[i/8] & (1<<(i&7)))){
			bmp[i/8] |= 1<<(i&7);
			MEM->free_block -= 1;
			return i;
		}
	}
	return 0;
}

static u8 *block_addr(int id)
{
	return (u8 *)(MEM_ADDR + id*BLOCK);
}

static int next_block(u8 *bmp, int pos)
{
	for(; pos<NBLOCK; pos++)
		if(bmp[pos/8] & (1<<(pos&7)))
			return pos;
	return 0;
}

/* type: 0 read, 1 verify, 2 write */
static int access_data(int block, u8 *data, int type)
{
	u8 *bp = block_addr(block), *bmp = bp+0x40;
	int dsize = *(u32 *)(bp+0x0c);

	block = 0;
	while(dsize>0){
		int asize = dsize>BLOCK? BLOCK : dsize;

		block = next_block(bmp, block);
		bp = block_addr(block);
		if(type==0)
			memcpy(data, bp, asize);
		else if(type==1){
			if(memcmp(data, bp, asize))
				return BUP_NO_MATCH;
		}else
			memcpy(bp, data, asize);
		data += asize;
		dsize -= asize;
		block += 1;
	}
	return 0;
}

static int find_save(char *file_name, int offset, int *last)
{
	int len = strlen(file_name), index = 0, block = MEM->first_save;

	if(len>11)
		len = 11;
	if(last)
		*last = 0;
	while(block){
		u8 *bp = block_addr(block);
		if(strncmp(file_name, (char *)bp, len)==0){
			if(index==offset)
				return block;
			index += 1;
		}
		if(last)
			*last = block;
		block = *(u16 *)(bp+0x3e);
	}
	return -1;
}

static int bup_sel_part(int dev, int num)
{
	return dev? ((int (*)())lib_fn[0])(dev, num) : 0;
}

static int bup_format(int dev)
{
	if(dev)
		return ((int (*)())lib_fn[1])(dev);
	memset((u8 *)MEM_ADDR, 0, 0x8000);
	MEM->magic0 = 0x5361726f;    /* SaroSave */
	MEM->magic1 = 0x53617665;
	MEM->total_size = 0x10000;
	MEM->block_size = BLOCK;
	memcpy((u8 *)MEM->gameid, (u8 *)0x06000c20, 16);
	MEM->first_save = 0;
	MEM->free_block = NBLOCK-1;
	MEM->bitmap[0] = 0x01;
	flush();
	return 0;
}

static int bup_stat(int dev, int dsize, BUPSTAT *stat)
{
	if(dev)
		return ((int (*)())lib_fn[2])(dev, dsize, stat);
	stat->total_size = MEM->total_size;
	stat->block_size = MEM->block_size;
	stat->free_block = MEM->free_block;
	stat->total_block = stat->total_size / stat->block_size;
	stat->free_size = (stat->free_block-1) * stat->block_size;
	stat->data_num = stat->free_block/2;
	return 0;
}

static int bup_write(int dev, BUPDIR *dir, u8 *data, int mode)
{
	int block_need, block, hdr, last;
	u8 *bp;

	if(dev)
		return ((int (*)())lib_fn[3])(dev, dir, data, mode);
	block_need = (dir->data_size+BLOCK-1)/BLOCK;

	block = find_save(dir->file_name, 0, &last);
	if(block>0){
		if(mode)
			return BUP_FOUND;
		bp = block_addr(block);
		*(u32 *)(bp+0x1c) = dir->date;
		access_data(block, data, 2);
		flush();
		return 0;
	}

	if(block_need+1 > MEM->free_block)
		return BUP_NOT_ENOUGH_MEMORY;

	hdr = get_free_block(0);
	bp = block_addr(hdr);
	memset(bp, 0, BLOCK);
	memcpy(bp+0x00, dir->file_name, 11);
	*(u32 *)(bp+0x0c) = dir->data_size;
	memcpy(bp+0x10, dir->comment, 10);
	bp[0x1b] = dir->language;
	*(u32 *)(bp+0x1c) = dir->date;

	block = 0;
	for(int i=0; i<block_need; i++){
		block = get_free_block(block);
		set_bitmap(bp+0x40, block, 1);
		block += 1;
	}
	access_data(hdr, data, 2);

	*(u16 *)(block_addr(last)+0x3e) = hdr;
	flush();
	return 0;
}

static void name_copy(char *nbuf, char *file_name)
{
	memcpy(nbuf, file_name, 11);
	nbuf[11] = 0;
}

static int bup_read(int dev, char *file_name, u8 *data)
{
	char nbuf[12];
	int block;

	if(dev)
		return ((int (*)())lib_fn[4])(dev, file_name, data);
	name_copy(nbuf, file_name);
	block = find_save(nbuf, 0, NULL);
	if(block<0)
		return BUP_NOT_FOUND;
	access_data(block, data, 0);
	return 0;
}

static int bup_delete(int dev, char *file_name)
{
	char nbuf[12];
	int block, last;
	u8 *bp, *bmp;

	if(dev)
		return ((int (*)())lib_fn[5])(dev, file_name);
	name_copy(nbuf, file_name);
	block = find_save(nbuf, 0, &last);
	if(block<0)
		return BUP_NOT_FOUND;

	bp = block_addr(block);
	set_bitmap((u8 *)MEM->bitmap, block, 0);
	MEM->free_block += 1;

	bmp = bp+0x40;
	block = 0;
	while((block = next_block(bmp, block))){
		set_bitmap((u8 *)MEM->bitmap, block, 0);
		MEM->free_block += 1;
		block += 1;
	}

	*(u16 *)(block_addr(last)+0x3e) = *(u16 *)(bp+0x3e);
	flush();
	return 0;
}

static int bup_dir(int dev, char *file_name, int tbsize, BUPDIR *dir)
{
	char nbuf[12];
	int block, fnum = 0;

	if(dev)
		return ((int (*)())lib_fn[6])(dev, file_name, tbsize, dir);
	name_copy(nbuf, file_name);
	while((block = find_save(nbuf, fnum, NULL))>=0){
		if(fnum<tbsize){
			u8 *bp = block_addr(block);
			memcpy(dir->file_name, bp, 12);
			dir->data_size = *(u32 *)(bp+0x0c);
			memcpy(dir->comment, bp+0x10, 11);
			dir->language = bp[0x1b];
			dir->date = *(u32 *)(bp+0x1c);
			dir->block_size = (dir->data_size+BLOCK-1)/BLOCK;
			dir += 1;
		}
		fnum += 1;
	}
	return fnum>tbsize? -fnum : fnum;
}

static int bup_verify(int dev, char *file_name, u8 *data)
{
	char nbuf[12];
	int block;

	if(dev)
		return ((int (*)())lib_fn[7])(dev, file_name, data);
	name_copy(nbuf, file_name);
	block = find_save(nbuf, 0, NULL);
	if(block<0)
		return BUP_NOT_FOUND;
	return access_data(block, data, 1);
}

#ifdef SAVEMEM_TEST_CART
/* Mednafen's test cartridge fills the slot, so there is no cart at CS1: points the
 * library's two cart constants at an image in the SAROO window, as bupsd.c does. */
static void test_cart(u8 *lib, u8 *work, void *cfg)
{
	u32 *p;

	*(volatile u8 *)(SAVEMEM_TEST_CART+0xffffe) = 0x21;
	for(p=(u32 *)lib; p<(u32 *)(lib+0x4000); p++){
		if(*p==0x24ffffff) *p = SAVEMEM_TEST_CART+0xffffe;
		else if(*p==0x24000000) *p = SAVEMEM_TEST_CART;
	}
	((void (*)(u8 *, void *))lib)(work, cfg);
}
#endif

/* The BIOS's library first: it fills the table and the config, and finds a backup
 * cart (mcu/backup.c) as device 1. Then device 0 in the table goes to the functions
 * above. A game can do this more than once; the library's init refills the table. */
static void sv_init(u8 *lib_addr, u8 *work_addr, void *cfg_ptr)
{
	static void *const fn[8] = { bup_sel_part, bup_format, bup_stat, bup_write, bup_read,
		bup_delete, bup_dir, bup_verify };
	u32 *t = (u32 *)work_addr;

	((void (*)(u8 *, u8 *, void *))bios_init)(lib_addr, work_addr, cfg_ptr);
#ifdef SAVEMEM_TEST_CART
	test_cart(lib_addr, work_addr, cfg_ptr);
#endif
	for(int i=0; i<8; i++){
		lib_fn[i] = t[i+1];
		t[i+1] = (u32)fn[i];
	}

	if(MEM->magic0!=0x5361726f || MEM->magic1!=0x53617665)
		bup_format(0);
}

/******************************************************************************/
/* The boot */

/* The BIOS's clock change resets the A-bus timing, and bup_init's code runs from the
 * cart. Replaces the code at 0x060006b8, in the routine the vector at 0x06000320 calls. */
static const u16 code_06b8[10] = {
	0xd102, // mov.l #0x25fe00b0, r1
	0xd203, // mov.l #0x38803880, r2
	0x2122, // mov.l r2, @r1
	0xd103, // mov.l next_call, r1
	0x412b, // jmp   @r1
	0x4f26, // lds.l @r15+, pr
	0x25fe,0x00b0,
	0x3880,0x3880,
	// 060006cc: .long next_call
};

static int bup_job;        /* the emulated system memory */
static const PACKJOB *pack_job;

#ifdef BOOT_PROBE
#define PROBE_STAGE(s) do{ if(!bup_job) PROBE->stages |= (s); }while(0)
#endif

u32 boot_crc(const u8 *p, u32 len)
{
	static const u32 nib[16] = {
		0x00000000, 0x1db71064, 0x3b6e20c8, 0x26d930ac,
		0x76dc4190, 0x6b6b51f4, 0x4db26158, 0x5005713c,
		0xedb88320, 0xf00f9344, 0xd6d6a3e8, 0xcb61b38c,
		0x9b64c2b0, 0x86d3d2d4, 0xa00ae278, 0xbdbdf21c,
	};
	u32 crc = 0xffffffff;

	while(len--){
		crc ^= *p++;
		crc = (crc>>4) ^ nib[crc&15];
		crc = (crc>>4) ^ nib[crc&15];
	}
	return ~crc;
}

static void cache_purge(void)
{
	*(volatile u8 *)0xfffffe92 |= 0x10;
}

/* The first-read file is in RAM: check it, then put in the jump that trans_patch_sector
 * writes on an image. The pack's stub restores the bytes. 0 done; otherwise nothing
 * changed and the game runs without the pack: 1 entry outside the file, 2 file CRC,
 * 3 entry bytes. */
static int pack_apply(const PACKJOB *j)
{
	u32 load = *(u32 *)0x060020f0;
	u8 *p = (u8 *)(j->entry|0x20000000);

	if(j->entry<load || j->entry+12>load+j->size)
		return 1;
	cache_purge();
	if(boot_crc((u8 *)(load|0x20000000), j->size)!=j->crc)
		return 2;
	if(memcmp(p, (void *)j->orig, 12))
		return 3;
	p[0] = 0xd0; p[1] = 0x01;  /* mov.l @(1,pc),r0 */
	p[2] = 0x40; p[3] = 0x2b;  /* jmp @r0 */
	p[4] = 0x00; p[5] = 0x09;  /* delay slot */
	p[6] = 0x00; p[7] = 0x09;
	memcpy(p+8, (void *)&j->stub, 4);
	cache_purge();
	return 0;
}

static void clock_done(void)
{
	void (*go)(void) = (void *)0x1800;

	go();
#ifdef BOOT_PROBE
	PROBE_STAGE(PROBE_CLOCK);
#endif
	*(u32 *)0x25fe00b0 = 0x38803880;
	SF = 1;
	COMREG = 0x19;
	while(SF&1);
}

static void read_1st(void)
{
	void (*go)(void) = *(void (**)(void))0x06000284;

#ifdef BOOT_PROBE
	PROBE_STAGE(PROBE_ENTER);
#endif
	go();
#ifdef BOOT_PROBE
	PROBE_STAGE(PROBE_READ);
	if(!bup_job){
		/* The plan's check: the first-read file is whole in RAM at this point. */
		u32 load = *(u32 *)0x060020f0;
		PROBE->load = load;
		PROBE->crc64k = boot_crc((u8 *)load, 0x10000);
		PROBE->crc_file = boot_crc((u8 *)load, PROBE_SIZE);
	}
#endif
	if(pack_job){
		int r = pack_apply(pack_job);
		PACKLOG_P->apply = r;
#ifdef BOOT_PROBE
		PROBE->pack = r;
#else
		(void)r;
#endif
	}
	if(bup_job){
		bios_init = *(u32 *)BUP_INIT_VEC;
		*(u32 *)BUP_INIT_VEC = (u32)sv_init;
	}

	/* As SAROO does: some games don't initialise VDP1. */
	memset((u8 *)0x25c00200, 0, 0x80000-0x200);
	for(int i=0; i<0x80000; i+=0x20)
		*(u16 *)(0x25c00000+i) = 0x8000;

	memcpy((u8 *)0x060006b8, (void *)code_06b8, sizeof(code_06b8));
	*(u32 *)0x060006cc = (u32)clock_done;
}

static void cdb_file_cmd(int wait, int cr1, int cr3, int cr4)
{
	int i;

	HIRQ = ~(wait|HIRQ_CMOK);
	CR1 = cr1; CR2 = 0; CR3 = cr3; CR4 = cr4;
	for(i=0; i<0x240000 && !(HIRQ&HIRQ_CMOK); i++);
	if(wait)
		for(i=0; i<0x240000 && !(HIRQ&wait); i++);
}

/* The boot entry past the checks is known for BIOS 1.00 to 1.02 only. */
int savemem_supported(void)
{
	return *(u32 *)0x06000288==0x18a8;
}

int savemem_boot(void)
{
	return hook_boot(1, NULL);
}

/* After cdboot_read_ip. Returns only on error, with the BIOS's code. */
int hook_boot(int bup, const PACKJOB *pack)
{
	int (*readip)(void) = *(int (**)(void))0x0600028c;
	int (*go)(void) = (void *)0x18d2;

	bup_job = bup;
	pack_job = pack;
#ifdef BOOT_PROBE
	if(!bup_job){
		PROBE->magic = PROBE_MAGIC;
		PROBE->stages = PROBE_BOOT;
		PROBE->load = PROBE->crc64k = PROBE->crc_file = PROBE->ret = PROBE->stub = 0;
		PROBE->pack = pack? 0xfe : PROBE_NOPACK;
	}
#endif
	if(!memcmp((void *)0x0807, "0D1", 3) || !memcmp((void *)0x0807, "0DJ", 3))
		*(u16 *)0x06000380 = 1;
	else
		*(u16 *)0x060003a0 = 1;
	*(u32 *)0x06000290 = 3;
	/* crt0 masks interrupts; the BIOS's boot needs its VBlank handler. */
	__asm volatile("ldc %0, sr" :: "r"(0));
	readip();

	memcpy((void *)0x060002a0, (void *)0x060020e0, 32);
	memcpy((void *)0x06000c00, (void *)0x06002000, 256);
	*(u32 *)0x06000254 = 0x6002100;

	cdb_file_cmd(HIRQ_EFLS, 0x7000, 0x00ff, 0xffff);    /* change dir: root */
	cdb_file_cmd(0, 0x7400, 0, 2);                      /* read file 2 */

	*(u32 *)0x06002270 = (u32)read_1st;
	*(u16 *)0x0600220c = 9;
	int r = go();
	__asm volatile("ldc %0, sr" :: "r"(0xf0));
#ifdef BOOT_PROBE
	if(!bup_job){
		PROBE->stages |= PROBE_RET;
		PROBE->ret = r;
	}
#endif
	return r;
}
