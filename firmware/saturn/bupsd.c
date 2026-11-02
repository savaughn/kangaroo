/*
 * Proof of concept for saves on the SD card in 1m/4m cart mode (firmware/SD_SAVES.md).
 * NOT linked into ssfirm: nothing can install it on a real boot (see "Findings"
 * there: the BIOS's disc boot restarts the BIOS and rewrites the vector this
 * hooks, and no code of ours runs after that). It is kept because it is what
 * works once something does run in time, and it is checked in Mednafen with
 * test/bupsd_test.c (emu/bupsd_redirect.py).
 *
 * The idea: the cartridge slot holds a RAM cart, so the emulated backup cart
 * (mcu/backup.c on CS1) is off. The MCU would build the same 512 KB card image
 * in cart SDRAM anyway; it is at BASE here, one data byte per 16-bit word on
 * the odd byte, as on CS1. A game reaches it through the BIOS backup library,
 * and the BIOS library itself is what is pointed at the image: this file does
 * not do the saves.
 *
 * A game calls BUP_Init through the vector at 0x06000358, which copies the
 * library into the game's buffer and starts it. install() puts hook() there.
 * hook() lets the BIOS do that, then patches two constants in the library's
 * copy (the address it reads the cartridge ID from, and the card's base) and
 * starts the library's init again, which now finds a 512 KB backup cart. The
 * hook code and its variables live in this image (cart SDRAM when built into
 * ssfirm), not in work RAM, so a game can't overwrite them; the vector is the
 * one word in work RAM that can be lost. The writing calls (Format, Write,
 * Delete) are wrapped to count in the card's first byte, which the MCU would
 * poll to flush.
 */
#include "main.h"

#ifndef BUPSD_BASE
#define BUPSD_BASE  0x22100000   /* BK_ADDR in mcu/fw.h, cache-through */
#endif
#define ID_ADDR   (BUPSD_BASE + 0xffffe)   /* an even byte: the card is on the odd ones */
#define LIB_SIZE  0x4000                   /* the ROM's copy size, and our scan */

/* Even bytes of the image (none are card data): writes counted for the MCU,
 * hook calls, and how the last one went (1 card live, 2 library not known). */
#define CNT   (*(volatile u8 *)(BUPSD_BASE + 0))
#define CALLS (*(volatile u8 *)(BUPSD_BASE + 2))
#define STAT  (*(volatile u8 *)(BUPSD_BASE + 4))

#define VEC_STATE  (*(volatile u32 *)0x06000354)
#define VEC_INIT   (*(volatile u32 *)0x06000358)

static u32 bios_init;
static u32 lib_fn[3];      /* the library's Format, Write and Delete */

static int fn_format(u32 dev)
{
	int r = ((int (*)(u32))lib_fn[0])(dev);
	CNT++;
	return r;
}

static int fn_write(u32 dev, void *dir, void *data, u32 mode)
{
	int r = ((int (*)(u32, void *, void *, u32))lib_fn[1])(dev, dir, data, mode);
	CNT++;
	return r;
}

static int fn_delete(u32 dev, void *name)
{
	int r = ((int (*)(u32, void *))lib_fn[2])(dev, name);
	CNT++;
	return r;
}

static void hook(u32 lib, u32 work, u32 conf)
{
	u32 *p, *id = NULL, *base = NULL, *t;
	int n_id = 0, n_base = 0;

	CALLS++;
	((void (*)(u32, u32, u32))bios_init)(lib, work, conf);
	for(p=(u32 *)lib; p<(u32 *)(lib+LIB_SIZE); p++){
		if(*p==0x24ffffff){ id = p; n_id++; }
		if(*p==0x24000000){ base = p; n_base++; }
	}
	if(n_id!=1 || n_base!=1){
		STAT = 2;
		return;
	}
	*id = ID_ADDR;
	*base = BUPSD_BASE;
	((void (*)(u32, u32))lib)(work, conf);

	t = (u32 *)VEC_STATE;
	if(t!=(u32 *)work || ((u16 *)conf)[2]!=2){
		STAT = 2;
		return;
	}
	lib_fn[0] = t[2];
	lib_fn[1] = t[4];
	lib_fn[2] = t[6];
	t[2] = (u32)fn_format;
	t[4] = (u32)fn_write;
	t[6] = (u32)fn_delete;
	STAT = 1;
}

/* 1 if the hook is in place. Only over the BIOS's own vector (in ROM). */
int bupsd_install(void)
{
	if(VEC_INIT>=0x100000)
		return 0;
	*(volatile u8 *)ID_ADDR = 0x21;
	bios_init = VEC_INIT;
	VEC_INIT = (u32)hook;
	return 1;
}
