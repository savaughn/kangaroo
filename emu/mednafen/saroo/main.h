/*
 * Host stand-in for SAROO's Firm_MCU/inc/main.h, so the firmware's CD-block
 * sources (cdb.c, drive.c, disc.c, audio.c) build on the host.
 *
 * Everything the STM32 had is replaced by host.c: an RTX-like semaphore and
 * thread API stepped from the emulator, and the few peripherals those files
 * touch (TIM6, SPI2/I2S, DMA1 stream 1) as plain structs that host.c watches.
 * The FPGA registers are turned into fpga_rd()/fpga_wr() calls by hostify.py.
 */
#ifndef _MAIN_H_
#define _MAIN_H_

#include <stdint.h>
#include <stddef.h>
#include <string.h>

typedef unsigned char      u8;
typedef unsigned short     u16;
typedef unsigned int       u32;
typedef signed int         s32;
typedef unsigned long long u64;
typedef long long          s64;

/* One firmware context runs at a time (see host.c), so PRIMASK is a no-op. */
#define disable_irq()    0
#define restore_irq(pm)  ((void)(pm))
#define __DMB()          ((void)0)
#define NOTHING()        ((void)0)

int  printk(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
int  sprintk(char *sbuf, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
void memcpy32(void *dst, void *src, int len);

/* Fixed MCU addresses, mapped to host arrays (hostify.py rewrites the
   literals in the firmware sources to these). */
extern u8 host_axi[0x80000];     /* 0x24000000 AXI SRAM */
extern u8 host_ahb[0x20000];     /* 0x30000000 AHB SRAM */
#define HOST_AXI ((uintptr_t)host_axi)
#define HOST_AHB ((uintptr_t)host_ahb)

/* Firmware constants a run can override (hostify.py TUNABLES); -1 keeps
   the firmware's value. */
extern int host_busy_us;
extern int host_auth_csct_us, host_auth_done_us;
extern int host_seek_mednafen;
unsigned host_seek_time(unsigned from, unsigned to);

/* FPGA registers, MCU side. */
u16  fpga_rd(u32 off);
void fpga_wr(u32 off, u32 v);

/******************************************************************************/
/* CMSIS-RTOS2 subset */

typedef void *osSemaphoreId_t;
typedef void *osMutexId_t;
typedef void *osThreadId_t;
typedef int   osStatus_t;

typedef enum {
	osPriorityLow         = 8,
	osPriorityNormal      = 24,
	osPriorityAboveNormal = 32,
	osPriorityHigh        = 40,
} osPriority_t;

typedef struct {
	const char *name;
	uint32_t attr_bits;
	void *cb_mem;
	uint32_t cb_size;
	void *stack_mem;
	uint32_t stack_size;
	osPriority_t priority;
	uint32_t tz_module;
	uint32_t reserved;
} osThreadAttr_t;

#define osWaitForever 0xFFFFFFFFu
#define osOK          0
#define osErrorTimeout (-2)

osSemaphoreId_t osSemaphoreNew(uint32_t max_count, uint32_t initial_count, const void *attr);
osStatus_t osSemaphoreAcquire(osSemaphoreId_t sem, uint32_t timeout);
osStatus_t osSemaphoreRelease(osSemaphoreId_t sem);
osThreadId_t osThreadNew(void (*func)(void *), void *arg, const osThreadAttr_t *attr);
osStatus_t osDelay(uint32_t ticks);

/******************************************************************************/
/* Peripherals the CD-block sources touch */

typedef struct {
	volatile u32 CR1, CR2, SMCR, DIER, SR, EGR, CCMR1, CCMR2, CCER, CNT, PSC, ARR;
} TIM_TypeDef;

typedef struct {
	volatile u32 CR1, CR2, CFG1, CFG2, IER, SR, IFCR, TXDR, RXDR, I2SCFGR;
} SPI_TypeDef;

typedef struct {
	volatile u32 CR, NDTR;
	volatile uintptr_t PAR, M0AR, M1AR;   /* wide, so host pointers fit */
	volatile u32 FCR;
} DMA_Stream_TypeDef;

typedef struct {
	volatile u32 LISR, HISR, LIFCR, HIFCR;
} DMA_TypeDef;

typedef struct {
	volatile u32 CCR;
} DMAMUX_Channel_TypeDef;

extern TIM_TypeDef host_tim6;
extern SPI_TypeDef host_spi2;
extern DMA_TypeDef host_dma1;
extern DMA_Stream_TypeDef host_dma1_s1;
extern DMAMUX_Channel_TypeDef host_dmamux1_c1;

#define TIM6               (&host_tim6)
#define SPI2               (&host_spi2)
#define DMA1               (&host_dma1)
#define DMA1_Stream1       (&host_dma1_s1)
#define DMAMUX1_Channel1   (&host_dmamux1_c1)

enum { TIM6_DAC_IRQn = 54, DMA1_Stream1_IRQn = 12 };
#define NVIC_EnableIRQ(n)  ((void)(n))

#endif
