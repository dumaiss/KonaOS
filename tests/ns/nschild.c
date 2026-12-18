/* KonaOS namespace acceptance: the nested-exec child (test artifact).
 *
 * SYS_EXEC loads it from /system/nschild.exe while the parent is suspended
 * holding channels.  Its arguments are a live channel of the parent, the
 * parent's stdout handle and the parent's pid.  It checks that:
 *
 *   * it starts with its own two standard channels in the startup block,
 *     not the parent's, naming the same console object (a call reaches
 *     admission and is refused ENODEV like the parent's);
 *   * it starts in the parent's CWD and its own `chdir` moves only its own;
 *   * the parent's channel is foreign here: call, unbind and NOTIFY on it
 *     are KOS_EINVAL while the parent is suspended;
 *   * its own bind reaches the publisher with its own pid as the caller.
 *
 * It exits holding a subscribed /dev/video channel on an object the
 * parent also has bound: the exit sweep must release the channel and
 * unsubscribe it at the publisher, which the parent reads back.
 */

#include "kos.h"
#include "kos/event.h"
#include "kos/protocol.h"

#include "ns_test.h"
#include "ns_client.h"

static void ns_handler(unsigned int count, unsigned int missed)
{
	(void)count;
	(void)missed;
}

static unsigned int ns_number(const char *text)
{
	unsigned int value = 0u;

	while (*text >= '0' && *text <= '9') {
		value = value * 10u + (unsigned int)(*text++ - '0');
	}
	return value;
}

static int fail(const char *what)
{
	ns_puts("nschild: FAIL ");
	ns_puts(what);
	ns_puts("\r\n");
	return 1;
}

int main(int argc, char **argv)
{
	char cwd[16];
	unsigned char foreign;
	unsigned char parent_stdout;
	unsigned char parent_pid;
	unsigned char out = *NS_STARTUP_STDOUT;
	unsigned char in = *NS_STARTUP_STDIN;
	unsigned char type = 0u;
	int video;
	int result;

	ns_puts("nschild: start\r\n");
	/* The tail words, without a program name. */
	if (argc != 3) {
		return fail("args");
	}
	foreign = (unsigned char)ns_number(argv[0]);
	parent_stdout = (unsigned char)ns_number(argv[1]);
	parent_pid = (unsigned char)ns_number(argv[2]);

	/* Its own standard channels, on the same console object. */
	if (!NS_HANDLE_OK(out) || !NS_HANDLE_OK(in) || out == in || out == parent_stdout) {
		return fail("standard handles");
	}
	if (ns_simple(out, 0u, 0u) != -KOS_ENODEV) {
		return fail("stdout call");
	}
	ns_puts("nschild: standard handles ");
	ns_hex(out);
	ns_puts(" ");
	ns_hex(in);
	ns_puts("\r\n");

	/* The parent's CWD; its own chdir. */
	result = getcwd(cwd, sizeof(cwd));
	if (result != 4 || strcmp(cwd, "/dev") != 0) {
		return fail("cwd");
	}
	ns_puts("nschild: cwd /dev\r\n");
	if (chdir("/system") != 0 || getcwd(cwd, sizeof(cwd)) != 7 ||
	    strcmp(cwd, "/system") != 0) {
		return fail("chdir");
	}
	ns_puts("nschild: cwd /system\r\n");

	/* The suspended parent's channel is not this process's. */
	if (ns_simple(foreign, NS_OP_WHOAMI, 0u) != -KOS_EINVAL) {
		return fail("foreign call");
	}
	if (unbind(foreign) != -KOS_EINVAL) {
		return fail("foreign unbind");
	}
	if (notify(foreign, ns_handler) != -KOS_EINVAL) {
		return fail("foreign notify");
	}
	ns_puts("nschild: parent channel refused\r\n");

	/* Its own channel, with its own identity. */
	video = bind("/dev/video", 0u, &type);
	if (!NS_HANDLE_OK(video) || type != KOS_TYPE_VIDEO) {
		return fail("bind");
	}
	if (ns_simple((unsigned char)video, NS_OP_WHOAMI, 0u) != (int)NS_MAGIC ||
	    (ns_last.reply_de >> 8) != NS_OBJECT_VIDEO ||
	    (unsigned char)ns_last.reply_de == parent_pid) {
		return fail("own call");
	}
	ns_puts("nschild: /dev/video caller ");
	ns_dec((int)(unsigned char)ns_last.reply_de);
	ns_puts("\r\n");
	if (notify(video, ns_handler) != 0) {
		return fail("notify");
	}
	/* Unbinding stdin is allowed: standard channels are ordinary ones. */
	if (unbind(in) != 0) {
		return fail("unbind stdin");
	}
	ns_puts("nschild: OK\r\n");
	return 0;
}
