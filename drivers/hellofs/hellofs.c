/*
 * A small read-only file provider for /fs: the example of chapter 14 of the
 * KonaOS Alteration Guide. Two files, whose text is in the driver. It takes
 * the place of iocfat in the image of systems/hellofs.json.
 */

#include "driver.h"
#include "kos/errno.h"
#include "kos/fs.h"
#include "kos/object.h"
#include "kos/protocol.h"

/** How many files can be open at once, for all programs together. */
#define HELLOFS_OPEN 4u
#define HELLOFS_FILES 2u

static const char hello_text[] = "Hello from a driver.\r\n";
static const char about_text[] =
	"These files are constants of drivers/hellofs/hellofs.c.\r\n"
	"There is no card behind them.\r\n";

static const char * const file_name[HELLOFS_FILES] = {
	"HELLO.TXT", "ABOUT.TXT"
};
static const char * const file_text[HELLOFS_FILES] = {
	hello_text, about_text
};
static const uint16_t file_size[HELLOFS_FILES] = {
	sizeof(hello_text) - 1u, sizeof(about_text) - 1u
};

/** One open file. `file` counts from 1, so 0 is a free row. */
struct hello_open {
	uint8_t file;
	uint32_t position;
};

/** The rows are zero at the start: driver variables are cleared. */
static struct hello_open hello_open_files[HELLOFS_OPEN];

static uint8_t upper(uint8_t c)
{
	return c >= 'a' && c <= 'z' ? (uint8_t)(c - 32u) : c;
}

/** The number of the file that path names, from 1, or 0. */
static uint8_t hello_find(const char *path)
{
	uint8_t file, i;

	for (file = 0u; file < HELLOFS_FILES; ++file) {
		const char *name = file_name[file];

		for (i = 0u; name[i] != '\0' &&
			     upper((uint8_t)path[i + 1u]) == (uint8_t)name[i];
		     ++i) {
		}
		if (name[i] == '\0' && path[i + 1u] == '\0') {
			return (uint8_t)(file + 1u);
		}
	}
	return 0u;
}

/** Copy the 16 bytes about a file, or about the root when file is 0. */
static int16_t hello_stat(struct kos_request *r, uint8_t file)
{
	struct kfs_stat st;
	int16_t result;

	st.type = file != 0u ? KFS_TYPE_FILE : KFS_TYPE_DIR;
	st.attributes = KFS_ATTR_READONLY;
	st.reserved = 0u;
	st.size = file != 0u ? file_size[file - 1u] : 0u;
	st.ctime = KFS_TIME_UNKNOWN;
	st.mtime = KFS_TIME_UNKNOWN;
	result = kos_copy_out(r->token, 0u, &st, sizeof(st));
	return result < 0 ? result : 0;
}

/** KFS_OP_OPEN: refuse what we cannot do, then find a row, then the file. */
static int16_t hello_open(const char *path, uint16_t flags)
{
	uint8_t object, file;

	if ((flags & (uint16_t)~(uint16_t)KFS_O_READ) != 0u) {
		return (int16_t)-KOS_EROFS;
	}
	if (path[1] == '\0') {
		return (int16_t)-KOS_EISDIR;
	}
	for (object = 0u; object < HELLOFS_OPEN; ++object) {
		if (hello_open_files[object].file == 0u) {
			break;
		}
	}
	if (object == HELLOFS_OPEN) {
		return (int16_t)-KOS_EMFILE;
	}
	file = hello_find(path);
	if (file == 0u) {
		return (int16_t)-KOS_ENOENT;
	}
	hello_open_files[object].file = file;
	hello_open_files[object].position = 0u;
	return (int16_t)object;
}

/** KFILE_OP_READ: 0 means the end of the file and nothing else. */
static int16_t hello_read(struct hello_open *open, struct kos_request *r)
{
	uint16_t size = file_size[open->file - 1u];
	uint16_t length = KOS_REQ_LENGTH(r);
	uint16_t left, at;
	int16_t result;

	if ((KOS_REQ_DIR(r) & KOS_IPC_DIR_OUT) == 0u) {
		return (int16_t)-KOS_EINVAL;
	}
	if (open->position >= size) {
		return 0;
	}
	at = (uint16_t)open->position;
	left = size - at;
	if (length > left) {
		length = left;
	}
	result = kos_copy_out(r->token, 0u, file_text[open->file - 1u] + at,
			      length);
	if (result < 0) {
		return result;
	}
	open->position += length;
	return (int16_t)length;
}

/** KFILE_OP_SEEK: one byte says from where, four are a signed offset. */
static int16_t hello_seek(struct hello_open *open, struct kos_request *r)
{
	uint8_t from[5];
	int32_t target;
	int16_t result = kos_copy_in(r->token, 0u, from, sizeof(from));

	if (result < 0) {
		return result;
	}
	target = (int32_t)((uint32_t)from[1] | ((uint32_t)from[2] << 8) |
			   ((uint32_t)from[3] << 16) |
			   ((uint32_t)from[4] << 24));
	if (from[0] == KFS_SEEK_CUR) {
		target += (int32_t)open->position;
	} else if (from[0] == KFS_SEEK_END) {
		target += (int32_t)file_size[open->file - 1u];
	} else if (from[0] != KFS_SEEK_SET) {
		return (int16_t)-KOS_EINVAL;
	}
	if (target < 0) {
		return (int16_t)-KOS_EINVAL;
	}
	open->position = (uint32_t)target;
	r->reply_de = (uint16_t)open->position;
	r->reply_bc = (uint16_t)(open->position >> 16);
	return 0;
}

/**
 * KFS_OP_ENUM: whole entries only. The cookie is the number of the next
 * file, so the same cookie always gives the same place.
 */
static int16_t hello_enum(struct kos_request *r)
{
	struct kos_ns_entry entry;
	uint16_t length = KOS_REQ_LENGTH(r);
	uint16_t done = 0u;
	uint16_t file = r->de;
	int16_t count = 0;
	int16_t result;
	uint8_t i;

	if (((const char *)r->hl)[1] != '\0') {
		return (int16_t)(hello_find((const char *)r->hl) != 0u
					 ? -KOS_ENOTDIR : -KOS_ENOENT);
	}
	while (file < HELLOFS_FILES &&
	       (uint16_t)(length - done) >= sizeof(entry)) {
		const char *name = file_name[file];

		entry.type = KOS_TYPE_FILE;
		entry.flags = 0u;
		entry.reserved = 0u;
		for (i = 0u; i < KOS_NS_NAME_MAX; ++i) {
			entry.name[i] = *name;
			if (*name != '\0') {
				++name;
				entry.name_length = (uint8_t)(i + 2u);
			}
		}
		result = kos_copy_out(r->token, done, &entry, sizeof(entry));
		if (result < 0) {
			return result;
		}
		done += sizeof(entry);
		++count;
		++file;
	}
	r->reply_de = file;
	return count;
}

/** The operations on names and the release. Only the kernel sends them. */
static int16_t hello_name_op(struct kos_request *r)
{
	const char *path = (const char *)r->hl;
	uint8_t file;

	if (r->caller != KOS_IPC_CALLER_PROVIDER) {
		return (int16_t)-KOS_EINVAL;
	}
	if (r->op == KOS_OP_RELEASE) {
		if (r->de == 0u && r->object < HELLOFS_OPEN) {
			hello_open_files[r->object].file = 0u;
		}
		return 0;
	}
	if (r->op == KFS_OP_OPEN) {
		return hello_open(path, r->de);
	}
	if (r->op == KFS_OP_ENUM) {
		return hello_enum(r);
	}
	if (r->op == KFS_OP_STAT) {
		file = hello_find(path);
		if (file == 0u && path[1] != '\0') {
			return (int16_t)-KOS_ENOENT;
		}
		return hello_stat(r, file);
	}
	if (r->op >= KFS_OP_MKDIR && r->op <= KFS_OP_RENAME) {
		return (int16_t)-KOS_EROFS;
	}
	return (int16_t)-KOS_EINVAL;
}

/** Channel-call handler for both protocols, FS and FILE. */
int16_t hellofs_dispatch(struct kos_request *r)
{
	struct hello_open *open;

	if (r->op >= KFS_OP_MKDIR) {
		return hello_name_op(r);
	}
	if (r->object >= HELLOFS_OPEN ||
	    hello_open_files[r->object].file == 0u) {
		return (int16_t)-KOS_EINVAL;
	}
	open = &hello_open_files[r->object];
	if (r->op == KFILE_OP_READ) {
		return hello_read(open, r);
	}
	if (r->op == KFILE_OP_SEEK) {
		return hello_seek(open, r);
	}
	if (r->op == KFILE_OP_META) {
		return hello_stat(r, open->file);
	}
	if (r->op == KFILE_OP_SYNC) {
		return 0;
	}
	if (r->op == KFILE_OP_WRITE || r->op == KFILE_OP_TRUNCATE) {
		return (int16_t)-KOS_EROFS;
	}
	return (int16_t)-KOS_EINVAL;
}
