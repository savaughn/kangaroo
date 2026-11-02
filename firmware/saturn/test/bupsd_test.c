/*
 * Test cartridge for bupsd.c in Mednafen (ssrun --cart ar4mp --cart-rom).
 * Plays a game: installs the hook, then calls BUP_Init through the vector at
 * 0x06000358 and the backup library through the table behind 0x06000354,
 * against the card image in low work RAM (the MCU's part is done by the host:
 * the image comes in with ssrun --load and goes out with --dump).
 *
 * Results are int words at RES (0x060e0000), read back with ssrun --dump:
 *   [0] 0x600df00d when the run finished, [1] number of failed checks,
 *   [2..] one word per step (see step()), [0x30..] more data.
 * The card is formatted already (as the MCU leaves it) or all zero. With
 * saves from an earlier run on it, it reads them back and deletes one.
 */
#include "../main.h"

int bupsd_install(void);

#define RES    ((volatile int *)0x060e0000)
#define EXT    1                /* BUP device numbers: 0 the console's memory, 1 the cartridge */
#define LIB    0x06080000
#define WORK   0x06090000
#define STATE  (*(u32 **)0x06000354)
#define F(i)   ((int (*)())STATE[i])
#define INIT(lib, work, conf) ((void (*)(u32, u32, void *))(*(u32 *)0x06000358))(lib, work, conf)

enum { SelPart = 1, Format, Stat, Write, Read, Delete, Dir, Verify };

typedef struct {
	u8  name[12];
	u8  comment[11];
	u8  lang;
	u32 date;
	u32 size;
	u16 blocks;
} BupDir;

typedef struct { u32 totalsize, totalblock, blocksize, freesize, freeblock, datanum; } BupStat;

static int nres, nfail;        /* no .data in the cartridge image: set in _main */

/* Step n: got at RES[0x80+n], wanted at RES[0xc0+n], its name (in the cartridge) at RES[0x100+n]. */
static void step(char *what, int got, int want)
{
	RES[0x80+nres] = got;
	RES[0xc0+nres] = want;
	RES[0x100+nres] = (int)what;
	nres++;
	if(got!=want)
		nfail++;
	RES[1] = nfail;
}

static u16 conf[8];
static u8 data1[100], data2[3000], back[3000];
static BupDir tb[16];

static void fill(u8 *p, int n, int seed)
{
	int i;
	for(i=0; i<n; i++)
		p[i] = seed + i*7;
}

static void mkdir(BupDir *d, char *name, char *comment, int size)
{
	int i;
	memset(d, 0, sizeof(*d));
	for(i=0; name[i]; i++) d->name[i] = name[i];
	for(i=0; comment[i]; i++) d->comment[i] = comment[i];
	d->lang = 1;
	d->date = 0x1234567;
	d->size = size;
}

int _main(void)
{
	BupStat st;
	BupDir d;
	int r, i, fresh, wrote = 0;

	memset((void *)RES, 0, 0x100);
	nres = 0;
#ifdef NOHOOK
	r = 1;
#else
	r = bupsd_install();
#endif
	step("install", r, 1);

	memset(conf, 0, sizeof(conf));
	INIT(LIB, WORK, conf);
	for(i=0; i<8; i++)
		RES[0x50+i] = conf[i];
	step("conf1.unit", conf[2], 2);           /* the external device is there */
	step("conf1.parts", conf[3], 1);
	for(i=0; i<4; i++){
		memset(&st, 0xee, sizeof(st));
		RES[0x140+i*8] = F(Stat)(i, 0, &st);
		RES[0x141+i*8] = st.totalsize;
		RES[0x142+i*8] = st.totalblock;
		RES[0x143+i*8] = st.blocksize;
		RES[0x144+i*8] = st.freesize;
		RES[0x145+i*8] = st.freeblock;
		RES[0x146+i*8] = st.datanum;
	}
	r = F(Stat)(EXT, 0, &st);
	fresh = (r==2);                              /* a card that was never formatted */
	step("stat ext", r, fresh? 2 : 0);
	RES[0x30] = st.totalblock;
	RES[0x31] = st.blocksize;
	RES[0x32] = st.freeblock;
	RES[0x33] = st.datanum;
	if(fresh){
		step("format", F(Format)(EXT), 0);
		step("stat after format", F(Stat)(EXT, 0, &st), 0);
		RES[0x34] = st.totalblock;
		RES[0x35] = st.freeblock;
	}
	step("internal stat", F(Stat)(0, 0, &st), 0);   /* the console's own memory is untouched */
	RES[0x36] = st.totalsize;

	step("sel part", F(SelPart)(EXT, 1), 0);

	fill(data1, sizeof(data1), 3);
	fill(data2, sizeof(data2), 90);
	RES[0x60] = (int)data1; RES[0x61] = (int)conf; RES[0x62] = data1[0]; RES[0x63] = ((u8 *)conf)[0]; RES[0x64] = data1[1];
	r = F(Dir)(EXT, "SDTEST01", 16, tb);
	RES[0x38] = r;
	if(r==0){                                    /* no such save yet */
		wrote = 1;
		mkdir(&d, "SDTEST01", "first", sizeof(data1));
		step("write 1", F(Write)(EXT, &d, data1, 0), 0);
		mkdir(&d, "SDTEST02", "second big", sizeof(data2));
		step("write 2", F(Write)(EXT, &d, data2, 0), 0);
		mkdir(&d, "SDTEST01", "again", sizeof(data1));
		step("write dup, mode 0", F(Write)(EXT, &d, data1, 0), 0);      /* overwrites */
		step("write dup, mode 1", F(Write)(EXT, &d, data1, 1), 6);      /* BUP_FOUND: refuses */
	}
	step("dir all", F(Dir)(EXT, "", 16, tb), 2);
	for(i=0; i<2; i++)
		RES[0x40+i] = tb[i].name[7];
	memset(back, 0, sizeof(back));
	step("read 1", F(Read)(EXT, "SDTEST01", back), 0);
	step("cmp 1", memcmp(back, data1, sizeof(data1))==0, 1);
	memset(back, 0, sizeof(back));
	step("read 2", F(Read)(EXT, "SDTEST02", back), 0);
	step("cmp 2", memcmp(back, data2, sizeof(data2))==0, 1);
	step("verify 2", F(Verify)(EXT, "SDTEST02", data2), 0);
	back[5] ^= 0xff;
	step("verify bad", F(Verify)(EXT, "SDTEST02", back), 7 /* BUP_NO_MATCH */);
	step("dir 1", F(Dir)(EXT, "SDTEST01", 16, tb), 1);
	RES[0x44] = tb[0].size;
	RES[0x45] = tb[0].date;

	if(RES[0x38]!=0){
		/* the saves were there already: delete one, so the host sees a removal */
		step("delete 1", F(Delete)(EXT, "SDTEST01"), 0);
		step("dir 1 gone", F(Dir)(EXT, "SDTEST01", 16, tb), 0);
	}
	RES[0x46] = *(volatile u8 *)0x20200000;      /* the MCU's write counter (card base + 0) */
	RES[0x47] = *(volatile u8 *)0x20200002;      /* BUP_Init calls caught */
	RES[0x48] = *(volatile u8 *)0x20200004;      /* how the last went */

	/* The game starts over: BUP_Init again, the same card. */
	memset(conf, 0, sizeof(conf));
	INIT(LIB, WORK, conf);
	step("re-init", conf[2], 2);
	step("re-stat", F(Stat)(EXT, 0, &st), 0);
	RES[0x49] = st.datanum;
	RES[0x4a] = *(volatile u8 *)0x20200002;

	RES[0] = 0x600df00d;
	while(1);
	return 0;
}

int printk(char *fmt, ...)
{
	return 0;
}
