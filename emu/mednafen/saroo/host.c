/*
 * Host runtime for the SAROO firmware's CD block (cdb.c, drive.c, disc.c,
 * audio.c from firmware/mcu, rewritten by hostify.py).
 *
 * What the cart has, and what stands in for it here:
 *
 *   RTX threads       The drive thread is a pthread, but only one context
 *                     runs at a time: the emulator hands it the baton and
 *                     waits until it blocks on a semaphore. So it behaves
 *                     like a coroutine and runs are deterministic.
 *   EXTI1 + irq thread
 *                     irq_service(), the loop from main.c, run in the
 *                     emulator's context when the FPGA's IRQ line rises
 *                     (after exti_latency_ns).
 *   TIM6              The drive thread's one-shot sleep: armed when the
 *                     thread blocks with CEN set, fires TIM6_DAC_IRQHandler.
 *   I2S DMA           Stream 1 in double-buffer mode: one transfer-complete
 *                     every 588 samples (1/75 s), which calls
 *                     DMA1_Stream1_IRQHandler; finished buffers go to a ring
 *                     that the SCSP reads as CDDA.
 *   FPGA              The CD-block side of SSMaster.v: CR1-4/RESP, HIRQ and
 *                     mask, the 2048-word FIFO with its IRQ thresholds.
 *   FatFs             Host stdio.
 *
 * Firmware code always runs in zero emulated time; time only moves between
 * calls, in saroo_advance().
 */
#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <errno.h>
#include <pthread.h>
#include <sys/stat.h>
#include <unistd.h>

#include "fw_host.h"
#include "host.h"

u8 host_axi[0x80000];
u8 host_ahb[0x20000];
u8 host_clog[16 + CLOG_MAX*CLOG_ESIZE];
u8 host_pack[0x800000];

TIM_TypeDef host_tim6;
SPI_TypeDef host_spi2;
DMA_TypeDef host_dma1;
DMA_Stream_TypeDef host_dma1_s1;
DMAMUX_Channel_TypeDef host_dmamux1_c1;

int cfg_fast;
int log_level = 1;
int host_busy_us = -1;    /* MDFN_SS_CDB_BUSY_US */
int host_auth_csct_us = -1, host_auth_done_us = -1;
int host_seek_mednafen = 0;  /* MDFN_SS_CDB_SEEK=mednafen */

/* Mednafen's seek (cdb.cpp DRIVEPHASE_SEEK_START3), in microseconds of its
   11.2896 MHz drive clock: 12 sector times, 26 (out) or 28 (back) clocks per
   sector, and one more sector time for a back or long seek. */
unsigned host_seek_time(unsigned from, unsigned to)
{
	const double clk = 44100.0 * 256;
	int d = (int)to - (int)from;
	double c = 12 * clk / 150 + (double)(d < 0 ? -d : d) * (d < 0 ? 28 : 26)
		+ ((d < 0 || d >= 150) ? clk / 150 : 0);
	return (unsigned)(c / clk * 1e6);
}

void TIM6_DAC_IRQHandler(void);
void DMA1_Stream1_IRQHandler(void);

static SarooConfig cfg;
static uint64_t now_ns;

#define NEVER  UINT64_MAX

static void periph_sync(void);
static void fw_run(void);

/******************************************************************************/
/* Console */

static void console_out(const char *s)
{
	if(cfg.console)
		cfg.console(s);
	else
		fputs(s, stderr);
}

int printk(const char *fmt, ...)
{
	char buf[512];
	va_list ap;
	va_start(ap, fmt);
	int n = vsnprintf(buf, sizeof(buf), fmt, ap);
	va_end(ap);
	console_out(buf);
	return n;
}

int sprintk(char *sbuf, const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	int n = vsprintf(sbuf, fmt, ap);
	va_end(ap);
	return n;
}

void memcpy32(void *dst, void *src, int len)
{
	memcpy(dst, src, len);
}

/******************************************************************************/
/* What main.c provides */

u32 now_us(void)
{
	return (u32)(now_ns/1000);
}

void sleep_us(u32 us)
{
	osDelay((us+9999)/10000);
}

void fs_lock(void)   { }
void fs_unlock(void) { }

void header_restore_hint(u32 fad)
{
	(void)fad;
}

/******************************************************************************/
/* Threads and semaphores */

typedef struct {
	int count, max;
} SEM;

typedef struct {
	pthread_t th;
	pthread_cond_t cv;
	void (*fn)(void *);
	void *arg;
	int prio;
	int started;
	SEM *wait_sem;
	uint64_t wake_ns;
	const char *name;
} FTHREAD;

#define MAX_THREADS 4
static FTHREAD thr[MAX_THREADS];
static int nthr;
static int cur = -1;            /* running firmware thread, -1 = emulator */
static pthread_mutex_t bm = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t host_cv = PTHREAD_COND_INITIALIZER;

static void *thread_main(void *p)
{
	FTHREAD *t = p;
	int id = t - thr;
	pthread_mutex_lock(&bm);
	while(cur!=id)
		pthread_cond_wait(&t->cv, &bm);
	pthread_mutex_unlock(&bm);
	t->fn(t->arg);
	fprintf(stderr, "saroo: thread %s returned\n", t->name);
	abort();
}

/* Emulator -> thread id, until it blocks. */
static void switch_to(int id)
{
	pthread_mutex_lock(&bm);
	cur = id;
	pthread_cond_signal(&thr[id].cv);
	while(cur!=-1)
		pthread_cond_wait(&host_cv, &bm);
	pthread_mutex_unlock(&bm);
	periph_sync();
}

/* Running thread -> emulator, until the scheduler picks it again. */
static void block_self(void)
{
	int id = cur;
	pthread_mutex_lock(&bm);
	cur = -1;
	pthread_cond_signal(&host_cv);
	while(cur!=id)
		pthread_cond_wait(&thr[id].cv, &bm);
	pthread_mutex_unlock(&bm);
}

osThreadId_t osThreadNew(void (*func)(void *), void *arg, const osThreadAttr_t *attr)
{
	if(nthr>=MAX_THREADS)
		abort();
	FTHREAD *t = &thr[nthr];
	memset(t, 0, sizeof(*t));
	pthread_cond_init(&t->cv, NULL);
	t->fn = func;
	t->arg = arg;
	t->prio = attr? attr->priority : osPriorityNormal;
	t->name = (attr && attr->name)? attr->name : "?";
	t->wake_ns = NEVER;
	nthr++;
	pthread_attr_t pa;
	pthread_attr_init(&pa);
	pthread_attr_setstacksize(&pa, 1<<20);
	pthread_create(&t->th, &pa, thread_main, t);
	pthread_attr_destroy(&pa);
	return t;
}

osSemaphoreId_t osSemaphoreNew(uint32_t max_count, uint32_t initial_count, const void *attr)
{
	(void)attr;
	SEM *s = calloc(1, sizeof(SEM));
	s->max = max_count;
	s->count = initial_count;
	return s;
}

static osStatus_t wait_for(SEM *s, uint64_t wake)
{
	if(cur<0){
		/* The emulator's context never blocks. */
		fprintf(stderr, "saroo: blocking call outside a firmware thread\n");
		abort();
	}
	FTHREAD *t = &thr[cur];
	t->wait_sem = s;
	t->wake_ns = wake;
	block_self();
	t->wait_sem = NULL;
	t->wake_ns = NEVER;
	if(s && s->count>0){
		s->count--;
		return osOK;
	}
	return osErrorTimeout;
}

osStatus_t osSemaphoreAcquire(osSemaphoreId_t sem, uint32_t timeout)
{
	SEM *s = sem;
	if(s->count>0){
		s->count--;
		return osOK;
	}
	if(timeout==0)
		return osErrorTimeout;
	uint64_t wake = (timeout==osWaitForever)? NEVER : now_ns + (uint64_t)timeout*10000000ull;
	return wait_for(s, wake);
}

osStatus_t osSemaphoreRelease(osSemaphoreId_t sem)
{
	SEM *s = sem;
	if(s->count<s->max)
		s->count++;
	return osOK;
}

/* RTX ticks at 100 Hz. */
osStatus_t osDelay(uint32_t ticks)
{
	wait_for(NULL, now_ns + (uint64_t)ticks*10000000ull);
	return osOK;
}

static int thread_ready(FTHREAD *t)
{
	if(!t->started)
		return 1;
	if(t->wait_sem && t->wait_sem->count>0)
		return 1;
	return t->wake_ns<=now_ns;
}

/******************************************************************************/
/* FPGA */

#define FIFO_DEPTH 2048

static struct {
	u16 ctrl, stat;
	u16 cr[4];          /* Saturn's command */
	u16 resp[4];        /* what the Saturn reads as CR1-4 */
	u16 hirq, hmask;
	int in_cmd;
	int line;
	u16 fifo[FIFO_DEPTH];
	int frp, fn;
	u32 rcnt;
	u16 last_out;
	u32 underflow, overflow;
	int irq_out;
} fp;

static uint64_t exti_due = NEVER;

static void update_saturn_irq(void)
{
	int lv = (fp.hirq & fp.hmask)!=0;
	if(lv!=fp.irq_out){
		fp.irq_out = lv;
		if(cfg.set_irq)
			cfg.set_irq(lv);
	}
}

static void update_irq(void)
{
	int line = (fp.stat & fp.ctrl & 7)!=0;
	if(line && !fp.line && exti_due==NEVER)
		exti_due = now_ns + cfg.exti_latency_ns;
	fp.line = line;
}

static void fifo_push(u16 v)
{
	if(fp.fn>=FIFO_DEPTH){
		fp.overflow++;
		return;
	}
	fp.fifo[(fp.frp+fp.fn)%FIFO_DEPTH] = v;
	fp.fn++;
}

static u16 fifo_pop(void)
{
	u16 v = fp.fifo[fp.frp];
	fp.frp = (fp.frp+1)%FIFO_DEPTH;
	fp.fn--;
	return v;
}

u16 fpga_rd(u32 off)
{
	switch(off){
	case 0x00: return 0x5253;
	case 0x02: return 0x1206;
	case 0x04: return fp.ctrl;
	case 0x06: return fp.stat | (fp.in_cmd? STAT_IN_CMD : 0);
	case 0x08:
	case 0x0a:
		/* PUT: the MCU reads what the Saturn wrote. */
		if(fp.fn==0)
			return fp.last_out;
		fp.last_out = fifo_pop();
		if(fp.fn==0){
			fp.stat |= STIRQ_DAT;
			update_irq();
		}
		return fp.last_out;
	case 0x0c: {
		int full = fp.fn>=FIFO_DEPTH;
		return ((fp.rcnt>>4)&0xf000) | (full? 0x0800 : 0) | (fp.fn&0x7ff);
	}
	case 0x0e: return fp.rcnt & 0xffff;
	case 0x10: return 0;           /* SS_CMD: no menu here */
	case 0x12: return 0;
	case 0x14: return SS_CTRL_EN;
	case 0x20: case 0x22: case 0x24: case 0x26:
		return fp.cr[(off-0x20)/2];
	case 0x28: return fp.hirq;
	case 0x2a: return fp.hmask;
	}
	return 0;
}

void fpga_wr(u32 off, u32 v)
{
	v &= 0xffff;
	switch(off){
	case 0x04:
		fp.ctrl = v;
		if(v&FIFO_RESET){
			if(fp.fn)
				fp.stat |= STIRQ_DAT;   /* the FIFO went empty */
			fp.fn = fp.frp = 0;
		}
		break;
	case 0x06:
		fp.stat &= ~(v&7);
		break;
	case 0x08:
		fifo_push(v);
		break;
	case 0x0e:
		fp.rcnt = 0;
		break;
	case 0x20: case 0x22: case 0x24: case 0x26:
		fp.resp[(off-0x20)/2] = v;
		break;
	case 0x28:
		fp.hirq |= v;
		update_saturn_irq();
		break;
	case 0x2c:
		fp.hirq &= ~v;
		update_saturn_irq();
		break;
	}
	update_irq();
}

/* Saturn side */

uint16_t saroo_read(unsigned off)
{
	switch(off){
	case 0x0:
		if(fp.ctrl&FIFO_PUT)
			return 0;
		if(fp.fn==0){
			if(fp.underflow++<8)
				cdb_event(0x80, fp.underflow, fp.rcnt>>16, fp.rcnt);
			return (fp.last_out>>8) | (fp.last_out<<8);
		}else{
			int before = fp.fn;
			fp.last_out = fifo_pop();
			fp.rcnt = (fp.rcnt+1)&0xfffff;
			if(fp.fn==0 || (before>=256 && fp.fn<256)){
				fp.stat |= STIRQ_DAT;
				update_irq();
			}
		}
		/* FIFO words reach the Saturn in memory byte order. */
		return (fp.last_out>>8) | (fp.last_out<<8);
	case 0x2: return fp.hirq;
	case 0x3: return fp.hmask;
	case 0x6: case 0x7: case 0x8:
		return fp.resp[off-6];
	case 0x9:
		fp.in_cmd = 0;
		return fp.resp[3];
	}
	return 0;
}

void saroo_write(unsigned off, uint16_t v, uint16_t mask)
{
	switch(off){
	case 0x0:
		if(fp.ctrl&FIFO_PUT){
			int before = fp.fn;
			fifo_push((v>>8) | (v<<8));
			if(before==1023 && fp.fn==1024){
				fp.stat |= STIRQ_DAT;
				update_irq();
			}
		}
		break;
	case 0x2:
		fp.hirq &= (v | ~mask);
		update_saturn_irq();
		break;
	case 0x3:
		fp.hmask = (fp.hmask & ~mask) | (v & mask);
		update_saturn_irq();
		break;
	case 0x6: case 0x7: case 0x8: case 0x9:
		fp.cr[off-6] = (fp.cr[off-6] & ~mask) | (v & mask);
		if(off==0x9 && mask==0xffff){
			fp.in_cmd = 1;
			fp.stat |= STIRQ_CDC;
			update_irq();
		}
		break;
	}
	fw_run();
}

/******************************************************************************/
/* EXTI1 and the irq thread (main.c) */

static void irq_service(void)
{
	/* EXTI1_IRQHandler */
	fpga_wr(0x04, fp.ctrl & ~7);

	/* irq_thread */
	for(int guard=0; guard<100000; guard++){
		u16 stat = fpga_rd(0x06);
		fpga_wr(0x06, stat);
		if((stat&7)==0){
			fpga_wr(0x04, fp.ctrl | STIRQ_CDC | STIRQ_CMD | (cdb_dat_on()? STIRQ_DAT : 0));
			return;
		}
		if(stat&STIRQ_DAT)
			cdb_trans_irq();
		if(stat&STIRQ_CDC)
			cdb_command();
	}
	fprintf(stderr, "saroo: irq loop does not settle\n");
	abort();
}

/******************************************************************************/
/* TIM6 and the I2S DMA */

#define TIM6_HOST_ARMED 0x80000000u
static uint64_t tim6_due = NEVER;

static int dma_running;
static uint64_t dma_t0, dma_n, dma_due = NEVER;

/* 588 samples at 44.1 kHz */
static uint64_t dma_time(uint64_t n)
{
	return dma_t0 + n*588ull*1000000000ull/44100ull;
}

#define CDDA_RING 8192
static int16_t cdda_ring[CDDA_RING][2];
static int cdda_rp, cdda_n;

static void cdda_put(const u8 *buf)
{
	for(int i=0; i<588; i++){
		if(cdda_n>=CDDA_RING){
			cdda_rp = (cdda_rp+1)%CDDA_RING;
			cdda_n--;
		}
		int w = (cdda_rp+cdda_n)%CDDA_RING;
		cdda_ring[w][0] = (int16_t)(buf[i*4+0] | (buf[i*4+1]<<8));
		cdda_ring[w][1] = (int16_t)(buf[i*4+2] | (buf[i*4+3]<<8));
		cdda_n++;
	}
}

void saroo_cdda(int16_t out[2])
{
	if(cdda_n==0){
		out[0] = out[1] = 0;
		return;
	}
	out[0] = cdda_ring[cdda_rp][0];
	out[1] = cdda_ring[cdda_rp][1];
	cdda_rp = (cdda_rp+1)%CDDA_RING;
	cdda_n--;
}

/* After firmware code ran: see what it did to TIM6 and the DMA. */
static void periph_sync(void)
{
	u32 c = host_tim6.CR1;
	if(c&1){
		tim6_due = now_ns + (uint64_t)(host_tim6.ARR+1)*(host_tim6.PSC+1)*5;  /* 200 MHz */
		host_tim6.CR1 = (c&~1u) | TIM6_HOST_ARMED;
	}else if(!(c&TIM6_HOST_ARMED)){
		tim6_due = NEVER;
	}

	int en = host_dma1_s1.CR & 1;
	if(en && !dma_running){
		dma_running = 1;
		dma_t0 = now_ns;
		dma_n = 1;
		dma_due = dma_time(1);
		host_dma1_s1.CR &= ~(1u<<19);
	}else if(!en && dma_running){
		dma_running = 0;
		dma_due = NEVER;
	}
}

static void dma_tc(void)
{
	int ct = (host_dma1_s1.CR>>19)&1;
	uintptr_t done = ct? host_dma1_s1.M1AR : host_dma1_s1.M0AR;
	cdda_put((const u8 *)done);
	host_dma1_s1.CR ^= 1u<<19;
	host_dma1.LISR |= 0x800;
	dma_n++;
	dma_due = dma_time(dma_n);
	DMA1_Stream1_IRQHandler();
	periph_sync();
}

/******************************************************************************/
/* Scheduling */

static void fw_run(void)
{
	for(int guard=0; ; guard++){
		if(guard>200000){
			fprintf(stderr, "saroo: firmware does not settle at %llu ns\n", (unsigned long long)now_ns);
			abort();
		}
		if(exti_due<=now_ns){
			exti_due = NEVER;
			irq_service();
			periph_sync();
			continue;
		}
		int best = -1;
		for(int i=0; i<nthr; i++){
			if(thread_ready(&thr[i]) && (best<0 || thr[i].prio>thr[best].prio))
				best = i;
		}
		if(best<0)
			return;
		thr[best].started = 1;
		switch_to(best);
	}
}

static uint64_t next_thread_wake(void)
{
	uint64_t t = NEVER;
	for(int i=0; i<nthr; i++)
		if(thr[i].wake_ns<t)
			t = thr[i].wake_ns;
	return t;
}

uint64_t saroo_next_event(void)
{
	uint64_t t = exti_due;
	if(tim6_due<t) t = tim6_due;
	if(dma_due<t) t = dma_due;
	uint64_t w = next_thread_wake();
	if(w<t) t = w;
	return t;
}

void saroo_advance(uint64_t target)
{
	fw_run();
	while(1){
		uint64_t t = saroo_next_event();
		if(t>target)
			break;
		if(t>now_ns)
			now_ns = t;
		if(tim6_due<=now_ns){
			tim6_due = NEVER;
			host_tim6.CR1 &= ~TIM6_HOST_ARMED;
			host_tim6.SR = 1;
			TIM6_DAC_IRQHandler();
			periph_sync();
		}
		if(dma_due<=now_ns)
			dma_tc();
		fw_run();
	}
	if(target>now_ns)
		now_ns = target;
	fw_run();
}

uint64_t saroo_now(void)
{
	return now_ns;
}

/******************************************************************************/
/* Boot */

int saroo_init(const SarooConfig *c)
{
	cfg = *c;
	cfg_fast = cfg.fast;
	log_level = cfg.log_level;
	const char *busy = getenv("MDFN_SS_CDB_BUSY_US");
	if(busy && *busy){
		host_busy_us = atoi(busy);
		printk("saroo: BUSY_US overridden to %d\n", host_busy_us);
	}
	const char *seek = getenv("MDFN_SS_CDB_SEEK");
	if(seek && !strcmp(seek, "mednafen")){
		/* Mednafen's CD block timing: 256,000-clock seek start (22.7 ms
		   BUSY), its seek formula, and authentication done in ~0.13 s. */
		host_seek_mednafen = 1;
		host_busy_us = 22700;
		host_auth_csct_us = 60000;
		host_auth_done_us = 130000;
		printk("saroo: Mednafen drive timing\n");
	}
	const char *area = getenv("MDFN_SS_CDB_AREA");
	if(area && *area)
		console_area = strtol(area, NULL, 0);   /* as the menu's MC_AREA */
	drive_init();
	cdb_init();
	cdb_power_on();
	fpga_wr(0x04, STIRQ_CDC | STIRQ_CMD);
	fw_run();
	return 0;
}

/* MC_MOUNT then MC_BOOT, as the menu does before it resets the Saturn. */
void saroo_power_on(void)
{
	drive_stop_all();
	fw_run();
	trans_reset();
	if(disc_open(cfg.image)<0)
		printk("saroo: no disc\n");
	memset(host_pack, 0, sizeof(host_pack));
	if(cfg.pack && *cfg.pack)
		trans_load_file(cfg.pack);
	else
		trans_load(cfg.image);
	disc_region_arm();
	/* SH7095's instruction fast map reads native 16-bit words. */
	for(unsigned i=0; i<sizeof(host_pack); i+=2){
		u8 t=host_pack[i]; host_pack[i]=host_pack[i+1]; host_pack[i+1]=t;
	}
	drive_set_fast(cfg.fast);
	cdb_init();
	drive_disc_changed();
	cdb_report_disc_change();
	cdb_log_reset();
	cdb_power_on();
	fw_run();
}

/* NRESET: the FPGA's registers go back to reset; the MCU keeps running. */
void saroo_saturn_reset(void)
{
	fp.hirq = 0;
	fp.hmask = 0;
	fp.in_cmd = 0;
	fp.stat = 0;
	fp.fn = fp.frp = 0;
	fp.rcnt = 0;
	update_saturn_irq();
	update_irq();
}

void saroo_save_log(const char *path)
{
	/* The test stub writes STRT to this CS0 word when it executes. */
	if(host_pack[0xac]=='T' && host_pack[0xad]=='S' &&
	   host_pack[0xae]=='T' && host_pack[0xaf]=='R'){
		u32 a=(host_pack[0xc5]<<24)|(host_pack[0xc4]<<16)|
		      (host_pack[0xc7]<<8)|host_pack[0xc6];
		u32 s=(host_pack[0xc9]<<24)|(host_pack[0xc8]<<16)|
		      (host_pack[0xcb]<<8)|host_pack[0xca];
		u32 cp=(host_pack[0xd5]<<24)|(host_pack[0xd4]<<16)|
		       (host_pack[0xd7]<<8)|host_pack[0xd6];
		u32 cid=0, cf=0;
		if(cp>=0x22800000 && cp<0x22fffff8){
			u32 o=cp-0x22800000;
			cid=(host_pack[o+1]<<24)|(host_pack[o]<<16)|(host_pack[o+3]<<8)|host_pack[o+2];
			cf=(host_pack[o+5]<<24)|(host_pack[o+4]<<16)|(host_pack[o+7]<<8)|host_pack[o+6];
		}
		printk("trans: Saturn stub, PTCH applied=%u skipped=%u, cue=%u:%u\n", a, s, cid, cf);

	}
	cdb_log_state();
	cdb_log_save(path);
}

/******************************************************************************/
/* FatFs on host files. The FILE* lives in fp->obj.fs. */

#define HFILE(f) ((FILE *)(void *)(f)->obj.fs)

FRESULT f_open(FIL *f, const TCHAR *path, BYTE mode)
{
	memset(f, 0, sizeof(*f));
	const char *m = (mode&FA_WRITE)? ((mode&FA_CREATE_ALWAYS)? "wb" : "r+b") : "rb";
	FILE *h = fopen(path, m);
	if(!h)
		return FR_NO_FILE;
	fseeko(h, 0, SEEK_END);
	f->obj.objsize = ftello(h);
	fseeko(h, 0, SEEK_SET);
	f->obj.fs = (FATFS *)(void *)h;
	f->flag = mode;
	return FR_OK;
}

FRESULT f_close(FIL *f)
{
	if(HFILE(f))
		fclose(HFILE(f));
	f->obj.fs = NULL;
	return FR_OK;
}

FRESULT f_read(FIL *f, void *buf, UINT btr, UINT *br)
{
	size_t n = fread(buf, 1, btr, HFILE(f));
	*br = n;
	f->fptr += n;
	return FR_OK;
}

FRESULT f_write(FIL *f, const void *buf, UINT btw, UINT *bw)
{
	size_t n = fwrite(buf, 1, btw, HFILE(f));
	*bw = n;
	f->fptr += n;
	return (n==btw)? FR_OK : FR_DISK_ERR;
}

FRESULT f_lseek(FIL *f, FSIZE_t ofs)
{
	if(ofs==CREATE_LINKMAP)
		return FR_OK;
	if(fseeko(HFILE(f), ofs, SEEK_SET))
		return FR_DISK_ERR;
	f->fptr = ofs;
	return FR_OK;
}

FRESULT f_stat(const TCHAR *path, FILINFO *fno)
{
	struct stat st;
	if(stat(path, &st))
		return FR_NO_FILE;
	memset(fno, 0, sizeof(*fno));
	fno->fsize = st.st_size;
	return FR_OK;
}

/* The translation pack picker's file work. The host has no /SAROO/TRANS to list. */
FRESULT f_unlink(const TCHAR *path)
{
	return unlink(path)? FR_NO_FILE : FR_OK;
}

FRESULT f_rename(const TCHAR *from, const TCHAR *to)
{
	return rename(from, to)? FR_DENIED : FR_OK;
}

/* trans.c's pack verification record directory. */
FRESULT f_mkdir(const TCHAR *path)
{
	if(!mkdir(path, 0755))
		return FR_OK;
	return errno==EEXIST? FR_EXIST : FR_NO_PATH;
}

FRESULT f_opendir(DIR *dp, const TCHAR *path)
{
	return FR_NO_PATH;
}

FRESULT f_readdir(DIR *dp, FILINFO *fno)
{
	fno->fname[0] = 0;
	return FR_OK;
}

FRESULT f_closedir(DIR *dp)
{
	return FR_OK;
}
