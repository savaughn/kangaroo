#ifndef CDB_H
#define CDB_H

#include "hw.h"

/* One logged event; 16 bytes, big-endian in the output file. */
typedef struct {
	u32 t;          /* FRT ticks */
	u8  type;
	u8  tag;        /* scenario id */
	u16 hirq;
	u16 cr[4];
} Event;

enum {
	EV_REG = 1,     /* HIRQ/CR1-4 changed while polling */
	EV_CMD,         /* command written; cr[] = command */
	EV_RSP,         /* CMOK seen; cr[] = response */
	EV_MARK,        /* scenario boundary; cr[0] = 0 start, 1 end */
	EV_CLR,         /* we cleared HIRQ bits; cr[0] = mask */
	EV_DRAIN,       /* sector moved to host; cr[0] = sectors so far */
	EV_TIMEOUT,     /* a wait gave up; cr[0] = HIRQ mask waited for */
};

extern Event *log_buf;
extern int log_len, log_max;
extern int log_tag;
extern u16 snap_hirq, snap_cr[4];

void log_event(int type, u16 hirq, u16 c1, u16 c2, u16 c3, u16 c4);
void cdb_poll(void);
int cdb_status(void);                   /* from the last snapshot */

int cdb_cmd(u16 c1, u16 c2, u16 c3, u16 c4, u16 wait, u16 *rsp);
void cdb_clear(u16 mask);
int cdb_wait_hirq(u16 mask, u32 timeout_ms);

int cd_get_status(u16 *rsp);
int cd_abort_file(void);
int cd_init(void);
int cd_end_trans(void);
int cd_reset_selector(int flags, int sel);
int cd_get_toc(u16 *toc);               /* 204 halfwords */
int cd_auth(int *status);
int cd_seek(u32 fad);
int cd_play(u32 fad, u32 count);
int cd_set_size(int size);
int cd_cddev_connect(int filter);
int cd_get_numsector(int sel);
int cd_read_one(void);                  /* get+delete one sector, discard */

#endif
