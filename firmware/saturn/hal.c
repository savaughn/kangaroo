/*
 * Saturn hardware helpers for the menu: pad, SMPC, FRT timer, SCU DMA.
 * Taken from SAROO's Firm_Saturn/main.c.
 */
#include "main.h"
#include "smpc.h"
#include "vdp2.h"

u32 debug_flag;
int lang_id;

u32 LE32(void *ptr)
{
	u8 *b = (u8 *)ptr;
	return (b[3]<<24) | (b[2]<<16) | (b[1]<<8) | b[0];
}

/**********************************************************/

static int pad_state;

int pad_read(void)
{
	u32 bits = 0, bits1 = 0;
	u8 *oreg;
	int p;

	if(pad_state==0){
		if((TVSTAT&0x0008)==0)
			return -1;
		while(SF&0x01);
		SF = 0x01;
		IREG0 = 0x00;
		IREG1 = 0x08;
		IREG2 = 0xf0;
		COMREG = 0x10;
		pad_state = 1;
		return -1;
	}else if(pad_state==1){
		if(SF&1)
			return -1;

		oreg = (u8 *)0x20100021;
		p = 0;
		if(oreg[p]==0xf1){
			bits = (oreg[p+4]<<8) | (oreg[p+6]);
			bits ^= 0xFFFF;
			p += (oreg[p+2]&0x0f)*4;
		}else if(oreg[p]==0x16){
			/* Sega 6-player multitap: socket 1 as PAD1 */
			if(oreg[p+2]==0x02){
				bits = (oreg[p+4]<<8) | oreg[p+6];
				bits ^= 0xFFFF;
			}
			p += 18;
		}else{
			p += 2;
		}
		if(oreg[p]==0xf1){
			bits1 = (oreg[p+4]<<8) | (oreg[p+6]);
			bits1 ^= 0xFFFF;
			bits |= bits1;
		}

		IREG0 = 0x40;
		pad_state = 2;
	}else if(pad_state==2){
		if((TVSTAT&0x0008)==0)
			pad_state = 0;
		return -1;
	}

	return bits;
}

void pad_init(void)
{
	pad_state = 0;
	DDR1 = 0;
	DDR2 = 0;
	EXLE = 0;
	IOSEL = 0;
	IREG0 = 0x00;
	IREG1 = 0x08;
	IREG2 = 0xf0;
}

int smpc_cmd(int cmd)
{
	while(SF&0x01);
	SF = 0x01;
	COMREG = cmd;
	while(SF&0x01);
	return SR;
}

/* INTBACK status only: OREG9 holds the console's area code. */
int smpc_area(void)
{
	while(SF&0x01);
	SF = 0x01;
	IREG0 = 0x01;
	IREG1 = 0x00;
	IREG2 = 0xf0;
	COMREG = INTBACK;
	while(SF&0x01);
	return OREG9&0x0f;
}

/**********************************************************/

const int HZ = 208496;   /* FRT at /32, NTSC 320-line mode */
static int timer_base;

void reset_timer(void)
{
	timer_base = 0;
	TCR = 0x02;
	FRCH = 0;
	FRCL = 0;
}

u32 get_timer(void)
{
	int s1, s2, th, tl;
	while(1){
		s1 = FTCSR&0x02;
		th = FRCH;
		tl = FRCL;
		s2 = FTCSR&0x02;
		if(s1==s2)
			break;
	}
	th = (th<<8) | tl;
	if(s2&0x02){
		timer_base += 65536;
		FTCSR = 0;
	}
	return timer_base+th;
}

void msleep(u32 ms)
{
	u32 end = (ms*HZ)/1000;
	reset_timer();
	while(get_timer()<end);
}

void scu_dmemcpy(void *dst, void *src, int size, int ch)
{
	volatile SCUDMA_REG *sdma = (SCUDMA_REG *)(SCU_DMA_BASE+ch*0x20);
	int mask  = 0x0030;
	int maskh = 0x0001;

	if(ch>0){ mask <<= 4; maskh <<= 1; }
	if(ch>1){ mask <<= 4; maskh   = 0; }
	mask |= maskh<<16;
	while(SDSTAT&mask);

	sdma->src = (u32)src;
	sdma->dst = (u32)dst;
	sdma->count = size;
	sdma->addv = (((u32)dst&0x00f00000)==0) ? 0x102 : 0x101;
	sdma->mode = 0x07;
	sdma->enable = 0x101;
}

void gif_timer(void)
{
}

/* printk.c can route text to the MCU's console. */
void stm32_puts(char *str)
{
	int len = strlen(str);
	memcpy((void *)0x220a0000, str, len+1);
	SS_ARG = 0;
	SS_CMD = 0x0101;
	while(SS_CMD);
}
