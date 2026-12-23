/* Mapped provider contract checks. The same image runs at three depths. */
#include "kos.h"
#include "kos/event.h"
#include "kos/kvideo.h"
#include "kos/protocol.h"

#define MARK(name) __asm__("_" #name " == .\n nop")
#define TEST(x) do { if (!(x)) fail(__LINE__); } while (0)
#define TYPE(h) channel_control(h, KOS_CHANNEL_TYPE)
#define GUARD(h) channel_control(h, KOS_VIDEO_GUARD)
#define YIELD(h) channel_control(h, KOS_VIDEO_YIELD)
#define VIDEO "/dev/video"
#define SERIAL "/dev/serial/0"
#define SELF "/fs/custody.exe"
#define STDOUT (*(volatile unsigned char *)KOS_STARTUP_STDOUT)
#define STDIN (*(volatile unsigned char *)KOS_STARTUP_STDIN)
#define RESCUE ((0xffu << KSIO_RESCUE_SHIFT) | KSIO_RESCUE_HELD | KSIO_RESCUE_OWNER | KSIO_RESCUE_TEE | 2u)

unsigned int failure;
unsigned char devices[4], foreign;
struct kos_invitation invite;
static char tail[KOS_STARTUP_TAIL_MAX + 2];

static void fail(unsigned int line)
{
	failure = line;
	MARK(failed);
	exit(100);
}

static int message(unsigned char tag, unsigned char op, unsigned int word)
{
	struct kos_msg m;
	m.op = op;
	m.de = word;
	m.hl = 0;
	m.buffer = 0;
	m.word = 0;
	return kos_call(tag, &m);
}

static int direct(unsigned char tag)
{
	struct kvideo_direct_info record;
	struct kos_msg m;
	m.op = KVIDEO_OP_DIRECT_INFO;
	m.de = m.hl = 0;
	m.buffer = &record;
	m.word = KOS_IPC_BUF_WORD(KOS_IPC_DIR_OUT, sizeof(record));
	return kos_call(tag, &m);
}

static volatile unsigned int frames;
__sfr __at 0xa1 command;

static void event(unsigned int n, unsigned int missed)
{
	frames += n;
	(void)missed;
}

static void empty_out(void)
{
	unsigned char i;
	for (i = 0; i < KOS_EXEC_BYTES; ++i)
		TEST(!((volatile unsigned char *)KOS_EXEC_OUT)[i]);
}

static void child(char mode, const char *arg)
{
	struct kos_invitation again;
	int guard, draw;

	empty_out();
	MARK(child_ready);
	if (mode == 'n') {
		TEST(!kos_exec_take(&invite));
		TEST(!STDOUT && TYPE(STDIN) == KOS_TYPE_INPUT);
		return;
	}
	if (mode == 'm') {
		TEST(!kos_exec_take(&invite));
		TEST(TYPE(STDOUT) == KOS_TYPE_SERIAL && TYPE(STDIN) == KOS_TYPE_INPUT);
		return;
	}
	TEST(kos_exec_take(&invite) == KOS_INVITATION_VERSION);
	TEST(!kos_exec_take(&again));
	TEST(TYPE(STDOUT) == invite.output && TYPE(STDIN) == invite.input);
	TEST(invite.session == 0xb6ae && !invite.reserved);
	TEST(invite.publisher_page && invite.publisher_pid);
	TEST(invite.sequence == (mode == 'g' ? 0x1235 : 0x1234));
	TEST(message(STDOUT, KVIDEO_OP_EPOCH, 0) == invite.epoch);
	TEST(TYPE(foreign) < 0 && GUARD(foreign) < 0 && YIELD(foreign) < 0);
	guard = GUARD(STDOUT);
	TEST(guard > 0);
	draw = bind(VIDEO, KOS_BIND_EXCLUSIVE, 0);
	TEST(draw > 0 && !YIELD(draw));
	if (mode == 'c') {
		TEST(strlen(arg) == KOS_STARTUP_TAIL_MAX && arg[122] == 'x');
		again = invite;
		++again.sequence;
		TEST(kos_exec_launch(SELF, "g", &again) == 37);
		empty_out();
		TEST(invite.sequence == 0x1234);
		MARK(nested_return);
	}
	TEST(!unbind(guard));
}

static void launch(unsigned char video)
{
	struct kos_info_record info;
	int draw, guard;
	unsigned int i;

	TEST(getinfo(&info) == KOS_GETINFO_SIZE);
	invite.version = KOS_INVITATION_VERSION;
	invite.publisher_pid = info.pid;
	invite.publisher_page = info.page0;
	invite.session = 0xb6ae;
	invite.sequence = 0x1234;
	invite.input = KOS_TYPE_INPUT;
	invite.output = KOS_TYPE_VIDEO;
	guard = GUARD(video);
	TEST(guard > 0);
	draw = bind(VIDEO, KOS_BIND_EXCLUSIVE, 0);
	TEST(draw > 0);
	invite.epoch = message(draw, KVIDEO_OP_EPOCH, 0);
	MARK(before_yield);
	TEST(!YIELD(draw));
	MARK(gap);
	TEST(message(video, KVIDEO_OP_RESET, 0) < 0);
	TEST(message(video, KVIDEO_OP_SEND, KVIDEO_RESET) < 0);
	TEST(message(video, 2u, 'Z') < 0);
	TEST(kos_exec_launch("/fs/missing.exe", 0, &invite) < 0);
	empty_out();
	for (i = 0; i <= KOS_STARTUP_TAIL_MAX; ++i) tail[i] = 'x';
	tail[0] = 'c';
	TEST(kos_exec_launch(SELF, tail, &invite) == -KOS_EINVAL);
	empty_out();
	tail[KOS_STARTUP_TAIL_MAX] = 0;
	TEST(kos_exec_launch(SELF, tail, &invite) == 37);
	empty_out();
	TEST(invite.sequence == 0x1234);
	MARK(returned);
	draw = bind(VIDEO, KOS_BIND_EXCLUSIVE, 0);
	TEST(draw > 0 && message(draw, KVIDEO_OP_EPOCH, 0) == invite.epoch);
	TEST(!YIELD(draw));
	TEST(!unbind(guard));
	/* The shell retains the outer guard across this launch. */
	TEST(message(video, KVIDEO_OP_EPOCH, 0) == invite.epoch);
}

int main(int argc, char **argv)
{
	int v, s, g, d, i, x, epoch, h;
	unsigned char old, m;
	TEST(argc == 1);
	m = argv[0][0];
	if (m == 'c' || m == 'g' || m == 'n' || m == 'm') {
		child(m, argv[0]);
		return 37;
	}
	empty_out();
	TEST(kos_exec_take(&invite) == KOS_INVITATION_VERSION);
	TEST(invite.publisher_pid == 0 && invite.publisher_page && invite.sequence);
	TEST(TYPE(STDIN) == invite.input && TYPE(STDOUT) == invite.output);
	TEST(!kos_exec_take(&invite));
	devices[0] = bind("/dev/input/keyboard", 0, 0);
	devices[1] = v = bind(VIDEO, 0, 0);
	devices[2] = s = bind(SERIAL, 0, 0);
	devices[3] = bind(SELF, KFS_O_READ, 0);
	MARK(inject);
	TEST(TYPE(v) == KOS_TYPE_VIDEO && TYPE(s) == KOS_TYPE_SERIAL);
	TEST(TYPE(devices[0]) == KOS_TYPE_INPUT && TYPE(devices[3]) == KOS_TYPE_FILE);
	TEST(TYPE(0) < 0 && TYPE(foreign) < 0);
	TEST(GUARD(s) < 0 && GUARD(devices[3]) < 0);
	TEST(TYPE(STDOUT) == ((m == 'i' || m == 's' || m == 't') ? KOS_TYPE_VIDEO : KOS_TYPE_SERIAL));
	TEST(TYPE(STDIN) == ((m == 'i' || m == 's' || m == 't' || m == 'r') ? KOS_TYPE_INPUT : KOS_TYPE_SERIAL));
	MARK(queried);
	TEST(!unbind(devices[3]) && TYPE(devices[3]) < 0);
	if (m == 'r') {
		TEST(run(SELF, "m") == 37);
		old = STDOUT;
		TEST(!unbind(old) && !STDOUT);
		for (i = 0; i < 200; ++i) {
			g = GUARD(v);
			TEST(g > 0);
			if (g == old) break;
			TEST(!unbind(g));
		}
		TEST(i < 200 && !STDOUT && TYPE(g) < 0);
		MARK(reused);
		TEST(run(SELF, "n") == 37);
	} else if (m == 's') {
		h = bind(SERIAL, KOS_BIND_EXCLUSIVE, 0);
		TEST(h > 0);
		MARK(held);
		TEST(!message(s, KSIO_OP_RESCUE_SET, RESCUE));
		TEST(message(h, KSIO_OP_RESCUE_SET, 3) == -KOS_EINVAL);
		TEST(message(h, KSIO_OP_RESCUE_SET, 0x2000) == -KOS_EINVAL);
		TEST(message(s, KSIO_OP_RESCUE_GET, 0) == RESCUE);
		TEST(message(s, KOS_OP_RELEASE, 1) < 0);
		TEST(message(s, KSIO_OP_GETC, 0) == -KOS_EAGAIN);
		TEST(!message(s, KSIO_OP_POLL, 0) && !message(s, KSIO_OP_PUTC, 'Z'));
		MARK(held_done);
		TEST(!unbind(h) && message(s, KSIO_OP_RESCUE_GET, 0) == RESCUE);
	} else if (m == 'i') {
		launch(v);
	} else {
		epoch = message(v, KVIDEO_OP_EPOCH, 0);
		TEST(epoch >= 0 && message(v, KOS_OP_ACQUIRE, 0) < 0);
		g = m == 'a' ? GUARD(v) : 0;
		d = bind(VIDEO, KOS_BIND_EXCLUSIVE, 0);
		TEST(d > 0 && TYPE(d) == KOS_TYPE_VIDEO && GUARD(d) < 0);
		TEST(!direct(d) && direct(v) == -KOS_EBUSY);
		TEST(notify(v, event) == -KOS_EBUSY);
		TEST(bind(VIDEO, KOS_BIND_EXCLUSIVE, 0) == -KOS_EBUSY);
		if (!g) {
			TEST(YIELD(d) == -KOS_EINVAL && TYPE(d) == KOS_TYPE_VIDEO);
			if (m == 't') {
				for (i = 0; (x = bind(VIDEO, 0, 0)) > 0; ++i) {}
				TEST(i && x == -KOS_EMFILE && GUARD(v) == -KOS_EMFILE);
				MARK(full);
				return 0;
			}
			g = GUARD(v);
		}
		TEST(g > 0 && GUARD(v) == -KOS_EBUSY && YIELD(v) < 0);
		TEST(message(g, KVIDEO_OP_EPOCH, 0) < 0 && notify(g, event) < 0);
		TEST(message(v, KOS_OP_RELEASE, 1) < 0 && message(d, KOS_OP_RELEASE, 2) < 0);
		TEST(message(d, KOS_OP_SUBSCRIBE, 1) < 0 && message(v, KVIDEO_OP_RESET, 0) < 0);
		MARK(drawing);
		if (m == 'a' || m == 'b' || m == 'u' || m == 'p' || m == 'o' || m == 'w') {
			if (m == 'w') {
				/* A direct holder may drive IE0 without subscribing. */
				command = 0;
				command = 0x8fu;
			} else TEST(!notify(d, event));
			__asm__("di");
			command = 0x60u;
			command = 0x81u;
			__asm__("ei");
			if (m == 'w') {
				volatile unsigned int delay;
				for (delay = 0; delay < 5000u; ++delay) {}
				TEST(!frames);
			} else while (!frames) {}
			if (m == 'p') TEST(!notify(d, 0));
			MARK(frame_live);
			if (m == 'a' || m == 'b') return 0;
		}
		if (m == 'u' || m == 'p') {
			TEST(YIELD(d) == KOS_YIELD_LOST && TYPE(d) < 0);
			TEST(message(v, KVIDEO_OP_EPOCH, 0) == epoch + 1);
			x = bind(VIDEO, KOS_BIND_EXCLUSIVE, 0);
			TEST(x > 0 && !unbind(x));
		} else if (m == 'o' || m == 'w') {
			TEST(!unbind(d) && message(v, KVIDEO_OP_EPOCH, 0) == epoch + 1);
		} else if (m == 'e' || m == 'q' || m == 'z') {
			if (m == 'q') TEST(YIELD(d) == KOS_YIELD_LOST);
			else if (m == 'z') TEST(!YIELD(d));
			else TEST(!unbind(d));
			TEST(TYPE(d) < 0 && !unbind(g));
			TEST(message(v, KVIDEO_OP_EPOCH, 0) == -KOS_EIO);
			TEST(bind(VIDEO, KOS_BIND_EXCLUSIVE, 0) == -KOS_EIO);
			MARK(quarantined);
		} else {
			TEST(!YIELD(d) && TYPE(d) < 0 && YIELD(0) < 0);
			MARK(abandoned);
		}
	}
	MARK(done);
	return 0;
}
