/** What the user can do with an entry. */
#include "files.h"
#include "kos/kres.h"

/** Subtracting is much faster than a 32-bit division. */
char *decimal(char *to, uint32_t value)
{
	static const uint32_t tens[] = {1000000000, 100000000, 10000000, 1000000, 100000, 10000};
	uint16_t rest, ten;
	uint8_t i, any = 0;
	char digit;

	for (i = 0; i < sizeof tens / sizeof *tens; ++i) {
		if (!any && value < tens[i]) continue;
		for (digit = '0'; value >= tens[i]; ++digit) value -= tens[i];
		*to++ = digit;
		any = 1;
	}
	rest = (uint16_t)value;
	for (ten = 1000; ten; ten = ten == 1000 ? 100 : ten == 100 ? 10 : ten == 10 ? 1 : 0) {
		if (!any && rest < ten && ten != 1) continue;
		for (digit = '0'; rest >= ten; ++digit) rest -= ten;
		*to++ = digit;
		any = 1;
	}
	*to = 0;
	return to;
}

char *put(char *to, const char *from)
{
	while ((*to = *from++)) ++to;
	return to;
}

const char *reason(int rc)
{
	switch (rc) {
	case -KOS_ENOENT: return "It does not exist any more.";
	case -KOS_EEXIST: return "This name is already in use.";
	case -KOS_EINVAL: return "The card does not allow this name.";
	case -KOS_EROFS: return "This place is read-only.";
	case -KOS_ENOSPC: return "There is no more room.";
	case -KOS_ENOTEMPTY: return "This folder is not empty.";
	case -KOS_ENODEV: return "The card is missing.";
	case -KOS_EBUSY: return "A program is using it.";
	case DIFFERENT: return "The copy was not the same. It is gone.";
	}
	return "The card reported an error.";
}

#define WIDE 40u
void tell(const char *title, const char *path, const char *text)
{
	static char message[4 * (WIDE + 1u)];
	char *to = message;
	uint8_t n = strlen(path), k;

	/* Two lines hold the end of a path. */
	if (n > 2 * WIDE) {
		path += n - 2 * WIDE;
		n = 2 * WIDE;
	}
	while (n) {
		k = n < WIDE ? n : WIDE;
		memcpy(to, path, k);
		to += k;
		*to++ = '\n';
		path += k;
		n -= k;
	}
	(void)strlcpy(to, text, WIDE + 1u);
	(void)kv_alert(title, message, "OK", 0, 0);
}

uint8_t join(char *to, const char *folder, const char *name)
{
	uint8_t n = strlen(folder);

	if (n + 2u + strlen(name) > KOS_PATH_MAX) return 0;
	memcpy(to, folder, n);
	to[n] = '/';
	(void)put(to + n + 1, name);
	return 1;
}

/** Texts of the command at hand. They are too big for the stack. */
static struct entry e;
static char path[KOS_PATH_MAX], draft[KOS_PATH_MAX];

/** Cut the last part off a path and return it. */
static char *cut(char *from)
{
	char *slash = strrchr(from, '/');

	*slash = 0;
	return slash + 1;
}

/** Only windows on the folder where something changed need reading. */
static void changed(const char *folder, const char *select)
{
	struct window *w;

	for (w = window; w < window + WINDOWS; ++w)
		if (w->id && !compare(w->path, folder)) window_refresh(w, select);
}

/** A .TTP always wants arguments. */
static uint8_t asks(const char *name)
{
	const char *end = strrchr(name, '.');

	return end && strlen(end) == 4 && (end[1] | 32) == 't' && (end[2] | 32) == 't' &&
	       (end[3] | 32) == 'p';
}

static uint8_t starts(void)
{
	const char *end = strrchr(e.name, '.');

	if (!end || strlen(end) != 4) return 0;
	return ((end[1] | 32) == 'e' && (end[2] | 32) == 'x' && (end[3] | 32) == 'e') ||
	       ((end[1] | 32) == 'a' && (end[2] | 32) == 'p' && (end[3] | 32) == 'p') || asks(e.name);
}

static void up(struct window *w)
{
	char *name;

	if (!w->parent) return;
	(void)put(path, w->path);
	name = cut(path);
	(void)put(draft, name);
	window_go(w, path, draft);
}

/** w is null for KView, whose question is answered then. */
static void launch(struct window *w, const char *program, const char *args)
{
	struct kv_start_as as;
	int rc = look(program, &as);

	if (rc) {
		tell("Open", program, rc == KRES_E_BAD || rc == -KRES_E_BAD || rc == -KOS_EINVAL ?
		     "This is not a program." : reason(rc));
		return;
	}
	if (!w) as.how |= KV_AS_ANSWER;
	rc = kv_start_as(program, args, &as);
	if (rc == KV_NO_ROOM) tell("Open", program, "KView is still starting another one.");
	if (rc || !w) return;
	/* A program with the whole screen may change files. The next call
	 * waits until it has ended. */
	(void)kv_wait(0, 30);
	(void)kv_show(w->id);
	window_refresh(w, 0);
}

static void start(struct window *w, uint8_t ask)
{
	draft[0] = 0;
	if (ask && kv_prompt("Open with Arguments", strrchr(path, '/') + 1, draft, KOS_STARTUP_TAIL_MAX) != KV_ACCEPT)
		return;
	launch(w, path, draft);
}

void start_for(const char *program, uint8_t ask)
{
	(void)put(path, program);
	start(0, ask && asks(path));
}

/** A document goes to the program that Settings has for its ending. Without
 * one, the user can choose it here, and it is kept. */
static void document(struct window *w)
{
	static char name[KOS_SETTING_NAME_MAX + 1u], names[1024];
	struct kfs_stat info;
	const char *why = "No program opens this kind of file yet.";
	int rc;

	if (setting_opener(e.name, name)) {
		tell("Open", e.name, "Its name has no ending, so no program is known.");
		return;
	}
	rc = setting_get(name, draft, KOS_SETTING_VALUE_MAX);
	if (rc > 0) {
		draft[rc] = 0;
		rc = stat(draft, &info);
		if (!rc) {
			if (strlen(path) > KOS_STARTUP_TAIL_MAX) tell("Open", path, "This path is too long.");
			else launch(w, draft, path);
			return;
		}
		why = "The program for it is not there.";
	} else {
		(void)put(draft, "/fs");
	}
	(void)put(names, e.name);
	(void)put(names + strlen(names), "\n");
	(void)put(names + strlen(names), why);
	if (kv_alert("Open", names, "Choose...", 0, "Cancel") != KV_ACCEPT) return;
	if (kv_file(KV_FILE_OPEN, "EXE APP TTP", draft, names, sizeof names) != KV_ACCEPT) return;
	rc = strlen(draft);
	rc = rc > KOS_SETTING_VALUE_MAX ? -KOS_EINVAL : setting_set(name, draft, rc);
	if (rc) tell("Not kept", draft, rc == -KOS_EINVAL ? "This path is longer than 64 characters."
			: rc == -KOS_ENOSPC ? "There is no room for more settings."
			: "The flash did not take the change.");
	launch(w, draft, path);
}

static void rename_entry(struct window *w)
{
	int rc;

	(void)put(draft, e.name);
	if (kv_prompt("Rename", "New name", draft, 12) != KV_ACCEPT || !strcmp(draft, e.name)) return;
	if (!draft[0] || strchr(draft, '/')) rc = -KOS_EINVAL;
	else {
		static char to[KOS_PATH_MAX];
		rc = join(to, w->path, draft) ? rename(path, to) : -KOS_EINVAL;
	}
	if (rc) tell("Not renamed", path, reason(rc));
	else changed(w->path, draft);
}

static void new_folder(struct window *w)
{
	int rc;

	draft[0] = 0;
	if (kv_prompt("New Folder", "Name", draft, 12) != KV_ACCEPT) return;
	rc = !draft[0] || strchr(draft, '/') || !join(path, w->path, draft) ? -KOS_EINVAL : mkdir(path);
	if (rc) tell("No new folder", w->path, reason(rc));
	else changed(w->path, draft);
}

/** Propose the folder of another window on the card, else the same one. */
static void copy(struct window *w)
{
	struct window *k;
	const char *folder = w->path;
	char *name;
	int rc;

	for (k = window; k < window + WINDOWS; ++k)
		if (k->id && k != w && k->path[1] == 'f') folder = k->path;
	if (!join(draft, folder, e.name)) (void)put(draft, folder);
	if (kv_prompt("Copy File", "To", draft, KOS_PATH_MAX - 1) != KV_ACCEPT) return;
	rc = draft[0] == '/' ? copy_file(path, draft) : -KOS_EINVAL;
	if (rc == KV_CANCEL) return;
	if (rc) {
		tell("Not copied", draft, reason(rc));
		return;
	}
	name = cut(draft);
	changed(draft, name);
}

static void remove_entry(struct window *w)
{
	static char question[64];
	int rc;

	(void)put(question, "Delete ");
	(void)put(question + 7, e.name);
	(void)put(question + strlen(question),
		     e.flags & FOLDER ? "?\nOnly an empty folder can go." : "?");
	if (kv_alert("Delete", question, "Delete", 0, "Cancel") != KV_ACCEPT) return;
	rc = e.flags & FOLDER ? rmdir(path) : unlink(path);
	if (rc) tell("Not deleted", path, reason(rc));
	else changed(w->path, 0);
}

static void information(void)
{
	static char line[WIDE + 1];
	struct kfs_stat info;
	char *to = line;
	int rc = stat(path, &info);

	if (rc) {
		tell("Information", path, reason(rc));
		return;
	}
	if (info.type == KFS_TYPE_DIR) (void)put(line, "Folder");
	else {
		to = decimal(line, info.size);
		(void)put(to, info.size == 1 ? " byte" : " bytes");
	}
	if ((info.attributes & KFS_ATTR_READONLY) || path[1] == 's')
		(void)put(line + strlen(line), ", read-only");
	tell("Information", path, line);
}

void command(struct window *w, uint8_t what)
{
	uint8_t any = folder_entry(w, w->row, &e);

	if (what >= BY_NAME && what <= BY_KIND) window_sort(w, what);
	else if (what == REFRESH) window_refresh(w, 0);
	else if (what == CLOSE) window_close(w);
	else if (what == NEW_FOLDER) new_folder(w);
	else if (what == UP || (!any && what == OPEN && !w->row)) up(w);
	if (!any || !join(path, w->path, e.name)) return;
	switch (what) {
	case OPEN:
	case OPEN_ARGS:
		if (e.flags & FOLDER) window_go(w, path, 0);
		else if (starts()) start(w, what == OPEN_ARGS || asks(e.name));
		else document(w);
		break;
	case OPEN_NEW: if (e.flags & FOLDER) window_folder(path); break;
	case RENAME: rename_entry(w); break;
	case COPY:
		if (e.flags & FOLDER) tell("Copy File", e.name, "Folders cannot be copied yet.");
		else copy(w);
		break;
	case DELETE: remove_entry(w); break;
	case INFORMATION: information(); break;
	}
}
