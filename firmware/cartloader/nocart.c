/*
 * The part of the loader that runs from work RAM, where the BIOS put it: check
 * for the RAM cart, and say so if it's missing. crt0.S copies the rest to the
 * cart only after cart_ok(). Nothing here may call into the cart part, and
 * nothing here may have a .bss (it would be linked into the cart).
 */
#include "cartloader.h"
#include "ui.h"

/* 0 none or unusable, 1 a 1 MB cart, 4 the 4 MB cart. */
int cart_ok(void)
{
	int id = *(volatile u8 *)0x24ffffff;
	if(id!=CART_ID_4MB)
		return id==CART_ID_1MB? 1 : 0;

	/* Both ends of the 4 MB, through the cache-through view. */
	volatile u32 *a = (volatile u32 *)(CART_BASE|0x20000000);
	volatile u32 *b = (volatile u32 *)((CART_END-4)|0x20000000);
	*a = 0x5aa5c33c;
	*b = 0x0ff0a55a;
	if(*a!=0x5aa5c33c || *b!=0x0ff0a55a)
		return 0;
	return 4;
}

void nocart_main(int found)
{
	video_init();
	text(1, COL_HI, "KANGAROO CART LOADER");
	if(found==1){
		text(3, COL_ERR, "This is the 1 MB RAM cartridge.");
		text(4, COL_W, "The translation needs the 4 MB one.");
	}else{
		text(3, COL_ERR, "No 4 MB RAM cartridge found.");
		text(4, COL_W, "Put Sega's 4 MB Extended RAM");
		text(5, COL_W, "Cartridge in the cartridge slot.");
	}
	text(7, COL_W, "Turn the Saturn off, insert it,");
	text(8, COL_W, "and boot this disc again.");
}
