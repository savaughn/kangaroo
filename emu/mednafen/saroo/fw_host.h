/*
 * Included instead of fw.h by the hostified firmware sources: the real
 * fw.h, then the host's changes to it.
 */
#ifndef _FW_HOST_H_
#define _FW_HOST_H_

#include FW_H_PATH

/* The register macros are gone from the sources (hostify.py turned them into
   fpga_rd/fpga_wr); undefine them so a use it missed fails to build. */
#undef ST_CTRL
#undef ST_STAT
#undef FIFO_DATA
#undef FIFO_STAT
#undef FIFO_RCNT
#undef SS_CMD
#undef SS_ARG
#undef SS_CTRL
#undef RESP1
#undef RESP2
#undef RESP3
#undef RESP4
#undef HIRQ
#undef HIRQ_CLR

/* The command log: in host memory, and big enough for a long run
   (the cart's is 2300 entries). */
#undef CLOG_ADDR
#undef CLOG_MAX
#undef CLOG_KEEP
#define CLOG_MAX   400000
#define CLOG_KEEP  300000
extern u8 host_clog[16 + CLOG_MAX*CLOG_ESIZE];
#define CLOG_ADDR  ((uintptr_t)host_clog)

/* The emulated cart reads this same SDRAM image through CS0. */
extern u8 host_pack[0x800000];
#undef TRANS_ADDR
#define TRANS_ADDR ((uintptr_t)host_pack)

#endif
