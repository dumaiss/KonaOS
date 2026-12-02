/* KRES core: the catalog cache (libkres member).
 *
 * A sealed container's catalog packed into memory the caller provides:
 * entry i at i * width, width = the longest name + 9 bytes:
 *
 *   [0, n)     the name, zero-padded to n (the longest name's length)
 *   n          the name length
 *   n + 1      the start record (16 bits)
 *   n + 3      the allocated records (16 bits)
 *   n + 5      the used bytes (32 bits)
 *
 * then the hash table: slots of the entry index + 1 (0: empty), a power
 * of two at least twice the entries, open addressing with linear
 * probing.  A lookup reads a run of up to eight slots and the entries
 * they name, each expanded into the 64-byte entry form the descriptor
 * fill and the walk read.  No card read.
 */

#include "kres_internal.h"

#define CAT_TAIL  9u /* length, start, allocated, used */
#define CAT_RUN   8u /* slots a lookup reads at once */

/* The last entry expanded (the lookup's hit is the fill's entry). */
static uint8_t cat_last[KRES_ENTRY_SIZE];
static const kres_container *cat_last_owner;
static uint16_t cat_last_index;

/* index * width without a 32-bit multiply (width < 64). */
static uint32_t cat_offset(uint16_t index, uint8_t width)
{
	uint32_t at = 0u;
	uint32_t step = index;

	while (width != 0u) {
		if ((width & 1u) != 0u) {
			at += step;
		}
		step <<= 1;
		width >>= 1;
	}
	return at;
}

/* The name hash: djb2 with XOR over 16 bits, the high byte folded
 * into the low (the mask keeps the low bits). */
static uint16_t cat_hash(const uint8_t *name, uint8_t length)
{
	uint16_t h = 5381u;

	while (length != 0u) {
		h = (uint16_t)((uint16_t)(h << 5) + h) ^ *name++;
		--length;
	}
	return (uint16_t)(h ^ (h >> 8));
}

static const uint8_t *cat_entry(kres_container *c, uint16_t index)
{
	uint8_t names = (uint8_t)(c->catalog_width - CAT_TAIL);
	uint8_t tail[CAT_TAIL];

	if (cat_last_owner == c && cat_last_index == index) {
		return cat_last;
	}
	cat_last_owner = (const kres_container *)0;
	if (c->catalog_span->get(c->catalog_ctx,
				 cat_offset(index, c->catalog_width),
				 cat_last, c->catalog_width) < 0) {
		return (const uint8_t *)0;
	}
	/* The tail moves to the entry form's offsets (48 and up, past
	 * every name byte the comparison reads). */
	memcpy(tail, cat_last + names, CAT_TAIL);
	cat_last[KRES_ENT_NAME_LENGTH] = tail[0];
	kres_put32(cat_last + KRES_ENT_START, kres_get16(tail + 1));
	kres_put32(cat_last + KRES_ENT_ALLOCATED, kres_get16(tail + 3));
	memcpy(cat_last + KRES_ENT_USED, tail + 5, 4u);
	cat_last_owner = c;
	cat_last_index = index;
	return cat_last;
}

static uint16_t cat_find(kres_container *c, const char *name,
			 uint8_t length)
{
	uint8_t slots[2u * CAT_RUN];
	uint32_t table = cat_offset(c->resource_count, c->catalog_width);
	uint16_t h = (uint16_t)(cat_hash((const uint8_t *)name, length) &
				c->catalog_mask);

	for (;;) {
		uint16_t room = (uint16_t)(c->catalog_mask - h + 1u);
		uint8_t count = CAT_RUN;
		uint8_t k;

		if (room < count) {
			count = (uint8_t)room;
		}
		if (c->catalog_span->get(c->catalog_ctx,
					 table + ((uint32_t)h << 1), slots,
					 (uint16_t)count << 1) < 0) {
			return KRES_NO_ENTRY;
		}
		for (k = 0u; k < count; ++k) {
			uint16_t slot = kres_get16(slots + (k << 1));
			const uint8_t *entry;

			if (slot == 0u) {
				return KRES_NO_ENTRY;
			}
			entry = cat_entry(c, (uint16_t)(slot - 1u));
			if (entry == (const uint8_t *)0) {
				return KRES_NO_ENTRY;
			}
			if (kres_name_order((const uint8_t *)name, length,
					    entry) == 0) {
				return (uint16_t)(slot - 1u);
			}
		}
		h = (uint16_t)((h + count) & c->catalog_mask);
	}
}

/* The hash slots for `count` entries - 1: a power of two >= 2 * count
 * (at least 2), so a run always ends in an empty slot. */
static uint16_t cat_mask(uint16_t count)
{
	uint32_t slots = 2u;

	while (slots < (uint32_t)count << 1) {
		slots <<= 1;
	}
	return (uint16_t)(slots - 1u);
}

/* Enter entry `index` (its name at `name`) in the table at `table`. */
static int cat_insert(const kres_container *c, const struct kres_span *span,
		      void *ctx, uint32_t table, const uint8_t *name,
		      uint8_t length, uint16_t index)
{
	uint16_t mask = cat_mask(c->resource_count);
	uint16_t h = (uint16_t)(cat_hash(name, length) & mask);
	uint8_t slot[2];
	int result;

	for (;;) {
		result = span->get(ctx, table + ((uint32_t)h << 1), slot, 2u);
		if (result < 0) {
			return result;
		}
		if (kres_get16(slot) == 0u) {
			break;
		}
		h = (uint16_t)((h + 1u) & mask);
	}
	kres_put16(slot, (uint16_t)(index + 1u));
	return span->put(ctx, table + ((uint32_t)h << 1), slot, 2u);
}

/* Walk the catalog records of `c`: the longest name when `span` is
 * NULL, else every entry packed through it and entered in the table. */
static int cat_walk(kres_container *c, const struct kres_span *span,
		    void *ctx, uint8_t *longest)
{
	uint16_t record = c->catalog_start[0];
	uint16_t index = 0u;
	uint8_t names = (uint8_t)(c->catalog_width - CAT_TAIL);
	uint8_t width = c->catalog_width;
	uint32_t table = cat_offset(c->resource_count, width);

	*longest = 0u;
	while (index < c->resource_count) {
		uint8_t count = KRES_ENTRIES_PER_RECORD;
		uint8_t k;
		uint8_t *out = kres_shared;

		if ((uint16_t)(c->resource_count - index) < count) {
			count = (uint8_t)(c->resource_count - index);
		}
		if (kres_read_records_at(c->io_ctx, record, kres_shared, 1u) !=
		    1) {
			return -KOS_EIO;
		}
		for (k = 0u; k < count; ++k) {
			const uint8_t *entry = kres_shared +
					       ((uint16_t)k << 6);
			uint8_t length = entry[KRES_ENT_NAME_LENGTH];
			uint32_t start = kres_get32(entry + KRES_ENT_START);
			uint32_t allocated =
				kres_get32(entry + KRES_ENT_ALLOCATED);
			uint32_t used = kres_get32(entry + KRES_ENT_USED);

			if (length == 0u || length > KRES_NAME_MAX ||
			    start > 0xFFFFu || allocated > 0xFFFFu) {
				return -KRES_E_BAD;
			}
			if (length > *longest) {
				*longest = length;
			}
			if (span == (const struct kres_span *)0) {
				continue;
			}
			if (length > names) {
				return -KRES_E_BAD;
			}
			/* In place: the packed entry k ends at or before
			 * the source entry k + 1 starts. */
			memmove(out, entry, names);
			out[names] = length;
			kres_put16(out + names + 1u, (uint16_t)start);
			kres_put16(out + names + 3u, (uint16_t)allocated);
			kres_put32(out + names + 5u, used);
			out += width;
		}
		if (span != (const struct kres_span *)0) {
			int result = span->put(ctx, cat_offset(index, width),
					       kres_shared,
					       (uint16_t)(out - kres_shared));

			if (result < 0) {
				return result;
			}
			/* The packed names are still in the buffer. */
			for (k = 0u; k < count; ++k) {
				const uint8_t *packed =
					kres_shared + cat_offset(k, width);

				result = cat_insert(c, span, ctx, table, packed,
						    packed[names],
						    (uint16_t)(index + k));
				if (result < 0) {
					return result;
				}
			}
		}
		index = (uint16_t)(index + count);
		++record;
	}
	return 0;
}

int kres_catalog_bytes(kres_container *c, uint32_t *bytes)
{
	uint8_t longest;
	int result;

	if (c == (kres_container *)0 || c->opened == 0u ||
	    c->sealed == 0u || bytes == (uint32_t *)0) {
		return -KOS_EINVAL;
	}
	if (c->catalog_width == 0u) {
		result = cat_walk(c, (const struct kres_span *)0,
				  (void *)0, &longest);
		if (result < 0) {
			return result;
		}
		c->catalog_width = (uint8_t)(longest + CAT_TAIL);
	}
	*bytes = cat_offset(c->resource_count, c->catalog_width) +
		 (((uint32_t)cat_mask(c->resource_count) + 1u) << 1);
	return 0;
}

int kres_cache_catalog(kres_container *c, const struct kres_span *span,
		       void *ctx)
{
	uint32_t bytes;
	uint32_t at;
	uint8_t longest;
	int result;

	if (span == (const struct kres_span *)0) {
		return -KOS_EINVAL;
	}
	result = kres_catalog_bytes(c, &bytes);
	if (result < 0) {
		return result;
	}
	c->catalog_span = (const struct kres_span *)0;
	cat_last_owner = (const kres_container *)0;
	/* An empty table, then the entries. */
	at = cat_offset(c->resource_count, c->catalog_width);
	memset(kres_shared, 0, KRES_RECORD_SIZE);
	while (at < bytes) {
		uint16_t chunk = KRES_RECORD_SIZE;

		if (bytes - at < chunk) {
			chunk = (uint16_t)(bytes - at);
		}
		result = span->put(ctx, at, kres_shared, chunk);
		if (result < 0) {
			return result;
		}
		at += chunk;
	}
	result = cat_walk(c, span, ctx, &longest);
	if (result < 0) {
		return result;
	}
	kres_catalog_hook = cat_entry;
	kres_catalog_find_hook = cat_find;
	c->catalog_mask = cat_mask(c->resource_count);
	c->catalog_ctx = ctx;
	c->catalog_span = span;
	return 0;
}

/* --- plain memory --------------------------------------------------- */

/* A byte offset into the caller's memory: 16 bits on the Z80. */
#if defined(__SDCC)
#define SPAN_AT(offset) ((uint16_t)(offset))
#else
#define SPAN_AT(offset) (offset)
#endif

static int span_mem_get(void *ctx, uint32_t offset, void *dst, uint16_t len)
{
	memcpy(dst, (const uint8_t *)ctx + SPAN_AT(offset), len);
	return 0;
}

static int span_mem_put(void *ctx, uint32_t offset, const void *src,
			uint16_t len)
{
	memcpy((uint8_t *)ctx + SPAN_AT(offset), src, len);
	return 0;
}

const struct kres_span kres_span_mem = { span_mem_get, span_mem_put };
