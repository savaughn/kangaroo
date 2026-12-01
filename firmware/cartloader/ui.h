/*
 * Text on a VDP2 NBG0 bitmap (512x256, 256 colours, 320x240 shown, 15 rows of
 * 16), as in ../ripper. Included by nocart.c, which runs from work RAM before
 * the cart is known to be there, and by loader.c, which runs from the cart, so
 * everything here is static and calls nothing outside this file: no memset,
 * no printf, no libgcc.
 */
#include "vdp2.h"
#include "font_latin.h"

#define ROW_H   16
#define NROWS   15
#define COL_W   15      /* white */
#define COL_OK  10
#define COL_ERR 12
#define COL_HI  14
#define COL_DIM 7

#define VRAM ((volatile u8 *)VDP2_VRAM)

static void ui_zero(volatile u8 *p, int n)
{
	volatile u32 *w = (volatile u32 *)p;
	for(n>>=2; n>0; n--)
		*w++ = 0;
}

static void video_init(void)
{
	static const u32 pal[16] = {
		0x00000000, 0x00aa0000, 0x0000aa00, 0x00aaaa00,
		0x000000aa, 0x00aa00aa, 0x000055aa, 0x00aaaaaa,
		0x00555555, 0x00ff5555, 0x0055ff55, 0x00ffff55,
		0x005555ff, 0x00ff55ff, 0x0055ffff, 0x00ffffff,
	};
	volatile u32 *cram = (volatile u32 *)VDP2_CRAM;

	VDP1_REG_PTMR = 0;
	*((volatile u16 *)(VDP1_RAM)) = 0x8000;
	VDP1_REG_FBCR = 0x0000;
	VDP1_REG_TVMR = 0x0000;
	VDP1_REG_EWDR = 0x0000;
	VDP1_REG_EWLR = 0;

	TVMD = 0x0000;
	RAMCTL = 0x2300;
	CYCA0L = 0x0e44; CYCA0U = 0xeeee;
	CYCA1L = 0x1e55; CYCA1U = 0xeeee;
	MPOFN = 0x0010;
	CRAOFA = 0x0010;
	CHCTLA = 0x1212;
	PRINA = 0x0707;
	SCXIN0 = 0; SCXDN0 = 0; SCYIN0 = 0; SCYDN0 = 0;
	LCTA = 0x7fffe>>1;
	BKTA = 0x7fffe>>1;
	ui_zero(VRAM, 0x80000);
	for(int i=0; i<16; i++)
		cram[i] = pal[i];
	BGON = 0x0001;
	TVMD = 0x8010;
}

static u8 *find_ucs(u8 *fdat, int ucs)
{
	int low = 0, high = *(u16 *)fdat - 1;
	while(low<=high){
		int mp = (low+high)>>1;
		u8 *fi = fdat+2+mp*5;
		int code = (fi[0]<<8) | fi[1];
		if(ucs==code)
			return fdat + ((fi[2]<<16) | (fi[3]<<8) | fi[4]);
		if(ucs>code) low = mp+1; else high = mp-1;
	}
	return 0;
}

static int draw_char(int x, int y, int fg, int ch)
{
	u8 *g = find_ucs(font_latin, ch);
	if(!g) g = find_ucs(font_latin, '?');
	if(!g) return 6;
	int adv = g[0], bw = g[1]>>4, bh = g[1]&0x0f, bx = g[2]>>4, by = g[2]&0x0f;
	int wide = bw>8;
	for(int r=0; r<bh; r++){
		int b, mask;
		if(!wide){ b = g[3+r]; mask = 0x80; }
		else     { b = (g[3+r*2]<<8) | g[4+r*2]; mask = 0x8000; }
		volatile u8 *p = VRAM + (y+by+r)*512 + x+bx;
		for(int c=0; c<bw; c++, mask>>=1)
			if((b&mask) && x+bx+c<320)
				p[c] = fg;
	}
	return adv;
}

static void row_clear(int row)
{
	ui_zero(VRAM + row*ROW_H*512, ROW_H*512);
}

static void text(int row, int color, const char *s)
{
	row_clear(row);
	int x = 4;
	for(; *s && x<316; s++)
		x += draw_char(x, row*ROW_H, color, (u8)*s);
}
