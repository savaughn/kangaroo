/*
 * CD-block timing test: runs the same command sequence against the console's
 * own CD block and against SAROO's emulation, logging every register change
 * with a timestamp, then saves both logs to the SD card.
 *
 * Launch from the SAROO menu ("Run binary file"); the menu has already
 * switched the real CD block on (cdblock_on) before jumping here.
 */
#include "util.h"
#include "cdb.h"

#define LOG_EVENTS  32768
#define LOG_REAL    ((Event *)0x00200000)   /* low work RAM, 512 KB each */
#define LOG_SAROO   ((Event *)0x00280000)

enum { BACKEND_REAL, BACKEND_SAROO };

enum {
	T_INIT = 1, T_AUTH, T_TOC, T_LATENCY, T_IDLE,
	T_SEEK1, T_SEEK2, T_SEEK3, T_SEEK4,
	T_STREAM, T_BUFFULL, T_CDDA,
};

/* File header, 1024 bytes, followed by Event records. */
typedef struct {
	char magic[4];          /* "CDT1" */
	u32 version;
	u32 backend;
	u32 n_events;
	u32 cal_frt_ticks;
	u32 cal_ss_us;
	u32 cal_vblanks;
	u32 tvstat;
	u32 ss_ver;
	u32 flags;              /* bit0: no image matched DISC_KEY */
	u32 auth_rc;
	u32 auth_status;
	char disc[64];
	u16 toc[204];
} Header;

static u32 hdr_mem[2][256];

typedef struct {
	u32 data_start, data_end;
	u32 audio_start, audio_len;
	u32 leadout;
	int tracks;
} DiscInfo;

/**********************************************************/

static void mark(int tag, int end)
{
	log_tag = tag;
	log_event(EV_MARK, HIRQ, end, 0, 0, 0);
}

static u32 ms_since(u32 t0)
{
	return ticks_us(timer_now() - t0) / 1000;
}

/*
 * Wait until the drive reports `want` steadily. A status of `want` right
 * after the command may be stale, so it only counts once the drive has shown
 * some other state or 300 ms have passed, and it must hold for 50 ms.
 * Status is refreshed with Get Status every 20 ms, plus periodic reports.
 */
static int wait_settle(int want, u32 timeout_ms, u32 *t_done)
{
	u32 t0 = timer_now(), last_q = t0, since = 0;
	int moved = 0, holding = 0;

	for (;;) {
		u32 now = timer_now();
		int st;

		if (now - last_q > ms_ticks(20)) {
			cd_get_status(NULL);
			last_q = timer_now();
		} else {
			cdb_poll();
		}
		st = cdb_status() & 0x0f;
		now = timer_now();

		if (st != want) {
			moved = 1;
			holding = 0;
		} else {
			if (!holding) {
				holding = 1;
				since = now;
			}
			if ((moved || now - t0 > ms_ticks(300)) &&
			    now - since > ms_ticks(50)) {
				if (t_done)
					*t_done = since;
				return 0;
			}
		}
		if (now - t0 > ms_ticks(timeout_ms))
			return -1;
	}
}

static void parse_toc(const u16 *toc, DiscInfo *d)
{
	int i, first = 1;

	memset(d, 0, sizeof(*d));
	for (i = 0; i < 99; i++) {
		u32 e = ((u32)toc[i * 2] << 16) | toc[i * 2 + 1];
		u32 fad = e & 0xffffff;
		int data = (e >> 24) & 0x40;

		if (e == 0xffffffff)
			continue;
		d->tracks++;
		if (data && first) {
			d->data_start = fad;
			first = 0;
		} else if (!first && !d->data_end) {
			d->data_end = fad;
		}
		if (!data && !d->audio_start)
			d->audio_start = fad;
		if (!data && d->audio_start == fad) {
			/* length runs to the next track or lead-out, fixed below */
			d->audio_len = 0xffffffff;
		}
	}
	d->leadout = (((u32)toc[202] << 16) | toc[203]) & 0xffffff;
	if (!d->data_end)
		d->data_end = d->leadout;

	if (d->audio_start) {
		u32 next = d->leadout;
		for (i = 0; i < 99; i++) {
			u32 e = ((u32)toc[i * 2] << 16) | toc[i * 2 + 1];
			u32 fad = e & 0xffffff;
			if (e != 0xffffffff && fad > d->audio_start && fad < next)
				next = fad;
		}
		d->audio_len = next - d->audio_start;
	}
}

/**********************************************************/

static void seek_test(int tag, u32 fad)
{
	u32 t0, td;

	mark(tag, 0);
	t0 = timer_now();
	if (cd_seek(fad)) {
		con_printf("  seek %6u: cmd failed\n", fad);
	} else if (wait_settle(STATUS_PAUSE, 6000, &td)) {
		con_printf("  seek %6u: timeout\n", fad);
	} else {
		con_printf("  seek %6u: %u ms\n", fad, ticks_us(td - t0) / 1000);
	}
	mark(tag, 1);
}

static void stream_test(const DiscInfo *d)
{
	u32 start = d->data_start + 16, n = 450;
	u32 t0, t_first = 0, t_last = 0, t_check;
	u32 drained = 0;

	if (start + n > d->data_end)
		n = d->data_end > start ? d->data_end - start : 0;
	if (n < 50) {
		con_printf("  stream: data track too short\n");
		return;
	}

	mark(T_STREAM, 0);
	cd_reset_selector(0xfc, 0);
	cd_set_size(0);
	cd_reset_selector(0, 0);
	cd_cddev_connect(0);
	cdb_clear(HIRQ_CSCT | HIRQ_PEND | HIRQ_BFUL);

	t0 = t_check = timer_now();
	cd_play(start, n);
	while (drained < n) {
		cdb_poll();
		if ((snap_hirq & (HIRQ_CSCT | HIRQ_PEND)) ||
		    timer_now() - t_check > ms_ticks(50)) {
			int k;

			if (snap_hirq & HIRQ_CSCT)
				cdb_clear(HIRQ_CSCT);
			k = cd_get_numsector(0);
			while (k-- > 0 && drained < n) {
				if (cd_read_one())
					break;
				drained++;
				if (drained == 1)
					t_first = timer_now();
				t_last = timer_now();
				log_event(EV_DRAIN, snap_hirq, drained, 0, 0, 0);
			}
			t_check = timer_now();
		}
		if (ms_since(t0) > 15000)
			break;
	}
	cdb_wait_hirq(HIRQ_PEND, 3000);
	mark(T_STREAM, 1);

	if (drained < 2) {
		con_printf("  stream: got %u sectors\n", drained);
		return;
	}
	con_printf("  stream %u: first %u ms, %u sec/s\n", drained,
		   ticks_us(t_first - t0) / 1000,
		   (u32)((u64)(drained - 1) * 1000000 / ticks_us(t_last - t_first)));
}

static void buffull_test(const DiscInfo *d)
{
	u32 t0, t_bful = 0;
	int n;

	mark(T_BUFFULL, 0);
	cd_reset_selector(0xfc, 0);
	cd_cddev_connect(0);
	cdb_clear(HIRQ_CSCT | HIRQ_PEND | HIRQ_BFUL);

	t0 = timer_now();
	cd_play(d->data_start + 16, 300);
	while (ms_since(t0) < 5000) {
		cdb_poll();
		if (!t_bful && (snap_hirq & HIRQ_BFUL))
			t_bful = timer_now();
	}
	n = cd_get_numsector(0);
	mark(T_BUFFULL, 1);

	if (t_bful)
		con_printf("  buffer full at %u ms, %d sectors held\n",
			   ticks_us(t_bful - t0) / 1000, n);
	else
		con_printf("  no BFUL in 5 s, %d sectors held\n", n);

	cd_reset_selector(0xfc, 0);
}

static void cdda_test(const DiscInfo *d)
{
	u32 t0, n = 300, last_q;

	if (!d->audio_start) {
		con_printf("  cdda: no audio track\n");
		return;
	}
	if (n > d->audio_len)
		n = d->audio_len;

	mark(T_CDDA, 0);
	cd_cddev_connect(0xff);
	cdb_clear(HIRQ_PEND);
	t0 = last_q = timer_now();
	cd_play(d->audio_start, n);
	for (;;) {
		cdb_poll();
		if (snap_hirq & HIRQ_PEND)
			break;
		if (timer_now() - last_q > ms_ticks(100)) {
			cd_get_status(NULL);
			last_q = timer_now();
		}
		if (ms_since(t0) > 9000)
			break;
	}
	mark(T_CDDA, 1);

	if (snap_hirq & HIRQ_PEND)
		con_printf("  cdda %u sectors: PEND at %u ms\n", n, ms_since(t0));
	else
		con_printf("  cdda: no PEND in 9 s\n");
}

/**********************************************************/

static void smpc_command(int cmd)
{
	while (SMPC_SF & 1)
		;
	SMPC_SF = 1;
	SMPC_COMREG = cmd;
	while (SMPC_SF & 1)
		;
}

/*
 * Restart the console's CD block the way SAROO's working "Load Game Disc"
 * path does (cdblock_on(1) + jhl_auth_hack): CDON, then send nothing until
 * the drive itself reports PAUSE. The binary launcher only does CDON and
 * jumps here without waiting, and commands sent during drive start-up left
 * it reporting NODISC.
 */
static int real_cd_restart(void)
{
	u32 t0;
	int st;

	smpc_command(SMPC_CDOFF);
	t0 = timer_now();
	while (ms_since(t0) < 100)
		;
	SS_CTRL = CS0_RAM4M;
	smpc_command(SMPC_CDON);

	t0 = timer_now();
	for (;;) {
		cdb_poll();
		st = cdb_status() & 0x0f;
		if (st == STATUS_PAUSE)
			break;
		if (ms_since(t0) > 30000) {
			con_printf("  start-up: no PAUSE in 30 s (status %x)\n", st);
			return -1;
		}
	}
	con_printf("  CDON to PAUSE: %u ms\n", ms_since(t0));
	return 0;
}

static void run_backend(int backend, Event *buf, Header *h)
{
	DiscInfo d;
	u32 t0, td, sum = 0, mn = 0xffffffff, mx = 0;
	int i, st, r;

	log_buf = buf;
	log_len = 0;
	log_max = LOG_EVENTS;
	snap_hirq = 0xffff;
	memset(snap_cr, 0xff, sizeof(snap_cr));

	con_color(11);
	con_printf("== %s ==\n", backend == BACKEND_REAL ? "Real CD drive" : "SAROO");
	con_color(15);

	mark(T_INIT, 0);
	if (backend == BACKEND_REAL && real_cd_restart()) {
		mark(T_INIT, 1);
		return;
	}
	t0 = timer_now();
	cdb_poll();
	while ((cdb_status() & 0x0f) == STATUS_BUSY && ms_since(t0) < 10000)
		cdb_poll();
	cd_abort_file();
	cd_init();
	cd_end_trans();
	cd_reset_selector(0xfc, 0);
	r = wait_settle(STATUS_PAUSE, 20000, &td);
	mark(T_INIT, 1);
	st = cdb_status() & 0x0f;
	if (r) {
		con_printf("  init: no PAUSE (status %x)\n", st);
		if (st == STATUS_OPEN || st == STATUS_NODISC)
			return;
	} else {
		con_printf("  init to PAUSE: %u ms\n", ticks_us(td - t0) / 1000);
	}

	mark(T_AUTH, 0);
	t0 = timer_now();
	h->auth_rc = cd_auth((int *)&h->auth_status);
	mark(T_AUTH, 1);
	con_printf("  auth: rc %d status %u, %u ms\n", (int)h->auth_rc,
		   h->auth_status, ms_since(t0));

	mark(T_TOC, 0);
	cd_get_toc(h->toc);
	mark(T_TOC, 1);
	parse_toc(h->toc, &d);
	con_printf("  toc: %d tracks, data %u-%u, lead-out %u\n",
		   d.tracks, d.data_start, d.data_end, d.leadout);
	if (!d.data_start || d.leadout < d.data_start + 4000) {
		con_printf("  disc too small or no data track\n");
		return;
	}

	mark(T_LATENCY, 0);
	for (i = 0; i < 256; i++) {
		u32 a = timer_now(), dt;
		cd_get_status(NULL);
		dt = timer_now() - a;
		sum += dt;
		if (dt < mn)
			mn = dt;
		if (dt > mx)
			mx = dt;
	}
	mark(T_LATENCY, 1);
	con_printf("  get status: min %u avg %u max %u us\n",
		   ticks_us(mn), ticks_us(sum / 256), ticks_us(mx));

	mark(T_IDLE, 0);
	i = log_len;
	t0 = timer_now();
	while (ms_since(t0) < 1000)
		cdb_poll();
	mark(T_IDLE, 1);
	con_printf("  idle: %d register updates in 1 s\n", log_len - i - 1);

	seek_test(T_SEEK1, d.data_start + 2000);
	seek_test(T_SEEK2, d.leadout - 3000);
	seek_test(T_SEEK3, d.data_start + 16);
	seek_test(T_SEEK4, d.data_start + 316);

	stream_test(&d);
	buffull_test(&d);
	cd_seek(d.data_start + 16);
	wait_settle(STATUS_PAUSE, 6000, NULL);
	cdda_test(&d);
	cd_seek(d.data_start + 16);
	wait_settle(STATUS_PAUSE, 6000, NULL);

	con_printf("  %d events logged\n", log_len);
}

/**********************************************************/

static int ss_command(int cmd, int arg)
{
	u32 t0 = timer_now();

	SS_ARG = arg;
	SS_CMD = cmd;
	while (SS_CMD)
		if (ms_since(t0) > 10000)
			return -1000;
	return (short)SS_ARG;
}

static void le32w(u32 addr, u32 v)
{
	REG8(addr + 0) = v;
	REG8(addr + 1) = v >> 8;
	REG8(addr + 2) = v >> 16;
	REG8(addr + 3) = v >> 24;
}

static u32 le32(u32 addr)
{
	return REG8(addr) | (REG8(addr + 1) << 8) | (REG8(addr + 2) << 16) |
	       ((u32)REG8(addr + 3) << 24);
}

/* Data is staged in cart SDRAM, which the MCU reads directly. */
static int save_file(const char *name, const void *hdr, int hdr_len,
		     const void *data, int data_len)
{
	int i, total = hdr_len + data_len;

	copy32((volatile u32 *)CART_BUF_ADDR, hdr, (hdr_len + 3) / 4);
	copy32((volatile u32 *)(CART_BUF_ADDR + hdr_len), data, (data_len + 3) / 4);

	le32w(TMPBUFF_ADDR + 0x00, 0xffffffff);         /* create/truncate */
	le32w(TMPBUFF_ADDR + 0x04, total);
	le32w(TMPBUFF_ADDR + 0x08, CART_BUF_ADDR & 0x0fffffff);
	for (i = 0; name[i]; i++)
		REG8(TMPBUFF_ADDR + 0x10 + i) = name[i];
	REG8(TMPBUFF_ADDR + 0x10 + i) = 0;

	return ss_command(SSCMD_FILEWR, 0);
}

#ifndef DISC_KEY
#define DISC_KEY "CDTEST"
#endif

static int upper(int c)
{
	return (c >= 'a' && c <= 'z') ? c - 32 : c;
}

/* Case-insensitive substring match against DISC_KEY. */
static int has_key(const char *s)
{
	static const char key[] = DISC_KEY;
	int i, j;

	for (i = 0; s[i]; i++) {
		for (j = 0; key[j]; j++)
			if (upper(s[i + j]) != upper(key[j]))
				break;
		if (!key[j])
			return 1;
	}
	return 0;
}

/* Fill IMGINFO with category `cid` and return its image count. */
static int list_category(int cid)
{
	int total;

	if (ss_command(SSCMD_LISTDISC, cid) < 0)
		return -1;
	total = le32(IMGINFO_ADDR);
	return (total < 0 || total > 4096) ? -1 : total;
}

static void image_name(int i, char *name, int size)
{
	u32 p = IMGINFO_ADDR + le32(IMGINFO_ADDR + 4 + i * 4);
	int n;

	for (n = 0; n < size - 1 && REG8(p + n); n++)
		name[n] = REG8(p + n);
	name[n] = 0;
}

/*
 * Find the image whose name contains DISC_KEY in any category, else fall
 * back to the first image of category 0. LOADDISC loads from the category
 * listed last, so this returns with the chosen category listed.
 */
static int choose_image(char *name, int size, u32 *flags)
{
	int ncat = REG8(SYSINFO_ADDR + 0x0c), cid, total, i;

	if (ncat < 1 || ncat > 12)
		ncat = 1;
	for (cid = 0; cid < ncat; cid++) {
		total = list_category(cid);
		for (i = 0; i < total; i++) {
			image_name(i, name, size);
			if (has_key(name))
				return i;
		}
	}

	*flags |= 1;
	if (list_category(0) < 1)
		return -1;
	image_name(0, name, size);
	return 0;
}

static void fill_header(Header *h, int backend, int n)
{
	h->magic[0] = 'C';
	h->magic[1] = 'D';
	h->magic[2] = 'T';
	h->magic[3] = '1';
	h->version = 1;
	h->backend = backend;
	h->n_events = n;
	h->cal_frt_ticks = cal_frt_ticks;
	h->cal_ss_us = cal_ss_us;
	h->cal_vblanks = cal_vblanks;
	h->tvstat = VDP2_TVSTAT;
	h->ss_ver = SS_VER;
}

int main(void)
{
	Header *hr = (Header *)hdr_mem[0], *hs = (Header *)hdr_mem[1];
	int n_real, n_saroo = 0, idx, r;

	timer_init();
	con_init();
	con_printf("CD-block timing test v1\n");
	timer_calibrate();
	con_printf("FRT %u ticks / FPGA %u us / %u fields (%s)\n",
		   cal_frt_ticks, cal_ss_us, cal_vblanks,
		   (VDP2_TVSTAT & 1) ? "PAL" : "NTSC");

	run_backend(BACKEND_REAL, LOG_REAL, hr);
	n_real = log_len;
	fill_header(hr, BACKEND_REAL, n_real);
	memcpy(hr->disc, "physical disc", 14);

	/* Hand the CD-block registers to SAROO and load the disc image. */
	smpc_command(SMPC_CDOFF);
	SS_CTRL = SAROO_EN | CS0_RAM4M;

	idx = choose_image(hs->disc, sizeof(hs->disc), &hs->flags);
	if (idx < 0) {
		con_printf("No disc images found on the SD card\n");
	} else {
		con_printf("Image %d: %s%s\n", idx, hs->disc,
			   (hs->flags & 1) ? " (no " DISC_KEY " match!)" : "");
		r = ss_command(SSCMD_LOADDISC, idx);
		if (r) {
			con_printf("Load failed: %d\n", r);
		} else {
			run_backend(BACKEND_SAROO, LOG_SAROO, hs);
			n_saroo = log_len;
		}
	}
	fill_header(hs, BACKEND_SAROO, n_saroo);

	con_printf("Saving to SD card...\n");
	r = save_file("/SAROO/cdt_real.bin", hr, 1024, LOG_REAL,
		      n_real * sizeof(Event));
	r |= save_file("/SAROO/cdt_saroo.bin", hs, 1024, LOG_SAROO,
		       n_saroo * sizeof(Event));
	con_color(r ? 9 : 10);
	con_printf(r ? "Save FAILED (%d)\n" : "Saved. Done - power off.\n", r);
	save_file("/SAROO/cdt_screen.txt", con_text, con_text_len, "", 0);

	for (;;)
		;
	return 0;
}
