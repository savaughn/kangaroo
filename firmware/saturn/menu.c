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
#define MC_FAVORITE 0x0106
#define MC_AREA    0x0107
#define MC_TRACE   0x0110
#define MC_FPGA_CHECK  0x0108
#define MC_FPGA_UPDATE 0x0109
#define MC_LEDS 0x010a
#define MC_DIAG 0x010b
#define MC_PACK_DISC 0x0115
#define MC_PACK 0x010c
#define MC_TPICK_LIST 0x010d
#define MC_TPICK_SET 0x010e
#define MC_SYSTEM_SAVE 0x0116
#define MC_DISC_SAVE 0x0117
#define MC_DISC_PACKS 0x0118
#define MC_SCREENSHOT 0x0119
#define MC_MANAGER 0x0112
#define MC_UI_CONFIG 0x011a
#define MC_GAME_SAVE 0x011b
#define MC_UI_LASTTAB 0x011c
#define MC_GAME_TRANS 0x011d
#define HELLO_LEDS_OFF 0x0004
#define BOOT_REAL_DISC 1
#define BOOT_LOADER 2
#define BOOT_CART 4
#define BOOT_AUTO 8
#define HELLO_COLD 1
#define HELLO_GAME 2
#define HELLO_AUTO 8
#define MOUNT_FAST 0x8000
#define MOUNT_CARTBOOT 0x4000
#define MOUNT_PACK 0x0800
#define MOUNT_VERIFY 0x0100
#define MOUNT_BACKUP 0x0400
#define HELLO_BACKUP 0x0010
#define HELLO_SAVEMEM 0x0020

#define LIST_ADDR  0x22080000
#define MSG_ADDR   0x220a0000
#define INFO_ADDR  0x220a1000
#define TPICK_ADDR 0x220a2000
/* Offsets in the MCU's pack list block (mcu/fw.h). */
#define TPK_COUNT  0x00
#define TPK_FLAGS  0x01
#define TPK_CUR    0x02
#define TPK_STALE  0x03
#define TPK_SAVES  0x04
#define TPK_SAVE_OVERRIDE 0x05
#define TPK_TRANS_OVERRIDE 0x06
#define TP_ADJ 1
#define TPK_ID     0x10
#define TPK_VER    0x20
#define TPK_PATH   0x40
#define TPK_PACKS  0x140
#define TP_MAX     16
/* Offsets in the MCU's info block (mcu/fw.h). */
#define INFO_FPGA_ID   0x04
#define INFO_FPGA_VER  0x06
#define INFO_STAGED    0x08
#define INFO_MCU_VER   0x10
#define LIST_NAME  128
#define LIST_MAX   512
#define META_ADDR  0x22091000
#define RECENT_MAX 16
/* The All view's rows after the games, as offsets from ngames. The last-game
 * row is shown only while Recent is not empty. */
#define ROW_CD   0
#define ROW_LAST 1
#define ROW_LOG  2

#define CLOG_ADDR  0x220b0000
#define CLOG_MAX   2300
#define CLOG_KEEP  500
#define CLOG_ESIZE 28
#define STUB_ADDR  0x060ff000

extern char boot_stub[], boot_stub_end[];
void pad_init(void);

static int ngames, npages, page, console_area, need_redraw;
static int show_log, log_page, log_pages, saved_page, saved_current;
static int view, category_open, category_selected, view_count;
static int view_indices[LIST_MAX+3], entry_map[MENU_ITEMS];
static short category_first[LIST_MAX], category_len[LIST_MAX], category_count;
static MENU_DESC menu;
static char version[64];
static int ss_call(int cmd, int arg);
static int ui_config, last_tab, disc_present;
static void date_str(u32 bcd, char *out, int size);
static void cd_page_fill(void);
static int handle(int ctrl);
static int cd_handle(int ctrl);
static int tab_page[5], tab_current[5], tab_category_open[5], tab_category_selected[5];

static void screenshot_le32(u8 *p, u32 v)
{
	p[0]=v; p[1]=v>>8; p[2]=v>>16; p[3]=v>>24;
}

/* Convert the visible 320x240 pixels from VDP2's 512-byte-stride bitmap into
 * a complete indexed BMP. The Saturn writes palette and pixels in BMP order,
 * leaving the MCU to perform one checked SD write. */
int screenshot_save(void)
{
	volatile u8 *src = (volatile u8 *)VDP2_VRAM;
	u8 *bmp = (u8 *)SHOT_ADDR;
	u8 *palette = bmp+54;
	u8 *pixels = palette+1024;
	volatile u32 *cram = (volatile u32 *)VDP2_CRAM;
	memset(bmp, 0, 54);
	bmp[0]='B'; bmp[1]='M';
	screenshot_le32(bmp+2, SHOT_FILE_BYTES);
	screenshot_le32(bmp+10, 54+1024);
	screenshot_le32(bmp+14, 40);
	screenshot_le32(bmp+18, 320);
	screenshot_le32(bmp+22, 240);
	bmp[26]=1; bmp[28]=8;
	screenshot_le32(bmp+34, SHOT_BYTES);
	screenshot_le32(bmp+38, 2835); screenshot_le32(bmp+42, 2835);
	screenshot_le32(bmp+46, 256);
	for(int i=0; i<256; i++){
		u32 c = cram[i];
		palette[i*4+0] = c>>16; /* BMP blue from native 00BBGGRR CRAM */
		palette[i*4+1] = c>>8;
		palette[i*4+2] = c;
		palette[i*4+3] = 0;
	}
	for(int y=0; y<240; y++)
		for(int x=0; x<320; x++)
			pixels[(239-y)*320+x] = src[y*512+x];
	return ss_call(MC_SCREENSHOT, 0);
}

static int ss_call(int cmd, int arg)
{
	SS_ARG = arg;
	SS_CMD = cmd;
	while(SS_CMD);
	return (short)SS_ARG;
}

/* The cart's LEDs, both off or both on. leds_on mirrors the MCU's state and
 * sets SAROO_LED in SS_CTRL, which the FPGA shows on LED1; every SS_CTRL write
 * that carries the cart's mode also carries led_bits(). */
static int leds_on = 1;

u16 led_bits(void)
{
	return leds_on? 0 : SAROO_LEDS;
}

static void leds_sync(int hello)
{
	leds_on = !(hello & HELLO_LEDS_OFF);
	SS_CTRL = (SS_CTRL & ~SAROO_LEDS) | led_bits();
}

static void leds_toggle(void)
{
	leds_on = !leds_on;
	ss_call(MC_LEDS, leds_on);
	SS_CTRL = (SS_CTRL & ~SAROO_LEDS) | led_bits();
}

static char *game_name(int i)
{
	return (char *)(LIST_ADDR + 0x10 + i*LIST_NAME);
}

static u8 *menu_meta(void)
{
	return (u8 *)META_ADDR;
}

static int category_prefix(int idx)
{
	char *s = game_name(idx);
	for(int i=0; s[i] && i<LIST_NAME-3; i++)
		if(s[i]==' ' && s[i+1]=='/' && s[i+2]==' ') return i;
	return 0;
}

/* A game's name without its category prefix. */
static char *game_title(int idx)
{
	char *name = game_name(idx);
	int len = category_prefix(idx);
	if(len) name += len+3;
	return name;
}

/* The last game played: the first entry of the Recent list, or -1. */
static int last_game(void)
{
	int n = menu_meta()[512];
	if(n>RECENT_MAX) n = RECENT_MAX;
	for(int i=0; i<n; i++){
		int idx = menu_meta()[513+i*2] | (menu_meta()[514+i*2]<<8);
		if(idx>=0 && idx<ngames) return idx;
	}
	return -1;
}

static void build_categories(void)
{
	category_count = 0;
	for(int i=0; i<ngames; i++){
		int len = category_prefix(i), found = 0;
		for(int j=0; j<category_count; j++){
			int first = category_first[j];
			if(category_len[j]==len && (len==0 || strncmp(game_name(first), game_name(i), len)==0)){
				found = 1;
				break;
			}
		}
		if(!found){
			category_first[category_count] = i;
			category_len[category_count] = len;
			category_count++;
		}
	}
}

static void category_name(int cat, char *out, int size)
{
	int len = category_len[cat];
	if(!len){ snprintf(out, size, "Unfiled"); return; }
	if(len>=size) len = size-1;
	memcpy(out, game_name(category_first[cat]), len);
	out[len] = 0;
}

static int game_in_category(int idx, int cat)
{
	int len = category_len[cat];
	return category_prefix(idx)==len &&
		(len==0 || strncmp(game_name(idx), game_name(category_first[cat]), len)==0);
}

static void build_view(void)
{
	view_count = 0;
	if(view==3 && !category_open){
		for(int i=0; i<category_count; i++) view_indices[view_count++] = i;
	}else if(category_open){
		for(int i=0; i<ngames; i++)
			if(game_in_category(i, category_selected)) view_indices[view_count++] = i;
	}else if(view==0){
		for(int i=0; i<ngames; i++) view_indices[view_count++] = i;
		view_indices[view_count++] = ngames+ROW_CD;
		if(last_game()>=0) view_indices[view_count++] = ngames+ROW_LAST;
		view_indices[view_count++] = ngames+ROW_LOG;
	}else if(view==1){
		for(int i=0; i<ngames; i++)
			if(menu_meta()[i]) view_indices[view_count++] = i;
	}else{
		int n = menu_meta()[512];
		if(n>RECENT_MAX) n = RECENT_MAX;
		for(int i=0; i<n; i++){
			int idx = menu_meta()[513+i*2] | (menu_meta()[514+i*2]<<8);
			if(idx>=0 && idx<ngames) view_indices[view_count++] = idx;
		}
	}
	npages = (view_count+MENU_ITEMS-1)/MENU_ITEMS;
	if(npages==0) npages=1;
	if(page>=npages) page=npages-1;
}

/* After the games: boot the disc in the drive, and the last boot's log. */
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
	menu.view = 4;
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
		menu.marks[i] = 0;
	}
	if(n==0)
		menu.marks[0] = 0;
	if(n==0)
		add_menu_item(&menu, "(no CD-block commands since the last boot)");
	snprintf(menu.title, sizeof(menu.title), "Boot log: %d  page %d/%d  B: back",
		(int)log_total(), log_page+1, log_pages);
	menu.tab[0] = 0;
	menu.pages[0] = 0;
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
	static char *names[4] = { "ALL GAMES", "FAVORITES", "RECENT", "FOLDERS" };
	if(view==MENU_VIEW_CD){
		cd_page_fill();
		menu.handle=handle;
		menu.current=tab_current[4];
		return;
	}
	build_view();
	menu.num = 0;
	menu.view = category_open? 5 : view;
	for(int i=0; i<MENU_ITEMS; i++){
		int pos = page*MENU_ITEMS + i;
		if(pos>=view_count)
			break;
		int idx = view_indices[pos];
		entry_map[i] = idx;
		if(view==3 && !category_open){
			char name[64];
			int count = 0;
			category_name(idx, name, sizeof(name));
			for(int g=0; g<ngames; g++)
				if(game_in_category(g, idx)) count++;
			snprintf(tmp, sizeof(tmp), "%s  (%d)", name, count);
		}
		else if(idx<ngames)
			utf8_copy(tmp, game_title(idx), 92);
		else if(idx==ngames+ROW_CD)
			snprintf(tmp, sizeof(tmp), "Boot the CD in the drive");
		else if(idx==ngames+ROW_LAST){
			char name[80];
			utf8_copy(name, game_title(last_game()), 77);
			snprintf(tmp, sizeof(tmp), "Run last game: %s", name);
		}
		else
			snprintf(tmp, sizeof(tmp), "Last boot log");
		add_menu_item(&menu, tmp);
		menu.marks[i] = idx<ngames && (view!=3 || category_open)? menu_meta()[idx] : 0;
	}
	if(menu.num==0){
		add_menu_item(&menu, view==1? "No favorites - use X in All" :
			view==2? "No recently played games" : "No games here");
		entry_map[0] = -1;
		menu.marks[0] = 0;
	}
	if(category_open){
		char name[40];
		category_name(category_selected, name, sizeof(name));
		menu.title[0] = 0;
		snprintf(menu.tab, sizeof(menu.tab), "%s  %d", name, view_count);
	}else{
	snprintf(menu.title, sizeof(menu.title), "Kangaroo v%s", KANGAROO_VERSION);
		snprintf(menu.tab, sizeof(menu.tab), "%s  %d", names[view], view_count);
	}
	snprintf(menu.pages, sizeof(menu.pages), "%d/%d", page+1, npages);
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

/* The boot in progress is an autostart: the MCU arms its failed-try marker. */
static int autostarting;

static void handover(int flags, int ctrl)
{
	if(autostarting)
		flags |= BOOT_AUTO;
	video_blank();
	void (*stub)(int, int) = (void *)STUB_ADDR;
	memcpy((void *)STUB_ADDR, boot_stub, boot_stub_end-boot_stub);
	stub(flags, ctrl | led_bits());
}

/* Waits for the drive to settle; returns its status. */
/* A step of the disc boot for the MCU's boot log (event 21): the step in the
 * top 4 bits, the value in the low 12. */
static void trace(int step, int v)
{
	ss_call(MC_TRACE, (step<<12) | (v&0xfff));
}

static int drive_wait(int ms, int cancel)
{
	int s;
	reset_timer();
	while(1){
		if(cancel && pad_read()>0)
			return -1;
		s = cdboot_drive_status();
		if(s==STATUS_PAUSE || s==STATUS_STANDBY || s==STATUS_PLAY || s>=STATUS_OPEN)
			return s;
		if(TICK2MS(get_timer())>ms)
			return s;
	}
}

static u32 le32_at(const u8 *p)
{
	return p[0] | (p[1]<<8) | (p[2]<<16) | ((u32)p[3]<<24);
}

/*
 * The pack for the disc in the drive, its IP at CDBOOT_IP: REAL_DISC_PACKS.md. The MCU
 * finds it and copies its code to cart RAM, where it stays inert until read_1st puts in
 * the jump. NULL with no pack, a wrong IP CRC, an old MCU, or a BIOS without this boot.
 */
static const PACKJOB *disc_pack(void)
{
	static PACKJOB job;
	u8 *m = (u8 *)MSG_ADDR;

	if(!savemem_supported())
		return NULL;
	if(ss_call(MC_DISC_PACKS, 2)==0)
		return NULL;
	memcpy(m, CDBOOT_IP+0x20, 16);
	if(ss_call(MC_PACK_DISC, 0)!=1)
		return NULL;
	if(boot_crc(CDBOOT_IP, 16*2048)!=le32_at(m+16))
		return NULL;
	job.crc = le32_at(m+20);
	job.size = le32_at(m+28);
	job.entry = le32_at(m+32+8);
	memcpy(job.orig, m+32+12, 12);
	job.stub = 0x02800000;
	return &job;
}

/*
 * The disc in the Saturn's own drive. A Saturn disc for this console's area
 * goes through the stock BIOS after SYSRES, as if there were no cartridge;
 * an audio CD the same way, to the BIOS's CD player. A foreign disc or a
 * CD-R is booted by cdboot.c from here, without a reset. Returns only on
 * error, with the message; the drive is left on.
 */
static char *drive_boot(int cancel)
{
	int s = drive_wait(15000, cancel);
	trace(1, s);
	if(s<0)
		return "";
	if(s==STATUS_OPEN || s==STATUS_NODISC)
		return "No disc in the drive";
	if(s!=STATUS_PAUSE && s!=STATUS_STANDBY && s!=STATUS_PLAY)
		return "The drive isn't ready";

	int auth = cdboot_auth();
	trace(2, auth);
	if(auth==1){
		trace(5, 1);
		handover(BOOT_REAL_DISC, CS0_RAM4M);
	}
	if(auth!=2 && auth!=4)
		return "Not a Saturn disc";
	int r = cdboot_read_ip();
	trace(3, r);
	if(r)
		return "Not a Saturn disc, or can't read it";
	int ok = cdboot_area_ok(CDBOOT_IP, console_area);
	trace(4, ok);
	/* A pack for this disc comes before the reset: nothing of ours survives that. */
	const PACKJOB *job = disc_pack();
	int saves = ss_call(MC_SYSTEM_SAVE, 2)==1;
	if(saves && !savemem_supported())
		return "SD system memory isn't supported by this BIOS";
	int hook = job!=NULL || saves;
#ifdef BOOT_PROBE
	/* Test builds of REAL_DISC_PACKS.md: the hook boot with no pack, too. */
	hook = savemem_supported();
#endif
	if(!hook && auth==4 && ok!=0){
		trace(5, 2);
		handover(BOOT_REAL_DISC, CS0_RAM4M);
	}

	trace(5, job? 5 : hook? 4 : 3);
	ss_call(MC_BOOT, BOOT_REAL_DISC | BOOT_LOADER);
	/* Boot cleanup comes first; the pack lookup also reuses MSG_ADDR. */
	if(saves){
		memcpy((void *)MSG_ADDR, CDBOOT_IP+0x20, 16);
		if(ss_call(MC_DISC_SAVE, 0)!=1)
			return "Can't open SD system memory";
	}
	video_blank();
	r = hook? hook_boot(saves, job) : cdboot_boot(console_area);
	static char err[48];
	snprintf(err, sizeof(err), "The BIOS refused the disc (%d)", r);
	/* The screen was blanked for the boot: say why, then redraw the menu. */
	conio_init();
	conio_message(err);
	msleep(2000);
	need_redraw = 1;
	return err;
}

/*
 * A game booted through the cartridge (BOOT_CART): the BIOS has started
 * ssfirm again after the reset, and the MCU has the game mounted. Boot the
 * emulated disc the way cdboot.c boots a foreign one, without the drive: the
 * BIOS's own loadcd_boot checks the IP and starts the game. The MCU already
 * rewrote the area in the IP it serves (MC_AREA), so none is passed here.
 * Returns only on error, with the message.
 */
static int game_fail_st = -1;
static u32 game_fail_ms;
static u16 game_fail_r[5];

static char *game_boot(int cart, int savemem)
{
	/* The real drive is off; the FPGA answers the CD-block registers. */
	smpc_cmd(CDOFF);
	SS_CTRL = SAROO_EN | cart | led_bits();

	int s = drive_wait(15000, 0);
	if(s!=STATUS_PAUSE && s!=STATUS_STANDBY && s!=STATUS_PLAY){
		game_fail_ms = TICK2MS(get_timer());
		game_fail_st = s;
		game_fail_r[0] = CR1; game_fail_r[1] = CR2; game_fail_r[2] = CR3;
		game_fail_r[3] = CR4; game_fail_r[4] = HIRQ;
		return "The emulated drive isn't ready";
	}
	int auth = cdboot_auth();
	if(auth!=4)
		return "The game wasn't accepted as a Saturn disc";
	int r = cdboot_read_ip();
	if(r){
		static char err[48];
		snprintf(err, sizeof(err), "Can't read the game's IP (%d)", r);
		return err;
	}
	if(savemem && !savemem_supported())
		return "SD system memory isn't supported by this BIOS";
	r = savemem? savemem_boot() : cdboot_boot(0);
	static char err[48];
	snprintf(err, sizeof(err), "The BIOS refused the game (%d)", r);
	return err;
}

#ifdef BOOT_PROBE
/* After a Reset: the last hook boot's record, on screen and in fw_bootlog.txt. */
static void probe_report(void)
{
	if(PROBE->magic!=PROBE_MAGIC)
		return;
	snprintf((char *)MSG_ADDR, 200, "probe: stages %02x load %08x crc64k %08x crc240208 %08x ret %d pack %02x stub %08x\r\n",
		(unsigned)PROBE->stages, (unsigned)PROBE->load, (unsigned)PROBE->crc64k,
		(unsigned)PROBE->crc_file, (int)PROBE->ret, (unsigned)PROBE->pack, (unsigned)PROBE->stub);
	ss_call(MC_DIAG, 0);
	conio_message((char *)MSG_ADDR);
	PROBE->magic = 0;
	msleep(6000);
}
#endif

static int redraw(void)
{
	int r = need_redraw;
	need_redraw = 0;
	return r;
}

/* Power-on with a disc in the drive: boot it, as a Saturn without the
 * cartridge would. Holding a button keeps the menu. */
static void autoboot(void)
{
	conio_message("Checking the CD drive (hold a button for the menu)");
	cdboot_drive_on();
	char *err = drive_boot(1);
	if(err[0]){
		conio_message(err);
		msleep(1500);
	}
}

/* The buttons held now (low 16 bits of pad_read). pad_read answers -1 until
 * the SMPC has a frame's data, so poll for it; 0 if none or no answer. */
static int pad_held(void)
{
	reset_timer();
	while(TICK2MS(get_timer())<100){
		int p = pad_read();
		if(p>=0)
			return p&0xffff;
	}
	return 0;
}

/* Autostart's window to cancel: 1 if the last game should boot, 0 if a button
 * (other than L and R together, which asks for the same game) was pressed. */
static int autostart_wait(int ms)
{
	conio_message("Starting last game (hold a button for the menu)");
	reset_timer();
	while(TICK2MS(get_timer())<ms){
		int p = pad_read();
		if(p>0)
			return (p&0xffff)==(PAD_LT|PAD_RT);
	}
	return 1;
}

static void boot_index(int idx, int fast)
{
	if(idx==ngames+ROW_LOG){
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
		/* The real CD block answers from here; keep the 4 MB RAM cart. */
		cdboot_drive_on();
		char *err = drive_boot(0);
		cdboot_drive_off();
		menu_status(&menu, err);
		return;
	}

	menu_status(&menu, fast? "Loading (fast) ..." : "Loading ...");
	int cart = ss_call(MC_MOUNT, idx | (fast? MOUNT_FAST : 0));
	if(cart<0){
		menu_status(&menu, "Can't open this image");
		return;
	}
	/* The pack check takes seconds for a big pack: do it here, while the menu
	 * can still say so. Without a pack (or on an old MCU, which answers -1)
	 * it only arms the region patch. */
	if(cart & MOUNT_VERIFY)
		menu_status(&menu, "Verifying translation pack ...");
	else if(cart & MOUNT_PACK)
		menu_status(&menu, "Loading translation pack ...");
	ss_call(MC_PACK, 0);
	if(cart & MOUNT_CARTBOOT){
		/* Through the cartridge: the BIOS runs ssfirm again, and _main boots
		 * the game (game_boot). The BIOS sees the same RAM cartridge as at
		 * power-on; the game's own mode is set there. */
		handover(BOOT_CART, SAROO_EN | CS0_RAM4M);
	}
	handover(0, SAROO_EN | (cart & 0x3000) | ((cart & MOUNT_BACKUP)? CS0_BACKUP : 0));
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

/* Start menu actions. */
#define INFO_SOFTWARE 0
#define INFO_SETTINGS 1
#define INFO_UI_SETTINGS 2
#define INFO_MGR   3
#define INFO_ABOUT 4
#define SW_FLASH 0

static MENU_DESC info;
static MENU_DESC software;
static MENU_DESC about;
static int info_staged, info_confirm;
static u32 info_staged_n;
static char info_note[96];
static void software_fill(void);

static void date_str(u32 bcd, char *out, int size)
{
	static const int shifts[8] = { 28, 24, 20, 16, 12, 8, 4, 0 };
	if(size<11){
		if(size>0) out[0]=0;
		return;
	}
	for(int i=0; i<8; i++){
		int digit = (bcd>>shifts[i])&0xf;
		int pos = i<4? i : i<6? i+1 : i+2;
		out[pos] = digit<10? '0'+digit : '?';
	}
	out[4]='-'; out[7]='-'; out[10]=0;
}

static void info_flash_label(void)
{
	if(info_confirm)
		snprintf(software.items[SW_FLASH], 96, "Press A again to flash the FPGA");
	else if(info_note[0])
		snprintf(software.items[SW_FLASH], 96, "%s", info_note);
	else if(info_staged)
		snprintf(software.items[SW_FLASH], 96, "Update FPGA: %u bytes staged", info_staged_n);
	else
		snprintf(software.items[SW_FLASH], 96, "Update FPGA (no file in /SAROO/update)");
}

/* Waits for A or B to close a modal, then for both to be let go. Without the
 * second wait, a button still held after the close is seen by the menu
 * underneath, which can repeat the action that opened the modal or leave the
 * page. pad_read() returns -1 when no data is ready, which is not a press.
 * No msleep here: msleep() resets the timer that conio_getc() uses to debounce
 * the pad, so a press would never settle and A and B would be ignored. The
 * menu loop polls the same way, without a delay. */
static void modal_wait(void)
{
	int p;
	u32 ctrl;
	do{
		ctrl = conio_getc();
	}while(!BUTTON_DOWN(ctrl, PAD_A) && !BUTTON_DOWN(ctrl, PAD_B));
	do{
		p = pad_read();
	}while(p!=-1 && (p & (PAD_A|PAD_B)));
}

/* Writes the staged file to the FPGA. The MCU does the work while the Saturn
 * waits in ss_call, so the modal is drawn first and stays on screen. A
 * successful write never returns: the console has to be power-cycled. */
static void flash_fpga(void)
{
	char *working[] = { "Updating the FPGA", "Don't turn off the console." };
	char *done[] = { "FPGA update written.",
		"Please turn the console off and back on",
		"again to complete the update." };
	char *failed[] = { "No update written", "(file missing from /SAROO/update?)" };

	menu_modal(working, 2);
	if(ss_call(MC_FPGA_UPDATE, 0)==0){
		menu_modal(done, 3);
		while(1)
			msleep(100);
	}
	menu_modal(failed, 2);
	modal_wait();
	snprintf(info_note, sizeof(info_note), "No update written (file missing?)");
}

/*
 * Drive diagnostics (rip phase 1, firmware/RIP_TO_SD.md): times the mailbox
 * and bursts to the cart SDRAM, reads the disc's TOC from the real drive, and
 * has the MCU append the text to /SAROO/fw_bootlog.txt. Writes nothing else.
 *
 * SS_TIMER ticks once per 100 FPGA clocks (ss_timer_feed in SSMaster.v); the
 * FPGA clock is the 50 MHz oscillator x2 (mainpll.v), so 1 tick = 1 us. The
 * rate is from the RTL, not measured: the log also gives the ticks that
 * SS_TIMER counted in a 20 ms msleep (FRT based), which should be near 20000.
 *
 * The cart-SDRAM scratch is Saturn 0x22200000 (window offset 0x200000, in the
 * ROM-cart half, past ssfirm.bin and its font which end at 0x76000). Nothing in
 * mcu/ uses it: LIST/META/MSG/INFO/TPICK/CLOG/PATH sit at 0x80000-0xc7000 (fw.h), the
 * RAM cart at 0x400000-0x7fffff and translation packs at 0x800000-0xffffff;
 * only load_rom() reaches over it, and that replaces the menu. The test
 * saves and restores what it overwrites anyway.
 */
#define DIAG_MAX     4000      /* mcu/fw.h: longest MC_DIAG text */
#define DIAG_TICK_HZ 1000000
#define DIAG_CALLS   1000
#define DIAG_SCRATCH 0x22200000
#define DIAG_WORDS   2048
#define DIAG_PASSES  8
#define DIAG_HRAM    0x06080000
#define DIAG_SEED    0x1234
#define DIAG_MAXTRACK 99

static char diag_text[DIAG_MAX];
static int diag_len;
static u16 diag_save[DIAG_WORDS];
static u32 diag_toc[102];
static char diag_sum[10][64];

static void diag_add(char *line)
{
	int n = strlen(line);
	if(diag_len+n>=DIAG_MAX-1)
		return;
	memcpy(diag_text+diag_len, line, n+1);
	diag_len += n;
}

#define DLINE(...) do{ char l_[96]; snprintf(l_, sizeof(l_), __VA_ARGS__); diag_add(l_); }while(0)

/* SS_TIMER is read as two 16-bit halves; take a read that no carry tore. */
static u32 ss_ticks(void)
{
	u32 a = SS_TIMER, b = SS_TIMER;
	while(b-a>1000){
		a = b;
		b = SS_TIMER;
	}
	return b;
}

/* 16-bit accesses to the cart SDRAM: read, write seed+index, and read back
 * counting the words that differ from that. They are copied to work RAM and run
 * there (as auth_hram is), so their instruction fetches and spills stay off
 * the A-bus that is being timed; they call nothing. Few variables, so GCC
 * keeps them all in registers (checked in the disassembly). */
static int burst_rd(volatile u16 *p, int words, int passes)
{
	int v = 0;
	for(int k=0; k<passes; k++){
		volatile u16 *q = p;
		for(int i=0; i<words; i+=4){
			v += q[0]; v += q[1]; v += q[2]; v += q[3];
			q += 4;
		}
	}
	return v;
}

static int burst_wr(volatile u16 *p, int words, int passes, int seed)
{
	for(int k=0; k<passes; k++){
		volatile u16 *q = p;
		int x = seed;
		for(int i=0; i<words; i+=4){
			q[0] = x; q[1] = x+1; q[2] = x+2; q[3] = x+3;
			q += 4;
			x += 4;
		}
	}
	return 0;
}

static int burst_ck(volatile u16 *p, int words, int passes, int seed)
{
	int bad = 0;
	for(int k=0; k<passes; k++){
		volatile u16 *q = p;
		int x = seed;
		for(int i=0; i<words; i+=4){
			bad += q[0]!=(x&0xffff);
			bad += q[1]!=((x+1)&0xffff);
			bad += q[2]!=((x+2)&0xffff);
			bad += q[3]!=((x+3)&0xffff);
			q += 4;
			x += 4;
		}
	}
	return bad;
}
static void burst_end(void) { }

static u32 diag_rate(u32 bytes, u32 ticks)
{
	return ticks? bytes*1000/ticks : 0;      /* KB/s at 1 tick = 1 us */
}

static void diag_run(void)
{
	char *working[] = { "Drive diagnostics", "Measuring (about 10 s) ..." };
	char *sl[10];
	u32 t_cal, t_mb, t_rd, t_wr, t_ck, t_wait, t_toc;
	int i, bad, rest = 0, n = 0, s, toc_r = -9, log;
	volatile u16 *sc = (volatile u16 *)DIAG_SCRATCH;
	int (*rd)(volatile u16 *, int, int) = (void *)(DIAG_HRAM + (int)burst_rd - (int)burst_rd);
	int (*wr)(volatile u16 *, int, int, int) = (void *)(DIAG_HRAM + (int)burst_wr - (int)burst_rd);
	int (*ck)(volatile u16 *, int, int, int) = (void *)(DIAG_HRAM + (int)burst_ck - (int)burst_rd);
	u32 words = DIAG_WORDS*DIAG_PASSES, bytes = words*2;

	menu_modal(working, 2);
	diag_len = 0;
	diag_text[0] = 0;

	/* The timer's rate against the FRT's. */
	SS_TIMER = 0;
	msleep(20);
	t_cal = ss_ticks();

	/* One ss_call, averaged: a no-op, the console's own area code again. */
	SS_TIMER = 0;
	for(i=0; i<DIAG_CALLS; i++)
		ss_call(MC_AREA, console_area);
	t_mb = ss_ticks();

	/* The cart-SDRAM window: read, save, write, read back and check, restore. */
	t_rd = t_wr = t_ck = 0;
	bad = -1;
	if((int)burst_rd<(int)burst_wr && (int)burst_wr<(int)burst_ck && (int)burst_ck<(int)burst_end &&
	   (int)burst_end-(int)burst_rd<=0x400){
		memcpy((void *)DIAG_HRAM, (void *)burst_rd, (int)burst_end-(int)burst_rd);
		SS_TIMER = 0;
		rd(sc, DIAG_WORDS, DIAG_PASSES);
		t_rd = ss_ticks();
		for(i=0; i<DIAG_WORDS; i++)
			diag_save[i] = sc[i];
		SS_TIMER = 0;
		wr(sc, DIAG_WORDS, DIAG_PASSES, DIAG_SEED);
		t_wr = ss_ticks();
		SS_TIMER = 0;
		bad = ck(sc, DIAG_WORDS, DIAG_PASSES, DIAG_SEED);
		t_ck = ss_ticks();
		for(i=0; i<DIAG_WORDS; i++)
			sc[i] = diag_save[i];
		for(i=0; i<DIAG_WORDS; i++)
			rest += sc[i]!=diag_save[i];
	}

	/* The disc, from the real drive; the Saturn is not reset. The drive is
	 * left as the CD row of the All view leaves it: off, FPGA answering. */
	cdboot_drive_on();
	SS_TIMER = 0;
	s = drive_wait(15000, 0);
	t_wait = ss_ticks();
	t_toc = t_wait;
	if(s==STATUS_PAUSE || s==STATUS_STANDBY || s==STATUS_PLAY){
		toc_r = cdboot_read_toc(diag_toc);
		t_toc = ss_ticks();
	}
	cdboot_drive_off();

	DLINE("\n# drive diagnostics (menu, ssfirm v%s)\n", KANGAROO_VERSION);
	DLINE("timer: assumed %u Hz (FPGA clock 100 MHz / 100); a 20 ms msleep read %u ticks\n",
		DIAG_TICK_HZ, t_cal);
	DLINE("mailbox: %d x ss_call(MC_AREA) took %u ticks = %u ns each\n",
		DIAG_CALLS, t_mb, t_mb*1000/DIAG_CALLS);
	DLINE("cart sdram: scratch %08x, %d words x %d passes, 16-bit accesses run from work RAM\n",
		DIAG_SCRATCH, DIAG_WORDS, DIAG_PASSES);
	if(bad<0)
		DLINE("cart sdram: not run (burst functions not laid out as expected)\n");
	else{
		DLINE("cart sdram: read  %u ticks, %u ns/word, %u KB/s\n", t_rd, t_rd*1000/words, diag_rate(bytes, t_rd));
		DLINE("cart sdram: write %u ticks, %u ns/word, %u KB/s\n", t_wr, t_wr*1000/words, diag_rate(bytes, t_wr));
		DLINE("cart sdram: check %u ticks, %u ns/word; %d of %u words wrong; scratch restored %s\n",
			t_ck, t_ck*1000/words, bad, words, rest? "NO" : "yes");
	}
	if(toc_r==0){
		int first = (diag_toc[99]>>16)&0xff, last = (diag_toc[100]>>16)&0xff;
		int type = (diag_toc[99]>>8)&0xff;
		DLINE("toc: drive ready after %u ms, TOC read in %u ms\n", t_wait/1000, (t_toc-t_wait)/1000);
		if(first<1 || last>DIAG_MAXTRACK || first>last){
			DLINE("toc: invalid, A0 %08x A1 %08x lead-out %08x\n",
				diag_toc[99], diag_toc[100], diag_toc[101]);
		}else{
			DLINE("toc: tracks %d-%d, disc type %02x, A0 %08x A1 %08x\n",
				first, last, type, diag_toc[99], diag_toc[100]);
			for(i=first; i<=last; i++){
				u32 e = diag_toc[i-1];
				if(e==0xffffffff)
					DLINE("track %2d: no entry\n", i);
				else
					DLINE("track %2d: ctl/adr %02x (%s) FAD %d\n",
						i, e>>24, (e>>24)&0x40? "data" : "audio", e&0xffffff);
			}
			DLINE("lead-out: ctl/adr %02x FAD %d\n", diag_toc[101]>>24, diag_toc[101]&0xffffff);
			n = last-first+1;
		}
	}else if(toc_r==-9){
		DLINE("toc: not read, drive status %02x after %u ms\n", s, t_wait/1000);
	}else{
		DLINE("toc: Get TOC failed (%d) after %u ms, drive status %02x\n", toc_r, t_toc/1000, s);
	}

	/* The MCU appends it; an older MCU answers -1 to the unknown command. */
	memcpy((void *)MSG_ADDR, diag_text, diag_len+1);
	log = ss_call(MC_DIAG, 0);

	snprintf(diag_sum[0], 64, "Drive diagnostics");
	snprintf(diag_sum[1], 64, "Mailbox: %u.%02u us per call", t_mb/DIAG_CALLS, (t_mb*100/DIAG_CALLS)%100);
	snprintf(diag_sum[2], 64, "Cart RAM write: %u KB/s, %u ns/word", diag_rate(bytes, t_wr), t_wr*1000/words);
	snprintf(diag_sum[3], 64, "Cart RAM read: %u KB/s, %u ns/word", diag_rate(bytes, t_rd), t_rd*1000/words);
	if(bad<0)
		snprintf(diag_sum[4], 64, "Cart RAM test not run");
	else
		snprintf(diag_sum[4], 64, "Cart RAM check: %d wrong of %u words", bad, words);
	if(n)
		snprintf(diag_sum[5], 64, "Disc: %d tracks, lead-out FAD %d", n, diag_toc[101]&0xffffff);
	else if(toc_r==-9 && (s==STATUS_OPEN || s==STATUS_NODISC))
		snprintf(diag_sum[5], 64, "No disc in the drive");
	else if(toc_r==-9)
		snprintf(diag_sum[5], 64, "The drive isn't ready (status %02x)", s);
	else
		snprintf(diag_sum[5], 64, "Can't read the TOC (%d)", toc_r);
	if(log>=0)
		snprintf(diag_sum[6], 64, "Log: %d bytes added to fw_bootlog.txt", log);
	else
		snprintf(diag_sum[6], 64, "Not logged (old MCU, or SD error)");
	snprintf(diag_sum[7], 64, "A or B: back");
	for(i=0; i<8; i++)
		sl[i] = diag_sum[i];
	menu_modal(sl, 8);
	modal_wait();
}

/* Waits for A or B, then for both to be let go (as modal_wait). 1 for A. */
static int ab_wait(void)
{
	u32 ctrl;
	int p;
	do{
		ctrl = conio_getc();
	}while(!BUTTON_DOWN(ctrl, PAD_A) && !BUTTON_DOWN(ctrl, PAD_B));
	do{
		p = pad_read();
	}while(p!=-1 && (p & (PAD_A|PAD_B)));
	return BUTTON_DOWN(ctrl, PAD_A)? 1 : 0;
}

static MENU_DESC settings;
static int system_saves, disc_translations;
static MENU_DESC ui_settings;

#define UI_VISIBLE 0x000f
#define UI_LAST_TAB 0x0010
#define UI_FIXED_SHIFT 5
#define UI_FIXED_MASK 0x0060
#define UI_SAFE_TOP 0x0080
#define UI_SAFE_BOTTOM 0x0100
#define UI_AUTO_CD 0x0200
#define UI_CD_VISIBLE 0x0400
#define UI_DEFAULT_CD 0x0800
#define SETTINGS_DIAG 2
static char *tab_names[5] = { "ALL", "FAV", "Recent", "Folders", "CD" };

static int config_fixed_tab(int config)
{
	return (config & UI_FIXED_MASK) >> UI_FIXED_SHIFT;
}

static int config_set_fixed(int config, int tab)
{
	return (config & ~UI_FIXED_MASK) | ((tab&3) << UI_FIXED_SHIFT);
}

static int next_visible_tab(int config, int start, int direction);
static int tab_enabled(int config, int slot);
static void change_tab(int next);

static int config_save(int next)
{
	int r = ss_call(MC_UI_CONFIG, next);
	if(r<0){
		char *failed[] = { "Couldn't save UI settings", "Is the SD card writable?", "A or B: back" };
		menu_modal(failed, 3);
		modal_wait();
		return 0;
	}
	ui_config = r;
	menu_set_safe_area(!!(ui_config&UI_SAFE_TOP), !!(ui_config&UI_SAFE_BOTTOM));
	menu_set_tabs(ui_config&UI_VISIBLE, !!(ui_config&UI_CD_VISIBLE));
	int active_slot=view==MENU_VIEW_CD? 4 : view;
	if((view<4 && !(ui_config&(1<<view))) || (view==MENU_VIEW_CD && !(ui_config&UI_CD_VISIBLE))){
		int nextslot=next_visible_tab(ui_config, active_slot, 1);
		change_tab(nextslot==4? MENU_VIEW_CD : nextslot);
	}
	return 1;
}

static void ui_settings_labels(void)
{
	for(int i=0; i<5; i++)
		snprintf(ui_settings.items[i], 96, "%s tab: %s", i==0? "All" : i==1? "Favorites" : tab_names[i],
		(i==4? ui_config&UI_CD_VISIBLE : ui_config&(1<<i))? "shown" : "hidden");
	int def = ui_config&UI_LAST_TAB? 5 : ui_config&UI_DEFAULT_CD? 4 : config_fixed_tab(ui_config);
	snprintf(ui_settings.items[5], 96, "Default tab: %s", def==5? "Last Used" :
		def==0? "All" : def==1? "Favorites" : tab_names[def]);
	snprintf(ui_settings.items[6], 96, "Enable Safe Area: %s",
		(ui_config&UI_SAFE_TOP) && (ui_config&UI_SAFE_BOTTOM)? "On" : "Off");
}

static int tab_enabled(int config, int slot)
{
	return slot==4? !!(config&UI_CD_VISIBLE) : !!(config&(1<<slot));
}

static int next_visible_tab(int config, int start, int direction)
{
	for(int n=0; n<5; n++){
		start = (start + direction + 5) % 5;
		if(tab_enabled(config, start)) return start;
	}
	return 0;
}

static int config_set_default(int config, int choice)
{
	config &= ~(UI_LAST_TAB|UI_FIXED_MASK|UI_DEFAULT_CD);
	if(choice==5) return config|UI_LAST_TAB;
	if(choice==4) return config|UI_DEFAULT_CD;
	return config_set_fixed(config, choice);
}

static int ui_settings_handle(int ctrl)
{
	if(BUTTON_DOWN(ctrl, PAD_B) || BUTTON_DOWN(ctrl, PAD_START)) return MENU_EXIT;
	if(BUTTON_DOWN(ctrl, PAD_A)){
		int next = ui_config;
		if(ui_settings.current<5){
			int slot=ui_settings.current;
			if(slot==4) next ^= UI_CD_VISIBLE;
			else next ^= 1<<slot;
			if(!(next&UI_VISIBLE) && !(next&UI_CD_VISIBLE)) next=ui_config;
			int def=next&UI_LAST_TAB? 5 : next&UI_DEFAULT_CD? 4 : config_fixed_tab(next);
			if(def<5 && !tab_enabled(next, def))
				next=config_set_default(next, next_visible_tab(next, def, 1));
		}else if(ui_settings.current==5){
			int def=next&UI_LAST_TAB? 5 : next&UI_DEFAULT_CD? 4 : config_fixed_tab(next);
			for(int i=1; i<=6; i++){
				int candidate=(def+i)%6;
				if(candidate==5 || tab_enabled(next,candidate)){
					next=config_set_default(next,candidate);
					break;
				}
			}
		}else if(ui_settings.current==6){
			if((next&UI_SAFE_TOP) && (next&UI_SAFE_BOTTOM)) next &= ~(UI_SAFE_TOP|UI_SAFE_BOTTOM);
			else next |= UI_SAFE_TOP|UI_SAFE_BOTTOM;
		}
		if(config_save(next)){
			ui_settings_labels();
			return MENU_RESTART;
		}
		return MENU_RESTART;
	}
	return menu_default(&ui_settings, ctrl);
}

static void ui_settings_run(void)
{
	memset(&ui_settings, 0, sizeof(ui_settings));
	ui_settings.view = 10;
	ui_settings.version = version;
	ui_settings.handle = ui_settings_handle;
	strcpy(ui_settings.title, "User Interface");
	for(int i=0; i<7; i++) add_menu_item(&ui_settings, "");
	ui_settings_labels();
	menu_run(&ui_settings);
}

static int cd_checked, cd_ready;
static int cd_settings_loaded;
static int cd_status_value;
static char cd_title[64], cd_id[24], cd_area[24];

static void copy_field(char *dst, int size, char *src, int limit)
{
	int n=0;
	if(size<=0) return;
	while(n<size-1 && n<limit && src[n] && (u8)src[n]>=32 && (u8)src[n]<127){
		dst[n]=src[n];
		n++;
	}
	dst[n]=0;
}

static void cd_labels(MENU_DESC *m)
{
	if(!cd_checked){
		snprintf(m->items[0], 96, "Disc: not checked");
		snprintf(m->items[1], 96, "Use Refresh disc to check the drive");
		m->items[2][0]=0;
		snprintf(m->items[5], 96, "Refresh disc information");
	}else if(!cd_ready){
		snprintf(m->items[0], 96, "Disc: %s", cd_status_value==STATUS_OPEN? "tray open" : "no disc / not ready");
		m->items[1][0]=0;
		m->items[2][0]=0;
		snprintf(m->items[5], 96, "Refresh disc information");
	}else{
		snprintf(m->items[0], 96, "Disc: %s", cd_title[0]? cd_title : "Saturn disc");
		snprintf(m->items[1], 96, "Product: %s", cd_id);
		snprintf(m->items[2], 96, "Area: %s", cd_area);
		snprintf(m->items[5], 96, "Refresh disc information");
	}
	snprintf(m->items[3], 96, "Translations: %s", disc_translations<0? "update MCU" : disc_translations? "On" : "Off");
	snprintf(m->items[4], 96, "Save location: %s", system_saves<0? "update MCU" : system_saves? "SD card" : "Console memory");
	snprintf(m->items[6], 96, "Run disc");
	m->items[7][0]=0;
	m->items[8][0]=0;
}

static void cd_refresh(void)
{
	cd_checked = 1;
	cd_ready = 0;
	cdboot_drive_on();
	cd_status_value = drive_wait(15000, 1);
	if(cd_status_value==STATUS_PAUSE || cd_status_value==STATUS_STANDBY || cd_status_value==STATUS_PLAY){
		if(cdboot_read_ip()==0){
			char *ip = (char *)CDBOOT_IP;
			int n=0;
			while(n<63 && ip[0x60+n] && (u8)ip[0x60+n]>=32 && (u8)ip[0x60+n]<127){ cd_title[n]=ip[0x60+n]; n++; }
			while(n>0 && cd_title[n-1]==' ') n--;
			cd_title[n]=0;
			copy_field(cd_id, sizeof(cd_id), (char *)(CDBOOT_IP+0x20), 10);
			int id_len = strlen(cd_id);
			cd_id[id_len++]=' ';
			copy_field(cd_id+id_len, sizeof(cd_id)-id_len, (char *)(CDBOOT_IP+0x2a), 6);
			copy_field(cd_area, sizeof(cd_area), (char *)(CDBOOT_IP+0x40), 16);
			cd_ready=1;
		}
	}
}

static int cd_handle(int ctrl)
{
	if(BUTTON_DOWN(ctrl, PAD_B) || BUTTON_DOWN(ctrl, PAD_START)) return MENU_EXIT;
	if(BUTTON_DOWN(ctrl, PAD_A)){
		if(menu.current==3 && disc_translations>=0){
			int r=ss_call(MC_DISC_PACKS, !disc_translations);
			if(r>=0) disc_translations=r;
		}else if(menu.current==4 && system_saves>=0){
			int r=ss_call(MC_SYSTEM_SAVE, !system_saves);
			if(r>=0) system_saves=r;
		}else if(menu.current==5){
			cd_refresh();
		}else if(menu.current==6){
			if(!cd_checked || !cd_ready) cd_refresh();
			if(cd_ready){
				/* Diagnostics may have turned the physical drive off since Refresh. */
				cdboot_drive_on();
				char *err=drive_boot(0);
				if(err[0]){
					char *msg[]={ err, "A or B: back" };
					menu_modal(msg, 2); modal_wait();
				}
			}
		}
		cd_labels(&menu);
		return MENU_RESTART;
	}
	return menu_default(&menu, ctrl);
}

static void cd_page_fill(void)
{
	int current = menu.current;
	if(!cd_settings_loaded){
		system_saves=ss_call(MC_SYSTEM_SAVE, 2);
		disc_translations=ss_call(MC_DISC_PACKS, 2);
		cd_settings_loaded=1;
	}
	memset(&menu, 0, sizeof(menu));
	menu.view=MENU_VIEW_CD;
	menu.version=version;
	menu.handle=cd_handle;
	strcpy(menu.title, "Physical CD");
	for(int i=0; i<9; i++) add_menu_item(&menu, "");
	menu.current = current<0? 0 : current>8? 8 : current;
	cd_labels(&menu);
}

static void settings_labels(void)
{
	snprintf(settings.items[0], 96, "Auto-boot disc on startup: %s",
		ui_config&UI_AUTO_CD? "enabled" : "disabled");
	snprintf(settings.items[1], 96, "Physical-disc translations: %s",
		disc_translations<0? "update MCU firmware" : disc_translations? "enabled" : "disabled");
	snprintf(settings.items[2], 96, "Drive diagnostics");
	snprintf(settings.items[3], 96, "System-memory saves: %s",
		system_saves<0? "update MCU firmware" : system_saves? "SD card (emulated)" : "Console memory");
	snprintf(settings.items[4], 96, "Cart LED: %s", leds_on? "enabled" : "disabled");
}

static int settings_handle(int ctrl)
{
	if(BUTTON_DOWN(ctrl, PAD_B) || BUTTON_DOWN(ctrl, PAD_START))
		return MENU_EXIT;
	if(BUTTON_DOWN(ctrl, PAD_A)){
		if(settings.current==2)
			diag_run();
		else if(settings.current==0){
			config_save(ui_config^UI_AUTO_CD);
		}
		else if(settings.current==4)
			leds_toggle();
		else if(settings.current==1 && disc_translations>=0){
			int r = ss_call(MC_DISC_PACKS, !disc_translations);
			if(r>=0) disc_translations = r;
			else{
				char *failed[] = { "Couldn't save the setting", "Is the SD card writable?", "A or B: back" };
				menu_modal(failed, 3);
				modal_wait();
			}
		}else if(settings.current==3 && system_saves>=0){
			char *unsupported[] = { "This BIOS can't use SD system memory", "A or B: back" };
			char *failed[] = { "Couldn't save the setting", "Is the SD card writable?", "A or B: back" };
			if(!system_saves && !savemem_supported()){
				menu_modal(unsupported, 2);
				modal_wait();
			}else{
				int r = ss_call(MC_SYSTEM_SAVE, !system_saves);
				if(r>=0) system_saves = r;
				else{
					menu_modal(failed, 3);
					modal_wait();
				}
			}
		}
		settings_labels();
		return MENU_RESTART;
	}
	return menu_default(&settings, ctrl);
}

static void system_settings(void)
{
	memset(&settings, 0, sizeof(settings));
	settings.view = 8;
	settings.version = version;
	settings.handle = settings_handle;
	strcpy(settings.title, "System");
	for(int i=0; i<5; i++) add_menu_item(&settings, "");
	system_saves = ss_call(MC_SYSTEM_SAVE, 2);
	disc_translations = ss_call(MC_DISC_PACKS, 2);
	settings_labels();
	menu_run(&settings);
}

/* Manage saves: the BIOS's Memory Manager, with the SD-backed backup card from
 * /SAROO/BACKUP/CONSOLE and no disc. The handover is the usual one (SYSRES with
 * the emulated CD block answering, mode 00 plus bit 14); the MCU has no game
 * mounted, so the BIOS stops at its CD player. Returns only if it can't. */
static void manage_saves(void)
{
	char *old[] = { "Manage System Memory needs newer firmware", "(update the MCU app)" };
	char *fpga[] = { "Manage System Memory needs the new FPGA", "(the backup cartridge is not in it)" };
	char *fail[] = { "Can't open the backup card" };
	char *how[] = { "Memory Manager",
		"Copy saves to or from the cartridge.",
		"It is kept in /SAROO/BACKUP/CONSOLE.",
		"Reset returns to this menu.",
		"Wait a moment after copying before",
		"you switch off, or a save can be lost.",
		"A: start   B: cancel" };
	int r = ss_call(MC_MANAGER, 0);

	if(r==0){
		menu_modal(how, 7);
		if(!ab_wait())
			return;
		r = ss_call(MC_MANAGER, 1);
		if(r==MOUNT_BACKUP)
			handover(0, SAROO_EN | CS0_BACKUP);
	}
	if(r==-1) menu_modal(old, 2);
	else if(r==-2) menu_modal(fpga, 2);
	else menu_modal(fail, 1);
	ab_wait();
}

static int about_handle(int ctrl)
{
	if(BUTTON_DOWN(ctrl, PAD_B) || BUTTON_DOWN(ctrl, PAD_START)) return MENU_EXIT;
	return 0;
}

static void about_run(void)
{
	static char version_text[96];
	memset(&about, 0, sizeof(about));
	about.view = 11;
	about.handle = about_handle;
	strcpy(about.title, "About");
	about.text_lines = 5;
	snprintf(version_text, sizeof(version_text), "Kangaroo v%s", KANGAROO_VERSION);
	about.text[0] = version_text;
	about.text[1] = "Firmware for the SAROO Saturn cartridge";
	about.text[2] = "Built on tpunix's SAROO hardware";
	about.text[3] = "Translation packs by roo.lang";
	about.text[4] = "github.com/savaughn/kangaroo";
	menu_run(&about);
}

static int info_handle(int ctrl)
{
	if(BUTTON_DOWN(ctrl, PAD_B) || BUTTON_DOWN(ctrl, PAD_START))
		return MENU_EXIT;
	if(BUTTON_DOWN(ctrl, PAD_A) && info.current==INFO_SOFTWARE){
		ss_call(MC_FPGA_CHECK, 0);
		software_fill();
		menu_run(&software);
		return MENU_RESTART;
	}
	if(BUTTON_DOWN(ctrl, PAD_A) && info.current==INFO_SETTINGS){
		system_settings();
		return MENU_RESTART;
	}
	if(BUTTON_DOWN(ctrl, PAD_A) && info.current==INFO_UI_SETTINGS){
		ui_settings_run();
		return MENU_RESTART;
	}
	if(BUTTON_DOWN(ctrl, PAD_A) && info.current==INFO_MGR){
		manage_saves();
		return MENU_RESTART;
	}
	if(BUTTON_DOWN(ctrl, PAD_A) && info.current==INFO_ABOUT){
		about_run();
		return MENU_RESTART;
	}
	return menu_default(&info, ctrl);
}

static int software_handle(int ctrl)
{
	if(BUTTON_DOWN(ctrl, PAD_B) || BUTTON_DOWN(ctrl, PAD_START))
		return MENU_EXIT;
	if(info_confirm && (BUTTON_DOWN(ctrl, PAD_UP) || BUTTON_DOWN(ctrl, PAD_DOWN))){
		info_confirm = 0;
		info_flash_label();
		menu_default(&software, ctrl);
		return MENU_RESTART;
	}
	if(BUTTON_DOWN(ctrl, PAD_A) && software.current==SW_FLASH){
		if(!info_staged)
			return 0;
		if(!info_confirm){
			info_confirm = 1;
			info_flash_label();
			return MENU_RESTART;
		}
		info_confirm = 0;
		flash_fpga();
		info_flash_label();
		return MENU_RESTART;
	}
	return menu_default(&software, ctrl);
}

static void info_fill(void)
{
	memset(&info, 0, sizeof(info));
	info.view = 6;
	info.handle = info_handle;
	info.version = version;
	strcpy(info.title, "Settings menu");
	add_menu_item(&info, "Software");
	add_menu_item(&info, "System");
	add_menu_item(&info, "User Interface");
	add_menu_item(&info, "Manage System Memory");
	add_menu_item(&info, "About");
}

static void software_fill(void)
{
	static char text[3][96];
	char date[16], mcu[32];
	u16 fid, fver;
	u32 staged=LE32((void *)(INFO_ADDR+INFO_STAGED));

	memset(&software, 0, sizeof(software));
	software.view=11;
	software.handle=software_handle;
	software.version=version;
	strcpy(software.title, "Software");
	date_str(get_build_date(), date, sizeof(date));
	software.text_lines=3;
	for(int i=0; i<3; i++) software.text[i]=text[i];
	snprintf(software.text[0], 96, "Kangaroo v%s, built %s", KANGAROO_VERSION, date);
	memcpy(mcu, (void *)(INFO_ADDR+INFO_MCU_VER), sizeof(mcu)-1);
	mcu[sizeof(mcu)-1]=0;
	for(int i=0; i<sizeof(mcu)-1 && mcu[i]; i++)
		if((u8)mcu[i]<32 || (u8)mcu[i]>126) mcu[i]=0;
	date_str(LE32((void *)INFO_ADDR), date, sizeof(date));
	snprintf(software.text[1], 96, "MCU app %s, built %s", mcu, date);
	fid=le16(INFO_ADDR+INFO_FPGA_ID);
	fver=le16(INFO_ADDR+INFO_FPGA_VER);
	snprintf(software.text[2], 96, "FPGA %c%c, HW%x.%x SW%x.%x",
		fid&0xff, fid>>8, (fver>>12)&0xf, (fver>>8)&0xf, (fver>>4)&0xf, fver&0xf);
	add_menu_item(&software, "");
	info_staged=staged!=0xffffffff;
	info_staged_n=staged;
	info_confirm=0;
	info_note[0]=0;
	info_flash_label();
}

/* Z: per-game save and translation overrides, followed by matching packs. */
#define TP_FIXED_ROWS 3 /* save setting, translation setting, pack heading */
#define TP_HEAD       TP_FIXED_ROWS

static MENU_DESC tp;
static int tp_handle(int ctrl);
static int tp_game, tp_n, tp_top, tp_row, tp_saved, tp_capped, tp_saves;
static int tp_save_override, tp_trans_override, tp_save_blocked;
static char tp_name[TP_MAX][64], tp_id[24], tp_path[256];
static u8 tp_kind[TP_MAX];

static int tp_total_rows(void)
{
	return TP_FIXED_ROWS + (tp_n? tp_n : 1);
}

static void tp_fill(void)
{
	char tmp[96];
	int rows;

	memset(&tp, 0, sizeof(tp));
	tp.view = 7;
	tp.handle = tp_handle;
	tp.version = version;
	utf8_copy(tmp, game_title(tp_game), sizeof(tmp)-1);
	snprintf(tp.title, sizeof(tp.title), "%s", tmp);
	utf8_copy(tp.subtitle[0], tp_path, sizeof(tp.subtitle[0])-1);
	utf8_copy(tp.subtitle[1], tp_id, sizeof(tp.subtitle[1])-1);
	if(tp_capped)
		snprintf(tp.tab, sizeof(tp.tab), "first %d matching packs", TP_MAX);
	rows=menu_visible_rows(&tp);
	if(rows<1) rows=1;
	for(int i=tp_top; i<tp_top+rows && i<tp_total_rows(); i++){
		if(i==0){
			if(tp_save_blocked) add_menu_item(&tp, "Save location override: fixed by ROM cart");
			else if(tp_save_override==1) add_menu_item(&tp, "Save location override: console memory");
			else if(tp_save_override==2) add_menu_item(&tp, "Save location override: SD card");
			else add_menu_item(&tp, "Save location override: use settings default");
		}else if(i==1){
			if(tp_trans_override==1) add_menu_item(&tp, "Apply Translations: enabled");
			else if(tp_trans_override==2) add_menu_item(&tp, "Apply Translations: disabled");
			else add_menu_item(&tp, "Apply Translations: enabled");
		}else if(i==2)
			add_menu_item(&tp, "Translation Pack");
		else if(!tp_n)
			add_menu_item(&tp, "No translation packs found");
		else{
			int p=i-TP_FIXED_ROWS;
			snprintf(tmp,sizeof(tmp),"%s%s",p==tp_saved? "* " : "  ",tp_name[p]);
			add_menu_item(&tp,tmp);
		}
	}
	tp.current=tp_row-tp_top;
}

static int tp_selectable(int row)
{
	return row<2 || (row>=TP_FIXED_ROWS && tp_n>0);
}

static int tp_move(int direction)
{
	int next=tp_row+direction, rows=menu_visible_rows(&tp), oldtop=tp_top;
	if(rows<1) rows=1;
	while(next>=0 && next<tp_total_rows() && !tp_selectable(next)) next+=direction;
	if(next<0 || next>=tp_total_rows()) return 0;
	tp_row=next;
	if(tp_row<tp_top) tp_top=tp_row;
	else if(tp_row>=tp_top+rows) tp_top=tp_row-rows+1;
	if(tp_top!=oldtop){ tp_fill(); return MENU_RESTART; }
	menu_update(&tp,tp_row-tp_top);
	return 0;
}

static int tp_handle(int ctrl)
{
	int row=tp_top+tp.current;
	if(BUTTON_DOWN(ctrl, PAD_B)) return MENU_EXIT;
	if(BUTTON_DOWN(ctrl, PAD_UP)) return tp_move(-1);
	if(BUTTON_DOWN(ctrl, PAD_DOWN)) return tp_move(1);
	if(!BUTTON_DOWN(ctrl, PAD_A)) return 0;
	if(row==0){
		if(tp_save_blocked) return 0;
		char *failed[]={"Couldn't save this game's setting","Is the SD card writable?","A or B: back"};
		int next=(tp_save_override+1)%3;
		if(next==2 && !savemem_supported()){
			char *unsupported[]={"This BIOS can't use SD system memory","A or B: back"};
			menu_modal(unsupported,2); modal_wait(); return MENU_RESTART;
		}
		if(ss_call(MC_GAME_SAVE,tp_game|(next<<9))<0){ menu_modal(failed,3); modal_wait(); }
		else{
			tp_save_override=next;
			tp_saves=next? next==2 : ss_call(MC_SYSTEM_SAVE,2)==1;
		}
		tp_fill();
		return MENU_RESTART;
	}
	if(row==1){
		char *failed[]={"Couldn't save this game's setting","Is the SD card writable?","A or B: back"};
		int next=tp_trans_override==2? 1 : 2;
		if(ss_call(MC_GAME_TRANS,tp_game|(next<<9))<0){ menu_modal(failed,3); modal_wait(); }
		else tp_trans_override=next;
		tp_fill();
		return MENU_RESTART;
	}
	if(row>=TP_FIXED_ROWS && tp_n){
		char *failed[]={"Couldn't save the pack choice","Is the SD card writable?","A or B: back"};
		int p=row-TP_FIXED_ROWS;
		if(ss_call(MC_TPICK_SET,tp_game|((p+2)<<9))<0){ menu_modal(failed,3); modal_wait(); }
		else tp_saved=p;
		tp_fill();
		return MENU_RESTART;
	}
	return 0;
}

static void tpick_run(int idx)
{
	char *working[]={"Translation packs","Checking this game's settings ..."};
	char *old[]={"Z needs newer MCU firmware","(mcuapp)","A or B: back"};
	char *busy[]={"Can't list the packs now:","a game is mounted","A or B: back"};
	char *bad[]={"Can't list the packs:","not a Saturn image?","A or B: back"};
	char *other[]={"Can't list the packs","","A or B: back"};
	char err[32];
	u8 *b=(u8 *)TPICK_ADDR;
	int r;

	menu_modal(working,2);
	r=ss_call(MC_TPICK_LIST,idx);
	if(r<0){
		if(r==-1) menu_modal(old,3);
		else if(r==-2) menu_modal(busy,3);
		else if(r==-3) menu_modal(bad,3);
		else{ snprintf(err,sizeof(err),"(error %d)",r); other[1]=err; menu_modal(other,3); }
		modal_wait(); return;
	}
	tp_game=idx;
	tp_n=b[TPK_COUNT];
	if(tp_n>TP_MAX) tp_n=TP_MAX;
	tp_capped=b[TPK_FLAGS]&1;
	tp_saves=b[TPK_SAVES];
	tp_save_blocked=tp_saves==2;
	tp_save_override=b[TPK_SAVE_OVERRIDE];
	if(tp_save_override>2) tp_save_override=0;
	tp_trans_override=b[TPK_TRANS_OVERRIDE];
	if(tp_trans_override>2) tp_trans_override=0;
	tp_saved=b[TPK_CUR]>=2 && b[TPK_CUR]<2+tp_n? b[TPK_CUR]-2 : -1;
	char product[11], ver[7];
	memcpy(product,b+TPK_ID,10); product[10]=0;
	memcpy(ver,b+TPK_VER,6); ver[6]=0;
	snprintf(tp_id,sizeof(tp_id),"%s  %s",product,ver);
	b[TPK_PATH+255]=0;
	strncpy(tp_path,(char *)(b+TPK_PATH)+(strncmp((char *)(b+TPK_PATH),"/SAROO/ISO/",11)==0? 11 : 0),255);
	tp_path[255]=0;
	for(int i=0; i<tp_n; i++){
		u8 *e=b+TPK_PACKS+i*64;
		tp_kind[i]=e[0];
		memcpy(tp_name[i],e+1,63);
		tp_name[i][63]=0;
	}
	tp_top=0;
	tp_row=0;
	tp_fill();
	menu_run(&tp);
}

/* The game a row boots: the last-game row boots the last game played. */
static int row_game(int idx)
{
	return idx==ngames+ROW_LAST? last_game() : idx;
}

static int tab_slot(int tab)
{
	return tab==MENU_VIEW_CD? 4 : tab;
}

static int tab_view_at(int slot)
{
	return slot==4? MENU_VIEW_CD : slot;
}

static int next_tab_view(int current, int direction)
{
	int slot=tab_slot(current);
	for(int n=0; n<5; n++){
		slot=(slot+direction+5)%5;
		if(tab_enabled(ui_config, slot)) return tab_view_at(slot);
	}
	return 0;
}

static void change_tab(int next)
{
	int oldslot=tab_slot(view), newslot=tab_slot(next);
	if(oldslot>=0 && oldslot<5){
		tab_page[oldslot]=page; tab_current[oldslot]=menu.current;
		tab_category_open[oldslot]=category_open;
		tab_category_selected[oldslot]=category_selected;
	}
	if(view==MENU_VIEW_CD){
		cdboot_drive_off();
		cd_checked=0;
		cd_ready=0;
	}
	view=next;
	category_open=tab_category_open[newslot];
	category_selected=tab_category_selected[newslot];
	page=tab_page[newslot];
	menu.current=tab_current[newslot];
	if(newslot<5){
		int r=ss_call(MC_UI_LASTTAB, newslot);
		if(r>=0) last_tab=r;
	}
	fill_page();
}

static int handle(int ctrl)
{
	if(show_log)
		return handle_log(ctrl);
	if(view==MENU_VIEW_CD && BUTTON_DOWN(ctrl, PAD_B)){
		change_tab(next_tab_view(view, -1));
		return MENU_RESTART;
	}
	if(BUTTON_DOWN(ctrl, PAD_LT) || BUTTON_DOWN(ctrl, PAD_RT)){
		change_tab(next_tab_view(view, BUTTON_DOWN(ctrl, PAD_RT)? 1 : -1));
		return MENU_RESTART;
	}
	if(view==MENU_VIEW_CD){
		if(BUTTON_DOWN(ctrl, PAD_START)){
			/* Fall through to the common Start menu below. */
		}else if(BUTTON_DOWN(ctrl, PAD_A) || BUTTON_DOWN(ctrl, PAD_UP) || BUTTON_DOWN(ctrl, PAD_DOWN))
			return cd_handle(ctrl);
		else return 0;
	}
	if(BUTTON_DOWN(ctrl, PAD_B) && category_open){
		category_open = 0;
		page = category_selected/MENU_ITEMS;
		menu.current = category_selected%MENU_ITEMS;
		fill_page();
		return MENU_RESTART;
	}
	if(BUTTON_DOWN(ctrl, PAD_X) && (view!=3 || category_open)){
		int idx = entry_map[menu.current];
		if(idx>=0 && idx<ngames){
			int r = ss_call(MC_FAVORITE, idx);
			if(r<0) menu_status(&menu, "Could not save favorite");
			else {
				fill_page();
				return MENU_RESTART;
			}
		}
		return 0;
	}

	if(BUTTON_DOWN(ctrl, PAD_Z)){
		int idx = entry_map[menu.current];
		if(idx>=0 && idx<ngames && (view!=3 || category_open)){
			tpick_run(idx);
			return MENU_RESTART;
		}
		return 0;
	}

	if(BUTTON_DOWN(ctrl, PAD_START)){
		/* Start opens the menu actions; A still boots. */
		int slot=tab_slot(view);
		tab_current[slot]=menu.current;
		tab_page[slot]=page;
		tab_category_open[slot]=category_open;
		tab_category_selected[slot]=category_selected;
		ss_call(MC_FPGA_CHECK, 0);
		info_fill();
		menu_run(&info);
		if(view<4 && !(ui_config&(1<<view))){
			int next=0;
			for(int i=0; i<4; i++) if(ui_config&(1<<i)){ next=i; break; }
			change_tab(next);
		}else fill_page();
		return MENU_RESTART;
	}
	if(BUTTON_DOWN(ctrl, PAD_A)){
		int idx = entry_map[menu.current];
		if(idx<0) return 0;
		if(view==3 && !category_open){
			category_selected = idx;
			category_open = 1;
			page = 0;
			menu.current = 0;
			fill_page();
			return MENU_RESTART;
		}
		idx = row_game(idx);
		if(idx<0) return 0;
		boot_index(idx, 0);
		return (show_log || redraw())? MENU_RESTART : 0;
	}
	if(BUTTON_DOWN(ctrl, PAD_C)){
		int idx = row_game(entry_map[menu.current]);
		if(idx<0 || (view==3 && !category_open)) return 0;
		boot_index(idx, 1);
		return (show_log || redraw())? MENU_RESTART : 0;
	}
	if(BUTTON_DOWN(ctrl, PAD_RIGHT)){
		if(page+1<npages){
			page += 1;
			fill_page();
			return MENU_RESTART;
		}
		return 0;
	}
	if(BUTTON_DOWN(ctrl, PAD_LEFT)){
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

	/* The Saturn's own CD block answers until the disc check is done. The
	 * LED bits are kept as they are: leds_sync() sets them once the MCU's
	 * state is known, so this write does not flash them on. */
	SS_CTRL = CS0_RAM4M | (SS_CTRL & SAROO_LEDS);

	/* A game booted through the cartridge comes first, before any screen
	 * work: the BIOS's state is what the game's boot expects. */
	char *game_err = NULL;
	int hello = ss_call(MC_HELLO, 0);
	leds_sync(hello);
	if(hello & HELLO_GAME){
		game_err = game_boot((hello & 0x3000) | ((hello & HELLO_BACKUP)? CS0_BACKUP : 0), hello & HELLO_SAVEMEM);
		SS_CTRL = CS0_RAM4M | led_bits();
		hello = ss_call(MC_HELLO, 0);   /* the menu's own start, as after a Reset */
		leds_sync(hello);
		if(game_err){
			/* After that hello, which rewrites the log. */
			snprintf((char *)MSG_ADDR, 200, "game_boot: %s; st %02x after %d ms, CR %04x %04x %04x %04x HIRQ %04x\r\n",
				game_err, game_fail_st&0xff, (int)game_fail_ms, game_fail_r[0], game_fail_r[1],
				game_fail_r[2], game_fail_r[3], game_fail_r[4]);
			ss_call(MC_DIAG, 0);
		}
	}

	conio_init();
	pad_init();
	printk_putc = NULL;

	if(game_err){
		conio_message(game_err);
		msleep(3000);
	}
	console_area = smpc_area();
	ss_call(MC_AREA, console_area);
	ui_config = ss_call(MC_UI_CONFIG, 0xffff);
	if(ui_config<0) ui_config=0x058f;
	if(!(ui_config&UI_VISIBLE) && !(ui_config&UI_CD_VISIBLE)) ui_config|=1;
	last_tab = ss_call(MC_UI_LASTTAB, 0xffff);
	if(last_tab<0 || last_tab>4) last_tab=0;
	disc_present=!!(ui_config&UI_CD_VISIBLE); /* CD tab uses explicit Refresh; no live polling. */
	menu_set_safe_area(!!(ui_config&UI_SAFE_TOP), !!(ui_config&UI_SAFE_BOTTOM));
	menu_set_tabs(ui_config&UI_VISIBLE, disc_present);
	trace(6, hello);
	trace(7, console_area);
#ifdef BOOT_PROBE
	probe_report();
#endif
	/* Holding exactly L and R at start-up boots the last game played, and
	 * skips the disc check below. */
	int pad = pad_held();
	int quick = (pad==(PAD_LT|PAD_RT));
	/* Autostart (the MCU's HELLO_AUTO, cold start only): with no button held
	 * and a last game, say so for 2 s, then boot it below, in place of the
	 * disc check. A button in that window gives the menu and no disc check;
	 * with Recent empty the start-up is the usual one. Any button held at
	 * power-on means no autostart. */
	int listed = 0, autogo = 0, skip_disc = quick || pad!=0;
	if((hello & HELLO_COLD) && (hello & HELLO_AUTO) && !pad){
		ngames = ss_call(MC_LIST, 0);
		if(ngames<0)
			ngames = 0;
		if(ngames>LIST_MAX) ngames = LIST_MAX;
		listed = 1;
		if(last_game()>=0){
			autogo = autostart_wait(2000);
			skip_disc = !autogo;
		}
	}
	if((hello & HELLO_COLD) && !skip_disc && !autogo && (ui_config&UI_AUTO_CD))
		autoboot();

	/* From here on the FPGA answers the CD-block registers. */
	SS_CTRL = SAROO_EN | CS0_RAM4M | led_bits();
	smpc_cmd(CDOFF);
	if(!listed){
		ngames = ss_call(MC_LIST, 0);
		if(ngames<0)
			ngames = 0;
		if(ngames>LIST_MAX) ngames = LIST_MAX;
	}
	build_categories();
	int default_tab=ui_config&UI_LAST_TAB? last_tab : ui_config&UI_DEFAULT_CD? 4 : config_fixed_tab(ui_config);
	if(!tab_enabled(ui_config, default_tab)){
		for(int i=0; i<5; i++) if(tab_enabled(ui_config,i)){ default_tab=i; break; }
	}
	view=default_tab==4? MENU_VIEW_CD : default_tab;

	snprintf(version, sizeof(version), "Kangaroo v%s", KANGAROO_VERSION);

	memset(&menu, 0, sizeof(menu));
	menu.handle = handle;
	menu.version = version;
	page = 0;
	fill_page();

	if(quick || autogo){
		int last = last_game();
		if(last>=0){
			autostarting = autogo;
			boot_index(last, 0);
			autostarting = 0;
		}
	}

	while(1)
		menu_run(&menu);

	return 0;
}
