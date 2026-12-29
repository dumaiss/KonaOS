#include <kos.h>

#define BASE 1017ul

static char origin[KOS_PATH_MAX];

uint16_t extent_first(uint16_t word) __banked;
uint16_t extent_second(uint16_t word) __banked;

static int resource_check(const char *path)
{
	char tag[3];
	int file = open(path, KFS_O_READ);

	if (file < 0) return 1;
	if (seek(file, 15l, KFS_SEEK_SET) != 15l ||
	    read(file, tag, sizeof tag) != sizeof tag || memcmp(tag, "ONE", 3u)) return 2;
	if (seek(file, -3l, KFS_SEEK_END) < 0 ||
	    read(file, tag, sizeof tag) != sizeof tag || memcmp(tag, "TWO", 3u)) return 3;
	return close(file) < 0 ? 4 : 0;
}

static int nested(char level)
{
	struct kfs_stat bare;
	uint16_t status = 0xC0DEu;
	const char *tail = level == '1' ? "2" : level == '2' ? "3" : "I";
	int result;

	if (stat("/fs/BARE.EXE", &bare) < 0) return 0x5310u;
	result = kos_exec_extent("/fs/IMAGE.BIN", tail, BASE, bare.size,
	                         &status, 0, 0u);
	if (level == '3') {
		return result == 0 && status == 0xFFFFu ? 0xFFFBu : 0x5311u;
	}
	return result == 0 ? status : 0x5312u;
}

static int carrier(char mode)
{
	struct kfs_stat bare;
	struct kos_invitation invitation;
	uint16_t status = 0xC0DEu;
	uint8_t flags = mode == 'P' ? KOS_EXEC_PAUSE : 0u;
	uint8_t i;

	if (stat("/fs/BARE.EXE", &bare) < 0) return 0x5330u;
	memset(&invitation, 0, sizeof invitation);
	invitation.version = KOS_INVITATION_VERSION;
	invitation.session = 0x1234u;
	memset((void *)KOS_EXEC_OUT, 0x5A, KOS_EXEC_BYTES);
	if (kos_exec_extent("/fs/IMAGE.BIN", "I", BASE, bare.size, &status,
	                    &invitation, KOS_EXEC_PAUSE) != -KOS_EINVAL ||
	    status != 0xC0DEu) return 0x5331u;
	for (i = 0u; i < KOS_EXEC_BYTES; ++i) {
		if (((const uint8_t *)KOS_EXEC_OUT)[i]) return 0x5332u;
	}
	/* Version zero is absent, even with a nonzero session field. */
	if (mode == 'P') invitation.version = 0u;
	if (kos_exec_extent("/fs/IMAGE.BIN", "I", BASE, bare.size, &status,
	                    &invitation, flags) != 0) return 0x5333u;
	for (i = 0u; i < KOS_EXEC_BYTES; ++i) {
		if (((const uint8_t *)KOS_EXEC_OUT)[i]) return 0x5334u;
	}
	return status;
}

int main(int argc, char **argv)
{
	const char mode = argc > 0 ? argv[0][0] : 'B';
	int length;
	int resource;
	char small[3];

	memcpy(small, "xyz", sizeof small);
	if (extent_second(extent_first(0x19A5u)) != 0xF003u) return 0x5301u;
	if (chdir("/system") < 0) return 0x5302u;
	length = kos_exec_origin(origin, sizeof origin);
	if (length < 0 || (uint16_t)length != strlen(origin)) return 0x5303u;
	if (kos_exec_origin(small, sizeof small) != -KOS_EINVAL ||
	    memcmp(small, "xyz", sizeof small) ||
	    kos_exec_origin(0, sizeof origin) != -KOS_EINVAL) return 0x5304u;
	if (mode == 'L') {
		const char *at = origin + 4;
		uint8_t i;

		if (length != 127 || memcmp(origin, "/fs/", 4u)) return 0x5305u;
		for (i = 0u; i < 12u; ++i, at += 9u) {
			if (memcmp(at, "AAAAAAAA/", 9u)) return 0x5305u;
		}
		return strcmp(at, "BB/TARGETXX.EXE") ? 0x5305u : 0xFFFFu;
	}
	if (mode == 'I' || mode == '2' || mode == '3') {
		if (strcmp(origin, "/fs/IMAGE.BIN")) return 0x5306u;
		resource = resource_check(origin);
		if (resource) return 0x5320u + resource;
	} else if (strcmp(origin, "/fs/BARE.EXE")) {
		return 0x5307u;
	}
	if (mode >= '1' && mode <= '3') {
		int status = nested(mode);

		if (kos_exec_origin(origin, sizeof origin) != length ||
		    strcmp(origin, mode == '1' ? "/fs/BARE.EXE" : "/fs/IMAGE.BIN")) return 0x5308u;
		return status;
	}
	if (mode == 'P' || mode == 'V') return carrier(mode);
	return mode == 'Z' ? 0u : 0xFFFFu;
}
