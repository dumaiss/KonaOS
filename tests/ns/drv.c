/* KonaOS driver handler acceptance client (test artifact).
 *
 * The EXE primary the driver-selftest image (systems/drv.json) boots.  It
 * binds each converted driver the simulator hosts and issues its
 * operations as raw RST 20h channel calls (tests/ns/nscall.asm), so the
 * register forms of abi/kos/protocol.h are exercised without the SDK's
 * channel wrappers.  Every call checks the result in HL, the reply words
 * where the protocol defines them, and that carry is clear (a carried
 * refusal is structural: the call never reached the handler).
 *
 *   * JOY (/dev/input/joy/0): READ of both pads returns the latch bytes the
 *     replay sets in reply E, a pad above 1 is -KOS_EINVAL, INFO returns
 *     the pad count and both ports in reply DE and BC;
 *   * timer (/dev/timer): NOW twice (reply DE:BC, not decreasing), INFO
 *     through an OUT buffer, EVENT with its period split across DE (low)
 *     and HL (high): refused without a subscription, armed by DE = 0 and
 *     HL = 1, busy while armed, stopped by 0;
 *   * sound (/dev/sound): INFO through an OUT buffer, WRITE of two
 *     {target, value} pairs from an IN buffer, an odd length refused,
 *     RESET, and an exclusive bind whose ACQUIRE and RELEASE (DE = 1) each
 *     reset the card (the replay checks the port writes);
 *   * HID (/dev/input/keyboard, /dev/input/mouse): READY, READ_TEXT of the
 *     bytes the replay queued at the IOC peer, GETC on an empty ring, and a
 *     mouse READ whose report HID reads from IOC's staged reply frame;
 *   * V9958 (/dev/video): INFO, PUTC, WRITE, POINTER (in and out of range),
 *     DIRECT_INFO refused to an ordinary handle, then an exclusive bind:
 *     DIRECT_INFO served, POINTER busy, SUBSCRIBE through NOTIFY, and the
 *     unbind's RELEASE (DE = 1) ending the hold.
 */

#include "kos.h"
#include "kos/event.h"
#include "kos/object.h"
#include "kos/protocol.h"
#include "kos/console_render.h"
#include "kos/kvideo.h"

#include "ns_client.h"

static struct ns_msg msg;
static unsigned char data[32];
static unsigned int checks;
static unsigned int failures;

/** Count one check; print the label of a failed one. */
static void check(const char *label, int ok)
{
	++checks;
	if (!ok) {
		++failures;
		ns_puts("drv: FAIL ");
		ns_puts(label);
		ns_puts("\r\n");
	}
}

/** Never called: the subscriptions exist only to be accepted. */
static void drv_handler(unsigned int count, unsigned int missed)
{
	(void)count;
	(void)missed;
}

/** One call: op, DE, HL and an optional buffer (data) with its word. */
static int drv_call(unsigned char handle, unsigned char op, unsigned int de,
		    unsigned int hl, unsigned int word)
{
	msg.op = op;
	msg.pad = 0u;
	msg.de = de;
	msg.hl = hl;
	msg.buffer = word != 0u ? (unsigned int)data : 0u;
	msg.word = word;
	msg.reply_de = 0u;
	msg.reply_bc = 0u;
	return ns_call(handle, &msg);
}

/** Check that the last call reached its handler (no carry) and answered want. */
static int answered(int result, int want)
{
	return ns_after_carry == 0u && result == want;
}

/** Bind path with flags; the handle when the reported type is want, else -1. */
static int drv_bind(const char *path, unsigned int flags, unsigned char want)
{
	unsigned char type = 0u;
	int handle = bind(path, flags, &type);

	return NS_HANDLE_OK(handle) && type == want ? handle : -1;
}

/** Zero the client buffer before an OUT call. */
static void drv_clear(void)
{
	unsigned char index;

	for (index = 0u; index < sizeof(data); ++index) {
		data[index] = 0u;
	}
}

/* --- JOY ---------------------------------------------------------------- */

/** JOY: READ of both pads and an out-of-range pad, INFO, an unknown op. */
static void test_joy(void)
{
	int handle = drv_bind("/dev/input/joy/0", 0u, KOS_TYPE_JOY);
	unsigned int pad0;
	unsigned int pad1;
	int result;

	check("joy-bind", handle > 0);
	if (handle <= 0) {
		return;
	}
	result = drv_call((unsigned char)handle, KJOY_OP_READ, 0u, 0u, 0u);
	pad0 = msg.reply_de;
	check("joy-read-0", answered(result, 0));
	result = drv_call((unsigned char)handle, KJOY_OP_READ, 1u, 0u, 0u);
	pad1 = msg.reply_de;
	check("joy-read-1", answered(result, 0));
	check("joy-read-2", answered(drv_call((unsigned char)handle, KJOY_OP_READ, 2u, 0u, 0u),
				     -KOS_EINVAL));
	result = drv_call((unsigned char)handle, KJOY_OP_INFO, 0u, 0u, 0u);
	check("joy-info", answered(result, 0) && msg.reply_de == 0xFC02u &&
		  msg.reply_bc == 0x00FFu);
	ns_puts("drv: joy ");
	ns_hex(pad0);
	ns_puts(" ");
	ns_hex(pad1);
	ns_puts(" info ");
	ns_hex(msg.reply_de);
	ns_puts(" ");
	ns_hex(msg.reply_bc);
	ns_puts("\r\n");
	check("joy-bad-op", answered(drv_call((unsigned char)handle, 9u, 0u, 0u, 0u),
				     -KOS_EINVAL));
	check("joy-unbind", unbind((unsigned char)handle) == 0);
}

/* --- timer -------------------------------------------------------------- */

/** Timer: NOW, INFO, and EVENT's DE/HL period with its subscription rules. */
static void test_timer(void)
{
	int handle = drv_bind("/dev/timer", 0u, KOS_TYPE_TIMER);
	unsigned long first;
	unsigned long second;
	int result;

	check("timer-bind", handle > 0);
	if (handle <= 0) {
		return;
	}
	result = drv_call((unsigned char)handle, KTIMER_OP_NOW, 0u, 0u, 0u);
	first = (unsigned long)msg.reply_de | ((unsigned long)msg.reply_bc << 16);
	check("timer-now", answered(result, 0));
	result = drv_call((unsigned char)handle, KTIMER_OP_NOW, 0u, 0u, 0u);
	second = (unsigned long)msg.reply_de | ((unsigned long)msg.reply_bc << 16);
	check("timer-now-again", answered(result, 0) && second - first < 0x80000000ul &&
		  second != first);
	drv_clear();
	result = drv_call((unsigned char)handle, KTIMER_OP_INFO, 0u, 0u,
			  NS_WORD(NS_DIR_OUT, KTIMER_INFO_SIZE));
	check("timer-info", answered(result, 0) &&
		  data[0] == 0xE1u && data[1] == 0xF5u && data[2] == 0x05u && data[3] == 0u &&
		  data[4] == 250u && data[5] == 0u && data[6] == 0u && data[7] == 0u);
	check("timer-info-short", answered(drv_call((unsigned char)handle, KTIMER_OP_INFO, 0u, 0u,
						     NS_WORD(NS_DIR_OUT, 4u)), -KOS_EINVAL));
	/* EVENT: the period is DE (low) | HL (high) << 16. */
	check("timer-event-unsubscribed",
	      answered(drv_call((unsigned char)handle, KTIMER_OP_EVENT, 0u, 1u, 0u), -KOS_EINVAL));
	check("timer-notify", notify(handle, drv_handler) == 0);
	check("timer-event-arm-high-word",
	      answered(drv_call((unsigned char)handle, KTIMER_OP_EVENT, 0u, 1u, 0u), 0));
	check("timer-event-busy",
	      answered(drv_call((unsigned char)handle, KTIMER_OP_EVENT, 5000u, 0u, 0u), -KOS_EBUSY));
	check("timer-event-stop",
	      answered(drv_call((unsigned char)handle, KTIMER_OP_EVENT, 0u, 0u, 0u), 0));
	check("timer-event-rearm",
	      answered(drv_call((unsigned char)handle, KTIMER_OP_EVENT, 5000u, 0u, 0u), 0));
	check("timer-event-stop-again",
	      answered(drv_call((unsigned char)handle, KTIMER_OP_EVENT, 0u, 0u, 0u), 0));
	ns_puts("drv: timer info ");
	ns_hex((unsigned int)data[1] << 8 | data[0]);
	ns_puts(" ");
	ns_hex(data[4]);
	ns_puts("\r\n");
	check("timer-unbind", unbind((unsigned char)handle) == 0);
}

/* --- sound -------------------------------------------------------------- */

/** Sound: INFO, WRITE, RESET and the exclusive hold's ACQUIRE/RELEASE. */
static void test_sound(void)
{
	int handle = drv_bind("/dev/sound", 0u, KOS_TYPE_SOUND);
	int held;
	int result;

	check("sound-bind", handle > 0);
	if (handle <= 0) {
		return;
	}
	drv_clear();
	result = drv_call((unsigned char)handle, KSOUND_OP_INFO, 0u, 0u,
			  NS_WORD(NS_DIR_OUT, 24u));
	check("sound-info", answered(result, 0) && data[0] == KSOUND_INFO_VERSION &&
		  data[2] == 4u && data[3] == 0xE4u && data[4] == 0xE0u && data[7] == 0xE3u &&
		  data[8] == 0x99u && data[9] == 0x9Eu && data[10] == 0x36u && data[11] == 0u);
	ns_puts("drv: sound info ");
	ns_hex(data[2]);
	ns_puts(" ");
	ns_hex(data[3]);
	ns_puts("\r\n");
	data[0] = KSOUND_TARGET_PSG0;
	data[1] = 0x90u;
	data[2] = KSOUND_TARGET_DAC;
	data[3] = 0x55u;
	result = drv_call((unsigned char)handle, KSOUND_OP_WRITE, 0u, 0u, NS_WORD(NS_DIR_IN, 4u));
	check("sound-write", ns_after_carry == 0u && result >= 0);
	check("sound-write-odd", answered(drv_call((unsigned char)handle, KSOUND_OP_WRITE, 0u, 0u,
						    NS_WORD(NS_DIR_IN, 3u)), -KOS_EINVAL));
	check("sound-reset", answered(drv_call((unsigned char)handle, KSOUND_OP_RESET, 0u, 0u, 0u), 0));
	ns_puts("drv: sound written\r\n");
	/* The exclusive hold: ACQUIRE resets, a second one is refused at the
	 * driver, and the unbind's RELEASE (DE = 1) resets again. */
	held = drv_bind("/dev/sound", KOS_BIND_EXCLUSIVE, KOS_TYPE_SOUND);
	check("sound-exclusive", held > 0);
	check("sound-exclusive-again", bind("/dev/sound", KOS_BIND_EXCLUSIVE, (unsigned char *)data) < 0);
	if (held > 0) {
		check("sound-exclusive-unbind", unbind((unsigned char)held) == 0);
	}
	ns_puts("drv: sound released\r\n");
	check("sound-unbind", unbind((unsigned char)handle) == 0);
}

/* --- HID ---------------------------------------------------------------- */

/** HID: READY, READ_TEXT through IOC, GETC on an empty ring, mouse READ. */
static void test_hid(void)
{
	int keyboard = drv_bind("/dev/input/keyboard", 0u, KOS_TYPE_INPUT);
	int mouse = drv_bind("/dev/input/mouse", 0u, KOS_TYPE_MOUSE);
	int result;

	check("hid-bind-keyboard", keyboard > 0);
	check("hid-bind-mouse", mouse > 0);
	if (keyboard <= 0 || mouse <= 0) {
		return;
	}
	check("hid-ready", answered(drv_call((unsigned char)keyboard, KHID_OP_READY, 0u, 0u, 0u), 1));
	drv_clear();
	result = drv_call((unsigned char)keyboard, KHID_OP_READ_TEXT, 0u, 0u,
			  NS_WORD(NS_DIR_OUT, 8u));
	check("hid-read-text", answered(result, 3) && data[0] == 'k' && data[1] == 'b' &&
		  data[2] == 'd' && data[3] == 0u);
	ns_line("drv: hid text ", result);
	check("hid-getc-empty", answered(drv_call((unsigned char)keyboard, KHID_OP_GETC, 0u, 0u, 0u),
					 -KOS_EAGAIN));
	check("hid-read-no-buffer", answered(drv_call((unsigned char)keyboard, KHID_OP_READ_TEXT,
						       0u, 0u, 0u), -KOS_EINVAL));
	drv_clear();
	result = drv_call((unsigned char)mouse, KMOUSE_OP_READ, 0u, 0u,
			  NS_WORD(NS_DIR_OUT, KMOUSE_REPORT_LEN));
	/* The replay's report: flags 3, buttons 1, pressed 1, dx 5, dy -3,
	 * wheel 1. */
	check("hid-mouse", answered(result, 0) && data[0] == 3u && data[1] == 1u &&
		  data[2] == 1u && data[3] == 5u && data[4] == 0u && data[5] == 0xFDu &&
		  data[6] == 0xFFu && data[7] == 1u && data[8] == 0u);
	ns_puts("drv: hid mouse ");
	ns_hex((unsigned int)data[3] | (unsigned int)data[5] << 8);
	ns_puts("\r\n");
	check("hid-mouse-short", answered(drv_call((unsigned char)mouse, KMOUSE_OP_READ, 0u, 0u,
						    NS_WORD(NS_DIR_OUT, 8u)), -KOS_EINVAL));
	check("hid-unbind-keyboard", unbind((unsigned char)keyboard) == 0);
	check("hid-unbind-mouse", unbind((unsigned char)mouse) == 0);
}

/* --- V9958 -------------------------------------------------------------- */

/** V9958: INFO, PUTC, WRITE, POINTER, DIRECT_INFO and the exclusive hold. */
static void test_video(void)
{
	int video = drv_bind("/dev/video", 0u, KOS_TYPE_VIDEO);
	int held;
	int result;

	check("video-bind", video > 0);
	if (video <= 0) {
		return;
	}
	drv_clear();
	result = drv_call((unsigned char)video, KVIDEO_OP_INFO, 0u, 0u,
			  NS_WORD(NS_DIR_OUT, KCONSOLE_INFO_SIZE));
	check("video-info", answered(result, 0) && data[0] == 85u && data[1] == 26u &&
		  data[2] == KCONSOLE_ATTR_REVERSE && data[3] == KCONSOLE_INFO_RENDER);
	ns_puts("drv: video info ");
	ns_dec(data[0]);
	ns_puts("x");
	ns_dec(data[1]);
	ns_puts("\r\n");
	check("video-putc", answered(drv_call((unsigned char)video, KVIDEO_OP_PUTC, 'V', 0u, 0u), 0));
	data[0] = 'o';
	data[1] = 'k';
	check("video-write", answered(drv_call((unsigned char)video, KVIDEO_OP_WRITE, 0u, 0u,
						NS_WORD(NS_DIR_IN, 2u)), 2));
	/* POINTER: HL = x, DE = y. */
	check("video-pointer", answered(drv_call((unsigned char)video, KVIDEO_OP_POINTER, 20u, 10u, 0u), 0));
	check("video-pointer-x-range", answered(drv_call((unsigned char)video, KVIDEO_OP_POINTER,
							  20u, 600u, 0u), -KOS_EINVAL));
	check("video-pointer-hide", answered(drv_call((unsigned char)video, KVIDEO_OP_POINTER, 0u,
						       KVIDEO_POINTER_HIDE, 0u), 0));
	check("video-direct-unheld", answered(drv_call((unsigned char)video, KVIDEO_OP_DIRECT_INFO,
							0u, 0u, NS_WORD(NS_DIR_OUT, sizeof(struct kvideo_direct_info))), -KOS_EBUSY));
	/* The exclusive hold: ACQUIRE, the holder's record and SUBSCRIBE, then
	 * the unbind's RELEASE (DE = 1). */
	held = drv_bind("/dev/video", KOS_BIND_EXCLUSIVE, KOS_TYPE_VIDEO);
	check("video-exclusive", held > 0);
	if (held > 0) {
		drv_clear();
		result = drv_call((unsigned char)held, KVIDEO_OP_DIRECT_INFO, 0u, 0u,
				  NS_WORD(NS_DIR_OUT, sizeof(struct kvideo_direct_info)));
		check("video-direct-held", answered(result, 0) &&
			  data[0] == KVIDEO_DIRECT_INFO_VERSION && data[4] == 128u &&
			  data[6] == 0xA0u);
		check("video-pointer-held", answered(drv_call((unsigned char)video, KVIDEO_OP_POINTER,
							       20u, 10u, 0u), -KOS_EBUSY));
		check("video-notify", notify(held, drv_handler) == 0);
		check("video-unbind-held", unbind((unsigned char)held) == 0);
	}
	check("video-direct-released", answered(drv_call((unsigned char)video, KVIDEO_OP_DIRECT_INFO,
							  0u, 0u, NS_WORD(NS_DIR_OUT, sizeof(struct kvideo_direct_info))), -KOS_EBUSY));
	check("video-pointer-released", answered(drv_call((unsigned char)video, KVIDEO_OP_POINTER,
							   20u, 10u, 0u), 0));
	ns_puts("drv: video hold released\r\n");
	check("video-unbind", unbind((unsigned char)video) == 0);
}

int main(int argc, char **argv)
{
	(void)argc;
	(void)argv;

	ns_puts("drv: probe\r\n");
	test_joy();
	test_timer();
	test_sound();
	test_hid();
	test_video();

	ns_puts("drv: ");
	ns_dec((int)(checks - failures));
	ns_puts("/");
	ns_dec((int)checks);
	ns_puts(" checks\r\n");
	ns_puts(failures == 0u ? "drv selftest: OK\r\n" : "drv selftest: FAIL\r\n");
	return (int)(failures != 0u);
}
