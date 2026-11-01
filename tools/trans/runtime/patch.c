/* Boot-time RAM patches. The pack compiler stores the table in big-endian
 * form at the end of the BLOB; each original is checked before replacement. */
typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned long u32;

extern u32 patch_table_address;
extern volatile u32 patch_applied, patch_skipped;

static u32 be32(const u8 *p)
{
	return ((u32)p[0]<<24)|((u32)p[1]<<16)|((u32)p[2]<<8)|p[3];
}

void patch_apply(void)
{
	patch_applied=patch_skipped=0;
	const u8 *p=(const u8 *)patch_table_address;
	if(!p) return;
	u32 count=be32(p);
	p+=4;
	if(count>128) return;
	for(u32 i=0; i<count; i++, p+=40){
		u32 addr=be32(p);
		u16 len=((u16)p[4]<<8)|p[5];
		volatile u8 *dst=(volatile u8 *)addr;
		if(len==0 || len>16 || addr<0x06000000 || addr+len>0x06100000){
			patch_skipped++;
			continue;
		}
		u32 j=0;
		while(j<len && dst[j]==p[8+j]) j++;
		if(j!=len){ patch_skipped++; continue; }
		for(j=0; j<len; j++) dst[j]=p[24+j];
		patch_applied++;
	}
}
