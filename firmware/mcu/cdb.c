/*
 * The CD block as the Saturn sees it: 200 sector buffers, 24 selectors
 * (filter + partition), the data FIFO and the command set.
 *
 * Commands run in the IRQ thread and never wait for the drive. Anything
 * that moves the pickup is handed to drive.c, which raises PEND, CSCT,
 * BFUL and EFLS when the drive actually gets there.
 */
#include "fw.h"

/******************************************************************************/

typedef struct {
	BLOCK *head, *tail;
	int num;
} PART;

typedef struct {
	u32 fad, range;
	u8 mode, chan, smmask, cimask, fid, smval, cival;
	u8 c_true, c_false;
} FILTER;

typedef struct {
	u32 lba, size;
	u8 unit, gap, fn, attr;
} FENTRY;

static BLOCK blk[MAX_BLOCKS];
static volatile int nfree;
static PART part[MAX_SELECTORS];
static FILTER flt[MAX_SELECTORS];

static int cddev = 0xff;
static int last_buffer = 0xff;
static int get_size = 2048, put_size = 2048;
static int saturn_auth, mpeg_auth;
static int actsize;
static int copy_error;
static int search_part, search_pos;
static u32 search_fad;
static int power_hold;

static u16 cr1, cr2, cr3, cr4;
static u16 rsp[4];        /* last response written: the RESP registers read back as CRs */

/* Transfer state */
enum { T_NONE, T_DATA, T_DEL, T_TOC, T_FINFO, T_SUBQ, T_SUBRW, T_PUT };
static int ttype;
static int t_part, t_spos, t_snum, t_done;   /* sectors queued so far */
static BLOCK *t_blk;
static BLOCK *t_del;        /* get-then-delete: sectors already out of the partition */
static int t_put_left;
static BLOCK *t_put_cur;
static int t_put_fill, t_put_words;

static u8 toc[408];
static u8 subq[24];
static u8 finfo[MAX_FILES*12];

/* File system */
static FENTRY fi[MAX_FILES];
static u32 root_lba, root_size;
static u32 cdir_lba, cdir_size;
static int pfid, pfnum, drend;
static int dir_state, dir_sel;

#define BUF_BASE 0x24002000

/******************************************************************************/
/* Blocks and partitions. Callers outside the IRQ thread hold PRIMASK. */

static BLOCK *alloc_block(void)
{
	int key = disable_irq();
	BLOCK *b = NULL;
	for(int i=0; i<MAX_BLOCKS; i++){
		if(blk[i].size<0){
			b = &blk[i];
			b->size = 0;
			b->next = NULL;
			nfree -= 1;
			break;
		}
	}
	restore_irq(key);
	return b;
}

static void free_block(BLOCK *b)
{
	int key = disable_irq();
	b->size = -1;
	b->next = NULL;
	nfree += 1;
	restore_irq(key);
	drive_wake();
}

int cdb_free_blocks(void)
{
	return nfree;
}

static void part_append(PART *p, BLOCK *b)
{
	int key = disable_irq();
	b->next = NULL;
	if(p->tail)
		p->tail->next = b;
	else
		p->head = b;
	p->tail = b;
	p->num += 1;
	restore_irq(key);
}

static BLOCK *part_get(PART *p, int index)
{
	BLOCK *b = p->head;
	while(b && index>0){
		b = b->next;
		index -= 1;
	}
	return b;
}

static void part_remove(PART *p, int index)
{
	int key = disable_irq();
	BLOCK *prev = NULL, *b = p->head;
	while(b && index>0){
		prev = b;
		b = b->next;
		index -= 1;
	}
	if(b){
		if(prev) prev->next = b->next; else p->head = b->next;
		if(p->tail==b) p->tail = prev;
		p->num -= 1;
		free_block(b);
	}
	restore_irq(key);
}

static void part_clear(PART *p)
{
	int key = disable_irq();
	BLOCK *b = p->head;
	while(b){
		BLOCK *n = b->next;
		free_block(b);
		b = n;
	}
	p->head = p->tail = NULL;
	p->num = 0;
	restore_irq(key);
}

static void filter_clear(FILTER *f)
{
	f->fad = f->range = 0;
	f->mode = f->chan = f->smmask = f->cimask = f->fid = f->smval = f->cival = 0;
}

/* Where the Saturn's bytes start, and how many, for the current sector length. */
static void set_payload(BLOCK *b, int audio)
{
	u8 *d = b->data;
	int mode = d[15];

	if(audio || get_size==2352){
		b->off = 0;  b->size = 2352;
	}else if(get_size==2340){
		b->off = 12; b->size = 2340;
	}else if(get_size==2336){
		b->off = 16; b->size = 2336;
	}else if(mode==2){
		b->off = 24;
		b->size = (d[18]&0x20)? 2324 : 2048;   /* form 2 / form 1 */
	}else{
		b->off = 16; b->size = 2048;
	}
}

/* Drive thread, PRIMASK held. */
int cdb_filter_sector(u32 fad, u8 *raw, int audio)
{
	if(cddev==0xff)
		return 1;

	int f = cddev, dest = 0xff;
	for(int guard=0; guard<MAX_SELECTORS; guard++){
		FILTER *ft = &flt[f];
		int ok = 1;
		if(!audio && raw[15]==2 && (ft->mode&0x1f)){
			int sh = 1;
			if((ft->mode&0x01) && raw[16]!=ft->fid) sh = 0;
			if((ft->mode&0x02) && raw[17]!=ft->chan) sh = 0;
			if((ft->mode&0x04) && (raw[18]&ft->smmask)!=ft->smval) sh = 0;
			if((ft->mode&0x08) && (raw[19]&ft->cimask)!=ft->cival) sh = 0;
			if(ft->mode&0x10) sh ^= 1;
			ok = sh;
		}
		if((ft->mode&0x40) && (fad<ft->fad || fad>=ft->fad+ft->range))
			ok = 0;
		if(ok){
			dest = ft->c_true;
			break;
		}
		if(ft->c_false==0xff || ft->c_false>=MAX_SELECTORS)
			return 1;
		f = ft->c_false;
	}
	if(dest>=MAX_SELECTORS)
		return 1;

	BLOCK *b = alloc_block();
	if(b==NULL){
		HIRQ = HIRQ_BFUL;
		return 2;
	}
	memcpy32(b->data, raw, 2352);
	b->fad = fad;
	if(!audio && raw[15]==2){
		b->fn = raw[16]; b->cn = raw[17]; b->sm = raw[18]; b->ci = raw[19];
	}else{
		b->fn = b->cn = b->sm = b->ci = 0;
	}
	set_payload(b, audio);
	part_append(&part[dest], b);
	last_buffer = dest;

	if(nfree==0)
		HIRQ = HIRQ_BFUL;
	return 0;
}

/******************************************************************************/
/* Responses */

static void reply(u16 r1, u16 r2, u16 r3, u16 r4)
{
	rsp[0] = r1; rsp[1] = r2; rsp[2] = r3; rsp[3] = r4;
	RESP1 = r1; RESP2 = r2; RESP3 = r3; RESP4 = r4;
}

static void report_to(int st, u32 fad)
{
	if(!disc_ready || drv.auth || drv.stopped){
		reply((st<<8) | 0xff, 0xffff, 0xffff, 0xffff);
		return;
	}
	int t = disc_track_of(fad);
	int ctl = 0xff, track = 0xff, index = 0xff;
	if(t>=0){
		ctl = disc.tr[t].ctl;
		track = t+1;
		index = (fad<disc.tr[t].fad)? 0 : 1;
	}
	reply((st<<8) | ((drv.flags&0xf)<<4) | (drv.repcnt&0xf), (ctl<<8) | track,
		(index<<8) | ((fad>>16)&0xff), fad&0xffff);
}

static void report(int st)
{
	report_to(st, drv.fad);
}

static int status(void)
{
	return drive_status();
}

static void cdb_log_tick(void);

/* Drive thread, every sector period. */
void cdb_periodic(void)
{
	cdb_log_tick();
	int key = disable_irq();
	if(!power_hold && (ST_STAT&STAT_IN_CMD)==0)
		report(status() | ST_PERI);
	restore_irq(key);
	if(!power_hold)
		HIRQ = HIRQ_SCDQ;
}

void cdb_report_disc_change(void)
{
	HIRQ = HIRQ_DCHG;
}

/* What a CD block looks like right after power-on. */
void cdb_power_on(void)
{
	int key = disable_irq();
	power_hold = 1;
	reply(( 0 <<8) | 'C', ('D'<<8) | 'B', ('L'<<8) | 'O', ('C'<<8) | 'K');
	HIRQ_CLR = 0xffff;
	HIRQ = 0x0be1;
	restore_irq(key);
}

/******************************************************************************/
/* FIFO */

static void fifo_reset(int put)
{
	u16 c = ST_CTRL & ~(STIRQ_DAT|FIFO_PUT);
	if(put) c |= FIFO_PUT;
	ST_CTRL = c | FIFO_RESET;
	ST_CTRL = c;
	FIFO_RCNT = 0;
	ST_STAT = STIRQ_DAT;
}

static int dat_on;

int cdb_dat_on(void)
{
	return dat_on;
}

static void fifo_irq(int on)
{
	dat_on = on;
	if(on){
		ST_STAT = STIRQ_DAT;
		ST_CTRL |= STIRQ_DAT;
	}else{
		ST_CTRL &= ~STIRQ_DAT;
		ST_STAT = STIRQ_DAT;
	}
}

static void fifo_push(const u8 *p, int bytes)
{
	for(int i=0; i<bytes; i+=2)
		FIFO_DATA = *(const u16 *)(p+i);
}

static u32 fifo_words_read(void)
{
	return ((FIFO_STAT&0xf000)<<4) | FIFO_RCNT;
}

static void trans_buffer(int type, const u8 *p, int bytes)
{
	ttype = type;
	fifo_reset(0);
	fifo_push(p, bytes);
	fifo_irq(1);
}

/* Take snum blocks starting at spos out of a partition, still linked. */
static BLOCK *part_unlink(PART *p, int spos, int snum)
{
	int key = disable_irq();
	BLOCK *prev = (spos>0)? part_get(p, spos-1) : NULL;
	BLOCK *first = prev? prev->next : p->head;
	BLOCK *last = first;
	for(int i=1; i<snum; i++)
		last = last->next;
	if(prev) prev->next = last->next; else p->head = last->next;
	if(p->tail==last) p->tail = prev;
	p->num -= snum;
	last->next = NULL;
	restore_irq(key);
	return first;
}

static void free_chain(BLOCK *b)
{
	while(b){
		BLOCK *n = b->next;
		free_block(b);
		b = n;
	}
}

static void trans_sectors(int type, int pt, int spos, int snum)
{
	ttype = type;
	t_part = pt;
	t_spos = spos;
	t_snum = snum;
	if(type==T_DEL){
		/* Like the real block (and Mednafen): the sectors leave the
		   partition now and are freed at end-transfer. */
		t_del = part_unlink(&part[pt], spos, snum);
		t_blk = t_del;
	}else{
		t_blk = part_get(&part[pt], spos);
	}
	fifo_reset(0);
	fifo_push(t_blk->data + t_blk->off, t_blk->size);
	t_done = 1;
	fifo_irq(1);
}

/* PUT: copy what the Saturn has written into blocks of put_size bytes,
   until the FIFO is empty. The FPGA doesn't hold the Saturn off when the
   FIFO is full, so a full FIFO here may mean lost words. */
static int t_put_flags;
#define PUT_FULL   1
#define PUT_NOBLK  2

static void put_drain(void)
{
	while(t_put_left>0){
		int stat = FIFO_STAT;
		if(stat&0x0800)
			t_put_flags |= PUT_FULL;
		int avail = (stat&0x0800)? 0x800 : (stat&0x07ff);
		if(avail==0)
			return;

		while(avail>0 && t_put_left>0){
			if(t_put_cur==NULL){
				t_put_cur = alloc_block();
				if(t_put_cur==NULL){
					t_put_flags |= PUT_NOBLK;
					return;
				}
				memset(t_put_cur->data, 0, 24);
				t_put_cur->data[15] = 2;  /* looks like Mode 2 Form 1 to set_payload */
				t_put_cur->fad = 0;
				t_put_cur->fn = t_put_cur->cn = t_put_cur->sm = t_put_cur->ci = 0;
				t_put_cur->off = (put_size==2048)? 24 : (put_size==2336)? 16 : (put_size==2340)? 12 : 0;
				t_put_cur->size = put_size;
				t_put_fill = 0;
			}
			*(u16 *)(t_put_cur->data + t_put_cur->off + t_put_fill) = FIFO_DATA;
			t_put_fill += 2;
			t_put_words += 1;
			avail -= 1;
			if(t_put_fill>=put_size){
				part_append(&part[t_part], t_put_cur);
				t_put_cur = NULL;
				t_put_left -= 1;
			}
		}
	}
}

/* IRQ thread: the FIFO drained below 256 words, emptied, or (PUT) filled. */
void cdb_trans_irq(void)
{
	if(ttype==T_PUT){
		put_drain();
		if(t_put_left==0)
			fifo_irq(0);
		else
			fifo_irq(1);
		return;
	}

	if((ttype==T_DATA || ttype==T_DEL) && t_done<t_snum && t_blk && t_blk->next){
		t_blk = t_blk->next;
		fifo_push(t_blk->data + t_blk->off, t_blk->size);
		t_done += 1;
		fifo_irq(1);
		HIRQ = HIRQ_SCDQ;
		return;
	}
	fifo_irq(0);
}

/******************************************************************************/
/* Commands */

static u32 track_pos(u32 tno_index, int end)
{
	int tno = (tno_index>>8)&0xff;
	int idx = tno_index&0xff;
	if(tno==0) tno = 1;
	if(tno>disc.ntracks) tno = disc.ntracks;
	TRACK *t = &disc.tr[tno-1];
	if(end){
		/* End of the track: where the next one's pregap starts. */
		return (tno<disc.ntracks)? disc.tr[tno].fad_pre : disc.leadout;
	}
	/* Index 0 (the pregap) can't be a start: Mednafen clamps the index to
	   1..99. Galaxy Fight plays its music with 1000 0200 (track 2, index 0)
	   and expects index 1's position back. */
	(void)idx;
	return t->fad;
}

/* Last play range, for "no change" positions. */
static u32 p_start = 150, p_end = 150;
static int p_maxrep = 0;

static int cmd_get_status(void)
{
	report(status());
	return 0;
}

static int cmd_get_hwinfo(void)
{
	reply(status()<<8, 0x0001, 0x0000, 0x0400);
	return 0;
}

static int cmd_get_toc(void)
{
	if(ttype){
		report(status()|ST_WAIT);
		return 0;
	}
	disc_build_toc(toc);
	reply((ST_TRNS|status())<<8, 0x00cc, 0, 0);
	trans_buffer(T_TOC, toc, 408);
	return HIRQ_DRDY;
}

static int cmd_get_session(void)
{
	int sid = cr1&0xff;
	if(sid==0){
		reply(status()<<8, 0, 0x0100 | ((disc.leadout>>16)&0xff), disc.leadout&0xffff);
	}else if(sid==1){
		reply(status()<<8, 0, 0x0100, 0x0000);
	}else{
		reply(status()<<8, 0, 0xffff, 0xffff);
	}
	return 0;
}

static void abort_transfer(void)
{
	fifo_irq(0);
	fifo_reset(0);
	free_chain(t_del);
	t_del = NULL;
	if(t_put_cur){
		free_block(t_put_cur);
		t_put_cur = NULL;
	}
	ttype = T_NONE;
}

static void reset_all(void)
{
	abort_transfer();
	int key = disable_irq();
	for(int i=0; i<MAX_BLOCKS; i++){
		blk[i].data = (u8 *)(BUF_BASE + i*2352);
		blk[i].size = -1;
		blk[i].next = NULL;
	}
	nfree = MAX_BLOCKS;
	for(int i=0; i<MAX_SELECTORS; i++){
		part[i].head = part[i].tail = NULL;
		part[i].num = 0;
		filter_clear(&flt[i]);
		flt[i].c_true = i;
		flt[i].c_false = 0xff;
	}
	restore_irq(key);
	cddev = 0xff;
	last_buffer = 0xff;
	get_size = put_size = 2048;
	saturn_auth = mpeg_auth = 0;
	root_lba = root_size = 0;
	cdir_lba = cdir_size = 0;
	pfid = pfnum = drend = 0;
	dir_state = 0;
	HIRQ_CLR = HIRQ_PEND | HIRQ_DRDY | HIRQ_BFUL;
}

static int cmd_init(void)
{
	int iflag = cr1&0xff;

	int hirq = 0;

	if((iflag&0x80)==0){
		drive_set_speed((iflag&0x10)? 1 : 2);
		if(iflag&0x01){
			drive_stop_all();
			reset_all();
			hirq = HIRQ_EFLS | HIRQ_ECPY | HIRQ_ESEL | HIRQ_EHST;
		}
	}
	report(status());
	/* Without the reset bit Init raises nothing (Mednafen). Galaxy Fight
	   sends 0400 before each play; a stray EFLS/EHST there sent it down
	   another path. */
	return hirq;
}

static int cmd_open_tray(void)
{
	report(status());
	return 0;
}

static int cmd_end_trans(void)
{
	u32 words;

	if(ttype==T_PUT){
		put_drain();
		words = t_put_words;
		if(t_put_cur){
			free_block(t_put_cur);
			t_put_cur = NULL;
		}
		cdb_event(t_put_left? 0x02 : 0x01, t_part, t_put_words, (t_put_flags<<8) | (t_put_left&0xff));
	}else{
		words = fifo_words_read();
	}
	fifo_irq(0);

	/* Get-then-delete: all the sectors asked for go, read completely or
	   not (games read just the bytes of a file's last sector). */
	free_chain(t_del);
	t_del = NULL;

	fifo_reset(0);
	int was = ttype;
	ttype = T_NONE;

	if(was==T_NONE){
		reply((status()<<8) | 0xff, 0xffff, 0, 0);
		return 0;
	}
	if(words)
		reply((status()<<8) | ((words>>16)&0xff), words&0xffff, 0, 0);
	else
		reply((status()<<8) | 0xff, 0xffff, 0, 0);
	/* EHST only after sector data, not a TOC or file-info transfer. */
	return (was==T_DATA || was==T_DEL || was==T_PUT)? HIRQ_EHST : 0;
}

static int cmd_play(void)
{
	u32 spos = ((cr1&0xff)<<16) | cr2;
	u32 epos = ((cr3&0xff)<<16) | cr4;
	int mode = cr3>>8;

	if(!disc_ready){
		report(status()|ST_REJECT);
		return 0;
	}

	if(spos==0xffffff){
		/* keep the previous start */
	}else if(spos&0x800000){
		p_start = spos&0xfffff;
	}else{
		p_start = track_pos(spos? spos : 0x0101, 0);
	}

	if(epos==0xffffff){
		/* keep the previous end */
	}else if(epos&0x800000){
		p_end = p_start + (epos&0xfffff);
	}else if(epos){
		/* Track/index end: the images carry no index table past 01, so a
		   track-type end always means the end of that track. */
		p_end = track_pos(epos, 1);
	}else{
		p_end = disc.leadout;
	}
	if(p_end>disc.leadout)
		p_end = disc.leadout;

	if((mode&0x7f)!=0x7f)
		p_maxrep = mode&0x0f;

	HIRQ_CLR = HIRQ_PEND;
	drive_play(p_start, p_end, p_maxrep, PLAY_SECTOR, (mode&0x80)? 1 : 0);
	report_to(ST_BUSY, drv.fad);
	return 0;
}

static int cmd_seek(void)
{
	u32 pos = ((cr1&0xff)<<16) | cr2;

	if(!disc_ready){
		report(status()|ST_REJECT);
		return 0;
	}

	if(pos==0xffffff){
		drive_pause();
	}else if(pos&0x800000){
		u32 fad = pos&0xfffff;
		int t = disc_track_of(fad);
		p_start = fad;
		/* A later "no change" play continues from here: to the end of an
		   audio track, or nowhere for data. */
		p_end = (t>=0 && disc.tr[t].audio)? track_pos((t+1)<<8, 1) : fad;
		drive_seek(fad);
	}else if(pos){
		p_start = track_pos(pos, 0);
		p_end = track_pos(pos, 1);
		drive_seek(p_start);
	}else{
		/* Seek to 0: stop the disc. */
		drive_halt();
	}
	report_to(ST_BUSY, drv.fad);
	return 0;
}

static int cmd_scan(void)
{
	drive_scan(cr1&0xff);
	report(ST_SCAN);
	return 0;
}

static int cmd_get_subcode(void)
{
	int type = cr1&0xff;

	if(ttype){
		report(status()|ST_WAIT);
		return 0;
	}

	if(type==0){
		u32 fad = drv.fad;
		int t = disc_track_of(fad);
		u32 rel = 0;
		if(t>=0)
			rel = (fad>=disc.tr[t].fad)? fad-disc.tr[t].fad : disc.tr[t].fad-fad;
		subq[0] = (t>=0)? disc.tr[t].ctl : 0x41;
		subq[1] = (t>=0)? t+1 : 0xaa;
		subq[2] = (t>=0 && fad>=disc.tr[t].fad)? 1 : 0;
		subq[3] = rel>>16; subq[4] = rel>>8; subq[5] = rel;
		subq[6] = 0;
		subq[7] = fad>>16; subq[8] = fad>>8; subq[9] = fad;
		reply((ST_TRNS|status())<<8, 5, 0, 0);
		trans_buffer(T_SUBQ, subq, 10);
	}else{
		/* No R-W subcode in the images: hand back an empty pack. */
		memset(subq, 0, 24);
		reply((ST_TRNS|status())<<8, 12, 0, 0);
		trans_buffer(T_SUBRW, subq, 24);
	}
	return HIRQ_DRDY;
}

static int cmd_set_cddev(void)
{
	cddev = cr3>>8;
	report(status());
	return HIRQ_ESEL;
}

static int cmd_get_cddev(void)
{
	reply(status()<<8, 0, cddev<<8, 0);
	return 0;
}

static int cmd_get_last_buffer(void)
{
	reply(status()<<8, 0, last_buffer<<8, 0);
	return 0;
}

static int sel_ok(int n)
{
	if(n<MAX_SELECTORS)
		return 1;
	report(status()|ST_REJECT);
	return 0;
}

static int cmd_set_filter_range(void)
{
	int f = cr3>>8;
	if(!sel_ok(f)) return 0;
	flt[f].fad   = ((cr1&0xff)<<16) | cr2;
	flt[f].range = ((cr3&0xff)<<16) | cr4;
	report(status());
	return HIRQ_ESEL;
}

static int cmd_get_filter_range(void)
{
	int f = cr3>>8;
	if(!sel_ok(f)) return 0;
	reply((status()<<8) | ((flt[f].fad>>16)&0xff), flt[f].fad&0xffff,
		(flt[f].range>>16)&0xff, flt[f].range&0xffff);
	return 0;
}

static int cmd_set_filter_subheader(void)
{
	int f = cr3>>8;
	if(!sel_ok(f)) return 0;
	flt[f].chan   = cr1&0xff;
	flt[f].smmask = cr2>>8;
	flt[f].cimask = cr2&0xff;
	flt[f].fid    = cr3&0xff;
	flt[f].smval  = cr4>>8;
	flt[f].cival  = cr4&0xff;
	report(status());
	return HIRQ_ESEL;
}

static int cmd_get_filter_subheader(void)
{
	int f = cr3>>8;
	if(!sel_ok(f)) return 0;
	reply((status()<<8) | flt[f].chan, (flt[f].smmask<<8) | flt[f].cimask,
		flt[f].fid, (flt[f].smval<<8) | flt[f].cival);
	return 0;
}

static int cmd_set_filter_mode(void)
{
	int f = cr3>>8;
	if(!sel_ok(f)) return 0;
	int mode = cr1&0xff;
	if(mode&0x80)
		filter_clear(&flt[f]);
	else
		flt[f].mode = mode;
	report(status());
	return HIRQ_ESEL;
}

static int cmd_get_filter_mode(void)
{
	int f = cr3>>8;
	if(!sel_ok(f)) return 0;
	reply((status()<<8) | flt[f].mode, 0, 0, 0);
	return 0;
}

static int cmd_set_filter_conn(void)
{
	int flag = cr1&0xff;
	int ct = cr2>>8, cf = cr2&0xff;
	int f = cr3>>8;
	if(!sel_ok(f)) return 0;
	if((flag&1) && ct!=0xff && ct>=MAX_SELECTORS) { report(status()|ST_REJECT); return 0; }
	if((flag&2) && cf!=0xff && cf>=MAX_SELECTORS) { report(status()|ST_REJECT); return 0; }
	if(flag&1) flt[f].c_true = ct;
	if(flag&2) flt[f].c_false = cf;
	report(status());
	return HIRQ_ESEL;
}

static int cmd_get_filter_conn(void)
{
	int f = cr3>>8;
	if(!sel_ok(f)) return 0;
	reply(status()<<8, (flt[f].c_true<<8) | flt[f].c_false, 0, 0);
	return 0;
}

static int cmd_reset_selector(void)
{
	int flags = cr1&0xff;
	int sel = cr3>>8;

	if(ttype==T_DATA || ttype==T_DEL)
		abort_transfer();

	if(flags==0){
		if(sel<MAX_SELECTORS)
			part_clear(&part[sel]);
	}else{
		for(int i=0; i<MAX_SELECTORS; i++){
			if(flags&0x80) flt[i].c_false = 0xff;
			if(flags&0x40) flt[i].c_true = i;
			if(flags&0x10) filter_clear(&flt[i]);
			if(flags&0x04) part_clear(&part[i]);
		}
	}
	report(status());
	return HIRQ_ESEL;
}

static int cmd_get_buffer_size(void)
{
	reply(status()<<8, nfree, MAX_SELECTORS<<8, MAX_BLOCKS);
	return 0;
}

static int cmd_get_sector_num(void)
{
	int p = cr3>>8;
	reply(status()<<8, 0, 0, (p<MAX_SELECTORS)? part[p].num : 0);
	return 0;
}

static int cmd_calc_actual_size(void)
{
	int spos = cr2, p = cr3>>8, snum = cr4;
	if(!sel_ok(p)) return 0;
	if(spos==0xffff) spos = part[p].num-1;
	if(snum==0xffff) snum = part[p].num-spos;
	int size = 0;
	BLOCK *b = part_get(&part[p], spos);
	while(b && snum>0){
		size += b->size;
		b = b->next;
		snum -= 1;
	}
	actsize = size;
	report(status());
	return HIRQ_ESEL;
}

static int cmd_get_actual_size(void)
{
	u32 w = actsize/2;
	reply((status()<<8) | ((w>>16)&0xff), w&0xffff, 0, 0);
	return 0;
}

static int cmd_get_sector_info(void)
{
	int sn = cr2&0xff, p = cr3>>8;
	BLOCK *b = (p<MAX_SELECTORS)? part_get(&part[p], sn) : NULL;
	if(b==NULL){
		report(status()|ST_REJECT);
		return 0;
	}
	reply((status()<<8) | ((b->fad>>16)&0xff), b->fad&0xffff,
		(b->fn<<8) | b->cn, (b->sm<<8) | b->ci);
	return 0;
}

static int cmd_fad_search(void)
{
	int spos = cr2, p = cr3>>8;
	u32 fad = ((cr3&0xff)<<16) | cr4;
	if(!sel_ok(p)) return 0;
	if(spos==0xffff) spos = part[p].num-1;

	search_part = p;
	search_pos = 0xffff;
	search_fad = 0xffffff;
	int i = 0;
	u32 best = 0;
	for(BLOCK *b=part[p].head; b; b=b->next, i++){
		if(i<spos) continue;
		if(b->fad<=fad && b->fad>=best){
			best = b->fad;
			search_pos = i;
			search_fad = b->fad;
		}
	}
	report(status());
	return HIRQ_ESEL;
}

static int cmd_get_fad_search(void)
{
	reply(status()<<8, search_pos, (search_part<<8) | ((search_fad>>16)&0xff), search_fad&0xffff);
	return 0;
}

static const u16 sector_len[4] = {2048, 2336, 2340, 2352};

static int cmd_set_sector_length(void)
{
	int g = cr1&0xff, p = cr2>>8;
	if(g<4) get_size = sector_len[g];
	if(p<4) put_size = sector_len[p];
	report(status());
	return HIRQ_ESEL;
}

/* spos/snum with 0xffff = "last" / "to the end". Returns 0 if out of range. */
static int resolve_range(int p, int *spos, int *snum)
{
	if(p>=MAX_SELECTORS)
		return 0;
	if(*spos==0xffff) *spos = part[p].num-1;
	if(*snum==0xffff) *snum = part[p].num-*spos;
	return *spos>=0 && *snum>0 && *spos+*snum<=part[p].num;
}

static int get_data(int del)
{
	int p = cr3>>8, spos = cr2, snum = cr4;

	if(ttype || !resolve_range(p, &spos, &snum)){
		report(status()|ST_WAIT);
		return 0;
	}
	report(status()|ST_TRNS);
	trans_sectors(del? T_DEL : T_DATA, p, spos, snum);
	return HIRQ_DRDY;
}

static int cmd_get_sector_data(void)     { return get_data(0); }
static int cmd_get_del_sector_data(void) { return get_data(1); }

static int cmd_del_sector_data(void)
{
	int p = cr3>>8, spos = cr2, snum = cr4;
	if(!resolve_range(p, &spos, &snum)){
		report(status()|ST_WAIT);
		return 0;
	}
	while(snum--)
		part_remove(&part[p], spos);
	report(status());
	return HIRQ_EHST;
}

static int cmd_put_sector_data(void)
{
	int p = cr3>>8, snum = cr4;
	/* Blocks are taken as the data arrives, the way SAROO does: a put
	   larger than the free space isn't refused up front. */
	if(ttype || p>=MAX_SELECTORS || snum==0){
		report(status()|ST_WAIT);
		return 0;
	}
	ttype = T_PUT;
	t_part = p;
	t_put_left = snum;
	t_put_cur = NULL;
	t_put_words = 0;
	t_put_flags = 0;
	fifo_reset(1);
	fifo_irq(1);
	report(status());
	return HIRQ_DRDY;
}

static int copy_move(int move)
{
	int dst = cr1&0xff, p = cr3>>8, spos = cr2, snum = cr4;
	if(dst>=MAX_SELECTORS || !resolve_range(p, &spos, &snum)){
		report(status()|ST_WAIT);
		return 0;
	}
	copy_error = 0;
	for(int i=0; i<snum; i++){
		BLOCK *s = part_get(&part[p], move? spos : spos+i);
		if(move){
			/* Relink the block itself. */
			int key = disable_irq();
			BLOCK *prev = (spos>0)? part_get(&part[p], spos-1) : NULL;
			if(prev) prev->next = s->next; else part[p].head = s->next;
			if(part[p].tail==s) part[p].tail = prev;
			part[p].num -= 1;
			restore_irq(key);
			part_append(&part[dst], s);
		}else{
			BLOCK *n = alloc_block();
			if(n==NULL){
				copy_error = 1;
				break;
			}
			memcpy32(n->data, s->data, 2352);
			n->fad = s->fad; n->size = s->size; n->off = s->off;
			n->fn = s->fn; n->cn = s->cn; n->sm = s->sm; n->ci = s->ci;
			part_append(&part[dst], n);
		}
	}
	report(status());
	return HIRQ_ECPY;
}

static int cmd_copy_sector_data(void) { return copy_move(0); }
static int cmd_move_sector_data(void) { return copy_move(1); }

static int cmd_get_copy_error(void)
{
	reply((status()<<8) | copy_error, 0, 0, 0);
	return 0;
}

/******************************************************************************/
/* File system: directories are read through the drive like on the real
   block, into the selector the Saturn names. */

static u32 le32(const u8 *p)
{
	return p[0] | (p[1]<<8) | (p[2]<<16) | (p[3]<<24);
}

static void read_dir_sectors(int sel, u32 lba, u32 nsec, int state)
{
	dir_state = state;
	dir_sel = sel;
	part_clear(&part[flt[sel].c_true]);
	flt[sel].mode = 0x40;
	flt[sel].fad = lba+150;
	flt[sel].range = nsec;
	cddev = sel;
	drive_play(lba+150, lba+150+nsec, 0, PLAY_DIR, 0);
}

static int user_off(const u8 *raw)
{
	return (raw[15]==2)? 24 : 16;
}

static void fill_entry(FENTRY *e, const u8 *r)
{
	e->lba  = le32(r+2);
	e->size = le32(r+10);
	e->attr = r[25];
	e->unit = r[26];
	e->gap  = r[27];
	e->fn   = 0;
	/* CD-XA system use: file number and Mode 2 attributes. */
	int nl = r[32];
	int su = 33 + nl + ((nl&1)? 0 : 1);
	if(r[0]>=su+14 && r[su+6]=='X' && r[su+7]=='A'){
		e->fn = r[su+8];
		e->attr |= r[su+4]&0xf8;
	}
}

static void parse_dir(void)
{
	PART *pt = &part[flt[dir_sel].c_true];
	int start = pfid;
	int first, pfn;

	if(start<2){
		first = 0; pfn = 0; pfid = 2;
	}else{
		first = start; pfn = 2;
	}
	int last = first + ((pfn==0)? MAX_FILES : MAX_FILES-2);

	drend = 1;
	int fid = 0;
	for(BLOCK *b=pt->head; b; b=b->next){
		u8 *buf = b->data + user_off(b->data);
		int p = 0;
		while(p<2048 && buf[p]){
			if(fid>=last){
				drend = 0;
				goto done;
			}
			if(fid>=first)
				fill_entry(&fi[pfn++], buf+p);
			fid += 1;
			p += buf[p];
		}
	}
done:
	pfnum = (pfn>2)? pfn-2 : 0;
	LOG(2, "fs: dir lba=%d pfid=%d pfnum=%d drend=%d\n", cdir_lba, pfid, pfnum, drend);
}

/* Drive thread: the directory sectors are in the buffer. */
void cdb_dir_done(void)
{
	PART *pt = &part[flt[dir_sel].c_true];

	if(dir_state==1){
		if(pt->head){
			u8 *pvd = pt->head->data + user_off(pt->head->data);
			root_lba  = le32(pvd+156+2);
			root_size = (le32(pvd+156+10)+2047)/2048;
		}
		part_clear(pt);
		cdir_lba = root_lba;
		cdir_size = root_size;
		read_dir_sectors(dir_sel, cdir_lba, cdir_size, 2);
		return;
	}

	parse_dir();
	part_clear(pt);
	dir_state = 0;
	HIRQ = HIRQ_EFLS;
}

static int cmd_change_dir(void)
{
	int sel = cr3>>8;
	u32 fid = ((cr3&0xff)<<16) | cr4;

	if(!disc_ready || sel>=MAX_SELECTORS){
		report(status()|ST_REJECT);
		return 0;
	}

	if(fid==0xffffff){
		pfid = 0;
		if(root_lba==0){
			read_dir_sectors(sel, 16, 1, 1);
		}else{
			cdir_lba = root_lba;
			cdir_size = root_size;
			read_dir_sectors(sel, cdir_lba, cdir_size, 2);
		}
	}else{
		FENTRY *e;
		if(cdir_lba==0){
			report(status()|ST_REJECT);
			return 0;
		}
		if(fid<2){
			e = &fi[fid];
		}else if((int)fid>=pfid && (int)fid<pfid+pfnum){
			e = &fi[fid-pfid+2];
		}else{
			report(status()|ST_REJECT);
			return 0;
		}
		cdir_lba = e->lba;
		cdir_size = (e->size+2047)/2048;
		pfid = 0;
		read_dir_sectors(sel, cdir_lba, cdir_size, 2);
	}
	report(status());
	return 0;
}

static int cmd_read_dir(void)
{
	int sel = cr3>>8;
	u32 fid = ((cr3&0xff)<<16) | cr4;

	if(cdir_lba==0 || sel>=MAX_SELECTORS){
		report(status()|ST_REJECT);
		return 0;
	}
	pfid = fid;
	read_dir_sectors(sel, cdir_lba, cdir_size, 2);
	report(status());
	return 0;
}

static int cmd_get_file_scope(void)
{
	reply(status()<<8, pfnum, drend<<8, pfid);
	return HIRQ_EFLS;
}

static void put_entry(u8 *d, FENTRY *e)
{
	u32 fad = e->lba+150;
	d[0] = fad>>24; d[1] = fad>>16; d[2] = fad>>8; d[3] = fad;
	d[4] = e->size>>24; d[5] = e->size>>16; d[6] = e->size>>8; d[7] = e->size;
	d[8] = e->gap; d[9] = e->unit; d[10] = e->fn; d[11] = e->attr;
}

static int cmd_get_file_info(void)
{
	u32 fid = ((cr3&0xff)<<16) | cr4;

	if(ttype){
		report(status()|ST_WAIT);
		return 0;
	}
	if(fid==0xffffff){
		for(int i=0; i<pfnum; i++)
			put_entry(finfo+i*12, &fi[i+2]);
		reply((ST_TRNS|status())<<8, (pfnum*12)/2, 0, 0);
		trans_buffer(T_FINFO, finfo, pfnum*12);
	}else{
		if((int)fid<pfid || (int)fid>=pfid+pfnum){
			report(status()|ST_REJECT);
			return 0;
		}
		put_entry(finfo, &fi[fid-pfid+2]);
		reply((ST_TRNS|status())<<8, 6, 0, 0);
		trans_buffer(T_FINFO, finfo, 12);
	}
	return HIRQ_DRDY;
}

static int cmd_read_file(void)
{
	int sel = cr3>>8;
	u32 offset = ((cr1&0xff)<<16) | cr2;
	u32 fid = ((cr3&0xff)<<16) | cr4;

	if(sel>=MAX_SELECTORS || (int)fid<pfid || (int)fid>=pfid+pfnum){
		report(status()|ST_REJECT);
		return 0;
	}
	FENTRY *e = &fi[fid-pfid+2];
	u32 nsec = (e->size+2047)/2048;
	if(offset>=nsec){
		report(status()|ST_REJECT);
		return 0;
	}

	part_clear(&part[flt[sel].c_true]);
	u32 start = e->lba+150+offset;
	flt[sel].mode = 0x40;
	flt[sel].fad = start;
	flt[sel].range = nsec-offset;
	cddev = sel;
	HIRQ_CLR = HIRQ_PEND | HIRQ_EFLS;
	drive_play(start, start+nsec-offset, 0, PLAY_FILE, 0);
	report(status());
	return 0;
}

static int cmd_abort_file(void)
{
	if(drive_kind()==PLAY_FILE || drive_kind()==PLAY_DIR)
		drive_pause();
	report(status());
	return HIRQ_EFLS;
}

/******************************************************************************/

static int cmd_auth_device(void)
{
	if(cr2&0xff){
		/* No MPEG card. */
		mpeg_auth = 2;
		reply((ST_BUSY<<8) | 0xff, 0xffff, 0xffff, 0xffff);
		return HIRQ_MPED;
	}
	/* The real block answers with the current status, then authenticates
	   for seconds (drive.c raises CSCT and EFLS). */
	saturn_auth = 0;
	report(status());
	if(!disc_ready)
		return HIRQ_EFLS;
	drive_auth();
	return 0;
}

/* Drive thread: authentication finished. */
void cdb_auth_done(void)
{
	saturn_auth = disc_ready? 4 : 0;
	HIRQ = HIRQ_EFLS;
}

static int cmd_get_auth_status(void)
{
	reply(status()<<8, (cr2&0xff)? mpeg_auth : saturn_auth, 0, 0);
	return 0;
}

/******************************************************************************/

typedef int (*CMDFN)(void);

static const struct { u8 code; CMDFN fn; } cmds[] = {
	{0x00, cmd_get_status},       {0x01, cmd_get_hwinfo},
	{0x02, cmd_get_toc},          {0x03, cmd_get_session},
	{0x04, cmd_init},             {0x05, cmd_open_tray},
	{0x06, cmd_end_trans},
	{0x10, cmd_play},             {0x11, cmd_seek},
	{0x12, cmd_scan},
	{0x20, cmd_get_subcode},
	{0x30, cmd_set_cddev},        {0x31, cmd_get_cddev},
	{0x32, cmd_get_last_buffer},
	{0x40, cmd_set_filter_range}, {0x41, cmd_get_filter_range},
	{0x42, cmd_set_filter_subheader}, {0x43, cmd_get_filter_subheader},
	{0x44, cmd_set_filter_mode},  {0x45, cmd_get_filter_mode},
	{0x46, cmd_set_filter_conn},  {0x47, cmd_get_filter_conn},
	{0x48, cmd_reset_selector},
	{0x50, cmd_get_buffer_size},  {0x51, cmd_get_sector_num},
	{0x52, cmd_calc_actual_size}, {0x53, cmd_get_actual_size},
	{0x54, cmd_get_sector_info},  {0x55, cmd_fad_search},
	{0x56, cmd_get_fad_search},
	{0x60, cmd_set_sector_length},{0x61, cmd_get_sector_data},
	{0x62, cmd_del_sector_data},  {0x63, cmd_get_del_sector_data},
	{0x64, cmd_put_sector_data},  {0x65, cmd_copy_sector_data},
	{0x66, cmd_move_sector_data}, {0x67, cmd_get_copy_error},
	{0x70, cmd_change_dir},       {0x71, cmd_read_dir},
	{0x72, cmd_get_file_scope},   {0x73, cmd_get_file_info},
	{0x74, cmd_read_file},        {0x75, cmd_abort_file},
	{0xe0, cmd_auth_device},      {0xe1, cmd_get_auth_status},
};

/******************************************************************************/
/* Command log since the last boot. The first CLOG_KEEP entries stay, so
   the BIOS boot is always there; after that it is a ring, so a stall shows
   its last commands. Head: u32 total entries ever written, u16 CLOG_KEEP,
   u16 CLOG_MAX. Entry (little-endian u16s): CR1-4, the response, HIRQ bits
   raised, repeats of the same get-status, u32 ms since MC_BOOT, HIRQ as the
   Saturn saw it before the command, flags. An entry is written before the
   command runs, so one that never finished shows as "...". Entries with
   CR1 = ffxx are MCU events (see cdb_event). */

#define CL_DONE  1
#define CL_EVENT 2

static volatile u8 *clog = (volatile u8 *)CLOG_ADDR;
static u32 clog_total;
static u32 clog_t0;
static volatile u8 *clog_cur;

static void put16(volatile u8 *p, u16 v)
{
	p[0] = v; p[1] = v>>8;
}

static u16 get16(volatile u8 *p)
{
	return p[0] | (p[1]<<8);
}

static volatile u8 *clog_entry(u32 i)
{
	u32 slot = (i<CLOG_KEEP)? i : CLOG_KEEP + (i-CLOG_KEEP)%(CLOG_MAX-CLOG_KEEP);
	return clog + 16 + slot*CLOG_ESIZE;
}

void cdb_log_reset(void)
{
	clog_total = 0;
	clog_cur = NULL;
	clog_t0 = now_us();
	for(int i=0; i<16; i++)
		clog[i] = 0;
	put16(clog+4, CLOG_KEEP);
	put16(clog+6, CLOG_MAX);
}

static u32 clog_ms(void)
{
	return (now_us()-clog_t0)/1000;
}

static volatile u8 *clog_new(u16 a, u16 b, u16 c, u16 d, int flags)
{
	int key = disable_irq();
	volatile u8 *e = clog_entry(clog_total);
	u32 ms = clog_ms();
	put16(e+0, a); put16(e+2, b); put16(e+4, c); put16(e+6, d);
	for(int i=8; i<18; i++)
		e[i] = 0;
	put16(e+18, 1);
	put16(e+20, ms); put16(e+22, ms>>16);
	put16(e+24, HIRQ);
	put16(e+26, flags);
	clog_total += 1;
	put16(clog, clog_total); put16(clog+2, clog_total>>16);
	restore_irq(key);
	return e;
}

/* Before the command runs. */
static void cdb_log_start(void)
{
	if(clog_total>0){
		volatile u8 *e = clog_entry(clog_total-1);
		if((cr1>>8)==0 && e[1]==0 && get16(e+26)==CL_DONE){
			/* Fold repeated get-status polls into one entry. */
			u16 rep = get16(e+18);
			if(rep<0xffff) put16(e+18, rep+1);
			put16(e+26, 0);
			clog_cur = e;
			return;
		}
	}
	clog_cur = clog_new(cr1, cr2, cr3, cr4, 0);
}

/* After it: the response and the HIRQ bits it raised. */
static void cdb_log_end(int hirq)
{
	volatile u8 *e = clog_cur;
	if(e==NULL)
		return;
	put16(e+8, rsp[0]); put16(e+10, rsp[1]); put16(e+12, rsp[2]); put16(e+14, rsp[3]);
	put16(e+16, hirq);
	put16(e+26, CL_DONE);
	clog_cur = NULL;
}

/* Something the MCU did on its own:
     ff01 part words flags<<8|left   put finished
     ff02 part words flags<<8|left   put cut short by end-transfer
                                     (flags: 1 FIFO was full, 2 no free block)
     ff04 fad_hi fad_lo              data stopped for a full buffer
     ff10 status dstate nfree        state, once a second and at the menu
     ff11 ttype put_left dat<<8|fifo
     ff12.. sector counts of partitions 0-2, 3-5, ... (non-empty ones) */
void cdb_event(int code, int a, int b, int c)
{
	clog_new(0xff00|code, a, b, c, CL_EVENT|CL_DONE);
}

static void clog_format(u32 i, char *line)
{
	volatile u8 *e = clog_entry(i);
	u32 ms = get16(e+20) | (get16(e+22)<<16);
	int fl = get16(e+26);
	if(fl&CL_EVENT){
		sprintk(line, "%5d %4d.%03d  event %04x %04x %04x %04x\r\n",
			i, ms/1000, ms%1000, get16(e), get16(e+2), get16(e+4), get16(e+6));
	}else if(fl&CL_DONE){
		sprintk(line, "%5d %4d.%03d  %04x %04x %04x %04x > %04x %04x %04x %04x  %04x  %04x x%d\r\n",
			i, ms/1000, ms%1000,
			get16(e), get16(e+2), get16(e+4), get16(e+6),
			get16(e+8), get16(e+10), get16(e+12), get16(e+14),
			get16(e+16), get16(e+24), get16(e+18));
	}else{
		sprintk(line, "%5d %4d.%03d  %04x %04x %04x %04x > ... (never finished)  %04x x%d\r\n",
			i, ms/1000, ms%1000,
			get16(e), get16(e+2), get16(e+4), get16(e+6), get16(e+24), get16(e+18));
	}
}

#ifdef BOOT_LOG
/* Debug build: the start and end of each boot's log, kept across power cycles
 * (fw_bootlog.txt is rewritten at every menu start). Restarts at 1 MB. */
#define HIST_HEAD 40
#define HIST_TAIL 24
static void clog_history(void)
{
	static int saves;
	FIL fp;
	char line[160];
	UINT wr;
	u32 ring_first = (clog_total>CLOG_MAX)? clog_total-(CLOG_MAX-CLOG_KEEP) : CLOG_KEEP;

	if(f_open(&fp, BOOTLOG_HIST, FA_WRITE|FA_OPEN_APPEND)!=FR_OK)
		return;
	if(f_size(&fp)>0x100000){
		f_close(&fp);
		if(f_open(&fp, BOOTLOG_HIST, FA_WRITE|FA_CREATE_ALWAYS)!=FR_OK)
			return;
	}
	sprintk(line, "=== save %d since power-on, %d entries\r\n", ++saves, clog_total);
	f_write(&fp, line, strlen(line), &wr);
	for(u32 i=0; i<clog_total; i++){
		if(i==HIST_HEAD && clog_total>HIST_HEAD+HIST_TAIL)
			i = clog_total-HIST_TAIL;
		if(i>=CLOG_KEEP && i<ring_first)
			continue;
		clog_format(i, line);
		f_write(&fp, line, strlen(line), &wr);
	}
	f_close(&fp);
}
#endif

/* Menu thread: write the log as text, oldest first. */
void cdb_log_save(const char *path)
{
	FIL fp;
	char line[160];
	UINT wr;

	if(clog_total==0)
		return;
	u32 ring_first = (clog_total>CLOG_MAX)? clog_total-(CLOG_MAX-CLOG_KEEP) : CLOG_KEEP;

	fs_lock();
	if(f_open(&fp, path, FA_WRITE|FA_CREATE_ALWAYS)==FR_OK){
		sprintk(line, "# %d entries. n  time_s  CR1 CR2 CR3 CR4 > RESP1-4  raised  HIRQ-before  repeats\r\n",
			clog_total);
		f_write(&fp, line, strlen(line), &wr);
		for(u32 i=0; i<clog_total; i++){
			if(i>=CLOG_KEEP && i<ring_first){
				sprintk(line, "# ... %d entries dropped ...\r\n", ring_first-CLOG_KEEP);
				f_write(&fp, line, strlen(line), &wr);
				i = ring_first;
			}
			clog_format(i, line);
			f_write(&fp, line, strlen(line), &wr);
		}
		f_close(&fp);
	}
#ifdef BOOT_LOG
	clog_history();
#endif
	fs_unlock();
	printk("log: saved %d entries to %s\n", clog_total, path);
}

/* Menu thread, before the log is saved: what the CD block was doing. */
void cdb_log_state(void)
{
	if(clog_total==0)
		return;
	int key = disable_irq();
	cdb_event(0x10, drv.status, drive_dstate(), nfree);
	cdb_event(0x11, ttype, t_put_left, (dat_on<<8) | (FIFO_STAT>>8));
	cdb_event(0x12, part[0].num, part[1].num, part[2].num);
	for(int i=3; i<MAX_SELECTORS; i+=3)
		if(part[i].num || part[i+1].num || part[i+2].num)
			cdb_event(0x10+i, part[i].num, part[i+1].num, part[i+2].num);
	int stat = MEM_STAT;
	cdb_event(0x30, stat>>8, stat&0xff, 0);
	restore_irq(key);
}

/* Drive thread: once a second while commands keep coming, so a stall
   shows the state it stalled in. */
static void cdb_log_tick(void)
{
	static u32 next, seen;
	u32 ms = clog_ms();
	if((s32)(ms-next)<0)
		return;
	next = ms+1000;
	if(clog_total!=seen && clog_total>0){
		cdb_log_state();
		seen = clog_total;
	}
}

#ifdef BOOT_LOG
/* Debug build, main task: a boot that hangs never reaches the next MC_HELLO, and
 * a power cycle loses the log. So once no new command has come for 5 s, keep the
 * log in the history, once until commands start again. Repeated status polls don't
 * add entries, so they count as quiet. */
void cdb_log_watch(void)
{
	static u32 seen, since;
	static int armed;

	if(clog_total!=seen){
		seen = clog_total;
		since = now_us();
		armed = 1;
		return;
	}
	if(!armed || clog_total<=5 || (s32)(now_us()-since)<5000000)
		return;
	armed = 0;
	cdb_log_state();
	seen = clog_total;
	fs_lock();
	clog_history();
	fs_unlock();
}
#endif

/* IRQ thread: the Saturn wrote CR4. */
void cdb_command(void)
{
	if((SS_CTRL&SS_CTRL_EN)==0)
		return;

	cr1 = RESP1; cr2 = RESP2; cr3 = RESP3; cr4 = RESP4;
	int cmd = cr1>>8;
	power_hold = 0;
	cdb_log_start();

	int hirq = -1;
	for(unsigned i=0; i<sizeof(cmds)/sizeof(cmds[0]); i++){
		if(cmds[i].code==cmd){
			hirq = cmds[i].fn();
			break;
		}
	}
	if(hirq<0){
		/* MPEG commands and anything else: no MPEG card here. */
		LOG(1, "cdb: unknown cmd %04x %04x %04x %04x\n", cr1, cr2, cr3, cr4);
		report(ST_REJECT);
		hirq = 0;
	}

	if(cmd!=0x00)
		LOG(3, "cdb: %04x %04x %04x %04x -> hirq %04x st %02x\n", cr1, cr2, cr3, cr4, hirq, drv.status);

	cdb_log_end(hirq);
	HIRQ = hirq | HIRQ_CMOK;
}

void cdb_init(void)
{
	reset_all();
	p_start = p_end = 150;
	p_maxrep = 0;
	power_hold = 0;
}
