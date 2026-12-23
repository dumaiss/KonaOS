/** KRES header decoding, record I/O and checked catalog search. */
#include "kres_internal.h"

/**
 * Decode little-endian bytes from caller-provided readable storage without
 * alignment assumptions or bounds checks.
 */
uint16_t kres_get16(const uint8_t *at)
{
	return (uint16_t)at[0] | ((uint16_t)at[1] << 8);
}

/**
 * Decode little-endian bytes from caller-provided readable storage without
 * alignment assumptions or bounds checks.
 */
uint32_t kres_get32(const uint8_t *at)
{
	return (uint32_t)at[0] | ((uint32_t)at[1] << 8) |
	       ((uint32_t)at[2] << 16) | ((uint32_t)at[3] << 24);
}

/**
 * Compute CRC-16/CCITT over header bytes before the check field, starting
 * FFFFh with polynomial 1021h and no reflection. Caller provides those
 * readable bytes.
 */
uint16_t kres_header_check(const uint8_t *header)
{
	uint16_t crc = 0xFFFFu;
	uint8_t i;

	for (i = 0u; i < KRES_HDR_CHECK; ++i) {
		uint8_t bit;

		crc ^= (uint16_t)header[i] << 8;
		for (bit = 0u; bit < 8u; ++bit) {
			crc = (crc & 0x8000u) != 0u
				      ? (uint16_t)((crc << 1) ^ 0x1021u)
				      : (uint16_t)(crc << 1);
		}
	}
	return crc;
}

/**
 * Move exactly one 512-byte record per adapter call. Negative errors
 * propagate; short reads return completed-record count and short writes
 * EIO. Partial current-record bytes can already change storage.
 */
int kres_io_blocks(void *ctx, uint8_t *buffer, uint16_t count, int writing)
{
	uint16_t i;

	for (i = 0u; i < count; ++i) {
		int result;

		if (writing) {
			result = kres_io->write(ctx, buffer,
						KRES_RECORD_SIZE);
		} else {
			result = kres_io->read(ctx, buffer,
					       KRES_RECORD_SIZE);
		}
		if (result < 0) {
			return result;
		}
		if (result != (int)KRES_RECORD_SIZE) {
			return writing ? -KOS_EIO : (int)i;
		}
		buffer += KRES_RECORD_SIZE;
	}
	return (int)count;
}

/**
 * Seek to record*512 and delegate complete record transfers. Caller
 * supplies count*512 directly writable bytes and valid installed adapter;
 * result counts records, not bytes.
 */
int kres_read_records_at(void *ctx, uint32_t record, uint8_t *dst,
			 uint16_t count)
{
	int result;

	result = kres_io->seek(ctx, kres_record_offset(record));
	if (result < 0) {
		return result;
	}
	return kres_io_blocks(ctx, dst, count, 0);
}

/* --- the header -------------------------------------------------------- */

/**
 * Test that a catalog extent begins at record one or later and ends no
 * later than next, using subtraction to avoid addition overflow.
 */
static int extent_ok(uint32_t start, uint32_t records, uint32_t next)
{
	return start >= 1u && start <= next && records <= next - start;
}

/**
 * Validate magic/version/CRC/flags and dual-or-sealed catalog geometry,
 * then fill container fields. A late capacity refusal can follow copied
 * extent fields; reserved trailing bytes and resource extents are checked
 * by kres_verify rather than this parser.
 */
int kres_header_parse(const uint8_t *header, kres_container *out)
{
	uint32_t next_record;
	uint32_t flags;
	uint32_t a_start;
	uint32_t a_records;
	uint32_t b_start;
	uint32_t b_records;
	uint16_t count;
	uint8_t active;
	uint8_t sealed;

	/* The fixed fields sit as adjacent pairs: one 32-bit compare per
	 * pair (magic "KRES", major|minor, record size|reserved). */
	if (kres_get32(header + KRES_HDR_MAGIC) != 0x5345524Bu ||
	    kres_get32(header + KRES_HDR_MAJOR) !=
		    (KRES_HDR_MAJOR_VALUE |
		     ((uint32_t)KRES_HDR_MINOR_VALUE << 16)) ||
	    kres_get32(header + KRES_HDR_RECORD_SIZE) != KRES_RECORD_SIZE ||
	    kres_get16(header + KRES_HDR_CHECK) !=
		    kres_header_check(header)) {
		return -KRES_E_BAD;
	}
	flags = kres_get32(header + KRES_HDR_FLAGS);
	if ((flags & ~(uint32_t)KRES_HDR_FLAG_SEALED) != 0u) {
		return -KRES_E_BAD;
	}
	sealed = (uint8_t)(flags & KRES_HDR_FLAG_SEALED);
	active = header[KRES_HDR_ACTIVE_AREA];
	count = kres_get16(header + KRES_HDR_RES_COUNT);
	next_record = kres_get32(header + KRES_HDR_NEXT_RECORD);
	a_start = kres_get32(header + KRES_HDR_CAT_A_START);
	a_records = kres_get32(header + KRES_HDR_CAT_A_RECS);
	b_start = kres_get32(header + KRES_HDR_CAT_B_START);
	b_records = kres_get32(header + KRES_HDR_CAT_B_RECS);
	if (next_record > KRES_RECORD_LIMIT ||
	    !extent_ok(a_start, a_records, next_record)) {
		return -KRES_E_BAD;
	}
	if (sealed != 0u) {
		/* One catalog, no commit machinery. */
		if (active != 0u || b_start != 0u || b_records != 0u ||
		    kres_get32(header + KRES_HDR_GENERATION) != 0u) {
			return -KRES_E_BAD;
		}
	} else {
		/* Two disjoint catalog areas, each at least one record. */
		if (active > 1u || a_records == 0u || b_records == 0u ||
		    !extent_ok(b_start, b_records, next_record) ||
		    (a_start < b_start + b_records &&
		     b_start < a_start + a_records)) {
			return -KRES_E_BAD;
		}
	}
	out->catalog_start[0] = (uint16_t)a_start;
	out->catalog_records[0] = (uint16_t)a_records;
	out->catalog_start[1] = (uint16_t)b_start;
	out->catalog_records[1] = (uint16_t)b_records;
	if (kres_catalog_fill(count) > out->catalog_records[active]) {
		return -KRES_E_BAD;
	}
	out->sealed = sealed;
	out->generation = kres_get32(header + KRES_HDR_GENERATION);
	out->active_area = active;
	out->resource_count = count;
	out->next_record = next_record;
	return 0;
}

/**
 * Compare explicit unsigned name bytes with a catalog entry, proper
 * prefixes first. Caller supplies valid lengths; return
 * negative/zero/positive ordering without locale or case folding.
 */
int kres_name_order(const uint8_t *name, uint8_t length,
		    const uint8_t *entry)
{
	uint8_t entry_length = entry[KRES_ENT_NAME_LENGTH];
	uint8_t common = (length < entry_length) ? length : entry_length;
	uint8_t i;

	for (i = 0u; i < common; ++i) {
		if (name[i] != entry[KRES_ENT_NAME + i]) {
			return (name[i] < entry[KRES_ENT_NAME + i]) ? -1 : 1;
		}
	}
	return (int)length - (int)entry_length;
}

/* --- the catalog -------------------------------------------------------- */

/* The record cache: one catalog record of one read-only container. */
/**
 * Singleton read-only catalog record, separate from kres_shared so
 * verification bitmap state survives reads.
 */
static uint8_t record_cache[KRES_RECORD_SIZE];
/**
 * Identity owning the read-only record cache; NULL withdraws cache
 * validity.
 */
static const kres_container *record_owner;
/**
 * Physical catalog record associated with record_owner.
 */
static uint16_t record_number;

/**
 * Invalidate the singleton read-only record cache only when its owner
 * matches c. Storage is static and no file operation occurs.
 */
void kres_record_cache_drop(const kres_container *c)
{
	if (record_owner == c) {
		record_owner = (const kres_container *)0;
	}
}

/**
 * Read an entry from published packed cache, mutable catalog store or
 * singleton file-record cache in that order. Returned storage is borrowed
 * until the next cache operation unless it is caller scratch; failure
 * returns NULL. Caller validates index and container lifetime. Scratch is required only
 * for writable store access.
 */
const uint8_t *kres_entry_at(kres_container *c, uint16_t index,
			     uint8_t *scratch)
{
	uint16_t record;

	if (c->catalog_span != (const struct kres_span *)0) {
		return kres_catalog_hook(c, index);
	}
	if (c->writable != 0u) {
		if (kres_cache->entry(c, index, scratch) < 0) {
			return (const uint8_t *)0;
		}
		return (const uint8_t *)scratch;
	}
	record = (uint16_t)(c->catalog_start[c->active_area] + (index >> 3));
	if (record_owner != c || record_number != record) {
		record_owner = (const kres_container *)0;
		if (kres_io->seek(c->io_ctx, kres_record_offset(record)) < 0 ||
		    kres_io->read(c->io_ctx, record_cache,
				  KRES_RECORD_SIZE) !=
			    (int)KRES_RECORD_SIZE) {
			return (const uint8_t *)0;
		}
		record_owner = c;
		record_number = record;
	}
	return record_cache + ((uint16_t)(index & 7u) << 6);
}

/**
 * Binary-search sorted catalog entries and return one for match or zero
 * plus insertion position. Entry-access failure becomes EIO; pos is written
 * only on a completed search.
 */
int kres_search(kres_container *c, const char *name, uint8_t length,
		uint16_t *pos)
{
	uint8_t scratch[KRES_ENTRY_SIZE];
	uint16_t low = 0u;
	uint16_t high = c->resource_count;

	while (low < high) {
		uint16_t mid = (uint16_t)(low + ((uint16_t)(high - low) >> 1));
		const uint8_t *entry = kres_entry_at(c, mid, scratch);
		int order;

		if (entry == (const uint8_t *)0) {
			return -KOS_EIO;
		}
		order = kres_name_order((const uint8_t *)name, length, entry);
		if (order == 0) {
			*pos = mid;
			return 1;
		}
		if (order < 0) {
			high = mid;
		} else {
			low = (uint16_t)(mid + 1u);
		}
	}
	*pos = low;
	return 0;
}
