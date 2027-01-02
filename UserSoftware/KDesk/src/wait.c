/** The hourglass while a program starts. */
#include "desk.h"
#include "kos/timer.h"

#define LONGEST 390625UL /* ten seconds of the timer */

uint8_t starting;
static uint32_t since; /* the hourglass began */

void launch_since(void)
{
    (void)timer_now(timer,&since);
}

/** The caller shows the pointer, because a program can also start while
 * another one has the screen. */
void launch_wait(uint8_t place)
{
    starting=place;
    launch_since();
}

void launch_arrived(void)
{
    starting=0;
    scene_pointer(0);
}

void launch_shown(uint8_t n)
{
    if (starting && starting!=BUSY && !memcmp(&client[n].id,&started[starting-1].id,sizeof started->id)) launch_arrived();
}

uint8_t launch_late(void)
{
    uint32_t now=since;
    (void)timer_now(timer,&now);
    return now-since>LONGEST;
}

void launch_tick(void)
{
    if (launch_late()) launch_arrived();
}

/** A program works for some time, or is done. Starting one comes first. */
void launch_busy(uint8_t on)
{
    if (starting && starting!=BUSY) return;
    if (on) {
        launch_wait(BUSY);
        scene_pointer(1);
    } else if (starting) launch_arrived();
}
