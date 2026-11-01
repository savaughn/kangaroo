/*
 * Custom SAROO menu.
 *
 * Lists the images the MCU found, asks it to mount the chosen one and hands
 * over to the stock BIOS with a system reset. Nothing here patches the BIOS
 * or a game; per-game settings (cartridge type, timing) live in
 * saroocfg.txt and are applied by the MCU and the FPGA.
 */
#include "main.h"
#include "smpc.h"
#include "vdp2.h"

#define MC_HELLO   0x0102
#define MC_LIST    0x0103
#define MC_MOUNT   0x0104
#define MC_BOOT    0x0105
#define BOOT_REAL_DISC 1
#define MOUNT_FAST 0x8000

#define LIST_ADDR  0x22080000
#define INFO_ADDR  0x220a1000
#define LIST_NAME  128

#define CLOG_ADDR  0x220b0000
#define CLOG_MAX   2300
#define CLOG_KEEP  500
#define CLOG_ESIZE 28
#define STUB_ADDR  0x060ff000

extern char boot_stub[], boot_stub_end[];
void pad_init(void);

static int ngames, npages, page;
static int show_log, log_page, log_pages, saved_page, saved_current;
static MENU_DESC menu;
static char version[64];

static int ss_call(int cmd, int arg)
{
	SS_ARG = arg;
	SS_CMD = cmd;
	while(SS_CMD);
	return (short)SS_ARG;
}

static char *game_name(int i)
{
	return (char *)(LIST_ADDR + 0x10 + i*LIST_NAME);
}

/* After the games: boot the disc in the drive, and the last boot's log. */
static int entries(void)
{
	return ngames + 2;
}

static u16 le16(u32 addr)
{
	u8 *b = (u8 *)addr;
	return b[0] | (b[1]<<8);
}

static u32 log_total(void)
{
	return le16(CLOG_ADDR) | (le16(CLOG_ADDR+2)<<16);
}

/* The first CLOG_KEEP entries stay, then a ring of the newest. */
static int log_count(void)
{
	u32 t = log_total();
	return (t>CLOG_MAX)? CLOG_MAX : t;
}

static u32 log_seq(int idx)
{
	u32 t = log_total();
	if(t<=CLOG_MAX || idx<CLOG_KEEP)
		return idx;
	return t-CLOG_MAX+idx;
}

static u32 log_entry(u32 seq)
{
	u32 slot = (seq<CLOG_KEEP)? seq : CLOG_KEEP + (seq-CLOG_KEEP)%(CLOG_MAX-CLOG_KEEP);
	return CLOG_ADDR + 16 + slot*CLOG_ESIZE;
}

static void fill_log_page(void)
{
	char tmp[96];
	int n = log_count();

	menu.num = 0;
	for(int i=0; i<MENU_ITEMS; i++){
		int idx = log_page*MENU_ITEMS + i;
		if(idx>=n)
			break;
		u32 e = log_entry(log_seq(idx));
		u32 t = le16(e+20) | (le16(e+22)<<16);
		int fl = le16(e+26);
		if(fl&2)
			snprintf(tmp, sizeof(tmp), "%d.%03d event %04x %04x %04x %04x",
				t/1000, t%1000, le16(e), le16(e+2), le16(e+4), le16(e+6));
		else if(fl&1)
			snprintf(tmp, sizeof(tmp), "%d.%03d %04x %04x %04x %04x>%04x %04x %04x %04x +%04x x%d",
				t/1000, t%1000, le16(e), le16(e+2), le16(e+4), le16(e+6),
				le16(e+8), le16(e+10), le16(e+12), le16(e+14), le16(e+16), le16(e+18));
		else
			snprintf(tmp, sizeof(tmp), "%d.%03d %04x %04x %04x %04x > ... never finished",
				t/1000, t%1000, le16(e), le16(e+2), le16(e+4), le16(e+6));
		add_menu_item(&menu, tmp);
	}
	if(n==0)
		add_menu_item(&menu, "(no CD-block commands since the last boot)");
	snprintf(menu.title, sizeof(menu.title), "Boot log: %d  page %d/%d  B: back",
		(int)log_total(), log_page+1, log_pages);
	if(menu.current>=menu.num)
		menu.current = menu.num-1;
}

/* Copy at most max bytes without splitting a UTF-8 character. */
static void utf8_copy(char *dst, const char *src, int max)
{
	int n = 0;
	while(src[n] && n<max){
		dst[n] = src[n];
		n++;
	}
	if(src[n]){
		while(n>0 && (dst[n-1]&0xc0)==0x80) n--;
		if(n>0 && (dst[n-1]&0x80)) n--;
	}
	dst[n] = 0;
}

static void fill_page(void)
{
	char tmp[96];

	menu.num = 0;
	for(int i=0; i<MENU_ITEMS; i++){
		int idx = page*MENU_ITEMS + i;
		if(idx>=entries())
			break;
		if(idx<ngames)
			utf8_copy(tmp, game_name(idx), 92);
		else if(idx==ngames)
			snprintf(tmp, sizeof(tmp), "[ Boot the CD in the drive ]");
		else
			snprintf(tmp, sizeof(tmp), "[ Last boot log ]");
		add_menu_item(&menu, tmp);
	}
	snprintf(menu.title, sizeof(menu.title), "SAROO-FW   games %d   page %d/%d", ngames, page+1, npages);
	if(menu.current>=menu.num)
		menu.current = menu.num-1;
}

/* Leave the video hardware blank: the reset may not clear what the menu
   drew, and some games assume empty VDP1/VDP2 memory. */
static void video_blank(void)
{
	TVMD = 0;
	BGON = 0;
	VDP1_REG_PTMR = 0;
	VDP1_REG_FBCR = 0;
	VDP1_REG_TVMR = 0;
	memset((void *)VDP2_VRAM, 0, 0x80000);
	memset((void *)VDP2_CRAM, 0, 0x1000);
	memset((void *)(VDP1_RAM+0x20), 0, 0x80000-0x20);
	/* An end-of-list command at every 32-byte slot, as SAROO leaves it. */
	for(int i=0; i<0x80000; i+=0x20)
		*(volatile u16 *)(VDP1_RAM+i) = 0x8000;
}

static void handover(int flags, int ctrl)
{
	video_blank();
	void (*stub)(int, int) = (void *)STUB_ADDR;
	memcpy((void *)STUB_ADDR, boot_stub, boot_stub_end-boot_stub);
	stub(flags, ctrl);
}

static void boot_index(int idx, int fast)
{
	if(idx==ngames+1){
		saved_page = page;
		saved_current = menu.current;
		show_log = 1;
		log_page = 0;
		log_pages = (log_count()+MENU_ITEMS-1)/MENU_ITEMS;
		if(log_pages==0) log_pages = 1;
		log_page = log_pages-1;          /* newest first: where a stall shows */
		menu.current = 0;
		fill_log_page();
		return;
	}
	if(idx>=ngames){
		menu_status(&menu, "Booting the CD in the drive ...");
		smpc_cmd(CDON);
		/* FPGA lets the real CD block answer; keep the 4 MB RAM cart. */
		handover(BOOT_REAL_DISC, CS0_RAM4M);
		return;
	}

	menu_status(&menu, fast? "Loading (fast) ..." : "Loading ...");
	int cart = ss_call(MC_MOUNT, idx | (fast? MOUNT_FAST : 0));
	if(cart<0){
		menu_status(&menu, "Can't open this image");
		return;
	}
	handover(0, SAROO_EN | cart);
}

static int handle_log(int ctrl)
{
	if(BUTTON_DOWN(ctrl, PAD_B)){
		show_log = 0;
		page = saved_page;
		menu.current = saved_current;
		fill_page();
		return MENU_RESTART;
	}
	if((BUTTON_DOWN(ctrl, PAD_RIGHT) || BUTTON_DOWN(ctrl, PAD_RT)) && log_page+1<log_pages){
		log_page += 1;
		fill_log_page();
		return MENU_RESTART;
	}
	if((BUTTON_DOWN(ctrl, PAD_LEFT) || BUTTON_DOWN(ctrl, PAD_LT)) && log_page>0){
		log_page -= 1;
		fill_log_page();
		return MENU_RESTART;
	}
	menu_default(&menu, ctrl);
	return 0;
}

static int handle(int ctrl)
{
	if(show_log)
		return handle_log(ctrl);

	if(BUTTON_DOWN(ctrl, PAD_A) || BUTTON_DOWN(ctrl, PAD_START)){
		boot_index(page*MENU_ITEMS + menu.current, 0);
		return show_log? MENU_RESTART : 0;
	}
	if(BUTTON_DOWN(ctrl, PAD_C)){
		boot_index(page*MENU_ITEMS + menu.current, 1);
		return show_log? MENU_RESTART : 0;
	}
	if(BUTTON_DOWN(ctrl, PAD_RIGHT) || BUTTON_DOWN(ctrl, PAD_RT)){
		if(page+1<npages){
			page += 1;
			fill_page();
			return MENU_RESTART;
		}
		return 0;
	}
	if(BUTTON_DOWN(ctrl, PAD_LEFT) || BUTTON_DOWN(ctrl, PAD_LT)){
		if(page>0){
			page -= 1;
			fill_page();
			return MENU_RESTART;
		}
		return 0;
	}
	if(BUTTON_DOWN(ctrl, PAD_UP) && menu.current==0 && page>0){
		page -= 1;
		fill_page();
		menu.current = menu.num-1;
		return MENU_RESTART;
	}
	if(BUTTON_DOWN(ctrl, PAD_DOWN) && menu.current==menu.num-1 && page+1<npages){
		page += 1;
		menu.current = 0;
		fill_page();
		return MENU_RESTART;
	}
	menu_default(&menu, ctrl);
	return 0;
}

int _main(void)
{
	/* CDDA mixing: EFSDL/EFPAN and master volume, as SAROO sets them. */
	*(u8 *)(0x25b00217) = 0xc0;
	*(u8 *)(0x25b00237) = 0xc0;
	*(u16 *)(0x25b00400) = 0x020f;

	/* From here on the FPGA answers the CD-block registers. */
	SS_CTRL = SAROO_EN | CS0_RAM4M;
	smpc_cmd(CDOFF);

	conio_init();
	pad_init();
	printk_putc = NULL;

	ss_call(MC_HELLO, 0);
	ngames = ss_call(MC_LIST, 0);
	if(ngames<0)
		ngames = 0;
	npages = (entries()+MENU_ITEMS-1)/MENU_ITEMS;

	snprintf(version, sizeof(version), "A:boot C:fast  MCU %06x SS %06x",
		LE32((void *)INFO_ADDR)&0xffffff, get_build_date()&0xffffff);

	memset(&menu, 0, sizeof(menu));
	menu.handle = handle;
	menu.version = version;
	page = 0;
	fill_page();

	while(1)
		menu_run(&menu);

	return 0;
}
