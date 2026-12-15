/* Native nucleus calls into the ROMFS reader's CODE group. */
#ifndef KONAOS_ROMFS_PLACEMENT_H
#define KONAOS_ROMFS_PLACEMENT_H

#include "romfs.h"

/** Initialize the mapped ROMFS reader from an admitted foreground stack. */
int kos_romfs_init(void);

/** Capture a bounded name and publish returned metadata after restoring caller CODE. */
int kos_romfs_lookup(const char *name, romfs_file_t *out);

/** Stage a directory entry on the common stack and publish after caller DATA returns. */
int kos_romfs_entry(uint16_t index, romfs_file_t *out, char *name, uint16_t capacity);

/** Copy to preserved caller backing. Capture explicit and displaced logical page lists. */
int kos_romfs_read(const romfs_file_t *file, uint32_t offset,
		  const uint8_t *map, uint16_t destination, uint16_t length);

enum {
	KOS_ROMFS_INIT,
	KOS_ROMFS_LOOKUP,
	KOS_ROMFS_ENTRY,
	KOS_ROMFS_READ,
};

/** All borrowed pointers used by the selected operation survive CODE remaps. */
struct kos_romfs_request {
	const char *name;
	char *name_out;
	romfs_file_t *entry;
	const uint8_t *map;
	uint32_t offset;
	uint16_t address;
	uint16_t length;
};

/** Invoke the prepared ROMFS CODE group and return its signed result. */
int kos_romfs_invoke(uint8_t selector, uint16_t argument);

#endif
