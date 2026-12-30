/** The end of a pause. Apart from the session, which has to fit into the
 * overlay of programs that play sound. */
#include "terminal.h"

/** Discard queued bytes to a bounded empty boundary. Then require two
 * different keys, because no single autorepeat can supply both. Only a
 * translated byte is available, never a key-up edge. */
void con_hold(uint8_t input)
{
    uint8_t left = 160, space = 0;
    int ch;
    do {
        ch = con_call(input, KHID_OP_GETC, 0, 0, 0);
        if (ch < 0) break;
    } while (--left);
    if (ch != -KOS_EAGAIN) return;
    for (;;) {
        ch = con_call(input, KHID_OP_GETC, 0, 0, 0);
        if (ch == -KOS_EAGAIN) continue;
        if (ch < 0 || (space && ch == '.')) return;
        space = ch == ' ';
    }
}
