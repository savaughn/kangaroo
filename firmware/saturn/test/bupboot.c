/*
 * Emulated system memory on the real boot path (ssrun --backend saroo
 * --cart ar4mp --cart-rom bupboot.bin --cue <a game>).
 *
 * Fills the console's memory to FREE_BLOCKS free through the BIOS library, then
 * boots the disc. HOOK=0: the BIOS's loadcd_boot, as menu.c does. HOOK=1:
 * ../savemem.c, with no MCU behind it (nothing reaches the SD card) and its image at
 * 0x22810000 in the SAROO window: ssrun --dump 0x02810000:0x10000:file.
 *
 * Results at MARK, words in the SAROO window (ssrun --dump 0x02800000:64:file).
 */
#include "../main.h"
#include "../smpc.h"

int cdboot_auth(void);
int cdboot_read_ip(void);
int cdboot_boot(int area);
int cdboot_drive_status(void);
int savemem_supported(void);
int savemem_boot(void);

#define MARK ((volatile u32 *)0x22800000)
enum { M_START, M_AUTH, M_FREE_BEFORE, M_FREE_AFTER, M_RET = 7 };

#define LIB   0x06080000
#define WORK  0x06090000
#define STATE (*(u32 **)0x06000354)
#define F(i)  ((int (*)())STATE[i])
enum { Stat = 3, Write = 4 };

typedef struct {
	u8  name[12];
	u8  comment[11];
	u8  lang;
	u32 date;
	u32 size;
	u16 blocks;
} BupDir;

typedef struct { u32 totalsize, totalblock, blocksize, freesize, freeblock, datanum; } BupStat;

#define FREE_BLOCKS 16
#define CDB_DATA REG32(0x25818000)

static u16 conf[8];
static BupDir d;
static BupStat st;

static int console_free(void)
{
	F(Stat)(0, 0, &st);
	return st.freeblock;
}

/* One big save: 512 blocks, 2 reserved, the first holds 0x1e bytes of data after
 * its header and the others 0x3c, each block costing 2 for the list. */
static void fill_console(void)
{
	void (*init)(u32, u32, void *) = *(void (**)(u32, u32, void *))0x06000358;
	int n = 510-FREE_BLOCKS, i;

	init(LIB, WORK, conf);
	MARK[M_FREE_BEFORE] = console_free();
	memset(&d, 0, sizeof(d));
	for(i=0; i<11; i++) d.name[i] = "FILLER_0000"[i];
	for(i=0; i<10; i++) d.comment[i] = "FILL      "[i];
	d.lang = 1;
	d.size = 0x1e + (n-1)*0x3c - 2*n;
	F(Write)(0, &d, (u8 *)0x06010000, 0);
	MARK[M_FREE_AFTER] = console_free();
}

int _main(void)
{
	int i;

	for(i=0; i<16; i++)
		MARK[i] = 0;
	MARK[M_START] = 0x600df00d;
	fill_console();
#ifdef TEST_CART
	for(i=0; i<0x200; i++)
		*(volatile u8 *)(TEST_CART+2*i+1) = "BackUpRam Format"[i&15];
#endif
	smpc_cmd(CDON);
	for(i=0; i<0x1000000 && cdboot_drive_status()==STATUS_BUSY; i++);
	MARK[M_AUTH] = cdboot_auth();
#if HOOK
	cdboot_read_ip();
	MARK[M_RET] = savemem_supported()? savemem_boot() : 0x5a;
#else
	cdboot_read_ip();
	cdboot_boot(smpc_area());
#endif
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
