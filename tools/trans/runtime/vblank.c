typedef unsigned long u32;
#include "../../../firmware/saturn/font_latin.h"

extern volatile u32 old_vblank, cue_word_address, overlay_enable, subtitle_table_address;
extern void vblank_handler(void);

static volatile unsigned short *reg(unsigned off)
{
	return (volatile unsigned short *)(0x25f80000u+off);
}

static const unsigned char *glyph(unsigned ch)
{
	const unsigned char *f=font_latin;
	unsigned count=((unsigned)f[0]<<8)|f[1];
	unsigned lo=0, hi=count;
	while(lo<hi){
		unsigned mid=(lo+hi)>>1;
		const unsigned char *p=f+2+mid*5;
		unsigned code=((unsigned)p[0]<<8)|p[1];
		if(code<ch) lo=mid+1; else hi=mid;
	}
	if(lo>=count) return 0;
	const unsigned char *p=f+2+lo*5;
	if((((unsigned)p[0]<<8)|p[1])!=ch) return 0;
	return f+((unsigned)p[2]<<16)+((unsigned)p[3]<<8)+p[4];
}

static void draw_text(const char *text)
{
	volatile unsigned char *vram=(volatile unsigned char *)0x25e60000u;
	unsigned x=56, y=190;
	for(; *text; text++){
		if(*text=='|'){
			x=56; y+=16;
			if(y>208) break;
			continue;
		}
		if(x>=300) continue;
		const unsigned char *g=glyph((unsigned char)*text);
		if(!g){ x+=6; continue; }
		unsigned advance=g[0], w=g[1]>>4, h=g[1]&15;
		unsigned gx=x+(g[2]>>4), gy=y+(g[2]&15);
		for(unsigned row=0; row<h; row++){
			unsigned bits=(w>8)? (((unsigned)g[3+row*2]<<8)|g[4+row*2]) : g[3+row];
			for(unsigned col=0; col<w; col++)
				if(bits & (1u<<((w>8?16:8)-1-col))){
					unsigned p=(gy+row)*512+gx+col;
					vram[p+513]=2;
					vram[p]=1;
				}
		}
		x+=advance;
	}
}

static u32 be32(const unsigned char *p)
{
	return ((u32)p[0]<<24)|((u32)p[1]<<16)|((u32)p[2]<<8)|p[3];
}

static const char *current_subtitle(u32 id, u32 frame)
{
	if(!id || !subtitle_table_address) return 0;
	const unsigned char *table=(const unsigned char *)subtitle_table_address;
	u32 count=be32(table);
	if(count>128) return 0;
	for(u32 i=0; i<count; i++){
		const unsigned char *row=table+4+i*76;
		if(be32(row)==id && frame>=be32(row+4) && frame<be32(row+8))
			return (const char *)(row+12);
	}
	return 0;
}

static int initialized;

/* Movie hooks can prepare the bitmap before starting the stream. */
void overlay_prepare(void)
{
	if(initialized || !overlay_enable) return;
	volatile unsigned char *vram=(volatile unsigned char *)0x25e60000u;
	for(unsigned i=0; i<0x20000; i++) vram[i]=0;
	initialized=1;
}

void overlay_frame(u32 id, u32 frame)
{
	static const char *last;
	if(!overlay_enable) return;
	const char *line=current_subtitle(id, frame);
	if(!line){
		if(last){
			volatile unsigned char *vram=(volatile unsigned char *)0x25e60000u;
			for(unsigned y=188; y<232; y++)
				for(unsigned x=48; x<304; x++) vram[y*512+x]=0;
			last=0;
			*reg(0x20)=0;
		}
		return;
	}
	/* Prototype: NBG0 256-color bitmap in VRAM B1, with index zero
	 * transparent. The pack enables this only for Rayearth's movie cue. */
	overlay_prepare();
	/* CRAM is shared with the game. Rayearth's first opening uses mode 2
	 * (two words per RGB888 color), but title-screen replays use mode 0
	 * (one RGB555 word). RAMCTL is readable; follow its current format
	 * without changing the game's global palette mode. Restore the colors
	 * even when the subtitle is unchanged. */
	volatile unsigned short *cram=(volatile unsigned short *)0x25f00000u;
	if((*reg(0x0e) & 0x3000)==0x2000){
		cram[2]=0x80ff; cram[3]=0xffff;
		cram[4]=0x8000; cram[5]=0x0000;
	}else{
		/* Modes 0 and 1 both use RGB555 palette entries. */
		cram[1]=0xffff;
		cram[2]=0x8000;
	}
	if(line!=last){
		volatile unsigned char *vram=(volatile unsigned char *)0x25e60000u;
		for(unsigned y=188; y<232; y++)
			for(unsigned x=48; x<304; x++) vram[y*512+x]=0;
		draw_text(line);
		last=line;
	}
	/* Rayearth leaves VRAM-B unsplit (RAMCTL=0x2000), so B0's cycle
	 * table controls fetches from both halves, including our B1 bitmap. */
	*reg(0x18)=0x4444;
	*reg(0x1a)=0x4444;
	*reg(0x3c)=3; /* NBG0 bitmap in B1 */
	*reg(0x28)=0x12;
	*reg(0xf0)=0x0606;
	*reg(0xf2)=0x0606;
	*reg(0xf4)=0x0606;
	*reg(0xf6)=0x0606;
	*reg(0xf8)=7;
	*reg(0x20)=1;
}

void overlay_late_tick(void)
{
	u32 id=0, frame=0;
	if(cue_word_address){
		volatile u32 *cue=(volatile u32 *)cue_word_address;
		id=cue[0]; frame=cue[1];
	}
	overlay_frame(id, frame);
}

void vblank_install(void)
{
	u32 vbr;
	__asm__ volatile ("stc vbr,%0" : "=r" (vbr));
	volatile u32 *slot=(volatile u32 *)(vbr+0x41*4);
	u32 prior=*slot;
	if(prior && prior!=(u32)vblank_handler){
		old_vblank=prior;
		*slot=(u32)vblank_handler;
	}
}

void vblank_tick(void)
{
	if(overlay_enable) overlay_late_tick();
	if(cue_word_address){
		volatile u32 *cue=(volatile u32 *)cue_word_address;
		if(cue[0]) cue[1]++;
	}
}
