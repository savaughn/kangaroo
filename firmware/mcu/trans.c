/* Image translation pack loader. All integers in the container are LE;
 * BLOB bytes are already SH-2 ready. No pack state is exposed until every
 * identity and original-byte check has passed. */
#include "fw.h"

#define PACK_MAX 0x800000u
#define SECTION_MAX 16
#define RUN_MAX 512
#define PACK_CLMT 128

typedef struct { u32 off, len; } SECTION;
static SECTION mtch, blob, entr, cues, filesec;
static int active;
/* Stays open while a pack with replacement sectors is active. */
static FIL pack_fp;
static int pack_open;
static DWORD pack_clmt[PACK_CLMT];
static u32 pack_version, file_count;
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
		if(!read_at(&pack_fp, filesec.off+4+i*20, rec, 20)) return 0;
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

/* Called with a concrete pack name, also by the emulator's --eng path. */
int trans_load_file(const char *path)
{
	u32 started=now_us();
	u8 hdr[12], row[12], m[32], e[24], b[8], cr[8];
	u32 file_size, count, version, file_fad, first_size, blob_size;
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
	entry_fad = le32(e);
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
	if(filesec.len){
		if(filesec.len<4 || !read_at(&pack_fp, filesec.off, cr, 4)) goto done;
		file_count=le32(cr);
		u32 rec_size = version==1? 16 : 20;
		if(version==1){
			if(file_count>256 || filesec.len<4+file_count*(16+2048)) goto done;
		}else if(!file_count || file_count>RUN_MAX || filesec.len<4+file_count*20) goto done;
		for(u32 i=0; i<file_count; i++){
			FILE_REC r;
			if(!file_record(i, &r)) goto done;
			u32 table_end=4+file_count*rec_size;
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
	if(!disc.id[0] || disc_read(150, sector)) goto done;
	u8 *ip=sector+(sector[15]==2?24:16);
	if(memcmp(m, ip+0x20, 16)) goto done;
	entry_fad = le32(e);
	entry_off = le16(e+4);
	entry_addr = le32(e+8);
	memcpy(original, e+12, 12);
	file_fad = le32(m+24);
	first_size = le32(m+28);
	if(!first_size || first_size>0x2000000u || entry_fad<file_fad ||
	   entry_fad>=file_fad+(first_size+2047)/2048 ||
	   entry_off>2036 || (entry_addr&1) ||
	   entry_addr<0x06000000u || entry_addr>=0x06100000u) goto done;
	if(ip_crc()!=le32(m+16) || first_crc(file_fad, first_size)!=le32(m+20))
		goto done;
	if(disc_read(entry_fad, sector)) goto done;
	u8 *data = sector+(sector[15]==2?24:16);
	if(memcmp(data+entry_off, original, 12)) goto done;
	sector_total=0;
	for(u32 i=0; i<file_count; i++){
		FILE_REC r;
		if(!file_record(i, &r) || !file_verify(&r)) goto done;
		sector_total+=r.count;
	}
	/* The address is published only after the full blob has been copied. */
	for(u32 pos=0; pos<blob_size; ){
		u32 n=blob_size-pos;
		if(n>4096) n=4096;
		if(!read_at(&pack_fp, blob.off+8+pos, (void *)(TRANS_ADDR+pos), n)) goto done;
		pos+=n;
	}
	active=1;
	ok=0;
	printk("trans: loaded %s, %u bytes, %u runs, %u sectors, %u ms\n", path, blob_size,
		run_count, sector_total, (now_us()-started)/1000);
done:
	if(!ok && !run_count){
		fs_lock(); f_close(&pack_fp); fs_unlock();
		pack_open=0;
	}
	if(ok) { trans_reset(); printk("trans: ignored %s (invalid or wrong disc)\n", path); }
	return ok;
}

/* The SD-card fallback name: product ID and exact IP version. */
static int sd_pack_path(char *path)
{
	if(!disc.id[0]) return -1;
	if(disc_read(150, sector)) return -1;
	u8 *ip=sector+(sector[15]==2?24:16);
	int p=0;
	const char *prefix="/SAROO/TRANS/";
	while(*prefix) path[p++]=*prefix++;
	for(int i=0; i<10 && p<PATH_LEN-12; i++)
		if(ip[0x20+i]!=' ') path[p++]=ip[0x20+i];
	path[p++]='_';
	for(int i=0; i<6 && p<PATH_LEN-5; i++)
		if(ip[0x2a+i]!=' ') path[p++]=ip[0x2a+i];
	strcpy(path+p, ".eng");
	return 0;
}

static int image_pack_path(const char *image_path, char *path)
{
	int n=strlen(image_path);
	if(n<=4 || n+1>=PATH_LEN) return -1;
	strcpy(path, image_path);
	strcpy(path+n-4, ".eng");
	return 0;
}

int trans_load(const char *image_path)
{
	char path[PATH_LEN];
	if(!image_pack_path(image_path, path) && trans_load_file(path)==0) return 0;
	if(sd_pack_path(path)) return -1;
	return trans_load_file(path);
}

/* Whether trans_load would find a pack file at either name (not whether it
   is valid). Opens nothing, so a game without a pack costs two f_stat calls. */
int trans_pack_exists(const char *image_path)
{
	char path[PATH_LEN];
	FILINFO fno;
	int r=0;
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
			LOG(2, "trans: FILE replaced FAD %u\n", fad);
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
	volatile u8 *p=(volatile u8 *)(TRANS_ADDR+cue_offset+off);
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
