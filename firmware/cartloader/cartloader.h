#ifndef CARTLOADER_H
#define CARTLOADER_H
#include "main.h"            /* ../saturn/main.h */

#define LOADER_VERSION "0.1"

/* Sega's 4 MB RAM cartridge (ID 0x5c at 0x24ffffff): 0x02400000-0x027fffff.
 *   0x02400000  the pack's BLOB, linked here (cartpack.py)
 *   0x027c0000  this program's cart part: code, data, bss (ldscript)
 *   0x027f0000  stack, down from 0x02800000
 * The game's first-read file is loaded over work RAM, so everything that runs
 * after hook_boot starts the BIOS boot has to be here. */
#define CART_BASE   0x02400000
#define CART_END    0x02800000
#define CODE_BASE   0x027c0000
#define BLOB_LIMIT  (CODE_BASE-CART_BASE)
#define CART_ID_4MB 0x5c
#define CART_ID_1MB 0x5a

/* PACKS.BIN on the loader disc, at a fixed LBA (mkimage.py). Big-endian.
 * Sectors 0-1: header; each pack's BLOB from its own sector. */
#define PACK_LBA    256
#define PACK_MAGIC  0x4b435031        /* "KCP1" */
#define PACK_HDR_SECTORS 2
#define MAX_PACKS   40

typedef struct {
	u8  identity[16];  /* IP 0x20-0x2f: product number and version */
	u32 ip_crc;        /* CRC32 of the 16 IP sectors */
	u32 size, crc;     /* first-read file: bytes, CRC32 */
	u32 entry;         /* Saturn address of the 12 bytes replaced by the jump */
	u8  orig[12];      /* their original contents */
	u32 base;          /* BLOB load address, the jump's target */
	u32 sector;        /* BLOB's first sector, counted from PACKS.BIN's first */
	u32 len;           /* BLOB bytes */
	u32 blob_crc;      /* CRC32 of the BLOB as stored */
	u32 mode_off;      /* BLOB offset of the DISC mode word, or 0xffffffff */
	char title[32];    /* shown in the list, NUL-terminated */
} CPACK;               /* 96 bytes */

typedef struct {
	u32 magic, count, reserved[2];
	CPACK pack[MAX_PACKS];
} CPHEADER;            /* 16 + 40*96 = 3856 bytes, under 2 sectors */

#endif
