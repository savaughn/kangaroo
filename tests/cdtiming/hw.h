/*
 * Hardware registers used by the CD-block timing test.
 */
#ifndef HW_H
#define HW_H

typedef unsigned char       u8;
typedef unsigned short      u16;
typedef unsigned int        u32;
typedef unsigned long long  u64;

#define REG32(x) (*(volatile u32 *)(x))
#define REG16(x) (*(volatile u16 *)(x))
#define REG8(x)  (*(volatile u8  *)(x))

#define NULL ((void *)0)

/* SAROO cart registers (FPGA, A-bus CS2, 16-bit space) */
#define SS_VER      REG16(0x25807002)
#define SS_CTRL     REG16(0x25897004)
#define SS_TIMER_H  REG16(0x2589700c)   /* 1 MHz counter, high half */
#define SS_TIMER_L  REG16(0x2589700e)
#define SS_CMD      REG16(0x25897010)
#define SS_ARG      REG16(0x25897014)

#define SAROO_EN    0x8000              /* 1: cart answers CD-block registers */
#define CS0_RAM4M   0x3000

#define SSCMD_LISTDISC  0x0002
#define SSCMD_LOADDISC  0x0003
#define SSCMD_FILEWR    0x0007

#define IMGINFO_ADDR    0x22080000      /* disc list filled by SSCMD_LISTDISC */
#define SYSINFO_ADDR    0x220a3000      /* +0x0c: category count, +0xe80: names */
#define TMPBUFF_ADDR    0x220c7000      /* MCU command argument block */
#define CART_BUF_ADDR   0x22400000      /* 4 MB RAM-cart area, MCU-visible */

/* CD block */
#define HIRQ        REG16(0x25890008)
#define HMSK        REG16(0x2589000c)
#define CR1         REG16(0x25890018)
#define CR2         REG16(0x2589001c)
#define CR3         REG16(0x25890020)
#define CR4         REG16(0x25890024)
#define CDB_DATA16  REG16(0x25898000)
#define CDB_DATA32  REG32(0x25818000)

#define HIRQ_CMOK   0x0001
#define HIRQ_DRDY   0x0002
#define HIRQ_CSCT   0x0004
#define HIRQ_BFUL   0x0008
#define HIRQ_PEND   0x0010
#define HIRQ_DCHG   0x0020
#define HIRQ_ESEL   0x0040
#define HIRQ_EHST   0x0080
#define HIRQ_ECPY   0x0100
#define HIRQ_EFLS   0x0200
#define HIRQ_SCDQ   0x0400

#define STATUS_BUSY     0x00
#define STATUS_PAUSE    0x01
#define STATUS_STANDBY  0x02
#define STATUS_PLAY     0x03
#define STATUS_SEEK     0x04
#define STATUS_OPEN     0x06
#define STATUS_NODISC   0x07
#define STATUS_REJECT   0xff

/* SMPC */
#define SMPC_COMREG REG8(0x2010001f)
#define SMPC_SF     REG8(0x20100063)
#define SMPC_CDON   0x08
#define SMPC_CDOFF  0x09

/* SH-2 free-running timer */
#define FRT_TIER    REG8(0xfffffe10)
#define FRT_FTCSR   REG8(0xfffffe11)
#define FRT_FRCH    REG8(0xfffffe12)
#define FRT_FRCL    REG8(0xfffffe13)
#define FRT_TCR     REG8(0xfffffe16)

/* VDP2 status */
#define VDP2_TVSTAT REG16(0x25f80004)
#define TVSTAT_VBLANK 0x0008

#endif
