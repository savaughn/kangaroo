/*
 * Timebase: SH-2 FRT at phi/32 (~0.84 MHz, wraps every ~78 ms), extended to
 * 32 bits in software. timer_now() must be called at least every ~70 ms
 * while timing; every wait loop in this program does.
 *
 * The FRT rate depends on the console clock mode, so it is calibrated
 * against SAROO's 1 MHz FPGA counter and against VBlank (59.94 Hz NTSC).
 */
#include "util.h"

static u32 frt_high;
static u16 frt_last;
static u32 ticks_per_s = 838000;        /* replaced by timer_calibrate() */

u32 cal_frt_ticks, cal_ss_us, cal_vblanks;

void timer_init(void)
{
	FRT_TIER = 0x01;
	FRT_TCR = 0x01;                 /* phi/32 */
	FRT_FTCSR = 0x00;
	FRT_FRCH = 0;                   /* writing FRCH latches; FRCL commits */
	FRT_FRCL = 0;
	frt_high = 0;
	frt_last = 0;
}

u32 timer_now(void)
{
	u16 v;

	v = FRT_FRCH << 8;              /* reading FRCH latches FRCL */
	v |= FRT_FRCL;
	if (v < frt_last)
		frt_high += 0x10000;
	frt_last = v;
	return frt_high | v;
}

u32 ss_timer(void)
{
	u16 h, l, h2;

	do {
		h = SS_TIMER_H;
		l = SS_TIMER_L;
		h2 = SS_TIMER_H;
	} while (h != h2);
	return ((u32)h << 16) | l;
}

static void wait_vblank_edge(void)
{
	while (VDP2_TVSTAT & TVSTAT_VBLANK)
		timer_now();
	while (!(VDP2_TVSTAT & TVSTAT_VBLANK))
		timer_now();
}

void timer_calibrate(void)
{
	u32 f0, s0;
	int i;

	wait_vblank_edge();
	f0 = timer_now();
	s0 = ss_timer();
	for (i = 0; i < 120; i++)
		wait_vblank_edge();
	cal_frt_ticks = timer_now() - f0;
	cal_ss_us = ss_timer() - s0;
	cal_vblanks = 120;

	/* 120 fields = 2,002,002 us NTSC, 2,400,000 us PAL. VBlank is the
	 * reference: SAROO's FPGA counter was measured ~2% slow. */
	{
		u32 vb_us = (VDP2_TVSTAT & 1) ? 2400000 : 2002002;
		ticks_per_s = (u32)((u64)cal_frt_ticks * 1000000 / vb_us);
	}
}

u32 ticks_us(u32 ticks)
{
	return (u32)((u64)ticks * 1000000 / ticks_per_s);
}

u32 ms_ticks(u32 ms)
{
	return (u32)((u64)ms * ticks_per_s / 1000);
}
