#ifndef UTIL_H
#define UTIL_H

#include <stdarg.h>
#include "hw.h"

void *memset(void *s, int v, unsigned int n);
void *memcpy(void *to, const void *from, unsigned int n);
int strlen(const char *s);
void copy32(volatile u32 *dst, const u32 *src, unsigned int words);
int vsnprintf(char *buf, int size, const char *fmt, va_list ap);
int snprintf(char *buf, int size, const char *fmt, ...);

/* console.c */
void con_init(void);
void con_color(int fg);
void con_printf(const char *fmt, ...);
extern char con_text[];         /* everything printed, saved to the SD card */
extern int con_text_len;

/* timer.c */
void timer_init(void);
u32 timer_now(void);            /* FRT ticks, 32-bit extended */
u32 ss_timer(void);             /* SAROO FPGA 1 MHz counter */
void timer_calibrate(void);
u32 ticks_us(u32 ticks);
u32 ms_ticks(u32 ms);
extern u32 cal_frt_ticks, cal_ss_us, cal_vblanks;

#endif
