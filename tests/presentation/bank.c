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
    /* The link leaves the end of the low permanent run and the start of the
     * high run free. A record may touch the closed CODE zone between them on
     * either side, but not reach into it: there is no memory. */
    {
        const unsigned char record[] = {1,0,13,0,1,9,0,10,1,3,'E','D','G'};
        unsigned char *p = (unsigned char *)(ZONE_EXEC_BASE - 13);
        memcpy(p,record,13);
        if (console_render(p,13)!=13 || memcmp(p,record,13)) fail(5);
        if (console_render(p+1,13)>=0 || console_render(p+7,13)>=0) fail(7);
        p = (unsigned char *)(ZONE_EXEC_BASE + ZONE_EXEC_SIZE);
        memcpy(p,record,13);
        p[7]=11;
        if (console_render(p,13)!=13 || p[7]!=11) fail(6);
        if (console_render(p-1,13)>=0) fail(8);
    }
    MARK(verified);
    if (console_close()) fail(4);
    MARK(done);
    return 0;
}
