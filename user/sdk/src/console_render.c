/** Semantic stream validation stays in the caller map. */
#include "con_internal.h"
#include "../con/terminal.h"

/** Validate every record, including fallback bytes, before mutating VRAM.
 * Count never exceeds the remaining row, so a valid record fits 91 bytes. */
static int validate(const uint8_t *p, uint16_t n)
{
    if (p[0] != KCONSOLE_RENDER_VERSION || p[1] ||
        (p[2] | ((uint16_t)p[3] << 8)) != n || n == 4) return -KOS_EINVAL;
    p += 4;
    n -= 4;
    while (n) {
        uint8_t size;
        if (n < 6) return -KOS_EINVAL;
        size = p[1];
        if (size > n) return -KOS_EINVAL;
        if (*p == KCONSOLE_RENDER_SCROLL) {
            if (size != 6 || p[2] >= TERM_ROWS || !p[3] ||
                p[3] > TERM_ROWS - p[2] || p[4] > KCONSOLE_SCROLL_DOWN ||
                p[5] > KCONSOLE_ATTR_REVERSE) return -KOS_EINVAL;
        } else {
            if (p[2] >= TERM_COLUMNS || p[3] >= TERM_ROWS ||
                p[4] > KCONSOLE_ATTR_REVERSE) return -KOS_EINVAL;
            if (*p == KCONSOLE_RENDER_STATE) {
                if (size != 6 || n != 6 || p[5] > 1) return -KOS_EINVAL;
            } else if ((*p != KCONSOLE_RENDER_TEXT && *p != KCONSOLE_RENDER_INVERT) ||
                       !p[5] || p[5] > TERM_COLUMNS - p[2] || size != 6u + p[5])
                return -KOS_EINVAL;
        }
        n -= size;
        p += size;
    }
    return 0;
}

/**
 * First drain pending bytes and validate all immutable input. Next group
 * complete records into spans and borrow each only until the caller map
 * returns. A provider refusal never causes a second application of a span.
 */
int console_render(const void *stream, unsigned int length)
{
    const uint8_t *p = stream;
    uint16_t remaining;
    int rc;
    /* Phase 1. Refuse invalid caller extents before reading a prefix. */
    if (!p || length < 4 || length > KOS_IPC_BUF_MAX ||
        !CON_RANGE(p, length)) return -KOS_EINVAL;
    rc = console_flush();
    if (rc < 0) return rc;
    if (con_type(kos_stdout_channel()) != KOS_TYPE_VIDEO) return -KOS_ENOTSUP;
    (void)con_grid();
    if (validate(p, length) < 0) return -KOS_EINVAL;
    rc = console_start();
    if (rc < 0) return rc;
    /* Phase 2. A 4096-byte stream may span many complete record groups. */
    p += 4;
    remaining = length - 4;
    while (remaining) {
        uint16_t n = p[1];
        uint16_t at = (uint16_t)p;
        uint16_t edge = at < console_window[0] ? console_window[0] : console_window[1];
        uint16_t limit = sizeof con_stage;
        /* Do not include adjacent visible records in a staged span. A
         * single straddling record is indivisible and fits by validation. */
        if (edge > at && edge - at < limit) limit = edge - at;
        while (n < remaining && n + p[n + 1] <= limit)
            n += p[n + 1];
        /* Phase 3. Never reread the next header inside the terminal map. */
        rc = con_render(con_visible(p, n), n);
        if (rc != n) {
            /* ENOTSUP authorizes a separate ANSI fallback. Any hard or
             * short submission invalidates the earlier pause eligibility. */
            if (rc != -KOS_ENOTSUP) con_pause = 0;
            return rc < 0 ? rc : -KOS_EIO;
        }
        remaining -= n;
        p += n;
    }
    return length;
}
