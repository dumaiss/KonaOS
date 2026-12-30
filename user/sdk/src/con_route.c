/** Independent foreground standard routes. A raw keyboard client need
 * never call this code or open the display. */
#include "con_internal.h"
#include "kos/screen.h"

uint8_t con_serial;

/** A recovery monitor may collect otherwise unselected serial bytes.
 * Held rescue-owner data always has priority and remains in SERIAL. */
static uint8_t auxiliary, pending, saved_byte;

/** Opt into the auxiliary lane and take a buffered byte without port I/O. */
int console_aux_read(void)
{
    auxiliary = 1;
    if (!pending) return -KOS_EAGAIN;
    pending = 0;
    return saved_byte;
}

/** Default absence is distinct from a failed live-tag lookup. */
int con_type(uint8_t tag)
{
    return tag ? channel_control(tag, KOS_CHANNEL_TYPE) : 0;
}

uint8_t con_rows;

/** The place is a hint from the desktop, so ask whether that still runs. */
uint8_t con_grid(void)
{
    if (!con_rows) {
        struct kos_pid id = *(const struct kos_pid *)&KOS_SCREEN->desktop;
        con_rows = KOS_SCREEN->place && con_type(kos_stdout_channel()) == KOS_TYPE_VIDEO &&
                   kos_alive(&id) == 1 ? CON_ROWS_BELOW : 26u;
    }
    return con_rows;
}

/** Issue one operation, including consuming reads, without retry. */
int con_call(uint8_t tag, uint8_t op, uint16_t de, void *buf, uint16_t word)
{
    /* Calls complete synchronously. No event handler may issue console
     * requests while a foreground descriptor is live. */
    static struct kos_msg msg;
    msg.op = op;
    msg.de = de;
    msg.hl = 0;
    msg.buffer = buf;
    msg.word = word;
    return kos_call(tag, &msg);
}

/** Lazy ordinary SERIAL row. A direct holder suppresses RX/TX in the OS. */
int con_rescue(void)
{
    if (!con_serial) {
        uint8_t type;
        int h = bind("/dev/serial/0", 0, &type);
        if (h < 0) return h;
        if (type != KOS_TYPE_SERIAL) {
            (void)unbind(h);
            return -KOS_EINVAL;
        }
        con_serial = h;
    }
    return con_call(con_serial, KSIO_OP_RESCUE_GET, 0, 0, 0);
}

/**
 * Read the persistent prefix, scan at most 160 incoming bytes and commit
 * once. A retained byte suppresses further input. On reset discard data,
 * but process the same gesture and preserve the sticky tee.
 */
int con_scan(uint8_t reset)
{
    int saved = con_rescue();
    uint16_t value = saved;
    uint8_t left = 160;
    /* Phase 1. Never fetch past an undelivered byte. */
    if (saved < 0 || (!reset && (saved & KSIO_RESCUE_HELD))) return saved;
    if (reset) pending = 0;
    if (pending) return saved;
    value &= 15u;
    /* Phase 2. Only the third ESC belongs exclusively to the gesture. */
    while (left--) {
        int ch = con_call(con_serial, KSIO_OP_GETC, 0, 0, 0);
        if (ch < 0) break;
        if (ch == 27) {
            if (++value % 4u == 3u) {
                value = ((value & ~3u) ^ KSIO_RESCUE_OWNER) | KSIO_RESCUE_TEE;
                continue;
            }
        } else value &= ~3u;
        if (!reset && (value & KSIO_RESCUE_OWNER)) {
            value |= KSIO_RESCUE_HELD | (ch << KSIO_RESCUE_SHIFT);
            break;
        }
        if (auxiliary && !reset) {
            saved_byte = ch;
            pending = 1;
            break;
        }
    }
    /* Phase 3. Preserve progress even when no data byte was selected. */
    if (value != saved && con_call(con_serial, KSIO_OP_RESCUE_SET, value, 0, 0) < 0)
        return -KOS_EIO;
    return value;
}
