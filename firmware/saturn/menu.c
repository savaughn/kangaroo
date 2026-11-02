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
#define HELLO_LEDS_OFF 0x0004
#define BOOT_REAL_DISC 1
#define BOOT_LOADER 2
#define BOOT_CART 4
#define HELLO_COLD 1
#define HELLO_GAME 2
#define MOUNT_FAST 0x8000
#define MOUNT_CARTBOOT 0x4000

#define LIST_ADDR  0x22080000
#define INFO_ADDR  0x220a1000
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
		static char *names[4] = { "ALL GAMES", "FAVORITES", "RECENT", "CATEGORIES" };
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

static void handover(int flags, int ctrl)
{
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
		s = cdboot_drive_status();
		if(s==STATUS_PAUSE || s==STATUS_STANDBY || s==STATUS_PLAY || s>=STATUS_OPEN)
			return s;
		if(cancel && pad_read()>0)
			return -1;
		if(TICK2MS(get_timer())>ms)
			return s;
	}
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
	if(auth==4 && ok!=0){
		trace(5, 2);
		handover(BOOT_REAL_DISC, CS0_RAM4M);
	}

	trace(5, 3);
	ss_call(MC_BOOT, BOOT_REAL_DISC | BOOT_LOADER);
	video_blank();
	r = cdboot_boot(console_area);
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
static char *game_boot(int cart)
{
	/* The real drive is off; the FPGA answers the CD-block registers. */
	smpc_cmd(CDOFF);
	SS_CTRL = SAROO_EN | cart | led_bits();

	int s = drive_wait(15000, 0);
	if(s!=STATUS_PAUSE && s!=STATUS_STANDBY && s!=STATUS_PLAY)
		return "The emulated drive isn't ready";
	int auth = cdboot_auth();
	if(auth!=4)
		return "The game wasn't accepted as a Saturn disc";
	int r = cdboot_read_ip();
	if(r){
		static char err[48];
		snprintf(err, sizeof(err), "Can't read the game's IP (%d)", r);
		return err;
	}
	r = cdboot_boot(0);
	static char err[48];
	snprintf(err, sizeof(err), "The BIOS refused the game (%d)", r);
	return err;
}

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
	if(cart & MOUNT_CARTBOOT){
		/* Through the cartridge: the BIOS runs ssfirm again, and _main boots
		 * the game (game_boot). The BIOS sees the same RAM cartridge as at
		 * power-on; the game's own mode is set there. */
		handover(BOOT_CART, SAROO_EN | CS0_RAM4M);
	}
	handover(0, SAROO_EN | (cart & 0x3000));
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

/* Start: build information, and the FPGA update from /SAROO/update. */
#define INFO_FLASH 4   /* the "Update FPGA" row */
#define INFO_LEDS  5   /* the "Turn the cart LEDs off" row */

static MENU_DESC info;
static int info_staged, info_confirm;
static char info_note[96];

static void date_str(u32 bcd, char *out, int size)
{
	char s[9];

	snprintf(s, sizeof(s), "%08x", bcd);
	snprintf(out, size, "%.4s-%.2s-%.2s", s, s+4, s+6);
}

static void info_flash_label(void)
{
	if(info_confirm)
		snprintf(info.items[INFO_FLASH], 96, "Press A again to flash the FPGA");
	else if(info_staged)
		snprintf(info.items[INFO_FLASH], 96, "Update FPGA from /SAROO/update");
	else
		snprintf(info.items[INFO_FLASH], 96, "Update FPGA (no file in /SAROO/update)");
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
	u32 ctrl;

	menu_modal(working, 2);
	if(ss_call(MC_FPGA_UPDATE, 0)==0){
		menu_modal(done, 3);
		while(1)
			msleep(100);
	}
	menu_modal(failed, 2);
	do{
		ctrl = conio_getc();
		msleep(20);
	}while(!BUTTON_DOWN(ctrl, PAD_A) && !BUTTON_DOWN(ctrl, PAD_B));
	snprintf(info_note, sizeof(info_note), "No update written (file missing?)");
}

static void info_led_label(void)
{
	snprintf(info.items[INFO_LEDS], 96, "Cart LED: %s", leds_on? "on" : "off");
}

static int info_handle(int ctrl)
{
	if(BUTTON_DOWN(ctrl, PAD_B) || BUTTON_DOWN(ctrl, PAD_START))
		return MENU_EXIT;
	if(BUTTON_DOWN(ctrl, PAD_A) && info.current==INFO_LEDS){
		leds_toggle();
		info_led_label();
		return MENU_RESTART;
	}
	if(info_confirm && (BUTTON_DOWN(ctrl, PAD_UP) || BUTTON_DOWN(ctrl, PAD_DOWN))){
		info_confirm = 0;
		info_flash_label();
		menu_default(&info, ctrl);
		return MENU_RESTART;
	}
	if(BUTTON_DOWN(ctrl, PAD_A) && info.current==INFO_FLASH){
		if(!info_staged)
			return 0;
		if(!info_confirm){
			info_confirm = 1;
			info_flash_label();
			return MENU_RESTART;
		}
		info_confirm = 0;
		flash_fpga();
		return MENU_RESTART;
	}
	return menu_default(&info, ctrl);
}

static void info_fill(void)
{
	char tmp[96], date[16];
	int cur = info.current;
	u16 fid = le16(INFO_ADDR+INFO_FPGA_ID);
	u16 fver = le16(INFO_ADDR+INFO_FPGA_VER);
	u32 staged = LE32((void *)(INFO_ADDR+INFO_STAGED));

	memset(&info, 0, sizeof(info));
	info.view = 6;
	info.handle = info_handle;
	info.version = version;
	snprintf(info.title, sizeof(info.title), "Kangaroo v%s", KANGAROO_VERSION);
	info.current = cur;

	date_str(get_build_date(), date, sizeof(date));
	snprintf(tmp, sizeof(tmp), "Saturn: ssfirm v%s, built %s", KANGAROO_VERSION, date);
	add_menu_item(&info, tmp);

	date_str(LE32((void *)INFO_ADDR), date, sizeof(date));
	snprintf(tmp, sizeof(tmp), "MCU: mcuapp v%s, built %s",
		(char *)(INFO_ADDR+INFO_MCU_VER), date);
	add_menu_item(&info, tmp);

	snprintf(tmp, sizeof(tmp), "FPGA: %c%c, HW%x.%x SW%x.%x (reg %04x)",
		fid&0xff, fid>>8,
		(fver>>12)&0xf, (fver>>8)&0xf, (fver>>4)&0xf, fver&0xf, fver);
	add_menu_item(&info, tmp);

	info_staged = staged!=0xffffffff;
	if(info_note[0])
		add_menu_item(&info, info_note);
	else if(info_staged){
		snprintf(tmp, sizeof(tmp), "FPGA update staged: %u bytes", staged);
		add_menu_item(&info, tmp);
	}else
		add_menu_item(&info, "FPGA update: none staged");
	add_menu_item(&info, "");   /* INFO_FLASH, set by info_flash_label() */
	info_flash_label();
	add_menu_item(&info, "");   /* INFO_LEDS, set by info_led_label() */
	info_led_label();
}

/* The game a row boots: the last-game row boots the last game played. */
static int row_game(int idx)
{
	return idx==ngames+ROW_LAST? last_game() : idx;
}

static int handle(int ctrl)
{
	if(show_log)
		return handle_log(ctrl);
	if(BUTTON_DOWN(ctrl, PAD_LT) || BUTTON_DOWN(ctrl, PAD_RT)){
		view = (view + (BUTTON_DOWN(ctrl, PAD_RT)? 1 : 3))&3;
		category_open = 0;
		page = 0;
		menu.current = 0;
		fill_page();
		return MENU_RESTART;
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

	if(BUTTON_DOWN(ctrl, PAD_START)){
		/* Start opens the build information page; A still boots. */
		ss_call(MC_FPGA_CHECK, 0);
		info_note[0] = 0;
		info_fill();
		menu_run(&info);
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
		game_err = game_boot(hello & 0x3000);
		SS_CTRL = CS0_RAM4M | led_bits();
		hello = ss_call(MC_HELLO, 0);   /* the menu's own start, as after a Reset */
		leds_sync(hello);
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
	trace(6, hello);
	trace(7, console_area);
	/* Holding L and R at start-up boots the last game played, and skips the
	 * disc check below. */
	int pad = pad_read();
	int quick = BUTTON_DOWN(pad, PAD_LT) && BUTTON_DOWN(pad, PAD_RT);
	if((hello & HELLO_COLD) && !quick)
		autoboot();

	/* From here on the FPGA answers the CD-block registers. */
	SS_CTRL = SAROO_EN | CS0_RAM4M | led_bits();
	smpc_cmd(CDOFF);
	ngames = ss_call(MC_LIST, 0);
	if(ngames<0)
		ngames = 0;
	if(ngames>LIST_MAX) ngames = LIST_MAX;
	build_categories();
	view = 0;
	build_view();

	snprintf(version, sizeof(version), "A:boot C:fast  MCU %06x SS %06x",
		LE32((void *)INFO_ADDR)&0xffffff, get_build_date()&0xffffff);

	memset(&menu, 0, sizeof(menu));
	menu.handle = handle;
	menu.version = version;
	page = 0;
	fill_page();

	if(quick){
		int last = last_game();
		if(last>=0)
			boot_index(last, 0);
	}

	while(1)
		menu_run(&menu);

	return 0;
}
