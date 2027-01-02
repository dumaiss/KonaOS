/** What kind of program a file is. KView only starts it. */
#include "files.h"
#include "kos/app.h"

/** Flags in the header of an EXE, see docs/exe-format.md. */
#define FLAGS 6u
#define TEXT 1u
#define WINDOWS_TOO 2u
#define SCREEN 4u

/**
 * An APP can name its type. Otherwise the header tells. Without the mark
 * TEXT the program needs the whole display, whatever its type: it draws
 * pictures, or comes from an SDK that does not know the menu bar.
 */
int look(const char *path, struct kv_start_as *as)
{
	static struct app_extent image;
	char head[FLAGS + 1u];
	uint8_t flags;
	int file, n = -1;

	memset(&image, 0, sizeof image);
	if ((path[strlen(path) - 3] | 32) == 'a') {
		n = app_resolve_desktop(path, &image);
		if (n) return n;
	}
	as->base = image.base;
	as->length = image.length;
	if (image.type == APP_KVIEW) as->how = KV_AS_BESIDE;
	else if (image.type == APP_NULL) as->how = KV_AS_HIDDEN;
	else if (image.type == APP_EXCLUSIVE) as->how = KV_AS_ALONE;
	else {
		file = open(path, 0);
		if (file < 0) return file;
		n = seek(file, image.base, 0) < 0 ? -1 : read(file, head, sizeof head);
		(void)close(file);
		if (n != sizeof head || memcmp(head, "KEX", 3)) return -KOS_EINVAL;
		flags = head[FLAGS];
		if (flags & WINDOWS_TOO) as->how = KV_AS_BESIDE;
		else if (!(flags & TEXT)) as->how = KV_AS_WHOLE;
		else as->how = image.type == APP_TUI || (!image.type && (flags & SCREEN)) ?
			       KV_AS_SCREEN : KV_AS_COMMAND;
	}
	return 0;
}
