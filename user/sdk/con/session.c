/** One cooperative foreground writer. Private invitations and live provider
 * state are authoritative. The named page only carries quiescent snapshots. */
#include "terminal.h"
#include "../src/con_internal.h"
#include "../src/key_internal.h"
#include "../gfx/src/gfx_internal.h"
#include "kos/screen_lock.h"

#define SESSION_NAME KOS_SCREEN_PAGE
#define REQUEST 0x51u
#define REPLY 0xa2u

/** Bounded scalar payload. Commit is written last. All integral fields use
 * native little endian on this target. Neither process exports addresses. */
struct snapshot {
    uint8_t commit;
    struct kos_invitation id;
    uint16_t high;
    uint8_t decoder_version, origin;
    struct terminal vt;
    struct key_decoder keys;
};
_Static_assert(sizeof(struct snapshot) <= 128, "continuity budget");
static struct snapshot wire;
static struct key_decoder suspended;
static struct kos_invitation parent, expected;
static uint16_t page, high, generation;
/* owner is 2 on the page of a session around this one. */
static uint8_t guard, owner, active, broken, leased, displaced;
static const uint8_t zeros[128];

/** Below the bar there is no guard. The desktop has the display and this
 * process shares it, one short piece of drawing at a time. */
#define LOCAL (guard || con_below)
static void take(void)
{
    if (con_below) kos_screen_take();
}
static void give(void)
{
    if (con_below) kos_screen_give();
}

/** Set up a new screen, or continue on that of another program. */
static void begin(uint8_t fresh)
{
    if (!LOCAL) return;
    take();
    if (fresh) screen_init();
    else screen_resume();
    give();
}

/** Read the current device generation through this process's ordinary row. */
static int epoch(void)
{
    return guard ? con_call(kos_stdout_channel(), KVIDEO_OP_EPOCH, 0, 0, 0) : 0;
}

/** Match actual independent routes before transferring any borrowed state. */
static int routes(struct kos_invitation *id)
{
    int in = con_type(kos_stdin_channel());
    int out = con_type(kos_stdout_channel());
    if (in < 0 || out < 0) return -KOS_EINVAL;
    id->input = in;
    id->output = out;
    return 0;
}

/** A staged key is either a nonzero byte or an assigned extended value. */
static uint8_t keys_valid(const struct key_decoder *k)
{
    uint16_t key = k->ready;
    uint8_t i;
    if (k->replay_length > KEY_SEQUENCE_MAX || k->replay_at > k->replay_length ||
        k->ready_valid != (key != 0) ||
        !(key <= 255 || (key >= KEY_UP && key <= KEY_RIGHT) ||
          (key >= KEY_HOME && key <= KEY_DELETE) ||
          (key >= KEY_F1 && key <= KEY_F12))) return 0;
    if (!k->state) return !k->length;
    if (key || !k->length || k->length >= KEY_SEQUENCE_MAX) return 0;
    if (k->state == KEY_STATE_SS3) return k->length == 1 && k->sequence[0] == 'O';
    if (k->state != KEY_STATE_CSI || k->sequence[0] != '[') return 0;
    for (i = 1; i < k->length; ++i)
        if (k->sequence[i] < '0' || k->sequence[i] > '9') return 0;
    return 1;
}

/** Check every scalar that controls addressing or a parser transition. */
static uint8_t valid(void)
{
    const struct terminal *v = &wire.vt;
    return wire.decoder_version == 1 && !(wire.origin & 7) &&
        v->term_state <= TERM_CHARSET && v->esc_count <= 2 &&
        v->csi_private <= 1 && v->csi_param_count <= 2 &&
        v->text_col < TERM_COLUMNS && v->saved_col < TERM_COLUMNS &&
        v->text_row < TERM_ROWS && v->saved_row < TERM_ROWS &&
        v->cursor_visible <= 1 && v->auto_wrap <= 1 &&
        v->current_attr <= 1 && v->saved_attr <= 1 && keys_valid(&wire.keys);
}

/** Set a single commit byte, independently of the body transfer. */
static int mark(uint8_t value)
{
    return xwrite(page, 0, &value, 1) == 1 ? 0 : -KOS_EIO;
}

/**
 * Invalidate before replacing any fields. Commit a complete body last.
 * Drawing remains private until the checked yield has consumed the row.
 */
static int publish(const struct kos_invitation *id, uint8_t phase)
{
    if (mark(0) < 0) return -KOS_EIO;
    wire.id = *id;
    wire.high = high;
    wire.decoder_version = 1;
    wire.origin = screen_origin;
    wire.vt = term;
    wire.keys = decoder;
    if (xwrite(page, 1, (uint8_t *)&wire + 1, sizeof wire - 1) != sizeof wire - 1)
        return -KOS_EIO;
    return mark(phase);
}

/** Verify independent expectation, live epoch, direction and nested high
 * water before consuming validity. No caller field changes on rejection. */
static int receive(const struct kos_invitation *id, uint8_t phase, int current)
{
    if (xread(page, 0, &wire, sizeof wire) != sizeof wire ||
        wire.commit != phase || wire.high == 65535u || current < 0 || id->epoch != current ||
        memcmp(&wire.id, id, sizeof *id) ||
        (phase == REQUEST ? wire.high != id->sequence : wire.high < id->sequence) ||
        !valid() || mark(0) < 0) return -KOS_ESTALE;
    high = wire.high;
    term = wire.vt;
    screen_origin = wire.origin;
    decoder = wire.keys;
    return 0;
}

/** Initialize all public bytes before exposing the name. A shell can have
 * started the desktop that this root comes from. It waits with its session
 * open, so use the same page. It then finds no reply and starts anew. Only
 * a program in front has VIDEO. */
static int create(void)
{
    uint16_t at;
    int rc = xalloc(8192, 0);
    if (rc < 0) return rc;
    page = rc;
    for (at = 0; at < 8192; at += sizeof zeros)
        if (xwrite(page, at, zeros, sizeof zeros) != sizeof zeros) return -KOS_EIO;
    rc = xpublish(SESSION_NAME, page);
    owner = 1;
    if (rc == -KOS_EEXIST && parent.output == KOS_TYPE_VIDEO) {
        (void)xfree(page);
        page = 0;
        rc = xopen(SESSION_NAME);
        if (rc < 0) return rc;
        page = rc;
        owner = 2;
        return mark(0);
    }
    if (rc < 0) return rc;
    return 0;
}

/** Open only the process's drawing row. The guard has a separate lifetime. */
static int drawing(void)
{
    int rc;
    if (con_below && !leased) {
        take();
        screen_share();
        give();
        leased = 1;
    }
    if (!guard) return 0;
    if (gfx_state.video_handle) return -KOS_EBUSY;
    rc = gfx_open();
    if (rc < 0) return rc;
    leased = 1;
    if (gfx_state.info.vram_kib != 128 ||
        (gfx_state.caps & (KVIDEO_DIRECT_IO | KVIDEO_HW_WAIT)) !=
        (KVIDEO_DIRECT_IO | KVIDEO_HW_WAIT)) {
        return -KOS_ENOTSUP;
    }
    return 0;
}

/** Retire drawing before guard. */
int con_drop(void)
{
    int rc = 0;
    if (guard) {
        if (leased) gfx_close();
        if (unbind(guard) < 0) rc = -KOS_EIO;
        guard = 0;
    } else if (leased) screen_unshare();
    leased = 0;
    return rc;
}

/** Release this process's acquisition. No native view is opened. Only the
 * publisher can remove the name. */
static int release(void)
{
    int rc = con_drop();
    if (page) {
        if (owner && (mark(0) < 0 || (owner == 1 && xwithdraw(SESSION_NAME, page) < 0)))
            rc = -KOS_EIO;
        if (xfree(page) < 0) rc = -KOS_EIO;
        page = 0;
    }
    active = owner = displaced = 0;
    return rc;
}

/** Serial and redirected output never claim VIDEO. A displaced root cannot
 * assume WAIT, S#2 or a stopped command. Reset through the ordinary row
 * before any direct status read. A busy display refuses this operation
 * without being touched. */
static int acquire(uint8_t reset)
{
    int rc;
    (void)con_grid();
    if (!con_below) {
        if (parent.output != KOS_TYPE_VIDEO) return 0;
        if (reset) {
            rc = con_call(kos_stdout_channel(), KVIDEO_OP_RESET, 0, 0, 0);
            if (rc < 0) return rc;
        }
        rc = channel_control(kos_stdout_channel(), KOS_VIDEO_GUARD);
        if (rc < 0) return rc;
        guard = rc;
    }
    return drawing();
}

static void fresh(void)
{
    term_set_defaults();
    begin(1);
}

int con_fresh(const struct terminal *kept)
{
    int rc = acquire(1);
    if (rc < 0) broken = 1;
    else if (!kept) fresh();
    else {
        term = *kept;
        begin(0);
    }
    return rc;
}

uint8_t con_shown(void)
{
    return term.text_row | term.text_col;
}

/** Drain bounded input only for a kernel-launched root. */
static int reset_input(uint8_t type)
{
    uint8_t left = 160;
    if (type == KOS_TYPE_INPUT) {
        int state = con_scan(1);
        if (state < 0) return state;
        if (state & KSIO_RESCUE_OWNER) return 0;
    } else if (type != KOS_TYPE_SERIAL) return 0;
    while (left-- && con_call(kos_stdin_channel(),
           type == KOS_TYPE_INPUT ? KHID_OP_GETC : KSIO_OP_GETC, 0, 0, 0) >= 0) {}
    return 0;
}

/**
 * Admit a root or an independently invited participant. Verify the live
 * routes before lookup. Claim the guard and drawing row separately, then
 * consume exactly one matching request before any preserved drawing.
 * Partial setup unwinds in reverse ownership order.
 */
int con_start(void)
{
    struct kos_info_record info;
    int rc;
    uint8_t version, pause = 0;
    if (active) return broken ? -KOS_EIO : 0;
    if (broken) return -KOS_EIO;
    /* Phase 1. Consume the private carrier exactly once. */
    broken = 1;
    version = kos_exec_take(&parent);
    if (getinfo(&info) != sizeof info || routes(&expected) < 0) return -KOS_EINVAL;
    if (version) {
        if (parent.version != KOS_INVITATION_VERSION || parent.reserved ||
            !parent.session || !parent.sequence || parent.input != expected.input ||
            parent.output != expected.output || (info.flags & KOS_PROCESS_FLAG_KERNEL_PARENT))
            return -KOS_ESTALE;
        rc = xopen(SESSION_NAME);
        if (rc < 0) return rc;
        page = rc;
    } else {
        if (generation == 65535u) return -KOS_ENOSPC;
        pause = !memcmp(&parent, &kos_pause_tag, sizeof parent);
        parent = expected;
        parent.version = KOS_INVITATION_VERSION;
        parent.publisher_pid = info.pid;
        parent.publisher_page = info.page0;
        parent.session = ++generation;
        parent.sequence = high = 0;
        rc = create();
        if (rc < 0) goto fail;
    }
    /* Phase 2. */
    rc = acquire(owner);
    if (rc < 0) goto fail;
    rc = epoch();
    if (rc < 0) goto fail;
    /* Phase 3. The owner resets. A child consumes a validated request. */
    if (owner) {
        parent.epoch = rc;
        if (info.flags & KOS_PROCESS_FLAG_KERNEL_PARENT) {
            rc = reset_input(parent.input);
            if (rc < 0) goto fail;
        }
        fresh();
    } else if (guard && gfx_released && rc > parent.epoch) {
        /* A graphics application reporting its own result has released
         * its mode. Drawing reacquisition and EPOCH above prove health.
         * Start a private display only. Never consume the old snapshot,
         * lend it onward or answer for keys this client never received. */
        displaced = 1;
        fresh();
    } else {
        rc = receive(&parent, REQUEST, rc);
        if (rc < 0) goto fail;
        begin(0);
    }
    con_pause = pause;
    active = 1;
    broken = 0;
    return 0;
fail:
    (void)release();
    return rc;
}

/** Quiesce and publish before checked yield. A refused release leaves
 * the live row usable. A consumed failure poisons this session. */
static int yield_to(const struct kos_invitation *id, uint8_t phase)
{
    int rc;
    if (LOCAL) {
        if (gfx_upload_active || gfx_batch_depth || gfx_flush() < 0) return -KOS_EBUSY;
        take();
        screen_suspend();
        give();
    }
    rc = publish(id, phase);
    if (!rc && guard) {
        rc = channel_control(gfx_state.video_handle, KOS_VIDEO_YIELD);
        if (rc >= 0) {
            leased = 0;
            gfx_state.video_handle = 0;
            gfx_draw_open = gfx_draw_ready = gfx_draw_shape = 0;
            if (rc) { broken = 1; con_lost = 1; rc = -KOS_EIO; }
        }
    }
    if (rc < 0) {
        if (mark(0) < 0) { broken = 1; con_lost = 1; }
        take();
        if (con_below || (guard && gfx_state.video_handle)) screen_sync();
        give();
    }
    return rc;
}

/** Keep the incoming expectation unchanged across nested child requests. */
int con_offer(struct kos_invitation *inv)
{
    int rc;
    if (!active || broken || displaced || high >= 65534u) return -KOS_EBUSY;
    expected = parent;
    expected.sequence = ++high;
    rc = routes(&expected);
    if (rc < 0 || expected.input != parent.input || expected.output != parent.output)
        return -KOS_ESTALE;
    rc = epoch();
    if (rc < 0) return rc;
    expected.epoch = rc;
    rc = yield_to(&expected, REQUEST);
    if (!rc) *inv = expected;
    return rc;
}

/**
 * Reacquire independently. A refusal cannot have consumed the suspended
 * decoder. Retire it on completed EXEC before any possible early return.
 * Restore only from a matching reply or a demonstrably untouched offer.
 */
int con_resume(uint8_t ran)
{
    int current;
    int rc;
    if (ran) {
        /* Its menus, if it could not take them away itself. */
        if (con_below && KOS_SCREEN->app) con_app(0, 2);
        suspended = decoder;
        memset(&decoder, 0, sizeof decoder);
    }
    rc = drawing();
    if (rc < 0) goto refuse;
    current = epoch();
    if (current < 0) goto refuse;
    if (!ran) {
        if (mark(0) < 0 || current != expected.epoch) goto refuse;
    } else if (receive(&expected, REPLY, current) < 0) {
        /* An untouched offer indicates a nonparticipant. Never treat its
         * contents as a reply. A consumed but unfinished nested request
         * leaves freshness unknown, preventing further handoffs. */
        if (xread(page, 0, &wire, sizeof wire) != sizeof wire || mark(0) < 0)
            goto refuse;
        if (wire.commit != REQUEST || memcmp(&wire.id, &expected, sizeof expected) ||
            wire.high != high || wire.decoder_version != 1 || wire.origin != screen_origin ||
            memcmp(&wire.vt, &term, sizeof term) ||
            memcmp(&wire.keys, &suspended, sizeof suspended)) {
            high = 65535u;
        } else {
            /* The child did not consume this offer. Keep only the private
             * copy, never import an outbound record as a reply. */
            decoder = suspended;
        }
        if (current != expected.epoch || high == 65535u) {
            /* Pixels from before the handoff cannot justify a pause on
             * the fresh screen. New delivery can arm the pending request. */
            if (con_pause) con_pause = 1;
            fresh();
            /* A publisher can retire and issue a new session. A nested
             * recipient must finish its original acquisition without a
             * reply, propagating uncertainty to that publisher. */
            return high == 65535u && owner ? CONSOLE_RESTART : CONSOLE_FRESH;
        }
    }
    begin(0);
    return 0;
refuse:
    broken = 1;
    return -KOS_EIO;
}

/**
 * Only the local owner can hold the final display. Verify live ownership,
 * independent routes and stored HID dependency, then finish drawing.
 */
static void dismiss(void)
{
    uint8_t input = kos_stdin_channel();
    int state;
    /* Never redirect a wait to a serial rescue owner. */
    if (!active || broken || !owner || !leased || !guard ||
        con_type(input) != KOS_TYPE_INPUT ||
        con_type(kos_stdout_channel()) != KOS_TYPE_VIDEO ||
        con_call(input, KHID_OP_READY, 0, 0, 0) != 1) return;
    state = con_rescue();
    if (state < 0 || (state & KSIO_RESCUE_OWNER)) return;
    /* An unavailable dependency or failed operation skips pause. */
    if (gfx_flush() >= 0 && gfx_wait() >= 0) con_hold(input);
}

/** Commit a child reply before releasing its alias. The final root withdraws
 * the publication instead. An invalidated or failed session cannot reply. */
int con_finish(void)
{
    int rc = 0;
    uint8_t pause = con_pause;
    con_pause = 0;
    if (pause == 2) dismiss();
    if (active && !owner && !displaced) {
        if (broken || high == 65535u || epoch() != parent.epoch ||
            routes(&expected) < 0 || expected.input != parent.input ||
            expected.output != parent.output) rc = -KOS_ESTALE;
        else rc = yield_to(&parent, REPLY);
        memset(&decoder, 0, sizeof decoder);
    }
    if (release() < 0) rc = -KOS_EIO;
    return rc;
}

/** Mirror only after completing the local span. */
int con_send(const uint8_t *bytes, uint16_t length)
{
    int state = con_rescue();
    if (state < 0) return state;
    take();
    term_write(bytes, length);
    give();
    if (con_pause) con_pause = 2;
    if (state & KSIO_RESCUE_TEE)
        (void)con_call(con_serial, KSIO_OP_WRITE, 0, (void *)bytes,
                       KOS_IPC_BUF_WORD(KOS_IPC_DIR_IN, length));
    return length;
}

/** A mirrored stream needs the ANSI fallback. */
int con_render(const uint8_t *bytes, uint16_t length)
{
    int state = con_rescue();
    if (state < 0) return state;
    if (state & KSIO_RESCUE_TEE) return -KOS_ENOTSUP;
    take();
    term_records(bytes, length);
    give();
    if (con_pause) con_pause = 2;
    return length;
}
