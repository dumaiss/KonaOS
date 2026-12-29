/* KonaOS namespace acceptance: the nested-exec child (test artifact).
 *
 * SYS_EXEC loads it from /system/nschild.exe while the parent is suspended
 * holding channels.  Its arguments are a live channel of the parent, the
 * parent's stdout handle and the parent's pid.  It checks that:
 *
 *   * it starts with its own two standard channels in the startup block,
 *     local to the child, naming the same serial object as the parent;
 *   * it starts in the parent's CWD and its own `chdir` moves only its own;
 *   * the parent's channel is foreign here: call, unbind and NOTIFY on it
 *     are KOS_EINVAL while the parent is suspended;
 *   * its own bind reaches the publisher with its own pid as the caller.
 *
 * It exits holding a subscribed /dev/video channel on an object the
 * parent also has bound: the exit sweep must release the channel and
 * unsubscribe it at the publisher, which the parent reads back.
 *
 * Two one-word modes serve the parent's /fs release loops: "fs" binds
 * /fs/NS.DAT, reads it and exits without unbinding (the exit sweep must
 * close the IOC-FAT instance); "exec" exits at once (run from /fs, the
 * loader must close the program's own instance).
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

	if (argc == 1 && strcmp(argv[0], "exec") == 0) {
		return 0;
	}
	if (argc == 1 && strcmp(argv[0], "fs") == 0) {
		struct ns_msg read;
		unsigned char data[4];

		video = bind("/fs/NS.DAT", KFS_O_READ, &type);
		if (!NS_HANDLE_OK(video)) {
			return fail("fs bind");
		}
		read.op = KFILE_OP_READ;
		read.de = 0u;
		read.hl = 0u;
		read.buffer = (unsigned int)data;
		read.word = NS_WORD(NS_DIR_OUT, sizeof(data));
		if (ns_call((unsigned char)video, &read) != (int)sizeof(data)) {
			return fail("fs read");
		}
		return 0; /* leaked: the exit sweep closes it */
	}
	ns_puts("nschild: start\r\n");
	/* The tail words, without a program name. */
	if (argc != 3) {
		return fail("args");
	}
	foreign = (unsigned char)ns_number(argv[0]);
	parent_stdout = (unsigned char)ns_number(argv[1]);
	parent_pid = (unsigned char)ns_number(argv[2]);

	/* First child and parent both received the first local stdout tag.
	 * The later PID and foreign-channel checks distinguish their custody. */
	if (!NS_HANDLE_OK(out) || !NS_HANDLE_OK(in) || out == in || out != parent_stdout) {
		return fail("standard handles");
	}
	if (ns_simple(out, KSIO_OP_RESCUE_GET, 0u) != 0 ||
	    ns_simple(in, KSIO_OP_RESCUE_GET, 0u) != 0) {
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
