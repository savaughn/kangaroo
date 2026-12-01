/*
 * Disc images: .cue (one or many .bin files) and .iso.
 *
 * Every sector comes back as 2352 raw bytes. 2048- and 2336-byte images get
 * a synthesised sync pattern and header, so the CD-block layer only deals
 * with one format.
 */
#include "fw.h"

DISC disc;
int disc_ready;
/* Sectors a pack's XTND section appends to the first (data) track. */
static u32 disc_extra;

/******************************************************************************/
/* Open files: two cached handles with fast-seek tables */

#define NCACHE   2
#define CLMT_LEN 256

static FIL fc[NCACHE];
static int fc_id[NCACHE] = {-1, -1};
static DWORD fc_clmt[NCACHE][CLMT_LEN];
static int fc_next;

static void cache_close(void)
{
	for(int i=0; i<NCACHE; i++){
		if(fc_id[i]>=0)
			f_close(&fc[i]);
		fc_id[i] = -1;
	}
}

static FIL *cache_get(int id)
{
	for(int i=0; i<NCACHE; i++){
		if(fc_id[i]==id)
			return &fc[i];
	}

	int i = fc_next;
	fc_next = (fc_next+1)%NCACHE;
	if(fc_id[i]>=0)
		f_close(&fc[i]);
	fc_id[i] = -1;

	if(f_open(&fc[i], disc.files[id], FA_READ)!=FR_OK){
		printk("disc: can't open %s\n", disc.files[id]);
		return NULL;
	}
	/* Fast seek: the link map makes random seeks O(1) on fragmented FAT32. */
	fc_clmt[i][0] = CLMT_LEN;
	fc[i].cltbl = fc_clmt[i];
	if(f_lseek(&fc[i], CREATE_LINKMAP)!=FR_OK)
		fc[i].cltbl = NULL;
	fc_id[i] = id;
	return &fc[i];
}

/******************************************************************************/
/* Cue parsing */

typedef struct {
	int num;
	int file;
	int secsize;
	int audio;
	int mode2;
	int idx0, idx1;    /* frames into the file, -1 if absent */
	int pregap;        /* frames not stored in the file */
} CUETRACK;

static CUETRACK ct[MAX_TRACKS];

static char *skip_ws(char *p)
{
	while(*p==' ' || *p=='\t')
		p++;
	return p;
}

static int word_is(char **pp, const char *w)
{
	char *p = *pp;
	int n = strlen(w);
	for(int i=0; i<n; i++){
		int c = p[i];
		if(c>='a' && c<='z') c -= 32;
		if(c!=w[i])
			return 0;
	}
	if(p[n]!=' ' && p[n]!='\t' && p[n]!=0)
		return 0;
	*pp = skip_ws(p+n);
	return 1;
}

static int parse_msf(char *p)
{
	int v[3] = {0, 0, 0};
	for(int i=0; i<3; i++){
		while(*p>='0' && *p<='9'){
			v[i] = v[i]*10 + (*p-'0');
			p++;
		}
		if(*p==':') p++;
	}
	return v[0]*4500 + v[1]*75 + v[2];
}

static int parse_int(char *p)
{
	int v = 0;
	while(*p>='0' && *p<='9'){
		v = v*10 + (*p-'0');
		p++;
	}
	return v;
}

/* dir is the cue's directory with a trailing '/' */
static int parse_cue(char *text, const char *dir)
{
	int nt = 0, nf = 0;
	char *line = text;

	while(*line){
		char *end = line;
		while(*end && *end!='\n' && *end!='\r')
			end++;
		char save = *end;
		*end = 0;

		char *p = skip_ws(line);
		if(word_is(&p, "FILE")){
			char name[PATH_LEN];
			int n = 0;
			if(*p=='"'){
				p++;
				while(*p && *p!='"' && n<PATH_LEN-1)
					name[n++] = *p++;
			}else{
				while(*p && *p!=' ' && *p!='\t' && n<PATH_LEN-1)
					name[n++] = *p++;
			}
			name[n] = 0;
			if(nf>=MAX_TRACKS)
				return -1;
			int dl = strlen(dir);
			if(dl+n>=PATH_LEN)
				return -1;
			strcpy(disc.files[nf], dir);
			strcpy(disc.files[nf]+dl, name);
			nf++;
		}else if(word_is(&p, "TRACK")){
			if(nt>=MAX_TRACKS || nf==0)
				return -1;
			CUETRACK *t = &ct[nt++];
			memset(t, 0, sizeof(*t));
			t->num = parse_int(p);
			t->file = nf-1;
			t->idx0 = t->idx1 = -1;
			while(*p && *p!=' ' && *p!='\t') p++;
			p = skip_ws(p);
			if(word_is(&p, "AUDIO")){
				t->audio = 1; t->secsize = 2352;
			}else if(word_is(&p, "MODE1/2048")){
				t->secsize = 2048;
			}else if(word_is(&p, "MODE1/2352")){
				t->secsize = 2352;
			}else if(word_is(&p, "MODE2/2352")){
				t->secsize = 2352; t->mode2 = 1;
			}else if(word_is(&p, "MODE2/2336")){
				t->secsize = 2336; t->mode2 = 1;
			}else{
				printk("cue: unsupported track type: %s\n", p);
				return -1;
			}
		}else if(word_is(&p, "INDEX")){
			if(nt==0)
				return -1;
			int idx = parse_int(p);
			while(*p && *p!=' ' && *p!='\t') p++;
			int f = parse_msf(skip_ws(p));
			if(idx==0) ct[nt-1].idx0 = f;
			if(idx==1) ct[nt-1].idx1 = f;
		}else if(word_is(&p, "PREGAP")){
			if(nt==0)
				return -1;
			ct[nt-1].pregap = parse_msf(p);
		}

		*end = save;
		line = end;
		while(*line=='\n' || *line=='\r')
			line++;
	}

	if(nt==0)
		return -1;
	disc.nfiles = nf;
	return nt;
}

/* Turn file-relative indexes into FADs. See DESIGN.md for the layout rules. */
static int layout_tracks(int nt)
{
	u32 pos = 150 - ct[0].idx1 - ct[0].pregap;
	int i = 0;

	while(i<nt){
		int f = ct[i].file;
		int j = i;
		while(j<nt && ct[j].file==f)
			j++;

		FILINFO fno;
		if(f_stat(disc.files[f], &fno)!=FR_OK){
			printk("disc: missing %s\n", disc.files[f]);
			return -1;
		}
		int secsize = ct[i].secsize;
		u32 frames = fno.fsize/secsize;
		u32 fbase = pos;
		u32 gap = 0;

		for(int k=i; k<j; k++){
			CUETRACK *c = &ct[k];
			TRACK *t = &disc.tr[k];
			if(c->idx1<0)
				return -1;
			int first = (c->idx0>=0)? c->idx0 : c->idx1;

			gap += c->pregap;
			t->fad     = fbase + gap + c->idx1;
			t->store0  = fbase + gap + first;
			t->fad_pre = t->store0 - c->pregap;
			t->foff    = first*secsize;
			t->secsize = c->secsize;
			t->audio   = c->audio;
			t->ctl     = c->audio? 0x01 : 0x41;
			t->file    = f;
			if(k+1<j){
				int nfirst = (ct[k+1].idx0>=0)? ct[k+1].idx0 : ct[k+1].idx1;
				t->store_end = fbase + gap + nfirst;
			}else{
				t->store_end = fbase + gap + frames;
			}
		}
		pos = fbase + gap + frames;
		i = j;
	}

	disc.ntracks = nt;
	disc.leadout = pos;
	return 0;
}

/******************************************************************************/

static int ends_with(const char *s, const char *ext)
{
	int ls = strlen(s), le = strlen(ext);
	if(ls<le)
		return 0;
	for(int i=0; i<le; i++){
		int c = s[ls-le+i];
		if(c>='A' && c<='Z') c += 32;
		if(c!=ext[i])
			return 0;
	}
	return 1;
}

static int open_iso(const char *path)
{
	FILINFO fno;
	if(f_stat(path, &fno)!=FR_OK)
		return -1;

	strcpy(disc.files[0], path);
	disc.nfiles = 1;

	TRACK *t = &disc.tr[0];
	memset(t, 0, sizeof(*t));
	t->secsize = 2048;
	if((fno.fsize%2048)!=0 && (fno.fsize%2352)==0)
		t->secsize = 2352;
	t->fad = t->fad_pre = t->store0 = 150;
	t->store_end = 150 + fno.fsize/t->secsize;
	t->ctl = 0x41;
	disc.ntracks = 1;
	disc.leadout = t->store_end;
	return 0;
}

static u8 *scratch = (u8 *)0x24075000;   /* AXI SRAM, reachable by SD DMA */
/* Cue text: a 99-track cue with Redump's long file names runs past 8 KB
   (Cyberbots: 62 tracks, 8.5 KB). Top of AXI SRAM, free at mount time. */
static char *cuetext = (char *)0x24079000;
#define CUE_MAX 0x7000

/******************************************************************************/
/* Region-free boot
 *
 * The BIOS boots a disc only if the IP lists the console's area letter
 * (IP+0x40) and carries its area symbol: 32-byte entries, each a bra over
 * its text, right after the security code at IP+0xe00. SAROO skips these
 * checks by running its own copy of the BIOS's IP loader; we boot through the
 * stock BIOS, so when the console's area is missing the first letter and the
 * first entry are rewritten in the sectors we serve. */

int console_area;
static u8 region_letter;

static const struct { u8 code; char letter; const char *text; } areas[] = {
	{0x1, 'J', "For JAPAN."},
	{0x2, 'T', "For TAIWAN and PHILIPINES."},
	{0x4, 'U', "For USA and CANADA."},
	{0x5, 'B', "For BRAZIL."},
	{0x6, 'K', "For KOREA."},
	{0xa, 'A', "For ASIA PAL area."},
	{0xc, 'E', "For EUROPE."},
	{0xd, 'L', "For LATIN AMERICA."},
};

static int area_index(void)
{
	for(int i=0; i<(int)(sizeof(areas)/sizeof(areas[0])); i++)
		if(areas[i].code==console_area)
			return i;
	return -1;
}

static void area_entry(u8 *p, int a)
{
	const char *t = areas[a].text;
	p[0] = 0xa0; p[1] = 0x0e; p[2] = 0x00; p[3] = 0x09;  /* bra +32; nop */
	for(int i=4; i<32; i++)
		p[i] = *t? *t++ : ' ';
}

void disc_region_arm(void)
{
	static u8 sec[2352];
	int a = area_index();

	region_letter = 0;
	if(a<0 || disc_track_of(150)!=0 || disc.tr[0].audio)
		return;
	if(disc_read(150, sec))
		return;
	u8 *ip = sec+(sec[15]==2?24:16);
	if(memcmp(ip, "SEGA SEGASATURN ", 16))
		return;
	for(int i=0; i<16; i++)
		if(ip[0x40+i]==areas[a].letter)
			return;
	char codes[17];
	memcpy(codes, ip+0x40, 16);
	codes[16] = 0;
	if(disc_read(151, sec))
		return;
	ip = sec+(sec[15]==2?24:16)+0x600;   /* IP+0xe00 */
	if(ip[0]!=0xa0 || ip[1]!=0x0e || memcmp(ip+4, "For ", 4)){
		printk("region: area symbol not found; disc left as is\n");
		return;
	}
	region_letter = areas[a].letter;
	printk("region: disc areas \"%s\", console %c: patched\n", codes, region_letter);
}

static void region_patch(u32 fad, u8 *raw)
{
	u8 *data = raw+(raw[15]==2?24:16);
	if(fad==150)
		data[0x40] = region_letter;
	else if(fad==151)
		area_entry(data+0x600, area_index());
}

void disc_close(void)
{
	fs_lock();
	cache_close();
	fs_unlock();
	disc_ready = 0;
	disc.ntracks = 0;
	disc_extra = 0;
	region_letter = 0;
}

/* Append n sectors to track 1 (an all-data first track): every later track and
 * the leadout move by n, their file offsets stay. The new sectors read as
 * zero-filled Mode 1 sectors until a pack's FMAP replaces them. n=0 undoes it. */
int disc_extend(u32 n)
{
	if(!disc.ntracks || disc.tr[0].audio)
		return n? -1 : 0;
	if(n>0x40000u || disc.leadout-disc_extra+n>449850u)
		return -1;
	int d = (int)n-(int)disc_extra;
	for(int i=1; i<disc.ntracks; i++){
		TRACK *t = &disc.tr[i];
		t->fad += d; t->fad_pre += d; t->store0 += d; t->store_end += d;
	}
	disc.leadout += d;
	disc_extra = n;
	return 0;
}

/* First FAD after the stored sectors of track 1 and the number appended there. */
u32 disc_extra_start(void)
{
	return disc.ntracks? disc.tr[0].store_end : 0;
}
u32 disc_extra_count(void)
{
	return disc_extra;
}

int disc_open(const char *path)
{
	int retv = -1;

	disc_close();
	memset(&disc, 0, sizeof(disc));
	disc_extra = 0;

	fs_lock();
	if(ends_with(path, ".cue")){
		FIL fp;
		UINT rd;
		char *text = cuetext;
		if(f_open(&fp, path, FA_READ)==FR_OK){
			f_read(&fp, text, CUE_MAX-1, &rd);
			f_close(&fp);
			text[rd] = 0;

			char dir[PATH_LEN];
			strcpy(dir, path);
			char *slash = strrchr(dir, '/');
			if(slash) slash[1] = 0; else dir[0] = 0;

			int nt = parse_cue(text, dir);
			if(nt>0)
				retv = layout_tracks(nt);
		}
	}else{
		retv = open_iso(path);
	}
	fs_unlock();

	if(retv<0){
		printk("disc: can't use %s\n", path);
		disc.ntracks = 0;
		return -1;
	}

	disc_ready = 1;

	/* Product ID from the IP header, for per-game settings. */
	disc_read(150, scratch);
	u8 *ud = (scratch[15]==2)? scratch+24 : scratch+16;
	memset(disc.id, 0, sizeof(disc.id));
	if(memcmp(ud, "SEGA SEGASATURN ", 16)==0){
		memcpy(disc.id, ud+0x20, 10);
		for(int i=9; i>=0 && disc.id[i]==' '; i--)
			disc.id[i] = 0;
	}

	printk("disc: %s  %d tracks, leadout %d, id '%s'\n",
		path, disc.ntracks, disc.leadout, disc.id);
	for(int i=0; i<disc.ntracks; i++){
		TRACK *t = &disc.tr[i];
		LOG(2, "  T%02d %s fad=%d pre=%d store=%d..%d size=%d foff=%d\n", i+1,
			t->audio? "audio" : "data ", t->fad, t->fad_pre, t->store0, t->store_end,
			t->secsize, t->foff);
	}
	return 0;
}

int disc_track_of(u32 fad)
{
	if(disc.ntracks==0 || fad>=disc.leadout)
		return -1;
	for(int i=disc.ntracks-1; i>0; i--){
		if(fad>=disc.tr[i].fad_pre)
			return i;
	}
	return 0;
}

static int bcd(int v)
{
	return ((v/10)<<4) | (v%10);
}

static void make_header(u8 *raw, u32 fad, int mode)
{
	raw[0] = 0;
	memset(raw+1, 0xff, 10);
	raw[11] = 0;
	raw[12] = bcd(fad/4500);
	raw[13] = bcd((fad/75)%60);
	raw[14] = bcd(fad%75);
	raw[15] = mode;
}

int disc_read(u32 fad, u8 *raw)
{
	int ti = -1;

	for(int i=0; i<disc.ntracks; i++){
		if(fad>=disc.tr[i].store0 && fad<disc.tr[i].store_end){
			ti = i;
			break;
		}
	}

	if(ti<0){
		/* Pregap that is not in the file, or past the leadout. */
		memset(raw, 0, 2352);
		int t = disc_track_of(fad);
		if(t>=0 && !disc.tr[t].audio){
			make_header(raw, fad, 1);
			/* Sectors a pack appended to track 1 carry its replacement data. */
			if(t==0 && fad>=disc.tr[0].store_end && fad-disc.tr[0].store_end<disc_extra)
				trans_patch_sector(fad, raw);
		}
		return 0;
	}

	TRACK *t = &disc.tr[ti];
	u32 off = t->foff + (fad - t->store0)*t->secsize;
	u8 *dst = raw;
	if(t->secsize==2048){
		make_header(raw, fad, 1);
		memset(raw+2064, 0, 2352-2064);
		dst = raw+16;
	}else if(t->secsize==2336){
		make_header(raw, fad, 2);
		dst = raw+16;
	}

	fs_lock();
	FIL *fp = cache_get(t->file);
	UINT rd = 0;
	int retv = -1;
	if(fp && f_lseek(fp, off)==FR_OK && f_read(fp, dst, t->secsize, &rd)==FR_OK && rd==t->secsize)
		retv = 0;
	fs_unlock();

	if(retv)
		printk("disc: read error at fad %d\n", fad);
	else{
		trans_patch_sector(fad, raw);
		if(region_letter && (fad==150 || fad==151))
			region_patch(fad, raw);
	}
	return retv;
}

static void put_be32(u8 *p, u32 v)
{
	p[0] = v>>24; p[1] = v>>16; p[2] = v>>8; p[3] = v;
}

void disc_build_toc(u8 *toc)
{
	memset(toc, 0xff, 102*4);
	if(disc.ntracks==0)
		return;

	for(int i=0; i<disc.ntracks; i++)
		put_be32(toc+i*4, (disc.tr[i].ctl<<24) | disc.tr[i].fad);

	TRACK *first = &disc.tr[0];
	TRACK *last  = &disc.tr[disc.ntracks-1];
	put_be32(toc+99*4,  (first->ctl<<24) | (1<<16));
	put_be32(toc+100*4, (last->ctl<<24)  | (disc.ntracks<<16));
	put_be32(toc+101*4, (last->ctl<<24)  | disc.leadout);
}
