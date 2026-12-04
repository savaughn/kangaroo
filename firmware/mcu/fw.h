/*
 * Custom SAROO MCU firmware: shared definitions.
 *
 * Drivers (SD, UART, printk) come from SAROO's Firm_MCU; everything that
 * decides what the Saturn sees is in this directory.
 */
#ifndef _FW_H_
#define _FW_H_

#include "main.h"
#include "ff.h"

/******************************************************************************/
/* FPGA, MCU side (FMC bank 1) */

#define REG16(x)   (*(volatile unsigned short *)(x))
#define FPGA_BASE  0x60000000

#define ST_CTRL    REG16(FPGA_BASE + 0x04)
#define ST_STAT    REG16(FPGA_BASE + 0x06)
#define FIFO_DATA  REG16(FPGA_BASE + 0x08)
#define FIFO_STAT  REG16(FPGA_BASE + 0x0c)
#define FIFO_RCNT  REG16(FPGA_BASE + 0x0e)
#define SS_CMD     REG16(FPGA_BASE + 0x10)
#define SS_ARG     REG16(FPGA_BASE + 0x12)
#define SS_CTRL    REG16(FPGA_BASE + 0x14)
#define RESP1      REG16(FPGA_BASE + 0x20)  /* write: response, read: Saturn's CR1 */
#define RESP2      REG16(FPGA_BASE + 0x22)
#define RESP3      REG16(FPGA_BASE + 0x24)
#define RESP4      REG16(FPGA_BASE + 0x26)
#define HIRQ       REG16(FPGA_BASE + 0x28)  /* write: set bits */
#define HIRQ_CLR   REG16(FPGA_BASE + 0x2c)  /* write: clear bits */
#define MEM_STAT   REG16(FPGA_BASE + 0x2e)  /* A-bus late<<8 | forced refresh; 0xffff on stock */
#define BK_STAT    REG16(FPGA_BASE + 0x30)  /* bit 0: the Saturn wrote the backup card (sticky; write 1 clears); 0xffff on stock */
#define BK_CNT     REG16(FPGA_BASE + 0x32)  /* counts those writes, free running */

/* ST_CTRL / ST_STAT */
#define STIRQ_CDC     0x0001
#define STIRQ_CMD     0x0002
#define STIRQ_DAT     0x0004
#define FIFO_RESET    0x0100
#define FIFO_PUT      0x0200   /* Saturn writes, MCU reads */
#define STAT_IN_CMD   0x1000   /* Saturn wrote CR4 and has not read the response */

#define SS_CTRL_EN    0x8000   /* FPGA answers the CD-block registers */
#define SS_CTRL_BK    0x4000   /* backup cart on CS1; with cart mode 00 (CART_NONE) only */

/* Saturn cartridge SDRAM as the MCU sees it (Saturn: 0x22000000) */
#define SDRAM_BASE    0x61000000
#define FIRM_ADDR     (SDRAM_BASE + 0x000000)  /* ssfirm.bin, CS0 boot header */
#define LIST_ADDR     (SDRAM_BASE + 0x080000)  /* game list for the menu */
#define MSG_ADDR      (SDRAM_BASE + 0x0a0000)  /* Saturn -> MCU text */
#define INFO_ADDR     (SDRAM_BASE + 0x0a1000)  /* MCU -> Saturn info block */
#define TPICK_ADDR    (SDRAM_BASE + 0x0a2000)  /* MCU -> Saturn translation pack list (MC_TPICK_LIST), 0x1000 bytes */
#define PATH_ADDR     (SDRAM_BASE + 0x0c0000)  /* MCU-private image paths */
#define CLOG_ADDR     (SDRAM_BASE + 0x0b0000)  /* CD-block command log since the last boot */
#define CLOG_MAX      2300                     /* 28-byte entries after a 16-byte head */
#define CLOG_KEEP     500                      /* the first entries stay; the rest is a ring */
#define CLOG_ESIZE    28
#define BK_ADDR       (SDRAM_BASE + 0x100000) /* backup card, 512 KB: card byte k at +2k+1 (Saturn CS1 0x04000000, mirrored) */
#define SV_ADDR       (SDRAM_BASE + 0x200000) /* emulated system memory, 64 KB (Saturn 0x22200000) */
#define TRANS_ADDR    (SDRAM_BASE + 0x800000) /* Saturn CS0 0x02800000 */

/******************************************************************************/
/* Menu <-> MCU commands (SS_CMD) */

#define MC_PRINT      0x0101
#define MC_HELLO      0x0102
#define MC_LIST       0x0103
#define MC_MOUNT      0x0104
#define MC_BOOT       0x0105
#define MC_PACK       0x010c   /* load the mounted game's translation pack and arm the region patch now, with the menu still on screen; reply 0 */

#define BOOT_REAL_DISC 0x0001
#define BOOT_LOADER    0x0002   /* the menu boots the disc itself: no reset */
#define BOOT_CART      0x0004   /* boot the image through the cartridge: SYSRES, the header stays */
#define BOOT_AUTO      0x0008   /* an autostart boot (the menu got HELLO_AUTO): arms the /SAROO/autostart.try marker */
#define HELLO_COLD     0x0001   /* MC_HELLO reply: first since power-on */
#define HELLO_GAME     0x0002   /* MC_HELLO reply: a game is pending (reported once); bits 12-13 are its cart mode */
#define HELLO_BACKUP   0x0010   /* MC_HELLO reply with HELLO_GAME: set SS_CTRL_BK for the game */
#define HELLO_SAVEMEM  0x0020   /* MC_HELLO reply with HELLO_GAME: boot with emulated system memory (saturn/savemem.c) */
#define HELLO_AUTO     0x0008   /* MC_HELLO reply, cold hello only: boot the last game ([global] autostart = last, no marker left by a failed try) */
#define MOUNT_FAST     0x8000   /* MC_MOUNT: force fast timing */
#define MOUNT_CARTBOOT 0x4000   /* MC_MOUNT reply: this game may boot through the cartridge */
#define MOUNT_PACK     0x0800   /* MC_MOUNT reply: a pack file exists for this game (the check runs in MC_PACK) */
#define MOUNT_VERIFY   0x0100   /* MC_MOUNT reply: selected pack has not passed its cached verification */
#define MOUNT_BACKUP   0x0400   /* MC_MOUNT reply: the game gets the backup cart: the menu sets SS_CTRL_BK (cart bits are 0) */

#define LIST_MAX      512
#define LIST_NAME     128    /* bytes per entry in LIST_ADDR, NUL terminated */
#define LIST_META_ADDR (LIST_ADDR + 0x11000) /* favorites, then recent indices */
#define MC_FAVORITE   0x0106
#define MC_AREA       0x0107   /* arg: the console's SMPC area code */
#define MC_TRACE      0x0110   /* arg: a menu step, kept for the boot log */
#define MC_FPGA_CHECK  0x0108  /* size of /SAROO/update/SSMaster.rbf, or -1 */
#define MC_FPGA_UPDATE 0x0109  /* flash that file with SAROO's fpga_update() */
#define MC_LEDS       0x010a   /* arg: 1 lights the cart LEDs, 0 turns them off */
#define HELLO_LEDS_OFF 0x0004  /* MC_HELLO reply: the cart LEDs are off */
#define MC_DIAG       0x010b   /* the menu's drive diagnostics: NUL-terminated text at MSG_ADDR, appended to the boot log; reply: bytes appended, or -1 */
#define DIAG_MAX      4000     /* longest text MC_DIAG takes (MSG_ADDR has 4 KB) */
#define MC_TPICK_LIST 0x010d   /* arg: a game index. Lists the packs that match that game at TPICK_ADDR; reply 0, -1 unknown command (old MCU), -2 a pack or other game is mounted, -3 not a Saturn image, -4 bad index */
#define MC_TPICK_SET  0x010e   /* arg: game index | choice<<9 (0 Automatic, 1 None, 2+i pack i of the last list). Saves it in /SAROO/trans.txt; reply 0, -2 no list for that game, -3 write failed */
/* The TPICK_ADDR block (little-endian): */
#define TPK_COUNT      0x00    /* u8 packs listed, at most TP_MAX */
#define TPK_FLAGS      0x01    /* u8: bit 0 more matched than the cap */
#define TPK_CUR        0x02    /* u8 saved choice: 0 Automatic, 1 None, 2+i pack i */
#define TPK_STALE      0x03    /* u8 saved pack not listed: 1 gone, 2 present but not for this disc */
#define TPK_SAVES      0x04    /* u8 where saves go: 0 console memory, 1 SD card, 2 SD card not possible (ROM cart) */
#define TPK_SAVE_OVERRIDE 0x05 /* u8 per-game save override: 0 inherit global, 1 system memory, 2 SD card */
#define TPK_TRANS_OVERRIDE 0x06 /* u8 per-game translation override: 0 inherit, 1 enabled, 2 disabled */
#define TPK_ID         0x10    /* 16 bytes, product ID, NUL terminated */
#define TPK_VER        0x20    /* 8 bytes, version, NUL terminated */
#define TPK_PATH       0x40    /* 256 bytes, the image path */
#define TPK_PACKS      0x140   /* TP_MAX entries of 64 bytes: kind (1 adjacent, 2 legacy TRANS, 3 named SD-local), name, NUL */
#define MC_FW_CHECK   0x010f   /* validate the staged mcuapp.bin and ssfirm.bin and fill their INFO_FW_* fields; reply 0, -1 unknown command (old MCU) */
#define MC_FW_UPDATE  0x0111   /* arg: 1 mcuapp, 2 ssfirm. Replace /SAROO/<name>.bin with its staged file (firmware/FIRMWARE_UPDATE.md); reply 0, or -FW_ERR_*, -1 unknown command */
#define MC_MANAGER    0x0112   /* arg 0: is the card available (reply 0, -2 old bitstream). Arg 1: mount /SAROO/BACKUP/CONSOLE with no game; reply MOUNT_BACKUP, -2 old bitstream, -3 failed. The menu then hands over with no disc (mode 00 + bit 14); -1 unknown command (old MCU) */
/* 0x0113 was the per-game save toggle, superseded by MC_SYSTEM_SAVE. */
#define MC_SYSTEM_SAVE 0x0116  /* arg 0 console, 1 SD, 2 query; reply setting, -2 bad arg, -3 write failed */
#define MC_DISC_SAVE  0x0117   /* MSG_ADDR: 16 IP product/version bytes. Prepare physical-disc system memory; reply 1 SD, 0 console, -3 invalid ID or mount failed */
#define MC_DISC_PACKS 0x0118   /* arg 0 off, 1 on, 2 query; reply setting, -2 bad arg, -3 write failed; default on */
#define MC_SCREENSHOT 0x0119   /* arg 0: save the complete 8-bit BMP at SHOT_ADDR; reply 0 or negative */
#define SHOT_ADDR     (SDRAM_BASE + 0x300000) /* Saturn 0x22300000: complete 8-bit BMP */
#define MC_UI_CONFIG  0x011a   /* arg 0xffff query, else persistent config bits 0-11; bit10 CD visible, bit11 fixed CD default */
#define MC_GAME_SAVE  0x011b   /* arg game index | mode<<9 (0 inherit, 1 system, 2 SD, 3 query); reply override 0/1/2 or negative */
#define MC_UI_LASTTAB 0x011c   /* arg 0xffff query, else last tab 0-4 (4 CD); write only when changed */
#define MC_GAME_TRANS 0x011d   /* arg game index | mode<<9 (0 inherit, 1 enabled, 2 disabled, 3 query); reply override or negative */
#define SHOT_BYTES    (320*240)
#define SHOT_FILE_BYTES (54+1024+SHOT_BYTES)
#define MC_PACK_DISC  0x0115   /* the physical disc's 16 product and version bytes at MSG_ADDR; with argument 1 its IP CRC follows, 4 bytes low first, and must match too. Loads its pack's BLOB; reply 1 with the matching MTCH and ENTR at MSG_ADDR, 0 no pack, -1 unknown command (old MCU) */
#define MC_SV_FLUSH   0x0114   /* the Saturn changed the image at SV_ADDR: write it to the SD card; reply 0, -1 failed or none mounted */
#define FW_APP        1
#define FW_SS         2
#define FW_OK         0
#define FW_ERR_NONE   2        /* nothing staged */
#define FW_ERR_SIZE   3        /* size outside what the target can hold */
#define FW_ERR_HEAD   4        /* not an image of that kind (vector table, boot header) */
#define FW_ERR_READ   5        /* the staged file would not read */
#define FW_ERR_WRITE  6        /* the copy would not write; nothing replaced */
#define FW_ERR_VERIFY 7        /* the copy reads back differently; nothing replaced */
#define FW_ERR_RENAME 8        /* a rename failed; the old file was put back if it had moved */
#define FW_ERR_ARG    9
#define BOOTLOG_PATH  "/SAROO/fw_bootlog.txt"
#define BOOTLOG_HIST  "/SAROO/fw_bootlog_hist.txt"   /* BOOT_LOG builds */
#define AUTOSTART_PATH "/SAROO/autostart.try"

/* MC_HELLO and MC_FPGA_* refresh this block at INFO_ADDR (little-endian). */
#define INFO_DATE      0x00    /* u32 MCU build date */
#define INFO_FPGA_ID   0x04    /* u16 FPGA ID register, "SR" */
#define INFO_FPGA_VER  0x06    /* u16 FPGA version register */
#define INFO_STAGED    0x08    /* u32 staged .rbf size, 0xffffffff if none */
#define INFO_MCU_VER   0x10    /* 16 bytes, NUL terminated */
#define INFO_MCU_VER_LEN 16
#define FPGA_STAGED_PATH "/SAROO/update/SSMaster.rbf"
/* MC_HELLO and MC_FW_CHECK also fill these (an old MCU leaves them unwritten). */
#define INFO_FW_APP    0x20    /* u32 staged mcuapp.bin size, 0xffffffff if none */
#define INFO_FW_SS     0x24    /* u32 staged ssfirm.bin size, 0xffffffff if none */
#define INFO_FW_APP_ST 0x28    /* u16 FW_OK, or FW_ERR_* why the staged mcuapp.bin is refused */
#define INFO_FW_SS_ST  0x2a    /* u16 the same for ssfirm.bin */
#define RECENT_MAX    16
#define PATH_LEN      256

/******************************************************************************/
/* CD-block status codes and HIRQ bits */

#define ST_BUSY      0x00
#define ST_PAUSE     0x01
#define ST_STANDBY   0x02
#define ST_PLAY      0x03
#define ST_SEEK      0x04
#define ST_SCAN      0x05
#define ST_OPEN      0x06
#define ST_NODISC    0x07
#define ST_PERI      0x20
#define ST_TRNS      0x40
#define ST_WAIT      0x80
#define ST_REJECT    0xff

#define HIRQ_CMOK    0x0001
#define HIRQ_DRDY    0x0002
#define HIRQ_CSCT    0x0004
#define HIRQ_BFUL    0x0008
#define HIRQ_PEND    0x0010
#define HIRQ_DCHG    0x0020
#define HIRQ_ESEL    0x0040
#define HIRQ_EHST    0x0080
#define HIRQ_ECPY    0x0100
#define HIRQ_EFLS    0x0200
#define HIRQ_SCDQ    0x0400
#define HIRQ_MPED    0x0800

/******************************************************************************/
/* disc.c: the mounted image */

#define MAX_TRACKS   99

typedef struct {
	u32 fad;          /* INDEX 01 */
	u32 fad_pre;      /* first FAD that belongs to the track (pregap) */
	u32 store0;       /* first FAD stored in the file */
	u32 store_end;    /* FAD after the last stored sector */
	u32 foff;         /* byte offset of store0 in the file */
	u16 secsize;      /* 2048, 2336 or 2352 bytes per stored sector */
	u8  ctl;          /* 0x41 data, 0x01 audio */
	u8  audio;
	u8  file;         /* index into disc.files */
} TRACK;

typedef struct {
	int ntracks;
	u32 leadout;
	TRACK tr[MAX_TRACKS];
	int nfiles;
	char files[MAX_TRACKS][PATH_LEN];
	char id[17];      /* product ID from the IP header */
} DISC;

extern DISC disc;
extern int disc_ready;

int  disc_open(const char *path);
void disc_close(void);
int  disc_track_of(u32 fad);            /* 0-based, or -1 past the leadout */
int  disc_extend(u32 n);                /* pack XTND: append n sectors to track 1 */
u32  disc_extra_start(void);
u32  disc_extra_count(void);
int  disc_read(u32 fad, u8 *raw);       /* fills a 2352-byte raw sector, returns 0 */
void disc_build_toc(u8 *toc);           /* 408 bytes, big-endian words */
extern int console_area;                /* SMPC area code, 0 if unknown */
void disc_region_arm(void);             /* after trans_load: region-free IP */

/* Translation packs. A failed load leaves the disc path untouched. */
#define TP_MAX   16     /* packs the picker lists */
#define TP_ADJ   1      /* TPACK kind: the pack next to the image */
#define TP_FILE  2      /* the file in /SAROO/TRANS */
#define TP_SD    3      /* a named pack in the image's directory */
typedef struct { u8 kind; char name[63]; } TPACK;
typedef struct {
	int n, capped, cur;  /* cur: 0 Automatic, 1 None, 2+i pack i */
	int stale;           /* saved pack: 1 gone (Automatic applies), 2 present but not for this disc */
	char id[11], ver[7];
	TPACK pack[TP_MAX];
} TPICK;
int  trans_pick_list(const char *image_path, TPICK *t);
int  trans_pick_save(const char *image_path, const TPICK *t, int choice);
int  trans_override_get(const char *image_path);
int  trans_override_set(const char *image_path, int mode);
void trans_reset(void);
int  trans_load(const char *image_path);
int  trans_needs_verify(const char *image_path);
int  trans_load_file(const char *pack_path);
int  trans_load_disc(const char *image, const u8 *id, int len);
int  trans_pack_exists(const char *image_path);
int  trans_replaced(void);
void trans_patch_sector(u32 fad, u8 *raw);
void trans_cue_play(u32 fad);

/******************************************************************************/
/* cdb.c: buffers, selectors, commands, data transfer */

#define MAX_BLOCKS     200
#define MAX_SELECTORS  24
#define MAX_FILES      256

typedef struct BLOCK_T {
	struct BLOCK_T *next;
	u8  *data;        /* 2352 raw bytes */
	u32 fad;
	short size;        /* bytes the Saturn gets for this sector; -1 = free */
	u16 off;          /* where those bytes start in data */
	u8  fn, cn, sm, ci;
} BLOCK;

int  cdb_filter_sector(u32 fad, u8 *raw, int audio);  /* 0 stored, 1 dropped, 2 full */
int  cdb_free_blocks(void);
void cdb_init(void);
void cdb_command(void);
void cdb_trans_irq(void);
int  cdb_dat_on(void);
void cdb_power_on(void);
void cdb_dir_done(void);
void cdb_auth_done(void);
void cdb_periodic(void);
void cdb_report_disc_change(void);
void cdb_log_reset(void);
void cdb_log_save(const char *path);
void cdb_event(int code, int a, int b, int c);
void cdb_log_state(void);

/******************************************************************************/
/* drive.c: the timed drive model */

#define PLAY_SECTOR  1
#define PLAY_FILE    2
#define PLAY_DIR     3

typedef struct {
	volatile u8 status;
	volatile u32 fad;          /* reported position */
	u8  repcnt;
	u8  flags;                 /* reported "CD-ROM" flag nibble */
	u8  speed;                 /* 1 or 2 */
	u8  fast;                  /* no seek or sector timing */
	u8  auth;                  /* authenticating: position reads ffff */
	u8  stopped;               /* disc stopped (seek to 0): position reads ffff */
} DRIVE_REPORT;

extern DRIVE_REPORT drv;

void drive_init(void);
void drive_play(u32 start, u32 end, int max_repeat, int kind, int move);
void drive_seek(u32 fad);
void drive_pause(void);
void drive_stop_all(void);
void drive_halt(void);
int  drive_kind(void);
int  drive_streaming(void);             /* data sectors are being read: the SD card is busy */
int  drive_dstate(void);
int  drive_status(void);
void drive_wake(void);
void drive_set_fast(int fast);
void drive_set_speed(int speed);
void drive_disc_changed(void);
void drive_scan(int dir);
void drive_auth(void);

/******************************************************************************/
/* audio.c: CDDA out of I2S, with the position that is actually playing */

void audio_init(void (*notify)(void));
int  audio_push(u8 *data, u32 fad);    /* -1 when the ring is full */
void audio_end_marker(void);
void audio_stop(void);
int  audio_queued(void);
int  audio_playing(u32 *fad);          /* 1 while a real sector is playing */
int  audio_drained(void);

/******************************************************************************/
/* main.c */

u32  now_us(void);
void sleep_us(u32 us);
void fs_lock(void);
void fs_unlock(void);
void header_restore_hint(u32 fad);
extern int cfg_fast;
extern int log_level;

/******************************************************************************/
/* backup.c: the emulated backup cartridge (firmware/fpga/SAVES.md) */

extern int bk_on;                       /* the mounted game has the card */
int  bk_supported(void);                /* the bitstream has the backup window */
int  bk_mount(const char *id);          /* format the card and load /SAROO/BACKUP/<id>; -1 if not mounted */
void bk_flush(void);                    /* write changed saves back now */
void bk_off(void);                      /* last flush, then take the card off */
extern int sv_on;                       /* the mounted game has emulated system memory */
extern int sv_enabled;                 /* global system-memory destination: 0 console, 1 SD */
void sv_load_setting(void);
int  system_setting(int mode, int disc);
void ui_load_setting(void);
int  ui_config_command(int arg);
int  ui_lasttab_command(int arg);
int  game_save_override(const char *id);
int  game_save_set(const char *id, int mode);
int  game_save_effective(const char *id);
extern int disc_packs_disabled;
int  sv_mount(const char *id);          /* load its slot of SS_SAVE.BIN to SV_ADDR */
int  sv_flush(void);
void bk_poll(void);                     /* main loop: flush when writes have settled */

/******************************************************************************/
/* fwupdate.c: replace mcuapp.bin and ssfirm.bin from /SAROO/update */

u32  fw_crc32(u32 c, const u8 *p, int n);   /* reflected CRC-32, start with 0xffffffff, no final xor */
int  fw_check(int which, u32 *size);   /* FW_OK or FW_ERR_*; size is the staged file's, if any */
int  fw_update(int which);             /* 0, or -FW_ERR_*; takes the file system lock */
void fw_recover(void);                 /* start-up: put back ssfirm.bin after a cut mid-update */

#define LOG(lvl, ...)  do{ if(log_level>=(lvl)) printk(__VA_ARGS__); }while(0)

#endif
