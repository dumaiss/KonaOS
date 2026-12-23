/** KRES full §10 verification pass and kres_verify() entry point. */
#include "kres_internal.h"

/* Records one bitmap window covers: the shared buffer's bits. */
#define WINDOW_RECORDS ((uint32_t)KRES_RECORD_SIZE * 8u)

static uint32_t window_base;

static int window_mark(uint32_t start, uint32_t count)
{
	uint32_t low = start;
	uint32_t high = start + count;
	uint32_t record;

	if (low < window_base) {
		low = window_base;
	}
	if (high > window_base + WINDOW_RECORDS) {
		high = window_base + WINDOW_RECORDS;
	}
	for (record = low; record < high; ++record) {
		uint16_t bit = (uint16_t)(record - window_base);
		uint8_t mask = (uint8_t)(1u << (bit & 7u));

		if ((kres_shared[bit >> 3] & mask) != 0u) {
			return -KRES_E_BAD;
		}
		kres_shared[bit >> 3] |= mask;
	}
	return 0;
}

static int entry_check(const uint8_t *entry, const kres_container *c,
		       uint32_t file_size)
{
	uint32_t start = kres_get32(entry + KRES_ENT_START);
	uint32_t allocated = kres_get32(entry + KRES_ENT_ALLOCATED);
	uint32_t used = kres_get32(entry + KRES_ENT_USED);
	uint8_t name_length = entry[KRES_ENT_NAME_LENGTH];
	uint8_t i;

	if (name_length == 0u || name_length > KRES_NAME_MAX) {
		return -KRES_E_BAD;
	}
	for (i = 0u; i < KRES_NAME_MAX; ++i) {
		if ((entry[KRES_ENT_NAME + i] == 0u) != (i >= name_length)) {
			return -KRES_E_BAD;
		}
	}
	if (entry[KRES_ENT_FLAGS] != 0u ||
	    entry[KRES_ENT_RESERVED] != 0u ||
	    entry[KRES_ENT_RESERVED + 1u] != 0u) {
		return -KRES_E_BAD;
	}
	if (start < 1u || allocated == 0u || start > c->next_record ||
	    allocated > c->next_record - start ||
	    used > allocated * KRES_RECORD_SIZE) {
		return -KRES_E_BAD;
	}
	if (used > 0u && kres_record_offset(start) + used > file_size) {
		return -KRES_E_BAD;
	}
	return 0;
}

static int verify_open(kres_container *c, uint32_t size,
		       struct kres_usage *usage)
{
	uint8_t previous[KRES_ENTRY_SIZE];
	uint32_t live = 0u;
	uint32_t catalog;
	uint16_t index;
	int result;

	for (index = 0u; index < c->resource_count; ++index) {
		const uint8_t *entry = kres_entry_at(c, index, (uint8_t *)0);

		if (entry == (const uint8_t *)0) {
			return -KOS_EIO;
		}
		result = entry_check(entry, c, size);
		if (result < 0) {
			return result;
		}
		if (index != 0u &&
		    kres_name_order(previous + KRES_ENT_NAME,
				    previous[KRES_ENT_NAME_LENGTH],
				    entry) >= 0) {
			return -KRES_E_BAD;
		}
		memcpy(previous, entry, KRES_ENTRY_SIZE);
		live += kres_get32(entry + KRES_ENT_ALLOCATED);
	}
	catalog = (uint32_t)c->catalog_records[0] + c->catalog_records[1];
	for (window_base = 0u; window_base < c->next_record;
	     window_base += WINDOW_RECORDS) {
		memset(kres_shared, 0, KRES_RECORD_SIZE);
		if (window_mark(0u, 1u) < 0 ||
		    window_mark(c->catalog_start[0],
				c->catalog_records[0]) < 0 ||
		    window_mark(c->catalog_start[1],
				c->catalog_records[1]) < 0) {
			return -KRES_E_BAD;
		}
		for (index = 0u; index < c->resource_count; ++index) {
			const uint8_t *entry = kres_entry_at(c, index, (uint8_t *)0);

			if (entry == (const uint8_t *)0) {
				return -KOS_EIO;
			}
			if (window_mark(kres_get32(entry + KRES_ENT_START),
					kres_get32(entry +
						   KRES_ENT_ALLOCATED)) < 0) {
				return -KRES_E_BAD;
			}
		}
	}
	if (usage != (struct kres_usage *)0) {
		usage->resources = c->resource_count;
		usage->catalog_capacity =
			(uint32_t)c->catalog_records[c->active_area] *
			KRES_ENTRIES_PER_RECORD;
		usage->next_record = c->next_record;
		usage->live_records = live;
		usage->catalog_records = catalog;
		usage->abandoned_records = c->next_record - 1u - catalog -
					   live;
	}
	return 0;
}

/**
 * Read and verify a freshly opened context. The caller retains ownership
 * on every return. Use the stored physical size throughout this pass.
 */
int kres_verify_source(kres_container *c, struct kres_usage *usage)
{
	int result = kres_open_header(c);

	if (result < 0) return result;
	return verify_open(c, c->file_size, usage);
}

/** Verify using the installed context and close after verification. */
int kres_verify(const char *path, struct kres_usage *usage)
{
	kres_container c;
	int result;

	if (!kres_io || !path) return -KOS_EINVAL;
	result = kres_io->open(kres_ctx, path, KRES_OPEN_READ);
	if (result < 0) return result;
	memset(&c, 0, sizeof(c));
	c.io_ctx = kres_ctx;
	c.opened = 1u;
	result = kres_verify_source(&c, usage);
	(void)kres_close_verified(&c);
	return result;
}
