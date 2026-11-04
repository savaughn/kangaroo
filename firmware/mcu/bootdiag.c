/*
 * Read-only bring-up diagnostics, in a debug build only (BOOT_DIAG; see the
 * Makefile's diag target). Writes /SAROO/diag_boot.txt: which bitstream runs,
 * what the FPGA's flash holds, whether ssfirm.bin reached SDRAM intact, and an
 * SDRAM test. The flash is only read: no write-enable command is ever sent.
 */
#include <string.h>
#include "main.h"
#include "ff.h"
#include "fw.h"

#ifdef BOOT_DIAG

#define DIAG_FILE  "/SAROO/diag_boot.txt"
#define DIAG_BUF   ((u8 *)0x24075000)   /* AXI SRAM, reachable by SD DMA; unused until a disc opens */
#define DIAG_CHUNK 4096
#define TEST_ADDR  ((volatile u16 *)(SDRAM_BASE + 0x200000))
#define TEST_WORDS 0x80000
#define MAX_SHOWN  12

int  fspi_init(void);
void fspi_setcs(int val);
void fspi_delay(void);
int  fspi_trans(int byte);
int  epcs_readid(void);

void diag_note(const char *line)
{
	FIL fp;
	UINT wr;

	if(f_open(&fp, DIAG_FILE, FA_WRITE|FA_OPEN_APPEND)==FR_OK){
		f_write(&fp, line, strlen(line), &wr);
		f_close(&fp);
	}
}

static u8 rev8(u8 b)
{
	return __RBIT(b)>>24;
}

/* Compares the flash with one bitstream file; fpga_update stores each byte
 * bit-reversed, from flash address 0. */
static void flash_compare(const char *path)
{
	static char line[96];
	FIL fp;
	UINT rd;
	u32 off = 0, wrong = 0, first = 0;

	if(f_open(&fp, path, FA_READ)!=FR_OK){
		sprintk(line, "flash vs %s: no file\n", path);
		diag_note(line);
		return;
	}
	fspi_init();
	fspi_setcs(0);
	fspi_delay();
	fspi_trans(0x03);
	fspi_trans(0);
	fspi_trans(0);
	fspi_trans(0);
	while(f_read(&fp, DIAG_BUF, DIAG_CHUNK, &rd)==FR_OK && rd){
		for(UINT i=0; i<rd; i++){
			if((u8)fspi_trans(0)!=rev8(DIAG_BUF[i])){
				if(!wrong)
					first = off+i;
				wrong++;
			}
		}
		off += rd;
	}
	fspi_setcs(1);
	fspi_delay();
	f_close(&fp);
	sprintk(line, "flash vs %s: %d bytes, %d differ, first at %x\n", path, off, wrong, first);
	diag_note(line);
}

/* Two passes, to tell a byte stored wrong (same in both) from a bad read. */
static void firm_compare(void)
{
	static char line[96];
	volatile u8 *m = (volatile u8 *)FIRM_ADDR;

	for(int pass=0; pass<2; pass++){
		FIL fp;
		UINT rd;
		u32 off = 0, wrong = 0;
		if(f_open(&fp, "/SAROO/ssfirm.bin", FA_READ)!=FR_OK)
			return;
		while(f_read(&fp, DIAG_BUF, DIAG_CHUNK, &rd)==FR_OK && rd){
			for(UINT i=0; i<rd; i++){
				u8 got = m[off+i];
				if(got!=DIAG_BUF[i]){
					if(wrong<MAX_SHOWN){
						sprintk(line, "  ssfirm %x: file %02x sdram %02x\n", off+i, DIAG_BUF[i], got);
						diag_note(line);
					}
					wrong++;
				}
			}
			off += rd;
		}
		f_close(&fp);
		sprintk(line, "ssfirm in sdram, pass %d: %d bytes, %d differ\n", pass, off, wrong);
		diag_note(line);
	}
}

static u16 pattern(u32 i, u16 flip)
{
	return (u16)(i*0x9e37u) ^ (u16)(i>>7) ^ flip;
}

static void sdram_test(u16 flip)
{
	static char line[96];
	volatile u16 *m = TEST_ADDR;
	u32 i, wrong = 0, flaky = 0;

	for(i=0; i<TEST_WORDS; i++)
		m[i] = pattern(i, flip);
	for(i=0; i<TEST_WORDS; i++){
		u16 want = pattern(i, flip);
		u16 r1 = m[i];
		if(r1!=want){
			u16 r2 = m[i];
			if(r2==want)
				flaky++;
			else
				wrong++;
			if(wrong+flaky<=MAX_SHOWN){
				sprintk(line, "  sdram %x: want %04x read %04x then %04x\n", 0x200000+i*2, want, r1, r2);
				diag_note(line);
			}
		}
	}
	sprintk(line, "sdram test flip %04x: %d words, %d wrong twice, %d wrong once\n", flip, TEST_WORDS, wrong, flaky);
	diag_note(line);
}

void boot_diag(void)
{
	static char line[96];

	f_unlink(DIAG_FILE);
	sprintk(line, "boot_diag: reg30 %04x reg2e %04x flash id %04x\n",
		REG16(FPGA_BASE+0x30), REG16(FPGA_BASE+0x2e), epcs_readid());
	diag_note(line);
	flash_compare("/SAROO/diag/old.rbf");
	flash_compare("/SAROO/diag/new.rbf");
	firm_compare();
	sdram_test(0);
	sdram_test(0xffff);
	diag_note("boot_diag: done\n");
}

#endif

/*
 * Recovery build (BOOT_RECOVER): writes /SAROO/recover/SSMaster.rbf to the
 * FPGA's flash at power-on, with no menu and no SDRAM. Each attempt is read
 * back in full; the file is renamed only after a clean read-back, so it can't
 * run twice. Log: /SAROO/recover/log.txt.
 */
#ifdef BOOT_RECOVER

#define RC_FILE   "/SAROO/recover/SSMaster.rbf"
#define RC_DONE   "/SAROO/recover/SSMaster.done"
#define RC_LOG    "/SAROO/recover/log.txt"
#define RC_TRIES  3

int  fspi_init(void);
void fspi_setcs(int val);
void fspi_delay(void);
int  fspi_trans(int byte);
int  epcs_readid(void);
int  epcs_status(void);
void epcs_wstat(int val);
void epcs_sector_erase(int addr);
void epcs_page_write(int addr, u8 *buf, int size);

static u8 rc_page[256];

static void rc_note(const char *line)
{
	FIL fp;
	UINT wr;

	if(f_open(&fp, RC_LOG, FA_WRITE|FA_OPEN_APPEND)==FR_OK){
		f_write(&fp, line, strlen(line), &wr);
		f_close(&fp);
	}
}

static u8 rc_rev(u8 b)
{
	return __RBIT(b)>>24;
}

/* Bytes in the flash that differ from the file. */
static u32 rc_verify(FIL *fp)
{
	UINT rd;
	u32 wrong = 0;

	f_lseek(fp, 0);
	fspi_init();
	fspi_setcs(0);
	fspi_delay();
	fspi_trans(0x03);
	fspi_trans(0);
	fspi_trans(0);
	fspi_trans(0);
	while(f_read(fp, rc_page, 256, &rd)==FR_OK && rd){
		for(UINT i=0; i<rd; i++)
			if((u8)fspi_trans(0)!=rc_rev(rc_page[i]))
				wrong++;
	}
	fspi_setcs(1);
	fspi_delay();
	return wrong;
}

static void rc_write(FIL *fp, u32 size, int fid)
{
	UINT rd;

	f_lseek(fp, 0);
	if(fid==0xbf8e)
		epcs_wstat(0);   /* SST25VF080: write-protected from power-on */
	for(u32 addr=0; addr<size; addr+=4096)
		epcs_sector_erase(addr);
	for(u32 addr=0; addr<size; addr+=256){
		memset(rc_page, 0xff, 256);
		if(f_read(fp, rc_page, 256, &rd)!=FR_OK)
			return;
		for(int i=0; i<256; i++)
			rc_page[i] = rc_rev(rc_page[i]);
		if(fid==0xbf8e){
			/* SST25VF080: one byte per program command */
			for(int i=0; i<256; i++)
				epcs_page_write(addr+i, rc_page+i, 1);
		}else
			epcs_page_write(addr, rc_page, 256);
	}
}

void fpga_recover(void)
{
	static char line[96];
	FIL fp;

	if(f_open(&fp, RC_FILE, FA_READ)!=FR_OK)
		return;
	u32 size = f_size(&fp);
	int fid = epcs_readid();
	sprintk(line, "recover: %d bytes, flash id %04x, status %02x\n", size, fid, epcs_status());
	rc_note(line);
	/* Refuse a flash we don't know how to drive, and an implausible file. */
	if(fid!=0xbf8e || size<0x10000 || size>0x40000){
		rc_note("recover: refused, nothing written\n");
		f_close(&fp);
		return;
	}
	u32 wrong = rc_verify(&fp);
	sprintk(line, "recover: before writing, %d bytes differ\n", wrong);
	rc_note(line);
	for(int t=0; wrong && t<RC_TRIES; t++){
		rc_write(&fp, size, fid);
		wrong = rc_verify(&fp);
		sprintk(line, "recover: attempt %d, %d bytes differ\n", t+1, wrong);
		rc_note(line);
	}
	f_close(&fp);
	if(wrong){
		rc_note("recover: FAILED, do not power off without JTAG ready\n");
		return;
	}
	f_rename(RC_FILE, RC_DONE);
	rc_note("recover: OK, flash matches the file. Power cycle.\n");
}

#endif
