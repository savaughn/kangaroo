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
#define UI_SETTING "/SAROO/ui.cfg"
#define SAVE_SD_DIR "/SAROO/SDSAVE"
#define SAVE_SYS_DIR "/SAROO/SYSAVE"
#define SV_SLOT 0x10000
#define SV_NSLOT 4096

static const char sv_magic[16] = "Saroo Save File";

int sv_on;
int sv_enabled;
int disc_packs_disabled;
/* UI settings are kept in one versioned four-byte file. Last-tab writes happen only
 * when the selected tab actually changes. */
u16 ui_config;
u8 ui_last_tab;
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

void ui_load_setting(void)
{
	FIL f;
	UINT n=0;
	u8 b[4];
	ui_config = 0x058f; /* all five tabs, fixed tab 0, both safe-area margins */
	ui_last_tab = 0;
	if(f_open(&f, UI_SETTING, FA_READ)==FR_OK){
		if(f_read(&f, b, sizeof(b), &n)==FR_OK && (n==3 || n==4)){
			ui_config = b[0] | ((u16)b[1]<<8);
			ui_last_tab = b[2];
			if(n==3){ /* Validate the old format before adding the new CD-visible bit. */
				if(!(ui_config&0x000f) || (ui_config&~0x03ff) || ui_last_tab>3)
					ui_config=0;
				else{
					ui_config |= 0x0400;
					/* Old top and bottom flags become one safe-area choice. */
					ui_config &= ~0x0180;
					if((b[0] | ((u16)b[1]<<8))&0x0180) ui_config |= 0x0180;
				}
			}else if(b[3]!=1 || ui_last_tab>4)
				ui_config=0;
			if(!(ui_config&0x040f) || (ui_config&~0x0fff)){
				ui_config = 0x058f;
				ui_last_tab = 0;
			}
		}
		f_close(&f);
	}
}

static int ui_save(void)
{
	FIL f;
	UINT n=0;
	u8 b[4] = {ui_config, ui_config>>8, ui_last_tab, 1};
	int r=f_open(&f, UI_SETTING, FA_WRITE|FA_CREATE_ALWAYS);
	if(r==FR_OK){
		r=f_write(&f,b,sizeof(b),&n);
		if(r==FR_OK && n!=sizeof(b)) r=FR_DISK_ERR;
		if(f_close(&f)!=FR_OK) r=FR_DISK_ERR;
	}
	return r==FR_OK? 0 : -3;
}

int ui_config_command(int arg)
{
	if(arg==0xffff) return ui_config;
	if(arg&~0x0fff || !(arg&0x040f)) return -2;
	if(arg==ui_config) return ui_config;
	fs_lock();
	u16 old=ui_config;
	ui_config=arg;
	int r=ui_save();
	if(r) ui_config=old;
	fs_unlock();
	return r? r : ui_config;
}

int ui_lasttab_command(int arg)
{
	if(arg==0xffff) return ui_last_tab;
	if(arg>4) return -2;
	if(arg==ui_last_tab) return ui_last_tab;
	fs_lock();
	u8 old=ui_last_tab;
	ui_last_tab=arg;
	int r=ui_save();
	if(r) ui_last_tab=old;
	fs_unlock();
	return r? r : ui_last_tab;
}

static void save_path(char *path, const char *dir, const char *id)
{
	strcpy(path,dir);
	strcat(path,"/");
	strcat(path,id);
}

static int save_flag(const char *dir, const char *id)
{
	char path[64];
	FILINFO fno;
	int n=strlen(id);
	if(!n || n>16 || !strcmp(id,".") || !strcmp(id,"..")) return 0;
	for(int i=0; id[i]; i++)
		if(id[i]=='/' || id[i]=='\\' || id[i]==':') return 0;
	save_path(path,dir,id);
	fs_lock();
	int found=f_stat(path, &fno)==FR_OK;
	fs_unlock();
	return found;
}

int game_save_override(const char *id)
{
	if(save_flag(SAVE_SD_DIR,id)) return 2;
	if(save_flag(SAVE_SYS_DIR,id)) return 1;
	return 0;
}

int game_save_effective(const char *id)
{
	int o=game_save_override(id);
	return o? o==2 : sv_enabled;
}

int game_save_set(const char *id, int mode)
{
	char path[64];
	FIL f;
	int r=FR_OK, old=game_save_override(id);
	if(mode<0 || mode>2 || !id[0] || strlen(id)>16 || !strcmp(id,".") || !strcmp(id,"..")) return -2;
	for(int i=0; id[i]; i++)
		if(id[i]=='/' || id[i]=='\\' || id[i]==':') return -2;
	if(old==mode) return 0;
	fs_lock();
	if(mode){
		const char *dir=mode==2? SAVE_SD_DIR : SAVE_SYS_DIR;
		int mr=f_mkdir(dir);
		if(mr!=FR_OK && mr!=FR_EXIST) r=mr;
		save_path(path,dir,id);
		if(r==FR_OK) r=f_open(&f,path,FA_WRITE|FA_CREATE_ALWAYS);
		if(r==FR_OK && f_close(&f)!=FR_OK) r=FR_DISK_ERR;
	}
	/* Create the replacement first; a card error must not erase the old choice. */
	if(r==FR_OK && old && (mode==0 || old!=mode)){
		save_path(path,old==2? SAVE_SD_DIR : SAVE_SYS_DIR,id);
		r=f_unlink(path); if(r==FR_NO_FILE) r=FR_OK;
	}
	fs_unlock();
	return r==FR_OK? 0 : -3;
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
