/*
 * Replace /SAROO/mcuapp.bin and /SAROO/ssfirm.bin from /SAROO/update.
 *
 * The cart's bootloader copies mcuapp.bin from the SD card into ITCM on every
 * power-on, and main.c reads ssfirm.bin into the cart SDRAM the same way, so
 * an update is a file replace. Nothing here touches the MCU's flash. See
 * firmware/FIRMWARE_UPDATE.md for the evidence and the power-loss argument.
 *
 * The order is: validate the staged file; copy it to <name>.new and read it
 * back; rename <name>.bin to <name>.bak (FatFs f_rename will not replace);
 * rename <name>.new to <name>.bin; delete the staged file. Until the first
 * rename nothing the cart boots from has changed. Between the two renames
 * there is no <name>.bin. fw_recover() repairs that for ssfirm at the next
 * start-up; for mcuapp the bootloader finds no file and the cart can't start,
 * so that one window needs the card in a PC (FIRMWARE_UPDATE.md).
 */
#include "fw.h"

#define APP_PATH   "/SAROO/mcuapp.bin"
#define APP_NEW    "/SAROO/mcuapp.new"
#define APP_BAK    "/SAROO/mcuapp.bak"
#define APP_STAGED "/SAROO/update/mcuapp.bin"
#define SS_PATH    "/SAROO/ssfirm.bin"
#define SS_NEW     "/SAROO/ssfirm.new"
#define SS_BAK     "/SAROO/ssfirm.bak"
#define SS_STAGED  "/SAROO/update/ssfirm.bin"

/* mcu-gcc/app.ld: mcuapp.bin (code, then .data's load image) must fit the
 * 64 KB ITCM, and the bootloader loads MSP from word 0 and jumps to word 1.
 * The vector table is 166 entries (vectors.c); code starts after it. */
#define APP_MAX     0x10000
#define APP_MIN     0x400
#define APP_VECTORS 166
#define DTCM_BASE   0x20000000u
#define DTCM_END    0x20020000u

/* ssfirm.bin sits at the cart SDRAM's start; LIST_ADDR (0x80000) follows it.
 * The IP size field is at 0xe0 (sysid.S); the BIOS wants the hardware ID first. */
#define SS_MAX      0x80000
#define SS_MIN      0x4000
#define SS_IPSIZE   0xe0

static u8 buf[2048];

static const u32 crc_tab[16] = {
	0x00000000, 0x1db71064, 0x3b6e20c8, 0x26d930ac, 0x76dc4190, 0x6b6b51f4,
	0x4db26158, 0x5005713c, 0xedb88320, 0xf00f9344, 0xd6d6a3e8, 0xcb61b38c,
	0x9b64c2b0, 0x86d3d2d4, 0xa00ae278, 0xbdbdf21c };

u32 fw_crc32(u32 c, const u8 *p, int n)
{
	while(n--){
		c ^= *p++;
		c = (c>>4) ^ crc_tab[c&15];
		c = (c>>4) ^ crc_tab[c&15];
	}
	return c;
}

static u32 le32(const u8 *p)
{
	return p[0] | p[1]<<8 | p[2]<<16 | (u32)p[3]<<24;
}

static u32 be32(const u8 *p)
{
	return p[3] | p[2]<<8 | p[1]<<16 | (u32)p[0]<<24;
}

/* The header of an mcuapp image: SP in DTCM, and every vector either empty or
 * a Thumb address inside the image and past the table. */
static int app_head_ok(const u8 *h, u32 size)
{
	u32 sp = le32(h);
	int i;

	if(sp<=DTCM_BASE || sp>DTCM_END || (sp&3))
		return 0;
	for(i=1; i<APP_VECTORS; i++){
		u32 v = le32(h+i*4);
		if(i==1 && !v)
			return 0;
		if(!v)
			continue;
		if(!(v&1) || (v&~1u)<APP_VECTORS*4 || (v&~1u)>=size)
			return 0;
	}
	return 1;
}

static int ss_head_ok(const u8 *h, u32 size)
{
	static const char id[16] = "SEGA SEGASATURN ";
	u32 ip = be32(h+SS_IPSIZE);
	int i;

	for(i=0; i<16; i++)
		if(h[i]!=(u8)id[i])
			return 0;
	return ip>=0x100 && ip<=size;
}

/* Checks one staged file. The caller holds the file system lock. */
static int check_locked(int which, u32 *size)
{
	FIL fp;
	UINT rd = 0;
	u32 sz, hl;
	int r;

	if(f_open(&fp, which==FW_APP? APP_STAGED : SS_STAGED, FA_READ)!=FR_OK)
		return FW_ERR_NONE;
	sz = f_size(&fp);
	*size = sz;
	if(which==FW_APP? (sz<APP_MIN || sz>APP_MAX) : (sz<SS_MIN || sz>SS_MAX)){
		f_close(&fp);
		return FW_ERR_SIZE;
	}
	hl = which==FW_APP? APP_VECTORS*4 : SS_IPSIZE+4;
	r = FW_OK;
	if(f_read(&fp, buf, hl, &rd)!=FR_OK || rd!=hl)
		r = FW_ERR_READ;
	else if(!(which==FW_APP? app_head_ok(buf, sz) : ss_head_ok(buf, sz)))
		r = FW_ERR_HEAD;
	f_close(&fp);
	return r;
}

int fw_check(int which, u32 *size)
{
	int r;

	*size = 0xffffffff;
	if(which!=FW_APP && which!=FW_SS)
		return FW_ERR_ARG;
	fs_lock();
	r = check_locked(which, size);
	fs_unlock();
	if(r==FW_ERR_NONE)
		*size = 0xffffffff;
	return r;
}

/* Copies src to dst and reads dst back against the CRC of what was read from
 * src. On any failure dst is deleted. */
static int copy_verify(const char *src, const char *dst, u32 size)
{
	FIL in, out;
	UINT n, w;
	u32 left, c = 0xffffffff, c2 = 0xffffffff;
	int r = FW_ERR_READ;

	if(f_open(&in, src, FA_READ)!=FR_OK)
		return FW_ERR_READ;
	if(f_open(&out, dst, FA_WRITE|FA_CREATE_ALWAYS)!=FR_OK){
		f_close(&in);
		return FW_ERR_WRITE;
	}
	for(left=size; left; left-=n){
		UINT want = left>sizeof(buf)? sizeof(buf) : left;
		if(f_read(&in, buf, want, &n)!=FR_OK || n!=want){
			r = FW_ERR_READ;
			goto fail;
		}
		c = fw_crc32(c, buf, n);
		if(f_write(&out, buf, n, &w)!=FR_OK || w!=n){
			r = FW_ERR_WRITE;
			goto fail;
		}
	}
	f_close(&in);
	if(f_close(&out)!=FR_OK){
		f_unlink(dst);
		return FW_ERR_WRITE;
	}
	if(f_open(&out, dst, FA_READ)!=FR_OK){
		f_unlink(dst);
		return FW_ERR_VERIFY;
	}
	r = f_size(&out)==size? FW_OK : FW_ERR_VERIFY;
	for(left=size; r==FW_OK && left; left-=n){
		UINT want = left>sizeof(buf)? sizeof(buf) : left;
		if(f_read(&out, buf, want, &n)!=FR_OK || n!=want){
			r = FW_ERR_VERIFY;
			break;
		}
		c2 = fw_crc32(c2, buf, n);
	}
	f_close(&out);
	if(r==FW_OK && c!=c2)
		r = FW_ERR_VERIFY;
	if(r)
		f_unlink(dst);
	return r;
fail:
	f_close(&in);
	f_close(&out);
	f_unlink(dst);
	return r;
}

int fw_update(int which)
{
	const char *path, *nw, *bak, *staged;
	FILINFO fno;
	u32 size;
	int r, had;

	if(which==FW_APP){
		path = APP_PATH; nw = APP_NEW; bak = APP_BAK; staged = APP_STAGED;
	}else if(which==FW_SS){
		path = SS_PATH; nw = SS_NEW; bak = SS_BAK; staged = SS_STAGED;
	}else
		return -FW_ERR_ARG;

	fs_lock();
	r = check_locked(which, &size);
	if(r){
		printk("fw: %s refused (%d)\n", staged, r);
		goto out;
	}
	r = copy_verify(staged, nw, size);
	if(r){
		printk("fw: copy to %s failed (%d), nothing replaced\n", nw, r);
		goto out;
	}
	had = f_stat(path, &fno)==FR_OK;
	if(had){
		f_unlink(bak);
		if(f_rename(path, bak)!=FR_OK){
			f_unlink(nw);
			r = FW_ERR_RENAME;
			printk("fw: %s -> %s failed, nothing replaced\n", path, bak);
			goto out;
		}
	}
	/* From here to the next rename there is no file under the real name. */
	if(f_rename(nw, path)!=FR_OK){
		r = FW_ERR_RENAME;
		if(had && f_rename(bak, path)!=FR_OK)
			printk("fw: PUT BACK FAILED: %s must be renamed to %s\n", bak, path);
		else
			f_unlink(nw);
		printk("fw: %s -> %s failed\n", nw, path);
		goto out;
	}
	if(f_unlink(staged)!=FR_OK)
		printk("fw: %s not removed\n", staged);
	printk("fw: %s replaced, %u bytes (old one kept as %s)\n", path, size, bak);
out:
	fs_unlock();
	return r? -r : 0;
}

/* ssfirm.bin missing at start-up can only be the window above (or a user's
 * delete): <name>.new is complete then, since it is only renamed after its
 * read-back, and <name>.bak is the old file. */
void fw_recover(void)
{
	FILINFO fno;

	fs_lock();
	if(f_stat(SS_PATH, &fno)!=FR_OK){
		if(f_rename(SS_NEW, SS_PATH)==FR_OK)
			printk("fw: ssfirm.bin was missing, %s put in place\n", SS_NEW);
		else if(f_rename(SS_BAK, SS_PATH)==FR_OK)
			printk("fw: ssfirm.bin was missing, %s put back\n", SS_BAK);
	}
	fs_unlock();
}
