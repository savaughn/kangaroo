/* Image translation pack loader. All integers in the container are LE;
 * BLOB bytes are already SH-2 ready. No pack state is exposed until every
 * identity and original-byte check has passed. */
#include "fw.h"

#define PACK_MAX 0x800000u
#define SECTION_MAX 16

typedef struct { u32 off, len; } SECTION;
static SECTION mtch, blob, entr, cues, filesec;
static int active;
static char pack_path[PATH_LEN];
static u32 file_count;
static struct { u32 fad, original_crc, new_crc, data_off; } file_map[256];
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
	while(len--){
		crc ^= *p++;
		for(int i=0; i<8; i++) crc = (crc>>1) ^ (0xedb88320u & -(crc&1));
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
	memset(&mtch, 0, sizeof(mtch));
	memset(&blob, 0, sizeof(blob));
	memset(&entr, 0, sizeof(entr));
	memset(&cues, 0, sizeof(cues));
	memset(&filesec, 0, sizeof(filesec));
	cue_count=0;
	file_count=0;
}

static int section_ok(SECTION s, u32 file_size)
{
	return s.len && s.off<=file_size && s.len<=file_size-s.off;
}

/* Called with a concrete pack name, also by the emulator's --eng path. */
int trans_load_file(const char *path)
{
	FIL fp;
	u8 hdr[12], row[12], m[32], e[24], b[8], cr[8];
	u32 file_size, count, file_fad, first_size, blob_size;
	int ok = -1;
	trans_reset();
	if(!path || strlen(path)>=PATH_LEN) return -1;
	fs_lock();
	int opened = f_open(&fp, path, FA_READ)==FR_OK;
	fs_unlock();
	if(!opened) return -1;
	file_size = f_size(&fp);
	if(!read_at(&fp, 0, hdr, sizeof(hdr)) || memcmp(hdr, "SRTR", 4) ||
	   le16(hdr+4)!=1 || (count=le16(hdr+6))>SECTION_MAX ||
	   file_size<12+count*12 || le32(hdr+8)!=file_size) goto done;
	for(u32 i=0; i<count; i++){
		if(!read_at(&fp, 12+i*12, row, 12)) goto done;
		SECTION s = {le32(row+4), le32(row+8)};
		if(!section_ok(s, file_size) || s.off<12+count*12) goto done;
		if(!memcmp(row, "MTCH", 4)) mtch=s;
		if(!memcmp(row, "BLOB", 4)) blob=s;
		if(!memcmp(row, "ENTR", 4)) entr=s;
		if(!memcmp(row, "CUES", 4)) cues=s;
		if(!memcmp(row, "FILE", 4)) filesec=s;
	}
	if(mtch.len!=32 || entr.len!=24 || blob.len<8 ||
	   !read_at(&fp, mtch.off, m, 32) || !read_at(&fp, entr.off, e, 24) ||
	   !read_at(&fp, blob.off, b, 8)) goto done;
	if(le32(b)!=0x02800000u || (blob_size=le32(b+4))>PACK_MAX ||
	   blob_size!=blob.len-8) goto done;
	entry_fad = le32(e);
	if(cues.len){
		if(cues.len<8 || !read_at(&fp, cues.off, cr, 8)) goto done;
		cue_offset=le32(cr);
		cue_count=le32(cr+4);
		if(cue_count>64 || cues.len!=8+cue_count*12 || blob_size<8 || cue_offset>blob_size-8) goto done;
		for(u32 i=0; i<cue_count; i++){
			u8 rec[12];
			if(!read_at(&fp, cues.off+8+i*12, rec, 12)) goto done;
			cue_map[i].start=le32(rec);
			cue_map[i].end=le32(rec+4);
			cue_map[i].id=le32(rec+8);
			if(cue_map[i].start>=cue_map[i].end || !cue_map[i].id) goto done;
		}
	}
	if(filesec.len){
		if(filesec.len<4 || !read_at(&fp, filesec.off, cr, 4)) goto done;
		file_count=le32(cr);
		if(file_count>256 || filesec.len<4+file_count*(16+2048)) goto done;
		for(u32 i=0; i<file_count; i++){
			u8 rec[16];
			if(!read_at(&fp, filesec.off+4+i*16, rec, 16)) goto done;
			file_map[i].fad=le32(rec);
			file_map[i].original_crc=le32(rec+4);
			file_map[i].new_crc=le32(rec+8);
			file_map[i].data_off=le32(rec+12);
			if(file_map[i].data_off<4+file_count*16 ||
			   file_map[i].data_off>filesec.len-2048 ||
			   file_map[i].fad==entry_fad) goto done;
			for(u32 j=0; j<i; j++)
				if(file_map[j].fad==file_map[i].fad) goto done;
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
	/* A wrong source sector rejects the whole pack before the hook is armed. */
	for(u32 i=0; i<file_count; i++){
		if(disc_read(file_map[i].fad, sector)) goto done;
		data=sector+(sector[15]==2?24:16);
		if((~crc_part(0xffffffffu, data, 2048))!=file_map[i].original_crc)
			goto done;
		if(!read_at(&fp, filesec.off+file_map[i].data_off, replacement, 2048) ||
		   (~crc_part(0xffffffffu, replacement, 2048))!=file_map[i].new_crc)
			goto done;
	}
	/* The address is published only after the full blob has been copied. */
	for(u32 pos=0; pos<blob_size; ){
		u32 n=blob_size-pos;
		if(n>4096) n=4096;
		if(!read_at(&fp, blob.off+8+pos, (void *)(TRANS_ADDR+pos), n)) goto done;
		pos+=n;
	}
	active=1;
	strcpy(pack_path, path);
	ok=0;
	printk("trans: loaded %s, %u bytes\n", path, blob_size);
done:
	fs_lock(); f_close(&fp); fs_unlock();
	if(ok) { trans_reset(); printk("trans: ignored %s (invalid or wrong disc)\n", path); }
	return ok;
}

int trans_load(const char *image_path)
{
	char path[PATH_LEN];
	int n=strlen(image_path);
	if(n>4 && n+1<PATH_LEN){
		strcpy(path, image_path);
		strcpy(path+n-4, ".eng");
		if(trans_load_file(path)==0) return 0;
	}
	/* SD-card fallback: product ID and exact IP version. */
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
	return trans_load_file(path);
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
	for(u32 i=0; i<file_count; i++){
		if(fad!=file_map[i].fad) continue;
		FIL fp;
		fs_lock();
		int opened=f_open(&fp, pack_path, FA_READ)==FR_OK;
		fs_unlock();
		if(!opened) break;
		int good=read_at(&fp, filesec.off+file_map[i].data_off, replacement, 2048);
		fs_lock(); f_close(&fp); fs_unlock();
		if(good && (~crc_part(0xffffffffu, replacement, 2048))==file_map[i].new_crc){
			memcpy(data, replacement, 2048);
			LOG(2, "trans: FILE replaced FAD %u\n", fad);
		}else
			printk("trans: replacement read failed at FAD %u\n", fad);
		break;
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
