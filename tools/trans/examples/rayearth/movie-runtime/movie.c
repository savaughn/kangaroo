/* GS-9018 V1.007 only. Hook the movie loop, never the interrupt vector.
 * The builder verifies the four original call-target literals before patching.
 */
typedef unsigned long u32;
extern void overlay_prepare(void);
extern void overlay_frame(u32 id, u32 frame);

static int opening;
static int playing;
static u32 start_frame;
static u32 last_draw_frame;

/* Incremented by the game's existing CPK_VblIn, in Saturn work RAM. */
static u32 movie_clock(void)
{
	return *(volatile u32 *)0x060bc9f8u;
}

/* entry.S calls this instead of vblank_install. */
void movie_install(void) {}

u32 movie_open(const char *name)
{
	const char *want="GAME_00.CPK";
	const char *p=name;
	while(*want && *p==*want){ p++; want++; }
	opening=!*want && !*p;
	playing=0;
	/* Clear the bitmap before CPK creates/starts the streaming movie. */
	if(opening) overlay_prepare();
	return ((u32 (*)(const char *))0x060ac8d4u)(name);
}

void movie_start(void *handle)
{
	((void (*)(void *))0x060ac0d6u)(handle);
	start_frame=movie_clock();
	last_draw_frame=~0u;
	playing=opening;
}

u32 movie_status(void *handle)
{
	u32 status=((u32 (*)(void *))0x060ac3eau)(handle);
	if(playing){
		u32 frame=movie_clock()-start_frame;
		if(frame!=last_draw_frame){
			last_draw_frame=frame;
			overlay_frame(1, frame);
		}
	}
	return status;
}

void movie_destroy(void *handle)
{
	if(playing) overlay_frame(0, 0);
	playing=0;
	opening=0;
	((void (*)(void *))0x060abb84u)(handle);
}
