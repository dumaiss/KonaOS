#include "kos.h"
#include "zones.h"
#define MARK(name) __asm__("_" #name " == .\n nop")
const uint16_t console_window[2] = {ZONE_EXEC_BASE, ZONE_EXEC_BASE + ZONE_EXEC_SIZE};
unsigned int failure;

int caller(void);
void fail(unsigned int n)
{
    failure = n;
    MARK(failed);
    exit(100);
}
int main(void)
{
    MARK(entry);
    if (console_start() || console_puts("\033[2J\033[H")<0 || console_flush()) fail(2);
    MARK(started);
    if (caller()) fail(3);
    /* The link leaves the end of the low permanent run, all three home
     * pages of the CODE aperture, and the start of the high run free.
     * Cross each boundary with the same indivisible TEXT record. */
    {
        const unsigned char record[] = {1,0,13,0,1,9,0,10,1,3,'E','D','G'};
        unsigned char *p = (unsigned char *)(ZONE_EXEC_BASE - 7);
        memcpy(p,record,13);
        if (console_render(p,13)!=13 || memcmp(p,record,13)) fail(5);
        p = (unsigned char *)(ZONE_EXEC_BASE + ZONE_EXEC_SIZE - 7);
        memcpy(p,record,13);
        p[7]=11;
        if (console_render(p,13)!=13 || p[7]!=11) fail(6);
    }
    MARK(verified);
    if (console_close()) fail(4);
    MARK(done);
    return 0;
}
