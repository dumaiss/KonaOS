/* KRES core: O(1) literal header and sealed-geometry verification (private). */

#include "kres_internal.h"

/**
 * Require the reserved selector byte and unused header tail to be zero,
 * returning boolean validity. The main parser handles the other reserved
 * fixed field.
 */
static int header_reserved_zero(const uint8_t *header)
{
	uint16_t i;

	if (header[KRES_HDR_RESERVED1] != 0u) {
		return 0;
	}
	for (i = KRES_HDR_USED; i < KRES_RECORD_SIZE; ++i) {
		if (header[i] != 0u) {
			return 0;
		}
	}
	return 1;
}

/**
 * Validate file size, header record, reserved bytes, and sealed/active
 * catalog bounds in O(1) without scanning catalog entries.
 */
int kres_open_header(kres_container *c)
{
	uint16_t fill;
	int result = kres_io->size(c->io_ctx, &c->file_size);

	if (result < 0) return result;
	if (c->file_size < KRES_RECORD_SIZE) return -KRES_E_BAD;
	result = kres_read_records_at(c->io_ctx, 0u, kres_shared, 1u);
	if (result < 0) return result;
	if (result != 1) return -KRES_E_BAD;
	result = kres_header_parse(kres_shared, c);
	if (result < 0) return result;
	if (!header_reserved_zero(kres_shared)) return -KRES_E_BAD;
	fill = kres_catalog_fill(c->resource_count);
	if (c->sealed != 0u &&
	    (c->catalog_records[0] != fill ||
	     (uint32_t)c->catalog_start[0] + fill != c->next_record)) {
		return -KRES_E_BAD;
	}
	if (c->file_size < kres_record_offset(
			   (uint32_t)c->catalog_start[c->active_area] + fill)) {
		return -KRES_E_BAD;
	}
	return 0;
}

/** Drop a verified read descriptor's borrowed cache and release its handle. */
int kres_close_verified(kres_container *c)
{
	kres_record_cache_drop(c);
	c->opened = 0u;
	return kres_io->close(c->io_ctx);
}

/**
 * Acquire the caller's stable read context for the literal path and validate
 * the header and sealed catalog bounds in O(1) without scanning every entry.
 * Set acquired only after initial I/O open, so callers can distinguish a
 * missing path from a later provider failure. Close on any validation error.
 */
int kres_open_verified(kres_container *c, const char *path, uint8_t *acquired)
{
	int result;

	*acquired = 0u;
	if (!kres_io || !path) return -KOS_EINVAL;
	result = kres_io->open(c, path, KRES_OPEN_READ | KRES_IO_OPEN_LITERAL);
	if (result < 0) return result;
	*acquired = 1u;
	kres_record_cache_drop(c);
	memset(c, 0, sizeof(*c));
	c->io_ctx = c;
	c->opened = 1u;
	result = kres_open_header(c);
	if (result < 0) (void)kres_close_verified(c);
	return result;
}
