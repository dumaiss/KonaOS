/** The shell selects a command before handing it to the foreground console. */
#include "shell.h"
#include "kos/app.h"
#include "kos/desktop.h"
#include "kos/kres_konaos.h"

char shell_path[SHELL_PATH_MAX][KOS_PATH_MAX];
unsigned char shell_path_count;

static uint8_t background, launch_flags;
/** One uncollected child. A long name is shown truncated. */
struct job {
	struct kos_pid id;
	uint8_t held;
	char name[14];
};
static struct job jobs[KOS_PROCESS_SLOTS];
static uint8_t job_count;

/** Collect completed children once, preserving running job identities. */
uint8_t shell_jobs(uint8_t *reported)
{
	uint8_t active = 0;
	uint16_t status;
	struct job *job = jobs;
	if (reported) *reported = 0;
	while (job != jobs + job_count) {
		int rc = kos_wait(&job->id, 1, &status);
		job->held = rc == -KOS_EHELD;
		/* A held job has never run. Only a blocking wait can admit
		 * it. Allow exclusive shell exit to discard it safely. */
		if (rc == -KOS_EAGAIN) { ++active; ++job; }
		else if (job->held) ++job;
		else {
			if (!rc || rc == -KOS_ELOAD) {
				/* Leave the edit line once for the entire batch. */
				if (reported && !*reported) {
					console_write("\r\n", 2u);
					*reported = 1;
				}
				if (rc) printf("[job %u load failed]\r\n", (unsigned)job->id.slot);
				else if (status == KOS_STATUS_KILLED)
					printf("[job %u killed]\r\n", (unsigned)job->id.slot);
				else printf("[job %u exit %u]\r\n", (unsigned)job->id.slot, status);
			}
			--job_count;
			*job = jobs[job_count];
		}
	}
	return active;
}

/** Report completions first so that only outstanding jobs are listed. */
void shell_jobs_list(void)
{
	struct job *job;

	(void)shell_jobs(0);
	if (!job_count) console_puts("no jobs\r\n");
	for (job = jobs; job != jobs + job_count; ++job)
		printf("[job %u] %s %s\r\n", (unsigned)job->id.slot,
		       job->held ? "held   " : "running", job->name);
}

/** The completion notice follows once the job has ended. */
int shell_kill(unsigned int slot)
{
	struct job *job;
	int rc = -KOS_ENOENT;

	(void)shell_jobs(0);
	for (job = jobs; job != jobs + job_count; ++job)
		if (job->id.slot == slot) rc = kos_kill(&job->id);
	return rc;
}

static char lookup_tail[KOS_STARTUP_TAIL_MAX + 1u];

void shell_path_default(void)
{
	(void)strlcpy(shell_path[0], ".", KOS_PATH_MAX);
	(void)strlcpy(shell_path[1], "/fs/BIN", KOS_PATH_MAX);
	(void)strlcpy(shell_path[2], "/system", KOS_PATH_MAX);
	(void)strlcpy(shell_path[3], "/fs/APPS", KOS_PATH_MAX);
	shell_path_count = 4u;
	kres_install(&kres_io_konaos_read, 0);
}

const char *shell_strerror(int code)
{
	static char unknown[12];

	switch (code) {
	case KOS_ENOSYS:
		return "not implemented";
	case KOS_EINVAL:
		return "invalid argument";
	case KOS_ENODEV:
		return "no device";
	case KOS_EBUSY:
		return "busy";
	case KOS_ENOENT:
		return "not found";
	case KOS_ENOSPC:
		return "no space";
	case KOS_ENOTSUP:
		return "not supported";
	case KOS_ETIMEDOUT:
		return "timed out";
	case KOS_EAGAIN:
		return "try again";
	case KOS_EIO:
		return "I/O error";
	case KOS_EINIT:
		return "init refused";
	case KOS_EFAULT:
		return "bad program";
	case KOS_EEXIST:
		return "already exists";
	case KOS_ENOTDIR:
		return "not a directory";
	case KOS_EISDIR:
		return "is a directory";
	case KOS_ENOTEMPTY:
		return "not empty";
	case KOS_EROFS:
		return "read-only";
	case KOS_ESTALE:
		return "stale";
	case KOS_EXDEV:
		return "cross-device";
	case KOS_EMFILE:
		return "too many open";
	case KRES_E_BAD:
		return "invalid APP";
	case KOS_EHELD:
		return "not started";
	case KOS_ELOAD:
		return "program load failed";
	case KOS_EABI:
		return "incompatible EXE ABI";
	case KOS_EBOARD:
		return "built for another board";
	default:
		(void)snprintf(unknown, sizeof unknown, "error %02x", code);
		return unknown;
	}
}

/* Report the child status once. Only a publisher with uncertain custody
 * has to replace the session. History belongs to the shell process. */
static int lookup_report(const char *name, int launch, int status)
{
	if (launch < 0) {
		printf("%s: %s\r\n", name, shell_strerror(-launch));
		return -launch;
	}
	if (launch == CONSOLE_RESTART &&
	    (console_close() < 0 || console_start() < 0)) launch = CONSOLE_LOST;
	if (launch == CONSOLE_LOST) exit(shell_status(status));
	if (status == KV_RESTART) printf("%s: runs only on the desktop\r\n", name);
	else if (status != 0) {
		printf("[exit %u]\r\n", (unsigned int)status);
	}
	return status;
}

/** Identify an explicit native or APP suffix, ignoring ASCII case. */
static uint8_t lookup_suffix(const char *name)
{
	unsigned int length = strlen(name);
	const char *end;

	if (length < 4u) return 0u;
	end = name + length - 4u;
	if (*end != '.') return 0u;
	if ((end[1] | 32) == 'a' && (end[2] | 32) == 'p' && (end[3] | 32) == 'p')
		return 1u;
	if ((end[1] | 32) == 'e' && (end[2] | 32) == 'x' && (end[3] | 32) == 'e')
		return 2u;
	return 0u;
}

/* <dir>/<name> into `out`; the length, or -KOS_EINVAL when it cannot
 * fit `cap` bytes. */
static int lookup_join(const char *dir, const char *name, char *out,
		       unsigned int cap)
{
	unsigned int needed = strlen(dir) + 1u + strlen(name);

	if (needed + 1u > cap) {
		return -KOS_EINVAL;
	}
	(void)strlcpy(out, dir, cap);
	(void)strlcat(out, "/", cap);
	(void)strlcat(out, name, cap);
	return (int)needed;
}

/** Return whether lookup can continue after a route's initial absence. */
static uint8_t lookup_absent(int rc)
{
	return rc == -KOS_ENOENT || rc == -KOS_ENODEV;
}

/**
 * Resolve APP before acquiring console custody. A selected container's
 * launch result is final, even when its reopen reports an absent file.
 */
static int lookup_run(const char *path, int *status, uint8_t app, uint8_t *absent)
{
	/* Static, because a foreground child starts from this stack frame. */
	static struct app_extent image;
	struct job *job;
	int rc;

	*absent = 0;
	if (background && job_count >= KOS_PROCESS_SLOTS) return -KOS_ENOSPC;
	if (app) {
		rc = app_resolve(path, &image);
		if (rc) {
			*absent = lookup_absent(rc);
			return rc;
		}
	}
	/* Each attempted START consumes the SDK option, including an
	 * absent candidate. Reapply the command's policy on every try. */
	if (!background) kos_next_launch = launch_flags;
	if (background) {
		job = jobs + job_count;
		rc = app ? kos_start_extent(path, lookup_tail, image.base, image.length,
					    KOS_START_BACKGROUND, 0, 0, &job->id)
			 : kos_start(path, lookup_tail, KOS_START_BACKGROUND, 0, 0, &job->id);
		if (!rc) {
			const char *name = strrchr(path, '/');

			(void)strlcpy(job->name, name ? name + 1 : path, sizeof job->name);
			printf("[job %u]\r\n", (unsigned)job->id.slot);
			++job_count;
		}
	} else if (app) {
		rc = console_run_extent(path, lookup_tail, image.base, image.length, status);
	} else {
		rc = console_run(path, lookup_tail, status);
	}
	if (!app) *absent = lookup_absent(rc);
	return rc;
}

/**
 * Implementation walkthrough:
 * 1. Serialize arguments and handle absolute/relative paths literally.
 * 2. In each search directory, try exact name, then EXE, then APP unless
 *    an explicit suffix restricts that lookup.
 * 3. Report the first outcome that represents a selected command.
 */
int shell_run_command(int argc, char **argv)
{
	const char *name;
	launch_flags = kos_next_launch;
	background = !strcmp(argv[0], "bg");
	if (background && launch_flags) return KOS_EINVAL;
	if (background) {
		if (argc < 2) return KOS_EINVAL;
		--argc;
		++argv;
	}
	name = argv[0];
	char candidate[KOS_PATH_MAX];
	uint8_t path, absent;
	uint8_t suffix = lookup_suffix(name);
	int status = 0, launch;

	if (argc > 1) {
		if (shell_serialize(argv, argc, lookup_tail, sizeof lookup_tail) < 0) {
			console_puts("shell: argument list too long\r\n");
			return KOS_EINVAL;
		}
	} else {
		lookup_tail[0] = '\0';
	}
	if (strchr(name, '/')) {
		if (shell_path_translate(name, candidate, sizeof candidate) < 0)
			return lookup_report(name, -KOS_EINVAL, status);
		launch = lookup_run(candidate, &status, suffix == 1u, &absent);
		return lookup_report(name, launch, status);
	}
	for (path = 0; path < shell_path_count; ++path) {
		int length = lookup_join(shell_path[path], name, candidate, sizeof candidate);

		if (length < 0) continue;
		launch = lookup_run(candidate, &status, suffix == 1u, &absent);
		if (!absent) return lookup_report(name, launch, status);
		if (suffix || (uint16_t)length + 4u >= sizeof candidate) continue;
		memcpy(candidate + length, ".exe", 5);
		launch = lookup_run(candidate, &status, 0u, &absent);
		if (!absent) return lookup_report(name, launch, status);
		memcpy(candidate + length, ".app", 5);
		launch = lookup_run(candidate, &status, 1u, &absent);
		if (!absent) return lookup_report(name, launch, status);
	}
	printf("%s: command not found\r\n", name);
	return KOS_ENOENT;
}
