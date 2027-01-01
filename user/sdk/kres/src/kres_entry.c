/** KRES catalog emission and convenience entry access. */
#include "kres_internal.h"

/**
 * Store the unsigned value as little-endian bytes at caller-provided
 * writable storage. No alignment or capacity check occurs.
 */
void kres_put16(uint8_t *at, uint16_t value)
{
	at[0] = (uint8_t)value;
	at[1] = (uint8_t)(value >> 8);
}

/**
 * Store the unsigned value as little-endian bytes at caller-provided
 * writable storage. No alignment or capacity check occurs.
 */
void kres_put32(uint8_t *at, uint32_t value)
{
	at[0] = (uint8_t)value;
	at[1] = (uint8_t)(value >> 8);
	at[2] = (uint8_t)(value >> 16);
	at[3] = (uint8_t)(value >> 24);
}

/**
 * Zero and emit one 64-byte wire entry from caller-validated name and
 * extent values. name_length must fit 48; the helper does not validate
 * bounds or geometry.
 */
void kres_entry_emit(uint8_t *entry, const uint8_t *name,
		     uint8_t name_length, uint32_t start,
		     uint32_t allocated, uint32_t used)
{
	memset(entry, 0, KRES_ENTRY_SIZE);
	memcpy(entry + KRES_ENT_NAME, name, name_length);
	kres_put32(entry + KRES_ENT_START, start);
	kres_put32(entry + KRES_ENT_ALLOCATED, allocated);
	kres_put32(entry + KRES_ENT_USED, used);
	entry[KRES_ENT_NAME_LENGTH] = name_length;
}

/**
 * Expand a wire entry into caller info, clamping copied name length to 48
 * and appending NUL. This conversion does not validate the entry;
 * flags/extent values are copied as supplied.
 */
void kres_entry_info(const uint8_t *entry, struct kres_info *out)
{
	uint8_t length = entry[KRES_ENT_NAME_LENGTH];

	if (length > KRES_NAME_MAX) {
		length = KRES_NAME_MAX; /* never past the buffer */
	}
	memcpy(out->name, entry + KRES_ENT_NAME, length);
	out->name[length] = 0u;
	out->name_length = length;
	out->flags = entry[KRES_ENT_FLAGS];
	out->reserved = 0u;
	out->used_bytes = kres_get32(entry + KRES_ENT_USED);
	out->allocated_records = kres_get32(entry + KRES_ENT_ALLOCATED);
}

/**
 * Accept a terminated nonempty name of at most 48 bytes; return its length
 * or FFFFh for NULL/empty/too long. No path normalization or character
 * folding occurs.
 */
uint16_t kres_name_check(const char *name)
{
	uint16_t length = 0u;

	if (name == (const char *)0) {
		return 0xFFFFu;
	}
	while (name[length] != '\0') {
		if (length >= KRES_NAME_MAX) {
			return 0xFFFFu;
		}
		++length;
	}
	return (length == 0u) ? 0xFFFFu : length;
}

/**
 * Use a published cached hash lookup or binary search and return
 * index/FFFFh. All lookup errors collapse to the miss sentinel, so callers
 * cannot distinguish missing from failed storage access.
 */
uint16_t kres_find(kres_container *c, const char *name,
		   uint8_t name_length)
{
	uint16_t pos;

	if (c->catalog_span != (const struct kres_span *)0) {
		return kres_catalog_find_hook(c, name, name_length);
	}
	return kres_search(c, name, name_length, &pos) == 1 ? pos
							     : KRES_NO_ENTRY;
}

/**
 * Acquire an entry and copy 64 bytes into caller output unless already
 * there. NULL entry access becomes EIO; caller validates index and output
 * capacity.
 */
int kres_entry_get(kres_container *c, uint16_t index, uint8_t *out)
{
	const uint8_t *entry = kres_entry_at(c, index, out);

	if (entry == (const uint8_t *)0) {
		return -KOS_EIO;
	}
	if (entry != out) {
		memcpy(out, entry, KRES_ENTRY_SIZE);
	}
	return 0;
}

