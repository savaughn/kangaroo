/*
 * Custom SAROO MCU firmware: start-up, the menu service and boot handover.
 *
 * Booting a game does not touch Saturn memory. The menu asks for an image,
 * the MCU mounts it as the CD and hides the cartridge's boot header, and the
 * Saturn resets. The stock BIOS then finds no bootable cartridge and boots
 * the "disc" through its normal path, authentication included. The header
 * comes back once the BIOS has moved on to the game's files, so the reset
 * button returns to the menu.
 */
#include "fw.h"
#include "rtx_os.h"

int cfg_fast;
static int cfg_cart_boot;
static int cfg_backup;
static int cfg_autostart;
int log_level = 1;
int do_firm_update;
/* The cart's LEDs: the FPGA bit the menu mirrors, and DEBUG_LED on PC13. */
static int leds_on = 1;

static osSemaphoreId_t sem_irq, sem_svc;
static osMutexId_t fs_mtx;
static FATFS sdfs;

/******************************************************************************/
/* Pieces SAROO's drivers expect from its main.c */

void led_event(int ev)
{
	(void)ev;
}

/* DEBUG_LED is PC13 (SAROO/Firm_MCU/pins.xlsx). The LED is active low:
 * low lights it. Inferred from the cart's LED behaviour, not measured. */
#define LED_PC13_ON 0

static void leds_apply(void)
{
	int lit = leds_on? LED_PC13_ON : !LED_PC13_ON;
	RCC->AHB4ENR |= RCC_AHB4ENR_GPIOCEN;
	GPIOC->MODER = (GPIOC->MODER & ~(3u<<26)) | (1u<<26);
	GPIOC->BSRR = lit? (1u<<13) : (1u<<(13+16));
}

void memcpy32(void *dst, void *src, int len)
{
	u32 *d = dst, *s = src;
	while(len>0){
		*d++ = *s++;
		len -= 4;
	}
}

void *osRtxMemoryAlloc(void *mem, uint32_t size, uint32_t type);
uint32_t osRtxMemoryFree(void *mem, void *block);

void *malloc(size_t size)
{
	return osRtxMemoryAlloc(osRtxInfo.mem.common, size, 0);
}

void free(void *p)
{
	osRtxMemoryFree(osRtxInfo.mem.common, p);
}

void do_hardfault(u32 *sp, u32 *esp)
{
	char buf[96];
	_puts("\r\nHardFault!\r\n");
	sprintk(buf, "HFSR=%08x CFSR=%08x BFAR=%08x PC=%08x LR=%08x\n",
		SCB->HFSR, SCB->CFSR, SCB->BFAR, esp[6], esp[5]);
	_puts(buf);
	while(1);
}

/******************************************************************************/
/* Time: TIM2 free-running at 1 MHz */

static void tim2_init(void)
{
	RCC->APB1LENR |= RCC_APB1LENR_TIM2EN;
	TIM2->CR1 = 0;
	TIM2->PSC = 200-1;
	TIM2->ARR = 0xffffffff;
	TIM2->EGR = 1;
	TIM2->CR1 = 1;
}

u32 now_us(void)
{
	return TIM2->CNT;
}

void sleep_us(u32 us)
{
	osDelay((us+9999)/10000);
}

#ifdef BOOT_DIAG
void boot_diag(void);
void diag_note(const char *line);
#endif
#ifdef BOOT_RECOVER
void fpga_recover(void);
#endif
#ifdef BOOT_LOG
void cdb_log_watch(void);
#endif

void fs_lock(void)
{
	osMutexAcquire(fs_mtx, osWaitForever);
}

void fs_unlock(void)
{
	osMutexRelease(fs_mtx);
}

/******************************************************************************/
/* saroocfg.txt: "[global]" and "[<product id> ...]" sections, key = value */

static char cfg_text[8192];

static int lower(int c)
{
	return (c>='A' && c<='Z')? c+32 : c;
}

static void cfg_load(void)
{
	FIL fp;
	UINT rd = 0;
	cfg_text[0] = 0;
	if(f_open(&fp, "/SAROO/saroocfg.txt", FA_READ)==FR_OK){
		f_read(&fp, cfg_text, sizeof(cfg_text)-1, &rd);
		f_close(&fp);
	}
	cfg_text[rd] = 0;
}

/* Copies the value of key in the first section whose name starts with sect. */
static int cfg_get(const char *sect, const char *key, char *out, int outlen)
{
	char *p = cfg_text;
	int in = 0;
	int sl = strlen(sect), kl = strlen(key);

	while(*p){
		char *e = p;
		while(*e && *e!='\n' && *e!='\r') e++;
		while(*p==' ' || *p=='\t') p++;

		if(*p=='['){
			int i;
			for(i=0; i<sl; i++)
				if(lower(p[1+i])!=lower(sect[i])) break;
			in = (i==sl && (p[1+sl]==']' || p[1+sl]==' '));
		}else if(in && *p!='#' && *p!=';'){
			int i;
			for(i=0; i<kl; i++)
				if(lower(p[i])!=lower(key[i])) break;
			if(i==kl){
				char *v = p+kl;
				while(*v==' ' || *v=='\t') v++;
				if(*v=='='){
					v++;
					while(*v==' ' || *v=='\t') v++;
					int n = 0;
					while(v<e && n<outlen-1)
						out[n++] = *v++;
					while(n>0 && (out[n-1]==' ' || out[n-1]=='\t')) n--;
					out[n] = 0;
					return 1;
				}
			}
		}
		p = e;
		while(*p=='\n' || *p=='\r') p++;
	}
	return 0;
}

/* The LED choice survives a power cycle in /SAROO/leds.txt: "on" or "off".
 * A separate file keeps the user's saroocfg.txt as they wrote it. */
#define LEDS_PATH "/SAROO/leds.txt"

static void leds_load(void)
{
	FIL fp;
	UINT rd = 0;
	char val[4] = { 0 };
	if(f_open(&fp, LEDS_PATH, FA_READ)==FR_OK){
		f_read(&fp, val, sizeof(val)-1, &rd);
		f_close(&fp);
	}
	if(lower(val[0])=='o')
		leds_on = (lower(val[1])=='n');
}

static void leds_save(void)
{
	FIL fp;
	UINT n;
	const char *s = leds_on? "on\n" : "off\n";
	fs_lock();
	if(f_open(&fp, LEDS_PATH, FA_WRITE|FA_CREATE_ALWAYS)==FR_OK){
		f_write(&fp, s, strlen(s), &n);
		f_close(&fp);
	}
	fs_unlock();
}

/******************************************************************************/
/* The cartridge boot header at CS0 */

static u8 saved_hdr[16];
static volatile int hdr_hidden;
static volatile int hdr_wait_fad;
static volatile u32 hdr_deadline;

/* A game booted through the cartridge (BOOT_CART): the menu asks for it with
 * MC_HELLO once the BIOS has started it again, and gets it only once. */
static volatile int game_pending;
static u32 game_cart, game_deadline;

/* Autostart ([global] autostart = last). auto_armed: the last MC_HELLO
 * reported HELLO_AUTO and no boot has used it. auto_try: the marker is on the
 * card and the game hasn't read past its IP yet. auto_clear: the drive thread
 * saw that read; main_task removes the file. */
static volatile int auto_armed, auto_try, auto_clear;

static void header_hide(u32 timeout_ms)
{
	volatile u8 *h = (volatile u8 *)FIRM_ADDR;
	if(!hdr_hidden){
		for(int i=0; i<16; i++)
			saved_hdr[i] = h[i];
	}
	for(int i=0; i<16; i++)
		h[i] = 0;
	hdr_hidden = 1;
	hdr_deadline = now_us() + timeout_ms*1000;
}

static void header_restore(void)
{
	if(!hdr_hidden)
		return;
	volatile u8 *h = (volatile u8 *)FIRM_ADDR;
	for(int i=0; i<16; i++)
		h[i] = saved_hdr[i];
	hdr_hidden = 0;
	hdr_wait_fad = 0;
	LOG(1, "boot: cartridge header restored\n");
}

/* Drive thread: the BIOS has read past the IP area, so it is booting the disc. */
void header_restore_hint(u32 fad)
{
	if(hdr_wait_fad && fad>=150+16)
		header_restore();
	/* The first read past the IP: the BIOS accepted the disc. The marker is
	 * removed by main_task, not here: this is the drive thread. */
	if(auto_try && fad>=150+16){
		auto_try = 0;
		auto_clear = 1;
	}
}

/******************************************************************************/
/* Game list */

static int ngames;
static char rom_path[PATH_LEN];
static char image_path[PATH_LEN];
static char *game_path(int i);
static u8 *menu_meta = (u8 *)LIST_META_ADDR;

static int recent_at(int n)
{
	return menu_meta[513+n*2] | (menu_meta[514+n*2]<<8);
}

static void recent_set(int n, int idx)
{
	menu_meta[513+n*2] = idx;
	menu_meta[514+n*2] = idx>>8;
}

static int game_by_path(const char *path)
{
	for(int i=0; i<ngames; i++)
		if(strcmp(game_path(i), path)==0) return i;
	return -1;
}

/* Fixed-size path records keep parsing independent of FatFS string options. */
static int collections_save(void)
{
	FIL fp;
	UINT n;
	u8 head[8] = { 'S', 'M', '0', '1', 0, 0, 0, 0 };
	char path[PATH_LEN];
	int favorites = 0;
	for(int i=0; i<ngames; i++) if(menu_meta[i]) favorites++;
	head[4] = favorites; head[5] = favorites>>8;
	head[6] = menu_meta[512];
	fs_lock();
	if(f_open(&fp, "/SAROO/menu_collections.dat", FA_WRITE|FA_CREATE_ALWAYS)!=FR_OK){
		fs_unlock();
		return -1;
	}
	int ok = f_write(&fp, head, sizeof(head), &n)==FR_OK && n==sizeof(head);
	for(int i=0; ok && i<ngames; i++) if(menu_meta[i]){
		memset(path, 0, sizeof(path));
		strcpy(path, game_path(i));
		ok = f_write(&fp, path, sizeof(path), &n)==FR_OK && n==sizeof(path);
	}
	for(int i=0; ok && i<menu_meta[512]; i++){
		memset(path, 0, sizeof(path));
		strcpy(path, game_path(recent_at(i)));
		ok = f_write(&fp, path, sizeof(path), &n)==FR_OK && n==sizeof(path);
	}
	if(f_close(&fp)!=FR_OK) ok = 0;
	fs_unlock();
	return ok? 0 : -1;
}

static void collections_load(void)
{
	FIL fp;
	UINT n;
	u8 head[8];
	char path[PATH_LEN];
	memset(menu_meta, 0, 513+RECENT_MAX*2);
	fs_lock();
	if(f_open(&fp, "/SAROO/menu_collections.dat", FA_READ)==FR_OK){
		if(f_read(&fp, head, sizeof(head), &n)==FR_OK && n==sizeof(head) &&
		   head[0]=='S' && head[1]=='M' && head[2]=='0' && head[3]=='1'){
			int nf = head[4] | (head[5]<<8);
			int nr = head[6];
			if(nf<=LIST_MAX && nr<=RECENT_MAX){
				for(int i=0; i<nf; i++){
					if(f_read(&fp, path, sizeof(path), &n)!=FR_OK || n!=sizeof(path)) break;
					path[PATH_LEN-1] = 0;
					int idx = game_by_path(path);
					if(idx>=0) menu_meta[idx] = 1;
				}
				for(int i=0; i<nr; i++){
					if(f_read(&fp, path, sizeof(path), &n)!=FR_OK || n!=sizeof(path)) break;
					path[PATH_LEN-1] = 0;
					int idx = game_by_path(path);
					if(idx>=0) recent_set(menu_meta[512]++, idx);
				}
			}
		}
		f_close(&fp);
	}
	fs_unlock();
}

static void recent_add(int idx)
{
	int n = menu_meta[512];
	int old = -1;
	for(int i=0; i<n; i++) if(recent_at(i)==idx){ old = i; break; }
	if(old<0 && n<RECENT_MAX) n++;
	for(int i=(old<0? n-1 : old); i>0; i--) recent_set(i, recent_at(i-1));
	recent_set(0, idx);
	menu_meta[512] = n;
	collections_save();
}

static char *game_path(int i)
{
	return (char *)(PATH_ADDR + i*PATH_LEN);
}

static char *game_name(int i)
{
	return (char *)(LIST_ADDR + 0x10 + i*LIST_NAME);
}

static int is_image(const char *n)
{
	int l = strlen(n);
	if(l<4 || n[l-4]!='.')
		return 0;
	char e[4] = { lower(n[l-3]), lower(n[l-2]), lower(n[l-1]), 0 };
	return strcmp(e, "cue")==0 || strcmp(e, "iso")==0;
}

static void copy_name(char *dst, const char *cat, const char *src, int strip_ext)
{
	int n = 0;
	if(cat){
		while(*cat && n<LIST_NAME-4)
			dst[n++] = *cat++;
		dst[n++] = ' '; dst[n++] = '/'; dst[n++] = ' ';
	}
	int s0 = n;
	while(*src && n<LIST_NAME-1)
		dst[n++] = *src++;
	dst[n] = 0;
	if(strip_ext && n-s0>4 && dst[n-4]=='.')
		dst[n-4] = 0;
	/* Don't leave half a UTF-8 character at a cut. */
	if(*src){
		while(n>0 && (dst[n-1]&0xc0)==0x80) n--;
		if(n>0 && (dst[n-1]&0x80)) n--;
		dst[n] = 0;
	}
}

static void add_game(const char *path, const char *cat, const char *name, int strip_ext)
{
	if(ngames>=LIST_MAX || strlen(path)>=PATH_LEN)
		return;
	strcpy(game_path(ngames), path);
	copy_name(game_name(ngames), cat, name, strip_ext);
	ngames++;
}

static int is_cue(const char *n)
{
	int l = strlen(n);
	return lower(n[l-3])=='c';
}

/* A game folder: its .cue files, or its .iso files if it has no .cue. One
   image is listed under the folder's name; several (multi-disc, patched
   copies) each under their own file name. */
static int add_game_dir(const char *dir, const char *cat, const char *folder)
{
	DIR d;
	FILINFO fno;
	char path[PATH_LEN];
	int ncue = 0, niso = 0;

	if(f_opendir(&d, dir)!=FR_OK)
		return 0;
	while(f_readdir(&d, &fno)==FR_OK && fno.fname[0]){
		if((fno.fattrib&AM_DIR) || fno.fname[0]=='.' || !is_image(fno.fname))
			continue;
		if(is_cue(fno.fname)) ncue++; else niso++;
	}
	f_closedir(&d);

	int want_cue = ncue>0;
	int total = want_cue? ncue : niso;
	if(total==0)
		return 0;

	if(f_opendir(&d, dir)!=FR_OK)
		return 0;
	while(f_readdir(&d, &fno)==FR_OK && fno.fname[0]){
		if((fno.fattrib&AM_DIR) || fno.fname[0]=='.' || !is_image(fno.fname))
			continue;
		if(is_cue(fno.fname)!=want_cue)
			continue;
		if(strlen(dir)+1+strlen(fno.fname)>=PATH_LEN)
			continue;
		strcpy(path, dir);
		strcat(path, "/");
		strcat(path, fno.fname);
		if(total==1)
			add_game(path, cat, folder, 0);
		else
			add_game(path, cat, fno.fname, 1);
	}
	f_closedir(&d);
	return total;
}

static void swap_games(int a, int b)
{
	char t[PATH_LEN];
	strcpy(t, game_path(a)); strcpy(game_path(a), game_path(b)); strcpy(game_path(b), t);
	strcpy(t, game_name(a)); strcpy(game_name(a), game_name(b)); strcpy(game_name(b), t);
}

/* The title after a "Category / " prefix (the menu's convention), or the whole name. */
static const char *game_title(const char *n)
{
	for(const char *p=n; p[0] && p[1] && p[2]; p++)
		if(p[0]==' ' && p[1]=='/' && p[2]==' ')
			return p+3;
	return n;
}

static int title_cmp(const char *a, const char *b)
{
	while(*a && lower(*a)==lower(*b)){
		a++; b++;
	}
	return lower(*(u8 *)a) - lower(*(u8 *)b);
}

/* By title, so the category doesn't decide the order; equal titles fall back
   to the full name, which keeps them grouped by category. */
static int name_cmp(const char *a, const char *b)
{
	int r = title_cmp(game_title(a), game_title(b));
	return r? r : title_cmp(a, b);
}

static int join(char *out, const char *a, const char *b)
{
	if(strlen(a)+1+strlen(b)>=PATH_LEN)
		return 0;
	strcpy(out, a);
	strcat(out, "/");
	strcat(out, b);
	return 1;
}

/* A category folder (SAROO's layout): one level of game folders or images. */
static void scan_category(const char *dir, const char *cat)
{
	DIR d;
	FILINFO fno;
	char path[PATH_LEN];

	if(f_opendir(&d, dir)!=FR_OK)
		return;
	while(f_readdir(&d, &fno)==FR_OK && fno.fname[0]){
		if(fno.fname[0]=='.' || !join(path, dir, fno.fname))
			continue;
		if(fno.fattrib&AM_DIR)
			add_game_dir(path, cat, fno.fname);
		else if(is_image(fno.fname))
			add_game(path, cat, fno.fname, 1);
	}
	f_closedir(&d);
}

/* /SAROO/ISO/<game>/x.cue, /SAROO/ISO/x.iso and /SAROO/ISO/<category>/<game>/x.cue */
static int scan_games(void)
{
	DIR d;
	FILINFO fno;
	char path[PATH_LEN];

	ngames = 0;
	fs_lock();
	if(f_opendir(&d, "/SAROO/ISO")==FR_OK){
		while(f_readdir(&d, &fno)==FR_OK && fno.fname[0]){
			if(fno.fname[0]=='.' || !join(path, "/SAROO/ISO", fno.fname))
				continue;
			if(fno.fattrib&AM_DIR){
				if(!add_game_dir(path, NULL, fno.fname))
					scan_category(path, fno.fname);
			}else if(is_image(fno.fname)){
				add_game(path, NULL, fno.fname, 1);
			}
		}
		f_closedir(&d);
	}
	fs_unlock();
#ifdef BOOT_DIAG
	{
		static char line[64];
		int bad = 0;
		for(int i=0; i<ngames; i++){
			char *p = game_path(i);
			int n = 0;
			while(n<PATH_LEN && p[n]) n++;
			if(n==PATH_LEN) bad++;
		}
		sprintk(line, "scan: %d games, %d paths unterminated\n", ngames, bad);
		fs_lock(); diag_note(line); fs_unlock();
	}
#endif

	/* Insertion sort by title. */
	for(int i=1; i<ngames; i++){
		for(int j=i; j>0 && name_cmp(game_name(j-1), game_name(j))>0; j--)
			swap_games(j-1, j);
	}
#ifdef BOOT_DIAG
	fs_lock(); diag_note("scan: sorted\n"); fs_unlock();
#endif
	collections_load();
#ifdef BOOT_DIAG
	fs_lock(); diag_note("scan: collections loaded\n"); fs_unlock();
#endif

	volatile u8 *c = (volatile u8 *)LIST_ADDR;
	c[0] = ngames; c[1] = ngames>>8; c[2] = 0; c[3] = 0;
	return ngames;
}

/******************************************************************************/
/* Menu commands (SS_CMD from the Saturn) */

#define CART_NONE  0x0000
#define CART_ROM   0x1000
#define CART_1M    0x2000
#define CART_4M    0x3000

/* MC_PACK ran since the last mount: boot() must not load the pack again. */
static int pack_done;
static u32 pack_us;

static int mount_game(int arg)
{
	char val[PATH_LEN];
	int idx = arg & 0x7fff;

	if(idx<0 || idx>=ngames)
		return -1;

	drive_stop_all();
	trans_reset();
	pack_done = 0;
	pack_us = 0;
	bk_off();
	sv_on = 0;
	if(disc_open(game_path(idx))<0)
		return -1;
	strcpy(image_path, game_path(idx));

	int fast = cfg_fast;
	int cart = CART_4M;
	int cart_boot = cfg_cart_boot;
	int backup = cfg_backup, cart_set = 0;
	rom_path[0] = 0;

	if(disc.id[0]){
		if(cfg_get(disc.id, "timing", val, sizeof(val)))
			fast = (lower(val[0])=='f');
		if(cfg_get(disc.id, "cart_boot", val, sizeof(val)))
			cart_boot = (val[0]=='1');
		if(cfg_get(disc.id, "backup", val, sizeof(val)))
			backup = (lower(val[0])=='c');
		if(cfg_get(disc.id, "cart", val, sizeof(val))){
			cart_set = 1;
			if(lower(val[0])=='n') cart = CART_NONE;
			else if(val[0]=='1') cart = CART_1M;
			else if(val[0]=='4') cart = CART_4M;
			else if(lower(val[0])=='r' && val[3]==':'){
				cart = CART_ROM;
				strcpy(rom_path, val+4);
			}else
				cart_set = 0;
		}
	}
	/* The backup cart shares CS1 with the RAM and ROM carts: it needs cart mode
	 * 00, so a game that names one of those keeps it and has no card. */
	if(cart!=CART_ROM && disc.id[0] && game_save_effective(disc.id) && sv_mount(disc.id)==0){
		/* System memory does not select a cartridge mode. */
		cart_boot = 1;
	}
	if(backup){
		char *why = "cart mode set";
		if(cart_set && cart!=CART_NONE);
		else if(!bk_supported()) why = "old FPGA";
		else if(bk_mount(disc.id)==0) why = NULL;
		else why = "no product id";
		if(why) printk("backup: off (%s)\n", why);
		else cart = CART_NONE;
	}
	if(arg & MOUNT_FAST)
		fast = 1;
	drive_set_fast(fast);
	cdb_init();
	drive_disc_changed();
	cdb_report_disc_change();
	printk("menu: mounted %s (%s, cart %04x%s)\n", game_path(idx), fast? "fast" : "real timing", cart,
		cart_boot? ", cart boot" : "");
	recent_add(idx);
	/* A ROM cartridge replaces ssfirm at CS0, so it can't boot this way. */
	game_cart = cart;
	int has_pack=cart!=CART_ROM && trans_pack_exists(image_path);
	return cart | (bk_on? MOUNT_BACKUP : 0) | ((cart_boot && cart!=CART_ROM)? MOUNT_CARTBOOT : 0) |
		(has_pack? MOUNT_PACK : 0) | (has_pack && trans_needs_verify(image_path)? MOUNT_VERIFY : 0);
}

/* MC_MANAGER: arg 0 asks whether the bitstream has the card (0, or -2); arg 1
 * mounts the console's card, /SAROO/BACKUP/CONSOLE, with no game (the menu then
 * hands over with no disc, to the BIOS's Memory Manager). Nothing of a boot is
 * armed: no Recent entry, no pack, no game_pending, and the old image and ROM
 * names go, so boot() has none to act on. Reply MOUNT_BACKUP: mode 00 plus bit 14. */
static int manager_mount(int mount)
{
	if(!bk_supported())
		return -2;
	if(!mount)
		return 0;
	drive_stop_all();
	trans_reset();
	pack_done = 0;
	pack_us = 0;
	bk_off();
	disc_close();
	image_path[0] = rom_path[0] = 0;
	cdb_init();
	drive_disc_changed();
	if(bk_mount("CONSOLE"))
		return -3;
	return MOUNT_BACKUP;
}

static int load_rom(void)
{
	FIL fp;
	UINT rd = 0;
	int retv = -1;
	fs_lock();
	if(f_open(&fp, rom_path, FA_READ)==FR_OK){
		u32 size = f_size(&fp);
		if(size>0x400000) size = 0x400000;
		if(f_read(&fp, (void *)FIRM_ADDR, size, &rd)==FR_OK && rd==size)
			retv = 0;
		f_close(&fp);
	}
	fs_unlock();
	return retv;
}

#define TRACE_MAX 16
static u16 trace[TRACE_MAX];
static int ntrace;

/* MC_PACK: the pack check and the region arm, run by the menu before it blanks
   the screen. Loading is all-or-nothing; an absent or invalid pack is inert.
   Not for a ROM cartridge game, which replaces the menu instead. */
static int pack_run(void)
{
	if(rom_path[0] || !image_path[0])
		return 0;
	pack_us = now_us();
	trans_load(image_path);
	pack_us = now_us()-pack_us;
	disc_region_arm();
	pack_done = 1;
	printk("menu: pack check %u ms, %d sectors replaced\n", pack_us/1000, trans_replaced());
	return 0;
}

/* An autostart boot begins: leave /SAROO/autostart.try on the card until the
 * game reads past its IP (header_restore_hint). A cold hello that finds it
 * knows the last try never got that far and doesn't autostart again. Runs in
 * svc_thread, before the Saturn is reset, so the CD path isn't busy. */
static void autostart_begin(void)
{
	FIL fp;
	UINT n;
	int ok = 0;

	if(!auto_armed || !cfg_autostart)
		return;
	auto_armed = 0;
	fs_lock();
	if(f_open(&fp, AUTOSTART_PATH, FA_WRITE|FA_CREATE_ALWAYS)==FR_OK){
		ok = (f_write(&fp, "try\n", 4, &n)==FR_OK);
		f_close(&fp);
	}
	fs_unlock();
	auto_try = ok;
	printk("autostart: marker %s\n", ok? "written" : "failed");
}

/* Cold hello with the setting on: 1 to report HELLO_AUTO, 0 if the marker is
 * there. The marker is removed here, so the try after this one is a normal
 * autostart again, and the reason goes to the end of the boot log (the caller
 * has just rewritten it). Reads the card only when the setting is on. */
static int autostart_cold(void)
{
	FILINFO fno;
	FIL fp;
	UINT n;
	static const char msg[] = "\r\n# autostart skipped: " AUTOSTART_PATH " was left by a try whose game never read past its IP; marker removed\r\n";
	int left;

	if(!cfg_autostart)
		return 0;
	fs_lock();
	left = (f_stat(AUTOSTART_PATH, &fno)==FR_OK);
	if(left){
		f_unlink(AUTOSTART_PATH);
		if(f_open(&fp, BOOTLOG_PATH, FA_WRITE|FA_OPEN_APPEND)==FR_OK){
			f_write(&fp, msg, sizeof(msg)-1, &n);
			f_close(&fp);
		}
	}
	fs_unlock();
	printk("autostart: %s\n", left? "skipped, marker from a failed try removed" : "on");
	return !left;
}

/* MC_TPICK_LIST and MC_TPICK_SET: the translation pack picker. The list is kept here
 * for the SET that follows, so the menu's numbers can't mean another game's packs. The
 * menu shows no mounted game, so the image is opened for the listing and closed again;
 * if one is mounted the listing is refused, or reads it in place if it is the same. */
static TPICK tpick;
static int tpick_idx = -1;

static int tpick_list(int idx)
{
	volatile u8 *b = (volatile u8 *)TPICK_ADDR;
	const char *path;
	int own = 0, r;

	tpick_idx = -1;
	if(idx<0 || idx>=ngames)
		return -4;
	path = game_path(idx);
	if(disc_ready){
		if(strcmp(path, image_path))
			return -2;
	}else{
		if(disc_open(path)<0)
			return -3;
		own = 1;
	}
	r = trans_pick_list(path, &tpick);
	if(own)
		disc_close();
	if(r)
		return r;
	tpick_idx = idx;
	for(int i=0; i<0x140+TP_MAX*64; i++) b[i] = 0;
	b[TPK_COUNT] = tpick.n;
	b[TPK_FLAGS] = tpick.capped;
	b[TPK_CUR] = tpick.cur;
	b[TPK_STALE] = tpick.stale;
	{
		char val[8];
		int ov=game_save_override(tpick.id);
		b[TPK_SAVES] = cfg_get(tpick.id, "cart", val, sizeof(val)) && lower(val[0])=='r'? 2 : game_save_effective(tpick.id);
		b[TPK_SAVE_OVERRIDE] = ov;
		b[TPK_TRANS_OVERRIDE] = trans_override_get(path);
	}
	for(int i=0; tpick.id[i]; i++) b[TPK_ID+i] = tpick.id[i];
	for(int i=0; tpick.ver[i]; i++) b[TPK_VER+i] = tpick.ver[i];
	for(int i=0; path[i] && i<PATH_LEN-1; i++) b[TPK_PATH+i] = path[i];
	for(int i=0; i<tpick.n; i++){
		b[TPK_PACKS+i*64] = tpick.pack[i].kind;
		for(int j=0; tpick.pack[i].name[j]; j++) b[TPK_PACKS+i*64+1+j] = tpick.pack[i].name[j];
	}
	return 0;
}

static int tpick_set(int arg)
{
	int idx = arg & 0x1ff, choice = (arg>>9) & 0x1f;
	if(idx!=tpick_idx || idx>=ngames)
		return -2;
	return trans_pick_save(game_path(idx), &tpick, choice)? -3 : 0;
}

static int game_save(int arg)
{
	int idx=arg&0x1ff, mode=(arg>>9)&3;
	if(arg&0xf800) return -2;
	if(idx>=ngames) return -4;
	if(idx!=tpick_idx){
		int r=tpick_list(idx);
		if(r) return r;
	}
	if(((arg>>9)&3)==3) return game_save_override(tpick.id);
	return game_save_set(tpick.id,mode);
}

static int game_trans(int arg)
{
	int idx=arg&0x1ff, mode=(arg>>9)&3;
	if(arg&0xf800) return -2;
	if(idx>=ngames) return -4;
	if(mode==3) return trans_override_get(game_path(idx));
	return trans_override_set(game_path(idx),mode)? -3 : 0;
}

static int disc_save(void)
{
	char *id = (char *)MSG_ADDR;
	/* Consume the request as disc_open's trimmed ID; never use it as a path. */
	sv_on = 0;
	bk_off();
	id[10] = 0;
	for(int i=9; i>=0 && id[i]==' '; i--) id[i] = 0;
	if(!id[0]) return -3;
	if(!sv_enabled) return 0;
	return sv_mount(id)==0? 1 : -3;
}

/* /SAROO/TRANS/ first, then the pack beside any image on the card. The menu boots a disc
 * before it asks for the list. arg 1: the IP CRC follows the 16 bytes, as MTCH stores it. */
static int pack_disc(int arg)
{
	u8 id[20];
	int len = arg==1? 20 : 16;
	if(disc_packs_disabled) return 0;
	memcpy(id, (void *)MSG_ADDR, 20);
	if(!trans_load_disc(NULL, id, len))
		return 1;
	if(!ngames)
		scan_games();
	for(int i=0; i<ngames; i++)
		if(!trans_load_disc(game_path(i), id, len))
			return 1;
	return 0;
}

static int boot(int flags)
{
	if(flags&BOOT_REAL_DISC){
		drive_stop_all();
		trans_reset();
		pack_done = 0;
		pack_us = 0;
		disc_close();
		/* With BOOT_LOADER the Saturn isn't reset, so the header stays. */
		if(!(flags&BOOT_LOADER))
			header_hide(20000);
	}else if(rom_path[0]){
		/* The ROM replaces the menu at CS0 until the next power cycle. */
		if(load_rom())
			return -1;
		hdr_hidden = 0;
	}else if(flags&BOOT_CART){
		/* The header stays: the BIOS runs ssfirm, which asks for the game with
		 * MC_HELLO and boots it itself. Nothing else is touched until then. */
		if(!pack_done) pack_run();
		hdr_hidden = 0;
		hdr_wait_fad = 0;
		game_pending = 1;
		game_deadline = now_us() + 30000000;
	}else{
		/* An old menu never sends MC_PACK: load it here, as before. */
		if(!pack_done) pack_run();
		header_hide(30000);
		hdr_wait_fad = 1;
	}
	cdb_log_reset();
	/* event 20: MC_BOOT flags, header hidden; event 21: the menu's steps */
	cdb_event(0x20, flags, hdr_hidden, ntrace);
	/* event 23: pack load ms and replaced sectors (ffff: no pack active) */
	cdb_event(0x23, pack_us/1000, trans_replaced(), 0);
	for(int i=0; i<ntrace; i+=3)
		cdb_event(0x21, trace[i], i+1<ntrace? trace[i+1] : 0, i+2<ntrace? trace[i+2] : 0);
	ntrace = 0;
	pack_done = 0;
	pack_us = 0;
	if(!(flags&BOOT_REAL_DISC) && (flags&BOOT_AUTO))
		autostart_begin();
	cdb_power_on();
	printk("menu: boot %s\n", (flags&BOOT_REAL_DISC)? "real disc" : "image");
	return 0;
}

/* The info block the menu's Start page reads. Returns the staged .rbf size
   (or -1), so MC_FPGA_CHECK can use it as its reply. */
static int info_refresh(void)
{
	volatile u8 *info = (volatile u8 *)INFO_ADDR;
	volatile u16 *fpga = (volatile u16 *)0x60000000;  /* FPGA registers over FSMC */
	FILINFO fno;
	u32 d = get_build_date();
	u32 staged = 0xffffffff;
	int r = -1;

	for(int i=0; i<4; i++) info[INFO_DATE+i] = d>>(i*8);
	info[INFO_FPGA_ID+0] = fpga[0]&0xff;
	info[INFO_FPGA_ID+1] = fpga[0]>>8;
	info[INFO_FPGA_VER+0] = fpga[1]&0xff;
	info[INFO_FPGA_VER+1] = fpga[1]>>8;
	if(f_stat(FPGA_STAGED_PATH, &fno)==FR_OK){
		staged = fno.fsize;
		r = fno.fsize;
	}
	for(int i=0; i<4; i++) info[INFO_STAGED+i] = staged>>(i*8);
	for(int i=0; i<INFO_MCU_VER_LEN; i++){
		info[INFO_MCU_VER+i] = KANGAROO_VERSION[i];
		if(!KANGAROO_VERSION[i]) break;
	}
	info[INFO_MCU_VER+INFO_MCU_VER_LEN-1] = 0;
	for(int w=FW_APP; w<=FW_SS; w++){
		u32 size;
		int st = fw_check(w, &size);
		for(int i=0; i<4; i++) info[(w==FW_APP? INFO_FW_APP : INFO_FW_SS)+i] = size>>(i*8);
		info[(w==FW_APP? INFO_FW_APP_ST : INFO_FW_SS_ST)+0] = st;
		info[(w==FW_APP? INFO_FW_APP_ST : INFO_FW_SS_ST)+1] = 0;
	}
	return r;
}

/* MC_DIAG: the menu's text at MSG_ADDR goes to the end of the boot log. The
   next MC_HELLO after a boot rewrites that file, so this stays until then. */
static int diag_append(void)
{
	static char buf[DIAG_MAX+1];
	volatile u8 *src = (volatile u8 *)MSG_ADDR;
	FIL fp;
	UINT wr;
	int n = 0, r = -1;

	while(n<DIAG_MAX && src[n]){
		buf[n] = src[n];
		n++;
	}
	buf[n] = 0;
	fs_lock();
	if(f_open(&fp, BOOTLOG_PATH, FA_WRITE|FA_OPEN_APPEND)==FR_OK){
		if(f_write(&fp, buf, n, &wr)==FR_OK && (int)wr==n)
			r = n;
		f_close(&fp);
	}
#ifdef BOOT_LOG
	if(f_open(&fp, BOOTLOG_HIST, FA_WRITE|FA_OPEN_APPEND)==FR_OK){
		f_write(&fp, buf, n, &wr);
		f_close(&fp);
	}
#endif
	fs_unlock();
	printk("diag: appended %d bytes to %s\n", r, BOOTLOG_PATH);
	return r;
}

/* The menu builds a complete indexed BMP at SHOT_ADDR; this side is a
 * checked file sink so the MCU application stays within its ITCM limit. */
static int screenshot_save(int arg)
{
	static unsigned int sequence;
	static const char dir[] = "/SAROO/SCREENSHOTS";
	FIL fp;
	UINT wr;
	FRESULT fr;
	char path[64];
	int opened = 0, failed = 0;

	if(arg!=0)
		return -2;
	fs_lock();
	fr = f_mkdir(dir);
	if(fr!=FR_OK && fr!=FR_EXIST){
		fs_unlock();
		return -3;
	}
	for(unsigned int tries=0; tries<1000000; tries++){
		if(++sequence==1000000) sequence=0;
		strcpy(path, "/SAROO/SCREENSHOTS/Kangaroo_");
		{
			unsigned int n = sequence;
			for(int i=5; i>=0; i--){ path[28+i] = '0'+n%10; n/=10; }
			strcpy(path+34, ".bmp");
		}
		fr = f_open(&fp, path, FA_WRITE|FA_CREATE_NEW);
		if(fr==FR_OK){ opened=1; break; }
		if(fr!=FR_EXIST) break;
	}
	if(!opened){
		fs_unlock();
		return -3;
	}
	if(f_write(&fp, (void *)SHOT_ADDR, SHOT_FILE_BYTES, &wr)!=FR_OK || wr!=SHOT_FILE_BYTES)
		failed=1;
	if(f_close(&fp)!=FR_OK)
		failed=1;
	if(failed)
		f_unlink(path);
	fs_unlock();
	return failed? -4 : 0;
}

static void svc_thread(void *arg)
{
	while(1){
		osSemaphoreAcquire(sem_svc, osWaitForever);

		int cmd = SS_CMD;
		int a = SS_ARG;
		int r = 0;

		switch(cmd){
		case MC_PRINT:
			printk("ss: %s", (char *)MSG_ADDR);
			break;
		case MC_HELLO:
			auto_armed = 0;
			if(game_pending){
				/* Back from the SYSRES of a BOOT_CART boot (not after 30 s: the
				 * BIOS didn't get here, and this is a later Reset). Reported once,
				 * so the next Reset shows the menu. The BIOS has talked to the
				 * emulated CD block meanwhile: start it clean, with the disc in. */
				game_pending = 0;
				if((s32)(now_us()-game_deadline)<0){
					cdb_event(0x22, 0, 1, 0);
#ifdef BOOT_LOG
					/* event 24: the drive as this boot finds it, and the FPGA's status */
					cdb_event(0x24, drive_status(), drive_dstate(), ST_STAT);
#endif
					drive_stop_all();
					cdb_init();
					drive_disc_changed();
					r = 0x0100 | HELLO_GAME | (game_cart&0x3000) | (bk_on? HELLO_BACKUP : 0) | (sv_on? HELLO_SAVEMEM : 0) | (leds_on? 0 : HELLO_LEDS_OFF);
					break;
				}
			}
			/* The menu is up again: keep the previous boot's log on the card.
			 * event 22: whether the header is still hidden. */
			cdb_event(0x22, hdr_hidden, 0, 0);
			cdb_log_state();
			cdb_log_save(BOOTLOG_PATH);
			header_restore();
			drive_stop_all();
			bk_off();
			sv_on = 0;
			trans_reset();
			pack_done = 0;
			pack_us = 0;
			disc_close();
			cdb_init();
			drive_disc_changed();
			info_refresh();
			{
				/* Only the first such hello since power-on is cold; HELLO_GAME
				 * replies above don't count, and neither can carry HELLO_AUTO. */
				static int hellos;
				int cold = !hellos++;
				int ar = cold && autostart_cold();
				auto_armed = ar;
				r = 0x0100 | (cold? HELLO_COLD : 0) | (ar? HELLO_AUTO : 0) | (leds_on? 0 : HELLO_LEDS_OFF);
			}
			break;
		case MC_LIST:
			r = scan_games();
			break;
		case MC_MOUNT:
			r = mount_game(a);
			break;
		case MC_MANAGER:
			r = manager_mount(a);
			break;
		case MC_FAVORITE:
			if(a<0 || a>=ngames) r = -1;
			else {
				menu_meta[a] ^= 1;
				if(collections_save()<0){
					menu_meta[a] ^= 1;
					r = -1;
				}else r = menu_meta[a];
			}
			break;
		case MC_BOOT:
			r = boot(a);
			break;
		case MC_PACK:
			r = pack_run();
			break;
		case MC_AREA:
			console_area = a&0x0f;
			break;
		case MC_TRACE:
			/* Menu steps before MC_BOOT; boot() puts them in the new log. */
			if(ntrace<TRACE_MAX)
				trace[ntrace++] = a;
			break;
		case MC_FPGA_CHECK:
			r = info_refresh();
			break;
		case MC_FPGA_UPDATE:
			r = fpga_update(0);
			info_refresh();
			break;
		case MC_FW_CHECK:
			info_refresh();
			break;
		case MC_FW_UPDATE:
			r = fw_update(a);
			info_refresh();
			break;
		case MC_LEDS:
			leds_on = a? 1 : 0;
			leds_apply();
			leds_save();
			r = leds_on;
			break;
		case MC_DIAG:
			r = diag_append();
			break;
		case MC_SCREENSHOT:
			r = screenshot_save(a);
			break;
		case MC_TPICK_LIST:
			r = tpick_list(a);
			break;
		case MC_TPICK_SET:
			r = tpick_set(a);
			break;
		case MC_SYSTEM_SAVE:
		case MC_DISC_PACKS:
			r = system_setting(a, cmd==MC_DISC_PACKS);
			break;
		case MC_UI_CONFIG:
			r = ui_config_command(a);
			break;
		case MC_UI_LASTTAB:
			r = ui_lasttab_command(a);
			break;
		case MC_GAME_SAVE:
			r = game_save(a);
			break;
		case MC_GAME_TRANS:
			r = game_trans(a);
			break;
		case MC_DISC_SAVE:
			r = disc_save();
			break;
		case MC_SV_FLUSH:
			r = sv_flush();
			break;
		case MC_PACK_DISC:
			r = pack_disc(a);
			break;
		default:
			if(cmd)
				LOG(1, "ss: unknown cmd %04x\n", cmd);
			r = -1;
			break;
		}

		SS_ARG = r;
		SS_CMD = 0;
	}
}

/******************************************************************************/
/* FPGA interrupt: CD-block command, FIFO, or menu command */

static void irq_thread(void *arg)
{
	while(1){
		u16 stat = ST_STAT;
		ST_STAT = stat;

		if((stat&7)==0){
			ST_CTRL |= STIRQ_CDC | STIRQ_CMD | (cdb_dat_on()? STIRQ_DAT : 0);
			osSemaphoreAcquire(sem_irq, osWaitForever);
			continue;
		}
		if(stat&STIRQ_DAT)
			cdb_trans_irq();
		if(stat&STIRQ_CDC)
			cdb_command();
		if(stat&STIRQ_CMD)
			osSemaphoreRelease(sem_svc);
	}
}

void EXTI1_IRQHandler(void)
{
	EXTI->PR1 = 0x0002;
	ST_CTRL &= ~7;
	osSemaphoreRelease(sem_irq);
}

static void fpga_init(void)
{
	/* EXTI1 <- PB1, rising edge */
	SYSCFG->EXTICR[0] = (SYSCFG->EXTICR[0] & 0xffffff0f) | 0x00000010;
	EXTI->RTSR1 |= 0x00000002;
	EXTI->FTSR1 &= ~0x00000002;
	EXTI->IMR1  |= 0x00000002;
	EXTI->PR1    = 0x00000002;

	cdb_init();
	cdb_power_on();
	ST_CTRL = STIRQ_CDC | STIRQ_CMD;
	NVIC_EnableIRQ(EXTI1_IRQn);
}

/******************************************************************************/

static int load_firmware(void)
{
	FIL fp;
	UINT rd = 0;
	fw_recover();
	if(f_open(&fp, "/SAROO/ssfirm.bin", FA_READ)!=FR_OK){
		printk("No /SAROO/ssfirm.bin\n");
		return -1;
	}
	f_read(&fp, (void *)FIRM_ADDR, f_size(&fp), &rd);
	f_close(&fp);
	return 0;
}

static void main_task(void *arg)
{
	char val[16];

	uart4_init();
	printk("\n\nkangaroo MCU %08x\n", get_build_date());

	tim2_init();
	leds_apply();
	fs_mtx = osMutexNew(NULL);
	sem_irq = osSemaphoreNew(1, 0, NULL);
	sem_svc = osSemaphoreNew(1, 0, NULL);

	sdio_init();
	int retv = f_mount(&sdfs, "0:", 1);
	if(retv)
		printk("Mount SD: %d\n", retv);

	cfg_load();
	if(cfg_get("global", "timing", val, sizeof(val)))
		cfg_fast = (lower(val[0])=='f');
	if(cfg_get("global", "cart_boot", val, sizeof(val)))
		cfg_cart_boot = (val[0]=='1');
	if(cfg_get("global", "backup", val, sizeof(val)))
		cfg_backup = (lower(val[0])=='c');
	if(cfg_get("global", "autostart", val, sizeof(val)))
		cfg_autostart = (lower(val[0])=='l');
	if(cfg_get("global", "log", val, sizeof(val)))
		log_level = val[0]-'0';
	leds_load();
	sv_load_setting();
	ui_load_setting();
	leds_apply();

#ifdef BOOT_RECOVER
	fpga_recover();
#endif
	load_firmware();
#ifdef BOOT_DIAG
	boot_diag();
#endif

	drive_init();
	fpga_init();

	osThreadAttr_t attr;
	memset(&attr, 0, sizeof(attr));
	attr.name = "irq";
	attr.priority = osPriorityHigh;
	attr.stack_size = 2048;
	osThreadNew(irq_thread, NULL, &attr);

	memset(&attr, 0, sizeof(attr));
	attr.name = "svc";
	attr.priority = osPriorityNormal;
	attr.stack_size = 4096;
	osThreadNew(svc_thread, NULL, &attr);

	printk("fw: ready (%s timing)\n", cfg_fast? "fast" : "real");

	while(1){
		osDelay(10);
		bk_poll();
#ifdef BOOT_LOG
		cdb_log_watch();
#endif
		if(hdr_hidden && (s32)(now_us()-hdr_deadline)>0)
			header_restore();
		if(auto_clear){
			/* Not in the drive thread or an ISR: f_unlink writes the card. */
			auto_clear = 0;
			fs_lock();
			f_unlink(AUTOSTART_PATH);
			fs_unlock();
			printk("autostart: marker cleared, the game started\n");
		}
	}
}

int main(void)
{
	osKernelInitialize();

	osThreadAttr_t attr;
	memset(&attr, 0, sizeof(attr));
	attr.name = "main";
	attr.priority = osPriorityLow;
	attr.stack_size = 4096;
	osThreadNew(main_task, NULL, &attr);

	osKernelStart();
	return 0;
}
