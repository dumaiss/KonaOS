/** Settings in flash. Names are copied, since the kernel reads 16 bytes. */
#include "kos.h"
#include "kos_internal.h"

static char setting_key[KOS_SETTING_NAME_MAX + 1u];

static int setting_call(unsigned char operation, const char *name,
			const void *value, unsigned char length)
{
	if (strlcpy(setting_key, name, sizeof(setting_key)) >=
	    sizeof(setting_key)) {
		return -KOS_EINVAL;
	}
	kos_scratch.setting.operation = operation;
	kos_scratch.setting.length = length;
	kos_scratch.setting.name = (uint16_t)setting_key;
	kos_scratch.setting.value = (uint16_t)value;
	return kos_syscall(KOS_SYSCALL_SETTING, &kos_scratch.setting);
}

int setting_get(const char *name, void *value, unsigned char size)
{
	return setting_call(KOS_SETTING_GET, name, value, size);
}

int setting_set(const char *name, const void *value, unsigned char size)
{
	return size == 0u ? -KOS_EINVAL
			  : setting_call(KOS_SETTING_SET, name, value, size);
}

int setting_delete(const char *name)
{
	return setting_call(KOS_SETTING_SET, name, name, 0u);
}

int setting_name(unsigned char index, char *name)
{
	int result = setting_call(KOS_SETTING_NAME, "", name, index);

	if (result == 0) {
		(void)strlcpy(name, setting_key, sizeof(setting_key));
	}
	return result;
}

int setting_opener(const char *file, char *name)
{
	const char *ending = strrchr(file, '.');
	unsigned char n = 5u;
	char c;

	if (!ending || !ending[1]) return -KOS_ENOENT;
	memcpy(name, "open.", 5u);
	while ((c = *++ending) != '\0') {
		if (n == 8u || c == '/') return -KOS_ENOENT;
		name[n++] = c >= 'a' && c <= 'z' ? c - 32 : c;
	}
	name[n] = '\0';
	return 0;
}
