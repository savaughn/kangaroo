/*
 * Emulated system memory: the MCU's side of saturn/savemem.c. With the global
 * system-memory setting on SD, a game gets its slot of /SAROO/SS_SAVE.BIN in cart
 * SDRAM at SV_ADDR, and the Saturn asks for it to be written back after each change.
 *
 * SS_SAVE.BIN is SAROO's file, unchanged, so saves made with stock SAROO are found:
 * slot 0 holds the magic and then a 16-byte product ID per slot (the slot's number is
 * its place in that list, matched on 8 bytes), and each slot is 64 KB. A flush rewrites
 * the game's slot in place: a power cut during one can damage that game's slot only.
 */
#include "fw.h"

#define SV_FILE "/SAROO/SS_SAVE.BIN"
#define SV_SETTING "/SAROO/sdsave.on"
#define DISC_PACKS_OFF "/SAROO/discpack.off"
#define SV_SLOT 0x10000
#define SV_NSLOT 4096

static const char sv_magic[16] = "Saroo Save File";

int sv_on;
int sv_enabled;
int disc_packs_disabled;
static u32 sv_pos;
static FIL fp;

static void sv_clear(void)
{
	for(u32 i=0; i<SV_SLOT; i+=4)
		*(volatile u32 *)(SV_ADDR+i) = 0;
}

void sv_load_setting(void)
{
	sv_enabled = f_stat(SV_SETTING, NULL)==FR_OK;
	disc_packs_disabled = f_stat(DISC_PACKS_OFF, NULL)==FR_OK;
}

int system_setting(int mode, int disc)
{
	const char *path = disc? DISC_PACKS_OFF : SV_SETTING;
	int *setting = disc? &disc_packs_disabled : &sv_enabled;
	int r, flag = mode ^ disc;
	if(mode==2) return *setting ^ disc;
	if(mode!=0 && mode!=1) return -2;
	fs_lock();
	if(flag){
		r = f_open(&fp, path, FA_WRITE|FA_CREATE_ALWAYS);
		if(r==FR_OK) r = f_close(&fp);
	}else{
		r = f_unlink(path);
		if(r==FR_NO_FILE) r = FR_OK;
	}
	fs_unlock();
	if(r!=FR_OK) return -3;
	*setting = flag;
	return mode;
}

/* Finds or makes the slot and loads it. The Saturn formats a slot with no image in it. */
static int sv_open_slot(const char *id)
{
	char key[16], ent[16];
	UINT n;
	u32 i;

	memset(key, ' ', sizeof(key));
	memcpy(key, id, strlen(id));

	int r = f_open(&fp, SV_FILE, FA_READ|FA_WRITE);
	if(r==FR_NO_FILE){
		if(f_open(&fp, SV_FILE, FA_READ|FA_WRITE|FA_CREATE_NEW)!=FR_OK)
			return -1;
		sv_clear();
		for(i=0; i<16; i++)
			*(volatile u8 *)(SV_ADDR+i) = sv_magic[i];
		if(f_write(&fp, (void *)SV_ADDR, SV_SLOT, &n)!=FR_OK || n!=SV_SLOT)
			return -1;
	}else if(r!=FR_OK)
		return -1;

	if(f_lseek(&fp, 0)!=FR_OK || f_read(&fp, ent, 16, &n)!=FR_OK || n!=16 || memcmp(ent, sv_magic, 16))
		return -1;

	for(i=1; i<SV_NSLOT; i++){
		if(f_lseek(&fp, i*16)!=FR_OK || f_read(&fp, ent, 16, &n)!=FR_OK || n!=16)
			return -1;
		if(!ent[0] && !ent[1] && !ent[2] && !ent[3])
			break;
		if(!memcmp(ent, key, 8))
			break;
	}
	if(i==SV_NSLOT)
		return -1;
	sv_pos = i*SV_SLOT;

	if(ent[0] || ent[1] || ent[2] || ent[3]){
		sv_clear();
		if(f_lseek(&fp, sv_pos)!=FR_OK || f_read(&fp, (void *)SV_ADDR, SV_SLOT, &n)!=FR_OK)
			return -1;
		return 0;
	}

	/* New: the empty slot goes in first, so a list entry always has its slot. */
	sv_clear();
	if(f_lseek(&fp, sv_pos)!=FR_OK || f_write(&fp, (void *)SV_ADDR, SV_SLOT, &n)!=FR_OK || n!=SV_SLOT)
		return -1;
	if(f_lseek(&fp, i*16)!=FR_OK || f_write(&fp, key, 16, &n)!=FR_OK || n!=16)
		return -1;
	return 0;
}

int sv_mount(const char *id)
{
	sv_on = 0;
	fs_lock();
	int r = sv_open_slot(id);
	f_close(&fp);
	fs_unlock();
	sv_on = !r;
	if(r) printk("save failed %s\n", id);
	return r;
}

int sv_flush(void)
{
	UINT n = 0;
	int r = -1;

	if(!sv_on)
		return -1;
	fs_lock();
	if(f_open(&fp, SV_FILE, FA_WRITE)==FR_OK){
		if(f_lseek(&fp, sv_pos)==FR_OK && f_write(&fp, (void *)SV_ADDR, SV_SLOT, &n)==FR_OK && n==SV_SLOT)
			r = 0;
		if(f_close(&fp)!=FR_OK)
			r = -1;
	}
	fs_unlock();
	if(r)
		printk("save flush failed\n");
	return r;
}
