/* Image translation pack loader. All integers in the container are LE;
 * BLOB bytes are already SH-2 ready. No pack state is exposed until every
 * identity and original-byte check has passed. */
#include "fw.h"

#define PACK_MAX 0x800000u
#define SECTION_MAX 16
#define RUN_MAX 512
#define PACK_CLMT 128
#define VERIFY_DIR "/SAROO/trans-verified"
#define VERIFY_MAGIC 0x31565254u
typedef struct { u32 magic, key, size, date_time, checksum, record_crc; } VERIFY_REC;
static int verify_record(const char *path, const FILINFO *info, int write, u32 *checksum);

typedef struct { u32 off, len; } SECTION;
static SECTION mtch, blob, entr, cues, filesec, discsec, xtndsec, varssec, vmapsec;
static int active;
/* Stays open while a pack with replacement sectors is active. */
static FIL pack_fp;
static int pack_open;
static DWORD pack_clmt[PACK_CLMT];
static u32 pack_version, file_count;
/* The run table's offset in FMAP, and the VARS record in use (0 without VARS). */
static u32 run_tab, variant;
/* FAD order. FILE records become one-sector runs, FMAP records map directly. */
static u32 run_count, sector_total;
static struct { u32 fad, count, data_off; } run_map[RUN_MAX];
static u8 replacement[2048];
static u32 cue_offset, cue_count;
static struct { u32 start, end, id; } cue_map[64];
static u32 entry_fad, entry_addr;
static u16 entry_off;
static u8 original[12];
static u8 sector[2352];
static void cue_word(u32 off, u32 v);
static void blob_word(u32 off, u32 v);

static u16 le16(const u8 *p) { return (u16)p[0] | ((u16)p[1]<<8); }
static u32 le32(const u8 *p) { return (u32)le16(p) | ((u32)le16(p+2)<<16); }

static int read_at(FIL *fp, u32 off, void *dst, u32 len)
{
	UINT rd = 0;
	int ok;
	fs_lock();
	ok = f_lseek(fp, off)==FR_OK && f_read(fp, dst, len, &rd)==FR_OK && rd==len;
	fs_unlock();
	return ok;
}

static u32 crc_part(u32 crc, const u8 *p, u32 len)
{
	static const u32 nib[16] = {
		0x00000000, 0x1db71064, 0x3b6e20c8, 0x26d930ac,
		0x76dc4190, 0x6b6b51f4, 0x4db26158, 0x5005713c,
		0xedb88320, 0xf00f9344, 0xd6d6a3e8, 0xcb61b38c,
		0x9b64c2b0, 0x86d3d2d4, 0xa00ae278, 0xbdbdf21c,
	};
	while(len--){
		crc ^= *p++;
		crc = (crc>>4) ^ nib[crc&15];
		crc = (crc>>4) ^ nib[crc&15];
	}
	return crc;
}

static u32 ip_crc(void)
{
	u32 crc = 0xffffffffu;
	for(u32 fad=150; fad<166; fad++){
		if(disc_read(fad, sector)) return 0;
		crc = crc_part(crc, sector+(sector[15]==2?24:16), 2048);
	}
	return ~crc;
}

static u32 first_crc(u32 fad, u32 size)
{
	u32 crc = 0xffffffffu;
	while(size){
		if(disc_read(fad++, sector)) return 0;
		u32 n = size<2048?size:2048;
		crc = crc_part(crc, sector+(sector[15]==2?24:16), n);
		size -= n;
	}
	return ~crc;
}

void trans_reset(void)
{
	active = 0;
	if(pack_open){
		fs_lock(); f_close(&pack_fp); fs_unlock();
		pack_open = 0;
	}
	memset(&mtch, 0, sizeof(mtch));
	memset(&blob, 0, sizeof(blob));
	memset(&entr, 0, sizeof(entr));
	memset(&cues, 0, sizeof(cues));
	memset(&filesec, 0, sizeof(filesec));
	memset(&discsec, 0, sizeof(discsec));
	memset(&xtndsec, 0, sizeof(xtndsec));
	memset(&varssec, 0, sizeof(varssec));
	memset(&vmapsec, 0, sizeof(vmapsec));
	disc_extend(0);
	cue_count=0;
	file_count=0;
	run_count=0;
}

/* Replaced sectors served by the active pack, or -1 with no pack active. */
int trans_replaced(void)
{
	return active? (int)sector_total : -1;
}

static int section_ok(SECTION s, u32 file_size)
{
	return s.len && s.off<=file_size && s.len<=file_size-s.off;
}

typedef struct { u32 fad, count, data_off, source_crc, new_crc; } FILE_REC;

/* FILE and FMAP records share everything but their layout. */
static int file_record(u32 i, FILE_REC *r)
{
	u8 rec[20];
	if(pack_version==1){
		if(!read_at(&pack_fp, filesec.off+4+i*16, rec, 16)) return 0;
		r->fad=le32(rec);
		r->count=1;
		r->source_crc=le32(rec+4);
		r->new_crc=le32(rec+8);
		r->data_off=le32(rec+12);
	}else{
		if(!read_at(&pack_fp, filesec.off+run_tab+i*20, rec, 20)) return 0;
		r->fad=le32(rec);
		r->count=le32(rec+4);
		r->data_off=le32(rec+8);
		r->source_crc=le32(rec+12);
		r->new_crc=le32(rec+16);
	}
	return 1;
}

/* A wrong source or damaged replacement rejects the pack before the hook is armed. */
static int file_verify(const FILE_REC *r)
{
	u32 source=0xffffffffu, fresh=0xffffffffu;
	for(u32 i=0; i<r->count; i++){
		int ti=disc_track_of(r->fad+i);
		if(ti<0 || disc.tr[ti].audio || disc_read(r->fad+i, sector)) return 0;
		source=crc_part(source, sector+(sector[15]==2?24:16), 2048);
		if(!read_at(&pack_fp, filesec.off+r->data_off+i*2048, replacement, 2048)) return 0;
		fresh=crc_part(fresh, replacement, 2048);
	}
	return ~source==r->source_crc && ~fresh==r->new_crc;
}

static int run_find(u32 fad)
{
	u32 lo=0, hi=run_count;
	while(lo<hi){
		u32 mid=(lo+hi)/2;
		if(fad<run_map[mid].fad) hi=mid;
		else if(fad-run_map[mid].fad>=run_map[mid].count) lo=mid+1;
		else return mid;
	}
	return -1;
}

/* The checks that need the disc but no replacement sector or BLOB byte: the
 * product/version, IP CRC, first-read CRC and the entry bytes. A load and the
 * picker's listing both run exactly this. The listing passes cache=1, so packs
 * for one disc share the IP and first-read reads. */
typedef struct { u32 fad; u16 off; u32 addr; u8 orig[12]; } ENTRY;
static struct { int ip_ok, first_ok; u32 ip, first_fad, first_size, first; } icache;

/* The entry's own rules: inside the first-read file, in high work RAM. */
static int entry_ok(const u8 *m, const u8 *e, ENTRY *en)
{
	u32 file_fad = le32(m+24), first_size = le32(m+28);
	en->fad = le32(e);
	en->off = le16(e+4);
	en->addr = le32(e+8);
	memcpy(en->orig, e+12, 12);
	return first_size && first_size<=0x2000000u && en->fad>=file_fad &&
	   en->fad<file_fad+(first_size+2047)/2048 &&
	   en->off<=2036 && !(en->addr&1) &&
	   en->addr>=0x06000000u && en->addr<0x06100000u;
}

static int identity_ok(const u8 *m, const u8 *e, ENTRY *en, int cache)
{
	u32 file_fad = le32(m+24), first_size = le32(m+28), crc;
	if(!disc.id[0] || disc_read(150, sector)) return 0;
	u8 *ip=sector+(sector[15]==2?24:16);
	if(memcmp(m, ip+0x20, 16) || !entry_ok(m, e, en)) return 0;
	if(!cache || !icache.ip_ok){
		crc = ip_crc();
		if(cache){ icache.ip=crc; icache.ip_ok=1; }
	}else
		crc = icache.ip;
	if(crc!=le32(m+16)) return 0;
	if(cache && icache.first_ok && icache.first_fad==file_fad && icache.first_size==first_size)
		crc = icache.first;
	else{
		crc = first_crc(file_fad, first_size);
		if(cache){
			icache.first_ok=1; icache.first_fad=file_fad; icache.first_size=first_size; icache.first=crc;
		}
	}
	if(crc!=le32(m+20)) return 0;
	if(disc_read(en->fad, sector)) return 0;
	u8 *data = sector+(sector[15]==2?24:16);
	return !memcmp(data+en->off, en->orig, 12);
}

/* The whole load, or with list_only the same checks without the replacement
 * sectors and the BLOB copy: nothing stays open or armed afterwards. With disc_id, for
 * a physical disc (REAL_DISC_PACKS.md): the product and version are the only check here
 * and the pack must have a DISC section. The Saturn checks the rest, with MTCH and ENTR
 * at MSG_ADDR. The BLOB stays, and nothing else: the MCU serves no sectors.
 * disc_id_len is 16, or 20 when the menu also sent the IP CRC, in MTCH's byte order. The
 * pack's MTCH is tried first, then each record of a VARS section (one pack for several
 * pressings or discs): the first whose leading bytes equal the disc's is the one returned,
 * and its index goes to the variant word in the BLOB.
 * An SD image picks its VARS record the same way, by the whole identity check. With a
 * VMAP section each record has its own run table in FMAP and its own XTND count; the
 * replacement sectors are shared. */
static const u8 *disc_id;
static int disc_id_len;

static int trans_open(const char *path, int list_only)
{
	u32 started=now_us();
	u8 hdr[12], row[12], m[56], *e=m+32, b[8], cr[8];
	u32 file_size, count, version, blob_size, verified_crc=0xffffffffu, cached_crc=0;
	u32 vword=0xffffffffu, xt=0;
	FILINFO finfo;
	ENTRY en;
	int ok = -1;
	trans_reset();
	if(!path || strlen(path)>=PATH_LEN) return -1;
	fs_lock();
	pack_open = f_open(&pack_fp, path, FA_READ)==FR_OK;
	if(pack_open){
		/* Fast seek, as for images: replaced sectors arrive in any order. */
		pack_clmt[0] = PACK_CLMT;
		pack_fp.cltbl = pack_clmt;
		if(f_lseek(&pack_fp, CREATE_LINKMAP)!=FR_OK)
			pack_fp.cltbl = NULL;
	}
	fs_unlock();
	if(!pack_open) return -1;
	file_size = f_size(&pack_fp);
	fs_lock(); int stat_ok=f_stat(path,&finfo)==FR_OK; fs_unlock();
	if(!stat_ok || finfo.fsize!=file_size) goto done;
	int cached;
	variant = 0;
	run_tab = 4;
	if(!read_at(&pack_fp, 0, hdr, sizeof(hdr)) || memcmp(hdr, "SRTR", 4) ||
	   ((version=le16(hdr+4))!=1 && version!=2) || (count=le16(hdr+6))>SECTION_MAX ||
	   file_size<12+count*12 || le32(hdr+8)!=file_size) goto done;
	pack_version = version;
	for(u32 i=0; i<count; i++){
		if(!read_at(&pack_fp, 12+i*12, row, 12)) goto done;
		SECTION s = {le32(row+4), le32(row+8)};
		if(!section_ok(s, file_size) || s.off<12+count*12) goto done;
		if(!memcmp(row, "MTCH", 4)) mtch=s;
		if(!memcmp(row, "BLOB", 4)) blob=s;
		if(!memcmp(row, "ENTR", 4)) entr=s;
		if(!memcmp(row, "CUES", 4)) cues=s;
		if(!memcmp(row, "DISC", 4)) discsec=s;
		if(!memcmp(row, "XTND", 4)) xtndsec=s;
		if(!memcmp(row, "VARS", 4)) varssec=s;
		if(!memcmp(row, "VMAP", 4)) vmapsec=s;
		/* Version 2 replaces FILE with FMAP; version 1 ignores FMAP as unknown. */
		if(!memcmp(row, "FILE", 4)){
			if(version!=1) goto done;
			filesec=s;
		}
		if(!memcmp(row, "FMAP", 4) && version!=1) filesec=s;
	}
	if(mtch.len!=32 || entr.len!=24 || blob.len<8 ||
	   !read_at(&pack_fp, mtch.off, m, 32) || !read_at(&pack_fp, entr.off, e, 24) ||
	   !read_at(&pack_fp, blob.off, b, 8)) goto done;
	if(le32(b)!=0x02800000u || (blob_size=le32(b+4))>PACK_MAX ||
	   blob_size!=blob.len-8) goto done;
	if(cues.len){
		if(cues.len<8 || !read_at(&pack_fp, cues.off, cr, 8)) goto done;
		cue_offset=le32(cr);
		cue_count=le32(cr+4);
		if(cue_count>64 || cues.len!=8+cue_count*12 || blob_size<8 || cue_offset>blob_size-8) goto done;
		for(u32 i=0; i<cue_count; i++){
			u8 rec[12];
			if(!read_at(&pack_fp, cues.off+8+i*12, rec, 12)) goto done;
			cue_map[i].start=le32(rec);
			cue_map[i].end=le32(rec+4);
			cue_map[i].id=le32(rec+8);
			if(cue_map[i].start>=cue_map[i].end || !cue_map[i].id) goto done;
		}
	}
	{
		u32 n=0, i=0;
		if(disc_id && discsec.len!=4) goto done;
		if(varssec.len){
			if(varssec.len<8 || !read_at(&pack_fp, varssec.off, cr, 8)) goto done;
			vword=le32(cr);
			n=le32(cr+4);
			if(n>16 || varssec.len!=8+n*56 ||
			   (vword!=0xffffffffu && (blob_size<4 || vword>blob_size-4))) goto done;
		}
		while(disc_id? memcmp(m, disc_id, disc_id_len) || !entry_ok(m, e, &en) :
		      !identity_ok(m, e, &en, list_only)){
			if(i>=n || !read_at(&pack_fp, varssec.off+8+i*56, m, 56)) goto done;
			variant=i++;
		}
		if(vmapsec.len){
			u8 v[12];
			if(version==1 || vmapsec.len!=n*12 ||
			   !read_at(&pack_fp, vmapsec.off+variant*12, v, 12)) goto done;
			run_tab=le32(v);
			file_count=le32(v+4);
			xt=le32(v+8);
		}else if(xtndsec.len){
			if(xtndsec.len!=4 || !read_at(&pack_fp, xtndsec.off, cr, 4)) goto done;
			xt=le32(cr);
		}
	}
	entry_fad = en.fad;
	if(filesec.len){
		if(filesec.len<4 || !read_at(&pack_fp, filesec.off, cr, 4)) goto done;
		if(!vmapsec.len) file_count=le32(cr);
		u32 rec_size = version==1? 16 : 20;
		if(version==1){
			if(file_count>256 || filesec.len<4+file_count*(16+2048)) goto done;
		}else if(!file_count || file_count>RUN_MAX || run_tab>filesec.len ||
		   file_count>(filesec.len-run_tab)/20) goto done;
		for(u32 i=0; i<file_count; i++){
			FILE_REC r;
			if(!file_record(i, &r)) goto done;
			u32 table_end=run_tab+file_count*rec_size;
			if(!r.count || r.data_off<table_end || r.data_off>filesec.len ||
			   r.count>(filesec.len-r.data_off)/2048 || r.fad>0x1000000u ||
			   r.count>0x1000000u || (entry_fad>=r.fad && entry_fad-r.fad<r.count))
				goto done;
			if(version!=1 && (((filesec.off+r.data_off)&511) ||
			   (i && r.fad<run_map[i-1].fad+run_map[i-1].count))) goto done;
			/* FILE records may be in any order: insert, rejecting duplicates. */
			u32 at=i;
			while(at && run_map[at-1].fad>r.fad){
				run_map[at]=run_map[at-1];
				at--;
			}
			if(at && run_map[at-1].fad==r.fad) goto done;
			run_map[at].fad=r.fad;
			run_map[at].count=r.count;
			run_map[at].data_off=r.data_off;
			run_count=i+1;
		}
	}
	/* XTND: sectors appended to track 1 (SD images only). Applied before the
	 * runs are verified, so runs there check against zero-filled sectors. */
	if(xt){
		if(version==1 || disc_id) goto done;
		if(!list_only && disc_extend(xt)) goto done;
	}
	entry_off = en.off;
	entry_addr = en.addr;
	memcpy(original, en.orig, 12);
	if(list_only){
		ok = 0;
		goto done;
	}
	sector_total=0;
	cached=verify_record(path,&finfo,0,&cached_crc);
	for(u32 i=0; !disc_id && i<file_count; i++){
		FILE_REC r;
		if(!file_record(i, &r)) goto done;
		if(!cached && !file_verify(&r)) goto done;
		verified_crc=crc_part(verified_crc,(u8 *)&r,sizeof(r));
		sector_total+=r.count;
	}
	/* The address is published only after the full blob has been copied. */
	for(u32 pos=0; pos<blob_size; ){
		u32 n=blob_size-pos;
		if(n>4096) n=4096;
		if(!read_at(&pack_fp, blob.off+8+pos, (void *)(TRANS_ADDR+pos), n)) goto done;
		pos+=n;
	}
	/* All ones: a pack whose code doesn't ask which variant it is, or which boot. */
	if(vword!=0xffffffffu) blob_word(vword, variant);
	if(disc_id){
		u32 word;
		if(!read_at(&pack_fp, discsec.off, &word, 4)) goto done;
		memcpy((void *)MSG_ADDR, m, 56);
		cue_offset = 0;
		if(word!=0xffffffffu){
			if(blob_size<4 || word>blob_size-4) goto done;
			blob_word(word, 1);
		}
		list_only = 1;
	}
	if(!list_only)
		active=1;
	ok=0;
	if(!disc_id && !cached){
		cached_crc=~verified_crc;
		if(verify_record(path,&finfo,1,&cached_crc)==0)
			printk("trans: verified cache write failed for %s\n",path);
	}
	printk("trans: loaded %s, %u bytes, %u runs, %u sectors, %u ms\n", path, blob_size,
		run_count, sector_total, (now_us()-started)/1000);
done:
	if(!ok && !run_count){
		fs_lock(); f_close(&pack_fp); fs_unlock();
		pack_open=0;
	}
	if(list_only)
		trans_reset();
	else if(ok) { trans_reset(); printk("trans: ignored %s (invalid or wrong disc)\n", path); }
	return ok;
}

/* Called with a concrete pack name, also by the emulator's --pack path. */
int trans_load_file(const char *path)
{
	return trans_open(path, 0);
}

/* A pack's file name ends in .lang, whatever language it holds. */
#define PACK_EXT ".lang"

/* The SD-card fallback name from the IP's product ID and exact version, at id; with
 * ver 0 the product ID alone, the name of a pack for every pressing it lists (VARS). */
static void id_pack_path(const u8 *id, char *path, int ver)
{
	int p=0;
	const char *prefix="/SAROO/TRANS/";
	while(*prefix) path[p++]=*prefix++;
	for(int i=0; i<10 && p<PATH_LEN-13; i++)
		if(id[i]!=' ') path[p++]=id[i];
	if(ver) path[p++]='_';
	for(int i=0; ver && i<6 && p<PATH_LEN-6; i++)
		if(id[10+i]!=' ') path[p++]=id[10+i];
	strcpy(path+p, PACK_EXT);
}

static int sd_pack_path(char *path)
{
	if(!disc.id[0]) return -1;
	if(disc_read(150, sector)) return -1;
	id_pack_path(sector+(sector[15]==2?24:16)+0x20, path, 1);
	return 0;
}

static int image_pack_path(const char *image_path, char *path)
{
	int n=strlen(image_path);
	if(n<=4 || n+1>=PATH_LEN) return -1;
	strcpy(path, image_path);
	strcpy(path+n-4, PACK_EXT);
	return 0;
}

/* The saved choice for each game: /SAROO/trans.txt, one "key = value" line per
 * game. The key is the image path below /SAROO/ISO/. The value is "none", "adjacent"
 * (the matching-basename pack), "sd:<filename>" beside the image, or a legacy
 * pack name in /SAROO/TRANS/. A game with no
 * valid line is Automatic. Malformed lines are ignored and kept when the file is
 * rewritten. The file is written whole to trans.tmp and renamed over trans.txt. */
#define CHOICE_PATH "/SAROO/trans.txt"
#define CHOICE_TMP  "/SAROO/trans.tmp"
#define TRANS_MODE_PATH "/SAROO/trans-mode.txt"
#define TRANS_MODE_TMP  "/SAROO/trans-mode.tmp"
#define CHOICE_MAX  8192
#define ISO_PREFIX  "/SAROO/ISO/"
#define PACK_DIR    "/SAROO/TRANS/"
#define PACK_NAME   62   /* longest pack file name the picker handles */
static FIL choice_fp;
static int plan(const char *image_path, char *path, int log);
int trans_override_get(const char *image_path);

static u32 path_crc(const char *path)
{
	return ~crc_part(0xffffffffu, (const u8 *)path, strlen(path));
}

/* A successful sector verification is reusable while the pack's FAT size and
 * modification timestamp stay unchanged. The checksum records what was verified. */
static int verify_record(const char *path, const FILINFO *info, int write, u32 *checksum)
{
	char marker[48], temp[52];
	VERIFY_REC rec;
	UINT n=0;
	/* Per image, so a pack for several pressings is verified against each. */
	u32 key=path_crc(path)+ip_crc();
	strcpy(marker, VERIFY_DIR "/");
	int prefix=strlen(marker);
	for(int i=0; i<8; i++)
		marker[prefix+i]="0123456789abcdef"[(key>>(28-4*i))&15];
	marker[prefix+8]=0;
	strcpy(temp,marker);
	strcat(marker,".ok");
	strcat(temp,".tmp");
	if(!write){
		fs_lock();
		int ok=f_open(&choice_fp, marker, FA_READ)==FR_OK;
		if(ok){ ok=f_read(&choice_fp,&rec,sizeof(rec),&n)==FR_OK && n==sizeof(rec); f_close(&choice_fp); }
		fs_unlock();
		ok = ok && rec.magic==VERIFY_MAGIC && rec.key==key && rec.size==info->fsize &&
			rec.date_time==(((u32)info->fdate<<16)|info->ftime) &&
			rec.record_crc==~crc_part(0xffffffffu,(const u8 *)&rec,sizeof(rec)-sizeof(rec.record_crc));
		if(ok && checksum) *checksum=rec.checksum;
		return ok;
	}
	memset(&rec,0,sizeof(rec));
	rec.magic=VERIFY_MAGIC; rec.key=key; rec.size=info->fsize;
	rec.date_time=((u32)info->fdate<<16)|info->ftime; rec.checksum=*checksum;
	rec.record_crc=~crc_part(0xffffffffu,(const u8 *)&rec,sizeof(rec)-sizeof(rec.record_crc));
	fs_lock();
	FRESULT r=f_mkdir(VERIFY_DIR);
	if(r!=FR_OK && r!=FR_EXIST){ fs_unlock(); return 0; }
	if(f_open(&choice_fp,temp,FA_WRITE|FA_CREATE_ALWAYS)!=FR_OK){ fs_unlock(); return 0; }
	int ok=f_write(&choice_fp,&rec,sizeof(rec),&n)==FR_OK && n==sizeof(rec);
	if(f_close(&choice_fp)!=FR_OK) ok=0;
	if(ok){ f_unlink(marker); ok=f_rename(temp,marker)==FR_OK; }
	fs_unlock();
	return ok;
}

int trans_needs_verify(const char *image_path)
{
	char path[PATH_LEN];
	FILINFO info;
	if(!image_path || trans_override_get(image_path)==2) return 0;
	int p=plan(image_path,path,0);
	if(p==0){
		if(trans_override_get(image_path)!=1) return 0;
		if(image_pack_path(image_path,path)) return 0;
		fs_lock(); int adjacent=f_stat(path,&info)==FR_OK; fs_unlock();
		if(!adjacent && sd_pack_path(path)) return 0;
	}else if(p!=1){
		if(image_pack_path(image_path,path)) return 0;
		fs_lock(); int adjacent=f_stat(path,&info)==FR_OK; fs_unlock();
		if(!adjacent && sd_pack_path(path)) return 0;
	}
	fs_lock(); int exists=f_stat(path,&info)==FR_OK; fs_unlock();
	return exists && !verify_record(path,&info,0,NULL);
}

enum { CH_AUTO, CH_NONE, CH_ADJ, CH_NAMED, CH_SD };

static char choice_text[CHOICE_MAX+1];
static int choice_len, choice_big;

static void choice_read(const char *file, const char *tmp)
{
	FRESULT r;
	UINT rd = 0;
	choice_len = 0;
	choice_big = 0;
	fs_lock();
	r = f_open(&choice_fp, file, FA_READ);
	/* A power loss between the unlink and the rename leaves only the complete temp file. */
	if(r!=FR_OK) r = f_open(&choice_fp, tmp, FA_READ);
	if(r==FR_OK){
		choice_big = f_size(&choice_fp)>CHOICE_MAX;
		if(f_read(&choice_fp, choice_text, CHOICE_MAX, &rd)!=FR_OK) rd = 0;
		f_close(&choice_fp);
	}
	fs_unlock();
	choice_len = rd;
	/* A file over the bound loses its last, cut line. */
	while(choice_big && choice_len && choice_text[choice_len-1]!='\n')
		choice_len--;
	choice_text[choice_len] = 0;
}

/* The next line from p, as s..e without its end-of-line; NULL at the end. */
static const char *choice_line(const char *p, const char **s, const char **e)
{
	if(!*p) return NULL;
	*s = p;
	while(*p && *p!='\n' && *p!='\r') p++;
	*e = p;
	while(*p=='\n' || *p=='\r') p++;
	return p;
}

/* "key = value", split at the last '=' so a key may contain one. */
static int choice_split(const char *s, const char *e, const char **k, int *kl, const char **v, int *vl)
{
	const char *eq = NULL, *ke, *vs, *ve;
	while(s<e && (*s==' ' || *s=='\t')) s++;
	if(s>=e || *s=='#' || *s==';') return 0;
	for(const char *p=s; p<e; p++)
		if(*p=='=') eq = p;
	if(!eq) return 0;
	ke = eq;
	while(ke>s && (ke[-1]==' ' || ke[-1]=='\t')) ke--;
	vs = eq+1;
	while(vs<e && (*vs==' ' || *vs=='\t')) vs++;
	ve = e;
	while(ve>vs && (ve[-1]==' ' || ve[-1]=='\t')) ve--;
	*k = s; *kl = ke-s; *v = vs; *vl = ve-vs;
	return *kl>0;
}

static int ieq(const char *a, int al, const char *lit)
{
	int n = strlen(lit);
	if(al!=n) return 0;
	for(int i=0; i<n; i++){
		char c = a[i];
		if(c>='A' && c<='Z') c += 32;
		if(c!=lit[i]) return 0;
	}
	return 1;
}

static int ends_pack(const char *n, int len)
{
	return len>5 && ieq(n+len-5, 5, PACK_EXT);
}

/* A value's kind, with a pack name copied to name; -1 if it isn't valid. */
static int choice_kind(const char *v, int vl, char *name)
{
	name[0] = 0;
	if(ieq(v, vl, "none")) return CH_NONE;
	if(ieq(v, vl, "adjacent")) return CH_ADJ;
	int sd = vl>3 && ieq(v, 3, "sd:");
	if(sd){ v+=3; vl-=3; }
	if(vl>PACK_NAME || !ends_pack(v, vl) || v[0]=='.') return -1;
	for(int i=0; i<vl; i++)
		if((u8)v[i]<0x20 || v[i]=='/' || v[i]=='\\' || v[i]==':' || v[i]=='=') return -1;
	memcpy(name, v, vl);
	name[vl] = 0;
	return sd? CH_SD : CH_NAMED;
}

/* The key of an image path, or NULL for an image outside /SAROO/ISO. */
static const char *choice_key(const char *image_path)
{
	int n = strlen(ISO_PREFIX);
	return memcmp(image_path, ISO_PREFIX, n)==0 && image_path[n]? image_path+n : NULL;
}

/* The last valid line for the game; name gets a pack's file name. */
static int choice_lookup(const char *image_path, char *name)
{
	const char *key = choice_key(image_path), *p, *s, *e, *k, *v;
	int kl, vl, c, found = CH_AUTO, n;
	char nm[PACK_NAME+1];
	if(!key) return CH_AUTO;
	n = strlen(key);
	choice_read(CHOICE_PATH, CHOICE_TMP);
	for(p=choice_text; (p=choice_line(p, &s, &e)); ){
		if(!choice_split(s, e, &k, &kl, &v, &vl) || kl!=n || memcmp(k, key, n)) continue;
		c = choice_kind(v, vl, nm);
		if(c<0) continue;
		found = c;
		strcpy(name, nm);
	}
	return found;
}

/* Writes the game's line (value NULL: no line, Automatic) with every other line as it
 * was. The new file is complete before it replaces the old one. 0, or -1 if the file
 * can't be written or would pass the bound. */
static int choice_write(const char *file, const char *tmpfile, const char *image_path, const char *value)
{
	static char nl[PATH_LEN+PACK_NAME+8];
	const char *key = choice_key(image_path), *p, *s, *e, *k, *v;
	int kl, vl, n, total = 0, ok = 1;
	UINT w;
	if(!key) return -1;
	n = strlen(key);
	choice_read(file, tmpfile);
	if(choice_big) return -1;
	nl[0] = 0;
	if(value){
		strcpy(nl, key);
		strcat(nl, " = ");
		strcat(nl, value);
		strcat(nl, "\n");
	}
	total = strlen(nl);
	for(p=choice_text; (p=choice_line(p, &s, &e)); ){
		if(choice_split(s, e, &k, &kl, &v, &vl) && kl==n && !memcmp(k, key, n)) continue;
		total += (e-s)+1;
	}
	if(total>CHOICE_MAX) return -1;
	fs_lock();
	if(f_open(&choice_fp, tmpfile, FA_WRITE|FA_CREATE_ALWAYS)!=FR_OK){
		fs_unlock();
		return -1;
	}
	for(p=choice_text; ok && (p=choice_line(p, &s, &e)); ){
		if(choice_split(s, e, &k, &kl, &v, &vl) && kl==n && !memcmp(k, key, n)) continue;
		ok = f_write(&choice_fp, s, e-s, &w)==FR_OK && (int)w==e-s &&
			f_write(&choice_fp, "\n", 1, &w)==FR_OK && w==1;
	}
	if(ok && nl[0]){
		n = strlen(nl);
		ok = f_write(&choice_fp, nl, n, &w)==FR_OK && (int)w==n;
	}
	if(f_close(&choice_fp)!=FR_OK) ok = 0;
	if(ok){
		f_unlink(file);
		ok = f_rename(tmpfile, file)==FR_OK;
	}
	fs_unlock();
	return ok? 0 : -1;
}

/* Translation enablement is independent of the selected pack. These records
 * share the same atomic text-map writer but live in a separate file. */
int trans_override_get(const char *image_path)
{
	const char *key=choice_key(image_path), *p, *s, *e, *k, *v;
	int kl, vl, n, mode=0;
	if(!key) return 0;
	n=strlen(key);
	choice_read(TRANS_MODE_PATH, TRANS_MODE_TMP);
	for(p=choice_text; (p=choice_line(p,&s,&e)); ){
		if(!choice_split(s,e,&k,&kl,&v,&vl) || kl!=n || memcmp(k,key,n)) continue;
		if(ieq(v,vl,"enabled")) mode=1;
		else if(ieq(v,vl,"disabled")) mode=2;
		else if(ieq(v,vl,"inherit")) mode=0;
	}
	return mode;
}

int trans_override_set(const char *image_path, int mode)
{
	const char *value;
	if(mode<0 || mode>2) return -1;
	value=mode==1? "enabled" : mode==2? "disabled" : NULL;
	return choice_write(TRANS_MODE_PATH, TRANS_MODE_TMP, image_path, value);
}

/* What trans_load will attempt: 0 nothing (None), 1 the one pack now in path, 2 the
 * automatic search. A chosen pack that is gone is the automatic search, with a log line. */
static int plan(const char *image_path, char *path, int log)
{
	char name[PACK_NAME+1];
	FILINFO fno;
	int c = choice_lookup(image_path, name), r;
	if(c==CH_AUTO) return 2;
	if(c==CH_NONE) return 0;
	if(c==CH_ADJ){
		if(image_pack_path(image_path, path)) return 2;
	}else if(c==CH_SD){
		int n=strlen(image_path), slash=n;
		while(slash>0 && image_path[slash-1]!='/') slash--;
		if(!slash || slash+(int)strlen(name)>=PATH_LEN) return 2;
		memcpy(path,image_path,slash); strcpy(path+slash,name);
	}else{
		strcpy(path, PACK_DIR);
		strcat(path, name);
	}
	fs_lock();
	r = f_stat(path, &fno)==FR_OK;
	fs_unlock();
	if(r) return 1;
	if(log) printk("trans: chosen pack %s is gone, using automatic\n", path);
	return 2;
}

int trans_load(const char *image_path)
{
	char path[PATH_LEN];
	int p = plan(image_path, path, 1);
	int override=trans_override_get(image_path);
	if(override==2){
		printk("trans: disabled for %s\n", image_path);
		return -1;
	}
	if(override==1 && p==0) p=2; /* Enabled overrides a legacy None choice with Automatic. */
	if(p==0){
		printk("trans: translation off for %s\n", image_path);
		return -1;
	}
	if(p==1) return trans_load_file(path);
	if(!image_pack_path(image_path, path) && trans_load_file(path)==0) return 0;
	if(sd_pack_path(path)) return -1;
	return trans_load_file(path);
}

/* A physical disc's pack: image NULL for /SAROO/TRANS/ (<product>_<version>.lang, then
 * <product>.lang), otherwise the pack next to that image, unless its saved choice is None.
 * id is the IP's 16 product and version bytes, then the IP CRC if len is 20.
 * 0 loaded: the matching MTCH and ENTR are at MSG_ADDR. */
int trans_load_disc(const char *image, const u8 *id, int len)
{
	char path[PATH_LEN], name[PACK_NAME+1];
	FILINFO fno;
	int r, ver=1;
	int override=image? trans_override_get(image) : 0;
	if(override==2) return -1;
	do{
		if(image){
			if(image_pack_path(image, path)) return -1;
		}else
			id_pack_path(id, path, ver);
		fs_lock();
		r = f_stat(path, &fno);
		fs_unlock();
		if(r==FR_OK && image && override!=1 && choice_lookup(image, name)==CH_NONE) return -1;
		if(r==FR_OK){
			disc_id = id;
			disc_id_len = len;
			r = trans_open(path, 0);
			disc_id = NULL;
		}
	}while(r && !image && ver--);
	return r;
}

/* Whether trans_load would attempt a pack file (not whether it is valid): never with
   None. Opens nothing, so a game without a pack costs a few f_stat calls. */
int trans_pack_exists(const char *image_path)
{
	char path[PATH_LEN];
	FILINFO fno;
	int r=0, p=plan(image_path, path, 0);
	int override=trans_override_get(image_path);
	if(override==2) return 0;
	if(override==1 && p==0) p=2;
	if(p!=2) return p;
	fs_lock();
	if(!image_pack_path(image_path, path) && f_stat(path, &fno)==FR_OK) r=1;
	fs_unlock();
	if(r) return 1;
	if(sd_pack_path(path)) return 0;
	fs_lock();
	r=f_stat(path, &fno)==FR_OK;
	fs_unlock();
	return r;
}

/* The picker: the packs that pass the load's own checks for the mounted disc (all but
 * the replacement sectors and the BLOB), the saved choice among them. Needs a mounted
 * disc and no active pack. 0, -2 busy, -3 not a Saturn disc. */
static int pick_add(TPICK *t, int kind, const char *name)
{
	if(t->n>=TP_MAX){
		t->capped = 1;
		return 0;
	}
	int len = 0;
	while(name[len] && len<PACK_NAME) len++;
	/* Don't leave half a UTF-8 character at a cut. */
	if(name[len]){
		while(len>0 && ((u8)name[len]&0xc0)==0x80) len--;
		if(len>0 && ((u8)name[len-1]&0x80)) len--;
	}
	t->pack[t->n].kind = kind;
	memcpy(t->pack[t->n].name, name, len);
	t->pack[t->n].name[len] = 0;
	t->n++;
	return 1;
}

static int pick_find(const TPICK *t, int kind, const char *name)
{
	for(int i=0; i<t->n; i++)
		if(t->pack[i].kind==kind && (kind==TP_ADJ || !strcmp(t->pack[i].name, name))) return i;
	return -1;
}

int trans_pick_list(const char *image_path, TPICK *t)
{
	static char path[PATH_LEN], saved[PACK_NAME+1];
	static FILINFO lf;
	DIR d;
	FILINFO fno;
	int c, i, have;
	if(active || pack_open) return -2;
	if(!disc.id[0] || disc_read(150, sector)) return -3;
	memset(t, 0, sizeof(*t));
	u8 *ip=sector+(sector[15]==2?24:16);
	memcpy(t->id, ip+0x20, 10);
	memcpy(t->ver, ip+0x2a, 6);
	for(i=9; i>=0 && t->id[i]==' '; i--) t->id[i]=0;
	for(i=5; i>=0 && t->ver[i]==' '; i--) t->ver[i]=0;
	memset(&icache, 0, sizeof(icache));

	/* List packs in the image's own category/game directory. */
	int npath=strlen(image_path), slash=npath;
	while(slash>0 && image_path[slash-1]!='/') slash--;
	if(slash>0 && slash<PATH_LEN){
		memcpy(path,image_path,slash); path[slash]=0;
		fs_lock(); have=f_opendir(&d,path)==FR_OK; fs_unlock();
		while(have && !t->capped){
			fs_lock(); i=f_readdir(&d,&lf)==FR_OK && lf.fname[0]; fs_unlock();
			if(!i) break;
			int len=strlen(lf.fname);
			if((lf.fattrib&AM_DIR) || !ends_pack(lf.fname,len) || len>PACK_NAME || slash+len>=PATH_LEN) continue;
			char candidate[PACK_NAME+1];
			if(choice_kind(lf.fname,len,candidate)!=CH_NAMED) continue;
			strcpy(path,image_path); strcpy(path+slash,lf.fname);
			if(trans_open(path,1)==0){
				char adjacent[PATH_LEN];
				int kind=!image_pack_path(image_path,adjacent) && !strcmp(lf.fname,strrchr(adjacent,'/')+1)?TP_ADJ:TP_SD;
				pick_add(t,kind,lf.fname);
			}
		}
		if(have){ fs_lock(); f_closedir(&d); fs_unlock(); }
	}
	/* /SAROO/TRANS remains reserved for physical-disc lookup. */

	c = choice_lookup(image_path, saved);
	if(c==CH_NONE) t->cur = 1;
	else if(c==CH_ADJ || c==CH_SD || c==CH_NAMED){
		i = c==CH_ADJ? pick_find(t, TP_ADJ, "") : c==CH_SD? pick_find(t, TP_SD, saved) : -1;
		if(i>=0) t->cur = 2+i;
		else{
			/* Not listed: the file is gone (Automatic applies) or it doesn't match (no pack loads). */
			if(c==CH_ADJ) image_pack_path(image_path, path);
			else if(c==CH_SD){
				if(!slash || slash+(int)strlen(saved)>=PATH_LEN){ t->stale=1; return 0; }
				memcpy(path,image_path,slash); strcpy(path+slash,saved);
			}
			else{ strcpy(path, PACK_DIR); strcat(path, saved); }
			fs_lock();
			have = f_stat(path, &fno)==FR_OK;
			fs_unlock();
			t->stale = have? 2 : 1;
			/* Past the cap but valid: it takes the last slot, so the saved choice shows. */
			if(c!=CH_NAMED && have && t->capped && trans_open(path, 1)==0){
				t->n--;
				pick_add(t, c==CH_ADJ? TP_ADJ : TP_SD, c==CH_ADJ? strrchr(path, '/')+1 : saved);
				t->cur = 1+t->n;
				t->stale = 0;
			}
		}
	}
	return 0;
}

/* Saves choice 0 Automatic, 1 None, 2+i the i-th pack of the list just made. */
int trans_pick_save(const char *image_path, const TPICK *t, int choice)
{
	int r;
	if(choice<0 || choice>=2+t->n) return -1;
	if(choice==0) r = choice_write(CHOICE_PATH, CHOICE_TMP, image_path, NULL);
	else if(choice==1) r = choice_write(CHOICE_PATH, CHOICE_TMP, image_path, "none");
	else if(t->pack[choice-2].kind==TP_ADJ) r=choice_write(CHOICE_PATH,CHOICE_TMP,image_path,"adjacent");
	else {
		char val[PACK_NAME+4];
		strcpy(val,"sd:");
		strcat(val,t->pack[choice-2].name);
		r=choice_write(CHOICE_PATH,CHOICE_TMP,image_path,val);
	}
	printk("trans: saved choice %d for %s: %s\n", choice, image_path, r? "failed" : "ok");
	return r;
}

void trans_patch_sector(u32 fad, u8 *raw)
{
	if(!active) return;
	/* File-backed FMV: arm the cue when the game's first sector is served.
	 * CD-DA cues are armed by trans_cue_play instead. */
	for(u32 i=0; i<cue_count; i++){
		if(fad!=cue_map[i].start) continue;
		int ti=disc_track_of(fad);
		if(ti<0 || disc.tr[ti].audio) continue;
		cue_word(0, cue_map[i].id);
		cue_word(4, 0);
		LOG(1, "trans: file cue %u at FAD %u\n", cue_map[i].id, fad);
		break;
	}
	u8 *data=raw+(raw[15]==2?24:16);
	int run=run_find(fad);
	if(run>=0){
		u32 off=filesec.off+run_map[run].data_off+(fad-run_map[run].fad)*2048;
		if(read_at(&pack_fp, off, replacement, 2048)){
			memcpy(data, replacement, 2048);
		}else
			printk("trans: replacement read failed at FAD %u\n", fad);
	}
	if(fad!=entry_fad) return;
	if(memcmp(data+entry_off, original, 12)){
		active=0;
		printk("trans: entry bytes changed; patch disabled\n");
		return;
	}
	u8 *p=data+entry_off;
	p[0]=0xd0; p[1]=0x01; /* mov.l @(1,pc),r0 */
	p[2]=0x40; p[3]=0x2b; /* jmp @r0 */
	p[4]=0x00; p[5]=0x09; /* delay slot */
	p[6]=0x00; p[7]=0x09;
	p[8]=0x02; p[9]=0x80; p[10]=0x00; p[11]=0x00;
	LOG(1, "trans: entry patched at FAD %u\n", fad);
}

static void cue_word(u32 off, u32 v)
{
	blob_word(cue_offset+off, v);
}

static void blob_word(u32 off, u32 v)
{
	volatile u8 *p=(volatile u8 *)(TRANS_ADDR+off);
#ifdef SAROO_HOST
	p[1]=v>>24; p[0]=v>>16; p[3]=v>>8; p[2]=v;
#else
	p[0]=v>>24; p[1]=v>>16; p[2]=v>>8; p[3]=v;
#endif
}

void trans_cue_play(u32 fad)
{
	if(!active || !cue_count) return;
	int ti=disc_track_of(fad);
	if(ti<0 || !disc.tr[ti].audio) return;
	for(u32 i=0; i<cue_count; i++){
		if(fad>=cue_map[i].start && fad<cue_map[i].end){
			cue_word(0, cue_map[i].id);
			cue_word(4, 0);
			LOG(1, "trans: cue %u at FAD %u\n", cue_map[i].id, fad);
			return;
		}
	}
}
