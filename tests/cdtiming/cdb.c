/*
 * CD-block command layer with an event log. Command encodings match SAROO's
 * Firm_Saturn/cdblock.c; Seek (0x11) uses the same FAD form as Play.
 */
#include "util.h"
#include "cdb.h"

Event *log_buf;
int log_len, log_max;
int log_tag;
u16 snap_hirq, snap_cr[4];

void log_event(int type, u16 hirq, u16 c1, u16 c2, u16 c3, u16 c4)
{
	Event *e;

	if (log_len >= log_max)
		return;
	e = &log_buf[log_len++];
	e->t = timer_now();
	e->type = type;
	e->tag = log_tag;
	e->hirq = hirq;
	e->cr[0] = c1;
	e->cr[1] = c2;
	e->cr[2] = c3;
	e->cr[3] = c4;
}

void cdb_poll(void)
{
	u16 h = HIRQ, c1 = CR1, c2 = CR2, c3 = CR3, c4 = CR4;

	if (h != snap_hirq || c1 != snap_cr[0] || c2 != snap_cr[1] ||
	    c3 != snap_cr[2] || c4 != snap_cr[3]) {
		snap_hirq = h;
		snap_cr[0] = c1;
		snap_cr[1] = c2;
		snap_cr[2] = c3;
		snap_cr[3] = c4;
		log_event(EV_REG, h, c1, c2, c3, c4);
	}
}

int cdb_status(void)
{
	return snap_cr[0] >> 8;
}

void cdb_clear(u16 mask)
{
	HIRQ = ~mask;
	log_event(EV_CLR, HIRQ, mask, 0, 0, 0);
}

int cdb_wait_hirq(u16 mask, u32 timeout_ms)
{
	u32 t0 = timer_now(), limit = ms_ticks(timeout_ms);

	for (;;) {
		cdb_poll();
		if (snap_hirq & mask)
			return 0;
		if (timer_now() - t0 > limit) {
			log_event(EV_TIMEOUT, snap_hirq, mask, 0, 0, 0);
			return -1;
		}
	}
}

/* Returns 0, -1 timeout, -5 reject, -6 wait. rsp may be NULL. */
int cdb_cmd(u16 c1, u16 c2, u16 c3, u16 c4, u16 wait, u16 *rsp)
{
	u16 r[4];
	int st;

	cdb_poll();
	HIRQ = ~(wait | HIRQ_CMOK);
	log_event(EV_CMD, HIRQ, c1, c2, c3, c4);
	CR1 = c1;
	CR2 = c2;
	CR3 = c3;
	CR4 = c4;

	if (cdb_wait_hirq(HIRQ_CMOK, 500))
		return -1;
	r[0] = CR1;
	r[1] = CR2;
	r[2] = CR3;
	r[3] = CR4;
	log_event(EV_RSP, HIRQ, r[0], r[1], r[2], r[3]);
	snap_cr[0] = r[0];
	snap_cr[1] = r[1];
	snap_cr[2] = r[2];
	snap_cr[3] = r[3];
	if (rsp)
		memcpy(rsp, r, sizeof(r));

	st = r[0] >> 8;
	if (st == STATUS_REJECT)
		return -5;
	if (st & 0x80)
		return -6;
	if (wait && cdb_wait_hirq(wait, 2000))
		return -1;
	return 0;
}

int cd_get_status(u16 *rsp)
{
	return cdb_cmd(0x0000, 0, 0, 0, 0, rsp);
}

int cd_abort_file(void)
{
	return cdb_cmd(0x7500, 0, 0, 0, 0, NULL);
}

int cd_init(void)
{
	return cdb_cmd(0x0401, 0x0000, 0x0000, 0x040f, HIRQ_ESEL, NULL);
}

int cd_end_trans(void)
{
	int r = cdb_cmd(0x0600, 0, 0, 0, 0, NULL);
	cdb_clear(HIRQ_DRDY);
	return r;
}

int cd_reset_selector(int flags, int sel)
{
	return cdb_cmd(0x4800 | flags, 0, sel << 8, 0, HIRQ_ESEL, NULL);
}

int cd_get_toc(u16 *toc)
{
	int i, r;

	r = cdb_cmd(0x0200, 0, 0, 0, HIRQ_DRDY, NULL);
	if (r == 0)
		for (i = 0; i < 204; i++)
			toc[i] = CDB_DATA16;
	cd_end_trans();
	return r;
}

int cd_auth(int *status)
{
	u16 rsp[4];
	int r;

	cdb_clear(HIRQ_EFLS);
	r = cdb_cmd(0xe000, 0, 0, 0, 0, NULL);
	if (r)
		return r;
	if (cdb_wait_hirq(HIRQ_EFLS, 30000))
		return -1;
	r = cdb_cmd(0xe100, 0, 0, 0, 0, rsp);
	*status = rsp[1];
	return r;
}

int cd_seek(u32 fad)
{
	return cdb_cmd(0x1180 | (fad >> 16), fad & 0xffff, 0, 0, 0, NULL);
}

int cd_play(u32 fad, u32 count)
{
	return cdb_cmd(0x1080 | (fad >> 16), fad & 0xffff,
		       0x0080 | (count >> 16), count & 0xffff, 0, NULL);
}

int cd_set_size(int size)
{
	return cdb_cmd(0x6000 | size, size << 8, 0, 0, HIRQ_ESEL, NULL);
}

int cd_cddev_connect(int filter)
{
	return cdb_cmd(0x3000, 0, filter << 8, 0, HIRQ_ESEL, NULL);
}

int cd_get_numsector(int sel)
{
	u16 rsp[4];

	if (cdb_cmd(0x5100, 0, sel << 8, 0, 0, rsp))
		return -1;
	return rsp[3];
}

int cd_read_one(void)
{
	volatile u32 sink;
	int i, r;

	r = cdb_cmd(0x6300, 0, 0, 1, HIRQ_DRDY, NULL);
	if (r == 0)
		for (i = 0; i < 2048 / 4; i++)
			sink = CDB_DATA32;
	cd_end_trans();
	(void)sink;
	return r;
}
