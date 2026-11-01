/*
 * CDDA output: SPI2 in I2S mode, fed by DMA1 stream 1 from a ring of
 * 2352-byte sectors (the register setup is SAROO's cdda_i2s.c).
 *
 * Unlike SAROO, each slot remembers its FAD, so the drive can report the
 * sector that is playing instead of the one it last queued. A ring of 32
 * sectors is 0.43 s of audio; reporting the queued position is what made
 * SAROO raise PEND early.
 */
#include "fw.h"

#define ABUF_NUM   32
#define ABUF_BASE  0x30002000      /* AHB SRAM1 (UART log uses 0x30000000) */
#define END_MARK   0xffffffff

static u8 *abuf[ABUF_NUM];
static volatile u32 afad[ABUF_NUM];
static volatile int awp, arp, acount, aplay;
static void (*notify)(void);
static const u8 *silence;

void audio_init(void (*cb)(void))
{
	notify = cb;
	for(int i=0; i<ABUF_NUM; i++)
		abuf[i] = (u8 *)(ABUF_BASE + i*2352);
	silence = (u8 *)(ABUF_BASE + ABUF_NUM*2352);
	memset((void *)silence, 0, 2352);
	awp = arp = acount = aplay = 0;

	SPI2->CR1  = 0x00000000;
	SPI2->I2SCFGR = 0x02040015;
	SPI2->CR2  = 0;
	SPI2->CFG1 = 0x00000000;
	SPI2->CFG2 = 0x00000000;
	SPI2->IER  = 0x00000000;
	SPI2->CR1  = 0x00000001;
	SPI2->CR1  = 0x00000201;

	DMAMUX1_Channel1->CCR = 40;  /* SPI2_TX */
	NVIC_EnableIRQ(DMA1_Stream1_IRQn);
}

static void dma_start(void *buf0, void *buf1)
{
	__DMB();
	DMA1_Stream1->CR = 0;
	DMA1->LIFCR = 0x00000f40;
	DMA1_Stream1->NDTR = 2352/2;
	DMA1_Stream1->PAR  = (u32)&SPI2->TXDR;
	DMA1_Stream1->M0AR = (u32)buf0;
	DMA1_Stream1->M1AR = (u32)buf1;
	DMA1_Stream1->CR   = 0x00042d51;  /* DBUF, 16-bit, MINC, CIRC, M2P, TCIE, EN */

	SPI2->CR1  = 0x00000000;
	SPI2->CFG1 = 0x00008000;
	SPI2->CR1  = 0x00000001;
	SPI2->CR1  = 0x00000201;
}

static void dma_halt(void)
{
	SPI2->CR1 = 0;
	DMA1_Stream1->CR = 0;
	aplay = 0;
}

/* Called when the DMA finishes the sector at arp. */
void DMA1_Stream1_IRQHandler(void)
{
	DMA1->LIFCR = 0x00000800;

	arp = (arp+1)%ABUF_NUM;
	acount -= 1;

	if(acount==0 || afad[arp]==END_MARK){
		/* The DMA has already switched to the next buffer; stop it. */
		dma_halt();
		if(acount>0 && afad[arp]==END_MARK){
			arp = (arp+1)%ABUF_NUM;
			acount -= 1;
		}
	}else{
		int next = (arp+1)%ABUF_NUM;
		/* Refill the buffer the DMA is not using. With one sector left,
		   point it at silence so the tail is clean. */
		void *nb = (acount>=2 && afad[next]!=END_MARK)? abuf[next] : (void *)silence;
		if(DMA1_Stream1->CR & (1<<19))
			DMA1_Stream1->M0AR = (u32)nb;
		else
			DMA1_Stream1->M1AR = (u32)nb;
	}

	if(notify)
		notify();
}

static void kick(void)
{
	/* Start once two sectors are queued, or one plus the end marker. */
	if(aplay || acount==0 || afad[arp]==END_MARK)
		return;
	int next = (arp+1)%ABUF_NUM;
	if(acount>=2){
		void *b1 = (afad[next]==END_MARK)? (void *)silence : abuf[next];
		dma_start(abuf[arp], b1);
		aplay = 1;
	}
}

int audio_push(u8 *data, u32 fad)
{
	if(acount>=ABUF_NUM-1)
		return -1;

	memcpy32(abuf[awp], data, 2352);
	afad[awp] = fad;

	int key = disable_irq();
	awp = (awp+1)%ABUF_NUM;
	acount += 1;
	kick();
	restore_irq(key);
	return acount;
}

void audio_end_marker(void)
{
	int key = disable_irq();
	if(acount==0){
		restore_irq(key);
		return;
	}
	afad[awp] = END_MARK;
	awp = (awp+1)%ABUF_NUM;
	acount += 1;
	kick();
	restore_irq(key);
}

void audio_stop(void)
{
	int key = disable_irq();
	dma_halt();
	awp = arp = acount = 0;
	restore_irq(key);
}

int audio_queued(void)
{
	return acount;
}

int audio_playing(u32 *fad)
{
	int key = disable_irq();
	int r = 0;
	if(acount>0 && afad[arp]!=END_MARK){
		*fad = afad[arp];
		r = 1;
	}
	restore_irq(key);
	return r;
}

int audio_drained(void)
{
	return acount==0 || (acount==1 && afad[arp]==END_MARK && !aplay);
}
