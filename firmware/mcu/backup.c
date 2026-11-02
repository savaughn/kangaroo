/*
 * The emulated backup cartridge: a 512 KB card image in cart SDRAM, and its
 * saves as .BUP files on the SD card. See firmware/fpga/SAVES.md.
 *
 * The FPGA serves the image on CS1 (BK_ADDR: card byte k is the odd byte at
 * 2k+1). The MCU builds it from /SAROO/BACKUP/<product id>/NAME.BUP when the
 * game is mounted, and writes changed saves back to those files. It never
 * trusts the card: a save that does not parse is left alone, and nothing is
 * deleted unless the card still carries the format signature.
 *
 * Layout of a card of 1024 blocks of 0x200 bytes (all numbers big endian):
 *   block 0   'BackUpRam Format', 32 times; block 1 zero (reserved)
 *   a save    u32 0x80000000, name (11) at 4, language at 0x0f, comment (10)
 *             at 0x10, date u32 at 0x1a, data size u32 at 0x1e, then the
 *             stream. Every later block of the save has a 4-byte zero
 *             header and then the stream. The stream is, over the blocks in
 *             order (first block from 0x22, the others from 4): a u16 for
 *             every block of the save but the first, a u16 zero, the data.
 *   free      a block no save refers to. The BIOS removes a save by zeroing
 *             the first word of its first block, so stale blocks stay.
 *
 * A .BUP is a 64-byte header ("Vmem", name at 0x10, comment at 0x1c,
 * language at 0x27, date at 0x28 and 0x34, size at 0x2c) and the data.
 *
 * A flush replaces one file at a time: NAME.tmp is written and its size
 * checked, FLUSH.JNL names the save, NAME.BUP becomes NAME.bak, NAME.tmp becomes
 * NAME.BUP, FLUSH.JNL goes. bk_mount() finishes or undoes a cut from that.
 */
#include "fw.h"
#include "rtx_os.h"

#define BK_DIR    "/SAROO/BACKUP"
#define BK_BLK    0x200
#define BK_NBLK   1024
#define BK_FLAG   0x80000000u
#define BK_MAXS   96
#define BK_SETTLE_US 300000      /* no card write for this long: flush (not while data is streaming) */

/* Between the save files, and between the chunks of one, the file system lock
 * is free, so the drive thread's sector reads go on. */
#define LK(x)  ({ fs_lock(); FRESULT r_ = (x); fs_unlock(); r_; })
#define CARD(k) (*(volatile u8 *)(BK_ADDR + 2*(u32)(k) + 1))

int bk_on;
static int bk_ro, bk_dir_ok, bk_pend;
static u32 bk_t;
static u16 bk_c;
static osMutexId_t bk_mtx;

typedef struct { char name[12]; u32 crc; u8 seen, sfx; } ENT;
typedef struct { u32 first, n, dsize; } SAVE;
static ENT ent[BK_MAXS];
static int nent;
static u8 used[BK_NBLK/8];
static u8 iob[BK_BLK];
static u8 hd[64];
static char dir[32];
static FIL fp;
static FILINFO fno;

static u32 cg(u32 k) { return CARD(k); }
static u32 cbe16(u32 k) { return cg(k)<<8 | cg(k+1); }
static u32 cbe32(u32 k) { return cbe16(k)<<16 | cbe16(k+2); }
static u32 cbuf32(const u8 *p) { return p[0]<<24 | p[1]<<16 | p[2]<<8 | p[3]; }
static int tst(u32 b) { return used[b>>3]>>(b&7) & 1; }
static void setu(u32 b, int v)
{
	if(v) used[b>>3] |= 1<<(b&7);
	else  used[b>>3] &= ~(1<<(b&7));
}

/* The stream: byte p of the save starting at block first, as a card byte index. */
static u32 spos(u32 first, u32 p);
static u32 chblk(u32 first, u32 j)
{
	return j? cbe16(spos(first, 2*(j-1))) : first;
}
static u32 spos(u32 first, u32 p)
{
	if(p < BK_BLK-0x22)
		return first*BK_BLK + 0x22 + p;
	p -= BK_BLK-0x22;
	return chblk(first, 1+p/(BK_BLK-4))*BK_BLK + 4 + p%(BK_BLK-4);
}

static void sio(u32 first, u32 p, u8 *d, u32 n, int wr)
{
	u32 a = 0, i;
	for(i=0; i<n; i++, p++){
		if(!i || !(a&(BK_BLK-1)))      /* first byte, or the last block ended */
			a = spos(first, p);
		if(wr) CARD(a) = d[i];
		else   d[i] = cg(a);
		a++;
	}
}

/* Blocks a save of dsize bytes takes, or 0 if more than the card has. */
static u32 blocks_for(u32 dsize)
{
	u32 n;
	if(dsize > (BK_NBLK-2)*BK_BLK)
		return 0;
	for(n=1; n<BK_NBLK-1; n++)
		if((BK_BLK-0x22) + (n-1)*(BK_BLK-4) >= 2*n + dsize)
			return n;
	return 0;
}

/* Checks the save starting at block b and claims its blocks in used[]. A save
 * that fails keeps its claims: a later save that shares a block is left alone too. */
static int sv_check(SAVE *s, u32 b)
{
	u32 n = 1, v;

	s->first = b;
	s->dsize = cbe32(b*BK_BLK + 0x1e);
	setu(b, 1);
	for(;;){
		v = cbe16(spos(b, 2*(n-1)));
		if(!v)
			break;
		if(v<2 || v>=BK_NBLK || tst(v))
			return -1;
		setu(v, 1);
		n++;
	}
	v = blocks_for(s->dsize);
	s->n = n;
	return v && n>=v? 0 : -1;
}

/* Where the header fields are: card offset, .BUP offset, length. The first
 * two are text, which ends at a NUL. */
static const u8 fld[5][3] = {
	{4, 0x10, 11}, {0x10, 0x1c, 10}, {0x0f, 0x27, 1}, {0x1a, 0x28, 4}, {0x1e, 0x2c, 4} };

/* The .BUP header of the save at block b (the name comes out NUL padded). */
static void bup_head(u8 *h, u32 b)
{
	u32 k = b*BK_BLK, f, i;
	memset(h, 0, 64);
	memcpy(h, "Vmem", 4);
	for(f=0; f<5; f++)
		for(i=0; i<fld[f][2]; i++){
			u8 c = cg(k + fld[f][0] + i);
			if(f<2 && !c)
				break;
			h[fld[f][1]+i] = c;
		}
	memcpy(h+0x34, h+0x28, 4);
}

/* Bytes off.. of the .BUP of save s. */
static void bup_read(const SAVE *s, u32 off, u8 *d, u32 n)
{
	if(off < 64){
		u32 c = n<64-off? n : 64-off;
		bup_head(hd, s->first);
		memcpy(d, hd+off, c);
		d += c; n -= c; off += c;
	}
	if(n)
		sio(s->first, 2*s->n + off-64, d, n, 0);
}

/* The 64 + dsize bytes of s's .BUP in chunks: through the CRC (c), or into fp (wr). */
static u32 sv_crc(const SAVE *s)
{
	u32 off, c = 0xffffffff, n, total = 64 + s->dsize;
	for(off=0; off<total; off+=n){
		n = total-off<BK_BLK? total-off : BK_BLK;
		bup_read(s, off, iob, n);
		c = fw_crc32(c, iob, n);
	}
	return c;
}

/* The file name NAME<ext> for a 12-byte save name: letters, digits, - and _
 * stay, anything else (FAT does not take every character) becomes _. */
static char *fname(char *o, const char *name, const char *ext)
{
	char *p = o;
	int i;
	for(i=0; i<11 && name[i]; i++){
		unsigned char c = name[i];
		*p++ = (c>='0' && c<='9') || ((c|32)>='a' && (c|32)<='z') || c=='-' || c=='_'? c : '_';
	}
	if(!i) *p++ = '_';
	strcpy(p, ext);
	return o;
}

/* The file stem of a save: fname() of its name, then ~sfx if another file
 * has the name already (A B and A_B, Abc and ABC, or a file we left alone). */
static char *stem(char *o, const ENT *e)
{
	char x[3] = {'~', e->sfx, 0};
	return fname(o, e->name, e->sfx? x : "");
}

static char *mkpath(char *p, const char *st, const char *ext)
{
	return strcat(strcat(strcat(strcpy(p, dir), "/"), st), ext);
}

/* The next three need the file system lock. */
static int rename_ext(const char *st, const char *a, const char *b)
{
	char p[48], q[48];
	return f_rename(mkpath(p, st, a), mkpath(q, st, b));
}

static void unlink_ext(const char *st, const char *ext)
{
	char p[48];
	f_unlink(mkpath(p, st, ext));
}

/* Writes the .BUP of s to NAME.tmp; ok only if the file closed with all of it. */
static int write_tmp(const char *st, const SAVE *s)
{
	char p[48];
	FILINFO fi;
	UINT n, w;
	u32 off, total = 64 + s->dsize;
	int ok = 1;

	mkpath(p, st, ".tmp");
	if(LK(f_open(&fp, p, FA_WRITE|FA_CREATE_ALWAYS)))
		return -1;
	for(off=0; ok && off<total; off+=n){
		n = total-off<BK_BLK? total-off : BK_BLK;
		bup_read(s, off, iob, n);
		ok = LK(f_write(&fp, iob, n, &w))==FR_OK && w==n;
	}
	ok = LK(f_close(&fp))==FR_OK && ok && LK(f_stat(p, &fi))==FR_OK && fi.fsize==total;
	if(!ok)
		LK(f_unlink(p));
	return ok? 0 : -1;
}

/* Puts s in place of NAME.BUP (s NULL: takes the file away). The old one
 * stays as NAME.bak. FLUSH.JNL is there from before the first change to the
 * live file until the last. */
static int put_file(const ENT *en, const SAVE *s)
{
	char p[48], st[16];
	FILINFO fi;
	UINT w;
	int had, r = -1;

	stem(st, en);
	if(s && write_tmp(st, s))
		return -1;
	fs_lock();
	if(!s)
		unlink_ext(st, ".tmp");              /* a partial one must not look complete to recover() */
	had = f_stat(mkpath(p, st, ".BUP"), &fi)==FR_OK;
	if(f_open(&fp, mkpath(p, "FLUSH", ".JNL"), FA_WRITE|FA_CREATE_ALWAYS)==FR_OK){
		f_write(&fp, st, strlen(st), &w);
		f_write(&fp, "\n", 1, &w);
		f_close(&fp);
	}
	if(had){
		unlink_ext(st, ".bak");
		if(rename_ext(st, ".BUP", ".bak"))
			goto out;
	}
	if(s && rename_ext(st, ".tmp", ".BUP")){
		if(had)
			rename_ext(st, ".bak", ".BUP");
		goto out;
	}
	r = 0;
out:
	f_unlink(mkpath(p, "FLUSH", ".JNL"));
	if(r && s)
		unlink_ext(st, ".tmp");
	fs_unlock();
	return r;
}

/* A cut left FLUSH.JNL (the lock is held): the .tmp it names was complete, so
 * go forward; with no .tmp and no .BUP, the .bak is the save, so go back. */
static void recover(void)
{
	char p[48], nm[16];
	FILINFO fi;
	UINT r = 0;

	if(f_open(&fp, mkpath(p, "FLUSH", ".JNL"), FA_READ)==FR_OK){
		f_read(&fp, nm, 15, &r);
		f_close(&fp);
		if(r>1 && r<=14 && nm[r-1]=='\n'){
			nm[r-1] = 0;
			if(f_stat(mkpath(p, nm, ".tmp"), &fi)==FR_OK){
				if(f_stat(mkpath(p, nm, ".BUP"), &fi)==FR_OK){
					unlink_ext(nm, ".bak");
					rename_ext(nm, ".BUP", ".bak");
				}
				rename_ext(nm, ".tmp", ".BUP");
			}else if(f_stat(mkpath(p, nm, ".BUP"), &fi)!=FR_OK)
				rename_ext(nm, ".bak", ".BUP");
			printk("backup: recovered %s\n", nm);
		}
		f_unlink(mkpath(p, "FLUSH", ".JNL"));
	}
}

static int ent_find(const u8 *name12)
{
	int i;
	for(i=0; i<nent; i++)
		if(!memcmp(ent[i].name, name12, 12))
			return i;
	return -1;
}

static int same_name(const char *a, const char *b)
{
	for(; *a && *b; a++, b++)
		if((*a|32) != (*b|32) && *a != *b)
			return 0;
	return *a == *b;
}

/* The suffix of save name's file fn: 0 none, '1'-'9', or -1 if fn is not its file. */
static int fn_sfx(const char *fn, const char *name)
{
	char w[20];
	ENT t;
	int i;

	memcpy(t.name, name, 12);
	for(i=0; i<10; i++){
		t.sfx = i? '0'+i : 0;
		if(same_name(fn, strcat(stem(w, &t), ".BUP")))
			return t.sfx;
	}
	return -1;
}

/* Reads file fn of the folder into the card (the lock is held). 0: loaded
 * or left alone, -1: an I/O error, so the folder cannot be trusted. */
static int load_file(const char *fn)
{
	char p[48];
	UINT r;
	u32 dsize, n, b, first, k, i, j, nfree = 0, off;
	int sfx = -1;
	SAVE s;

	if(strlen(fn) > 17){                   /* NAME~1.BUP at most: not ours, and too long for p */
		printk("backup: %s left alone\n", fn);
		return 0;
	}
	if(f_open(&fp, strcat(strcat(strcpy(p, dir), "/"), fn), FA_READ))
		return -1;
	if(f_read(&fp, hd, 64, &r)!=FR_OK || r!=64){
		f_close(&fp);
		return -1;
	}
	dsize = cbuf32(hd+0x2c);
	for(i=0, j=0; i<12; i++){              /* name: nothing after the NUL */
		if(j || i==11) hd[0x10+i] = 0;
		else if(!hd[0x10+i]) j = 1;
	}
	for(b=2; b<BK_NBLK; b++)
		nfree += !tst(b);
	n = blocks_for(dsize);
	if(memcmp(hd, "Vmem", 4) || f_size(&fp)!=64+dsize || (sfx = fn_sfx(fn, (char *)hd+0x10))<0
	   || ent_find(hd+0x10)>=0 || nent==BK_MAXS || !n || n>nfree){
		f_close(&fp);
		printk("backup: %s left alone\n", fn);
		return 0;
	}
	for(first=2; tst(first); first++);
	setu(first, 1);
	k = first*BK_BLK;
	CARD(k) = 0x80;
	memcpy(ent[nent].name, hd+0x10, 12);
	ent[nent].sfx = sfx;
	for(i=0; i<5; i++)
		for(j=0; j<fld[i][2]; j++)
			CARD(k + fld[i][0] + j) = hd[fld[i][1]+j];
	for(j=1, b=first; j<n; j++){
		u8 e[2];
		while(tst(b)) b++;
		setu(b, 1);
		e[0] = b>>8; e[1] = b;
		sio(first, 2*(j-1), e, 2, 1);
	}
	for(off=0; off<dsize; off+=r){
		UINT want_n = dsize-off<BK_BLK? dsize-off : BK_BLK;
		if(f_read(&fp, iob, want_n, &r)!=FR_OK || r!=want_n){
			CARD(k) = 0;                   /* not a save any more */
			f_close(&fp);
			return -1;
		}
		sio(first, 2*n + off, iob, r, 1);
	}
	f_close(&fp);
	s.first = first; s.n = n; s.dsize = dsize;
	ent[nent].crc = sv_crc(&s);
	nent++;
	return 0;
}

/* The FPGA has the backup window if 0x30 reads as its flag, not the 0xffff
 * the stock bitstream gives for an unmapped register. */
int bk_supported(void)
{
	return (BK_STAT & 0xfffe)==0;
}

static void lock(void)
{
	if(!bk_mtx)
		bk_mtx = osMutexNew(NULL);
	osMutexAcquire(bk_mtx, osWaitForever);
}

/* Builds the card for the game with product id: formats it, then loads the
 * folder. 0 with the card on (read-only if the folder could not be read). */
int bk_mount(const char *id)
{
	DIR dj;
	u32 i;
	int r, ro = 0;

	if(!id[0])
		return -1;
	lock();
	bk_on = 0;
	for(i=0; i<0x40000; i++)
		((volatile u32 *)BK_ADDR)[i] = 0;
	for(i=0; i<BK_BLK; i++)
		CARD(i) = "BackUpRam Format"[i&15];
	memset(used, 0, sizeof(used));
	used[0] = 3;
	nent = bk_pend = bk_dir_ok = 0;
	fname(strcpy(dir, BK_DIR "/") + sizeof(BK_DIR), id, "");
	fs_lock();
	r = f_opendir(&dj, dir);
	if(r==FR_OK){
		bk_dir_ok = 1;
		recover();
		while(!ro){
			if(f_readdir(&dj, &fno)!=FR_OK){
				ro = -1;
				break;
			}
			if(!fno.fname[0])
				break;
			i = strlen(fno.fname);
			if(fno.fattrib & AM_DIR)
				continue;
			if(i>4 && same_name(fno.fname+i-4, ".bup"))
				ro = load_file(fno.fname);
		}
		f_closedir(&dj);
	}else if(r!=FR_NO_PATH && r!=FR_NO_FILE)
		ro = -1;
	fs_unlock();
	bk_ro = ro? 1 : 0;
	bk_on = 1;
	BK_STAT = 1;
	printk("backup: %s: %d saves%s\n", dir, nent, bk_ro? " READ ONLY" : "");
	osMutexRelease(bk_mtx);
	return 0;
}

/* Gives the new save n a file stem no other save has and no file in the folder
 * (one we left alone, say) is using. 0: done, -1: all ten are taken. */
static int pick_sfx(ENT *n)
{
	char a[20], b[48];
	int i, k;

	for(i=0; i<10; i++){
		n->sfx = i? '0'+i : 0;
		strcat(stem(a, n), ".BUP");
		for(k=0; k<nent; k++)
			if(same_name(a, strcat(stem(b, &ent[k]), ".BUP")))
				break;
		if(k==nent && LK(f_stat(strcat(strcat(strcpy(b, dir), "/"), a), &fno))!=FR_OK){
			if(i)
				printk("backup: name taken, %s goes to %s\n", n->name, a);
			return 0;
		}
	}
	return -1;
}

/* Writes what changed on the card to the folder. */
static void flush_locked(void)
{
	SAVE s;
	u32 b, crc;
	int i, e;

	bk_pend = 0;
	BK_STAT = 1;
	e = bk_ro;
	for(i=0; i<16; i++)
		if(cg(i) != (u8)"BackUpRam Format"[i])
			e = 2;
	if(e){
		printk("backup: not flushed (%s)\n", e>1? "card not formatted" : "read only");
		return;
	}
	if(!bk_dir_ok){
		LK(f_mkdir(BK_DIR));
		e = LK(f_mkdir(dir));
		bk_dir_ok = e==FR_OK || e==FR_EXIST;
	}
	memset(used, 0, sizeof(used));
	used[0] = 3;
	for(i=0; i<nent; i++)
		ent[i].seen = 0;
	for(b=2; b<BK_NBLK; b++){
		if(tst(b) || cbe32(b*BK_BLK)!=BK_FLAG)
			continue;
		bup_head(hd, b);
		e = ent_find(hd+0x10);
		if(e>=0)
			ent[e].seen = 1;
		if(sv_check(&s, b)){
			printk("backup: %s unreadable, left alone\n", hd+0x10);
			continue;
		}
		crc = sv_crc(&s);
		if(e>=0 && ent[e].crc==crc)
			continue;
		if(e<0){
			if(nent==BK_MAXS)
				continue;
			e = nent;
			memcpy(ent[e].name, hd+0x10, 12);
			if(pick_sfx(&ent[e])){
				printk("backup: %s NOT written (no free file name)\n", ent[e].name);
				continue;
			}
			nent++;
			ent[e].seen = 1;
			ent[e].crc = ~crc;               /* until it is written */
		}
		if(put_file(&ent[e], &s)==0){
			ent[e].crc = crc;
			printk("backup: wrote %s\n", ent[e].name);
		}else
			printk("backup: %s NOT written\n", ent[e].name);
	}
	for(i=0; i<nent; i++){
		if(ent[i].seen || put_file(&ent[i], NULL))
			continue;
		printk("backup: %s removed (.bak kept)\n", ent[i].name);
		ent[i--] = ent[--nent];
	}
}

void bk_flush(void)
{
	if(!bk_on)
		return;
	lock();
	flush_locked();
	osMutexRelease(bk_mtx);
}

/* Menu is back (Reset, or a new mount): flush for good and take the card off. */
void bk_off(void)
{
	bk_flush();
	bk_on = 0;
}

/* Main loop, every 10 ms: flush once the card has been quiet for a moment,
 * but not while the drive reads data (the SD card is shared). */
void bk_poll(void)
{
	u32 t;
	u16 c;

	if(!bk_on || bk_ro || !(BK_STAT&1))
		return;
	c = BK_CNT;
	t = now_us();
	if(!bk_pend){
		bk_pend = 1;
		bk_c = c;
		bk_t = t;
	}
	if(c != bk_c){
		bk_c = c;
		bk_t = t;
	}
	if((s32)(t-bk_t) < BK_SETTLE_US || drive_streaming())
		return;
	if(osMutexAcquire(bk_mtx, 0)==osOK){
		flush_locked();
		osMutexRelease(bk_mtx);
	}
}
