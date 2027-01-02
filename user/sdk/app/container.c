/** Verify sealed APP structure through the existing KRES read adapter. */
#include "internal.h"
#include "kos/fs.h"
#include "kres_internal.h"

/** Borrow a checked, unique catalog entry until the next cache access. */
static int required(kres_container *c, const char *name, uint8_t length,
		    const uint8_t **entry)
{
	uint16_t pos;
	const uint8_t *neighbor;
	int rc = kres_search(c, name, length, &pos);

	if (rc <= 0) return rc < 0 ? rc : -KRES_E_BAD;
	if (pos > 0u) {
		neighbor = kres_entry_at(c, (uint16_t)(pos - 1u), (uint8_t *)0);
		if (!neighbor) return -KOS_EIO;
		if (kres_name_order((const uint8_t *)name, length, neighbor) == 0)
			return -KRES_E_BAD;
	}
	if ((uint16_t)(pos + 1u) < c->resource_count) {
		neighbor = kres_entry_at(c, (uint16_t)(pos + 1u), (uint8_t *)0);
		if (!neighbor) return -KOS_EIO;
		if (kres_name_order((const uint8_t *)name, length, neighbor) == 0)
			return -KRES_E_BAD;
	}
	*entry = kres_entry_at(c, pos, (uint8_t *)0);
	if (!*entry) return -KOS_EIO;
	if ((*entry)[KRES_ENT_FLAGS] != 0u ||
	    (*entry)[KRES_ENT_RESERVED] != 0u ||
	    (*entry)[KRES_ENT_RESERVED + 1u] != 0u)
		return -KRES_E_BAD;
	return 0;
}

/** The checked range of a program in the payload area of this container. */
int app_range(kres_container *c, const char *name, uint8_t length, struct app_extent *extent)
{
	const uint8_t *entry;
	uint32_t start, allocated, used, limit = c->catalog_start[0];
	int rc = required(c, name, length, &entry);

	if (rc < 0) return rc;
	start = kres_get32(entry + KRES_ENT_START);
	allocated = kres_get32(entry + KRES_ENT_ALLOCATED);
	used = kres_get32(entry + KRES_ENT_USED);
	if (start < 2u || allocated == 0u || start > limit ||
	    allocated > limit - start || used == 0u ||
	    used > allocated * KRES_RECORD_SIZE)
		return -KRES_E_BAD;
	extent->length = used;
	extent->base = kres_record_offset(start);
	return 0;
}

/**
 * Validate the already open APP and collect geometry in private storage.
 * Bounds APPINFO and EXEC.Z80 against header, preview and catalog records.
 */
static int check(kres_container *c, struct app_extent *extent)
{
	const uint8_t *entry;
	int rc;

	if (!c->sealed || c->file_size != kres_record_offset(c->next_record))
		return -KRES_E_BAD;
	rc = required(c, "APPINFO", 7u, &entry);
	if (rc < 0) return rc;
	if (kres_get32(entry + KRES_ENT_START) != APP_INFO_RECORD ||
	    kres_get32(entry + KRES_ENT_ALLOCATED) != 1u ||
	    kres_get32(entry + KRES_ENT_USED) != APP_INFO_SIZE)
		return -KRES_E_BAD;
	rc = kres_read_records_at(c->io_ctx, APP_INFO_RECORD, kres_shared, 1u);
	if (rc < 0) return rc;
	if (rc != 1) return -KRES_E_BAD;
	rc = app_preview_check(kres_shared);
	if (rc < 0) return rc;
	extent->type = kres_shared[APP_INFO_TYPE];
	return app_range(c, "EXEC.Z80", 8u, extent);
}

/**
 * Validate the path before allowing the KRES adapter to copy it. Open
 * into the final descriptor address and keep the first error on cleanup.
 * Treat absence after opening as a changed backing source.
 */
int app_open_checked(kres_container *c, const char *path, struct app_extent *extent)
{
	uint8_t len = 0u;
	uint8_t acquired;
	int rc;

	if (!path) return -KOS_EINVAL;
	while (path[len]) {
		if (len == KOS_PATH_MAX - 1u) return -KOS_EINVAL;
		++len;
	}
	if (!len) return -KOS_EINVAL;
	rc = kres_open_verified(c, path, &acquired);
	if (!rc) {
		rc = check(c, extent);
		if (rc < 0) (void)kres_close_verified(c);
	}
	if (acquired && (rc == -KOS_ENOENT || rc == -KOS_ENODEV))
		return -KOS_ESTALE;
	return rc;
}

/** Publish a checked range only when APP admission and source close succeed. */
int app_resolve(const char *path, struct app_extent *result)
{
	kres_container c;
	struct app_extent extent;
	int rc;

	if (!result) return -KOS_EINVAL;
	rc = app_open_checked(&c, path, &extent);
	if (rc < 0) return rc;
	rc = kres_close_verified(&c);
	if (rc == -KOS_ENOENT || rc == -KOS_ENODEV) return -KOS_ESTALE;
	if (!rc) *result = extent;
	return rc;
}
