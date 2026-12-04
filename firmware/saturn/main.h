
#ifndef _MAIN_H_
#define _MAIN_H_

/*****************************************************************************/

typedef unsigned  char u8;
typedef unsigned short u16;
typedef unsigned   int u32;
typedef unsigned long long u64;


#define REG(x)   (*(volatile unsigned   int*)(x))
#define REG32(x) (*(volatile unsigned   int*)(x))
#define REG16(x) (*(volatile unsigned short*)(x))
#define REG8(x)  (*(volatile unsigned  char*)(x))

#define NULL ((void*)0)


#define SS_ID    REG16(0x25807000)
#define SS_VER   REG16(0x25807002)
#define SS_CTRL  REG16(0x25897004)
#define SS_STAT  REG16(0x25897008)
#define SS_TIMER REG32(0x2589700c)
#define SS_CMD   REG16(0x25897010)
#define SS_ARG   REG16(0x25897014)

// SS_CTRL
#define SAROO_EN       0x8000
#define CS0_NONE       0x0000
#define CS0_DATA       0x1000
#define CS0_RAM1M      0x2000
#define CS0_RAM4M      0x3000
#define CS0_BACKUP     0x4000   /* backup cart on CS1; with CS0_NONE only */
#define SAROO_LED      0x0100   /* FPGA LED1: set = off (active low) */
#define SAROO_LED0     0x0200   /* FPGA LED0: set = off (active low) */
#define SAROO_LEDS     (SAROO_LED|SAROO_LED0)

// SS_CMD
#define SSCMD_PRINTF   0x0001
#define SSCMD_LISTDISC 0x0002
#define SSCMD_LOADDISC 0x0003
#define SSCMD_CHECK    0x0004
#define SSCMD_UPDATE   0x0005
#define SSCMD_FILERD   0x0006
#define SSCMD_FILEWR   0x0007
#define SSCMD_LISTBINS 0x0008
#define SSCMD_SSAVE    0x0009
#define SSCMD_LSAVE    0x000a
#define SSCMD_LMEMS    0x000b
#define SSCMD_SMEMS    0x000c
#define SSCMD_STARTUP  0x000d
#define SSCMD_SELECT   0x000e

#define SELECT_ENTER   0x8000
#define SELECT_EXIT    0x4000


#define IMGINFO_ADDR   0x22080000
#define SYSINFO_ADDR   0x220a3000
#define SAVINFO_ADDR   0x220a4000
#define TMPBUFF_ADDR   0x220c7000
#define SHOT_ADDR      0x22300000
#define SHOT_BYTES     (320*240)
#define SHOT_FILE_BYTES (54+1024+SHOT_BYTES)


/*****************************************************************************/
// cdblock


typedef struct {
	u16 cr1;
	u16 cr2;
	u16 cr3;
	u16 cr4;
}CDCMD;

typedef struct {
	int fad;
	int size;
	u8  unit;
	u8  gap;
	u8  fn;
	u8  attr;
}CdcFile;

#define CR1     REG16(0x25890018)
#define CR2     REG16(0x2589001c)
#define CR3     REG16(0x25890020)
#define CR4     REG16(0x25890024)
#define HIRQ    REG16(0x25890008)
#define HMSK    REG16(0x2589000c)

#define HIRQ_CMOK   0x0001
#define HIRQ_DRDY   0x0002
#define HIRQ_CSCT   0x0004
#define HIRQ_BFUL   0x0008
#define HIRQ_PEND   0x0010
#define HIRQ_DCHG   0x0020
#define HIRQ_ESEL   0x0040
#define HIRQ_EHST   0x0080
#define HIRQ_ECPY   0x0100
#define HIRQ_EFLS   0x0200
#define HIRQ_SCDQ   0x0400


#define STATUS_BUSY             0x00
#define STATUS_PAUSE            0x01
#define STATUS_STANDBY          0x02
#define STATUS_PLAY             0x03
#define STATUS_SEEK             0x04
#define STATUS_SCAN             0x05
#define STATUS_OPEN             0x06
#define STATUS_NODISC           0x07
#define STATUS_RETRY            0x08
#define STATUS_ERROR            0x09
#define STATUS_FATAL            0x0a
#define STATUS_PERIODIC         0x20
#define STATUS_TRANSFER         0x40
#define STATUS_WAIT             0x80
#define STATUS_REJECT           0xff


#define INDIRECT_CALL(addr, return_type, ...) (**(return_type(**)(__VA_ARGS__)) addr)

#define bios_run_cd_player  INDIRECT_CALL(0x0600026C, void, void)
#define bios_loadcd_init1   INDIRECT_CALL(0x060002dc, int,  int)  // 00002650
#define bios_loadcd_init    INDIRECT_CALL(0x0600029c, int,  void) // 00001904
#define bios_loadcd_read    INDIRECT_CALL(0x060002cc, int,  void) // 00001912
#define bios_loadcd_boot    INDIRECT_CALL(0x06000288, int,  void) // 000018A8

//!< mode 0 -> check, 1 -> do auth
#define bios_check_cd_auth  INDIRECT_CALL(0x06000270, int,  int mode)


void clear_hirq(int mask);
int wait_hirq(int mask);
int wait_status(int wait);
int cdc_cmd(int wait, CDCMD *cmd, CDCMD *resp, char *cmdname);

int cdc_get_status(int *status);
int cdc_get_hwinfo(int *status);
int cdc_cdb_init(int standby);
int cdc_end_trans(int *cdwnum);
int cdc_get_toc(u8 *buf);

int cdc_play_fad(int mode, int start_fad, int range);

int cdc_cddev_connect(int filter);
int cdc_get_cddev(int *selnum);

int cdc_set_filter_range(int selnum, int start_fad, int num_sector);
int cdc_get_filter_range(int selnum, int *fad, int *num_sector);
int cdc_set_filter_mode(int selnum, int mode);
int cdc_get_filter_mode(int selnum, int *mode);
int cdc_set_filter_connect(int selnum, int c_true, int c_false);
int cdc_get_filter_connect(int selnum, int *c_true, int *c_false);
int cdc_reset_selector(int flag, int selnum);

int cdc_get_buffer_size(int *total, int *pnum, int *free);
int cdc_get_numsector(int selnum, int *snum);
int cdc_calc_actsize(int bufno, int spos, int snum);
int cdc_get_actsize(int *actsize);
int cdc_get_sector_info(int bufno, int secno, int *fad);

int cdc_set_size(int size);
int cdc_get_data(int bufnum, int spos, int snum);
int cdc_get_del_data(int bufnum, int spos, int snum);
void cdc_trans_data(u8 *buf, int length);

int cdc_auth_status(int *status);
int cdc_auth_device(void);
int jhl_auth_hack(int delay);

int cdc_change_dir(int selnum, int fid);
int cdc_read_dir(int selnum, int fid);
int cdc_get_file_scope(int *fid, int *fnum, int *drend);
int cdc_get_file_info(int fid, CdcFile *buf);
int cdc_read_file(int selnum, int fid, int offset);
int cdc_abort_file(void);






void cdc_dump(int count);
void show_selector(int id);
void cdblock_on(int wait);
void cdblock_off(void);
int cdblock_check(void);



int bios_cd_cmd(int type);
int cdc_read_sector(int fad, int size, u8 *buf);
void my_cdplayer(void);

int savemem_supported(void);
int savemem_boot(void);

/* What read_1st checks and patches for a pack on a physical disc (REAL_DISC_PACKS.md). */
typedef struct {
	u32 size, crc;     /* the first-read file, from MTCH */
	u32 entry;         /* the Saturn address patched, from ENTR */
	u8  orig[12];      /* its original bytes */
	u32 stub;          /* where the jump goes: BLOB's load address */
} PACKJOB;

int hook_boot(int bup, const PACKJOB *pack);

/* The last real-disc boot's pack lookup, in cart SDRAM so that it is still there
 * after the Reset that ends the game: the menu then writes it to the boot log
 * (menu.c, pack_report). why: 0 a job was made, 1 this BIOS has no hook boot,
 * 2 disc packs are off, 3 the MCU found no pack (its reply in pack_crc), 4 the
 * disc's IP CRC is not the pack's. apply: pack_apply's result, 0xff not reached.
 * id: the disc's product and version, IP+0x20. */
#define PACKLOG_ADDR  0x223e0400
#define PACKLOG_MAGIC 0x504b4c47
typedef struct { u32 magic, why, disc_crc, pack_crc, apply; char id[20]; } PACKLOG;
#define PACKLOG_P ((volatile PACKLOG *)PACKLOG_ADDR)
u32 boot_crc(const u8 *p, u32 len);

#ifdef BOOT_PROBE
/* Test builds of REAL_DISC_PACKS.md: what the hook boot did on a real disc, kept in cart
 * SDRAM across Reset for the menu to report. Stages are bits. */
#ifndef PROBE_ADDR
#define PROBE_ADDR  0x223f0000
#endif
#define PROBE_MAGIC 0x52443050
#define PROBE_BOOT  1     /* savemem_boot started */
#define PROBE_ENTER 2     /* read_1st entered */
#define PROBE_READ  4     /* the BIOS's first-read step returned */
#define PROBE_CLOCK 8     /* clock_done ran */
#define PROBE_RET   16    /* savemem_boot returned: ret is the BIOS's code */
#define PROBE_SIZE  240208  /* Sega Rally's 0RALLY.DAT: its CRC is 087e094f */
#define PROBE_NOPACK 0xff   /* pack field: no job */
#define PROBE_STUB   0x53545542  /* stub field: packstub.S ran */
typedef struct { u32 magic, stages, load, crc64k, crc_file, ret, pack, stub; } BOOTPROBE;
#define PROBE ((volatile BOOTPROBE *)PROBE_ADDR)
#endif
void bup_init(u8 *lib_addr, u8 *work_addr, void *cfg);
extern void (*sys_bup_init)(u8*, u8*, void*);
extern int use_sys_bup;
extern int use_sys_load;

enum{
	BIOS_100J,
	BIOS_100V,
	BIOS_100A,
	BIOS_101A,
	BIOS_SAMS,
	BIOS_101J,
	BIOS_101V,
	BIOS_101H,
	BIOS_102H,
	BIOS_103H,
	BIOS_1003,
	BIOS_UNKNOW,
};

extern int bios_type;

/*****************************************************************************/

extern const int HZ;

#define MS2TICK(ms)  ( (ms) * HZ / 1000)
#define TICK2MS(tk)  ( (tk) * 1000 / HZ)
#define TICK2US(tk)  ( (tk) * 1000*1000 / HZ)

void reset_timer(void);
u32 get_timer(void);
void usleep(u32 us);
void msleep(u32 ms);


void cpu_dmemcpy(void *to, void *from, int size, int ch);
void scu_dmemcpy(void *dst, void *src, int size, int ch);

/*****************************************************************************/

#define PAD_RIGHT   (1<<15)
#define PAD_LEFT    (1<<14)
#define PAD_DOWN    (1<<13)
#define PAD_UP      (1<<12)
#define PAD_START   (1<<11)
#define PAD_A       (1<<10)
#define PAD_C       (1<<9)
#define PAD_B       (1<<8)
#define PAD_RT      (1<<7)
#define PAD_X       (1<<6)
#define PAD_Y       (1<<5)
#define PAD_Z       (1<<4)
#define PAD_LT      (1<<3)

int pad_read(void);

int smpc_cmd(int cmd);
int smpc_area(void);

/* cdboot.c: the disc in the Saturn's own drive */
void cdboot_drive_on(void);
void cdboot_drive_off(void);
int  cdboot_drive_status(void);
#define CDBOOT_WAIT_MAX 12
typedef struct { u16 ms; u8 st; } CDWAIT;
extern CDWAIT cdboot_wait_log[CDBOOT_WAIT_MAX];   /* the last wait's statuses: each change, with its time */
extern int cdboot_wait_n;
extern CDWAIT cdboot_read_log[CDBOOT_WAIT_MAX];   /* the same for the last cdboot_read_ip */
extern int cdboot_read_n;
int  cdboot_drive_wait(int ms, int (*stop)(void));
int  cdboot_auth(void);
int  cdboot_read_ip(void);
int  cdboot_area_ok(u8 *ip, int area);
int  cdboot_boot(int area);
u16  led_bits(void);   /* SS_CTRL bits for the cart LEDs (menu.c) */
#define CDBOOT_IP ((u8 *)0x06002000)

/*****************************************************************************/


void conio_init(void);
int conio_put_char(int x, int y, int color, int ch);
void conio_message(char *string);
void conio_putc(int ch);
u32 conio_getc(void);

#define BUTTON_DOWN(stat, bt)  ( (stat & ((bt<<16)|bt)) ==  ((bt<<16)|bt) )
#define BUTTON_UP  (stat, bt)  ( ((stat^(~bt)) & ((bt<<16)|bt)) == ((bt<<16)|bt) )


extern int fbw, fbh;

void put_pixel(int x, int y, int c);
void put_line (int x1, int y1, int x2, int y2, int c);
void put_hline(int y, int x1, int x2, int c);
void put_vline(int x, int y1, int y2, int c);
void put_rect (int x1, int y1, int x2, int y2, int c);
void put_box(int x1, int y1, int x2, int y2, int c);


void nbg1_on(void);
void nbg1_set_cram(int index, int r, int g, int b);
void nbg1_put_pixel(int x, int y, int color);

void vdp2_win0(int scr, int outside, int sx, int sy, int ex, int ey);

/*****************************************************************************/


void sci_init(void);
void sci_putc(int ch);
int sci_getc(int timeout);


/*****************************************************************************/

extern int to_stm32;
extern int gets_from_stm32;


extern void (*printk_putc)(int ch);
int printk(char *fmt, ...);
int snprintf(char *buf, int size, char *fmt, ...);
#define sprintf(buf, fmt, ...) snprintf(buf, 1024, fmt, __VA_ARGS__)


int strlen(char *s);
int strcmp(char *s1, char *s2);
int strncmp(char *s1, char *s2, int n);
char *strcpy(char *dst, char *src);
char *strncpy(char *dst, char *src, int n);
char *strchr(char *s1, int ch);
u32 strtoul(char *str, char **endptr, int requestedbase, int *ret);

void *memset(void *s, int v, int n);
void *memcpy(void *to, void *from, int n);
int memcmp(void *dst, void *src, int n);

int tiny_xmodem_recv(u8 *dest);

/*****************************************************************************/

void sci_shell(void);
int gets(char *buf, int len);
int str2hex(char *str, int *hex);
void dump(int argc, int *args, int width);
void mem_dump(char *str, void *addr, int size);

int read_file (char *name, int offset, int size, void *buf);
int write_file(char *name, int offset, int size, void *buf);

u32 BE32(void *ptr);
u32 LE32(void *ptr);

u32 get_build_date(void);

/*****************************************************************************/


#define ISR_GEN_INST    4
#define ISR_SLOT_INST   6
#define ISR_CPU_ADDR    9
#define ISR_DMA_ADDR    10
#define ISR_NMI         11
#define ISR_UBR         12

#define MASTER_CPU      0x00
#define SLAVE_CPU       0x80



typedef struct {
	u32     pr;
	u32     gbr;
	u32     vbr;
	u32     mach;
	u32     macl;
	u32     r15;
	u32     r14;
	u32     r13;
	u32     r12;
	u32     r11;
	u32     r10;
	u32     r9;
	u32     r8;
	u32     r7;
	u32     r6;
	u32     r5;
	u32     r4;
	u32     r3;
	u32     r2;
	u32     r1;
	u32     r0;
	u32     pc;
	u32     sr;
}REGS;


u32 crc32(u8 *buf, int len, u32 crc);

u32 get_sr(void);
void set_sr(u32 sr);
void set_imask(u32 imask);
void install_isr(int type);
void break_in_game(int break_pc, void *handle);
void break_in_game_next(int break_pc, void *handle);
void install_ubr_isr(void);
void set_break_pc(u32 addr, u32 mask);
void set_break_rw(u32 addr, u32 mask, int rw);

extern int game_break_pc;

#define BRK_READ  0x04
#define BRK_WRITE 0x08
#define BRK_RW    0x0c


/*****************************************************************************/


#define MENU_ITEMS    9

/* Main-menu tab visibility bits used by menu_set_tabs(). */
#define MENU_TAB_ALL        (1 << 0)
#define MENU_TAB_FAVORITES  (1 << 1)
#define MENU_TAB_RECENT     (1 << 2)
#define MENU_TAB_CATEGORIES (1 << 3)
#define MENU_TAB_DEFAULT    (MENU_TAB_ALL | MENU_TAB_FAVORITES | MENU_TAB_RECENT | MENU_TAB_CATEGORIES)
#define MENU_VIEW_CD        9

typedef struct menu_desc_t {
	int num;
	int current;
	char title[64];
	char tab[64];
	char subtitle[2][96];
	int text_lines;
	char *text[6];
	char pages[16];
	char items[MENU_ITEMS][96];
	u8 marks[MENU_ITEMS];
	int view; /* All, Favorites, Recent, Categories, boot log, or build info. */
	char *version;
	int (*handle)(int index);
}MENU_DESC;

#define MENU_EXIT     99
#define MENU_RESTART  98

void menu_init(void);
void add_menu_item(MENU_DESC *menu, char *item);
int menu_run(MENU_DESC *menu);

void menu_status(MENU_DESC *menu, char *string);
void menu_set_safe_area(int top, int bottom);
void menu_set_tabs(int mask, int disc_present);
int menu_visible_rows(MENU_DESC *menu);
void menu_modal(char **lines, int n);
void draw_menu_frame(MENU_DESC *menu);
void menu_update(MENU_DESC *menu, int new);
int menu_default(MENU_DESC *menu, int ctrl);


extern int lang_id;
void lang_init(void);
void lang_next(void);
char *TT(char *str);

/*****************************************************************************/
// game patch

extern int skip_patch;
extern int need_bup;

void patch_game(char *id);


/*****************************************************************************/

extern u32 debug_flag;

/*****************************************************************************/


void gif_timer(void);


/*****************************************************************************/

#endif

