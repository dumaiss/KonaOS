#include "kos.h"
#include "kos/event.h"
#include "kos/timer.h"

static volatile unsigned char pending;

static void mark(unsigned int count, unsigned int missed)
{
    /* One repaint is enough, however many periods were delivered. */
    (void)missed;
    if (count != 0) pending = 1;
}

static int show_pulses(int timer)
{
    unsigned char painted = 0;
    uint32_t start, now;
    if (timer_now(timer, &start) < 0) return 1;
    while (painted < 4) {
        if (pending) {
            pending = 0;
            ++painted;
            printf("pulse %u\r\n", (unsigned int)painted);
        }
        if (timer_now(timer, &now) < 0 || now - start > 80000ul)
            return 1;
    }
    return 0;
}

int main(void)
{
    int result = 1;
    int timer = timer_open();
    if (timer < 0) return 1;
    if (notify(timer, mark) == 0) {
        if (timer_event(timer, 3906ul) == 0) {
            result = show_pulses(timer);
            if (timer_event(timer, 0ul) < 0) return 1;
        }
        if (notify(timer, (kos_event_handler_t)0) < 0) return 1;
    }
    if (unbind((unsigned char)timer) < 0) result = 1;
    return result;
}
