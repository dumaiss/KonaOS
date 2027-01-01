/* Runs into a closed zone, which reads FFh, in the way that its argument
 * names. Each time the kernel must end this program with KOS_EFAULT. */
#include "kos.h"
#include "kos/event.h"
#include "kos/timer.h"

#define CLOSED ((void (*)(void))0x9000u)

static volatile uint8_t fired;

static void on_tick(unsigned count, unsigned missed)
{
	(void)count;
	(void)missed;
	fired = 1;
	CLOSED();
}

static void lost_stack(void) __naked
{
	__asm
	ld	sp,#0x8800
	jp	0x9fff
	__endasm;
}

static void masked(void) __naked
{
	__asm
	di
	jp	0x8000
	__endasm;
}

int main(int argc, char **argv)
{
	int timer;

	if (argc != 1) return 1;
	switch (argv[0][0]) {
	case 'j': CLOSED(); break;
	case 's': lost_stack(); break;
	case 'd': masked(); break;
	case 'e': /* inside an event handler */
		timer = timer_open();
		if (timer < 0 || notify(timer, on_tick) < 0) return 2;
		(void)timer_event(timer, 6400u);
		while (!fired) ;
		break;
	}
	return 3;
}
