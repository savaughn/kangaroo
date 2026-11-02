/*
 * The CD drive, modelled in time.
 *
 * One thread owns the pickup. Commands only post requests; the thread picks
 * them up between sectors, so status moves through BUSY -> SEEK -> PLAY ->
 * PAUSE the way a real drive's does:
 *
 *   - Seeks take time that grows with the distance travelled.
 *   - Data sectors arrive at 75 or 150 per second (1x / 2x).
 *   - CDDA is paced by the I2S clock. The reported FAD is the sector being
 *     played, and PEND is raised once the last one has been played.
 *   - A full buffer stops the pickup; it resumes after a rotational wait
 *     once the Saturn frees a sector.
 *
 * "fast" mode drops the seek and sector timing (SAROO-like loading).
 */
#include "fw.h"

DRIVE_REPORT drv;

enum { D_IDLE, D_SEEK, D_SEEKONLY, D_READ, D_BUFWAIT, D_DRAIN, D_SCAN, D_SPINUP, D_AUTH, D_ENDING, D_HALTING };
enum { R_NONE, R_PLAY, R_SEEK, R_PAUSE, R_STOP, R_DISC, R_SCAN, R_AUTH, R_HALT };

static osSemaphoreId_t sem_drive;

/* Request mailbox, written by the command thread. */
static volatile int req;
static u32 rq_start, rq_end;
static int rq_maxrep, rq_kind, rq_move, rq_scan;
static volatile u32 gen;

/* Thread-private state */
static int dstate;
static int kind;               /* PLAY_SECTOR / FILE / DIR, 0 when idle */
static u32 play_start, play_end;
static int maxrep;
static u32 head;               /* next sector the pickup reads */
static u32 deadline;           /* end of seek / next data sector */
static u32 next_peri;
static int scan_back;
static u32 busy_end;       /* BUSY is reported until then */

#define BUSY_US 20000          /* real drive: BUSY 11-30 ms after seek or play */
static int last_audio;

#define PERIOD_1X   13333      /* us per sector at 1x */
#define PERIOD_IDLE 16570      /* periodic report when not reading (Mednafen: 187065 CD clocks) */

static u8 *raw = (u8 *)0x24078000;   /* AXI SRAM, reachable by SD DMA */

/******************************************************************************/
/* Timer-driven sleep: TIM6 one-shot releases the same semaphore that
   commands and the audio DMA use, so any of them wakes the thread. */

void TIM6_DAC_IRQHandler(void)
{
	TIM6->SR = 0;
	osSemaphoreRelease(sem_drive);
}

static void wait_until(u32 t)
{
	s32 dt = (s32)(t - now_us());
	if(dt<=0)
		return;
	if(dt<20) dt = 20;
	if(dt>600000) dt = 600000;
	TIM6->CR1 = 0;
	TIM6->ARR = dt/10;
	TIM6->CNT = 0;
	TIM6->SR  = 0;
	TIM6->CR1 = 0x000d;  /* OPM, URS, CEN */
	osSemaphoreAcquire(sem_drive, osWaitForever);
}

void drive_wake(void)
{
	osSemaphoreRelease(sem_drive);
}

static void audio_notify(void)
{
	osSemaphoreRelease(sem_drive);
}

/******************************************************************************/

static u32 isqrt(u32 v)
{
	u32 r = 0, b = 1u<<30;
	while(b>v) b >>= 2;
	while(b){
		if(v>=r+b){ v -= r+b; r = (r>>1)+b; }
		else r >>= 1;
		b >>= 2;
	}
	return r;
}

/* Fitted to the real drive (tests/cdtiming, run2), after its 20 ms BUSY:
   +300 sectors 96 ms, +2000 619 ms, +221k outward 700 ms, 223k inward
   990 ms. Inward is slower: the disc has to speed up. */
static u32 seek_time(u32 from, u32 to)
{
	if(drv.fast)
		return 0;
	u32 d = (from>to)? from-to : to-from;
	if(d==0)
		return 0;
	if(d<50)
		return 15000;           /* same area: wait for the sector to come round */
	if(d<2000)
		return 15000 + (d-50)*310;
	return 619000 + (d-2000)*((to<from)? 168 : 37)/100;
}

static u32 data_period(void)
{
	return (drv.speed==2)? PERIOD_1X/2 : PERIOD_1X;
}

/* How often the periodic report (and SCDQ) comes. While the disc spins
   under the pickup (reading, or paused, which keeps tracking) it follows
   the sectors: 150/s on a data track at 2x, 75/s on audio. Otherwise
   (seek, standby, no disc, authentication) every 16.6 ms. As Mednafen
   models it; Virtua Cop gives up waiting for SCDQ after about 9 ms. */
static u32 report_period(void)
{
	int spinning = dstate==D_READ || dstate==D_ENDING || dstate==D_BUFWAIT || dstate==D_DRAIN
		|| (dstate==D_IDLE && drv.status==ST_PAUSE);
	if(!spinning)
		return PERIOD_IDLE;
	return (drv.flags&0x8)? data_period() : PERIOD_1X;
}

/* From the first report after a play or seek command the drive gives the
   target as its position, with the CD-ROM flag clear, until sectors come
   (tests/cdtiming run2 seek4: the command's reply has the old FAD, the
   report 4.5 ms later the target; Mednafen's SeekStart does the same).
   Virtua Cop and Terra Cresta 3D wait for the target to show up. */
static void seek_report(u32 fad)
{
	drv.fad = fad;
	drv.flags = 0;
}

/******************************************************************************/
/* Requests (command thread) */

static void post(int r)
{
	int key = disable_irq();
	/* BUSY from the moment the command is answered, not when this thread
	   gets to it. */
	if(r==R_PLAY || r==R_SEEK || r==R_PAUSE)
		busy_end = now_us() + (drv.fast? 0 : BUSY_US);
	req = r;
	gen += 1;
	restore_irq(key);
	osSemaphoreRelease(sem_drive);
}

void drive_play(u32 start, u32 end, int max_repeat, int k, int move)
{
	trans_cue_play(start);
	int key = disable_irq();
	rq_start = start;
	rq_end = end;
	rq_maxrep = max_repeat;
	rq_kind = k;
	rq_move = move;
	kind = k;                /* visible to drive_kind() right away */
	drv.status = ST_BUSY;
	drv.repcnt = 0;
	restore_irq(key);
	post(R_PLAY);
}

void drive_seek(u32 fad)
{
	rq_start = fad;
	drv.status = ST_BUSY;
	post(R_SEEK);
}

void drive_pause(void)
{
	post(R_PAUSE);
}

void drive_stop_all(void)
{
	post(R_STOP);
}

/* Seek to position 0: stop the disc. Mednafen: BUSY with every position
   field ff, STANDBY 380,000 drive clocks (34 ms) later, and it stays there
   until the next play or seek; a pause while stopped seeks to FAD 150.
   Galaxy Fight stops the music this way when Start is pressed, and waits
   for STANDBY. */
#define HALT_US 34000

void drive_halt(void)
{
	drv.status = ST_BUSY;
	post(R_HALT);
}

void drive_disc_changed(void)
{
	post(R_DISC);
}

void drive_scan(int dir)
{
	rq_scan = dir;
	post(R_SCAN);
}

/* Disc authentication, timed like the real drive (tests/cdtiming, run2):
   BUSY with the position reading ffff, CSCT after 127 ms, EFLS after
   4.45 s. */
#define AUTH_CSCT_US   127000
#define AUTH_DONE_US  4450000
static u32 auth_t0;
static int auth_csct;

void drive_auth(void)
{
	post(R_AUTH);
}

/* What the status registers show: BUSY for a while after a command that
   moves the pickup, even a pause (Amagi Shien and Hissatsu Pachinko
   Collection wait for the status not to be PAUSE 1 ms after pausing). */
int drive_status(void)
{
	if(busy_end && (s32)(now_us()-busy_end)<0)
		return ST_BUSY;
	return drv.status;
}

int drive_dstate(void)
{
	return dstate;
}

/* Sectors are being read for the Saturn: the SD card is busy with the disc.
 * Not D_BUFWAIT: a drive parked on a full buffer reads nothing. */
int drive_streaming(void)
{
	return dstate==D_READ || dstate==D_DRAIN || dstate==D_ENDING;
}

int drive_kind(void)
{
	return kind;
}

void drive_set_fast(int fast)
{
	drv.fast = fast;
}

void drive_set_speed(int speed)
{
	drv.speed = speed;
}

/******************************************************************************/

static void go_idle(int status)
{
	dstate = D_IDLE;
	kind = 0;
	drv.status = status;
}

static void take_request(void)
{
	int key = disable_irq();
	int r = req;
	req = R_NONE;
	u32 start = rq_start, end = rq_end;
	int mr = rq_maxrep, k = rq_kind, move = rq_move;
	restore_irq(key);

	u32 now = now_us();
	u32 busy = drv.fast? 0 : BUSY_US;
	if(r!=R_NONE && r!=R_AUTH)
		drv.auth = 0;
	if(r==R_PAUSE && drv.stopped){
		r = R_SEEK;
		start = 150;
	}
	if(r!=R_NONE && r!=R_HALT)
		drv.stopped = 0;

	switch(r){
	case R_PLAY: {
		u32 from = head;
		/* Mode bit 7 keeps the pickup where it is, if that is inside the
		   new range; otherwise the play starts at the beginning. */
		if(!move || head<start || head>=end)
			head = start;
		play_start = start;
		play_end = end;
		maxrep = mr;
		kind = k;
		drv.repcnt = 0;
		audio_stop();
		u32 st = seek_time(from, head);
		/* BUSY, then SEEK until the pickup arrives. */
		drv.status = (st>0)? ST_SEEK : ST_PLAY;
		deadline = now + busy + st;
		dstate = D_SEEK;
		seek_report(head);
		LOG(2, "drive: play %d..%d rep=%d kind=%d seek=%dus\n", start, end, mr, k, st);
		break;
	}
	case R_SEEK: {
		u32 st = seek_time(head, start);
		audio_stop();
		kind = 0;
		head = start;
		drv.status = ST_SEEK;
		deadline = now + busy + st;
		dstate = D_SEEKONLY;
		seek_report(head);
		break;
	}
	case R_PAUSE:
		audio_stop();
		if(dstate!=D_IDLE)
			drv.fad = head;
		go_idle(ST_PAUSE);
		break;
	case R_STOP:
		audio_stop();
		go_idle(disc_ready? ST_PAUSE : ST_NODISC);
		break;
	case R_HALT:
		audio_stop();
		kind = 0;
		drv.stopped = 1;
		drv.status = ST_BUSY;
		deadline = now + (drv.fast? 0 : HALT_US);
		dstate = D_HALTING;
		break;
	case R_DISC:
		audio_stop();
		head = 150;
		drv.fad = 150;
		drv.repcnt = 0;
		kind = 0;
		if(disc_ready){
			drv.status = ST_BUSY;
			deadline = now + (drv.fast? 1000 : 200000);   /* spin-up */
			dstate = D_SPINUP;
		}else{
			go_idle(ST_NODISC);
		}
		break;
	case R_AUTH:
		audio_stop();
		kind = 0;
		drv.auth = 1;
		drv.status = ST_BUSY;
		auth_t0 = now;
		auth_csct = 0;
		deadline = now + (drv.fast? 1000 : AUTH_CSCT_US);
		dstate = D_AUTH;
		break;
	case R_SCAN:
		audio_stop();
		scan_back = rq_scan;
		drv.status = ST_SCAN;
		dstate = D_SCAN;
		deadline = now;
		break;
	}
}

#define END_PEND_US   14000
#define END_PAUSE_US  30000
static int end_kind, end_stage;
static u32 end_t0;

static void end_of_range(void)
{
	if(maxrep==0xf || drv.repcnt<maxrep){
		/* Repeat: back to the start. Buffered audio keeps playing during
		   the seek, as it would have left the drive already. */
		if(drv.repcnt<0xe)
			drv.repcnt += 1;
		u32 st = seek_time(head, play_start);
		head = play_start;
		deadline = now_us() + st;
		dstate = D_SEEK;
		return;
	}

	if(last_audio){
		audio_end_marker();
		dstate = D_DRAIN;
		return;
	}

	/* Like the real drive (tests/cdtiming run2, end of the stream test):
	   BUSY right after the last sector, PEND 14 ms later with the status
	   still BUSY, then PAUSE (Mednafen: at its next 16.6 ms tick). Virtua
	   Cop and others wait for the status not to be PAUSE right after a
	   short read. */
	drv.fad = head;
	drv.status = ST_BUSY;
	end_kind = kind;
	end_t0 = now_us();
	end_stage = 0;
	deadline = end_t0 + (drv.fast? 0 : END_PEND_US);
	dstate = D_ENDING;
}

static void end_step(void)
{
	if(end_stage==0){
		end_stage = 1;
		if(end_kind==PLAY_DIR)
			cdb_dir_done();
		else
			HIRQ = (end_kind==PLAY_FILE)? (HIRQ_EFLS|HIRQ_PEND) : HIRQ_PEND;
		deadline = end_t0 + (drv.fast? 0 : END_PAUSE_US);
		return;
	}
	go_idle(ST_PAUSE);
}

static void read_audio(u32 fad)
{
	if(audio_queued()>=31){
		/* Ring full: the DMA notify wakes us when a sector has played. */
		u32 pf;
		if(audio_playing(&pf))
			drv.fad = pf;
		wait_until(now_us() + PERIOD_1X);
		return;
	}

	u32 g = gen;
	if(disc_read(fad, raw))
		memset(raw, 0, 2352);
	if(g!=gen || req)
		return;

	audio_push(raw, fad);
	head = fad+1;
	last_audio = 1;

	u32 pf;
	drv.fad = audio_playing(&pf)? pf : fad;
	if(drv.status!=ST_PLAY){
		drv.status = ST_PLAY;
		drv.flags = 0;
	}
}

static void read_data(u32 fad)
{
	u32 now = now_us();
	if(!drv.fast && (s32)(deadline-now)>0){
		wait_until(deadline);
		return;
	}

	if(cdb_free_blocks()==0){
		/* Buffer full: the drive pauses and waits for the Saturn. */
		HIRQ = HIRQ_BFUL;
		drv.status = ST_PAUSE;
		dstate = D_BUFWAIT;
		cdb_event(0x04, fad>>16, fad&0xffff, 0);
		return;
	}

	u32 g = gen;
	int err = disc_read(fad, raw);
	if(g!=gen || req)
		return;
	if(err){
		/* Keep the timeline; a read error looks like a bad sector. */
		memset(raw+16, 0, 2352-16);
	}

	header_restore_hint(fad);

	int key = disable_irq();
	if(g==gen && !req){
		cdb_filter_sector(fad, raw, 0);
		/* The pickup is past it: the real drive and Mednafen report the
		   next sector (cdtiming run2: last 0x267, reported 0x268). */
		drv.fad = fad+1;
		head = fad+1;
	}
	restore_irq(key);
	HIRQ = HIRQ_CSCT;
	last_audio = 0;
	if(drv.status!=ST_PLAY){
		drv.status = ST_PLAY;
		drv.flags = 0x8;
	}

	/* Next sector on the real-time grid. After a slow SD read, catch up by
	   at most 8 sectors so the average rate stays right. */
	u32 per = data_period();
	deadline += per;
	if((s32)(now - deadline) > (s32)(8*per))
		deadline = now - 8*per;
}

static void drive_thread(void *arg)
{
	next_peri = now_us();

	while(1){
		if(req)
			take_request();

		u32 now = now_us();
		if((s32)(now-next_peri)>=0){
			cdb_periodic();
			u32 per = report_period();
			next_peri += per;
			if((s32)(now-next_peri)>0)
				next_peri = now + per;
		}

		switch(dstate){
		case D_IDLE:
			wait_until(next_peri);
			break;

		case D_SPINUP:
			if((s32)(now-deadline)<0){
				wait_until(deadline<next_peri? deadline : next_peri);
				break;
			}
			go_idle(ST_PAUSE);
			break;

		case D_HALTING:
			if((s32)(now-deadline)<0){
				wait_until(deadline<next_peri? deadline : next_peri);
				break;
			}
			go_idle(ST_STANDBY);
			break;

		case D_SEEK:
		case D_SEEKONLY:
			if((s32)(now-deadline)<0){
				wait_until(deadline<next_peri? deadline : next_peri);
				break;
			}
			drv.fad = head;
			if(dstate==D_SEEKONLY){
				go_idle(ST_PAUSE);
				break;
			}
			dstate = D_READ;
			deadline = now;
			break;

		case D_READ: {
			if(head>=play_end){
				end_of_range();
				break;
			}
			int t = disc_track_of(head);
			if(t<0){
				/* Past the leadout. */
				drv.fad = head;
				go_idle(ST_PAUSE);
				HIRQ = HIRQ_PEND;
				break;
			}
			if(disc.tr[t].audio)
				read_audio(head);
			else
				read_data(head);
			break;
		}

		case D_BUFWAIT:
			if(cdb_free_blocks()>0){
				/* Wait for the sector to come round again. */
				deadline = now + seek_time(0, 1);
				drv.status = ST_SEEK;
				dstate = D_SEEK;
				break;
			}
			wait_until(next_peri);
			break;

		case D_DRAIN: {
			u32 pf;
			if(audio_drained()){
				drv.fad = play_end-1;
				go_idle(ST_PAUSE);
				HIRQ = HIRQ_PEND;
				break;
			}
			if(audio_playing(&pf))
				drv.fad = pf;
			wait_until(next_peri);
			break;
		}

		case D_ENDING:
			if((s32)(now-deadline)<0){
				wait_until(deadline<next_peri? deadline : next_peri);
				break;
			}
			end_step();
			break;

		case D_AUTH:
			if((s32)(now-deadline)<0){
				wait_until(deadline<next_peri? deadline : next_peri);
				break;
			}
			if(!auth_csct){
				auth_csct = 1;
				HIRQ = HIRQ_CSCT;
				deadline = auth_t0 + (drv.fast? 2000 : AUTH_DONE_US);
				break;
			}
			drv.auth = 0;
			go_idle(ST_PAUSE);
			cdb_auth_done();
			break;

		case D_SCAN:
			if((s32)(now-deadline)<0){
				wait_until(deadline);
				break;
			}
			if(scan_back==0)
				head += 8;
			else if(head>158)
				head -= 8;
			if(head>=disc.leadout)
				head = disc.leadout-1;
			drv.fad = head;
			deadline = now + PERIOD_1X;
			break;
		}
	}
}

void drive_init(void)
{
	memset(&drv, 0, sizeof(drv));
	drv.status = ST_NODISC;
	drv.speed = 2;
	drv.fad = 150;
	head = 150;
	dstate = D_IDLE;

	sem_drive = osSemaphoreNew(1, 0, NULL);
	audio_init(audio_notify);

	TIM6->CR1 = 0;
	TIM6->PSC = 2000-1;   /* 200 MHz / 2000 = 100 kHz */
	TIM6->SR = 0;
	TIM6->DIER = 1;
	NVIC_EnableIRQ(TIM6_DAC_IRQn);

	osThreadAttr_t attr;
	memset(&attr, 0, sizeof(attr));
	attr.name = "drive";
	attr.priority = osPriorityAboveNormal;
	attr.stack_size = 4096;
	osThreadNew(drive_thread, NULL, &attr);
}
