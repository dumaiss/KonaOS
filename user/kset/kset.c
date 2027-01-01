/* kset: look at the settings in flash and change them (docs/settings.md). */

#include "kos.h"

static char name[KOS_SETTING_NAME_MAX + 1u];
static unsigned char value[KOS_SETTING_VALUE_MAX];

static void show(const char *key)
{
	int size = setting_get(key, value, sizeof(value));
	unsigned char i;

	if (size < 0) {
		printf("%s is not set\r\n", key);
		return;
	}
	printf("%s = ", key);
	for (i = 0u; i != (unsigned char)size; ++i) {
		if (value[i] >= 0x20u && value[i] < 0x7Fu) {
			putchar(value[i]);
		} else {
			printf("<%02x>", value[i]);
		}
	}
	console_puts("\r\n");
}

int main(int argc, char **argv)
{
	unsigned char i;
	unsigned int size;
	int result;

	if (argc == 0) {
		for (i = 0u; setting_name(i, name) == 0; ++i) {
			show(name);
		}
		if (i == 0u) {
			console_puts("no settings. kset NAME VALUE makes one, "
				     "kset -d NAME removes it.\r\n");
		}
		return 0;
	}
	if (argc == 1 && strcmp(argv[0], "-d") != 0) {
		show(argv[0]);
		return 0;
	}
	if (argc != 2) {
		console_puts("usage: kset [NAME [VALUE]], kset -d NAME\r\n");
		return 2;
	}
	if (strcmp(argv[0], "-d") == 0) {
		result = setting_delete(argv[1]);
	} else {
		size = strlen(argv[1]);
		result = size > KOS_SETTING_VALUE_MAX ? -KOS_EINVAL :
			 setting_set(argv[0], argv[1], (unsigned char)size);
	}
	if (result == 0) {
		return 0;
	}
	console_puts(result == -KOS_ENOENT ? "kset: it is not set\r\n" :
		     result == -KOS_EINVAL ? "kset: a name has up to 15 "
			"characters, a value up to 64\r\n" :
		     result == -KOS_ENOSPC ? "kset: no room is left\r\n" :
		     "kset: the flash did not take it\r\n");
	return 1;
}
