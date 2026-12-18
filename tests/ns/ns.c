/* KonaOS namespace acceptance client (test artifact).
 *
 * The EXE primary the namespace-selftest image boots.  The namespace
 * system calls (bind, unbind, ns_enum, chdir, getcwd, notify, exec) go
 * through the SDK; every channel call goes through the RST 20h vector exec
 * installed in this program's page zero (tests/ns/nscall.asm), and the
 * lines below go straight to SIO B.
 *
 * The checks cover:
 *
 *   * the standard handles: two channels in the startup block, valid and
 *     distinct; a call on one reaches admission and is refused ENODEV
 *     because the console endpoint has no channel-call row;
 *   * `bind` on the host-built table reports the protocol type the table
 *     declares, grouping entries refuse with KOS_EISDIR, and a call
 *     reaches the publishing endpoint with the bound object and the
 *     caller's own identity;
 *   * the channel matrix: released, stale, rebound, out-of-range and
 *     exclusive handles, all 24 rows in use (KOS_EMFILE), an exclusive
 *     bind refused by the full table before any ACQUIRE or RELEASE, and
 *     the RELEASE the endpoint receives when an exclusive channel or the
 *     last channel naming an object goes;
 *   * the exclusivity rule: only another exclusive holder refuses an
 *     exclusive bind; ordinary binds coexist with the holder both ways;
 *   * NOTIFY subscribes the bound object at its endpoint, unbinding the
 *     channel unsubscribes it, and a handle that is not a live channel of
 *     the caller is refused;
 *   * a /system FILE channel reads, seeks and reports metadata, refuses
 *     a write with KOS_EROFS, and reads 0 bytes at end of file;
 *   * NS_OP: STAT on /, /system and a /system file, KOS_EROFS for the
 *     mutating operations on /system, KOS_ENODEV for /fs without a
 *     filesystem, KOS_ENOTSUP under /dev, KOS_ENOENT elsewhere;
 *   * `ns_enum` pages `/`, `/dev`, `/dev/input` and `/system`;
 *   * `chdir`/`getcwd` traverse the namespace through provider validation;
 *   * a child started with SYS_EXEC from /system gets its own standard
 *     channels and the parent's CWD, cannot use the suspended parent's
 *     channel, and its exit releases its own channels; the child
 *     subscribes an object the parent also has bound, and its exit
 *     unsubscribes it at the publisher, so the parent can subscribe it;
 *   * the last thing before the verdict is a channel call into the
 *     synthetic publisher's CODE group, so the launcher this program
 *     returns to must have put its own CODE pair back.
 */

#include "kos.h"
#include "kos/event.h"
#include "kos/object.h"
#include "kos/protocol.h"

#include "ns_test.h"
#include "ns_client.h"

#define NS_ROWS 24u

/* The NS_OP argument block: the 16 bytes this program's layout leaves
 * free below its SDK data (LOWBASE=0x0110), inside the argument window. */
#define NS_BLOCK ((unsigned char *)0x0100)

/* Four entries per page: 112 bytes of caller buffer. */
#define NS_ENUM_PAGE 4u

/* /system/drivers.man holds one 24-byte record per resident driver. */
#define NS_MAN_RECORD 24u

static struct ns_msg msg;
static struct kos_ns_entry entries[NS_ENUM_PAGE];
static unsigned char file_data[32];
static unsigned char seek_request[5];
static struct kfs_stat stat_record;
static unsigned int checks;
static unsigned int failures;
static unsigned char own_pid;

static void check(const char *label, int ok)
{
	++checks;
	if (!ok) {
		++failures;
		ns_puts("ns: FAIL ");
		ns_puts(label);
		ns_puts("\r\n");
	}
}

/* Never called: NOTIFY needs a handler, and the publisher sends no events. */
static void ns_handler(unsigned int count, unsigned int missed)
{
	(void)count;
	(void)missed;
}

/* The publisher's counters. */
struct ns_state {
	unsigned char acquires, releases, subscribes, last;
};

static int ns_state(unsigned char handle, struct ns_state *out)
{
	int result = ns_simple(handle, NS_OP_STATE, 0u);

	out->acquires = (unsigned char)ns_last.reply_de;
	out->releases = (unsigned char)(ns_last.reply_de >> 8);
	out->last = (unsigned char)ns_last.reply_bc;
	out->subscribes = (unsigned char)(ns_last.reply_bc >> 8);
	return result;
}

/* The publisher's unsubscribe count. */
static unsigned char ns_unsubscribes(unsigned char handle)
{
	return (unsigned char)ns_simple(handle, NS_OP_EVENTS, 0u);
}

static int ns_bind(const char *path, unsigned int flags)
{
	unsigned char type = 0u;

	return bind(path, flags, &type);
}

/* --- the standard handles ---------------------------------------------- */

static void test_standard(void)
{
	unsigned char out = *NS_STARTUP_STDOUT;
	unsigned char in = *NS_STARTUP_STDIN;

	check("std-stdout-valid", NS_HANDLE_OK(out));
	check("std-stdin-valid", NS_HANDLE_OK(in));
	check("std-distinct", out != in);
	/* A live channel of this process: admission finds the console
	 * endpoint, which has no channel-call row. */
	check("std-stdout-enodev", ns_simple(out, 0u, 0u) == -KOS_ENODEV);
	check("std-stdin-enodev", ns_simple(in, 0u, 0u) == -KOS_ENODEV);
	ns_puts("ns: standard handles ");
	ns_hex(out);
	ns_puts(" ");
	ns_hex(in);
	ns_puts("\r\n");
}

/* --- the /dev publications ----------------------------------------------- */

static void test_devices(void)
{
	unsigned char type = 0u;
	int console;
	int keyboard;
	int video;
	int serial;
	int result;

	console = bind("/dev/console", 0u, &type);
	check("bind-dev-console", NS_HANDLE_OK(console) && type == KOS_TYPE_CONSOLE);
	ns_line("ns: /dev/console -> ", type);

	keyboard = bind("/dev/input/keyboard", 0u, &type);
	check("bind-dev-input", NS_HANDLE_OK(keyboard) && type == KOS_TYPE_INPUT);
	ns_line("ns: /dev/input/keyboard -> ", type);

	video = bind("/dev/video", 0u, &type);
	check("bind-dev-video", NS_HANDLE_OK(video) && type == KOS_TYPE_VIDEO);
	ns_line("ns: /dev/video -> ", type);

	/* The call reaches the publisher with the bound object and this
	 * process as the caller. */
	result = ns_simple((unsigned char)video, NS_OP_WHOAMI, 0u);
	check("call-video-whoami", result == (int)NS_MAGIC);
	check("call-video-object", (ns_last.reply_de >> 8) == NS_OBJECT_VIDEO);
	own_pid = (unsigned char)ns_last.reply_de;
	check("call-caller-pid", own_pid < 0x80u);
	ns_puts("ns: call /dev/video whoami -> ");
	ns_hex((unsigned int)result);
	ns_line(" object ", (int)(ns_last.reply_de >> 8));
	result = ns_simple((unsigned char)keyboard, NS_OP_WHOAMI, 0u);
	check("call-keyboard-object", result == (int)NS_MAGIC &&
	      (ns_last.reply_de >> 8) == NS_OBJECT_KEYBOARD);

	result = ns_simple((unsigned char)video, NS_OP_PING, 0x1234u);
	check("call-ping", result == (int)NS_MAGIC && ns_last.reply_de == 0x1234u);
	ns_puts("ns: call ping -> ");
	ns_hex((unsigned int)result);
	ns_puts(" ");
	ns_hex(ns_last.reply_de);
	ns_puts("\r\n");
	check("call-unknown-op", ns_simple((unsigned char)video, 9u, 0u) == -KOS_EINVAL);

	serial = bind("/dev/serial/0", 0u, &type);
	check("bind-dev-serial", NS_HANDLE_OK(serial) && type == KOS_TYPE_SERIAL);
	ns_line("ns: /dev/serial/0 -> ", type);
	/* A frame-ABI driver has no channel-call row. */
	check("call-serial-enodev", ns_simple((unsigned char)serial, 0u, 0u) == -KOS_ENODEV);

	/* Grouping entries are namespace metadata, not objects. */
	check("bind-container", ns_bind("/dev", 0u) == -KOS_EISDIR);
	check("bind-container-input", ns_bind("/dev/input", 0u) == -KOS_EISDIR);
	check("bind-unknown-device", ns_bind("/dev/nosuch", 0u) == -KOS_ENOENT);
	check("bind-unknown-file", ns_bind("/system/nosuch.exe", KFS_O_READ) == -KOS_ENOENT);
	/* This build serves no /fs provider: it refuses the name cleanly. */
	check("bind-fs-enodev", ns_bind("/fs/data", 0u) == -KOS_ENODEV);
	check("bind-root-name", ns_bind("/drivers.man", KFS_O_READ) == -KOS_ENOENT);

	check("unbind-console", unbind((unsigned char)console) == 0);
	check("unbind-keyboard", unbind((unsigned char)keyboard) == 0);
	check("unbind-video", unbind((unsigned char)video) == 0);
	check("unbind-serial", unbind((unsigned char)serial) == 0);
}

/* --- the channel matrix --------------------------------------------------- */

static void test_matrix(void)
{
	unsigned char handles[NS_ROWS];
	unsigned int count = 0u;
	unsigned int index;
	int result;
	int video;
	int rebound;
	unsigned char old;

	/* Out of range: tag 00h is never issued, rows 24-31 do not exist. */
	check("call-zero", ns_simple(0u, NS_OP_WHOAMI, 0u) == -KOS_EINVAL);
	check("call-row-31", ns_simple(0x3Fu, NS_OP_WHOAMI, 0u) == -KOS_EINVAL);
	check("call-row-24", ns_simple(0x38u, NS_OP_WHOAMI, 0u) == -KOS_EINVAL);
	check("unbind-zero", unbind(0u) == -KOS_EINVAL);

	/* Released: the row is free (owner FFh), its tag kept. */
	video = ns_bind("/dev/video", 0u);
	check("released-bind", NS_HANDLE_OK(video));
	check("released-unbind", unbind((unsigned char)video) == 0);
	check("released-call", ns_simple((unsigned char)video, NS_OP_WHOAMI, 0u) == -KOS_EINVAL);
	check("released-unbind-again", unbind((unsigned char)video) == -KOS_EINVAL);

	/* Every row: the two standard channels plus 22 binds, then EMFILE. */
	for (index = 0u; index < NS_ROWS; ++index) {
		result = ns_bind("/dev/input/keyboard", 0u);
		if (result < 0) {
			break;
		}
		handles[count++] = (unsigned char)result;
	}
	check("table-fills", count == NS_ROWS - 2u);
	check("table-emfile", result == -KOS_EMFILE);
	/* A full table refuses an exclusive bind before the device hears of
	 * it: no ACQUIRE, no RELEASE. */
	{
		struct ns_state before;
		struct ns_state after;

		ns_state(handles[0], &before);
		check("full-exclusive-emfile",
		      ns_bind("/dev/video", KOS_BIND_EXCLUSIVE) == -KOS_EMFILE);
		ns_state(handles[0], &after);
		check("full-exclusive-no-acquire", after.acquires == before.acquires);
		check("full-exclusive-no-release", after.releases == before.releases);
	}
	ns_puts("ns: channels ");
	ns_dec((int)count);
	ns_line(" bound, refuse ", result);

	/* Stale and rebound: free one row; the next bind can only take it,
	 * with the next generation. */
	old = handles[5];
	check("stale-unbind", unbind(old) == 0);
	rebound = ns_bind("/dev/input/keyboard", 0u);
	check("rebound-row", NS_HANDLE_OK(rebound) &&
	      NS_HANDLE_ROW(rebound) == NS_HANDLE_ROW(old) && (unsigned char)rebound != old);
	check("stale-call", ns_simple(old, NS_OP_WHOAMI, 0u) == -KOS_EINVAL);
	check("stale-unbind-again", unbind(old) == -KOS_EINVAL);
	check("rebound-call", ns_simple((unsigned char)rebound, NS_OP_WHOAMI, 0u) == (int)NS_MAGIC &&
	      (ns_last.reply_de >> 8) == NS_OBJECT_KEYBOARD);
	handles[5] = (unsigned char)rebound;
	ns_puts("ns: stale ");
	ns_hex(old);
	ns_puts(" rebound ");
	ns_hex((unsigned int)rebound);
	ns_puts("\r\n");
	for (index = 0u; index < count; ++index) {
		check("table-release", unbind(handles[index]) == 0);
	}
	result = ns_bind("/dev/input/keyboard", 0u);
	check("table-reuse", NS_HANDLE_OK(result) && unbind((unsigned char)result) == 0);
}

/* --- release, exclusive and NOTIFY -------------------------------------- */

static void test_lifecycle(void)
{
	struct ns_state before;
	struct ns_state after;
	int probe;
	int first;
	int second;
	int exclusive;
	int result;

	/* The probe names the keyboard object; video rows come and go. */
	probe = ns_bind("/dev/input/keyboard", 0u);
	check("life-probe", NS_HANDLE_OK(probe));
	ns_state((unsigned char)probe, &before);

	/* RELEASE only when the last channel naming the object goes. */
	first = ns_bind("/dev/video", 0u);
	second = ns_bind("/dev/video", 0u);
	check("shared-binds", NS_HANDLE_OK(first) && NS_HANDLE_OK(second));
	check("shared-unbind-first", unbind((unsigned char)first) == 0);
	ns_state((unsigned char)probe, &after);
	check("shared-no-release", after.releases == before.releases);
	check("shared-unbind-last", unbind((unsigned char)second) == 0);
	ns_state((unsigned char)probe, &after);
	check("shared-release-last", after.releases == (unsigned char)(before.releases + 1u));

	/* Exclusive: ACQUIRE at bind; only another exclusive bind is refused
	 * while it is held; ordinary binds coexist with the holder. */
	ns_state((unsigned char)probe, &before);
	exclusive = ns_bind("/dev/video", KOS_BIND_EXCLUSIVE);
	check("exclusive-bind", NS_HANDLE_OK(exclusive));
	ns_state((unsigned char)probe, &after);
	check("exclusive-acquire", after.acquires == (unsigned char)(before.acquires + 1u));
	check("exclusive-blocks-exclusive", ns_bind("/dev/video", KOS_BIND_EXCLUSIVE) == -KOS_EBUSY);
	second = ns_bind("/dev/video", 0u);
	check("exclusive-allows-shared", NS_HANDLE_OK(second));
	check("exclusive-call", ns_simple((unsigned char)exclusive, NS_OP_WHOAMI, 0u) == (int)NS_MAGIC);
	/* The holder goes: its hold is released though a shared row remains. */
	check("exclusive-unbind", unbind((unsigned char)exclusive) == 0);
	ns_state((unsigned char)probe, &after);
	check("exclusive-release", after.releases == (unsigned char)(before.releases + 1u));
	check("shared-after-holder-unbind", unbind((unsigned char)second) == 0);
	ns_state((unsigned char)probe, &after);
	check("shared-after-holder-release", after.releases == (unsigned char)(before.releases + 2u));
	/* An ordinary channel (the probe) does not block an exclusive bind;
	 * the holder's release does not wait for the probe. */
	first = ns_bind("/dev/input/keyboard", KOS_BIND_EXCLUSIVE);
	check("shared-allows-exclusive", NS_HANDLE_OK(first));
	check("shared-allows-exclusive-unbind", unbind((unsigned char)first) == 0);
	ns_state((unsigned char)probe, &after);
	check("shared-allows-exclusive-release",
	      after.acquires == (unsigned char)(before.acquires + 2u) &&
	      after.releases == (unsigned char)(before.releases + 3u));
	result = ns_bind("/dev/video", 0u);
	check("exclusive-freed", NS_HANDLE_OK(result) && unbind((unsigned char)result) == 0);
	ns_puts("ns: exclusive ");
	ns_hex((unsigned int)exclusive);
	ns_line(" acquires ", after.acquires);

	/* NOTIFY: the channel's object is subscribed at its endpoint. */
	ns_state((unsigned char)probe, &before);
	first = ns_bind("/dev/video", 0u);
	result = notify(first, ns_handler);
	check("notify", result == 0);
	ns_state((unsigned char)probe, &after);
	check("notify-subscribe", after.subscribes == (unsigned char)(before.subscribes + 1u) &&
	      after.last == NS_OBJECT_VIDEO);
	ns_puts("ns: notify -> ");
	ns_dec(result);
	ns_line(" object ", after.last);
	before.last = ns_unsubscribes((unsigned char)probe);
	check("notify-unbind", unbind((unsigned char)first) == 0);
	check("notify-unbind-unsubscribes",
	      ns_unsubscribes((unsigned char)probe) == (unsigned char)(before.last + 1u));
	check("notify-released", notify(first, ns_handler) == -KOS_EINVAL);
	check("notify-zero", notify(0, ns_handler) == -KOS_EINVAL);
	check("notify-std-enodev", notify(*NS_STARTUP_STDOUT, ns_handler) == -KOS_ENODEV);
	check("life-probe-unbind", unbind((unsigned char)probe) == 0);
}

/* --- the /system FILE endpoint ------------------------------------------- */

static int file_read(unsigned char handle, unsigned int length)
{
	msg.op = KFILE_OP_READ;
	msg.de = 0u;
	msg.hl = 0u;
	msg.buffer = (unsigned int)file_data;
	msg.word = NS_WORD(NS_DIR_OUT, length);
	return ns_call(handle, &msg);
}

static int file_seek(unsigned char handle, unsigned char whence, unsigned int offset)
{
	seek_request[0] = whence;
	seek_request[1] = (unsigned char)offset;
	seek_request[2] = (unsigned char)(offset >> 8);
	seek_request[3] = 0u;
	seek_request[4] = 0u;
	msg.op = KFILE_OP_SEEK;
	msg.buffer = (unsigned int)seek_request;
	msg.word = NS_WORD(NS_DIR_IN, sizeof(seek_request));
	return ns_call(handle, &msg);
}

static void test_file(void)
{
	unsigned char type = 0u;
	int handle;
	int result;

	handle = bind("/system/drivers.man", KFS_O_READ, &type);
	check("file-bind", NS_HANDLE_OK(handle) && type == KOS_TYPE_FILE);
	if (!NS_HANDLE_OK(handle)) {
		return;
	}
	/* The boot manifest lists the drivers in load order: SIO first. */
	result = file_read((unsigned char)handle, NS_MAN_RECORD);
	check("file-read", result == NS_MAN_RECORD);
	check("file-record", strncmp((const char *)file_data, "sio.mod", 8u) == 0);
	ns_puts("ns: file read ");
	ns_dec(result);
	ns_puts(", first ");
	ns_puts((const char *)file_data);
	ns_puts("\r\n");

	msg.op = KFILE_OP_META;
	msg.buffer = (unsigned int)&stat_record;
	msg.word = NS_WORD(NS_DIR_OUT, sizeof(stat_record));
	result = ns_call((unsigned char)handle, &msg);
	check("file-meta", result == 0 && stat_record.type == KFS_TYPE_FILE &&
	      stat_record.size == NS_MAN_RECORD * 3u);

	result = file_seek((unsigned char)handle, KFS_SEEK_END, 0u);
	check("file-seek-end", result == 0);
	check("file-size", msg.reply_de == NS_MAN_RECORD * 3u && msg.reply_bc == 0u);
	ns_line("ns: file size ", (int)msg.reply_de);
	check("file-read-eof", file_read((unsigned char)handle, 8u) == 0);

	check("file-seek-set", file_seek((unsigned char)handle, KFS_SEEK_SET, 8u) == 0 &&
	      msg.reply_de == 8u);
	result = file_read((unsigned char)handle, 8u);
	check("file-read-after-seek", result == 8);
	check("file-seek-bad", file_seek((unsigned char)handle, 7u, 0u) == -KOS_EINVAL);
	/* A read needs an OUT buffer. */
	msg.op = KFILE_OP_READ;
	msg.word = NS_WORD(NS_DIR_IN, 8u);
	check("file-read-direction", ns_call((unsigned char)handle, &msg) == -KOS_EINVAL);

	/* ROMFS is read-only; OPEN and RELEASE are the nucleus's. */
	check("file-write-erofs", ns_simple((unsigned char)handle, KFILE_OP_WRITE, 0u) == -KOS_EROFS);
	check("file-sync", ns_simple((unsigned char)handle, KFILE_OP_SYNC, 0u) == 0);
	check("file-release-refused", ns_simple((unsigned char)handle, KOS_OP_RELEASE, 0u) == -KOS_EINVAL);
	check("file-bind-write", ns_bind("/system/drivers.man", KFS_O_WRITE) == -KOS_EROFS);
	check("file-unbind", unbind((unsigned char)handle) == 0);
	check("file-unbound", file_read((unsigned char)handle, 8u) == -KOS_EINVAL);
}

/* --- NS_OP ------------------------------------------------------------------ */

static unsigned int ns_length(const char *path)
{
	unsigned int n = 0u;

	while (path[n] != '\0') {
		++n;
	}
	return n;
}

static int ns_op(unsigned char op, const char *path, const char *path2)
{
	struct kos_ns_op_args *args = (struct kos_ns_op_args *)NS_BLOCK;

	args->op = op;
	args->reserved = 0u;
	args->path = (unsigned int)path;
	args->length = ns_length(path);
	if (op == KFS_OP_STAT) {
		args->path2 = (unsigned int)&stat_record;
		args->length2 = 0u;
	} else {
		args->path2 = (unsigned int)path2;
		args->length2 = path2 == (const char *)0 ? 0u : ns_length(path2);
	}
	return ns_syscall(KOS_SYSCALL_NS_OP, NS_BLOCK);
}

static void test_ns_op(void)
{
	int result;

	result = ns_op(KFS_OP_STAT, "/system/ns.exe", (const char *)0);
	check("stat-file", result == 0 && stat_record.type == KFS_TYPE_FILE &&
	      stat_record.size != 0u);
	ns_puts("ns: stat /system/ns.exe -> ");
	ns_dec(result);
	ns_line(" type ", stat_record.type);
	check("stat-system", ns_op(KFS_OP_STAT, "/system", (const char *)0) == 0 &&
	      stat_record.type == KFS_TYPE_DIR);
	check("stat-root", ns_op(KFS_OP_STAT, "/", (const char *)0) == 0 &&
	      stat_record.type == KFS_TYPE_DIR);
	check("stat-absent", ns_op(KFS_OP_STAT, "/system/nosuch", (const char *)0) == -KOS_ENOENT);
	check("mkdir-system", ns_op(KFS_OP_MKDIR, "/system/new", (const char *)0) == -KOS_EROFS);
	check("rmdir-system", ns_op(KFS_OP_RMDIR, "/system", (const char *)0) == -KOS_EROFS);
	check("unlink-system", ns_op(KFS_OP_UNLINK, "/system/ns.exe", (const char *)0) == -KOS_EROFS);
	check("rename-system", ns_op(KFS_OP_RENAME, "/system/ns.exe", "/system/x.exe") == -KOS_EROFS);
	check("mkdir-fs", ns_op(KFS_OP_MKDIR, "/fs/new", (const char *)0) == -KOS_ENODEV);
	check("stat-dev", ns_op(KFS_OP_STAT, "/dev/video", (const char *)0) == -KOS_ENOTSUP);
	check("mkdir-root", ns_op(KFS_OP_MKDIR, "/new", (const char *)0) == -KOS_ENOENT);
	check("ns-op-bad", ns_op(KFS_OP_OPEN, "/system", (const char *)0) == -KOS_EINVAL);
	check("ns-op-relative", ns_op(KFS_OP_STAT, "system/ns.exe", (const char *)0) == 0 &&
	      stat_record.type == KFS_TYPE_FILE);
}

/* --- enumeration ---------------------------------------------------------- */

static void enum_page(const char *path, unsigned int *pages)
{
	unsigned int cookie = 0u;
	unsigned int seen = 0u;
	int result;

	for (;;) {
		result = list(path, &cookie, entries, 1u);
		check("enum-page-call", result >= 0);
		if (result <= 0) {
			break;
		}
		++seen;
		++*pages;
		ns_puts("ns: ");
		ns_puts(path);
		ns_puts(" entry ");
		ns_puts(entries[0].name);
		ns_puts(" type ");
		ns_dec(entries[0].type);
		ns_puts((entries[0].flags & KOS_NS_ENTRY_CONTAINER) ? " container\r\n" : "\r\n");
		if (seen > 32u) {
			break;
		}
	}
}

static void test_enum(void)
{
	unsigned int cookie = 0u;
	unsigned int pages = 0u;
	unsigned int count = 0u;
	unsigned int index;
	int result;

	result = list("/", &cookie, entries, NS_ENUM_PAGE);
	check("enum-root", result == 3);
	for (index = 0u; index < 3u && (int)index < result; ++index) {
		check("enum-root-container", (entries[index].flags & KOS_NS_ENTRY_CONTAINER) != 0u);
	}
	check("enum-root-cookie", cookie == 3u);
	result = list("/", &cookie, entries, NS_ENUM_PAGE);
	check("enum-root-end", result == 0 && cookie == 3u);

	enum_page("/dev", &pages);
	check("enum-dev-pages", pages == 4u);

	cookie = 0u;
	result = list("/dev/input", &cookie, entries, NS_ENUM_PAGE);
	check("enum-input", result == 1 && strcmp(entries[0].name, "keyboard") == 0 &&
	      entries[0].type == KOS_TYPE_INPUT);
	cookie = 0u;
	for (;;) {
		result = list("/system", &cookie, entries, NS_ENUM_PAGE);
		check("enum-system-page", result >= 0);
		for (index = 0u; (int)index < result; ++index) {
			ns_puts("ns: /system entry ");
			ns_puts(entries[index].name);
			ns_puts("\r\n");
		}
		if (result <= 0) {
			break;
		}
		count += (unsigned int)result;
	}
	check("enum-system-count", count == 7u);
	ns_line("ns: /system entries ", (int)count);
	check("enum-unknown", list("/dev/nosuch", &cookie, entries, NS_ENUM_PAGE) == -KOS_ENOENT);
	check("enum-bad-page", list("/", &cookie, entries, 0u) == -KOS_EINVAL);
}

/* --- CWD traversal ---------------------------------------------------------- */

static void test_cwd(void)
{
	char cwd[16];
	unsigned char type = 0u;
	int result;
	int handle;

	result = getcwd(cwd, sizeof(cwd));
	check("cwd-initial", result == 1 && cwd[0] == '/' && cwd[1] == '\0');
	check("chdir-system", chdir("/system") == 0);
	result = getcwd(cwd, sizeof(cwd));
	check("cwd-system", result == 7 && strcmp(cwd, "/system") == 0);
	ns_puts("ns: cwd ");
	ns_puts(cwd);
	ns_puts("\r\n");

	/* A relative path resolves against the stored CWD. */
	handle = bind("drivers.man", KFS_O_READ, &type);
	check("cwd-relative-bind", NS_HANDLE_OK(handle) && type == KOS_TYPE_FILE);
	if (NS_HANDLE_OK(handle)) {
		check("cwd-relative-unbind", unbind((unsigned char)handle) == 0);
	}
	check("chdir-parent", chdir("..") == 0);
	result = getcwd(cwd, sizeof(cwd));
	check("cwd-root", result == 1 && cwd[0] == '/' && cwd[1] == '\0');
	check("chdir-dev-input", chdir("/dev/input") == 0);
	result = getcwd(cwd, sizeof(cwd));
	check("cwd-dev-input", result == 10 && strcmp(cwd, "/dev/input") == 0);
	check("chdir-object-refused", chdir("/dev/console") == -KOS_ENOTDIR);
	check("chdir-absent", chdir("/dev/nosuch") == -KOS_ENOENT);
	check("chdir-no-provider", chdir("/fs") == -KOS_ENODEV);
	result = getcwd(cwd, sizeof(cwd));
	check("cwd-survives-refusal", result == 10 && strcmp(cwd, "/dev/input") == 0);
	check("chdir-dev", chdir("..") == 0);
	result = getcwd(cwd, sizeof(cwd));
	check("cwd-dev", result == 4 && strcmp(cwd, "/dev") == 0);
	ns_puts("ns: cwd ");
	ns_puts(cwd);
	ns_puts("\r\n");
}

/* --- the child ---------------------------------------------------------------- */

#define NS_CHILD "/system/nschild.exe"

static char *ns_put_dec(char *out, unsigned int value)
{
	char digits[5];
	unsigned char n = 0u;

	do {
		digits[n++] = (char)('0' + value % 10u);
		value /= 10u;
	} while (value != 0u);
	while (n != 0u) {
		*out++ = digits[--n];
	}
	return out;
}

static void test_child(void)
{
	struct ns_state before;
	struct ns_state after;
	unsigned char unsubscribes;
	char args[24];
	char cwd[16];
	char *at;
	int keyboard;
	int video;
	int result;

	/* The child gets a live channel of this (then suspended) process,
	 * this process's stdout tag and this process's pid.  This process
	 * also names the video object the child will subscribe. */
	keyboard = ns_bind("/dev/input/keyboard", 0u);
	check("child-probe", NS_HANDLE_OK(keyboard));
	video = ns_bind("/dev/video", 0u);
	check("child-shared-video", NS_HANDLE_OK(video));
	ns_state((unsigned char)keyboard, &before);
	unsubscribes = ns_unsubscribes((unsigned char)keyboard);
	at = ns_put_dec(args, (unsigned int)keyboard);
	*at++ = ' ';
	at = ns_put_dec(at, *NS_STARTUP_STDOUT);
	*at++ = ' ';
	at = ns_put_dec(at, own_pid);
	*at = '\0';

	result = run(NS_CHILD, args);
	check("child-status", result == 0);
	ns_puts("ns: exec ");
	ns_puts(NS_CHILD);
	ns_line(" -> ", result);

	/* The child's refused attempts left this channel alone.  Its exit
	 * released its video channel without a RELEASE (this process still
	 * names the object) and unsubscribed what it subscribed. */
	check("child-parent-channel", ns_simple((unsigned char)keyboard, NS_OP_WHOAMI, 0u) == (int)NS_MAGIC);
	ns_state((unsigned char)keyboard, &after);
	check("child-exit-no-release", after.releases == before.releases);
	check("child-subscribed", after.subscribes == (unsigned char)(before.subscribes + 1u));
	result = (int)(unsigned char)(ns_unsubscribes((unsigned char)keyboard) - unsubscribes);
	check("child-exit-unsubscribes", result == 1);
	ns_puts("ns: child exit releases ");
	ns_dec((int)(unsigned char)(after.releases - before.releases));
	ns_line(" unsubscribes ", result);

	/* The publisher holds no stale subscription: this process can
	 * subscribe the object, and its own unbind then releases it. */
	result = notify(video, ns_handler);
	check("child-parent-notify", result == 0);
	ns_line("ns: notify after child -> ", result);
	check("child-video-unbind", unbind((unsigned char)video) == 0);
	ns_state((unsigned char)keyboard, &after);
	check("child-video-release", after.releases == (unsigned char)(before.releases + 1u));

	result = getcwd(cwd, sizeof(cwd));
	check("cwd-after-child", result == 4 && strcmp(cwd, "/dev") == 0);
	check("child-probe-unbind", unbind((unsigned char)keyboard) == 0);
}

int main(int argc, char **argv)
{
	int last;
	int video;

	(void)argc;
	(void)argv;

	ns_puts("ns: probe\r\n");
	test_standard();
	test_devices();
	test_matrix();
	test_lifecycle();
	test_file();
	test_ns_op();
	test_enum();
	test_cwd();
	test_child();

	/* The last call: the publisher's CODE pair is what this program
	 * leaves mapped for the launcher it returns to. */
	video = ns_bind("/dev/video", 0u);
	last = ns_simple((unsigned char)video, NS_OP_WHOAMI, 0u);
	check("last-call", last == (int)NS_MAGIC);

	ns_puts("ns: ");
	ns_dec((int)(checks - failures));
	ns_puts("/");
	ns_dec((int)checks);
	ns_puts(" checks\r\n");
	ns_puts(failures == 0u ? "ns selftest: OK\r\n" : "ns selftest: FAIL\r\n");
	return (int)(failures != 0u);
}
