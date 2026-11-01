/*
 * The SAROO MCU firmware's CD block, built for the host: what the emulator
 * calls. Time is in nanoseconds of emulated time and only moves when the
 * emulator calls saroo_advance().
 */
#ifndef SAROO_HOST_H
#define SAROO_HOST_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
	const char *image;          /* .cue or .iso */
	const char *eng;            /* optional explicit translation pack */
	int fast;                   /* firmware "fast" timing */
	uint32_t exti_latency_ns;   /* FPGA IRQ -> MCU handler */
	int log_level;              /* firmware LOG() level */
	void (*set_irq)(int level); /* Saturn interrupt line (HIRQ & mask) */
	void (*console)(const char *s);  /* firmware printk; NULL: stderr */
} SarooConfig;

int  saroo_init(const SarooConfig *cfg);      /* once; 0 or -1 */
void saroo_power_on(void);                    /* mount + boot, as MC_MOUNT/MC_BOOT */
void saroo_saturn_reset(void);                /* Saturn NRESET: FPGA registers only */

void     saroo_advance(uint64_t now_ns);      /* run firmware up to now */
uint64_t saroo_next_event(void);              /* ns of the next firmware event */

uint16_t saroo_read(unsigned off);            /* Saturn CD-block register (A>>2 & 15) */
void     saroo_write(unsigned off, uint16_t v, uint16_t mask);
void     saroo_cdda(int16_t out[2]);          /* one 44.1 kHz stereo sample */

void saroo_save_log(const char *path);        /* firmware command log, as fw_bootlog.txt */
uint64_t saroo_now(void);

#ifdef __cplusplus
}
#endif

#endif
