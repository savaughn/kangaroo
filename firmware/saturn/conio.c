/*
 * Sega Saturn cartridge flash tool
 * by Anders Montonen, 2012
 *
 * Original software by ExCyber
 * Graphics routines by Charles MacDonald
 *
 * Creative Commons Attribution-ShareAlike 3.0 Unported (CC BY-SA 3.0)
 */

#include "main.h"
#include "vdp2.h"

/******************************************************************************/

// _BGR
static const unsigned int vga_pal[16] = {
	0x00000000, 0x00aa0000, 0x0000aa00, 0x00aaaa00,
	0x000000aa, 0x00aa00aa, 0x000055aa, 0x00aaaaaa,
	0x00555555, 0x00ff5555, 0x0055ff55, 0x00ffff55,
	0x005555ff, 0x00ff55ff, 0x0055ffff, 0x00ffffff,
};


#include "font_latin.h"
#include "button_icons.h"
#include "mascot.h"
static const u8 *font_cjk = (u8*)0x02020000;
extern int screenshot_save(void);
static void screenshot_note(int ok);

static int pos_x, pos_y;
static int text_color;

static int llen;
int fbw = 320;
int fbh = 240;
u8 *fbptr = (u8*)VDP2_VRAM;

#include "slogo.h"

void logo_trans(void)
{
#if 1
	int i, j;

	if(*(u16*)(VDP2_VRAM+0x0848)!=0x000d || *(u16*)(VDP2_VRAM+0x084c)!=0x000d)
		return;

	for(i=0; i<16; i++){
		MZCTL = (i<<12) | (i<<8) | 0x0001;
		for(j=0; j<300000; j++){};
	}

	memcpy((void*)VDP2_VRAM+0x4000, logo_dat+32, size_logo_dat-32);
	memcpy((void*)VDP2_CRAM, logo_dat, 32);
	memset((void*)VDP2_VRAM+0x6000, 0, 64*64*2);

	j = 9;
	i = 11;
	int cid = 0x0200;
	u16 *pt = (u16*)(VDP2_VRAM+0x6000+(j*64+i)*2);
	for(j=0; j<6; j++){
		for(i=0; i<20; i++){
			pt[i] = cid;
			cid += 1;
		}
		pt += 64;
	}

	for(i=14; i>=0; i--){
		MZCTL = (i<<12) | (i<<8) | 0x0001;
		for(j=0; j<300000; j++){};
	}
	MZCTL = 0;

	for(j=0; j<5000000; j++){};

	CCCTL = 0x0001;
	for(i=0; i<32; i++){
		CCRNA = i;
		for(j=0; j<300000; j++){};
	}
	CCCTL = 0x0000;

#endif
}

void vdp_init(void)
{
	int i;
	volatile unsigned int *vdp2_cram = (volatile unsigned int*)VDP2_CRAM;

	logo_trans();

	// Disable VDP1
	VDP1_REG_PTMR = 0;
	*((volatile u16 *)(VDP1_RAM)) = 0x8000;
	VDP1_REG_FBCR = 0x0000;
 	VDP1_REG_TVMR = 0x0000;
 	VDP1_REG_EWDR = 0x0000;
 	VDP1_REG_EWLR = (0 << 9) | 0;

	TVMD = 0x0000;

	RAMCTL = 0x2300;
	CYCA0L = 0x0e44;
	CYCA0U = 0xeeee;
	CYCA1L = 0x1e55;
	CYCA1U = 0xeeee;

	// Map Offset: NBG0 at 0(0x00000), NBG1 at 1(0x20000)
	MPOFN = 0x0010;
	// ColorRAM: NBG0 at 0, NBG1 at 1
	CRAOFA = 0x0010;
	// Character Control: NBG0/1: 512x256, 256 colors, bitmap
	CHCTLA = 0x1212;
	// Priority: 7
	PRINA = 0x0707;

	// Screen Scroll Value Registers: No scroll
	SCXIN0 = 0;
	SCXDN0 = 0;
	SCYIN0 = 0;
	SCYDN0 = 0;

	// BackScreen mode
	LCTA = 0x7fffe>>1;
	BKTA = 0x7fffe>>1;

	/* Clear VRAM */
	memset((void*)VDP2_VRAM, 0, 0x80000);

	/* Set CRAM */
	for (i = 0; i < 16; i++)
		vdp2_cram[i] = vga_pal[i];
	for (i = 1; i < 16; i++)
		vdp2_cram[16+i] = icon_palette[i];

	// Enable NBG0
	BGON = 0x0001;

	TVMD = 0x8010;
}


/* The boot screen: the mascot centred, with the message line under it. */
#define BOOT_MASCOT_X ((fbw-MASCOT_W)/2)
#define BOOT_MASCOT_Y 14
#define BOOT_MSG_Y    212

static void boot_mascot(void)
{
	volatile unsigned int *cram = (volatile unsigned int*)VDP2_CRAM;
	int i, j;

	for(i=0; i<MASCOT_NCOLORS; i++)
		cram[MASCOT_CRAM+i] = mascot_palette[i];
	for(j=0; j<MASCOT_H; j++)
		for(i=0; i<MASCOT_W; i++){
			int c = mascot_pixels[j*MASCOT_W+i];
			if(c)
				put_pixel(BOOT_MASCOT_X+i, BOOT_MASCOT_Y+j, c);
		}
}


void conio_init(void)
{

	vdp_init();

	llen = 512;
	pos_x = 0;
	pos_y = 0;
	text_color = 0xf0;
	printk_putc = conio_putc;

	/* Clear the bitmap, so index 0 shows the backdrop, then draw the boot screen. */
	memset(fbptr, 0, fbh*llen);
	boot_mascot();
}


void nbg1_on(void)
{
	CCRNA = 0x0700; // 24:8
	CCCTL = 0x0002;

	BGON = 0x0003;
}


void nbg1_set_cram(int index, int r, int g, int b)
{
	*(u32*)(VDP2_CRAM + 0x0400 + index*4) = (b<<16) | (g<<8) | (r);
}


void nbg1_put_pixel(int x, int y, int color)
{
	*(u8*)(VDP2_VRAM + 0x20000 + y*512 + x) = color;
}


void vdp2_win0(int scr, int outside, int sx, int sy, int ex, int ey)
{
	if(scr==-1){
		WCTLA = 0;
		return;
	}

	WPSX0 = sx<<1;
	WPSY0 = sy;
	WPEX0 = ex<<1;
	WPEY0 = ey;

	if(scr==0){
		WCTLA = 0x0002 | (outside);
	}else{
		WCTLA = 0x0200 | (outside<<8);
	}
}


/******************************************************************************/


/******************************************************************************/


static u8 *find_ucs(u8 *fdat, int ucs)
{
	int total = *(u16*)(fdat);
	u8 *fi;

	int low, high, mp;

	low = 0;
	high = total-1;
	while(low<=high){
		mp = (low+high)/2;
		fi = fdat+2+mp*5;
		int code = (fi[0]<<8) | fi[1];
		if(ucs==code){
			int offset = (fi[2]<<16) | (fi[3]<<8) | fi[4];
			return fdat+offset;
		}else if(ucs>code){
			low = mp+1;
		}else{
			high = mp-1;
		}
	}

	return NULL;
}


static u8 *find_font(int ucs)
{
	u8 *fdat;

	fdat = find_ucs(font_latin, ucs);
	if(fdat==NULL){
		fdat = find_ucs((u8*)font_cjk, ucs);
		if(fdat==NULL){
			fdat = find_ucs((u8*)font_cjk, 0x25a1);
		}
	}

	return fdat;
}


int fb_draw_font_buf(u8 *bmp, int x, int color, u8 *font_data, int lb, int rb)
{
	int r, c, bx;
	u8 fg = (color >> 4) & 0x0F;
	u8 bg = (color >> 0) & 0x0F;
	if(color&0x10000){ fg = (color>>8)&0xff; bg = color&0xff; }

	int ft_adv = font_data[0];
	int ft_bw = font_data[1]>>4;
	int ft_bh = font_data[1]&0x0f;
	int ft_bx = font_data[2]>>4;
	int ft_by = font_data[2]&0x0f;
	int ft_lsize = (ft_bw>8)? 2: 1;
	//printk("%02x: w=%d h=%d x=%d y=%d, adv=%d\n", v, ft_bw, ft_bh, ft_bx, ft_by, ft_adv);
	
	if(x+ft_adv<lb)
		return ft_adv;

	bx = x + ft_bx;
	bmp += ft_by*llen + bx;

	for (r=0; r<ft_bh; r++) {
		int b, mask;
		if(ft_lsize==1){
			b = font_data[3+r];
			mask = 0x80;
		}else{
			b = (font_data[3+r*2+0]<<8) | (font_data[3+r*2+1]);
			mask = 0x8000;
		}
		for (c=0; c<ft_bw; c++) {
			if((bx+c)>=lb && (bx+c)<=rb){
				bmp[c] = (b&mask) ? fg : bg;
			}
			mask >>= 1;
		}
		bmp += llen;
	}

	return ft_adv;
}


int fb_draw_font(int x, int y, int color, u8 *font_data, int lb, int rb)
{
	u8 *bmp = fbptr + y*llen;
	return fb_draw_font_buf(bmp, x, color, font_data, lb, rb);
}


static int utf8_to_ucs(char **ustr)
{
	u8 *str = (u8*)*ustr;
	int ucs = 0;

	if(*str==0){
		return 0;
	}else if(*str<0x80){
		*ustr = str+1;
		return *str;
	}else if(*str<0xe0){
		if(str[1]<0x80){
			ucs = '?';
			*ustr = str+1;
		}else{
			ucs = ((str[0]&0x1f)<<6) | (str[1]&0x3f);
			*ustr = str+2;
		}
		return ucs;
	}else{
		if(str[1]<0x80){
			ucs = '?';
			*ustr = str+1;
		}else if(str[2]<0x80){
			ucs = '?';
			*ustr = str+2;
		}else{
			ucs = ((str[0]&0x0f)<<12) | ((str[1]&0x3f)<<6) | (str[2]&0x3f);
			*ustr = str+3;
		}
		return ucs;
	}

}


void conio_putc(int ch)
{
	if(ch=='\r'){
		pos_x = 0;
	}else if(ch=='\n'){
		pos_y += 16;
		if(pos_y>=fbh){
			pos_x = 0;
			pos_y = 0;
		}
	}else{
		u8 *font_data = find_font(ch);
		int adv = fb_draw_font(pos_x, pos_y, text_color, font_data, 0, fbw-1);
		pos_x += adv;
		if(pos_x>=fbw){
			pos_x = 0;
			pos_y += 16;
		}
		if(pos_y>=fbh){
			pos_x = 0;
			pos_y = 0;
		}
	}
}


/******************************************************************************/

int abs(int v)
{
	return (v<0)? -v : v;
}

void put_pixel(int x, int y, int c)
{
	volatile unsigned char *bmp = (volatile unsigned char*)VDP2_VRAM;
	*(bmp + y*llen + x) = c;
}


void put_line (int x1, int y1, int x2, int y2, int c)
{
	int tmp;
	int dx = x2 - x1;
	int dy = y2 - y1;

	if (abs (dx) < abs (dy)) {
		if (y1 > y2) {
			tmp = x1; x1 = x2; x2 = tmp;
			tmp = y1; y1 = y2; y2 = tmp;
			dx = -dx; dy = -dy;
		}
		x1 <<= 16;
		/* dy is apriori >0 */
		dx = (dx << 16) / dy;
		while (y1 <= y2) {
			put_pixel (x1 >> 16, y1, c);
			x1 += dx;
			y1++;
		}
	} else {
		if (x1 > x2) {
			tmp = x1; x1 = x2; x2 = tmp;
			tmp = y1; y1 = y2; y2 = tmp;
			dx = -dx; dy = -dy;
		}
		y1 <<= 16;
		dy = dx ? (dy << 16) / dx : 0;
		while (x1 <= x2) {
			put_pixel (x1, y1 >> 16, c);
			y1 += dy;
			x1++;
		}
	}
}

void put_hline(int y, int x1, int x2, int c)
{
	volatile unsigned char *bmp = (volatile unsigned char*)VDP2_VRAM;
	int x;

	if(x2>x1){
		x2 = x2-x1+1;
	}else{
		x = x2;
		x2 = x1-x2+1;
		x1 = x;
	}

	bmp += y*llen+x1;
	memset((u8*)bmp, c, x2);
}

void put_vline(int x, int y1, int y2, int c)
{
	volatile unsigned char *bmp = (volatile unsigned char*)VDP2_VRAM;
	int y;

	if(y2>y1){
		y2 = y2-y1+1;
	}else{
		y = y2;
		y2 = y1-y2+1;
		y1 = y;
	}

	bmp += y1*llen+x;
	for(y=0; y<y2; y++){
		*bmp = c;
		bmp += llen;
	}
}

void put_rect (int x1, int y1, int x2, int y2, int c)
{
	put_hline (y1, x1, x2, c);
	put_hline (y2, x1, x2, c);
	put_vline (x1, y1, y2, c);
	put_vline (x2, y1, y2, c);
}

void put_box(int x1, int y1, int x2, int y2, int c)
{
	int y;

	for(y=y1; y<=y2; y++){
		put_hline(y, x1, x2, c);
	}
}

/******************************************************************************/


#define PAD_REPEAT_TIME  1000
#define PAD_REPEAT_RATE  220
/* A change must hold this long before it counts, so switch bounce is ignored. */
#define PAD_DEBOUNCE_TIME 50
/* Minimum gap between D-pad presses, so quick taps don't outrun the cursor. */
#define DPAD_TAP_GAP     220
#define DPAD_BITS        (PAD_UP|PAD_DOWN|PAD_LEFT|PAD_RIGHT)
#define SHOULDER_BITS    (PAD_LT|PAD_RT)

static u32 last_pdat = 0;
static u32 last_value;
static u32 curr_pdat = 0;
static int pdat_state = 0;
static int pdat_wait;
static int pdat_stable;
static int dpad_ready;

u32 conio_getc(void)
{
	int pdat = pad_read();
	if(pdat==-1)
		return 0;

	switch(pdat_state){
	case 0:
		// 空闲检测
		if(pdat != curr_pdat){
			curr_pdat = pdat;
			pdat_state = 1;
			pdat_stable = get_timer() + MS2TICK(PAD_DEBOUNCE_TIME);
		}
		break;
	case 1:
		// 等待稳定
		if(pdat == curr_pdat){
			if(get_timer()>=pdat_stable){
				pdat_state = 2;
			}
		}else{
			pdat_state = 0;
		}
		break;
	case 2:
		// 稳定状态
		pdat = last_pdat ^ curr_pdat;
		last_pdat = curr_pdat;
		if(curr_pdat){
			// 转入重复状态
			pdat_state = 3;
			pdat_wait  = get_timer() + MS2TICK(PAD_REPEAT_TIME);
		}else{
			pdat_state = 0;
		}
		last_value = (pdat<<16) | curr_pdat;
		if(pdat & curr_pdat & PAD_Y){
			screenshot_note(screenshot_save()==0);
			return 0;
		}
		if(pdat & curr_pdat & DPAD_BITS){
			/* A deadline further off than the gap is stale: reset_timer() ran since
			 * (msleep, the disc read), and the d-pad stayed dead until the timer
			 * caught up with it. */
			u32 now = get_timer();
			if(now<(u32)dpad_ready && (u32)dpad_ready-now<=(u32)MS2TICK(DPAD_TAP_GAP))
				return 0;
			dpad_ready = get_timer() + MS2TICK(DPAD_TAP_GAP);
		}
		return last_value;
	case 3:
		// 重复状态
		if(pdat != curr_pdat){
			pdat_state = 0;
		}else{
			if(get_timer()>=pdat_wait){
				pdat_wait  = get_timer() + MS2TICK(PAD_REPEAT_RATE);
			/* Shoulder, Start, and Y act once per press, so they never repeat. */
				return last_value & ~((SHOULDER_BITS|PAD_START|PAD_Y)<<16);
			}
		}
		break;
	default:
		break;
	}

	return 0;
}


/******************************************************************************/

#define MENU_LB  8
#define MENU_RB  311
#define MENU_TEXT_LB (MENU_LB+8)
#define MENU_TEXT_RB (MENU_RB-8)
#define MENU_MARK_X (MENU_TEXT_RB-5)
#define STYLE(fg,bg) (0x10000 | ((fg)<<8) | (bg))
#define UI_BG 17
#define UI_PANEL 18
#define UI_ROW 19
#define UI_SELECT 20
#define UI_TEXT 24
#define UI_ACCENT 27
#define MENU_HINT_Y (207 + (menu_safe_bottom? 0 : 12))
int menu_draw_string(int x, int y, int color, char *str, int lb, int rb);
static int menu_string_width(char *str);

/* The enabled state preserves the existing inset; disabling it expands the
 * interface toward that screen edge by twelve pixels. */
static int menu_safe_top = 1;
static int menu_safe_bottom = 1;
static int menu_tab_mask = MENU_TAB_DEFAULT;
static int menu_disc_present;
static int menu_row_y = 60;

static int menu_compact_view(int view)
{
	return view==6 || view==8 || view==10 || view==11;
}

static int menu_row_start(MENU_DESC *menu)
{
	int y = menu->view==7? 76 : menu_compact_view(menu->view)? 36 : 60;
	if(menu_compact_view(menu->view)) y += menu->text_lines*16;
	if(menu->view==MENU_VIEW_CD && menu->text_lines) y += menu->text_lines*16 + 8;   /* the disc's text, then a rule */
	return y + (menu_safe_top? 0 : -12);
}

int menu_visible_rows(MENU_DESC *menu)
{
	int available = MENU_HINT_Y-2-menu_row_start(menu)+1;
	int rows = available>0? available/16 : 0;
	return rows>MENU_ITEMS? MENU_ITEMS : rows;
}

void menu_set_safe_area(int top, int bottom)
{
	menu_safe_top = !!top;
	menu_safe_bottom = !!bottom;
}

void menu_set_tabs(int mask, int disc_present)
{
	menu_tab_mask = mask & MENU_TAB_DEFAULT;
	menu_disc_present = !!disc_present;
}

static void draw_icon(int kind, int x, int y)
{
	for(int row=0; row<16; row++){
		u8 *dst = fbptr + (y+row)*llen + x;
		const u8 *src = button_icons[kind] + row*16;
		for(int col=0; col<16; col++)
			if(src[col]) dst[col] = 16+src[col];
	}
}

#define HINT_GAP 8
#define TAB_GAP 8

/* Draws one controller hint at x and returns the x just past it. */
static int draw_hint(int icon, int x, int y, char *label)
{
	draw_icon(icon, x, y);
	menu_draw_string(x+17, y, STYLE(UI_TEXT,UI_BG), label, x+17, MENU_RB);
	return x + 17 + menu_string_width(label) + HINT_GAP;
}

static void draw_footer(MENU_DESC *menu)
{
	int x = 8, px;
	int footer_y = MENU_HINT_Y-1;

	put_box(0, footer_y, 319, 239, UI_BG);
	put_hline(footer_y, 0, 319, UI_ACCENT);

	if(menu->view!=4 && menu->num>0)
		x = draw_hint(0, x, MENU_HINT_Y,
			menu->view==3? "open" : (menu->view==6 || menu->view==8 || menu->view==9 || menu->view==10 || menu->view==11)? "select" : menu->view==7? "save" : "play");
	if(menu->view!=3 && menu->view!=4 && menu->view<6)
		x = draw_hint(2, x, MENU_HINT_Y, "fast");
	if(menu->view!=3 && menu->view!=4 && menu->view<6)
		x = draw_hint(3, x, MENU_HINT_Y, "favorite");
	if(menu->view==MENU_VIEW_CD)
		x = draw_hint(3, x, MENU_HINT_Y, "refresh");
	if(menu->view<4 || menu->view==5 || menu->view==MENU_VIEW_CD)
		x = draw_hint(9, x, MENU_HINT_Y, "settings");
	if(menu->view>=4 && menu->view!=MENU_VIEW_CD)
		draw_hint(1, x, MENU_HINT_Y, "back");
	if(menu->pages[0]){
		px = 312 - menu_string_width(menu->pages) - 20;
		draw_icon(7, px, MENU_HINT_Y);
		px += 12;
		menu_draw_string(px, MENU_HINT_Y, STYLE(UI_TEXT,UI_BG), menu->pages, px, MENU_RB);
		px += menu_string_width(menu->pages) - 4;
		draw_icon(8, px, MENU_HINT_Y);
	}
}

static int sel_oob;
static int sel_state;
static int sel_cnt;
static int sel_offset;
static u8 *sel_fdat[96];
static u8 *sel_pbuf = (u8*)0x060f8000;

int menu_draw_string(int x, int y, int color, char *str, int lb, int rb)
{
	int ch, adv;

	while( (ch=utf8_to_ucs(&str)) ){
		u8 *font_data = find_font(ch);
		adv = fb_draw_font(x, y, color, font_data, lb, rb);
		x += adv;
		if(x>rb)
			return 1;
	}

	return 0;
}


/* Favorited rows leave room for the star, so their text ends before it. */
static int item_rb(int mark)
{
	return mark? MENU_MARK_X-4: MENU_TEXT_RB;
}

static void draw_menu_item(int index, char *item, int select, int mark)
{
	int y = menu_row_y+index*16;
	int bg = select? UI_SELECT : (index&1? UI_PANEL : UI_ROW);
	put_box(MENU_LB, y, MENU_RB, y+15, bg);
	if(select) put_box(MENU_LB, y, MENU_LB+2, y+15, UI_ACCENT);
	menu_draw_string(MENU_TEXT_LB, y, STYLE(UI_TEXT,bg), item, MENU_TEXT_LB, item_rb(mark));
	if(mark) menu_draw_string(MENU_MARK_X, y, STYLE(UI_ACCENT,bg), "*", MENU_MARK_X, 310);
}


static int draw_menu_item_select(char *item, int rb)
{
	int x;
	int color = STYLE(UI_TEXT,UI_SELECT);
	int i, adv;

	memset(sel_pbuf, UI_SELECT, llen*16);

	x = MENU_TEXT_LB-sel_offset;
	i = 0;
	while(sel_fdat[i]){
		adv = (sel_fdat[i])[0];
		if(x+adv>=MENU_TEXT_LB){
			fb_draw_font_buf(sel_pbuf, x, color, sel_fdat[i], MENU_TEXT_LB, rb);
		}
		i += 1;
		x += adv;
		if(x>rb){
			return 1;
		}
	}

	return 0;
}


static void put_select_item(MENU_DESC *menu)
{
	int i, y = menu_row_y+menu->current*16;
	u8 *dst = fbptr + y*llen + MENU_LB;
	u8 *src = sel_pbuf+MENU_LB;

	for(i=0; i<16; i++){
#if 0
		memcpy(dst, src, (MENU_RB-MENU_LB+1));
#else
		//cpu_dmemcpy(dst, src, (MENU_RB-MENU_LB+1), 0);
		scu_dmemcpy(dst, src, (MENU_RB-MENU_LB+1), 0);
#endif
		dst += llen;
		src += llen;
	}
	put_box(MENU_LB, y, MENU_LB+2, y+15, UI_ACCENT);
	if(menu->marks[menu->current])
		menu_draw_string(MENU_MARK_X, y, STYLE(UI_ACCENT,UI_SELECT), "*", MENU_MARK_X, 310);
}


#define SEL_START_TIME 5000
#define SEL_END_TIME 2000
/* One frame in this many holds still, so the text scrolls a little slower. */
#define SEL_HOLD_EVERY 5
static int scroll_oob;
static int stimer_end;

/* Scroll the selected title until its end shows, pause, jump back to the
 * start, pause, and repeat. */
void menu_timer(MENU_DESC *menu)
{
	int i = menu->current;
	if(menu->num==0) return;

	if(sel_state==0){
		if(sel_oob==0)
			return;

		int now = get_timer();
		stimer_end = now + MS2TICK(SEL_START_TIME);
		sel_state = 1;
	}else if(sel_state==1){
		int now = get_timer();
		if(now>=stimer_end){
			sel_state = 2;
			sel_offset = 0;
		}
	}else if(sel_state==2){
		if(++sel_cnt%SEL_HOLD_EVERY){
			sel_offset += 1;
			scroll_oob = draw_menu_item_select(menu->items[i], item_rb(menu->marks[i]));
		}
		sel_state = 3;
	}else if(sel_state==3){
		if((TVSTAT&0x0008)==0)
			return;
		put_select_item(menu);
		if(scroll_oob==0){
			sel_state = 4;
			int now = get_timer();
			stimer_end = now + MS2TICK(SEL_END_TIME);
		}else{
			sel_state = 2;
		}
	}else if(sel_state==4){
		int now = get_timer();
		if(now>=stimer_end){
			sel_offset = 0;
			draw_menu_item_select(menu->items[i], item_rb(menu->marks[i]));
			sel_state = 5;
		}
	}else if(sel_state==5){
		if((TVSTAT&0x0008)==0)
			return;
		put_select_item(menu);
		sel_state = 0;
	}

}


static void sel_init(MENU_DESC *menu)
{
	int ch, n, w;
	char *str = menu->items[menu->current];

	n = 0;
	w = 0;
	while( (ch=utf8_to_ucs(&str)) ){
		sel_fdat[n] = find_font(ch);
		w += (sel_fdat[n])[0];
		n += 1;
	}
	sel_fdat[n] = NULL;

	sel_oob = (w>(item_rb(menu->marks[menu->current])+1-MENU_TEXT_LB))? 1: 0;
	sel_state = 0;
	sel_cnt = 0;
	sel_offset = 0;
}


void menu_update(MENU_DESC *menu, int new)
{
	int i, select;
	menu_row_y = menu_row_start(menu);

	if(new>=0){
		int old = menu->current;
		menu->current = new;
		draw_menu_item(old, menu->items[old], 0, menu->marks[old]);
		draw_menu_item(new, menu->items[new], 1, menu->marks[new]);
	}else{
		for(i=0; i<menu->num; i++){
			select = (i==menu->current)? 1: 0;
			draw_menu_item(i, menu->items[i], select, menu->marks[i]);
		}
	}

	draw_footer(menu);

	if(menu->num>0) sel_init(menu);
}


static int menu_string_width(char *str)
{
	int ch, w = 0;

	while( (ch=utf8_to_ucs(&str)) )
		w += find_font(ch)[0];
	return w;
}

void draw_menu_frame(MENU_DESC *menu)
{
	static char *tabs[5] = { "ALL", "FAV", "RECENT", "FOLDERS", "CD" };
	static const int tab_bits[5] = { MENU_TAB_ALL, MENU_TAB_FAVORITES, MENU_TAB_RECENT, MENU_TAB_CATEGORIES, 0 };
	static const int tab_views[5] = { 0, 1, 2, 3, MENU_VIEW_CD };
	int x, w, active, top = menu_safe_top? 0 : -12;
	int title_rb, tab_x, text_span = 0, visible_count = 0;
	int tab_gap = TAB_GAP;

	memset(fbptr, UI_BG, fbh*llen);
	put_box(0, 12+top, 319, 32+top, UI_PANEL);
	tab_x = 312 - menu_string_width(menu->tab);
	title_rb = menu->tab[0]? tab_x-8 : 311;
	if(title_rb<8) title_rb = 8;
	menu_draw_string(8, 16+top, STYLE(UI_TEXT,UI_PANEL), menu->title, 8, title_rb);
	menu_draw_string(tab_x, 16+top, STYLE(UI_TEXT,UI_PANEL), menu->tab, tab_x, 311);
	if(menu->view==4 || menu_compact_view(menu->view) || menu->view==7){
		if(menu->view==4)
			menu_draw_string(8, 36+top, STYLE(UI_TEXT,UI_BG), "LAST BOOT LOG", 8, 310);
		else if(menu->view==7){
			if(menu->subtitle[0][0])
				menu_draw_string(8, 36+top, STYLE(UI_TEXT,UI_BG), menu->subtitle[0], 8, 310);
			if(menu->subtitle[1][0])
				menu_draw_string(8, 52+top, STYLE(UI_TEXT,UI_BG), menu->subtitle[1], 8, 310);
		}
	}else{
		/* Center the tab names, with the shoulder buttons on their outer ends. */
		for(int i=0; i<5; i++){
			if(i==4? menu_disc_present : (menu_tab_mask & tab_bits[i])){
				text_span += menu_string_width(tabs[i]);
				visible_count++;
			}
		}
		if(visible_count>1 && text_span + tab_gap*(visible_count-1) > fbw-40)
			tab_gap = (fbw-40-text_span)/(visible_count-1);
		int span = text_span + tab_gap*(visible_count-1);
		x = (fbw-span)/2;
		if(visible_count>1) draw_icon(4, x-4-16, 40+top);
		for(int i=0; i<5; i++){
			if(!(i==4? menu_disc_present : (menu_tab_mask & tab_bits[i])))
				continue;
			active = menu->view==tab_views[i] || (menu->view==5 && i==3);
			w = menu_string_width(tabs[i]);
			menu_draw_string(x, 36+top, STYLE(active? UI_TEXT : 22,UI_BG), tabs[i], x, 310);
			if(active) put_hline(54+top, x, x+w-1, UI_ACCENT);
			x += w + tab_gap;
		}
		if(visible_count>1) draw_icon(5, x-tab_gap+4, 40+top);
	}
	put_hline((menu_compact_view(menu->view)? 33 : menu->view==7? 73 : 57)+top, 0, 319, UI_PANEL);
	if(menu_compact_view(menu->view)){
		for(int i=0; i<menu->text_lines && i<6; i++)
			menu_draw_string(8, 36+top+i*16, STYLE(UI_TEXT,UI_BG), menu->text[i], 8, 310);
	}

	if(menu->view==MENU_VIEW_CD && menu->text_lines){
		/* What is known about the disc: text, not rows. */
		for(int i=0; i<menu->text_lines && i<6; i++)
			menu_draw_string(MENU_TEXT_LB, 60+top+i*16, STYLE(UI_TEXT,UI_BG), menu->text[i], MENU_TEXT_LB, 310);
		put_hline(60+top+menu->text_lines*16+3, 0, 319, UI_PANEL);
	}

	menu_update(menu, -1);
}


void menu_status(MENU_DESC *menu, char *string)
{
	int mx = 8;
	int my = MENU_HINT_Y;
	draw_footer(menu);
	if(string){
		put_box(0, MENU_HINT_Y, 319, MENU_HINT_Y+15, UI_BG);
		menu_draw_string(mx, my, STYLE(UI_TEXT,UI_BG), string, 0, fbw-1);
	}
}

/* Y is handled before a menu callback, so this works on the list, information
 * and settings screens. The captured bitmap was copied before this message. */
static void screenshot_note(int ok)
{
	put_box(0, MENU_HINT_Y, 319, MENU_HINT_Y+15, UI_BG);
	menu_draw_string(8, MENU_HINT_Y, STYLE(UI_TEXT,UI_BG),
		ok? "Saved to /SAROO/SCREENSHOTS" : "Screenshot failed (check SD card)", 0, fbw-1);
}


/* One centred line under the mascot, before the menu is up. */
void conio_message(char *string)
{
	put_box(0, BOOT_MSG_Y, 319, BOOT_MSG_Y+15, UI_BG);
	int x = (fbw-menu_string_width(string))/2;
	menu_draw_string(x, BOOT_MSG_Y, STYLE(UI_TEXT,UI_BG), string, 0, fbw-1);
}


/* A panel in the middle of the screen with one centred line per string,
 * drawn over whatever is there. */
void menu_modal(char **lines, int n)
{
	int x1 = 16, x2 = fbw-17, h = 16*n + 16;
	int y1 = (fbh-h)/2, y2 = y1+h-1;

	put_box(x1, y1, x2, y2, UI_PANEL);
	put_hline(y1, x1, x2, UI_ACCENT);
	put_hline(y2, x1, x2, UI_ACCENT);
	for(int i=0; i<n; i++){
		int x = (fbw-menu_string_width(lines[i]))/2;
		menu_draw_string(x, y1+8+16*i, STYLE(UI_TEXT,UI_PANEL), lines[i], 0, fbw-1);
	}
}


void add_menu_item(MENU_DESC *menu, char *item)
{
	strncpy(menu->items[menu->num], item, 96);
	menu->items[menu->num][95] = 0;
	menu->num += 1;
}


int menu_default(MENU_DESC *menu, int ctrl)
{
	if(BUTTON_DOWN(ctrl, PAD_UP)){
		if(menu->current>0){
			menu_update(menu, menu->current-1);
		}
		return 1;
	}else if(BUTTON_DOWN(ctrl, PAD_DOWN)){
		if(menu->current<(menu->num-1)){
			menu_update(menu, menu->current+1);
		}
		return 1;
	}else{
		return 0;
	}
}


int menu_run(MENU_DESC *menu)
{
	u32 ctrl;
	int retv;

_restart:
	draw_menu_frame(menu);

#if 1
	while(1){
		ctrl = conio_getc();
		if(ctrl==0){
			menu_timer(menu);
			gif_timer();
			continue;
		}
		retv = menu->handle(ctrl);
		if(retv==MENU_EXIT)
			break;
		if(retv==MENU_RESTART){
			goto _restart;
		}
	}
#endif

	return 0;
}





/******************************************************************************/


