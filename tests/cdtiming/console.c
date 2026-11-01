/*
 * Text console on a VDP2 NBG0 8bpp bitmap. The VDP2 setup follows SAROO's
 * conio.c; the glyphs come from SAROO's font_latin.h.
 */
#include "util.h"
#include "vdp2.h"
#include "font_latin.h"

#define LLEN    512             /* bitmap line length in bytes */
#define FBW     320
#define FBH     240
#define LINE_H  16

static const u32 palette[16] = {
	0x00000000, 0x00aa0000, 0x0000aa00, 0x00aaaa00,
	0x000000aa, 0x00aa00aa, 0x000055aa, 0x00aaaaaa,
	0x00555555, 0x00ff5555, 0x0055ff55, 0x00ffff55,
	0x005555ff, 0x00ff55ff, 0x0055ffff, 0x00ffffff,
};

static int pos_x, pos_y;
static int fg_color = 15;

char con_text[16384] __attribute__((aligned(4)));
int con_text_len;

void con_init(void)
{
	volatile u32 *cram = (volatile u32 *)VDP2_CRAM;
	volatile u32 *vram = (volatile u32 *)VDP2_VRAM;
	int i;

	/* Stop VDP1 drawing over us. */
	REG16(0x25d00004) = 0;          /* PTMR */
	REG16(0x25c00000) = 0x8000;     /* end-of-list command */
	REG16(0x25d00002) = 0;          /* FBCR */
	REG16(0x25d00000) = 0;          /* TVMR */

	TVMD = 0x0000;
	RAMCTL = 0x2300;
	CYCA0L = 0x0e44;
	CYCA0U = 0xeeee;
	CYCA1L = 0x1e55;
	CYCA1U = 0xeeee;
	MPOFN = 0x0010;
	CRAOFA = 0x0010;
	CHCTLA = 0x1212;                /* 512x256, 256 colours, bitmap */
	PRINA = 0x0707;
	SCXIN0 = 0;
	SCXDN0 = 0;
	SCYIN0 = 0;
	SCYDN0 = 0;
	LCTA = 0x7fffe >> 1;
	BKTA = 0x7fffe >> 1;

	for (i = 0; i < 0x80000 / 4; i++)
		vram[i] = 0;
	for (i = 0; i < 16; i++)
		cram[i] = palette[i];

	BGON = 0x0001;                  /* NBG0 only */
	TVMD = 0x8010;                  /* display on, 320x240 */

	pos_x = pos_y = 0;
}

void con_color(int fg)
{
	fg_color = fg;
}

static const u8 *find_glyph(int ch)
{
	int total = (font_latin[0] << 8) | font_latin[1];
	int lo = 0, hi = total - 1;

	while (lo <= hi) {
		int mid = (lo + hi) / 2;
		const u8 *e = font_latin + 2 + mid * 5;
		int code = (e[0] << 8) | e[1];
		if (code == ch)
			return font_latin + ((e[2] << 16) | (e[3] << 8) | e[4]);
		if (ch > code)
			lo = mid + 1;
		else
			hi = mid - 1;
	}
	return ch == '?' ? NULL : find_glyph('?');
}

static void clear_line(int y)
{
	volatile u32 *p = (volatile u32 *)(VDP2_VRAM + y * LLEN);
	int i;

	for (i = 0; i < LINE_H * LLEN / 4; i++)
		p[i] = 0;
}

static void newline(void)
{
	pos_x = 0;
	pos_y += LINE_H;
	if (pos_y + LINE_H > FBH)
		pos_y = 0;
	clear_line(pos_y);
}

static void draw_char(int ch)
{
	const u8 *g = find_glyph(ch);
	volatile u8 *bmp;
	int adv, bw, bh, bx, by, wide, r, c;

	if (!g)
		return;
	adv = g[0];
	bw = g[1] >> 4;
	bh = g[1] & 0x0f;
	bx = g[2] >> 4;
	by = g[2] & 0x0f;
	wide = bw > 8;

	if (pos_x + adv > FBW)
		newline();

	bmp = (volatile u8 *)(VDP2_VRAM + (pos_y + by) * LLEN + pos_x + bx);
	for (r = 0; r < bh; r++) {
		int bits = wide ? (g[3 + r * 2] << 8) | g[4 + r * 2] : g[3 + r];
		int mask = wide ? 0x8000 : 0x80;
		for (c = 0; c < bw; c++, mask >>= 1)
			bmp[c] = (bits & mask) ? fg_color : 0;
		bmp += LLEN;
	}
	pos_x += adv;
}

void con_printf(const char *fmt, ...)
{
	char buf[256];
	va_list ap;
	int i, n;

	va_start(ap, fmt);
	n = vsnprintf(buf, sizeof(buf), fmt, ap);
	va_end(ap);

	for (i = 0; i < n; i++) {
		if (con_text_len < (int)sizeof(con_text) - 1)
			con_text[con_text_len++] = buf[i];
		if (buf[i] == '\n')
			newline();
		else
			draw_char(buf[i]);
	}
}
