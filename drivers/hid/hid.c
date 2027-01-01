/*
 * KonaOS HID keyboard and mouse driver implementation (drivers/hid/). The HID
 * driver as a resident driver image: the 16-byte local ring, the
 * fetch-on-doorbell engine, and the stuck-doorbell penalty behind the HID
 * protocol of abi/kos/protocol.h (class KOS_CLASS_HID, instance 0, version
 * KOS_PROTOCOL_VERSION), and the mouse endpoint behind the MOUSE protocol
 * (class KOS_CLASS_MOUSE, instance 0). Input path (the MCU is the authority):
 * - the MCU translates a USB boot keyboard to terminal bytes and keeps its own
 * 128-byte queue. At reset the input line follows queued keys. On level 77
 * the shared line follows enabled causes. Service can mute retained causes,
 * which stay visible through separate host hints. HID reads this semantic
 * state or KIOC_OP_STATUS and never touches the hardware ports.
 * CMD_HID_INPUT carries one request byte: the maximum number of bytes wanted.
 * The reply DATA is `queued`, `dropped`, then up to 24 translated bytes. The
 * controller DEQUEUES what it sends, so a fetch asks for exactly the free
 * space of the local ring: asking for more would lose bytes that do not fit
 * locally. - every reply is validated (transport success, RSP_HID_INPUT,
 * controller status, 2..26 DATA length, count within both the request and the
 * ring capacity) before a single byte is committed. A malformed reply leaves
 * ring membership unchanged and is treated as an empty fetch. Failure policy
 * -- a broken IOC link must not wedge the console: - an asserted semantic
 * doorbell followed by a failed or empty fetch imposes a penalty during which
 * the doorbell is ignored, so a dead controller cannot put a full IOC timeout
 * on every console poll. The first penalty is KHID_STUCK_PENALTY calls.
 * Further failures grow it while below KHID_STUCK_PENALTY_MAX. Data or a
 * released doorbell clears the penalty and the backoff immediately. -
 * transport failures are reported as "no input" (0 / EAGAIN), never as a poll
 * error. The controller may be busy with USB enumeration when this driver
 * starts, so init does not test the link; the first command that gets through
 * recovers it. The console is
 * chosen by the build and does not probe KHID_OP_READY, so a down link is a
 * recoverable condition, not a boot decision. Translation is the MCU's: this
 * driver copies bytes verbatim, including NUL, control bytes and multi-byte
 * VT100 key sequences. The first mouse use checks firmware capability.
 * Level 77 serves keys and mouse in a single exchange. Older mouse firmware
 * uses CMD_HID_MOUSE. Both paths expose the same nine-byte report. The
 * extended operation also returns released edges when available.
 * The controller clears its motion on every read, so
 * a read is never repeated. A controller without the command (an
 * RSP_UNKNOWN_COMMAND) reads as an all-zero report: no mouse. A transport
 * failure reads as an all-zero report too and starts the mouse's own backoff,
 * the keyboard's rule with its own counters: the next KHID_STUCK_PENALTY reads
 * answer zeros without an IOC command, the penalty doubling on each
 * consecutive failure up to KHID_STUCK_PENALTY_MAX, and a reply clears it.
 * Position, clamping and scaling are the client's (the SDK's mouse_track). The
 * whole driver is hot: the engine is reachable after boot and its bring-up is
 * dependency discovery, which needs the bootstrap interface (runtime driver
 * domain) and therefore cannot live in the boot tier. The driver declares its
 * IOC dependency in the image metadata, so a missing IOC image is a loader
 * boot error before any HID byte runs.
 */

#include "kos/errno.h"
#include "driver.h"

#include "kos/protocol.h"

#include "ioc_protocol.h"

#include "hid_driver.h"

/**
 * Singleton keyboard/mouse state owned by serialized HID dispatch; ring
 * indices/count bound buffered bytes, keyboard/mouse penalties independent.
 * Lifetime is permanent driver image.
 */
struct khid_state hid_state;

/**
 * The all-zero mouse report: no mouse, a down link or the backoff.
 */
static const uint8_t hid_mouse_none[KMOUSE_REPORT_LEN] = {0u};

/**
 * Copy count bytes from src to dst, both in this driver's mapped windows
 * (the IOC reply frame and the ring share the driver state page). A pointer
 * loop: inputs are at most a ring's worth of bytes.
 */
static void hid_copy(uint8_t *dst, const uint8_t *src, uint8_t count)
{
	while (count != 0u) {
		*dst++ = *src++;
		--count;
	}
}

/**
 * One peer call to the IOC dependency: op with DE = de and, for a COMMAND's
 * request DATA, the direct form's block (hid_state.ioc_request, in the shared
 * driver state). Returns the IOC result; msg receives the reply words (a
 * COMMAND's reply DE = the staged reply frame, readable until the next
 * exchange).
 */
static int16_t hid_ioc(uint8_t op, uint16_t de, struct kos_ipc_msg *msg)
{
	msg->op = op;
	msg->object = 0u;
	msg->de = de;
	msg->hl = (uint16_t)&hid_state.ioc_request;
	msg->buffer = 0u;
	msg->word = 0u;
	return kos_ipc_call(hid_state.ioc_handle, msg);
}

/** Negotiate at first mouse use. A failed PING leaves capability unknown.
 * Never infer 13h support from a timeout or the compiled protocol pin. */
static uint8_t hid_level(void)
{
	struct kos_ipc_msg msg;
	int16_t level;
	if (!hid_state.level && hid_state.ioc_handle) {
		level = hid_ioc(KIOC_OP_FIRMWARE, 0, &msg);
		if (level > 0) hid_state.level = (uint8_t)level;
	}
	return hid_state.level;
}

/** A single selective transaction. A zero-capacity, no-mouse visit
 * classifies the shared line, retaining data at the controller. Return
 * borrowed mouse bytes (or the end of metadata) only on a valid reply.
 * Implementation walkthrough:
 * 1. Bound the request to free ring space and DATA capacity.
 * 2. Reject malformed metadata before publishing any local bytes.
 * 3. Replace the controller hints, then rearm only consumed causes. */
static const uint8_t *hid_service(uint8_t keys, uint8_t mouse)
{
	struct khid_state *s = &hid_state;
	struct kos_ipc_msg msg;
	const struct kioc_frame *reply;
	const uint8_t *data, *src;
	uint8_t n, header = mouse ? 13u : 3u;
	/* Phase 1. The firmware applies requested & ~remaining. */
	if (keys > KHID_RING_SIZE - s->count) keys = KHID_RING_SIZE - s->count;
	if (mouse && keys > 13u) keys = 13u;
	s->ioc_request[0] = input_mouse_owner && !input_mouse_parked ? 3u : 1u;
	s->ioc_request[1] = keys;
	s->ioc_request[2] = mouse;
	s->uncertain = 1;
	if (hid_ioc(KIOC_OP_COMMAND, IOC_CMD_HID_SERVICE | (3u << 8), &msg) ||
	    msg.reply_bc != IOC_RSP_HID_SERVICE) return 0;
	/* Phase 2. A take cannot report another mouse event within the same
	 * serialized service. A nonempty key remainder fills the request. */
	reply = (const struct kioc_frame *)msg.reply_de;
	data = reply->data;
	if (reply->length < header || reply->length > header + keys ||
	    data[0] > (mouse ? 1u : 3u) || data[1] > 128u ||
	    (data[0] & 1u) != (data[1] ? 1u : 0u)) return 0;
	n = reply->length - header;
	if (data[1] && n != keys) return 0;
	if (mouse && data[3] > 3u) return 0;
	/* Phase 3. Ring bytes and remote readiness remain distinct. */
	src = data + header;
	while (n--) {
		s->ring[s->head] = *src++;
		s->head = (s->head + 1u) & (KHID_RING_SIZE - 1u);
		++s->count;
		s->penalty = s->backoff = s->failed = 0;
	}
	s->pending = data[0];
	s->uncertain = 0;
	return data + 3;
}

/**
 * Request only free ring space through IOC and validate
 * transport/type/status/length before copying staged bytes. Return received
 * count or 0 on refusal; head/count publish only after the wrap-split copies.
 * Controller already dequeued bytes, so a refused reply cannot retry the same
 * input. Nonnull state and live endpoint required.
 *
 * Implementation walkthrough:
 * 1. Bound request to actual free ring capacity before controller dequeue.
 * 2. Validate transport/type/status/length before local ring copy.
 * 3. Copy possibly wrapped free storage.
 * 4. Commit ring membership after the local copies.
 */
static uint8_t hid_fetch(struct khid_state *state)
{
	uint8_t free_space = (uint8_t)(KHID_RING_SIZE - state->count);
	uint8_t payload;
	uint16_t insert;
	uint16_t room;
	uint16_t first;
	struct kos_ipc_msg msg;
	const struct kioc_frame *reply;

	/*
	 * Phase 1 — Bound request to actual free ring capacity before controller
	 * dequeue.
	 */
	if (free_space == 0u) {
		return 0u;
	}

	/*
	 * Ask for exactly the local free space, never above the protocol's per-reply
	 * maximum.
	 */
	if (free_space > IOC_HID_INPUT_MAX_DATA) {
		free_space = IOC_HID_INPUT_MAX_DATA;
	}
	state->ioc_request[0] = free_space;
	/*
	 * Phase 2 — Validate transport/type/status/length before local ring copy.
	 */
	if (hid_ioc(KIOC_OP_COMMAND, IOC_CMD_HID_INPUT | (1u << 8), &msg) != 0) {
		return 0u;
	}
	/*
	 * Reply BC = type | status << 8.
	 */
	if (msg.reply_bc != IOC_RSP_HID_INPUT) {
		return 0u;
	}
	/*
	 * DATA = queued, dropped, then the translated bytes.
	 */
	reply = (const struct kioc_frame *)msg.reply_de;
	if (reply->length < IOC_HID_INPUT_META_LEN ||
	    reply->length > (uint8_t)(IOC_HID_INPUT_META_LEN +
				      IOC_HID_INPUT_MAX_DATA)) {
		return 0u;
	}
	payload = (uint8_t)(reply->length - IOC_HID_INPUT_META_LEN);

	/*
	 * The MCU dequeued what it sent: anything beyond what was asked for, or
	 * beyond the ring's actual space, cannot be committed.
	 */
	if (payload > free_space) {
		return 0u;
	}
	if (payload > (uint8_t)(KHID_RING_SIZE - state->count)) {
		return 0u;
	}
	/*
	 * The translated bytes follow the two DATA head bytes in the reply frame the
	 * IOC driver staged for this call (the shared driver state), so the commit
	 * is one same-domain pointer copy per ring run - no intermediate frame, and
	 * no byte-at-a-time index (the container format rejects the
	 * byte-fragmented address form an indexed cursor compiles to).
	 */
	/*
	 * Phase 3 — Copy possibly wrapped free storage.
	 */
	if (payload != 0u) {
		uint8_t *ring = state->ring;
		const uint8_t *source = reply->data + IOC_HID_INPUT_META_LEN;

		insert = state->head;
		room = (uint16_t)(KHID_RING_SIZE - insert);
		first = payload;
		if (first > room) {
			first = room;
		}
		hid_copy(ring + insert, source, (uint8_t)first);
		if (first < payload) {
			hid_copy(ring, source + first,
				 (uint8_t)(payload - first));
		}
	}
	/*
	 * Phase 4 — Commit ring membership after the local copies.
	 */
	state->head = (uint8_t)((state->head + payload) &
				(KHID_RING_SIZE - 1u));
	state->count = (uint8_t)(state->count + payload);
	return payload;
}

/**
 * For nonnull state, return buffered availability or 0 when stored dependency
 * absent. Query semantic doorbell, clear penalty on release, decrement active
 * penalty or fetch and grow bounded backoff. Transport failure appears empty;
 * no descriptor ownership and no dependency reacquisition.
 *
 * Implementation walkthrough:
 * 1. Serve buffered input or stop when stored dependency absent.
 * 2. Read semantic doorbell and reset backoff on release/failure.
 * 3. Honor penalty before fetch; successful data clears backoff.
 * 4. Grow bounded backoff only after asserted doorbell yielded no committed
 * input.
 */
static uint8_t hid_driver(struct khid_state *state)
{
	struct kos_ipc_msg msg;
	int16_t status;

	/*
	 * Phase 1 — Serve buffered input or stop when stored dependency absent.
	 */
	if (state->count != 0u) {
		return 1u;
	}
	if (state->ioc_handle == 0u) {
		return 0u;
	}

	/*
	 * Phase 2 — Read semantic doorbell and reset backoff on release/failure.
	 */
	status = (!(state->pending & IOC_HID_KEYS) && !state->uncertain) ?
		hid_ioc(KIOC_OP_STATUS, 0u, &msg) : KIOC_STATUS_HID_PENDING;
	if (status < 0 ||
	    ((uint16_t)status & KIOC_STATUS_HID_PENDING) == 0u) {
		/*
		 * A line that can still fall is not stuck: the released doorbell clears the
		 * penalty at no IOC cost.
		 */
		state->penalty = 0u;
		state->backoff = 0u;
		state->failed = status < 0;
		return 0u;
	}
	/*
	 * Phase 3 — Honor penalty before fetch; successful data clears backoff.
	 */
	if (state->penalty != 0u) {
		--state->penalty;
		return 0u;
	}
	if (state->level >= IOC_HID_SERVICE_LEVEL) {
		if (hid_service(KHID_RING_SIZE, 0)) {
			state->failed = 0;
			/* A mouse-only assertion is a valid service, never a
			 * keyboard failure. It remains for its actual claimant. */
			if (state->count || (state->pending & IOC_HID_POINTER))
				return state->count != 0;
		}
	} else if (hid_fetch(state) != 0u) {
		state->failed = 0;
		state->penalty = 0u;
		state->backoff = 0u;
		return 1u;
	}

	/*
	 * Asserted doorbell, nothing delivered: transport failure or a controller
	 * stuck with the line asserted. Ignore the doorbell for a bounded number of
	 * calls instead of paying an IOC round trip on every console poll.
	 */
	/*
	 * Phase 4 — Grow bounded backoff only after asserted doorbell yielded no
	 * committed input.
	 */
	if (state->backoff < KHID_STUCK_PENALTY_MAX) {
		state->backoff =
			(uint8_t)((state->backoff << 1) | KHID_STUCK_PENALTY);
	}
	state->failed = 1;
	state->penalty = state->backoff;
	return 0u;
}

/**
 * Drain up to max_len bytes into borrowed dst, fetching once when ring empty.
 * NULL state returns ENODEV; NULL dst or zero max_len EINVAL. Return copied
 * count, possibly 0; ring bytes are consumed, no encoding conversion or
 * allocation.
 */
int hid_read_text(void *vstate, uint8_t *dst, uint16_t max_len)
{
	struct khid_state *state = (struct khid_state *)vstate;
	uint16_t done = 0u;

	if (state == (struct khid_state *)0) {
		return (-KOS_ENODEV);
	}
	if (dst == (uint8_t *)0 || max_len == 0u) {
		return (-KOS_EINVAL);
	}
	if (state->count == 0u) {
		(void)hid_driver(state);
	}
	while (done < max_len && state->count != 0u) {
		uint16_t tail = state->tail;

		dst[done] = state->ring[tail];
		state->tail = (uint8_t)((tail + 1u) & (KHID_RING_SIZE - 1u));
		state->count = (uint8_t)(state->count - 1u);
		++done;
	}
	return (int)done;
}

/**
 * Fetch on semantic doorbell and return 1 if buffered else 0; NULL state
 * ENODEV. Poll may perform bounded IOC I/O/update ring/backoff but consumes no
 * ring byte. Stored handle 0 prevents further attempts.
 */
int hid_poll(void *vstate)
{
	struct khid_state *state = (struct khid_state *)vstate;

	if (state == (struct khid_state *)0) {
		return (-KOS_ENODEV);
	}
	return hid_driver(state) != 0u ? 1 : 0;
}

/**
 * Fetch if empty then consume one translated byte. Return 0..255, ENODEV for
 * NULL state, or EAGAIN if empty. Stored handle 0 blocks retries; no
 * allocation or encoding conversion.
 */
int hid_getc(void *vstate)
{
	struct khid_state *state = (struct khid_state *)vstate;
	uint16_t tail;
	uint8_t byte;

	if (state == (struct khid_state *)0) {
		return (-KOS_ENODEV);
	}
	if (state->count == 0u) {
		(void)hid_driver(state);
	}
	if (state->count == 0u) {
		return (-KOS_EAGAIN);
	}
	tail = state->tail;
	byte = state->ring[tail];
	state->tail = (uint8_t)((tail + 1u) & (KHID_RING_SIZE - 1u));
	state->count = (uint8_t)(state->count - 1u);
	return (int)byte;
}

/**
 * KHID_OP_READ_TEXT: drain up to the OUT buffer's length via bounded ring
 * staging, copying each chunk out at done. Return transferred count or EINVAL
 * for a missing buffer or copy failure; bytes dequeued before a failed copy
 * are not restored.
 */
static int16_t hid_driver_read(struct kos_request *r)
{
	uint16_t length = KOS_REQ_LENGTH(r);
	uint16_t done = 0u;

	if ((KOS_REQ_DIR(r) & KOS_IPC_DIR_OUT) == 0u) {
		return (int16_t)-KOS_EINVAL;
	}
	while (done < length) {
		uint16_t chunk = (uint16_t)(length - done);
		int result;

		if (chunk > KHID_READ_BATCH) {
			chunk = KHID_READ_BATCH;
		}
		result = hid_read_text(&hid_state, hid_state.read_buffer,
				       chunk);
		if (result < 0) {
			return done != 0u ? (int16_t)done : (int16_t)result;
		}
		if (result == 0) {
			break;
		}
		if (kos_copy_out(r->token, done, hid_state.read_buffer,
				 (uint16_t)result) < 0) {
			return (int16_t)-KOS_EINVAL;
		}
		done = (uint16_t)(done + (uint16_t)result);
	}
	return (int16_t)done;
}

/**
 * KHID_OP_TYPE: append the IN buffer to the ring, as far as there is room.
 * Return the number of bytes taken, zero if the ring is full. The desktop
 * pastes this way. A reader cannot tell them from keys.
 */
static int16_t hid_driver_type(struct kos_request *r)
{
	struct khid_state *s = &hid_state;
	uint16_t length = KOS_REQ_LENGTH(r);
	const uint8_t *src = s->read_buffer;
	uint8_t n = KHID_RING_SIZE - s->count;

	if ((KOS_REQ_DIR(r) & KOS_IPC_DIR_IN) == 0u) return -KOS_EINVAL;
	if (length < n) n = (uint8_t)length;
	if (!n) return 0;
	if (kos_copy_in(r->token, 0u, s->read_buffer, n) < 0) return -KOS_EINVAL;
	length = n;
	do {
		s->ring[s->head] = *src++;
		s->head = (s->head + 1u) & (KHID_RING_SIZE - 1u);
		++s->count;
	} while (--n);
	return (int16_t)length;
}

/**
 * Keyboard channel-call handler (the generated shim's body): READ_TEXT into
 * an OUT buffer, POLL, GETC, READY, HINT, TYPE; EINVAL for anything else. READY asks the
 * IOC driver for the state of the link, without an exchange; transport failure
 * is empty input through the fetch policy.
 */
int16_t hid_driver_dispatch(struct kos_request *r)
{
	if (r->op == KHID_OP_HINT) {
		/* Never fetch in scheduler context. The IOC status call filters
		 * a busy lane, and an existing penalty suppresses the hint. */
		struct kos_ipc_msg msg;
		int16_t status;
		if (hid_state.count || ((hid_state.pending & IOC_HID_KEYS) &&
		    !hid_state.penalty)) return 1;
		if (!hid_state.ioc_handle) return 0;
		status = hid_ioc(KIOC_OP_STATUS, 0u, &msg);
		if (status < 0 || !(status & KIOC_STATUS_HID_PENDING)) {
			hid_state.backoff = hid_state.penalty = 0;
			return 0;
		}
		return !hid_state.penalty && !hid_state.uncertain &&
			!(input_mouse_owner && hid_state.level >= IOC_HID_SERVICE_LEVEL);
	}
	switch (r->op) {
	case KHID_OP_READ_TEXT:
		return hid_driver_read(r);
	case KHID_OP_POLL:
		return (int16_t)hid_poll(&hid_state);
	case KHID_OP_GETC:
		return (int16_t)hid_getc(&hid_state);
	case KHID_OP_TYPE:
		return hid_driver_type(r);
	case KHID_OP_READY: {
		struct kos_ipc_msg msg;

		return hid_ioc(KIOC_OP_READY, 0u, &msg);
	}
	default:
		return (int16_t)-KOS_EINVAL;
	}
}

/* Reads in a row without motion, wheel or button, up to the limit. */
#define MOUSE_STILL_READS 25u
static uint8_t mouse_still;

/**
 * KMOUSE_OP_READ: copy the 9-byte report to an OUT buffer of at least
 * KMOUSE_REPORT_LEN bytes. An all-zero report answers 0 when the IOC handle is
 * absent, the penalty is active, the transport failed or the controller lacks
 * the command; a transport failure grows the mouse backoff, a reply clears it.
 * A reply with another type/status/length is EIO. The report is copied from
 * the IOC driver's staged reply before another exchange; controller motion is
 * consumed once, never retried.
 */
static int16_t hid_mouse_read(struct kos_request *r)
{
	struct kos_ipc_msg msg;
	const uint8_t *report = hid_mouse_none;
	const struct kioc_frame *reply;
	int16_t copied;
	uint8_t backoff, released = 0;
	uint8_t level;

	if (input_mouse_owner && r->caller + 1u != input_mouse_owner)
		return -KOS_EBUSY;
	if ((KOS_REQ_DIR(r) & KOS_IPC_DIR_OUT) == 0u ||
	    KOS_REQ_LENGTH(r) < KMOUSE_REPORT_LEN) {
		return (int16_t)-KOS_EINVAL;
	}
	if (hid_state.ioc_handle == 0u) {
		goto copy;
	}
	if (hid_state.mouse_penalty != 0u) {
		--hid_state.mouse_penalty;
		goto copy;
	}
	level = hid_level();
	if (level >= IOC_HID_SERVICE_LEVEL) {
		report = hid_service(KHID_RING_SIZE, 1u);
		if (report) {
			released = report[9];
			hid_state.mouse_penalty = hid_state.mouse_backoff = 0;
			goto copy;
		}
		report = hid_mouse_none;
	} else if (level && level < 75u) goto copy;
	if (!level || level >= IOC_HID_SERVICE_LEVEL ||
	    hid_ioc(KIOC_OP_COMMAND, IOC_CMD_HID_MOUSE, &msg) != 0) {
		/*
		 * A dead link must not cost a full IOC timeout on every read: the next reads
		 * answer zeros without a command.
		 */
		backoff = hid_state.mouse_backoff;
		if (backoff == 0u) {
			backoff = KHID_STUCK_PENALTY;
		} else if (backoff < KHID_STUCK_PENALTY_MAX) {
			backoff = (uint8_t)(backoff << 1);
		}
		hid_state.mouse_backoff = backoff;
		hid_state.mouse_penalty = backoff;
		goto copy;
	}
	hid_state.mouse_penalty = 0u;
	hid_state.mouse_backoff = 0u;
	/*
	 * Reply BC = type | status << 8. A controller without the command: no
	 * mouse.
	 */
	if ((uint8_t)msg.reply_bc != IOC_RSP_UNKNOWN_CMD) {
		reply = (const struct kioc_frame *)msg.reply_de;
		if (msg.reply_bc != IOC_RSP_HID_MOUSE ||
		    reply->length != IOC_HID_MOUSE_LEN) {
			return (int16_t)-KOS_EIO;
		}
		/*
		 * The DATA of the reply frame the IOC driver staged in the shared driver
		 * state.
		 */
		report = reply->data;
		/* Byte 0 only says that there is a mouse. */
		for (level = 1u; level < KMOUSE_REPORT_LEN; ++level) {
			if (report[level]) {
				mouse_still = 0u;
				break;
			}
		}
		if (mouse_still < MOUSE_STILL_READS) {
			++mouse_still;
			input_legacy = INPUT_LEGACY_FAST;
		} else {
			input_legacy = INPUT_LEGACY_SLOW;
		}
	}
copy:
	copied = kos_copy_out(r->token, 0u, report, KMOUSE_REPORT_LEN);
	if (copied < 0) return copied;
	return r->op == KMOUSE_OP_READ_EDGES ? released : 0;
}

/**
 * Both public reads use the same validated report. The private service
 * operation admits only the detached nucleus and never performs a take.
 */
int16_t hid_mouse_dispatch(struct kos_request *r)
{
	if (r->op == KMOUSE_OP_SERVICE && r->caller == KOS_IPC_CALLER_PROVIDER) {
		uint8_t level = hid_level();
		if (!level) return -KOS_EIO;
		if (level < IOC_HID_SERVICE_LEVEL) return 1;
		if (!hid_service(0, 0)) return -KOS_EIO;
		/* A high line with no source is not a valid keyboard hint.
		 * Reconcile under the shared short retry instead of spinning. */
		if (!r->de && !hid_state.pending) return -KOS_EAGAIN;
		return 0;
	}
	if (r->op == KMOUSE_OP_READ || r->op == KMOUSE_OP_READ_EDGES) {
		return hid_mouse_read(r);
	}
	return (int16_t)-KOS_EINVAL;
}

/**
 * Copy the required dependency and clear ring/backoff state.
 * Missing dependency returns 1. The link is not tested: a controller that is
 * late must not cost the keyboard and mouse. No IRQ/allocation.
 */
uint8_t hid_driver_init(const struct driver_boot *boot)
{
	uint8_t handle;

	hid_state.level = hid_state.pending = hid_state.uncertain = 0;
	hid_state.head = 0u;
	hid_state.tail = 0u;
	hid_state.count = 0u;
	hid_state.failed = 0;
	hid_state.penalty = 0u;
	hid_state.backoff = 0u;
	hid_state.mouse_penalty = 0u;
	hid_state.mouse_backoff = 0u;

	/*
	 * The one dependency (the IOC transport, manifest position 0): the host
	 * resolved it to the endpoint number; the driver never looks a peer up at run
	 * time. The manifest declares it required, so the packer refused a build
	 * without it; a zero here is a malformed bundle and fails the init (the
	 * loader fails the boot, 5.3).
	 */
	input_keyboard = &hid_state;
	handle = boot->deps[HID_DEP_IOC];
	hid_state.ioc_handle = handle;
	return handle == 0u;
}
