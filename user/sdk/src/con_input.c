/** Standard input does not depend on terminal graphics. */
#include "con_internal.h"
#include "kos/screen.h"

/** Follow just the input binding. POLL never consumes the retained byte. */
static int input(char *buf, unsigned int len)
{
    /* Flush before constructing the read descriptor. Delivery callbacks
     * cannot change the foreground binding or reenter the terminal. */
    if (kos_output_flush) (void)kos_output_flush();
    uint8_t tag = kos_stdin_channel();
    uint16_t word = len ? KOS_IPC_BUF_WORD(KOS_IPC_DIR_OUT, len) : 0;
    int type;
    type = con_type(tag);
    if (type == KOS_TYPE_SERIAL)
        return con_call(tag, len ? KSIO_OP_READ : KSIO_OP_POLL, 0, buf, word);
    if (type == KOS_TYPE_FILE)
        return len ? con_call(tag, KFILE_OP_READ, 0, buf, word) : -KOS_ENOTSUP;
    if (type == KOS_TYPE_INPUT) {
        int state;
        /* A menu of the desktop is open and gets the keys. */
        if (con_below && KOS_SCREEN->menu) {
            (void)kos_wait_any(0, 0, 3u, 0);
            return 0;
        }
        state = con_scan(0);
        if (state < 0) return state;
        if (!(state & KSIO_RESCUE_OWNER))
            return con_call(tag, len ? KHID_OP_READ_TEXT : KHID_OP_POLL, 0, buf, word);
        if (!(state & KSIO_RESCUE_HELD)) return 0;
        if (len) {
            if (con_call(con_serial, KSIO_OP_RESCUE_SET, state & 15, 0, 0) < 0)
                return -KOS_EIO;
            *buf = state >> KSIO_RESCUE_SHIFT;
        }
        return 1;
    }
    return -KOS_EINVAL;
}

/** Validate the full destination before taking a held byte. */
int console_read(char *buf, unsigned int len)
{
    if (!len) return 0;
    if (!buf || len > KOS_IPC_BUF_MAX || !CON_RANGE(buf, len))
        return -KOS_EINVAL;
    return input(buf, len);
}

/** Readiness on the inherited route. */
int console_poll(void)
{
    return input(0, 0);
}
